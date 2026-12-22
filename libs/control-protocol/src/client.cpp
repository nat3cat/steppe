// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/rpc/model_loop.h>
#include <supple/rpc/protocol.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include "socket_platform.h"
#include "wire.h"

namespace supple::rpc {
Client::~Client() { close(); }
Status Client::connect(const std::filesystem::path& path, std::string client, std::string agent,
                       bool mcp) {
    close();
    auto hello = json::Value::object({{"client", std::move(client)},
                                      {"agent", std::move(agent)},
                                      {"protocol", 1},
                                      {"mcp", mcp}});
    path_ = path;
    hello_ = std::move(hello);
    return open(std::chrono::steady_clock::now() + timeout_);
}
Status Client::open(Deadline deadline) {
    drop();
    fd_ = static_cast<std::intptr_t>(net::open());
    if (fd_ == -1) return Error("rpc.socket", std::strerror(errno));
    // Nonblocking, so that no wait outlasts the deadline: a server that stops
    // accepting connections or reading requests would otherwise block forever.
    if (net::nonblocking(static_cast<net::Socket>(fd_)) != 0) {
        auto message = std::strerror(errno);
        drop();
        return Error("rpc.socket", message);
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    auto pathString = net::pathName(path_);
    if (pathString.size() >= sizeof(address.sun_path)) {
        drop();
        return Error("rpc.path", "socket path is too long", pathString);
    }
    std::memcpy(address.sun_path, pathString.c_str(), pathString.size() + 1);
    const auto socket = static_cast<net::Socket>(fd_);
    auto refused = [&](std::string message) -> Status {
        drop();
        return Error("rpc.connect", std::move(message), pathString);
    };
    using clock = std::chrono::steady_clock;
    constexpr const char* kUnaccepted = "timed out waiting for the server to accept";
    while (net::connect(socket, address) != 0) {
        if (errno == EINTR) continue;
        if (errno == EISCONN) break;  // an interrupted connect() finished meanwhile
        if (errno == EAGAIN) {
            // A full backlog (Linux): the server has not accepted the ones before.
            const auto remaining = deadline - clock::now();
            if (remaining <= clock::duration::zero()) return refused(kUnaccepted);
            std::this_thread::sleep_for(
                std::min<clock::duration>(remaining, std::chrono::milliseconds(5)));
            continue;
        }
        if (errno != EINPROGRESS && errno != EALREADY) return refused(std::strerror(errno));
        // Under way: over when the socket can be written.
        int ready;
        do {
            net::PollFd pfd{socket, POLLOUT, 0};
            ready = net::poll(&pfd, 1, detail::waitMilliseconds(deadline - clock::now()));
        } while (ready < 0 && errno == EINTR);
        if (ready < 0) return refused(std::strerror(errno));
        if (ready == 0) return refused(kUnaccepted);
        if (net::connectError(socket) != 0) return refused(std::strerror(errno));
        break;
    }
    auto result = exchange("rpc.hello", *hello_, deadline);
    if (result) {
        ++connectionGeneration_;
        return {};
    }
    drop();  // a connection without a handshake cannot serve calls
    return result.error();
}
void Client::drop() {
    if (fd_ != -1) net::close(static_cast<net::Socket>(fd_));
    fd_ = -1;
    input_.clear();
    nextId_ = 1;
}
void Client::close() {
    drop();
    path_.clear();
    hello_.reset();
}
std::uint64_t Client::connectionGeneration() {
    if (fd_ != -1) {
        const auto ready = net::peek(static_cast<net::Socket>(fd_));
        if (ready == 0 || (ready < 0 && errno != EAGAIN && errno != EINTR)) drop();
    }
    return fd_ == -1 ? 0 : connectionGeneration_;
}
void Client::setTimeout(std::chrono::milliseconds timeout) {
    timeout_ = std::clamp(timeout, std::chrono::milliseconds(1),
                          std::chrono::milliseconds(std::chrono::hours(24)));
}
Result<json::Value> Client::call(std::string_view method, const json::Value& params) {
    return callWithDelivery(method, params).result;
}
CallResult Client::callWithDelivery(std::string_view method, const json::Value& params) {
    const auto deadline = std::chrono::steady_clock::now() + timeout_;
    if (fd_ == -1) {
        if (!hello_)
            return {Error("rpc.connect", "client is not connected", "", "call connect() first"),
                    Delivery::Unsent};
        if (auto reopened = open(deadline); !reopened) {
            Error error("rpc.connect", "could not reconnect: " + reopened.error().message,
                        path_.string(), "start the app, then retry the call");
            error.details.push_back(reopened.error());
            return {std::move(error), Delivery::Unsent};
        }
    }
    auto delivery = Delivery::Unsent;
    auto result = exchange(method, params, deadline, &delivery);
    if (result && method == "rpc.hello") hello_ = params;
    return {std::move(result), delivery};
}
Result<json::Value> Client::exchange(std::string_view method, const json::Value& params,
                                     Deadline deadline, Delivery* delivery) {
    // Any transport failure leaves the stream in an unknown state (a partial
    // request, or a response still on its way): close it.
    auto fail = [this](Error error) -> Result<json::Value> {
        drop();
        return error;
    };
    auto id = nextId_++;
    auto request = json::Value::object(
        {{"jsonrpc", "2.0"}, {"id", id}, {"method", std::string(method)}, {"params", params}});
    auto output = detail::line(request);
    using clock = std::chrono::steady_clock;
    const auto busy = [] { return errno == EAGAIN || errno == EWOULDBLOCK; };
    std::size_t sent = 0;
    while (sent < output.size()) {
        auto n =
            net::send(static_cast<net::Socket>(fd_), output.data() + sent, output.size() - sent);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && busy()) {
            // A line the server never received in full is never run.
            const auto remaining = deadline - clock::now();
            if (remaining <= clock::duration::zero())
                return fail(Error("rpc.timeout", "timed out sending the request", "",
                                  "the server stopped reading, so the call did not run; retry "
                                  "once the app responds"));
            net::PollFd pfd{static_cast<net::Socket>(fd_), POLLOUT, 0};
            const int ready = net::poll(&pfd, 1, detail::waitMilliseconds(remaining));
            if (ready < 0 && errno == EINTR)
                return fail(Error("rpc.interrupted", "a signal interrupted sending the request", "",
                                  "the call did not run; repeat it if it is still wanted"));
            if (ready < 0) return fail(Error("rpc.write", std::strerror(errno)));
            continue;
        }
        if (n <= 0) return fail(Error("rpc.write", std::strerror(errno)));
        sent += static_cast<std::size_t>(n);
    }
    if (delivery) *delivery = Delivery::Sent;
    std::size_t scanned = 0;  // input_ before this offset holds no newline
    while (true) {
        auto newline = input_.find('\n', scanned);
        // The size limit applies before parsing, also when the newline came
        // with the chunk that crossed it.
        if ((newline != std::string::npos && newline > kMaxMessageBytes) ||
            (newline == std::string::npos && input_.size() > kMaxMessageBytes))
            return fail(
                Error("rpc.message_size", "response exceeds 16 MiB", "", "narrow the query"));
        if (newline != std::string::npos) {
            auto frame = input_.substr(0, newline);
            input_.erase(0, newline + 1);
            scanned = 0;
            auto parsed =
                json::parse(frame, {.maxBytes = kMaxMessageBytes, .maxValues = kMaxFrameValues});
            if (!parsed) return fail(parsed.error());
            auto* responseId = parsed->isObject() ? parsed->find("id") : nullptr;
            if (!responseId) continue;  // subscribed event
            const auto* error = parsed->find("error");
            const auto refusal = [&] {
                const auto* data = error->find("data");
                return data ? errorFromJson(*data) : Error("rpc.remote", "remote command failed");
            };
            // The server could not read the request's id: the refusal is this call's.
            if (error && responseId->isNull()) return fail(refusal());
            if (!responseId->isInt() || responseId->asInt() != static_cast<std::int64_t>(id))
                return fail(Error("rpc.id", "unexpected response id"));
            if (error) return refusal();
            auto* result = parsed->find("result");
            if (!result) return fail(Error("rpc.response", "missing result"));
            return Result<json::Value>(*result);
        }
        scanned = input_.size();
        const auto remaining = deadline - clock::now();
        if (remaining <= clock::duration::zero())
            return fail(Error("rpc.timeout", "timed out waiting for response", "",
                              "the call may still have run; check before repeating it"));
        net::PollFd pfd{static_cast<net::Socket>(fd_), POLLIN, 0};
        const int ready = net::poll(&pfd, 1, detail::waitMilliseconds(remaining));
        if (ready < 0 && errno == EINTR)
            return fail(Error("rpc.interrupted", "a signal interrupted the wait for the response",
                              "", "the call may still have run; check before repeating it"));
        if (ready < 0) return fail(Error("rpc.read", std::strerror(errno)));
        if (ready == 0) continue;  // the deadline check above decides
        char bytes[8192];
        auto n = net::recv(static_cast<net::Socket>(fd_), bytes, sizeof(bytes));
        if (n < 0 && (errno == EINTR || busy())) continue;
        if (n <= 0) return fail(Error("rpc.read", "socket closed while waiting for response"));
        input_.append(bytes, static_cast<std::size_t>(n));
    }
}
}  // namespace supple::rpc
