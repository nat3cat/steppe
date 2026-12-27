// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A MIDI send that is muted for a while: it leaves nothing down at the track it plays, and when it
// is heard again that track holds what the song has there (docs/specs/midi.md).
#include "playback/chase_fixture.h"

namespace {

using namespace chase_fixture;

// Inside a render block: in ticks, and in seconds.
constexpr std::int64_t kMutedAt = 1921;
constexpr double kMuted = double(kMutedAt) / 1920, kHeard = 2.0035;

Song sentSong(Where where) {
    Song song{.where = where};
    song.notes = {{0, 2400, 0, 50, 90, 0},     // ends in the mute
                  {500, 5000, 0, 60, 100, 0},  // lasts over it
                  {2100, 3000, 1, 64, 80, 0},  // begins in it
                  {2500, 400, 0, 67, 70, 0},   // plays in it
                  {4200, 700, 0, 72, 60, 0}};  // after it
    using Kind = midi::ControlKind;
    song.controls = {{100, Kind::CC, 0, 1, 20},
                     {200, Kind::PitchBend, 0, 0, 2048},
                     {1700, Kind::CC, 0, 64, 127},  // the pedal, down over the mute's start
                     {2200, Kind::CC, 0, 1, 77},
                     {2300, Kind::CC, 0, 101, 0},
                     {2301, Kind::CC, 0, 100, 1},
                     {2302, Kind::CC, 0, 6, 70},
                     {2600, Kind::PolyPressure, 0, 60, 55},
                     {3000, Kind::CC, 0, 64, 0},
                     {3500, Kind::CC, 0, 64, 90},
                     {3848, Kind::CC, 0, 1, 50},  // sooner after it than a late effect is late
                     {4100, Kind::CC, 0, 1, 33}};
    return song;
}

Id lastSend(const model::Session& session) {
    Id send;
    for (const auto& route : session.routes)
        if (route.value->midi) send = route.id;
    REQUIRE(send != Id{});
    return send;
}

// `song` with its last send muted from kMuted to kHeard.
model::Session muted(const Song& song) {
    const auto session = songSession(song);
    model::EditTxn t(session, session.version + 1);
    model::Envelope mute;
    mute.target = {lastSend(session), "mute"};
    mute.points = {{0, 0, model::PointShape::Square},
                   {kMuted * 2, 1, model::PointShape::Square},
                   {kHeard * 2, 0, model::PointShape::Square}};
    t.create(mute);
    return requireValue(t.commit());
}

// The first frame of [from, to) seconds where they differ, or -1.
std::int64_t apart(const OfflineResult& a, const OfflineResult& b, double from, double to,
                   double start = 0) {
    for (auto f = std::llround(from * 48000); f < std::llround(to * 48000); ++f)
        for (std::size_t side = 0; side < 2; ++side)
            if (a.audio.channels[side].at(std::size_t(f)) !=
                b.audio.channels[side].at(std::size_t(f - std::llround(start * 48000))))
                return f;
    return -1;
}

}  // namespace

TEST_CASE("a MIDI send that is heard again brings what the song holds there") {
    for (const Where where : {Where::Sent, Where::Relayed})
        for (const std::uint32_t block : {512u, 48u}) {
            CAPTURE(int(where));
            CAPTURE(block);
            const auto open = rendered(songSession(sentSong(where)), 0, 4, block);
            const auto closed = muted(sentSong(where));
            CHECK(apart(rendered(closed, 0, 4, block), open, kHeard, 4) == -1);
            // Started within the mute, and after it.
            CHECK(apart(open, rendered(closed, 1.5, 4, block), kHeard, 4, 1.5) == -1);
            CHECK(apart(open, rendered(closed, 2.5, 4, block), 2.5, 4, 2.5) == -1);
        }
}

TEST_CASE("a MIDI send that is muted leaves no note and no pedal down") {
    for (const Where where : {Where::Sent, Where::Relayed}) {
        CAPTURE(int(where));
        const Song song = sentSong(where);
        Song cut = song;
        std::erase_if(cut.notes, [](const midi::Note& n) { return n.start >= kMutedAt; });
        for (midi::Note& n : cut.notes) n.length = std::min(n.length, kMutedAt - n.start);
        std::erase_if(cut.controls, [](const midi::Control& c) { return c.tick >= kMutedAt; });
        cut.controls.push_back({kMutedAt, midi::ControlKind::CC, 0, 64, 0});
        cut.controls.push_back({kMutedAt, midi::ControlKind::CC, 0, 1, 0});
        cut.controls.push_back({kMutedAt, midi::ControlKind::PitchBend, 0, 0, 0});
        CHECK(apart(rendered(muted(song), 0, 3), rendered(songSession(cut), 0, 3), 0, kHeard) ==
              -1);
    }
}

TEST_CASE("a MIDI send that is muted leaves down what another send or the track itself holds") {
    using Kind = midi::ControlKind;
    const std::vector<midi::Control> first{{100, Kind::CC, 0, 1, 20}, {1700, Kind::CC, 0, 64, 127}},
        other{{50, Kind::CC, 0, 1, 60}, {60, Kind::CC, 0, 64, 127}, {300, Kind::CC, 0, 11, 40}};
    for (const bool sent : {true, false}) {
        CAPTURE(sent);
        const Song song{
            .notes = {{0, 9000, 0, 60, 100, 0}}, .controls = first, .where = Where::Sent};
        const auto closed = muted(song);
        model::EditTxn t(closed, closed.version + 1);
        const Id target = *closed.routes.find(lastSend(closed))->to.track;
        model::MidiSource source;
        source.sequence.ppq = 960;
        source.sequence.length = 12 * 960;
        source.sequence.controls = other;
        if (!sent) source.sequence.controls.erase(source.sequence.controls.begin());
        model::Take take;
        take.source = t.create(source);
        model::Item item;
        item.track = sent ? engine_fixture::addChannel(t) : target;
        item.length = 12.0;
        item.takes = {t.create(take)};
        item.activeTake = item.takes.front();
        t.create(item);
        if (sent) {
            model::Route send;
            send.from.track = item.track;
            send.to.track = target;
            send.midi = model::MidiRouting{};
            t.create(send);
        }
        // The wheel goes to where the other has it, or to rest, and the pedal stays.
        Song want = song;
        want.notes.front().length = kMutedAt;
        want.controls.insert(want.controls.end(), source.sequence.controls.begin(),
                             source.sequence.controls.end());
        want.controls.push_back({kMutedAt, Kind::CC, 0, 1, sent ? 60 : 0});
        CHECK(apart(rendered(requireValue(t.commit()), 0, 2), rendered(songSession(want), 0, 2), 0,
                    2) == -1);
    }
}

namespace {

// `closed` with these controllers on its target beside the muted send: from the target's own item,
// or from another track's, whose send is muted from tick `muteOther` on.
model::Session beside(const model::Session& closed, const std::vector<midi::Control>& controls,
                      bool sent, std::int64_t muteOther = -1) {
    model::EditTxn t(closed, closed.version + 1);
    const Id target = *closed.routes.find(lastSend(closed))->to.track;
    model::MidiSource source;
    source.sequence.ppq = 960;
    source.sequence.length = 12 * 960;
    source.sequence.controls = controls;
    model::Take take;
    take.source = t.create(source);
    model::Item item;
    item.track = sent ? engine_fixture::addChannel(t) : target;
    item.length = 12.0;
    item.takes = {t.create(take)};
    item.activeTake = item.takes.front();
    t.create(item);
    if (sent) {
        model::Route send;
        send.from.track = item.track;
        send.to.track = target;
        send.midi = model::MidiRouting{};
        const Id route = t.create(send);
        if (muteOther >= 0) {
            model::Envelope mute;
            mute.target = {route, "mute"};
            mute.points = {{0, 0, model::PointShape::Square},
                           {double(muteOther) / 960, 1, model::PointShape::Square}};
            t.create(mute);
        }
    }
    return requireValue(t.commit());
}

}  // namespace

TEST_CASE("a send muted within a block lets go by what stands at that frame") {
    using Kind = midi::ControlKind;
    // All of it lies within one block of 512 frames, and in several of 48.
    const std::vector<midi::Control> first{{100, Kind::CC, 0, 1, 20}},
        both{{100, Kind::CC, 0, 64, 127}, {110, Kind::CC, 0, 1, 60}};
    struct Case {
        const char* what;
        std::vector<midi::Control> controls, others;
        bool sent;
        std::int64_t muteOther;
        std::vector<midi::Control> left;  // what the target hears beside `controls`
    };
    const Case cases[] = {{"another send has moved it shortly before",
                           first,
                           {{1910, Kind::CC, 0, 1, 60}},
                           true,
                           -1,
                           {{1910, Kind::CC, 0, 1, 60}}},
                          {"another send moves it shortly after",
                           first,
                           {{1923, Kind::CC, 0, 1, 60}},
                           true,
                           -1,
                           {{kMutedAt, Kind::CC, 0, 1, 0}, {1923, Kind::CC, 0, 1, 60}}},
                          {"another send puts it back shortly after",
                           first,
                           {{200, Kind::CC, 0, 1, 60}, {1923, Kind::CC, 0, 1, 0}},
                           true,
                           -1,
                           {{200, Kind::CC, 0, 1, 60}, {1923, Kind::CC, 0, 1, 0}}},
                          {"the other send is muted shortly before",
                           both,
                           both,
                           true,
                           1912,
                           {{kMutedAt, Kind::CC, 0, 64, 0}, {kMutedAt, Kind::CC, 0, 1, 0}}},
                          {"the other send is muted shortly after",
                           both,
                           both,
                           true,
                           1930,
                           {{1930, Kind::CC, 0, 64, 0}, {1930, Kind::CC, 0, 1, 0}}},
                          {"the track's own item moves it shortly after",
                           first,
                           {{1923, Kind::CC, 0, 1, 60}},
                           false,
                           -1,
                           {{kMutedAt, Kind::CC, 0, 1, 0}, {1923, Kind::CC, 0, 1, 60}}},
                          {"the track's own item puts it back shortly after",
                           first,
                           {{200, Kind::CC, 0, 1, 60}, {1923, Kind::CC, 0, 1, 0}},
                           false,
                           -1,
                           {{200, Kind::CC, 0, 1, 60}, {1923, Kind::CC, 0, 1, 0}}}};
    for (const Case& c : cases) {
        INFO(std::string(c.what));
        const Song song{
            .notes = {{0, 9000, 0, 60, 100, 0}}, .controls = c.controls, .where = Where::Sent};
        const auto session = beside(muted(song), c.others, c.sent, c.muteOther);
        Song want = song;
        want.notes.front().length = kMutedAt;
        want.controls.insert(want.controls.end(), c.left.begin(), c.left.end());
        const auto wanted = rendered(songSession(want), 0, 2);
        for (const std::uint32_t block : {48u, 512u}) {
            CAPTURE(block);
            CHECK(apart(rendered(session, 0, 2, block), wanted, 0, 2) == -1);
        }
    }
}

namespace {

// `session` whose sends wait: from behind an effect on their track that is late.
model::Session waiting(const model::Session& session) {
    model::EditTxn t(session, session.version + 1);
    for (const auto& route : session.routes)
        if (route.value->midi)
            engine_fixture::addFx(t, *route.value->from.track,
                                  engine_fixture::fxOf("com.suppleaudio.test.gain", true));
    return requireValue(t.commit());
}

template <class Change>
model::Session edited(const model::Session& session, Change&& change) {
    model::EditTxn t(session, session.version + 1);
    change(t);
    return requireValue(t.commit());
}

const EngineOptions kExecutors[] = {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}};

}  // namespace

TEST_CASE("a send that waits brings what the song holds where it is heard again") {
    for (const Where where : {Where::Sent, Where::Relayed})
        for (const std::uint32_t block : {512u, 48u}) {
            CAPTURE(int(where));
            CAPTURE(block);
            const auto open = rendered(waiting(songSession(sentSong(where))), 0, 4, block);
            const auto closed = waiting(muted(sentSong(where)));
            CHECK(apart(rendered(closed, 0, 4, block), open, kHeard, 4) == -1);
            CHECK(apart(open, rendered(closed, 1.5, 4, block), kHeard, 4, 1.5) == -1);
        }
}

TEST_CASE("a send muted by hand is heard again with what the song holds" *
          doctest::description("rt")) {
    for (const Where where : {Where::Sent, Where::Relayed})
        for (const bool late : {false, true}) {
            CAPTURE(int(where));
            CAPTURE(late);
            const auto plain = songSession(sentSong(where));
            const auto open = late ? waiting(plain) : plain;
            const auto closed = edited(open, [&](model::EditTxn& t) {
                t.modify<model::Route>(lastSend(open), [](model::Route& r) { r.mute = true; });
            });
            const auto want = rendered(open, 0, 4);
            for (const auto& options : kExecutors) {
                CAPTURE(nameOf(options));
                Playing live(open, options, 64, 5 * 48000);
                live.engine.play();
                live.run(48000);
                live.load(closed);
                live.run(48000);
                live.load(open);
                live.run(2 * 48000);
                constexpr std::int64_t kSettled = 2 * 48000 + 12000;
                live.heard(live.began() + kSettled, want, 3 * 48000 + 24000 - kSettled, kSettled);
            }
        }
}

TEST_CASE("a send that is removed leaves no pedal down" * doctest::description("rt")) {
    for (const Where where : {Where::Sent, Where::Relayed}) {
        CAPTURE(int(where));
        const auto song = songSession(sentSong(where));
        const auto without =
            edited(song, [&](model::EditTxn& t) { t.remove<model::Route>(lastSend(song)); });
        const auto want = rendered(without, 0, 3);
        for (const auto& options : kExecutors) {
            CAPTURE(nameOf(options));
            Playing live(song, options, 64, 4 * 48000);
            live.engine.play();
            live.run(46000);
            live.load(without);
            live.run(2 * 48000);
            constexpr std::int64_t kSettled = 48000 + 12000;
            live.heard(live.began() + kSettled, want, 48000, kSettled);
        }
    }
}

TEST_CASE("what a keyboard moved comes back with its muted send" * doctest::description("rt")) {
    // Two wheels: one moved before the mute, one within it.
    const std::vector<std::array<int, 4>> keys{
        {12000, 0xb1, 1, 90}, {13000, 0xe2, 0, 80}, {72000, 0xe2, 0, 100}};
    constexpr std::int64_t kFrames = 3 * 48000;
    for (const bool plays : {true, false}) {
        CAPTURE(plays);
        const auto song = songSession(sentSong(Where::Sent));
        const auto open = edited(song, [&](model::EditTxn& t) {
            const Id track = *song.routes.find(lastSend(song))->from.track;
            model::Route in;
            in.from.midiDevice = "key";
            in.to.track = track;
            in.midi = model::MidiRouting{};
            const Id input = t.create(in);
            t.modify<model::Track>(track, [&](model::Track& x) {
                x.record.input = input;
                x.record.armed = true;
                x.record.monitor = model::Monitor::On;
            });
        });
        const auto closed = edited(open, [&](model::EditTxn& t) {
            t.modify<model::Route>(lastSend(song), [](model::Route& r) { r.mute = true; });
        });
        for (const auto& options : kExecutors) {
            CAPTURE(nameOf(options));
            std::array<std::vector<float>, 2> heard[2];
            for (const bool mutes : {false, true}) {
                InstancePool pool = makePool();
                MediaCache media;
                const EngineOptions how = withoutDeviceFades(options);
                DummyBackend backend(keyboard(keys, kFrames));
                Engine engine(pool, media, how);
                REQUIRE(
                    engine
                        .start(backend, {.sampleRate = 48000, .blockSize = 64, .midiInputs = true})
                        .ok());
                const auto load = [&](const model::Session& s) {
                    REQUIRE(engine.load(s));
                    REQUIRE(engine.awaitPlan());
                };
                load(open);
                if (plays) engine.play();
                runCycles(engine, backend, how, 750, 64);
                load(mutes ? closed : open);
                runCycles(engine, backend, how, 750, 64);
                load(open);
                runCycles(engine, backend, how, 750, 64);
                for (std::size_t side = 0; side < 2; ++side)
                    heard[mutes][side] = backend.capture().channels[side];
            }
            for (std::size_t side = 0; side < 2; ++side) {
                CAPTURE(side);
                const auto from = 2 * 48000 + 12000;
                CHECK(std::equal(heard[0][side].begin() + from, heard[0][side].end(),
                                 heard[1][side].begin() + from, heard[1][side].end()));
                CHECK(
                    (side == 0 || heard[0][side][60000] != heard[1][side][60000]));  // it was muted
            }
        }
    }
}

TEST_CASE("a muted send that moved a pedal in an earlier run leaves it down in the next" *
          doctest::description("rt")) {
    // Two tracks hold the pedal of one instrument. The first run ends where both have it down;
    // the first track's is muted then.
    using Kind = midi::ControlKind;
    for (const double rate : {1.0, 1.25})
        for (const bool stops : {true, false}) {
            CAPTURE(rate);
            CAPTURE(stops);
            const Song song{.notes = {{0, 3000, 0, 60, 100, 0}},
                            .controls = {{100, Kind::CC, 0, 64, 127}, {3840, Kind::CC, 0, 64, 0}},
                            .rate = rate,
                            .where = Where::Sent};
            const auto first = songSession(song);
            const Id send = lastSend(first);
            const auto open =
                beside(first, {{50, Kind::CC, 0, 64, 90}, {7680, Kind::CC, 0, 64, 0}}, true);
            const auto closed = edited(open, [&](model::EditTxn& t) {
                t.modify<model::Route>(send, [](model::Route& r) { r.mute = true; });
            });
            const auto want = rendered(closed, 0, 3);
            for (const auto& options : kExecutors) {
                CAPTURE(nameOf(options));
                Playing live(open, options, 64, 6 * 48000);
                live.engine.play();
                live.run(48000);
                if (stops) live.engine.pause();
                live.engine.seek(0);
                live.run(9600);
                live.load(closed);
                if (stops)
                    live.engine.play();
                else
                    live.engine.seek(0);
                live.run(3 * 48000);
                live.heard(live.began(), want, 110000);
            }
        }
}

TEST_CASE("a muted send puts nothing back that another track holds" * doctest::description("rt")) {
    // Its track plays a clip with the pedal down, unheard, and stops it or goes back to its items,
    // while another holds the pedal of the same instrument.
    using Kind = midi::ControlKind;
    const Song song{.controls = {}, .where = Where::Sent};
    const auto plain = songSession(song);
    const Id send = lastSend(plain), track = *plain.routes.find(send)->from.track;
    const auto other = beside(plain, {{50, Kind::CC, 0, 64, 90}, {60, Kind::CC, 0, 1, 40}}, true);
    Id clip;
    const auto session = edited(other, [&](model::EditTxn& t) {
        t.modify<model::Route>(send, [](model::Route& r) { r.mute = true; });
        model::MidiSource source;
        source.sequence.ppq = 960;
        source.sequence.length = 4 * 960;
        source.sequence.notes = {{0, 3000, 0, 60, 100, 0}};
        source.sequence.controls = {{10, Kind::CC, 0, 64, 127}, {10, Kind::CC, 0, 1, 90}};
        model::Take take;
        take.source = t.create(source);
        model::Clip made;
        made.scene = t.create(model::Scene{"A", "", 0});
        made.track = track;
        made.length = 4;
        made.kind = model::ClipKind::Midi;
        made.takes = {t.create(take)};
        made.activeTake = made.takes.front();
        clip = t.create(made);
    });
    const auto want = rendered(session, 0, 3);  // the other track alone
    REQUIRE(want.audio.channels[1][48000] != want.audio.channels[1][10]);
    for (const auto action : {LaunchLogEntry::Action::Stop, LaunchLogEntry::Action::Arrangement})
        for (const auto& options : kExecutors) {
            CAPTURE(int(action));
            CAPTURE(nameOf(options));
            Playing live(session, options, 64, 4 * 48000);
            LaunchRequest request{.track = track, .clip = clip};
            REQUIRE(live.engine.launch({&request, 1}, model::LaunchQuantize::None));
            live.engine.play();
            live.run(24000);
            request = {.track = track, .action = action};
            REQUIRE(live.engine.launch({&request, 1}, model::LaunchQuantize::None));
            live.run(2 * 48000);
            live.engine.service();
            CHECK(live.engine.launchLog().size() == 2);
            live.heard(live.began(), want, 2 * 48000);
        }
}
