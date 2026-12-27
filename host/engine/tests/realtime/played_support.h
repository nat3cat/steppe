// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Someone who plays a keyboard into a project whose transport moves
// (test_realtime_played*.cpp).
#pragma once

#include <doctest/doctest.h>
#include <supple/engine/realtime.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <vector>

#include "engine_fixture.h"
#include "engine_test_access.h"
#include "realtime/realtime_support.h"

namespace {

constexpr std::uint32_t kBlock = 64;
const std::array<EngineOptions, 2> kExecutors = {kInCallback, EngineOptions{.workers = 0}};

// `session` with an empty channel more: another plan.
inline model::Session edited(const model::Session& session) {
    model::EditTxn t(session, session.version + 1);
    engine_fixture::addChannel(t);
    return t.commit().value();
}

struct Player {
    std::int64_t frames;
    EngineOptions options;
    std::vector<std::array<int, 4>> keys;
    std::function<void(Engine&)> beforeStart = {};
    engine_fixture::ManualRig rig{options,
                                  {.sampleRate = 48000, .blockSize = kBlock, .midiInputs = true},
                                  keyboard(keys, frames),
                                  beforeStart};
    Engine& engine = rig.engine;

    void load(const model::Session& s) {
        REQUIRE(engine.load(s));
        REQUIRE(engine.awaitPlan());
    }
    // Once the callback has entered the epoch of a move, no further before the
    // renderer has placed it.
    void runTo(std::int64_t frame) {
        if (frame <= at()) return;
        if (EngineTestAccess::rtEpoch(engine) != EngineTestAccess::epoch(engine))
            rig.backend.run(1);
        if (frame > at()) runFrames(engine, rig.backend, options, frame - at(), kBlock);
    }
    std::vector<float> finish() {
        runTo(frames);
        CHECK(engine.processErrors() == 0);
        engine.stop();
        return rig.backend.capture().channels[0];
    }
    std::int64_t at() const { return rig.backend.cycles() * kBlock; }
};

inline double largestStep(const std::vector<float>& x, std::int64_t from, std::int64_t to) {
    double worst = 0;
    for (std::int64_t i = std::max<std::int64_t>(from, 1); i < to; ++i)
        worst =
            std::max(worst, std::fabs(double(x[std::size_t(i)]) - double(x[std::size_t(i - 1)])));
    return worst;
}

}  // namespace
