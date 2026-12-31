// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Someone plays through the project while the transport stops, starts and
// seeks. What their input goes through is not reset: their notes and the tails
// of their effects go on as if the transport had not moved, and the song's
// notes end as notes do. What is recorded of the playback starts afresh
// (docs/specs/realtime.md). Racks: test_realtime_played_racks.cpp.
#include <doctest/doctest.h>
#include <supple/engine/realtime.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "midi/player_controls.h"
#include "realtime/played_support.h"

namespace {

Id instanceOf(const model::Session& s, std::string_view plugin) {
    for (const auto& e : s.fx)
        if (e.value->plugin.id == plugin) return e.id;
    return {};
}

// `session` with the instrument of its track "Keys" on a channel of its own,
// which that track plays by a MIDI send.
model::Session sentOn(const model::Session& session) {
    model::EditTxn t(session, session.version + 1);
    const Id synth = engine_fixture::addChannel(t);
    for (const auto& e : session.tracks) {
        if (e.value->name != "Keys") continue;
        t.modify<model::Track>(synth, [&](model::Track& x) { x.chain = e.value->chain; });
        t.modify<model::Track>(e.id, [](model::Track& x) { x.chain.clear(); });
        model::Route send;
        send.from.track = e.id;
        send.to.track = synth;
        send.midi = model::MidiRouting{};
        t.create(send);
    }
    return t.commit().value();
}

// What the note target of the track "Keys" was sent in the latest block.
std::vector<std::array<int, 3>> controllersSent(Engine& engine) {
    std::vector<std::array<int, 3>> out;
    for (const auto& node : EngineTestAccess::livePlan(engine).nodes) {
        if (node.noteTarget < 0) continue;
        for (const auto& e : node.chain[std::size_t(node.noteTarget)].blockEvents)
            if (e.kind == host::Event::Kind::Midi) out.push_back({e.midi[0], e.midi[1], e.midi[2]});
    }
    return out;
}

// A held note of the song's with a pedal, a volume, an expression, a bend and a pressure just after
// its start.
model::Session controlledSession() {
    const model::Session held =
        heldNoteSession(true, model::Monitor::On, "com.suppleaudio.test.sine");
    model::EditTxn t(held, held.version + 1);
    for (const auto& e : held.midi)
        t.modify<model::MidiSource>(e.id, [](model::MidiSource& m) {
            m.sequence.controls = {{10, midi::ControlKind::CC, 0, 64, 127},
                                   {10, midi::ControlKind::CC, 0, 7, 90},  // a volume stays
                                   {10, midi::ControlKind::CC, 0, 11, 40},
                                   {20, midi::ControlKind::PitchBend, 0, 0, 2000},
                                   {20, midi::ControlKind::ChannelPressure, 0, 0, 99}};
        });
    return t.commit().value();
}

// Where the note target of the track "Keys" is left by what it is sent up to `frame`: the last
// value of each controller, by status byte and number, and how many onsets there were.
struct Left {
    std::map<std::array<int, 2>, int> controllers;
    int onsets = 0;
};
Left leftBy(Player& p, std::int64_t frame) {
    Left out;
    while (p.at() < frame) {
        p.runTo(p.at() + kBlock);
        for (const auto& [status, data1, data2] : controllersSent(p.engine)) {
            const int kind = status & 0xf0;
            const bool numbered = kind == 0xb0;
            out.controllers[{status, numbered ? data1 : 0}] = kind == 0xe0 ? (data2 << 7 | data1)
                                                              : numbered   ? data2
                                                                           : data1;
        }
        for (const auto& node : EngineTestAccess::livePlan(p.engine).nodes)
            if (node.noteTarget >= 0)
                for (const auto& e : node.chain[std::size_t(node.noteTarget)].blockEvents)
                    out.onsets += e.kind == host::Event::Kind::NoteOn;
    }
    return out;
}

// `session` with the send of sentOn() muted or not.
model::Session sendMuted(const model::Session& session, bool muted) {
    model::EditTxn t(session, session.version + 1);
    for (const auto& e : session.routes)
        if (e.value->from.track) t.modify<model::Route>(e.id, [&](auto& r) { r.mute = muted; });
    return t.commit().value();
}

// `session` with 64 frames of latency at the end of the track's chain.
model::Session latent(const model::Session& session, std::string_view track) {
    model::EditTxn t(session, session.version + 1);
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.gain";
    fx.patch = json::parse(R"({"schema": "supple.test-gain-patch/1.0",
                               "params": {"latency": "short"}})")
                   .value();
    const Id late = t.create(fx);
    for (const auto& e : session.tracks)
        if (e.value->name == track)
            t.modify<model::Track>(e.id, [&](model::Track& x) { x.chain.push_back(late); });
    return t.commit().value();
}

}  // namespace

TEST_CASE("played: notes and an effect's tail go on through every move of the transport" *
          doctest::description("rt")) {
    // Bit for bit what a transport that never moves plays: a short note whose
    // echo comes a second later, and one that is held over all of it. The
    // echo's own note in the song lies before where it plays.
    const std::int64_t kFrames = 72000;
    const auto session = echoSession(true, model::Monitor::On);
    for (const EngineOptions& options : kExecutors)
        for (const bool edits : {false, true}) {
            INFO("anticipative " << options.anticipative << ", edits " << edits);
            std::array<std::vector<float>, 2> heard;
            for (const bool moves : {true, false}) {
                Player p{kFrames,
                         options,
                         {{2000, 0x90, 60, 100},
                          {8000, 0x80, 60, 0},
                          {10000, 0x90, 67, 80},
                          {60000, 0x80, 67, 0}}};
                p.engine.seek(4.0);
                p.load(session);
                const auto then = [&](std::int64_t frame, const std::function<void()>& move) {
                    p.runTo(frame);
                    if (moves) move();
                    if (!edits) return;
                    // The plan changes before the renderer has placed the move.
                    REQUIRE(p.engine.load(edited(session)));
                    p.runTo(p.at() + 2 * kBlock);
                    p.load(session);
                };
                then(1000, [&] { p.engine.play(); });
                then(5000, [&] { p.engine.seek(5.0); });  // while the first note is held
                then(14000, [&] { p.engine.pause(); });
                then(20000, [&] { p.engine.play(); });
                then(30000, [&] { p.engine.setLoop(5.0, 5.2, true); });
                then(52000, [&] {  // in the echo; a stop is a pause and a seek
                    p.engine.pause();
                    p.engine.seek(4.0);
                });
                then(54000, [&] { p.engine.seek(6.0); });
                then(55000, [&] { p.engine.play(); });
                heard[moves] = p.finish();
            }
            CHECK(engine_fixture::peakOf(heard[0], 50100, 56000) > 0.1);
            CHECK(engine_fixture::peakOf(heard[0], 62000, 72000) > 0.1);  // the held one's echo
            CHECK(heard[0] == heard[1]);
        }
}

TEST_CASE("played: the song's note ends where the transport stops or seeks, the player's goes on" *
          doctest::description("rt")) {
    // Also where the track's notes play the instrument of another.
    const std::int64_t kFrames = 40000;
    const auto song = heldNoteSession(true, model::Monitor::On, "com.suppleaudio.test.sine");
    for (const EngineOptions& options : kExecutors)
        for (const bool stops : {true, false})
            for (const bool sent : {false, true}) {
                INFO("anticipative " << options.anticipative << ", stops " << stops << ", sent "
                                     << sent);
                std::array<std::vector<float>, 2> heard;
                std::int64_t cut = 0;
                for (const bool sings : {true, false}) {
                    Player p{kFrames, options, {{12000, 0x90, 67, 100}}};
                    const auto session = sings ? song : keyboardSession();
                    p.load(sent ? sentOn(session) : session);
                    p.engine.play();
                    p.runTo(20000);
                    cut = p.at();
                    if (stops)
                        p.engine.pause();
                    else
                        p.engine.seek(5.0);  // past its end
                    heard[sings] = p.finish();
                }
                const auto between = [&](const std::vector<float>& x, std::int64_t from,
                                         std::int64_t to) {
                    return std::vector<float>(x.begin() + from, x.begin() + to);
                };
                CHECK(between(heard[1], 13000, cut) != between(heard[0], 13000, cut));
                CHECK(between(heard[1], cut + 2 * kBlock, kFrames) ==
                      between(heard[0], cut + 2 * kBlock, kFrames));
                CHECK(engine_fixture::peakOf(heard[0], std::size_t(cut) + 1000, kFrames) > 0.1);
            }
}

TEST_CASE("played: a cut puts the song's pedal, bend and pressure back where the player has them" *
          doctest::description("rt")) {
    const model::Session session = controlledSession();
    using Sent = std::vector<std::array<int, 3>>;
    for (const EngineOptions& options : kExecutors)
        for (const bool pedal : {false, true}) {
            INFO("anticipative " << options.anticipative << ", pedal " << pedal);
            std::vector<std::array<int, 4>> keys = {{12000, 0x90, 67, 100}};
            if (pedal) keys.insert(keys.begin(), {200, 0xb0, 64, 100});  // held by the player
            Player p{40000, options, keys};
            p.load(session);
            p.runTo(1000);
            p.engine.play();
            p.runTo(20000);
            CHECK(controllersSent(p.engine).empty());
            p.engine.seek(0);  // where the song has not moved them yet
            p.rig.backend.run(1);
            CHECK(controllersSent(p.engine) ==
                  Sent{{0xb0, 11, 127}, {0xb0, 64, pedal ? 100 : 0}, {0xd0, 0, 0}, {0xe0, 0, 64}});
            p.engine.pause();  // the song has moved none since
            p.rig.backend.run(1);
            CHECK(controllersSent(p.engine).empty());
        }
}

TEST_CASE("played: a cut puts the song's controllers back on a synth played by a send" *
          doctest::description("rt")) {
    // Also where its take has an instrument of its own, and those that still wait in the send,
    // behind the latency of the sending strip. A send that is muted by then has let go of them
    // already, the player's too.
    enum class Way { Plain, Muted, OwnInstrument };
    using Controllers = std::map<std::array<int, 2>, int>;
    const model::Session base = sentOn(controlledSession());
    for (const EngineOptions& options : kExecutors)
        for (const Way way : {Way::Plain, Way::Muted, Way::OwnInstrument})
            for (const bool late : {false, true})
                for (const bool stops : {false, true})
                    for (const bool pedal : {false, true}) {
                        INFO("anticipative " << options.anticipative << ", way " << int(way)
                                             << ", late " << late << ", stops " << stops
                                             << ", pedal " << pedal);
                        model::EditTxn t(base, base.version + 1);
                        for (const auto& e : base.midi)
                            t.modify<model::MidiSource>(e.id, [](model::MidiSource& m) {
                                for (int tick = 30; tick < 8 * 960; ++tick)  // 25 frames apart
                                    m.sequence.controls.push_back(
                                        {tick, midi::ControlKind::CC, 0, 1, 1 + tick % 100});
                            });
                        for (const auto& e : base.items)  // a second of nothing before it
                            t.modify<model::Item>(e.id, [](model::Item& i) { i.position = 2.0; });
                        if (way == Way::OwnInstrument)
                            for (const auto& e : base.takes) {
                                const Id own =
                                    t.create(engine_fixture::fxOf("com.suppleaudio.test.sine"));
                                t.modify<model::Take>(
                                    e.id, [&](model::Take& take) { take.chain = {own}; });
                            }
                        model::Session session = t.commit().value();
                        if (late) session = latent(session, "Keys");
                        std::vector<std::array<int, 4>> keys = {{12000, 0x90, 67, 100}};
                        if (pedal) keys.insert(keys.begin(), {200, 0xb0, 64, 100});
                        Player p{40000, options, keys};
                        p.engine.seek(1.0);
                        p.load(session);
                        p.runTo(1000);
                        p.engine.play();
                        p.runTo(20000);
                        Controllers left;
                        if (way == Way::Muted) {
                            p.load(sendMuted(session, true));
                            left = leftBy(p, 21000).controllers;
                        }
                        if (stops)
                            p.engine.pause();
                        else
                            p.engine.seek(0);
                        const Controllers later = leftBy(p, 24000).controllers;
                        if (way == Way::Muted)
                            CHECK(later.empty());
                        else
                            left = later;
                        const int held = pedal && way != Way::Muted ? 100 : 0;
                        CHECK(left == Controllers{{{0xb0, 1}, 0},
                                                  {{0xb0, 11}, 127},
                                                  {{0xb0, 64}, held},
                                                  {{0xd0, 0}, 0},
                                                  {{0xe0, 0}, 8192}});
                    }
}

TEST_CASE("played: a pedal that is down as its keyboard is taken away comes up" *
          doctest::description("rt")) {
    // Nobody hears it come up. No key is down with it, on the track or on one that it sends to.
    // With what is rendered ahead, a cut comes before the edit is heard.
    enum class Then { PlaysOn, Stops, Jumps };
    using Controllers = std::map<std::array<int, 2>, int>;
    const model::Session base =
        heldNoteSession(true, model::Monitor::On, "com.suppleaudio.test.sine");
    for (const EngineOptions& options : kExecutors)
        for (const bool sent : {false, true})
            for (const Then then : {Then::PlaysOn, Then::Stops, Then::Jumps}) {
                INFO("anticipative " << options.anticipative << ", sent " << sent << ", then "
                                     << int(then));
                const model::Session session = sent ? sentOn(base) : base;
                Player p{40000, options, {{250, 0xb0, 64, 100}, {32000, 0xb0, 64, 0}}};
                p.load(session);
                p.engine.play();
                CHECK(leftBy(p, 6400).controllers == Controllers{{{0xb0, 64}, 100}});
                model::EditTxn t(session, session.version + 1);
                for (const auto& e : session.routes)
                    if (e.value->from.midiDevice)
                        t.modify<model::Route>(e.id,
                                               [](model::Route& r) { r.midi->fromChannel = 2; });
                p.load(t.commit().value());
                Controllers left = leftBy(p, 6720).controllers;
                if (then == Then::Stops) p.engine.pause();
                if (then == Then::Jumps) p.engine.seek(0);
                left.merge(leftBy(p, 30000).controllers);
                CHECK(left == Controllers{{{0xb0, 64}, 0}});
                CHECK(leftBy(p, 36000).controllers.empty());
            }
}

TEST_CASE("played: what the song has let go of before a start stays where the player has it" *
          doctest::description("rt")) {
    // Every take under a pedal ends with letting go of it. Somebody plays along with a pedal, a
    // wheel and a bend of their own: on the song's track, on the track that it sends to, or
    // through its send. A start behind that finds them where they were, also at a loop's wraps
    // and where the clip launcher plays the same.
    enum class Way { Track, Through, Target };
    using Controllers = std::map<std::array<int, 2>, int>;
    const model::Session controlled = controlledSession();
    model::EditTxn u(controlled, controlled.version + 1);
    for (const auto& e : controlled.midi)
        u.modify<model::MidiSource>(e.id, [](model::MidiSource& m) {
            using enum midi::ControlKind;
            m.sequence.notes = {{0, 100, 0, 60, 100, 0}};
            m.sequence.controls = {{10, CC, 0, 64, 127},        {10, CC, 0, 1, 90},
                                   {10, PitchBend, 0, 0, 2000}, {800, CC, 0, 64, 0},
                                   {800, CC, 0, 1, 0},          {800, PitchBend, 0, 0, 0}};
        });
    const model::Session base = u.commit().value();
    // The same as a clip that goes round every second.
    model::EditTxn v(base, base.version + 1);
    model::Clip made;
    made.scene = v.create(model::Scene{"A", "", 0});
    made.length = 2;
    made.kind = model::ClipKind::Midi;
    for (const auto& e : base.items) {
        made.track = e.value->track;
        made.takes = e.value->takes;
        made.activeTake = e.value->activeTake;
        v.remove<model::Item>(e.id);
    }
    const Id clip = v.create(made);
    const model::Session launched = v.commit().value();
    const Controllers players{{{0xb0, 1}, 32}, {{0xb0, 64}, 100}, {{0xe0, 0}, 80 << 7 | 5}};
    const Controllers rests{{{0xb0, 1}, 0}, {{0xb0, 64}, 0}, {{0xe0, 0}, 8192}};
    for (const EngineOptions& options : kExecutors)
        for (const Way way : {Way::Track, Way::Through, Way::Target})
            for (const double rate : {1.0, 1.25})
                for (const int what : {0, 1, 2}) {
                    const bool plays = what > 0, launches = what == 2;
                    INFO("anticipative " << options.anticipative << ", way " << int(way)
                                         << ", rate " << rate << ", what " << what);
                    const model::Session& from = launches ? launched : base;
                    model::Session session = way == Way::Track ? from : sentOn(from);
                    model::EditTxn t(session, session.version + 1);
                    auto project = t.project();
                    project.playrate = {rate, false};
                    t.setProject(project);
                    if (way == Way::Target) {  // the keyboard at the synth instead
                        model::RecordSettings keys;
                        Id synth;
                        for (const auto& e : session.tracks)
                            if (e.value->name == "Keys") {
                                keys = e.value->record;
                                t.modify<model::Track>(e.id, [](auto& x) { x.record = {}; });
                            } else if (e.value->chain.size()) {
                                synth = e.id;
                            }
                        t.modify<model::Track>(synth, [&](auto& x) { x.record = keys; });
                        t.modify<model::Route>(*keys.input, [&](auto& r) { r.to.track = synth; });
                    }
                    session = t.commit().value();
                    std::vector<std::array<int, 4>> keys;
                    if (plays)
                        keys = {{200, 0xb0, 64, 100}, {200, 0xb0, 1, 32}, {200, 0xe0, 5, 80}};
                    Player p{90000, options, keys};
                    p.engine.seek(1.0);
                    p.load(session);
                    Controllers now = plays ? Controllers{} : rests;
                    const auto playedTo = [&](std::int64_t frame) {
                        for (const auto& [which, value] : leftBy(p, frame).controllers)
                            now[which] = value;
                        return now;
                    };
                    const Controllers& stays = plays ? players : rests;
                    CHECK(playedTo(1000) == stays);
                    if (launches) {
                        LaunchRequest request;
                        request.track = made.track;
                        request.clip = clip;
                        REQUIRE(p.engine.launch({&request, 1}, model::LaunchQuantize::None));
                        p.engine.play();
                        CHECK(playedTo(34000) == rests);  // in its first pass
                        p.engine.seek(2.8);
                        CHECK(playedTo(40000) == stays);
                        p.engine.pause();
                        CHECK(playedTo(44000) == stays);
                        p.engine.stop();
                        continue;
                    }
                    p.engine.play();
                    CHECK(playedTo(12000) == stays);
                    p.engine.seek(2.0);
                    CHECK(playedTo(24000) == stays);
                    p.engine.setLoop(1.0, 1.1, true);
                    p.engine.seek(1.0);
                    CHECK(playedTo(48000) == stays);
                    // What the song itself lets go of as it plays is let go of.
                    p.engine.setLoop(1.0, 1.1, false);
                    p.engine.seek(0.2);
                    CHECK(playedTo(80000) == rests);
                    p.engine.pause();
                    CHECK(playedTo(90000) == stays);
                    CHECK(p.engine.processErrors() == 0);
                    p.engine.stop();
                }
}

TEST_CASE("played: a pedal that is down where its send is muted comes up at the synth" *
          doctest::description("rt")) {
    // The player's or the song's. What happens under the mute stays there.
    using Controllers = std::map<std::array<int, 2>, int>;
    const model::Session base = sentOn(controlledSession());
    for (const EngineOptions& options : kExecutors)
        for (const bool song : {false, true}) {
            INFO("anticipative " << options.anticipative << ", song " << song);
            model::EditTxn t(base, base.version + 1);
            using midi::ControlKind;
            for (const auto& e : base.midi)
                t.modify<model::MidiSource>(e.id, [&](model::MidiSource& m) {
                    m.sequence.controls.clear();
                    if (song)  // 25 frames a tick
                        m.sequence.controls = {{10, ControlKind::CC, 0, 64, 100},
                                               {480, ControlKind::CC, 0, 1, 50},
                                               {480, ControlKind::CC, 0, 11, 127},
                                               {480, ControlKind::CC, 0, 64, 0}};
                });
            const model::Session session = t.commit().value();
            std::vector<std::array<int, 4>> keys;
            if (!song)
                keys = {{250, 0xb0, 64, 100},
                        {12000, 0xb0, 1, 50},
                        {12000, 0xb0, 11, 127},
                        {12000, 0xb0, 64, 0}};
            Player p{40000, options, keys};
            p.load(session);
            p.engine.play();
            CHECK(leftBy(p, 6400).controllers == Controllers{{{0xb0, 64}, 100}});
            p.load(sendMuted(session, true));
            CHECK(leftBy(p, 7680).controllers == Controllers{{{0xb0, 64}, 0}});
            CHECK(leftBy(p, 16000).controllers.empty());
        }
}

TEST_CASE("played: a send muted while the song stands lets go of the pedal the song had down too" *
          doctest::description("rt")) {
    // The song holds its own pedal at the synth until it stops. What the player holds there then is
    // the player's alone.
    using Controllers = std::map<std::array<int, 2>, int>;
    const model::Session base = sentOn(controlledSession());
    model::EditTxn t(base, base.version + 1);
    for (const auto& route : base.routes)
        if (route.value->from.track && route.value->to.track)
            for (const auto& e : base.items)
                t.modify<model::Item>(e.id,
                                      [&](model::Item& i) { i.track = *route.value->to.track; });
    const model::Session session = t.commit().value();
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Player p{40000, options, {{20000, 0xb0, 64, 100}}};
        p.load(session);
        p.engine.play();
        CHECK(leftBy(p, 10000).controllers[{0xb0, 64}] == 127);
        p.engine.pause();
        CHECK(leftBy(p, 19000).controllers[{0xb0, 64}] == 0);
        CHECK(leftBy(p, 21000).controllers == Controllers{{{0xb0, 64}, 100}});
        p.load(sendMuted(session, true));
        CHECK(leftBy(p, 23000).controllers == Controllers{{{0xb0, 64}, 0}});
    }
}

TEST_CASE("played: what a cut leaves waiting in a send doesn't reach a strip someone plays" *
          doctest::description("rt")) {
    // From a track that nobody is heard through, whose latency holds back its
    // modulation and its notes.
    const model::Session base = keyboardSession();
    model::EditTxn t(base, base.version + 1);
    model::Track lane;
    lane.name = "Lane";
    lane.parent = kMaster;
    const Id from = t.create(lane);
    t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(from); });
    model::MidiSource src;
    src.sequence.ppq = 960;
    src.sequence.length = 8 * 960;
    for (int tick = 0; tick < 8 * 960; ++tick)  // 25 frames apart
        src.sequence.controls.push_back({tick, midi::ControlKind::CC, 0, 1, 1 + tick % 100});
    for (int tick = 0; tick < 8 * 960; tick += 2)
        src.sequence.notes.push_back({tick, 1, 0, std::uint8_t(40 + tick / 2 % 40), 100, 0});
    model::Take take;
    take.source = t.create(src);
    const Id tk = t.create(take);
    model::Item item;
    item.track = from;
    item.position = 2.0;  // a second of nothing before it
    item.length = 8.0;
    item.takes = {tk};
    item.activeTake = tk;
    t.create(item);
    for (const auto& e : base.tracks) {
        if (e.value->name != "Keys") continue;
        t.modify<model::Track>(e.id, [](model::Track& x) {
            x.record.armed = true;
            x.record.monitor = model::Monitor::On;
        });
        model::Route send;
        send.from.track = from;
        send.to.track = e.id;
        send.midi = model::MidiRouting{};
        t.create(send);
    }
    const model::Session session = latent(t.commit().value(), "Lane");
    for (const EngineOptions& options : kExecutors)
        for (const bool stops : {false, true}) {
            INFO("anticipative " << options.anticipative << ", stops " << stops);
            Player p{40000, options, {}};
            p.engine.seek(1.0);
            p.load(session);
            p.engine.play();
            p.runTo(20000);
            CHECK(leftBy(p, p.at() + 640).onsets > 0);
            if (stops)
                p.engine.pause();
            else
                p.engine.seek(0);
            const auto left = leftBy(p, 24000);
            CHECK(left.controllers == std::map<std::array<int, 2>, int>{{{0xb0, 1}, 0}});
            CHECK(left.onsets == 0);
        }
}

TEST_CASE("played: the song's controllers at the place it jumps to come after the player's" *
          doctest::description("rt")) {
    const model::Session session = controlledSession();
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Player p{40000, options, {{200, 0xb0, 64, 100}, {12000, 0x90, 67, 100}}};
        p.load(session);
        p.runTo(1000);
        p.engine.play();
        p.runTo(20000);
        p.engine.seek(1.0);
        std::vector<std::array<int, 3>> sent;
        while (p.at() < 30000) {
            p.runTo(p.at() + kBlock);
            for (const auto& m : controllersSent(p.engine)) sent.push_back(m);
        }
        const auto place = [&](const std::array<int, 3>& m) {
            return std::find(sent.begin(), sent.end(), m) - sent.begin();
        };
        const auto end = static_cast<std::ptrdiff_t>(sent.size());
        constexpr int bend = 8192 + 2000;
        CHECK(place({0xb0, 64, 100}) < place({0xb0, 64, 127}));
        CHECK(place({0xb0, 11, 127}) < place({0xb0, 11, 40}));
        CHECK(place({0xd0, 0, 0}) < place({0xd0, 99, 0}));
        CHECK(place({0xe0, 0, 64}) < place({0xe0, bend & 127, bend >> 7}));
        CHECK(place({0xb0, 64, 127}) < end);
        CHECK(place({0xe0, bend & 127, bend >> 7}) < end);
        CHECK(place({0xb0, 7, 90}) < end);
    }
}

TEST_CASE(
    "played: where a loop goes round, a pedal the song leaves down goes to the player's foot" *
    doctest::description("rt")) {
    const model::Session session = controlledSession();
    for (const EngineOptions& options : kExecutors)
        for (const bool pedal : {false, true}) {
            INFO("anticipative " << options.anticipative << ", pedal " << pedal);
            std::vector<std::array<int, 4>> keys = {{12000, 0x90, 67, 100}};
            if (pedal) keys.insert(keys.begin(), {200, 0xb0, 64, 100});
            Player p{40000, options, keys};
            p.load(session);
            p.engine.setLoop(0, 0.5, true);
            p.runTo(1000);
            p.engine.play();
            p.runTo(20000);
            std::vector<int> sent;
            while (p.at() < 38000) {
                p.runTo(p.at() + kBlock);
                for (const auto& m : controllersSent(p.engine))
                    if (m[0] == 0xb0 && m[1] == 64) sent.push_back(m[2]);
            }
            CHECK(sent == std::vector<int>{pedal ? 100 : 0, 127});
        }
}

TEST_CASE("played: a second stop ends what still rings, without a step" *
          doctest::description("rt")) {
    const std::int64_t kFrames = 72000;
    const auto session = echoSession(true, model::Monitor::On);
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Player p{kFrames, options, {{2000, 0x90, 36, 127}, {14000, 0x80, 36, 0}}};
        p.engine.seek(4.0);
        p.load(session);
        p.engine.play();
        p.runTo(30000);
        p.engine.pause();
        p.runTo(52000);  // in the echo
        const auto& out = p.rig.backend.capture().channels[0];
        const auto sounds = [&] { return std::fabs(out[std::size_t(p.at() - 1)]) >= 0.1f; };
        while (!sounds() && p.at() < 60000) p.rig.backend.run(1);
        REQUIRE(sounds());
        const std::int64_t again = p.at();
        p.engine.pause();
        const auto heard = p.finish();
        CHECK(largestStep(heard, again - 100, kFrames) < 0.01);
        CHECK(engine_fixture::peakOf(heard, std::size_t(again) + 480, kFrames) == 0);
    }
}

TEST_CASE("played: a recording of the playback starts afresh, nothing else resets a strip" *
          doctest::description("rt")) {
    engine_fixture::ProcessTempDir dir("supple-played-", true);
    const auto session = echoSession(true, model::Monitor::On);
    const std::array ids{instanceOf(session, "com.suppleaudio.test.sine"),
                         instanceOf(session, "com.suppleaudio.test.edge")};
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Player p{90000, options, {{2000, 0x90, 36, 127}, {14000, 0x80, 36, 0}}};
        p.load(session);
        p.runTo(1000);
        const auto resets = [&] {
            std::uint32_t n = 0;
            for (const Id& id : ids) n += p.rig.pool.find(id)->resets();
            return n;
        };
        const auto before = resets();
        p.engine.play();
        p.runTo(20000);
        p.engine.seek(1.0);
        p.runTo(30000);
        p.engine.pause();
        p.runTo(40000);
        CHECK(resets() == before);
        // The master's output is recorded: it equals the render from here.
        RecordTarget master;
        master.track = kMaster;
        master.output = true;
        master.file = dir.path / (options.anticipative ? "ahead.wav" : "callback.wav");
        const model::Session armed = [&] {
            model::EditTxn t(session, session.version + 1);
            t.modify<model::Track>(kMaster, [](model::Track& m) { m.record.armed = true; });
            return t.commit().value();
        }();
        p.load(armed);
        p.runTo(42000);
        CHECK(resets() == before);
        REQUIRE(p.engine.startRecording({master}));
        p.engine.play();
        p.runTo(50000);
        CHECK(resets() == before + 2);
        p.runTo(60000);
        CHECK(resets() == before + 2);  // at its start, once
        p.engine.seek(1.0);             // and wherever it goes on from
        p.runTo(70000);
        CHECK(resets() == before + 4);
        p.engine.pause();
        p.runTo(75000);
        CHECK(resets() == before + 4);
        CHECK(p.engine.stopRecording());
        p.finish();
    }
}

TEST_CASE("played: a strip's controllers, the song's told from the player's") {
    using supple::engine::detail::PlayerControls;
    using Message = std::array<int, 3>;
    PlayerControls controls;
    const auto back = [&] {
        std::vector<Message> out;
        out.reserve(16 * 11);  // before the audio thread's code fills it
        controls.putBack([&](std::uint8_t a, std::uint8_t b, std::uint8_t c, bool) {
            out.push_back({a, b, c});
        });
        return out;
    };
    const auto played = [&](std::uint8_t a, std::uint8_t b, std::uint8_t c) {
        controls.played({a, b, c});
    };
    const auto sung = [&](std::uint8_t a, std::uint8_t b, std::uint8_t c) {
        controls.sung({a, b, c});
    };
    CHECK(back().empty());
    played(0xb2, 64, 90);
    CHECK(back().empty());  // the player's own
    sung(0xb2, 64, 127);
    sung(0xb2, 74, 1);  // no controller that rests
    sung(0xe5, 3, 9);
    CHECK(back() == std::vector<Message>{{0xb2, 64, 90}, {0xe5, 0, 64}});
    CHECK(back().empty());
    sung(0xb0, 1, 50);
    played(0xb0, 1, 60);  // the player took it over
    CHECK(back().empty());
    // The song resets a channel's controllers: the player's pedal is down still.
    sung(0xb2, 121, 0);
    const auto all = back();
    CHECK(std::find(all.begin(), all.end(), Message{0xb2, 64, 90}) != all.end());
    sung(0xb2, 64, 0);
    played(0xb2, 121, 0);  // and so does the player
    CHECK(back().empty());
    sung(0xb2, 64, 5);
    CHECK(back() == std::vector<Message>{{0xb2, 64, 0}});
    sung(0xb2, 64, 5);
    controls.forget();
    CHECK(back().empty());
    // A pedal that was down when the device was last heard may be up since: it is let go of.
    PlayerControls::Marks let{};
    controls.hear(true, let);
    played(0xb2, 64, 90);
    controls.hear(true, let);
    CHECK(let == PlayerControls::Marks{});
    CHECK(back().empty());
    controls.hear(false, let);
    PlayerControls::Marks down{};
    const std::uint8_t wheel[3] = {0xb0, 1, 60}, pedal[3] = {0xb2, 64, 90};
    supple::engine::detail::RestingControllers::note(down, wheel);
    supple::engine::detail::RestingControllers::note(down, pedal);
    CHECK(let == down);
    CHECK(back() == std::vector<Message>{{0xb0, 1, 0}, {0xb2, 64, 0}});
    controls.hear(true, let);
    CHECK(let == down);
    CHECK(back().empty());
    // What puts one back on its way through a send: to where the player has it, where the song has
    // moved it. Another track may move it at the same frame, and it is still the song's then.
    std::uint8_t up[3] = {0xb2, 64, 0};
    CHECK_FALSE(controls.back(up));
    played(0xb2, 64, 90);
    sung(0xb2, 64, 127);
    CHECK(controls.back(up));
    CHECK(int(up[2]) == 90);
    CHECK(back() == std::vector<Message>{{0xb2, 64, 90}});
    // A sending track's player who isn't heard any more takes along what came from there.
    PlayerControls::Marks there{};
    supple::engine::detail::RestingControllers::note(there, up);
    played(0xb2, 1, 30);
    controls.leave(there);
    CHECK(there == PlayerControls::Marks{});
    CHECK(back() == std::vector<Message>{{0xb2, 64, 0}});
    // A rack's Notes module hears every channel as one.
    controls = PlayerControls(true);
    played(0xb2, 64, 90);
    sung(0xb5, 64, 1);
    sung(0xb5, 121, 0);
    const auto omni = back();
    CHECK(std::find(omni.begin(), omni.end(), Message{0xb0, 64, 90}) != omni.end());
    CHECK(omni.size() == all.size());
}

TEST_CASE("played: what starts anew where the song goes on isn't heard until then" *
          doctest::description("rt")) {
    // A generator that begins a note every 9600 frames plays into an instrument that somebody plays
    // and into a device. Nobody is heard through its own strip, so it starts anew where the song
    // goes on. With rendering ahead that waits for the renderer, longer here than the generator for
    // its next note, which would be heard once more than where nothing waits.
    const model::Session base = keyboardSession();
    model::EditTxn t(base, base.version + 1);
    const Id made = engine_fixture::addChannel(t);
    engine_fixture::addFx(t, made, engine_fixture::fxOf("com.suppleaudio.test.note-gen"));
    for (const auto& e : base.fx)
        t.modify<model::FxInstance>(
            e.id, [](model::FxInstance& fx) { fx.plugin.id = "com.suppleaudio.test.midi-state"; });
    for (const auto& e : base.tracks) {
        if (e.value->name != "Keys") continue;
        model::Route send;
        send.from.track = made;
        send.midi = model::MidiRouting{};
        send.to.track = e.id;
        t.create(send);
        send.to = {};
        send.to.midiDevice = "Synth";
        t.create(send);
    }
    const model::Session session = t.commit().value();
    for (EngineOptions options : kExecutors)
        for (const int what : {0, 1, 2, 3}) {
            const bool stops = what % 2;
            options.smoothTransport = what < 2;  // or everything starts anew
            INFO("anticipative " << options.anticipative << ", stops " << stops << ", smooth "
                                 << options.smoothTransport);
            DummyBackend::Options device = keyboard({}, 96000);
            device.midiOutputPorts = {"Synth"};
            // The renderer asks it until the engine is gone.
            struct Between {
                DummyBackend* device = nullptr;
                std::atomic<bool> armed{false};
                std::atomic<bool> done{false};
            } between;
            using PassStep = EngineTestAccess::PassStep;
            const auto listen = [&between](Engine& engine) {
                EngineTestAccess::whileItMoves(
                    engine,
                    [](void* context, PassStep at) {
                        auto& b = *static_cast<Between*>(context);
                        if (at != PassStep::Placed || !b.armed.load() || b.done.load()) return;
                        b.device->run(9600 / kBlock + 5);
                        b.done.store(true);
                        b.done.notify_one();
                    },
                    nullptr, &between);
            };
            engine_fixture::ManualRig rig{
                options,
                {.sampleRate = 48000, .blockSize = kBlock, .midiInputs = true, .midiOutputs = true},
                device,
                listen};
            between.device = &rig.backend;
            REQUIRE(rig.engine.load(session));
            REQUIRE(rig.engine.awaitPlan());
            rig.engine.play();
            rig.backend.run(1);
            runFrames(rig.engine, rig.backend, options, 20000, kBlock);
            between.armed = options.anticipative;
            between.done = !options.anticipative;
            const std::int64_t moved = rig.backend.cycles() * kBlock;
            std::map<const host::Instance*, std::uint32_t> resets;
            for (const host::Instance* in : rig.pool.instances()) resets[in] = in->resets();
            if (stops)
                rig.engine.pause();
            else
                rig.engine.seek(0.25);
            between.done.wait(false);
            runFrames(rig.engine, rig.backend, options, 6400, kBlock);
            int began = 0;
            for (const auto& e : rig.backend.midiCapture())
                began += e.frame >= moved + kBlock && (e.event.bytes[0] & 0xf0) == 0x90;
            const auto& heard = rig.backend.capture().channels[0];
            for (std::int64_t frame = moved + kBlock; frame < rig.backend.cycles() * kBlock;
                 ++frame)
                began += heard[std::size_t(frame)] != 0 && heard[std::size_t(frame) - 1] == 0;
            // In the device and in the instrument.
            CHECK(began == (options.anticipative ? 2 : 0));
            for (const auto& [in, before] : resets) CHECK(in->resets() - before <= 1);
            CHECK(heard[std::size_t(rig.backend.cycles() * kBlock) - 1] == 0);
            CHECK(rig.engine.processErrors() == 0);
            rig.engine.stop();
        }
}

TEST_CASE("played: what is held on a keyboard that is gone is let go of" *
          doctest::description("rt")) {
    // Its device or its connection leaves, or its port is switched off. A learned control doesn't
    // move with that.
    const model::Session session = keyboardSession();
    for (const EngineOptions& options : kExecutors)
        for (const bool off : {false, true})
            for (const bool playing : {false, true}) {
                INFO("anticipative " << options.anticipative << ", switched off " << off
                                     << ", playing " << playing);
                Player p{40000,
                         options,
                         {{200, 0x90, 60, 100}, {200, 0xb0, 64, 127}, {200, 0xe0, 0, 20}}};
                p.load(session);
                if (playing) p.engine.play();
                using Controllers = std::map<std::array<int, 2>, int>;
                CHECK(leftBy(p, 10000).controllers ==
                      Controllers{{{0xb0, 64}, 127}, {{0xe0, 0}, 20 << 7}});
                const auto loudest = [&](std::int64_t from) {
                    const auto& heard = p.rig.backend.capture().channels[0];
                    return *std::max_element(heard.begin() + from, heard.begin() + p.at());
                };
                CHECK(loudest(5000) > 0.01f);
                if (off) {
                    p.engine.setMidiPreferences(
                        {{"Keyboard", json::Value::object({{"enabled", false}})}}, {});
                    p.load(session);
                } else {
                    p.rig.backend.midi().inputGone(0);
                }
                CHECK(leftBy(p, 30000).controllers ==
                      Controllers{{{0xb0, 64}, 0}, {{0xe0, 0}, 8192}});
                p.runTo(40000);
                CHECK(loudest(35000) == 0);
                std::vector<ControlMidiEvent> learned;
                p.engine.takeControlMidi(learned);
                CHECK(learned.size() == 3);
                CHECK(p.engine.processErrors() == 0);
                p.engine.stop();
            }
}

TEST_CASE("played: a key held just before its send is muted sounds once while the song stands" *
          doctest::description("rt")) {
    // Every block of a stopped song begins at the same place, and the mute is within it.
    const model::Session base = sentOn(keyboardSession());
    Id send, keys;
    for (const auto& e : base.routes)
        if (e.value->to.track && e.value->from.track) send = e.id;
    for (const auto& e : base.tracks)
        if (e.value->name == "Keys") keys = e.id;
    for (const Id muted : {send, keys})
        for (const double rate : {1.0, 1.25})
            for (const EngineOptions& options : kExecutors) {
                INFO("anticipative " << options.anticipative << ", muted " << muted.str()
                                     << ", rate " << rate);
                model::EditTxn t(base, base.version + 1);
                auto project = t.project();
                project.playrate = {rate, false};
                t.setProject(project);
                model::Envelope mute;
                mute.target = {muted, "mute"};
                mute.points = {{0, 0, model::PointShape::Square},
                               {2, 1, model::PointShape::Square}};
                t.create(mute);
                Player p{12000, options, {{200, 0x90, 60, 100}, {8000, 0x80, 60, 0}}};
                p.load(t.commit().value());
                p.engine.seek(1.0 - double(kBlock / 2) / 48000);
                CHECK(leftBy(p, 7000).onsets == 1);
                const auto& heard = p.rig.backend.capture().channels[0];
                // It goes on without a break, as a sine does: no block of it is silent.
                float quietest = 1;
                for (std::int64_t at = 2000; at + kBlock <= 7000; at += kBlock)
                    quietest = std::min(
                        quietest, *std::max_element(heard.begin() + at, heard.begin() + at + 200));
                CHECK(quietest > 0.01f);
                CHECK(leftBy(p, 12000).onsets == 0);
                p.engine.stop();
            }
}

TEST_CASE("played: a send behind a long latency brings every key" * doctest::description("rt")) {
    // Room for the most a device can send, at every frame of the delay, would be more than any plan
    // may have.
    model::Session session = sentOn(keyboardSession());
    for (int i = 0; i < 40; ++i) session = latent(session, "Keys");
    std::vector<std::array<int, 4>> keys;
    for (int key = 0; key < 60; ++key) {
        keys.push_back({200 + 8 * key, 0x90, 30 + key, 100});
        keys.push_back({204 + 8 * key, 0x80, 30 + key, 0});
    }
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Player p{12000, options, keys};
        p.load(session);
        CHECK(leftBy(p, 40 * 64).onsets == 0);
        CHECK(leftBy(p, 6000).onsets == 60);
        CHECK(p.engine.processErrors() == 0);
        p.engine.stop();
    }
}
