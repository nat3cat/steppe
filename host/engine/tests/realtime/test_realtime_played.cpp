// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Someone plays through the project while the transport stops, starts and
// seeks. What their input goes through is not reset: their notes and the tails
// of their effects go on as if the transport had not moved, and the song's
// notes end as notes do. A rack starts afresh, without a step. What is recorded
// of the playback starts afresh as well (docs/specs/realtime.md).
#include <doctest/doctest.h>
#include <supple/engine/realtime.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

#include "engine_fixture.h"
#include "engine_test_access.h"
#include "midi/player_controls.h"
#include "realtime/realtime_support.h"

namespace {

constexpr std::uint32_t kBlock = 64;
const std::array<EngineOptions, 2> kExecutors = {kInCallback, EngineOptions{.workers = 0}};

// `session` with an empty channel more: another plan.
model::Session edited(const model::Session& session) {
    model::EditTxn t(session, session.version + 1);
    engine_fixture::addChannel(t);
    return t.commit().value();
}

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

struct Player {
    std::int64_t frames;
    EngineOptions options;
    std::vector<std::array<int, 4>> keys;
    engine_fixture::ManualRig rig{options,
                                  {.sampleRate = 48000, .blockSize = kBlock, .midiInputs = true},
                                  keyboard(keys, frames)};
    Engine& engine = rig.engine;

    void load(const model::Session& s) {
        REQUIRE(engine.load(s));
        REQUIRE(engine.awaitPlan());
    }
    // Once the callback has entered the epoch of a move, no further before the
    // renderer has placed it.
    void runTo(std::int64_t frame) {
        if (frame <= at()) return;
        if (EngineTestAccess::rtEpoch(engine) != EngineTestAccess::epoch(engine))
            rig.backend.run(1);
        if (frame > at()) runFrames(engine, rig.backend, options, frame - at(), kBlock);
    }
    std::vector<float> finish() {
        runTo(frames);
        CHECK(engine.processErrors() == 0);
        engine.stop();
        return rig.backend.capture().channels[0];
    }
    std::int64_t at() const { return rig.backend.cycles() * kBlock; }
};

double largestStep(const std::vector<float>& x, std::int64_t from, std::int64_t to) {
    double worst = 0;
    for (std::int64_t i = std::max<std::int64_t>(from, 1); i < to; ++i)
        worst =
            std::max(worst, std::fabs(double(x[std::size_t(i)]) - double(x[std::size_t(i - 1)])));
    return worst;
}

// What the note target of the track "Keys" was sent in the latest block.
std::vector<std::array<int, 3>> controllersSent(Engine& engine) {
    std::vector<std::array<int, 3>> out;
    for (const auto& node : EngineTestAccess::latestPlan(engine).nodes) {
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
                        p.engine.seek(1.0);  // into the note, whose onset has passed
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
            p.runTo(24000);
            p.engine.pause();  // the song has moved none since
            p.rig.backend.run(1);
            CHECK(controllersSent(p.engine).empty());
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

TEST_CASE("played: a rack starts afresh at a cut without a step" * doctest::description("rt")) {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    const Id channel = engine_fixture::addChannel(t);
    const Id rack = t.create(model::Rack{channel, ""});
    const Id notes = engine_fixture::addModule(t, rack, model::kNotesModule);
    t.modify<model::RackModule>(notes, [](model::RackModule& m) { m.device = "key"; });
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.sine";
    model::RackModule sine;
    sine.rack = rack;
    sine.type = std::string(model::kPluginModule);
    sine.version = "1.0.0";
    sine.fx = t.create(fx);
    const Id synth = t.create(sine);
    const Id out = engine_fixture::addModule(t, rack, model::kOutModule);
    for (const char* jack : {"pitch", "gate", "velocity"})
        t.create(model::Cable{{notes, jack}, {synth, jack}, std::nullopt, ""});
    t.create(model::Cable{{synth, "out_l"}, {out, "l"}, std::nullopt, ""});
    model::Route r;
    r.from.module = out;
    r.to.track = channel;
    const Id route = t.create(r);
    t.modify<model::Track>(channel, [&](model::Track& x) { x.record.input = route; });
    const model::Session session = t.commit().value();
    for (EngineOptions options : kExecutors)
        for (const bool smooth : {true, false}) {
            INFO("anticipative " << options.anticipative << ", smooth " << smooth);
            options.smoothTransport = smooth;
            const std::int64_t kFrames = 30000;
            Player p{kFrames, options, {{2000, 0x90, 36, 127}, {24000, 0x90, 48, 127}}};
            p.load(session);
            p.runTo(5000);
            p.engine.play();  // which ends no note
            p.runTo(12000);
            const auto& heard = p.rig.backend.capture().channels[0];
            const auto sounds = [&] { return std::fabs(heard[std::size_t(p.at() - 1)]) >= 0.1f; };
            while (!sounds() && p.at() < 20000) p.runTo(p.at() + kBlock);
            REQUIRE(sounds());
            const std::int64_t cut = p.at();
            p.engine.pause();
            const auto x = p.finish();
            if (smooth)
                CHECK(largestStep(x, 3000, 23000) < 0.01);
            else
                CHECK(largestStep(x, 3000, 23000) > 0.05);
            CHECK(engine_fixture::peakOf(x, 7000, 11000) > 0.1);
            CHECK(engine_fixture::peakOf(x, std::size_t(cut) + 1000, 23000) == 0);
            CHECK(engine_fixture::peakOf(x, 25000, kFrames) > 0.1);  // it still plays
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
        controls.putBack(
            [&](std::uint8_t a, std::uint8_t b, std::uint8_t c) { out.push_back({a, b, c}); });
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
    // A pedal that was down when the device was last heard may be up since.
    controls.hear(true);
    played(0xb2, 64, 90);
    controls.hear(true);
    CHECK(back().empty());
    controls.hear(false);
    CHECK(back() == std::vector<Message>{{0xb0, 1, 0}, {0xb2, 64, 0}});
    controls.hear(true);
    CHECK(back().empty());
}
