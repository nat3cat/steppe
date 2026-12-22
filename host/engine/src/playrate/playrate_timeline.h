// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include "playrate/playrate_dsp.h"
#include "supple/base/spsc.h"
#include "supple/model/env_shape.h"

namespace supple::engine::detail {

// Live knob moves (Engine::Impl::applyScalarRate): the longest linear ramp, and the
// low-pass that joins ramps into one smooth glide, in frames at `sampleRate`.
inline std::uint32_t scalarRampFrames(double sampleRate) {
    return static_cast<std::uint32_t>(std::lround(0.3 * sampleRate));
}
inline std::uint32_t scalarSmoothingFrames(double sampleRate) {
    return static_cast<std::uint32_t>(std::lround(0.15 * sampleRate));
}

struct ScalarRateEdit {
    std::int64_t device = 0;
    double rate = 1;
    std::uint64_t sequence = 0;
    std::uint32_t rampFrames = 0, smoothing = 0;  // PlayrateClock::setRate's
};

// The first 64-frame boundary at or after `frame`, negative frames included.
inline std::int64_t ceil64(std::int64_t frame) SUPPLE_RT {
    return static_cast<std::int64_t>((static_cast<std::uint64_t>(frame) + 63) & ~std::uint64_t{63});
}

// A plan's scalar edits from the control thread to its two timelines (index
// 0 the renderer class's, 1 the live class's). Main can stall anywhere between
// reading the frontier for an edit and committing it, while executors play
// on; the edit then resolves, once, past every frame played without it,
// instead of arriving late (which costs a recovery seek).
//   - An advancing PlayrateTimeline::ensure() reserves its window's end, then
//     snapshots committed(); the window applies only edits that snapshot
//     covers.
//   - The producer opens the edit's slot once both queues have room (so the
//     slot's previous edit, `sequence - kSlots`, has left both), pushes its
//     proposal to both queues, then commits.
//   - The producer just after committing, or the first reader to meet the
//     edit, resolves it: unresolved -> ceil64(max(proposal, reservations)) by
//     one strong compare-exchange. Everyone plays the winner.
// All seq_cst: a window's reservation either precedes the commit in the
// single total order, so every resolver (which reads reservations after the
// commit) sees it, or that window's snapshot covers the commit.
class ScalarPublication {
  public:
    static constexpr std::size_t kSlots = 1024;  // the timelines' queue capacity
    static constexpr std::int64_t kUnresolved = std::numeric_limits<std::int64_t>::min();
    static constexpr std::size_t kTimelines = 2;
    static constexpr std::size_t kProducer = kTimelines;  // resolve(): skip no reservation
    static_assert(std::atomic<std::int64_t>::is_always_lock_free &&
                  std::atomic<std::uint64_t>::is_always_lock_free);
    ScalarPublication() {
        for (auto& frame : frames_) frame.store(kUnresolved, std::memory_order_relaxed);
    }
    std::uint64_t committed() const SUPPLE_RT { return committed_.load(std::memory_order_seq_cst); }
    // Control thread, sequences 1, 2, ... in order.
    void open(std::uint64_t sequence) SUPPLE_RT {
        frames_[sequence & (kSlots - 1)].store(kUnresolved, std::memory_order_seq_cst);
    }
    void commit(std::uint64_t sequence) SUPPLE_RT {
        committed_.store(sequence, std::memory_order_seq_cst);
    }
    // `timeline` may already have advanced through end - 1.
    void reserve(std::size_t timeline, std::int64_t end) SUPPLE_RT {
        reserved_[timeline].value.store(end, std::memory_order_seq_cst);
    }
    std::int64_t reserved(std::size_t timeline) const SUPPLE_RT {
        return reserved_[timeline].value.load(std::memory_order_seq_cst);
    }
    // A committed edit's placement, resolving it on first use. A reader
    // passes its own index and a proposal already at or after its next
    // frame: it has played nothing past that, and its current window, whose
    // snapshot covers the edit, need not wait.
    std::int64_t resolve(std::uint64_t sequence, std::int64_t proposal,
                         std::size_t reader = kProducer) SUPPLE_RT {
        auto& slot = frames_[sequence & (kSlots - 1)];
        auto winner = slot.load(std::memory_order_seq_cst);
        if (winner != kUnresolved) return winner;
        for (std::size_t timeline = 0; timeline < kTimelines; ++timeline)
            if (timeline != reader) proposal = std::max(proposal, reserved(timeline));
        const auto at = ceil64(proposal);
        return slot.compare_exchange_strong(winner, at, std::memory_order_seq_cst) ? at : winner;
    }
    // Control thread only: the latest placement of an edit queued for the
    // plan's timelines. A later proposal starts there, so queued edits keep
    // their order on the device line.
    std::int64_t latest = kUnresolved;

  private:
    struct alignas(64) Reservation {
        std::atomic<std::int64_t> value{kUnresolved};
    };
    alignas(64) std::atomic<std::uint64_t> committed_{0};
    std::array<Reservation, kTimelines> reserved_;
    alignas(64) std::array<std::atomic<std::int64_t>, kSlots> frames_;
};

struct RatePoint {
    double sample, value;
    model::PointShape shape;
    double tension;
    bool operator==(const RatePoint&) const = default;
};

// One executor owns advancement; its node jobs only read the prepared window.
// PDC is applied in device frames BEFORE looking up timeline coordinates.
// Unwrapped phase is monotonic through project loops, as is device/stream time.
class PlayrateTimeline {
  public:
    struct Snapshot {
        PlayrateClock::State clock;
        std::int64_t device = 0;
        double loopStart = 0, loopEnd = 0;
        bool looping = false;
    };
    // Control producer; advancement is the sole consumer. Publication gates
    // both executor queues so neither observes half a control transaction,
    // and places each edit where neither has played yet (ScalarPublication).
    SpscRing<ScalarRateEdit, ScalarPublication::kSlots> scalarEdits;
    // An edit due before the next frame: a genuinely diverged trajectory,
    // played from the next 64-frame boundary until service seeks again.
    std::atomic<bool> scalarLate{false};
    // A live plan binds its timelines (`index` as in Plan::timelines).
    // Unbound timelines (structural and launch predictions, offline renders)
    // apply each queued edit at its device, as bound ones do sequence-0
    // (historical, already placed) edits.
    void bindScalarPublication(ScalarPublication* publication, std::size_t index) {
        scalarPublication_ = publication;
        scalarIndex_ = index;
        rebaseReservation();
    }
    std::int64_t frontier() const { return frontier_.load(std::memory_order_acquire); }
    Snapshot snapshot(std::int64_t device) const SUPPLE_RT;
    void seed(const Snapshot& state, std::int64_t deviceOffset = 0) SUPPLE_RT;
    bool hasHistory(std::int64_t first, std::int64_t last) const SUPPLE_RT;
    // Retain all available past (up to half the smaller ring), requiring at
    // least [first, last]. Safe to copy from the other executor's active ring.
    bool copyPast(const PlayrateTimeline& previous, std::int64_t first,
                  std::int64_t last) SUPPLE_RT;
    const std::vector<RatePoint>& points() const { return points_; }
    bool hasNonUnityCurveHistory() const;  // immutable controls, model-thread guard
    PlayrateTimeline(std::size_t capacity, double rate, std::vector<RatePoint> points,
                     double origin = 0);
    void reset(std::int64_t device, double timeline) SUPPLE_RT;
    // Continues `previous`'s trajectory from `device`. What was queued for
    // this timeline before (an earlier adoption's: a retried preparation)
    // and its lateness are dropped; the caller queues what is still ahead.
    // Control thread, before publication. `smoothing`: a changed scalar
    // glides as a live knob move does.
    void adopt(const PlayrateTimeline& previous, std::int64_t device, std::uint32_t rampFrames,
               std::uint32_t waitFrames = 0, bool changed = true, std::uint32_t smoothing = 0);
    void inheritControls(const PlayrateTimeline& previous);
    void loop(double start, double end, bool on) SUPPLE_RT;
    void ensure(std::int64_t last) SUPPLE_RT;
    double phase(std::int64_t device) const SUPPLE_RT;
    double absolutePhase(std::int64_t device) const SUPPLE_RT;
    double absolutePosition(std::int64_t device) const SUPPLE_RT;
    double origin() const { return origin_; }
    double position(std::int64_t device) const SUPPLE_RT;
    double rate(std::int64_t device) const SUPPLE_RT;
    double wrapped(double phase) const SUPPLE_RT;
    bool looping() const SUPPLE_RT { return looping_; }
    double loopStart() const SUPPLE_RT { return loopStart_; }
    double loopEnd() const SUPPLE_RT { return loopEnd_; }
    double cycleLength() const SUPPLE_RT { return loopEnd_ - loopStart_; }
    std::int64_t cycle(double phase) const SUPPLE_RT {
        return looping_ && phase >= loopEnd_
                   ? static_cast<std::int64_t>(std::floor((phase - loopStart_) / cycleLength()))
                   : 0;
    }
    std::uint32_t untilWrap(std::int64_t device, std::uint32_t frames) const SUPPLE_RT;
    std::int64_t nextFrame() const SUPPLE_RT { return next_; }
    // Whether the ring holds `device`'s frame (debug checks): one past what
    // ensure() prepared, or overwritten, holds another frame.
    bool holds(std::int64_t device) const SUPPLE_RT {
        return positions_[static_cast<std::size_t>(device) & mask_].tag.load(
                   std::memory_order_acquire) == device;
    }
    std::size_t capacity() const { return positions_.size(); }

  private:
    static double valueAt(const void* context, double sample) noexcept;
    // Reset, seed and adopt move next_ freely: no reservation outlives them.
    void rebaseReservation() SUPPLE_RT {
        if (scalarPublication_) scalarPublication_->reserve(scalarIndex_, next_);
    }
    PlayrateClock clockAt(std::int64_t device) const SUPPLE_RT;
    struct Boundary {
        std::atomic<std::int64_t> tag{INT64_MIN};
        std::atomic<double> phase{0}, rate{1};
        void set(std::int64_t frame, double value, double ratio) SUPPLE_RT {
            tag.store(INT64_MIN, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
            phase.store(value, std::memory_order_relaxed);
            rate.store(ratio, std::memory_order_relaxed);
            tag.store(frame, std::memory_order_release);
        }
        bool get(std::int64_t frame, double& value, double& ratio) const SUPPLE_RT {
            const auto before = tag.load(std::memory_order_acquire);
            value = phase.load(std::memory_order_relaxed);
            ratio = rate.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            return before == frame && before == tag.load(std::memory_order_relaxed);
        }
    };
    std::vector<Boundary> positions_;
    std::vector<PlayrateClock> checkpoints_;
    std::vector<RatePoint> points_, previousPoints_;
    double curveSwitchPhase_ = -std::numeric_limits<double>::infinity();
    std::size_t mask_;
    double scalar_, origin_ = 0, loopStart_ = 0, loopEnd_ = 0;
    bool looping_ = false, loopRequested_ = false;
    std::atomic<std::int64_t> first_{0};  // retained floor, read by control-side copying
    std::int64_t next_ = 0, anchor_ = 0;
    PlayrateClock clock_, anchorClock_;
    ScalarPublication* scalarPublication_ = nullptr;
    std::size_t scalarIndex_ = 0;
    std::atomic<std::int64_t> frontier_{0};
};

// The rate clock the executors last published (Engine::Impl::publishRateClock),
// read by the control thread (Engine::Impl::readRateClock). It crosses threads as
// 13 64-bit words behind a sequence lock; bit-cast only at those two ends.
// Generation 0: nothing published yet (all words zero).
struct PlayedRateClock {
    using Words = std::array<std::uint64_t, 13>;
    PlayrateClock::State clock;
    std::int64_t device = 0, stream = 0;
    std::uint64_t epoch = 0, generation = 0;
    double loopStart = 0, loopEnd = 0;
    std::uint64_t looping = 0;  // 0 or 1 in a full word to avoid padding
    // The clock as a timeline seed (PlayrateTimeline::seed), as published.
    PlayrateTimeline::Snapshot snapshot() const {
        return {clock, device, loopStart, loopEnd, looping != 0};
    }
};
static_assert(sizeof(PlayrateClock::State) == 6 * sizeof(std::uint64_t));
static_assert(std::is_trivially_copyable_v<PlayedRateClock> &&
              sizeof(PlayedRateClock) == sizeof(PlayedRateClock::Words));

}  // namespace supple::engine::detail
