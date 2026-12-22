// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// clap-bench <plugin.clap> <plugin-id> [--seconds S] [--runs N]
//            [--save DIR] [--compare DIR] [--only NAME]
//
// What a plugin costs, and whether a change kept its sound. Each setup
// renders S seconds (4 by default) of a stimulus at 48 kHz in stereo, in a
// fresh instance (an instrument, or anything with no audio input, plays
// overlapping notes as well):
//
//   defaults    the default patch, 512-frame blocks
//   small       the same in 32-frame blocks: the cost per block
//   automated   every writable, automatable parameter jumping to seeded
//               random values, as sample-accurate events, 512-frame blocks
//   <preset>    each factory patch, 512-frame blocks
//
// A cost is the fastest of N runs (5), printed as a share of one core in
// real time and as "refs": that time divided by a reference workload (eight
// biquads and a tanh per sample, in stereo) timed beside it, so a busy
// machine slows both alike. Compare refs between builds, not percentages.
//
// Every setup's output is hashed. --save DIR writes each as raw floats;
// --compare DIR reads them back and reports, per setup, whether the output
// is bit-identical and otherwise the largest difference and where it
// starts. Exit 0 = every setup rendered (and, with --compare, matched
// bit for bit); 1 = a difference or a failure; 2 = a usage error.
#include <clap/clap.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

#include "clap_tool.h"
#include "supple/base/ascii.h"
#include "supple/json/json.h"
#include "supple/json/write.h"

using namespace supple;
using tool::Capture;

namespace {

int runs = 5;

struct Setup {
    std::string name;
    std::string patch;  // a factory patch, compact JSON; empty for the defaults
    std::uint32_t block = 512;
    bool automated = false;
};

struct Render {
    Capture output;
    double seconds = 0.0;  // the time spent in process()
};

// One fresh instance renders the whole stimulus.
Render render(const host::PluginInfo& info, const Setup& setup, const tool::Stimulus& stimulus) {
    Render out;
    auto in = host::Instance::create(info, {});
    if (!in) return out;
    if (!setup.patch.empty() && !(*in)->setPatch(setup.patch, CLAP_SUPPLE_SET_REPLACE).ok())
        return out;
    if (!(*in)->activate(tool::kSampleRate, 1, setup.block).ok()) return out;
    const auto seconds = static_cast<double>(stimulus.frames()) / tool::kSampleRate;
    std::vector<tool::Timed> events;
    if (tool::wantsNotes(info, **in))
        events = tool::scatteredNotes(stimulus.frames(), static_cast<int>(6 * seconds));
    if (setup.automated) {
        const auto moves = tool::automation(tool::writableParams(**in, true), stimulus.frames(),
                                            static_cast<int>(100 * seconds));
        events.insert(events.end(), moves.begin(), moves.end());
        tool::sortEvents(events);
    }
    out.output = tool::render(**in, stimulus, events, {setup.block},
                              [&](double ms) { out.seconds += ms / 1000.0; });
    return out;
}

// Eight biquads and a tanh per sample, in stereo, over the stimulus.
double reference(const tool::Stimulus& stimulus) {
    double best = std::numeric_limits<double>::infinity();
    for (int k = 0; k < runs; ++k) {
        double z[2][8][2] = {};
        double sum = 0.0;
        const auto start = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < stimulus.left.size(); ++i) {
            for (int c = 0; c < 2; ++c) {
                double x = static_cast<double>(c == 0 ? stimulus.left[i] : stimulus.right[i]);
                for (auto& s : z[c]) {
                    const double y = 0.2 * x + s[0];
                    s[0] = 0.4 * x - 0.3 * y + s[1];
                    s[1] = 0.2 * x - 0.1 * y;
                    x = y;
                }
                sum += std::tanh(x);
            }
        }
        best = std::min(
            best, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        if (sum == 12345.678) std::printf(" ");  // keeps the loop
    }
    return best;
}

std::uint64_t hashOf(const Capture& c) {
    std::uint64_t h = 1469598103934665603ull;
    for (const auto& channel : c.channels)
        for (const float f : channel) {
            const auto bits = std::bit_cast<std::uint32_t>(f);
            for (int b = 0; b < 4; ++b) {
                h ^= (bits >> (8 * b)) & 0xffu;
                h *= 1099511628211ull;
            }
        }
    return h;
}

std::filesystem::path fileFor(const std::filesystem::path& dir, const std::string& setup) {
    return dir / (ascii::labelKey(setup) + ".f32");
}

void save(const std::filesystem::path& dir, const std::string& setup, const Capture& c) {
    std::filesystem::create_directories(dir);
    std::ofstream f(fileFor(dir, setup), std::ios::binary);
    for (const auto& channel : c.channels)
        f.write(reinterpret_cast<const char*>(channel.data()),
                static_cast<std::streamsize>(channel.size() * sizeof(float)));
}

// "identical", or how the output differs from the one saved in dir.
std::string compare(const std::filesystem::path& dir, const std::string& setup, const Capture& c,
                    bool& same) {
    same = false;
    std::ifstream f(fileFor(dir, setup), std::ios::binary);
    if (!f) return "nothing saved to compare with";
    Capture saved;
    double worst = 0.0;
    for (const auto& channel : c.channels) {
        auto& was = saved.channels.emplace_back(channel.size());
        f.read(reinterpret_cast<char*>(was.data()),
               static_cast<std::streamsize>(was.size() * sizeof(float)));
        for (std::size_t i = 0; i < was.size(); ++i)
            worst = std::max(
                worst, std::abs(static_cast<double>(channel[i]) - static_cast<double>(was[i])));
    }
    if (!f || f.peek() != std::ifstream::traits_type::eof())
        return "the saved output has another length";
    const auto first = c.firstDifference(saved);
    same = first < 0;
    if (same) return "identical";
    char text[160];
    std::snprintf(text, sizeof(text), "differs from frame %lld, at most %.1f dBFS (%.3g)",
                  static_cast<long long>(first), 20.0 * std::log10(worst), worst);
    return text;
}

}  // namespace

int main(int argc, char** argv) {
    std::filesystem::path savePath, comparePath;
    std::string only;
    std::vector<std::string> positional;
    double seconds = 4.0;
    int failures = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool hasValue = i + 1 < argc;
        if (a == "--seconds" && hasValue)
            seconds = std::atof(argv[++i]);
        else if (a == "--runs" && hasValue)
            runs = std::max(1, std::atoi(argv[++i]));
        else if (a == "--save" && hasValue)
            savePath = argv[++i];
        else if (a == "--compare" && hasValue)
            comparePath = argv[++i];
        else if (a == "--only" && hasValue)
            only = argv[++i];
        else
            positional.push_back(a);
    }
    if (positional.size() != 2 || !(seconds >= 0.1 && seconds <= 600.0)) {
        std::fprintf(stderr,
                     "usage: %s <plugin.clap> <plugin-id> [--seconds S] [--runs N] [--save DIR] "
                     "[--compare DIR] [--only NAME]\n",
                     argv[0]);
        return 2;
    }
    const auto info = tool::findPlugin(positional[0], positional[1]);
    if (!info) return 2;

    std::vector<Setup> setups = {
        {"defaults", {}, 512, false}, {"small", {}, 32, false}, {"automated", {}, 512, true}};
    {
        auto probe = host::Instance::create(*info, {});
        if (!probe) {
            std::fprintf(stderr, "create failed: %s\n", probe.error().toString().c_str());
            return 1;
        }
        if (auto patches = (*probe)->factoryPatches(); patches && patches->isArray())
            for (const auto& p : patches->asArray())
                if (const auto* name = p.find("name"); name && name->isString())
                    setups.push_back({name->asString(), json::writeCompact(p), 512, false});
    }
    const tool::Stimulus stimulus(static_cast<std::int64_t>(seconds * tool::kSampleRate));

    std::printf("%s, %.1f s at 48 kHz, fastest of %d\n", info->id.c_str(), seconds, runs);
    std::printf("%-28s %9s %8s  %-16s %s\n", "setup", "core %", "refs", "hash",
                comparePath.empty() ? "" : "output");
    double patchRefs = 0.0;
    int patchCount = 0;
    bool allSame = true;
    for (std::size_t k = 0; k < setups.size(); ++k) {
        const Setup& setup = setups[k];
        if (!only.empty() && setup.name != only) continue;
        Render best;
        best.seconds = std::numeric_limits<double>::infinity();
        bool ok = true;
        for (int r = 0; r < runs && ok; ++r) {
            Render now = render(*info, setup, stimulus);
            ok = now.output.ok;
            if (ok && now.seconds < best.seconds) best = std::move(now);
        }
        if (!ok) {
            std::printf("%-28s FAIL: could not render\n", setup.name.c_str());
            ++failures;
            continue;
        }
        const double refs = best.seconds / reference(stimulus);
        if (k >= 3) {
            patchRefs += refs;
            ++patchCount;
        }
        std::string verdict;
        if (!comparePath.empty()) {
            bool same = false;
            verdict = compare(comparePath, setup.name, best.output, same);
            allSame = allSame && same;
        }
        if (best.output.nonFinite()) {
            verdict += " FAIL: not finite";
            ++failures;
        }
        std::printf("%-28s %8.3f%% %8.3f  %016llx %s\n", setup.name.c_str(),
                    100.0 * best.seconds / seconds, refs,
                    static_cast<unsigned long long>(hashOf(best.output)), verdict.c_str());
        if (!savePath.empty()) save(savePath, setup.name, best.output);
    }
    if (patchCount > 0)
        std::printf("%-28s %9s %8.3f  (mean of %d factory patches)\n", "factory patches", "",
                    patchRefs / patchCount, patchCount);
    if (!comparePath.empty())
        std::printf("%s\n", allSame ? "every output is bit-identical to the saved one"
                                    : "some output differs from the saved one");
    return failures || !allSame ? 1 : 0;
}
