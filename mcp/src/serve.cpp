// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Server::serve: MCP over a pair of byte streams, one line per message.
#include <supple/mcp/server.h>
#include <supple/rpc/model_loop.h>
#include "native_writer.h"
#include "wire_size.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#include <condition_variable>
#include <mutex>
#include <thread>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace supple::mcp {
namespace {

// The byte source the framing loop waits on: a stream (tests, in-process) or an
// fd it can poll with the tick's deadline.
struct Reader {
    virtual ~Reader() = default;
    virtual int wait(
        int timeoutMs,
        const std::vector<Tick::Watch>& watches) = 0;  // >0 ready, 0 not ready (yet), <0 end
    // After wait() > 0: up to `limit` (> 0) ready bytes ending at the first
    // newline, valid until the next call; empty at the end.
    virtual std::string_view take(std::size_t limit) = 0;
    virtual void pause(bool) {}
    virtual Status status() const { return {}; }
};

struct StreamReader : Reader {
    explicit StreamReader(std::istream& input) : input_(input) {}
    int wait(int, const std::vector<Tick::Watch>&) override {
        if (input_.rdbuf()->in_avail() > 0) return 1;
        return input_.peek() == std::char_traits<char>::eof() ? -1 : 1;
    }
    // Copies only what the stream holds (or the byte wait() peeked), so an
    // interactive stream never blocks for more and later lines stay unread.
    std::string_view take(std::size_t limit) override {
        auto* buffer = input_.rdbuf();
        const auto ready =
            static_cast<std::size_t>(std::max<std::streamsize>(buffer->in_avail(), 1));
        limit = std::min({limit, ready, sizeof(chunk_)});
        std::size_t n = 0;
        while (n < limit) {
            const auto next = buffer->sbumpc();
            if (std::char_traits<char>::eq_int_type(next, std::char_traits<char>::eof())) {
                input_.setstate(std::ios::eofbit);
                break;
            }
            chunk_[n++] = std::char_traits<char>::to_char_type(next);
            if (chunk_[n - 1] == '\n') break;
        }
        return {chunk_, n};
    }
    std::istream& input_;
    char chunk_[4096];
};

// Buffered: a multi-megabyte request costs a few reads, not a poll and a read
// per byte.
struct FdReader : Reader {
    explicit FdReader(int fd) : fd_(fd) {
#if defined(_WIN32)
        reader_ = std::thread([this] { readLoop(); });
#endif
    }
#if defined(_WIN32)
    ~FdReader() override {
        {
            std::lock_guard lock(mutex_);
            quit_ = true;
        }
        consumed_.notify_one();
        // Cancellation can race the reader's entry into synchronous ReadFile.
        // Retry only during shutdown until it exits; no idle polling.
        while (WaitForSingleObject(reader_.native_handle(), 10) == WAIT_TIMEOUT)
            CancelSynchronousIo(reader_.native_handle());
        reader_.join();
    }
#endif
    Status status() const override {
        return readError_.load() ? Status(Error("mcp.read", "failed to read stdio input", "/stdin",
                                                "check the input pipe or file"))
                                 : Status{};
    }
    void pause(bool value) override {
#if defined(_WIN32)
        {
            std::lock_guard lock(mutex_);
            paused_ = value;
        }
        consumed_.notify_one();
#else
        (void)value;
#endif
    }
    int wait(int timeoutMs, const std::vector<Tick::Watch>& watches) override {
        const bool buffered = pos_ < end_;
        if (buffered && watches.empty()) return 1;
#if defined(_WIN32)
        std::vector<WaitItem> fds{{inputReady_.waitable(), kWaitRead, 0}};
#else
        std::vector<WaitItem> fds{{fd_, kWaitRead, 0}};
#endif
        for (const auto& watch : watches) fds.push_back({watch.source, watch.events, 0});
        const int ready = waitFor(fds, buffered ? 0 : timeoutMs);
        if (ready < 0) {
            if (errno == EINTR) return 0;
            readError_.store(errno ? errno : EIO);
            return -1;
        }
        bool serviced = false;
        for (std::size_t i = 0; i < watches.size(); ++i) {
            if (!fds[i + 1].ready) continue;
            // The owner validates snapshots if a preceding callback removed a
            // later fd; callbacks only publish work, service runs below.
            watches[i].ready(fds[i + 1].ready);
            serviced = true;
        }
        if (serviced) return 0;
        if (buffered) return 1;
        if (ready == 0) return 0;
        if (fds[0].ready & kWaitInvalid) {
            readError_.store(EBADF);
            return -1;
        }
        return (fds[0].ready & (kWaitRead | kWaitHangup | kWaitError)) ? 1 : -1;
    }
    std::string_view take(std::size_t limit) override {
        if (pos_ == end_) {
#if defined(_WIN32)
            {
                std::lock_guard lock(mutex_);
                if (!inboxSize_) return {};
                inputReady_.drain();
                std::copy_n(inbox_, inboxSize_, buffer_);
                pos_ = 0;
                end_ = inboxSize_;
                inboxSize_ = 0;
            }
            consumed_.notify_one();
#else
            ssize_t n;
            do n = ::read(fd_, buffer_, sizeof(buffer_));
            while (n < 0 && errno == EINTR);
            if (n <= 0) {
                if (n < 0) readError_.store(errno);
                return {};
            }
            pos_ = 0;
            end_ = static_cast<std::size_t>(n);
#endif
        }
        const char* start = buffer_ + pos_;
        std::size_t n = std::min(limit, end_ - pos_);
        if (const void* newline = std::memchr(start, '\n', n))
            n = static_cast<std::size_t>(static_cast<const char*>(newline) - start) + 1;
        pos_ += n;
        return {start, n};
    }
#if defined(_WIN32)
    void readLoop() {
        const auto handle = reinterpret_cast<HANDLE>(detail::checkedNativeHandle(fd_));
        for (;;) {
            {
                std::unique_lock lock(mutex_);
                consumed_.wait(lock, [this] { return quit_ || (!paused_ && inboxSize_ == 0); });
                if (quit_) return;
            }
            DWORD count = 0;
            const bool ok = ReadFile(handle, inbox_, sizeof(inbox_), &count, nullptr) != 0;
            if (!ok) {
                const auto code = GetLastError();
                if (code != ERROR_BROKEN_PIPE && code != ERROR_HANDLE_EOF)
                    readError_.store(static_cast<int>(code));
            }
            {
                std::lock_guard lock(mutex_);
                inboxSize_ = ok ? count : 0;
                inputReady_.notify();
            }
            if (!ok || !count) return;
        }
    }
    WakeEvent inputReady_;
    std::mutex mutex_;
    std::condition_variable consumed_;
    bool quit_ = false;
    bool paused_ = false;
    char inbox_[65536];
    std::size_t inboxSize_ = 0;
    std::thread reader_;
#endif
    int fd_;
    std::atomic<int> readError_{0};
    char buffer_[65536];
    std::size_t pos_ = 0, end_ = 0;
};

// One client on a byte source: requests in, replies and notifications out, and the host's
// service in between. Service and requests both run on the calling (model) thread.
class Exchange {
  public:
    Exchange(Server& server, Reader& reader, const Tick& tick, std::ostream* output,
             detail::NativeWriter* writer = nullptr)
        : server_(server), reader_(reader), tick_(tick), output_(output), writer_(writer) {}

    Status run() {
        constexpr std::size_t kServiceBytes = 4096;
        std::size_t bytes = 0;
        while (true) {
            SUPPLE_TRY(reserveOutput());
            const int timeout = serviceTimeout();
            if (timeout == 0) {
                service();
                continue;
            }
            const int ready = reader_.wait(timeout, watches());
            if (ready < 0) break;
            if (ready == 0) {
                service();
                continue;
            }
            // Each span ends at the next service point: a newline, a 4 KiB boundary or a refill.
            const auto span = reader_.take(kServiceBytes - bytes % kServiceBytes);
            if (span.empty()) break;
            bytes += span.size();
            SUPPLE_TRY(receive(span));
        }
        if (overflow_) SUPPLE_TRY(refuseFrame());
        SUPPLE_TRY(reserveOutput());
        return reader_.status();
    }

  private:
    using Clock = std::chrono::steady_clock;

    void service() {
        if (tick_.fn) tick_.fn();
        serviced_ = Clock::now();
    }
    std::vector<Tick::Watch> watches() const {
        return tick_.watches ? tick_.watches() : std::vector<Tick::Watch>{};
    }
    // Milliseconds until the next service: 0 when it is due, -1 when nothing asks for one.
    int serviceTimeout() const {
        if (tick_.fn && !tick_.deadline && !tick_.watches)
            return rpc::detail::waitMilliseconds(serviced_ + tick_.interval - Clock::now());
        const auto next = tick_.deadline ? tick_.deadline() : std::nullopt;
        if (!next) return -1;
        const auto now = Clock::now();
        return *next <= now ? 0 : rpc::detail::waitMilliseconds(*next - now);
    }

    // Waits, still serving, until the last packet is written: a client that does not read stops
    // sending requests, not the host.
    Status reserveOutput() {
        if (!writer_) return {};
        if (writer_->idle()) return writer_->status();
        reader_.pause(true);
        for (;;) {
            writer_->drainProgress();
            SUPPLE_TRY(writer_->status());
            if (writer_->idle()) break;
            SUPPLE_TRY(waitForProgress());
        }
        reader_.pause(false);
        return writer_->status();
    }
    Status waitForProgress() {
        const int timeout = serviceTimeout();
        if (timeout == 0) {
            service();
            return {};
        }
        const auto watched = watches();
        std::vector<WaitItem> sources{{writer_->progress(), kWaitRead}};
        for (const auto& watch : watched) sources.push_back({watch.source, watch.events});
        const int ready = waitFor(sources, timeout);
        if (ready < 0 && errno != EINTR)
            return Error("mcp.wait", "failed waiting for output/service", "/stdout",
                         "check native service sources");
        bool due = ready <= 0;
        for (std::size_t i = 0; ready > 0 && i < watched.size(); ++i)
            if (sources[i + 1].ready) {
                watched[i].ready(sources[i + 1].ready);
                due = true;
            }
        if (due) service();
        return {};
    }

    // Adds a span to the frame and answers it at its newline. A frame past the limit is dropped
    // up to its newline, then refused.
    Status receive(std::string_view span) {
        const bool complete = span.back() == '\n';
        if (complete) span.remove_suffix(1);
        if (!overflow_) {
            overflow_ = span.size() > rpc::kMaxMessageBytes - frame_.size();
            if (overflow_)
                frame_.clear();
            else
                frame_.append(span);
        }
        if (!complete) return {};
        if (overflow_) return refuseFrame();
        auto parsed = json::parse(
            frame_, {.maxBytes = rpc::kMaxMessageBytes, .maxValues = rpc::kMaxFrameValues});
        frame_.clear();
        if (!parsed)
            return deliver(server_.takeNotifications(),
                           rpc::errorReply(nullptr, -32700, "Parse error", parsed.error()));
        auto reply = server_.handle(std::move(*parsed));
        return deliver(server_.takeNotifications(), std::move(reply));
    }
    Status refuseFrame() {
        overflow_ = false;
        return deliver(json::Value::array(), rpc::errorReply(nullptr, -32600, "Message too large"));
    }

    // Whether the packet stays within what a client is sent at once.
    static bool fits(const json::Value& notifications, const json::Value* reply) {
        detail::WireSize size{false};
        for (const auto& notification : notifications.asArray())
            if (!size.value(notification) || !size.add(1, 1)) return false;
        return !reply || (size.value(*reply) && size.add(1, 1));
    }
    Status deliver(const json::Value& notifications, std::optional<json::Value> reply) {
        if (!fits(notifications, nullptr))
            return Error("mcp.write", "notification packet exceeds output budget", "/stdout",
                         "check the server notification source");
        if (reply && !fits(notifications, &*reply)) {
            const auto* id = reply->find("id");
            reply = rpc::errorReply(id ? *id : json::Value(nullptr), -32000, "Response too large",
                                    detail::responseTooLarge());
            if (!fits(notifications, &*reply))
                return Error("mcp.write", "fallback exceeds output budget");
        }
        std::string packet;
        for (const auto& notification : notifications.asArray())
            packet += json::writeCompact(notification) + '\n';
        if (reply) packet += json::writeCompact(*reply) + '\n';
        if (packet.empty()) return {};
        if (writer_) return writer_->submit(std::move(packet));
        *output_ << packet;
        output_->flush();
        return *output_ ? Status{} : Status(Error("mcp.write", "failed to write stdio response"));
    }

    Server& server_;
    Reader& reader_;
    const Tick& tick_;
    std::ostream* output_;
    detail::NativeWriter* writer_;
    std::string frame_;
    bool overflow_ = false;
    Clock::time_point serviced_ = Clock::now();
};
}  // namespace

Status Server::serve(std::istream& input, std::ostream& output, Tick tick) {
    StreamReader reader(input);
    return Exchange(*this, reader, tick, &output).run();
}

Status Server::serve(int fd, std::ostream& output, Tick tick) {
    FdReader reader(fd);
    return Exchange(*this, reader, tick, &output).run();
}
Status Server::serve(int inputFd, int outputFd, Tick tick) {
    if (inputFd < 0)
        return Error("mcp.read", "invalid input descriptor", "/stdin", "provide a pipe or file");
#if defined(_WIN32)
    if (detail::checkedNativeHandle(inputFd) == -1)
        return Error("mcp.read", "invalid input descriptor", "/stdin", "provide a pipe or file");
#else
    if (::fcntl(inputFd, F_GETFD) < 0)
        return Error("mcp.read", "invalid input descriptor", "/stdin", "provide a pipe or file");
#endif
    auto writer = detail::NativeWriter::create(outputFd);
    if (!writer) return writer.error();
    FdReader reader(inputFd);
    return Exchange(*this, reader, tick, nullptr, writer->get()).run();
}
}  // namespace supple::mcp
