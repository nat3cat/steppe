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
