// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The helpers of the unheard-launch tests (test_launch_unheard.cpp describes
// them), shared by its entries: test_launch_unheard, test_launch_unheard_f6
// and test_launch_unheard_rate. Three, so that each fits a native
// CI runner.
#pragma once

#include <doctest/doctest.h>

#include "engine_test_access.h"
#include "launcher/clip_player_support.h"

namespace launch_unheard_test {

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

enum class Interrupt { Pause, PauseAndReturn, Locate };

// What one interrupted run did: its capture, the log as it ended, the
// launch state while it stood stopped, and where it went on.
struct Interrupted {
    std::vector<float> out;
    std::uint32_t latency = 0;
    std::vector<LaunchLogEntry> log;
    std::vector<LaunchLogEntry> logStopped;  // the log while stopped (after a service)
    std::vector<TrackLaunch> stopped;        // launch.state then
    std::uint64_t epochBefore = 0;
    std::int64_t resumed = 0;  // the cycle it went on at
    bool unlogged = false;     // launchesUnlogged() as it ended
    std::uint64_t misses = 0, errors = 0;
    std::vector<std::int64_t> targets;  // each Step's placed stream frame
};

struct Run {
    std::uint32_t block = 32;
    // Each: the cycle it is made at (before that cycle runs), the requests
    // and their quantize.
    std::vector<Step> launches;
    std::int64_t stopCycle = 0;
    Interrupt how = Interrupt::Pause;
    std::int64_t frames = 48000 * 6;
    // After the resume: cl `relaunch` again, on the next bar (an unquantized
    // one lands at each executor's own horizon), this many cycles on.
    const char* relaunch = "cl_1";
    std::int64_t relaunchAfter = 1500;  // a bar's half before the next bar
    bool dropRendererAcks = false;
};

inline Interrupted interrupted(const model::Session& s, const fs::path& dir,
                               const EngineOptions& options, const Run& r) {
    Interrupted out;
    InstancePool pool = makePool();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = r.frames});
    Engine engine(pool, media, withoutDeviceFades(options));
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = r.block}));
    REQUIRE(engine.load(s, dir));
    EngineTestAccess::dropRendererAcks(engine, r.dropRendererAcks);
    engine.play();
    std::int64_t done = 0;
    const auto run = [&](std::int64_t until) {
        const std::int64_t n = until - done;
        if (n <= 0) return;
        if (options.anticipative)
            runAheadOnState(engine, backend, n, r.block);
        else
            backend.run(n);
        done = until;
    };
    for (const Step& step : r.launches) {
        run(step.cycle);
        engine.service();
        const auto placed = engine.launch(step.requests, step.quantize);
        REQUIRE(placed);
        out.targets.push_back(placed->stream);
    }
    run(r.stopCycle);
    engine.service();
    out.epochBefore = EngineTestAccess::epoch(engine);
    // Acks dropped only up to the interrupt: what is placed again after it
    // is heard in the new epoch and must be logged.
    EngineTestAccess::dropRendererAcks(engine, false);
    if (r.how == Interrupt::Locate) {
        engine.seek(0.5);
        run(done + 2);  // the callback leaves the epoch
        engine.service();
        out.logStopped = engine.launchLog();
        out.stopped = engine.launchState();
    } else {
        engine.pause();
        run(done + 200);  // stopped for 200 cycles
        engine.service();
        out.logStopped = engine.launchLog();
        out.stopped = engine.launchState();
        if (r.how == Interrupt::PauseAndReturn) {
            const LaunchRequest back = backTo("tr_1");
            REQUIRE(engine.launch(std::span(&back, 1), model::LaunchQuantize::None));
        }
        engine.play();
    }
    out.resumed = done;
    run(out.resumed + r.relaunchAfter);
    engine.service();
    if (r.relaunch) {
        const LaunchRequest again = request("tr_1", r.relaunch);
        REQUIRE(engine.launch(std::span(&again, 1), model::LaunchQuantize::Bar));
    }
    run(r.frames / r.block);
    engine.service();
    out.misses = engine.anticipationMisses();
    out.latency = engine.outputLatency();
    out.log = engine.launchLog();
    out.unlogged = engine.launchesUnlogged();
    engine.stop();
    out.errors = engine.processErrors();
    out.out = backend.capture().channels[0];
    return out;
}

// The two executors' runs of `r` sound alike over the whole capture (but
// its last render-ahead span) and log alike; returns the in-callback run.
inline Interrupted executorsAgree(const model::Session& s, const fs::path& dir, const Run& r) {
    const Interrupted cb = interrupted(s, dir, kInCallback, r);
    const Interrupted ah = interrupted(s, dir, EngineOptions{.workers = 0}, r);
    CHECK(cb.errors == 0);
    CHECK(ah.errors == 0);
    CHECK(ah.misses == 0);
    const std::size_t whole = std::size_t(r.frames) - 4096 - std::max(cb.latency, ah.latency);
    const std::vector<float> reference(cb.out.begin() + cb.latency,
                                       cb.out.begin() + cb.latency + whole);
    INFO("in-callback log:" << describe(cb.log));
    INFO("anticipative log:" << describe(ah.log));
    INFO("anticipative against in-callback: " << differences(ah.out, ah.latency, reference, whole));
    CHECK(maxDiff(ah.out, ah.latency, reference, whole) == 0.0);
    CHECK(describe(ah.log) == describe(cb.log));
    CHECK(describe(ah.logStopped) == describe(cb.logStopped));
    // Something sounds, so the comparison is not of silence.
    CHECK(std::any_of(reference.begin(), reference.end(), [](float v) { return v != 0.0f; }));
    return cb;
}

// No entry of the stopped epoch at or past where its hearing ended.
inline void onlyHeard(const Interrupted& run, std::int64_t heardEnd, std::int64_t shift) {
    for (const LaunchLogEntry& e : run.log)
        if (e.epoch == run.epochBefore) {
            INFO(describe(run.log));
            CHECK(e.runningFrame + shift < heardEnd);
        }
}

// tr_1's audio clips cl_1 (on sc_1) and cl_2 (on sc_2), ramps of `frames`.
inline void twoAudioClips(Project& p, std::size_t frames = 36000) {
    for (const char* scene : {"sc_1", "sc_2"}) {
        auto args = j(R"({"track": "tr_1"})");
        args["scene"] = scene;
        args["audio_file"] =
            p.ramp((std::string("clip-") + scene + ".wav").c_str(), frames).string();
        p.runArgs("clip.add", args);
    }
}

// tr_2, with no audio, gets a latent track FX: tr_1's channel is shifted
// by 64 frames (its launches switch 64 frames behind their target).
inline void shiftedChannel(Project& p) {
    p.run("track.add", R"({"name": "Latent"})");
    p.run("fx.add", R"({"track": "tr_2", "plugin": "com.suppleaudio.test.gain"})");
    const std::string fx = p.app->head().tracks.find(id("tr_2"))->chain.front().str();
    p.run("fx.patch.merge",
          R"({"fx": ")" + fx + R"(", "patch": {"params": {"latency": "short"}}})");
}

// The offline replay of `log` from `start` seconds (a capture's render).
inline std::vector<float> replay(const model::Session& s, const fs::path& dir,
                                 const std::vector<LaunchLogEntry>& log, std::size_t frames,
                                 double start = 0.0) {
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.startSeconds = start;
    settings.endSeconds = start + double(frames) / 48000 + 0.05;
    settings.blockSize = 32;
    settings.projectDir = dir;
    settings.launches = log;
    auto r = renderOffline(s, pool, settings);
    REQUIRE(r);
    return r->audio.channels[0];
}

// The run sounds as its log replays: up to 2048 frames before the stop, as
// the stopped epoch's log; and, when the launch was not heard, the resumed
// epoch for a second as its own log (from where it began: the resume, or the
// locate's frame two cycles before `resumed`).
inline void asReplayed(const model::Session& s, const fs::path& dir, const Interrupted& run,
                       std::int64_t stopCycle, Interrupt how, bool heard) {
    std::vector<LaunchLogEntry> stopped, resumed;
    for (const LaunchLogEntry& e : run.log)
        (e.epoch <= run.epochBefore ? stopped : resumed).push_back(e);
    const std::size_t head = std::size_t(stopCycle * 32) - 2048;
    const auto before = replay(s, dir, stopped, head);
    INFO("before the stop against its log's replay: " << differences(run.out, run.latency, before,
                                                                     head));
    CHECK(maxDiff(run.out, run.latency, before, head) == 0.0);
    if (heard) return;  // carried over from the stopped epoch: its log cannot say so
    const std::size_t n = 48000;
    const double from = how == Interrupt::Locate ? 0.5 : double(stopCycle * 32) / 48000;
    const auto after = replay(s, dir, resumed, n, from);
    const std::size_t at =
        run.latency + std::size_t((how == Interrupt::Locate ? run.resumed - 2 : run.resumed) * 32);
    INFO("the resumed epoch against its log's replay: " << differences(run.out, at, after, n));
    CHECK(maxDiff(run.out, at, after, n) == 0.0);
}

// An engine on a manual backend, driven cycle by cycle.
struct Manual {
    InstancePool pool = makePool();
    MediaCache media;
    DummyBackend backend;
    Engine engine;
    bool anticipative;
    std::uint32_t block;
    std::int64_t done = 0;
    Manual(const model::Session& s, const fs::path& dir, const EngineOptions& o, std::uint32_t blk,
           std::int64_t frames)
        : backend({.mode = DummyBackend::Mode::Manual, .captureFrames = frames}),
          engine(pool, media, o),
          anticipative(o.anticipative),
          block(blk) {
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = blk}));
        REQUIRE(engine.load(s, dir));
    }
    void run(std::int64_t until) {
        if (until <= done) return;
        if (anticipative)
            runAheadOnState(engine, backend, until - done, block);
        else
            backend.run(until - done);
        done = until;
    }
    // An unquantized launch made after it switches at a frontier fixed by what
    // was played, so within the cycles a test runs.
    void settle() {
        if (anticipative) engine_fixture::settle(engine);
    }
    // Plays until the callback has played `stream` of the running epoch.
    void runPast(std::int64_t stream) {
        while (EngineTestAccess::playedStream(engine) <= stream)
            run(done + std::max<std::int64_t>(
                           1, (stream - EngineTestAccess::playedStream(engine)) / block + 1));
    }
    std::int64_t place(const LaunchRequest& r, model::LaunchQuantize q) {
        engine.service();
        const auto placed = engine.launch(std::span(&r, 1), q);
        REQUIRE(placed);
        return placed->stream;
    }
    // What launch.state says tr_1 plays, and what its node holds.
    std::string plays() const {
        for (const auto& t : engine.launchState())
            if (t.track == id("tr_1"))
                return t.plays == TrackLaunch::Plays::Clip          ? "clip " + t.clip.str()
                       : t.plays == TrackLaunch::Plays::Arrangement ? "arrangement"
                                                                    : "other";
        return "?";
    }
    std::string node() const {
        for (const detail::Node& n : EngineTestAccess::latestPlan(engine).nodes)
            if (n.id == id("tr_1") && !n.players.empty()) {
                const auto& L = n.launch.now;
                if (L.kind == detail::LaunchState::Kind::Clip && L.player >= 0)
                    return "clip " + n.players[std::size_t(L.player)].clip.str();
                return L.kind == detail::LaunchState::Kind::Arrangement ? "arrangement" : "other";
            }
        return "?";
    }
};

// tr_1's log entries from epoch `from` on, as "cl_1 cl_2 …" ("arr" for a
// return).
inline std::string tr1From(const Engine& engine, std::uint64_t from) {
    std::string out;
    for (const LaunchLogEntry& le : engine.launchLog())
        if (le.track == id("tr_1") && le.epoch >= from)
            out += (out.empty() ? "" : " ") +
                   (le.action == LaunchLogEntry::Action::Clip ? le.clip.str() : std::string("arr"));
    return out;
}

// The scene sc_1 with tr_1's audio clip cl_1 and tr_2's cl_3.
inline model::Session sceneOfTwo(Project& p) {
    twoAudioClips(p);
    p.run("track.add", R"({"name": "Other"})");
    auto clip = j(R"({"track": "tr_2", "scene": "sc_1"})");
    clip["audio_file"] = p.ramp("clip-other.wav", 36000).string();
    p.runArgs("clip.add", clip);
    return p.app->head();
}
// The log has one launch of each of its tracks, both at song sample `anchor`.
inline void startedTogether(const Engine& engine, std::int64_t anchor) {
    const auto log = engine.launchLog();
    INFO("log:" << describe(log));
    REQUIRE(log.size() == 2);
    CHECK(log[0].track != log[1].track);
    for (const LaunchLogEntry& entry : log) CHECK(entry.anchorSample == anchor);
}

// tr_1 (twoAudioClips) armed and monitored with a MIDI input: live,
// switched by the callback alone in the anticipative engine.
inline model::Session liveTrack(Project& p) {
    twoAudioClips(p);
    p.run("track.set", R"({"track": "tr_1", "armed": true, "record_midi": "*", "monitor": "on"})");
    return p.app->head();
}
inline bool tr1Live(const Engine& engine) {
    for (const detail::Node& n : EngineTestAccess::latestPlan(engine).nodes)
        if (n.id == id("tr_1")) return n.live;
    return false;
}

}  // namespace launch_unheard_test
