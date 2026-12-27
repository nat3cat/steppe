// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher and what a start in the middle brings with it (docs/specs/midi.md, "Starting in
// the middle"): a track that returns goes on as the arrangement stands there, and a playing clip
// goes on by its phase wherever the song is taken. The state instrument sounds the notes and the
// controllers it holds.
#include <tuple>

#include "playback/chase_fixture.h"

namespace {

using namespace chase_fixture;
using Kind = midi::ControlKind;

constexpr Where kEveryWhere[] = {Where::Track, Where::Take, Where::LateTake, Where::Sent,
                                 Where::Waiting};

// Notes held into every place used below, and controllers that say where they are.
Song arrangement() {
    Song song;
    song.notes = {{0, 10000, 0, 48, 100, 0},
                  {1920, 5760, 0, 60, 90, 0},
                  {4320, 4800, 0, 72, 60, 0},
                  {6000, 4000, 1, 55, 110, 0}};
    song.controls = {{100, Kind::CC, 0, 1, 90},
                     {2600, Kind::PitchBend, 0, 0, 2048},
                     {5500, Kind::PitchBend, 0, 0, -512}};
    return song;
}

// A clip of three beats, 1.5 s: notes that begin and end around the places used below, one cut at
// its end, and pedals, a pressure and a bend it leaves on.
Song clipSong() {
    Song clip;
    clip.length = 3.0;
    clip.source = 3 * 960;
    clip.notes = {{0, 2000, 0, 50, 100, 0}, {900, 1500, 0, 62, 90, 0}, {2300, 580, 1, 74, 80, 0}};
    clip.controls = {{300, Kind::CC, 0, 1, 33},          {1200, Kind::CC, 0, 64, 127},
                     {1500, Kind::PitchBend, 1, 0, 999}, {2000, Kind::ChannelPressure, 0, 0, 40},
                     {2100, Kind::CC, 1, 11, 50},        {2500, Kind::CC, 1, 66, 127},
                     {2600, Kind::PitchBend, 0, 0, -77}};
    return clip;
}

struct Launcher {
    model::Session session;
    Id track, clip;
};

// On `l`'s track a clip more, `clip`, whose take has an instrument of its own where `where` says
// so.
Launcher withClip(const Launcher& l, const Song& clip, Where where) {
    model::EditTxn t(l.session, l.session.version + 1);
    model::MidiSource source;
    source.sequence.ppq = 960;
    source.sequence.length = clip.source;
    source.sequence.notes = clip.notes;
    source.sequence.controls = clip.controls;
    source.sequence.canonicalize();
    model::Take take;
    take.source = t.create(source);
    if (where == Where::Take || where == Where::LateTake)
        take.chain = {t.create(engine_fixture::fxOf("com.suppleaudio.test.midi-state"))};
    if (where == Where::LateTake)
        take.chain.push_back(t.create(engine_fixture::fxOf("com.suppleaudio.test.gain", true)));
    model::Clip c;
    c.track = l.track;
    c.scene = t.create(model::Scene{"A", "", static_cast<int>(l.session.scenes.size())});
    c.length = clip.length;
    c.takes = {t.create(take)};
    c.activeTake = c.takes.front();
    const Id id = t.create(c);
    return {t.commit().value(), l.track, id};
}

// The arrangement, and on its track a clip with its instrument where the arrangement has it.
Launcher launcher(const Song& song, const Song& clip) {
    const auto base = songSession(song);
    return withClip({base, base.items.begin()->value->track, {}}, clip, song.where);
}

LaunchLogEntry launched(const Launcher& l, double anchor, double rate,
                        LaunchLogEntry::Action action = LaunchLogEntry::Action::Clip) {
    LaunchLogEntry e;
    e.track = l.track;
    e.action = action;
    if (action == LaunchLogEntry::Action::Clip) e.clip = l.clip;
    e.runningFrame = std::llround(anchor * 48000 / rate);
    e.anchorSample = std::llround(anchor * 48000);
    e.anchorBeat = anchor * 2;
    return e;
}

OfflineResult replayed(const Launcher& l, double from, double to, std::vector<LaunchLogEntry> log,
                       std::uint32_t block = 512) {
    auto pool = makePool();
    OfflineSettings settings;
    settings.startSeconds = from;
    settings.endSeconds = to;
    settings.blockSize = block;
    settings.launches = std::move(log);
    return requireValue(renderOffline(l.session, pool, settings));
}

// Of `got` from frame `at`, `frames` are those of `want` from its frame `from`.
void same(const OfflineResult& got, std::int64_t at, const OfflineResult& want, std::int64_t from,
          std::int64_t frames) {
    for (std::size_t side = 0; side < 2; ++side) {
        const auto &a = got.audio.channels[side], &b = want.audio.channels[side];
        REQUIRE(std::int64_t(a.size()) >= at + frames);
        REQUIRE(std::int64_t(b.size()) >= from + frames);
        std::int64_t first = 0;
        while (first < frames && a[std::size_t(at + first)] == b[std::size_t(from + first)])
            ++first;
        CAPTURE(side);
        CHECK(first == frames);
    }
}

// Asks for it on the next bar.
void launch(Playing& live, const Launcher& l, LaunchLogEntry::Action action) {
    LaunchRequest r;
    r.track = l.track;
    r.action = action;
    if (action == LaunchLogEntry::Action::Clip) r.clip = l.clip;
    REQUIRE(live.engine.launch(std::span(&r, 1), model::LaunchQuantize::Bar));
}

// Past the crossfade of a switch and a chain's latency.
constexpr std::int64_t kSwitched = 1000;

}  // namespace

TEST_CASE("a track that returns to the arrangement goes on as the arrangement does there" *
          doctest::description("rt")) {
    // The clip starts on bar 2 (2 s) and gives way at 4 s, on a bar inside three notes, where its
    // own pedals and bends are on.
    for (const Where where : kEveryWhere)
        for (const double rate : {1.0, 1.25}) {
            CAPTURE(int(where));
            CAPTURE(rate);
            Song song = arrangement();
            song.where = where;
            song.rate = rate;
            const auto l = launcher(song, clipSong());
            const auto alone = rendered(l.session, 0, 5);
            const std::int64_t at = std::llround(4 * 48000 / rate);
            const std::int64_t frames = std::llround(0.9 * 48000 / rate);
            for (const std::uint32_t block : {512u, 333u}) {
                const auto played =
                    replayed(l, 0, 5,
                             {launched(l, 2, rate),
                              launched(l, 4, rate, LaunchLogEntry::Action::Arrangement)},
                             block);
                CAPTURE(block);
                same(played, 0, alone, 0, std::llround(2 * 48000 / rate));
                CHECK(played.audio.channels[0][std::size_t(at - 100)] !=
                      alone.audio.channels[0][std::size_t(at - 100)]);
                same(played, at + kSwitched, alone, at + kSwitched, frames - kSwitched);
            }
            for (const EngineOptions& options : kBothExecutors) {
                CAPTURE(options.workers);
                INFO(nameOf(options));
                Playing live(l.session, options, 256, 260000);
                live.engine.play();
                live.run(9600);
                launch(live, l, LaunchLogEntry::Action::Clip);
                live.run(std::llround(110000 / rate));
                launch(live, l, LaunchLogEntry::Action::Arrangement);
                live.run(std::llround(120000 / rate));
                live.engine.service();
                const auto log = live.engine.launchLog();
                REQUIRE(log.size() == 2);
                CHECK(log[0].anchorSample == 96000);
                CHECK(log[1].anchorSample == 192000);
                live.heard(live.began() + at + kSwitched, alone, frames - kSwitched,
                           at + kSwitched);
                CHECK(live.engine.processErrors() == 0);
                live.engine.stop();
            }
        }
}

TEST_CASE("a stopped track puts what its clip moved back to rest") {
    Song song = arrangement();
    const auto l = launcher(song, clipSong());
    const auto played =
        replayed(l, 0, 5, {launched(l, 2, 1), launched(l, 4, 1, LaunchLogEntry::Action::Stop)});
    song.notes.clear();
    song.controls.clear();
    const auto silent = rendered(songSession(song), 0, 1);
    same(played, 192000 + kSwitched, silent, 0, 40000);
}

TEST_CASE("a launched clip has the controllers that it sets, and no other clip's" *
          doctest::description("rt")) {
    // The arrangement leaves a pedal down and a bend up, and so does the clip at 2 s, before the
    // one at 4 s, which plays as if it alone had ever been launched: in the instrument that all
    // share, or in one of its own beside the track's.
    Song second;
    second.length = 3.0;
    second.source = 3 * 960;
    second.notes = {{0, 1000, 0, 55, 100, 0}, {1200, 1000, 1, 58, 90, 0}};
    second.controls = {{500, Kind::CC, 0, 11, 30}};
    const auto play = [&](Where where, bool own, double rate, bool alone) {
        Song song = arrangement();
        song.controls.push_back({2000, Kind::CC, 0, 64, 127});
        if (alone) song.controls.clear();
        song.where = where;
        song.rate = rate;
        const auto first = launcher(song, clipSong());
        const auto l = withClip(first, second, own ? Where::Take : where);
        std::vector<LaunchLogEntry> log = {launched(l, 4, rate)};
        if (!alone) {
            log.insert(log.begin(), launched(l, 2, rate));
            log.front().clip = first.clip;
        }
        return std::tuple(l, first.clip, replayed(l, 0, 6, log));
    };
    for (const Where where : kEveryWhere)
        for (const bool own : {false, true})
            for (const double rate : {1.0, 1.25}) {
                if (own && where != Where::Track) continue;
                CAPTURE(int(where));
                CAPTURE(own);
                CAPTURE(rate);
                const auto [l, before, played] = play(where, own, rate, false);
                const auto alone = std::get<2>(play(where, own, rate, true));
                const std::int64_t at = std::llround(4 * 48000 / rate);
                const std::int64_t frames = std::llround(1.8 * 48000 / rate) - kSwitched;
                same(played, at + kSwitched, alone, at + kSwitched, frames);
                for (const EngineOptions& options : kBothExecutors) {
                    CAPTURE(options.workers);
                    INFO(nameOf(options));
                    Playing live(l.session, options, 256, 300000);
                    live.engine.play();
                    live.run(9600);
                    launch(live, {l.session, l.track, before}, LaunchLogEntry::Action::Clip);
                    live.run(std::llround(110000 / rate));
                    launch(live, l, LaunchLogEntry::Action::Clip);
                    live.run(std::llround(170000 / rate));
                    live.engine.service();
                    const auto log = live.engine.launchLog();
                    REQUIRE(log.size() == 2);
                    CHECK(log[0].anchorSample == 96000);
                    CHECK(log[1].anchorSample == 192000);
                    live.heard(live.began() + at + kSwitched, alone, frames, at + kSwitched);
                    CHECK(live.engine.processErrors() == 0);
                    live.engine.stop();
                }
            }
}

TEST_CASE("a clip carried to a place in the song goes on by its phase there" *
          doctest::description("rt")) {
    constexpr std::int64_t kEach = 26000;
    for (const Where where : kEveryWhere)
        for (const double rate : {1.0, 1.25}) {
            CAPTURE(int(where));
            CAPTURE(rate);
            // The arrangement's controllers aren't the clip's: neither its launch nor a start
            // brings any of them.
            Song song = arrangement();
            song.where = where;
            song.rate = rate;
            const auto l = launcher(song, clipSong());
            const auto whole = replayed(l, 0, 9, {launched(l, 2, rate)});
            const auto frameAt = [&](double seconds) {
                return std::llround(seconds * 48000 / rate);
            };
            // A take's own latency holds its start back that much.
            const std::int64_t late = where == Where::LateTake ? 64 : 0;
            // In its first pass, on its second's start and inside its third.
            for (const double from : {2.7, 3.5, 5.9}) {
                CAPTURE(from);
                auto entry = launched(l, 2, rate);
                entry.runningFrame = 0;
                const auto part = replayed(l, from, from + 1, {entry});
                same(part, late, whole, frameAt(from) + late, frameAt(1) - late);
            }
            for (const EngineOptions& options : kBothExecutors) {
                CAPTURE(options.workers);
                INFO(nameOf(options));
                Playing live(l.session, options, 256, 500000);
                live.engine.play();
                live.run(9600);
                launch(live, l, LaunchLogEntry::Action::Clip);
                live.run(std::llround(120000 / rate));
                const auto goesOn = [&](double to, double as) {
                    CAPTURE(to);
                    live.engine.seek(to);
                    live.run(kEach);
                    live.heard(live.began() + late, whole, kEach - 1000 - late, frameAt(as) + late);
                };
                goesOn(2.7, 2.7);
                goesOn(5.9, 5.9);
                goesOn(3.5, 3.5);
                goesOn(1.2, 5.7);  // before its anchor it plays by its phase too
                // Around a loop that its period doesn't fit.
                live.engine.setLoop(2.7, 3.9, true);
                live.engine.seek(2.7);
                const std::int64_t length = frameAt(1.2);
                live.run(3 * length + 1000);
                const std::int64_t behind = live.engine.outputLatency();
                CHECK(behind == (where == Where::Waiting ? 64 : 0));
                const std::int64_t end = length - late - (rate == 1.0 ? behind : 0);
                for (std::int64_t k = 0; k < 3; ++k)
                    live.heard(live.began() + k * length + late, whole, end, frameAt(2.7) + late);
                CHECK(live.engine.processErrors() == 0);
                live.engine.stop();
            }
        }
}
