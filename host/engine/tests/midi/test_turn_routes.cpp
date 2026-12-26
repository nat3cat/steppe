// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A strike keeps its knob turns (ADR-0133) wherever its note is taken. Each
// test hears a moved performance against the one music.instrument made.
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "engine_fixture.h"

namespace {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
using Channels = std::vector<std::vector<float>>;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";

// Two half-beat strikes of one key, turned opposite ways from the same knob.
// The first runs into the top of the range: .5 + .7 plays at 1, .5 - .4 at .1.
const std::string kTone = R"lua(
local level = knob("Level", .5, 0, 1)
local tone = instrument("Tone", sine(pitch)*level*adsr(.002,0,1,.01))
play(tone, 0, 69, .5, {gain=.2, turn={Level=.7}})
play(tone, 1, 69, .5, {gain=.2, turn={Level=-.4}})
)lua";
constexpr std::size_t kBeat = 24000;  // frames, 120 BPM at 48 kHz
constexpr std::size_t kPass = 2 * kBeat;
constexpr std::size_t kTail = 2400;  // five times the voice's release

double furthest(const Channels& a, std::size_t from, const Channels& b, std::size_t at,
                std::size_t frames) {
    REQUIRE(a.size() == 2);
    REQUIRE(b.size() == 2);
    double error = 0;
    for (std::size_t c = 0; c < 2; ++c) {
        REQUIRE(a[c].size() >= from + frames);
        REQUIRE(b[c].size() >= at + frames);
        for (std::size_t i = 0; i < frames; ++i)
            error = std::max(error, std::abs(double(a[c][from + i]) - double(b[c][at + i])));
    }
    return error;
}

// The held part of the strike at `start`, past its attack and before its key-up.
double heldPeak(const Channels& sound, std::size_t start) {
    REQUIRE(sound.size() == 2);
    REQUIRE(sound[0].size() >= start + 10000);
    double peak = 0;
    for (std::size_t i = start + 1000; i < start + 10000; ++i)
        peak = std::max(peak, std::abs(double(sound[0][i])));
    return peak;
}

struct Turned {
    ProcessTempDir dir{"supple-turn-routes-"};
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 108800}};
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    std::string item, take, track, fx, plugin;
    Value made;
    Channels original;

    Turned() {
        AppOptions options;
        options.workdir = dir.path;
        options.pluginPath = {kPlayer};
        app = createApp(options, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        made = run("music.instrument", {{"source", kTone},
                                        {"target", "track"},
                                        {"length", 2},
                                        {"instrument", "Tone"},
                                        {"copy_notes", true}});
        item = made["item"].asString();
        take = made["take"].asString();
        track = made["track"].asString();
        fx = made["fx"].asString();
        plugin = made["plugin"].asString();
        original = render(2);
        // Without this the comparisons below could all pass on plain notes.
        REQUIRE(heldPeak(original, 0) == doctest::Approx(.2).epsilon(.001));
        REQUIRE(heldPeak(original, kBeat) == doctest::Approx(.02).epsilon(.001));
    }
    Value run(const std::string& name, std::initializer_list<std::pair<std::string, Value>> args) {
        auto object = Value::object();
        for (const auto& [key, value] : args) object[key] = value;
        return requireValue(
            bus->execute({name, std::move(object), {cmd::Origin::Type::Test, "turn routes", {}}}));
    }
    OfflineResult rendered(double beats) {
        return requireValue(app->renderSession(app->head(), {.endSeconds = beats / 2}));
    }
    Channels render(double beats) { return rendered(beats).audio.channels; }
    // The notes of the only item in the song.
    const std::vector<midi::Note>& notes() {
        REQUIRE(app->head().items.size() == 1);
        const auto& only = *app->head().items.begin()->value;
        REQUIRE(only.activeTake);
        return app->head()
            .midi.find(*app->head().takes.find(*only.activeTake)->source)
            ->sequence.notes;
    }
    // Gives the take the track's instrument with the same settings, and
    // leaves the track with none.
    void useTakeInstrument() {
        const auto patch = run("fx.patch.get", {{"fx", fx}})["patch"];
        run("fx.add", {{"take", take},
                       {"plugin", plugin},
                       {"patch", Value::object({{"params", *patch.find("params")}})}});
        run("fx.remove", {{"fx", fx}});
    }
};

bool warnsOfTurns(const OfflineResult& result) {
    return std::any_of(result.warnings.begin(), result.warnings.end(), [](const auto& warning) {
        return warning.find("note turns") != std::string::npos;
    });
}

TEST_CASE("turn routes: a start inside a note strikes it with its turns") {
    Turned t;
    const auto from = [&](double seconds) {
        return requireValue(
                   t.app->renderSession(t.app->head(), {.startSeconds = seconds, .endSeconds = 1}))
            .audio.channels;
    };
    CHECK(heldPeak(from(.02), 0) == doctest::Approx(.2).epsilon(.001));
    CHECK(heldPeak(from(.52), 0) == doctest::Approx(.02).epsilon(.001));
}

TEST_CASE("turn routes: each loop pass, a split held note and the consolidated item sound alike") {
    if (!fs::exists(kPlayer)) return;
    Turned t;
    t.run("item.set", {{"item", t.item}, {"length", 4}, {"loop", true}});
    const auto looped = t.render(4);
    CHECK(furthest(looped, 0, t.original, 0, kPass) < 1e-6);
    CHECK(furthest(looped, kPass, t.original, 0, kPass) < 1e-6);

    // Halfway through the loud strike of the second pass. The right half
    // strikes the held note again, with the same turn.
    constexpr std::size_t cut = kPass + kBeat / 4;
    t.run("item.split", {{"item", t.item}, {"at", 2.25}});
    REQUIRE(t.app->head().items.size() == 2);
    const auto split = t.render(4);
    CHECK(furthest(split, 0, looped, 0, cut) < 1e-6);
    CHECK(furthest(split, cut + kTail, t.original, kTail, kBeat / 4 - kTail) < 1e-6);
    CHECK(furthest(split, kPass + kBeat, t.original, kBeat, kBeat) < 1e-6);

    auto items = Value::array();
    for (const auto& entry : t.app->head().items) items.push_back(entry.id.str());
    const auto job = t.run("item.consolidate", {{"items", items}});
    const auto done = t.run("job.wait", {{"job", *job.find("job")}});
    INFO(json::writeCompact(done));
    REQUIRE(done.find("status")->asString() == "done");
    const auto& notes = t.notes();
    REQUIRE(notes.size() == 5);
    const double amounts[] = {.7, -.4, .7, .7, -.4};
    for (std::size_t i = 0; i < notes.size(); ++i) {
        CAPTURE(i);
        REQUIRE(notes[i].turns.size() == 1);
        CHECK(notes[i].turns[0].amount == amounts[i]);
    }
    CHECK(furthest(t.render(4), 0, split, 0, 2 * kPass) < 1e-6);
}

TEST_CASE("turn routes: baking a followed key change writes out every pass with its turns") {
    if (!fs::exists(kPlayer)) return;
    Turned t;
    t.run("context.write", {{"text", "1: key C major ~:w\n2: key D major ~:w"}});
    t.run("take.set", {{"take", t.take}, {"context", "1: key C major ~:w"}, {"follow", "key"}});
    t.run("item.set", {{"item", t.item}, {"length", 8}, {"loop", true}});
    const auto followed = t.render(8);
    CHECK(furthest(followed, 0, t.original, 0, kPass) < 1e-6);
    const auto baked = t.run("take.bake", {{"take", t.take}});
    CHECK(baked.find("unrolled")->asBool());
    const auto& notes = t.notes();
    REQUIRE(notes.size() == 8);
    for (std::size_t i = 0; i < notes.size(); ++i) {
        CAPTURE(i);
        CHECK(notes[i].pitch == (i < 4 ? 69 : 71));
        REQUIRE(notes[i].turns.size() == 1);
        CHECK(notes[i].turns[0].amount == (i % 2 ? -.4 : .7));
    }
    CHECK(furthest(t.render(8), 0, followed, 0, 4 * kPass) < 1e-6);
}

TEST_CASE("turn routes: a take's own instrument plays the turns in the song and from a clip") {
    if (!fs::exists(kPlayer)) return;
    for (const bool own : {false, true}) {
        CAPTURE(own);
        Turned t;
        if (own) {
            t.useTakeInstrument();
            CHECK(furthest(t.render(2), 0, t.original, 0, kPass) < 1e-6);
        }
        const auto scene = t.run("scene.add", {{"name", "A"}});
        REQUIRE(scene.find("id"));
        const auto clip =
            t.run("clip.add", {{"track", t.track}, {"scene", *scene.find("id")}, {"item", t.item}});
        REQUIRE(clip.find("clip"));
        // Nothing but the clip is left to sound.
        t.run("item.remove", {{"item", t.item}});
        CHECK(heldPeak(t.render(2), 0) == 0);

        REQUIRE(t.app->startEngine(t.backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = false, .workers = 0}));
        const auto launched = t.run("launch.clip", {{"clip", *clip.find("clip")}});
        REQUIRE(launched.find("started"));
        REQUIRE(launched.find("beat"));
        CHECK(launched.find("started")->asBool());
        CHECK(launched.find("beat")->asDouble() == 0);
        t.backend.run(850);
        const std::size_t offset = t.app->engine()->outputLatency();
        t.app->stopEngine();
        const auto& live = t.backend.capture().channels;
        // The launch fades a take chain in over 5 ms. The clip then loops,
        // and its second pass has no fade.
        constexpr std::size_t fade = 256;
        CHECK(furthest(live, offset + fade, t.original, fade, kPass - fade) < 1e-6);
        CHECK(furthest(live, offset + kPass, t.original, 0, kPass) < 1e-6);
    }
}

TEST_CASE("turn routes: a knob of another range leaves turns silent until the item returns") {
    if (!fs::exists(kPlayer)) return;
    Turned t;
    const auto wide = t.run("music.instrument", {{"source", R"lua(
local level = knob("Level", .5, 0, 2)
local wide = instrument("Wide", sine(pitch)*level*adsr(.002,0,1,.01))
play(wide, 0, 69, .5)
)lua"},
                                                 {"target", "track"},
                                                 {"length", 2},
                                                 {"instrument", "Wide"},
                                                 {"copy_notes", false}});
    // Name and key both match, so only the range can tell the knobs apart.
    REQUIRE(wide.find("parameters")->find("Level")->asString() ==
            t.made.find("parameters")->find("Level")->asString());
    const auto written = t.notes();
    t.run("item.move", {{"item", t.item}, {"track", *wide.find("track")}});
    const auto away = t.rendered(2);
    CHECK(warnsOfTurns(away));
    CHECK(heldPeak(away.audio.channels, 0) > .01);
    CHECK(furthest(away.audio.channels, 0, away.audio.channels, kBeat, kBeat) < 1e-6);
    CHECK(t.notes() == written);

    t.run("item.move", {{"item", t.item}, {"track", t.track}});
    const auto back = t.rendered(2);
    CHECK_FALSE(warnsOfTurns(back));
    CHECK(furthest(back.audio.channels, 0, t.original, 0, kPass) < 1e-6);

    // The note kept all of its .7, though only .5 of it could sound. With the
    // knob down at .2 the strikes play at .9 and at the bottom of the range.
    const auto key = t.made.find("parameters")->find("Level")->asString();
    t.run("fx.param.set", {{"fx", t.fx}, {"values", Value::object({{key, .2}})}});
    const auto turned = t.render(2);
    CHECK(heldPeak(turned, 0) == doctest::Approx(.18).epsilon(.001));
    CHECK(heldPeak(turned, kBeat) < 1e-9);
}

TEST_CASE(
    "turn routes: each matching layer hears the original notes, even with the first bypassed") {
    if (!fs::exists(kPlayer)) return;
    Turned t;
    const auto patch = t.run("fx.patch.get", {{"fx", t.fx}})["patch"];
    auto copy = t.run("fx.add", {{"track", t.track},
                                 {"index", 0},
                                 {"plugin", t.plugin},
                                 {"patch", Value::object({{"params", *patch.find("params")}})}});
    const auto first = copy["fx"];
    auto both = t.rendered(2);
    CHECK_FALSE(warnsOfTurns(both));
    CHECK(heldPeak(both.audio.channels, 0) == doctest::Approx(.4).epsilon(.001));
    CHECK(heldPeak(both.audio.channels, kBeat) == doctest::Approx(.04).epsilon(.001));
    t.run("fx.set", {{"fx", first}, {"bypass", true}});
    auto layer = t.rendered(2);
    CHECK_FALSE(warnsOfTurns(layer));
    CHECK(furthest(layer.audio.channels, 0, t.original, 0, kPass) < 1e-6);
    t.run("fx.set", {{"fx", t.fx}, {"bypass", true}});
    CHECK(warnsOfTurns(t.rendered(2)));
}

TEST_CASE("turn routes: editing a held unison keeps the right strike and its original sound") {
    if (!fs::exists(kPlayer)) return;
    for (int change : {0, 1, 2, 3}) {
        CAPTURE(change);
        Turned t;
        auto edit = [&](Value op) {
            t.run("midi.edit", {{"item", t.item}, {"ops", json::Array{op}}});
        };
        edit(Value::object({{"op", "move"}, {"notes", json::Array{1}}, {"beats", -1}}));
        edit(Value::object({{"op", "resize"}, {"notes", json::Array{0, 1}}, {"length", 1.75}}));
        REQUIRE(t.notes().size() == 2);
        REQUIRE(t.notes()[0].turns[0].amount == -.4);
        REQUIRE(t.notes()[1].turns[0].amount == .7);
        if (change == 3) t.useTakeInstrument();
        REQUIRE(t.app->startEngine(t.backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = false, .workers = 0}));
        t.run("transport.play", {});
        t.backend.run(50);
        if (change == 1) {
            // The loud strike now sorts first. Only the quiet one should
            // still sound after the new gate closes.
            edit(Value::object({{"op", "resize"}, {"notes", json::Array{1}}, {"length", .5}}));
        } else {
            if (change == 2) {
                // Move the loud voice to the other side of its neighbour,
                // without applying the edit before the next attack.
                auto list = t.run("midi.notes", {{"item", t.item}, {"knobs", true}});
                auto knob = list["knobs"].at(0).find("knob");
                REQUIRE(knob);
                edit(Value::object({{"op", "turn"},
                                    {"notes", json::Array{1}},
                                    {"knob", *knob},
                                    {"amount", -.49}}));
                t.backend.run(85);
            }
            edit(Value::object({{"op", "remove"}, {"notes", json::Array{0}}}));
        }
        t.backend.run(380);
        const std::size_t offset = t.app->engine()->outputLatency();
        t.app->stopEngine();
        const auto& live = t.backend.capture().channels;
        if (change == 2) CHECK(heldPeak(live, offset + 6500) == doctest::Approx(.22).epsilon(.001));
        CHECK(heldPeak(live, offset + 18500) ==
              doctest::Approx(change == 0 || change == 3 ? .2 : .02).epsilon(.001));
        CHECK(heldPeak(live, offset + 44500) == 0);
    }
}

TEST_CASE("turn routes: a batched edit changes gates while preserving held layers") {
    if (!fs::exists(kPlayer)) return;
    using Array = json::Array;
    const auto resize = [](int i, double length) {
        return Value::object({{"op", "resize"}, {"notes", Array{i}}, {"length", length}});
    };
    const auto removeQuiet = Value::object({{"op", "remove"}, {"notes", Array{0}}});
    const auto moveQuiet = [](double beats) {
        return Value::object({{"op", "move"}, {"notes", Array{1}}, {"beats", beats}});
    };
    for (int trial = 0; trial < 5; ++trial) {
        CAPTURE(trial);
        Turned t;
        const auto patch = t.run("fx.patch.get", {{"fx", t.fx}})["patch"];
        t.run("fx.add", {{"track", t.track},
                         {"index", 0},
                         {"plugin", t.plugin},
                         {"patch", Value::object({{"params", *patch.find("params")}})}});
        const auto apply = [&](Array ops) {
            t.run("midi.edit", {{"item", t.item}, {"ops", std::move(ops)}});
        };
        const bool seek = trial == 4;
        if (seek) {
            // The short note starts before the seek. Its orphan release
            // must not stop the later A on the second player.
            apply({moveQuiet(-.25), resize(1, 1.), resize(0, 1.)});
        } else {
            apply({moveQuiet(-1.)});
            apply({resize(0, trial == 3 ? 1.5 : .25), resize(1, 1.75)});
        }
        REQUIRE(t.app->startEngine(t.backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = false, .workers = 0}));
        if (seek) t.app->engine()->seek(.25);
        t.run("transport.play", {});
        t.backend.run(96);
        // Strike 0 has ended already in the first three cases.
        if (trial == 0) apply({resize(0, 1.)});
        if (trial == 1) apply({removeQuiet, resize(1, 1.5)});
        if (trial == 2) apply({resize(0, 1.6), resize(1, 1.)});
        if (trial == 3) apply({removeQuiet, resize(1, 1.25)});
        t.backend.run(360);
        const std::size_t offset = t.app->engine()->outputLatency();
        t.app->stopEngine();
        const auto& live = t.backend.capture().channels;
        constexpr double lengths[] = {1.75, 1.5, 1., 1.25, 1.25};
        const auto last = offset + static_cast<std::size_t>(lengths[trial] * kBeat);
        const auto expected = seek ? .04 : .4;
        CHECK(heldPeak(live, last - 11000) == doctest::Approx(expected).epsilon(.001));
        CHECK(heldPeak(live, last) == 0);
    }
}

TEST_CASE("turn routes: moving both touches past the same value never closes the long gate") {
    if (!fs::exists(kPlayer)) return;
    for (bool velocity : {false, true}) {
        CAPTURE(velocity);
        Turned t;
        using Array = json::Array;
        const auto apply = [&](Array ops) {
            t.run("midi.edit", {{"item", t.item}, {"ops", std::move(ops)}});
        };
        const auto knob =
            *t.run("midi.notes", {{"item", t.item}, {"knobs", true}})["knobs"].at(0).find("knob");
        apply({Value::object({{"op", "move"}, {"notes", Array{1}}, {"beats", -1}})});
        apply(
            {Value::object({{"op", "resize"}, {"notes", Array{1}}, {"length", 1.75}}),
             Value::object({{"op", "turn"}, {"notes", Array{1}}, {"knob", knob}, {"amount", .4}})});
        if (velocity) {
            apply({Value::object({{"op", "turn"}, {"notes", Array{0, 1}}, {"clear", true}}),
                   Value::object({{"op", "velocity"}, {"notes", Array{0}}, {"velocity", 60}}),
                   Value::object({{"op", "velocity"}, {"notes", Array{1}}, {"velocity", 80}})});
        }
        const auto reference = t.render(2);
        REQUIRE(t.app->startEngine(t.backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = false, .workers = 0}));
        t.run("transport.play", {});
        t.backend.run(140);  // the .5-beat strike has released
        if (velocity)
            apply({Value::object(
                {{"op", "velocity"}, {"notes", Array{0, 1}}, {"velocity_delta", 20}})});
        else
            apply({Value::object(
                {{"op", "turn"}, {"notes", Array{0, 1}}, {"knob", knob}, {"delta", .8}})});
        t.backend.run(360);
        const std::size_t offset = t.app->engine()->outputLatency();
        t.app->stopEngine();
        const auto& live = t.backend.capture().channels;
        REQUIRE(heldPeak(reference, kBeat) > .05);
        CHECK(furthest(live, offset + kBeat, reference, kBeat, kBeat) < 1e-6);
        CHECK(heldPeak(live, offset + kPass) == 0);
    }
}
}  // namespace
