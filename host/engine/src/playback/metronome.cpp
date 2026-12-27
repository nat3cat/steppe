// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/metronome.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include "playback/plan.h"

namespace supple::engine::detail {

void Metronome::set(bool on, double gainDb) {
    gain_.store(static_cast<float>(std::pow(10.0, gainDb / 20.0)), std::memory_order_relaxed);
    on_.store(on, std::memory_order_release);
}

void Metronome::start(bool accent, double rate) SUPPLE_RT {  // a 40 ms decaying sine
    age_ = 0;
    length_ = static_cast<std::int64_t>(0.04 * rate);
    phase_ = 0;
    step_ = 2.0 * std::numbers::pi * (accent ? 1600.0 : 1100.0) / rate;
    amp_ = accent ? 1.0f : 0.6f;
    env_ = 1.0f;
    decay_ = static_cast<float>(std::exp(-1.0 / (0.008 * rate)));
}

float Metronome::sample() SUPPLE_RT {
    if (age_ < 0) return 0.0f;
    const float v = amp_ * env_ * static_cast<float>(std::sin(phase_));
    phase_ += step_;
    env_ *= decay_;
    if (++age_ >= length_) age_ = -1;
    return v;
}

void Metronome::count(const SideOutput& out, std::uint32_t k, std::int64_t pos, std::int64_t beat,
                      int bar, double rate, std::int64_t late) SUPPLE_RT {
    const float gain = gain_.load(std::memory_order_relaxed);
    count_ = {pos - late, pos + k, beat, bar};
    for (std::uint32_t i = 0; i < k; ++i) {
        countFrame(rate);
        const float v = gain * sample();
        out.add(i, v, v);
    }
}

void Metronome::countFrame(double rate) SUPPLE_RT {
    if (count_.at >= count_.end) return;
    if (count_.at >= 0 && count_.at % count_.beat == 0)
        start((count_.at / count_.beat) % count_.bar == 0, rate);
    ++count_.at;
}

void Metronome::play(const Plan& p, const LoopRange& wrapped, bool anticipative,
                     const SideOutput& out, std::int64_t pos, std::uint32_t k) SUPPLE_RT {
    if (k == 0) return;
    if (wrapped.active() && pos == wrapped.start && next_ == wrapped.end) {
        passes_.wrapped(wrapped.start, wrapped.end - wrapped.start);
        began_ = kNowhere;
    } else if (pos != next_) {
        passes_ = {};
        began_ = pos;
    }
    next_ = pos + k;
    const bool on = on_.load(std::memory_order_acquire);
    if ((!on && age_ < 0 && count_.at >= count_.end) || !p.timeMap) return;
    if (p.rateEnabled) return playOnRate(p, anticipative, on, out, pos, k);
    for (std::uint32_t done = 0; done < k;) {
        const std::int64_t heard = pos + done - p.outputLatency;
        std::uint32_t n = passes_.until(heard, k - done);
        const bool before = heard < began_;  // the start is still to be heard
        if (before) n = static_cast<std::uint32_t>(std::min<std::int64_t>(n, began_ - heard));
        playPass(p, on && !before, out.from(done), passes_.song(heard), n);
        done += n;
    }
}

void Metronome::playPass(const Plan& p, bool on, const SideOutput& out, std::int64_t pos,
                         std::uint32_t k) SUPPLE_RT {
    const time::TimeMap& tm = *p.timeMap;
    const double s0 = p.startSeconds + static_cast<double>(pos) / p.rate;
    const double s1 = p.startSeconds + static_cast<double>(pos + k) / p.rate;
    const double b0 = tm.beatAt(s0), b1 = tm.beatAt(s1);
    // The meter's beats in [b0, b1): frame offsets, accented on a bar's first.
    std::array<std::uint32_t, 16> starts{};
    std::array<bool, 16> accents{};
    std::size_t n = 0;
    for (double cursor = b0; on && n < starts.size();) {
        const time::BarBeat bb = tm.barBeat(cursor);
        const time::MeterChange m = tm.meterAt(bb.bar);
        const double barStart = tm.beatOfBar(bb.bar);
        const double unit = 4.0 / static_cast<double>(m.denominator);
        const double index = std::ceil((cursor - barStart) / unit - 1e-9);
        const bool nextBar = index >= m.numerator;
        const double beat = nextBar ? tm.beatOfBar(bb.bar + 1) : barStart + index * unit;
        if (beat >= b1) break;
        const double at = (tm.secondsAt(beat) - s0) * p.rate;
        starts[n] = static_cast<std::uint32_t>(
            std::clamp(std::llround(at), 0LL, static_cast<long long>(k) - 1));
        accents[n] = nextBar || index == 0;
        ++n;
        cursor = beat + 1e-7;  // past this beat: the next ceil finds the next one
    }
    const float gain = gain_.load(std::memory_order_relaxed);
    std::size_t next = 0;
    for (std::uint32_t i = 0; i < k; ++i) {
        countFrame(p.rate);
        for (; next < n && starts[next] == i; ++next) start(accents[next], p.rate);
        if (age_ < 0) continue;
        const float v = gain * sample();
        out.add(i, v, v);
    }
}

void Metronome::playOnRate(const Plan& p, bool anticipative, bool on, const SideOutput& out,
                           std::int64_t pos, std::uint32_t k) SUPPLE_RT {
    const time::TimeMap& tm = *p.timeMap;
    const auto& clock = *p.timelines[anticipative ? 1 : 0];
    const float gain = gain_.load(std::memory_order_relaxed);
    for (std::uint32_t i = 0; i < k; ++i) {
        const auto device = pos + i - p.outputLatency;
        countFrame(p.rate);
        const double here = clock.position(device);
        double before = clock.position(device - 1);
        // Wrapped: the window starts at the loop start and includes it, so a
        // beat there clicks after every wrap (a bound just below it would fall
        // within the tolerance below and skip that click).
        const bool wrapped =
            clock.cycle(clock.phase(device)) != clock.cycle(clock.phase(device - 1));
        if (wrapped) before = clock.loopStart();
        const double beat = tm.beatAt(p.startSeconds + here / p.rate);
        const double previousBeat = tm.beatAt(p.startSeconds + before / p.rate);
        const auto bb = tm.barBeat(beat);
        const auto meter = tm.meterAt(bb.bar);
        const double unit = 4. / meter.denominator;
        const double bar = tm.beatOfBar(bb.bar);
        const double index = std::floor((beat - bar) / unit + 1e-9);
        const double tick = bar + index * unit;
        const bool sinceBefore = wrapped ? tick >= previousBeat - 1e-9 : tick > previousBeat + 1e-9;
        if (on && device >= began_ && sinceBefore && tick <= beat + 1e-9) start(index == 0, p.rate);
        const float value = gain * sample();
        out.add(i, value, value);
    }
}

}  // namespace supple::engine::detail
