// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Launched audio clips with take FX under a pitch-keeping master playrate
// (ADR-0097, revised 2026-11-29): the clip's source reads through a stretch
// converter into its take chain, the chain's input the launch lead ahead;
// a launch warms a second converter up (TakeChain::clipWarm) from the lead
// plus the warm-up before its switch, and the input takes it with its
// history. Live is the offline replay bit for bit, the warm-up primes once
// per 64 frames, and the converters carry over plan swaps and trajectory
// changes as a plain clip's do. Its own ctest entry.
#include <array>
#include <cmath>

#include "clip_player_support.h"
#include "engine_test_access.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

// An audio clip on `track` in `scene` (the ramp, 0.75 s) whose take plays
// through the gain fixture at -6 dB, then `latent - 1` more at 0 dB, each
// with 64 samples of latency: a lead of 64 x `latent`. Its id and its first
// take FX's.
std::pair<std::string, std::string> chainedClip(Project& p, const char* track, const char* scene,
                                                const char* file, int latent = 2) {
    auto args = j("{}");
    args["track"] = track;
    args["scene"] = scene;
    args["audio_file"] = p.ramp(file, 48000).string();
    const std::string clip = p.runArgs("clip.add", args)["clip"].asString();
    auto length = j(R"({"length": 0.75})");
    length["clip"] = clip;
    p.runArgs("clip.set", length);
    auto fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
    fx["take"] = takeOf(p, clip.c_str());
    const std::string fxId = p.runArgs("fx.add", fx)["fx"].asString();
    auto patch = j(R"({"patch": {"params": {"latency": "short", "gain": -6}}})");
    patch["fx"] = fxId;
    p.runArgs("fx.patch.merge", patch);
    for (int k = 1; k < latent; ++k) {
        patch = j(R"({"patch": {"params": {"latency": "short"}}})");
        patch["fx"] = p.runArgs("fx.add", fx)["fx"].asString();
        p.runArgs("fx.patch.merge", patch);
    }
    return {clip, fxId};
}

// twoTracks with cl_3, chained (a lead of 128), on tr_2 in sc_2 (beside
// cl_2, plain).
std::string chainedTracks(Project& p, int latent = 2) {
    twoTracks(p);
    const auto [clip, fx] = chainedClip(p, "tr_2", "sc_2", "chained.wav", latent);
    REQUIRE(clip == "cl_3");
    return fx;
}

// A route moving `fx`'s gain from a rack on a track of its own (tr_3):
// Transport's `playing` into a Mod Out, so tr_2's clip chain is modulated
// (ADR-0096 M5) and its launches enter the chain early (G1).
void modulate(Project& p, const std::string& fx) {
    p.run("track.add", R"({"name": "Mods"})");                        // tr_3
    p.run("rack.add", R"({"track": "tr_3"})");                        // rk_1, mo_1 its Out
    p.run("module.add", R"({"rack": "rk_1", "type": "mod_out"})");    // mo_2
    p.run("module.add", R"({"rack": "rk_1", "type": "transport"})");  // mo_3
    p.run("cable.add", R"({"from": "mo_3.playing", "to": "mo_2.in_1"})");
    json::Value add = j(R"({"source": {"module": "mo_2", "input": "in_1"}, "depth": 0.25})");
    add["target"] = json::Value::object();
    add["target"]["fx"] = fx;
    add["target"]["param"] = "gain";
    p.runArgs("modulation.add", add);
}

detail::Node& nodeOf(detail::Plan& plan, const char* track) {
    return *std::find_if(plan.nodes.begin(), plan.nodes.end(),
                         [&](const auto& n) { return n.id == id(track); });
}

}  // namespace

TEST_CASE("a launched audio clip with take FX under a pitch-keeping playrate plays as the replay" *
          doctest::description("rt")) {
    // tr_2 under a pitch-keeping 0.75: cl_3 (through its take chain) on bar
    // 2, cl_2 (plain) on bar 3, cl_3 again on bar 4 and relaunched on bar 5,
    // stopped on bar 6. Each launch of cl_3 warms its chain's second
    // converter up from its lead (128) plus launchWarm before its switch,
    // the same live and offline, so live is the replay bit for bit, at both
    // block sizes, under the rate envelope, and with the chain modulated.
    enum class Variant { Plain, Envelope, Modulated };
    for (const Variant variant : {Variant::Plain, Variant::Envelope, Variant::Modulated}) {
        Project p;
        const std::string fx = chainedTracks(p);
        if (variant == Variant::Modulated) modulate(p, fx);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        if (variant == Variant::Envelope)
            p.run("env.add", R"({"track": "tr_0", "param": "playrate", "points": [)"
                             R"({"beat": 0, "value": 1}, {"beat": 8, "value": 0.6}]})");
        const model::Session s = p.app->head();
        // The bars' running frames: 128000 apart at 0.75; under the
        // envelope (1 down to 0.6 over beats 0 to 8, then 0.6) 24000 x -20 x
        // ln(1 - 0.05 b) frames to beat b <= 8, then 40000 a beat.
        const bool envelope = variant == Variant::Envelope;
        const std::array<std::int64_t, 5> bars =
            envelope ? std::array<std::int64_t, 5>{107107, 245193, 405193, 565193, 725193}
                     : std::array<std::int64_t, 5>{128000, 256000, 384000, 512000, 640000};
        const std::int64_t frames = bars[4] + 50000 + 16384;
        const double seconds = envelope ? 12.5 : 10.5;
        Replays replays;
        for (const std::uint32_t block : {128u, 512u})
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
                if (variant != Variant::Plain && block != 128) continue;
                INFO("variant " << int(variant) << ", block " << block << ", anticipative "
                                << options.anticipative);
                Engine::LaunchRequest stop = backTo("tr_2");
                stop.action = LaunchLogEntry::Action::Stop;
                const std::vector<Step> steps{{20, {request("tr_2", "cl_3")}},
                                              {(bars[0] + 4000) / block, {request("tr_2", "cl_2")}},
                                              {(bars[1] + 4000) / block, {request("tr_2", "cl_3")}},
                                              {(bars[2] + 4000) / block, {request("tr_2", "cl_3")}},
                                              {(bars[3] + 4000) / block, {stop}}};
                const Live live = playLive(s, p.app->projectDir(), options, block, frames, steps);
                INFO(live.report);
                REQUIRE(live.log.size() == 5);
                for (std::size_t k = 0; k < 5; ++k) {
                    CHECK(live.log[k].anchorSample == std::int64_t(96000 * (k + 1)));
                    // (The envelope's estimate is within a few frames.)
                    CHECK(std::abs(live.log[k].runningFrame - bars[k]) <= (envelope ? 8 : 0));
                }
                liveIsReplay(s, p.app->projectDir(), live, seconds,
                             static_cast<std::size_t>(bars[4] + 20000), replays);
            }
    }
}

TEST_CASE("a launched take-FX clip's converter warms up ahead of its input, a prime per 64 frames" *
          doctest::description("rt")) {
    // Each launch of cl_3 (bar 2, relaunched on bar 3, cl_2 on bar 4, cl_3
    // on bar 5) warms up once, 45 primes at 48 kHz, no more than two in a
    // callback, from launchWarm plus the chain's lead before its switch: its
    // input reads the lead ahead (384 here, six latent gains), so a warm-up
    // of launchWarm alone would reach the input a prime per 64 frames of
    // lead short, primed there at once (6). Also after a seek, where the
    // device runs ahead of the stream.
    for (const double seek : {0.0, 3.0})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("sought to " << seek << " s, anticipative " << options.anticipative);
            Project p;
            chainedTracks(p, 6);
            p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
            AppLive live(p, options, 128, 48000 * 13);
            if (seek > 0) {
                auto a = j("{}");
                a["seconds"] = seek;
                p.runArgs("transport.seek", a);
                live.until(8 * 128);
            }
            REQUIRE(p.app->transport("play"));
            live.until(40 * 128);
            const char* order[] = {"cl_3", "cl_3", "cl_2", "cl_3"};
            std::size_t pressed = 0;
            std::uint64_t most = 0, total = 0;
            std::uint64_t counted = detail::stretchPrimes();
            for (std::int64_t c = 41; c <= 560000 / 128; ++c) {
                // Each pressed once the one before has switched.
                if (c % 8 == 0 && pressed < 4 && p.app->engine()->launchLog().size() == pressed) {
                    json::Value press = json::Value::object();
                    press["clip"] = order[pressed++];
                    p.runArgs("launch.clip", press);
                }
                live.until(c * 128);
                const std::uint64_t now = detail::stretchPrimes();
                const std::uint64_t d = now - counted;
                counted = now;
                total += d;
                most = std::max(most, d);
            }
            const auto log = p.app->engine()->launchLog();
            REQUIRE(log.size() == 4);
            for (std::size_t k = 0; k < 4; ++k) CHECK(log[k].clip == id(order[k]));
            CHECK(log[0].runningFrame == (seek > 0 ? 64000 : 128000));
            CHECK(p.app->engine()->processErrors() == 0);
            INFO("most primes in one callback " << most << ", " << total << " in all");
            CHECK(total == 4 * 45);  // a warm-up each, no cold start
            if (!options.anticipative) CHECK(most <= 2);
            ChangeRun run;
            run.heard = live.stop();
            run.latency = live.latency + (seek > 0 ? 8 * 128 : 0);  // the cycles before play
            // Each plays (cl_3 at -6 dB, its ramp's first 22500 song frames
            // reaching about 0.0076 alone).
            for (const LaunchLogEntry& e : log)
                CHECK(loudest(run, e.runningFrame + 3000, e.runningFrame + 30000) > 0.005);
        }
}

TEST_CASE("a take-FX clip's converters carry over a plan swap during its warm-up and its play" *
          doctest::description("rt")) {
    // A swap that keeps the rate (a track added) handed over inside cl_3's
    // warm-up (from 124928), and another while it plays, carry its chain's
    // converters with their history: the warm-up is not started again (45
    // primes in all) and what plays is the replay bit for bit.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        Project p;
        chainedTracks(p);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        AppLive live(p, options, 128, 48000 * 7 + 16384);
        REQUIRE(p.app->transport("play"));
        live.until(20 * 128);
        p.run("launch.clip", R"({"clip": "cl_3"})");  // bar 2: running frame 128000
        // The swap reaches the executors about this long after the edit
        // (as the shift case in test_clip_player_rate_stretch.cpp).
        const std::int64_t lag = options.anticipative ? 9793 : 9601;
        const std::uint64_t start = detail::stretchPrimes();
        std::uint64_t most = 0;
        const auto run = [&](std::int64_t to) {
            for (std::int64_t c = live.cycles + 1; c <= to / 128; ++c) {
                const std::uint64_t before = detail::stretchPrimes();
                live.until(c * 128);
                most = std::max(most, detail::stretchPrimes() - before);
            }
        };
        run(128000 - lag - 1500);
        p.run("track.add", R"({"name": "Empty"})");
        const std::int64_t handAt = EngineTestAccess::latestPlan(*p.app->engine()).handAt;
        INFO("handed over at " << handAt);
        CHECK(handAt > 128000 - 2944 - 128);
        CHECK(handAt < 128000);
        run(128000 + 24000);
        p.run("track.add", R"({"name": "Empty 2"})");
        run(300000);
        const std::uint64_t total = detail::stretchPrimes() - start;
        const std::vector<LaunchLogEntry> log = p.app->engine()->launchLog();
        REQUIRE(log.size() == 1);
        CHECK(log[0].runningFrame == 128000);
        CHECK(p.app->engine()->processErrors() == 0);
        INFO("most primes in one callback " << most << ", " << total << " in all");
        CHECK(total == 45);
        if (!options.anticipative) CHECK(most <= 2);
        const std::vector<float> heard = live.stop();
        const std::vector<float> offline = replay(p, 7.0, log, 128);
        const auto [worst, first] = compare(heard, live.latency, offline, 0, 290000);
        CHECK(worst == 0.0);
        CHECK(first == -1);
    }
}

TEST_CASE("a plan that moves a track's shift during a take-FX clip's warm-up keeps the warm-up" *
          doctest::description("rt")) {
    // As review round 157 F1's case for a plain clip: tr_3 holds only cl_4,
    // chained, and a latent gain added to tr_3 inside its warm-up moves its
    // shift. The warm-up's switch is the bare stream target, so the new plan
    // reads it at the same frame: 45 primes in all, two a callback at most.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        Project p;
        twoTracks(p);
        p.run("track.add", R"({"name": "Clips"})");  // tr_3
        const auto [clip, fx] = chainedClip(p, "tr_3", "sc_1", "clip4.wav");
        REQUIRE(clip == "cl_3");
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        AppLive live(p, options, 128, 48000 * 6);
        REQUIRE(p.app->transport("play"));
        live.until(20 * 128);
        p.run("launch.clip", R"({"clip": "cl_3"})");  // bar 2: running frame 128000
        const std::int64_t lag = options.anticipative ? 9793 : 9601;
        const std::uint64_t start = detail::stretchPrimes();
        std::uint64_t most = 0;
        const auto run = [&](std::int64_t to) {
            for (std::int64_t c = live.cycles + 1; c <= to / 128; ++c) {
                const std::uint64_t before = detail::stretchPrimes();
                live.until(c * 128);
                most = std::max(most, detail::stretchPrimes() - before);
            }
        };
        run(128000 - lag - 1500);
        const auto shiftOf = [&] {
            const detail::Plan& plan = EngineTestAccess::latestPlan(*p.app->engine());
            return std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                [](const auto& n) { return n.id == id("tr_3"); })
                ->timelineShift;
        };
        const std::int64_t before = shiftOf();
        const std::string added =
            p.run("fx.add", R"({"track": "tr_3", "plugin": "com.suppleaudio.test.gain"})")["fx"]
                .asString();
        auto patch = j(R"({"patch": {"params": {"latency": "short"}}})");
        patch["fx"] = added;
        p.runArgs("fx.patch.merge", patch);
        const std::int64_t handAt = EngineTestAccess::latestPlan(*p.app->engine()).handAt;
        INFO("tr_3's shift " << before << " then " << shiftOf() << ", handed over at " << handAt);
        CHECK(shiftOf() != before);
        CHECK(handAt > 128000 - 2944 - 128);
        CHECK(handAt < 128000);
        run(200000);
        const std::uint64_t total = detail::stretchPrimes() - start;
        const auto log = p.app->engine()->launchLog();
        REQUIRE(log.size() == 1);
        CHECK(log[0].runningFrame == 128000);
        CHECK(p.app->engine()->processErrors() == 0);
        INFO("most primes in one callback " << most << ", " << total << " in all");
        CHECK(total == 45);  // one warm-up, not started again
        if (!options.anticipative) CHECK(most <= 2);
        ChangeRun heard;
        heard.heard = live.stop();
        heard.latency = live.latency;
        CHECK(loudest(heard, 131000, 160000) > 0.01);  // cl_3 plays
    }
}

TEST_CASE("a take-FX clip playing across a change of the trajectory stays continuous" *
          doctest::description("rt")) {
    // S3 step D4 for a chain's input: cl_3 plays from bar 2 and a rate
    // envelope reaches it at running frame 200000. Its input's old reading
    // plays to the switch S and crossfades into the new one, primed at its
    // first use, a warm-up's primes (45) in one callback; the step there is
    // the material's own. Restarted cold it would click.
    const auto changeRun = [](const EngineOptions& options, bool change,
                              std::vector<std::pair<std::int64_t, std::uint64_t>>* primes) {
        Project p;
        chainedTracks(p);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        AppLive live(p, options, 128, 48000 * 6 + 16384);
        REQUIRE(p.app->transport("play"));
        live.until(20 * 128);
        p.run("launch.clip", R"({"clip": "cl_3"})");  // bar 2
        live.until(150016);
        for (std::int64_t c = 150016 / 128 + 1; c <= 280064 / 128; ++c) {
            if (change && c * 128 == 200064)
                p.run("env.add", R"({"track": "tr_0", "param": "playrate", "points": [)"
                                 R"({"beat": 0, "value": 0.75}, {"beat": 40, "value": 0.95}]})");
            const std::uint64_t before = detail::stretchPrimes();
            live.until(c * 128);
            if (const std::uint64_t d = detail::stretchPrimes() - before; d > 0 && primes)
                primes->push_back({c * 128, d});
        }
        CHECK(p.app->engine()->processErrors() == 0);
        ChangeRun out;
        out.heard = live.stop();
        out.latency = live.latency;
        return out;
    };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        std::vector<std::pair<std::int64_t, std::uint64_t>> primes;
        const ChangeRun same = changeRun(options, false, nullptr);
        const ChangeRun moved = changeRun(options, true, &primes);
        std::int64_t first = -1;
        for (std::int64_t k = 0; k < 280000; ++k)
            if (same.heard[std::size_t(k + same.latency)] !=
                moved.heard[std::size_t(k + moved.latency)]) {
                first = k;
                break;
            }
        REQUIRE(first >= 200000);  // nothing changes before the change
        const double atSwitch = largestStep(moved, first - 200, first + 3000);
        const double own = std::max(largestStep(same, first - 200, first + 3000),
                                    largestStep(moved, first + 20000, first + 40000));
        INFO("first change at " << first << ", largest step there " << atSwitch
                                << ", the material's own " << own);
        CHECK(atSwitch <= 1.5 * own);
        CHECK(loudest(moved, first + 3000, first + 40000) > 0.01);  // it plays on
        if (options.anticipative) continue;
        // The change's primes: tr_2's chain input alone (cl_3 plays), once.
        REQUIRE(primes.size() == 1);
        CHECK(primes[0].second == 45u);
        CHECK(primes[0].first > 200064);
    }
}

TEST_CASE("a take-FX clip's warm-up across a change of the trajectory" *
          doctest::description("rt")) {
    // carryLaunchAcross on a chain's two readers, each by the reading it
    // holds. cl_3's launch warming up on its chain's clipWarm, ten primes
    // done: switching 2000 frames after the change's S, it starts again on
    // the new trajectory primed as far as it had come; switching 2000
    // before S, its reading goes on as the previous plan's and the reader
    // is seeked for S. cl_2 (plain) playing meanwhile: the warm-up switching
    // first, reader 0 reads the old trajectory alone.
    for (const bool first : {false, true}) {
        INFO("the warm-up switches " << (first ? "before" : "after") << " S");
        Project p;
        chainedTracks(p);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        const model::Session before = p.app->head();
        p.run("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": true})");
        const model::Session after = p.app->head();
        InstancePool pool = makePool();
        MediaCache media;
        const auto planOf = [&](const model::Session& s) {
            auto plan = detail::compile(s, pool, 0, 128).value();
            plan.media = &media;
            plan.projectDir = p.app->projectDir();
            REQUIRE(detail::prepare(plan, s));
            return plan;
        };
        auto from = planOf(before);
        auto to = planOf(after);
        REQUIRE(detail::prepareRateSources(from, 0, 0.0, nullptr));
        from.timelines[0]->ensure(80000);
        REQUIRE(detail::configureRateTransition(to, &from, *from.timelines[0], 36000));
        REQUIRE(to.rateControlsChanged);
        const std::int64_t S = to.rateSwitchDevice;
        REQUIRE(S > 36000);
        to.timelines[0]->ensure(S + 20000);
        detail::Node& old = nodeOf(from, "tr_2");
        detail::Node& node = nodeOf(to, "tr_2");
        REQUIRE_FALSE(old.live);
        REQUIRE(old.timelineShift == 0);
        const int chained = detail::playerOf(old, id("cl_3"));
        const int plain = detail::playerOf(old, id("cl_2"));
        REQUIRE(chained >= 0);
        REQUIRE(plain >= 0);
        const auto& pc = old.players[static_cast<std::size_t>(chained)];
        REQUIRE(pc.chain >= 0);
        CHECK(old.launchLead == 128);
        CHECK(detail::launchWarmLead(old, detail::LaunchState::Kind::Clip, chained) ==
              old.launchWarm + 128);
        CHECK(detail::launchEarly(old, detail::LaunchState::Kind::Clip, chained) ==
              old.launchWarm + 128);
        CHECK(detail::launchEarly(old, detail::LaunchState::Kind::Clip, plain) == old.launchWarm);
        // cl_2 plays, from bar 1, on reader 0, seeked and primed.
        old.launch.kind = detail::LaunchState::Kind::Clip;
        old.launch.player = plain;
        old.launch.anchorSample = 0;
        detail::PlayerReader& playing = old.launchReaders[0];
        playing.player = &old.players[static_cast<std::size_t>(plain)];
        playing.anchor = 0;
        playing.startQuantum = 0;
        playing.primes = 45;
        // cl_3's launch warming up on its chain's clipWarm.
        const std::int64_t warmSwitch = first ? S - 2000 : S + 2000;
        old.launchWarmValid = true;
        old.launchWarmNext.kind = detail::LaunchState::Kind::Clip;
        old.launchWarmNext.player = chained;
        old.launchWarmNext.anchorSample = 96000;
        old.launchWarmAt = warmSwitch;  // the slot's target (no seek: the device frame)
        detail::TakeChain& oldChain = old.takeChains[static_cast<std::size_t>(pc.chain)];
        detail::PlayerReader& warming = oldChain.clipWarm;
        REQUIRE(warming.state);
        REQUIRE(warming.state->preserve);
        warming.player = &pc;
        warming.anchor = 96000;
        warming.startQuantum = detail::quantumAt(from, warmSwitch);
        warming.primes = 10;
        detail::carryRateSources(from, to, NodeClass::All);
        const int now = detail::playerOf(node, id("cl_3"));
        REQUIRE(now >= 0);
        const auto& pn = node.players[static_cast<std::size_t>(now)];
        REQUIRE(pn.chain >= 0);
        const detail::PlayerReader& r =
            node.takeChains[static_cast<std::size_t>(pn.chain)].clipWarm;
        CHECK(r.player == &pn);
        CHECK(r.anchor == 96000);
        const detail::PlayerReader& reader0 = node.launchReaders[0];
        CHECK(reader0.previousLive);
        if (first) {
            // Its reading goes on to S as the previous plan's, and the reader
            // takes it on the new trajectory from S.
            CHECK(r.previousLive);
            CHECK_FALSE(r.previousOnly);
            REQUIRE(r.previous);
            CHECK(r.previous->primes == 10);
            CHECK(r.startQuantum == detail::quantumAt(to, S));
            CHECK(reader0.previousOnly);  // cl_2 reads the old trajectory alone
        } else {
            CHECK_FALSE(r.previousLive);  // not the previous plan's reading
            CHECK(r.startQuantum == detail::quantumAt(to, warmSwitch));
            CHECK(r.primes == 10);  // as far as it had come
            CHECK_FALSE(reader0.previousOnly);
        }
    }
}
