// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <string>
#include <vector>

#include "supple/engine/offline.h"

using namespace supple;
using namespace supple::engine;

TEST_CASE("undo to an FX without saved settings restores its factory state") {
    const std::filesystem::path fixture = FIXTURE_CLAP_PATH;
    const auto plugins = requireValue(host::scan(std::span(&fixture, 1)));
    InstancePool pool([&](const model::PluginRef& ref) -> Result<host::PluginInfo> {
        for (const auto& plugin : plugins)
            if (plugin.id == ref.id) return plugin;
        return Error("engine.plugin_missing", ref.id);
    });
    const auto session = model::Session::create();
    const model::Id id{model::Kind::Fx, 1};
    model::FxInstance original;

    SUBCASE("semantic patch") {
        original.plugin.id = "com.suppleaudio.test.gain";
        auto initial = requireValue(pool.get(id, original, session));
        const auto factory = requireValue(initial->paramValue(0));
        auto changed = original;
        changed.patch =
            json::parse(R"({"schema":"supple.test-gain-patch/1.0","params":{"gain":-12}})").value();
        auto edited = requireValue(pool.get(id, changed, session));
        CHECK(edited->paramValue(0).value() != factory);
        auto restored = requireValue(pool.get(id, original, session));
        CHECK(restored->paramValue(0).value() == factory);
        CHECK(pool.get(id, original, session).value() == restored);
    }

    SUBCASE("opaque state while the old instance is processing") {
        original.plugin.id = "com.suppleaudio.test.edge";
        auto initial = requireValue(pool.get(id, original, session));
        const auto factory = initial->tail();
        auto changed = original;
        changed.state = "sha256:changed";
        auto saved = session;
        saved.blobs.put(*changed.state,
                        std::make_shared<const model::Blob>(model::Blob{{0, 7, 0, 0}}));
        auto edited = requireValue(pool.get(id, changed, saved));
        CHECK(edited->tail() == 7);
        REQUIRE(edited->activate(48000, 1, 256));
        REQUIRE(edited->startProcessing());
        auto restored = requireValue(pool.get(id, original, session));
        CHECK(restored->tail() == factory);
        CHECK(restored != edited);
        CHECK(pool.retired() == 1);
        CHECK(edited->processing());
        CHECK(edited->tail() == 7);
        edited->stopProcessing();
    }
}

TEST_CASE("a state is never loaded into a plug-in that an executor is about to start") {
    const std::filesystem::path fixture = FIXTURE_CLAP_PATH;
    const auto plugins = requireValue(host::scan(std::span(&fixture, 1)));
    InstancePool pool([&](const model::PluginRef& ref) -> Result<host::PluginInfo> {
        for (const auto& plugin : plugins)
            if (plugin.id == ref.id) return plugin;
        return Error("engine.plugin_missing", ref.id);
    });
    auto session = model::Session::create();
    const model::Id id{model::Kind::Fx, 1};
    const auto edge = [&](std::uint8_t tail) {
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.edge";
        fx.state = "sha256:" + std::to_string(tail);
        session.blobs.put(*fx.state,
                          std::make_shared<const model::Blob>(model::Blob{{0, tail, 0, 0}}));
        return fx;
    };
    auto* first = requireValue(pool.get(id, edge(7), session));
    REQUIRE(first->activate(48000, 1, 256));
    // Nobody is near it: it takes the state itself, and is free again.
    CHECK(pool.get(id, edge(8), session).value() == first);
    CHECK(first->owner() == nullptr);

    const char executor = 0;
    REQUIRE(first->claimOwner(&executor));  // and has not called start_processing yet
    auto* next = requireValue(pool.get(id, edge(9), session));
    CHECK(next != first);
    CHECK(first->tail() == 8);
    CHECK(next->tail() == 9);
    first->setOwner(nullptr);

    // One that would not start has an owner too, and nobody who would start it.
    REQUIRE(next->activate(48000, 1, 256));
    next->setOwner(&host::Instance::kStartRefused);
    CHECK(pool.get(id, edge(10), session).value() == next);
    CHECK(next->owner() == &host::Instance::kStartRefused);
    next->forgetRefusal();
    CHECK(next->owner() == nullptr);
}

TEST_CASE("a plug-in that takes another's place has a record of its own") {
    const std::filesystem::path fixture = FIXTURE_CLAP_PATH;
    const auto plugins = requireValue(host::scan(std::span(&fixture, 1)));
    InstancePool pool([&](const model::PluginRef& ref) -> Result<host::PluginInfo> {
        for (const auto& plugin : plugins)
            if (plugin.id == ref.id) return plugin;
        return Error("engine.plugin_missing", ref.id);
    });
    const auto session = model::Session::create();
    const model::Id id{model::Kind::Fx, 1};
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.edge";
    REQUIRE(requireValue(pool.get(id, fx, session))->activate(48000, 1, 256));
    pool.service(id);
    pool.rememberLatency(id, 64);
    REQUIRE(pool.ranInProcess().size() == 1);
    // The new one has not run: it settles no crash report and compensates nothing yet.
    fx.plugin.id = "com.suppleaudio.test.gain";
    REQUIRE(pool.get(id, fx, session));
    CHECK(pool.ranInProcess().empty());
    CHECK(pool.rememberedLatency(id) == 0);
}

TEST_CASE("an unchanged FX costs the pool no patch serialization") {
    // Whether an FX changed since the last compile is read off the model's
    // storage, not by serializing its patch.
    const std::filesystem::path fixture = FIXTURE_CLAP_PATH;
    const auto plugins = requireValue(host::scan(std::span(&fixture, 1)));
    InstancePool pool([&](const model::PluginRef& ref) -> Result<host::PluginInfo> {
        for (const auto& plugin : plugins)
            if (plugin.id == ref.id) return plugin;
        return Error("engine.plugin_missing", ref.id);
    });
    const auto patch = [](int gain) {
        return json::parse(R"({"schema":"supple.test-gain-patch/1.0","params":{"gain":)" +
                           std::to_string(gain) + "}}")
            .value();
    };
    model::EditTxn t(model::Session::create(), 1);
    std::vector<model::Id> ids;
    for (int i = 0; i < 8; ++i) {
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.gain";
        fx.patch = patch(-i);
        ids.push_back(t.create(fx));
        t.modify<model::Track>(model::kMaster, [&](auto& m) { m.chain.push_back(ids.back()); });
    }
    auto committed = requireValue(t.commit());
    const auto first = committed;
    const auto getAll = [&](const model::Session& s) {
        for (const auto id : ids) REQUIRE(pool.get(id, *s.fx.find(id), s));
    };
    getAll(first);
    const auto settled = pool.patchSerializations();
    getAll(first);  // a reload: nothing changed
    CHECK(pool.patchSerializations() == settled);
    const auto before = pool.find(ids[3])->paramValue(0).value();
    model::EditTxn edit(first, 2);
    edit.modify<model::FxInstance>(ids[3], [&](auto& fx) { fx.patch = patch(-20); });
    model::Track renamed = *first.tracks.find(model::kMaster);
    renamed.name = "Renamed";
    edit.modify<model::Track>(model::kMaster, [&](auto& m) { m = renamed; });
    auto edited = requireValue(edit.commit());
    const auto second = edited;
    getAll(second);  // the edited FX alone, once
    CHECK(pool.patchSerializations() == settled + 1);
    CHECK(pool.find(ids[3])->paramValue(0).value() != before);
}

TEST_CASE("a compile finds the restarting instances in one pass over the pool") {
    // Asked once per stage instead, a compile is quadratic in the plug-in count.
    const std::filesystem::path fixture = FIXTURE_CLAP_PATH;
    const auto plugins = requireValue(host::scan(std::span(&fixture, 1)));
    InstancePool pool([&](const model::PluginRef& ref) -> Result<host::PluginInfo> {
        for (const auto& plugin : plugins)
            if (plugin.id == ref.id) return plugin;
        return Error("engine.plugin_missing", ref.id);
    });
    model::EditTxn t(model::Session::create(), 1);
    for (int i = 0; i < 16; ++i) {
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.gain";
        const auto id = t.create(fx);
        t.modify<model::Track>(model::kMaster, [&](auto& m) { m.chain.push_back(id); });
    }
    auto committed = requireValue(t.commit());
    const OfflineSettings settings{.endSeconds = 0.01};
    REQUIRE(renderOffline(committed, pool, settings));  // the instances exist
    REQUIRE(pool.size() == 16);
    const auto before = pool.restartLookups();
    REQUIRE(renderOffline(committed, pool, settings));  // one compile
    CHECK(pool.restartLookups() - before <= pool.size());
}

TEST_CASE("an FX the pool remembers is compared by text once it may not describe the instance") {
    // The comparison is skipped only when the instance was last
    // configured from this very session object, and nothing changed it since.
    const std::filesystem::path fixture = FIXTURE_CLAP_PATH;
    const auto plugins = requireValue(host::scan(std::span(&fixture, 1)));
    InstancePool pool([&](const model::PluginRef& ref) -> Result<host::PluginInfo> {
        for (const auto& plugin : plugins)
            if (plugin.id == ref.id) return plugin;
        return Error("engine.plugin_missing", ref.id);
    });
    const auto patch = [](int gain) {
        return json::parse(R"({"schema":"supple.test-gain-patch/1.0","params":{"gain":)" +
                           std::to_string(gain) + "}}")
            .value();
    };
    model::EditTxn t(model::Session::create(), 1);
    model::FxInstance gain;
    gain.plugin.id = "com.suppleaudio.test.gain";
    gain.patch = patch(-6);
    const model::Id id = t.create(gain);
    t.modify<model::Track>(model::kMaster, [&](auto& m) { m.chain.push_back(id); });
    auto committed = requireValue(t.commit());
    const auto session = committed;
    const model::FxInstance& own = *session.fx.find(id);
    auto first = requireValue(pool.get(id, own, session));
    const auto applied = first->paramValue(0).value();

    SUBCASE("an acknowledged output patch whose commit did not happen") {
        // The plug-in moved its own parameter and the app acknowledged that
        // patch, but the session kept the object from before.
        const auto moved = json::writeCompact(patch(-20));
        REQUIRE(first->setPatch(moved, CLAP_SUPPLE_SET_REPLACE));
        pool.acknowledgeOutputPatch(id, patch(-20));
        REQUIRE(first->paramValue(0).value() != applied);
        auto again = requireValue(pool.get(id, own, session));
        CHECK(again->paramValue(0).value() == applied);
    }

    SUBCASE("an acknowledged output state whose commit did not happen") {
        // The same through the plug-in's state: it changed itself and the app
        // acknowledged the state it published, but the session kept the
        // patch object from before.
        const auto moved = json::writeCompact(patch(-20));
        REQUIRE(first->setPatch(moved, CLAP_SUPPLE_SET_REPLACE));
        auto published = own;
        published.patch.reset();
        published.state = "sha256:published";
        pool.acknowledgeOutputState(id, published);
        REQUIRE(first->paramValue(0).value() != applied);
        auto again = requireValue(pool.get(id, own, session));
        CHECK(again->paramValue(0).value() == applied);
    }

    SUBCASE("a recreated instance whose state failed to load") {
        // A state edit recreates a processing instance; its blob is missing,
        // so the fresh instance keeps its defaults. Undo returns the object
        // the old instance was configured from: the fresh one needs its patch.
        REQUIRE(first->activate(48000, 1, 256));
        REQUIRE(first->startProcessing());
        auto stateful = gain;
        stateful.patch.reset();
        stateful.state = "sha256:missing";
        CHECK_FALSE(pool.get(id, stateful, session));
        auto undone = requireValue(pool.get(id, own, session));
        CHECK(undone != first);
        CHECK(undone->paramValue(0).value() == applied);
        first->stopProcessing();
    }

    SUBCASE("a copy with another patch than the session's") {
        auto copy = own;
        copy.patch = patch(-20);
        auto edited = requireValue(pool.get(id, copy, session));
        CHECK(edited->paramValue(0).value() != applied);
        auto back = requireValue(pool.get(id, own, session));
        CHECK(back->paramValue(0).value() == applied);
    }
}
