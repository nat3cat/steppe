// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <atomic>
#include <limits>
#include <map>
#include "../../../../tests/file_platform.h"
#include "engine_fixture.h"
#include "engine_test_access.h"
#include "midi/hardware_midi.h"
#include "playback/playback_fixture.h"
#include "rack/rack_node.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/engine/media_cache.h"
#include "supple/engine/offline.h"
#include "supple/model/schemas.h"
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace {
struct Session {
    model::Session value;
    model::Id track, route;
    explicit Session(model::Tap tap = model::Tap::PostFader, bool mute = false,
                     bool latency = true) {
        model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
        model::Track t;
        t.parent = model::kMaster;
        t.name = "Keys";
        t.mute = mute;
        track = edit.create(t);
        edit.modify<model::Track>(model::kMaster,
                                  [&](auto& master) { master.children.push_back(track); });
        for (const auto* plugin :
             {"com.suppleaudio.test.sine", latency ? "com.suppleaudio.test.gain" : nullptr}) {
            if (!plugin) continue;
            model::FxInstance fx;
            fx.plugin.id = plugin;
            if (std::string_view(plugin) == "com.suppleaudio.test.gain")
                fx.patch =
                    json::parse(
                        R"({"schema":"supple.test-gain-patch/1.0","params":{"latency":"short"}})")
                        .value();
            const auto id = edit.create(fx);
            edit.modify<model::Track>(track, [&](auto& tr) { tr.chain.push_back(id); });
        }
        model::MidiSource midi;
        midi.sequence.ppq = 960;
        midi.sequence.length = 1920;
        midi.sequence.notes.push_back({0, 960, 2, 60, 100, 0});
        model::Take take;
        take.source = edit.create(midi);
        model::Item item;
        item.track = track;
        item.length = 2;
        item.takes = {edit.create(take)};
        item.activeTake = item.takes[0];
        edit.create(item);
        model::Route send;
        send.from.track = track;
        send.to.midiDevice = "sYnTh";
        send.midi = model::MidiRouting{3, 5};
        send.tap = tap;
        route = edit.create(send);
        auto result = requireValue(edit.commit());
        value = result;
    }
};
void run(Engine& engine, DummyBackend& backend, bool anticipative, unsigned cycles) {
    for (unsigned i = 0; i < cycles; ++i) {
        if (anticipative) REQUIRE(engine.awaitRendered(4096));
        backend.run(1);
    }
}
std::vector<std::int64_t> events(const DummyBackend& backend, std::uint8_t status) {
    std::vector<std::int64_t> frames;
    for (const auto& e : backend.midiCapture())
        if (e.event.bytes[0] == status) frames.push_back(e.frame);
    return frames;
}
MidiPortPreferences outputSettings(double offset = 0, bool enabled = true, bool reset = true) {
    auto j = json::Value::object(
        {{"offset_ms", offset}, {"enabled", enabled}, {"reset_on_stop", reset}});
    return {{"Synth", j}};
}
}  // namespace
TEST_CASE(
    "hardware MIDI: timing, negative lead, compensated taps and audio null in both executors") {
    for (bool anticipative : {false, true})
        for (auto tap : {model::Tap::PreFx, model::Tap::PreFader, model::Tap::PostFader})
            for (int latency : {48, -96})
                for (double offset : {-.5, 1.5}) {
                    CAPTURE(anticipative);
                    CAPTURE(tap);
                    CAPTURE(latency);
                    Session session(tap);
                    auto pool = makePool();
                    MediaCache media;
                    auto referencePool = makePool();
                    auto offline = requireValue(renderOffline(
                        session.value, referencePool, {.startSeconds = 0, .endSeconds = .1}));
                    DummyBackend backend({.captureFrames = 8192,
                                          .midiOutputPorts = {"Synth"},
                                          .midiOutputLatency = {latency}});
                    Engine engine(pool, media,
                                  {.anticipative = anticipative,
                                   .renderBlock = 64,
                                   .renderAheadMs = 10,
                                   .workers = 0});
                    REQUIRE(engine.start(
                        backend, {.sampleRate = 48000, .blockSize = 64, .midiOutputs = true}));
                    engine.setMidiPreferences({}, outputSettings(offset));
                    REQUIRE(engine.load(session.value));
                    engine.play();
                    run(engine, backend, anticipative, 100);
                    const auto notes = events(backend, 0x94);
                    REQUIRE(notes.size() == 1);
                    // Source latency is compensated before the port's signed latency/offset.
                    CHECK(notes[0] == std::int64_t(engine.outputLatency()) + latency +
                                          time::samplesAt(offset / 1000., 48000));
                    const auto delay = engine.outputLatency();
                    for (std::size_t c = 0; c < 2; ++c)
                        for (std::size_t f = 0; f < 4800; ++f)
                            if (backend.capture().channels[c][f + delay] !=
                                offline.audio.channels[c][f]) {
                                CHECK(backend.capture().channels[c][f + delay] ==
                                      offline.audio.channels[c][f]);
                                break;
                            }
                    engine.stop();
                    CHECK_FALSE(events(backend, 0x84).empty());
                }
}
TEST_CASE("hardware MIDI: mute, route removal, disable, stop, locate and missing ports") {
    for (bool anticipative : {false, true})
        for (int action = 0; action < 6; ++action) {
            CAPTURE(anticipative);
            CAPTURE(action);
            Session session;
            auto [pool, media, backend, engine] =
                ManualRig({.anticipative = anticipative,
                           .renderBlock = 64,
                           .renderAheadMs = 10,
                           .workers = 0},
                          {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
            REQUIRE(engine.load(session.value));
            engine.play();
            run(engine, backend, anticipative, 5);
            REQUIRE(events(backend, 0x94).size() == 1);
            if (action == 0) {
                model::EditTxn edit(session.value, 2);
                edit.remove<model::Route>(session.route);
                REQUIRE(engine.load(edit.commit().value()));
            }
            if (action == 1) {
                engine.setMidiPreferences({}, outputSettings(0, false));
                REQUIRE(engine.load(session.value));
                backend.run(1);  // disable gates the next callback, before the render horizon
                CHECK_FALSE(events(backend, 0x84).empty());
            }
            if (action == 2) engine.pause();
            if (action == 3) engine.seek(1.0);
            if (action == 4) {
                model::EditTxn edit(session.value, 2);
                edit.modify<model::Route>(session.route, [](auto& r) { r.mute = true; });
                REQUIRE(engine.load(edit.commit().value()));
            }
            if (action == 5) {
                model::EditTxn edit(session.value, 2);
                auto other = *session.value.tracks.find(session.track);
                other.chain.clear();
                other.name = "Other source";
                for (const auto fx : session.value.tracks.find(session.track)->chain)
                    other.chain.push_back(edit.create(*session.value.fx.find(fx)));
                const auto source = edit.create(other);
                edit.modify<model::Track>(model::kMaster,
                                          [&](auto& m) { m.children.push_back(source); });
                edit.modify<model::Route>(session.route, [&](auto& r) { r.from.track = source; });
                REQUIRE(engine.load(edit.commit().value()));
            }
            if (anticipative && (action == 0 || action == 1 || action == 4 || action == 5))
                REQUIRE(engine.awaitPlan());
            run(engine, backend, anticipative, 100);
            CHECK_FALSE(events(backend, 0x84).empty());
            engine.stop();
        }
    for (auto tap : {model::Tap::PostFader, model::Tap::PreFx}) {
        Session session(tap, true);
        auto [pool, media, backend, engine] =
            ManualRig({.anticipative = false, .workers = 0}, {.blockSize = 64, .midiOutputs = true},
                      {.midiOutputPorts = {"Synth"}});
        REQUIRE(engine.load(session.value));
        engine.play();
        backend.run(5);
        CHECK(events(backend, 0x94).empty() == (tap == model::Tap::PostFader));
        engine.stop();
    }
    Session session;
    auto [pool, media, backend, engine] = ManualRig({.anticipative = false, .workers = 0}, {});
    REQUIRE(engine.load(session.value));
    CHECK(std::any_of(engine.warnings().begin(), engine.warnings().end(),
                      [](const auto& w) { return w.find("is absent") != std::string::npos; }));
    engine.stop();
}
TEST_CASE("hardware MIDI: reset preference retains held notes until engine shutdown") {
    Session session;
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false, .workers = 0}, {.blockSize = 64, .midiOutputs = true},
                  {.midiOutputPorts = {"Synth"}});
    engine.setMidiPreferences({}, outputSettings(0, true, false));
    REQUIRE(engine.load(session.value));
    engine.play();
    backend.run(5);
    engine.pause();
    backend.run(5);
    CHECK(events(backend, 0x84).empty());
    engine.stop();
    CHECK_FALSE(events(backend, 0x84).empty());
}
TEST_CASE("hardware MIDI: input offsets carry across cycles, clamp advances and respect disable") {
    auto runtime = std::make_unique<engine::detail::HardwareMidiRuntime>();
    engine::detail::Plan plan;
    plan.rate = 48000;
    DummyBackend backend({});
    REQUIRE(backend.start({.blockSize = 64}, [](auto, auto, auto) {}));
    const std::array<MidiInputEvent, 2> raw{
        {{10, 0, 3, {0x90, 60, 100}}, {20, 1, 3, {0x90, 61, 100}}}};
    plan.midiInputsSettings[0].offsetMs = 2;
    plan.midiInputsSettings[1].offsetMs = -1;
    runtime->begin(backend.midi(), 64);
    auto first = runtime->input(raw, &plan, {});
    REQUIRE(first.size() == 1);
    CHECK(first[0].frame == 0);
    CHECK(first[0].port == 1);
    runtime->finish(nullptr, 0, 64, false);
    runtime->begin(backend.midi(), 64);
    auto second = runtime->input({}, &plan, {});
    REQUIRE(second.size() == 1);
    CHECK(second[0].frame == 42);
    plan.midiInputsSettings[0].enabled = false;
    CHECK(runtime->input(raw, &plan, {}).size() == 1);
    backend.stop();
}
TEST_CASE("hardware MIDI: machine preferences, commands and project save/reopen") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("midi-hardware-" + std::to_string(test::processId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    AppOptions options;
    options.workdir = dir;
    options.midiPortsFile = dir / "midi_ports.json";
    auto app = EngineApp::create(options);
    REQUIRE(app);
    REQUIRE((*app)->setMidiPreferences({{"Keys", json::Value::object()}},
                                       {{"Synth", json::Value::object()}}, false));
    {
        EngineRegistry registry;
        cmd::Dispatcher bus(registry, **app);
        auto call = [&](const char* command, const std::string& args) {
            return requireValue(bus.execute(
                {command, json::parse(args).value(), {cmd::Origin::Type::Ui, "test", {}}}));
        };
        call("midi.outputs.set",
             R"({"port":"sYnTh","enabled":false,"offset_ms":-2,"reset_on_stop":false})");
        call("midi.inputs.set", R"({"port":"Keys","offset_ms":3})");
        CHECK_FALSE((*app)->midiOutputsPreferences().contains("sYnTh"));
        auto unknown =
            requireError(bus.execute({"midi.outputs.set",
                                      json::parse(R"({"port":"typo","enabled":false})").value(),
                                      {cmd::Origin::Type::Ui, "test", {}}}));
        CHECK(unknown.hint.find("Synth") != std::string::npos);
        auto ambiguous = (*app)->midiOutputsPreferences();
        ambiguous["synth"] = json::Value::object();
        REQUIRE((*app)->setMidiPreferences((*app)->midiInputsPreferences(), ambiguous, false));
        CHECK_FALSE((*app)->setMidiPort(true, "Synth", json::Value::object()));
        ambiguous.erase("synth");
        REQUIRE((*app)->setMidiPreferences((*app)->midiInputsPreferences(), ambiguous, false));
        const auto track = call("track.add", R"({"name":"Hardware source"})")["track"].asString();
        const auto send =
            call(
                "route.add",
                R"({"from":")" + track +
                    R"(","to_midi":"Synth","midi":{"from_channel":3,"to_channel":5},"tap":"pre_fx"})")
                ["id"]
                    .asString();
        const auto file = dir / "hardware.json";
        const auto pathArgs =
            json::writeCanonical([&] { return json::Value::object({{"path", file.string()}}); }());
        call("project.save", pathArgs);
        call("project.new", "{}");
        call("project.open", pathArgs);
        const auto* route = (*app)->head().routes.find(*model::Id::parse(send));
        REQUIRE(route);
        CHECK(route->to.midiDevice == "Synth");
        CHECK(route->midi->toChannel == 5);
        auto records = (*app)->midiOutputsPreferences();
        records["Synth"]["clock"] = true;
        REQUIRE((*app)->setMidiPreferences((*app)->midiInputsPreferences(), records));
    }
    const auto saved = requireValue(readFile(options.midiPortsFile));
    const auto prefs = requireValue(
        json::parse(std::string_view(reinterpret_cast<const char*>(saved.data()), saved.size())));
    CHECK(prefs.find("schema")->asString() == "supple.midi_ports/1.0");
    app->reset();
    app = EngineApp::create(options);
    REQUIRE(app);
    CHECK(midiPortSettings((*app)->midiOutputsPreferences(), "Synth").offsetMs == -2);
    CHECK((*app)->midiOutputsPreferences().at("Synth").find("clock")->asBool());
    CHECK_FALSE(
        parseMidiPortPreferences(json::parse(R"({"Synth":{"offset_ms":1001}})").value(), true));
    // A canonical session round trip retains the hardware endpoint and MIDI channel controls.
    Session session;
    auto encoded = model::projectToJson(session.value);
    auto decoded = requireValue(model::projectFromJson(encoded));
    CHECK(decoded.routes.find(session.route)->to.midiDevice ==
          session.value.routes.find(session.route)->to.midiDevice);
    encoded["routes"][session.route.str()]["from"] =
        json::parse(R"({"midi_device":"Keys"})").value();
    CHECK_FALSE(model::projectFromJson(encoded));
    app->reset();
    std::filesystem::remove_all(dir);
}

TEST_CASE("hardware MIDI: rack Note Out reaches a named output in both executors") {
    for (bool anticipative : {false, true}) {
        Session base(model::Tap::PreFx, false, false);
        model::EditTxn edit(base.value, 2);
        const auto rack = edit.create(model::Rack{base.track, "Hardware rack"});
        auto module = [&](std::string_view type) {
            model::RackModule m;
            m.rack = rack;
            m.type = std::string(type);
            m.version = "1.0.0";
            return edit.create(m);
        };
        const auto notes = module(model::kNotesModule), out = module(model::kNotesOutModule);
        edit.modify<model::RackModule>(out, [](auto& m) { m.params["channel"] = 3; });
        for (const auto* port : {"pitch", "gate", "velocity"})
            edit.create(model::Cable{{notes, port}, {out, port}, std::nullopt, ""});
        edit.modify<model::Route>(base.route, [&](auto& r) {
            r.from = {};
            r.from.module = out;
        });
        const auto s = requireValue(edit.commit());
        auto pool = makePool();
        MediaCache media;
        DummyBackend backend({.midiOutputPorts = {"Synth"}});
        Engine engine(
            pool, media,
            {.anticipative = anticipative, .renderBlock = 64, .renderAheadMs = 10, .workers = 0});
        REQUIRE(engine.start(backend, {.blockSize = 64, .midiOutputs = true}));
        REQUIRE(engine.load(s));
        engine.play();
        run(engine, backend, anticipative, 10);
        REQUIRE(events(backend, 0x94).size() == 1);
        CHECK(events(backend, 0x94)[0] == engine.outputLatency());
        engine.stop();
        CHECK_FALSE(events(backend, 0x84).empty());
    }
}

TEST_CASE("hardware MIDI: a rack Note Out sends its notes' pressure, also when it is unmuted") {
    for (bool anticipative : {false, true})
        for (bool late : {false, true}) {
            CAPTURE(anticipative);
            CAPTURE(late);
            Session base(model::Tap::PreFx, false, false);
            model::EditTxn edit(base.value, 2);
            const auto rack = edit.create(model::Rack{base.track, "Hardware rack"});
            auto module = [&](std::string_view type) {
                model::RackModule m;
                m.rack = rack;
                m.type = std::string(type);
                m.version = "1.0.0";
                return edit.create(m);
            };
            const auto notes = module(model::kNotesModule), out = module(model::kNotesOutModule);
            edit.modify<model::RackModule>(out, [](auto& m) { m.params["channel"] = 3; });
            for (const auto* port : {"pitch", "gate", "velocity"})
                edit.create(model::Cable{{notes, port}, {out, port}, std::nullopt, ""});
            edit.create(model::Cable{{notes, "velocity"}, {out, "pressure"}, std::nullopt, ""});
            edit.modify<model::Route>(base.route, [&](auto& r) {
                r.from = {};
                r.from.module = out;
            });
            const auto s = requireValue(edit.commit());
            model::EditTxn off(s, s.version + 1);
            off.modify<model::Route>(base.route, [](auto& r) { r.mute = true; });
            const auto muted = requireValue(off.commit());
            auto pool = makePool();
            MediaCache media;
            DummyBackend backend({.midiOutputPorts = {"Synth"}});
            Engine engine(pool, media,
                          {.anticipative = anticipative,
                           .renderBlock = 64,
                           .renderAheadMs = 10,
                           .workers = 0});
            REQUIRE(engine.start(backend, {.blockSize = 64, .midiOutputs = true}));
            REQUIRE(engine.load(late ? muted : s));
            engine.play();
            run(engine, backend, anticipative, 10);
            if (late) {
                CHECK(events(backend, 0x94).empty());
                CHECK(events(backend, 0xa4).empty());
                REQUIRE(engine.load(s));
                REQUIRE(engine.awaitPlan());
                run(engine, backend, anticipative, 30);
            }
            const auto struck = events(backend, 0x94), pressed = events(backend, 0xa4);
            REQUIRE(struck.size() == 1);
            REQUIRE(pressed.size() == 1);
            CHECK(pressed[0] == struck[0] + (late ? 0 : 1));
            engine.stop();
        }
}

TEST_CASE("hardware MIDI: what is played into a rack reaches an output while stopped") {
    for (bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        Session base(model::Tap::PreFx, false, false);
        model::EditTxn edit(base.value, 2);
        const auto rack = edit.create(model::Rack{base.track, "Hardware rack"});
        auto module = [&](std::string_view type) {
            model::RackModule m;
            m.rack = rack;
            m.type = std::string(type);
            m.version = "1.0.0";
            return edit.create(m);
        };
        const auto notes = module(model::kNotesModule), out = module(model::kNotesOutModule);
        edit.modify<model::RackModule>(notes, [](auto& m) { m.device = "Keyboard"; });
        edit.modify<model::RackModule>(out, [](auto& m) { m.params["channel"] = 3; });
        for (const auto* port : {"pitch", "gate", "velocity"})
            edit.create(model::Cable{{notes, port}, {out, port}, std::nullopt, ""});
        edit.modify<model::Route>(base.route, [&](auto& r) {
            r.from = {};
            r.from.module = out;
        });
        const auto s = requireValue(edit.commit());
        auto pool = makePool();
        MediaCache media;
        DummyBackend backend({.midiOutputPorts = {"Synth"},
                              .midiPorts = {"Keyboard"},
                              .midi = [](auto& events, unsigned, std::int64_t frame) {
                                  if (frame == 64) events.push_back({7, 0, 3, {0x90, 60, 100}});
                                  if (frame == 640) events.push_back({9, 0, 3, {0x80, 60, 0}});
                              }});
        Engine engine(
            pool, media,
            {.anticipative = anticipative, .renderBlock = 64, .renderAheadMs = 10, .workers = 0});
        REQUIRE(engine.start(backend, {.blockSize = 64, .midiInputs = true, .midiOutputs = true}));
        REQUIRE(engine.load(s));
        REQUIRE(engine.awaitPlan());
        run(engine, backend, anticipative, 100);
        CHECK(events(backend, 0x94) == std::vector<std::int64_t>{64 + 7});
        CHECK(events(backend, 0x84) == std::vector<std::int64_t>{640 + 9});
        engine.stop();
    }
}

TEST_CASE("hardware MIDI: a stop ends what a rack's Note Out holds, on every port") {
    // The rack begins afresh with the next start, so nothing else would end it.
    for (bool anticipative : {false, true})
        for (bool reset : {false, true}) {
            CAPTURE(anticipative);
            CAPTURE(reset);
            Session base(model::Tap::PreFx, false, false);
            model::EditTxn edit(base.value, 2);
            const auto rack = edit.create(model::Rack{base.track, "Hardware rack"});
            auto module = [&](std::string_view type) {
                model::RackModule m;
                m.rack = rack;
                m.type = std::string(type);
                m.version = "1.0.0";
                return edit.create(m);
            };
            const auto notes = module(model::kNotesModule), out = module(model::kNotesOutModule);
            edit.modify<model::RackModule>(out, [](auto& m) { m.params["channel"] = 3; });
            for (const auto* port : {"pitch", "gate", "velocity"})
                edit.create(model::Cable{{notes, port}, {out, port}, std::nullopt, ""});
            edit.modify<model::Route>(base.route, [&](auto& r) {
                r.from = {};
                r.from.module = out;
            });
            const auto s = requireValue(edit.commit());
            auto pool = makePool();
            MediaCache media;
            DummyBackend backend({.midiOutputPorts = {"Synth"}});
            Engine engine(pool, media,
                          {.anticipative = anticipative,
                           .renderBlock = 64,
                           .renderAheadMs = 10,
                           .workers = 0});
            REQUIRE(engine.start(backend, {.blockSize = 64, .midiOutputs = true}));
            engine.setMidiPreferences({}, outputSettings(0, true, reset));
            REQUIRE(engine.load(s));
            engine.play();
            run(engine, backend, anticipative, 10);
            REQUIRE(events(backend, 0x94).size() == 1);
            CHECK(events(backend, 0x84).empty());
            engine.pause();
            run(engine, backend, anticipative, 100);
            CHECK(events(backend, 0x84).size() == 1);
            CHECK(events(backend, 0x94).size() == 1);
            engine.stop();
        }
}

TEST_CASE("hardware MIDI: what a rack's Note Out lets go of while the renderer finds its place") {
    // The callback goes on meanwhile, and nothing of the rack is heard until then. A port that
    // doesn't reset has no other end of the note.
    Session base(model::Tap::PreFx, false, false);
    model::EditTxn edit(base.value, 2);
    const auto rack = edit.create(model::Rack{base.track, "Hardware rack"});
    auto module = [&](std::string_view type) {
        model::RackModule m;
        m.rack = rack;
        m.type = std::string(type);
        m.version = "1.0.0";
        return edit.create(m);
    };
    const auto notes = module(model::kNotesModule), out = module(model::kNotesOutModule);
    edit.modify<model::RackModule>(out, [](auto& m) { m.params["channel"] = 3; });
    for (const auto* port : {"pitch", "gate", "velocity"})
        edit.create(model::Cable{{notes, port}, {out, port}, std::nullopt, ""});
    edit.modify<model::Route>(base.route, [&](auto& r) {
        r.from = {};
        r.from.module = out;
    });
    // Armed, it runs in the callback.
    edit.modify<model::Track>(base.track, [](auto& t) { t.record.armed = true; });
    const auto s = requireValue(edit.commit());
    // The renderer asks it until the engine is gone.
    struct Between {
        DummyBackend* device = nullptr;
        std::atomic<bool> armed{false};
        std::atomic<bool> done{false};
    } between;
    auto pool = makePool();
    MediaCache media;
    DummyBackend backend({.midiOutputPorts = {"Synth"}});
    Engine engine(pool, media,
                  {.anticipative = true, .renderBlock = 64, .renderAheadMs = 10, .workers = 0});
    between.device = &backend;
    using PassStep = EngineTestAccess::PassStep;
    EngineTestAccess::whileItMoves(
        engine,
        [](void* context, PassStep at) {
            auto& b = *static_cast<Between*>(context);
            if (at != PassStep::Placed || !b.armed.load() || b.done.load()) return;
            b.device->run(10);
            b.done.store(true);
            b.done.notify_one();
        },
        nullptr, &between);
    REQUIRE(engine.start(backend, {.blockSize = 64, .midiOutputs = true}));
    engine.setMidiPreferences({}, outputSettings(0, true, false));
    REQUIRE(engine.load(s));
    engine.play();
    run(engine, backend, true, 10);
    REQUIRE(events(backend, 0x94).size() == 1);
    REQUIRE(events(backend, 0x84).empty());
    between.armed = true;
    engine.pause();
    between.done.wait(false);
    run(engine, backend, true, 100);
    CHECK(events(backend, 0x84).size() == 1);
    CHECK(events(backend, 0x94).size() == 1);
    engine.stop();
}

TEST_CASE("hardware MIDI: route and source mute automation follow compensated MIDI time") {
    for (bool anticipative : {false, true})
        for (bool sourceMute : {false, true}) {
            Session base;
            model::EditTxn edit(base.value, 2);
            // A slower sibling pads this source's input by 64 frames.
            model::Track slow;
            slow.parent = model::kMaster;
            const auto sibling = edit.create(slow);
            edit.modify<model::Track>(model::kMaster,
                                      [&](auto& master) { master.children.push_back(sibling); });
            for (const auto& fx : base.value.fx)
                if (fx.value->plugin.id == "com.suppleaudio.test.gain")
                    for (int i = 0; i < 2; ++i) {
                        const auto id = edit.create(*fx.value);
                        edit.modify<model::Track>(sibling, [&](auto& t) { t.chain.push_back(id); });
                    }
            model::Envelope lane;
            lane.target = {sourceMute ? base.track : base.route, "mute"};
            lane.timebase = model::Timebase::Time;
            lane.points = {{0, 0, model::PointShape::Square, 0},
                           {96. / 48000, 1, model::PointShape::Square, 0}};
            edit.create(lane);
            const auto s = requireValue(edit.commit());
            auto [pool, media, backend, engine] =
                ManualRig({.anticipative = anticipative,
                           .renderBlock = 64,
                           .renderAheadMs = 10,
                           .workers = 0},
                          {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
            REQUIRE(engine.load(s));
            engine.play();
            run(engine, backend, anticipative, 30);
            REQUIRE(events(backend, 0x94).size() == 1);
            CHECK(events(backend, 0x94)[0] == engine.outputLatency());
            const auto offs = events(backend, 0x84);
            REQUIRE(offs.size() == 1);
            CHECK(offs[0] == engine.outputLatency() + 96);
            engine.stop();
        }
}

TEST_CASE("hardware MIDI: mutes are drawn where the song is that the notes belong to, in a loop") {
    // A loop of an eighth of a second with a note 50 frames after its start and one 25 before its
    // end, less than any latency here. One lane mutes only the loop's last 100 frames, the other
    // all that lies outside of it.
    struct Case {
        bool own, sibling;
        double rate;
    };
    constexpr std::int64_t kFrom = 24000, kTo = 30000;
    for (const bool anticipative : {false, true})
        for (const Case& c : {Case{false, false, 1}, Case{true, false, 1}, Case{false, true, 1},
                              Case{true, true, 1}, Case{true, true, 1.25}})
            for (const std::string_view what : {"route", "track", "vca"})
                for (const bool within : {false, true}) {
                    CAPTURE(anticipative);
                    CAPTURE(c.own);
                    CAPTURE(c.sibling);
                    CAPTURE(c.rate);
                    INFO(std::string(what));
                    CAPTURE(within);
                    Session base(model::Tap::PostFader, false, c.own);
                    model::EditTxn edit(base.value, 2);
                    auto project = edit.project();
                    project.playrate = {c.rate, false};
                    edit.setProject(project);
                    if (c.sibling) {
                        model::Track slow;
                        slow.parent = model::kMaster;
                        const auto sibling = edit.create(slow);
                        edit.modify<model::Track>(model::kMaster, [&](auto& master) {
                            master.children.push_back(sibling);
                        });
                        for (int i = 0; i < 2; ++i)
                            addFx(edit, sibling, fxOf("com.suppleaudio.test.gain", true));
                    }
                    const auto item = base.value.items.begin()->value->takes.front();
                    edit.modify<model::MidiSource>(
                        *base.value.takes.find(item)->source, [](auto& source) {
                            source.sequence.notes = {{962, 40, 2, 60, 100, 0},
                                                     {1199, 1, 2, 72, 100, 0}};
                        });
                    model::Envelope lane;
                    lane.target = {base.route, "mute"};
                    if (what == "track") lane.target = {base.track, "mute"};
                    if (what == "vca") {
                        model::TrackGroup group;
                        group.members = {base.track};
                        group.vca = model::Vca{};
                        lane.target = {edit.create(group), "mute"};
                    }
                    lane.timebase = model::Timebase::Time;
                    const auto point = [&](std::int64_t frame, bool muted) {
                        lane.points.push_back(
                            {double(frame) / 48000, muted ? 1. : 0., model::PointShape::Square, 0});
                    };
                    point(0, !within);
                    point(within ? kTo - 100 : kFrom, within);
                    point(kTo, !within);
                    edit.create(lane);
                    const auto s = requireValue(edit.commit());
                    auto [pool, media, backend, engine] = ManualRig(
                        {.anticipative = anticipative,
                         .renderBlock = 64,
                         .renderAheadMs = 10,
                         .workers = 0},
                        {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                    REQUIRE(engine.load(s));
                    engine.setLoop(double(kFrom) / 48000, double(kTo) / 48000, true);
                    engine.seek(double(kFrom) / 48000);
                    engine.play();
                    const auto length = std::llround(double(kTo - kFrom) / c.rate);
                    run(engine, backend, anticipative,
                        static_cast<unsigned>((3 * length + 1000) / 64));
                    std::vector<std::pair<std::int64_t, int>> heard, expected;
                    for (const auto& e : backend.midiCapture())
                        if (e.event.bytes[0] == 0x94) heard.push_back({e.frame, e.event.bytes[1]});
                    const auto at = [&](std::int64_t pass, std::int64_t frame) {
                        return engine.outputLatency() + pass * length +
                               static_cast<std::int64_t>(std::ceil(double(frame) / c.rate));
                    };
                    for (std::int64_t pass = 0; pass < 3; ++pass) {
                        expected.emplace_back(at(pass, 50), 60);
                        if (!within) expected.emplace_back(at(pass, kTo - kFrom - 25), 72);
                    }
                    std::erase_if(heard, [&](const auto& e) {
                        return e.first >= engine.outputLatency() + 3 * length;
                    });
                    CHECK(heard == expected);
                    engine.stop();
                }
}

TEST_CASE("hardware MIDI: existing channel input monitoring reaches output while stopped") {
    for (bool anticipative : {false, true})
        for (bool reset : {false, true})
            for (double offset : {0., 100.}) {
                CAPTURE(anticipative);
                CAPTURE(reset);
                CAPTURE(offset);
                Session base(model::Tap::PreFx, false, false);
                model::EditTxn edit(base.value, 2);
                model::Route input;
                input.from.midiDevice = "Keyboard";
                input.to.track = base.track;
                input.midi = model::MidiRouting{0, 3};
                const auto id = edit.create(input);
                edit.modify<model::Track>(base.track, [&](auto& t) {
                    t.record.armed = true;
                    t.record.monitor = model::Monitor::On;
                    t.record.input = id;
                    t.record.midiInput = id;
                });
                const auto s = requireValue(edit.commit());
                auto pool = makePool();
                MediaCache media;
                DummyBackend backend({.midiOutputPorts = {"Synth"},
                                      .midiPorts = {"Keyboard"},
                                      .midi = [](auto& events, unsigned, std::int64_t frame) {
                                          if (frame == 0)
                                              events.push_back({7, 0, 3, {0x90, 60, 100}});
                                          if (frame == 64)
                                              events.push_back({9, 0, 3, {0x80, 60, 0}});
                                      }});
                Engine engine(pool, media,
                              {.anticipative = anticipative,
                               .renderBlock = 64,
                               .renderAheadMs = 10,
                               .workers = 0});
                REQUIRE(engine.start(backend,
                                     {.blockSize = 64, .midiInputs = true, .midiOutputs = true}));
                engine.setMidiPreferences({}, outputSettings(offset, true, reset));
                REQUIRE(engine.load(s));
                REQUIRE(engine.awaitPlan());
                run(engine, backend, anticipative, 100);
                REQUIRE(events(backend, 0x94).size() == 1);
                CHECK(events(backend, 0x94)[0] == 7 + time::samplesAt(offset / 1000., 48000));
                REQUIRE(events(backend, 0x84).size() == 1);
                CHECK(events(backend, 0x84)[0] == 73 + time::samplesAt(offset / 1000., 48000));
                engine.stop();
            }
}

TEST_CASE("hardware MIDI: a key held just before its route is muted sounds once while stopped") {
    // Every block of a stopped song begins at the same place, and the mute is within it.
    for (const bool anticipative : {false, true})
        for (const bool route : {true, false}) {
            CAPTURE(anticipative);
            CAPTURE(route);
            Session base(model::Tap::PostFader, false, false);
            model::EditTxn edit(base.value, 2);
            model::Route input;
            input.from.midiDevice = "Keyboard";
            input.to.track = base.track;
            input.midi = model::MidiRouting{0, 3};
            const auto id = edit.create(input);
            edit.modify<model::Track>(base.track, [&](auto& t) {
                t.record.armed = true;
                t.record.monitor = model::Monitor::On;
                t.record.input = id;
                t.record.midiInput = id;
            });
            model::Envelope mute;
            mute.target = {route ? base.route : base.track, "mute"};
            mute.points = {{0, 0, model::PointShape::Square}, {4, 1, model::PointShape::Square}};
            edit.create(mute);
            auto pool = makePool();
            MediaCache media;
            DummyBackend backend({.midiOutputPorts = {"Synth"},
                                  .midiPorts = {"Keyboard"},
                                  .midi = [](auto& events, unsigned, std::int64_t frame) {
                                      if (frame == 640)
                                          events.push_back({7, 0, 3, {0x90, 60, 100}});
                                      if (frame == 6400) events.push_back({9, 0, 3, {0x80, 60, 0}});
                                  }});
            Engine engine(pool, media,
                          {.anticipative = anticipative, .renderBlock = 64, .workers = 0});
            REQUIRE(
                engine.start(backend, {.blockSize = 64, .midiInputs = true, .midiOutputs = true}));
            REQUIRE(engine.load(requireValue(edit.commit())));
            REQUIRE(engine.awaitPlan());
            engine.seek(2.0 - 32.0 / 48000);
            run(engine, backend, anticipative, 150);
            CHECK(events(backend, 0x94) == std::vector<std::int64_t>{647});
            CHECK(events(backend, 0x84) == std::vector<std::int64_t>{6409});
            engine.stop();
        }
}
TEST_CASE("hardware MIDI: negative lead preserves the audio tail across a seek") {
    for (bool anticipative : {false, true}) {
        Session session(model::Tap::PreFx, false, false);
        auto pool = makePool();
        MediaCache media;
        DummyBackend backend({.captureFrames = 14000, .midiOutputPorts = {"Synth"}});
        Engine engine(
            pool, media,
            {.anticipative = anticipative, .renderBlock = 64, .renderAheadMs = 10, .workers = 0});
        REQUIRE(engine.start(backend, {.blockSize = 64, .midiOutputs = true}));
        engine.setMidiPreferences({}, outputSettings(-20));
        REQUIRE(engine.load(session.value));
        CHECK(engine.midiLeadForOffset(0, -20) == 960);
        engine.play();
        run(engine, backend, anticipative, 100);
        engine.seek(0);
        run(engine, backend, anticipative, 100);
        engine.stop();
        std::size_t longest = 0, zeros = 0;
        const auto& audio = backend.capture().channels[0];
        for (std::size_t f = 6000; f < 8500; ++f) {
            zeros = audio[f] == 0 ? zeros + 1 : 0;
            longest = std::max(longest, zeros);
        }
        CHECK(longest <= 1);
    }
}
TEST_CASE("hardware MIDI: prepared audio history survives stop, wrap and lead changes") {
    auto runtime = std::make_unique<engine::detail::HardwareMidiRuntime>();
    runtime->prepare(48000, 1);
    runtime->ensureHistory();
    DummyBackend backend({});
    REQUIRE(backend.start({.blockSize = 64}, [](auto, auto, auto) {}));
    engine::detail::Plan plan;
    plan.hardwareLead = 960;
    plan.generation = 1;
    std::array<float, 64> signal;
    float* out[] = {signal.data()};
    auto cycle = [&](bool playing, std::uint64_t epoch) {
        signal.fill(1);
        runtime->begin(backend.midi(), 64);
        runtime->collect(plan, 0, 64, 0, playing, epoch);
        runtime->finish(out, 1, 64, false);
    };
    for (int i = 0; i < 100; ++i) cycle(true, 1);
    for (const auto epoch : {2, 3, 4}) {
        cycle(false, epoch);
        for (float sample : signal) CHECK(sample == 1);
        cycle(true, epoch);
        for (float sample : signal) CHECK(sample == 1);
    }
    plan.hardwareLead = 1920;
    ++plan.generation;
    for (int i = 0; i < 8; ++i) {
        cycle(true, 4);
        for (float sample : signal) CHECK(sample == 1);
    }
    backend.stop();
}

TEST_CASE("hardware MIDI: mix edits retain the plan and update route, source and VCA mutes") {
    for (bool anticipative : {false, true}) {
        Session base;
        model::EditTxn setup(base.value, 2);
        model::TrackGroup controller;
        controller.members = {base.track};
        controller.vca = model::Vca{};
        const auto group = setup.create(controller);
        auto session = setup.commit().value();
        auto pool = makePool();
        MediaCache media;
        DummyBackend backend({.midiOutputPorts = {"Synth"}});
        Engine engine(
            pool, media,
            {.anticipative = anticipative, .renderBlock = 64, .renderAheadMs = 10, .workers = 0});
        REQUIRE(engine.start(backend, {.blockSize = 64, .midiOutputs = true}));
        REQUIRE(engine.load(session));
        engine.play();
        run(engine, backend, anticipative, 5);
        const auto generation = engine.planGeneration();
        auto apply = [&](auto change) {
            model::EditTxn edit(session, session.version + 1);
            change(edit);
            session = edit.commit().value();
            REQUIRE(engine.load(session));
            CHECK(engine.planGeneration() == generation);
            run(engine, backend, anticipative, 5);
        };
        apply([&](auto& e) {
            e.template modify<model::Track>(base.track, [](auto& t) { t.volumeDb = -6; });
        });
        CHECK(engine.mixEdits() == 1);
        for (int kind = 0; kind < 3; ++kind) {
            const auto before = events(backend, 0x84).size();
            auto mute = [&](bool on) {
                apply([&](auto& e) {
                    if (kind == 0)
                        e.template modify<model::Route>(base.route, [&](auto& r) { r.mute = on; });
                    else if (kind == 1)
                        e.template modify<model::Track>(base.track, [&](auto& t) { t.mute = on; });
                    else
                        e.template modify<model::TrackGroup>(group,
                                                             [&](auto& g) { g.vca->mute = on; });
                });
            };
            mute(true);
            CHECK(events(backend, 0x84).size() > before);
            mute(false);
        }
        engine.stop();
    }
}
TEST_CASE("hardware MIDI: scalar playrate edits retain an existing rate plan") {
    Session base;
    model::EditTxn initial(base.value, 2);
    auto project = initial.project();
    project.playrate.rate = .9;
    project.playrate.preservePitch = false;
    initial.setProject(project);
    const auto session = initial.commit().value();
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false, .workers = 0}, {.blockSize = 64, .midiOutputs = true},
                  {.midiOutputPorts = {"Synth"}});
    REQUIRE(engine.load(session));
    const auto generation = engine.planGeneration();
    model::EditTxn changed(session, 3);
    project.playrate.rate = 1.1;
    changed.setProject(project);
    REQUIRE(engine.load(changed.commit().value()));
    CHECK(engine.planGeneration() == generation);
    engine.stop();
}

TEST_CASE("hardware MIDI: plug-in bus output reaches compensated taps and keeps fast mix edits") {
    for (bool anticipative : {false, true})
        for (auto tap : {model::Tap::PreFx, model::Tap::PreFader, model::Tap::PostFader})
            for (int variant : {0, 1, 2, 3}) {
                CAPTURE(anticipative);
                CAPTURE(int(tap));
                CAPTURE(variant);
                Session base(tap);
                model::EditTxn setup(base.value, 2);
                model::FxInstance echo;
                echo.plugin.id = "com.suppleaudio.test.note-echo";
                echo.midiOutput =
                    variant == 1 ? model::MidiOutputMode::Merge : model::MidiOutputMode::Replace;
                echo.bypass = variant == 2;
                const auto fx = setup.create(echo);
                setup.modify<model::Track>(base.track, [&](auto& t) {
                    t.chain.insert(t.chain.begin(), fx);
                    if (variant == 3) t.chainMidi = model::ChainMidi::Instrument;
                });
                auto session = setup.commit().value();
                auto [pool, media, backend, engine] = ManualRig(
                    {.anticipative = anticipative,
                     .renderBlock = 64,
                     .renderAheadMs = 10,
                     .workers = 0},
                    {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                REQUIRE(engine.load(session));
                engine.play();
                run(engine, backend, anticipative, 8);
                const bool generated = tap != model::Tap::PreFx && variant < 2;
                const std::vector<int> expected =
                    generated ? (variant == 1 ? std::vector<int>{60, 67} : std::vector<int>{67})
                              : std::vector<int>{60};
                auto keys = [&](std::uint8_t status) {
                    std::vector<int> result;
                    for (const auto& e : backend.midiCapture())
                        if (e.event.bytes[0] == status) result.push_back(e.event.bytes[1]);
                    std::sort(result.begin(), result.end());
                    return result;
                };
                CHECK(keys(0x94) == expected);  // channel filter 3, remap to 5
                for (const auto frame : events(backend, 0x94))
                    CHECK(frame == engine.outputLatency());
                if (generated) {
                    const auto& capture = backend.midiCapture();
                    CHECK(std::any_of(capture.begin(), capture.end(), [&](const auto& e) {
                        return e.event.bytes[0] == 0xb4 && e.event.bytes[1] == 74 &&
                               e.event.bytes[2] == 100 && e.frame == engine.outputLatency();
                    }));
                }
                const auto generation = engine.planGeneration();
                auto apply = [&](auto change) {
                    model::EditTxn edit(session, session.version + 1);
                    change(edit);
                    session = edit.commit().value();
                    REQUIRE(engine.load(session));
                    CHECK(engine.planGeneration() == generation);
                    run(engine, backend, anticipative, 8);
                };
                apply([&](auto& e) {
                    e.template modify<model::Track>(base.track, [](auto& t) { t.volumeDb = -6; });
                });
                apply([&](auto& e) {
                    e.template modify<model::Route>(base.route, [](auto& r) { r.mute = true; });
                });
                CHECK(keys(0x84) == expected);
                apply([&](auto& e) {
                    e.template modify<model::Route>(base.route, [](auto& r) { r.mute = false; });
                });
                auto restarted = expected;
                restarted.insert(restarted.end(), expected.begin(), expected.end());
                std::sort(restarted.begin(), restarted.end());
                CHECK(keys(0x94) == restarted);
                engine.stop();
                CHECK(keys(0x84) == restarted);
            }
}

TEST_CASE("hardware MIDI: adopting a post-FX route restarts the bus's held output") {
    for (bool anticipative : {false, true})
        for (auto tap : {model::Tap::PreFader, model::Tap::PostFader}) {
            CAPTURE(anticipative);
            CAPTURE(int(tap));
            Session base(model::Tap::PreFx);
            model::EditTxn setup(base.value, 2);
            model::FxInstance echo;
            echo.plugin.id = "com.suppleaudio.test.note-echo";
            const auto fx = setup.create(echo);
            setup.modify<model::Track>(base.track,
                                       [&](auto& t) { t.chain.insert(t.chain.begin(), fx); });
            const auto session = setup.commit().value();
            auto [pool, media, backend, engine] =
                ManualRig({.anticipative = anticipative,
                           .renderBlock = 64,
                           .renderAheadMs = 10,
                           .workers = 0},
                          {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
            REQUIRE(engine.load(session));
            engine.play();
            run(engine, backend, anticipative, 8);
            REQUIRE(events(backend, 0x94).size() == 1);
            model::EditTxn change(session, 3);
            change.modify<model::Route>(base.route, [&](auto& r) { r.tap = tap; });
            REQUIRE(engine.load(change.commit().value()));
            REQUIRE(engine.awaitPlan());
            // Consume the old render-ahead horizon before inspecting the new route.
            run(engine, backend, anticipative, 100);
            std::vector<int> keys;
            for (const auto& e : backend.midiCapture())
                if (e.event.bytes[0] == 0x94) keys.push_back(e.event.bytes[1]);
            CHECK(keys == std::vector<int>{60, 67});
            engine.stop();
        }
}

TEST_CASE("hardware MIDI: reset-off boundaries preserve delayed releases and drop stale onsets") {
    for (bool anticipative : {false, true})
        for (bool locate : {false, true})
            for (bool beforeOnset : {false, true}) {
                CAPTURE(anticipative);
                CAPTURE(locate);
                CAPTURE(beforeOnset);
                Session base;
                auto [pool, media, backend, engine] = ManualRig(
                    {.anticipative = anticipative,
                     .renderBlock = 64,
                     .renderAheadMs = 10,
                     .workers = 0},
                    {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                engine.setMidiPreferences({}, outputSettings(100, true, false));
                REQUIRE(engine.load(base.value));
                engine.play();
                run(engine, backend, anticipative, beforeOnset ? 8 : 383);
                CHECK(events(backend, 0x94).size() == (beforeOnset ? 0 : 1));
                CHECK(events(backend, 0x84).empty());
                if (locate)
                    engine.seek(1);  // beyond this note: no fresh onset after the locate
                else
                    engine.pause();
                run(engine, backend, anticipative, 400);
                CHECK(events(backend, 0x94).size() == (beforeOnset ? 0 : 1));
                CHECK(events(backend, 0x84).size() == (beforeOnset ? 0 : 1));
                for (const auto& e : backend.midiCapture())
                    CHECK_FALSE((e.event.bytes[0] == 0xb4 && e.event.bytes[1] == 123));
                engine.stop();
                CHECK(events(backend, 0x84).size() == (beforeOnset ? 0 : 1));
            }
}

TEST_CASE("hardware MIDI: a start inside a note strikes it, or goes on with the one left ringing") {
    // A note of 24000 frames, left after 6400 by a stop, a seek or both, and
    // come back to inside it. A port that resets had its note-off and is
    // struck again. One that doesn't still sounds it: the start adds nothing,
    // and the note's own release ends it. An onset that the stop took back
    // from the queue (the last offset) never sounded, so it is struck.
    enum class Way { Resume, Seek, SeekStopped };
    for (const bool anticipative : {false, true})
        for (const bool reset : {false, true})
            for (const double offset : {0., 100., 200.})
                for (const Way way : {Way::Resume, Way::Seek, Way::SeekStopped})
                    for (const auto tap : {model::Tap::PreFx, model::Tap::PostFader}) {
                        CAPTURE(anticipative);
                        CAPTURE(reset);
                        CAPTURE(offset);
                        CAPTURE(int(way));
                        CAPTURE(int(tap));
                        Session base(tap);
                        auto [pool, media, backend, engine] = ManualRig(
                            {.anticipative = anticipative,
                             .renderBlock = 64,
                             .renderAheadMs = 10,
                             .workers = 0},
                            {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                        engine.setMidiPreferences({}, outputSettings(offset, true, reset));
                        REQUIRE(engine.load(base.value));
                        engine.play();
                        run(engine, backend, anticipative, 100);
                        const bool struck = offset < 200;
                        CHECK(events(backend, 0x94).size() == (struck ? 1 : 0));
                        if (way != Way::Seek) {
                            engine.pause();
                            run(engine, backend, anticipative, 200);
                            CHECK(events(backend, 0x84).size() == (struck && reset ? 1 : 0));
                        }
                        if (way != Way::Resume) engine.seek(0.25);
                        const std::int64_t back = 64 * (way == Way::Seek ? 100 : 300);
                        engine.play();
                        run(engine, backend, anticipative, 600);
                        const auto on = events(backend, 0x94), off = events(backend, 0x84);
                        CHECK(on.size() == (struck && reset ? 2 : 1));
                        CHECK(on.size() == off.size());
                        // The last release is the note's own, at its place in the song.
                        const std::int64_t left = way == Way::Resume ? 24000 - 6400 : 12000;
                        REQUIRE_FALSE(off.empty());
                        const auto late = std::int64_t(engine.outputLatency()) +
                                          time::samplesAt(offset / 1000., 48000);
                        CHECK(std::abs(off.back() - (back + left + late)) <= 1024);
                        engine.stop();
                        CHECK(events(backend, 0x84).size() == off.size());
                    }
}

TEST_CASE("hardware MIDI: a note left ringing ends where the song starts without it") {
    // A port that doesn't reset, left inside its first note. That rings on
    // while the transport stands, and ends where the song starts again: at a
    // place that holds nothing, and at one where a note of its key begins,
    // which is struck after it.
    for (const bool anticipative : {false, true})
        for (const double offset : {0., 100.})
            for (const bool stopped : {false, true})
                for (const bool again : {false, true})
                    for (const auto tap : {model::Tap::PreFx, model::Tap::PostFader}) {
                        CAPTURE(anticipative);
                        CAPTURE(offset);
                        CAPTURE(stopped);
                        CAPTURE(again);
                        CAPTURE(int(tap));
                        Session base(tap);
                        model::EditTxn edit(base.value, 2);
                        edit.modify<model::MidiSource>(
                            base.value.midi.begin()->id, [](model::MidiSource& source) {
                                source.sequence.notes.push_back({1440, 240, 2, 60, 90, 0});
                            });
                        const auto session = requireValue(edit.commit());
                        auto [pool, media, backend, engine] = ManualRig(
                            {.anticipative = anticipative,
                             .renderBlock = 64,
                             .renderAheadMs = 10,
                             .workers = 0},
                            {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                        engine.setMidiPreferences({}, outputSettings(offset, true, false));
                        REQUIRE(engine.load(session));
                        engine.play();
                        run(engine, backend, anticipative, 100);
                        if (stopped) {
                            engine.pause();
                            run(engine, backend, anticipative, 200);
                        }
                        engine.seek(again ? .75 : .9);
                        if (stopped) run(engine, backend, anticipative, 200);
                        CHECK(events(backend, 0x94).size() == 1);
                        CHECK(events(backend, 0x84).empty());
                        const std::int64_t start = 64 * (stopped ? 500 : 100);
                        engine.play();
                        run(engine, backend, anticipative, 400);
                        const auto on = events(backend, 0x94), off = events(backend, 0x84);
                        const auto late = std::int64_t(engine.outputLatency()) +
                                          time::samplesAt(offset / 1000., 48000);
                        REQUIRE(off.size() == (again ? 2 : 1));
                        REQUIRE(on.size() == (again ? 2 : 1));
                        CHECK(std::abs(off[0] - (start + late)) <= 1024);
                        if (again) {
                            CHECK(off[0] == on[1]);
                            CHECK(off[1] == on[1] + 6000);
                            // In this order: the port has the release first.
                            std::vector<int> order;
                            for (const auto& e : backend.midiCapture())
                                if (e.frame == on[1] && (e.event.bytes[0] & 0x0f) == 4 &&
                                    e.event.bytes[0] < 0xa0)
                                    order.push_back(e.event.bytes[0]);
                            CHECK(order == std::vector<int>{0x84, 0x94});
                        }
                        engine.stop();
                        CHECK(events(backend, 0x84).size() == off.size());
                    }
}

namespace {
// What the port's channel 5 is left with before `frame`: the notes held (keys from 0) and each
// controller's last value (from 1000, the bend 2000, a key's pressure from 3000).
std::map<int, int> leftBefore(const DummyBackend& backend, std::int64_t frame) {
    std::map<int, int> left;
    for (const auto& e : backend.midiCapture()) {
        const auto* b = e.event.bytes;
        if (e.frame >= frame || (b[0] & 15) != 4 || b[0] >= 0xf0) continue;
        if ((b[0] & 0xf0) == 0x90)
            left[b[1]] = b[2];
        else if ((b[0] & 0xf0) == 0x80)
            left.erase(b[1]);
        else if ((b[0] & 0xf0) == 0xb0)
            left[1000 + b[1]] = b[2];
        else if ((b[0] & 0xf0) == 0xe0)
            left[2000] = b[1] | b[2] << 7;
        else if ((b[0] & 0xf0) == 0xa0)
            left[3000 + b[1]] = b[2];
    }
    return left;
}

// `base` with controllers and notes around half a second, on the send's channel.
model::Session movedSession(const Session& base) {
    model::EditTxn edit(base.value, 2);
    edit.modify<model::MidiSource>(base.value.midi.begin()->id, [](model::MidiSource& source) {
        using Kind = midi::ControlKind;
        source.sequence.notes = {{0, 1900, 2, 60, 100, 0}, {600, 1300, 2, 64, 90, 0}};
        source.sequence.controls = {
            {100, Kind::CC, 2, 1, 90},      {120, Kind::PitchBend, 2, 0, 2048},
            {140, Kind::CC, 2, 7, 80},      {300, Kind::CC, 2, 64, 127},
            {500, Kind::CC, 2, 74, 33},     {620, Kind::PolyPressure, 2, 64, 50},
            {700, Kind::PitchBend, 2, 0, 0}};
        source.sequence.canonicalize();
    });
    return requireValue(edit.commit());
}
}  // namespace

TEST_CASE("hardware MIDI: a port has what the song holds where its send is heard again") {
    // Muted, or gone, from 0.15 s to 0.45 s.
    enum class Way { Muted, Gone };
    for (const bool anticipative : {false, true})
        for (const auto tap : {model::Tap::PreFx, model::Tap::PostFader})
            for (const Way way : {Way::Muted, Way::Gone}) {
                CAPTURE(anticipative);
                CAPTURE(int(tap));
                CAPTURE(int(way));
                Session base(tap);
                const auto open = movedSession(base);
                model::EditTxn edit(open, open.version + 1);
                if (way == Way::Muted)
                    edit.modify<model::Route>(base.route, [](auto& r) { r.mute = true; });
                else
                    edit.remove<model::Route>(base.route);
                const auto closed = requireValue(edit.commit());
                std::map<int, int> left[2][2];
                for (const bool cuts : {false, true}) {
                    auto [pool, media, backend, engine] = ManualRig(
                        {.anticipative = anticipative,
                         .renderBlock = 64,
                         .renderAheadMs = 10,
                         .workers = 0},
                        {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                    REQUIRE(engine.load(open));
                    engine.play();
                    run(engine, backend, anticipative, 112);
                    if (cuts) REQUIRE(engine.load(closed));
                    if (cuts) REQUIRE(engine.awaitPlan());
                    run(engine, backend, anticipative, 225);
                    left[cuts][0] = leftBefore(backend, 64 * 337);
                    if (cuts) REQUIRE(engine.load(open));
                    if (cuts) REQUIRE(engine.awaitPlan());
                    run(engine, backend, anticipative, 30);
                    left[cuts][1] = leftBefore(backend, 64 * 367);
                    engine.stop();
                }
                CHECK(left[0][1].size() == 8);
                CHECK(left[1][1] == left[0][1]);
                // It has let go of the notes, the pedal and the wheels.
                CHECK(left[1][0] ==
                      std::map<int, int>{{1001, 0}, {1007, 80}, {1064, 0}, {2000, 8192}});
            }
}

TEST_CASE("hardware MIDI: a port is told what an edit changes of the song's controllers") {
    // At 0.45 s, where the pedal is down or, edited, was never pressed. Nothing else is sent again.
    for (const bool anticipative : {false, true})
        for (const auto tap : {model::Tap::PreFx, model::Tap::PostFader})
            for (const bool pressed : {false, true}) {
                CAPTURE(anticipative);
                CAPTURE(int(tap));
                CAPTURE(pressed);
                const auto with = movedSession(Session(tap));
                model::EditTxn edit(with, with.version + 1);
                edit.modify<model::MidiSource>(
                    with.midi.begin()->id, [](model::MidiSource& source) {
                        std::erase_if(source.sequence.controls,
                                      [](const midi::Control& c) { return c.number == 64; });
                    });
                const auto without = requireValue(edit.commit());
                auto [pool, media, backend, engine] = ManualRig(
                    {.anticipative = anticipative,
                     .renderBlock = 64,
                     .renderAheadMs = 10,
                     .workers = 0},
                    {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                REQUIRE(engine.load(pressed ? without : with));
                engine.play();
                run(engine, backend, anticipative, 337);
                const auto before = backend.midiCapture().size();
                REQUIRE(engine.load(pressed ? with : without));
                REQUIRE(engine.awaitPlan());
                run(engine, backend, anticipative, 30);
                const auto& sent = backend.midiCapture();
                std::vector<std::vector<int>> told;
                for (std::size_t i = before; i < sent.size(); ++i)
                    if (sent[i].event.bytes[0] < 0xf0)
                        told.push_back({sent[i].event.bytes[0], sent[i].event.bytes[1],
                                        sent[i].event.bytes[2]});
                CHECK(told == std::vector<std::vector<int>>{{0xb4, 64, pressed ? 127 : 0}});
                engine.stop();
            }
}

TEST_CASE("hardware MIDI: a start before a wheel was moved finds it at rest") {
    // The port's instrument isn't reset by a seek, as a plug-in is.
    for (const bool anticipative : {false, true})
        for (const bool reset : {false, true})
            for (const bool relayed : {false, true})
                for (const bool stopped : {false, true}) {
                    CAPTURE(anticipative);
                    CAPTURE(reset);
                    CAPTURE(relayed);
                    CAPTURE(stopped);
                    Session base;
                    auto session = movedSession(base);
                    if (relayed) {
                        model::EditTxn edit(session, session.version + 1);
                        const auto second = addChannel(edit);
                        model::Route send;
                        send.from.track = base.track;
                        send.to.track = second;
                        send.midi = model::MidiRouting{};
                        edit.create(send);
                        edit.modify<model::Route>(base.route,
                                                  [&](auto& r) { r.from.track = second; });
                        session = requireValue(edit.commit());
                    }
                    auto [pool, media, backend, engine] = ManualRig(
                        {.anticipative = anticipative,
                         .renderBlock = 64,
                         .renderAheadMs = 10,
                         .workers = 0},
                        {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                    engine.setMidiPreferences({}, outputSettings(0, true, reset));
                    REQUIRE(engine.load(session));
                    engine.play();
                    run(engine, backend, anticipative, 100);
                    CHECK(leftBefore(backend, 6400)[1001] == 90);
                    CHECK(leftBefore(backend, 6400)[2000] == 10240);
                    if (stopped) engine.pause();
                    engine.seek(0.0);
                    engine.play();
                    const auto from = std::int64_t(backend.midiCapture().back().frame);
                    run(engine, backend, anticipative, 100);
                    // Before the song comes to them again.
                    std::int64_t again = std::numeric_limits<std::int64_t>::max();
                    for (const auto& e : backend.midiCapture())
                        if (e.frame > from && e.event.bytes[0] == 0xb4 && e.event.bytes[1] == 1 &&
                            e.event.bytes[2] == 90)
                            again = std::min(again, std::int64_t(e.frame));
                    const auto left = leftBefore(backend, again);
                    CHECK(left.at(1001) == 0);
                    CHECK(left.at(2000) == 8192);
                    CHECK(leftBefore(backend, 64 * 200)[1001] == 90);
                    engine.stop();
                }
}

TEST_CASE("hardware MIDI: startup skips malformed preference records and reports each warning") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("midi-bad-record-" + std::to_string(test::processId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    AppOptions options;
    options.workdir = dir;
    options.midiPortsFile = dir / "midi_ports.json";
    REQUIRE(writeFileAtomic(
        options.midiPortsFile,
        R"({"schema":"supple.midi_ports/1.0","midi_outputs":{"Synth":{"offset_ms":2000},"Drums":{"enabled":false}},"midi_inputs":{"Broken":{"enabled":3},"Keyboard":{"offset_ms":5}}})"));
    auto app = requireValue(EngineApp::create(options));
    CHECK_FALSE(app->midiOutputsPreferences().contains("Synth"));
    CHECK_FALSE(app->midiInputsPreferences().contains("Broken"));
    CHECK_FALSE(midiPortSettings(app->midiOutputsPreferences(), "Drums").enabled);
    CHECK(midiPortSettings(app->midiInputsPreferences(), "Keyboard").offsetMs == 5);
    {
        EngineRegistry registry;
        cmd::Dispatcher bus(registry, *app);
        for (bool output : {false, true}) {
            const auto state =
                requireValue(bus.execute({output ? "midi.outputs.get" : "midi.inputs.get",
                                          json::Value::object(),
                                          {cmd::Origin::Type::Ui, "test", {}}}));
            bool found = false;
            for (const auto& port : state.find("ports")->asArray()) {
                if (port.find("name")->asString() != (output ? "Synth" : "Broken")) continue;
                CHECK(port.find("offset_ms")->asDouble() == 0);
                for (const auto& warning : port.find("warnings")->asArray())
                    if (const auto* code = warning.find("code");
                        code && code->asString() == "midi.preferences") {
                        found = true;
                        CHECK(warning.find("path")->asString().find(
                                  output ? "/midi_outputs/Synth/offset_ms"
                                         : "/midi_inputs/Broken/enabled") == 0);
                    }
            }
            CHECK(found);
        }
        auto edits = json::Value::object({{"offset_ms", 2}});
        REQUIRE(app->setMidiPort(true, "synth", edits));
        CHECK(midiPortSettings(app->midiOutputsPreferences(), "Synth").offsetMs == 2);
        const auto corrected = app->midiPortsState(true);
        for (const auto& port : corrected.asArray())
            for (const auto& warning : port.find("warnings")->asArray())
                CHECK(warning.find("code") == nullptr);
    }
    app.reset();
    std::filesystem::remove_all(dir);
}

TEST_CASE("hardware MIDI: ports that share a name are numbered by what the system knows them by") {
    std::vector<std::string> names{"Keys", "Pads", "Keys", "Keys"};
    numberMidiPorts(names, {"usb#2", "usb#9", "usb#1", "usb#3"});
    CHECK(names == std::vector<std::string>{"Keys (2)", "Pads", "Keys (1)", "Keys (3)"});
    // The same devices listed in another order.
    std::vector<std::string> again{"Keys", "Keys", "Keys", "Pads"};
    numberMidiPorts(again, {"usb#3", "usb#2", "usb#1", "usb#9"});
    CHECK(again == std::vector<std::string>{"Keys (3)", "Keys (2)", "Keys (1)", "Pads"});
    // Not a name another device has. Without a key, the driver's order.
    std::vector<std::string> taken{"Keys (1)", "Keys", "Keys"};
    numberMidiPorts(taken, {"", "", ""});
    CHECK(taken == std::vector<std::string>{"Keys (1)", "Keys (2)", "Keys (3)"});

    // A route to the name reaches all of them, one to a number that port alone.
    CHECK(midiPortMask(names, "Keys") == 0b1101u);
    CHECK(midiPortMask(names, "keys (2)") == 0b0001u);

    CHECK(midiPortFamily("Keys (12)") == "Keys");
    for (const char* own : {"Keys", "Keys (a)", "Keys ()", " (1)", "Keys (1) in", "(1)", ""}) {
        CAPTURE(own);
        CHECK(midiPortFamily(own) == own);
    }
}

TEST_CASE("hardware MIDI: a numbered name means the one device there is of that name") {
    const std::vector<std::string> alone{"Pads", "Keys"}, both{"Keys (1)", "Keys (2)"};
    for (const auto ports : {midiInputPorts, midiOutputPorts}) {
        CHECK(ports(alone, "keys (2)", {"Keys (2)"}) == 0b10u);
        CHECK(ports(both, "Keys (2)", {"Keys (2)"}) == 0b10u);
        CHECK(ports(both, "Keys", {"Keys"}) == 0b11u);
        // Not one of two others, nor a device whose own name ends in a number.
        CHECK(ports({"Keys (1)", "Keys (3)"}, "Keys (2)", {"Keys (2)"}) == 0u);
        CHECK(ports({"Keys", "Keys (1)"}, "Keys (2)", {"Keys (2)"}) == 0u);
        CHECK(ports(alone, "Keys (a)", {"Keys (a)"}) == 0u);
        // One track has it: the one that names it plainly, or else the lowest number.
        CHECK(ports(alone, "Keys (2)", {"Keys (2)", "Keys (1)"}) == 0u);
        CHECK(ports(alone, "Keys (1)", {"Keys (2)", "Keys (1)"}) == 0b10u);
        CHECK(ports(alone, "Keys (1)", {"KEYS", "Keys (1)"}) == 0u);
        CHECK(ports(alone, "Keys", {"Keys", "Keys (1)"}) == 0b10u);
        CHECK(ports(alone, "Keys (1)", {"Pads", "Keys (1)"}) == 0b10u);
    }
    // An input is named by a part, and one that listens to all of them claims none.
    CHECK(midiInputPorts(alone, "Keys (2)", {"key", "Keys (2)"}) == 0u);
    CHECK(midiInputPorts(alone, "Keys (2)", {"*", "", "Keys (2)"}) == 0b10u);
    CHECK(midiInputPorts(alone, "*", {"*"}) == 0b11u);
    CHECK(midiOutputPorts(both, "Key", {"Key"}) == 0u);
}

TEST_CASE("hardware MIDI: a route plays on every port that shares its name") {
    for (const bool anticipative : {false, true})
        for (const char* wanted : {"keys", "Keys (2)"}) {
            CAPTURE(anticipative);
            CAPTURE(wanted);
            Session base;
            model::EditTxn edit(base.value, 2);
            edit.modify<model::Route>(base.route, [&](auto& r) { r.to.midiDevice = wanted; });
            const auto session = requireValue(edit.commit());
            const bool both = std::string_view(wanted) == "keys";
            auto [pool, media, backend, engine] =
                ManualRig({.anticipative = anticipative,
                           .renderBlock = 64,
                           .renderAheadMs = 10,
                           .workers = 0},
                          {.blockSize = 64, .midiOutputs = true},
                          {.midiOutputPorts = {"Keys (1)", "Pads", "Keys (2)"}});
            REQUIRE(engine.load(session));
            for (const auto& warning : engine.warnings()) {
                CAPTURE(warning);
                CHECK(warning.find("absent") == std::string::npos);
            }
            engine.play();
            run(engine, backend, anticipative, 100);
            std::vector<std::vector<std::int64_t>> on(3), off(3);
            const auto listen = [&] {
                for (auto* lists : {&on, &off})
                    for (auto& list : *lists) list.clear();
                for (const auto& e : backend.midiCapture()) {
                    if (e.event.bytes[0] == 0x94) on[e.event.port].push_back(e.frame);
                    if (e.event.bytes[0] == 0x84) off[e.event.port].push_back(e.frame);
                }
            };
            listen();
            CHECK(on[0].size() == (both ? 1 : 0));
            CHECK(on[1].empty());
            CHECK(on[2].size() == 1);
            if (both) CHECK(on[0] == on[2]);
            // Each of them is released, by a mute too.
            model::EditTxn mute(session, 3);
            mute.modify<model::Route>(base.route, [&](auto& r) { r.mute = true; });
            REQUIRE(engine.load(requireValue(mute.commit())));
            run(engine, backend, anticipative, 100);
            listen();
            CHECK(off[0].size() == on[0].size());
            CHECK(off[2].size() == 1);
            engine.stop();
        }
}

TEST_CASE("hardware MIDI: a numbered port is set up by its name's record until it has its own") {
    const engine_fixture::ProcessTempDir dir("midi-numbered-", true);
    AppOptions options;
    options.workdir = dir.path;
    options.midiPortsFile = dir.path / "midi_ports.json";
    REQUIRE(writeFileAtomic(
        options.midiPortsFile,
        R"({"schema":"supple.midi_ports/1.0","midi_outputs":{"Keys":{"offset_ms":4,"clock":true}}})"));
    auto app = requireValue(EngineApp::create(options));
    const auto settings = [&](const char* name) {
        return midiPortSettings(app->midiOutputsPreferences(), name);
    };
    CHECK(settings("Keys (2)").offsetMs == 4);
    CHECK(settings("Keys 2").offsetMs == 0);

    DummyBackend backend({.midiOutputPorts = {"Keys (1)", "Keys (2)"}});
    REQUIRE(app->startEngine(backend, {.midiOutputs = true}));
    const auto listed = [&] {
        std::vector<std::string> names;
        const json::Value state = app->midiPortsState(true);
        for (const auto& port : state.asArray()) names.push_back(port.find("name")->asString());
        return names;
    };
    // The name they share is there with them, not a device that is missing.
    CHECK(listed() == std::vector<std::string>{"Keys (1)", "Keys (2)"});

    REQUIRE(app->setMidiPort(true, "Keys (2)", json::Value::object({{"offset_ms", 0}})));
    CHECK(settings("Keys (2)").offsetMs == 0);
    CHECK(settings("Keys (2)").clock);  // began as a copy
    // Back at every default it still is its own.
    REQUIRE(app->setMidiPort(true, "Keys (2)", json::Value::object({{"clock", false}})));
    CHECK(settings("Keys (2)") == MidiPortSettings{});
    CHECK(settings("Keys (1)").offsetMs == 4);
    CHECK(settings("Keys (1)").clock);
    CHECK(midiPortSettings(loadMidiPorts(options.midiPortsFile).outputs, "Keys (2)") ==
          MidiPortSettings{});
    app->stopEngine();
}

TEST_CASE("hardware MIDI: the routing grid shows a shared name at each of its ports") {
    const engine_fixture::ProcessTempDir dir("midi-grid-", true);
    AppOptions options;
    options.workdir = dir.path;
    auto app = requireValue(EngineApp::create(options));
    EngineRegistry registry;
    cmd::Dispatcher bus(registry, *app);
    const auto run = [&](const char* command, const char* args) {
        return requireValue(bus.execute(
            {command, json::parse(args).value(), {cmd::Origin::Type::Test, "test", {}}}));
    };
    run("track.add", R"({"name":"Keys"})");
    run("route.add", R"({"from":"tr_1","to_midi":"Keys","midi":{}})");
    run("route.add", R"x({"from":"tr_1","to_midi":"Pads (2)","midi":{}})x");
    run("track.set", R"x({"track":"tr_1","record_midi":"Pads (2)"})x");
    DummyBackend backend(
        {.midiOutputPorts = {"Keys (1)", "Keys (2)", "Pads"}, .midiPorts = {"Pads"}});
    REQUIRE(app->startEngine(backend, {.midiInputs = true, .midiOutputs = true}));
    const auto grid = run("route.matrix", R"({"mode":"hardware_midi"})");
    std::vector<std::string> ends, ports;
    for (const auto& send : grid.find("sends")->asArray())
        ends.push_back(send.find("from")->asString() + " > " + send.find("to")->asString());
    CHECK(ends == std::vector<std::string>{"tr_1 > midi_out:Keys (1)", "tr_1 > midi_out:Keys (2)",
                                           "tr_1 > midi_out:Pads", "midi_in:Pads > tr_1"});
    for (const auto& end : grid.find("destinations")->asArray())
        if (end.find("kind")->asString() == "midi_output")
            ports.push_back(end.find("name")->asString());
    // No row for a device that is missing: each name has its ports.
    CHECK(ports == std::vector<std::string>{"Keys (1)", "Keys (2)", "Pads"});
    app->stopEngine();
}

TEST_CASE("hardware MIDI: a port alone with its name goes by the record of the numbered one") {
    const engine_fixture::ProcessTempDir dir("midi-alone-", true);
    AppOptions options;
    options.workdir = dir.path;
    options.midiPortsFile = dir.path / "midi_ports.json";
    REQUIRE(writeFileAtomic(options.midiPortsFile,
                            R"x({"schema":"supple.midi_ports/1.0","midi_outputs":{
            "Keys (2)":{"offset_ms":4,"clock":true,"enabled":false},
            "Pads (1)":{"offset_ms":1},"Pads (2)":{"offset_ms":2}}})x"));
    auto app = requireValue(EngineApp::create(options));
    const auto settings = [&](const char* name) {
        return midiPortSettings(app->midiOutputsPreferences(), name);
    };
    CHECK(settings("Keys").offsetMs == 4);
    CHECK(settings("Keys").clock);
    CHECK(settings("Keys").enabled);  // the one switched off may be the one that is gone
    CHECK_FALSE(settings("Keys (2)").enabled);
    CHECK(settings("Pads") == MidiPortSettings{});  // nobody knows which it is

    DummyBackend backend({.midiOutputPorts = {"Keys"}});
    REQUIRE(app->startEngine(backend, {.midiOutputs = true}));
    REQUIRE(app->setMidiPort(true, "Keys", json::Value::object({{"offset_ms", 0}})));
    CHECK(settings("Keys").offsetMs == 0);
    CHECK(settings("Keys").clock);  // began as a copy
    CHECK(settings("Keys").enabled);
    REQUIRE(app->setMidiPort(true, "Keys", json::Value::object({{"clock", false}})));
    CHECK(settings("Keys") == MidiPortSettings{});  // its own, though at every default
    CHECK(settings("Keys (2)").offsetMs == 4);
    app->stopEngine();
}

TEST_CASE("hardware MIDI: lead changes crossfade two fixed history taps") {
    auto runtime = std::make_unique<engine::detail::HardwareMidiRuntime>();
    runtime->prepare(48000, 1);
    runtime->ensureHistory();
    DummyBackend backend({});
    REQUIRE(backend.start({.blockSize = 64}, [](auto, auto, auto) {}));
    engine::detail::Plan plan;
    plan.hardwareLead = 64;
    plan.generation = 1;
    std::array<float, 64> signal;
    float* out[] = {signal.data()};
    std::uint32_t frame = 0;
    auto sample = [](std::uint32_t f) { return float((f * 17) % 101) / 101; };
    auto cycle = [&] {
        for (std::uint32_t f = 0; f < 64; ++f) signal[f] = sample(frame + f);
        runtime->begin(backend.midi(), 64);
        runtime->collect(plan, 0, 64, 0, true, 1);
        runtime->finish(out, 1, 64, false);
        frame += 64;
    };
    for (int i = 0; i < 32; ++i) cycle();
    plan.hardwareLead = 128;
    ++plan.generation;
    const auto start = frame;
    for (int i = 0; i < 5; ++i) {
        const auto first = frame;
        cycle();
        for (std::uint32_t f = 0; f < 64; ++f) {
            const auto at = first + f;
            const double mix = std::min(1., double(at - start + 1) / 240.);
            const float expected = static_cast<float>((1 - mix) * double(sample(at - 64)) +
                                                      mix * double(sample(at - 128)));
            CHECK(signal[f] == doctest::Approx(double(expected)).epsilon(.000001));
        }
    }
    backend.stop();
}

TEST_CASE("hardware MIDI: zero-lead plans skip history allocation and processing") {
    auto runtime = std::make_unique<engine::detail::HardwareMidiRuntime>();
    runtime->prepare(48000, 1);
    CHECK(runtime->historySamples() == 0);
    DummyBackend backend({});
    REQUIRE(backend.start({.blockSize = 64}, [](auto, auto, auto) {}));
    engine::detail::Plan plan;
    plan.generation = 1;
    std::array<float, 64> signal;
    float* out[] = {signal.data()};
    auto cycle = [&] {
        signal.fill(1);
        runtime->begin(backend.midi(), 64);
        runtime->collect(plan, 0, 64, 0, true, 1);
        runtime->finish(out, 1, 64, false);
    };
    for (int i = 0; i < 100; ++i) cycle();
    CHECK(runtime->historySamples() == 0);
    for (float x : signal) CHECK(x == 1);
    runtime->ensureHistory();  // owner prepares before publishing the first negative-offset plan
    CHECK(runtime->historySamples() == 48001);
    plan.hardwareLead = 960;
    ++plan.generation;
    cycle();
    for (float x : signal) CHECK(x == 0);  // prime once; zero-lead history was never running
    CHECK_FALSE(runtime->releaseHistory());
    for (int i = 0; i < 100; ++i) cycle();
    for (float x : signal) CHECK(x == 1);
    plan.hardwareLead = 0;
    ++plan.generation;
    cycle();
    CHECK_FALSE(runtime->releaseHistory());  // crossfade still uses the history
    for (int i = 0; i < 8; ++i) cycle();
    REQUIRE(runtime->releaseHistory());  // all retained plans are zero-lead in this probe
    CHECK(runtime->historySamples() == 0);
    cycle();
    for (float x : signal) CHECK(x == 1);
    backend.stop();
}

TEST_CASE("hardware MIDI: delayed live onsets survive reset-off boundaries") {
    for (bool anticipative : {false, true})
        for (auto tap : {model::Tap::PreFx, model::Tap::PreFader, model::Tap::PostFader})
            for (bool reset : {false, true})
                for (bool shortNote : {false, true})
                    for (int boundary : {0, 1, 2}) {
                        CAPTURE(anticipative);
                        CAPTURE(int(tap));
                        CAPTURE(reset);
                        CAPTURE(shortNote);
                        CAPTURE(boundary);
                        Session base(tap, false, false);
                        model::EditTxn edit(base.value, 2);
                        model::Route input;
                        input.from.midiDevice = "Keyboard";
                        input.to.track = base.track;
                        input.midi = model::MidiRouting{0, 3};
                        const auto id = edit.create(input);
                        edit.modify<model::Track>(base.track, [&](auto& t) {
                            t.record.armed = true;
                            t.record.monitor = model::Monitor::On;
                            t.record.input = t.record.midiInput = id;
                        });
                        const auto session = edit.commit().value();
                        auto pool = makePool();
                        MediaCache media;
                        DummyBackend backend(
                            {.midiOutputPorts = {"Synth"},
                             .midiPorts = {"Keyboard"},
                             .midi = [shortNote](auto& events, unsigned, std::int64_t frame) {
                                 if (frame == 256) {
                                     events.push_back({7, 0, 3, {0x90, 61, 100}});
                                     if (shortNote) events.push_back({9, 0, 3, {0x80, 61, 0}});
                                 }
                                 if (!shortNote && frame == 1024)
                                     events.push_back({9, 0, 3, {0x80, 61, 0}});
                             }});
                        Engine engine(pool, media,
                                      {.anticipative = anticipative,
                                       .renderBlock = 64,
                                       .renderAheadMs = 10,
                                       .workers = 0});
                        REQUIRE(engine.start(
                            backend, {.blockSize = 64, .midiInputs = true, .midiOutputs = true}));
                        engine.setMidiPreferences({}, outputSettings(100, true, reset));
                        REQUIRE(engine.load(session));
                        engine.play();
                        run(engine, backend, anticipative, 6);
                        CHECK(events(backend, 0x94).empty());
                        if (boundary == 1) engine.pause();
                        if (boundary == 2) engine.seek(1.5);
                        run(engine, backend, anticipative, 100);
                        std::vector<std::int64_t> on, off;
                        for (const auto& e : backend.midiCapture()) {
                            if (e.event.bytes[1] != 61) continue;
                            if (e.event.bytes[0] == 0x94) on.push_back(e.frame);
                            if (e.event.bytes[0] == 0x84) off.push_back(e.frame);
                        }
                        if (boundary == 0 || !reset) {
                            CHECK(on == std::vector<std::int64_t>{5063});
                            CHECK(off == std::vector<std::int64_t>{shortNote ? 5065 : 5833});
                        } else
                            CHECK(on.empty());
                        engine.stop();
                    }
}

TEST_CASE("hardware MIDI: unrelated preference writes retain malformed raw records") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("midi-raw-record-" + std::to_string(test::processId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    AppOptions options;
    options.workdir = dir;
    options.midiPortsFile = dir / "midi_ports.json";
    const auto original =
        json::parse(
            R"({"schema":"supple.midi_ports/1.0","midi_outputs":{"Synth":{"offset_ms":2000,"enabled":false,"reset_on_stop":false,"extra":{"keep":[1,"two"]}},"WrongType":17,"Drums":{"enabled":false}},"midi_inputs":{"Broken":{"enabled":"bad","offset_ms":5},"Keyboard":{"offset_ms":3}}})")
            .value();
    REQUIRE(writeFileAtomic(options.midiPortsFile, json::writeCanonical(original)));
    auto app = EngineApp::create(options);
    REQUIRE(app);
    auto read = [&](const std::filesystem::path& file) {
        const auto bytes = requireValue(readFile(file));
        return requireValue(json::parse(
            std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())));
    };
    auto checkRaw = [&](json::Value saved) {
        CHECK(saved["midi_outputs"]["Synth"] == *original.find("midi_outputs")->find("Synth"));
        CHECK(saved["midi_outputs"]["WrongType"] == json::Value(17));
        CHECK(saved["midi_inputs"]["Broken"] == *original.find("midi_inputs")->find("Broken"));
    };
    // They are kept in memory: a file that goes away is written whole again.
    std::filesystem::remove(options.midiPortsFile);
    auto edit = json::Value::object({{"offset_ms", 7}});
    REQUIRE((*app)->setMidiPort(true, "Drums", edit));
    checkRaw(read(options.midiPortsFile));
    edit["offset_ms"] = 9;
    REQUIRE((*app)->setMidiPort(false, "Keyboard", edit));
    checkRaw(read(options.midiPortsFile));
    edit["offset_ms"] = 2;
    REQUIRE((*app)->setMidiPort(true, "synth", edit));
    auto corrected = read(options.midiPortsFile);
    CHECK_FALSE(corrected["midi_outputs"]["Synth"]["enabled"].asBool());
    CHECK_FALSE(corrected["midi_outputs"]["Synth"]["reset_on_stop"].asBool());
    CHECK(corrected["midi_outputs"]["Synth"]["offset_ms"].asDouble() == 2);
    CHECK(corrected["midi_outputs"]["Synth"]["extra"] ==
          *original.find("midi_outputs")->find("Synth")->find("extra"));
    CHECK(corrected["midi_inputs"]["Broken"] == *original.find("midi_inputs")->find("Broken"));
    CHECK(corrected["midi_outputs"]["WrongType"] == json::Value(17));
    app->reset();
    app = EngineApp::create(options);
    REQUIRE(app);
    CHECK_FALSE(midiPortSettings((*app)->midiOutputsPreferences(), "Synth").enabled);
    CHECK(midiPortSettings((*app)->midiOutputsPreferences(), "Synth").offsetMs == 2);
    CHECK_FALSE((*app)->midiInputsPreferences().contains("Broken"));
    app->reset();
    std::filesystem::remove_all(dir);
}

TEST_CASE("hardware MIDI: a skipped record corrected to every default stays corrected") {
    for (bool output : {false, true}) {
        CAPTURE(output);
        const auto dir = std::filesystem::temp_directory_path() /
                         ("midi-idle-record-" + std::to_string(test::processId()));
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        AppOptions options;
        options.workdir = dir;
        options.midiPortsFile = dir / "midi_ports.json";
        const char* section = output ? "midi_outputs" : "midi_inputs";
        const char* field = output ? "clock" : "enabled";
        auto doc = json::Value::object();
        doc["schema"] = "supple.midi_ports/1.0";
        doc[section]["Synth"][field] = "invalid";
        doc[section]["Other"]["enabled"] = "bad";  // an unrelated skipped record
        REQUIRE(writeFileAtomic(options.midiPortsFile, json::writeCanonical(doc)));
        auto app = EngineApp::create(options);
        REQUIRE(app);
        auto warned = [&](const std::string& name) {
            const auto ports = (*app)->midiPortsState(output);
            for (const auto& port : ports.asArray())
                if (port.find("name")->asString() == name)
                    for (const auto& w : port.find("warnings")->asArray())
                        if (const auto* code = w.find("code");
                            code && code->asString() == "midi.preferences")
                            return true;
            return false;
        };
        REQUIRE(warned("Synth"));
        auto edit = json::Value::object();
        edit[field] = !output;  // clock false, or an input enabled: every default
        REQUIRE((*app)->setMidiPort(output, "sYnTh", edit));
        const auto bytes = requireValue(readFile(options.midiPortsFile));
        const auto saved =
            json::parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()))
                .value();
        CHECK(saved.find(section)->find("Synth") == nullptr);
        CHECK(*saved.find(section)->find("Other") == *doc.find(section)->find("Other"));
        CHECK_FALSE(warned("Synth"));
        CHECK(warned("Other"));
        CHECK_FALSE((output ? (*app)->midiOutputsPreferences() : (*app)->midiInputsPreferences())
                        .contains("Synth"));
        // A restart finds nothing to skip for it.
        app->reset();
        app = EngineApp::create(options);
        REQUIRE(app);
        CHECK_FALSE(warned("Synth"));
        app->reset();
        std::filesystem::remove_all(dir);
    }
}

TEST_CASE("hardware MIDI: routed onsets leave the period's release reserve") {
    for (bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        // 1,024 notes at once on one route: the whole device period.
        Session base(model::Tap::PreFx, false, false);
        model::EditTxn edit(base.value, 2);
        edit.modify<model::MidiSource>(base.value.midi.begin()->id, [](auto& m) {
            const auto note = m.sequence.notes.front();
            m.sequence.notes.assign(kMaxMidiOutputEvents, note);
        });
        auto [pool, media, backend, engine] =
            ManualRig({.anticipative = anticipative, .workers = 0},
                      {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
        REQUIRE(engine.load(edit.commit().value()));
        engine.play();
        run(engine, backend, anticipative, 8);
        // Half go out; the rest are counted drops, and the reserve is left.
        const auto onsets = events(backend, 0x94);
        CHECK(onsets.size() == kMaxMidiOutputEvents - kMidiReleaseReserve);
        for (auto frame : onsets) CHECK(frame / 64 == onsets.front() / 64);
        CHECK(engine.midiPortDropped(true, 0) >= kMidiReleaseReserve);
        // Stopping releases what went out.
        const auto before = backend.midiCapture().size();
        engine.stop();
        std::size_t offs = 0;
        bool reset = false;
        for (std::size_t i = before; i < backend.midiCapture().size(); ++i) {
            const auto& e = backend.midiCapture()[i].event;
            offs += e.bytes[0] == 0x84;
            reset = reset || (e.bytes[0] == 0xb4 && e.bytes[1] == 123);
        }
        CHECK(offs == onsets.size());
        CHECK(reset);
    }
}

TEST_CASE("hardware MIDI: a stopped live release may reuse a pre-block timeline slot") {
    for (bool anticipative : {false, true})
        for (auto tap : {model::Tap::PreFx, model::Tap::PreFader, model::Tap::PostFader})
            for (double offset : {0., 100.}) {
                CAPTURE(anticipative);
                CAPTURE(int(tap));
                CAPTURE(offset);
                Session base(tap, false, false);
                model::EditTxn edit(base.value, 2);
                model::Route input;
                input.from.midiDevice = "Keyboard";
                input.to.track = base.track;
                input.midi = model::MidiRouting{0, 3};
                const auto id = edit.create(input);
                edit.modify<model::Track>(base.track, [&](auto& t) {
                    t.record.armed = true;
                    t.record.monitor = model::Monitor::On;
                    t.record.input = t.record.midiInput = id;
                });
                auto pool = makePool();
                MediaCache media;
                DummyBackend backend({.midiOutputPorts = {"Synth"},
                                      .midiPorts = {"Keyboard"},
                                      .midi = [](auto& events, unsigned, std::int64_t frame) {
                                          if (frame == 256) {
                                              events.push_back({7, 0, 3, {0x90, 61, 100}});
                                              events.push_back({9, 0, 3, {0x80, 61, 0}});
                                          }
                                      }});
                Engine engine(pool, media,
                              {.anticipative = anticipative,
                               .renderBlock = 64,
                               .renderAheadMs = 10,
                               .workers = 0});
                REQUIRE(engine.start(backend,
                                     {.blockSize = 64, .midiInputs = true, .midiOutputs = true}));
                engine.setMidiPreferences({}, outputSettings(offset, true, false));
                REQUIRE(engine.load(edit.commit().value()));
                engine.play();
                run(engine, backend, anticipative, 4);  // timeline key 60 occupies the slot
                engine.pause();
                run(engine, backend, anticipative, 100);
                std::vector<std::int64_t> on, off;
                for (const auto& e : backend.midiCapture()) {
                    if (e.event.bytes[1] != 61) continue;
                    if (e.event.bytes[0] == 0x94) on.push_back(e.frame);
                    if (e.event.bytes[0] == 0x84) off.push_back(e.frame);
                }
                const auto delay = time::samplesAt(offset / 1000., 48000);
                CHECK(on == std::vector<std::int64_t>{263 + delay});
                CHECK(off == std::vector<std::int64_t>{265 + delay});
                engine.stop();
            }
}

TEST_CASE(
    "hardware MIDI: malformed plugin, rack and device messages are counted per port without "
    "overflow") {
    auto note = [](host::Event::Kind kind, std::uint32_t time, std::int16_t ch, std::int16_t key,
                   double vel = 1.0) {
        host::Event e;
        e.kind = kind;
        e.time = time;
        e.channel = ch;
        e.key = key;
        e.velocity = vel;
        return e;
    };
    auto rawMidi = [](std::uint32_t time, std::uint8_t b0, std::uint8_t b1 = 0,
                      std::uint8_t b2 = 0) {
        host::Event e;
        e.kind = host::Event::Kind::Midi;
        e.time = time;
        e.midi[0] = b0;
        e.midi[1] = b1;
        e.midi[2] = b2;
        return e;
    };
    auto makeRoute = [](std::uint32_t id, std::size_t source, int port, int from, int to,
                        int rackNotes = -1) {
        auto r = std::make_shared<engine::detail::HardwareRoute>();
        r->id = model::Id{model::Kind::Route, id};
        r->source = source;
        r->sourceId = model::Id{model::Kind::Track, static_cast<std::uint32_t>(source + 1)};
        r->port = port;
        r->tap = model::Tap::PreFx;
        r->fromChannel = from;
        r->toChannel = to;
        r->rackNotes = rackNotes;
        return r;
    };

    auto runtime = std::make_unique<engine::detail::HardwareMidiRuntime>();
    runtime->prepare(48000, 1);

    engine::detail::Plan plan;
    plan.rate = 48000;
    plan.generation = 1;
    plan.nodes.resize(2);
    plan.nodes[1].rack = std::make_unique<engine::detail::RackNode>();
    plan.nodes[1].rack->notesOut.resize(1);
    auto route0 = makeRoute(1, 0, 0, 16, 0);
    auto route1 = makeRoute(2, 1, 1, 3, 5, 0);
    plan.hardwareMidi = {route0, route1};

    // Direct HardwareMidiRuntime::input validation: 4 malformed drops, 1 valid 2-byte program.
    const std::array<MidiInputEvent, 5> raw{{
        {0, 0, 2, {0x90, 60, 100}},   // truncated note-on
        {1, 0, 3, {0x9f, 128, 100}},  // channel 16, key 128
        {2, 0, 3, {0x70, 60, 100}},   // non-status
        {3, 0, 3, {0xc0, 5, 0}},      // overlong program change
        {4, 0, 2, {0xc0, 5, 0}},      // valid program change
    }};

    // Plugin stream (port 0, fromChannel=16): 9 malformed, 4 excluded (Param/ParamMod/ch filter),
    // plus valid ch-16 notes (including raw & plugin note-offs) and 1-byte realtime.
    auto& stream = plan.nodes[0].midiPreFx;
    stream.push_back(note(host::Event::Kind::NoteOn, 1, 15, 128));
    stream.push_back(note(host::Event::Kind::NoteOn, 2, 15, -1));
    stream.push_back(note(host::Event::Kind::NoteOn, 3, 16, 60));
    stream.push_back(
        note(host::Event::Kind::NoteOn, 4, 15, 60, std::numeric_limits<double>::quiet_NaN()));
    stream.push_back(note(host::Event::Kind::NoteOff, 5, 15, 128));
    stream.push_back(note(host::Event::Kind::NoteChoke, 6, -1, 60));
    stream.push_back(rawMidi(7, 0x9f, 0xff, 100));
    stream.push_back(rawMidi(8, 0x8f, 0x80, 0));
    stream.push_back(rawMidi(9, 0x00, 60, 100));
    host::Event param;
    param.kind = host::Event::Kind::Param;
    param.time = 10;
    stream.push_back(param);
    host::Event paramMod;
    paramMod.kind = host::Event::Kind::ParamMod;
    paramMod.time = 11;
    stream.push_back(paramMod);
    stream.push_back(note(host::Event::Kind::NoteOn, 12, 0, 60));  // filtered by fromChannel=16
    stream.push_back(rawMidi(13, 0x90, 60, 100));                  // filtered by fromChannel=16
    stream.push_back(note(host::Event::Kind::NoteOn, 14, 15, 127));
    stream.push_back(rawMidi(15, 0x9f, 126, 90));
    stream.push_back(rawMidi(16, 0x8f, 126, 0));
    stream.push_back(note(host::Event::Kind::NoteOn, 17, 15, 125, 0.5));
    stream.push_back(note(host::Event::Kind::NoteOff, 18, 15, 125, 0.0));
    stream.push_back(rawMidi(19, 0xf8));

    // Rack NotesOut (port 1, fromChannel=3 -> toChannel=5): 3 malformed, 1 channel-filtered,
    // valid 2-byte program change & channel pressure (even with dirty data2), and note on/off.
    auto& rackOut = plan.nodes[1].rack->notesOut[0];
    auto pushRack = [&](std::uint32_t f, std::uint8_t st, std::uint8_t d1, std::uint8_t d2) {
        rackOut.events.push_back({{f, st, d1, d2}, 0});
    };
    pushRack(1, 0x00, 60, 100);   // invalid status
    pushRack(2, 0xc2, 0x80, 0);   // high-bit program change
    pushRack(3, 0x92, 60, 0x80);  // high-bit note velocity
    pushRack(4, 0x90, 60, 100);   // filtered by fromChannel=3
    pushRack(5, 0xc2, 7, 0xff);   // valid 2-byte program change (unused data2 ignored)
    pushRack(6, 0xd2, 64, 0x99);  // valid 2-byte channel pressure
    pushRack(7, 0x92, 60, 100);
    pushRack(8, 0x82, 60, 0);
    rackOut.count = rackOut.events.size();

    DummyBackend backend({.midiOutputPorts = {"Synth", "RackOut"}});
    std::vector<MidiInputEvent> acceptedInput;
    int cycle = 0;
    REQUIRE(backend.start({.blockSize = 64, .midiOutputs = true},
                          [&](auto, float* const* audioOut, std::uint32_t n) {
                              if (!n) {
                                  runtime->begin(backend.midi(), 0);
                                  runtime->finish(audioOut, 1, 0, true);
                                  return;
                              }
                              runtime->begin(backend.midi(), n);
                              if (cycle == 0) {
                                  const auto in = runtime->input(raw, &plan, {});
                                  acceptedInput.assign(in.begin(), in.end());
                              } else {
                                  stream.clear();
                                  rackOut.count = 0;
                                  // Trigger valid zero-size internal mute marker for held key 127.
                                  route0->mute = true;
                                  runtime->input({}, &plan, {});
                              }
                              runtime->collect(plan, cycle * n, n, 0, true, 1);
                              runtime->finish(audioOut, 1, n, false);
                              ++cycle;
                          }));
    backend.run(2);
    backend.stop();

    REQUIRE(acceptedInput.size() == 1);
    CHECK(acceptedInput[0].bytes[0] == 0xc0);
    CHECK(acceptedInput[0].bytes[1] == 5);
    CHECK(runtime->dropped(false, 0) == 4);
    CHECK(runtime->dropped(true, 0) == 9);
    CHECK(runtime->dropped(true, 1) == 3);
    CHECK(backend.midi().outputDropped() == 0);

    std::vector<MidiOutputEvent> port0, port1;
    for (const auto& c : backend.midiCapture())
        (c.event.port == 0 ? port0 : port1).push_back(c.event);

    // Port 0: 3 onsets (127, 126, 125), 2 explicit releases (126, 125), 1 clock, 1 mute release
    // for still-held 127 (no duplicate release for 126 or 125).
    std::vector<int> offKeys0;
    bool sawClock = false;
    for (const auto& e : port0) {
        if (e.bytes[0] == 0x8f) offKeys0.push_back(e.bytes[1]);
        if (e.size == 1 && e.bytes[0] == 0xf8) sawClock = true;
    }
    CHECK(sawClock);
    CHECK(offKeys0 == std::vector<int>{126, 125, 127});

    // Port 1 (rack): 2-byte program change, 2-byte channel pressure, note on/off, all on ch 5.
    REQUIRE(port1.size() >= 4);
    CHECK(port1[0].size == 2);
    CHECK(port1[0].bytes[0] == 0xc4);
    CHECK(port1[0].bytes[1] == 7);
    CHECK(port1[0].bytes[2] == 0);
    CHECK(port1[1].size == 2);
    CHECK(port1[1].bytes[0] == 0xd4);
    CHECK(port1[1].bytes[1] == 64);
    CHECK(port1[1].bytes[2] == 0);
    CHECK(port1[2].size == 3);
    CHECK(port1[2].bytes[0] == 0x94);
    CHECK(port1[3].bytes[0] == 0x84);
}

TEST_CASE("hardware MIDI: active slot cache handles unpublished plans, disable, retry and reuse") {
    auto runtime = std::make_unique<engine::detail::HardwareMidiRuntime>();
    runtime->prepare(48000, 1);
    DummyBackend backend({.midiOutputPorts = {"Synth"}});

    auto makeRoute = [](std::uint32_t id) {
        auto r = std::make_shared<engine::detail::HardwareRoute>();
        r->id = model::Id{model::Kind::Route, id};
        r->source = 0;
        r->sourceId = model::Id{model::Kind::Track, 1};
        r->port = 0;
        r->tap = model::Tap::PreFx;
        return r;
    };
    engine::detail::Plan plan;
    plan.rate = 48000;
    plan.generation = 0;  // unpublished plan first
    plan.nodes.resize(1);
    auto route1 = makeRoute(1), route2 = makeRoute(2);
    plan.hardwareMidi = {route1, route2};

    auto pushNote = [&](std::uint32_t time, std::int16_t key) {
        host::Event e;
        e.kind = host::Event::Kind::NoteOn;
        e.time = time;
        e.channel = 0;
        e.key = key;
        e.velocity = 1.0;
        plan.nodes[0].midiPreFx.push_back(e);
    };

    int phase = 0;
    REQUIRE(backend.start(
        {.blockSize = 64, .midiOutputs = true}, [&](auto, float* const* audioOut, std::uint32_t n) {
            if (!n) {
                runtime->begin(backend.midi(), 0);
                runtime->finish(audioOut, 1, 0, true);
                return;
            }
            runtime->begin(backend.midi(), n);
            plan.nodes[0].midiPreFx.clear();
            bool playing = true;
            if (phase == 0) {
                // Unpublished plan (generation == 0) with 2 routes: hold note 59 on route1+route2.
                runtime->input({}, &plan, {});
                pushNote(2, 59);
                runtime->collect(plan, 0, n, 0, playing, 1);
            } else if (phase == 1) {
                // Same address, generation still 0, hardwareMidi shrinks & shifts route2 to index
                // 0: cached routeIndex must be refreshed and route1 released safely.
                plan.hardwareMidi = {route2};
                runtime->input({}, &plan, {});
                runtime->collect(plan, 64, n, 0, playing, 1);
            } else if (phase == 2) {
                // Switch to published plan with route1 alone and hold note 60.
                plan.hardwareMidi = {route1};
                plan.generation = 1;
                runtime->input({}, &plan, {});
                pushNote(2, 60);
                runtime->collect(plan, 128, n, 0, playing, 1);
            } else if (phase == 3) {
                // Steady-state cycle (no routing changes).
                runtime->input({}, &plan, {});
                runtime->collect(plan, 192, n, 0, playing, 1);
            } else if (phase == 4) {
                // Disable port on a failed cycle (collect skipped; finish releases note 60).
                plan.midiOutputsSettings[0].enabled = false;
                runtime->input({}, &plan, {});
            } else if (phase == 5) {
                // Re-enable port with delayed route and schedule future note 62.
                plan.midiOutputsSettings[0].enabled = true;
                route1->delay = 128;
                ++plan.generation;
                runtime->input({}, &plan, {});
                pushNote(4, 62);
                runtime->collect(plan, 256, n, 0, playing, 1);
            } else if (phase == 6) {
                // Delay changed (slot reused with bumped generation): stale delayed note 62
                // discarded, new note 64 plays.
                route1->delay = 0;
                ++plan.generation;
                runtime->input({}, &plan, {});
                pushNote(4, 64);
                runtime->collect(plan, 320, n, 0, playing, 1);
            } else if (phase == 7) {
                // Remove route while buffer is at reserve limit: release deferred.
                plan.hardwareMidi.clear();
                ++plan.generation;
                runtime->input({}, &plan, {});
                for (std::size_t k = 0; k < kMaxMidiOutputEvents - kMidiReleaseReserve; ++k)
                    (void)backend.midi().write({0, 0, 1, {0xf8}});
                runtime->collect(plan, 384, n, 0, playing, 1);
            } else if (phase == 8) {
                // Same plan/generation/epoch: deferred release retries without starvation.
                runtime->input({}, &plan, {});
                runtime->collect(plan, 448, n, 0, playing, 1);
            } else if (phase == 9) {
                // Re-add delayed route and schedule future note 65 before a stop boundary.
                route1->delay = 128;
                plan.hardwareMidi = {route1};
                ++plan.generation;
                runtime->input({}, &plan, {});
                pushNote(4, 65);
                runtime->collect(plan, 576, n, 0, playing, 1);
            } else if (phase == 10 || phase == 11) {
                // Stop boundary alone (same plan/generation, resetOnStop=true) discards delayed 65.
                playing = false;
                runtime->input({}, &plan, {});
                runtime->collect(plan, phase * n, n, 0, playing, 1);
            } else {
                // Dormant zero-route cycle.
                playing = false;
                plan.hardwareMidi.clear();
                ++plan.generation;
                runtime->input({}, &plan, {});
                runtime->collect(plan, phase * n, n, 0, playing, 1);
            }
            runtime->finish(audioOut, 1, n, false);
            ++phase;
        }));
    backend.run(13);
    backend.stop();

    std::vector<std::tuple<std::int64_t, std::uint8_t, std::uint8_t>> notes;
    for (const auto& e : backend.midiCapture())
        if (e.event.bytes[0] == 0x90 || e.event.bytes[0] == 0x80)
            notes.emplace_back(e.frame, e.event.bytes[0], e.event.bytes[1]);

    // Phase 0: 59 on x2 at 2; Phase 1: route1 59 off at 64; Phase 2: route2 59 off at 128,
    // 60 on at 130; Phase 4: failed-cycle disable 60 off at 256; Phase 5: 62 delayed;
    // Phase 6: 62 discarded, 64 on at 388; Phase 7: deferred; Phase 8: 64 off at 512;
    // Phase 9/10: delayed 65 discarded on stop boundary.
    using Entry = std::tuple<std::int64_t, std::uint8_t, std::uint8_t>;
    const std::vector<Entry> expected{
        {2, 0x90, 59},   {2, 0x90, 59},   {64, 0x80, 59},  {128, 0x80, 59},
        {130, 0x90, 60}, {256, 0x80, 60}, {388, 0x90, 64}, {512, 0x80, 64},
    };
    CHECK(notes == expected);
}

namespace {
// What the port was left at up to event `end` of its capture: the last value of each controller, by
// status byte and number, all of a stop's all-notes-off left out.
using Controllers = std::map<std::array<int, 2>, int>;
Controllers controllersAt(const DummyBackend& backend, std::size_t end) {
    Controllers out;
    for (const auto& [frame, event] : backend.midiCapture().first(end)) {
        const int kind = event.bytes[0] & 0xf0;
        if (kind < 0xb0 || (kind == 0xb0 && event.bytes[1] == 123)) continue;
        out[{event.bytes[0], kind == 0xb0 ? event.bytes[1] : 0}] =
            kind == 0xe0   ? (event.bytes[2] << 7 | event.bytes[1]) - 8192
            : kind == 0xb0 ? event.bytes[2]
                           : event.bytes[1];
    }
    return out;
}
Controllers controllersNow(const DummyBackend& backend) {
    return controllersAt(backend, backend.midiCapture().size());
}
// As the next onset from event `from` on finds them.
Controllers controllersAtOnset(const DummyBackend& backend, std::size_t from) {
    const auto capture = backend.midiCapture();
    const auto onset = std::find_if(
        capture.begin() + static_cast<std::ptrdiff_t>(from), capture.end(),
        [](const auto& e) { return (e.event.bytes[0] & 0xf0) == 0x90 && e.event.bytes[2]; });
    REQUIRE(onset != capture.end());
    return controllersAt(backend, static_cast<std::size_t>(onset - capture.begin()));
}

// Each of the controllers with a rest and a volume, half a beat into the note.
std::vector<midi::Control> movedControls(std::int64_t tick = 480) {
    using midi::ControlKind;
    return {
        {tick, ControlKind::CC, 2, 1, 80},          {tick, ControlKind::CC, 2, 7, 90},
        {tick, ControlKind::CC, 2, 11, 0},          {tick, ControlKind::CC, 2, 64, 127},
        {tick, ControlKind::PitchBend, 2, 0, 3000}, {tick, ControlKind::ChannelPressure, 2, 0, 70}};
}
const Controllers kMoved{{{0xb4, 1}, 80},   {{0xb4, 7}, 90}, {{0xb4, 11}, 0},
                         {{0xb4, 64}, 127}, {{0xd4, 0}, 70}, {{0xe4, 0}, 3000}};
const Controllers kRested{{{0xb4, 1}, 0},  {{0xb4, 7}, 90}, {{0xb4, 11}, 127},
                          {{0xb4, 64}, 0}, {{0xd4, 0}, 0},  {{0xe4, 0}, 0}};

model::Session withControls(const model::Session& session, std::vector<midi::Control> controls) {
    model::EditTxn edit(session, session.version + 1);
    edit.modify<model::MidiSource>(session.midi.begin()->id,
                                   [&](auto& m) { m.sequence.controls = std::move(controls); });
    return requireValue(edit.commit());
}

// A second track with a source of its own, sent to the same port and channel.
model::Session withSecondTrack(const model::Session& session, std::vector<midi::Control> controls,
                               std::vector<midi::Note> notes) {
    model::EditTxn edit(session, session.version + 1);
    model::Track t;
    t.parent = model::kMaster;
    t.name = "Second";
    const auto track = edit.create(t);
    edit.modify<model::Track>(model::kMaster, [&](auto& m) { m.children.push_back(track); });
    model::MidiSource midi;
    midi.sequence.ppq = 960;
    midi.sequence.length = 1920;
    midi.sequence.controls = std::move(controls);
    midi.sequence.notes = std::move(notes);
    model::Take take;
    take.source = edit.create(midi);
    model::Item item;
    item.track = track;
    item.length = 2;
    item.takes = {edit.create(take)};
    item.activeTake = item.takes[0];
    edit.create(item);
    model::Route send;
    send.from.track = track;
    send.to.midiDevice = "Synth";
    send.midi = model::MidiRouting{3, 5};
    send.tap = model::Tap::PreFx;
    edit.create(send);
    return requireValue(edit.commit());
}
}  // namespace

TEST_CASE("hardware MIDI: a stop or a seek puts the song's controllers back at the device") {
    // As a plug-in on the track has them, which is reset there: a port that resets at once, one
    // that doesn't as the song starts again, before the first note. A volume has no rest and stays.
    enum class Way { Stop, Seek, SeekStopped, FromMiddle };
    for (const bool anticipative : {false, true})
        for (const bool reset : {false, true})
            for (const double offset : {0., 100.})
                for (const Way way : {Way::Stop, Way::Seek, Way::SeekStopped, Way::FromMiddle})
                    for (const auto tap : {model::Tap::PreFx, model::Tap::PostFader}) {
                        CAPTURE(anticipative);
                        CAPTURE(reset);
                        CAPTURE(offset);
                        CAPTURE(int(way));
                        CAPTURE(int(tap));
                        const auto session = withControls(Session(tap).value, movedControls());
                        auto [pool, media, backend, engine] = ManualRig(
                            {.anticipative = anticipative,
                             .renderBlock = 64,
                             .renderAheadMs = 10,
                             .workers = 0},
                            {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                        engine.setMidiPreferences({}, outputSettings(offset, true, reset));
                        REQUIRE(engine.load(session));
                        // Inside the note too: the start itself brings what was moved before it.
                        if (way == Way::FromMiddle) engine.seek(0.375);
                        engine.play();
                        run(engine, backend, anticipative, 300);
                        CHECK(controllersNow(backend) == kMoved);
                        if (way == Way::Stop || way == Way::SeekStopped) {
                            engine.pause();
                            run(engine, backend, anticipative, 200);
                            CHECK(controllersNow(backend) == (reset ? kRested : kMoved));
                        }
                        const auto before = backend.midiCapture().size();
                        engine.seek(0);
                        if (way == Way::Stop) engine.stop();
                        if (way != Way::Stop) {
                            engine.play();
                            run(engine, backend, anticipative, 180);
                            CHECK(controllersAtOnset(backend, before) == kRested);
                            CHECK(controllersNow(backend) == kRested);
                            engine.stop();
                        }
                        CHECK(controllersNow(backend) == kRested);  // the end of the engine
                    }
}

TEST_CASE("hardware MIDI: two tracks on one channel: what one puts back leaves the other's alone") {
    // The first moves everything half a beat in; the second has set the bend before, where the song
    // goes on after a seek or at a loop's start. Whichever route comes first.
    for (const bool anticipative : {false, true})
        for (const bool reset : {false, true})
            for (const bool loops : {false, true})
                for (const bool swapped : {false, true}) {
                    CAPTURE(anticipative);
                    CAPTURE(reset);
                    CAPTURE(loops);
                    CAPTURE(swapped);
                    using midi::ControlKind;
                    const std::vector<midi::Control> bend{{0, ControlKind::PitchBend, 2, 0, 1000}};
                    const std::vector<midi::Note> late{{240, 120, 2, 62, 100, 0}};
                    const auto base = Session(model::Tap::PreFx, false, false).value;
                    // Swapped: the first track plays the bend, the second moves everything.
                    const auto both =
                        swapped ? withSecondTrack(withControls(base, bend), movedControls(), {})
                                : withSecondTrack(withControls(base, movedControls()), bend, late);
                    model::EditTxn edit(both, both.version + 1);
                    edit.modify<model::MidiSource>(base.midi.begin()->id, [&](auto& m) {
                        m.sequence.notes = swapped ? late : std::vector<midi::Note>{};
                    });
                    const auto session = requireValue(edit.commit());
                    auto [pool, media, backend, engine] = ManualRig(
                        {.anticipative = anticipative,
                         .renderBlock = 64,
                         .renderAheadMs = 10,
                         .workers = 0},
                        {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                    engine.setMidiPreferences({}, outputSettings(0, true, reset));
                    REQUIRE(engine.load(session));
                    if (loops) engine.setLoop(0, 1, true);
                    engine.play();
                    auto before = backend.midiCapture().size();
                    run(engine, backend, anticipative, 300);
                    CHECK(controllersNow(backend) == kMoved);
                    if (loops) {  // 48000 frames around
                        run(engine, backend, anticipative, 460);
                    } else {
                        before = backend.midiCapture().size();
                        engine.seek(0.1);
                        run(engine, backend, anticipative, 60);
                        CHECK(controllersAtOnset(backend, before).at({0xe4, 0}) == 1000);
                    }
                    auto expected = kRested;
                    expected[{0xe4, 0}] = 1000;
                    CHECK(controllersNow(backend) == expected);
                    engine.stop();
                }
}

TEST_CASE("hardware MIDI: a stop puts the song's controllers back where the player has them") {
    for (const bool anticipative : {false, true})
        for (const bool reset : {false, true})
            for (const bool seeks : {false, true})
                for (const bool another :
                     {false, true}) {  // another track of the channel moves them
                    CAPTURE(anticipative);
                    CAPTURE(reset);
                    CAPTURE(seeks);
                    CAPTURE(another);
                    const auto played = Session(model::Tap::PreFx, false, false);
                    const auto silent = played.value;
                    model::EditTxn edit(another ? withSecondTrack(silent, movedControls(), {})
                                                : withControls(silent, movedControls()),
                                        3);
                    model::Route input;
                    input.from.midiDevice = "Keyboard";
                    input.to.track = played.track;
                    input.midi = model::MidiRouting{0, 3};
                    const auto id = edit.create(input);
                    edit.modify<model::Track>(played.track, [&](auto& t) {
                        t.record.armed = true;
                        t.record.monitor = model::Monitor::On;
                        t.record.input = t.record.midiInput = id;
                    });
                    const auto session = requireValue(edit.commit());
                    auto [pool, media, backend, engine] =
                        ManualRig({.anticipative = anticipative,
                                   .renderBlock = 64,
                                   .renderAheadMs = 10,
                                   .workers = 0},
                                  {.blockSize = 64, .midiInputs = true, .midiOutputs = true},
                                  {.midiOutputPorts = {"Synth"},
                                   .midiPorts = {"Keyboard"},
                                   .midi = [](auto& events, unsigned, std::int64_t frame) {
                                       if (frame != 640) return;
                                       events.push_back({0, 0, 3, {0xb0, 1, 50}});
                                       events.push_back({0, 0, 3, {0xb0, 64, 100}});
                                   }});
                    engine.setMidiPreferences({}, outputSettings(0, true, reset));
                    REQUIRE(engine.load(session));
                    REQUIRE(engine.awaitPlan());
                    engine.play();
                    run(engine, backend, anticipative, 300);
                    CHECK(controllersNow(backend) == kMoved);
                    if (seeks)
                        engine.seek(0);
                    else
                        engine.pause();
                    run(engine, backend, anticipative, 100);
                    auto expected = kRested;
                    expected[{0xb4, 1}] = 50;
                    expected[{0xb4, 64}] = 100;
                    CHECK(controllersNow(backend) == expected);
                    engine.stop();
                    CHECK(controllersNow(backend) == kRested);
                }
}

TEST_CASE(
    "hardware MIDI: what the song has let go of before a start stays where the player has it") {
    using enum midi::ControlKind;
    const std::vector<midi::Control> pedalled{
        {10, CC, 2, 64, 127}, {10, CC, 2, 1, 80}, {600, CC, 2, 64, 0}, {600, CC, 2, 1, 0}};
    for (const bool anticipative : {false, true})
        for (const bool reset : {false, true})
            for (const bool another : {false, true}) {  // another track of the channel moves them
                CAPTURE(anticipative);
                CAPTURE(reset);
                CAPTURE(another);
                const auto played = Session(model::Tap::PreFx, false, false);
                const auto silent = played.value;
                model::EditTxn edit(another ? withSecondTrack(silent, pedalled, {})
                                            : withControls(silent, pedalled),
                                    3);
                model::Route input;
                input.from.midiDevice = "Keyboard";
                input.to.track = played.track;
                input.midi = model::MidiRouting{0, 3};
                const auto id = edit.create(input);
                edit.modify<model::Track>(played.track, [&](auto& t) {
                    t.record.armed = true;
                    t.record.monitor = model::Monitor::On;
                    t.record.input = t.record.midiInput = id;
                });
                const auto session = requireValue(edit.commit());
                auto [pool, media, backend, engine] =
                    ManualRig({.anticipative = anticipative,
                               .renderBlock = 64,
                               .renderAheadMs = 10,
                               .workers = 0},
                              {.blockSize = 64, .midiInputs = true, .midiOutputs = true},
                              {.midiOutputPorts = {"Synth"},
                               .midiPorts = {"Keyboard"},
                               .midi = [](auto& events, unsigned, std::int64_t frame) {
                                   if (frame != 640) return;
                                   events.push_back({0, 0, 3, {0xb0, 1, 50}});
                                   events.push_back({0, 0, 3, {0xb0, 64, 100}});
                               }});
                engine.setMidiPreferences({}, outputSettings(0, true, reset));
                engine.seek(.5);
                REQUIRE(engine.load(session));
                REQUIRE(engine.awaitPlan());
                run(engine, backend, anticipative, 50);
                const Controllers players{{{0xb4, 1}, 50}, {{0xb4, 64}, 100}};
                CHECK(controllersNow(backend) == players);
                engine.play();
                run(engine, backend, anticipative, 100);
                CHECK(controllersNow(backend) == players);
                engine.seek(.75);
                run(engine, backend, anticipative, 100);
                CHECK(controllersNow(backend) == players);
                engine.setLoop(.5, .55, true);
                engine.seek(.5);
                run(engine, backend, anticipative, 200);
                CHECK(controllersNow(backend) == players);
                engine.setLoop(.5, .55, false);
                engine.seek(.2);
                run(engine, backend, anticipative, 200);
                CHECK(controllersNow(backend) == Controllers{{{0xb4, 1}, 0}, {{0xb4, 64}, 0}});
                engine.pause();
                run(engine, backend, anticipative, 50);
                CHECK(controllersNow(backend) == players);
                engine.stop();
            }
}

TEST_CASE("hardware MIDI: a mute, a port switched off and a removed route put controllers back") {
    // At once, and a wrap, a stop or a start after it leaves them there, also on a port that
    // doesn't reset.
    enum class Way { MutedWrap, MutedStop, Off, Removed };
    for (const bool anticipative : {false, true})
        for (const bool reset : {false, true})
            for (const Way way : {Way::MutedWrap, Way::MutedStop, Way::Off, Way::Removed}) {
                CAPTURE(anticipative);
                CAPTURE(reset);
                CAPTURE(int(way));
                const Session base(model::Tap::PreFx, false, false);
                const auto session = withControls(base.value, movedControls());
                auto [pool, media, backend, engine] = ManualRig(
                    {.anticipative = anticipative,
                     .renderBlock = 64,
                     .renderAheadMs = 10,
                     .workers = 0},
                    {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                engine.setMidiPreferences({}, outputSettings(0, true, reset));
                REQUIRE(engine.load(session));
                if (way == Way::MutedWrap) engine.setLoop(0, 1, true);
                engine.play();
                run(engine, backend, anticipative, 300);
                CHECK(controllersNow(backend) == kMoved);
                model::EditTxn edit(session, session.version + 1);
                if (way == Way::Removed)
                    edit.remove<model::Route>(base.route);
                else
                    edit.modify<model::Route>(base.route,
                                              [&](auto& r) { r.mute = way != Way::Off; });
                if (way == Way::Off) engine.setMidiPreferences({}, outputSettings(0, false, reset));
                REQUIRE(engine.load(way == Way::Off ? session : requireValue(edit.commit())));
                REQUIRE(engine.awaitPlan());
                run(engine, backend, anticipative, 50);
                CHECK(controllersNow(backend) == kRested);
                if (way == Way::MutedWrap) run(engine, backend, anticipative, 430);
                if (way == Way::MutedStop || way == Way::Removed) {
                    engine.pause();
                    run(engine, backend, anticipative, 20);
                    if (way == Way::MutedStop) {
                        engine.play();
                        run(engine, backend, anticipative, 20);
                        // Where the song goes on it has them moved, and the mute keeps that back.
                    }
                }
                CHECK(controllersNow(backend) == kRested);
                engine.stop();
            }
}

TEST_CASE("hardware MIDI: a mute leaves the pedal down that another track holds on the channel") {
    for (const bool anticipative : {false, true})
        for (const bool holder : {false, true}) {  // mutes the track that holds it
            CAPTURE(anticipative);
            CAPTURE(holder);
            const Session base(model::Tap::PreFx, false, false);
            const auto session = withSecondTrack(withControls(base.value, movedControls()), {},
                                                 {{0, 240, 2, 62, 100, 0}});
            model::Id other;
            for (const auto& r : session.routes)
                if (r.id != base.route && r.value->to.midiDevice == "Synth") other = r.id;
            auto [pool, media, backend, engine] =
                ManualRig({.anticipative = anticipative,
                           .renderBlock = 64,
                           .renderAheadMs = 10,
                           .workers = 0},
                          {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
            engine.setMidiPreferences({}, outputSettings(0, true, true));
            REQUIRE(engine.load(session));
            engine.play();
            run(engine, backend, anticipative, 300);
            CHECK(controllersNow(backend) == kMoved);
            model::EditTxn edit(session, session.version + 1);
            edit.modify<model::Route>(holder ? base.route : other, [](auto& r) { r.mute = true; });
            REQUIRE(engine.load(requireValue(edit.commit())));
            REQUIRE(engine.awaitPlan());
            run(engine, backend, anticipative, 50);
            CHECK(controllersNow(backend).at({0xb4, 64}) == (holder ? 0 : 127));
            engine.stop();
            CHECK(controllersNow(backend) == kRested);
        }
}

TEST_CASE(
    "hardware MIDI: a route that is muted or gone leaves a wheel to the track that holds it") {
    using midi::ControlKind;
    for (const bool anticipative : {false, true})
        for (const bool reset : {false, true})
            for (const bool gone : {false, true}) {
                CAPTURE(anticipative);
                CAPTURE(reset);
                CAPTURE(gone);
                const Session base(model::Tap::PreFx, false, false);
                const auto both = withSecondTrack(
                    withControls(base.value, {{480, ControlKind::CC, 2, 1, 90},
                                              {480, ControlKind::PitchBend, 2, 0, 3000}}),
                    {{240, ControlKind::CC, 2, 1, 40}, {240, ControlKind::CC, 2, 64, 127}}, {});
                const auto without = [&](const model::Session& session, bool second) {
                    model::EditTxn edit(session, session.version + 1);
                    for (const auto& r : session.routes) {
                        if ((r.id == base.route) == second) continue;
                        if (gone)
                            edit.remove<model::Route>(r.id);
                        else
                            edit.modify<model::Route>(r.id, [](auto& x) { x.mute = true; });
                    }
                    return requireValue(edit.commit());
                };
                auto [pool, media, backend, engine] = ManualRig(
                    {.anticipative = anticipative,
                     .renderBlock = 64,
                     .renderAheadMs = 10,
                     .workers = 0},
                    {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
                engine.setMidiPreferences({}, outputSettings(0, true, reset));
                REQUIRE(engine.load(both));
                engine.play();
                run(engine, backend, anticipative, 220);
                CHECK(controllersNow(backend) ==
                      Controllers{{{0xb4, 1}, 90}, {{0xb4, 64}, 127}, {{0xe4, 0}, 3000}});
                const auto one = without(both, false);
                REQUIRE(engine.load(one));
                REQUIRE(engine.awaitPlan(10));
                run(engine, backend, anticipative, 50);
                CHECK(controllersNow(backend) ==
                      Controllers{{{0xb4, 1}, 40}, {{0xb4, 64}, 127}, {{0xe4, 0}, 0}});
                REQUIRE(engine.load(without(one, true)));
                REQUIRE(engine.awaitPlan(10));
                run(engine, backend, anticipative, 50);
                CHECK(controllersNow(backend) ==
                      Controllers{{{0xb4, 1}, 0}, {{0xb4, 64}, 0}, {{0xe4, 0}, 0}});
                engine.stop();
            }
}

TEST_CASE("hardware MIDI: what moves while its send is muted stays there") {
    // The mute has put back what was moved before it, once.
    using midi::ControlKind;
    for (const bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        const Session base(model::Tap::PreFx, false, false);
        const auto session = withControls(base.value, {{240, ControlKind::PitchBend, 2, 0, 3000},
                                                       {240, ControlKind::CC, 2, 64, 127},
                                                       {960, ControlKind::PitchBend, 2, 0, 0},
                                                       {960, ControlKind::CC, 2, 64, 0},
                                                       {960, ControlKind::CC, 2, 11, 127},
                                                       {960, ControlKind::CC, 2, 1, 50}});
        auto [pool, media, backend, engine] = ManualRig(
            {.anticipative = anticipative, .renderBlock = 64, .renderAheadMs = 10, .workers = 0},
            {.blockSize = 64, .midiOutputs = true}, {.midiOutputPorts = {"Synth"}});
        engine.setMidiPreferences({}, outputSettings(0, true, true));
        REQUIRE(engine.load(session));
        engine.play();
        run(engine, backend, anticipative, 200);
        CHECK(controllersNow(backend) == Controllers{{{0xb4, 64}, 127}, {{0xe4, 0}, 3000}});
        model::EditTxn edit(session, session.version + 1);
        edit.modify<model::Route>(base.route, [](auto& r) { r.mute = true; });
        REQUIRE(engine.load(requireValue(edit.commit())));
        REQUIRE(engine.awaitPlan());
        run(engine, backend, anticipative, 50);
        CHECK(controllersNow(backend) == Controllers{{{0xb4, 64}, 0}, {{0xe4, 0}, 0}});
        const auto before = backend.midiCapture().size();
        run(engine, backend, anticipative, 200);
        CHECK(controllersNow(backend) == Controllers{{{0xb4, 64}, 0}, {{0xe4, 0}, 0}});
        CHECK(backend.midiCapture().size() == before);
        engine.stop();
    }
}
