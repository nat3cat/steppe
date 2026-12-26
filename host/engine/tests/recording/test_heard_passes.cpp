// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// midi_overdub while the song repeats: what was played so far is heard before the recording ends.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "app_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
constexpr int kBlock = 240;
constexpr std::int64_t kLoop = 48000;  // two beats at 120 BPM

struct Played {
    std::int64_t frame;  // of the device, which starts with the recording
    std::uint8_t status, key;
};

// A looped recording of `played` on a track with a sine, stepped by hand.
struct Passes : AppRig {
    std::vector<Played> played;
    DummyBackend backend{
        {.mode = DummyBackend::Mode::Manual,
         .captureFrames = 4 * kLoop,
         .midiPorts = {"Keyboard"},
         .midi = [this](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
             for (const Played& p : played) {
                 if (p.frame < frame || p.frame >= frame + n) continue;
                 MidiInputEvent m;
                 m.frame = static_cast<std::uint32_t>(p.frame - frame);
                 m.size = 3;
                 m.bytes[0] = p.status;
                 m.bytes[1] = p.key;
                 m.bytes[2] = 100;
                 out.push_back(m);
             }
         }}};
    bool ahead = false;
    ~Passes() { app->stopEngine(); }  // before its backend goes

    void start(const EngineOptions& options, const std::string& mode, bool loop = true) {
        ahead = options.anticipative;
        run("batch", R"({"steps": [
            {"command": "track.add", "args": {"name": "Keys"}, "as": "k"},
            {"command": "fx.add", "args": {"track": "${k.track}", "plugin": "com.suppleaudio.test.sine"}},
            {"command": "track.set", "args": {"track": "${k.track}", "armed": true, "record_midi": "*",
                                              "record_mode": ")" +
                         mode + R"("}}]})");
        if (loop) run("transport.loop", R"({"start_beat": 0, "end_beat": 2})");
        REQUIRE(app->startEngine(
            backend, {.sampleRate = 48000, .blockSize = kBlock, .midiInputs = true}, options));
        run("transport.record");
    }
    // Up to `frame` of the device.
    void to(std::int64_t frame) {
        for (auto left = frame / kBlock - backend.cycles(); left > 0;) {
            if (ahead) REQUIRE(app->engine()->awaitRendered(4096));
            const auto count = std::min<std::int64_t>(left, 4096 / kBlock);
            backend.run(count);
            left -= count;
        }
    }
    // The recorder's own thread has seen this much, and the app has acted on it.
    void seen(RecordedMidiProgress much) {
        for (int i = 0; i < 20000 && app->engine()->recordedMidi() != much; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        REQUIRE(app->engine()->recordedMidi() == much);
        app->tick();
        if (ahead) REQUIRE(app->engine()->awaitPlan(10));
    }
    using Notes = std::vector<std::tuple<int, std::int64_t, std::int64_t>>;  // key, start, length
    static Notes notesOf(const model::Session& s) {
        Notes out;
        for (const auto& item : s.items) {
            REQUIRE(item.value->activeTake);
            const auto* take = s.takes.find(*item.value->activeTake);
            REQUIRE(take);
            for (const auto& n : s.midi.find(*take->source)->sequence.notes)
                out.emplace_back(n.pitch, n.start, n.length);
        }
        return out;
    }
    Notes heard() const { return notesOf(*app->engine()->latestSession()); }
    using Controllers = std::vector<std::tuple<int, int, std::int64_t>>;  // number, value, tick
    static Controllers controllersOf(const model::Session& s) {
        Controllers out;
        for (const auto& item : s.items) {
            const auto* take = s.takes.find(*item.value->activeTake);
            REQUIRE(take);
            for (const auto& c : s.midi.find(*take->source)->sequence.controls)
                out.emplace_back(c.number, c.value, c.tick);
        }
        return out;
    }
    float peak(std::int64_t from, std::int64_t to) const {
        const auto& out = backend.capture().channels[0];
        float most = 0;
        for (auto i = from; i < to; ++i)
            most = std::max(most, std::fabs(out.at(static_cast<std::size_t>(i))));
        return most;
    }
};
}  // namespace

TEST_CASE("midi_overdub: each pass of a loop is heard from the next one on" *
          doctest::description("rt")) {
    for (const auto& options :
         {EngineOptions{.anticipative = false, .workers = 0}, EngineOptions{.workers = 2}}) {
        INFO("anticipative " << options.anticipative);
        Passes f;
        f.played = {{12000, 0x90, 72},
                    {24000, 0x80, 72},
                    // The second pass adds a note, and one that is held into the third.
                    {kLoop + 28800, 0x90, 76},
                    {kLoop + 31200, 0x90, 79},
                    {kLoop + 33600, 0x80, 76},
                    {2 * kLoop + 2400, 0x80, 79}};
        f.start(options, "midi_overdub");
        const auto before = f.app->head().version;
        f.to(kLoop + 480);
        f.seen({.notes = 1, .runs = 1});
        CHECK(f.heard() == Passes::Notes{{72, 480, 480}});
        f.to(kLoop + 36000);
        // An edit meanwhile plays together with them, without the note that still sounds.
        for (int i = 0; i < 20000 && f.app->engine()->recordedMidi().notes < 2; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        f.run("track.set", R"({"track": "tr_1", "name": "Beat"})");
        CHECK(f.heard() == Passes::Notes{{72, 480, 480}, {76, 1152, 192}});
        CHECK(
            f.app->engine()->latestSession()->tracks.find(model::Id{model::Kind::Track, 1})->name ==
            "Beat");
        f.to(2 * kLoop + 480);
        f.seen({.notes = 2, .runs = 2});
        CHECK(f.heard() == Passes::Notes{{72, 480, 480}, {76, 1152, 192}, {79, 1248, 672}});
        f.to(3 * kLoop - 1200);
        CHECK(f.app->head().items.empty());  // the project waits for the end
        CHECK(f.app->head().version == before + 1);
        const auto stopped = f.run("transport.stop");
        CHECK(f.app->engine()->processErrors() == 0);
        f.app->stopEngine();
        // The device's stream: the first pass alone, then heard again, then both.
        CHECK(f.peak(0, 11000) == 0);
        CHECK(f.peak(kLoop + 480, kLoop + 11000) == 0);
        CHECK(f.peak(kLoop + 13000, kLoop + 23000) > 0.1);
        CHECK(f.peak(2 * kLoop + 13000, 2 * kLoop + 23000) > 0.1);
        CHECK(f.peak(2 * kLoop + 26000, 2 * kLoop + 28000) == 0);
        CHECK(f.peak(2 * kLoop + 29500, 2 * kLoop + 31000) > 0.1);
        // What stays is what the recording gives without all this: one take, in one step.
        REQUIRE(stopped.find("recorded")->size() == 1);
        CHECK(f.app->head().version == before + 2);
        REQUIRE(f.app->head().items.size() == 1);
        CHECK(f.app->head().items.begin()->value->takes.size() == 1);
        CHECK(Passes::notesOf(f.app->head()) ==
              Passes::Notes{{72, 480, 480}, {76, 1152, 192}, {79, 1248, 672}});
        f.run("history.undo");
        CHECK(f.app->head().items.empty());
    }
}

TEST_CASE("midi_overdub into an item plays its take with the passes, not a copy of its plug-ins") {
    Passes f;
    f.played = {{12000, 0x90, 72}, {24000, 0x80, 72}};
    f.start({.anticipative = false, .workers = 0}, "midi_overdub");
    f.run("item.add",
          R"({"track": "tr_1", "position": 0, "length": 2, "notation": "1: C3:h r:h"})");
    f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
    f.to(kLoop + 480);
    f.seen({.notes = 1, .runs = 1});
    const auto& played = *f.app->engine()->latestSession();
    CHECK(f.heard() == Passes::Notes{{48, 0, 1920}, {72, 480, 480}});
    CHECK(played.takes.size() == 1);
    CHECK(played.fx.size() == f.app->head().fx.size());
    CHECK(Passes::notesOf(f.app->head()) == Passes::Notes{{48, 0, 1920}});
    f.run("transport.stop");
    CHECK(f.heard() == Passes::notesOf(f.app->head()));
    CHECK(f.app->head().takes.size() == 2);
}

TEST_CASE("only midi_overdub passes that the song can come back to are heard while recording") {
    Passes f;
    f.played = {{12000, 0x90, 72}, {24000, 0x80, 72}};
    SUBCASE("takes of a loop") {
        f.start({.anticipative = false, .workers = 0}, "input");
        f.to(kLoop + 480);
        f.seen({.notes = 1, .runs = 1});
        CHECK(f.heard().empty());
    }
    SUBCASE("a song that goes on, until it is moved back") {
        f.start({.anticipative = false, .workers = 0}, "midi_overdub", false);
        f.to(36000);
        f.seen({.notes = 1, .runs = 0});
        CHECK(f.heard().empty());
        f.run("transport.seek", R"({"seconds": 0})");
        f.to(36480);
        f.seen({.notes = 1, .runs = 1});
        CHECK(f.heard() == Passes::Notes{{72, 480, 480}});
    }
    SUBCASE("a track that is removed takes its passes along") {
        f.start({.anticipative = false, .workers = 0}, "midi_overdub");
        f.to(kLoop + 480);
        f.seen({.notes = 1, .runs = 1});
        CHECK(f.heard().size() == 1);
        f.run("track.remove", R"({"track": "tr_1"})");
        CHECK(f.heard().empty());
        CHECK(f.app->engine()->processErrors() == 0);
    }
    f.run("transport.stop");
}

TEST_CASE("midi_overdub: a pass of controllers alone is heard from the next one on") {
    Passes f;
    f.played = {{12000, 0xb0, 1}};
    f.start({.anticipative = false, .workers = 0}, "midi_overdub");
    f.run("item.add",
          R"({"track": "tr_1", "position": 0, "length": 2, "notation": "1: C3:h r:h"})");
    f.to(kLoop + 480);
    f.seen({.controls = 1, .runs = 1});
    CHECK(f.heard() == Passes::Notes{{48, 0, 1920}});
    // (The wheel is let go of where the pass ends, before the loop begins again.)
    const Passes::Controllers pass{{1, 100, 480}, {1, 0, 1919}};
    CHECK(Passes::controllersOf(*f.app->engine()->latestSession()) == pass);
    CHECK(Passes::controllersOf(f.app->head()).empty());
    f.run("transport.stop");
    CHECK(Passes::controllersOf(f.app->head()) == pass);
}

TEST_CASE("midi_overdub: the passes are heard on when a MIDI port's settings change") {
    Passes f;
    f.played = {{12000, 0x90, 72}, {24000, 0x80, 72}};
    f.start({.anticipative = false, .workers = 0}, "midi_overdub");
    f.to(kLoop + 480);
    f.seen({.notes = 1, .runs = 1});
    CHECK(f.heard() == Passes::Notes{{72, 480, 480}});
    f.run("midi.inputs.set", R"({"port": "Keyboard", "offset_ms": 5})");
    CHECK(f.heard() == Passes::Notes{{72, 480, 480}});
    f.run("transport.stop");
}
