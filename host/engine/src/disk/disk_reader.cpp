// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "disk/disk_reader.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <limits>
#include <new>

#include "supple/base/thread.h"

namespace supple::engine::detail {

// What a stream shares with the disk threads, which may still be reading a page
// of it when the last plan that played it is gone.
struct StreamPages {
    std::unique_ptr<PageSlot[]> slots;
    std::size_t count = 0, channels = 0;
    std::int64_t frames = 0;
    std::unique_ptr<PageSource> source;  // the thread that set `busy`
    std::atomic<bool> failed{false};
    // Under the reader's mutex.
    std::optional<Error> failure;
    bool busy = false, stopped = false, removed = false;
    bool aside = false;  // set once

    ~StreamPages() {
        for (std::size_t i = 0; i < count; ++i)
            delete[] slots[i].data.load(std::memory_order_acquire);
    }
    std::size_t pageOf(const PageSlot& slot) const {
        return static_cast<std::size_t>(&slot - slots.get());
    }
};

// --- What executors call ---------------------------------------------------------------------

// A page goes in three steps: its slot loses it, both sides of `inside_` are
// seen empty (passTime), it is freed. A reader that entered before the first
// step is counted on one of the sides; one that enters after it finds the slot
// empty, since the slot is emptied before the counts are read and the counts are
// raised before a slot is, all in one total order.
std::uint32_t DiskReader::enter() SUPPLE_RT {
    const std::uint32_t side = side_.load();
    inside_[side].fetch_add(1);
    return side;
}

void DiskReader::leave(std::uint32_t side) SUPPLE_RT {
    inside_[side].fetch_sub(1, std::memory_order_release);
}

std::int64_t DiskReader::now() const SUPPLE_RT {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                 start_)
        .count();
}

void DiskReader::push(PageSlot& slot) SUPPLE_RT {
    PageSlot* head = requests_.load(std::memory_order_relaxed);
    do slot.next = head;
    while (!requests_.compare_exchange_weak(head, &slot, std::memory_order_release,
                                            std::memory_order_relaxed));
}

void DiskReader::wake() SUPPLE_RT {
    for (const auto& thread : threads_) {
        thread->event.fetch_add(1, std::memory_order_release);
        rt::wake(thread->event);
    }
}

std::pair<std::size_t, std::size_t> DiskStream::pagesOf(std::int64_t first,
                                                        std::int64_t count) const SUPPLE_RT {
    const std::int64_t from = std::max<std::int64_t>(first, 0);
    const std::int64_t to = std::min(first + count, frames_);
    if (from >= to) return {0, 0};
    const std::int64_t page = reader_->pageFrames();
    return {static_cast<std::size_t>(from / page), static_cast<std::size_t>((to - 1) / page) + 1};
}

DiskStream::Run DiskStream::run(std::size_t channel, std::int64_t frame,
                                Miss miss) const SUPPLE_RT {
    assert(frame >= 0 && frame < frames_);
    const std::int64_t page = reader_->pageFrames();
    const std::int64_t index = frame / page;
    PageSlot& slot = pages_->slots[static_cast<std::size_t>(index)];
    Run run{nullptr, index * page, std::min((index + 1) * page, frames_)};
    const float* data = slot.data.load();
    if (!data && slot.state.load(std::memory_order_acquire) != PageSlot::Failed) {
        if (miss == Miss::Wait)
            data = reader_->await(slot);
        else
            reader_->gaps_.fetch_add(1, std::memory_order_relaxed);
    }
    if (data) run.data = data + channel * static_cast<std::size_t>(page);
    return run;
}

bool DiskStream::want(std::int64_t first, std::int64_t count, const Want& by) const SUPPLE_RT {
    const auto [from, to] = pagesOf(first, count);
    const std::int64_t page = reader_->pageFrames();
    const std::int64_t kept = by.keep ? by.now + reader_->options_.keep.count() : 0;
    bool asked = false;
    for (std::size_t i = from; i < to; ++i) {
        PageSlot& slot = pages_->slots[i];
        slot.touched.store(by.now, std::memory_order_relaxed);
        if (kept > slot.kept.load(std::memory_order_relaxed))
            slot.kept.store(kept, std::memory_order_relaxed);
        const std::int64_t after =
            std::max<std::int64_t>(0, static_cast<std::int64_t>(i) * page - first);
        const std::int64_t due =
            by.perMs > 0 ? by.due + static_cast<std::int64_t>(static_cast<double>(after) / by.perMs)
                         : by.due;
        std::uint8_t state = slot.state.load(std::memory_order_acquire);
        if (state == PageSlot::Empty) {
            if (slot.state.compare_exchange_strong(state, PageSlot::Wanted,
                                                   std::memory_order_acq_rel)) {
                slot.due.store(due, std::memory_order_relaxed);
                reader_->push(slot);
                asked = true;
                continue;
            }
        }
        if (state == PageSlot::Wanted && due < slot.due.load(std::memory_order_relaxed))
            slot.due.store(due, std::memory_order_relaxed);
    }
    return asked;
}

bool DiskStream::ready(std::int64_t first, std::int64_t count) const SUPPLE_RT {
    const auto [from, to] = pagesOf(first, count);
    for (std::size_t i = from; i < to; ++i) {
        const PageSlot& slot = pages_->slots[i];
        if (!slot.data.load(std::memory_order_acquire) &&
            slot.state.load(std::memory_order_acquire) != PageSlot::Failed)
            return false;
    }
    return true;
}

bool DiskStream::holds(std::int64_t first, std::int64_t count) const SUPPLE_RT {
    const auto [from, to] = pagesOf(first, count);
    for (std::size_t i = from; i < to; ++i)
        if (!pages_->slots[i].data.load(std::memory_order_acquire)) return false;
    return true;
}

bool DiskStream::failed() const SUPPLE_RT { return pages_->failed.load(std::memory_order_acquire); }

// --- Streams and pins --------------------------------------------------------------------------

DiskStream::DiskStream(std::shared_ptr<DiskReader> reader, std::unique_ptr<PageSource> source,
                       std::size_t channels, std::int64_t frames, bool aside)
    : reader_(std::move(reader)),
      pages_(std::make_shared<StreamPages>()),
      channels_(channels),
      frames_(frames) {
    const std::int64_t page = reader_->pageFrames();
    pages_->count = static_cast<std::size_t>((frames + page - 1) / page);
    pages_->slots = std::make_unique<PageSlot[]>(pages_->count);
    for (std::size_t i = 0; i < pages_->count; ++i) pages_->slots[i].owner = pages_.get();
    pages_->channels = channels;
    pages_->frames = frames;
    pages_->source = std::move(source);
    pages_->aside = aside;
    std::lock_guard lock(reader_->mutex_);
    reader_->streams_.push_back(pages_);
}

DiskStream::~DiskStream() { reader_->remove(pages_); }

std::optional<Error> DiskStream::failure() const {
    std::lock_guard lock(reader_->mutex_);
    return pages_->failure;
}

Status DiskStream::read(std::int64_t first, std::size_t count, float* const* out) const {
    const std::int64_t end = first + static_cast<std::int64_t>(count);
    for (std::int64_t at = first; at < end;) {
        const auto put = static_cast<std::size_t>(at - first);
        if (at < 0 || at >= frames_) {
            const std::int64_t to = at < 0 ? std::min<std::int64_t>(end, 0) : end;
            for (std::size_t c = 0; c < channels_; ++c) std::fill_n(out[c] + put, to - at, 0.f);
            at = to;
            continue;
        }
        ReadSection section(reader_.get());
        std::int64_t to = at;
        for (std::size_t c = 0; c < channels_; ++c) {
            const Run run = this->run(c, at, Miss::Wait);
            to = std::min(end, run.to);
            if (!run.data) return *failure();
            std::copy(run.data + (at - run.from), run.data + (to - run.from), out[c] + put);
        }
        if (channels_ == 0) break;
        at = to;
    }
    return okStatus();
}

DiskPins& DiskPins::operator=(DiskPins&& other) noexcept {
    if (this != &other) {
        clear();
        held_ = std::move(other.held_);
    }
    return *this;
}

void DiskPins::hold(const std::shared_ptr<DiskStream>& stream, std::int64_t first,
                    std::int64_t count) {
    const auto [from, to] = stream->pagesOf(first, count);
    if (from == to) return;
    held_.push_back({stream, from, to});
    DiskReader& reader = *stream->reader_;
    std::lock_guard lock(reader.mutex_);
    for (std::size_t i = from; i < to; ++i) {
        ++stream->pages_->slots[i].pins;
        reader.request(stream->pages_->slots[i], reader.now());
    }
    reader.wake();
}

void DiskPins::clear() {
    for (const Held& held : held_) {
        std::lock_guard lock(held.stream->reader_->mutex_);
        for (std::size_t i = held.first; i < held.last; ++i) --held.stream->pages_->slots[i].pins;
    }
    held_.clear();
}

// --- The reader --------------------------------------------------------------------------------

DiskReader::DiskReader(DiskOptions options) : options_(std::move(options)) {
    assert(std::has_single_bit(static_cast<std::uint64_t>(options_.pageFrames)));
    shift_ = std::countr_zero(static_cast<std::uint64_t>(options_.pageFrames));
    for (unsigned i = 0; i < std::max(1u, options_.threads); ++i)
        threads_.push_back(std::make_unique<Thread>());
    for (const auto& thread : threads_)
        thread->thread = std::thread([this, &self = *thread] { run(self); });
}

DiskReader::~DiskReader() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake();
    for (const auto& thread : threads_) thread->thread.join();
}

std::shared_ptr<DiskReader> DiskReader::shared() {
    static std::mutex mutex;
    static std::weak_ptr<DiskReader> current;
    std::lock_guard lock(mutex);
    auto reader = current.lock();
    if (!reader) current = reader = std::make_shared<DiskReader>();
    return reader;
}

DiskReader::Stats DiskReader::stats() const {
    std::lock_guard lock(mutex_);
    Stats stats;
    stats.pagesRead = pagesRead_;
    stats.gaps = gaps_.load(std::memory_order_relaxed);
    for (const Retired& page : retired_) stats.retired += page.samples;
    stats.samples = held_ + stats.retired;
    stats.openFiles = open_.size();
    stats.waiting = pending_.size() + static_cast<std::size_t>(busy_);
    // New requests are only taken off with the mutex held.
    for (const PageSlot* slot = requests_.load(std::memory_order_acquire); slot; slot = slot->next)
        ++stats.waiting;
    return stats;
}

std::uint64_t DiskReader::onPage(std::function<void(bool read)> call) {
    std::lock_guard lock(mutex_);
    listeners_.emplace_back(nextListener_, std::move(call));
    return nextListener_++;
}

void DiskReader::removeOnPage(std::uint64_t id) {
    std::lock_guard lock(mutex_);
    std::erase_if(listeners_, [&](const auto& listener) { return listener.first == id; });
}

bool DiskReader::waitFor(const std::function<bool()>& done, std::chrono::milliseconds most) {
    std::unique_lock lock(mutex_);
    return changed_.wait_for(lock, most, done);
}

void DiskReader::pause() {
    std::unique_lock lock(mutex_);
    ++paused_;
    for (const auto& stream : streams_)
        if (stream->busy) stream->source->stop(stream->stopped = true);
    changed_.wait(lock, [&] { return busy_ == 0; });
    for (const auto& stream : streams_) stream->source->close();
    open_.clear();
}

void DiskReader::resume(const std::filesystem::path& from, const std::filesystem::path& to) {
    {
        std::lock_guard lock(mutex_);
        for (const auto& stream : streams_) stream->source->moved(from, to);
        --paused_;
    }
    wake();
}

// Asks for a page from a thread that may lock.
void DiskReader::request(PageSlot& slot, std::int64_t due) {
    slot.touched.store(now(), std::memory_order_relaxed);
    std::uint8_t state = PageSlot::Empty;
    if (slot.state.compare_exchange_strong(state, PageSlot::Wanted, std::memory_order_acq_rel)) {
        slot.due.store(due, std::memory_order_relaxed);
        pending_.push_back(&slot);
    } else if (state == PageSlot::Wanted && due < slot.due.load(std::memory_order_relaxed)) {
        slot.due.store(due, std::memory_order_relaxed);
    }
}

const float* DiskReader::await(PageSlot& slot) {
    // Only a render that is not real time, and the main thread, come here
    // (Miss::Wait).
    const rt::ScopedSanctionedSyscall waits;
    std::unique_lock lock(mutex_);
    ++slot.pins;  // so that it is still there when this thread wakes up
    request(slot, INT64_MIN);
    wake();
    const float* data = nullptr;
    changed_.wait(lock, [&] {
        data = slot.data.load();
        return data || slot.state.load(std::memory_order_acquire) == PageSlot::Failed;
    });
    --slot.pins;
    return data;
}

void DiskReader::remove(const std::shared_ptr<StreamPages>& pages) {
    // Its last user is gone, so nobody reads its pages or asks for more.
    std::lock_guard lock(mutex_);
    collect();
    pages->removed = true;
    if (pages->busy) pages->source->stop(true);
    const auto its = [&](const PageSlot* slot) { return slot->owner == pages.get(); };
    std::erase_if(pending_, its);
    std::erase_if(resident_, [&](const PageSlot* slot) {
        if (!its(slot)) return false;
        held_ -= pages->channels << shift_;
        return true;
    });
    std::erase(streams_, pages);
    std::erase_if(open_, [&](const auto& open) { return open.lock() == pages; });
}

// --- The disk threads ----------------------------------------------------------------------------

void DiskReader::collect() {
    for (PageSlot* slot = requests_.exchange(nullptr, std::memory_order_acquire); slot;) {
        PageSlot* const next = slot->next;
        pending_.push_back(slot);
        slot = next;
    }
}

// The page to read now: `next`, which follows the one just read, if it is
// wanted too (a disk that has to move its head reads a run faster), else the one
// due first. Of those already late, the one asked for last: after a seek that is
// where the listener is. A stream is read by one thread at a time, and those beside
// the project by all but one: looking for a place in a long file can take a while.
PageSlot* DiskReader::pick(const PageSlot* next) {
    const std::int64_t now = this->now(), old = now - options_.keep.count();
    std::erase_if(pending_, [&](PageSlot* slot) {
        if (slot->pins > 0 || slot->touched.load(std::memory_order_relaxed) >= old) return false;
        slot->state.store(PageSlot::Empty, std::memory_order_release);
        return true;
    });
    const auto before = [&](const PageSlot& a, const PageSlot& b) {
        const std::int64_t dueA = std::max(a.due.load(std::memory_order_relaxed), now);
        const std::int64_t dueB = std::max(b.due.load(std::memory_order_relaxed), now);
        return dueA != dueB ? dueA < dueB
                            : a.touched.load(std::memory_order_relaxed) >
                                  b.touched.load(std::memory_order_relaxed);
    };
    const auto aside = std::ranges::count_if(
        streams_, [](const auto& stream) { return stream->aside && stream->busy; });
    const bool full = aside > 0 && static_cast<std::size_t>(aside) + 1 >= threads_.size();
    auto best = pending_.end();
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if ((*it)->owner->busy || (full && (*it)->owner->aside)) continue;
        if (*it == next) {
            best = it;
            break;
        }
        if (best == pending_.end() || before(**it, **best)) best = it;
    }
    if (best == pending_.end()) return nullptr;
    PageSlot* const slot = *best;
    *best = pending_.back();
    pending_.pop_back();
    return slot;
}

// Frees what no reader can still see.
void DiskReader::passTime() {
    for (int step = 0; step < 2 && !retired_.empty(); ++step) {
        const std::uint32_t side = side_.load();
        if (inside_[side ^ 1].load() != 0) break;
        side_.store(side ^ 1);
        ++era_;
    }
    std::erase_if(retired_, [&](const Retired& page) { return era_ >= page.at + 2; });
}

bool DiskReader::evict(const PageSlot& but) {
    const std::int64_t now = this->now();
    auto oldest = resident_.end();
    std::int64_t touched = 0;
    for (auto it = resident_.begin(); it != resident_.end(); ++it) {
        if (*it == &but || (*it)->pins > 0) continue;
        if ((*it)->kept.load(std::memory_order_relaxed) > now) continue;
        const std::int64_t at = (*it)->touched.load(std::memory_order_relaxed);
        if (oldest == resident_.end() || at < touched) {
            oldest = it;
            touched = at;
        }
    }
    if (oldest == resident_.end()) return false;
    PageSlot& slot = **oldest;
    const std::size_t samples = slot.owner->channels << shift_;
    retired_.push_back(
        {std::unique_ptr<const float[]>(slot.data.exchange(nullptr)), samples, era_});
    slot.state.store(PageSlot::Empty, std::memory_order_release);
    held_ -= samples;
    *oldest = resident_.back();
    resident_.pop_back();
    return true;
}

void DiskReader::install(PageSlot& slot, std::unique_ptr<float[]> data, std::size_t samples) {
    held_ += samples;
    ++pagesRead_;
    resident_.push_back(&slot);
    slot.data.store(data.release());
    slot.state.store(PageSlot::Ready, std::memory_order_release);
    while (held_ > options_.budget && evict(slot)) {
    }
}

void DiskReader::run(Thread& self) {
    nameThread("disk-reader");
    // A run of pages of one stream, before another's that is due sooner.
    constexpr int kRun = 4;
    int inRun = 0;
    const PageSlot* next = nullptr;
    std::unique_lock lock(mutex_);
    for (;;) {
        const std::uint32_t seen = self.event.load(std::memory_order_acquire);
        if (stop_) return;
        collect();
        passTime();
        PageSlot* const slot = paused_ ? nullptr : pick(inRun < kRun ? next : nullptr);
        if (!slot) {
            next = nullptr;
            lock.unlock();
            rt::wait(self.event, seen);
            lock.lock();
            continue;
        }
        const auto stream = [&] {
            for (const auto& s : streams_)
                if (s.get() == slot->owner) return s;
            return std::shared_ptr<StreamPages>();
        }();
        assert(stream);
        inRun = slot == next ? inRun + 1 : 0;
        stream->busy = true;
        stream->source->stop(stream->stopped = false);
        ++busy_;
        // Its files count as open from here, and the ones unused for longest are
        // closed for it.
        std::erase_if(open_, [&](const auto& open) {
            const auto s = open.lock();
            return !s || s == stream;
        });
        std::vector<std::shared_ptr<StreamPages>> closing;
        for (auto it = open_.begin(); it != open_.end() && open_.size() >= options_.openFiles;) {
            auto other = it->lock();
            if (other->busy) {
                ++it;
                continue;
            }
            other->busy = true;
            closing.push_back(std::move(other));
            it = open_.erase(it);
        }
        open_.push_back(stream);
        lock.unlock();

        for (const auto& other : closing) other->source->close();
        if (options_.beforeRead) options_.beforeRead();
        const std::size_t page = stream->pageOf(*slot);
        const std::int64_t first = static_cast<std::int64_t>(page) << shift_;
        const auto count = static_cast<std::size_t>(std::min(stream->frames - first, pageFrames()));
        const std::size_t samples = stream->channels << shift_;
        std::unique_ptr<float[]> data(new (std::nothrow) float[samples]);
        Status read = okStatus();
        if (data) {
            std::vector<float*> out(stream->channels);
            for (std::size_t c = 0; c < out.size(); ++c) {
                out[c] = data.get() + (c << shift_);
                std::fill(out[c] + count, out[c] + pageFrames(), 0.f);
            }
            read = stream->source->read(first, count, out.data());
        } else {
            read = Error("media.memory", "there is no memory for the audio being played", {},
                         "close other programs, then play again");
        }

        lock.lock();
        for (const auto& other : closing) other->busy = false;
        stream->busy = false;
        --busy_;
        next = nullptr;
        if (!stream->removed) {
            if (read) {
                install(*slot, std::move(data), samples);
                if (page + 1 < stream->count) next = slot + 1;
            } else if (stream->stopped) {
                pending_.push_back(slot);  // for after the pause
            } else {
                if (!stream->failure) stream->failure = read.error();
                slot->state.store(PageSlot::Failed, std::memory_order_release);
                stream->failed.store(true, std::memory_order_release);
            }
        }
        changed_.notify_all();
        for (const auto& listener : listeners_) listener.second(read.ok());
    }
}

}  // namespace supple::engine::detail
