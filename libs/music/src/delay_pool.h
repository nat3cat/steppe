// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
//
// Per-voice delay memory for music voices, offline and live.
//
// A voice that delays a signal names its stages at generation time: stage k
// reads at most seconds[k] into the past. Each stage gets one ring of doubles
// per voice. The player keeps one voice's rings per note (DelayNote); a
// generated script keeps them for every voice (delay_pool_source.h) with the
// same layout, ring lengths, tap convention, age rule and arithmetic, so the
// same calls give the same bits.
//
//   tap        read(k, samples) BEFORE push: 1 is the sample pushed last.
//              A feedback loop of total delay d reads read(k, d), then pushes
//              its output; a feed-forward delay reads, then pushes its input.
//   fraction   linear interpolation between the two neighbouring samples.
//              The result is a convex mix of stored values, so a modulated
//              delay never overshoots and feedback below 1 stays bounded.
//   clamp      samples is clamped to [1, longest(k)], longest(k) the stage's
//              ceil(seconds[k] * rate) (at least 1); NaN reads 1.
//   age        a lane counts the samples pushed since its start (up to its
//              length). A tap older than that reads 0, so start() forgets a
//              lane in O(stages) without clearing memory: nothing is cleared
//              per note, in the player or live. A host reset restores every
//              lane to what prepare() left (fresh = 0), so no memory needs
//              clearing then either.
//   push       a non-finite input is stored as 0.
//
// Limits (docs/specs/music-components.md#delays): one stage holds at most
// kDelayLineSeconds (2 s); one voice's stages hold at most kDelayVoiceSeconds
// (8 s) together, counted as longest taps at kDelayCapRate so the rule does
// not depend on the rate a voice later runs at; one component run over a
// buffer may hold kDelayBufferSeconds (all 8 of its lines at 2 s), since
// nothing else shares its memory. checkDelayLayout() decides, before any
// text is generated or memory allocated.
#pragma once

#include <supple/base/result.h>
#include <supple/script_scalar.h>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace supple::music::detail {

// The most voices a live instrument plays, and the highest rate a layout is
// measured at, whatever rate it later runs at.
inline constexpr int kDelayVoices = 64;
inline constexpr double kDelayCapRate = 384000.0;
// At most this many stages in one voice (keeps the lane table small).
inline constexpr int kDelayMaxStages = 64;
// The longest one stage may hold, and what one voice's stages may hold
// together, counted as sum(ceil(seconds * kDelayCapRate)) <= total *
// kDelayCapRate. One component over a buffer may use all of its own lines.
inline constexpr double kDelayLineSeconds = 2.0;
inline constexpr double kDelayVoiceSeconds = 8.0;
inline constexpr double kDelayBufferSeconds = 16.0;
// A stage's longest tap never exceeds this many samples, whatever the rate.
inline constexpr double kDelayLongestBound = 16777216.0;
// Who a layout is for: a voice (scores, signals rendered to buffers, live
// instruments) or one component run over a buffer.
enum class DelayUse { Voice, Buffer };

// One ring of one voice and stage. `base` indexes the voice's memory,
// `write` is where the next sample goes, `fresh` counts samples pushed since
// the lane started (up to `length`), and `longest` is length - 1.
struct DelayLane {
    int base = 0;
    int length = 2;
    int write = 0;
    int fresh = 0;
    double longest = 1.0;
};

// A stage's ring length at `rate`: longest tap + 1. Matches prepare() in the
// generated text: ceilToInt(clamp(seconds * rate, 1, 2^24)) + 1.
inline int delayRing(double seconds, double rate) {
    double want = scalar::clamp(seconds * rate, 1.0, kDelayLongestBound);
    if (!(want >= 1.0)) want = 1.0;  // NaN; checked layouts and rates never get here
    return static_cast<int>(std::ceil(want)) + 1;
}

// Doubles one voice's rings take at `rate`, all stages together.
inline std::int64_t delayVoiceElements(const std::vector<double>& seconds, double rate) {
    std::int64_t span = 0;
    for (double s : seconds) span += delayRing(s, rate);
    return span;
}

// Bytes one offline note's scratch (DelayNote) holds at `rate`: its rings
// and its lanes. The player charges this per note.
inline std::int64_t delayScratchBytes(const std::vector<double>& seconds, double rate) {
    return delayVoiceElements(seconds, rate) * std::int64_t{sizeof(double)} +
           static_cast<std::int64_t>(seconds.size()) * std::int64_t{sizeof(DelayLane)};
}

// The shortest decimal that reads back as exactly `x`, always a floating
// literal ("0.05", "1.0", "1e-04"). realText() would write 0.0001, and
// installed instruments have the text below in their names.
inline std::string delayReal(double x) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, x);
    std::string out(buffer, result.ptr);
    if (out.find_first_of(".eEn") == std::string::npos) out += ".0";
    return out;
}

// Samples of longest taps at kDelayCapRate, all stages together: what the
// aggregate rule counts.
inline std::int64_t delayCapSamples(const std::vector<double>& seconds) {
    std::int64_t total = 0;
    for (double s : seconds) total += delayRing(s, kDelayCapRate) - 1;
    return total;
}

// Admits a layout or says why not: 1..kDelayMaxStages stages, each finite,
// not negative and at most kDelayLineSeconds, and together at most
// kDelayVoiceSeconds (kDelayBufferSeconds for one component over a buffer)
// counted at kDelayCapRate. The path is left to the caller (Error::at).
inline Result<void> checkDelayLayout(const std::vector<double>& seconds,
                                     DelayUse use = DelayUse::Voice) {
    if (seconds.empty())
        return Error("music.delay", "a delay pool needs at least one stage", "",
                     "generate the pool only for a voice that delays a signal");
    if (seconds.size() > static_cast<std::size_t>(kDelayMaxStages))
        return Error("music.limit",
                     "a voice has " + std::to_string(seconds.size()) + " delay stages; at most " +
                         std::to_string(kDelayMaxStages) + " are allowed",
                     "",
                     "every delay call, each use of a component and each stereo side takes "
                     "stages of its own: reuse one delayed signal, or use fewer delays");
    for (std::size_t k = 0; k < seconds.size(); ++k) {
        if (!std::isfinite(seconds[k]) || seconds[k] < 0.0)
            return Error("music.delay",
                         "delay stage " + std::to_string(k + 1) +
                             " has no finite, non-negative maximum length",
                         "", "give every delay a fixed maximum in seconds, e.g. 0.05");
        if (seconds[k] > kDelayLineSeconds)
            return Error("music.limit",
                         "delay stage " + std::to_string(k + 1) + " holds " +
                             delayReal(seconds[k]) + " s; one delay holds at most 2 s",
                         "", "give the delay a maxSeconds of at most 2");
    }
    const bool voice = use == DelayUse::Voice;
    const double most = voice ? kDelayVoiceSeconds : kDelayBufferSeconds;
    const auto cap = static_cast<std::int64_t>(most * kDelayCapRate);
    const std::int64_t span = delayCapSamples(seconds);
    if (span > cap)
        return Error("music.limit",
                     std::string(voice ? "the voice's delays" : "the component's delays") +
                         " hold " + delayReal(static_cast<double>(span) / kDelayCapRate) +
                         " s together; at most " + delayReal(most) + " s fit",
                     "",
                     voice ? "the voice's delay maximums add up, once per delay, per use and per "
                             "stereo side: keep their sum at 8 s or less, e.g. four delays of "
                             "2 s or a stereo pair of 4 s in all, by lowering maxSeconds or "
                             "reusing one delayed signal"
                           : "lower the component's maxSeconds literals");
    return {};
}

// One voice's delay memory for the offline player: the live pool's lanes
// and arithmetic for a single voice. prepare() allocates (not on the audio
// thread); start(), read() and push() never allocate.
class DelayNote {
  public:
    // Lays the rings out for `rate` from a checked layout and starts every
    // lane. A second prepare() at another rate lays them out again.
    void prepare(const std::vector<double>& seconds, double rate) {
        assert(checkDelayLayout(seconds, DelayUse::Buffer).ok());
        lanes_.assign(seconds.size(), DelayLane{});
        int at = 0;
        for (std::size_t k = 0; k < seconds.size(); ++k) {
            DelayLane& l = lanes_[k];
            l.base = at;
            l.length = delayRing(seconds[k], rate);
            l.longest = static_cast<double>(l.length - 1);
            at += l.length;
        }
        memory_.assign(static_cast<std::size_t>(at), 0.0);
    }
    // A new note: every lane forgets its past by age. Memory is not cleared.
    void start() {
        for (DelayLane& l : lanes_) l.fresh = 0;
    }
    // Stage k's signal `samples` ago (1 = the sample pushed last).
    double read(int k, double samples) const {
        const DelayLane& l = lanes_[static_cast<std::size_t>(k)];
        const double d = samples == samples ? scalar::clamp(samples, 1.0, l.longest) : 1.0;
        const double whole = std::floor(d);
        const int w = static_cast<int>(whole);
        int a = l.write - w;
        if (a < 0) a += l.length;
        const int b = a == 0 ? l.length - 1 : a - 1;
        const double x0 = w <= l.fresh ? memory_[static_cast<std::size_t>(l.base + a)] : 0.0;
        const double x1 = w < l.fresh ? memory_[static_cast<std::size_t>(l.base + b)] : 0.0;
        return scalar::lerp(x0, x1, d - whole);
    }
    void push(int k, double x) {
        DelayLane& l = lanes_[static_cast<std::size_t>(k)];
        memory_[static_cast<std::size_t>(l.base + l.write)] = scalar::isFinite(x) ? x : 0.0;
        l.write = l.write + 1 < l.length ? l.write + 1 : 0;
        if (l.fresh < l.length) l.fresh += 1;
    }
    int stages() const { return static_cast<int>(lanes_.size()); }
    // Longest tap of stage k in samples at the prepared rate.
    double longest(int k) const { return lanes_[static_cast<std::size_t>(k)].longest; }
    // What this note holds; equals delayScratchBytes(seconds, rate).
    std::int64_t bytes() const {
        return static_cast<std::int64_t>(memory_.size()) * std::int64_t{sizeof(double)} +
               static_cast<std::int64_t>(lanes_.size()) * std::int64_t{sizeof(DelayLane)};
    }

  private:
    std::vector<double> memory_;
    std::vector<DelayLane> lanes_;
};

}  // namespace supple::music::detail
