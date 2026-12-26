// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The seeded launch-sequence harness (test_launch_sequence.cpp describes it),
// shared by its three entries: test_launch_sequence (the Notes-feed seeds and
// the fault cases), test_launch_sequence_live (the live-feed seeds) and
// test_launch_sequence_repeat (a live seed run twice). Three, so that each
// fits a native CI runner.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <random>
#include <set>

#include <doctest/doctest.h>

#include "engine_test_access.h"
#include "launcher/clip_player_support.h"
#include "test_sets.h"

#include <vector>

namespace launch_sequence_test {

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

constexpr std::uint32_t kBlock = 32;
constexpr std::int64_t kFrames = 48000 * 60;
constexpr std::int64_t kFade = 240 + 64;  // a switch's crossfade and the channel shift
constexpr const char* kTracks[] = {"tr_1", "tr_2", "tr_3"};
constexpr const char* kClips[3][2] = {{"cl_1", "cl_2"}, {"cl_3", "cl_4"}, {"cl_5", "cl_6"}};
constexpr const char* kScenes[] = {"sc_1", "sc_2"};

// tr_1 (cl_1, cl_2) shifted 64 frames by tr_2's latent gain; tr_2 (cl_3,
// cl_4) unshifted: loop clips of 36000-frame ramps (each frame tells where
// it is), cl_3 through a modulated take chain. tr_3 plays the sine from MIDI clips cl_5 and cl_6;
// tr_4's rack turns tr_3's notes into its gate through a Notes module following tr_3
// (`liveFeed`: with a device, so the rack is live and the anticipative
// engine runs it in the callback).
inline void project(Project& p, bool liveFeed) {
    p.run("track.add", R"({"name": "Latent"})");
    for (const char* track : {"tr_1", "tr_2"})
        for (const char* scene : kScenes) {
            auto args = j(R"({})");
            args["track"] = track;
            args["scene"] = scene;
            args["audio_file"] =
                p.ramp((std::string("seq-") + track + scene + ".wav").c_str(), 36000).string();
            p.runArgs("clip.add", args);
        }
    p.run("fx.add", R"({"track": "tr_2", "plugin": "com.suppleaudio.test.gain"})");
    const std::string fx = p.app->head().tracks.find(id("tr_2"))->chain.front().str();
    p.run("fx.patch.merge",
          R"({"fx": ")" + fx + R"(", "patch": {"params": {"latency": "short"}}})");
    p.run("track.add", R"({"name": "Keys"})");  // tr_3
    p.run("fx.add", R"({"track": "tr_3", "plugin": "com.suppleaudio.test.sine"})");
    p.run(
        "clip.add",
        R"({"track": "tr_3", "scene": "sc_1", "notation": "voice bass; 1: C3:e r:e C3:e r:e r:h"})");
    p.run("clip.add",
          R"({"track": "tr_3", "scene": "sc_2", "notation": "voice bass; 1: G3:q r:q A3:q r:q"})");
    p.run("track.add", R"({"name": "Gates"})");  // tr_4
    p.run("rack.add", R"({"track": "tr_4"})");   // rk_1, its Out mo_1
    p.run("module.add",
          liveFeed
              ? R"({"rack": "rk_1", "type": "notes", "source": "tr_3", "device": "controller"})"
              : R"({"rack": "rk_1", "type": "notes", "source": "tr_3"})");  // mo_2
    p.run("cable.add", R"({"from": "mo_2.gate", "to": "mo_1.l"})");
    // cl_3 through a gain in its take chain, which a route from Transport's
    // `playing` (in a rack on tr_2) moves: tr_2's launches enter its clip
    // chain early (preenter), under the same invariants.
    const std::string rack = p.run("rack.add", R"({"track": "tr_2"})")["rack"].asString();
    const std::string out =
        p.run("module.add", R"({"rack": ")" + rack + R"(", "type": "mod_out"})")["module"]
            .asString();
    const std::string transport =
        p.run("module.add", R"({"rack": ")" + rack + R"(", "type": "transport"})")["module"]
            .asString();
    p.run("cable.add", R"({"from": ")" + transport + R"(.playing", "to": ")" + out + R"(.in_1"})");
    json::Value gain = json::Value::object();
    gain["take"] = takeOf(p, "cl_3");
    gain["plugin"] = "com.suppleaudio.test.gain";
    const std::string takeGain = p.runArgs("fx.add", gain)["fx"].asString();
    json::Value route = j(R"({"depth": -0.25})");
    route["source"] = json::Value::object();
    route["source"]["module"] = out;
    route["source"]["input"] = "in_1";
    route["target"] = json::Value::object();
    route["target"]["fx"] = takeGain;
    route["target"]["param"] = "gain";
    p.runArgs("modulation.add", route);
}

// One playing stretch of one epoch: where its first frame is in the
// output, its song sample there, the loop it played under, and where it
// ended.
struct Segment {
    // A loop changed on the way, in the epoch that ran: from frame `at` of it,
    // at song sample `song`, under `loop`.
    struct Move {
        std::int64_t at = 0, song = 0;
        LoopRange loop;
    };
    std::uint64_t epoch = 0;
    std::int64_t out = 0, song = 0, end = -1;
    LoopRange loop;
    std::vector<Move> moves;
    // Which play, seek or loop change began it: the two executors' sequences
    // make the same ones, but a loop change begins an epoch in the one whose
    // renderer is ahead sooner than in the other.
    int change = 0;
    bool edited = false;  // a plan swap during it
    // Begun by a loop change while playing, or by a play with no block since
    // the pause (every executor starts it afresh, as the replay does).
    bool continuous = false;
    bool playStart = false;  // begun by a play
    std::string steps;       // the steps that led to it (a failure's message)
};

// The song sample `frames` after `from`, under `loop`.
inline std::int64_t wrapped(LoopRange loop, std::int64_t from, std::int64_t frames) {
    std::int64_t pos = from + frames;
    if (loop.active() && from < loop.end && pos >= loop.end)
        pos = loop.start + (pos - loop.end) % (loop.end - loop.start);
    return pos;
}

// The first frame of segment `g`, at or after `from`, that plays song
// sample `start`.
inline std::optional<std::int64_t> locate(const Segment& g, std::int64_t start, std::int64_t from) {
    std::vector<Segment::Move> parts{{0, g.song, g.loop}};
    parts.insert(parts.end(), g.moves.begin(), g.moves.end());
    std::optional<std::int64_t> best;
    for (std::size_t p = 0; p < parts.size(); ++p) {
        const auto& [first, song, l] = parts[p];
        const std::int64_t length =
            (p + 1 < parts.size() ? parts[p + 1].at : g.end - g.out) - first;
        std::vector<std::int64_t> at;
        if (start >= song) at.push_back(start - song);
        if (l.active() && song < l.end && start >= l.start && start < l.end)
            for (std::int64_t k = l.end - song + (start - l.start); k < length;
                 k += l.end - l.start)
                at.push_back(k);
        for (const std::int64_t a : at)
            if (first + a >= from && a < length && wrapped(l, song, a) == start &&
                (!best || first + a < *best))
                best = first + a;
    }
    return best;
}

// How far from its start one offline render, which has one loop, plays
// segment `g` as it went, and under which loop. A loop changed on the way is as
// good as there from the start where neither it nor the one before had met its
// end by then; else the render holds up to the next end of either.
inline std::pair<LoopRange, std::int64_t> renderedAs(const Segment& g, std::int64_t length) {
    LoopRange loop = g.loop;
    bool one = true;
    for (const Segment::Move& m : g.moves) {
        if (m.at >= length) break;
        one = one && !loop.endsWithin(g.song, g.song + m.at + 1) &&
              !m.loop.endsWithin(g.song, g.song + m.at + 1);
        if (one) {
            loop = m.loop;
            continue;
        }
        for (const LoopRange& l : {loop, m.loop})
            if (l.active() && m.song < l.end) length = std::min(length, m.at + l.end - m.song);
    }
    return {loop, length};
}

struct Read {
    int segment;
    std::int64_t offset;  // its first frame, from the segment's
    bool stopped;         // switched on while stopped
    LaunchCapture capture;
    std::string where;
};

inline std::string label(const TrackLaunch& t) {
    switch (t.plays) {
        case TrackLaunch::Plays::Clip:
        case TrackLaunch::Plays::Held:
            return "clip " + t.clip.str();
        case TrackLaunch::Plays::Arrangement:
            return "arrangement";
        case TrackLaunch::Plays::Stopped:
            return "stopped";
    }
    return "?";
}

struct Sequence {
    InstancePool pool = makePool();
    MediaCache media;
    DummyBackend backend;
    Engine engine;
    bool anticipative;
    std::uint64_t seed;
    std::int64_t done = 0;  // cycles
    bool playing = false;
    std::int64_t song = 0;        // the song sample the epoch began at (or stands at)
    std::int64_t epochCycle = 0;  // the cycle it began at
    std::int64_t quietSince = 0;  // the cycle of the last launch or transport change
    std::int64_t stoppedAt = 0;
    std::int64_t pausedAt = -1, pausedSong = -1;
    // A plan swapped while stopped, which the renderer adopts once it
    // renders: its nodes are not yet what plays.
    bool unadopted = false;
    bool liveFeed = false;
    LoopRange loop;
    int changes = 0;  // plays, seeks and loop changes
    std::vector<Segment> segments;
    // A capture switched on: the segment it went into (-1: not yet) and its
    // first frame in the output (-1: the segment's first).
    bool capturing = false;
    int captureSegment = -1;
    std::int64_t captureOut = -1;
    bool endedUnread = false;  // a capture a relocation ended, read at the next service
    bool relocatedCapture = false;
    std::vector<Read> captures;
    // Each epoch a late leave went on in, and where the renderer settled.
    std::map<std::uint64_t, std::int64_t> lateEnds;
    // The newest launch made on each track, as launch.state names it.
    std::map<std::string, std::string> newest;
    int step = 0;
    std::string trail;  // the steps so far, for a failure's message
    // The renderer's leave held late (the test hook) until it holds for it:
    // then the callback's next cycle, which records the end, settles it, as
    // without the hook (never longer).
    bool lateLeave = false;
    // The hook-driven timings, from their own generator, and how often each
    // was reached: releases with the renderer held part of the way ahead, and
    // cycles run after a release before it settled.
    std::mt19937_64 timing;
    int partialReleases = 0, heldCycles = 0, partialServices = 0, holdCaptures = 0;
    // A relocation's renderer kept short: until the next cycles.
    bool partialPin = false;
    // The miss counters at the previous law point.
    std::int64_t lawPlayStartMissed = 0, lawPassedPending = 0, lawMisses = 0;
    // Launches taken back and placed again later than queued with no frame
    // worked out (a loop change on a plain plan, the gap), as last seen, and
    // the epochs that had them: the named class "loop-change gap", counted
    // and left out of nothing else.
    std::uint64_t lawNoFrame = 0;
    std::set<std::uint64_t> gapEpochs;
    int seeksInSpan = 0;
    // Holds given up as last seen, the law points that saw more (a main
    // thread stalled until the callback played all the renderer had), and
    // whether a loop change has run since the last law point.
    std::uint64_t lawOutlasted = 0;
    bool loopChangedSinceLaw = false;
    int stalledHolds = 0;
    std::uint64_t pickTiming(std::uint64_t n) { return timing() % n; }

    Sequence(const model::Session& s, const fs::path& dir, const EngineOptions& o, std::uint64_t sd)
        : backend({.mode = DummyBackend::Mode::Manual, .captureFrames = kFrames + 48000}),
          engine(pool, media, withoutDeviceFades(o)),
          anticipative(o.anticipative),
          seed(sd),
          timing(sd * 2654435761u + 222) {
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = kBlock}));
        REQUIRE(engine.load(s, dir));
        for (const char* track : kTracks) newest[track] = "arrangement";
    }
    void note(const std::string& what) {
        trail += " " + std::to_string(step) + ":" + what;
        if (trail.size() > 1600) trail.erase(0, trail.size() - 1600);
    }
    std::string where() const {
        return "seed " + std::to_string(seed) +
               std::string(anticipative ? " anticipative" : " in-callback") + ", step " +
               std::to_string(step) + ", cycle " + std::to_string(done) + "; steps:" + trail;
    }
    // The renderer relocated for the transport as it stands and, playing, as
    // far ahead as it goes: the first render block's end at or past the
    // render-ahead span from what was played.
    void settle() {
        if (anticipative) engine_fixture::settle(engine);
    }
    void run(std::int64_t cycles) {
        unpin();
        if (cycles <= 0) return;
        if (anticipative && lateLeave) {
            for (std::int64_t i = 0; i < cycles; ++i) {
                // Settled before each cycle, so whether the renderer holds
                // for the late leave yet is decided by the play position,
                // not by how far a loaded machine let it get: waiting only
                // for 4096 frames ahead, a renderer still short of the hold
                // read as not held, the seeded timing draw it would take was
                // skipped, and every later timing choice moved (seed 10's
                // repeat on macOS CI).
                settle();
                if (lateLeave && EngineTestAccess::rendererLaunchHeld(engine)) {
                    // Released, it settles and renders, or holds again until
                    // the callback's next cycle: waited for before that cycle
                    // runs, never raced. Or the callback runs first, as a
                    // device's would: up to three cycles with the renderer
                    // kept from settling, each over frames already rendered
                    // or a pre-roll cycle before the epoch is heard.
                    if (const auto k = pickTiming(6); k < 3) {
                        i += releaseHeld(std::min<std::int64_t>(int(k) + 1, cycles - i), i);
                        if (i >= cycles) break;
                    } else {
                        EngineTestAccess::rendererLeaveLate(engine, false);
                        lateLeave = false;
                        note("late settles");
                    }
                    settle();
                }
                // A play start the renderer held for: the callback waits for
                // its pre-roll, so the epoch is heard a cycle later.
                const bool fresh = playing && !segments.empty() && segments.back().end < 0 &&
                                   done + i == epochCycle;
                (void)runRendered(engine, backend, 1, kBlock);
                if (fresh && EngineTestAccess::playedStream(engine) == 0) {
                    ++epochCycle;
                    segments.back().out += kBlock;
                    quietSince = std::max(quietSince, epochCycle);
                }
            }
        } else if (anticipative) {
            runAheadOnState(engine, backend, cycles, kBlock);
        } else {
            backend.run(cycles);
        }
        done += cycles;
        if (lawDue) checkLaw();
    }
    // The late hook released and cycles run straight after, before the
    // renderer settles: up to `most` (no more than the run has left), while
    // each plays frames already rendered or is a pre-roll cycle (the epoch
    // not yet heard, which the callback waits through); returns how many
    // ran. The renderer is held (acknowledged) before the release, so it
    // neither settles nor renders until they have run. `at`: the cycles of
    // the current run() already run.
    std::int64_t releaseHeld(std::int64_t most, std::int64_t at) {
        engine.holdRenderer(true);
        while (!engine.awaitRendererHeld()) {
        }
        EngineTestAccess::rendererLeaveLate(engine, false);
        lateLeave = false;
        note("late settles");
        std::int64_t ran = 0;
        for (; ran < most; ++ran) {
            const bool preRoll = playing && EngineTestAccess::played(engine) == 0;
            if (!preRoll && engine.renderedAhead() < kBlock) break;
            const bool fresh = playing && !segments.empty() && segments.back().end < 0 &&
                               done + at + ran == epochCycle;
            backend.run(1);
            ++heldCycles;
            if (fresh && EngineTestAccess::playedStream(engine) == 0) {
                ++epochCycle;
                segments.back().out += kBlock;
                quietSince = std::max(quietSince, epochCycle);
            }
        }
        engine.holdRenderer(false);
        if (ran > 0) note("held" + std::to_string(ran));
        lawDue = true;  // once run() has counted these cycles
        return ran;
    }
    // After a hook-driven timing, the renderer settled and the acks read (a
    // service): the no-audio invariants (launch.state agrees with the nodes
    // and the newest launches, no slot kept by what was heard: checkSettled,
    // where the state has settled) and no new miss since the previous such
    // point (the counters are cumulative, and the end of the run checks them
    // at 0): a play-start launch missed, a launch the renderer passed while
    // its leave was pending, an anticipation miss.
    bool lawDue = false;
    void checkLaw() {
        lawDue = false;
        service();
        checkSettled();
        INFO(where());
        const std::int64_t missed = EngineTestAccess::playStartMissed(engine);
        const std::int64_t passed = EngineTestAccess::passedPending(engine);
        const std::int64_t misses = std::int64_t(engine.anticipationMisses());
        CHECK(missed == lawPlayStartMissed);
        CHECK(passed == lawPassedPending);
        CHECK(misses == lawMisses);
        lawPlayStartMissed = missed;
        lawPassedPending = passed;
        lawMisses = misses;
        checkPlacedAgain();
    }
    // A launch taken back is placed again where it was queued: no hold given
    // up, none placed later than the frame worked out for it; later with no
    // frame only in an epoch a loop change began (the gap).
    void checkPlacedAgain() {
        const auto later = EngineTestAccess::launchPlacedLater(engine);
        const auto outlasted = EngineTestAccess::launchAgainOutlasted(engine);
        INFO(where());
        INFO("holds given up " << outlasted << "; placed later: given up " << later[0]
                               << ", passed " << later[1] << ", no frame " << later[2]);
        // A frame the renderer held for is never passed; one placed later
        // for a hold given up is one of the holds counted (each given up
        // once the callback had played all the renderer had: counted, and
        // the capture marked).
        CHECK(later[1] == 0);
        CHECK(later[0] <= outlasted);
        if (outlasted != lawOutlasted) ++stalledHolds;
        lawOutlasted = outlasted;
        // Later with no frame worked out: only after a loop change on a
        // plain plan (the gap), in the epoch it began or one after it.
        if (later[2] != lawNoFrame) {
            lawNoFrame = later[2];
            CHECK(loopChangedSinceLaw);
            if (!segments.empty()) gapEpochs.insert(segments.back().epoch);
        }
        loopChangedSinceLaw = false;
    }
    // A relocation while playing (a play, a seek, a loop change), on the
    // anticipative executor: sometimes its renderer is kept to a seeded
    // stream of the new epoch until the next cycles run, so the service,
    // launch or capture that follows finds it only part of the way ahead, as
    // an app's tick right after a play start or a locate does (where launches
    // taken back unheard are placed again). Set before the relocation: the
    // renderer cannot take back what it has rendered.
    void pinForRelocation() {
        unpin();
        if (!anticipative || pickTiming(4) != 0) return;
        const std::int64_t blocks = EngineTestAccess::aheadFrames(engine) / kBlock;
        const std::int64_t stream = kBlock * (1 + std::int64_t(pickTiming(blocks - 2)));
        engine.holdRendererFrom(stream);
        partialPin = true;
        note("kept to " + std::to_string(stream));
    }
    void unpin() {
        if (!partialPin) return;
        partialPin = false;
        engine.holdRendererFrom(std::numeric_limits<std::int64_t>::max());
        settle();  // let go, it applies launches ahead: all of them, not as many as it got to
    }
    // The step that releases a late leave, `cycles` long: released as far
    // ahead as the renderer goes after them, or part of the way, the renderer
    // kept at the end it had reached and released once the callback has
    // played to a seeded distance from it (a device's callback comes whenever
    // it comes, however far the renderer has got, as just after a play
    // start). Where it settles, and what it rendered before still holding the
    // unheard switch, is that distance. Inside the window, sometimes
    // `inWindow` switches a capture on, which begins where the callback is,
    // before the settle point: never as heard.
    void releaseStep(std::int64_t cycles, const std::function<void()>& inWindow = {}) {
        unpin();
        settle();
        const std::int64_t ahead = anticipative && playing ? engine.renderedAhead() : 0;
        const auto choice = pickTiming(2);
        if (!lateLeave || choice == 0 || ahead < 3 * std::int64_t(kBlock)) {
            run(cycles);
            if (lateLeave) {
                settle();
                lateLeave = false;
                EngineTestAccess::rendererLeaveLate(engine, false);
            }
            return;
        }
        const std::int64_t blocks = ahead / kBlock;
        const std::int64_t distance = kBlock * (1 + std::int64_t(pickTiming(blocks - 2)));
        const std::int64_t first = std::min(cycles, (ahead - distance) / kBlock);
        engine.holdRendererFrom(EngineTestAccess::played(engine) + ahead);
        run(first);
        const bool captureNow = pickTiming(2) == 0;
        if (lateLeave && captureNow && inWindow) inWindow();
        if (lateLeave) {
            settle();
            ++partialReleases;
            note("late settles " + std::to_string(engine.renderedAhead()) + " ahead");
            lateLeave = false;
            EngineTestAccess::rendererLeaveLate(engine, false);
        }
        engine.holdRendererFrom(std::numeric_limits<std::int64_t>::max());
        checkLaw();
        run(cycles - first);
    }
    std::int64_t position() const {
        return playing ? wrapped(loop, song, (done - epochCycle) * kBlock) : song;
    }
    void begin() {
        epochCycle = done;
        quietSince = done;
        segments.push_back({.epoch = EngineTestAccess::epoch(engine),
                            .out = done * kBlock,
                            .song = song,
                            .loop = loop,
                            .moves = {},
                            .change = changes,
                            .steps = std::to_string(step) + " after:" +
                                     trail.substr(trail.size() > 700 ? trail.size() - 700 : 0)});
        if (capturing && captureSegment < 0) captureSegment = int(segments.size()) - 1;
    }
    void end() {
        if (!segments.empty() && segments.back().end < 0) segments.back().end = done * kBlock;
        relocatedCapture = capturing;
    }
    // After a relocation: one that ran ends there (read at the next
    // service); one that heard nothing yet begins where the transport goes.
    void relocated() {
        if (!relocatedCapture) return;
        relocatedCapture = false;
        settle();  // reading the capture is a service: it places again what was taken back
        if (const auto c = engine.launchCapture(); c && c->on) {
            captureSegment = -1;
            captureOut = -1;
        } else {
            capturing = false;
            endedUnread = captureSegment >= 0;
        }
    }
    void play() {
        ++changes;
        pinForRelocation();
        engine.play();
        playing = true;
        begin();
        segments.back().playStart = true;
        if (done == pausedAt && pausedSong >= 0) {
            segments.back().continuous = true;
        }
        unadopted = false;
    }
    void pause() {
        unpin();
        song = position();
        pausedAt = done;
        pausedSong = song;
        end();
        engine.pause();
        relocated();
        playing = false;
        stoppedAt = done;
        quietSince = done;
    }
    void seek(std::int64_t sample) {
        ++changes;
        if (playing) {
            song = position(), end();
            pinForRelocation();
        } else {
            relocatedCapture = capturing;
        }
        engine.seek(double(sample) / 48000);
        relocated();
        song = sample;
        if (playing) begin();
        stoppedAt = done;
    }
    // While playing, in the epoch that runs unless one of its own is due.
    void setLoop(LoopRange to) {
        ++changes;
        const std::uint64_t epoch = EngineTestAccess::epoch(engine);
        if (playing) {
            pinForRelocation();
            loopChangedSinceLaw = true;
        } else {
            relocatedCapture = capturing;
        }
        engine.setLoop(double(to.start) / 48000, double(to.end) / 48000, to.on);
        if (playing && EngineTestAccess::epoch(engine) == epoch) {
            Segment& g = segments.back();
            song = position();
            epochCycle = done;
            loop = to;
            quietSince = done;
            if (done * kBlock > g.out)
                g.moves.push_back({done * kBlock - g.out, song, loop});
            else
                g.loop = loop;  // none of it was played
            return;
        }
        if (playing) song = position(), end();
        relocated();
        loop = to;
        if (playing) {
            begin();
            segments.back().continuous = true;
        }
        stoppedAt = done;
    }
    void edit(const model::Session& s, const fs::path& dir) {
        REQUIRE(engine.load(s, dir));
        if (playing && !segments.empty()) segments.back().edited = true;
        if (!playing && anticipative) unadopted = true;
        // Settled again once an executor has adopted the plan (its nodes
        // carry the launch state then).
        quietSince = stoppedAt = done;
    }
    void readCapture() {
        // One that heard no frame replaces nothing: the kept one is an
        // older capture, read already.
        const auto c = engine.launchCapture();
        bool heard = false;
        if (captureSegment >= 0) {
            const Segment& g = segments[std::size_t(captureSegment)];
            const std::int64_t from = captureOut < 0 ? g.out : captureOut;
            heard = (g.end < 0 ? done * kBlock : g.end) > from;
        }
        if (c && heard) {
            const Segment& g = segments[std::size_t(captureSegment)];
            captures.push_back({captureSegment, captureOut < 0 ? 0 : captureOut - g.out,
                                captureOut < 0, *c, where()});
        }
        endedUnread = false;
    }
    void captureOn() {
        settle();
        if (endedUnread) {
            engine.service();
            readCapture();
        }
        INFO(where());
        CHECK(engine.captureLaunches(true));
        capturing = true;
        captureSegment = playing ? int(segments.size()) - 1 : -1;
        captureOut = playing ? done * kBlock : -1;
    }
    void captureOff() {
        settle();
        (void)engine.captureLaunches(false);
        capturing = false;
        engine.service();
        readCapture();
    }
    void service() {
        settle();
        if (partialPin) ++partialServices;
        engine.service();
        if (endedUnread) readCapture();
    }
    void noteLate() {
        if (const auto e = EngineTestAccess::launchLateEpoch(engine); e != UINT64_MAX)
            lateEnds[e] = EngineTestAccess::launchLateEnd(engine);
    }
    std::optional<TrackLaunch> state(const char* track) const {
        for (const auto& t : engine.launchState())
            if (t.track == id(track)) return t;
        return std::nullopt;
    }
    std::string plays(const char* track) const {
        const auto t = state(track);
        return t ? label(*t) : "?";
    }
    std::string node(const char* track) const {
        for (const detail::Node& n : EngineTestAccess::latestPlan(engine).nodes)
            if (n.id == id(track) && !n.players.empty()) {
                const auto& L = n.launch.now;
                if ((L.kind == detail::LaunchState::Kind::Clip ||
                     L.kind == detail::LaunchState::Kind::Held) &&
                    L.player >= 0)
                    return "clip " + n.players[std::size_t(L.player)].clip.str();
                return L.kind == detail::LaunchState::Kind::Arrangement ? "arrangement" : "stopped";
            }
        return "?";
    }
    bool anyQueued() const {
        for (const auto& t : engine.launchState())
            if (t.queued) return true;
        return !engine.launchesPending().empty();
    }
    bool queued(const char* track) const {
        const auto t = state(track);
        return t && t->queued.has_value();
    }
    std::size_t queuedTracks() const {
        std::size_t n = 0;
        for (const auto& t : engine.launchState()) n += t.queued.has_value();
        return n;
    }
    // Stopped (two cycles on, so the callback left the epoch) every unheard
    // launch is taken back; playing, once nothing is queued and the
    // render-ahead span has passed since the last change, with no slot's
    // switch ahead (one applied ahead may have its ack unread).
    bool settledStopped() const { return !playing && done - stoppedAt >= 2; }
    bool settledPlaying() const {
        return playing && !anyQueued() && done - quietSince >= 200 &&
               EngineTestAccess::slotsAhead(engine) == 0;
    }
    bool settled() const { return settledStopped() || settledPlaying(); }
    // After a service: launch.state against the nodes and against the newest
    // launch made on each track, and the slots held.
    void checkSettled() {
        if (!settled()) return;
        INFO(where());
        INFO("log:" << describe(engine.launchLog()));
        for (const char* track : kTracks) {
            // (Stopped, a launch queued for the play start may already be
            // in what the renderer prepared there.)
            if (queued(track)) continue;
            INFO(std::string(track));
            if (!unadopted) CHECK(node(track) == plays(track));
            CHECK(plays(track) == newest[track]);
        }
        // Nothing heard keeps a slot; a waiting launch keeps its own.
        const std::size_t held = EngineTestAccess::slotsHeld(engine);
        INFO("held: " << EngineTestAccess::heldSlots(engine));
        if (settledStopped())
            CHECK(held <= queuedTracks() + engine.launchesPending().size());
        else
            CHECK(held == 0);
    }
    Result<LaunchPlaced> tryLaunch(const std::vector<LaunchRequest>& requests,
                                   model::LaunchQuantize q) {
        settle();  // it is placed past what the renderer has rendered
        return engine.launch(requests, q);
    }
    void launched(const std::vector<LaunchRequest>& requests, const Result<LaunchPlaced>& placed) {
        INFO(where());
        CHECK(placed);
        if (!placed) return;
        for (const auto& r : requests)
            newest[r.track.str()] = r.action == LaunchLogEntry::Action::Clip
                                        ? "clip " + r.clip.str()
                                    : r.action == LaunchLogEntry::Action::Stop ? "stopped"
                                                                               : "arrangement";
        quietSince = done;
    }
};

// The offline replay of `log` from song sample `start` for `frames`, under
// `loop`.
inline std::vector<float> replay(const model::Session& s, const fs::path& dir,
                                 const std::vector<LaunchLogEntry>& log, std::int64_t start,
                                 std::size_t frames, LoopRange loop) {
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.startSeconds = double(start) / 48000;
    settings.endSeconds = settings.startSeconds + double(frames) / 48000 + 0.05;
    settings.blockSize = kBlock;
    settings.projectDir = dir;
    settings.launches = log;
    if (loop.active()) settings.loop = {double(loop.start) / 48000, double(loop.end) / 48000};
    auto r = renderOffline(s, pool, settings);
    REQUIRE(r);
    return r->audio.channels[0];
}

// A known limit, "D": a capture begun while playing inside a sounding note,
// which live holds and the replay, starting inside the note, never starts.
// One inside a held note is marked began_in_note (judge checks it, tr3Held);
// what is left here is a note's release tail just after its note-off, which
// only pre-roll would replay. `offset`: the start's frame from the
// epoch's first, `start` its song sample. Returns "D" or nothing. The frames
// left of a note of tr_3's clip `clip` (anchored at `anchor`) sounding just
// before song sample `at`, its fade included; 0 if none (120 BPM, 24000
// samples a beat; four-beat clips).
inline std::int64_t noteLeft(model::Id clip, std::int64_t anchor, std::int64_t at) {
    const std::int64_t beat = 24000, phase = ((at - anchor) % (4 * beat) + 4 * beat) % (4 * beat);
    const std::vector<std::pair<double, double>> notes =
        clip == id("cl_5") ? std::vector<std::pair<double, double>>{{0, 0.5}, {1, 1.5}}
                           : std::vector<std::pair<double, double>>{{0, 1}, {2, 3}};
    for (const auto& [on, off] : notes)
        if (phase > std::int64_t(on * beat) && phase < std::int64_t(off * beat) + kFade)
            return std::int64_t(off * beat) + kFade - phase;
    return 0;
}
// Whether such a note is sounding there.
inline bool noteSounding(model::Id clip, std::int64_t anchor, std::int64_t at) {
    return noteLeft(clip, anchor, at) > 0;
}
// Whether such a note is held there: begun before it and not yet ended
// (its release tail apart).
inline bool noteHeld(model::Id clip, std::int64_t anchor, std::int64_t at) {
    return noteLeft(clip, anchor, at) > kFade;
}
// Whether tr_3's clip holds a note where a capture begins at frame
// `offset` of `epoch` (song sample `start`): the capture is marked
// began_in_note (D) when it began while playing.
inline bool tr3Held(const std::vector<LaunchLogEntry>& log, std::uint64_t epoch,
                    std::int64_t offset, std::int64_t start) {
    const LaunchLogEntry* tr3 = nullptr;
    for (const LaunchLogEntry& e : log)
        if (e.track == id("tr_3") &&
            (e.epoch < epoch || (e.epoch == epoch && e.runningFrame <= offset)))
            tr3 = &e;
    return offset > 0 && tr3 && tr3->action == LaunchLogEntry::Action::Clip &&
           noteHeld(tr3->clip, tr3->anchorSample, start);
}
// A known limit, "C": the replay of a capture switched on while playing
// restarts the rack's Mod Outs at 0 and holds that to the first grid point,
// as an offline render from there does, where live keeps their history (the
// capture says began_mid_run); with cl_3's modulated take chain sounding, or
// fading out under a switch at or before the start, the frames up to the next
// grid point differ. The frames it covers.
inline std::int64_t cFrames(const std::vector<LaunchLogEntry>& log, std::uint64_t epoch,
                            std::int64_t offset, std::int64_t start) {
    const LaunchLogEntry *tr2 = nullptr, *before = nullptr;
    for (const LaunchLogEntry& e : log)
        if (e.track == id("tr_2") &&
            (e.epoch < epoch || (e.epoch == epoch && e.runningFrame <= offset)))
            before = tr2, tr2 = &e;
    // (By its phase too: a clip a seek back carried before its anchor.)
    const auto cl3 = [&](const LaunchLogEntry* e) {
        return e && e->action == LaunchLogEntry::Action::Clip && e->clip == id("cl_3");
    };
    const bool fading = tr2 && tr2->anchorSample <= start && start < tr2->anchorSample + kFade;
    if (!cl3(tr2) && !(fading && cl3(before))) return 0;
    return (32 - start % 32) % 32;
}
inline const char* faultAt(const std::vector<LaunchLogEntry>& log, std::uint64_t epoch,
                           std::int64_t offset, std::int64_t start, bool capture,
                           std::int64_t* frames = nullptr) {
    std::map<model::Id, const LaunchLogEntry*> newest;
    for (const LaunchLogEntry& e : log)
        if (e.epoch < epoch || (e.epoch == epoch && e.runningFrame <= offset)) newest[e.track] = &e;
    // The first class found, and the most frames from the start any of them
    // covers (compared after those).
    const char* f = nullptr;
    std::int64_t covered = 0;
    const auto hit = [&](const char* c, std::int64_t k) {
        if (!f) f = c;
        covered = std::max(covered, k);
    };
    for (const auto& [track, e] : newest) {
        // (D by its phase, also for a clip a seek back carried before its
        // anchor: live and the replay play it by its phase there.)
        if (track == id("tr_3") && e->action == LaunchLogEntry::Action::Clip && capture &&
            offset > 0 && noteSounding(e->clip, e->anchorSample, start))
            hit("D", noteLeft(e->clip, e->anchorSample, start));
    }
    if (frames) *frames = covered;
    return f;
}

// What each track plays as `epoch` begins (its newest entry from an earlier
// epoch, as a capture lists it at its start), then that epoch's entries.
inline std::vector<LaunchLogEntry> epochLog(const std::vector<LaunchLogEntry>& log,
                                            std::uint64_t epoch) {
    std::map<model::Id, LaunchLogEntry> before;
    std::vector<LaunchLogEntry> out;
    for (const LaunchLogEntry& e : log)
        if (e.epoch < epoch) before[e.track] = e;
    for (auto& [track, e] : before) {
        if (e.action == LaunchLogEntry::Action::Arrangement) continue;
        e.runningFrame = 0;
        e.epoch = epoch;
        out.push_back(e);
    }
    for (const LaunchLogEntry& e : log)
        if (e.epoch == epoch) out.push_back(e);
    return out;
}

// The frames from an epoch's start up to which two executors' logs place
// the same switches (each unquantized launch lands at its own executor's
// horizon): before the first entry in which they differ, less a margin.
inline std::int64_t sameUpTo(std::vector<LaunchLogEntry> a, std::vector<LaunchLogEntry> b,
                             std::int64_t length) {
    const auto order = [](const LaunchLogEntry& x, const LaunchLogEntry& y) {
        return std::tie(x.runningFrame, x.track.n) < std::tie(y.runningFrame, y.track.n);
    };
    std::sort(a.begin(), a.end(), order);
    std::sort(b.begin(), b.end(), order);
    for (std::size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
        const bool same = i < a.size() && i < b.size() && a[i].track == b[i].track &&
                          a[i].action == b[i].action && a[i].clip == b[i].clip &&
                          a[i].anchorSample == b[i].anchorSample &&
                          a[i].runningFrame == b[i].runningFrame;
        if (same) continue;
        std::int64_t at = length;
        if (i < a.size()) at = std::min(at, a[i].runningFrame);
        if (i < b.size()) at = std::min(at, b[i].runningFrame);
        return std::max<std::int64_t>(0, at - 128);
    }
    return length;
}

struct Counts {
    int epochs = 0, comparedEpochs = 0, captures = 0, comparedCaptures = 0, markedCaptures = 0;
    std::map<std::string, int> faults;
};

// Each epoch against its log's replay, and each capture read against its
// own (`q`'s run of the session `s`).
inline Counts judge(Sequence& q, const model::Session& s, const fs::path& dir) {
    Counts n;
    const auto log = q.engine.launchLog();
    const std::uint32_t latency = q.engine.outputLatency();
    const auto& out = q.backend.capture().channels[0];
    INFO("seed " << q.seed << std::string(q.anticipative ? " anticipative" : " in-callback")
                 << "; log:" << describe(log));
    // Each epoch as its log replays, short ones too (but its last frames
    // before a stop or seek, a crossfade and the shift, and an epoch a late
    // leave went on in, which a capture marks).
    for (const Segment& g : q.segments) {
        ++n.epochs;
        const auto [loop, length] = renderedAs(g, g.end - g.out - kFade);
        if (length <= 0 || q.lateEnds.count(g.epoch)) continue;
        std::int64_t covered = 0;
        if (const char* f = faultAt(log, g.epoch, 0, g.song, false, &covered)) ++n.faults[f];
        if (covered >= length) continue;
        auto offline = replay(s, dir, epochLog(log, g.epoch), g.song, std::size_t(length), loop);
        const std::size_t skip = std::size_t(covered);
        offline.erase(offline.begin(), offline.begin() + std::ptrdiff_t(skip));
        const std::size_t frames = std::size_t(length) - skip;
        INFO("began at step " << g.steps);
        INFO("epoch " << g.epoch << " from song " << g.song << " at frame " << g.out << ", "
                      << length << " frames (from " << skip << "): "
                      << differences(out, latency + std::size_t(g.out) + skip, offline, frames));
        CHECK(maxDiff(out, latency + std::size_t(g.out) + skip, offline, frames) == 0.0);
        ++n.comparedEpochs;
    }
    // A capture as heard sounds as its own replay.
    for (const Read& c : q.captures) {
        ++n.captures;
        const Segment& g = q.segments[std::size_t(c.segment)];
        // (On the live seeds the live Notes feed plays what the launches give
        // it, which the replay renders too: a capture there is compared like
        // any other, its liveInput fact apart.)
        CaptureFacts facts = c.capture.facts;
        if (q.liveFeed) facts.liveInput = false;
        const bool asHeard = facts == CaptureFacts{.fromPlayStart = facts.fromPlayStart};
        if (!c.capture.placed || c.capture.frames <= 4096) continue;
        INFO("capture read at " << c.where);
        INFO("capture from song " << c.capture.startSample << ", " << c.capture.frames
                                  << " frames, in epoch " << g.epoch << " (from song " << g.song
                                  << ", its frame " << c.offset
                                  << "); its launches:" << describe(c.capture.launches));
        // In an epoch a late leave went on in (the law there, no replay of
        // the epoch itself): begun over frames its renderer rendered before
        // it settled, never as heard, launch_unsettled or another reason
        // true; begun after it settled, compared with its replay below when
        // as heard. (A capture ends at a relocation, so its span touches
        // those frames exactly when it begins before the settle point.)
        if (const auto it = q.lateEnds.find(g.epoch); it != q.lateEnds.end()) {
            if (c.offset < it->second) {
                CHECK_FALSE(asHeard);
                ++n.markedCaptures;
                ++n.faults["late leave, before it settled, marked"];
                continue;
            }
            ++n.faults[asHeard ? "late leave, after it settled, compared"
                               : "late leave, after it settled, marked"];
        }
        if (!asHeard) {
            ++n.markedCaptures;
            // Begun while playing inside a held note: marked so (D).
            if (const auto at = locate(g, c.capture.startSample, c.offset);
                at && tr3Held(log, g.epoch, *at, c.capture.startSample)) {
                CHECK(c.capture.facts.beganInNote);
                ++n.faults["D, marked"];
            }
            continue;
        }
        // Located by its start, at or after where it was switched on (one
        // placed at a later service begins there). In-callback, neither a
        // seek while stopped nor a play start before the first cycle may
        // leave it an earlier start.
        const auto located = locate(g, c.capture.startSample, c.offset);
        // (anticipative, with a live input, one switched on while playing
        // after a relocation began at the previous epoch's count: the live
        // render published the heard clock before the epoch's first chunk set
        // its start.)
        CHECK(located.has_value());
        if (!located) continue;
        const std::int64_t offset = *located;
        std::int64_t covered = 0;
        // (Never inside a held note: that is marked, above.)
        CHECK_FALSE(tr3Held(log, g.epoch, offset, c.capture.startSample));
        const char* f = faultAt(log, g.epoch, offset, c.capture.startSample, true, &covered);
        if (f) ++n.faults[f];
        if (const std::int64_t cf =
                offset > 0 ? cFrames(log, g.epoch, offset, c.capture.startSample) : 0;
            cf > 0) {
            covered = std::max(covered, cf);
            ++n.faults["C"];
        }
        const std::int64_t length = c.capture.frames - 2048;
        if (covered >= length) continue;
        const std::int64_t at = g.out + offset + covered;
        auto offline = replay(s, dir, c.capture.launches, c.capture.startSample,
                              std::size_t(length), c.capture.loop);
        offline.erase(offline.begin(), offline.begin() + std::ptrdiff_t(covered));
        const std::size_t frames = std::size_t(length - covered);
        INFO("compared from its frame "
             << covered << " (" << std::string(f ? f : "no fault")
             << "): " << differences(out, latency + std::size_t(at), offline, frames));
        CHECK(maxDiff(out, latency + std::size_t(at), offline, frames) == 0.0);
        ++n.comparedCaptures;
    }
    return n;
}

// The two executors' epochs, frame for frame, where their logs agree.
inline int compareExecutors(Sequence& a, Sequence& b) {
    int compared = 0;
    const auto logA = a.engine.launchLog(), logB = b.engine.launchLog();
    const std::uint32_t latA = a.engine.outputLatency(), latB = b.engine.outputLatency();
    const auto& outA = a.backend.capture().channels[0];
    const auto& outB = b.backend.capture().channels[0];
    INFO("seed " << a.seed << "; in-callback log:" << describe(logA)
                 << "\nanticipative log:" << describe(logB));
    for (const Segment& g : a.segments) {
        // (A loop change may have begun an epoch in one of them alone.)
        const auto same = std::ranges::find(b.segments, g.change, &Segment::change);
        if (same == b.segments.end()) continue;
        const Segment& gb = *same;
        // (The anticipative run is heard a cycle later after a play start its
        // renderer held for.)
        REQUIRE(gb.out >= g.out);
        if (b.lateEnds.count(g.epoch)) continue;
        // (After such a play start the anticipative run has played a cycle
        // less, so an epoch that continues from where it was heard, a loop
        // change, begins elsewhere in the song: not comparable.)
        if (g.song != gb.song) continue;
        // (Not its last frames before a stop or seek, a crossfade and the
        // shift: the executors' tails there differed by 64 frames once, open.)
        const std::int64_t length = sameUpTo(epochLog(logA, g.epoch), epochLog(logB, gb.epoch),
                                             std::min(g.end - g.out, gb.end - gb.out) - kFade);
        if (length <= 0) continue;
        const std::int64_t skip = 0;
        const std::vector<float> slice(
            outB.begin() + std::ptrdiff_t(latB + std::size_t(gb.out + skip)),
            outB.begin() + std::ptrdiff_t(latB + std::size_t(gb.out + length)));
        const std::size_t frames = std::size_t(length - skip);
        INFO("began at step " << g.steps);
        INFO("epoch " << g.epoch << " and " << gb.epoch << " at frame " << g.out << ", " << length
                      << " frames (from " << skip << "): "
                      << differences(outA, latA + std::size_t(g.out + skip), slice, frames));
        CHECK(maxDiff(outA, latA + std::size_t(g.out + skip), slice, frames) == 0.0);
        ++compared;
    }
    return compared;
}

// One seeded sequence on both executors in lockstep. `longPlay`: one play
// with no stop or seek, unquantized or sixteenth launches and runs only
// (more launches heard in one epoch than there are slots). Returns the
// anticipative run's log and output, to check it repeats.
inline std::pair<std::string, std::vector<float>> runSequence(const model::Session& s,
                                                              const model::Session& edited,
                                                              const fs::path& dir,
                                                              std::uint64_t seed, int steps,
                                                              bool longPlay, bool liveFeed) {
    std::mt19937_64 rng(seed);
    // Uniform in [0, n): the generator's output is fixed by the standard,
    // the distribution classes are not.
    const auto pick = [&](std::uint64_t n) { return rng() % n; };
    Sequence a(s, dir, kInCallback, seed), b(s, dir, EngineOptions{.workers = 0}, seed);
    Sequence* both[] = {&a, &b};
    a.liveFeed = b.liveFeed = liveFeed;
    const auto each = [&](auto&& f) {
        for (Sequence* q : both) f(*q);
    };
    const auto note = [&](const std::string& what) { each([&](Sequence& q) { q.note(what); }); };
    const auto run = [&](std::int64_t n) { each([&](Sequence& q) { q.run(n); }); };
    bool editedPlan = false;
    // On both executors; while the transport relocates, a launch is refused
    // for a moment (launch.later): again a cycle on (on both), as a caller
    // would.
    const auto place = [&](const std::vector<LaunchRequest>& requests, model::LaunchQuantize q) {
        auto pa = a.tryLaunch(requests, q);
        auto pb = b.tryLaunch(requests, q);
        const auto later = [](const Result<LaunchPlaced>& p) {
            return !p && p.error().code == "launch.later";
        };
        for (int again = 0; (later(pa) || later(pb)) && again < 8; ++again) {
            run(1);
            if (later(pa)) pa = a.tryLaunch(requests, q);
            if (later(pb)) pb = b.tryLaunch(requests, q);
        }
        a.launched(requests, pa);
        b.launched(requests, pb);
    };
    const auto launch = [&] {
        std::vector<LaunchRequest> requests;
        const auto shape = pick(6);  // a track (0-2), two tracks (3, 4), or a scene (5)
        if (shape == 5) {
            const auto scene = pick(2);
            for (int t = 0; t < 3; ++t) {
                LaunchRequest r = request(kTracks[t], kClips[t][scene]);
                r.scene = id(kScenes[scene]);
                requests.push_back(r);
            }
        } else {
            for (int t = 0; t < 3; ++t) {
                const bool in = shape < 3 ? std::uint64_t(t) == shape : t != int(shape - 2);
                if (!in) continue;
                const auto which = pick(6);
                if (which == 4)
                    requests.push_back(backTo(kTracks[t]));
                else if (which == 5)
                    requests.push_back(
                        {id(kTracks[t]), LaunchLogEntry::Action::Stop, {}, std::nullopt});
                else
                    requests.push_back(request(kTracks[t], kClips[t][which % 2]));
            }
        }
        static const model::LaunchQuantize quantize[] = {
            model::LaunchQuantize::None, model::LaunchQuantize::Sixteenth,
            model::LaunchQuantize::Beat, model::LaunchQuantize::Bar};
        const auto q = quantize[longPlay ? pick(2) : pick(4)];
        std::string what = "launch";
        for (const auto& r : requests)
            what += "," + r.track.str() + "=" +
                    (r.action == LaunchLogEntry::Action::Clip   ? r.clip.str()
                     : r.action == LaunchLogEntry::Action::Stop ? std::string("stop")
                                                                : std::string("arr"));
        if (shape == 5) what += "(scene)";
        note(what + "q" + std::to_string(int(q)));
        place(requests, q);
    };
    each([](Sequence& q) {
        q.play();
        q.run(20);
        q.settle();
        q.engine.service();
    });
    bool late = false;
    int step = 0;
    for (; step < steps && a.done * kBlock < kFrames - 48000; ++step) {
        each([&](Sequence& q) {
            q.step = step;
            q.settle();
        });
        const auto r = pick(100);
        if (longPlay) {
            if (r < 50) {
                launch();
            } else {
                const std::int64_t n = 1 + std::int64_t(pick(250));
                note("run" + std::to_string(n));
                run(n);
            }
        } else if (r < 26) {
            launch();
        } else if (r < 52) {
            const std::int64_t n =
                pick(3) == 0 ? 1 + std::int64_t(pick(8)) : 1 + std::int64_t(pick(400));
            note("run" + std::to_string(n));
            if (late && !longPlay) {  // the late leave settles in this step
                a.run(n);
                b.releaseStep(n, [&] {
                    if (a.capturing || b.capturing) return;
                    note("capture on, in the hold");
                    ++b.holdCaptures;
                    a.captureOn();
                    b.captureOn();
                });
            } else {
                run(n);
            }
        } else if (r < 60) {
            note(a.playing ? "pause" : "play");
            each([](Sequence& q) { q.playing ? q.pause() : q.play(); });
        } else if (r < 68) {
            const std::int64_t sample = std::int64_t(pick(12 * 128)) * 375;  // k/128 s
            // Sometimes (from the timing generator) a seek where the
            // transport is, inside the render-ahead span before a queued
            // launch's boundary: the launch applied ahead by the renderer,
            // the renderer refilled past the boundary before any service,
            // then the service, which places it again there (a renderer that
            // did not hold placed it a bar later than the callback's executor
            // did).
            const auto t = b.pickTiming(3);
            if (a.playing && b.pickTiming(3) == 0) {
                const std::vector<LaunchRequest> queued{
                    request(kTracks[t], kClips[t][b.pickTiming(2)])};
                note("launch," + queued[0].track.str() + "=" + queued[0].clip.str() +
                     "qBar, seek in its span");
                place(queued, model::LaunchQuantize::Bar);
                std::int64_t boundary = -1;
                for (const auto& w : a.engine.launchesPending())
                    if (w.request.track == queued[0].track) boundary = w.placed.stream;
                if (boundary >= 0) {
                    const std::int64_t played = EngineTestAccess::playedStream(a.engine);
                    run(std::max<std::int64_t>(0, (boundary - 8000 - played) / kBlock));
                    each([](Sequence& q) { q.settle(); });
                    const std::int64_t here = a.engine.transport().sample;
                    note("seek" + std::to_string(here));
                    each([&](Sequence& q) {
                        q.seek(here);
                        q.settle();
                    });
                    run(2);
                    each([](Sequence& q) {
                        q.settle();
                        q.service();
                    });
                    ++b.seeksInSpan;
                }
            } else {
                note("seek" + std::to_string(sample));
                each([&](Sequence& q) { q.seek(sample); });
            }
        } else if (r < 71) {
            // The transport loop on (1 to 3 s from somewhere in the first 4 s) or off.
            LoopRange to = a.loop;
            if (to.on) {
                to.on = false;
            } else {
                to.start = std::int64_t(pick(4 * 128)) * 375;
                to.end = to.start + std::int64_t(1 + pick(3)) * 48000;
                to.on = true;
            }
            note("loop" + (to.on ? std::to_string(to.start) + "-" + std::to_string(to.end)
                                 : std::string("off")));
            each([&](Sequence& q) { q.setLoop(to); });
        } else if (r < 73) {
            // A plan swap that sounds the same (a spare track comes or goes).
            editedPlan = !editedPlan;
            note("edit");
            each([&](Sequence& q) { q.edit(editedPlan ? edited : s, dir); });
        } else if (r < 77) {
            if (!a.playing) {
                note("play");
                each([](Sequence& q) { q.play(); });
            }
        } else if (r < 84) {
            note(a.capturing ? "capture off" : "capture on");
            each([](Sequence& q) { q.capturing ? q.captureOff() : q.captureOn(); });
        } else if (r < 86) {
            note("late");
            late = b.lateLeave = true;
            EngineTestAccess::rendererLeaveLate(b.engine, true);
        } else if (r < 89) {
            // A storm: more one-cycle seeks than the ring of epoch ends holds,
            // no service, then a launch, then long enough to be compared.
            const auto seeks = 64 + std::int64_t(pick(12));
            const std::int64_t sample = std::int64_t(pick(12 * 128)) * 375;
            if (a.playing) {
                // First a launch heard with no service after it, so its ack
                // is unread through the storm: the next launch reads the acks
                // before it reuses a slot.
                const auto t = pick(3);
                const std::vector<LaunchRequest> heard{request(kTracks[t], kClips[t][pick(2)])};
                note("launch," + heard[0].track.str() + "=" + heard[0].clip.str() + "q0, run100");
                place(heard, model::LaunchQuantize::None);
                run(100);
            }
            note("storm" + std::to_string(seeks));
            for (std::int64_t i = 0; i < seeks; ++i)
                each([&](Sequence& q) {
                    q.settle();
                    q.seek(sample);
                    q.run(1);
                });
            each([](Sequence& q) { q.settle(); });
            launch();
            const std::int64_t n = 200 + std::int64_t(pick(200));
            note("run" + std::to_string(n));
            run(n);
        } else if (r < 95) {
            // A launch while stopped that starts the transport, as
            // launch.scene and launch.clip do: stopped, sought, with or
            // without a late renderer leave and a service, launched for the
            // play start, then played. It sounds from the play start on both
            // executors, logged there: never missed and placed a bar later.
            // (The late leave first, so that the relocations below are late
            // whatever the renderer thread's timing.)
            const bool lateNow = pick(2) == 0;
            if (lateNow) {
                note("late");
                late = b.lateLeave = true;
                EngineTestAccess::rendererLeaveLate(b.engine, true);
            }
            // Stopped once what was launched has settled (a stop inside a
            // crossfade or over an unheard launch is B's, other steps').
            if (a.playing) {
                note("run300, service, pause");
                run(300);
                each([](Sequence& q) {
                    q.settle();
                    q.service();
                    q.pause();
                });
            }
            const std::int64_t sample = std::int64_t(pick(12 * 128)) * 375;
            // The launch after a cycle, before any, or inside the cycle that
            // takes the seek (the in-callback executor's hook; the
            // anticipative one launches before it), a late leave held or not.
            // (Before any cycle with one held, the renderer holds before the
            // launch, released holds again, and the callback's first cycle
            // records the end it waits for: awaitRendered must not take the
            // hold decided before that for full.)
            const auto timing = pick(3);
            each([&](Sequence& q) { q.seek(sample); });
            std::vector<LaunchRequest> requests;
            if (const auto scene = pick(3); scene < 2) {
                for (int t = 0; t < 3; ++t) {
                    LaunchRequest req = request(kTracks[t], kClips[t][scene]);
                    req.scene = id(kScenes[scene]);
                    requests.push_back(req);
                }
            } else {
                const auto t = pick(3);
                requests.push_back(request(kTracks[t], kClips[t][pick(2)]));
            }
            const auto q = pick(2) == 0 ? model::LaunchQuantize::Bar : model::LaunchQuantize::None;
            const bool serviced = pick(2) == 0;
            note("seek" + std::to_string(sample) +
                 (timing == 0   ? ", run1"
                  : timing == 1 ? ""
                                : ", the launch inside the cycle") +
                 (serviced ? ", service" : ""));
            std::optional<Result<LaunchPlaced>> pa, pb;
            if (timing == 0) {
                run(1);
                if (serviced) each([](Sequence& q2) { q2.service(); });
                pa = a.tryLaunch(requests, q);
                pb = b.tryLaunch(requests, q);
            } else if (timing == 1) {
                if (serviced) each([](Sequence& q2) { q2.service(); });
                pa = a.tryLaunch(requests, q);
                pb = b.tryLaunch(requests, q);
            } else {
                if (serviced) each([](Sequence& q2) { q2.service(); });
                struct Inside {
                    Sequence* q;
                    const std::vector<LaunchRequest>* requests;
                    model::LaunchQuantize quantize;
                    std::optional<Result<LaunchPlaced>>* placed;
                };
                Inside inside{&a, &requests, q, &pa};
                EngineTestAccess::afterEpochTaken(
                    a.engine,
                    [](void* c) {
                        [[maybe_unused]] const rt::ScopedRtsanDisabler off;  // the test's thread
                        auto& in = *static_cast<Inside*>(c);
                        if (!*in.placed) *in.placed = in.q->tryLaunch(*in.requests, in.quantize);
                    },
                    &inside);
                pb = b.tryLaunch(requests, q);
                run(1);
                EngineTestAccess::afterEpochTaken(a.engine, nullptr, nullptr);
                REQUIRE(pa.has_value());
            }
            note("launch while stopped " + std::to_string(requests.size()) + " q" +
                 std::to_string(int(q)) + ", play");
            a.launched(requests, *pa);
            b.launched(requests, *pb);
            each([](Sequence& q2) { q2.play(); });
            const std::int64_t n = 50 + std::int64_t(pick(350));
            note("run" + std::to_string(n));
            run(n);
            each([](Sequence& q2) { q2.service(); });
            for (Sequence* q2 : both) {
                const auto& placed = q2 == &a ? *pa : *pb;
                if (!placed) continue;
                INFO(q2->where());
                const auto log = q2->engine.launchLog();
                INFO("log:" << describe(log));
                for (const auto& req : requests) {
                    // Its epoch's entry for it: one, at the play start.
                    int entries = 0;
                    for (const LaunchLogEntry& le : log)
                        if (le.epoch == placed->epoch && le.track == req.track &&
                            le.clip == req.clip) {
                            ++entries;
                            CHECK(le.runningFrame == placed->stream);
                        }
                    CHECK(entries == 1);
                }
            }
        } else {
            note("run1");
            run(1);
        }
        late = b.lateLeave;
        if (pick(100) < 85) {
            each([](Sequence& q) {
                q.settle();
                q.service();
                q.checkSettled();
            });
            // Both executors hold the same launch.state, settled (stopped,
            // what a launch queued for the play start shows can differ).
            if (a.settled() && b.settled()) {
                INFO(b.where());
                INFO("in-callback log:" << describe(a.engine.launchLog()));
                INFO("anticipative log:" << describe(b.engine.launchLog()));
                for (const char* track : kTracks) {
                    if (!a.playing && (a.queued(track) || b.queued(track))) continue;
                    INFO(std::string(track)
                         << ": in-callback " << a.plays(track)
                         << (a.queued(track) ? " (queued)" : "") << ", anticipative "
                         << b.plays(track) << (b.queued(track) ? " (queued)" : ""));
                    CHECK(a.plays(track) == b.plays(track));
                    CHECK(a.queued(track) == b.queued(track));
                }
            }
        }
        each([](Sequence& q) { q.noteLate(); });
    }
    b.settle();  // (as above)
    EngineTestAccess::rendererLeaveLate(b.engine, false);
    b.lateLeave = false;
    each([](Sequence& q) {
        q.settle();
        if (q.playing) q.pause();
        q.run(10);
        q.service();
        q.checkSettled();
        q.noteLate();
        q.engine.stop();
        INFO(q.where());
        CHECK(q.engine.processErrors() == 0);
        if (q.anticipative) CHECK(q.engine.anticipationMisses() == 0);
        // A launch placed at a play start is never missed there.
        CHECK(EngineTestAccess::playStartMissed(q.engine) == 0);
        CHECK(EngineTestAccess::passedPending(q.engine) == 0);
        q.checkPlacedAgain();
    });
    const int executors = compareExecutors(a, b);
    for (Sequence* q : both) {
        const Counts n = judge(*q, s, dir);
        std::string faults;
        for (const auto& [k, v] : n.faults)
            faults += (faults.empty() ? "" : ", ") + k + " " + std::to_string(v);
        MESSAGE("seed " << seed << std::string(q->anticipative ? " anticipative" : " in-callback")
                        << ": " << step << " steps, " << n.epochs << " epochs (" << n.comparedEpochs
                        << " against the replay, " << executors << " against the other executor), "
                        << n.captures << " captures read (" << n.comparedCaptures << " compared, "
                        << n.markedCaptures << " not as heard), " << q->engine.launchLog().size()
                        << " launches logged, " << q->partialReleases
                        << " late leaves released part of the way ahead, " << q->heldCycles
                        << " cycles before a released renderer settled, " << q->partialServices
                        << " services with a relocation's renderer kept short, " << q->holdCaptures
                        << " captures switched on in a late leave's hold, " << q->seeksInSpan
                        << " seeks inside the span before a queued boundary, "
                        << q->gapEpochs.size() << " loop-change gap epochs, " << q->stalledHolds
                        << " law points after a stall past a hold; counted, not compared "
                           "(faults), and late-leave captures: "
                        << (faults.empty() ? std::string("none") : faults));
    }
    return {describe(b.engine.launchLog()), b.backend.capture().channels[0]};
}

// The seeded sets, by test_sets.h's choice: Short by default, sized for a
// native CI runner (ctest runs 6 entries on 4 cores there, and each of the
// harness's hand-offs to the renderer waits for the scheduler); Full with
// SUPPLE_TESTS_FULL=1 (tools/ci/run-all.sh, release); Reduced under
// ThreadSanitizer and AddressSanitizer unless SUPPLE_TESTS_FULL=sanitizer.
// SUPPLE_SEQUENCE_SEED is read only in test_launch_sequence.cpp (_live and
// _repeat ignore it).
struct Sets {
    std::uint64_t lastNotes;          // Notes-feed seeds 1..lastNotes
    int seedSteps;                    // steps of each such seed
    int longSteps;                    // the long play (seed 101)
    int notesRepeat;                  // seed 3, run twice
    std::vector<std::uint64_t> live;  // live-feed seeds
    int liveSteps;
    int liveRepeat;  // seed 10, run twice
};
inline Sets sets() {
#if defined(__SANITIZE_THREAD__)
    constexpr bool kTsan = true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
    constexpr bool kTsan = true;
#else
    constexpr bool kTsan = false;
#endif
#else
    constexpr bool kTsan = false;
#endif
    namespace t = supple::engine::test;
    const t::TestSet set = t::testSet();
    if (set == t::TestSet::Full) return {8, 400, 1200, 200, {9, 10, 11, 12}, 400, 200};
    if (set == t::TestSet::Reduced) {
        if (kTsan) return {2, 400, 300, 100, {9, 12}, 400, 100};
        return {2, 200, 150, 100, {9, 12}, 200, 100};
    }
    // Short: the seeds that reach the rarest orders, for as many steps as
    // those need (seed 12 at 400, seed 10's repeat at 200), and one Notes
    // seed, a short long play and a short Notes repeat.
    return {1, 100, 100, 50, {12}, 400, 200};
}

}  // namespace launch_sequence_test
