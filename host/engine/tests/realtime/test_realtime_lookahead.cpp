// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Real time equals offline for a compensated take's look-ahead, at locates and loops.
#include <doctest/doctest.h>
#include "../../../../tests/file_platform.h"
#include "../../../clap-host/tests/gain_control.h"

#include <atomic>
#include <bit>

#include "engine_test_access.h"
#include "playrate/rate_sources.h"
#include "realtime/deadline_stats.h"
#include "realtime/realtime_support.h"

// A take chain compensated for the 64-frame latency after its instrument
// runs its notes that far ahead. After a locate, the notes between the
// locate and that look-ahead are due already: they play at once, late, at
// the first frame, on the unity and the rate path, at the song's start and
// after a seek. A seek plays as the offline render from there.
TEST_CASE("a compensated take's notes inside its look-ahead play at once after a locate" *
          doctest::description("rt")) {
    const auto session = [](double rate) {
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        auto project = t.project();
        project.playrate = {rate, false};
        t.setProject(project);
        model::Track track;
        track.parent = kMaster;
        const Id tr = t.create(track);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(tr); });
        model::FxInstance synth;
        synth.plugin.id = "com.suppleaudio.test.sine";
        model::FxInstance delay;
        delay.plugin.id = "com.suppleaudio.test.gain";
        delay.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                                      "params":{"latency":"short"}})")
                          .value();
        model::Take take;
        take.chain = {t.create(synth), t.create(delay)};
        model::MidiSource src;
        src.sequence.ppq = 960;
        src.sequence.length = 16 * 960;
        // At the song's start, and 25 frames after 1 s (inside the look-ahead
        // of a seek there).
        src.sequence.notes = {{0, 960, 0, 60, 100, 0}, {1921, 960, 0, 72, 100, 0}};
        take.source = t.create(src);
        const Id tk = t.create(take);
        model::Item item;
        item.track = tr;
        item.length = 8.0;
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
        return t.commit().value();
    };
    const auto first = [](const std::vector<float>& x) {
        double peak = 0;
        for (std::size_t i = 0; i < 2000; ++i) peak = std::max(peak, std::fabs(double(x[i])));
        return peak;
    };
    constexpr std::int64_t kFrames = 24000;
    for (const double rate : {1.0, 1.25})
        for (const double from : {0.0, 1.0}) {
            INFO("rate " << rate << ", from " << from);
            const auto s = session(rate);
            auto pool = makePool();
            const auto offline =
                renderOffline(s, pool, {.startSeconds = from, .endSeconds = from + 1.0}).value();
            const auto& want = offline.audio.channels[0];
            REQUIRE(want.size() >= static_cast<std::size_t>(kFrames));
            CHECK(first(want) > 0.05);
            for (const EngineOptions& options : kBothExecutors) {
                INFO("anticipative " << options.anticipative << ", workers " << options.workers);
                auto rtPool = makePool();
                MediaCache media;
                DummyBackend backend(keyboard({}, kFrames + 4096));
                Engine engine(rtPool, media, options);
                REQUIRE(
                    engine
                        .start(backend, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true})
                        .ok());
                REQUIRE(engine.load(s));
                REQUIRE(engine.awaitPlan());
                if (from > 0) engine.seek(from);
                engine.play();
                runFrames(engine, backend, options, kFrames, 256);
                CHECK(engine.processErrors() == 0);
                engine.stop();
                REQUIRE(engine.outputLatency() == 0);
                const auto& got = backend.capture().channels[0];
                CHECK(first(got) > 0.05);
                CHECK(maxDiff(got, 0, want, static_cast<std::size_t>(kFrames)) == 0.0);
            }
        }
}

// A compensated take (64 frames of latency after its instrument) with a note
// just after the loop start, inside its look-ahead: every pass plays it on
// time. The chain takes the note before the wrap, its look-ahead early, at
// unity and under a master playrate. With the loop at 0.5 s the first pass
// reaches the note without a wrap, as the offline render (no loop there)
// does, and every later pass plays as the first. With the loop at the song's
// start the first pass plays the note late (it is due at the first frame);
// every later pass plays it on time, as the other loop's first pass.
TEST_CASE("a compensated take's note just after the loop start plays on time every pass" *
          doctest::description("rt")) {
    // The note `tick`s into the song, 0.125 s long.
    const auto session = [](double rate, int tick) {
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        auto project = t.project();
        project.playrate = {rate, false};
        t.setProject(project);
        model::Track track;
        track.parent = kMaster;
        const Id tr = t.create(track);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(tr); });
        model::FxInstance synth;
        synth.plugin.id = "com.suppleaudio.test.sine";
        model::FxInstance delay;
        delay.plugin.id = "com.suppleaudio.test.gain";
        delay.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                                      "params":{"latency":"short"}})")
                          .value();
        model::Take take;
        take.chain = {t.create(synth), t.create(delay)};
        model::MidiSource src;
        src.sequence.ppq = 960;
        src.sequence.length = 16 * 960;
        src.sequence.notes = {{tick, 240, 0, 72, 100, 0}};
        take.source = t.create(src);
        const Id tk = t.create(take);
        model::Item item;
        item.track = tr;
        item.length = 8.0;
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
        return t.commit().value();
    };
    constexpr int kPasses = 5;
    for (const double rate : {1.0, 1.25}) {
        // Device frames: one pass (0.5 s of timeline), and the loop at 0.5 s's
        // first pass, on time, offline (the note 25 frames into it).
        const auto pass = static_cast<std::size_t>(24000 / rate);
        auto pool = makePool();
        const auto offline =
            renderOffline(session(rate, 961), pool, {.startSeconds = 0, .endSeconds = 1.0}).value();
        REQUIRE(offline.audio.channels[0].size() >= 2 * pass);
        const std::vector<float> onTime(
            offline.audio.channels[0].begin() + static_cast<std::ptrdiff_t>(pass),
            offline.audio.channels[0].begin() + static_cast<std::ptrdiff_t>(2 * pass));
        double heard = 0;
        for (const float x : onTime) heard = std::max(heard, std::fabs(double(x)));
        REQUIRE(heard > 0.05);
        for (const bool atStart : {false, true})
            for (const std::uint32_t block : {256u, 37u})
                for (const EngineOptions& options : kBothExecutors) {
                    INFO("rate " << rate << ", loop at " << (atStart ? 0.0 : 0.5) << ", block "
                                 << block << ", anticipative " << options.anticipative
                                 << ", workers " << options.workers);
                    const auto s = session(rate, atStart ? 1 : 961);
                    const std::size_t start = atStart ? 0 : pass;  // the loop start
                    const std::size_t frames = start + kPasses * pass;
                    auto rtPool = makePool();
                    MediaCache media;
                    DummyBackend backend(keyboard({}, static_cast<std::int64_t>(frames) + 4096));
                    Engine engine(rtPool, media, options);
                    REQUIRE(
                        engine
                            .start(backend,
                                   {.sampleRate = 48000, .blockSize = block, .midiInputs = true})
                            .ok());
                    REQUIRE(engine.load(s));
                    REQUIRE(engine.awaitPlan());
                    engine.setLoop(atStart ? 0.0 : 0.5, atStart ? 0.5 : 1.0, true);
                    engine.play();
                    runFrames(engine, backend, options, static_cast<std::int64_t>(frames), block);
                    CHECK(engine.processErrors() == 0);
                    engine.stop();
                    REQUIRE(engine.outputLatency() == 0);
                    const auto& L = backend.capture().channels[0];
                    if (!atStart)  // up to the first wrap: the offline render
                        CHECK(maxDiff(L, 0, offline.audio.channels[0], start + pass) == 0.0);
                    // Every pass after the first: on time.
                    for (int k = 1; k < kPasses; ++k) {
                        INFO("pass " << k);
                        CHECK(maxDiff(L, start + static_cast<std::size_t>(k) * pass, onTime,
                                      pass) == 0.0);
                    }
                }
    }
}

// A short item 25 frames after the loop start, inside the look-ahead of its
// take FX (64 frames of latency): an audio take, and a MIDI one through the
// same FX after an instrument. Every pass plays it on time: the chain takes
// its input before the wrap, at unity and under a master playrate. With the
// loop at 0.5 s the first pass reaches the item without a wrap, as offline
// does; with the loop at the song's start every later pass plays as that
// first pass (the song's start itself cannot run ahead).
TEST_CASE("a short take inside its take FX's look-ahead after the loop start plays every pass" *
          doctest::description("rt")) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-engine-loop-take-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(2, std::vector<float>(48000));
    for (std::size_t i = 0; i < 48000; ++i)
        tone.channels[0][i] = tone.channels[1][i] =
            static_cast<float>(0.5 * std::sin(2 * 3.141592653589793 * 440.0 * double(i) / 48000.0));
    REQUIRE(audio::writeWav(dir / "media" / "tone.wav", tone));
    // The item at `at` beats (the loop start plus 25 frames), 0.125 s long
    // (item positions are in beats here: 120 BPM, 24000 frames a beat).
    const auto session = [](double rate, bool audio, double at) {
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        auto project = t.project();
        project.playrate = {rate, false};
        t.setProject(project);
        model::Track track;
        track.parent = kMaster;
        const Id tr = t.create(track);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(tr); });
        model::FxInstance delay;
        delay.plugin.id = "com.suppleaudio.test.gain";
        delay.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                                      "params":{"latency":"short"}})")
                          .value();
        model::Take take;
        if (audio) {
            take.source = t.create(model::MediaSource{"tone.wav", "", "wav", 48000, 2, 48000});
        } else {
            model::FxInstance synth;
            synth.plugin.id = "com.suppleaudio.test.sine";
            take.chain.push_back(t.create(synth));
            model::MidiSource src;
            src.sequence.ppq = 960;
            src.sequence.length = 240;
            src.sequence.notes = {{0, 240, 0, 72, 100, 0}};
            take.source = t.create(src);
        }
        take.chain.push_back(t.create(delay));
        const Id tk = t.create(take);
        model::Item item;
        item.track = tr;
        item.position = at;
        item.length = 0.25;
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
        return t.commit().value();
    };
    constexpr int kPasses = 5;
    constexpr double kAfter = 25.0 / 24000.0;  // beats
    for (const bool audio : {true, false})
        for (const double rate : {1.0, 1.25}) {
            const auto pass = static_cast<std::size_t>(24000 / rate);  // 0.5 s of timeline
            auto pool = makePool();
            const auto offline =
                renderOffline(session(rate, audio, 1.0 + kAfter), pool,
                              {.startSeconds = 0, .endSeconds = 1.0, .projectDir = dir})
                    .value();
            REQUIRE(offline.warnings.empty());
            REQUIRE(offline.audio.channels[0].size() >= 2 * pass);
            const std::vector<float> onTime(
                offline.audio.channels[0].begin() + static_cast<std::ptrdiff_t>(pass),
                offline.audio.channels[0].begin() + static_cast<std::ptrdiff_t>(2 * pass));
            double heard = 0;
            for (const float x : onTime) heard = std::max(heard, std::fabs(double(x)));
            REQUIRE(heard > 0.05);
            for (const bool atStart : {false, true})
                for (const std::uint32_t block : {256u, 37u})
                    for (const EngineOptions& options : kBothExecutors) {
                        INFO(std::string(audio ? "audio" : "midi")
                             << ", rate " << rate << ", loop at " << (atStart ? 0.0 : 0.5)
                             << ", block " << block << ", anticipative " << options.anticipative
                             << ", workers " << options.workers);
                        const auto s = session(rate, audio, (atStart ? 0.0 : 1.0) + kAfter);
                        const std::size_t start = atStart ? 0 : pass;  // the loop start
                        const std::size_t frames = start + kPasses * pass;
                        auto rtPool = makePool();
                        MediaCache media;
                        DummyBackend backend(
                            keyboard({}, static_cast<std::int64_t>(frames) + 4096));
                        Engine engine(rtPool, media, options);
                        REQUIRE(engine
                                    .start(backend, {.sampleRate = 48000,
                                                     .blockSize = block,
                                                     .midiInputs = true})
                                    .ok());
                        REQUIRE(engine.load(s, dir));
                        REQUIRE(engine.awaitPlan());
                        engine.setLoop(atStart ? 0.0 : 0.5, atStart ? 0.5 : 1.0, true);
                        engine.play();
                        runFrames(engine, backend, options, static_cast<std::int64_t>(frames),
                                  block);
                        CHECK(engine.processErrors() == 0);
                        engine.stop();
                        REQUIRE(engine.outputLatency() == 0);
                        const auto& L = backend.capture().channels[0];
                        if (!atStart)  // up to the first wrap: the offline render
                            CHECK(maxDiff(L, 0, offline.audio.channels[0], start + pass) == 0.0);
                        for (int k = 1; k < kPasses; ++k) {
                            INFO("pass " << k);
                            CHECK(maxDiff(L, start + static_cast<std::size_t>(k) * pass, onTime,
                                          pass) == 0.0);
                        }
                    }
        }
    std::filesystem::remove_all(dir);
}

// A compensated take around a loop at [0.5 s, 1 s): every pass after the
// first plays as the first, which plays as offline, at unity and under a
// master playrate. Its item may end before the loop end (before the
// look-ahead wraps) or start at the loop start; notes may lie exactly at
// the loop's start or end (the end's is never heard). A note crossing the
// loop end ends at the wrap: every later pass plays as the second (the
// first has no released note before it).
TEST_CASE("a compensated take around the loop plays every pass as the first" *
          doctest::description("rt")) {
    struct Shape {
        const char* name;
        std::vector<std::pair<int, int>> notes;
        double position, length;
        bool crossing = false;
    };
    const std::vector<Shape> shapes = {
        {"the item ends before the loop end", {{961, 240}}, 0.0, 0.75},
        {"the item starts at the loop start", {{1, 240}}, 0.5, 0.25},
        {"the item ends inside the look-ahead", {{961, 240}}, 0.0, 0.999},
        {"notes at the loop start and end", {{960, 240}, {1920, 240}}, 0.0, 4.0},
        {"a note crossing the loop end", {{1900, 240}}, 0.0, 4.0, true},
    };
    constexpr int kPasses = 5;
    for (const Shape& shape : shapes)
        for (const double rate : {1.0, 1.25}) {
            const auto pass = static_cast<std::size_t>(24000 / rate);
            const auto session =
                compensatedTakeSession(rate, shape.notes, shape.position, shape.length);
            auto pool = makePool();
            const auto offline =
                renderOffline(session, pool, {.startSeconds = 0, .endSeconds = 1.0}).value();
            REQUIRE(offline.audio.channels[0].size() >= 2 * pass);
            REQUIRE(peakOf(offline.audio.channels[0], pass, 2 * pass) > 0.05);
            for (const std::uint32_t block : {256u, 37u})
                for (const EngineOptions& options : kBothExecutors) {
                    INFO(std::string(shape.name)
                         << ", rate " << rate << ", block " << block << ", anticipative "
                         << options.anticipative << ", workers " << options.workers);
                    const std::size_t frames = (kPasses + 1) * pass;
                    auto rtPool = makePool();
                    MediaCache media;
                    DummyBackend backend(keyboard({}, static_cast<std::int64_t>(frames) + 4096));
                    Engine engine(rtPool, media, options);
                    REQUIRE(
                        engine
                            .start(backend,
                                   {.sampleRate = 48000, .blockSize = block, .midiInputs = true})
                            .ok());
                    REQUIRE(engine.load(session));
                    REQUIRE(engine.awaitPlan());
                    engine.setLoop(0.5, 1.0, true);
                    engine.play();
                    runFrames(engine, backend, options, static_cast<std::int64_t>(frames), block);
                    CHECK(engine.processErrors() == 0);
                    engine.stop();
                    const auto& L = backend.capture().channels[0];
                    // Up to the first wrap: the offline render.
                    CHECK(maxDiff(L, 0, offline.audio.channels[0], 2 * pass) == 0.0);
                    // A note crossing the loop end: the second pass begins with
                    // its release, and the note has ended well before its own
                    // onset again.
                    const std::vector<float> first(
                        shape.crossing
                            ? L.begin() + static_cast<std::ptrdiff_t>(2 * pass)
                            : offline.audio.channels[0].begin() + static_cast<std::ptrdiff_t>(pass),
                        (shape.crossing ? L.begin() : offline.audio.channels[0].begin()) +
                            static_cast<std::ptrdiff_t>((shape.crossing ? 3 : 2) * pass));
                    if (shape.crossing) CHECK(peakOf(first, pass / 4, pass / 4 + pass / 2) == 0.0);
                    for (int k = shape.crossing ? 2 : 1; k < kPasses; ++k) {
                        INFO("pass " << k);
                        CHECK(maxDiff(L, (static_cast<std::size_t>(k) + 1) * pass, first, pass) ==
                              0.0);
                    }
                }
        }
}

// The loop at [0.5 s, 1 s), a compensated take's note 25 frames after the
// loop start: playing from inside its look-ahead before the loop end (a seek
// there, before play or, in the callback, while playing), and a plan swap
// there after the take has wrapped early, every following pass plays the
// note on time. A swap that also takes the latency away (its take FX's)
// wraps afresh: the note the chain took early ends at the wrap, and the pass
// plays as the new session's. (The seek is before the note is due: one later
// is a locate past it, which plays it at once, late.)
TEST_CASE(
    "a compensated take's note after the loop start: a seek or a plan swap in its "
    "look-ahead" *
    doctest::description("rt")) {
    constexpr int kPasses = 4;
    // Timeline frames before the loop end: inside the look-ahead (64 device
    // frames, 80 timeline frames at 1.25), before the note's input is due.
    constexpr std::int64_t kBefore = 60;
    enum class Change { PlayThere, SeekThere, SwapThere, NoLatencyThere };
    for (const double rate : {1.0, 1.25}) {
        const auto pass = static_cast<std::size_t>(24000 / rate);
        struct Sessions {
            model::Session session, edited, noLatency;
        };
        // The song with a take that is late `delays` times. The plan swap: the same take beside a
        // new, empty track, or without its latency.
        const auto sessions = [&](int delays) {
            Sessions out{compensatedTakeSession(rate, {{961, 240}}), {}, {}};
            model::EditTxn later(out.session, 2);
            const Id take = (*out.session.takes.begin()).id;
            for (int i = 1; i < delays; ++i) {
                const Id fx = later.create(engine_fixture::fxOf("com.suppleaudio.test.gain", true));
                later.modify<model::Take>(take, [&](model::Take& x) { x.chain.push_back(fx); });
            }
            out.session = later.commit().value();
            model::EditTxn more(out.session, 3);
            engine_fixture::addChannel(more);
            out.edited = more.commit().value();
            model::EditTxn none(out.session, 3);
            for (const auto& e : out.session.fx)
                if (e.value->plugin.id == "com.suppleaudio.test.gain")
                    none.modify<model::FxInstance>(e.id, [](model::FxInstance& fx) {
                        fx.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                                                   "params":{"latency":"none"}})")
                                       .value();
                    });
            out.noLatency = none.commit().value();
            return out;
        };
        const Sessions once = sessions(1), later = sessions(2);
        auto pool = makePool();
        const auto offline =
            renderOffline(once.session, pool, {.startSeconds = 0, .endSeconds = 1.0}).value();
        REQUIRE(offline.audio.channels[0].size() >= 2 * pass);
        const std::vector<float> onTime(
            offline.audio.channels[0].begin() + static_cast<std::ptrdiff_t>(pass),
            offline.audio.channels[0].begin() + static_cast<std::ptrdiff_t>(2 * pass));
        REQUIRE(peakOf(onTime, 0, pass) > 0.05);
        const auto uncompensated =
            renderOffline(once.noLatency, pool, {.startSeconds = 0, .endSeconds = 1.0}).value();
        REQUIRE(uncompensated.audio.channels[0].size() >= 2 * pass);
        const std::vector<float> onTimeNone(
            uncompensated.audio.channels[0].begin() + static_cast<std::ptrdiff_t>(pass),
            uncompensated.audio.channels[0].begin() + static_cast<std::ptrdiff_t>(2 * pass));
        for (const Change change :
             {Change::PlayThere, Change::SeekThere, Change::SwapThere, Change::NoLatencyThere})
            for (const std::uint32_t block : {37u, 32u})
                for (const EngineOptions& options : kBothExecutors) {
                    if (change == Change::SeekThere && options.anticipative) continue;
                    const bool swaps =
                        change == Change::SwapThere || change == Change::NoLatencyThere;
                    // The renderer takes a plan between two of its blocks, which begin anew where
                    // the take wraps: that is two of them before the song does.
                    constexpr std::int64_t kRenderBlock = 64;
                    const bool rendered = swaps && options.anticipative;
                    if (rendered && block != 32) continue;
                    const Sessions& used = rendered ? later : once;
                    INFO("rate " << rate << ", change " << int(change) << ", block " << block
                                 << ", anticipative " << options.anticipative << ", workers "
                                 << options.workers);
                    const std::size_t frames = 4 * pass + kPasses * pass;
                    EngineOptions how = withoutDeviceFades(options);
                    if (rendered) how.renderBlock = kRenderBlock;
                    // Plays the loop up to frame `at`, where the change is made; the frame at which
                    // a new plan takes over.
                    const auto swapped = [&](Engine& engine, DummyBackend& backend,
                                             std::int64_t at) {
                        engine.play();
                        runFrames(engine, backend, how, at, block);
                        if (rendered) engine_fixture::settle(engine);
                        REQUIRE(engine.load(change == Change::SwapThere ? used.edited
                                                                        : used.noLatency));
                        if (!rendered) {
                            REQUIRE(engine.awaitPlan());
                            return at;
                        }
                        if (rate != 1.0) return EngineTestAccess::preparedHand(engine);
                        REQUIRE(engine.awaitPlan());
                        return EngineTestAccess::latestHandAt(engine);
                    };
                    const auto started = [&](std::int64_t captured) {
                        auto rig = std::make_unique<ManualRig>(
                            how,
                            BackendConfig{
                                .sampleRate = 48000, .blockSize = block, .midiInputs = true},
                            keyboard({}, captured));
                        REQUIRE(rig->engine.load(used.session));
                        REQUIRE(rig->engine.awaitPlan());
                        rig->engine.setLoop(0.5, 1.0, true);
                        return rig;
                    };
                    const auto rig = started(static_cast<std::int64_t>(frames) + 4096);
                    Engine& engine = rig->engine;
                    DummyBackend& backend = rig->backend;
                    const double there = double(48000 - kBefore) / 48000.0;
                    std::int64_t played = 0;
                    // Device frames from here to the output's next wrap.
                    std::int64_t toWrap = static_cast<std::int64_t>(std::llround(kBefore / rate));
                    if (change == Change::PlayThere) {
                        engine.seek(there);
                        engine.play();
                    } else if (change == Change::SeekThere) {
                        engine.play();
                        played = static_cast<std::int64_t>(pass + pass / 2) / block * block;
                        backend.run(played / block);
                        engine.seek(there);
                    } else {
                        // The second wrap's look-ahead: its last block boundary
                        // there, after the take has wrapped early.
                        const auto wrap = static_cast<std::int64_t>(3 * pass);
                        const std::int64_t boundary =
                            rendered ? wrap - kRenderBlock : (wrap - 1) / block * block;
                        REQUIRE(boundary >
                                wrap - static_cast<std::int64_t>((rendered ? 128 : 64) / rate));
                        played = boundary;
                        if (rendered) {
                            const auto trial = started(0);
                            played -= swapped(trial->engine, trial->backend, 24000) - 24000;
                        }
                        CHECK(swapped(engine, backend, played) == boundary);
                        toWrap = wrap - played;
                    }
                    runFrames(engine, backend, how, static_cast<std::int64_t>(frames) - played,
                              block);
                    CHECK(engine.processErrors() == 0);
                    engine.stop();
                    const auto& L = backend.capture().channels[0];
                    const auto wrapped = static_cast<std::size_t>(played + toWrap);
                    for (int k = 0; k < kPasses; ++k) {
                        INFO("pass " << k);
                        CHECK(maxDiff(L, wrapped + static_cast<std::size_t>(k) * pass,
                                      change == Change::NoLatencyThere ? onTimeNone : onTime,
                                      pass) == 0.0);
                    }
                }
    }
}

// The callback's executor takes a loop edit with no locate (the
// anticipative one restarts its epoch). Edited after a compensated take has
// wrapped early, before the output's wrap, the loop the take wrapped for is
// gone: the take locates (the loop start's note it took ends), and a new
// loop's notes play every pass as offline. Turned off and later set again,
// or moved there at once.
TEST_CASE("a loop edit inside a compensated take's look-ahead is a locate in the callback" *
          doctest::description("rt")) {
    const auto session = compensatedTakeSession(1.0, {{961, 240}, {2881, 240}});
    auto pool = makePool();
    const auto offline =
        renderOffline(session, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
    const auto& O = offline.audio.channels[0];
    REQUIRE(O.size() >= 96000);
    REQUIRE(peakOf(O, 72000, 96000) > 0.05);
    REQUIRE(peakOf(O, 48000, 72000) == 0.0);
    const std::vector<float> onTime(O.begin() + 72000, O.begin() + 96000);
    for (const bool off : {true, false})
        for (const std::uint32_t block : {37u, 32u})
            for (const EngineOptions& options :
                 {kInCallback, EngineOptions{.anticipative = false, .workers = 2}}) {
                INFO("off first " << off << ", block " << block << ", workers " << options.workers);
                constexpr std::int64_t kFrames = 72000 + 4 * 24000;
                auto rtPool = makePool();
                MediaCache media;
                DummyBackend backend(keyboard({}, kFrames + 4096));
                Engine engine(rtPool, media, options);
                REQUIRE(engine
                            .start(backend,
                                   {.sampleRate = 48000, .blockSize = block, .midiInputs = true})
                            .ok());
                REQUIRE(engine.load(session));
                REQUIRE(engine.awaitPlan());
                engine.setLoop(0.5, 1.0, true);
                engine.play();
                // The first wrap's look-ahead, after the take wrapped early.
                const std::int64_t edit = 47999 / block * block;
                REQUIRE(edit > 48000 - 64);
                backend.run(edit / block);
                std::int64_t played = edit;
                if (off) {
                    engine.setLoop(0.5, 1.0, false);
                    backend.run((60000 - played) / block);
                    played += (60000 - played) / block * block;
                }
                engine.setLoop(1.5, 2.0, true);
                backend.run((kFrames - played + block - 1) / block);
                CHECK(engine.processErrors() == 0);
                engine.stop();
                const auto& L = backend.capture().channels[0];
                CHECK(maxDiff(L, 0, O, static_cast<std::size_t>(edit)) == 0.0);
                // The note taken early, ended there, is past by a block.
                CHECK(peakOf(L, 48000 + 256, 72000) == 0.0);
                for (int k = 0; k < 4; ++k) {
                    INFO("pass " << k);
                    CHECK(maxDiff(L, 72000 + static_cast<std::size_t>(k) * 24000, onTime, 24000) ==
                          0.0);
                }
            }
}

// The callback's deadline telemetry and last-line scrub (engine.status
// `deadline`): counts and synthetic times only, so nothing here depends on
// how fast the machine runs.
TEST_CASE("deadline stats: the budget is the threshold, p99 is a nearest rank, reset clears") {
    detail::DeadlineStats stats;
    CHECK(stats.snapshot().quanta == 0);
    CHECK(stats.snapshot().p99Load == 0.0);
    stats.record(1000, 1000);  // exactly the budget: within it
    stats.record(1001, 1000);  // a nanosecond over
    stats.record(5, 0);        // no budget: no quantum
    DeadlineReport r = stats.snapshot();
    CHECK(r.quanta == 2);
    CHECK(r.overBudget == 1);
    CHECK(r.p99Load == 1.01);  // rounded up to 1 %
    CHECK(r.maxUs == 1.001);
    stats.reset();
    // Loads 0.1 % to 100 %: the 990th of 1000 is 99 %.
    for (std::int64_t i = 1; i <= 1000; ++i) stats.record(i, 1000);
    r = stats.snapshot();
    CHECK(r.quanta == 1000);
    CHECK(r.overBudget == 0);
    CHECK(r.p99Load == 0.99);
    CHECK(r.maxUs == 1.0);
    // Ten at three times the budget: the 1000th of 1010 is still within it.
    for (int i = 0; i < 10; ++i) stats.record(3000, 1000);
    r = stats.snapshot();
    CHECK(r.quanta == 1010);
    CHECK(r.overBudget == 10);
    CHECK(r.p99Load == 1.0);
    CHECK(r.maxUs == 3.0);
    // Eleven more: the 1011th of 1021 is one, and 2 stands for twice or more.
    for (int i = 0; i < 11; ++i) stats.record(3000, 1000);
    r = stats.snapshot();
    CHECK(r.overBudget == 21);
    CHECK(r.p99Load == 2.0);
    stats.oversize();
    stats.scrubbed(7);
    stats.scrubbed(2);
    r = stats.snapshot();
    CHECK(r.oversize == 1);
    CHECK(r.nonfinite == 9);
    stats.reset();
    r = stats.snapshot();
    CHECK(r.quanta == 0);
    CHECK(r.overBudget == 0);
    CHECK(r.p99Load == 0.0);
    CHECK(r.maxUs == 0.0);
    CHECK(r.oversize == 0);
    CHECK(r.nonfinite == 0);
    stats.record(-5, 1000);  // a clock that went back took no time
    CHECK(stats.snapshot().quanta == 1);
    CHECK(stats.snapshot().p99Load == 0.0);
}

TEST_CASE("deadline scrub: only NaN and infinities become 0, within the outputs given") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float tiny = std::numeric_limits<float>::denorm_min();
    std::vector<float> a{0.5f, nan, -inf, 2.0f}, b{inf, 1e38f, tiny, -2.5f}, c{nan, nan, nan, nan};
    std::array<float*, 4> out{a.data(), nullptr, b.data(), c.data()};
    CHECK(detail::scrubNonFinite(out.data(), 3, 4) == 3);
    CHECK(a == std::vector<float>{0.5f, 0.0f, 0.0f, 2.0f});  // no clipping
    CHECK(std::bit_cast<std::uint32_t>(a[2]) == 0u);         // +0, not -0
    CHECK(b[0] == 0.0f);
    CHECK(b[1] == 1e38f);
    CHECK(std::bit_cast<std::uint32_t>(b[2]) == std::bit_cast<std::uint32_t>(tiny));
    CHECK(b[3] == -2.5f);
    CHECK(std::isnan(c[0]));                               // past the outputs given
    CHECK(detail::scrubNonFinite(out.data(), 4, 0) == 0);  // no frames
    CHECK(detail::scrubNonFinite(nullptr, 4, 4) == 0);
    CHECK(detail::scrubNonFinite(out.data(), 4, 3) == 3);  // the first three frames only
    CHECK(std::isnan(c[3]));
    CHECK(detail::scrubNonFinite(out.data(), 4, 4) == 1);
    CHECK(detail::scrubNonFinite(out.data(), 4, 4) == 0);
}

TEST_CASE("deadline: each callback with frames is a quantum; a NaN or infinity plays as 0" *
          doctest::description("rt")) {
    constexpr std::uint32_t kBlock = 256;
    constexpr std::int64_t kCycles = 4;
    // An audition is added in the callback after the project's output.
    auto voice = std::make_shared<AuditionVoice>();
    voice->left.assign(600, 0.25f);
    voice->right.assign(600, -0.25f);
    voice->left[0] = std::numeric_limits<float>::quiet_NaN();
    voice->left[300] = std::numeric_limits<float>::infinity();  // the second cycle
    voice->right[5] = -std::numeric_limits<float>::infinity();
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = kBlock, .outputs = 4},
                      {.captureFrames = kCycles * kBlock});
        REQUIRE(engine.load(model::Session::create(model::Project::linear())));
        CHECK(engine.audition(voice) != 0);
        backend.run(kCycles);
        engine.stop();  // its final callback has no frames: no quantum
        const DeadlineReport d = engine.deadlines();
        CHECK(d.quanta == kCycles);
        CHECK(d.overBudget <= d.quanta);
        CHECK(d.oversize == 0);
        CHECK(d.nonfinite == 3);
        CHECK(engine.processErrors() == 0);
        const auto& out = backend.capture().channels;
        CHECK(out[0][0] == 0.0f);
        CHECK(out[0][1] == 0.25f);
        CHECK(out[0][300] == 0.0f);
        CHECK(out[0][301] == 0.25f);
        CHECK(out[1][5] == 0.0f);
        CHECK(out[1][4] == -0.25f);
        CHECK(out[0][600] == 0.0f);  // the voice ended
        for (const std::size_t c : {2u, 3u})
            CHECK(std::all_of(out[c].begin(), out[c].end(), [](float v) { return v == 0.0f; }));
    }
}

namespace {
// A device driven by its caller that calls back with any frame count, as a
// backend that broke its block contract would. Its outputs start at 1.
class AnyFramesBackend final : public Backend {
  public:
    ~AnyFramesBackend() override { dismissUsers(); }
    Status start(const BackendConfig& config, Callback callback) override {
        config_ = config;
        callback_ = std::move(callback);
        return okStatus();
    }
    void stop() override {
        if (callback_) (void)call(0);  // the final callback (Backend::stop contract)
        callback_ = nullptr;
    }
    BackendConfig config() const override { return config_; }
    std::string name() const override { return "any-frames"; }
    bool ownsThread() const override { return false; }
    std::vector<std::vector<float>> call(std::uint32_t frames) {
        std::vector<std::vector<float>> out(config_.outputs, std::vector<float>(frames, 1.0f));
        std::vector<float*> channels;
        for (auto& c : out) channels.push_back(c.data());
        callback_(nullptr, channels.data(), frames);
        return out;
    }

  private:
    BackendConfig config_;
    Callback callback_;
};
}  // namespace

TEST_CASE("deadline: a callback longer than the plan's block plays silent, counted apart" *
          doctest::description("rt")) {
    // A monitored track: the anticipative engine runs it live (liveRender).
    const model::Session session = keyboardSession();
    for (const EngineOptions& options :
         {kInCallback, EngineOptions{.renderBlock = 256, .workers = 0}}) {
        CAPTURE(options.anticipative);
        auto pool = makePool();
        MediaCache media;
        AnyFramesBackend backend;
        Engine engine(pool, media, options);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256}));
        REQUIRE(engine.load(session));
        REQUIRE(engine.awaitPlan());
        (void)backend.call(256);
        const auto out = backend.call(512);  // twice the plan's block
        (void)backend.call(128);
        const DeadlineReport d = engine.deadlines();
        CHECK(d.quanta == 3);
        CHECK(d.oversize == 1);
        CHECK(d.nonfinite == 0);
        CHECK(engine.processErrors() == 0);
        for (const auto& channel : out)
            CHECK(std::all_of(channel.begin(), channel.end(), [](float v) { return v == 0.0f; }));
        engine.stop();
    }
}

namespace {
// A manual device whose period and output latency the test moves, reported
// as a backend reports them (status(): read by start, service and a compile).
class TimedDummy final : public DummyBackend {
  public:
    TimedDummy() : DummyBackend({.mode = DummyBackend::Mode::Manual}) {}
    BackendStatus status() const override {
        auto s = DummyBackend::status();
        if (const auto p = period.load()) s.period = p;
        s.outputLatency = latency.load();
        return s;
    }
    std::atomic<std::uint32_t> period{0}, latency{0};  // period 0: the block
};

// `s` at playrate `rate`; `tracks` empty tracks more make it a structural
// edit, and `sends` hardware MIDI sends from the first of them (over 256
// cannot compile: engine.midi_budget).
model::Session reshaped(const model::Session& s, double rate, int tracks = 0, int sends = 0) {
    model::EditTxn t(s, s.version + 1);
    auto project = t.project();
    project.playrate.rate = rate;
    t.setProject(project);
    for (int i = 0; i < tracks; ++i) {
        model::Track tr;
        tr.name = "Empty";
        tr.parent = kMaster;
        const Id track = t.create(tr);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(track); });
        for (; i == 0 && sends > 0; --sends) {
            model::Route send;
            send.from.track = track;
            send.to.midiDevice = "nowhere";
            send.midi = model::MidiRouting{};
            t.create(send);
        }
    }
    return t.commit().value();
}
}  // namespace

TEST_CASE("awaitRendered ignores the old full horizon until the renderer sees a longer period") {
    // No renderer thread. Stop just after setHorizon wakes a renderer
    // that was waiting for the device to consume one more frame.
    using Access = EngineTestAccess;
    auto pool = makePool();
    MediaCache media;
    Engine engine(pool, media, {.renderBlock = 256, .renderAheadMs = 5, .workers = 0});
    detail::Plan plan;
    Access::rendererState(engine, plan, 640, 512);
    Access::consume(engine, 128);
    REQUIRE_FALSE(Access::room(engine));
    const auto target = Access::target(engine);
    REQUIRE(target == 129);
    Access::arm(engine, target);
    Access::raisePeriodDuringPlayback(engine, 4096);
    REQUIRE(Access::room(engine));
    CHECK(engine.awaitRendered(512, 0));
    CHECK_FALSE(engine.awaitRendered(4096, 0));
    // A fresh decision to wait for space still counts as full.
    Access::ring(engine).write.store(4);
    REQUIRE_FALSE(Access::room(engine));
    Access::arm(engine, Access::target(engine));
    CHECK(engine.awaitRendered(4096, 0));
}

TEST_CASE("a playrate drag as the device period shrinks lands past the longer period's frontier" *
          doctest::description("rt")) {
    // The render-ahead follows the device period. A long period
    // let the renderer prepare its timelines far ahead; a short one then
    // shrinks the horizon the move's placement estimates from. The drag's
    // moves still land past every frame prepared (the reservations), with
    // no recovery seek, no compile, and the rate where they put it.
    auto pool = makePool();
    MediaCache media;
    TimedDummy backend;
    Engine engine(pool, media, {.renderBlock = 256, .renderAheadMs = 5, .workers = 0});
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
    auto session = reshaped(synthSession(), 0.8);
    REQUIRE(engine.load(session));
    engine.play();
    const auto cycle = [&] {
        REQUIRE(engine.awaitRendered((backend.cycles() + 1) * 128));
        backend.run(1);
        engine.service();
    };
    for (int i = 0; i < 16; ++i) cycle();
    const detail::Plan& plan = EngineTestAccess::latestPlan(engine);
    REQUIRE(plan.rateEnabled);
    REQUIRE_FALSE(plan.rendererNodes.empty());
    const auto generation = engine.planGeneration();
    const auto epoch = EngineTestAccess::epoch(engine);
    backend.period = 4096;
    engine.service();
    REQUIRE(EngineTestAccess::aheadFrames(engine) == 4096 + 256);
    REQUIRE(engine.awaitRendered(EngineTestAccess::played(engine) + 4096 + 256));
    REQUIRE(engine.renderedAhead() >= 4096 + 256);
    const auto previousFrontier =
        std::max(plan.timelines[0]->frontier(), plan.timelines[1]->frontier());
    backend.period = 128;
    engine.service();
    REQUIRE(EngineTestAccess::aheadFrames(engine) == 512);
    // The short horizon alone would place a move before what is prepared.
    const auto rendered = EngineTestAccess::played(engine) + 512;
    REQUIRE(previousFrontier >
            rendered + static_cast<std::int64_t>(plan.block) + detail::rateReserve(plan, rendered));
    session = reshaped(session, 0.9);  // the drag's first move, at the shrink
    REQUIRE(engine.load(session));
    REQUIRE(engine.planGeneration() == generation);  // a knob move: no compile
    REQUIRE_FALSE(plan.scalarHistory.empty());
    const auto placed = plan.scalarHistory.back().device;
    CHECK(placed >= previousFrontier);
    // The old frontier can stand still until the queued audio plays.
    // Moves on the same frame must retain their order.
    auto previous = placed;
    for (const double rate : {0.95, 1.1}) {  // the drag goes on between cycles
        cycle();
        cycle();
        session = reshaped(session, rate);
        REQUIRE(engine.load(session));
        REQUIRE(engine.planGeneration() == generation);
        REQUIRE_FALSE(plan.scalarHistory.empty());
        const auto& move = plan.scalarHistory.back();
        CHECK(move.device >= previous);
        CHECK(move.rate == rate);
        previous = move.device;
    }
    for (int i = 0; i < 400 && plan.timelines[0]->frontier() <= placed + 640; ++i) cycle();
    CHECK(plan.timelines[0]->rate(placed - 1) == doctest::Approx(0.8));
    CHECK(plan.timelines[0]->rate(placed + 640) > 0.8);
    for (int i = 0; i < 1000; ++i) cycle();           // the ramps and smoothing settle
    CHECK(EngineTestAccess::epoch(engine) == epoch);  // nothing played late: no recovery seek
    CHECK(engine.planGeneration() == generation);
    CHECK(engine.effectivePlayrate() == doctest::Approx(1.1));
    CHECK(engine.processErrors() == 0);
    engine.stop();
}

TEST_CASE("a latency change survives a pending playrate edit even if the edit fails" *
          doctest::description("rt")) {
    // Hold a structural change behind a prepared trajectory. A successful
    // compile includes the latency change. On failure the playing session
    // needs a fresh compile, even for an already consumed notification.
    for (const bool anticipative : {false, true})
        for (const bool fails : {false, true})
            for (const bool restart : {false, true}) {
                CAPTURE(anticipative);
                CAPTURE(fails);
                CAPTURE(restart);
                auto pool = makePool();
                MediaCache media;
                TimedDummy backend;
                Engine engine(pool, media, {.anticipative = anticipative, .workers = 0});
                REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
                const auto first = reshaped(
                    restart ? synthSession(0., "com.suppleaudio.test.gain") : synthSession(), 0.8);
                REQUIRE(engine.load(first));
                engine.play();
                const auto cycle = [&] {
                    if (anticipative) REQUIRE(engine.awaitRendered((backend.cycles() + 1) * 128));
                    backend.run(1);
                    engine.service();
                };
                for (int i = 0; i < 16; ++i) cycle();
                const auto playing = reshaped(first, 0.9, 1);
                REQUIRE(engine.load(playing));
                const auto compiled = engine.planGeneration();
                REQUIRE(engine.load(reshaped(playing, 0.9, 1, fails ? 257 : 0)));
                REQUIRE(engine.planGeneration() == compiled);  // deferred

                Id gain;
                if (restart) {
                    for (const auto& e : first.fx)
                        if (e.value->plugin.id == "com.suppleaudio.test.gain") gain = e.id;
                    const auto* instance = pool.find(gain);
                    REQUIRE(instance);
                    CHECK(engine.outputLatency() == 64);
                    const auto* plugin = instance->raw();
                    const auto* control = supple::test::gainControlOf(plugin);
                    REQUIRE(control);
                    control->latency(plugin, false);
                } else {
                    backend.latency = 1024;
                }
                engine.service();
                CHECK(engine.planGeneration() == compiled);
                // A restart needs one more plan to restore the processor.
                const auto expected = compiled + (restart ? 2 : 1);
                for (int i = 0; i < 800 && engine.planGeneration() < expected; ++i) cycle();
                // Let the last plan reach the device (200 ms at 48 kHz),
                // and catch any spurious extra reload.
                for (int i = 0; i < 128; ++i) cycle();
                CHECK(engine.planGeneration() == expected);
                if (restart) {
                    CHECK_FALSE(pool.restarting(gain));
                    const auto* instance = pool.find(gain);
                    REQUIRE(instance);
                    CHECK(instance->processing());
                    CHECK(instance->latency() == 0);
                    CHECK(engine.outputLatency() == 0);
                } else {
                    const auto& plan = EngineTestAccess::latestPlan(engine);
                    CHECK(plan.rateBackendLatency - plan.hardwareLead == 1024);
                }
                CHECK(engine.processErrors() == 0);
                engine.stop();
            }
}

TEST_CASE("an edit that waits for a playrate change plays without anyone asking again" *
          doctest::description("rt")) {
    // The main thread sleeps until it is woken. Here it acts inside the cycle
    // that wakes it, so that cycle must have stored the position the main
    // thread decides by. `early`: it has also acted on a wake that came too
    // soon, found the edit still waiting, and must be woken a second time.
    struct Main {
        Engine& engine;
        int woken = 0;
    };
    struct Executor {
        bool anticipative, monitored;
    };
    for (const Executor x : {Executor{false, false}, Executor{true, false}, Executor{true, true}})
        for (const bool early : {false, true}) {
            CAPTURE(x.anticipative);
            CAPTURE(x.monitored);
            CAPTURE(early);
            auto pool = makePool();
            MediaCache media;
            TimedDummy backend;
            Engine engine(pool, media, {.anticipative = x.anticipative, .workers = 0});
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
            const auto first =
                reshaped(x.monitored ? monitoring(synthSession()) : synthSession(), 0.8);
            REQUIRE(engine.load(first));
            engine.play();
            const auto cycle = [&] {
                if (x.anticipative) REQUIRE(engine.awaitRendered((backend.cycles() + 1) * 128));
                backend.run(1);
            };
            for (int i = 0; i < 16; ++i) {
                cycle();
                engine.service();
            }
            const auto playing = reshaped(first, 0.9, 1);
            REQUIRE(engine.load(playing));
            const auto compiled = engine.planGeneration();
            REQUIRE(engine.load(reshaped(playing, 0.9, 1)));
            REQUIRE(engine.planGeneration() == compiled);  // it waits
            if (early) {
                REQUIRE(EngineTestAccess::takeDeferredWake(engine));
                engine.service();
                REQUIRE(engine.planGeneration() == compiled);
            }
            Main main{engine};
            EngineTestAccess::afterDeferredWake(
                engine,
                [](void* context) {
                    [[maybe_unused]] const rt::ScopedRtsanDisabler off;  // main-thread work
                    auto& m = *static_cast<Main*>(context);
                    ++m.woken;
                    m.engine.service();
                },
                &main);
            for (int i = 0; i < 800 && engine.planGeneration() == compiled; ++i) cycle();
            EngineTestAccess::afterDeferredWake(engine, nullptr, nullptr);
            CHECK(engine.planGeneration() == compiled + 1);
            CHECK(main.woken == 1);
            CHECK(engine.processErrors() == 0);
            CHECK(engine.warnings().empty());
            engine.stop();
        }
}
