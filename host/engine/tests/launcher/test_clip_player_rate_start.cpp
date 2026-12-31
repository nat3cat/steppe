// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Launched audio under a pitch-keeping master playrate where the transport
// starts, seeks or changes its loop: the control thread primes the converters
// with the seek it prepares, none inside the callback, and what plays is what
// a cold start would play.
#include <supple/test/result.h>
#include "engine_test_access.h"
#include "launcher/clip_player_support.h"
#include "playback/plan_boundaries.h"
#include "playback/plan_compile.h"
#include "playback/plan_process.h"
#include "playrate/rate_sources.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

constexpr std::uint32_t kStartBlock = 128;

// twoTracks with a third track, playing cl_3 through a take chain of `gains`
// gains (a lead of 64 frames each), and cl_4 beside cl_2 in the next scene. tr_1
// is shifted by their latency, tr_2 by the rest of it.
void threeTracks(Project& p, int gains = 6) {
    twoTracks(p);
    p.run("track.add", R"({"name": "Chained"})");  // tr_3
    auto args = j(R"({"track": "tr_3", "scene": "sc_1"})");
    args["audio_file"] = p.ramp("chained.wav", 48000).string();
    p.runArgs("clip.add", args);  // cl_3
    p.run("clip.set", R"({"clip": "cl_3", "length": 0.75})");
    auto fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
    fx["take"] = takeOf(p, "cl_3");
    for (int k = 0; k < gains; ++k) {
        auto patch = j(R"({"patch": {"params": {"latency": "short"}}})");
        patch["fx"] = p.runArgs("fx.add", fx)["fx"].asString();
        p.runArgs("fx.patch.merge", patch);
    }
    args = j(R"({"track": "tr_2", "scene": "sc_2"})");
    args["audio_file"] = p.ramp("second.wav", 48000).string();
    p.runArgs("clip.add", args);  // cl_4
    p.run("clip.set", R"({"clip": "cl_4", "length": 0.5})");
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
}

struct Script {
    std::vector<float> heard;                   // its latency taken off
    std::vector<std::uint64_t> primes, spares;  // inside the callbacks, per stretch
    std::vector<std::int64_t> ends;             // the stretches' last frames
};

// The app live, `steps` each made on the main thread and then played for
// 40000 frames.
Script playScript(const EngineOptions& options,
                  const std::vector<std::vector<std::pair<const char*, const char*>>>& steps) {
    Project p;
    threeTracks(p);
    AppLive live(p, options, kStartBlock, 48000 * 12);
    Script out;
    for (const auto& step : steps) {
        for (const auto& [command, args] : step) p.run(command, args);
        // The start was prepared before this, by the command.
        const std::uint64_t taken = detail::launchSparesTaken();
        std::uint64_t primes = 0;
        for (const auto end = live.cycles + 40000 / kStartBlock; live.cycles < end;)
            primes += live.stepPrimes();
        out.primes.push_back(primes);
        out.spares.push_back(detail::launchSparesTaken() - taken);
        out.ends.push_back(live.cycles * kStartBlock);
    }
    CHECK(p.app->engine()->processErrors() == 0);
    const std::vector<float> all = live.stop();
    out.heard.assign(all.begin() + live.latency, all.begin() + out.ends.back());
    return out;
}

}  // namespace

TEST_CASE("launched clips' converters are primed before a play, a seek and a loop change" *
          doctest::description("rt")) {
    // Launched while stopped (which starts the song), sought and looped, with a
    // clip on a shifted track, one read through a take chain, and one launched
    // after the stop had prepared the next play. The renderer has the time to prime
    // its own at its first block, so it does: what plays is the same.
    const std::vector<std::vector<std::pair<const char*, const char*>>> steps{
        {{"launch.scene", R"({"scene": "sc_1"})"}},
        {{"transport.seek", R"({"seconds": 3.0})"}},
        {{"transport.loop", R"({"start_seconds": 0, "end_seconds": 5, "enabled": true})"}},
        // Relocated already: the reading starts by its phase again.
        {{"transport.seek", R"({"seconds": 1.25})"}},
        {{"transport.stop", "{}"}},
        {{"launch.clip", R"({"clip": "cl_4"})"}},
        {{"transport.stop", "{}"}},
        {{"launch.scene", R"({"scene": "sc_1"})"}}};
    const Script callback = playScript(kInCallback, steps);
    const Script ahead = playScript(kAnticipative, steps);
    for (std::size_t k = 0; k < steps.size(); ++k) {
        INFO("step " << k);
        CHECK(callback.primes[k] == 0);
        // Two clips play; from step 5 on a launch also fades one out that was
        // playing before the stop.
        CHECK(callback.spares[k] == (k == 4 || k == 6 ? 0 : k > 4 ? 3 : 2));
        CHECK(ahead.spares[k] == 0);
        CHECK(callback.ends[k] == ahead.ends[k]);
    }
    REQUIRE(callback.heard.size() == ahead.heard.size());
    std::int64_t first = -1;
    double worst = 0, loud = 0;
    for (std::size_t i = 0; i < callback.heard.size(); ++i) {
        const double d = std::fabs(double(callback.heard[i]) - double(ahead.heard[i]));
        if (d > 0 && first < 0) first = std::int64_t(i);
        worst = std::max(worst, d);
        loud = std::max(loud, std::fabs(double(callback.heard[i])));
    }
    INFO("first at " << first);
    CHECK(worst == 0.0);
    CHECK(loud > 0.01);
}

TEST_CASE("a clip launched while stopped plays as its replay from the first frame" *
          doctest::description("rt")) {
    // The longer chain's input starts further past the switch than a reading
    // catches up, so its spare is primed there; the switch's own warm-up runs on
    // as before any launch, one prime per 64 frames.
    for (const int gains : {6, 40}) {
        INFO("a chain of " << gains);
        Project p;
        threeTracks(p, gains);
        AppLive live(p, kInCallback, kStartBlock, 48000 * 4);
        const std::uint64_t taken = detail::launchSparesTaken();
        p.run("launch.scene", R"({"scene": "sc_1"})");
        CHECK(live.mostPrimesUntil(100000) <= (gains > 32 ? kStartBlock / 64 : 0));
        CHECK(detail::launchSparesTaken() - taken == 2);
        const std::vector<LaunchLogEntry> log = p.app->engine()->launchLog();
        REQUIRE(log.size() == 3);
        for (const LaunchLogEntry& e : log) {
            CHECK(e.runningFrame == 0);
            CHECK(e.anchorSample == 0);
        }
        const std::vector<float> heard = live.stop();
        const auto [worst, first] =
            compare(heard, live.latency, replay(p, 2.0, log, kStartBlock), 0, 90000);
        INFO("first at " << first);
        CHECK(worst == 0.0);
    }
}

TEST_CASE("a clip playing since before a seek is primed ahead for a change of the trajectory" *
          doctest::description("rt")) {
    // Its newest log entry lies in an earlier epoch: it plays on unanchored.
    Project p;
    threeTracks(p);
    AppLive live(p, kInCallback, kStartBlock, 48000 * 6);
    p.run("launch.clip", R"({"clip": "cl_2"})");
    live.until(20000);
    p.run("transport.seek", R"({"seconds": 3.0})");
    live.until(40000);
    p.run("env.add", R"({"track": "tr_0", "param": "playrate", "points": [)"
                     R"({"beat": 0, "value": 0.75}, {"beat": 40, "value": 0.95}]})");
    const std::uint64_t taken = detail::launchSparesTaken();
    CHECK(live.mostPrimesUntil(80000) == 0);
    CHECK(detail::launchSparesTaken() - taken == 1);
    CHECK(p.app->engine()->processErrors() == 0);
    live.stop();
}

TEST_CASE("a converter primed for a start is taken only for the reading it was primed for") {
    // The plan starts at device 96000 with its loop on; the executor's own
    // loop, the launch and its anchor decide what is read there. A miss starts
    // cold, and either way the samples are the cold start's.
    Project p;
    twoTracks(p);
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
    const model::Session s = p.app->head();
    constexpr std::int64_t hand = 96000;
    const LoopRange prepared{48000, 100000, true};
    enum class Reads { SamePlaying, OtherAnchor, Launched, OtherLoop, NoLoop };
    const auto play = [&](Reads reads, bool spare, std::uint64_t& taken) {
        InstancePool pool = makePool();
        MediaCache media;
        auto plan = detail::compile(s, pool, 0, kStartBlock).value();
        plan.media = &media;
        plan.projectDir = p.app->projectDir();
        REQUIRE(detail::prepare(plan, s));
        REQUIRE(detail::prepareRateSources(plan, hand, double(hand), &prepared));
        auto& node = *std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                   [](const auto& n) { return n.id == id("tr_2"); });
        if (spare) {
            detail::primeStartSpare(plan, node, id("cl_2"), 12000, detail::StartsAs::Going, hand);
            REQUIRE(node.launchSpares[0]);
        }
        for (auto* instance : plan.instances) REQUIRE(instance->startProcessing());
        detail::LaunchAction a;
        a.kind = detail::LaunchState::Kind::Clip;
        a.player = detail::playerOf(node, id("cl_2"));
        a.anchorSample = reads == Reads::OtherAnchor ? 12001
                         : reads == Reads::Launched  ? hand
                                                     : 12000;
        detail::applyLaunch(node, a);
        if (reads != Reads::Launched) detail::seekPlan(plan, hand);
        const LoopRange loop = reads == Reads::OtherLoop ? LoopRange{48000, 100001, true}
                               : reads == Reads::NoLoop  ? LoopRange{}
                                                         : prepared;
        const std::uint64_t before = detail::launchSparesTaken();
        std::vector<float> out;
        for (std::int64_t pos = hand; pos < hand + 12000;) {
            const std::uint32_t n = detail::rateUntil(plan, pos, kStartBlock, loop, NodeClass::All);
            REQUIRE(detail::processBlock(plan, pos, n, true, &loop));
            const auto& master = plan.nodes[plan.mainMaster].post;
            out.insert(out.end(), master.l.begin(), master.l.begin() + n);
            pos += n;
        }
        taken = detail::launchSparesTaken() - before;
        for (auto* instance : plan.instances) instance->stopProcessing();
        return out;
    };
    for (const Reads reads : {Reads::SamePlaying, Reads::OtherAnchor, Reads::Launched,
                              Reads::OtherLoop, Reads::NoLoop}) {
        INFO("reads " << int(reads));
        std::uint64_t taken = 0, none = 0;
        const auto primed = play(reads, true, taken);
        const auto cold = play(reads, false, none);
        CHECK(taken == (reads == Reads::SamePlaying ? 1 : 0));
        CHECK(none == 0);
        CHECK(primed == cold);
        CHECK(std::any_of(cold.begin(), cold.end(), [](float x) { return std::fabs(x) > 1e-3f; }));
    }
}
