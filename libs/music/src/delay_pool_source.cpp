// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "delay_pool_source.h"

#include <algorithm>
#include <string_view>
#include <utility>

namespace supple::music::detail {
namespace {

// The most doubles one voice may take of a shared Buffer, at kDelayCapRate:
// kDelayVoices of them are 64 MiB.
constexpr int kSharedElements = 131072;

using Values = std::vector<std::pair<std::string_view, std::string>>;

std::string fill(std::string_view text, const Values& values) {
    std::string out;
    for (;;) {
        const auto at = std::min(text.find('$'), text.size());
        out += text.substr(0, at);
        text.remove_prefix(at);
        const auto found = std::find_if(values.begin(), values.end(), [&](const auto& value) {
            return text.starts_with(value.first);
        });
        if (found == values.end()) return out;
        out += found->second;
        text.remove_prefix(found->first.size());
    }
}

constexpr std::string_view kShared =
    R"dsp(    // Delay memory: one ring per voice and stage in one buffer. A start
    // forgets a lane by its age; memory is never cleared.
$LANE    struct DelayPool {
        Array<double, $STAGES> seconds = {$SECONDS};
        Buffer<double> memory;
        Array<DelayLane, $LANES> lanes;

        void prepare(double rate) {
            int at = 0;
            for (int v = 0; v < $VOICES; ++v) {
                for (int k = 0; k < $STAGES; ++k) {
$LAYOUT                }
            }
            memory.resize(at);
        }
)dsp";

constexpr std::string_view kPerVoice =
    R"dsp(    // Delay memory: one buffer per voice, one ring per stage in it, sized
    // at the actual rate. A start or a reset forgets a lane by its age;
    // memory is never cleared.
$LANE    struct DelayPool {
        Array<double, $STAGES> seconds = {$SECONDS};
        Array<ScratchBuffer<double>, $VOICES> memory;
        Array<DelayLane, $LANES> lanes;

        void prepare(double rate) {
            for (int v = 0; v < $VOICES; ++v) {
                int at = 0;
                for (int k = 0; k < $STAGES; ++k) {
$LAYOUT                }
                memory[v].resize(at);
            }
        }
)dsp";

constexpr std::string_view kLane = R"dsp(    struct DelayLane {
        int base = 0;
        int length = 2;
        int write = 0;
        int fresh = 0;
        double longest = 1.0;
    };
)dsp";

constexpr std::string_view kLayout =
    R"dsp(                    DelayLane& l = lanes[v * $STAGES + k];
                    l.base = at;
                    l.length = ceilToInt(clamp(seconds[k] * rate, 1.0, 16777216.0)) + 1;
                    l.write = 0;
                    l.fresh = 0;
                    l.longest = l.length - 1;
                    at += l.length;
)dsp";

constexpr std::string_view kPlay = R"dsp(        void start(int v) {
            for (int k = 0; k < $STAGES; ++k) lanes[v * $STAGES + k].fresh = 0;
        }
        // Stage k's signal `samples` ago: 1 is the sample pushed last.
        double read(int v, int k, double samples) const {
            const DelayLane& l = lanes[v * $STAGES + k];
            const double d = samples == samples ? clamp(samples, 1.0, l.longest) : 1.0;
            const double whole = floor(d);
            const int w = toInt(whole);
            int a = l.write - w;
            if (a < 0) a += l.length;
            const int b = a == 0 ? l.length - 1 : a - 1;
            const double x0 = w <= l.fresh ? $MEMORY[l.base + a] : 0.0;
            const double x1 = w < l.fresh ? $MEMORY[l.base + b] : 0.0;
            return lerp(x0, x1, d - whole);
        }
        void push(int v, int k, double x) {
            DelayLane& l = lanes[v * $STAGES + k];
            $MEMORY[l.base + l.write] = isFinite(x) ? x : 0.0;
            l.write = l.write + 1 < l.length ? l.write + 1 : 0;
            if (l.fresh < l.length) l.fresh += 1;
        }
    };
    DelayPool delays;
)dsp";

std::string poolText(const std::vector<double>& seconds, int voices, bool shared) {
    const auto stages = std::to_string(seconds.size());
    std::string table;
    for (const double s : seconds) table += (table.empty() ? "" : ", ") + delayReal(s);
    const Values values = {{"$STAGES", stages},
                           {"$SECONDS", table},
                           {"$VOICES", std::to_string(voices)},
                           {"$LANES", std::to_string(voices * static_cast<int>(seconds.size()))},
                           {"$LANE", std::string(kLane)},
                           {"$LAYOUT", fill(kLayout, {{"$STAGES", stages}})},
                           {"$MEMORY", shared ? "memory" : "memory[v]"}};
    return fill(shared ? kShared : kPerVoice, values) + fill(kPlay, values);
}

}  // namespace

Result<DelayPoolSource> delayPoolSource(const std::vector<double>& seconds, int voices) {
    if (delayVoiceElements(seconds, kDelayCapRate) > kSharedElements)
        return delayVoicePoolSource(seconds, voices);
    if (auto ok = checkDelayLayout(seconds); !ok) return Error(ok.error());
    return DelayPoolSource{poolText(seconds, kDelayVoices, true), kDelayVoices};
}

Result<DelayPoolSource> delayVoicePoolSource(const std::vector<double>& seconds, int voices) {
    if (auto ok = checkDelayLayout(seconds); !ok) return Error(ok.error());
    if (voices < 1 || voices > kDelayVoices)
        return Error("music.delay", "a delay pool needs 1 to 64 voices", "",
                     "give the instrument 1 to 64 voices");
    return DelayPoolSource{poolText(seconds, voices, false), voices};
}

}  // namespace supple::music::detail
