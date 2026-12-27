// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How much a project's racks hold (rack.md#in-the-project), and what a command says past it.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "rack/plugin_module.h"
#include "rack/rack_app.h"
#include "supple/base/files.h"
#include "supple/model/schemas.h"

using namespace app_test;

TEST_CASE("rack.add: a project holds a rack for every track, up to the model's limit") {
    constexpr std::size_t kMost = 1024;
    RackApp f;
    f.run("track.add");
    auto s = f.app->head();
    model::EditTxn t(s, s.version + 1);
    for (std::size_t k = 0; k < kMost - 1; ++k) t.create(model::Rack{{model::Kind::Track, 1}, ""});
    const auto path = f.dir / "racks.json";
    REQUIRE(writeFileAtomic(path, model::serializeProject(requireValue(t.commit()))));
    REQUIRE(f.app->open(path));

    f.run("rack.add", R"({"track":"tr_1"})");
    CHECK(f.app->head().racks.size() == kMost);
    const auto version = f.app->head().version;
    const auto refused = requireError(f.call("rack.add", j(R"({"track":"tr_1"})")));
    CHECK(refused.code == "rack.limit");
    CHECK(refused.message == "a project holds at most 1024 racks");
    CHECK(f.app->head().version == version);

    REQUIRE(f.app->save(path));
    RackApp reopened;
    REQUIRE(reopened.app->open(path));
    CHECK(reopened.app->head().racks.size() == kMost);
}

namespace {

// rk_1: a Transport (mo_2) and the fixture with 300 parameters (mo_3, fx_1) into the Out. Left the
// fixture plays each amount times its parameter's number and 1e-5, right what its held notes have.
struct PluginCables : RackApp {
    static constexpr int kMost = static_cast<int>(supple::engine::detail::kPluginCables);
    static constexpr int kParams = 300;
    // Outputs of the Transport, one after the other for as many cables as there are parameters.
    static constexpr const char* kOutputs[] = {"playing", "beat_phase", "bar_phase", "beat"};

    PluginCables() {
        run("project.set", R"({"console9":false})");
        run("rack.add");
        run("module.add", R"({"rack":"rk_1","type":"transport"})");
        run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.wide"})");
        run("cable.add", R"({"from":"mo_3.out_l","to":"mo_1.l"})");
        run("cable.add", R"({"from":"mo_3.out_r","to":"mo_1.r"})");
    }
    static const char* output(int k) { return kOutputs[k / kParams]; }
    // Its parameter's id in the fixture.
    static std::string lane(int k) { return std::to_string(9000 - 7 * (k % kParams)); }
    static json::Value cable(int k) {
        return json::Value::object({{"from", std::string("mo_2.") + output(k)},
                                    {"to", "fx_1." + lane(k)},
                                    {"amount", 0.01}});
    }
    // The project with the cables from `first` to `end`, made in the model alone.
    model::Session with(int first, int end) {
        const auto& s = app->head();
        model::EditTxn t(s, s.version + 1);
        for (int k = first; k < end; ++k)
            t.create(model::Cable{
                {{model::Kind::Module, 2}, output(k)}, {{model::Kind::Fx, 1}, lane(k)}, 0.01, ""});
        return requireValue(t.commit());
    }
    double left(const model::Session& s) { return double(render(s, 0.05).audio.channels[0][1200]); }
    // Lanes `first` to `end`, each moved as far as lane 1 by `one`.
    static double sum(double one, int first, int end) {
        double weights = 0;
        for (int k = first; k < end; ++k) weights += k % kParams + 1;
        return one * weights;
    }
};

}  // namespace

TEST_CASE("cables: every parameter of a plug-in can have its own") {
    PluginCables f;
    const double one = f.left(f.with(0, 1));
    REQUIRE(one > 0);
    CHECK(f.left(f.with(299, 300)) == doctest::Approx(300 * one).epsilon(1e-5));
    CHECK(f.left(f.with(0, 300)) == doctest::Approx(f.sum(one, 0, 300)).epsilon(1e-5));

    // Sixteen voices have an amount of all of them each, more than one block has room for.
    f.run("module.set", R"({"module":"mo_3","params":{"per_voice":true}})");
    f.run("module.add", R"({"rack":"rk_1","type":"pack"})");
    f.run("module.add", R"({"rack":"rk_1","type":"pack"})");
    for (const char* pack : {"mo_4", "mo_5"})
        for (int k = 1; k <= 8; ++k)
            f.run("cable.add", R"({"from":"mo_2.playing","to":")" + std::string(pack) + ".in_" +
                                   std::to_string(k) + "\"}");
    f.run("cable.add", R"({"from":"mo_5.out","to":"mo_4.more"})");
    f.run("cable.add", R"({"from":"mo_4.out","to":"mo_3.gate"})");
    const auto heard = f.render(f.with(0, 300), 0.05);
    CHECK(double(heard.audio.channels[1][1200]) ==
          doctest::Approx(16 * f.sum(one, 0, 300)).epsilon(1e-5));
    CHECK(heard.audio.channels[0][1200] == 0);
}

TEST_CASE("cables: a plug-in that plays follows as many as are patched, and lets go of the rest" *
          doctest::description("rt")) {
    for (const auto& options : {EngineOptions{.anticipative = false, .workers = 0},
                                EngineOptions{.renderAheadMs = 20, .workers = 0}}) {
        CAPTURE(options.anticipative);
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 96000});
        PluginCables f;
        const double one = f.left(f.with(0, 1));
        REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 64}, options));
        REQUIRE(f.app->transport().play());
        const auto patch = [&](int first, int end) {
            auto cables = json::Value::array();
            for (int k = first; k < end; ++k) cables.push_back(f.cable(k));
            REQUIRE(f.call(
                "rack.patch",
                json::Value::object(
                    {{"rack", "rk_1"},
                     {"modules",
                      json::Value::object({{"spare", json::Value::object({{"type", "vca"}})}})},
                     {"cables", std::move(cables)}})));
        };
        const auto follows = [&](int cables) {
            CAPTURE(cables);
            for (int k = 0; k < 150; ++k) {  // longer than the renderer is ahead
                f.app->tick();
                if (options.anticipative) REQUIRE(f.app->engine()->awaitRendered(64));
                backend.run(1);
            }
            const auto last = static_cast<std::size_t>(backend.cycles() * 64 - 1);
            CHECK(double(backend.capture().channels[0][last]) ==
                  doctest::Approx(f.sum(one, 0, cables)).epsilon(1e-5));
        };
        patch(0, 3);
        follows(3);
        patch(3, 250);
        follows(250);
        patch(250, 300);
        follows(300);
        for (const int left : {250, 3, 0}) {
            REQUIRE(f.app->history().undo());
            follows(left);
        }
        REQUIRE(f.app->history().redo());
        follows(3);
        CHECK(f.app->engine()->processErrors() == 0);
        f.app->stopEngine();
    }
}

TEST_CASE("cable.add: every cable a plug-in takes is heard, and one more is refused") {
    PluginCables f;
    const auto path = f.dir / "full.json";
    REQUIRE(writeFileAtomic(path, model::serializeProject(f.with(0, f.kMost))));
    REQUIRE(f.app->open(path));
    const auto heard = f.render(f.app->head(), 0.05);
    CHECK_FALSE(mentions(heard.warnings, "takes at most"));

    const auto version = f.app->head().version;
    const auto refused = requireError(f.call("cable.add", f.cable(f.kMost)));
    CHECK(refused.code == "rack.limit");
    CHECK(refused.path == "/args/to");
    CHECK(refused.message ==
          "fx_1 takes at most " + std::to_string(f.kMost) + " cables into its parameters");
    CHECK(f.app->head().version == version);
    // A cable elsewhere in the rack still goes in.
    f.run("cable.add", R"({"from":"mo_2.clock","to":"mo_3.gate"})");
}

TEST_CASE("rack.patch: too many cables into one plug-in change nothing") {
    PluginCables f;
    auto cables = json::Value::array();
    for (int k = 0; k <= f.kMost; ++k) cables.push_back(f.cable(k));
    auto args = json::Value::object(
        {{"rack", "rk_1"},
         {"modules", json::Value::object({{"extra", json::Value::object({{"type", "vca"}})}})},
         {"cables", std::move(cables)}});
    const auto version = f.app->head().version;
    const auto refused = requireError(f.call("rack.patch", args));
    CHECK(refused.code == "rack.limit");
    CHECK(refused.path.find("/cables/" + std::to_string(f.kMost)) != std::string::npos);
    CHECK(f.app->head().version == version);
}

TEST_CASE("a project saved with too many cables into a plug-in opens, plays and says so") {
    PluginCables f;
    const auto path = f.dir / "many.json";
    REQUIRE(writeFileAtomic(path, model::serializeProject(f.with(0, f.kMost + 1))));
    REQUIRE(f.app->open(path));
    CHECK(f.app->head().cables.size() == std::size_t(f.kMost) + 3);
    const auto over = f.render(f.app->head(), 0.05);
    CHECK(mentions(over.warnings, "takes at most " + std::to_string(f.kMost) + " cables"));

    // Pasted or loaded as a preset, the extra cable is named too, not made in silence.
    REQUIRE(f.call("module.copy", j(R"({"modules":["mo_2","mo_3"]})")));
    const auto version = f.app->head().version;
    CHECK(requireError(f.call("rack.paste", j(R"({"rack":"rk_1"})"))).code == "rack.limit");
    CHECK(f.app->head().version == version);
    const auto saved = f.run("rack.preset.save", R"({"rack":"rk_1","name":"Many"})");
    f.run("rack.add");
    const auto loaded = requireValue(
        f.call("rack.preset.load",
               json::Value::object({{"rack", "rk_2"}, {"path", *saved.find("path")}})));
    REQUIRE(loaded.find("warnings")->size() == 1);
    CHECK(loaded.find("warnings")->at(0).find("code")->asString() == "rack.preset_cable");
    CHECK(loaded.find("cables")->size() == std::size_t(f.kMost) + 2);
}
