// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The edge fixture as the one FX of a project.
#pragma once

#include <clap/clap.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/base/sleep.h>
#include <supple/engine/app.h>
#include <supple/host/instance.h>
#include <supple/model/project_file.h>
#include <supple/test/result.h>

#include <chrono>
#include <memory>
#include <vector>

#include "app_rig.h"
#include "playback/playback_fixture.h"

namespace app_test {
using Bytes = std::vector<std::uint8_t>;
inline const model::Id kFx{model::Kind::Fx, 1};

// The edge fixture changes the last byte of its state and says that it changed (clap.state
// mark_dirty), as a sampler does whose editor loaded a file.
inline void changeAndSay(host::Instance& instance, std::uint8_t last) {
    struct Control {
        void (*requestProcess)(const clap_plugin_t*);
        void (*rescan)(const clap_plugin_t*, bool);
        void (*clear)(const clap_plugin_t*, clap_id, clap_param_clear_flags);
        void (*restart)(const clap_plugin_t*);
        void (*markDirty)(const clap_plugin_t*, std::uint8_t);
    };
    const auto* control = static_cast<const Control*>(
        instance.raw()->get_extension(instance.raw(), "supple.test.edge-control"));
    REQUIRE(control);
    control->markDirty(instance.raw(), last);
}

// The edge fixture on a track, playing or with the engine stopped.
struct EdgeRig : AppRig {
    DummyBackend backend{DummyBackend::Options{.mode = DummyBackend::Mode::Manual}};
    explicit EdgeRig(bool playing) {
        run("track.add");
        run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
        startInCallback(*app, backend);
        settle();
        if (!playing) app->stopEngine();
        REQUIRE(app->instanceOf(kFx));
    }
    ~EdgeRig() { app->stopEngine(); }
    // Both executors take over the latest plan, and what it left out goes.
    void settle() {
        for (int i = 0; i < 4 || app->preparingAudio(); ++i) {
            if (app->engine()) backend.run(1);
            app->tick();
            if (app->preparingAudio()) supple::sleepFor(std::chrono::milliseconds(1));
        }
    }
    Bytes held() {
        settle();
        if (!app->engine()) startInCallback(*app, backend);  // it loads the project then
        host::Instance* instance = app->instanceOf(kFx);
        REQUIRE(instance);
        return requireValue(instance->saveState());
    }
    void changeSilently(const Bytes& state) {
        REQUIRE(app->instanceOf(kFx));
        REQUIRE(app->instanceOf(kFx)->loadState(state));
    }
    // An edit of the project, as a preset is.
    void setState(const Bytes& state) {
        const auto step = requireValue(app->beginTransaction(kTest, "State"));
        const auto hash = "sha256:" + sha256Hex(state);
        app->txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{state}));
        app->txn().modify<model::FxInstance>(kFx, [&](auto& fx) { fx.state = hash; });
        REQUIRE(app->commitTransaction(step));
    }
    Bytes stored() { return storedIn(app->head()); }
    // What a project file in its folder has.
    Bytes inFile(const char* name) {
        const auto text = requireValue(readTextFile(root.path / name));
        return storedIn(*requireValue(model::parseProjectFile(text)).store.head());
    }

  private:
    static Bytes storedIn(const model::Session& s) {
        const auto& state = s.fx.find(kFx)->state;
        return state ? s.blobs.at(*state)->data : Bytes{};
    }
};
}  // namespace app_test
