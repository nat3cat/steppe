// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A launch reader crossfades from the old trajectory to a new one. Only an
// exact match may reuse a stretch converter primed on the control thread.
#include <chrono>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

#include "launcher/clip_player_support.h"
#include "playback/plan_compile.h"
#include "playback/reads_on.h"
#include "playrate/rate_sources.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {
enum class Change { Envelope, ToTape, FromTape };
ChangeRun changeRun(const EngineOptions& options, std::uint32_t block, Change kind, bool change,
                    std::int64_t at) {
    Project p;
    twoTracks(p);
    p.run("transport.playrate.set", kind == Change::FromTape
                                        ? R"({"rate": 0.75, "preserve_pitch": false})"
                                        : R"({"rate": 0.75, "preserve_pitch": true})");
    AppLive live(p, options, block, 48000 * 6 + 16384);
    REQUIRE(p.app->transport().play());
    live.until(20 * 128);
    p.run("launch.clip", R"({"clip": "cl_2"})");  // bar 2
    live.until(at);
    if (change) switch (kind) {
            case Change::Envelope:
                p.run("env.add", R"({"track": "tr_0", "param": "playrate", "points": [)"
                                 R"({"beat": 0, "value": 0.75}, {"beat": 40, "value": 0.95}]})");
                break;
            case Change::ToTape:
                p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": false})");
                break;
            case Change::FromTape:
                p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
                break;
        }
    live.until(at + 80000);
    CHECK(p.app->engine()->processErrors() == 0);
    ChangeRun out;
    out.heard = live.stop();
    out.latency = live.latency;
    return out;
}
}  // namespace

TEST_CASE("launched audio stays continuous across a change of the trajectory" *
          doctest::description("rt")) {
    // cl_2 plays from bar 2; at running frame 200000 a compiled change (a
    // rate envelope; preserve pitch off; preserve pitch on) reaches it. The
    // old reading plays to the switch and crossfades into the new one: a cold
    // restart would click at about ten times the material's own step. Each
    // change at block 128, the envelope also at 32 (under a quantum) and 512;
    // by default in the executors `executors` names (1: in the callback, 2:
    // anticipative, 3: both), in both with SUPPLE_TESTS_FULL=1.
    struct Case {
        Change kind;
        std::uint32_t block;
        int executors;
    };
    // The run without a change, by whether it starts on tape, its block and
    // executor: the same for an envelope and a change to tape.
    std::map<std::tuple<bool, std::uint32_t, bool>, ChangeRun> unchanged;
    for (const Case c : {Case{Change::Envelope, 128, 3}, Case{Change::ToTape, 128, 1},
                         Case{Change::FromTape, 128, 2}, Case{Change::Envelope, 32, 1},
                         Case{Change::Envelope, 512, 2}})
        for (const EngineOptions& options : {kInCallback, kAnticipative}) {
            if (!fullSet() && !(c.executors & (options.anticipative ? 2 : 1))) continue;
            INFO("change " << int(c.kind) << ", block " << c.block << ", anticipative "
                           << options.anticipative);
            const auto key = std::tuple{c.kind == Change::FromTape, c.block, options.anticipative};
            auto found = unchanged.find(key);
            if (found == unchanged.end())
                found = unchanged.emplace(key, changeRun(options, c.block, c.kind, false, 200000))
                            .first;
            const ChangeRun& same = found->second;
            const ChangeRun moved = changeRun(options, c.block, c.kind, true, 200000);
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
        }
}

namespace {
// Nonzero prime counts keyed by the last frame of the callback.
using Primes = std::vector<std::pair<std::int64_t, std::uint64_t>>;
Primes primesPerCallback(AppLive& live, std::int64_t to,
                         const std::function<void(std::int64_t)>& at = {}) {
    REQUIRE_FALSE(live.options.anticipative);
    Primes out;
    while (live.cycles < to / live.block) {
        const auto frame = (live.cycles + 1) * live.block;
        if (at) at(frame);
        if (const auto n = live.stepPrimes()) out.emplace_back(frame, n);
    }
    return out;
}
void addEnvelope(Project& p) {
    p.run("env.add", R"({"track": "tr_0", "param": "playrate", "points": [)"
                     R"({"beat": 0, "value": 0.75}, {"beat": 40, "value": 0.95}]})");
}
// The first stream frame over [from, to) where two runs differ, or -1.
std::int64_t firstDifference(const ChangeRun& a, const ChangeRun& b, std::int64_t to,
                             std::int64_t from = 0) {
    for (std::int64_t k = from; k < to; ++k)
        if (a.heard[std::size_t(k + a.latency)] != b.heard[std::size_t(k + b.latency)]) return k;
    return -1;
}
}  // namespace

TEST_CASE("a trajectory change primes launched audio ahead, none inside the callback" *
          doctest::description("rt")) {
    // A late preparation retry moves S. It must rebuild the spare for the
    // final switch, still with zero primes in the callback.
    struct Case {
        int tracks;  // 0: no change, one track
        int late = 0;
        bool beforeService = false;
    };
    ChangeRun baseline;
    for (const Case c : {Case{0}, Case{1}, Case{2}, Case{1, 1}, Case{1, 0, true}}) {
        INFO("tracks " << c.tracks << ", late attempts " << c.late << ", before service "
                       << c.beforeService);
        Project p;
        twoTracks(p);
        if (c.tracks == 2) {
            p.run("track.add", R"({"name": "Loop 2"})");  // tr_3, as tr_2
            auto args = j(R"({"track": "tr_3", "scene": "sc_1"})");
            args["audio_file"] = p.ramp("clip3.wav", 48000).string();
            p.runArgs("clip.add", args);  // cl_3
            p.run("fx.add", R"({"track": "tr_3", "plugin": "com.suppleaudio.test.gain"})");
            p.run("fx.patch.merge", R"({"fx": "fx_3", "patch": {"params": {"latency": "short"}}})");
        }
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        constexpr std::uint32_t block = 128;
        AppLive live(p, kInCallback, block, 48000 * 6 + 16384);
        REQUIRE(p.app->transport().play());
        live.until(20 * block);
        p.run("launch.clip", R"({"clip": "cl_2"})");
        if (c.tracks == 2) p.run("launch.clip", R"({"clip": "cl_3"})");
        if (c.beforeService) {
            live.advance(
                199936);  // The callback played the launch, but no tick has drained its ack.
            REQUIRE(p.app->engine()->launchLog().empty());
        } else {
            CHECK(live.mostPrimesUntil(150016) <= 2u * std::max(c.tracks, 1));
        }
        std::int64_t S = INT64_MIN;
        const Primes around = primesPerCallback(live, 280064, [&](std::int64_t f) {
            if (c.tracks == 0 || f != 200064) return;
            lateAttemptsForTests(*p.app->engine(), c.late);
            addEnvelope(p);
            if (c.beforeService) CHECK(p.app->engine()->launchLog().size() == 1);
            lateAttemptsForTests(*p.app->engine(), 0);
            S = preparedSwitchForTests(*p.app->engine());
        });
        CHECK(p.app->engine()->processErrors() == 0);
        ChangeRun run;
        run.heard = live.stop();
        run.latency = live.latency;
        CHECK(around.empty());
        if (c.tracks == 0) {
            baseline = run;
            continue;
        }
        INFO("S " << S);
        if (c.late == 0)
            CHECK(S == 209600);
        else
            CHECK(S >= 209600 + detail::kRateQuantum);
        // The material's own step just before S (earlier, the clips' own loop
        // restarts step further).
        CHECK(largestStep(run, S - 200, S + 3000) <= 1.5 * largestStep(run, S - 3000, S - 200));
        if (c.tracks != 1) continue;
        // Against the run without a change: the same latency, and nothing
        // changes before S or long after it (the crossfade starts there).
        REQUIRE(run.latency == baseline.latency);
        const std::int64_t first = firstDifference(baseline, run, 280000);
        INFO("first change at " << first);
        CHECK(first >= S);
        CHECK(first < S + 480);  // smoothFrames at 48 kHz
    }
}

TEST_CASE("launches after a trajectory change still warm up" * doctest::description("rt")) {
    // The reader that held the clip playing at the change comes back as
    // reader 2 two launches later, and must not warm into its previous
    // reading then. Three launches after an envelope edit warm up, two primes
    // a callback at most, the change's own at S (209600) included: primed
    // ahead on the main thread, none in its callback.
    Project p;
    twoTracks(p);
    auto args = j(R"({"track": "tr_2", "scene": "sc_2"})");
    args["audio_file"] = p.ramp("second.wav", 48000).string();
    p.runArgs("clip.add", args);  // cl_3
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
    constexpr std::uint32_t block = 128;
    AppLive live(p, kInCallback, block, 48000 * 16 + 16384);
    REQUIRE(p.app->transport().play());
    live.until(20 * block);
    p.run("launch.clip", R"({"clip": "cl_2"})");
    live.until(150016);
    const char* order[] = {"cl_3", "cl_2", "cl_3"};
    std::size_t pressed = 0;
    const Primes primes = primesPerCallback(live, 600064, [&](std::int64_t f) {
        if (f == 200064) addEnvelope(p);
        if (f % 1024 == 0) p.app->engine()->service();
        // Each pressed once the one before has switched (a bar each).
        if (f > 215000 && pressed < 3 && p.app->engine()->launchLog().size() == pressed + 1)
            p.run("launch.clip", std::string(R"({"clip": ")") + order[pressed++] + R"("})");
    });
    const auto log = p.app->engine()->launchLog();
    CHECK(p.app->engine()->processErrors() == 0);
    live.stop();
    REQUIRE(log.size() == 4);
    for (std::size_t k = 1; k < 4; ++k) CHECK(log[k].clip == id(order[k - 1]));
    for (const auto& [frame, n] : primes) {
        INFO("primes " << n << " in the callback to " << frame);
        CHECK(n <= 2);
    }
}

namespace {
struct RelaunchRun {
    ChangeRun run;
    Primes primes;  // inside each callback from the edit on
    std::int64_t S = INT64_MIN;
    std::vector<LaunchLogEntry> log;
};
// cl_2 launched for bar 3 (running frame 256000), pressed at 200064; with
// `playing`, it already plays from bar 2, so this relaunches it. The
// envelope is added at 251136, before the relaunch's warm-up (from 252544)
// and switch (its entry is logged as it switches); S, about 9600 frames
// later, comes after both.
RelaunchRun relaunchRun(bool playing) {
    Project p;
    twoTracks(p);
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
    constexpr std::uint32_t block = 128;
    AppLive live(p, kInCallback, block, 48000 * 7 + 16384);
    REQUIRE(p.app->transport().play());
    live.until(20 * block);
    if (playing) p.run("launch.clip", R"({"clip": "cl_2"})");  // bar 2
    live.until(200064);
    p.run("launch.clip", R"({"clip": "cl_2"})");  // bar 3
    constexpr std::int64_t edit = 251136;
    live.until(edit);
    addEnvelope(p);
    RelaunchRun out;
    out.S = preparedSwitchForTests(*p.app->engine());
    out.primes = primesPerCallback(live, 330112);
    out.log = p.app->engine()->launchLog();
    CHECK(p.app->engine()->processErrors() == 0);
    out.run.heard = live.stop();
    out.run.latency = live.latency;
    return out;
}
}  // namespace

TEST_CASE("a reading primed ahead for a launch replaced before S is not taken" *
          doctest::description("rt")) {
    // When the edit is prepared, the launch log still points to bar 2.
    // Bar 3 starts before S. Once the outgoing bar has faded, the samples
    // and prime counts must match a run that only launched at bar 3.
    const RelaunchRun relaunched = relaunchRun(true);
    const RelaunchRun alone = relaunchRun(false);
    REQUIRE(relaunched.log.size() == 2);
    REQUIRE(alone.log.size() == 1);
    CHECK(relaunched.log[0].clip == id("cl_2"));
    CHECK(relaunched.log[0].runningFrame == 128000);
    for (const LaunchLogEntry& e : {relaunched.log[1], alone.log[0]}) {
        CHECK(e.clip == id("cl_2"));
        CHECK(e.runningFrame == 256000);
    }
    const std::int64_t S = relaunched.S;
    INFO("S " << S);
    REQUIRE(alone.S == S);
    REQUIRE(S > 256000 + 1024 + 3000);  // the relaunch switches first; the windows below
    REQUIRE(S < 256000 + 20000);
    REQUIRE(relaunched.run.latency == alone.run.latency);
    CHECK(firstDifference(relaunched.run, alone.run, 330000, 256000 + 1024) == -1);
    CHECK(relaunched.primes == alone.primes);
    std::uint64_t total = 0;
    for (const auto& [frame, n] : relaunched.primes) {
        INFO("primes " << n << " in the callback to " << frame);
        CHECK(n <= kStretchPrimes);
        total += n;
    }
    CHECK(total <= 2u * kStretchPrimes);
    const ChangeRun& run = relaunched.run;
    CHECK(largestStep(run, S - 200, S + 3000) <= 1.5 * largestStep(run, S - 3000, S - 200));
    CHECK(loudest(run, S + 3000, S + 40000) > 0.01);  // it plays on
}

TEST_CASE("a launch spare is taken only against the adopting executor's own loop") {
    // The first audio window applies the executor's loop after adoption. A
    // miss must leave the converter in the same state as a cold handoff.
    Project p;
    twoTracks(p);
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
    const auto nodeOf = [](detail::Plan& plan) -> detail::Node& {
        auto* node = detail::findNode(plan, id("tr_2"));
        REQUIRE(node);
        return *node;
    };
    constexpr std::int64_t anchor = 12000, hand = 36000;
    const LoopRange prepared{0, 60000, true};
    struct Path {
        const char* name;
        NodeClass to, from;
        bool wasLive, live;  // tr_2 in each plan
    };
    const Path paths[] = {
        {"callback", NodeClass::All, NodeClass::All, false, false},
        {"renderer", NodeClass::Rendered, NodeClass::Rendered, false, false},
        {"live region", NodeClass::Live, NodeClass::Live, true, true},
        {"renderer, into the live region", NodeClass::Live, NodeClass::Rendered, false, true}};
    // What the executor applies (nullopt: it cannot say).
    const std::pair<const char*, std::optional<LoopRange>> applied[] = {
        {"none", LoopRange{}},
        {"off, other bounds", LoopRange{0, 50000, false}},
        {"song 0-60000", prepared},
        {"song 0-50000", LoopRange{0, 50000, true}},
        {"unknown", std::nullopt}};
    for (const bool looped : {false, true})
        for (const Path& path : paths) {
            // tr_2 playing cl_2 on reader 0 at the change; with `spare`, its
            // spare primed as prepareRatePlan does from the log.
            const auto arrange = [&](detail::Plan& from, detail::Plan& to, bool spare) {
                REQUIRE(detail::prepareRateSources(from, 0, 0.0, looped ? &prepared : nullptr));
                from.timelines[0]->ensure(60000);
                REQUIRE(detail::configureRateTransition(to, &from, *from.timelines[0], hand));
                REQUIRE(to.rateControlsChanged);
                detail::Node& old = nodeOf(from);
                detail::Node& node = nodeOf(to);
                old.live = path.wasLive;
                node.live = path.live;
                REQUIRE(to.timelines[path.live ? 1 : 0]->looping() == looped);
                const int player = detail::playerOf(old, id("cl_2"));
                REQUIRE(player >= 0);
                old.launch.now.kind = detail::LaunchState::Kind::Clip;
                old.launch.now.player = player;
                old.launch.now.anchorSample = anchor;
                old.launch.now.fade = detail::LaunchState::Fade::None;
                detail::PlayerReader& reading = old.launchReaders[0];
                REQUIRE(reading.state);
                REQUIRE(reading.state->preserve);
                reading.player = &old.players[static_cast<std::size_t>(player)];
                reading.anchor = anchor;
                reading.launchCycle = 0;
                reading.startQuantum = detail::quantumAt(from, 0);  // reading since
                if (!spare) return;
                LaunchLogEntry e;
                e.track = id("tr_2");
                e.action = LaunchLogEntry::Action::Clip;
                e.clip = id("cl_2");
                e.anchorSample = anchor;
                e.songFrame = anchor;
                detail::primeLaunchSpare(to, node, e, false);
                REQUIRE(node.launchSpares[0]);
                REQUIRE(node.launchSpares[0]->player);
                REQUIRE(node.launchSpares[0]->looping == looped);
            };
            auto coldFrom = planOf(before);
            auto coldTo = planOf(after);
            arrange(coldFrom, coldTo, false);
            detail::decideReads(coldFrom, coldTo, path.to, path.from, INT64_MIN);
            detail::carryRateSources(coldFrom, coldTo, path.to, path.from,
                                     &applied[0].second.value());
            const detail::PlayerReader& cold = nodeOf(coldTo).launchReaders[0];
            REQUIRE(cold.previousLive);
            REQUIRE(cold.state);
            REQUIRE_FALSE(cold.state->primed);  // primed at its first use
            for (const auto& [name, loop] : applied) {
                INFO("prepared looping " << looped << ", " << path.name << ", applies " << name);
                auto from = planOf(before);
                auto to = planOf(after);
                arrange(from, to, true);
                detail::Node& node = nodeOf(to);
                detail::decideReads(from, to, path.to, path.from, INT64_MIN);
                detail::carryRateSources(from, to, path.to, path.from, loop ? &*loop : nullptr);
                const bool took = !node.launchSpares[0]->player;
                const detail::PlayerReader& r = node.launchReaders[0];
                CHECK(r.previousLive);
                CHECK(r.anchor == cold.anchor);
                CHECK(r.startQuantum == cold.startQuantum);
                CHECK(r.launchCycle == cold.launchCycle);
                if (took) {
                    const auto quanta = static_cast<std::uint32_t>(
                        (r.state->stretch->lookahead() + detail::kRateQuantum - 1) /
                        detail::kRateQuantum);
                    CHECK(r.primes == quanta);
                    CHECK(r.state->primed);
                } else {
                    CHECK(r.primes == cold.primes);
                    CHECK(r.state->primed == cold.state->primed);
                    CHECK(r.state->quantum == cold.state->quantum);
                }
                // The fold that loop leaves on tr_2's timeline: taken exactly
                // where it is the one the spare primed under.
                bool keeps = false;
                if (loop && path.wasLive == path.live) {
                    detail::PlayrateTimeline& timeline = *to.timelines[path.live ? 1 : 0];
                    timeline.loop(double(loop->start), double(loop->end), loop->active());
                    keeps = timeline.looping() == looped &&
                            (!looped || (timeline.loopStart() == double(prepared.start) &&
                                         timeline.loopEnd() == double(prepared.end)));
                }
                CHECK(took == keeps);
            }
        }
}

TEST_CASE("a loop set while a trajectory change waits for adoption drops the spare primed for it" *
          doctest::description("rt")) {
    // setLoop starts a new epoch. The executor must discard the pending
    // plan, including the converter primed under its old loop. The callback
    // takes one primed for that epoch's start; the renderer primes its own.
    for (const bool loop : {false, true})
        for (const EngineOptions& options : {kInCallback, kAnticipative}) {
            INFO("loop set " << loop << ", anticipative " << options.anticipative);
            Project p;
            twoTracks(p);
            p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
            AppLive live(p, options, 128, 48000 * 7);
            REQUIRE(p.app->transport().play());
            live.until(20 * 128);
            p.run("launch.clip", R"({"clip": "cl_2"})");  // bar 2
            live.until(200064);
            live.settle();
            const std::uint64_t epoch = epochForTests(*p.app->engine());
            const std::uint64_t taken = detail::launchSparesTaken();
            addEnvelope(p);
            REQUIRE(preparedSwitchForTests(*p.app->engine()) != INT64_MIN);
            if (loop) {
                // Over the position (song about 150000): folding there now.
                p.run("transport.loop",
                      R"({"start_seconds": 0, "end_seconds": 5, "enabled": true})");
                CHECK(epochForTests(*p.app->engine()) == epoch + 1);
            }
            live.until(300032);
            CHECK(p.app->engine()->processErrors() == 0);
            CHECK(detail::launchSparesTaken() - taken == (loop && options.anticipative ? 0u : 1u));
            live.stop();
        }
}

TEST_CASE("a trajectory change after another tempo finds the spare primed for it" *
          doctest::description("rt")) {
    // Audio at its own speed lies elsewhere in the song since that tempo: the spare is primed where
    // the clip is now, or the callback would have to prime one itself.
    for (const EngineOptions& options : {kInCallback, kAnticipative}) {
        INFO("anticipative " << options.anticipative);
        Project p;
        twoTracks(p);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        AppLive live(p, options, 128, 48000 * 9);
        REQUIRE(p.app->transport().play());
        live.until(20 * 128);
        p.run("launch.clip", R"({"clip": "cl_2"})");  // bar 2
        live.until(200064);
        p.run("tempo.set", R"({"points": [{"beat": 0, "bpm": 90}], "audio": "keep"})");
        // The song goes on in the old tempo until the plan of the new one is there.
        while (epochForTests(*p.app->engine()) == 1) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            p.app->tick();
        }
        live.until(260096);
        live.settle();
        const std::uint64_t taken = detail::launchSparesTaken();
        addEnvelope(p);
        REQUIRE(preparedSwitchForTests(*p.app->engine()) != INT64_MIN);
        live.until(360064);
        CHECK(p.app->engine()->processErrors() == 0);
        CHECK(detail::launchSparesTaken() - taken == 1);
        live.stop();
    }
}

TEST_CASE("a warming launch placed while a trajectory change is pending waits for its crossfade" *
          doctest::description("rt")) {
    // From the change's adoption until the callback has played its switch S
    // and the crossfade, an audio launch placed then switches at least the
    // crossfade plus its warm-up after S, so it warms on the new trajectory
    // alone. cl_3 (unquantized) is pressed just before S.
    Project p;
    twoTracks(p);
    auto args = j(R"({"track": "tr_2", "scene": "sc_2"})");
    args["audio_file"] = p.ramp("second.wav", 48000).string();
    p.runArgs("clip.add", args);  // cl_3
    p.run("clip.set", R"({"clip": "cl_3", "quantize": "none"})");
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
    constexpr std::uint32_t block = 128;
    AppLive live(p, kInCallback, block, 48000 * 6 + 16384);
    REQUIRE(p.app->transport().play());
    live.until(20 * block);
    p.run("launch.clip", R"({"clip": "cl_2"})");
    live.until(200000);
    p.run("env.add", R"({"track": "tr_0", "param": "playrate", "points": [)"
                     R"({"beat": 0, "value": 0.75}, {"beat": 40, "value": 0.95}]})");
    // The change's switch, on the 64-frame grid (the continuity case sees
    // its first changed sample one frame later, where the crossfade starts).
    const std::int64_t S = 200000 + 9600;
    const std::int64_t warm = kLaunchWarm, smooth = 480;  // launchWarm and smoothFrames at 48 kHz
    live.until(S - 2048);
    p.run("launch.clip", R"({"clip": "cl_3"})");
    live.until(260000);
    const auto log = p.app->engine()->launchLog();
    CHECK(p.app->engine()->processErrors() == 0);
    live.stop();
    REQUIRE(log.size() == 2);
    CHECK(log[1].clip == id("cl_3"));
    CHECK(log[1].runningFrame >= S + smooth + warm);
    CHECK(log[1].runningFrame < S + smooth + warm + 2 * block);
}

TEST_CASE("the old trajectory is kept through an outgoing launch's crossfade at the slowest rate") {
    // An outgoing reading may read the old trajectory through its switch
    // crossfade, 240 song samples, 960 frames at 0.25, past S; rateSafeDevice
    // keeps the next change from being adopted until then, when either plan
    // has launched audio under stretch (a switch to tape included), and stays
    // at the items' crossfade otherwise.
    Project p;
    twoTracks(p);
    const auto session = [&](const char* rate) {
        p.run("transport.playrate.set", rate);
        return p.app->head();
    };
    const model::Session kept = session(R"({"rate": 0.75, "preserve_pitch": true})");
    const model::Session tape = session(R"({"rate": 0.75, "preserve_pitch": false})");
    const model::Session tape2 = session(R"({"rate": 0.8, "preserve_pitch": false})");
    p.run("env.add", R"({"track": "tr_0", "param": "playrate", "points": [)"
                     R"({"beat": 0, "value": 0.75}, {"beat": 40, "value": 0.95}]})");
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
    const model::Session enveloped = p.app->head();
    InstancePool pool = makePool();
    MediaCache media;
    const auto planOf = [&](const model::Session& s) {
        auto plan = detail::compile(s, pool, 0, 128).value();
        plan.media = &media;
        plan.projectDir = p.app->projectDir();
        REQUIRE(detail::prepare(plan, s));
        return plan;
    };
    struct Case {
        const model::Session* from;
        const model::Session* to;
        bool stretched;  // launched audio under stretch on either side
    };
    for (const Case c : {Case{&kept, &tape, true}, Case{&kept, &enveloped, true},
                         Case{&tape, &kept, true}, Case{&tape, &tape2, false}}) {
        auto from = planOf(*c.from);
        auto to = planOf(*c.to);
        REQUIRE(detail::prepareRateSources(from, 0, 0.0, nullptr));
        from.timelines[0]->ensure(40000);
        REQUIRE(detail::configureRateTransition(to, &from, *from.timelines[0], 20000));
        REQUIRE(to.rateControlsChanged);
        const std::int64_t fade = 240;  // launchFadeFrames at 48 kHz
        const std::int64_t keep = c.stretched ? fade * 4 : to.smoothFrames;
        INFO("from preserve " << from.masterPlayrate.preservePitch << " to preserve "
                              << to.masterPlayrate.preservePitch);
        CHECK(to.rateSafeDevice == to.rateSwitchDevice + keep + to.rateSourceBehind + 64);
    }
}

TEST_CASE("a reading handed on from a tape reader takes its switch's loop cycle") {
    // A looped tape plan (song 0-20000, 26667 frames a cycle at 0.75) whose
    // tr_2 plays cl_2 from a switch at frame 30000, in loop cycle 1, is
    // carried to a stretched plan. The new reading on reader 0 keeps cycle 1,
    // from the switch's phase recorded in its block (a tape reader keeps no
    // cycle). Also a switch made on a plan without a playrate (no phase
    // recorded), the frame read back while the timeline holds it.
    Project p;
    twoTracks(p);
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": false})");
    const model::Session tape = p.app->head();
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
    const model::Session kept = p.app->head();
    InstancePool pool = makePool();
    MediaCache media;
    const auto planOf = [&](const model::Session& s) {
        auto plan = detail::compile(s, pool, 0, 128).value();
        plan.media = &media;
        plan.projectDir = p.app->projectDir();
        REQUIRE(detail::prepare(plan, s));
        return plan;
    };
    for (const bool recorded : {true, false}) {
        INFO("phase recorded at the switch " << recorded);
        auto from = planOf(tape);
        auto to = planOf(kept);
        const LoopRange loop{0, 20000, true};
        REQUIRE(detail::prepareRateSources(from, 0, 0.0, &loop));
        from.timelines[0]->ensure(60000);
        REQUIRE(from.timelines[0]->cycle(from.timelines[0]->phase(30000)) == 1);
        REQUIRE(detail::configureRateTransition(to, &from, *from.timelines[0], 36000));
        REQUIRE(to.rateControlsChanged);
        const auto nodeOf = [](detail::Plan& plan) -> detail::Node& {
            return *std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                 [](const auto& n) { return n.id == id("tr_2"); });
        };
        detail::Node& old = nodeOf(from);
        detail::Node& node = nodeOf(to);
        REQUIRE_FALSE(old.live);
        const int player = detail::playerOf(old, id("cl_2"));
        REQUIRE(player >= 0);
        old.launch.now.kind = detail::LaunchState::Kind::Clip;
        old.launch.now.player = player;
        old.launch.now.anchorSample = 96000;
        old.launch.now.fade = detail::LaunchState::Fade::None;
        old.launch.switchAt = 30000;
        old.launch.switchPhase = recorded ? from.timelines[0]->absolutePhase(30000)
                                          : std::numeric_limits<double>::quiet_NaN();
        detail::PlayerReader& reading = old.launchReaders[0];
        REQUIRE(reading.state);
        REQUIRE_FALSE(reading.state->preserve);  // a tape reader
        reading.player = &old.players[static_cast<std::size_t>(player)];
        reading.anchor = 96000;
        REQUIRE(node.launchReaders[0].state);
        REQUIRE(node.launchReaders[0].state->preserve);
        detail::decideReads(from, to, NodeClass::All, NodeClass::All, INT64_MIN);
        detail::carryRateSources(from, to, NodeClass::All, NodeClass::All);
        CHECK(node.launchReaders[0].previousLive);  // the tape reading, crossfaded from
        CHECK(node.launchReaders[0].launchCycle == 1);
    }
}

TEST_CASE("a launched clip restarting cold just before its first wrap keeps the switch's cycle" *
          doctest::description("rt")) {
    // A cold start takes the loop cycle of the launch's switch, which matters
    // while the launch is still anchored: before its first transport wrap
    // (each wrap unanchors it), where the converter reads ahead into the next
    // cycle, before the anchor, and plays that only in a later cycle than the
    // switch's. The phase is recorded at the switch
    // (NodeLaunch::switchPhase): the timeline is a ring of about 11 s at 48
    // kHz, so about one ring later the frame there is already past the wrap,
    // and its cycle would be 1. cl_2 switches at running frame 128000 (bar 2
    // at 0.75); the loop is chosen from the ring so that the first wrap lands
    // 500 frames before the switch plus one ring; cl_2 is muted (unread, so
    // its converter falls behind its catch-up) and unmuted so that it
    // restarts cold about 1500 frames before the wrap (the unmute reaches the
    // reader 9632 frames later in the callback, 9824 in the anticipative
    // executor). A guard checks the restart came before the wrap, by the
    // frame its burst of primes (53) was for, recorded with each prime
    // (stretchPrimeFrame), so it does not depend on how far ahead the
    // anticipative renderer runs.
    std::size_t ring = 0;
    {
        Project p;
        twoTracks(p);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        const model::Session session = p.app->head();
        InstancePool pool = makePool();
        MediaCache media;
        auto plan = detail::compile(session, pool, 0, 128).value();
        plan.media = &media;
        plan.projectDir = p.app->projectDir();
        REQUIRE(detail::prepare(plan, session));  // makes the timelines
        REQUIRE(plan.timelines[0]);
        ring = plan.timelines[0]->capacity();
    }
    constexpr std::int64_t anchor = 128000;  // the switch, and the anchor in each cycle
    const std::int64_t wrap = (anchor + static_cast<std::int64_t>(ring) - 500) / 4 * 4;
    const std::int64_t songFrames = wrap * 3 / 4;  // the loop, at 0.75
    INFO("ring " << ring << ", first wrap at " << wrap);
    for (const EngineOptions& options : {kInCallback, kAnticipative}) {
        INFO("anticipative " << options.anticipative);
        const std::int64_t unmute = wrap - 1500 - (options.anticipative ? 9824 : 9632);
        Project p;
        twoTracks(p);
        p.run("track.set", R"({"track": "tr_1", "mute": true})");  // cl_2 alone is heard
        auto loop = j(R"({"start_seconds": 0, "enabled": true})");
        loop["end_seconds"] = double(songFrames) / 48000.0;
        p.runArgs("transport.loop", loop);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        AppLive live(p, options, 128, 48000 * 16 + 16384);
        REQUIRE(p.app->transport().play());
        live.until(20 * 128);
        p.run("launch.clip", R"({"clip": "cl_2"})");  // bar 2
        live.until(unmute - 20000);
        p.run("clip.set", R"({"clip": "cl_2", "mute": true})");
        live.until(unmute);
        p.run("clip.set", R"({"clip": "cl_2", "mute": false})");
        // The cold restart's burst of primes: the first 53 after the unmute.
        const std::uint64_t start = detail::stretchPrimes();
        live.until(wrap + 70000);
        const std::uint64_t primes = detail::stretchPrimes() - start;
        const auto log = p.app->engine()->launchLog();
        CHECK(p.app->engine()->processErrors() == 0);
        ChangeRun run;
        run.heard = live.stop();
        run.latency = live.latency;
        REQUIRE(log.size() == 1);
        CHECK(log[0].runningFrame == anchor);
        // One reading's burst (its primes all for the frame it restarts at),
        // still in the ring, before the wrap: the launch still anchored.
        REQUIRE(primes >= kStretchPrimes);
        REQUIRE(primes < 256);
        const std::int64_t restart = detail::stretchPrimeFrame(start + 1);
        INFO("the restart's reading starts at " << restart << ", " << primes << " primes");
        CHECK(detail::stretchPrimeFrame(start + kStretchPrimes) == restart);
        CHECK(restart > unmute);
        CHECK(restart < wrap);
        CHECK(loudest(run, unmute - 40000, unmute - 25000) > 0.01);  // it played before the mute
        // After the wrap, in cycle 1 before the anchor, it plays.
        CHECK(loudest(run, wrap + 3000, wrap + 60000) > 0.01);
    }
}

TEST_CASE("after a seek a warm-up switching after a trajectory change warms on the new one") {
    // A warm-up's switch (NodeLaunch::warmAt) is a stream frame, S a device
    // frame, apart by rateOrigin after a seek (72000 here). Compared
    // unconverted, a warm-up switching 2000 frames after S would read as
    // switching first.
    Project p;
    twoTracks(p);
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
    constexpr std::int64_t origin = 72000;  // device minus stream, after the seek
    auto from = planOf(before);
    auto to = planOf(after);
    from.rateOrigin = origin;
    to.rateOrigin = origin;
    REQUIRE(detail::prepareRateSources(from, origin, 54000.0, nullptr));
    from.timelines[0]->ensure(origin + 80000);
    REQUIRE(detail::configureRateTransition(to, &from, *from.timelines[0], origin + 36000));
    REQUIRE(to.rateControlsChanged);
    const std::int64_t S = to.rateSwitchDevice;
    REQUIRE(S > origin + 36000);
    to.timelines[0]->ensure(S + 20000);
    const auto nodeOf = [](detail::Plan& plan) -> detail::Node& {
        auto* node = detail::findNode(plan, id("tr_2"));
        REQUIRE(node);
        return *node;
    };
    detail::Node& old = nodeOf(from);
    detail::Node& node = nodeOf(to);
    REQUIRE_FALSE(old.live);
    REQUIRE(old.timelineShift == 0);
    const int player = detail::playerOf(old, id("cl_2"));
    REQUIRE(player >= 0);
    const std::int64_t warmSwitch = S + 2000;  // a device frame, after S
    old.launch.warm.on = true;
    old.launch.warm.action.kind = detail::LaunchState::Kind::Clip;
    old.launch.warm.action.player = player;
    old.launch.warm.action.anchorSample = 96000;
    old.launch.warmAt = warmSwitch - origin;  // the slot's target, a stream frame
    detail::PlayerReader& warming = old.launchReaders[2];
    REQUIRE(warming.state);
    REQUIRE(warming.state->preserve);
    // Its warm-up under way: seeked for its switch, ten primes done.
    warming.player = &old.players[static_cast<std::size_t>(player)];
    warming.anchor = 96000;
    warming.startQuantum = detail::quantumAt(from, warmSwitch);
    warming.primes = 10;
    detail::decideReads(from, to, NodeClass::All, NodeClass::All, INT64_MIN);
    detail::carryRateSources(from, to, NodeClass::All, NodeClass::All);
    detail::PlayerReader& r = node.launchReaders[2];
    CHECK_FALSE(r.previousLive);  // not the previous plan's reading: it switches after S
    CHECK(r.startQuantum == detail::quantumAt(to, warmSwitch));
    CHECK(r.primes == 10);  // as far as it had come
}

TEST_CASE("a launched clip unread across a trajectory change catches up within its bound" *
          doctest::description("rt")) {
    // The reading carried across a change is seeked for S and primed at its
    // first use. cl_2 is muted (unread) before the change and unmuted about
    // 30000 frames after S: its first use is far past S, and a reading that
    // is behind by more than the catch-up (32 quanta) starts again where it
    // is read, as a primed one does, instead of running every quantum from S
    // in one block.
    for (const EngineOptions& options : {kInCallback, kAnticipative}) {
        INFO("anticipative " << options.anticipative);
        Project p;
        twoTracks(p);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        AppLive live(p, options, 128, 48000 * 7);
        REQUIRE(p.app->transport().play());
        live.until(20 * 128);
        p.run("launch.clip", R"({"clip": "cl_2"})");  // bar 2: running frame 128000
        live.until(180000);
        p.run("clip.set", R"({"clip": "cl_2", "mute": true})");
        live.until(200000);
        addEnvelope(p);  // S at about 209600
        live.until(230000);
        p.run("clip.set", R"({"clip": "cl_2", "mute": false})");
        // The renderer's work is counted against the callback it answers:
        // settled before the span and after each callback (by the wake
        // condition, no clock), it renders exactly what that callback made
        // room for. Without that, a renderer the OS runs late (Windows CI)
        // does several callbacks' work inside one count.
        live.settle();
        std::uint64_t most = 0;
        const std::uint64_t start = detail::stretchQuanta();
        for (std::int64_t c = 230000 / 128 + 1; c <= 280000 / 128; ++c) {
            const std::uint64_t before = detail::stretchQuanta();
            live.until(c * 128);
            live.settle();
            most = std::max(most, detail::stretchQuanta() - before);
        }
        const std::uint64_t total = detail::stretchQuanta() - start;
        CHECK(p.app->engine()->processErrors() == 0);
        ChangeRun run;
        run.heard = live.stop();
        run.latency = live.latency;
        INFO("most quanta in one callback " << most << ", " << total << " in all");
        CHECK(total > 0);  // it was read again
        // One interval holds one callback's work, the same in both
        // executors: in the callback, its own 128 frames; anticipative, the
        // renderer's answer to it, those 128 frames rendered in 64-frame
        // chunks (a rate quantum while a playrate is on). Two quanta, and
        // at most a catch-up's 32 more (2 in every run: the unread reading
        // starts again where it is read).
        CHECK(most <= 34);
        CHECK(loudest(run, 250000, 280000) > 0.01);  // cl_2 plays again
    }
}
