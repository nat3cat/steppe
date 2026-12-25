// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Racks whose parallel paths wait for a plug-in with latency (rack.md#latency).
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/json/write.h>
#include <supple/model/schemas.h>
#include <supple/test/result.h>

#include <fstream>

#include "plugins/bridge_patience.h"
#include "rack/rack_app.h"
#include "supple/host/bridge.h"

using namespace app_test;

namespace {

constexpr const char* kLatent = R"({"fx":"%","patch":{"params":{"latency":"short"}}})";  // 64
constexpr std::size_t kLatency = 64;

struct Rig : RackApp {
    explicit Rig(bool align = true) {
        run("project.set", R"({"console9":false})");
        run("rack.add", align ? "{}" : R"({"align":false})");
    }
    std::string module(const std::string& args) {
        return run("module.add", R"({"rack":"rk_1",)" + args + "}")["module"].asString();
    }
    void cable(const std::string& from, const std::string& to, const std::string& amount = {}) {
        run("cable.add", R"({"from":")" + from + R"(","to":")" + to + "\"" +
                             (amount.empty() ? "" : ",\"amount\":" + amount) + "}");
    }
    void latent(const std::string& fx) {
        std::string args = kLatent;
        run("fx.patch.merge", args.replace(args.find('%'), 1, fx));
    }
    // mo_2, an LFO, through mo_3 (fx_1) and through mo_4 (fx_2), two gains at 0 dB, and
    // mo_5, which adds and subtracts what they make.
    void twoWays() {
        module(R"("type":"lfo","params":{"rate":37})");
        for (int i = 0; i < 2; ++i) module(R"("plugin":"com.suppleaudio.test.gain")");
        module(R"("type":"algebra")");
        cable("mo_2.out", "mo_3.in_l");
        cable("mo_2.out", "mo_4.in_l");
        cable("mo_3.out_l", "mo_5.a");
        cable("mo_4.out_l", "mo_5.b");
    }
    std::vector<float> heard(double seconds = 0.25, double from = 0) {
        return render(app->head(), seconds, from).audio.channels[0];
    }
    std::int64_t latency() {
        return run("rack.get", R"({"rack":"rk_1","detail":"full"})")["latency_samples"].asInt();
    }
};

json::Value readDoc(const fs::path& file) {
    return json::parse(requireValue(readTextFile(file, 1 << 24))).value();
}
void writeDoc(const fs::path& file, const json::Value& doc) {
    std::ofstream(file, std::ios::binary) << json::writeCanonical(doc);
}

double loudest(const std::vector<float>& x) {
    double most = 0;
    for (const float v : x) most = std::max(most, std::fabs(double(v)));
    return most;
}

// A rack in which everything that can wait does, or stands later: a plug-in with latency beside
// the signal it takes, knobs with envelopes and cables, clocks, a level on an In, and a plug-in
// that plays notes, after it all.
void fillRack(Rig& rig) {
    rig.twoWays();
    rig.latent("fx_1");
    const auto vca = rig.module(R"("type":"vca")"), clock = rig.module(R"("type":"transport")");
    rig.cable("mo_5.sum", vca + ".in");
    rig.cable(clock + ".beat_phase", vca + ".cv");
    rig.cable("mo_2.phase", vca + ".level", "-6");
    REQUIRE(rig.call(
        "env.add",
        json::Value::object({{"module", vca},
                             {"param", "level"},
                             {"points", j(R"([{"beat":0,"value":-3},{"beat":1,"value":3}])")}})));
    rig.cable(vca + ".out", "mo_1.l");

    // A track with an instrument into an In whose level the latent plug-in moves.
    rig.run("track.add", R"({"name":"Keys"})");
    rig.run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.sine"})");
    rig.run("item.add", R"({"track":"tr_2","bar":1,"notation":"1: C4:h E4:h"})");
    const auto in = rig.module(R"("type":"in")");
    REQUIRE(rig.call("route.add", json::Value::object({{"from", "tr_2"}, {"to", in}})));
    rig.cable("mo_3.out_l", in + ".level", "-12");
    rig.cable(in + ".l", "mo_1.r");

    // A plug-in struck by a clock that has to wait for its level.
    const auto sine = rig.module(R"("plugin":"com.suppleaudio.test.sine")");
    rig.cable(clock + ".beat", sine + ".gate");
    rig.cable("mo_3.out_l", sine + ".in_l");
    rig.cable(sine + ".out_l", "mo_1.r");
}

}  // namespace

TEST_CASE("an aligned rack: a dry path beside a plug-in with latency meets it to the sample") {
    Rig rig;
    rig.twoWays();
    rig.cable("mo_4.out_l", "mo_1.l");
    const auto dry = rig.heard();
    CHECK(loudest(dry) > 0.5);

    rig.run("cable.remove", R"({"from":"mo_4.out_l","to":"mo_1.l"})");
    rig.cable("mo_5.delta", "mo_1.l");
    CHECK(loudest(rig.heard()) == 0.0);  // without latency
    CHECK(rig.latency() == 0);
    rig.latent("fx_1");
    CHECK(rig.latency() == std::int64_t{kLatency});  // and no more than that
    CHECK(loudest(rig.heard()) == 0.0);
    CHECK(rig.run("rack.get", R"({"rack":"rk_1"})")["align"].asBool());

    // Bypassed, as a plug-in and as a module.
    rig.run("fx.set", R"({"fx":"fx_1","bypass":true})");
    CHECK(loudest(rig.heard()) == 0.0);
    rig.run("module.set", R"({"module":"mo_3","bypass":true})");
    CHECK(loudest(rig.heard()) < 1e-7);  // but for the other way's floats
    CHECK(rig.latency() == 0);
    rig.run("module.set", R"({"module":"mo_3","bypass":false})");

    // Off, each cable plays as it comes: the dry way 64 frames early.
    const auto version = rig.app->head().version;
    rig.run("rack.set", R"({"rack":"rk_1","align":false})");
    CHECK(rig.app->head().version == version + 1);
    CHECK_FALSE(rig.run("rack.get", R"({"rack":"rk_1"})")["align"].asBool());
    CHECK(rig.latency() == std::int64_t{kLatency});
    const auto comb = rig.heard();
    bool asBefore = true;
    for (std::size_t i = 0; i + kLatency < comb.size(); ++i)
        asBefore &= comb[i] == static_cast<float>(double(dry[i]) - double(dry[i + kLatency]));
    CHECK(asBefore);
    rig.run("history.undo");
    CHECK(loudest(rig.heard()) == 0.0);
}

TEST_CASE("an aligned rack: knobs, clocks and levels stand where the signal they shape is") {
    // The same rack with and without the latency plays the same.
    Rig plain, latent;
    for (Rig* rig : {&plain, &latent}) fillRack(*rig);
    plain.run("fx.patch.merge", R"({"fx":"fx_1","patch":{"params":{"latency":"none"}}})");
    CHECK(plain.latency() == 0);
    CHECK(latent.latency() == std::int64_t{kLatency});
    for (int channel = 0; channel < 2; ++channel) {
        CAPTURE(channel);
        const auto expected = plain.render(plain.app->head(), 1.5).audio.channels[channel];
        CHECK(loudest(expected) > 0.1);
        CHECK(worst(latent.render(latent.app->head(), 1.5).audio.channels[channel], expected) ==
              0.0);
    }
    // Off, it does not.
    latent.run("rack.set", R"({"rack":"rk_1","align":false})");
    CHECK(worst(latent.heard(1), plain.heard(1)) > 0.01);
}

TEST_CASE("an aligned rack: a loop goes round as it does without latency") {
    Rig rig;
    rig.module(R"("type":"lfo","params":{"rate":37})");
    rig.module(R"("plugin":"com.suppleaudio.test.gain")");
    rig.module(R"("type":"algebra")");
    rig.module(R"("type":"vca","params":{"level":-6})");
    rig.cable("mo_2.out", "mo_3.in_l");
    rig.cable("mo_3.out_l", "mo_4.a");
    rig.cable("mo_4.sum", "mo_5.in");
    rig.cable("mo_5.out", "mo_4.b");              // round
    rig.cable("mo_2.phase", "mo_5.level", "-6");  // past the plug-in, into the loop
    rig.cable("mo_4.sum", "mo_1.l");
    const auto expected = rig.heard();
    CHECK(loudest(expected) > 1.0);
    rig.run("rack.set", R"({"rack":"rk_1","align":false})");
    CHECK(worst(rig.heard(), expected) == 0.0);  // nothing to wait for
    rig.latent("fx_1");
    CHECK(worst(rig.heard(), expected) > 0.001);
    rig.run("rack.set", R"({"rack":"rk_1","align":true})");
    CHECK(worst(rig.heard(), expected) == 0.0);
    CHECK(rig.latency() == std::int64_t{kLatency});
}

TEST_CASE("an aligned rack plays as its render, in every executor and through the bridge" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    Rig rig;
    fillRack(rig);
    const auto offline = rig.heard(0.5);
    for (const std::uint32_t block : {37u, 64u, 512u})
        for (const EngineOptions& options :
             {EngineOptions{.anticipative = false, .workers = 0}, EngineOptions{.workers = 2}}) {
            CAPTURE(block);
            CAPTURE(options.anticipative);
            CHECK(worst(rig.play(0.5, block, options), offline) == 0.0);
        }
    rig.run("fx.set", R"({"fx":"fx_1","isolation":"shared_bridge"})");
    CHECK(worst(rig.heard(0.5), offline) == 0.0);
    CHECK(worst(rig.play(0.5, 256, engine::test::patient({.anticipative = false, .workers = 0})),
                offline) == 0.0);
}

TEST_CASE("an aligned rack: an edit, a seek or a loop leaves nothing between the paths" *
          doctest::description("rt")) {
    constexpr std::uint32_t kBlock = 128;
    Rig rig;
    rig.twoWays();
    rig.latent("fx_1");
    rig.cable("mo_5.delta", "mo_1.l");
    rig.cable("mo_5.sum", "mo_1.r");
    for (const bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 65536});
        REQUIRE(rig.app->startEngine(
            backend, {.sampleRate = 48000, .blockSize = kBlock},
            {.anticipative = anticipative, .workers = 0, .smoothTransport = false}));
        auto& engine = *rig.app->engine();
        const auto play = [&](int cycles) {
            for (int i = 0; i < cycles; ++i) {
                if (anticipative) REQUIRE(engine.awaitRendered(kBlock));
                backend.run(1);
            }
        };
        engine.play();
        play(50);
        const auto generation = engine.planGeneration();
        rig.run("track.add", R"({"name":"Elsewhere"})");
        CHECK(engine.planGeneration() > generation);
        play(50);
        rig.run("module.add", R"({"rack":"rk_1","type":"vca"})");
        play(50);
        engine.seek(3217.0 / 48000);
        play(50);
        engine.setLoop(3217.0 / 48000, 5000.0 / 48000, true);
        play(50);
        engine.stop();
        CHECK(engine.processErrors() == 0);
        CHECK(loudest(backend.capture().channels[0]) == 0.0);
        CHECK(loudest(backend.capture().channels[1]) > 1.0);
        rig.app->stopEngine();
        rig.run("history.undo");
        rig.run("history.undo");
    }
}

TEST_CASE("an aligned rack: a seek plays what a render from there does" *
          doctest::description("rt")) {
    constexpr std::uint32_t kBlock = 128;
    constexpr std::int64_t kFrom = 3217, kFrames = 8192;
    Rig rig;
    fillRack(rig);
    const auto expected = rig.heard(double(kFrames) / 48000, double(kFrom) / 48000);
    for (const bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 32768});
        REQUIRE(rig.app->startEngine(
            backend, {.sampleRate = 48000, .blockSize = kBlock},
            {.anticipative = anticipative, .workers = 0, .smoothTransport = false}));
        auto& engine = *rig.app->engine();
        const auto play = [&](std::int64_t frames) {
            for (std::int64_t done = 0; done < frames; done += kBlock) {
                if (anticipative) REQUIRE(engine.awaitRendered(kBlock));
                backend.run(1);
            }
        };
        engine.play();
        play(32 * kBlock);
        engine.seek(double(kFrom) / 48000);
        const auto latency = static_cast<std::int64_t>(engine.outputLatency());
        play(kFrames + latency + kBlock);
        engine.stop();
        CHECK(engine.processErrors() == 0);
        const auto heard = backend.capture().channels[0].begin() + 32 * kBlock + latency;
        CHECK(worst({heard, heard + kFrames}, expected) == 0.0);
        rig.app->stopEngine();
    }
}

TEST_CASE("an aligned rack: a new one is, and an older one stays as it was made") {
    Rig rig;
    rig.twoWays();
    rig.latent("fx_1");
    rig.cable("mo_5.delta", "mo_1.l");
    CHECK(rig.app->head().racks.begin()->value->align);
    rig.run("project.save", R"({"path":"song.json"})");
    auto doc = readDoc(rig.dir / "song.json");
    rig.run("project.open", R"({"path":"song.json"})");
    CHECK(loudest(rig.heard()) == 0.0);

    // As a version before racks were aligned saved it.
    doc["schema"] = "supple.project/2.29";
    doc["racks"]["rk_1"].asObject().erase("align");
    writeDoc(rig.dir / "old.json", doc);
    rig.run("project.open", R"({"path":"old.json"})");
    CHECK_FALSE(rig.app->head().racks.begin()->value->align);
    CHECK(loudest(rig.heard()) > 0.1);
}

TEST_CASE("an aligned rack: a preset brings it to an empty rack, and an old one does not") {
    Rig rig;
    rig.twoWays();
    rig.cable("mo_5.delta", "mo_1.l");
    const auto align = [&](const char* rack) {
        return rig.app->head().racks.find(*model::Id::parse(rack))->align;
    };
    const auto saved = rig.run("rack.preset.save", R"({"rack":"rk_1","name":"Beside"})");
    const fs::path file = saved.find("path")->asString();
    const auto load = [&](const std::string& rack) {
        return rig.call("rack.preset.load", json::Value::object({{"rack", json::Value(rack)},
                                                                 {"path", file.string()}}));
    };
    rig.run("rack.add", R"({"align":false})");
    REQUIRE(load("rk_2"));
    CHECK(align("rk_2"));

    auto doc = readDoc(file);
    CHECK(doc["align"] == true);
    doc.asObject().erase("align");
    writeDoc(file, doc);
    rig.run("rack.add");
    REQUIRE(load("rk_3"));
    CHECK_FALSE(align("rk_3"));
    // A rack that holds a patch keeps its own setting.
    REQUIRE(load("rk_1"));
    CHECK(align("rk_1"));
    // One without plug-ins has nothing to say.
    rig.run("rack.add");
    REQUIRE(rig.call("rack.preset.load", j(R"({"rack":"rk_4","name":"Ink Wash"})")));
    CHECK(align("rk_4"));
}

TEST_CASE("an aligned rack: a branch replays the rack it made, aligned or from before") {
    Rig rig;
    rig.run("branch.create", R"({"name":"agent/test/rack"})");
    const auto merged = [&] {
        CHECK_FALSE(
            rig.run("branch.merge", R"({"from":"agent/test/rack"})")["fast_forward"].asBool());
        REQUIRE(rig.app->head().racks.size() == 2);
        CHECK(rig.app->head().racks.find({model::Kind::Rack, 1})->align);
        return rig.app->head().racks.find({model::Kind::Rack, 2})->align;
    };
    const auto away = [&] {
        rig.run("branch.switch", R"({"name":"main"})");
        rig.run("track.add");  // so that the merge replays
    };
    SUBCASE("made now") {
        rig.run("rack.add");
        away();
        CHECK(merged());
    }
    SUBCASE("made now in a batch") {
        rig.run("batch", R"({"steps":[{"command":"rack.add","args":{}}]})");
        away();
        CHECK(merged());
    }
    SUBCASE("saved by a version before") {
        rig.run("rack.add");
        away();
        rig.run("project.save", R"({"path":"song.json"})");
        auto doc = readDoc(rig.dir / "song.json");
        auto& args = doc["branches"]["versions"]["3"]["invocations"].asArray()[0]["args"];
        REQUIRE(args["align"] == true);
        args.asObject().erase("align");
        writeDoc(rig.dir / "old.json", doc);
        rig.run("project.open", R"({"path":"old.json"})");
        CHECK_FALSE(merged());
    }
}
