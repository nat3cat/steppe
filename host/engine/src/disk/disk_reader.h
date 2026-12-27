// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Long audio read from the disk while it plays (docs/specs/disk-audio.md): the
// pages of it that are in memory, and the threads that read them.
//
// An executor says ahead of time what it will play (DiskStream::want), asks
// before a block whether that has come (ready), and reads it inside a
// ReadSection. It never waits, and no page it can see goes away under it. A
// render that is not real time waits for what is missing instead.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "supple/base/result.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Where a stream's frames come from. Used by one of the reader's threads at a
// time.
class PageSource {
  public:
    virtual ~PageSource() = default;
    // Frames [first, first + count) of the stream, one pointer per channel.
    virtual Status read(std::int64_t first, std::size_t count, float* const* out) = 0;
    // Any thread. While it is set, a read that takes long ends early with an error, and
    // finds its place again when it is asked for next.
    virtual void stop(bool /*now*/) {}
    // Lets go of its files. The next read opens them again.
    virtual void close() {}
    // The files under `from` are now under `to`. Only after close().
    virtual void moved(const std::filesystem::path& /*from*/, const std::filesystem::path& /*to*/) {
    }
};

// What reading a page that is not in memory does: gives silence and counts a
// gap (an executor), or waits for the page (a render that is not real time, and
// the main thread).
enum class Miss : std::uint8_t { Silence, Wait };

class DiskReader;
struct StreamPages;

// One page of a stream. Its samples are planar, every channel a whole page
// apart.
struct PageSlot {
    enum State : std::uint8_t { Empty, Wanted, Ready, Failed };
    std::atomic<const float*> data{nullptr};
    std::atomic<std::uint8_t> state{Empty};
    // On DiskReader::now(): when it was last wanted, until when it stays at
    // least, and when a wanted one is needed.
    std::atomic<std::int64_t> touched{0}, kept{0}, due{0};
    PageSlot* next = nullptr;      // in the reader's list of new requests
    StreamPages* owner = nullptr;  // set once
    std::uint32_t pins = 0;        // under the reader's mutex
};

// Audio of a known length whose pages come and go.
class DiskStream {
  public:
    // `aside`: it plays beside the project, whose streams it always leaves one of
    // the reader's threads.
    DiskStream(std::shared_ptr<DiskReader> reader, std::unique_ptr<PageSource> source,
               std::size_t channels, std::int64_t frames, bool aside = false);
    ~DiskStream();
    DiskStream(const DiskStream&) = delete;
    DiskStream& operator=(const DiskStream&) = delete;

    std::size_t channels() const SUPPLE_RT { return channels_; }
    std::int64_t frames() const SUPPLE_RT { return frames_; }
    const std::shared_ptr<DiskReader>& reader() const { return reader_; }

    // The samples of one channel that lie together around a frame: frame f, for
    // from <= f < to, is data[f - from]. Without data they are silent.
    struct Run {
        const float* data = nullptr;
        std::int64_t from = 0, to = 0;
    };
    // `frame` lies in the stream. Inside a ReadSection, and the samples stay
    // valid as long as that does.
    Run run(std::size_t channel, std::int64_t frame, Miss miss) const SUPPLE_RT;

    // Asks for frames [first, first + count); what lies outside the stream is
    // left out. True when something was asked for, which DiskReader::wake() then
    // starts.
    struct Want {
        std::int64_t now = 0;  // DiskReader::now()
        std::int64_t due = 0;  // when the first of them is needed,
        double perMs = 0;      // and how many more each millisecond after (0: all at once)
        bool keep = true;      // whether they stay for DiskOptions::keep, over the budget too
    };
    bool want(std::int64_t first, std::int64_t count, const Want& by) const SUPPLE_RT;
    // Whether those frames can be read now without a gap. A page that could not be
    // read counts, as it never comes: holds() is false for it.
    bool ready(std::int64_t first, std::int64_t count) const SUPPLE_RT;
    bool holds(std::int64_t first, std::int64_t count) const SUPPLE_RT;

    // Copies frames [first, first + count), silent outside the stream. Waits.
    Status read(std::int64_t first, std::size_t count, float* const* out) const;

    // Why reading it failed: from then on what could not be read is silent.
    bool failed() const SUPPLE_RT;
    std::optional<Error> failure() const;

  private:
    friend class DiskPins;
    // The stream's pages that hold those frames: [first, last).
    std::pair<std::size_t, std::size_t> pagesOf(std::int64_t first,
                                                std::int64_t count) const SUPPLE_RT;
    std::shared_ptr<DiskReader> reader_;
    std::shared_ptr<StreamPages> pages_;
    std::size_t channels_;
    std::int64_t frames_;
};

// Keeps pages in memory while it lives: what may be played without warning, as a
// clip's start is. Not for audio threads.
class DiskPins {
  public:
    DiskPins() = default;
    DiskPins(DiskPins&&) noexcept = default;
    DiskPins& operator=(DiskPins&& other) noexcept;
    ~DiskPins() { clear(); }
    void hold(const std::shared_ptr<DiskStream>& stream, std::int64_t first, std::int64_t count);
    void clear();
    bool empty() const { return held_.empty(); }

  private:
    struct Held {
        std::shared_ptr<DiskStream> stream;
        std::size_t first = 0, last = 0;
    };
    std::vector<Held> held_;
};

struct DiskOptions {
    // A power of two. At 48 kHz a page is a third of a second.
    std::int64_t pageFrames = 16384;
    // What the pages may hold, in samples, before the one unused for longest
    // makes room for the next. Pages wanted to be kept stay for `keep` all the
    // same, and a request nobody has repeated for that long is dropped.
    std::size_t budget = std::size_t{1} << 26;
    std::chrono::milliseconds keep{1000};
    unsigned threads = 2;
    std::size_t openFiles = 64;
    // Tests: called on a disk thread before it reads a page, and whether an
    // executor waits for a block's pages instead of holding (streamsReady), as
    // one whose device is run by hand has to.
    std::function<void()> beforeRead;
    bool patient = false;
};

class DiskReader {
  public:
    explicit DiskReader(DiskOptions options = {});
    ~DiskReader();
    DiskReader(const DiskReader&) = delete;
    DiskReader& operator=(const DiskReader&) = delete;
    // The process's own: its pages and threads are shared by whatever plays or
    // renders, and end with the last user.
    static std::shared_ptr<DiskReader> shared();

    std::int64_t pageFrames() const SUPPLE_RT { return std::int64_t{1} << shift_; }
    bool patient() const SUPPLE_RT { return options_.patient; }
    // Milliseconds since it started, for want().
    std::int64_t now() const SUPPLE_RT;
    // Starts reading what was asked for.
    void wake() SUPPLE_RT;

    // Not for audio threads: waits until `done`, asked again after every page and
    // with the reader locked (it may ask for pages), or for `most`.
    bool waitFor(const std::function<bool()>& done, std::chrono::milliseconds most);

    // Around moving files it may have open: pause() returns once it has let go
    // of all of them, and nothing is read until resume(), which takes note of
    // where they went.
    void pause();
    void resume(const std::filesystem::path& from, const std::filesystem::path& to);

    // Called on a disk thread after each page, with the reader locked, with
    // whether the page could be read: it may only wake somebody.
    std::uint64_t onPage(std::function<void(bool read)> call);
    void removeOnPage(std::uint64_t id);

    struct Stats {
        std::uint64_t pagesRead = 0;
        std::uint64_t gaps = 0;   // reads that found no page (Miss::Silence)
        std::size_t samples = 0;  // in memory
        std::size_t retired = 0;  // of them, no longer readable and not yet freed
        std::size_t openFiles = 0;
        std::size_t waiting = 0;  // pages asked for and not here yet
    };
    Stats stats() const;

  private:
    friend class DiskStream;
    friend class DiskPins;
    friend class ReadSection;
    struct Thread {
        std::atomic<std::uint32_t> event{0};
        std::thread thread;
    };
    struct Retired {
        std::unique_ptr<const float[]> data;
        std::size_t samples = 0;
        std::uint64_t at = 0;
    };

    std::uint32_t enter() SUPPLE_RT;
    void leave(std::uint32_t side) SUPPLE_RT;
    void push(PageSlot& slot) SUPPLE_RT;
    const float* await(PageSlot& slot);

    void run(Thread& self);
    // With mutex_ held.
    void collect();
    PageSlot* pick(const PageSlot* next);
    void install(PageSlot& slot, std::unique_ptr<float[]> data, std::size_t samples);
    bool evict(const PageSlot& but);
    void passTime();
    void request(PageSlot& slot, std::int64_t due);
    void remove(const std::shared_ptr<StreamPages>& pages);

    const DiskOptions options_;
    int shift_ = 0;
    const std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    std::atomic<PageSlot*> requests_{nullptr};
    std::atomic<std::uint64_t> gaps_{0};
    // Who is reading pages: a page taken out of reach is freed once both sides
    // have been seen empty since.
    std::array<std::atomic<std::uint32_t>, 2> inside_{};
    std::atomic<std::uint32_t> side_{0};

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::shared_ptr<StreamPages>> streams_;
    std::vector<PageSlot*> pending_, resident_;
    std::vector<Retired> retired_;
    std::vector<std::weak_ptr<StreamPages>> open_;  // whose files are open, oldest use first
    std::vector<std::pair<std::uint64_t, std::function<void(bool read)>>> listeners_;
    std::uint64_t era_ = 0, nextListener_ = 1, pagesRead_ = 0;
    std::size_t held_ = 0;
    int paused_ = 0, busy_ = 0;
    bool stop_ = false;
    std::vector<std::unique_ptr<Thread>> threads_;
};

// A stretch of an audio thread's work that reads pages, a block long at most in
// real time. Null: nothing to read.
class ReadSection {
  public:
    explicit ReadSection(DiskReader* reader) SUPPLE_RT : reader_(reader) {
        if (reader_) side_ = reader_->enter();
    }
    ~ReadSection() SUPPLE_RT {
        if (reader_) reader_->leave(side_);
    }
    ReadSection(const ReadSection&) = delete;
    ReadSection& operator=(const ReadSection&) = delete;

  private:
    DiskReader* reader_;
    std::uint32_t side_ = 0;
};

}  // namespace supple::engine::detail
