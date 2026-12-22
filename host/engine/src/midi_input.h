// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <array>
#include <memory>
#include <string>
#include "supple/base/result.h"
#include "supple/base/spsc.h"
#include "supple/engine/device_midi.h"
#include "time_sort.h"
namespace supple::engine::detail {
// Shared fixed-capacity period staging and block slicing for MIDI/sync inputs.
// Reuses `block_` as sort scratch during finalize() before any chunk() runs.
template <class Event, std::size_t Capacity>
class MidiPeriodBuffer {
  public:
    void clear() SUPPLE_RT {
        count_ = 0;
        next_ = 0;
        blockCount_ = 0;
    }
    bool push(const Event& event) SUPPLE_RT {
        if (count_ == Capacity) return false;
        period_[count_++] = event;
        return true;
    }
    void finalize() SUPPLE_RT {
        stableFrameSort(std::span<Event>(period_.data(), count_), std::span<Event>(block_));
        next_ = 0;
        blockCount_ = 0;
    }
    std::span<const Event> chunk(std::uint32_t offset, std::uint32_t frames) SUPPLE_RT {
        blockCount_ = 0;
        const std::uint64_t end = std::uint64_t(offset) + frames;
        while (next_ < count_ && period_[next_].frame < end) {
            auto event = period_[next_++];
            event.frame = event.frame > offset ? event.frame - offset : 0;
            block_[blockCount_++] = event;
        }
        return current();
    }
    void clearBlock() SUPPLE_RT { blockCount_ = 0; }
    std::span<const Event> current() const SUPPLE_RT { return {block_.data(), blockCount_}; }

  private:
    std::array<Event, Capacity> period_{}, block_{};
    std::size_t count_ = 0, next_ = 0, blockCount_ = 0;
};
inline constexpr std::size_t kMidiInputPorts = 16;
inline constexpr std::size_t kMidiQueueSize = 2048;
struct TimedMidi {
    double seconds = 0;  // source monotonic clock
    std::uint8_t bytes[3]{};
    std::uint8_t size = 0;
};
// A sync message (ADR-0071) with its source time.
struct TimedSync {
    double seconds = 0;
    std::array<std::uint8_t, 10> bytes{};
    std::uint8_t size = 0;
};
inline constexpr std::size_t kSyncQueueSize = 512;
// Fixed storage, allocated before any device opens. One OS producer per port;
// one audio consumer. Names are finalized before audio starts; OS producers
// use only their assigned queue index, so partial opens can compact the list.
class MidiInputBuffer {
  public:
    std::vector<std::string> names;
    std::vector<MidiInputWarning> warnings;
    // Startup only, after closing a failed source and before reusing its index.
    void discard(std::size_t port);
    // A channel message packed little-endian (status in the low byte). A
    // one-byte system real-time message or system common quarter frame /
    // song position goes to the sync messages instead.
    void push(std::size_t port, double seconds, std::uint32_t message) SUPPLE_RT;
    // A complete sync message (syncMidiSize() == size); others are drops.
    void pushSync(std::size_t port, double seconds, const std::uint8_t* bytes,
                  std::size_t size) SUPPLE_RT;
    void drop(std::uint64_t count = 1) SUPPLE_RT {
        dropped_.fetch_add(count, std::memory_order_relaxed);
    }
    std::uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }
    // Capture the preceding device period [end - frames/rate, end]. Late and
    // future timestamps clamp to its endpoints. Snapshot each ring once so a
    // busy producer cannot extend the callback's work indefinitely.
    void collect(double end, double rate, std::uint32_t frames) SUPPLE_RT;
    std::span<const MidiInputEvent> chunk(std::uint32_t offset, std::uint32_t frames) SUPPLE_RT;
    // The sync messages collect() took, for one block, as chunk().
    std::span<const SyncMidiEvent> syncChunk(std::uint32_t offset, std::uint32_t frames) SUPPLE_RT;

  private:
    void collectSync(double end, double rate, std::uint32_t frames) SUPPLE_RT;
    std::array<SpscRing<TimedMidi, kMidiQueueSize>, kMidiInputPorts> queues_;
    std::array<SpscRing<TimedSync, kSyncQueueSize>, kMidiInputPorts> syncQueues_;
    std::atomic<std::uint64_t> dropped_{0};
    MidiPeriodBuffer<MidiInputEvent, kMaxMidiInputEvents> midi_;
    MidiPeriodBuffer<SyncMidiEvent, kMaxSyncMidiEvents> sync_;
};
class MidiSource {
  public:
    virtual ~MidiSource() = default;
    // Best-effort per input; skipped devices go in buffer.warnings. Any source-
    // wide error is nonfatal to audio. stop joins callbacks before buffer destruction.
    virtual Status start(MidiInputBuffer&) = 0;
    virtual void stop() = 0;
    virtual double now() const SUPPLE_RT = 0;
    // Monitor only. Topology changes are advisory; keep servicing opened inputs.
    virtual bool changed() = 0;
};
std::unique_ptr<MidiSource> nativeMidiSource();
// WinMM's 32-bit milliseconds since start wrap after 49.7 days. QPC elapsed
// selects the nearest wrap epoch, without mutable state in the MIDI callback.
double winMidiSeconds(std::uint32_t milliseconds, double anchor, double now) SUPPLE_RT;
}  // namespace supple::engine::detail
