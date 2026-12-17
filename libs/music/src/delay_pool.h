// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
//
// Per-voice delay memory for generated music voices, offline and live.
//
// A voice that delays a signal names its stages at generation time: stage k
// reads at most seconds[k] into the past. Each stage gets one ring of doubles
// per voice. Offline, the player keeps one voice's rings per note
// (DelayNote). Live, the generated MusicVoice keeps one flat Buffer for all
// voices (delayPoolSource). Both use the same layout, ring lengths, tap
// convention, age rule and arithmetic, so the same calls give the same bits.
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
//              per note, in the player or live.
//   push       a non-finite input is stored as 0.
//
// Sizing: a stage's ring holds longest + 1 samples, where longest is
// ceil(clamp(seconds * rate, 1, 2^24)). checkDelayLayout() admits a layout
// only when its rings for one voice total at most kDelayVoiceElements doubles
// at kDelayCapRate (384 kHz), so 64 voices take at most 64 MiB there, at
// most 8 MiB at 48 kHz, and scale with the rate above it (about 128 MiB at
// 768 kHz, still far inside one runtime Buffer). Invalid layouts are refused
// before any text is generated; the live pool has no dry fallback.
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

// MusicVoice's Info .voices: the live pool keeps a lane for every slot, not
// only for the voice-limit knob's value, which changes without a prepare().
inline constexpr int kDelayVoices = 64;
// The layout cap: kDelayVoiceElements doubles per voice, all stages
// included, at kDelayCapRate; kDelayVoices voices of it are 64 MiB.
inline constexpr double kDelayCapRate = 384000.0;
inline constexpr int kDelayVoiceElements = 131072;
inline constexpr std::int64_t kDelayPoolCapBytes =
    std::int64_t{kDelayVoices} * kDelayVoiceElements * std::int64_t{sizeof(double)};
static_assert(kDelayPoolCapBytes == std::int64_t{64} << 20);
// At most this many stages in one voice (keeps the lane table small).
inline constexpr int kDelayMaxStages = 64;
// A stage's longest tap never exceeds this many samples, whatever the rate.
inline constexpr double kDelayLongestBound = 16777216.0;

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

// Bytes the live pool's memory Buffer asks for at `rate` (all voices).
inline std::int64_t delayPoolBytes(const std::vector<double>& seconds, double rate) {
    return std::int64_t{kDelayVoices} * delayVoiceElements(seconds, rate) *
           std::int64_t{sizeof(double)};
}

// The shortest decimal that reads back as exactly `x`, independent of the
// C and C++ locales; always a floating literal ("0.05", "1.0", "1e-05").
inline std::string delayReal(double x) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, x);
    std::string out(buffer, result.ptr);
    if (out.find_first_of(".eEn") == std::string::npos) out += ".0";
    return out;
}

// Admits a layout or says why not: 1..kDelayMaxStages stages, each finite
// and not negative, and at most kDelayVoiceElements doubles per voice at
// kDelayCapRate. The path is left to the caller (Error::at).
inline Result<void> checkDelayLayout(const std::vector<double>& seconds) {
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
    for (std::size_t k = 0; k < seconds.size(); ++k)
        if (!std::isfinite(seconds[k]) || seconds[k] < 0.0)
            return Error("music.delay",
                         "delay stage " + std::to_string(k + 1) +
                             " has no finite, non-negative maximum length",
                         "", "give every delay a fixed maximum in seconds, e.g. 0.05");
    const std::int64_t span = delayVoiceElements(seconds, kDelayCapRate);
    if (span > kDelayVoiceElements)
        return Error("music.limit",
                     "the voice's delays need " + std::to_string(span) +
                         " samples per voice at 384 kHz; at most " +
                         std::to_string(kDelayVoiceElements) + " fit",
                     "",
                     "the voice's delay maximums add up, once per delay, per use and per "
                     "stereo side: keep their sum under about 0.34 s (131072 samples at "
                     "384 kHz), e.g. two delays of 0.15 s or a stereo pair of 0.15 s, by "
                     "lowering maxSeconds or reusing one delayed signal");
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
        assert(checkDelayLayout(seconds).ok());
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

// The generated DSP text for the live pool: struct DelayLane, struct
// DelayPool and the member `DelayPool delays;`, for the body of a MusicVoice
// before `struct Voice`. The voice then calls
//   delays.prepare(sampleRate());   in prepare()
//   delays.start(v);                in startVoice(v), never clearing memory
//   delays.read(v, k, samples)      before delays.push(v, k, x)
// with v in 0..kDelayVoices-1 and k the stage index. Refuses (and generates
// nothing for) a layout checkDelayLayout() refuses.
inline Result<std::string> delayPoolSource(const std::vector<double>& seconds) {
    if (auto ok = checkDelayLayout(seconds); !ok) return Error(ok.error());
    const std::string S = std::to_string(seconds.size());
    const std::string V = std::to_string(kDelayVoices);
    const std::string L = std::to_string(kDelayVoices * static_cast<int>(seconds.size()));
    std::string table;
    for (std::size_t k = 0; k < seconds.size(); ++k)
        table += (k ? ", " : "") + delayReal(seconds[k]);
    return R"dsp(    // Delay memory: one ring per voice and stage in one buffer. A start
    // forgets a lane by its age; memory is never cleared.
    struct DelayLane {
        int base = 0;
        int length = 2;
        int write = 0;
        int fresh = 0;
        double longest = 1.0;
    };
    struct DelayPool {
        Array<double, )dsp" +
           S + "> seconds = {" + table + R"dsp(};
        Buffer<double> memory;
        Array<DelayLane, )dsp" +
           L + R"dsp(> lanes;

        void prepare(double rate) {
            int at = 0;
            for (int v = 0; v < )dsp" +
           V + R"dsp(; ++v) {
                for (int k = 0; k < )dsp" +
           S + R"dsp(; ++k) {
                    DelayLane& l = lanes[v * )dsp" +
           S + R"dsp( + k];
                    l.base = at;
                    l.length = ceilToInt(clamp(seconds[k] * rate, 1.0, 16777216.0)) + 1;
                    l.write = 0;
                    l.fresh = 0;
                    l.longest = l.length - 1;
                    at += l.length;
                }
            }
            memory.resize(at);
        }
        void start(int v) {
            for (int k = 0; k < )dsp" +
           S + R"dsp(; ++k) lanes[v * )dsp" + S + R"dsp( + k].fresh = 0;
        }
        // Stage k's signal `samples` ago: 1 is the sample pushed last.
        double read(int v, int k, double samples) const {
            const DelayLane& l = lanes[v * )dsp" +
           S + R"dsp( + k];
            const double d = samples == samples ? clamp(samples, 1.0, l.longest) : 1.0;
            const double whole = floor(d);
            const int w = toInt(whole);
            int a = l.write - w;
            if (a < 0) a += l.length;
            const int b = a == 0 ? l.length - 1 : a - 1;
            const double x0 = w <= l.fresh ? memory[l.base + a] : 0.0;
            const double x1 = w < l.fresh ? memory[l.base + b] : 0.0;
            return lerp(x0, x1, d - whole);
        }
        void push(int v, int k, double x) {
            DelayLane& l = lanes[v * )dsp" +
           S + R"dsp( + k];
            memory[l.base + l.write] = isFinite(x) ? x : 0.0;
            l.write = l.write + 1 < l.length ? l.write + 1 : 0;
            if (l.fresh < l.length) l.fresh += 1;
        }
    };
    DelayPool delays;
)dsp";
}

}  // namespace supple::music::detail
