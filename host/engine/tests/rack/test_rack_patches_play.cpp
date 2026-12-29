// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The second half of the factory rack patches played (test_rack_patches.cpp
// plays the first).
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cstdint>

#include "playback/playback_fixture.h"
#include "supple/engine/offline.h"

#include "rack/rack_patches_support.h"

TEST_CASE("factory rack patches: each of the second half loads and plays under full scale") {
    const auto& patches = rack::factoryPatches();
    const std::size_t mid = patches.size() / 2;
    for (std::size_t i = mid; i < patches.size(); ++i) playsUnderFullScale(patches[i]);
}

// Play a score into an actual effect. A locate must restart the clocked
// phrases, resonators, shared supply feedback and any filter history at
// precisely the same sample, even when the locate splits a control block.
TEST_CASE("factory rack patches: a live seek through a second rack matches export" *
          doctest::description("rt")) {
    Fixture f;
    f.run("rack.add", R"({"name":"Score"})");
    f.run("rack.add", R"({"name":"Effect"})");
    f.run("rack.preset.load", R"({"rack":"rk_1","name":"Bellwether"})");
    std::string effect = "Copper & Pine";
    SUBCASE("two stages sharing a power supply") {}
    SUBCASE("recapture the two plate responses") { effect = "Borrowed Body"; }
    SUBCASE("explicitly engage both ends of the optional 4x path") { effect = "Split Rail"; }
    auto patch =
        f.run("rack.preset.load",
              json::writeCanonical(json::Value::object({{"rack", "rk_2"}, {"name", effect}})));
    int inputs = 0, switches = 0;
    json::Value ready = json::Value::array();
    for (const auto& id : patch["modules"].asArray()) {
        const auto* m = f.app->head().modules.find(*model::Id::parse(id.asString()));
        REQUIRE(m);
        if (m->type == model::kInModule) {
            f.run("route.add",
                  json::writeCanonical(json::Value::object({{"from", "tr_1"}, {"to", id}})));
            ++inputs;
        } else if (m->type == "com.suppleaudio.rack.imprint") {
            ready.push_back(id.asString() + ".ready");
        } else if (m->type == "com.suppleaudio.rack.upsample" ||
                   m->type == "com.suppleaudio.rack.downsample") {
            f.run("module.set",
                  json::writeCanonical(json::Value::object(
                      {{"module", id}, {"params", json::Value::object({{"oversample", true}})}})));
            ++switches;
        }
    }
    REQUIRE(inputs == 1);
    REQUIRE(switches == (effect == "Split Rail" ? 2 : 0));

    constexpr std::uint32_t block = 128;
    constexpr std::int64_t chunk = 4096, frames = chunk * 6, start = 3217;
    if (effect == "Borrowed Body") {
        // If neither capture ran, we would be comparing two dry paths.
        REQUIRE(ready.asArray().size() == 2);
        auto heard =
            f.run("rack.probe",
                  json::writeCanonical(json::Value::object({{"rack", "rk_2"},
                                                            {"ports", ready},
                                                            {"from_beat", start / 24000.0},
                                                            {"seconds", frames / 48000.0}})));
        REQUIRE(heard["ports"].asArray().size() == 2);
        for (auto& port : heard["ports"].asArray()) CHECK(port["gates"]["count"].asInt() > 0);
    }
    const auto& scene = f.app->head();
    auto pool = engine_fixture::makePool();
    const auto reference = requireValue(renderOffline(scene, pool,
                                                      {.startSeconds = start / 48000.0,
                                                       .endSeconds = (start + frames) / 48000.0,
                                                       .blockSize = 511,
                                                       .threads = 1}));
    REQUIRE(reference.audio.frames() == frames);
    REQUIRE(reference.audio.channels.size() == 2);
    const std::uint32_t expectedLatency = effect == "Borrowed Body" ? 128u : 0u;
    const std::int64_t padChunks = expectedLatency ? 1 : 0;
    for (bool ahead : {false, true}) {
        CAPTURE(ahead);
        engine_fixture::ManualRig rig(
            {.anticipative = ahead, .workers = ahead ? 2 : 0, .smoothTransport = false},
            {.sampleRate = 48000, .blockSize = block},
            {.mode = DummyBackend::Mode::Manual,
             .captureFrames = chunk + frames + padChunks * chunk});
        REQUIRE(rig.engine.load(scene));
        auto advance = [&] {
            if (ahead) REQUIRE(rig.engine.awaitRendered(chunk));
            rig.backend.run(chunk / block);
        };
        rig.engine.play();
        advance();
        rig.engine.seek(start / 48000.0);
        for (int i = 0; i < frames / chunk + padChunks; ++i) advance();
        rig.engine.stop();
        REQUIRE(rig.engine.processErrors() == 0);
        REQUIRE(rig.engine.outputLatency() == expectedLatency);
        const auto& got = rig.backend.capture();
        REQUIRE(got.frames() == frames + chunk + padChunks * chunk);
        REQUIRE(got.channels.size() == 2);
        for (int c = 0; c < 2; ++c) {
            CAPTURE(c);
            const auto& expected = reference.audio.channels[c];
            REQUIRE(std::any_of(expected.begin(), expected.end(), [](float x) { return x != 0; }));
            CHECK(std::equal(expected.begin(), expected.end(),
                             got.channels[c].begin() + chunk + expectedLatency));
        }
    }
}
