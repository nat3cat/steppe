// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An instrument that joins a playing song (docs/specs/midi.md, "Joining"): one that replaces
// another, one put on a track that had none, one that comes from another track, one that was
// bypassed, one that a new send reaches. From where it takes over it sounds as an offline render
// of the song does there. The state instrument sounds what it was told and still holds, so any
// note or controller it missed is heard.
#include <atomic>

#include "playback/chase_fixture.h"

namespace {

using namespace chase_fixture;

constexpr const char* kState = "com.suppleaudio.test.midi-state";
constexpr const char* kEcho = "com.suppleaudio.test.note-echo";  // its own notes, a fifth up

// Moved: from a track whose own notes it was playing. Sent: the last send is new.
enum class Join { Replaced, Added, Moved, Woken, Sent };

Song joinedSong(Where where, double rate = 1.0) {
    Song song{.rate = rate, .where = where};
    song.notes = {{0, 11000, 0, 60, 100, 0},
                  {480, 1440, 0, 64, 80, 0},
                  {960, 9000, 1, 67, 90, 0},
                  {5000, 960, 0, 72, 70, 0}};
    song.controls = {{100, midi::ControlKind::CC, 0, 1, 90},
                     {300, midi::ControlKind::PitchBend, 0, 0, 2048},
                     {900, midi::ControlKind::CC, 0, 64, 127},
                     {1200, midi::ControlKind::PolyPressure, 1, 67, 44},
                     {6000, midi::ControlKind::CC, 0, 1, 45}};
    return song;
}

Id fxNamed(const model::Session& session, std::string_view plugin) {
    for (const auto& e : session.fx)
        if (e.value->plugin.id == plugin) return e.id;
    FAIL("no such plug-in");
    return {};
}

// The session before its instrument joins.
model::Session before(const model::Session& session, Join join) {
    model::EditTxn t(session, session.version + 1);
    const Id synth = fxNamed(session, kState);
    const auto change = [&](auto&& chain) {
        for (const auto& track : session.tracks)
            t.modify<model::Track>(track.id, [&](model::Track& x) { chain(x.chain); });
        for (const auto& take : session.takes)
            t.modify<model::Take>(take.id, [&](model::Take& x) { chain(x.chain); });
    };
    const auto leaves = [&](std::vector<Id>& chain) { std::erase(chain, synth); };
    switch (join) {
        case Join::Replaced: {
            const Id other = t.create(engine_fixture::fxOf("com.suppleaudio.test.sine"));
            change([&](std::vector<Id>& chain) {
                std::replace(chain.begin(), chain.end(), synth, other);
            });
            t.remove<model::FxInstance>(synth);
            break;
        }
        case Join::Added:
            change(leaves);
            t.remove<model::FxInstance>(synth);
            break;
        case Join::Moved: {
            change(leaves);
            const Id other = engine_fixture::addChannel(t);
            model::MidiSource source;
            source.sequence.ppq = 960;
            source.sequence.length = 12 * 960;
            source.sequence.notes = {{0, 11520, 0, 40, 100, 0}};
            model::Take take;
            take.source = t.create(source);
            const Id held = t.create(take);
            model::Item item;
            item.track = other;
            item.length = 12;
            item.takes = {held};
            item.activeTake = held;
            t.create(item);
            t.modify<model::Track>(other, [&](model::Track& x) { x.chain = {synth}; });
            break;
        }
        case Join::Woken:
            t.modify<model::FxInstance>(synth, [](model::FxInstance& fx) { fx.bypass = true; });
            break;
        case Join::Sent: {
            Id last{};
            for (const auto& route : session.routes) last = std::max(last, route.id);
            t.remove<model::Route>(last);
            break;
        }
    }
    return requireValue(t.commit());
}

}  // namespace

TEST_CASE("an instrument that joins a playing song has its held notes and controllers") {
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Waiting, Where::Sent, Where::Relayed})
        for (const Join join :
             {Join::Replaced, Join::Added, Join::Moved, Join::Woken, Join::Sent}) {
            const bool sent = where == Where::Sent || where == Where::Relayed;
            if (join == Join::Sent && !sent) continue;
            CAPTURE(int(where));
            CAPTURE(int(join));
            const auto session = songSession(joinedSong(where));
            becomes(before(session, join), session);
        }
}

TEST_CASE("an instrument joins at the place in the song under a master playrate") {
    for (const Where where : {Where::Track, Where::Take, Where::LateTake, Where::Sent})
        for (const Join join : {Join::Replaced, Join::Added}) {
            CAPTURE(int(where));
            CAPTURE(int(join));
            const auto session = songSession(joinedSong(where, 1.25));
            becomes(before(session, join), session);
        }
}

TEST_CASE("a rack's Note Out plays an instrument with the pressure on its notes") {
    Song song{.where = Where::Sent};
    song.notes = {{0, 11000, 0, 60, 100, 0}, {960, 9000, 0, 67, 90, 0}, {5000, 960, 0, 72, 70, 0}};
    song.controls = {{1200, midi::ControlKind::PolyPressure, 0, 67, 44},
                     {5200, midi::ControlKind::PolyPressure, 0, 60, 99}};
    const auto direct = songSession(song);
    // The track's notes go through a rack of its own instead.
    model::EditTxn t(direct, direct.version + 1);
    const Id send = direct.routes.begin()->id;
    const Id rack = t.create(model::Rack{*direct.routes.begin()->value->from.track, ""});
    const auto module = [&](std::string_view type) {
        model::RackModule m;
        m.rack = rack;
        m.type = std::string(type);
        m.version = "1.0.0";
        return t.create(m);
    };
    const Id notes = module(model::kNotesModule), out = module(model::kNotesOutModule);
    for (const char* port : {"pitch", "gate", "velocity", "pressure"})
        t.create(model::Cable{{notes, port}, {out, port}, std::nullopt, ""});
    t.modify<model::Route>(send, [&](model::Route& r) {
        r.from = {};
        r.from.module = out;
    });
    const auto session = requireValue(t.commit());
    // The instrument stands as one that hears the track itself, but for the frames until the rack
    // looks at the pressure.
    const auto plain = rendered(direct, 0, 4), racked = rendered(session, 0, 4);
    std::int64_t apart = 0;
    for (std::size_t i = 0; i < racked.audio.channels[0].size(); ++i)
        apart += racked.audio.channels[0][i] != plain.audio.channels[0][i];
    CHECK(racked.audio.channels[0][100000] != 0);
    CHECK(apart <= 2 * 32);
    for (const Join join : {Join::Replaced, Join::Added, Join::Sent}) {
        CAPTURE(int(join));
        becomes(before(session, join), session);
    }
    // And one whose send was muted.
    model::EditTxn off(session, session.version + 1);
    off.modify<model::Route>(send, [](model::Route& r) { r.mute = true; });
    becomes(requireValue(off.commit()), session);
}

TEST_CASE("an instrument behind a plug-in that makes its notes joins with those it still holds") {
    const auto song = songSession(joinedSong(Where::Track));
    model::EditTxn t(song, song.version + 1);
    const Id echo = t.create(engine_fixture::fxOf(kEcho));
    for (const auto& track : song.tracks)
        if (!track.value->chain.empty())
            t.modify<model::Track>(track.id,
                                   [&](model::Track& x) { x.chain.insert(x.chain.begin(), echo); });
    const auto made = requireValue(t.commit());
    model::EditTxn off(made, made.version + 1);
    off.modify<model::FxInstance>(echo, [](model::FxInstance& fx) { fx.bypass = true; });
    const auto passed = requireValue(off.commit());
    // Only the notes: a maker's controllers are its own affair.
    becomes(before(made, Join::Replaced), made, 1);
    SUBCASE("the maker is bypassed: the track's own notes reach the instrument again") {
        becomes(made, passed, 1);
    }
    SUBCASE("the maker is back") { becomes(passed, made, 1); }
    SUBCASE("the maker is new: it is told the track's notes") { becomes(song, made, 1); }
}

TEST_CASE("an instrument on a take whose notes go to another one lets go of them") {
    // One is put in front of it while it holds two notes, a wheel, a bend and a pedal: of a take's
    // chain the first alone hears them. It is taken away again and comes back, each time while the
    // song plays.
    constexpr std::int64_t kAt = 48000;
    for (const double rate : {1.0, 1.25}) {
        CAPTURE(rate);
        const auto alone = songSession(joinedSong(Where::Take, rate));
        model::EditTxn t(alone, alone.version + 1);
        const Id front = t.create(engine_fixture::fxOf(kState));
        const Id take = alone.takes.begin()->id;
        t.modify<model::Take>(take,
                              [&](model::Take& x) { x.chain.insert(x.chain.begin(), front); });
        const auto both = requireValue(t.commit());
        becomes(alone, both);
        becomes(both, alone);
        if (rate != 1.0) continue;
        for (const auto& options : {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
            INFO(std::string(nameOf(options)));
            Playing live(alone, options, 64, 4 * kAt + 9600);
            live.engine.play();
            live.run(kAt / 2);
            for (const auto* session : {&both, &alone, &both, &alone}) {
                live.load(*session);
                live.run(session == &both ? kAt / 4 : kAt / 8);
            }
            live.run(4 * kAt - live.asked);
            const auto offline = rendered(alone, 0, 5);
            const std::int64_t from = 2 * kAt;
            live.heard(live.engine.outputLatency() + from, offline, kAt, from);
        }
    }
}

TEST_CASE("an instrument on a clip whose notes go to another one lets go of them") {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    const Id track = engine_fixture::addChannel(t);
    model::MidiSource source;
    source.sequence.ppq = 960;
    source.sequence.length = 12 * 960;
    source.sequence.notes = joinedSong(Where::Take).notes;
    source.sequence.controls = joinedSong(Where::Take).controls;
    model::Take take;
    take.source = t.create(source);
    take.chain = {t.create(engine_fixture::fxOf(kState))};
    model::Clip clip;
    clip.track = track;
    clip.scene = t.create(model::Scene{"A", "", 0});
    clip.length = 12;
    const Id played = t.create(take);
    clip.takes = {played};
    clip.activeTake = played;
    const LaunchRequest launched{.track = track, .clip = t.create(clip)};
    const auto alone = requireValue(t.commit());
    model::EditTxn more(alone, alone.version + 1);
    const Id front = more.create(engine_fixture::fxOf(kState));
    more.modify<model::Take>(played,
                             [&](model::Take& x) { x.chain.insert(x.chain.begin(), front); });
    const auto both = requireValue(more.commit());
    becomes(alone, both, 2, &launched);
    becomes(both, alone, 2, &launched);
}

TEST_CASE("an instrument that is made ready anew on its way to the callback has what it held") {
    // Armed, and at once set to run faster: the renderer has let go of the plug-in and the callback
    // hasn't taken it, so that it is activated at its new rate and not replaced by another.
    constexpr std::int64_t kAt = 48000;
    for (const bool racked : {false, true}) {
        CAPTURE(racked);
        Song made = joinedSong(racked ? Where::Sent : Where::Track);
        // (A rack's notes begin with the bend that is there, and end without the pedal.)
        if (racked) made.controls.clear();
        auto song = songSession(made);
        const Id track = song.items.begin()->value->track, synth = fxNamed(song, kState);
        if (racked) {  // in a rack of the track that it sends its notes to
            const Id channel = song.routes.begin()->value->to.track.value();
            model::EditTxn t(song, song.version + 1);
            t.modify<model::Track>(channel, [](model::Track& x) { x.chain.clear(); });
            const Id rack = t.create(model::Rack{channel, ""});
            const auto module = [&](std::string_view type, std::optional<Id> fx = {}) {
                model::RackModule m;
                m.rack = rack;
                m.type = std::string(type);
                m.version = "1.0.0";
                m.fx = fx;
                return t.create(m);
            };
            const Id notes = module(model::kNotesModule),
                     plugin = module(model::kPluginModule, synth),
                     out = module("com.suppleaudio.rack.out");
            for (const char* port : {"pitch", "gate", "velocity"})
                t.create(model::Cable{{notes, port}, {plugin, port}, std::nullopt, ""});
            t.create(model::Cable{{plugin, "out_l"}, {out, "l"}, std::nullopt, ""});
            model::Route heard;
            heard.from.module = out;
            heard.to.track = channel;
            const Id listens = t.create(heard);
            t.modify<model::Track>(channel, [&](model::Track& x) { x.record.input = listens; });
            song = requireValue(t.commit());
        }
        model::EditTxn arm(song, song.version + 1);
        model::Route keyboard;
        keyboard.from.midiDevice = "Keyboard";
        keyboard.to.track = track;
        keyboard.midi = model::MidiRouting{};
        const Id input = arm.create(keyboard);
        arm.modify<model::Track>(track, [&](model::Track& x) {
            x.record.armed = true;
            x.record.monitor = model::Monitor::On;
            x.record.input = x.record.midiInput = input;
        });
        const auto armed = requireValue(arm.commit());
        model::EditTxn run(armed, armed.version + 1);
        run.modify<model::FxInstance>(synth, [](model::FxInstance& fx) { fx.oversampling = 2; });
        const auto faster = requireValue(run.commit());
        Playing live(song, EngineOptions{.renderBlock = 64, .workers = 0}, 64, 4 * kAt);
        live.engine.play();
        live.run(kAt);
        engine_fixture::settle(live.engine);
        live.load(armed);
        engine_fixture::settle(live.engine);
        live.load(faster);
        live.run(2 * kAt);
        const auto offline = rendered(faster, 0, 4);
        const std::int64_t from = 2 * kAt;
        CHECK(offline.audio.channels[0][std::size_t(from)] != 0);
        live.heard(live.engine.outputLatency() + from, offline, kAt / 2, from);
    }
}

TEST_CASE("a send that goes while the song jumps leaves no pedal down") {
    // Two sends bring one pedal. The renderer has gone to where it is still up, and played nothing
    // there yet, when it gets the plan without one of them.
    Song down{.where = Where::Sent};
    down.controls = {{960, midi::ControlKind::CC, 0, 64, 127}};
    const auto one = songSession(down);
    model::EditTxn t(one, one.version + 1);
    t.create(model::Route(*one.routes.begin()->value));
    const auto two = requireValue(t.commit());
    for (const auto& options : {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
        INFO(std::string(nameOf(options)));
        // The pass that goes there has begun, and the next is about to.
        struct Meets {
            std::atomic<bool> armed{false}, goes{false}, there{false}, loaded{false};
        } meets;
        using PassStep = EngineTestAccess::PassStep;
        const auto listen = [&meets](Engine& engine) {
            EngineTestAccess::whileItMoves(
                engine,
                [](void* context, PassStep at) {
                    auto& m = *static_cast<Meets*>(context);
                    if (at == PassStep::Picked && m.armed.exchange(false)) m.goes.store(true);
                    if (at != PassStep::Begins || !m.goes.exchange(false)) return;
                    m.there.store(true);
                    m.there.notify_one();
                    m.loaded.wait(false);
                },
                nullptr, &meets);
        };
        Playing live(two, options, 64, 96000, listen);
        live.engine.play();
        live.run(48000);
        const auto& controllers = live.backend.capture().channels[1];
        CHECK(controllers[47000] != 0);
        engine_fixture::settle(live.engine);
        meets.armed = options.anticipative;
        live.engine.seek(0.1);
        if (options.anticipative) meets.there.wait(false);
        const auto loaded = live.engine.load(one);
        meets.loaded.store(true);
        meets.loaded.notify_one();
        REQUIRE(loaded);
        REQUIRE(live.engine.awaitPlan());
        live.run(9600);
        CHECK(controllers[std::size_t(live.asked) - 1] == 0);
        CHECK(live.engine.processErrors() == 0);
        live.engine.stop();
    }
}

TEST_CASE("an instrument that joins while a launched clip plays has the clip's notes") {
    // A clip of two beats, launched at bar 2 over the song, whose controllers stay as they were
    // there. One of the clip's notes and its bend last across its repeats.
    constexpr std::int64_t kAt = 48000, kLaunch = 2 * 48000;
    for (const Where where : {Where::Track, Where::Take, Where::Sent}) {
        CAPTURE(int(where));
        const auto song = songSession(joinedSong(where));
        model::EditTxn t(song, song.version + 1);
        model::MidiSource source;
        source.sequence.ppq = 960;
        source.sequence.length = 1920;
        source.sequence.notes = {{0, 1920, 0, 50, 100, 0}, {960, 480, 1, 57, 80, 0}};
        source.sequence.controls = {{480, midi::ControlKind::CC, 0, 1, 33},
                                    {1500, midi::ControlKind::PitchBend, 1, 0, 999}};
        model::Take take;
        take.source = t.create(source);
        if (where == Where::Take) take.chain = {t.create(engine_fixture::fxOf(kState))};
        model::Clip clip;
        clip.track = song.items.begin()->value->track;
        clip.scene = t.create(model::Scene{"A", "", 0});
        clip.length = 2;
        clip.takes = {t.create(take)};
        clip.activeTake = clip.takes.front();
        const Id launchedClip = t.create(clip);
        const auto is = requireValue(t.commit());
        // Its own instrument, or the track's.
        const Id synth = where == Where::Take ? take.chain.front() : fxNamed(is, kState);
        model::EditTxn o(is, is.version + 1);
        const Id other = o.create(engine_fixture::fxOf("com.suppleaudio.test.sine"));
        const auto replace = [&](std::vector<Id>& chain) {
            std::replace(chain.begin(), chain.end(), synth, other);
        };
        for (const auto& track : is.tracks)
            o.modify<model::Track>(track.id, [&](model::Track& x) { replace(x.chain); });
        for (const auto& one : is.takes)
            o.modify<model::Take>(one.id, [&](model::Take& x) { replace(x.chain); });
        o.remove<model::FxInstance>(synth);
        const auto was = requireValue(o.commit());

        LaunchLogEntry launched;
        launched.track = clip.track;
        launched.clip = launchedClip;
        launched.runningFrame = launched.anchorSample = kLaunch;
        launched.anchorBeat = 4;
        auto pool = makePool();
        const auto offline = requireValue(
            renderOffline(is, pool, {.startSeconds = 0, .endSeconds = 6, .launches = {launched}}));
        for (const auto& options : {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
            CAPTURE(nameOf(options));
            Playing live(was, options, 64, 6 * 48000);
            live.engine.play();
            live.run(kAt);
            const LaunchRequest request{.track = clip.track, .clip = launchedClip};
            REQUIRE(live.engine.launch(std::span(&request, 1), model::LaunchQuantize::Bar));
            live.run(kLaunch);
            live.load(is);
            live.run(2 * 48000);
            const std::int64_t from = kAt + kLaunch + 24000;
            live.heard(live.engine.outputLatency() + from, offline, 48000, from);
        }
    }
}
