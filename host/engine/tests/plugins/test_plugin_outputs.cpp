// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a plug-in changes by itself (its editor, its outputs, its state) reaching the project.
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/engine/app.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/model/schemas.h>
#include <supple/test/result.h>

#include <filesystem>

#include "../../../clap-host/tests/gain_control.h"
#include "app_rig.h"
#include "engine_test_access.h"
#include "plugins/edge_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

namespace {
// The test gain's control extension (gain_control.h).
const supple::test::GainControl* gainControl(const clap_plugin_t* plugin) {
    const auto* control = supple::test::gainControlOf(plugin);
    REQUIRE(control);
    return control;
}

double savedGain(EngineApp& app, model::Id fx) {
    const auto* p = app.head().fx.find(fx);
    REQUIRE(p);
    REQUIRE(p->patch);
    return p->patch->find("params")->find("gain")->asDouble();
}
}  // namespace

TEST_CASE("app consumes editor gestures as one undo step without echoing to the live instance") {
    for (std::uint8_t mode : {30, 31, 32, 35}) {
        AppRig rig;
        auto& app = rig.app;
        rig.run("track.add", R"({"name":"Editor"})");
        rig.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
        const auto fx = *model::Id::parse("fx_1");
        setEdgeMode(*app, fx, mode);
        if (mode == 31 || mode == 35) {
            rig.run("env.add", R"({"fx":"fx_1","param":"7","points":[{"beat":0,"value":0}]})");
            rig.run("env.set", R"({"env":"en_1","mode":"touch"})");
        }
        if (mode == 35) rig.run("branch.create", R"({"name":"editor"})");
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        startInCallback(*app, backend);
        REQUIRE(app->transport().play());
        backend.run(1);
        app->tick();
        auto* instance = app->instanceOf(fx);
        REQUIRE(instance);
        REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL},
                                     1));  // display-free fixture editor
        const auto version = app->head().version;
        const auto history = app->versions().history().size();
        const auto deliveries = *instance->paramValue(8);
        backend.run(1);
        app->tick();
        if (mode != 32) CHECK(app->head().version == version);  // unfinished gesture
        backend.run(1);
        app->tick();
        REQUIRE(app->head().fx.find(fx)->params.count(7));
        CHECK(app->head().fx.find(fx)->params.at(7) == 10);
        CHECK(app->instanceOf(fx) == instance);  // saved output state was acknowledged
        if (mode != 32) CHECK(app->versions().history().size() == history + 1);
        if (mode == 30) CHECK(*instance->paramValue(8) == deliveries);
        if (mode == 31) {
            REQUIRE(app->head().envelopes.size() == 1);
            CHECK(app->head().envelopes.begin()->value->points.size() == 1);
        }
        std::vector<model::EnvPoint> written;
        if (mode == 35) {
            REQUIRE(app->head().envelopes.size() == 1);
            written = app->head().envelopes.begin()->value->points;
            REQUIRE(written.size() > 2);
            const auto& last = written[written.size() - 2];
            CHECK(last.value == 10);
            CHECK(last.pos == doctest::Approx(128.0 / 24000));
            CHECK(written.back().value == 0);  // let go: the old curve is back
        }
        if (mode == 32) CHECK(app->engineStatus().dropped > 0);
        instance->closeEditor();
        app->stopEngine();
        if (mode == 35) {
            rig.run("branch.switch", R"({"name":"main"})");
            rig.run("track.set", R"({"track":"tr_1","name":"Concurrent unrelated edit"})");
            rig.run("branch.merge", R"({"from":"editor"})");
            CHECK(app->head().fx.find(fx)->params.at(7) == 10);
            CHECK(app->head().envelopes.begin()->value->points == written);
        }
        if (mode != 32) {
            rig.run("history.undo", "{}");
            CHECK(app->head().fx.find(fx)->params.count(7) == 0);
            rig.run("history.redo", "{}");
            CHECK(app->head().fx.find(fx)->params.at(7) == 10);
        }
    }
}

TEST_CASE_FIXTURE(
    AppRig,
    "app applies stopped editor flushes immediately and discards obsolete gesture outputs") {
    run("track.add", R"({"name":"Editor"})");
    REQUIRE(d.execute(
        {"fx.add", j(R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})"), kTest}));
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    auto* instance = app->instanceOf(fx);
    instance->deactivate();  // inactive params.flush is the main-thread idle path
    REQUIRE(instance->loadState(std::array<std::uint8_t, 4>{30, 0, 0, 0}));
    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    const auto version = app->head().version;
    app->tick();
    CHECK(app->head().version != version);
    REQUIRE(app->head().fx.find(fx)->params.count(7));
    CHECK(app->head().fx.find(fx)->params.at(7) == 10);
    CHECK(app->instanceOf(fx) == instance);
    CHECK(*instance->paramValue(8) == 0);
    instance->closeEditor();
    REQUIRE(app->transport().play());
    backend.run(1);
    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    backend.run(1);  // queued begin/value, then a seek abandons this epoch
    REQUIRE(app->transport().seek(2));
    const auto afterSeek = app->head().version;
    app->tick();
    CHECK(app->head().version == afterSeek);
    instance->closeEditor();
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "app keeps read-only plug-in outputs out of the model and history") {
    run("track.add", R"({"name":"Meter"})");
    REQUIRE(d.execute(
        {"fx.add", j(R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})"), kTest}));
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    auto* instance = app->instanceOf(fx);
    instance->deactivate();
    REQUIRE(instance->loadState(std::array<std::uint8_t, 4>{33, 0, 0, 0}));
    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    const auto version = app->head().version;
    app->tick();  // the editor's idle flush reports the read-only parameter
    CHECK(app->head().version == version);
    CHECK_FALSE(app->head().fx.find(fx)->params.count(7));
    instance->closeEditor();
    app->stopEngine();
}

TEST_CASE("app converts semantic output values to physical patches without setter feedback") {
    for (bool playing : {false, true}) {
        AppRig rig;
        auto& app = rig.app;
        cmd::Dispatcher& bus = rig.d;
        REQUIRE(bus.execute({"track.add", j(R"({"name":"Gain"})"), kTest}));
        REQUIRE(bus.execute({"fx.add", j(R"({"track":"tr_1","plugin":"Test Gain"})"), kTest}));
        const auto fx = *model::Id::parse("fx_1");
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        startInCallback(*app, backend);
        if (playing) {
            REQUIRE(app->transport().play());
            backend.run(1);
            app->tick();
        }
        auto* instance = app->instanceOf(fx);
        const auto* plugin = instance->raw();
        const auto* control = gainControl(plugin);
        const auto deliveries = control->deliveries(plugin);
        const auto history = app->versions().history().size();
        control->edit(plugin, -12, host::OutputEvent::IsLive | host::OutputEvent::DontRecord);
        backend.run(1);  // active stopped flushes also need their audio owner
        app->tick();
        for (const auto& [topic, payload] : app->takeEvents()) {
            if (topic == "engine.error") MESSAGE(json::writeCompact(payload));
        }
        CAPTURE(playing);
        REQUIRE(app->head().fx.find(fx)->patch);
        CHECK(app->head().fx.find(fx)->patch->find("params")->find("gain")->asDouble() ==
              doctest::Approx(-12));
        CHECK(app->versions().history().size() == history + 1);
        CHECK(control->deliveries(plugin) == deliveries);
        app->stopEngine();
    }
}

TEST_CASE_FIXTURE(AppRig, "a semantic plug-in's output equal to its patch value is not an edit") {
    // A semantic FX keeps its values in its patch, not in raw params: an
    // output reporting the value the patch already holds (as the overflow
    // recovery re-reads every parameter) must not commit, or the id lands in
    // the raw params: a commit for each parameter.
    run("track.add", R"({"name":"Gain"})");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
    REQUIRE(d.execute(
        {"fx.patch.merge", j(R"({"fx":"fx_1","patch":{"params":{"gain":-12}}})"), kTest}));
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    backend.run(1);
    app->tick();
    auto* instance = app->instanceOf(fx);
    const auto* plugin = instance->raw();
    const auto* control = gainControl(plugin);
    const auto history = app->versions().history().size();
    control->edit(plugin, -12, host::OutputEvent::IsLive | host::OutputEvent::DontRecord);
    backend.run(1);
    app->tick();
    for (const auto& [topic, payload] : app->takeEvents())
        if (topic == "engine.error") MESSAGE(json::writeCompact(payload));
    CHECK(app->head().fx.find(fx)->patch->find("params")->find("gain")->asDouble() ==
          doctest::Approx(-12));
    CHECK(app->versions().history().size() == history);
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "an output overflow recovers only the FX whose outputs were dropped") {
    // Item D: an overflow re-read every parameter of every FX, so at 96
    // bridged tracks one FX's dropped meters cost a read of all of them. The
    // gain's value is set host-side (no output, no edit): only a recovery
    // that reads the gain, which dropped nothing, would commit it.
    run("track.add", R"({"name":"Gain"})");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
    run("track.add", R"({"name":"Edge"})");
    REQUIRE(d.execute(
        {"fx.add", j(R"({"track":"tr_2","plugin":"com.suppleaudio.test.edge"})"), kTest}));
    const auto gainFx = *model::Id::parse("fx_1");
    const auto edgeFx = *model::Id::parse("fx_2");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    auto* gain = app->instanceOf(gainFx);
    REQUIRE(gain);
    REQUIRE_FALSE(gain->params().empty());
    const auto gainParam = gain->params().front().id;
    const auto before = *app->head().fx.find(gainFx);
    REQUIRE(gain->setParam(gainParam, gain->params().front().min));
    REQUIRE(app->instanceOf(edgeFx)->loadState(std::array<std::uint8_t, 4>{13, 0, 0, 0}));
    REQUIRE(app->transport().play());
    for (int i = 0; i < 4; ++i) {
        backend.run(2);  // the edge emits 900 outputs a block: most are dropped
        app->tick();
    }
    app->takeEvents();
    const auto& after = *app->head().fx.find(gainFx);
    CHECK(after.params == before.params);
    CHECK(after.patch == before.patch);
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "an FX replacement retires the old editor and its unfinished gestures") {
    run("track.add", R"({"name":"Editor"})");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    const auto fx = *model::Id::parse("fx_1");
    const auto original = *app->head().fx.find(fx);
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    bool stopped = false;
    SUBCASE("while the old plan is playing") {
        REQUIRE(app->transport().play());
        backend.run(1);
    }
    SUBCASE("after engine.stop, while the editor can still send an idle flush") {
        app->stopEngine();
        stopped = true;
    }
    auto* instance = app->instanceOf(fx);
    REQUIRE(instance);
    if (stopped) instance->deactivate();
    REQUIRE(instance->loadState(std::array<std::uint8_t, 4>{30, 0, 0, 0}));
    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    app->pluginEdits().touch(fx, "7");
    if (!stopped) backend.run(1);
    const auto edit = requireValue(app->beginTransaction(kTest, "Replace instrument"));
    model::FxInstance next;
    next.plugin.id = "com.suppleaudio.test.gain";
    next.plugin.name = "Test Gain";
    app->txn().put<model::FxInstance>(fx, next);
    REQUIRE(app->commitTransaction(edit));
    CHECK_FALSE(app->pluginEdits().lastTouched());
    if (stopped) {
        CHECK_FALSE(app->instanceOf(fx));
    } else {
        REQUIRE(app->instanceOf(fx));
        CHECK(app->instanceOf(fx)->info().id == next.plugin.id);
        backend.run(1);
    }
    const auto revision = app->head().version;
    app->tick();
    CHECK(app->head().version == revision);
    CHECK(*app->head().fx.find(fx) == next);
    REQUIRE(app->history().undo());
    CHECK(*app->head().fx.find(fx) == original);
    if (!stopped) {
        REQUIRE(app->instanceOf(fx));
        CHECK(app->instanceOf(fx)->info().id == original.plugin.id);
        backend.run(1);
    }
    REQUIRE(app->history().redo());
    CHECK(*app->head().fx.find(fx) == next);
    app->stopEngine();
    if (!stopped) {
        REQUIRE(app->instanceOf(fx));
        run("fx.remove", R"({"fx":"fx_1"})");
        CHECK_FALSE(app->instanceOf(fx));
        REQUIRE(app->history().undo());
        CHECK(*app->head().fx.find(fx) == next);
    }
}

TEST_CASE_FIXTURE(AppRig, "a movement left unfinished in one project does not reach the next") {
    // An FX of the open project with its editor's hand on the gain, and no engine to play it.
    const auto gainAtRest = [&]() -> const clap_plugin_t* {
        run("track.add", R"({"name":"Gain"})");
        run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        startInCallback(*app, backend);
        app->stopEngine();
        auto* instance = app->instanceOf(*model::Id::parse("fx_1"));
        REQUIRE(instance);
        instance->deactivate();
        return instance->raw();
    };
    const auto* before = gainAtRest();
    auto version = app->head().version;
    gainControl(before)->hand(before, -12, 1);
    app->tick();
    CHECK(app->head().version == version);  // the knob is still held

    REQUIRE(app->newProject({}));
    const auto* after = gainAtRest();
    version = app->head().version;
    gainControl(after)->hand(after, -6, 0);
    app->tick();
    CHECK(app->head().version == version + 1);
    CHECK(savedGain(*app, *model::Id::parse("fx_1")) == doctest::Approx(-6));
}

TEST_CASE_FIXTURE(AppRig, "app rejects plug-in outputs from a replaced plan and a removed FX") {
    run("track.add", R"({"name":"Editor"})");
    REQUIRE(d.execute(
        {"fx.add", j(R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})"), kTest}));
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    auto* instance = app->instanceOf(fx);
    REQUIRE(instance->loadState(std::array<std::uint8_t, 4>{30, 0, 0, 0}));
    REQUIRE(app->transport().play());
    backend.run(1);
    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    backend.run(1);  // an undrained begin/value belongs to the older plan
    run("track.set", R"({"track":"tr_1","name":"New plan"})");
    const auto version = app->head().version;
    app->tick();
    CHECK(app->head().version == version);
    CHECK(app->head().fx.find(fx)->params.empty());
    backend.run(1);
    run("fx.remove", R"({"fx":"fx_1"})");
    const auto removed = app->head().version;
    app->tick();
    CHECK(app->head().version == removed);
    CHECK_FALSE(app->head().fx.contains(fx));
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig,
                  "a plug-in output from before a patch-only edit is not committed over it") {
    // A patch-only edit compiles no plan, so the plan generation no longer
    // tells outputs the plug-in produced before the edit from those after it:
    // the patch sequence they carry does.
    run("track.add", R"({"name":"Gain"})");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
    REQUIRE(
        d.execute({"fx.patch.merge", j(R"({"fx":"fx_1","patch":{"params":{"gain":-6}}})"), kTest}));
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    REQUIRE(app->transport().play());
    backend.run(1);
    app->tick();
    auto* instance = app->instanceOf(fx);
    const auto* plugin = instance->raw();
    const auto* control = gainControl(plugin);
    control->edit(plugin, -12, host::OutputEvent::IsLive);
    backend.run(1);  // the plug-in reports -12, not yet drained
    const auto edits = app->engine()->patchEdits();
    REQUIRE(
        d.execute({"fx.patch.merge", j(R"({"fx":"fx_1","patch":{"params":{"gain":-3}}})"), kTest}));
    REQUIRE(app->engine()->patchEdits() == edits + 1);
    app->tick();
    backend.run(1);
    app->tick();
    CHECK(app->head().fx.find(fx)->patch->find("params")->find("gain")->asDouble() ==
          doctest::Approx(-3));
    CHECK(instance->paramValue(0).value() == doctest::Approx((-3 + 60) / 72.0));
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "a knob let go before another edit reaches the project") {
    // It was reported before the plan of that edit, and is read after it.
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    REQUIRE(app->transport().play());
    backend.run(1);
    app->tick();
    const auto* plugin = app->instanceOf(fx)->raw();
    const auto* control = gainControl(plugin);
    control->hand(plugin, -12, 1 | 2);
    backend.run(1);
    run("track.add");
    app->tick();
    CHECK(savedGain(*app, fx) == doctest::Approx(-12));
    // Begun and heard before one edit, and let go before the next.
    control->hand(plugin, -9, 1);
    backend.run(1);
    app->tick();
    run("track.add");
    control->hand(plugin, -7, 2);
    backend.run(1);
    run("track.add");
    app->tick();
    CHECK(savedGain(*app, fx) == doctest::Approx(-7));
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "an edit of a parameter that a hand holds is the later one") {
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
    run("fx.patch.merge", R"({"fx":"fx_1","patch":{"params":{"gain":-6}}})");
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    REQUIRE(app->transport().play());
    backend.run(1);
    app->tick();
    const auto* plugin = app->instanceOf(fx)->raw();
    const auto* control = gainControl(plugin);
    for (const bool read : {true, false}) {
        CAPTURE(read);
        control->hand(plugin, -12, 1);
        backend.run(1);
        if (read) app->tick();
        run("fx.patch.merge", R"({"fx":"fx_1","patch":{"params":{"gain":-3}}})");
        const auto version = app->head().version;
        backend.run(1);
        app->tick();
        control->hand(plugin, 0, 2 | 4);
        backend.run(1);
        app->tick();
        CHECK(savedGain(*app, fx) == doctest::Approx(-3));
        CHECK(app->head().version == version);
        CHECK(app->instanceOf(fx)->paramValue(0).value() == doctest::Approx((-3 + 60) / 72.0));
        // Moved on after it, the hand has the last word.
        control->hand(plugin, -12, 1);
        backend.run(1);
        app->tick();
        run("fx.patch.merge", R"({"fx":"fx_1","patch":{"params":{"gain":-4}}})");
        control->hand(plugin, -8, 2);
        backend.run(1);
        app->tick();
        CHECK(savedGain(*app, fx) == doctest::Approx(-8));
    }
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig,
                  "without an engine, too, an edit is later than what was reported before") {
    // Nothing plays, so nothing says what was playing as a report was made.
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
    run("fx.patch.merge", R"({"fx":"fx_1","patch":{"params":{"gain":-6}}})");
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    app->stopEngine();
    REQUIRE(app->instanceOf(fx));
    app->instanceOf(fx)->deactivate();
    const auto* plugin = app->instanceOf(fx)->raw();
    const auto* control = gainControl(plugin);
    const auto edit = [&](double gain) {
        run("fx.patch.merge",
            json::Value::object(
                {{"fx", "fx_1"},
                 {"patch",
                  json::Value::object({{"params", json::Value::object({{"gain", gain}})}})}}));
    };
    // Turned and let go, and not looked at before the edit.
    control->hand(plugin, -12, 1 | 2);
    edit(-3);
    auto version = app->head().version;
    app->tick();
    CHECK(savedGain(*app, fx) == doctest::Approx(-3));
    CHECK(app->head().version == version);
    for (const bool read : {true, false}) {
        CAPTURE(read);
        control->hand(plugin, -12, 1);
        if (read) app->tick();
        edit(-4);
        version = app->head().version;
        app->tick();
        control->hand(plugin, 0, 2 | 4);
        app->tick();
        CHECK(savedGain(*app, fx) == doctest::Approx(-4));
        CHECK(app->head().version == version);
        // Moved on after it, the hand has the last word.
        control->hand(plugin, -12, 1);
        app->tick();
        edit(-5);
        control->hand(plugin, -8, 2);
        app->tick();
        CHECK(savedGain(*app, fx) == doctest::Approx(-8));
    }
    // An undo is an edit as well.
    edit(-2);
    edit(-1);
    control->hand(plugin, -12, 1 | 2);
    run("history.undo");
    app->tick();
    CHECK(savedGain(*app, fx) == doctest::Approx(-2));
    // An edit of something else takes nothing from the hand.
    control->hand(plugin, -10, 1 | 2);
    run("track.set", R"({"track":"tr_1","name":"Other"})");
    app->tick();
    CHECK(savedGain(*app, fx) == doctest::Approx(-10));
}

TEST_CASE("a knob that is held as a merge renumbers its effect moves that effect") {
    for (const bool playing : {true, false})
        for (const bool read : {true, false}) {
            CAPTURE(playing);
            CAPTURE(read);
            AppRig rig;
            EngineApp& app = *rig.app;
            rig.run("track.add");
            rig.run("branch.create", R"({"name":"idea"})");
            rig.run("branch.switch", R"({"name":"idea"})");
            rig.run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
            rig.run("fx.patch.merge", R"({"fx":"fx_1","patch":{"params":{"gain":-1}}})");
            rig.run("branch.switch", R"({"name":"main"})");
            rig.run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
            rig.run("fx.patch.merge", R"({"fx":"fx_1","patch":{"params":{"gain":-6}}})");
            const auto was = *model::Id::parse("fx_1"), is = *model::Id::parse("fx_2");
            DummyBackend backend({.mode = DummyBackend::Mode::Manual});
            startInCallback(app, backend);
            REQUIRE(app.transport().play());
            backend.run(1);
            app.tick();
            if (!playing) {
                app.stopEngine();
                app.instanceOf(was)->deactivate();
            }
            const auto block = [&](bool look = true) {
                if (playing) backend.run(1);
                if (look) app.tick();
            };
            const auto* plugin = app.instanceOf(was)->raw();
            const auto* control = gainControl(plugin);
            control->hand(plugin, -12, 1);
            block(read);
            // Main goes over to the line of idea, where the effect it had is another one.
            rig.run("branch.merge", R"({"from":"main","into":"idea"})");
            rig.run("branch.merge", R"({"from":"idea","into":"main"})");
            REQUIRE(app.head().fx.contains(is));
            REQUIRE(savedGain(app, was) == -1);
            REQUIRE(savedGain(app, is) == -6);
            REQUIRE(app.instanceOf(is));
            REQUIRE(app.instanceOf(is)->raw() == plugin);
            const auto version = app.head().version;
            block();
            CHECK(app.head().version == version);  // it is held
            control->hand(plugin, 0, 2 | 4);
            block();
            CHECK(savedGain(app, is) == doctest::Approx(-12));
            CHECK(savedGain(app, was) == -1);
            CHECK(app.head().version == version + 1);
            const auto touched = app.pluginEdits().lastTouched();
            REQUIRE(touched);
            CHECK(touched->fx == is);
            CHECK(app.instanceOf(is)->raw() == plugin);
            app.stopEngine();
        }
}

TEST_CASE_FIXTURE(AppRig,
                  "app holds anticipative plug-in edits until their stream position has played") {
    run("track.add", R"({"name":"Ahead"})");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(
        backend, {.sampleRate = 48000, .blockSize = 64},
        {.anticipative = true, .renderBlock = 64, .renderAheadMs = 4, .workers = 0}));
    REQUIRE(app->transport().play());
    auto& engine = *app->engine();
    REQUIRE(engine.awaitRendered(1 << 20));
    engine.holdRenderer(true);
    REQUIRE(engine.awaitRendererHeld());
    backend.run(1);
    auto* instance = app->instanceOf(fx);
    const auto* plugin = instance->raw();
    const auto* control = gainControl(plugin);
    control->edit(plugin, -9, host::OutputEvent::IsLive);
    engine.holdRenderer(false);
    REQUIRE(engine.awaitRendered(1 << 20));
    engine.holdRenderer(true);
    REQUIRE(engine.awaitRendererHeld());
    const auto version = app->head().version;
    app->tick();
    CHECK(app->head().version == version);  // output was rendered ahead
    backend.run(16);                        // renderer clamps render-ahead to at least 10 ms
    app->tick();
    REQUIRE(app->head().fx.find(fx)->patch);
    CHECK(app->head().fx.find(fx)->patch->find("params")->find("gain")->asDouble() ==
          doctest::Approx(-9));
    engine.holdRenderer(false);
    app->stopEngine();
}

TEST_CASE_FIXTURE(
    AppRig, "a plug-in's state change beyond its parameters reaches the project, and every save") {
    // A sampler loading a file from its editor changes no parameter; it calls
    // clap.state mark_dirty (the edge fixture's markDirty does the same).
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                             {.anticipative = false})
                .ok());
    backend.run(2);
    const auto fx = *model::Id::parse("fx_1");
    host::Instance* instance = app->instanceOf(fx);
    REQUIRE(instance);
    const auto blob = [](const model::Session& s) {
        const auto& state = s.fx.find(kFx)->state;
        REQUIRE(state);
        return s.blobs.at(*state)->data;
    };
    const auto steps = [&] { return run("history.list")["versions"].size(); };
    const auto before = steps();
    changeAndSay(*instance, 7);
    app->tick();
    CHECK(blob(app->head()) == std::vector<std::uint8_t>{0, 0, 0, 7});
    CHECK(steps() == before + 1);
    CHECK(app->instanceOf(fx) == instance);  // the same instance: nothing reloaded
    // Another change to the same plug-in joins that undo step.
    changeAndSay(*instance, 8);
    app->tick();
    CHECK(blob(app->head()) == std::vector<std::uint8_t>{0, 0, 0, 8});
    CHECK(steps() == before + 1);
    // A change it did not report is in the file anyway. A save is no edit of the project.
    const auto inFile = [&] {
        const auto text = requireValue(readTextFile(root.path / "state.json"));
        return blob(requireValue(model::parseProject(text)));
    };
    const auto version = app->head().version;
    REQUIRE(instance->loadState(std::vector<std::uint8_t>{0, 0, 0, 9}));
    run("project.save", R"({"path":"state.json"})");
    CHECK(inFile() == std::vector<std::uint8_t>{0, 0, 0, 9});
    CHECK(app->head().version == version);
    CHECK(blob(app->head()) == std::vector<std::uint8_t>{0, 0, 0, 8});
    // A state the plug-in cannot report (the fixture refuses with 7 first) is
    // named in the save's warnings, and the file keeps the state it had.
    REQUIRE(instance->loadState(std::vector<std::uint8_t>{7, 0, 0, 0}));
    const auto result = run("project.save");
    const json::Value* warnings = result.find("warnings");
    REQUIRE(warnings);
    REQUIRE(warnings->size() == 1);
    const json::Value& warning = warnings->asArray()[0];
    CHECK(warning.find("code")->asString() == "fx.state");
    CHECK(warning.find("path")->asString() == "/fx/fx_1");
    CHECK(inFile() == std::vector<std::uint8_t>{0, 0, 0, 9});
    // The same for a project template.
    const auto templ = run("project.template.save", R"({"name":"stuck"})");
    REQUIRE(templ.find("warnings"));
    CHECK(templ.find("warnings")->size() == 1);
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig,
                  "chain, track template and rack preset saves take a plug-in's unreported state") {
    // A third-party editor edit the plug-in does not report (no parameter
    // output, no clap.state mark_dirty): the model's blob is older than what
    // the plug-in holds. fx.chain.save, track.template.save and
    // rack.preset.save save what it holds, as project.save does, without an
    // undo step; one that cannot report its state keeps the model's, warned.
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");  // fx_1
    run("rack.add", R"({"track":"tr_1"})");
    run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.edge"})");  // fx_2
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                             {.anticipative = false})
                .ok());
    backend.run(2);
    const auto chainFx = *model::Id::parse("fx_1"), rackFx = *model::Id::parse("fx_2");
    host::Instance* chained = app->instanceOf(chainFx);
    host::Instance* racked = app->instanceOf(rackFx);
    REQUIRE(chained);
    REQUIRE(racked);
    // The model's state, or the fixture's default one when it holds none yet.
    const auto modelState = [&](model::Id fx) {
        const auto& state = app->head().fx.find(fx)->state;
        return state ? app->head().blobs.at(*state)->data : std::vector<std::uint8_t>{0, 0, 0, 0};
    };
    const auto before = modelState(chainFx);
    REQUIRE(chained->loadState(std::vector<std::uint8_t>{0, 0, 0, 9}));
    REQUIRE(racked->loadState(std::vector<std::uint8_t>{0, 0, 0, 11}));
    const auto steps = run("history.list")["versions"].size();
    // Every state each file holds, in order.
    const auto states = [](const json::Value& doc, auto&& self) -> std::vector<std::string> {
        std::vector<std::string> out;
        if (doc.isObject()) {
            for (const auto& member : doc.asObject())
                if (member.key == "state" && member.value.isString())
                    out.push_back(member.value.asString());
                else
                    for (auto& s : self(member.value, self)) out.push_back(std::move(s));
        } else if (doc.isArray()) {
            for (const auto& e : doc.asArray())
                for (auto& s : self(e, self)) out.push_back(std::move(s));
        }
        return out;
    };
    const auto saved = [&](const json::Value& result) {
        auto text = requireValue(readTextFile(result.find("path")->asString()));
        auto doc = requireValue(json::parse(text));
        std::vector<std::vector<std::uint8_t>> out;
        for (const auto& s : states(doc, states)) {
            auto bytes = requireValue(base64Decode(s));
            out.push_back(std::move(bytes));
        }
        return out;
    };
    using States = std::vector<std::vector<std::uint8_t>>;
    const std::vector<std::uint8_t> nine{0, 0, 0, 9}, eleven{0, 0, 0, 11};
    const auto chain = run("fx.chain.save", R"({"track":"tr_1","name":"Edge"})");
    CHECK_FALSE(chain.find("warnings"));
    CHECK(saved(chain) == States{nine});
    const auto track = run("track.template.save", R"({"track":"tr_1","name":"Edge"})");
    CHECK_FALSE(track.find("warnings"));
    CHECK(saved(track) == States{nine});
    const auto rack = run("rack.preset.save", R"({"rack":"rk_1","name":"Edge"})");
    CHECK_FALSE(rack.find("warnings"));
    CHECK(saved(rack) == States{eleven});
    // The project and its history are as they were.
    CHECK(modelState(chainFx) == before);
    CHECK(run("history.list")["versions"].size() == steps);
    CHECK(app->instanceOf(chainFx) == chained);
    // The chain loads back with that state.
    run("track.add");
    run("fx.chain.load", R"({"track":"tr_2","name":"Edge"})");
    const auto loaded = app->head().tracks.find(*model::Id::parse("tr_2"))->chain;
    REQUIRE(loaded.size() == 1);
    CHECK(modelState(loaded[0]) == nine);
    // A state the plug-in cannot report (the fixture refuses with 7 first) is
    // warned, and the file keeps the model's.
    REQUIRE(chained->loadState(std::vector<std::uint8_t>{7, 0, 0, 0}));
    for (const char* command : {"fx.chain.save", "track.template.save"}) {
        INFO(command);
        const auto result = run(command, R"({"track":"tr_1","name":"Stuck","replace":true})");
        const json::Value* warnings = result.find("warnings");
        REQUIRE(warnings);
        REQUIRE(warnings->size() == 1);
        CHECK(warnings->asArray()[0].find("code")->asString() == "fx.state");
        CHECK(warnings->asArray()[0].find("path")->asString() == "/fx/fx_1");
        CHECK(saved(result) == States{before});
    }
    REQUIRE(racked->loadState(std::vector<std::uint8_t>{7, 0, 0, 0}));
    const auto stuck = run("rack.preset.save", R"({"rack":"rk_1","name":"Stuck"})");
    REQUIRE(stuck.find("warnings"));
    CHECK(stuck.find("warnings")->asArray()[0].find("path")->asString() == "/fx/fx_2");
    CHECK(saved(stuck) == States{modelState(rackFx)});
    app->stopEngine();
}

namespace {
void addGains(cmd::Dispatcher& bus, unsigned n) {
    REQUIRE(bus.execute({"track.add", j(R"({"name":"Gains"})"), kTest}));
    for (unsigned i = 0; i < n; ++i) {
        REQUIRE(bus.execute({"fx.add", j(R"({"track":"tr_1","plugin":"Test Gain"})"), kTest}));
        auto args = json::Value::object(
            {{"fx", "fx_" + std::to_string(i + 1)}, {"patch", j(R"({"params":{"gain":0}})")}});
        REQUIRE(bus.execute({"fx.patch.merge", std::move(args), kTest}));
    }
}
void lowerGain(EngineApp& app, DummyBackend& backend, model::Id fx) {
    auto* p = app.instanceOf(fx);
    REQUIRE(p);
    REQUIRE(p->setParam(0, 0));
    backend.run(1);
    REQUIRE(p->paramValue(0));
    REQUIRE(*p->paramValue(0) == 0);
}
}  // namespace

TEST_CASE_FIXTURE(AppRig,
                  "a drop counted before its FX is named still recovers the writable value") {
    addGains(d, 1);
    const auto fx = *model::Id::parse("fx_1");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 64},
                             {.anticipative = false, .workers = 0}));
    backend.run(1);
    app->tick();
    lowerGain(*app, backend, fx);
    EngineTestAccess::countOutputDrop(*app->engine());  // callback is preempted here
    app->tick();
    EngineTestAccess::nameOutputDrop(*app->engine(), fx);  // callback finishes publication
    app->tick();
    app->tick();
    CHECK(savedGain(*app, fx) == -60);
    // The missing value becomes recoverable only after another counted loss.
    EngineTestAccess::countOutputDrop(*app->engine());
    app->tick();
    CHECK(savedGain(*app, fx) == -60);
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "a consumer gesture-capacity overflow recovers the FX it dropped") {
    addGains(d, 65);
    const auto target = *model::Id::parse("fx_65");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 64},
                             {.anticipative = false, .workers = 0}));
    backend.run(1);
    app->tick();
    lowerGain(*app, backend, target);
    for (unsigned n = 1; n <= 64; ++n)
        for (unsigned param = 0; param < 2; ++param)
            EngineTestAccess::enqueueOutput(*app->engine(), {model::Kind::Fx, n}, param,
                                            host::OutputEvent::Kind::GestureBegin);
    EngineTestAccess::enqueueOutput(*app->engine(), target, 0,
                                    host::OutputEvent::Kind::GestureBegin);
    EngineTestAccess::enqueueOutput(*app->engine(), target, 0, host::OutputEvent::Kind::ParamValue,
                                    0);
    app->tick();
    app->tick();
    app->tick();
    CHECK(savedGain(*app, target) == -60);
    // A full identity table is the documented conservative fallback.
    for (unsigned n = 1; n <= 513; ++n) {
        EngineTestAccess::countOutputDrop(*app->engine());
        EngineTestAccess::nameOutputDrop(*app->engine(), {model::Kind::Fx, n});
    }
    app->tick();
    CHECK(savedGain(*app, target) == -60);
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "another FX's overflow keeps a healthy writable output") {
    addGains(d, 1);
    run("track.add", R"({"name":"Edge"})");
    REQUIRE(d.execute(
        {"fx.add", j(R"({"track":"tr_2","plugin":"com.suppleaudio.test.edge"})"), kTest}));
    const auto gainId = *model::Id::parse("fx_1"), edgeId = *model::Id::parse("fx_2");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 64},
                             {.anticipative = false, .workers = 0}));
    backend.run(1);
    app->tick();
    auto* gain = app->instanceOf(gainId);
    const auto* plugin = gain->raw();
    const auto* control = gainControl(plugin);
    REQUIRE(app->instanceOf(edgeId)->loadState(std::array<std::uint8_t, 4>{13, 0, 0, 0}));
    control->edit(plugin, -12, host::OutputEvent::IsLive | host::OutputEvent::DontRecord);
    backend.run(1);
    app->tick();
    CHECK(app->engine()->pluginOutputDrops() > 0);
    CHECK(savedGain(*app, gainId) == doctest::Approx(-12));
    app->stopEngine();
}

TEST_CASE("a project file has the state that a plug-in has now, and none that it had before") {
    EdgeRig rig(true);
    for (std::uint8_t last = 1; last < 8; ++last) {
        changeAndSay(*rig.app->instanceOf(kFx), last);
        rig.settle();
        rig.run("track.set", R"({"track":"tr_1","name":")" + std::to_string(last) + "\"}");
    }
    CHECK(rig.stored() == Bytes{0, 0, 0, 7});
    rig.run("project.save", R"({"path":"states.json"})");
    const auto text = requireValue(readTextFile(rig.root.path / "states.json"));
    const auto saved = requireValue(model::parseProject(text));
    CHECK(std::distance(saved.blobs.begin(), saved.blobs.end()) == 1);
    CHECK(saved.blobs.at(*saved.fx.find(kFx)->state)->data == Bytes{0, 0, 0, 7});
    // Undo has them all.
    for (std::uint8_t last = 6; last > 0; --last) {
        rig.run("history.undo");
        rig.run("history.undo");
        CHECK(rig.held() == Bytes{0, 0, 0, last});
    }
}
