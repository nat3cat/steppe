// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Cables into the parameters of a plug-in that takes no modulation of its own, as no VST3 does:
// its envelope carries them (rack.md#plug-ins).
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "../../../clap-host/tests/gain_control.h"
#include "plugins/bridge_patience.h"
#include "rack/rack_app.h"
#include "supple/host/bridge.h"

using namespace app_test;

namespace {

constexpr const char* kModulatable = "com.suppleaudio.test.raw-gain";
constexpr const char* kFixed = "com.suppleaudio.test.fixed-gain";
constexpr const char* kVst3 = "Test VST3 Gain";
constexpr model::Id kFx{model::Kind::Fx, 1};

// rk_1: a Transport (mo_2), 1 while the song plays, through a gain (mo_3, fx_1) into the Out
// (mo_1), and an LFO (mo_4) to move the gain with.
struct Rig : RackApp {
    explicit Rig(const std::string& plugin) {
        run("project.set", R"({"console9":false})");
        run("rack.add");
        run("module.add", R"({"rack":"rk_1","type":"transport"})");
        REQUIRE(call("module.add",
                     json::Value::object({{"rack", "rk_1"}, {"plugin", json::Value(plugin)}})));
        run("module.add", R"({"rack":"rk_1","type":"lfo","params":{"rate":7}})");
        run("cable.add", R"({"from":"mo_2.playing","to":"mo_3.in_l"})");
        run("cable.add", R"({"from":"mo_3.out_l","to":"mo_1.l"})");
    }
    // From the LFO into the gain: parameter 0 of the CLAP fixtures, 1 of the VST3.
    json::Value patch(double amount, const char* gain = "fx_1.0") {
        return requireValue(
            call("cable.add",
                 json::Value::object({{"from", "mo_4.out"}, {"to", gain}, {"amount", amount}})));
    }
    std::vector<float> heard(double seconds = 0.25) {
        return render(app->head(), seconds).audio.channels[0];
    }
    std::vector<model::Envelope> envelopes() {
        std::vector<model::Envelope> out;
        for (const auto& e : app->head().envelopes)
            if (e.value->target.object == kFx) out.push_back(*e.value);
        return out;
    }
};

double spread(const std::vector<float>& x) {
    const auto [low, high] = std::minmax_element(x.begin(), x.end());
    return double(*high) - double(*low);
}

}  // namespace

TEST_CASE("cable.add: a parameter that takes no modulation moves around its envelope's value") {
    Rig direct(kModulatable), carried(kFixed);
    for (Rig* rig : {&direct, &carried})
        rig->run("fx.param.set", R"({"fx":"fx_1","values":{"Gain":0.5}})");
    const auto still = carried.heard();
    CHECK(worst(direct.heard(), still) == 0.0);
    CHECK(direct.patch(0.1).find("envelope") == nullptr);
    const auto version = carried.app->head().version;
    const auto made = carried.patch(0.1);
    REQUIRE(made.find("envelope"));
    CHECK(carried.app->head().version == version + 1);
    const auto envelopes = carried.envelopes();
    REQUIRE(envelopes.size() == 1);
    REQUIRE(envelopes[0].points.size() == 1);
    CHECK(envelopes[0].points.begin()->value == doctest::Approx(0.5));

    // It sounds as the cable into a parameter that does take modulation.
    const auto expected = direct.heard();
    CHECK(spread(expected) > 0.1);
    CHECK(worst(carried.heard(), expected) < 1e-6);

    // One step: undone, neither is there.
    carried.run("history.undo");
    CHECK(carried.envelopes().empty());
    CHECK(worst(carried.heard(), still) == 0.0);
    carried.run("history.redo");
    // The cable gone, the envelope is what plays.
    carried.run("cable.remove", R"({"from":"mo_4.out","to":"fx_1.0"})");
    CHECK(carried.envelopes().size() == 1);
    CHECK(worst(carried.heard(), still) == 0.0);
}

TEST_CASE("cable.add: an envelope that is there carries the cable, and one turned off refuses it") {
    Rig rig(kFixed);
    rig.run(
        "env.add",
        R"({"fx":"fx_1","param":"Gain","points":[{"beat":0,"value":0.2},{"beat":2,"value":0.8}]})");
    const auto ramp = rig.heard(1);
    CHECK(rig.patch(0.05).find("envelope") == nullptr);
    CHECK(rig.envelopes().size() == 1);
    const auto moved = rig.heard(1);
    // Its 0..1 are -60..12 dB: 0.05 either way, around the ramp.
    double most = 0;
    for (std::size_t i = 0; i < moved.size(); ++i)
        most = std::max(most, std::fabs(20 * std::log10(double(moved[i]) / double(ramp[i]))));
    CHECK(most == doctest::Approx(3.6).epsilon(0.01));

    rig.run("cable.remove", R"({"from":"mo_4.out","to":"fx_1.0"})");
    const auto env = rig.app->head().envelopes.begin()->id.str();
    REQUIRE(rig.call("env.set", json::Value::object({{"env", env}, {"active", false}})));
    const auto version = rig.app->head().version;
    const auto refused =
        requireError(rig.call("cable.add", j(R"({"from":"mo_4.out","to":"fx_1.0"})")));
    CHECK(refused.code == "env.exists");
    CHECK(refused.path == "/args/to");
    CHECK(rig.app->head().version == version);
}

TEST_CASE("cable.add: an envelope without points gets one to carry the cable with") {
    Rig rig(kFixed);
    rig.run("fx.param.set", R"({"fx":"fx_1","values":{"Gain":0.5}})");
    rig.run("env.add", R"({"fx":"fx_1","param":"Gain","points":[]})");
    const auto id = rig.app->head().envelopes.begin()->id.str();
    CHECK(rig.patch(0.1)["envelope"] == id);
    const auto envelopes = rig.envelopes();
    REQUIRE(envelopes.size() == 1);
    REQUIRE(envelopes[0].points.size() == 1);
    CHECK(envelopes[0].points.begin()->value == doctest::Approx(0.5));
    CHECK(spread(rig.heard()) > 0.1);
}

TEST_CASE("cable.add: a parameter that neither modulation nor an envelope moves is refused") {
    Rig stepped(kFixed), manual("com.suppleaudio.test.manual-gain");
    const auto choice =
        requireError(stepped.call("cable.add", j(R"({"from":"mo_4.out","to":"fx_1.1"})")));
    CHECK(choice.code == "rack.modulation");
    CHECK(choice.message == "Latency is stepped (or a list), so modulation cannot move it");
    const auto fixed =
        requireError(manual.call("cable.add", j(R"({"from":"mo_4.out","to":"fx_1.0"})")));
    CHECK(fixed.code == "rack.modulation");
    CHECK(fixed.message.find("is not automatable") != std::string::npos);
    CHECK(stepped.envelopes().empty());
}

TEST_CASE(
    "cables through envelopes sound the same at every block size, in every executor and through "
    "the bridge" *
    doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    for (const char* plugin : {kFixed, kVst3}) {
        CAPTURE(std::string(plugin));
        Rig rig(plugin);
        rig.patch(0.2, std::string_view(plugin) == kVst3 ? "fx_1.1" : "fx_1.0");
        const auto offline = rig.heard();
        CHECK(spread(offline) > 0.1);
        for (const std::uint32_t block : {37u, 64u, 512u})
            for (const EngineOptions& options : {EngineOptions{.anticipative = false, .workers = 0},
                                                 EngineOptions{.workers = 2}}) {
                CAPTURE(block);
                CAPTURE(options.anticipative);
                CHECK(worst(rig.play(0.25, block, options), offline) == 0.0);
            }
        rig.run("fx.set", R"({"fx":"fx_1","isolation":"shared_bridge"})");
        CHECK(worst(rig.heard(), offline) == 0.0);
        CHECK(
            worst(rig.play(0.25, 256, engine::test::patient({.anticipative = false, .workers = 0})),
                  offline) == 0.0);
    }
}

TEST_CASE("every way of copying a cable into a plug-in brings the envelope that carries it") {
    Rig rig(kFixed);
    rig.run("fx.param.set", R"({"fx":"fx_1","values":{"Gain":0.5}})");
    rig.patch(0.1);
    // One envelope carries every cable into its parameter.
    CHECK(rig.run("cable.add", R"({"from":"mo_4.phase","to":"fx_1.0","amount":0.1})")
              .find("envelope") == nullptr);
    // It is where the envelope plays now, wherever the plug-in's own value has gone since.
    const std::string env = rig.app->head().envelopes.begin()->id.str();
    REQUIRE(rig.call(
        "env.points.set",
        json::Value::object({{"env", env}, {"points", j(R"([{"beat":0,"value":0.25}])")}})));
    const auto original = rig.envelopes();
    const auto check = [&](const json::Value& result, double value) {
        REQUIRE(result.find("envelopes"));
        REQUIRE(result.find("envelopes")->size() == 1);
        const auto id = *model::Id::parse(result.find("envelopes")->at(0).asString());
        const auto* made = rig.app->head().envelopes.find(id);
        REQUIRE(made);
        CHECK(made->target.object != kFx);
        CHECK(made->target.param == original[0].target.param);
        REQUIRE(made->points.size() == original[0].points.size());
        CHECK(made->points.begin()->value == doctest::Approx(value));
        // Its cable is heard: no parameter is left without what carries it.
        CHECK_FALSE(mentions(rig.render(rig.app->head(), 0.01).warnings, "not heard"));
    };
    check(rig.run("module.duplicate", R"({"modules":["mo_3","mo_4"]})"), 0.25);

    rig.run("module.copy", R"({"modules":["mo_3","mo_4"]})");
    check(rig.run("rack.paste", R"({"rack":"rk_1"})"), 0.25);

    const auto saved = rig.run("rack.preset.save", R"({"rack":"rk_1","name":"Carried"})");
    rig.run("rack.add");
    const auto loaded = requireValue(
        rig.call("rack.preset.load",
                 json::Value::object({{"rack", "rk_2"}, {"path", *saved.find("path")}})));
    REQUIRE(loaded.find("envelopes"));
    CHECK(loaded.find("envelopes")->size() == 3);
    CHECK_FALSE(mentions(rig.render(rig.app->head(), 0.01).warnings, "not heard"));

    // A patch written by hand makes what cable.add makes.
    rig.run("rack.add");
    check(rig.run("rack.patch", R"({"rack":"rk_3","modules":{
        "wave":{"type":"lfo"},"gain":{"plugin":"com.suppleaudio.test.fixed-gain"}},
        "cables":[["wave.out","gain.0",0.1]]})"),
          10.0 / 12);
}

TEST_CASE("a cable whose envelope is gone or off is named, and is heard again once it is back") {
    Rig rig(kFixed);
    const auto still = rig.heard();
    rig.patch(0.2);
    const auto moved = rig.heard();
    const auto env = rig.app->head().envelopes.begin()->id.str();
    for (const bool active : {false, true}) {
        REQUIRE(rig.call("env.set", json::Value::object({{"env", env}, {"active", active}})));
        const auto now = rig.render(rig.app->head(), 0.25);
        CHECK(mentions(now.warnings, "the cable is not heard") == !active);
        CHECK(worst(now.audio.channels[0], active ? moved : still) == 0.0);
    }
}

TEST_CASE("a plug-in's own edit of a parameter a cable moves is stored without the cable's part" *
          doctest::description("rt")) {
    // Its Level at 0.5, and 0.2 on top while the song plays: the editor moves the sum.
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    Rig rig("Test VST3 Stepped Echo");
    rig.run("cable.add", R"({"from":"mo_2.playing","to":"fx_1.3","amount":0.2})");
    auto& app = *rig.app;
    // One grid interval a block, so that every report of the plug-in reaches the project.
    REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 32},
                            {.anticipative = false, .workers = 0}));
    const auto cycles = [&](int n) {
        for (int i = 0; i < n; ++i) {
            backend.run(1);
            app.tick();
        }
    };
    REQUIRE(app.transport().play());
    cycles(50);
    const auto version = app.head().version;  // the values the lane sends are not edits
    auto* plugin = app.instanceOf(kFx);
    REQUIRE(plugin);
    REQUIRE(plugin->setParam(2, 0.8));
    cycles(1600);
    CHECK(app.head().version == version + 1);
    CHECK(app.head().fx.find(kFx)->params.at(3) == doctest::Approx(0.6));
    REQUIRE(app.transport().stop());
    app.stopEngine();
}

// Undone, the cable takes its envelope along, and the plug-in is where it was.
TEST_CASE("a cable that is undone or removed leaves the plug-in at its own value" *
          doctest::description("rt")) {
    for (const char* plugin : {kModulatable, kFixed, kVst3})
        for (const bool undo : {false, true}) {
            CAPTURE(std::string(plugin));
            CAPTURE(undo);
            DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 96000});
            Rig rig(plugin);
            const float still = rig.heard().back();
            auto& app = *rig.app;
            REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                    {.anticipative = false, .workers = 0}));
            const auto cycles = [&](int n) {
                for (int i = 0; i < n; ++i) {
                    backend.run(1);
                    app.tick();
                }
            };
            REQUIRE(app.transport().play());
            const auto made = rig.patch(0.4, plugin == kVst3 ? "fx_1.1" : "fx_1.0");
            cycles(100);
            const auto heard = backend.capture().channels[0].begin();
            CHECK(spread({heard + 6400, heard + 12800}) > 0.1);
            if (undo) {
                rig.run("history.undo");
            } else {
                rig.run("cable.remove", R"({"cable":")" + made.find("cable")->asString() + "\"}");
                for (const auto& e : rig.envelopes()) CHECK(e.active);  // it stays, and plays
            }
            cycles(100);
            const std::vector<float> after(heard + 19200, heard + 25600);
            CHECK(spread(after) == 0.0);
            CHECK(after.back() == still);
            app.stopEngine();
        }
}

TEST_CASE("cables into a plug-in whose latency keeps moving are off until one is edited" *
          doctest::description("rt")) {
    for (const char* plugin : {kModulatable, kFixed}) {
        CAPTURE(std::string(plugin));
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 192000});
        Rig rig(plugin);
        auto& app = *rig.app;
        REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                {.anticipative = false, .workers = 0}));
        std::size_t played = 0;
        // How far the level moves in the second half of what plays now.
        const auto moved = [&](int blocks) {
            for (int i = 0; i < blocks; ++i) {
                backend.run(1);
                app.tick();
            }
            const auto from = backend.capture().channels[0].begin() + std::ptrdiff_t(played);
            const std::ptrdiff_t frames = std::ptrdiff_t(blocks) * 128;
            played += static_cast<std::size_t>(frames);
            return spread({from + frames / 2, from + frames});
        };
        REQUIRE(app.transport().play());
        const auto made = rig.patch(0.4);
        CHECK(moved(100) > 0.1);
        const auto* clap = app.instanceOf(kFx)->raw();
        const auto* control = supple::test::gainControlOf(clap);
        REQUIRE(control);
        for (const bool late : {true, false}) {  // as a hand in its editor may do
            control->latency(clap, late);
            CHECK(moved(100) > 0.1);
            CHECK_FALSE(app.instances().modulationDisabled(kFx));
        }
        control->latency(clap, true);
        CHECK(moved(100) == 0.0);
        CHECK(app.instances().modulationDisabled(kFx));
        CHECK(mentions(app.engine()->warnings(), "modulation.latency"));
        rig.run("track.add");
        CHECK(moved(100) == 0.0);
        rig.run("cable.set",
                R"({"cable":")" + made.find("cable")->asString() + R"(","amount":0.3})");
        CHECK(moved(100) > 0.1);
        CHECK_FALSE(app.instances().modulationDisabled(kFx));
        CHECK(app.engine()->processErrors() == 0);
        app.stopEngine();
    }
}

// A run starts with every value: the plug-in may stand where the envelope left it far away.
TEST_CASE("a plug-in in a rack hears its envelope from a seek or a loop start off the grid" *
          doctest::description("rt")) {
    constexpr std::int64_t kFrom = 3217, kLoop = 24000, kFrames = 4096, kPlayed = 30 * 1024;
    constexpr std::uint32_t kBlock = 128;
    const auto seconds = [](std::int64_t frames) { return double(frames) / 48000; };
    for (const bool cable : {false, true}) {
        Rig rig(kFixed);
        rig.run(
            "env.add",
            R"({"fx":"fx_1","param":"0","points":[{"beat":0,"value":0.9},{"beat":1,"value":0.2}]})");
        if (cable) rig.patch(0.1);
        for (const bool loop : {false, true}) {
            // Played to the envelope's end, then from kFrom: by a seek, or as a loop goes back,
            // which leaves the LFO where it is.
            const std::int64_t at = loop ? kFrom + kLoop : kPlayed;
            OfflineSettings settings;
            settings.threads = 1;
            settings.startSeconds = loop ? 0 : seconds(kFrom);
            settings.endSeconds = seconds(kFrames + (loop ? at : kFrom));
            if (loop) settings.loop = {seconds(kFrom), seconds(kFrom + kLoop)};
            const auto offline =
                requireValue(rig.app->renderSession(rig.app->head(), settings)).audio.channels[0];
            const std::vector<float> expected(offline.end() - kFrames, offline.end());
            for (const bool anticipative : {false, true}) {
                CAPTURE(cable);
                CAPTURE(loop);
                CAPTURE(anticipative);
                DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 65536});
                REQUIRE(rig.app->transport().seek(0));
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
                if (loop) engine.setLoop(seconds(kFrom), seconds(kFrom + kLoop), true);
                engine.play();
                play(kPlayed);
                if (!loop) engine.seek(seconds(kFrom));
                play(kFrames + 2 * kBlock);
                engine.stop();
                CHECK(engine.processErrors() == 0);
                const auto heard = backend.capture().channels[0].begin() + at;
                CHECK(worst({heard, heard + kFrames}, expected) == 0.0);
                rig.app->stopEngine();
            }
        }
    }
}
