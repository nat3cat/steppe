// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "app_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

TEST_CASE_FIXTURE(AppRig, "another project sees nothing the last one rendered") {
    RenderRegistry& renders = app->renders();
    const model::Id fx{model::Kind::Fx, 1};
    renders.setMeters({{fx.str(), json::Value(-6.0)}});
    renders.queue().push_back({.id = renders.nextQueueId(), .command = "render.mix"});
    const std::string id = renders.remember(root.path / "mix.wav");
    REQUIRE(renders.meters(fx));
    REQUIRE(app->renderPath(id).value() == root.path / "mix.wav");

    run("project.new");
    CHECK_FALSE(renders.meters(fx));
    CHECK(renders.queue().empty());
    CHECK(app->renderPath(id).error().code == "engine.unknown_render");
    // Nor does its first render take over a name the last project gave out.
    CHECK(renders.reserve() != id);
    CHECK(renders.nextQueueId() == "q2");
}
