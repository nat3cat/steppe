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

// rk_1: a Transport (mo_2) through the gain fixture (mo_3, fx_1) into the Out, and more
// Transports to make cables from. Every one is `playing`, 1 while the song plays.
struct PluginCables : RackApp {
    static constexpr int kMost = supple::engine::detail::kPluginMods;
    PluginCables() {
        run("project.set", R"({"console9":false})");
        run("rack.add");
        run("module.add", R"({"rack":"rk_1","type":"transport"})");
        run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.gain"})");
        run("cable.add", R"({"from":"mo_2.playing","to":"mo_3.in_l"})");
        run("cable.add", R"({"from":"mo_3.out_l","to":"mo_1.l"})");
        run("fx.patch.merge", R"({"fx":"fx_1","patch":{"params":{"gain":-30}}})");
        for (int k = 0; k <= kMost; ++k) run("module.add", R"({"rack":"rk_1","type":"transport"})");
    }
    static json::Value cable(int k) {
        return json::Value::object({{"from", "mo_" + std::to_string(4 + k) + ".playing"},
                                    {"to", "fx_1.gain"},
                                    {"amount", 0.01}});
    }
    // The project with `count` cables into the gain, made in the model alone.
    model::Session with(int count) {
        const auto& s = app->head();
        model::EditTxn t(s, s.version + 1);
        for (int k = 0; k < count; ++k)
            t.create(
                model::Cable{{{model::Kind::Module, static_cast<std::uint32_t>(4 + k)}, "playing"},
                             {{model::Kind::Fx, 1}, "gain"},
                             0.01,
                             ""});
        return requireValue(t.commit());
    }
    static double level(const OfflineResult& r) { return double(r.audio.channels[0][1200]); }
};

}  // namespace

TEST_CASE("cable.add: every cable a plug-in takes is heard, and one more is refused") {
    PluginCables f;
    for (int k = 0; k < f.kMost; ++k) REQUIRE(f.call("cable.add", f.cable(k)));
    const auto full = f.app->head();
    const auto heard = f.render(full, 0.05);
    CHECK_FALSE(mentions(heard.warnings, "takes at most"));
    f.run("cable.remove", R"({"from":"mo_4.playing","to":"fx_1.gain"})");
    CHECK(f.level(heard) > f.level(f.render(f.app->head(), 0.05)));
    f.run("history.undo");

    const auto version = f.app->head().version;
    const auto refused = requireError(f.call("cable.add", f.cable(f.kMost)));
    CHECK(refused.code == "rack.limit");
    CHECK(refused.path == "/args/to");
    CHECK(refused.message ==
          "fx_1 takes at most " + std::to_string(f.kMost) + " cables into its parameters");
    CHECK(f.app->head().version == version);
    // A cable elsewhere in the rack still goes in.
    f.run("cable.add", R"({"from":"mo_4.playing","to":"mo_1.r"})");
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
    REQUIRE(writeFileAtomic(path, model::serializeProject(f.with(f.kMost + 1))));
    REQUIRE(f.app->open(path));
    CHECK(f.app->head().cables.size() == std::size_t(f.kMost) + 3);
    const auto over = f.render(f.app->head(), 0.05);
    CHECK(mentions(over.warnings, "takes at most " + std::to_string(f.kMost) + " cables"));

    // Pasted or loaded as a preset, the extra cable is named too, not made in silence.
    auto copied = json::Value::array();
    for (int k = 2; k < 5 + f.kMost; ++k) copied.push_back("mo_" + std::to_string(k));
    REQUIRE(f.call("module.copy", json::Value::object({{"modules", copied}})));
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
