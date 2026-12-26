// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation items on the lanes of plug-ins and racks: what they cut goes on as it was drawn, and
// one that is made from what plays sounds like it.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "app_rig.h"

using namespace app_test;

namespace {
struct Lanes : AppRig {
    Lanes() {
        setupFixture(*app, d, "song_with_fx");
        run("item.remove", R"({"item":"it_1"})");
        run("item.add", R"({"track":"tr_1","position":0,"notation":"voice bass; 1: C3:w | C3:w"})");
    }
    std::vector<float> render() {
        OfflineSettings settings;
        settings.endSeconds = 4;
        return requireValue(app->renderSession(app->head(), settings)).audio.channels[0];
    }
    // The largest difference between two beats, a step's own glide of 10 ms left out.
    static double apart(const std::vector<float>& a, const std::vector<float>& b, double from,
                        double to) {
        double worst = 0;
        for (auto i = static_cast<std::size_t>(from * 24000 + 960);
             i < static_cast<std::size_t>(to * 24000); ++i)
            worst =
                std::max(worst, std::abs(static_cast<double>(a[i]) - static_cast<double>(b[i])));
        return worst;
    }
    std::string curve(const char* shape) {
        return run("env.add",
                   std::string(
                       R"({"fx":"fx_2","param":"gain","points":[{"beat":0,"value":-40,"shape":")") +
                       shape + R"("},{"beat":8,"value":0}]})")["env"]
            .asString();
    }
};
}  // namespace

TEST_CASE_FIXTURE(Lanes, "around an automation item a plug-in's curve goes on as it was drawn") {
    for (const char* shape : {"linear", "square", "slow", "fast_start", "fast_end"}) {
        CAPTURE(std::string(shape));
        const std::string env = "{\"env\":\"" + curve(shape) + "\",";
        const auto before = render();
        CHECK(*std::ranges::max_element(before) > 1e-3F);
        run("autoitem.add", env + R"("position":3,"length":2,"points":[{"beat":0,"value":-60}]})");
        const auto after = render();
        CHECK(apart(before, after, 0, 3) == 0);
        CHECK(apart(before, after, 3, 5) > 1e-3);
        CHECK(apart(before, after, 5, 8) < 1e-6);
        run("history.undo");
        run("history.undo");
    }
}

TEST_CASE_FIXTURE(Lanes, "an automation item made from a plug-in's curve sounds like it") {
    for (const char* shape : {"linear", "square", "slow", "fast_start", "fast_end"}) {
        CAPTURE(std::string(shape));
        const std::string env = "{\"env\":\"" + curve(shape) + "\",";
        const auto before = render();
        const auto item = run("autoitem.add", env + R"("position":2.5,"length":3})");
        // A piece of an S-shape is within a thousandth of what it moves.
        CHECK(apart(before, render(), 0, 8) < 1e-3);
        // Shortened it ends within its curve, which it doesn't bend.
        run("autoitem.set", R"({"item":")" + item.find("id")->asString() + R"(","length":1.7})");
        CHECK(apart(before, render(), 0, 8) < 1e-3);
        while (!app->head().envelopes.empty()) run("history.undo");
    }
}

TEST_CASE_FIXTURE(Lanes, "a lane that draws nothing is captured at its control's own value") {
    run("track.set", R"({"track":"tr_1","volume_db":-9})");
    run("fx.param.set", R"({"fx":"fx_2","values":{"gain":-7}})");
    run("env.add", R"({"track":"tr_1","param":"volume","points":[]})");
    run("env.add", R"({"fx":"fx_2","param":"gain","points":[]})");
    const auto before = render();
    for (const char* lane : {R"({"env":"en_1","length":4})", R"({"env":"en_2","length":4})"}) {
        CAPTURE(std::string(lane));
        run("autoitem.add", lane);
        CHECK(apart(before, render(), 0, 8) == 0);
    }
}

TEST_CASE_FIXTURE(Lanes, "an automation item's points are listed as they are set") {
    run("env.add", R"({"track":"tr_1","param":"volume","points":[]})");
    run("autoitem.add",
        R"({"env":"en_1","length":4,"points":[{"beat":0,"value":-9,"shape":"bezier","tension":0.5},{"beat":1,"value":-3,"shape":"square"},{"beat":3,"value":-6}]})");
    const model::Id item{model::Kind::AutoItem, 1};
    const auto points = app->head().autoItems.find(item)->points;
    REQUIRE(points[0].shape == model::PointShape::Bezier);
    const auto listed = run("autoitem.list")["items"].asArray()[0]["points"];
    run("autoitem.set", json::Value::object({{"item", "ai_1"}, {"points", listed}}));
    CHECK(app->head().autoItems.find(item)->points == points);
}
