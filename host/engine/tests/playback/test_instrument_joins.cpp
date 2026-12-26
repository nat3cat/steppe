// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An instrument that joins a playing song (docs/specs/midi.md, "Joining"): one that replaces
// another, one put on a track that had none, one that comes from another track, one that was
// bypassed, one that a new send reaches. From where it takes over it sounds as an offline render
// of the song does there. The state instrument sounds what it was told and still holds, so any
// note or controller it missed is heard.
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

constexpr std::int64_t kTotal = 4 * 48000;
constexpr std::int64_t kAt = 48000;
// Past what was rendered ahead (under a master playrate, the place prepared for the change) and the
// change's fade.
constexpr std::int64_t kSettled = kAt + 24000;

const EngineOptions kExecutors[] = {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}};

// What the device hears of `was`, which becomes `is` a second in, is `is` from there.
void joins(const model::Session& was, const model::Session& is, int sides = 2) {
    const auto offline = rendered(is, 0, 5);
    for (const auto& options : kExecutors) {
        CAPTURE(nameOf(options));
        Playing live(was, options, 64, kTotal + 9600);
        live.engine.play();
        live.run(kAt);
        REQUIRE(live.engine.load(is));
        // A change of a playrate plan waits for its place in the song.
        if (is.project->playrate.rate == 1.0) REQUIRE(live.engine.awaitPlan());
        live.run(kTotal - kAt);
        CHECK(live.engine.processErrors() == 0);
        live.heard(live.engine.outputLatency() + kSettled, offline, kTotal - kSettled - 9600,
                   kSettled, sides);
    }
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
            joins(before(session, join), session);
        }
}

TEST_CASE("an instrument joins at the place in the song under a master playrate") {
    for (const Where where : {Where::Track, Where::Take, Where::LateTake, Where::Sent})
        for (const Join join : {Join::Replaced, Join::Added}) {
            CAPTURE(int(where));
            CAPTURE(int(join));
            const auto session = songSession(joinedSong(where, 1.25));
            joins(before(session, join), session);
        }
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
    joins(before(made, Join::Replaced), made, 1);
    SUBCASE("the maker is bypassed: the track's own notes reach the instrument again") {
        joins(made, passed, 1);
    }
    SUBCASE("the maker is back") { joins(passed, made, 1); }
    SUBCASE("the maker is new: it is told the track's notes") { joins(song, made, 1); }
}

TEST_CASE("an instrument that joins while a launched clip plays has the clip's notes") {
    // A clip of two beats, launched at bar 2 over the song, whose controllers stay as they were
    // there. One of the clip's notes and its bend last across its repeats.
    constexpr std::int64_t kLaunch = 2 * 48000;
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
        for (const auto& options : kExecutors) {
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
