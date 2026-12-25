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
        AppRig rig;
        EngineApp& app = *rig.app;
        DummyBackend backend{DummyBackend::Options{.mode = DummyBackend::Mode::Manual}};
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
