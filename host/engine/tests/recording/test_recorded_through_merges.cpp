// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a merge or another branch calls otherwise while it is being recorded: the take, the pass of
// automation and the launches go to what they were made for.
#include <doctest/doctest.h>
#include <supple/base/sleep.h>
#include <supple/test/result.h>

#include <chrono>
#include <cmath>
#include <functional>
#include <string>

#include "app_rig.h"

using namespace app_test;

namespace {

enum class Moves {
    Turned,        // main goes over to the branch's line, with its own last step after it
    FastForward,   // main takes over a branch that had merged it
    Switch,        // to that branch
    There,         // to it and back
    SwitchBefore,  // to a branch that has not got it, but something else under its name
};

struct Rig : AppRig {
    void on(const char* branch) {
        run("branch.switch", Args(std::string(R"({"name":")") + branch + "\"}"));
    }
    std::string named(const std::string& name) const {
        for (const auto& e : app->head().tracks)
            if (e.value->name == name) return e.id.str();
        return {};
    }
    void add(const char* name) {
        run("track.add", Args(std::string(R"({"name":")") + name + "\"}"));
    }
    // Two branches that each have a track of their own under one id, and what `fill` puts on it.
    // Main is the current one, and move() gives its "Main" another id.
    void prepare(Moves how, const std::function<void(const std::string&)>& fill = {}) {
        const auto addFilled = [&](const char* name) {
            add(name);
            if (fill) fill(named(name));
        };
        add("Shared");
        run("branch.create", R"({"name":"idea"})");
        on("idea");
        if (how == Moves::Turned) {
            // Tried, and put back: main's change comes after it only on the branch.
            run("track.set", R"({"track":"tr_1","volume_db":-3})");
            run("track.set", R"({"track":"tr_1","volume_db":0})");
        }
        addFilled("Idea");
        on("main");
        if (how == Moves::Turned) {
            run("track.set", R"({"track":"tr_1","volume_db":-6})");
            run("branch.merge", R"({"from":"main","into":"idea"})");
        }
        addFilled("Main");
        if (how == Moves::SwitchBefore) return;
        if (how != Moves::Turned) run("branch.merge", R"({"from":"main","into":"idea"})");
    }
    void move(Moves how) {
        const auto was = named("Main");
        if (how == Moves::Turned || how == Moves::FastForward) {
            const auto merged = run("branch.merge", R"({"from":"idea"})");
            CHECK(merged.find("fast_forward")->asBool());
            const auto* renumbered = merged.find("renumbered");
            REQUIRE(renumbered);
            REQUIRE(renumbered->find(was));
            CHECK(renumbered->find(was)->asString() == named("Main"));
        } else {
            on("idea");
            if (how == Moves::There) on("main");
        }
        if (how == Moves::There)
            CHECK(named("Main") == was);
        else if (how != Moves::SwitchBefore)
            CHECK(named("Main") != was);
        CHECK(named("Idea") == (how == Moves::There ? "" : was));
    }
};

struct Playing : Rig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    std::uint64_t now = 10'000;
    ~Playing() { app->stopEngine(); }
    void start() {
        app->setFixedClock(now);
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480},
                                 {.anticipative = false}));
    }
    // The app is served as its loop would, with every block of 10 ms.
    void play(double seconds) {
        for (int i = 0; i < static_cast<int>(std::lround(seconds * 100)); ++i) {
            backend.run(1);
            app->setFixedClock(now += 10);
            app->tick();
        }
    }
    model::Id id(const std::string& name) const { return *model::Id::parse(named(name)); }
};

constexpr Moves kMoves[] = {Moves::Turned, Moves::FastForward, Moves::Switch, Moves::There,
                            Moves::SwitchBefore};

}  // namespace

TEST_CASE("a recording goes to the track it was made for, whatever it is called by then") {
    for (const Moves how : kMoves)
        for (const bool midi : {false, true}) {
            CAPTURE(int(how));
            CAPTURE(midi);
            Rig h;
            h.prepare(how);
            const auto track = h.named("Main");
            h.run("track.set", Args(R"({"track":")" + track +
                                    (midi ? R"(","armed":true,"record_midi":"*"})"
                                          : R"(","armed":true,"record_input":[1]})")));
            // The merge has them both take the setting.
            if (how != Moves::Turned && how != Moves::SwitchBefore)
                h.run("branch.merge", R"({"from":"main","into":"idea"})");
            REQUIRE(h.app->save("song/song.json"));
            DummyBackend backend(
                {.mode = DummyBackend::Mode::Manual,
                 .input =
                     [](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t) {
                         for (std::uint32_t c = 0; c < channels; ++c) std::fill_n(in[c], n, 0.25f);
                     },
                 .midiPorts = {"Keys"},
                 .midi =
                     [](std::vector<MidiInputEvent>& out, std::uint32_t, std::int64_t frame) {
                         if (frame != 4800 && frame != 9600) return;
                         out.push_back(
                             {.size = 3,
                              .bytes = {std::uint8_t(frame == 4800 ? 0x90 : 0x80), 60, 100}});
                     }});
            REQUIRE(h.app->startEngine(
                backend, {.sampleRate = 48000, .blockSize = 480, .inputs = 2, .midiInputs = true},
                {.anticipative = false}));
            h.run("transport.record");
            backend.run(50);
            h.app->tick();
            h.move(how);
            h.app->tick();
            backend.run(10);
            h.app->tick();
            const auto stopped = h.run("transport.stop");
            h.app->stopEngine();
            CAPTURE(json::writeCompact(stopped));
            const auto& recorded = stopped.find("recorded")->asArray();
            REQUIRE(recorded.size() == 1);
            const model::Session& s = h.app->head();
            if (how == Moves::SwitchBefore) {
                CHECK(s.items.empty());
                const auto& warning = recorded[0].find("warnings")->asArray()[0];
                CHECK(warning.find("code")->asString() == "record.track_removed");
                const auto kept = h.app->recordDir() / (midi ? "Main-1.midi.jsonl" : "Main-1.wav");
                CHECK(fs::exists(kept));
                continue;
            }
            REQUIRE(s.items.size() == 1);
            CHECK(s.items.begin()->value->track.str() == h.named("Main"));
            CHECK(recorded[0].find("track")->asString() == h.named("Main"));
        }
}

TEST_CASE("a pass of automation goes on in the envelope that it began in") {
    for (const Moves how : {Moves::Turned, Moves::FastForward}) {
        CAPTURE(int(how));
        Playing h;
        h.prepare(how, [&](const std::string& track) {
            const auto made =
                h.run("env.add", R"({"track":")" + track +
                                     R"(","param":"volume","points":[{"beat":0,"value":-6}]})");
            h.run("env.set", R"({"mode":"latch","env":")" + made.find("env")->asString() + "\"}");
        });
        h.start();
        h.run("transport.play");
        h.play(1);
        h.run("track.set", R"({"track":")" + h.named("Main") + R"(","volume_db":3})");
        h.play(1);
        if (how == Moves::FastForward) h.run("branch.merge", R"({"from":"main","into":"idea"})");
        h.move(how);
        h.play(1);
        h.run("transport.stop");
        const auto& head = h.app->head();
        const auto level = [&](const char* track, double seconds) {
            for (const auto& e : head.envelopes)
                if (e.value->target.object == h.id(track))
                    return model::EnvCurve(e.value->points, *head.timeMap, e.value->timebase)
                        .at(head.timeMap->beatAt(seconds), 99);
            return 99.0;
        };
        CHECK(level("Main", 0.5) == doctest::Approx(-6));
        CHECK(level("Main", 1.5) == doctest::Approx(3));
        CHECK(level("Main", 2.5) == doctest::Approx(3));
        CHECK(level("Idea", 1.5) == doctest::Approx(-6));
        CHECK(level("Idea", 2.5) == doctest::Approx(-6));
    }
}

TEST_CASE("a captured launch is written to the track that played it") {
    for (const Moves how : {Moves::Turned, Moves::FastForward, Moves::Switch}) {
        CAPTURE(int(how));
        Playing h;
        h.run("scene.add");
        h.prepare(how, [&](const std::string& track) {
            const auto made = h.run(
                "clip.add", R"({"scene":"sc_1","notation":"1: C4:w","track":")" + track + "\"}");
            h.run("clip.set",
                  R"({"quantize":"none","clip":")" + made.find("clip")->asString() + "\"}");
        });
        h.start();
        h.run("transport.play");
        h.run("launch.capture", R"({"on":true})");
        h.play(0.5);
        for (const auto& clip : h.app->head().clips)
            if (clip.value->track == h.id("Main"))
                h.run("launch.clip", R"({"clip":")" + clip.id.str() + "\"}");
        h.play(1);
        h.move(how);
        h.play(1);
        h.run("launch.capture", R"({"on":false})");
        h.run("transport.stop");
        h.run("launch.commit");
        const auto& items = h.app->head().items;
        REQUIRE(items.size() >= 1);
        for (const auto& item : items) CHECK(item.value->track == h.id("Main"));
        const auto span = model::itemSpan(h.app->head(), *items.begin()->value);
        CHECK(span.startSec == doctest::Approx(0.5).epsilon(0.05));
    }
}

TEST_CASE("a take whose track was on another branch is recovered there") {
    // It was recorded while a branch without the track was open. Then main is merged, so that the
    // track is called otherwise than the file says, and perhaps opened again.
    for (const bool merged : {false, true})
        for (const bool reopened : {false, true}) {
            CAPTURE(merged);
            CAPTURE(reopened);
            Playing h;
            h.prepare(Moves::Turned);
            h.run("branch.create", R"({"name":"before","version":2})");
            h.on("main");
            h.run("track.set",
                  Args(R"({"track":")" + h.named("Main") + R"(","armed":true,"record_midi":"*"})"));
            REQUIRE(h.app->save("song/song.json"));
            DummyBackend backend(
                {.mode = DummyBackend::Mode::Manual,
                 .midiPorts = {"Keys"},
                 .midi = [](std::vector<MidiInputEvent>& out, std::uint32_t, std::int64_t frame) {
                     if (frame != 4800 && frame != 9600) return;
                     out.push_back({.size = 3,
                                    .bytes = {std::uint8_t(frame == 4800 ? 0x90 : 0x80), 60, 100}});
                 }});
            REQUIRE(h.app->startEngine(backend,
                                       {.sampleRate = 48000, .blockSize = 480, .midiInputs = true},
                                       {.anticipative = false}));
            h.run("transport.record");
            backend.run(50);
            h.app->tick();
            h.on("before");
            REQUIRE(h.named("Main").empty());
            backend.run(10);
            h.run("transport.stop");
            h.app->stopEngine();
            CHECK(h.app->head().items.empty());
            const auto refused = h.refusal("project.recover", "{}");
            CHECK(refused.code == "recover.no_track");
            CHECK(refused.message.find("branch 'main'") != std::string::npos);
            h.on("main");
            if (merged) h.move(Moves::Turned);
            if (reopened) {
                h.run("project.save", R"({"path":"song/song.json"})");
                h.run("project.open", R"({"path":"song/song.json"})");
            }
            h.run("project.recover");
            REQUIRE(h.app->head().items.size() == 1);
            CHECK(h.app->head().items.begin()->value->track == h.id("Main"));
        }
}

TEST_CASE(
    "a recording that a crash left is recovered onto its track, whatever has been done since") {
    enum class Since {
        Nothing,
        Idea,    // more on the other branch than main had unsaved
        Away,    // the same, and the recording was put back after it
        Merged,  // and that merged into main
        Turned,  // or main over to that branch's line, where its track has another id
    };
    for (const Since since :
         {Since::Nothing, Since::Idea, Since::Away, Since::Merged, Since::Turned})
        for (const bool reopened : {false, true}) {
            // Nothing tells of the one what main called its track, nor of the other that it is
            // another version by now.
            if (since == (reopened ? Since::Turned : Since::Away)) continue;
            CAPTURE(int(since));
            CAPTURE(reopened);
            Playing h;
            h.add("Shared");
            h.run("branch.create", R"({"name":"idea"})");
            h.run("branch.create", R"({"name":"before"})");
            h.on("main");
            h.add("Main");
            REQUIRE(h.app->save("song/song.json"));
            const auto open = [&] { h.run("project.open", R"({"path":"song/song.json"})"); };
            // What the crash takes: more edits, and the recording on the last of them.
            for (int i = 1; i < 6; ++i)
                h.run("track.set",
                      Args(R"({"track":"tr_1","volume_db":-)" + std::to_string(i) + "}"));
            h.run("track.set",
                  Args(R"({"track":")" + h.named("Main") + R"(","armed":true,"record_midi":"*"})"));
            const auto unsaved = h.app->head().version;
            {
                DummyBackend backend(
                    {.mode = DummyBackend::Mode::Manual,
                     .midiPorts = {"Keys"},
                     .midi = [](std::vector<MidiInputEvent>& out, std::uint32_t,
                                std::int64_t frame) {
                         if (frame != 4800 && frame != 9600) return;
                         out.push_back(
                             {.size = 3,
                              .bytes = {std::uint8_t(frame == 4800 ? 0x90 : 0x80), 60, 100}});
                     }});
                REQUIRE(h.app->startEngine(
                    backend, {.sampleRate = 48000, .blockSize = 480, .midiInputs = true},
                    {.anticipative = false}));
                h.run("transport.record");
                backend.run(50);
                h.app->tick();
                h.on("before");  // which has not got the track, so that the file is left
                h.run("transport.stop");
                h.app->stopEngine();
            }
            const auto rec = h.app->recordDir(), aside = h.root.path / "aside";
            if (since == Since::Away) fs::rename(rec, aside);
            open();
            REQUIRE(h.app->head().version < unsaved);

            if (since != Since::Nothing) {
                h.on("idea");
                do h.add("Idea");
                while (h.app->head().version <= unsaved);
                if (since == Since::Turned)
                    h.run("branch.merge", R"({"from":"main","into":"idea"})");
                h.on("main");
                if (since == Since::Merged || since == Since::Turned) {
                    const auto was = h.named("Main");
                    h.run("branch.merge", R"({"from":"idea"})");
                    REQUIRE((h.named("Main") != was) == (since == Since::Turned));
                }
            }
            h.on("main");
            if (reopened) {
                h.run("project.save");
                if (since == Since::Away) fs::rename(aside, rec);
                open();
            }
            const auto left = h.app->recoverable();
            REQUIRE(left.size() == 1);
            CHECK(left[0].track == h.named("Main"));
            h.run("project.recover");
            REQUIRE(h.app->head().items.size() == 1);
            CHECK(h.app->head().items.begin()->value->track == h.id("Main"));
        }
}

TEST_CASE("a recording of a branch that is gone is on no track by itself") {
    // The branch and all that it had came after the last save.
    Playing h;
    h.add("Shared");
    REQUIRE(h.app->save("song/song.json"));
    h.run("branch.create", R"({"name":"idea"})");
    h.on("idea");
    h.add("Idea");
    h.run("track.set", R"({"track":"tr_2","armed":true,"record_input":[1]})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(h.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480, .inputs = 1},
                               {.anticipative = false}));
    h.run("transport.record");
    backend.run(50);
    h.app->tick();
    h.on("main");
    h.run("transport.stop");
    h.app->stopEngine();
    h.run("project.open", R"({"path":"song/song.json"})");
    h.add("Main");
    REQUIRE(h.named("Main") == "tr_2");
    const auto refused = h.refusal("project.recover", "{}");
    CHECK(refused.code == "recover.no_track");
    CHECK(refused.message.find("branch 'idea'") != std::string::npos);
    h.run("project.recover", R"({"track":"tr_1"})");
    CHECK(h.app->head().items.size() == 1);
}

TEST_CASE("a plug-in goes on running when its effect gets another id") {
    for (const Moves how : {Moves::Turned, Moves::FastForward, Moves::Switch}) {
        CAPTURE(int(how));
        Playing h;
        h.prepare(how, [&](const std::string& track) {
            h.run("fx.add", R"({"plugin":"com.suppleaudio.test.gain","track":")" + track + "\"}");
        });
        const auto fxOf = [&](const char* track) {
            return h.app->head().tracks.find(h.id(track))->chain.at(0);
        };
        const auto settle = [&] {
            for (int i = 0; i < 4 || h.app->preparingAudio(); ++i) {
                h.play(0.01);
                if (h.app->preparingAudio()) supple::sleepFor(std::chrono::milliseconds(1));
            }
        };
        h.start();
        settle();
        const auto was = fxOf("Main");
        const auto* running = h.app->instanceOf(was);
        REQUIRE(running);
        h.move(how);
        settle();
        REQUIRE(fxOf("Main") != was);
        CHECK(h.app->instanceOf(fxOf("Main")) == running);
        REQUIRE(fxOf("Idea") == was);
        REQUIRE(h.app->instanceOf(was));
        CHECK(h.app->instanceOf(was) != running);
    }
}
