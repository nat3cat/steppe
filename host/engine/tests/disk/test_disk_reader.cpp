// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Pages of long audio: what brings them, what keeps them, and what an audio
// thread may count on meanwhile.
#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <thread>
#include <vector>

#include "disk/disk_reader.h"

using namespace supple;
using namespace supple::engine::detail;

namespace {

constexpr std::int64_t kPage = 256;
constexpr std::chrono::milliseconds kPatience{20000};  // a stuck reader fails, it does not hang

// Every sample says where it belongs.
float sampleAt(std::size_t channel, std::int64_t frame) {
    return static_cast<float>(frame) + (channel ? .5f : 0.f);
}

// What a source was asked for, and by whom it is held up.
struct Log {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::int64_t> pages;  // in the order they were read
    bool open = true;
    int waiting = 0, closed = 0;
    bool stopped = false;  // PageSource::stop
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> moves;
    std::optional<Error> fail;

    void gate(bool isOpen) {
        std::lock_guard lock(mutex);
        open = isOpen;
        changed.notify_all();
    }
    void awaitHeld(int threads = 1) {
        std::unique_lock lock(mutex);
        REQUIRE(changed.wait_for(lock, kPatience, [&] { return waiting >= threads; }));
    }
    int held() {
        std::lock_guard lock(mutex);
        return waiting;
    }
    std::vector<std::int64_t> read() {
        std::lock_guard lock(mutex);
        return pages;
    }
};

class Numbers final : public PageSource {
  public:
    explicit Numbers(std::shared_ptr<Log> log, std::size_t channels)
        : log_(std::move(log)), channels_(channels) {}
    Status read(std::int64_t first, std::size_t count, float* const* out) override {
        std::unique_lock lock(log_->mutex);
        ++log_->waiting;
        log_->changed.notify_all();
        log_->changed.wait(lock, [&] { return log_->open || log_->stopped; });
        --log_->waiting;
        if (!log_->open) return Error("test.stopped", "it was told to stop");
        log_->pages.push_back(first / kPage);
        if (log_->fail) return *log_->fail;
        for (std::size_t c = 0; c < channels_; ++c)
            for (std::size_t i = 0; i < count; ++i)
                out[c][i] = sampleAt(c, first + static_cast<std::int64_t>(i));
        return okStatus();
    }
    void stop(bool now) override {
        std::lock_guard lock(log_->mutex);
        log_->stopped = now;
        log_->changed.notify_all();
    }
    void close() override {
        std::lock_guard lock(log_->mutex);
        ++log_->closed;
    }
    void moved(const std::filesystem::path& from, const std::filesystem::path& to) override {
        std::lock_guard lock(log_->mutex);
        log_->moves.emplace_back(from, to);
    }

  private:
    std::shared_ptr<Log> log_;
    std::size_t channels_;
};

struct Rig {
    explicit Rig(DiskOptions options = {}, std::int64_t frames = 40 * kPage,
                 std::size_t channels = 2) {
        options.pageFrames = kPage;
        // On a machine so busy that a disk thread sleeps through a second, no request
        // is dropped but where a test is about that.
        if (options.keep == DiskOptions{}.keep) options.keep = std::chrono::hours(1);
        reader = std::make_shared<DiskReader>(std::move(options));
        stream = make(log, frames, channels);
    }
    std::shared_ptr<DiskStream> make(std::shared_ptr<Log> to, std::int64_t frames,
                                     std::size_t channels = 2) const {
        return std::make_shared<DiskStream>(reader, std::make_unique<Numbers>(to, channels),
                                            channels, frames);
    }
    // Asks for whole pages, as an executor does.
    void want(std::int64_t page, std::int64_t count = 1, bool keep = true,
              std::int64_t dueIn = 0) const {
        const auto now = reader->now();
        if (stream->want(page * kPage, count * kPage, {now, now + dueIn, 0, keep})) reader->wake();
    }
    bool has(std::int64_t page) const { return stream->ready(page * kPage, 1); }
    void await(std::int64_t page, std::int64_t count = 1) const {
        REQUIRE(
            reader->waitFor([&] { return stream->ready(page * kPage, count * kPage); }, kPatience));
    }
    // One after the other, each wanted later than the one before: what goes
    // first is told by the millisecond it was last wanted in.
    void bring(std::int64_t page, std::int64_t count = 1, bool keep = false) const {
        for (std::int64_t i = 0; i < count; ++i) {
            tick();
            want(page + i, 1, keep);
            await(page + i);
        }
    }
    void tick() const {
        const auto now = reader->now();
        while (reader->now() == now) std::this_thread::yield();
    }

    std::shared_ptr<Log> log = std::make_shared<Log>();
    std::shared_ptr<DiskReader> reader;
    std::shared_ptr<DiskStream> stream;
};

DiskOptions roomFor(std::size_t pages, unsigned threads = 1) {
    DiskOptions options;
    options.budget = pages * 2 * static_cast<std::size_t>(kPage);
    options.threads = threads;
    return options;
}

}  // namespace

TEST_CASE("a page that was asked for is there, and one that was not is a gap") {
    Rig rig;
    const ReadSection reading(rig.reader.get());
    const auto missing = rig.stream->run(0, 3 * kPage + 5, Miss::Silence);
    CHECK(missing.data == nullptr);
    CHECK(missing.from == 3 * kPage);
    CHECK(missing.to == 4 * kPage);
    CHECK(rig.reader->stats().gaps == 1);
    CHECK_FALSE(rig.has(3));

    rig.want(3);
    rig.await(3);
    for (std::size_t c = 0; c < 2; ++c) {
        const auto run = rig.stream->run(c, 3 * kPage + 5, Miss::Silence);
        REQUIRE(run.data);
        for (std::int64_t f = run.from; f < run.to; ++f)
            REQUIRE(run.data[f - run.from] == sampleAt(c, f));
    }
    CHECK(rig.reader->stats().gaps == 1);
    // Asked for again it is not read again.
    rig.want(3);
    rig.bring(4);
    CHECK(rig.log->read() == std::vector<std::int64_t>{3, 4});
}

TEST_CASE("what lies outside a stream is never asked for and always ready") {
    Rig rig({}, 2 * kPage + 7);
    CHECK_FALSE(rig.stream->want(-500, 400, {}));
    CHECK_FALSE(rig.stream->want(2 * kPage + 7, 100, {}));
    CHECK_FALSE(rig.stream->want(5, 0, {}));
    CHECK(rig.stream->ready(-500, 400));
    CHECK(rig.stream->ready(2 * kPage + 7, 1000));
    CHECK_FALSE(rig.stream->ready(-10, 11));
    // The last page ends with the stream, and read() is silent around it.
    std::vector<float> left(3 * kPage), right(3 * kPage);
    float* const out[] = {left.data(), right.data()};
    REQUIRE(rig.stream->read(kPage - 10, left.size(), out));
    for (std::size_t i = 0; i < left.size(); ++i) {
        const auto frame = kPage - 10 + static_cast<std::int64_t>(i);
        const bool inside = frame < 2 * kPage + 7;
        REQUIRE(left[i] == (inside ? sampleAt(0, frame) : 0.f));
        REQUIRE(right[i] == (inside ? sampleAt(1, frame) : 0.f));
    }
    const ReadSection reading(rig.reader.get());
    CHECK(rig.stream->run(0, 2 * kPage, Miss::Wait).to == 2 * kPage + 7);
    REQUIRE(rig.stream->read(-5, 10, out));
    CHECK(left[4] == 0.f);
    CHECK(left[5] == sampleAt(0, 0));
    CHECK(rig.reader->stats().gaps == 0);
}

TEST_CASE("the page unused for longest makes room, and one wanted to stay does not") {
    Rig rig(roomFor(3));
    rig.bring(0, 3);
    rig.tick();
    rig.want(0, 1, false);  // used again
    rig.bring(3);
    CHECK(rig.has(0));
    CHECK_FALSE(rig.has(1));
    CHECK(rig.has(2));
    CHECK(rig.has(3));

    // Wanted to be kept, they stay over the budget.
    DiskOptions long_ = roomFor(3);
    long_.keep = std::chrono::hours(1);
    Rig kept(long_);
    kept.bring(0, 6, true);
    for (std::int64_t page = 0; page < 6; ++page) CHECK(kept.has(page));
    kept.bring(6);  // not to be kept: it goes with the next one
    kept.bring(7);
    CHECK_FALSE(kept.has(6));
    CHECK(kept.has(7));
    for (std::int64_t page = 0; page < 6; ++page) CHECK(kept.has(page));
}

TEST_CASE("pinned pages come by themselves and stay as long as the pin") {
    Rig rig(roomFor(2));
    DiskPins pins;
    CHECK(pins.empty());
    pins.hold(rig.stream, 10 * kPage + 3, 3 * kPage);  // four pages of it
    CHECK_FALSE(pins.empty());
    rig.await(10, 4);
    rig.bring(20, 5);
    for (std::int64_t page = 10; page < 14; ++page) CHECK(rig.has(page));
    DiskPins moved = std::move(pins);
    rig.bring(26, 2);
    CHECK(rig.has(13));
    moved.clear();
    rig.bring(30, 2);
    for (std::int64_t page = 10; page < 14; ++page) CHECK_FALSE(rig.has(page));
    // A pin past the end holds nothing.
    DiskPins past;
    past.hold(rig.stream, rig.stream->frames(), kPage);
    CHECK(past.empty());
}

TEST_CASE("a page read by an audio thread is not freed under it") {
    Rig rig(roomFor(1));
    rig.bring(0);
    std::optional<ReadSection> reading(std::in_place, rig.reader.get());
    const auto run = rig.stream->run(1, 0, Miss::Silence);
    REQUIRE(run.data);
    for (std::int64_t page = 1; page < 12; ++page) rig.bring(page);
    CHECK_FALSE(rig.has(0));  // gone for anyone who asks now
    CHECK(rig.reader->stats().retired >= 2 * static_cast<std::size_t>(kPage));
    for (std::int64_t f = 0; f < kPage; ++f) REQUIRE(run.data[f] == sampleAt(1, f));
    // Another one open meanwhile does not free it either, and once all have
    // closed nothing is left of what went.
    {
        const ReadSection another(rig.reader.get());
        rig.bring(20, 3);
        REQUIRE(run.data[7] == sampleAt(1, 7));
    }
    reading.reset();
    rig.bring(30, 3);
    CHECK(rig.reader->stats().retired <= 2 * static_cast<std::size_t>(kPage));
}

TEST_CASE("what is needed first is read first") {
    DiskOptions options;
    options.threads = 1;
    options.keep = std::chrono::hours(1);
    Rig rig(options);
    rig.log->gate(false);
    rig.want(39);
    rig.log->awaitHeld();  // the thread is busy with it: the rest queue up
    constexpr std::int64_t kHour = 3600000;
    rig.want(20, 1, true, 3 * kHour);
    rig.want(5, 1, true, 2 * kHour);
    rig.want(12, 1, true, kHour);
    rig.want(30, 1, true, 4 * kHour);
    rig.want(30, 1, true, kHour / 2);  // sooner after all
    rig.log->gate(true);
    rig.await(20);
    CHECK(rig.log->read() == std::vector<std::int64_t>{39, 30, 12, 5, 20});
}

TEST_CASE("each page of a run is due when it is reached") {
    DiskOptions options;
    options.threads = 1;
    options.keep = std::chrono::hours(1);
    Rig rig(options);
    const auto other = rig.make(rig.log, 40 * kPage);  // told apart by their numbers
    rig.log->gate(false);
    rig.want(39);
    rig.log->awaitHeld();
    // Pages 10 to 17 are needed an hour apart, the other stream's between 15 and
    // 16. What follows a page is read with it, but only four at a time.
    constexpr std::int64_t kHour = 3600000;
    const auto now = rig.reader->now();
    rig.stream->want(10 * kPage, 8 * kPage,
                     {now, now, static_cast<double>(kPage) / static_cast<double>(kHour), true});
    other->want(20 * kPage, 1, {now, now + 5 * kHour + kHour / 2, 0, true});
    rig.log->gate(true);
    rig.await(10, 8);
    REQUIRE(rig.reader->waitFor([&] { return other->ready(20 * kPage, 1); }, kPatience));
    CHECK(rig.log->read() == std::vector<std::int64_t>{39, 10, 11, 12, 13, 14, 15, 20, 16, 17});
}

TEST_CASE("a request nobody repeats is dropped, and asked for again it is read") {
    DiskOptions options;
    options.threads = 1;
    options.keep = std::chrono::milliseconds(0);
    Rig rig(options);
    rig.log->gate(false);
    DiskPins pins;
    pins.hold(rig.stream, 0, 1);  // a pin's is never dropped
    rig.log->awaitHeld();
    rig.want(7);
    const auto asked = rig.reader->now();
    while (rig.reader->now() <= asked + 1) std::this_thread::yield();
    pins.hold(rig.stream, 9 * kPage, 1);
    rig.log->gate(true);
    rig.await(9);
    CHECK(rig.log->read() == std::vector<std::int64_t>{0, 9});
    // As an executor asks, block after block: a request may be too old again when the
    // disk thread gets to it.
    const auto until = std::chrono::steady_clock::now() + kPatience;
    while (!rig.has(7) && std::chrono::steady_clock::now() < until) {
        rig.want(7);
        std::this_thread::yield();
    }
    CHECK(rig.has(7));
}

TEST_CASE("audio that cannot be read is silent from then on and says why") {
    Rig rig;
    rig.bring(0);
    CHECK_FALSE(rig.stream->failed());
    CHECK_FALSE(rig.stream->failure());
    {
        std::lock_guard lock(rig.log->mutex);
        rig.log->fail = Error("test.gone", "the disk is gone");
    }
    rig.want(1);
    rig.await(1);  // nothing holds up for it
    CHECK(rig.stream->failed());
    REQUIRE(rig.stream->failure());
    CHECK(rig.stream->failure()->code == "test.gone");
    {
        const ReadSection reading(rig.reader.get());
        CHECK(rig.stream->run(0, kPage, Miss::Silence).data == nullptr);
        CHECK(rig.stream->run(0, kPage, Miss::Wait).data == nullptr);
        CHECK(rig.stream->run(0, 0, Miss::Silence).data != nullptr);  // what had come stays
    }
    CHECK(rig.reader->stats().gaps == 0);
    std::vector<float> to(kPage);
    float* const out[] = {to.data(), to.data()};
    const auto read = rig.stream->read(kPage, to.size(), out);
    REQUIRE_FALSE(read);
    CHECK(read.error().code == "test.gone");
}

TEST_CASE("nothing is read while files move, and what was open is told where they went") {
    Rig rig;
    rig.bring(0);
    rig.reader->pause();
    CHECK(rig.log->closed == 1);
    CHECK(rig.reader->stats().openFiles == 0);
    rig.want(1);
    CHECK_FALSE(rig.reader->waitFor([&] { return rig.has(1); }, std::chrono::milliseconds(20)));
    CHECK(rig.log->read() == std::vector<std::int64_t>{0});
    CHECK(rig.has(0));  // what is in memory plays on
    rig.reader->resume("/old", "/new");
    rig.await(1);
    REQUIRE(rig.log->moves.size() == 1);
    CHECK(rig.log->moves[0].first == "/old");
    CHECK(rig.log->moves[0].second == "/new");
}

TEST_CASE("only so many files stay open") {
    DiskOptions options;
    options.openFiles = 2;
    options.threads = 1;
    Rig rig(options);
    std::vector<std::shared_ptr<Log>> logs;
    std::vector<std::shared_ptr<DiskStream>> streams;
    for (int i = 0; i < 4; ++i) {
        logs.push_back(std::make_shared<Log>());
        streams.push_back(rig.make(logs.back(), kPage));
        const auto now = rig.reader->now();
        streams.back()->want(0, 1, {now, now, 0, true});
        rig.reader->wake();
        REQUIRE(rig.reader->waitFor([&] { return streams.back()->ready(0, 1); }, kPatience));
    }
    CHECK(rig.reader->stats().openFiles == 2);
    CHECK(logs[0]->closed == 1);
    CHECK(logs[1]->closed == 1);
    CHECK(logs[2]->closed == 0);
}

TEST_CASE("a stream may end while a page of it is being read") {
    Rig rig;
    rig.log->gate(false);
    rig.want(0, 3);
    rig.log->awaitHeld();
    rig.stream.reset();
    CHECK(rig.reader->stats().samples == 0);
    rig.log->gate(true);
    // The reader goes on with the next.
    const auto log = std::make_shared<Log>();
    const auto next = rig.make(log, 4 * kPage);
    std::vector<float> l(kPage), r(kPage);
    float* const out[] = {l.data(), r.data()};
    REQUIRE(next->read(0, l.size(), out));
    CHECK(l[9] == sampleAt(0, 9));
}

TEST_CASE("what plays beside the project leaves it a thread, however long it reads") {
    Rig rig(roomFor(20, 2));
    const auto slow = std::make_shared<Log>();
    slow->gate(false);
    const auto listen = [&] {
        return std::make_shared<DiskStream>(rig.reader, std::make_unique<Numbers>(slow, 2), 2,
                                            4 * kPage, true);
    };
    const auto one = listen(), two = listen();
    DiskPins pins;
    pins.hold(one, 0, kPage);
    pins.hold(two, 0, kPage);
    slow->awaitHeld();
    for (std::int64_t page = 0; page < 3; ++page) {
        rig.want(page);
        rig.await(page);
    }
    CHECK(slow->held() == 1);
    slow->gate(true);
    REQUIRE(rig.reader->waitFor([&] { return one->holds(0, kPage) && two->holds(0, kPage); },
                                kPatience));
}

TEST_CASE("a read that takes long ends when files are to move, and is made again after") {
    Rig rig;
    rig.log->gate(false);
    DiskPins pins;
    pins.hold(rig.stream, 0, kPage);
    rig.log->awaitHeld();
    rig.reader->pause();  // returns although the source would still be reading
    CHECK_FALSE(rig.stream->failed());
    rig.log->gate(true);
    rig.reader->resume({}, {});
    rig.await(0);
    CHECK(rig.stream->holds(0, kPage));

    // So does one that nobody waits for any more.
    rig.log->gate(false);
    pins.hold(rig.stream, kPage, kPage);
    rig.log->awaitHeld();
    pins.clear();
    rig.stream.reset();
    REQUIRE(rig.reader->waitFor([&] { return rig.log->held() == 0; }, kPatience));
}

TEST_CASE("each page is told to who listens for it") {
    Rig rig;
    std::atomic<int> pages{0};
    const auto id = rig.reader->onPage([&](bool read) { pages += read; });
    rig.bring(0, 3);
    rig.reader->removeOnPage(id);  // none is being told once it returns
    CHECK(pages == 3);
    rig.bring(5, 2);
    CHECK(pages == 3);
}

TEST_CASE("the process's reader is one while anybody uses it") {
    auto a = DiskReader::shared();
    CHECK(a == DiskReader::shared());
}

TEST_CASE("audio threads read what they asked for while pages come and go" *
          doctest::description("rt")) {
    // Every sample says where it belongs, so a page freed or filled under a
    // reader shows, here or under the sanitizers.
    DiskOptions options = roomFor(12, 3);
    options.keep = std::chrono::milliseconds(0);
    Rig rig(options, 200 * kPage + 31);
    const auto second = rig.make(std::make_shared<Log>(), 200 * kPage);
    std::atomic<bool> wrong{false};
    std::atomic<std::int64_t> read{0};
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < 3; ++t)
        threads.emplace_back([&, t] {
            std::minstd_rand random(t + 1);
            for (int block = 0; block < 4000; ++block) {
                const auto& stream = block % 3 ? rig.stream : second;
                const auto at = static_cast<std::int64_t>(random() % (198 * kPage));
                const auto now = rig.reader->now();
                if (stream->want(at, 300, {now, now, 0, false})) rig.reader->wake();
                const ReadSection reading(rig.reader.get());
                for (std::int64_t f = at; f < at + 300; ++f) {
                    const auto run = stream->run(static_cast<std::size_t>(f % 2), f, Miss::Silence);
                    if (!run.data) continue;
                    if (run.data[f - run.from] != sampleAt(static_cast<std::size_t>(f % 2), f))
                        wrong = true;
                    ++read;
                }
            }
        });
    // One that waits, among them.
    std::minstd_rand random(77);
    std::vector<float> l(700), r(700);
    float* const out[] = {l.data(), r.data()};
    for (int block = 0; block < 200; ++block) {
        const auto at = static_cast<std::int64_t>(random() % (199 * kPage));
        REQUIRE(rig.stream->read(at, l.size(), out));
        for (std::size_t i = 0; i < l.size(); ++i)
            if (at + static_cast<std::int64_t>(i) < rig.stream->frames() &&
                r[i] != sampleAt(1, at + static_cast<std::int64_t>(i)))
                wrong = true;
    }
    for (auto& thread : threads) thread.join();
    CHECK_FALSE(wrong);
    CHECK(read > 0);
}
