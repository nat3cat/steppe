// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// music.instrument target rack (docs/specs/music-racks.md#make-a-voice-a-module).
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/test/result.h>
#include "engine_fixture.h"

namespace {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";
const std::string kBell = R"lua(
local ring=knob("Ring",.25,.05,.8)
local tone=knob("Tone",.3,0,1)
local bell=instrument("Bell", sine(pitch)*(tone+.4)*adsr(.002,.04,.6,.15)*decay(ring)*velocity)
local hiss=instrument("Hiss",highpass(noise(),4000)*decay(.025))
play(bell,0,"A4",.5)
emit(hiss,0,.25,.04)
)lua";

struct Studio {
    ProcessTempDir dir;
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Studio(bool usePlayer = true) : dir("supple-music-rack-") {
        AppOptions opts;
        opts.workdir = dir.path;
        opts.pluginPath = {usePlayer ? kPlayer : fs::path(FIXTURE_CLAP_PATH)};
        app = createApp(opts, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    Result<Value> call(const std::string& name, Value args = Value::object()) {
        return bus->execute({name, std::move(args), {cmd::Origin::Type::Test, "music", {}}});
    }
    Value run(const std::string& name, Value args = Value::object()) {
        return requireValue(call(name, std::move(args)));
    }
    // A channel with a rack: rk_1, homed on tr_1, with its Out mo_1.
    void rack() {
        run("track.add", Value::object({{"name", "Bells"}}));
        CHECK(run("rack.add", Value::object({{"track", "tr_1"}}))["rack"] == "rk_1");
    }
    Value install(const std::string& source = kBell, const char* name = "Bell") {
        return Value::object(
            {{"source", source}, {"target", "rack"}, {"rack", "rk_1"}, {"instrument", name}});
    }
    // Notes plays the instrument's keys, and its outputs reach the rack's Out.
    void wire(Value made) {
        auto notes = run("module.add", Value::object({{"rack", "rk_1"}, {"type", "notes"}}));
        auto& in = made["ports"]["inputs"];
        auto& out = made["ports"]["outputs"];
        for (const char* key : {"pitch", "gate", "velocity"})
            run("cable.add",
                Value::object({{"from", notes["module"].asString() + "." + key}, {"to", in[key]}}));
        run("cable.add", Value::object({{"from", out["out_l"]}, {"to", "mo_1.l"}}));
        run("cable.add", Value::object({{"from", out["out_r"]}, {"to", "mo_1.r"}}));
    }
    Value probe(Value made) {
        return run("rack.probe",
                   Value::object({{"rack", "rk_1"},
                                  {"seconds", 2},
                                  {"ports", json::Array{made["ports"]["outputs"]["out_l"]}},
                                  {"notes", "voice v; 1: A4:q r:q A4:q r:q"}}))["ports"]
            .at(0);
    }
};

bool hasPlayer() {
    if (fs::exists(kPlayer)) return true;
    MESSAGE("no Script Player in this configuration");
    return false;
}

TEST_CASE("music rack instruments: a voice becomes a rack plug-in in one undo step") {
    if (!hasPlayer()) return;
    Studio k;
    k.rack();
    const auto before = k.app->head().version;
    const auto channels = k.app->head().tracks.size();
    auto made = k.run("music.instrument", k.install());
    INFO(json::writeCompact(made));
    CHECK(k.app->head().version == before + 1);
    CHECK(made["rack"] == "rk_1");
    CHECK(made["module"] == "mo_2");
    REQUIRE(made["fx"].isString());
    const auto fx = made["fx"].asString();
    CHECK(made["instrument"] == "Bell");
    CHECK(made["editable"] == true);
    CHECK(made["listed"] == true);
    CHECK(fs::is_regular_file(made["path"].asString()));
    CHECK_FALSE(made.find("track"));
    // Cable ends for its ports and its knobs.
    CHECK(made["ports"]["inputs"]["pitch"] == "mo_2.pitch");
    CHECK(made["ports"]["inputs"]["gate"] == "mo_2.gate");
    CHECK(made["ports"]["inputs"]["velocity"] == "mo_2.velocity");
    CHECK(made["ports"]["outputs"]["out_l"] == "mo_2.out_l");
    CHECK(made["ports"]["outputs"]["out_r"] == "mo_2.out_r");
    CHECK(made["knobs"]["Ring"] == fx + ".ring");
    CHECK(made["knobs"]["Tone"] == fx + ".tone");
    CHECK(made["parameters"]["Ring"] == "ring");
    // The module is an ordinary plugin module labelled with the voice; its
    // plug-in is in no chain and no channel was added.
    const auto& song = k.app->head();
    CHECK(song.tracks.size() == channels);
    REQUIRE(song.modules.size() == 2);
    const auto* module = song.modules.find(*model::Id::parse("mo_2"));
    REQUIRE(module);
    CHECK(module->type == model::kPluginModule);
    CHECK(module->label == "Bell");
    REQUIRE(module->fx);
    CHECK(module->fx->str() == fx);
    CHECK_FALSE(model::trackOfFx(song, *module->fx));
    CHECK(song.fx.find(*module->fx)->plugin.id == made["plugin"].asString());

    // Undo removes the module and its plug-in; redo brings back the same ids.
    k.run("history.undo");
    CHECK(k.app->head().modules.size() == 1);
    CHECK(k.app->head().fx.empty());
    CHECK(fs::is_regular_file(made["path"].asString()));  // the library script stays
    k.run("history.redo");
    CHECK(k.app->head().modules.size() == 2);
    REQUIRE(k.app->head().fx.find(*model::Id::parse(fx)));

    // The rack plays it, and its source stays editable at the same effect.
    k.wire(made);
    CHECK(k.run("cable.add", Value::object({{"from", "mo_3.velocity"},
                                            {"to", made["knobs"]["Tone"]},
                                            {"amount", .1}}))["cable"]
              .isString());
    auto heard = k.probe(made);
    INFO(json::writeCompact(heard));
    CHECK(heard["peak"].asDouble() > .01);
    auto voice = k.run("music.check", Value::object({{"fx", fx}, {"include_source", true}}));
    REQUIRE(voice["fx_hash"].asString().starts_with("sha256:"));

    // Reopen: the same module, plug-in, sound and voice.
    auto path = Value::object({{"path", (k.dir.path / "rack.json").string()}});
    k.run("project.save", path);
    k.run("project.open", path);
    const auto* reopened = k.app->head().modules.find(*model::Id::parse("mo_2"));
    REQUIRE(reopened);
    REQUIRE(reopened->fx);
    CHECK(reopened->fx->str() == fx);
    CHECK(reopened->label == "Bell");
    CHECK(k.probe(made) == heard);
    CHECK(k.run("music.check", Value::object({{"fx", fx}, {"include_source", true}}))["fx_hash"] ==
          voice["fx_hash"]);
}

TEST_CASE("music rack instruments: a sampler's plug-in loads the selected recording") {
    if (!hasPlayer()) return;
    Studio k;
    k.rack();
    auto sound = k.run("music.write",
                       Value::object({{"source", "emit(sine(333),0,1,.3) emit(sine(555),1,1,.7)"},
                                      {"length", 2},
                                      {"new_track", true}}));
    const auto keys = R"(
        local s = sample(t*pitch/440, 1)
        local k = instrument("Flywheel", s)
        play(k,0,69,1,.5)
    )";
    auto args = k.install(keys, "Flywheel");
    args["input"] = sound["item"];
    const auto before = k.app->head().version;
    auto made = k.run("music.instrument", args);
    INFO(json::writeCompact(made));
    CHECK(k.app->head().version == before + 1);
    CHECK(made["requires_material"] == true);
    REQUIRE(made["sample_input"].isString());
    auto patch = k.run("fx.patch.get", Value::object({{"fx", made["fx"]}}))["patch"];
    CHECK(patch["properties"]["material"] == made["sample_input"]);
    k.wire(made);
    CHECK(k.probe(made)["peak"].asDouble() > .05);
    for (int edit = 0; edit < 6; ++edit) k.run("history.undo");  // the Notes module and cables
    k.run("history.undo");  // the instrument and its patch together
    CHECK(k.app->head().version == before);
    CHECK(k.app->head().modules.size() == 1);
    CHECK(k.app->head().fx.empty());
}

TEST_CASE("music rack instruments: a revision keeps the effect and respects its cables") {
    if (!hasPlayer()) return;
    Studio k;
    k.rack();
    auto made = k.run("music.instrument", k.install());
    auto fx = made["fx"];
    k.wire(made);
    auto lfo = k.run("module.add", Value::object({{"rack", "rk_1"}, {"type", "lfo"}}));
    k.run("cable.add", Value::object({{"from", lfo["module"].asString() + ".out"},
                                      {"to", made["knobs"]["Ring"]},
                                      {"amount", .1}}));
    const auto revise = [&](const std::string& before, const std::string& after) {
        auto voice = k.run("music.check", Value::object({{"fx", fx}}));
        return k.call(
            "music.instrument",
            Value::object(
                {{"target", "fx"},
                 {"fx", fx},
                 {"fx_hash", voice["fx_hash"]},
                 {"patch", json::Array{Value::object({{"old", before}, {"new", after}})}}}));
    };
    const std::string ring = R"(knob("Ring", 0.25, 0.05, 0.8))";
    // The cable into fx.ring holds its key, name and range.
    const auto version = k.app->head().version;
    const auto refused = requireError(revise(ring, R"(knob("Ring span", 0.25, 0.05, 0.8))"));
    CHECK(refused.code == "music.connected");
    CHECK(refused.message.find("Cable") != std::string::npos);
    CHECK(k.app->head().version == version);
    // A new default for it and a change to an unconnected knob is one edit.
    const std::string tone = R"(knob("Tone", 0.3, 0, 1))";
    REQUIRE(
        k.run("music.check", Value::object({{"fx", fx}, {"include_source", true}})).find("source"));
    auto revised = requireValue(revise(tone, R"(knob("Color", 0.3, 0, 1))"));
    INFO(json::writeCompact(revised));
    CHECK(revised["changed"] == true);
    CHECK(revised["fx"] == fx);
    CHECK(revised["rack"] == "rk_1");
    CHECK(revised["module"] == made["module"]);
    CHECK_FALSE(revised.find("track"));
    CHECK(k.app->head().version == version + 1);
    const auto plugin = [&] {
        return k.app->head().fx.find(*model::Id::parse(fx.asString()))->plugin.id;
    };
    CHECK(plugin() != made["plugin"].asString());
    k.run("history.undo");
    CHECK(plugin() == made["plugin"].asString());
    k.run("history.redo");
    CHECK(plugin() == revised["plugin"].asString());
    CHECK(k.probe(made)["peak"].asDouble() > .01);
}

TEST_CASE("music instruments: a revision moves a level lane and says what a drawn curve hides") {
    if (!hasPlayer()) return;
    Studio k;
    k.rack();
    auto fx = k.run("music.instrument", k.install())["fx"];
    const auto lane = [&](const char* knob, const char* points) {
        const auto made =
            k.run("env.add",
                  Value::object({{"fx", fx}, {"param", knob}, {"points", *json::parse(points)}}));
        return *model::Id::parse(made.find("env")->asString());
    };
    const auto level = lane("Ring", R"([{"beat":0,"value":0.25}])");
    const auto drawn = lane("Tone", R"([{"beat":0,"value":0.1},{"beat":4,"value":0.9}])");
    const auto points = [&](model::Id id) { return k.app->head().envelopes.find(id)->points; };
    // The lanes a revision says are not heard. Its other warnings are text.
    const auto revise = [&](const std::string& before, const std::string& after) {
        auto voice = k.run("music.check", Value::object({{"fx", fx}}));
        auto revised =
            k.run("music.instrument",
                  Value::object(
                      {{"target", "fx"},
                       {"fx", fx},
                       {"fx_hash", voice["fx_hash"]},
                       {"patch", json::Array{Value::object({{"old", before}, {"new", after}})}}}));
        std::vector<std::string> hidden;
        if (const auto* warnings = revised.find("warnings"))
            for (const auto& w : warnings->asArray())
                if (w.isObject() && w.find("code")->asString() == "automation.overrides")
                    hidden.push_back(w.find("path")->asString());
        return hidden;
    };
    CHECK(revise("knob(\"Ring\", 0.25, 0.05, 0.8)", "knob(\"Ring\", 0.5, 0.05, 0.8)").empty());
    REQUIRE(points(level).size() == 1);
    CHECK(points(level)[0].value == doctest::Approx(.5));
    CHECK(revise("knob(\"Tone\", 0.3, 0, 1)", "knob(\"Tone\", 0.7, 0, 1)") ==
          std::vector<std::string>{"/envelopes/" + drawn.str()});
    CHECK(points(drawn).size() == 2);
    CHECK(points(level)[0].value == doctest::Approx(.5));
}

TEST_CASE("music rack instruments: refuse an unclear or missing rack before installing") {
    Studio k(fs::exists(kPlayer));
    k.rack();
    const auto version = k.app->head().version;
    const auto refuse = [&](Value args, const char* code, const char* path) {
        CAPTURE(json::writeCompact(args));
        const auto error = requireError(k.call("music.instrument", std::move(args)));
        CHECK(error.code == code);
        CHECK(error.path.ends_with(path));
        CHECK_FALSE(error.hint.empty());
        CHECK(k.app->head().version == version);
    };
    auto args = k.install();
    args.asObject().erase("rack");
    refuse(args, "music.target", "/target");
    args = k.install();
    args["target"] = "track";
    refuse(args, "music.target", "/rack");
    args = k.install();
    args.asObject().erase("instrument");
    refuse(args, "music.target", "/instrument");
    args = k.install();
    args["copy_notes"] = true;
    refuse(args, "music.target", "/target");
    args = k.install();
    args["rack"] = "rk_9";
    refuse(args, "rack.unknown", "/rack");
    // Nothing reached the library for a rack that is not there.
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
    if (!fs::exists(kPlayer)) refuse(k.install(), "music.player", "/target");
}
TEST_CASE("music rack instruments: pressure and a per-note knob reach Script Player together") {
    if (!hasPlayer()) return;
    Studio k;
    k.rack();
    auto made = k.run("music.instrument", k.install(R"lua(
local level = knob("Level", 0, 0, 1)
instrument("Bell", sine(pitch) * pressure * level * decay(.1))
)lua"));
    REQUIRE(made["ports"]["inputs"]["pressure"] == "mo_2.pressure");
    k.run("module.set", Value::object({{"module", made["module"]},
                                       {"params", Value::object({{"per_voice", true}})}}));
    k.wire(made);
    k.run(
        "cable.add",
        Value::object({{"from", "mo_3.velocity"}, {"to", made["knobs"]["Level"]}, {"amount", .5}}));
    CHECK(k.probe(made)["peak"].asDouble() == 0);
    k.run("cable.add",
          Value::object({{"from", "mo_3.velocity"}, {"to", made["ports"]["inputs"]["pressure"]}}));
    auto heard = k.probe(made);
    INFO(json::writeCompact(heard));
    CHECK(heard["peak"].asDouble() > .01);
}

}  // namespace
