// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine app tests' common start: an app in a folder of its own over a
// dispatcher, with run() for a command that must work and refusal() for one
// that must not. A test opts in with TEST_CASE_FIXTURE(AppRig, ...).
#pragma once

#include <doctest/doctest.h>
#include <supple/base/sha256.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app_test_support.h"

namespace app_test {

// A command's arguments as JSON text or as a value already built.
struct Args {
    json::Value value;
    Args(const char* text) : value(j(text)) {}
    Args(const std::string& text) : value(j(text)) {}
    Args(std::string_view text) : value(j(text)) {}
    Args(json::Value v) : value(std::move(v)) {}
};

struct AppRig {
    explicit AppRig(bool player = false) : app(makeApp(root.path, player)) {}
    Root root;
    std::unique_ptr<EngineApp> app;
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher d{registry, *app};

    json::Value run(std::string name, Args args = "{}", cmd::Origin origin = kTest) {
        auto r = d.execute({std::move(name), std::move(args.value), std::move(origin)});
        REQUIRE(r);
        return std::move(*r);
    }
    Error refusal(std::string name, Args args) {
        auto r = d.execute({std::move(name), std::move(args.value), kTest});
        REQUIRE_FALSE(r);
        return r.error();
    }
};

// The edge fixture's mode is the first byte of its state: given as a saved
// state would be, in one step.
inline void setEdgeMode(EngineApp& app, model::Id fx, std::uint8_t mode) {
    auto txn = app.beginTransaction(kTest, "Edge fixture mode");
    REQUIRE(txn);
    const std::vector<std::uint8_t> state{mode, 0, 0, 0};
    const auto hash = "sha256:" + sha256Hex(state);
    app.txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{state}));
    app.txn().modify<model::FxInstance>(fx, [&](auto& f) { f.state = hash; });
    REQUIRE(app.commitTransaction(*txn));
}

// The engine on a backend the test steps by hand: 48 kHz, blocks of 64, every
// node in the callback.
inline void startInCallback(EngineApp& app, DummyBackend& backend) {
    REQUIRE(
        app.startEngine(backend, {.sampleRate = 48000, .blockSize = 64}, {.anticipative = false}));
}

}  // namespace app_test
