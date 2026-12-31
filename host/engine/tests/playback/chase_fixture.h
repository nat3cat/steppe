// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Songs for the state instrument (fixture_plugins.cpp), played from anywhere.
#pragma once
#include <supple/test/result.h>

#include <vector>

#include "engine_fixture.h"
#include "engine_test_access.h"
#include "realtime/realtime_support.h"

namespace chase_fixture {

namespace midi = supple::midi;

// Where the song's instrument stands: on its track, on its take, on its take behind an effect with
// 64 frames of latency, on a second track that the first sends its notes to, on a third that the
// second passes them on to, on its track that waits 64 frames for an effect on another.
enum class Where { Track, Take, LateTake, Sent, Relayed, Waiting };

// One item of notes and controllers at 120 bpm (a beat is 960 ticks, half a second).
struct Song {
    std::vector<midi::Note> notes;
    std::vector<midi::Control> controls;
    double position = 0.0;  // beats
    double length = 12.0;   // beats
    double offset = 0.0;    // beats into the source
    std::int64_t source = 12 * 960;
    bool looped = false;
    double rate = 1.0;
    Where where = Where::Track;
    supple::model::Isolation isolation = supple::model::Isolation::Inherit;
};

inline model::Session songSession(const Song& song) {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    auto project = t.project();
    project.playrate = {song.rate, false};
    t.setProject(project);
    const Id track = engine_fixture::addChannel(t);
    auto synth = engine_fixture::fxOf("com.suppleaudio.test.midi-state");
    synth.isolation = song.isolation;
    model::MidiSource source;
    source.sequence.ppq = 960;
    source.sequence.length = song.source;
    source.sequence.notes = song.notes;
    source.sequence.controls = song.controls;
    source.sequence.canonicalize();
    model::Take take;
    take.source = t.create(source);
    take.startOffset = song.offset;
    if (song.where == Where::Track || song.where == Where::Waiting) {
        engine_fixture::addFx(t, track, synth);
        if (song.where == Where::Waiting)
            engine_fixture::addFx(t, engine_fixture::addChannel(t),
                                  engine_fixture::fxOf("com.suppleaudio.test.gain", true));
    } else if (song.where == Where::Sent || song.where == Where::Relayed) {
        Id from = track;
        for (int hop = song.where == Where::Sent ? 1 : 0; hop < 2; ++hop) {
            const Id receiver = engine_fixture::addChannel(t);
            model::Route send;
            send.from.track = from;
            send.to.track = receiver;
            send.midi = model::MidiRouting{};
            t.create(send);
            from = receiver;
        }
        engine_fixture::addFx(t, from, synth);
    } else {
        take.chain = {t.create(synth)};
        if (song.where == Where::LateTake)
            take.chain.push_back(t.create(engine_fixture::fxOf("com.suppleaudio.test.gain", true)));
    }
    const Id takeId = t.create(take);
    model::Item item;
    item.track = track;
    item.position = song.position;
    item.length = song.length;
    item.loop = song.looped;
    item.takes = {takeId};
    item.activeTake = takeId;
    t.create(item);
    return t.commit().value();
}

inline OfflineResult rendered(const model::Session& session, double from, double to,
                              std::uint32_t block = 512) {
    auto pool = makePool();
    return requireValue(
        renderOffline(session, pool, {.startSeconds = from, .endSeconds = to, .blockSize = block}));
}

// An engine on a manual device, and how many frames that has asked for.
struct Playing {
    InstancePool pool = makePool();
    MediaCache media;
    EngineOptions options;
    std::uint32_t block;
    DummyBackend backend;
    Engine engine;
    std::int64_t asked = 0;

    Playing(const model::Session& session, const EngineOptions& how, std::uint32_t blockSize,
            std::int64_t frames, const std::function<void(Engine&)>& beforeStart = {})
        : options(withoutDeviceFades(how)),
          block(blockSize),
          backend(keyboard({}, frames)),
          engine(pool, media, options) {
        if (beforeStart) beforeStart(engine);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = block, .midiInputs = true})
                    .ok());
        load(session);
    }
    void load(const model::Session& session, const std::filesystem::path& folder = {}) {
        REQUIRE(engine.load(session, folder));
        REQUIRE(engine.awaitPlan());
    }
    // Loads `session` once the song has played `at` frames; the frame of it that the new plan takes
    // over at. The renderer has filled up what it may render ahead by then, so wherever that is, it
    // is as far ahead of `at`: a trial tells how far.
    std::int64_t loadAfter(std::int64_t at, const model::Session& session,
                           const std::filesystem::path& folder = {}) {
        run(at);
        if (!options.anticipative) {
            load(session, folder);
            return at;
        }
        engine_fixture::settle(engine);
        load(session, folder);
        return EngineTestAccess::latestHandAt(engine);
    }
    void run(std::int64_t frames) {
        const std::int64_t cycles = (frames + block - 1) / block;
        runCycles(engine, backend, options, cycles, block);
        asked += cycles * block;
    }
    // The device frame at which what plays now began to be heard.
    std::int64_t began() const {
        return asked - EngineTestAccess::playedStream(engine) + engine.outputLatency();
    }
    // `frames` of what the device heard from `at` are `want` from its frame `from`, on its first
    // `sides` (one: only the notes of the state instrument).
    void heard(std::int64_t at, const OfflineResult& want, std::int64_t frames,
               std::int64_t from = 0, int sides = 2) const {
        for (int side = 0; side < sides; ++side) {
            const auto& got = backend.capture().channels[std::size_t(side)];
            const auto& off = want.audio.channels[std::size_t(side)];
            REQUIRE(std::int64_t(got.size()) >= at + frames);
            REQUIRE(std::int64_t(off.size()) >= from + frames);
            std::int64_t first = frames;
            for (std::int64_t i = frames; i-- > 0;)
                if (got[std::size_t(at + i)] != off[std::size_t(from + i)]) first = i;
            INFO("side " << side << ", from device frame " << at << ", first difference at "
                         << first);
            CHECK(first == frames);
        }
    }
};

inline const char* nameOf(const EngineOptions& options) {
    return options.anticipative ? "anticipative" : "in the callback";
}

// What the device hears of `was`, which becomes `is` a second in, is an offline render of `is`
// from there: once what was rendered ahead is played (under a master playrate, the place prepared
// for the change is reached), and the change's fade.
// `launched`: with a clip launched as it starts.
inline void becomes(const model::Session& was, const model::Session& is, int sides = 2,
                    const LaunchRequest* launched = nullptr) {
    constexpr std::int64_t kTotal = 4 * 48000, kAt = 48000, kSettled = kAt + 24000;
    std::optional<OfflineResult> offline;
    for (const auto& options : {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
        INFO(std::string(nameOf(options)));
        Playing live(was, options, 64, kTotal + 9600);
        if (launched)
            REQUIRE(live.engine.launch(std::span(launched, 1), model::LaunchQuantize::None));
        live.engine.play();
        live.run(kAt);
        REQUIRE(live.engine.load(is));
        // A change of a playrate plan waits for its place in the song.
        if (is.project->playrate.rate == 1.0) REQUIRE(live.engine.awaitPlan());
        live.run(kTotal - kAt);
        CHECK(live.engine.processErrors() == 0);
        if (!offline) {
            live.engine.service();
            auto pool = makePool();
            OfflineSettings settings{.startSeconds = 0, .endSeconds = 5};
            settings.launches = live.engine.launchLog();
            CHECK(settings.launches.size() == (launched ? 1 : 0));
            offline = requireValue(renderOffline(is, pool, settings));
        }
        live.heard(live.engine.outputLatency() + kSettled, *offline, kTotal - kSettled - 9600,
                   kSettled, sides);
    }
}

}  // namespace chase_fixture
