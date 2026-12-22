// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playrate/playrate_timeline.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>

namespace supple::engine::detail {

PlayrateTimeline::PlayrateTimeline(std::size_t capacity, double rate, std::vector<RatePoint> points,
                                   double origin)
    : positions_(std::bit_ceil(std::max<std::size_t>(capacity, 128))),
      checkpoints_(positions_.size() / 64),
      points_(std::move(points)),
      mask_(positions_.size() - 1),
      scalar_(rate),
      origin_(origin) {
    for (auto& point : points_) point.sample += origin_;
    reset(0, 0);
}

double PlayrateTimeline::wrapped(double phase) const SUPPLE_RT {
    if (!looping_ || phase < loopEnd_) return phase;
    return loopStart_ + std::fmod(phase - loopStart_, loopEnd_ - loopStart_);
}

double PlayrateTimeline::valueAt(const void* context, double sample) noexcept {
    const auto& self = *static_cast<const PlayrateTimeline*>(context);
    const auto& points = sample < self.curveSwitchPhase_ ? self.previousPoints_ : self.points_;
    if (points.empty()) return std::numeric_limits<double>::quiet_NaN();
    if (self.looping_) sample = self.wrapped(sample - self.origin_) + self.origin_;
    const auto next = std::upper_bound(points.begin(), points.end(), sample,
                                       [](double s, const RatePoint& p) { return s < p.sample; });
    if (next == points.begin()) return points.front().value;
    if (next == points.end()) return points.back().value;
    const auto& a = *(next - 1);
    const auto& b = *next;
    if (b.sample <= a.sample) return b.value;
    return a.value +
           (b.value - a.value) *
               model::shapeCurve(a.shape, a.tension, (sample - a.sample) / (b.sample - a.sample));
}

void PlayrateTimeline::reset(std::int64_t device, double timeline) SUPPLE_RT {
    previousPoints_.clear();
    curveSwitchPhase_ = -std::numeric_limits<double>::infinity();
    looping_ = loopRequested_ && loopEnd_ > loopStart_ && timeline < loopEnd_;
    clock_.reset(timeline + origin_, scalar_);
    clock_.setEnvelope(points_.empty() && previousPoints_.empty() ? nullptr : valueAt, this);
    anchor_ = device;
    anchorClock_ = clock_;
    const double initial = clock_.rate();
    // Before the new epoch no signal history exists. Linear negative preroll
    // supplies deterministic source/filter context without advancing the epoch.
    first_.store(device - static_cast<std::int64_t>(positions_.size() / 2),
                 std::memory_order_release);
    next_ = device;
    rebaseReservation();
    for (auto at = first_.load(std::memory_order_relaxed); at <= device; ++at)
        positions_[static_cast<std::size_t>(at) & mask_].set(
            at, (timeline + origin_) + double(at - device) * initial, initial);
}

PlayrateClock PlayrateTimeline::clockAt(std::int64_t device) const SUPPLE_RT {
    const auto at = device - static_cast<std::int64_t>(static_cast<std::size_t>(device) & 63);
    const auto start = std::max(at, anchor_);
    auto copy =
        at <= anchor_ ? anchorClock_ : checkpoints_[(static_cast<std::size_t>(at) & mask_) / 64];
    std::array<double, 65> discard{};
    copy.advance(std::span(discard).first(static_cast<std::size_t>(device - start) + 1));
    return copy;
}

void PlayrateTimeline::adopt(const PlayrateTimeline& previous, std::int64_t device,
                             std::uint32_t rampFrames, std::uint32_t waitFrames, bool changed,
                             std::uint32_t smoothing) {
    // No executor runs this timeline yet: the queue's consumer side is free.
    ScalarRateEdit dropped;
    while (scalarEdits.pop(dropped)) continue;
    scalarLate.store(false, std::memory_order_relaxed);
    const auto past =
        static_cast<std::int64_t>(std::min(positions_.size(), previous.positions_.size()) / 2);
    first_.store(std::max(previous.first_.load(std::memory_order_acquire), device - past),
                 std::memory_order_release);
    next_ = device;
    rebaseReservation();
    for (auto at = first_.load(std::memory_order_relaxed); at <= device; ++at)
        positions_[static_cast<std::size_t>(at) & mask_].set(at, previous.absolutePhase(at),
                                                             previous.rate(at));
    clock_ = previous.clockAt(device);
    if (changed) {
        previousPoints_ = previous.points_;
        curveSwitchPhase_ = previous.absolutePhase(device + waitFrames);
        const double from = previous.rate(device + waitFrames);
        clock_.transition(scalar_, from, rampFrames, waitFrames, smoothing);
    } else {
        inheritControls(previous);
    }
    clock_.setEnvelope(points_.empty() && previousPoints_.empty() ? nullptr : valueAt, this);
    anchor_ = device;
    anchorClock_ = clock_;
    looping_ = previous.looping_;
    loopRequested_ = previous.loopRequested_;
    loopStart_ = previous.loopStart_;
    loopEnd_ = previous.loopEnd_;
}

bool PlayrateTimeline::hasNonUnityCurveHistory() const {
    const auto different = [](const RatePoint& point) { return point.value != 1; };
    return std::any_of(points_.begin(), points_.end(), different) ||
           std::any_of(previousPoints_.begin(), previousPoints_.end(), different);
}

void PlayrateTimeline::inheritControls(const PlayrateTimeline& previous) {
    previousPoints_ = previous.previousPoints_;
    curveSwitchPhase_ = previous.curveSwitchPhase_;
    clock_.setEnvelope(points_.empty() && previousPoints_.empty() ? nullptr : valueAt, this);
}

PlayrateTimeline::Snapshot PlayrateTimeline::snapshot(std::int64_t device) const SUPPLE_RT {
    return {clockAt(device).state(), device, loopStart_, loopEnd_, looping_};
}
void PlayrateTimeline::seed(const Snapshot& state, std::int64_t offset) SUPPLE_RT {
    loop(state.loopStart, state.loopEnd, state.looping);
    reset(state.device + offset, state.clock.timeline - origin_);
    clock_.restore(state.clock);
    clock_.setEnvelope(points_.empty() && previousPoints_.empty() ? nullptr : valueAt, this);
    anchorClock_ = clock_;
    looping_ = state.looping;
    loopRequested_ = state.looping;
}
bool PlayrateTimeline::hasHistory(std::int64_t first, std::int64_t last) const SUPPLE_RT {
    if (first < first_.load(std::memory_order_acquire)) return false;
    for (auto frame = first; frame <= last; ++frame) {
        double value, ratio;
        if (!positions_[static_cast<std::size_t>(frame) & mask_].get(frame, value, ratio))
            return false;
    }
    return true;
}

bool PlayrateTimeline::copyPast(const PlayrateTimeline& previous, std::int64_t first,
                                std::int64_t last) SUPPLE_RT {
    const auto limit =
        std::max(previous.first_.load(std::memory_order_acquire),
                 last - static_cast<std::int64_t>(std::min(capacity(), previous.capacity()) / 2));
    auto copied = last + 1;
    for (auto frame = last; frame >= limit; --frame) {
        double value, ratio;
        if (!previous.positions_[static_cast<std::size_t>(frame) & previous.mask_].get(frame, value,
                                                                                       ratio))
            break;
        positions_[static_cast<std::size_t>(frame) & mask_].set(frame, value, ratio);
        copied = frame;
    }
    // Do not pass the seed's synthetic negative preroll off as retained history.
    first_.store(copied, std::memory_order_release);
    return copied <= first;
}

void PlayrateTimeline::loop(double start, double end, bool on) SUPPLE_RT {
    if (loopStart_ == start && loopEnd_ == end && loopRequested_ == on) return;
    loopRequested_ = on;
    looping_ = on && end > start && anchorClock_.timeline() - origin_ < end;
    loopStart_ = start;
    loopEnd_ = end;
}

void PlayrateTimeline::ensure(std::int64_t last) SUPPLE_RT {
    // The window applies the edits committed when it starts. Reserving first
    // (both seq_cst) places any edit this snapshot misses after `last`.
    auto published = std::numeric_limits<std::uint64_t>::max();
    if (scalarPublication_ && next_ <= last) {
        scalarPublication_->reserve(scalarIndex_, last + 1);
        published = scalarPublication_->committed();
    }
    // Spans between due edits: the queue and the slot are read once per
    // span, and a slot only before its edit is consumed.
    while (next_ <= last) {
        auto end = last + 1;
        ScalarRateEdit edit;
        if (scalarEdits.peek(edit) && edit.sequence <= published) {
            const auto at = scalarPublication_ && edit.sequence != 0
                                ? scalarPublication_->resolve(
                                      edit.sequence, std::max(edit.device, next_), scalarIndex_)
                                : edit.device;
            // Only placed history can be behind: a sequenced edit resolves
            // past every frame an executor played without it.
            assert(at >= next_ || edit.sequence == 0 || !scalarPublication_);
            if (at == next_ || (at < next_ && (next_ & 63) == 0)) {
                if (at < next_) scalarLate.store(true, std::memory_order_release);
                scalar_ = edit.rate;
                clock_.setRate(edit.rate, edit.rampFrames, edit.smoothing);
                scalarEdits.consume();
                continue;
            }
            if (at < next_) {
                scalarLate.store(true, std::memory_order_release);
                end = std::min(end, ceil64(next_));
            } else {
                end = std::min(end, at);
            }
        }
        for (; next_ < end; ++next_) {
            const auto index = static_cast<std::size_t>(next_) & mask_;
            if ((index & 63) == 0) checkpoints_[index / 64] = clock_;
            positions_[index].set(next_, clock_.timeline(), clock_.rate());
            std::array<double, 2> step;
            clock_.advance(step);
        }
    }
    frontier_.store(next_, std::memory_order_release);
    first_.store(std::max(first_.load(std::memory_order_relaxed),
                          next_ - static_cast<std::int64_t>(positions_.size())),
                 std::memory_order_release);
}

double PlayrateTimeline::absolutePhase(std::int64_t device) const SUPPLE_RT {
    return positions_[static_cast<std::size_t>(device) & mask_].phase.load(
        std::memory_order_relaxed);
}
double PlayrateTimeline::phase(std::int64_t device) const SUPPLE_RT {
    return absolutePhase(device) - origin_;
}
double PlayrateTimeline::absolutePosition(std::int64_t device) const SUPPLE_RT {
    return looping_ ? wrapped(phase(device)) + origin_ : absolutePhase(device);
}
double PlayrateTimeline::position(std::int64_t device) const SUPPLE_RT {
    return absolutePosition(device) - origin_;
}
double PlayrateTimeline::rate(std::int64_t device) const SUPPLE_RT {
    return positions_[static_cast<std::size_t>(device) & mask_].rate.load(
        std::memory_order_relaxed);
}
std::uint32_t PlayrateTimeline::untilWrap(std::int64_t device,
                                          std::uint32_t frames) const SUPPLE_RT {
    if (!looping_ || frames == 0) return frames;
    const double here = phase(device);
    const double end = here < loopEnd_ ? loopEnd_ : here + (loopEnd_ - position(device));
    std::uint32_t lo = 1, hi = frames;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (phase(device + mid) < end)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

}  // namespace supple::engine::detail
