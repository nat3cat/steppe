// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// clap-worstblock <plugin.clap> <plugin-id> [--rate Hz] [--block frames]
//                 [--runs N] [--scenario NAME|all]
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
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <vector>

#include <clap/clap.h>

#include "supple/host/instance.h"
#include "supple/host/scan.h"

using namespace supple;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kVelocity = 0.8;

struct Timed {
    std::int64_t frame = 0;
    host::Event event;
};

struct Scenario {
    std::string name;
    double seconds = 3.0;
    bool audioInput = false;  // feeds the steady signal to the plugin's input
    std::vector<Timed> events;
};

host::Event note(bool on, int key, int id) {
    host::Event e;
    e.kind = on ? host::Event::Kind::NoteOn : host::Event::Kind::NoteOff;
    e.key = static_cast<std::int16_t>(key);
    e.noteId = id;
    e.velocity = on ? kVelocity : 0.0;
    return e;
}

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
        for (int k : low) s.events.push_back({t0, note(true, k, id++)});
        out.push_back(std::move(s));
    }
    {
        Scenario s{"retrigger4", 3.0, false, {}};
        int id = 0;
        for (int k : low) s.events.push_back({t0, note(true, k, id++)});
        const std::int64_t again = t0 + at(0.5, rate);
        for (int k : low) s.events.push_back({again, note(true, k, id++)});
        const std::int64_t release = t0 + at(1.5, rate);
        for (int i = 0; i < 4; ++i) s.events.push_back({release, note(false, low[i], 4 + i)});
        out.push_back(std::move(s));
    }
    {
        Scenario s{"chord6", 3.0, false, {}};
        int id = 0;
        for (int k : piano) s.events.push_back({t0, note(true, k, id++)});
        out.push_back(std::move(s));
    }
    {
        Scenario s{"pedal16", 4.0, false, {}};
        s.events.push_back({t0 - 10, pedal(true)});
        for (int i = 0; i < 16; ++i) s.events.push_back({t0, note(true, 36 + 3 * i, i)});
        const std::int64_t release = t0 + at(0.5, rate);
        for (int i = 0; i < 16; ++i) s.events.push_back({release, note(false, 36 + 3 * i, i)});
        out.push_back(std::move(s));
    }
    {
        Scenario s{"arp16", 4.0, false, {}};
        s.events.push_back({t0 - 10, pedal(true)});
        for (int i = 0; i < 16; ++i) {
            const std::int64_t on = t0 + at(0.06 * i, rate);
            s.events.push_back({on, note(true, 36 + 3 * i, i)});
            s.events.push_back({on + at(0.3, rate), note(false, 36 + 3 * i, i)});
        }
        out.push_back(std::move(s));
    }
    {
        Scenario s{"drag", 3.0, false, {}};
        for (int i = 0; i < 16; ++i) {
            const std::int64_t on = t0 + at(0.04 * i, rate);
            // The previous key goes up on the same frame, before the next
            // goes down (the stable sort keeps this order).
            if (i > 0) s.events.push_back({on, note(false, 28 + i - 1, i - 1)});
            s.events.push_back({on, note(true, 28 + i, i)});
        }
        out.push_back(std::move(s));
    }
    return out;
}

Scenario steadyScenario() { return {"steady", 3.0, true, {}}; }

// The steady input: a 220 Hz tone under seeded noise, right not left.
void fillInput(std::vector<std::vector<float>>& in, std::int64_t pos, std::uint32_t n, double rate,
               std::mt19937& rng) {
    std::uniform_real_distribution<float> noise(-0.05f, 0.05f);
    for (std::uint32_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(pos + i) / rate;
        const auto tone = static_cast<float>(0.25 * std::sin(2.0 * kPi * 220.0 * t));
        for (std::size_t c = 0; c < in.size(); ++c)
            in[c][i] = (c % 2 == 0 ? tone : -tone) + noise(rng);
    }
}

struct Timing {
    bool ok = false;
    std::string error;
    std::vector<double> best;  // per block, ms
    double peak = 0.0;
    std::int64_t nonFinite = 0;
};

Timing run(const host::PluginInfo& info, const Scenario& s, double rate, std::uint32_t block,
           int runs) {
    Timing res;
    const std::int64_t frames = at(s.seconds, rate);
    const std::int64_t blocks = (frames + block - 1) / block;
    res.best.assign(static_cast<std::size_t>(blocks), std::numeric_limits<double>::infinity());

    for (int r = 0; r < runs; ++r) {
        auto created = host::Instance::create(info, {});
        if (!created) {
            res.error = "create failed: " + created.error().toString();
            return res;
        }
        host::Instance& in = **created;
        if (auto st = in.activate(rate, 1, block); !st.ok()) {
            res.error = "activate failed: " + st.error().toString();
            return res;
        }
        const std::uint32_t outCh = in.audioOutputChannels();
        const std::uint32_t inCh = s.audioInput ? in.audioInputChannels() : 0;
        if (outCh < 1) {
            res.error = "no audio output";
            return res;
        }
        std::vector<std::vector<float>> outBuf(outCh, std::vector<float>(block));
        std::vector<std::vector<float>> inBuf(inCh, std::vector<float>(block));
        std::vector<float*> outPtr(outCh), inPtr(inCh);
        for (std::uint32_t c = 0; c < outCh; ++c) outPtr[c] = outBuf[c].data();
        for (std::uint32_t c = 0; c < inCh; ++c) inPtr[c] = inBuf[c].data();
        std::vector<host::OutputEvent> storage(1024);
        host::OutputEvents outEvents;
        outEvents.storage = storage;
        std::vector<host::Event> blockEvents;
        blockEvents.reserve(s.events.size());
        std::mt19937 rng(0x5eedu);

        if (!in.startProcessing()) {
            res.error = "startProcessing failed";
            return res;
        }
        std::size_t next = 0;
        for (std::int64_t b = 0; b < blocks; ++b) {
            const std::int64_t pos = b * block;
            const auto n = static_cast<std::uint32_t>(std::min<std::int64_t>(block, frames - pos));
            if (inCh > 0) fillInput(inBuf, pos, n, rate, rng);
            blockEvents.clear();
            while (next < s.events.size() && s.events[next].frame < pos + n) {
                host::Event e = s.events[next].event;
                e.time = static_cast<std::uint32_t>(
                    std::max<std::int64_t>(0, s.events[next].frame - pos));
                blockEvents.push_back(e);
                ++next;
            }
            host::ProcessBlock pb;
            pb.inputs = inCh > 0 ? inPtr.data() : nullptr;
            pb.inputChannels = inCh;
            pb.outputs = outPtr.data();
            pb.outputChannels = outCh;
            pb.frames = n;
            pb.events = blockEvents;
            pb.steadyTime = pos;
            outEvents.clear();
            const auto start = std::chrono::steady_clock::now();
            const bool processed = in.process(pb, &outEvents);
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count();
            if (!processed) {
                in.stopProcessing();
                res.error = "process failed";
                return res;
            }
            auto& slot = res.best[static_cast<std::size_t>(b)];
            slot = std::min(slot, ms);
            for (std::uint32_t c = 0; c < outCh; ++c)
                for (std::uint32_t i = 0; i < n; ++i) {
                    const float v = outBuf[c][i];
                    if (!std::isfinite(v))
                        ++res.nonFinite;
                    else
                        res.peak = std::max(res.peak, static_cast<double>(std::abs(v)));
                }
        }
        in.stopProcessing();
    }
    res.ok = true;
    return res;
}

}  // namespace

int main(int argc, char** argv) {
    double rate = 96000.0;
    long blockArg = 128;
    int runs = 5;
    std::string only = "all";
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
        else if (a.rfind("--", 0) == 0)
            usage = true;
        else
            positional.push_back(a);
    }
    if (usage || positional.size() != 2 || !(rate >= 8000.0 && rate <= 768000.0) || blockArg < 1 ||
        blockArg > 16384 || runs < 1) {
        std::fprintf(stderr,
                     "usage: %s <plugin.clap> <plugin-id> [--rate Hz] [--block frames] "
                     "[--runs N] [--scenario NAME|all]\n"
                     "scenarios: chord4 retrigger4 chord6 pedal16 arp16 drag (instruments), "
                     "steady (effects)\n",
                     argv[0]);
        return 2;
    }
    const auto block = static_cast<std::uint32_t>(blockArg);

    const std::filesystem::path path = positional[0];
    auto list = host::scan(std::span<const std::filesystem::path>(&path, 1));
    if (!list) {
        std::fprintf(stderr, "scan failed: %s\n", list.error().toString().c_str());
        return 2;
    }
    const auto found = std::find_if(list->begin(), list->end(), [&](const host::PluginInfo& p) {
        return p.id == positional[1];
    });
    if (found == list->end()) {
        std::fprintf(stderr, "no plugin %s in %s\n", positional[1].c_str(), path.string().c_str());
        return 2;
    }
    const host::PluginInfo& info = *found;

    bool instrument = info.instrument;
    {
        auto probe = host::Instance::create(info, {});
        if (!probe) {
            std::fprintf(stderr, "create failed: %s\n", probe.error().toString().c_str());
            return 1;
        }
        instrument = instrument || (*probe)->audioInputChannels() == 0;
    }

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
    for (auto& s : chosen)
        std::stable_sort(s.events.begin(), s.events.end(),
                         [](const Timed& x, const Timed& y) { return x.frame < y.frame; });

    const double budget = 1000.0 * block / rate;
    std::printf("%s at %.0f Hz, %u-frame blocks (budget %.3f ms), fastest of %d per block\n",
                info.id.c_str(), rate, block, budget, runs);
    std::printf("%-11s %10s %9s %10s %8s %10s  %s\n", "scenario", "worst ms", "at s", "mean ms",
                "budget", "peak dBFS", "non-finite");
    int failures = 0;
    for (const auto& s : chosen) {
        const Timing r = run(info, s, rate, block, runs);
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
