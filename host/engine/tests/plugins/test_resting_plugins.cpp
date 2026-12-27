// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plug-in that may rest in silence (FxInstance::autoBypassOnSilence) and says that it can is not
// called, and that is all: what is heard is what it would have played.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/host/scan.h>
#include <supple/test/result.h>

#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "engine_fixture.h"
#include "playback/playback_fixture.h"
#include "plugins/bridge_patience.h"
#include "realtime/realtime_support.h"

namespace {
constexpr std::size_t kFrames = 192000;

// A short sound on a strip of four channels at 0 s and at 2 s, silence between, and `fx` on it,
// whose word for rest is the fixture's `mode`.
struct Sparse {
    engine_fixture::ProcessTempDir folder{"supple-resting-", true};
    model::Session s;
    Id fx;
    Sparse(std::array<std::uint8_t, 4> mode, const std::function<void(model::FxInstance&)>& set) {
        audio::AudioData sound;
        sound.sampleRate = 48000;
        sound.channels.assign(2, std::vector<float>(kFrames));
        for (const std::size_t from : {0u, 96000u})
            for (std::size_t i = 0; i < 1000; ++i) {
                sound.channels[0][from + i] = float(.4 * std::sin(.1 * double(i)));
                sound.channels[1][from + i] = float(.3 * std::cos(.13 * double(i)));
            }
        std::filesystem::create_directories(folder.path / "media");
        REQUIRE(audio::writeWav(folder.path / "media" / "sparse.wav", sound));
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        const Id track = engine_fixture::addChannel(t);
        t.modify<model::Track>(track, [](model::Track& x) { x.channels = 4; });
        model::Take take;
        take.source =
            t.create(model::MediaSource{"sparse.wav", "", "wav", 48000, 2, std::int64_t{kFrames}});
        model::Item item;
        item.track = track;
        item.length = double(kFrames) / 24000;
        item.activeTake = t.create(take);
        item.takes = {*item.activeTake};
        t.create(item);
        model::FxInstance effect;
        effect.plugin.id = "com.suppleaudio.test.edge";
        effect.state = "sha256:resting";
        t.putBlob(*effect.state,
                  std::make_shared<const model::Blob>(model::Blob{{mode.begin(), mode.end()}}));
        set(effect);
        fx = engine_fixture::addFx(t, track, effect);
        s = requireValue(t.commit());
    }
    // Five new tempos in the silence.
    void uneven() {
        model::EditTxn t(s, s.version + 1);
        for (const double beat : {.5, 1.5, 2.5}) t.create(model::TempoPointObj{beat, 60, false});
        for (const double beat : {1., 2.}) t.create(model::TempoPointObj{beat, 120, false});
        s = requireValue(t.commit());
    }
    model::Session resting(bool rests) const {
        model::EditTxn t(s, s.version + 1);
        t.modify<model::FxInstance>(fx, [&](auto& x) { x.autoBypassOnSilence = rests; });
        return requireValue(t.commit());
    }
};

struct Heard {
    std::vector<std::vector<float>> channels;
    std::size_t calls = 0;  // of the plug-in: it puts out one event in each
};
Heard heard(const Sparse& song, bool rests, const EngineOptions& options) {
    auto [pool, media, backend, engine] = ManualRig(
        options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = std::int64_t{kFrames}});
    Heard out;
    REQUIRE(engine.load(song.resting(rests), song.folder.path));
    engine.play();
    for (int part = 0; part < 10; ++part) {
        runFrames(engine, backend, options, kFrames / 10, 128);
        for (const auto& e : engine.takePluginOutputs().events)
            out.calls += e.event.kind == host::OutputEvent::Kind::ParamValue;
    }
    CHECK(engine.processErrors() == 0);
    engine.stop();
    out.channels = backend.capture().channels;
    return out;
}
}  // namespace

TEST_CASE("a plug-in that rests in silence is not called, and nothing it plays is missing" *
          doctest::description("rt")) {
    struct Case {
        std::string what;
        std::function<void(model::FxInstance&)> set;
    };
    const Case cases[] = {
        {"as it is", [](model::FxInstance&) {}},
        {"half wet", [](model::FxInstance& x) { x.wet = 40; }},
        {"oversampled", [](model::FxInstance& x) { x.oversampling = 4; }},
        {"oversampled, half wet",
         [](model::FxInstance& x) {
             x.oversampling = 4;
             x.wet = 40;
         }},
        // What comes in stays on its channels; the plug-in's silence is on others.
        {"onto the other pair",
         [](model::FxInstance& x) {
             x.pins.in = {1, 2};
             x.pins.out = {3, 4};
         }},
        {"from the other pair, over what is on this one",
         [](model::FxInstance& x) {
             x.pins.in = {3, 4};
             x.pins.out = {1, 2};
         }},
    };
    struct Word {
        std::string what;
        std::array<std::uint8_t, 4> mode;
        double within, awake;  // `awake`: of the time, at most
    };
    // At once, until it was quiet for a second, and until its tail of 700 frames is over (an echo
    // comes then).
    for (const Word& word :
         {Word{"sleep", {11, 0, 0, 0}, 0, .1}, Word{"until quiet", {21}, 1e-4, .6},
          Word{"tail", {22, 700 & 0xff, 700 >> 8, 0}, 0, .1}})
        for (const Case& x : cases)
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 1}}) {
                CAPTURE(std::string(word.what));
                CAPTURE(std::string(x.what));
                CAPTURE(options.anticipative);
                const Sparse song(word.mode, x.set);
                const Heard always = heard(song, false, options),
                            rests = heard(song, true, options);
                CHECK(rests.calls > 0);
                CHECK(double(rests.calls) < word.awake * double(always.calls));
                for (const std::size_t side : {0u, 1u})
                    CHECK(maxDiff(rests.channels[side], 0, always.channels[side], kFrames) <=
                          word.within);
            }
}

TEST_CASE("a plug-in that rests hears that the song starts, and its tempo" *
          doctest::description("rt")) {
    // Nothing else happens in the silence. (While the song stood a plug-in of the renderer is
    // called once or twice, or not before it starts.)
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 1}}) {
        CAPTURE(options.anticipative);
        Sparse song({11, 0, 0, 0}, [](model::FxInstance&) {});
        const auto even = heard(song, true, options).calls;
        song.uneven();
        CHECK(heard(song, true, options).calls > even + 2);
    }
    Sparse song({11, 0, 0, 0}, [](model::FxInstance&) {});
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 1});
    REQUIRE(engine.load(song.resting(true), song.folder.path));
    const auto calls = [&](int blocks) {
        std::size_t n = 0;
        runFrames(engine, backend, kInCallback, blocks * 128, 128);
        for (const auto& e : engine.takePluginOutputs().events)
            n += e.event.kind == host::OutputEvent::Kind::ParamValue;
        return n;
    };
    engine.seek(.1);
    calls(20);
    CHECK(calls(20) == 0);
    engine.play();
    CHECK(calls(20) > 0);
    engine.stop();
}

// What becomes of a plug-in that may rest over a song: where it is, how it is played, and what it
// is told on the way.
namespace {

// Loop: in a rack, on a cable to itself. Take, Clip: on the take of an item or of a clip.
enum class Where : std::uint8_t { Strip, Rack, Loop, Take, Clip };

std::string nameOf(Where where) {
    constexpr std::array names{"strip", "rack", "rack's feedback loop", "take", "clip"};
    return names[std::size_t(where)];
}

struct Song {
    engine_fixture::ProcessTempDir folder{"supple-rests-", true};
    model::EditTxn t{model::Session::create(model::Project::linear()), 1};
    Id track, fx, clip;
    model::Session s;
    Where where;

    // The edge fixture in `mode`, in which its `bytes` say how it rests.
    Song(Where place, std::array<std::uint8_t, 4> bytes, bool bridged = false) : where(place) {
        track = engine_fixture::addChannel(t);
        model::FxInstance x;
        x.plugin.id = "com.suppleaudio.test.edge";
        x.state = "sha256:rests";
        x.isolation = bridged ? model::Isolation::Dedicated : model::Isolation::InProcess;
        t.putBlob(*x.state,
                  std::make_shared<const model::Blob>(model::Blob{{bytes.begin(), bytes.end()}}));
        if (where == Where::Strip) {
            fx = engine_fixture::addFx(t, track, x);
            return;
        }
        if (where == Where::Take || where == Where::Clip) {
            fx = t.create(x);
            return;
        }
        // The track plays into the rack, which another strip hears.
        const Id heard = engine_fixture::addChannel(t);
        const Id rack = t.create(model::Rack{heard, ""});
        const auto module = [&](const char* type) {
            return engine_fixture::addModule(t, rack, type);
        };
        fx = t.create(x);
        model::RackModule plugin;
        plugin.rack = rack;
        plugin.type = std::string(model::kPluginModule);
        plugin.version = "1.0.0";
        plugin.fx = fx;
        const Id in = module("com.suppleaudio.rack.in"),
                 notes = module("com.suppleaudio.rack.notes"),
                 out = module("com.suppleaudio.rack.out"), it = t.create(plugin);
        t.modify<model::RackModule>(notes, [&](auto& m) { m.source = track; });
        const auto cable = [&](Id from, const char* a, Id to, const char* b) {
            t.create(model::Cable{{from, a}, {to, b}, std::nullopt, ""});
        };
        cable(in, "l", it, "in_l");
        cable(in, "r", it, "in_r");
        cable(notes, "gate", it, "gate");
        cable(notes, "pitch", it, "pitch");
        cable(it, "out_l", out, "l");
        cable(it, "out_r", out, "r");
        // A new note would hear it, and there is none.
        if (where == Where::Loop) cable(it, "out_l", it, "velocity");
        model::Route send;
        send.from.track = track;
        send.to.module = in;
        t.create(send);
        model::Route listen;
        listen.from.module = out;
        listen.to.track = heard;
        const Id route = t.create(listen);
        t.modify<model::Track>(heard, [&](model::Track& strip) { strip.record.input = route; });
    }
    void item(model::Take take, double beats, double position = 0) {
        if (where == Where::Take || where == Where::Clip) take.chain = {fx};
        if (where == Where::Clip) {
            model::Clip loop;
            loop.track = track;
            loop.scene = t.create(model::Scene{"A", "", 0});
            loop.kind = model::ClipKind::Audio;
            loop.length = beats / 2;
            loop.activeTake = t.create(take);
            loop.takes = {*loop.activeTake};
            clip = t.create(loop);
            return;
        }
        model::Item item;
        item.track = track;
        item.position = position;
        item.length = beats;
        item.activeTake = t.create(take);
        item.takes = {*item.activeTake};
        t.create(item);
    }
    // A key is down over these frames of the song.
    void key(std::int64_t from, std::int64_t to, double beats) {
        model::MidiSource src;
        src.sequence.ppq = 960;
        src.sequence.length = std::int64_t(beats * 960);
        src.sequence.notes = {{from / 25, (to - from) / 25, 0, 60, 100, 0}};
        model::Take take;
        take.source = t.create(src);
        item(take, beats);
    }
    // A short sound at each of these frames of an item at `position`.
    void sounds(const std::vector<std::size_t>& at, std::size_t frames, double position = 0) {
        audio::AudioData sound;
        sound.sampleRate = 48000;
        sound.channels.assign(2, std::vector<float>(frames));
        for (const std::size_t from : at)
            for (std::size_t i = 0; i < 1000; ++i) {
                sound.channels[0][from + i] = float(.4 * std::sin(.1 * double(i)));
                sound.channels[1][from + i] = float(.3 * std::cos(.13 * double(i)));
            }
        std::filesystem::create_directories(folder.path / "media");
        REQUIRE(audio::writeWav(folder.path / "media" / "sounds.wav", sound));
        model::Take take;
        take.source =
            t.create(model::MediaSource{"sounds.wav", "", "wav", 48000, 2, std::int64_t(frames)});
        item(take, double(frames) / 24000, position);
    }
    // It hears the first device's inputs too, which are silent.
    void monitored() {
        model::Route in;
        in.from.hwChannels = std::vector<int>{1, 2};
        in.to.track = track;
        const Id route = t.create(in);
        t.modify<model::Track>(track, [&](model::Track& x) {
            x.record.input = route;
            x.record.monitor = model::Monitor::On;
            x.record.armed = true;
        });
    }
    void done() { s = requireValue(t.commit()); }
    model::Session resting(bool rests) const {
        model::EditTxn edit(s, s.version + 1);
        edit.modify<model::FxInstance>(fx, [&](auto& x) { x.autoBypassOnSilence = rests; });
        return requireValue(edit.commit());
    }
};

std::size_t callsIn(const PluginOutputs& said) {
    std::size_t calls = 0;
    for (const auto& e : said.events) calls += e.event.kind == host::OutputEvent::Kind::ParamValue;
    return calls;
}

struct Played {
    std::vector<std::vector<float>> channels;
    std::size_t calls = 0;
    std::uint32_t late = 0;  // than a render, by the latency
    std::vector<LaunchLogEntry> launches;
};

Played played(
    const Song& song, bool rests, const EngineOptions& options, std::int64_t frames,
    std::uint32_t block = 128,
    const std::function<void(Engine&, const std::function<void(std::int64_t)>&)>& how = {}) {
    auto [pool, media, backend, engine] =
        ManualRig(engine::test::patient(withoutDeviceFades(options)),
                  {.sampleRate = 48000, .blockSize = block}, {.captureFrames = frames});
    Played out;
    REQUIRE(engine.load(song.resting(rests), song.folder.path));
    const auto run = [&](std::int64_t n) {
        for (std::int64_t part = 0; n > 0; n -= part) {
            part = std::min<std::int64_t>(n, 4096);
            runFrames(engine, backend, options, part, block);
            out.calls += callsIn(engine.takePluginOutputs());
        }
    };
    if (how) {
        how(engine, run);
    } else if (song.clip.n) {
        LaunchRequest launch;
        launch.track = song.track;
        launch.clip = song.clip;
        engine.play();
        run(4096);
        REQUIRE(engine.launch({&launch, 1}, model::LaunchQuantize::Beat));
        run(frames - 4096);
        engine.service();
        out.launches = engine.launchLog();
    } else {
        engine.play();
        run(frames);
    }
    CHECK(engine.bridgeLateCycles() == 0);
    CHECK(engine.processErrors() == 0);
    out.late = engine.outputLatency();
    engine.stop();
    out.channels = backend.capture().channels;
    return out;
}

const std::array<EngineOptions, 2> kEither = {kInCallback, EngineOptions{.workers = 1}};

}  // namespace

TEST_CASE("a plug-in doesn't rest under a key that is down, however long it is quiet" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    // It is to be called until it is quiet (24), or while its tail lasts (25), and sounds 60,000
    // frames after the key went down at frame 4,800.
    constexpr std::int64_t kSong = 240000;
    for (const std::uint8_t mode : {std::uint8_t{24}, std::uint8_t{25}})
        for (const Where where : {Where::Strip, Where::Rack})
            for (const bool bridged : {false, true}) {
                CAPTURE(int(mode));
                CAPTURE(nameOf(where));
                CAPTURE(bridged);
                Song song(where, {mode, 100, 0, 0}, bridged);
                song.key(4800, 96000, 10);
                song.done();
                for (const EngineOptions& options : kEither) {
                    CAPTURE(options.anticipative);
                    const Played always = played(song, false, options, kSong),
                                 rests = played(song, true, options, kSong);
                    CHECK(engine_fixture::peakOf(always.channels[0], 70000, 90000) > .1);
                    CHECK((rests.channels == always.channels));
                    CHECK(rests.calls < always.calls * 3 / 4);  // the key is up, and it rests
                }
            }
}

TEST_CASE("a plug-in that puts out notes and no audio is not taken for quiet" *
          doctest::description("rt")) {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    const Id track = engine_fixture::addChannel(t);
    const Id gen =
        engine_fixture::addFx(t, track, engine_fixture::fxOf("com.suppleaudio.test.note-gen"));
    engine_fixture::addFx(t, track, engine_fixture::fxOf("com.suppleaudio.test.sine"));
    Song song(Where::Strip, {});
    song.s = requireValue(t.commit());
    song.fx = gen;
    for (const EngineOptions& options : kEither) {
        CAPTURE(options.anticipative);
        const Played always = played(song, false, options, 48000),
                     rests = played(song, true, options, 48000);
        CHECK(engine_fixture::peakOf(always.channels[0], 38400, 43200) > .01);
        CHECK((rests.channels == always.channels));
    }
}

TEST_CASE("a plug-in in a rack's feedback loop is quiet when it has been so for a while" *
          doctest::description("rt")) {
    // Every other frame of what it rings is 0, and in the loop it is played frame by frame.
    constexpr std::size_t kSong = 192000;
    for (const Where where : {Where::Rack, Where::Loop}) {
        CAPTURE(nameOf(where));
        Song song(where, {28, 0, 0, 0});
        song.sounds({4000}, kSong);
        song.done();
        for (const EngineOptions& options : kEither) {
            CAPTURE(options.anticipative);
            const Played always = played(song, false, options, kSong),
                         rests = played(song, true, options, kSong);
            CHECK(engine_fixture::peakOf(always.channels[0], 6000, 8000) > .01);
            CHECK(maxDiff(rests.channels[0], 0, always.channels[0], kSong) <= 1e-4);
            CHECK(rests.calls < always.calls * 3 / 4);
        }
    }
}

TEST_CASE("a plug-in that rests hears that the song starts, jumps and goes round" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    // The song's first 4,800 frames are its own, by where it is told to be; then it sleeps.
    using Run = std::function<void(std::int64_t)>;
    struct Way {
        std::string what;
        std::function<void(Engine&, const Run&)> how;
        std::size_t times;  // that they are heard
    };
    const Way ways[] = {
        {"a start",
         [](Engine& engine, const Run& run) {
             run(16384);
             engine.play();
             run(16384);
         },
         1},
        {"a jump",
         [](Engine& engine, const Run& run) {
             engine.play();
             run(16384);
             engine.seek(0);
             run(16384);
         },
         2},
        {"a loop",
         [](Engine& engine, const Run& run) {
             engine.setLoop(0, .25, true);
             engine.play();
             run(12000 * 4 - 128);
         },
         4},
    };
    for (const Where where : {Where::Strip, Where::Rack, Where::Loop})
        for (const bool monitored : {false, true})
            for (const bool bridged : {false, true}) {
                if (bridged && where == Where::Loop) continue;  // a call for each frame
                CAPTURE(nameOf(where));
                CAPTURE(monitored);
                CAPTURE(bridged);
                Song song(where, {27, 0, 0, 0}, bridged);
                if (monitored) song.monitored();
                song.done();
                for (const EngineOptions& options : kEither)
                    for (const Way& way : ways) {
                        CAPTURE(options.anticipative);
                        CAPTURE(way.what);
                        const Played always = played(song, false, options, 65536, 128, way.how),
                                     rests = played(song, true, options, 65536, 128, way.how);
                        std::size_t heard = 0;
                        for (const float x : always.channels[0]) heard += x > .2f;
                        CHECK(heard == 4800 * way.times);
                        CHECK((rests.channels == always.channels));
                        CHECK(rests.calls < always.calls);
                    }
            }
}

TEST_CASE("when a plug-in rests doesn't depend on the blocks it is played in" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    // A sine that only goes on while the plug-in is called says how long it rested. Its answer to
    // each block: to be called until it is quiet, while its tail lasts, or that it sleeps, the last
    // once it has counted so many hundred frames of calls in which it heard nothing.
    constexpr std::size_t kSong = 240000;
    struct Case {
        std::string what;
        Where where = Where::Strip;
        std::function<void(model::FxInstance&)> set = [](model::FxInstance&) {};
        bool bridged = false, tempo = false, rate = false;
    };
    const Case cases[] = {
        {.what = "as it is"},
        {.what = "oversampled", .set = [](model::FxInstance& x) { x.oversampling = 2; }},
        {.what = "in a bridge", .bridged = true},
        {.what = "through a new tempo", .tempo = true},
        {.what = "at another playrate", .rate = true},
        {.what = "in a rack", .where = Where::Rack},
        {.what = "in a loop of cables", .where = Where::Loop},
        {.what = "on a take", .where = Where::Take},
        {.what = "on a take, oversampled",
         .where = Where::Take,
         .set = [](model::FxInstance& x) { x.oversampling = 2; }},
        {.what = "on a take, in a bridge", .where = Where::Take, .bridged = true},
        {.what = "on a take at another playrate", .where = Where::Take, .rate = true},
        {.what = "on a clip", .where = Where::Clip},
        {.what = "on a clip at another playrate", .where = Where::Clip, .rate = true},
    };
    for (const Case& x : cases)
        for (const auto& [answer, hundreds] : {std::pair{CLAP_PROCESS_CONTINUE_IF_NOT_QUIET, 0},
                                               {CLAP_PROCESS_TAIL, 8},
                                               {CLAP_PROCESS_SLEEP, 0},
                                               {CLAP_PROCESS_SLEEP, 40}}) {
            CAPTURE(x.what);
            CAPTURE(int(answer));
            CAPTURE(hundreds);
            Song song(x.where, {26, std::uint8_t(answer), std::uint8_t(hundreds), 0}, x.bridged);
            song.t.modify<model::FxInstance>(song.fx, x.set);
            // A take begins between two blocks and two grid points, as a clip does, launched on a
            // beat.
            song.sounds({1000, 90001, 201234}, kSong, x.where == Where::Take ? .8135 : 0);
            if (x.tempo) {
                song.t.create(model::TempoPointObj{3.21, 90, false});
                song.t.create(model::TempoPointObj{5, 90, true});
                song.t.create(model::TempoPointObj{5.5, 60, false});
            }
            if (x.rate) {
                model::Envelope rate;
                rate.target = {model::kMaster, "playrate"};
                rate.timebase = model::Timebase::Time;
                rate.points = {{0, 1.25, model::PointShape::Square}, {3, .8}};
                song.t.create(rate);
            }
            song.done();
            const auto launches = played(song, true, kEither[0], 48000).launches;
            CHECK(launches.size() == (x.where == Where::Clip ? 1 : 0));
            const auto render = [&](bool rests, std::uint32_t block) {
                InstancePool pool = makePool();
                OfflineSettings settings;
                settings.endSeconds = double(kSong) / 48000;
                settings.blockSize = block;
                settings.launches = launches;
                settings.projectDir = song.folder.path;
                return requireValue(renderOffline(song.resting(rests), pool, settings))
                    .audio.channels;
            };
            const auto offline = render(true, 512);
            CHECK((offline != render(false, 512)));  // it did rest
            for (const std::uint32_t block : {37u, 128u, 1024u, 4096u}) {
                CAPTURE(block);
                CHECK((render(true, block) == offline));
            }
            for (const EngineOptions& options : kEither)
                for (const std::uint32_t block : {128u, 1024u}) {
                    CAPTURE(options.anticipative);
                    CAPTURE(block);
                    const Played live = played(song, true, options, kSong, block);
                    REQUIRE(live.launches.size() == launches.size());
                    for (std::size_t i = 0; i < launches.size(); ++i)
                        CHECK(live.launches[i].runningFrame == launches[i].runningFrame);
                    const std::size_t frames = std::min(offline[0].size(), kSong) - live.late;
                    for (const std::size_t side : {0u, 1u})
                        CHECK(maxDiff(live.channels[side], live.late, offline[side], frames) == 0);
                }
        }
}

TEST_CASE("a plug-in that rests in a loop does so at the same frames in every executor" *
          doctest::description("rt")) {
    // 62,401 frames, which no block and no grid divides, and a sound in each pass.
    constexpr std::int64_t kSong = 240000;
    const auto loop = [](Engine& engine, const std::function<void(std::int64_t)>& run) {
        engine.setLoop(0, 62401 / 48000., true);
        engine.play();
        run(kSong);
    };
    for (const Where where : {Where::Strip, Where::Rack})
        for (const std::uint8_t answer :
             {std::uint8_t{CLAP_PROCESS_CONTINUE_IF_NOT_QUIET}, std::uint8_t{CLAP_PROCESS_SLEEP}}) {
            CAPTURE(nameOf(where));
            CAPTURE(int(answer));
            Song song(where, {26, answer, 0, 0});
            song.sounds({1000}, std::size_t{kSong});
            song.done();
            const Played first = played(song, true, kEither[0], kSong, 128, loop);
            CHECK((first.channels != played(song, false, kEither[0], kSong, 128, loop).channels));
            for (const EngineOptions& options : kEither)
                for (const std::uint32_t block : {128u, 480u, 1024u}) {
                    CAPTURE(options.anticipative);
                    CAPTURE(block);
                    CHECK((played(song, true, options, kSong, block, loop).channels ==
                           first.channels));
                }
        }
}

TEST_CASE("a stock plug-in that rested goes on the same in blocks of every size") {
    // They count the time that they slept, for an oscillator that nothing in the song moves.
    constexpr std::size_t kSong = 960000;
    for (const std::string name : {"Eddy", "Estuary", "Scree", "Cirrus"}) {
        CAPTURE(name);
        const std::filesystem::path file[] = {std::filesystem::path(STOCK_CLAP_DIR) /
                                              (name + ".clap")};
        const auto found = requireValue(host::scan(file));
        REQUIRE(found.size() == 1);
        const host::PluginInfo& info = found.front();
        Song song(Where::Strip, {});
        song.t.modify<model::FxInstance>(song.fx, [&](model::FxInstance& x) {
            x.plugin.id = info.id;
            x.state.reset();
        });
        song.sounds({1000, 900001}, kSong);
        song.done();
        const auto render = [&](bool rests, std::uint32_t block) {
            InstancePool pool(
                [&](const model::PluginRef&) { return Result<host::PluginInfo>(info); });
            OfflineSettings settings;
            settings.endSeconds = double(kSong) / 48000;
            settings.blockSize = block;
            settings.projectDir = song.folder.path;
            return requireValue(renderOffline(song.resting(rests), pool, settings)).audio.channels;
        };
        const auto rests = render(true, 512), always = render(false, 512);
        for (const std::size_t side : {0u, 1u})
            CHECK(maxDiff(rests[side], 0, always[side], kSong) < 1e-6);
        for (const std::uint32_t block : {37u, 1024u, 4096u}) {
            CAPTURE(block);
            CHECK((render(true, block) == rests));
        }
    }
}
