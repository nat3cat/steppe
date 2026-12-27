// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a person sets in a plug-in's own editor reaches the project, whether or not audio runs and
// whether or not the plug-in says so.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/host/instance.h>
#include <supple/test/result.h>

#include "plugins/edge_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
// Shown, its editor moves parameter 7 to 5 and then to 10, and only process() takes that over.
constexpr std::uint8_t kPolls = 54;
const NativeWindow kParent{nativeWindowKind(), 0x123456789abULL};

double level(const EngineApp& app) {
    const auto& params = app.head().fx.find(kFx)->params;
    const auto found = params.find(7);
    return found == params.end() ? 0.0 : found->second;
}
}  // namespace

TEST_CASE("without an audio device, what an editor sets is one undo step") {
    // The engine has never run, or stopped with the plug-in active in it.
    for (const bool ran : {false, true}) {
        CAPTURE(ran);
        DummyBackend backend{DummyBackend::Options{.mode = DummyBackend::Mode::Manual}};
        AppRig rig;
        EngineApp& app = *rig.app;
        rig.run("track.add");
        rig.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
        setEdgeMode(app, kFx, kPolls);
        if (ran) {
            startInCallback(app, backend);
            app.stopEngine();
        }
        CHECK((app.instanceOf(kFx) != nullptr) == ran);
        host::Instance* instance = requireValue(app.instanceFor(kFx));
        CHECK(instance->active() == ran);
        app.setFixedClock(1000);
        app.tick();
        const auto version = app.head().version;
        REQUIRE(instance->openEditor(kParent, 1));
        app.setFixedClock(2000);
        app.tick();
        CHECK(level(app) == 10);
        CHECK(app.head().version == version + 1);
        CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
        const Bytes state = requireValue(instance->saveState());
        CHECK(state == Bytes{kPolls, 10, 0, 0});
        CHECK(app.head().blobs.at(*app.head().fx.find(kFx)->state)->data == state);
        // It is looked after for as long as its editor is open, now and then.
        CHECK(app.nextServiceDelayMs().value_or(9999) <= 100);
        app.setFixedClock(3000);
        app.tick();
        CHECK(app.head().version == version + 1);
        CHECK_FALSE(instance->processing());
        CHECK(instance->owner() == nullptr);
        // The engine takes it over as it is.
        startInCallback(app, backend);
        backend.run(2);
        app.tick();
        CHECK(app.instanceOf(kFx) == instance);
        CHECK(requireValue(instance->saveState()) == state);
        CHECK(app.head().version == version + 1);
        instance->closeEditor();
        app.stopEngine();
    }
}

TEST_CASE("without an audio device, an editor that closes at once or a save loses no edit") {
    for (const bool saves : {false, true}) {
        CAPTURE(saves);
        AppRig rig;
        EngineApp& app = *rig.app;
        rig.run("track.add");
        rig.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
        setEdgeMode(app, kFx, kPolls);
        app.setFixedClock(1000);
        app.tick();
        host::Instance* instance = requireValue(app.instanceFor(kFx));
        REQUIRE(instance->openEditor(kParent, 1));
        app.tick();  // too soon after the last one
        CHECK(level(app) == 0);
        if (saves)
            rig.run("project.save", R"({"path":"edited.json"})");
        else
            app.pluginEdits().editorLeft(kFx);
        CHECK(level(app) == 10);
        const auto version = app.head().version;
        instance->closeEditor();
        app.setFixedClock(2000);
        app.tick();
        CHECK(app.head().version == version);
        rig.run("history.undo");
        CHECK(level(app) == 0);
    }
}

namespace {
// Someone in the editor of the edge fixture. It says nothing of what it changes in its state.
struct EditorRig : EdgeRig {
    using EdgeRig::EdgeRig;
    host::Instance& open(const Bytes& state) {
        setState(state);
        settle();
        auto* instance = requireValue(app->instanceFor(kFx));
        REQUIRE(instance->openEditor(kParent, 1));
        settle();  // what the fixture does as it is shown
        app->pluginEdits().editorEntered(kFx);
        return *instance;
    }
    // Changes `state` in the editor and turns away. Whether that made a step.
    bool leaves(const Bytes& state) {
        changeSilently(state);
        return leaves();
    }
    bool leaves() {
        const auto version = app->head().version;
        app->pluginEdits().editorLeft(kFx);
        settle();
        if (app->head().version == version) return false;
        const auto steps = app->versions().history(2);
        CHECK(steps.back()->id == version);
        CHECK(steps.front()->txn.label == "Plug-in state");
        return true;
    }
    Bytes holds() { return requireValue(app->instanceOf(kFx)->saveState()); }
};
}  // namespace

TEST_CASE("a state changed in an editor without a word is one step once someone turns away") {
    for (const bool playing : {true, false}) {
        CAPTURE(playing);
        EditorRig rig(playing);
        rig.open({0, 1, 0, 0});
        CHECK_FALSE(rig.leaves());  // a look
        rig.app->pluginEdits().editorEntered(kFx);
        CHECK(rig.leaves({0, 1, 0, 9}));
        CHECK(rig.stored() == Bytes{0, 1, 0, 9});
        CHECK_FALSE(rig.leaves());
        // The step is undone where it was made, in the running plug-in.
        rig.run("history.undo");
        rig.settle();
        CHECK(rig.holds() == Bytes{0, 1, 0, 0});
        // Turning to it and away again takes nothing of what can be redone.
        rig.app->pluginEdits().editorEntered(kFx);
        CHECK_FALSE(rig.leaves());
        rig.run("history.redo");
        rig.settle();
        CHECK(rig.holds() == Bytes{0, 1, 0, 9});
        // Closing is turning away too.
        rig.app->pluginEdits().editorEntered(kFx);
        rig.changeSilently({0, 1, 0, 7});
        rig.app->pluginEdits().editorLeft(kFx);
        if (auto* instance = rig.app->instanceOf(kFx)) instance->closeEditor();
        rig.settle();
        CHECK(rig.stored() == Bytes{0, 1, 0, 7});
    }
}

TEST_CASE("a save takes what an open editor did without a word, as a step or beside a redo") {
    for (const bool playing : {true, false}) {
        CAPTURE(playing);
        EditorRig rig(playing);
        auto& app = *rig.app;
        auto& instance = rig.open({0, 1, 0, 0});
        rig.changeSilently({0, 1, 0, 9});
        REQUIRE(app.save(rig.root.path / "song.supple"));
        CHECK(app.versions().history(1).front()->txn.label == "Plug-in state");
        CHECK(rig.stored() == Bytes{0, 1, 0, 9});
        CHECK(rig.inFile("song.supple") == Bytes{0, 1, 0, 9});
        // Undone steps can be redone after a save, and what the editor did is in the file all the
        // same. It is a step when someone turns away.
        rig.run("track.set", R"({"track":"tr_1","name":"Later"})");
        rig.run("history.undo");
        rig.settle();
        const auto version = app.head().version;
        rig.changeSilently({0, 1, 0, 7});
        for (const char* as : {"song.supple", "copy.supple"}) {
            REQUIRE(app.save(rig.root.path / as));
            rig.settle();
            CHECK(app.head().version == version);
            CHECK(app.versions().canRedo());
            CHECK(rig.inFile(as) == Bytes{0, 1, 0, 7});
        }
        CHECK(rig.leaves());
        CHECK(rig.stored() == Bytes{0, 1, 0, 7});
        instance.closeEditor();
    }
}

TEST_CASE("a plug-in that says automation changed its state is not edited by that") {
    EditorRig rig(true);
    const auto edit = [&] { rig.run("track.set", R"({"track":"tr_1","name":"Later"})"); };
    rig.setState({30, 0, 0, 0});
    rig.run(
        "env.add",
        R"({"fx":"fx_1","param":"Flushes","points":[{"beat":0,"value":100},{"beat":1,"value":200}]})");
    edit();
    rig.run("history.undo");
    rig.settle();
    const auto version = rig.app->head().version;
    REQUIRE(rig.app->transport().play());
    for (const bool playing : {true, false}) {
        CAPTURE(playing);
        for (int i = 0; i < 20; ++i) rig.settle();
        if (!playing) REQUIRE(rig.app->transport().stop());
        changeAndSay(*rig.app->instanceOf(kFx), playing ? 1 : 2);
        for (int i = 0; i < 20; ++i) rig.settle();
        CHECK(rig.app->head().version == version);
        CHECK(rig.app->versions().canRedo());
    }
    // It says so again with nothing that could have moved it since.
    changeAndSay(*rig.app->instanceOf(kFx), 3);
    rig.settle();
    CHECK(rig.app->head().version != version);
    CHECK(rig.app->versions().history(1).front()->txn.label == "Plug-in state");
}

TEST_CASE("a plug-in whose state reads differently each time makes no step by being looked at") {
    EditorRig rig(true);
    rig.open({55, 0, 0, 0});
    const auto version = rig.app->head().version;
    CHECK_FALSE(rig.leaves());
    CHECK_FALSE(rig.leaves());
    CHECK(rig.app->head().version == version);
}

TEST_CASE("what automation did to a plug-in while its editor was open is nobody's edit") {
    EditorRig rig(true);
    rig.open({30, 0, 0, 0});  // parameter 7 is part of its state
    rig.run(
        "env.add",
        R"({"fx":"fx_1","param":"Flushes","points":[{"beat":0,"value":100},{"beat":1,"value":200}]})");
    rig.settle();
    rig.app->pluginEdits().editorEntered(kFx);
    const Bytes before = rig.holds();
    REQUIRE(rig.app->transport().play());
    for (int i = 0; i < 50; ++i) rig.settle();
    CHECK(rig.holds() != before);
    CHECK_FALSE(rig.leaves());
    REQUIRE(rig.app->transport().stop());
    rig.settle();
    CHECK_FALSE(rig.leaves());
    // With the transport stopped, what changes is an edit again.
    rig.app->pluginEdits().editorEntered(kFx);
    Bytes edited = rig.holds();
    edited[3] = 9;
    CHECK(rig.leaves(edited));
    CHECK(rig.stored() == edited);
}

TEST_CASE("a drawn wet level changes nothing in a plug-in: what is edited meanwhile is an edit") {
    EditorRig rig(true);
    rig.open({0, 1, 0, 0});
    rig.run(
        "env.add",
        R"({"fx":"fx_1","param":"host.wet","points":[{"beat":0,"value":100},{"beat":1,"value":0}]})");
    rig.settle();
    rig.app->pluginEdits().editorEntered(kFx);
    REQUIRE(rig.app->transport().play());
    rig.settle();
    CHECK(rig.leaves({0, 1, 0, 9}));
    CHECK(rig.stored() == Bytes{0, 1, 0, 9});
}

TEST_CASE("what a rack's cable does to a plug-in is nobody's edit") {
    // An LFO moves a parameter that takes no modulation, also while the transport is stopped.
    DummyBackend backend{DummyBackend::Options{.mode = DummyBackend::Mode::Manual}};
    AppRig rig;
    rig.run("rack.add");
    rig.run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.fixed-gain"})");
    rig.run("module.add", R"({"rack":"rk_1","type":"lfo","params":{"rate":7}})");
    rig.run("cable.add", R"({"from":"mo_2.out_l","to":"mo_1.l"})");
    rig.run("cable.add", R"({"from":"mo_3.out","to":"fx_1.0","amount":0.3})");
    startInCallback(*rig.app, backend);
    const auto turn = [&] {
        for (int i = 0; i < 20; ++i) {
            backend.run(1);
            rig.app->tick();
        }
    };
    turn();
    const auto held = [&] { return requireValue(rig.app->instanceOf(kFx)->saveState()); };
    const Bytes before = held();
    const auto version = rig.app->head().version;
    rig.app->pluginEdits().editorEntered(kFx);
    backend.run(20);  // no tick, which would end the visit: there is no window
    CHECK(held() != before);
    rig.app->pluginEdits().editorLeft(kFx);
    turn();
    CHECK(rig.app->head().version == version);
    rig.app->stopEngine();
}

TEST_CASE("a frozen channel's rack keeps its values, also when a plug-in's own editor moves one") {
    for (const bool frozen : {false, true}) {
        CAPTURE(frozen);
        DummyBackend backend{DummyBackend::Options{.mode = DummyBackend::Mode::Manual}};
        AppRig rig;
        rig.run("track.add");
        rig.run("item.add", R"({"track":"tr_1","notation":"voice a; 1: C4:w"})");
        rig.run("rack.add", R"({"track":"tr_1"})");
        rig.run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.edge"})");
        rig.run("cable.add", R"({"from":"mo_2.out_l","to":"mo_1.l"})");
        rig.run("track.add", R"({"type":"buss"})");  // the rack plays on, into this
        rig.run("route.add", R"({"from":{"module":"mo_1"},"to":"tr_2"})");
        setEdgeMode(*rig.app, kFx, kPolls);
        if (frozen) rig.run("track.freeze", R"({"track":"tr_1"})");
        startInCallback(*rig.app, backend);
        const auto turn = [&] {
            for (int i = 0; i < 4; ++i) {
                backend.run(1);
                rig.app->tick();
            }
        };
        turn();
        const auto version = rig.app->head().version;
        const auto before = *rig.app->head().fx.find(kFx);
        host::Instance* instance = rig.app->instanceOf(kFx);
        REQUIRE(instance);
        REQUIRE(instance->openEditor(kParent, 1));  // it moves its level
        turn();
        instance->closeEditor();
        turn();
        CHECK(rig.app->head().version == version + (frozen ? 0 : 1));
        const auto after = *rig.app->head().fx.find(kFx);
        CHECK((after.params == before.params && after.state == before.state) == frozen);
        for (const auto& [topic, payload] : rig.app->takeEvents()) CHECK(topic != "engine.error");
        rig.app->stopEngine();
    }
}

TEST_CASE("an edit made in the editor of a rack's plug-in is heard at any block size") {
    // The rack runs its modules 32 frames at a time: the fixture begins its gesture in one of these
    // runs, ends it in the next and says nothing in the others.
    for (const std::uint32_t block : {32u, 128u, 1024u}) {
        CAPTURE(block);
        DummyBackend backend{DummyBackend::Options{.mode = DummyBackend::Mode::Manual}};
        AppRig rig;
        rig.run("rack.add");
        rig.run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.edge"})");
        setEdgeMode(*rig.app, kFx, kPolls);
        REQUIRE(rig.app->startEngine(backend, {.sampleRate = 48000, .blockSize = block},
                                     {.anticipative = false, .workers = 0}));
        const auto turn = [&] {
            for (int i = 0; i < 4; ++i) {
                backend.run(1);
                rig.app->tick();
            }
        };
        turn();
        host::Instance* instance = rig.app->instanceOf(kFx);
        REQUIRE(instance);
        const auto version = rig.app->head().version;
        REQUIRE(instance->openEditor(kParent, 1));
        // The gesture's start, two values and its end, once each and where they were.
        backend.run((64 + block - 1) / block);
        std::vector<std::uint32_t> times;
        for (const auto& output : rig.app->engine()->takePluginOutputs().events)
            times.push_back(output.event.time);
        CHECK(times == (block == 32 ? std::vector<std::uint32_t>{0, 0, 0, 0}
                                    : std::vector<std::uint32_t>{0, 0, 32, 32}));
        backend.run(2);
        CHECK(rig.app->engine()->takePluginOutputs().events.empty());
        instance->closeEditor();
        REQUIRE(instance->openEditor(kParent, 1));
        turn();
        CHECK(level(*rig.app) == 10);
        CHECK(rig.app->head().version == version + 1);
        instance->closeEditor();
        rig.app->stopEngine();
    }
}
