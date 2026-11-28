// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A launched MIDI clip's notes in time (ADR-0097, engine.md §1.4.2): its first
// note at its anchor and every event once at its rounded sample, at any tempo,
// playrate and block size, live and in the replay. Its own entry so
// test_clip_player fits a native CI runner (round 227).
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/engine/app.h>
#include <supple/engine/offline.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <tuple>

#include "bridge_patience.h"
#include "clip_player_support.h"

#include <supple/json/write.h>
#include <supple/model/schemas.h>
#include "plan.h"
#include "realtime_common.h"

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;
using namespace clip_player_test;

// Review round 195 F1: a quantized launch's anchor is its boundary rounded
// to the nearest sample. Where that rounds up (113 BPM: bar 2 at 101946.9,
// anchor 101947) the clip's note at tick 0 lies just before the block's
// first frame in beats, and the event search once started there (with a
// 1e-6 beat slack, far under half a sample): the note was dropped and the
// clip came in a bar late. Each note sounds once, at its rounded sample,
// on the track and in a take chain, at any tempo and playrate, in both
// executors and in the replay of their log at any block size.
TEST_CASE("a launched MIDI clip's first note sounds at its anchor at any tempo and playrate" *
          doctest::description("rt")) {
    // The sine starts each note at phase 0 (a zero frame, then sound): an
    // onset is the zero frame before sound that follows silence.
    const auto onsets = [](const std::vector<float>& out, std::size_t from, std::size_t to) {
        std::vector<std::int64_t> found;
        std::size_t quiet = 0;
        for (std::size_t f = from; f < to && f < out.size(); ++f) {
            if (out[f] == 0.0f) {
                ++quiet;
                continue;
            }
            if (quiet >= 64) found.push_back(std::int64_t(f - from) - 1);
            quiet = 0;
        }
        return found;
    };
    struct Variant {
        double bpm, rate;
        bool take;  // the sine in the clip's take chain (else on the track)
    };
    std::vector<Variant> variants;
    for (const double bpm : {113.0, 112.0, 120.0, 121.0, 97.3, 143.7})
        for (const double rate : {1.0, 0.75, 1.3}) variants.push_back({bpm, rate, false});
    for (const double bpm : {113.0, 121.0})
        for (const double rate : {1.0, 0.75}) variants.push_back({bpm, rate, true});
    constexpr double kSeconds = 8.0;
    constexpr std::size_t kCompared = std::size_t(kSeconds * 48000) - 4096;
    constexpr std::size_t kSpan = 2000;  // of each note, under any variant's quarter
    for (const Variant& v : variants) {
        INFO(v.bpm << " BPM, playrate " << v.rate
                   << std::string(v.take ? ", take chain" : ", track"));
        Project p;
        p.runArgs("tempo.set",
                  j(R"({"points": [{"beat": 0, "bpm": )" + std::to_string(v.bpm) + "}]}"));
        // One bar: a quarter at tick 0, then rests.
        p.run("clip.add",
              R"({"track": "tr_1", "scene": "sc_1", "notation": "voice a; 1: C3:q r:q r:h"})");
        auto fx = j(R"({"plugin": "com.suppleaudio.test.sine"})");
        if (v.take)
            fx["take"] = takeOf(p, "cl_1");
        else
            fx["track"] = "tr_1";
        p.runArgs("fx.add", fx);
        if (v.rate != 1.0) {
            auto rate = j(R"({"preserve_pitch": false})");
            rate["rate"] = v.rate;
            p.runArgs("transport.playrate.set", rate);
        }
        const model::Session s = p.app->head();
        // Where bar m's note is heard: its rounded song sample, at the first
        // device frame whose song position reaches it.
        const double bar = 4 * 60.0 / v.bpm * 48000;
        std::vector<double> expected;
        for (int m = 1; (double(m) * bar) / v.rate + kSpan < double(kCompared); ++m)
            expected.push_back(std::nearbyint(double(m) * bar) / v.rate);
        REQUIRE(expected.size() >= 2);
        const auto heardOnce = [&](const std::vector<float>& out, std::size_t from,
                                   const std::string& what) {
            INFO(what);
            REQUIRE(out.size() >= from + kCompared);
            const auto got = onsets(out, from, from + kCompared);
            std::string list;
            for (const std::int64_t f : got) list += " " + std::to_string(f);
            INFO("onsets:" << list);
            REQUIRE(got.size() == expected.size());  // none dropped, none added
            for (std::size_t i = 0; i < got.size(); ++i) {
                if (v.rate == 1.0)
                    CHECK(double(got[i]) == expected[i]);
                else
                    CHECK(std::fabs(double(got[i]) - expected[i]) <= 1.0);
                // Each note once, from phase 0: every span equals the first
                // (past a clip chain's switch fade-in, which the first takes).
                // A clip chain under a playrate is resampled from the song's
                // positions, each note at its own fraction of a frame: its
                // count, place and the replay's equality say it there.
                if (v.take && v.rate != 1.0) continue;
                for (std::size_t k = kFade; k < kSpan; ++k)
                    REQUIRE(out[from + std::size_t(got[i]) + k] ==
                            out[from + std::size_t(got[0]) + k]);
            }
        };
        std::vector<LaunchLogEntry> logged;
        std::vector<float> reference;  // the in-callback log's replay
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("anticipative " << options.anticipative);
            const Live live =
                playLive(s, p.app->projectDir(), options, 128,
                         std::int64_t(kSeconds * 48000) + 8192, {{20, {request("tr_1", "cl_1")}}});
            REQUIRE(live.log.size() == 1);
            CHECK(live.log[0].anchorSample == std::int64_t(std::nearbyint(bar)));
            heardOnce(live.left, live.latency, "live");
            if (!logged.empty()) {  // the anticipative run: the same log, the same sound
                CHECK(describe(live.log) == describe(logged));
                CHECK(maxDiff(live.left, live.latency, reference, kCompared) == 0.0);
                continue;
            }
            logged = live.log;
            for (const std::uint32_t block : {128u, 512u}) {
                INFO("replay block " << block);
                // The render's end is the song's: under a playrate it covers
                // the compared device frames at kSeconds times the rate.
                const auto offline = replay(p, kSeconds * std::max(1.0, v.rate), live.log, block);
                heardOnce(offline, 0, "replay");
                CHECK(maxDiff(live.left, live.latency, offline, kCompared) == 0.0);
                if (reference.empty()) reference = offline;
            }
        }
    }
}

// Review round 197: the fault was wider than the first note. Any event in
// the half sample before a block edge was dropped (about half of all events
// at block 1, where every sample is an edge; a few in each pass at 512).
// A dense line, a note on every half beat with a rest after it, replayed
// at blocks 1, 37 and 512: every note sounds once at its rounded sample
// (a dropped note-on loses its onset, a dropped note-off fills the rest so
// the next onset is lost too), and the three renders are identical.
TEST_CASE("every event of a launched MIDI clip plays once at its rounded sample at any block size" *
          doctest::description("rt")) {
    const auto onsets = [](const std::vector<float>& out) {
        std::vector<std::int64_t> found;
        std::size_t quiet = 0;
        for (std::size_t f = 0; f < out.size(); ++f) {
            if (out[f] == 0.0f) {
                ++quiet;
                continue;
            }
            if (quiet >= 64) found.push_back(std::int64_t(f) - 1);
            quiet = 0;
        }
        return found;
    };
    struct Variant {
        double bpm;
        bool take;
    };
    for (const Variant v : {Variant{113, false}, Variant{97.3, false}, Variant{121, false},
                            Variant{143.7, false}, Variant{113, true}}) {
        INFO(v.bpm << " BPM" << std::string(v.take ? ", take chain" : ", track"));
        Project p;
        p.runArgs("tempo.set",
                  j(R"({"points": [{"beat": 0, "bpm": )" + std::to_string(v.bpm) + "}]}"));
        // One bar: eight sixteenths, each followed by a sixteenth's rest.
        p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1", "notation": )"
                          R"("voice a; 1: C3:s r:s D3:s r:s E3:s r:s F3:s r:s )"
                          R"(G3:s r:s A3:s r:s B3:s r:s C4:s r:s"})");
        auto fx = j(R"({"plugin": "com.suppleaudio.test.sine"})");
        if (v.take)
            fx["take"] = takeOf(p, "cl_1");
        else
            fx["track"] = "tr_1";
        p.runArgs("fx.add", fx);
        const double beat = 60.0 / v.bpm * 48000;                                   // frames
        LaunchLogEntry a = launch(std::int64_t(std::nearbyint(4 * beat)), "cl_1");  // bar 2
        a.anchorBeat = 4;
        constexpr double kSeconds = 6.0;
        std::vector<std::int64_t> expected;
        for (int k = 0; (4 + 4 * k) * beat < kSeconds * 48000; ++k)  // every pass begun
            for (int i = 0; i < 8; ++i)
                expected.push_back(std::int64_t(std::nearbyint((4 + 4 * k + 0.5 * i) * beat)));
        while (!expected.empty() && double(expected.back()) + 2000 > kSeconds * 48000)
            expected.pop_back();
        REQUIRE(expected.size() >= 8);
        std::vector<float> first;
        for (const std::uint32_t block : {1u, 37u, 512u}) {
            INFO("block " << block);
            const auto out = p.render(kSeconds, {a}, block);
            auto got = onsets(out);
            while (!got.empty() && double(got.back()) + 2000 > kSeconds * 48000) got.pop_back();
            std::size_t mismatch = 0;
            for (std::size_t i = 0; i < std::min(got.size(), expected.size()); ++i)
                if (got[i] != expected[i]) ++mismatch;
            CHECK(got.size() == expected.size());
            CHECK(mismatch == 0);
            if (first.empty())
                first = out;
            else
                CHECK(maxDiff(out, 0, first, first.size()) == 0.0);
        }
    }
}
