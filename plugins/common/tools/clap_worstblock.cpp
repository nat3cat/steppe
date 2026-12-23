// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// clap-worstblock <plugin.clap> <plugin-id> [--rate Hz] [--block frames]
//                 [--runs N] [--scenario NAME|all] [--preset NAME] [--patch JSON]
// Apply a factory preset and then a semantic merge patch before activation.
// Timing begins after both the patch and any factory assets are in place.
//
// The worst single process() call a plugin makes under stress, against the
// real-time budget of one block (block / rate). clap-bench reports a mean
// cost; a device callback misses its deadline on the one block that holds a
// chord's note-ons, a voice steal or a pedalled cluster. Defaults: 96 kHz,
// 128-frame blocks (1.333 ms), 5 runs, every scenario that fits the plugin.
//
// Scenarios for an instrument (or anything with no audio input), velocity
// 0.8, the first event 50 ms in:
//
//   chord4      E1 A1 D2 G2 struck at once and held (a bass's or a piano's
//               low end: the most expensive note-ons)
//   retrigger4  the same chord, struck again 0.5 s later over the ringing
//               notes (voice stealing and chokes), released at 1.5 s
//   chord6      C3 E3 G3 C4 E4 G4 struck at once and held
//   pedal16     sustain pedal (CC 64) down, 16 keys C2..A5 (every third
//               semitone) struck at once, released at 0.5 s under the pedal
//   arp16       sustain pedal down, the same 16 keys one every 60 ms, each
//               released 0.3 s after it is struck
//   drag        16 rising semitones from E1, 40 ms apart, each key released
//               on the frame the next is struck (a fretboard or keyboard
//               drag; legato and choke transitions), the last held
//
// For an effect (any plugin with an audio input):
//
//   steady      a 220 Hz tone under seeded noise, -10 dBFS, in stereo
//
// Every block of a scenario is timed in each of N fresh instances, and each
// block keeps its fastest time (the plugin's own cost; the scheduler's
// interruptions only ever add time). Printed per scenario: the worst of
// those block times, where it falls, the mean, the worst as a share of the
// block's budget, and the output's peak in dBFS with a count of non-finite
// samples. Timing is reported, never judged. Exit 0 = every scenario
// rendered with finite output; 1 = a failure or a non-finite sample;
// 2 = a usage error.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

#include "clap_tool.h"
#include "supple/json/json.h"
#include "supple/json/write.h"

using namespace supple;
using tool::Timed;

namespace {

struct Scenario {
    std::string name;
    double seconds = 3.0;
    bool audioInput = false;  // feeds the steady signal to the plugin's input
    std::vector<Timed> events;
};

host::Event pedal(bool down) {
    host::Event e;
    e.kind = host::Event::Kind::Midi;
    e.midi[0] = 0xB0;
    e.midi[1] = 64;
    e.midi[2] = down ? 127 : 0;
    return e;
}

std::int64_t at(double seconds, double rate) {
    return static_cast<std::int64_t>(std::llround(seconds * rate));
}

std::vector<Scenario> instrumentScenarios(double rate) {
    const std::int64_t t0 = at(0.05, rate);
    std::vector<Scenario> out;
    const int low[] = {28, 33, 38, 43};            // E1 A1 D2 G2
    const int piano[] = {48, 52, 55, 60, 64, 67};  // C3 E3 G3 C4 E4 G4
    {
        Scenario s{"chord4", 3.0, false, {}};
        int id = 0;
        for (int k : low) s.events.push_back({t0, tool::note(true, k, id++)});
        out.push_back(std::move(s));
    }
    {
        Scenario s{"retrigger4", 3.0, false, {}};
        int id = 0;
        for (int k : low) s.events.push_back({t0, tool::note(true, k, id++)});
        const std::int64_t again = t0 + at(0.5, rate);
        for (int k : low) s.events.push_back({again, tool::note(true, k, id++)});
        const std::int64_t release = t0 + at(1.5, rate);
        for (int i = 0; i < 4; ++i) s.events.push_back({release, tool::note(false, low[i], 4 + i)});
        out.push_back(std::move(s));
    }
    {
        Scenario s{"chord6", 3.0, false, {}};
        int id = 0;
        for (int k : piano) s.events.push_back({t0, tool::note(true, k, id++)});
        out.push_back(std::move(s));
    }
    {
        Scenario s{"pedal16", 4.0, false, {}};
        s.events.push_back({t0 - 10, pedal(true)});
        for (int i = 0; i < 16; ++i) s.events.push_back({t0, tool::note(true, 36 + 3 * i, i)});
        const std::int64_t release = t0 + at(0.5, rate);
        for (int i = 0; i < 16; ++i)
            s.events.push_back({release, tool::note(false, 36 + 3 * i, i)});
        out.push_back(std::move(s));
    }
    {
        Scenario s{"arp16", 4.0, false, {}};
        s.events.push_back({t0 - 10, pedal(true)});
        for (int i = 0; i < 16; ++i) {
            const std::int64_t on = t0 + at(0.06 * i, rate);
            s.events.push_back({on, tool::note(true, 36 + 3 * i, i)});
            s.events.push_back({on + at(0.3, rate), tool::note(false, 36 + 3 * i, i)});
        }
        out.push_back(std::move(s));
    }
    {
        Scenario s{"drag", 3.0, false, {}};
        for (int i = 0; i < 16; ++i) {
            const std::int64_t on = t0 + at(0.04 * i, rate);
            // The previous key goes up on the same frame, before the next
            // goes down (the stable sort keeps this order).
            if (i > 0) s.events.push_back({on, tool::note(false, 28 + i - 1, i - 1)});
            s.events.push_back({on, tool::note(true, 28 + i, i)});
        }
        out.push_back(std::move(s));
    }
    return out;
}

Scenario steadyScenario() { return {"steady", 3.0, true, {}}; }

struct Timing {
    bool ok = false;
    std::string error;
    std::vector<double> best;  // per block, ms
    double peak = 0.0;
    std::int64_t nonFinite = 0;
};

Timing run(const host::PluginInfo& info, const Scenario& s, double rate, std::uint32_t block,
           int runs, const std::string& preset, const std::string& patch) {
    Timing res;
    const tool::Stimulus stimulus(at(s.seconds, rate), rate);
    for (int r = 0; r < runs; ++r) {
        auto in = host::Instance::create(info, {});
        if (!in) {
            res.error = "create failed: " + in.error().toString();
            return res;
        }
        if (!preset.empty()) {
            if (auto st = (*in)->setPatch(preset, CLAP_SUPPLE_SET_REPLACE); !st.ok()) {
                res.error = "preset failed: " + st.error().toString();
                return res;
            }
        }
        if (!patch.empty()) {
            if (auto st = (*in)->setPatch(patch, CLAP_SUPPLE_SET_MERGE); !st.ok()) {
                res.error = "patch failed: " + st.error().toString();
                return res;
            }
        }
        if (auto st = (*in)->activate(rate, 1, block); !st.ok()) {
            res.error = "activate failed: " + st.error().toString();
            return res;
        }
        std::vector<double> times;
        const auto heard = tool::render(**in, stimulus, s.events, {block},
                                        [&](double ms) { times.push_back(ms); });
        if (!heard.ok) {
            res.error = "it has no audio output, or process failed";
            return res;
        }
        if (res.best.empty()) res.best = times;
        for (std::size_t b = 0; b < times.size(); ++b)
            res.best[b] = std::min(res.best[b], times[b]);
        res.peak = std::max(res.peak, heard.peak());
        res.nonFinite += heard.nonFinite();
    }
    res.ok = true;
    return res;
}

}  // namespace

int main(int argc, char** argv) {
    double rate = 96000.0;
    long blockArg = 128;
    int runs = 5;
    std::string only = "all", presetName, preset, patch;
    std::vector<std::string> positional;
    bool usage = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool hasValue = i + 1 < argc;
        if (a == "--rate" && hasValue)
            rate = std::atof(argv[++i]);
        else if (a == "--block" && hasValue)
            blockArg = std::atol(argv[++i]);
        else if (a == "--runs" && hasValue)
            runs = std::atoi(argv[++i]);
        else if (a == "--scenario" && hasValue)
            only = argv[++i];
        else if (a == "--preset" && hasValue && presetName.empty() && argv[i + 1][0])
            presetName = argv[++i];
        else if (a == "--patch" && hasValue && patch.empty() && argv[i + 1][0])
            patch = argv[++i];
        else if (a.rfind("--", 0) == 0)
            usage = true;
        else
            positional.push_back(a);
    }
    if (usage || positional.size() != 2 || !(rate >= 8000.0 && rate <= 768000.0) || blockArg < 1 ||
        blockArg > 16384 || runs < 1) {
        std::fprintf(stderr,
                     "usage: %s <plugin.clap> <plugin-id> [--rate Hz] [--block frames] "
                     "[--runs N] [--scenario NAME|all] [--preset NAME] [--patch JSON]\n"
                     "scenarios: chord4 retrigger4 chord6 pedal16 arp16 drag (instruments), "
                     "steady (effects)\n",
                     argv[0]);
        return 2;
    }
    const auto block = static_cast<std::uint32_t>(blockArg);

    const auto info = tool::findPlugin(positional[0], positional[1]);
    if (!info) return 2;
    auto probe = host::Instance::create(*info, {});
    if (!probe) {
        std::fprintf(stderr, "create failed: %s\n", probe.error().toString().c_str());
        return 1;
    }
    if (!presetName.empty()) {
        if (auto patches = (*probe)->factoryPatches(); patches && patches->isArray()) {
            for (const auto& p : patches->asArray()) {
                const auto* name = p.find("name");
                if (name && name->isString() && name->asString() == presetName) {
                    preset = json::writeCompact(p);
                    break;
                }
            }
        }
        if (preset.empty()) {
            std::fprintf(stderr, "no preset %s\n", presetName.c_str());
            return 2;
        }
        std::printf("preset %s\n", presetName.c_str());
    }
    if (!patch.empty()) std::printf("patch %s\n", patch.c_str());
    const bool instrument = tool::wantsNotes(*info, **probe);

    std::vector<Scenario> all = instrumentScenarios(rate);
    all.push_back(steadyScenario());
    std::vector<Scenario> chosen;
    for (auto& s : all) {
        const bool fits = instrument ? !s.audioInput : s.audioInput;
        if (only == "all" ? fits : s.name == only) chosen.push_back(s);
    }
    if (chosen.empty()) {
        std::fprintf(stderr, "no scenario %s\n", only.c_str());
        return 2;
    }
    for (auto& s : chosen) tool::sortEvents(s.events);

    const double budget = 1000.0 * block / rate;
    std::printf("%s at %.0f Hz, %u-frame blocks (budget %.3f ms), fastest of %d per block\n",
                info->id.c_str(), rate, block, budget, runs);
    std::printf("%-11s %10s %9s %10s %8s %10s  %s\n", "scenario", "worst ms", "at s", "mean ms",
                "budget", "peak dBFS", "non-finite");
    int failures = 0;
    for (const auto& s : chosen) {
        const Timing r = run(*info, s, rate, block, runs, preset, patch);
        if (!r.ok) {
            std::printf("%-11s FAIL: %s\n", s.name.c_str(), r.error.c_str());
            ++failures;
            continue;
        }
        const auto worst = std::max_element(r.best.begin(), r.best.end());
        double mean = 0.0;
        for (double v : r.best) mean += v;
        mean /= static_cast<double>(r.best.size());
        const auto index = worst - r.best.begin();
        const double peakDb =
            r.peak > 0.0 ? 20.0 * std::log10(r.peak) : -std::numeric_limits<double>::infinity();
        const double share = 100.0 * *worst / budget;
        std::printf("%-11s %10.3f %9.3f %10.3f %7.1f%% %10.1f  %lld%s\n", s.name.c_str(), *worst,
                    static_cast<double>(index) * block / rate, mean, share, peakDb,
                    static_cast<long long>(r.nonFinite), share > 100.0 ? "  OVER BUDGET" : "");
        if (r.nonFinite > 0) ++failures;
    }
    return failures > 0 ? 1 : 0;
}
