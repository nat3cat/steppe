// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A merge runs a branch's steps again. One that took something by its name from outside the
// project (a preset, a template, a library) gives what it gave on the branch.
#include <supple/base/files.h>
#include <supple/json/write.h>
#include <supple/model/schemas.h>
#include <supple/test/result.h>

#include <algorithm>
#include <tuple>

#include "app_rig.h"
#include "project/saved_song.h"

using namespace app_test;

namespace {
struct NamesRig {
    Root root;
    engine_fixture::EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;

    NamesRig() {
        AppOptions o;
        o.workdir = root.path / "work";
        // Never the user's own.
        o.chainDir = presets() / "chains";
        o.presetDir = presets() / "fx";
        o.templateDir = presets() / "templates";
        o.rackPresetDir = presets() / "racks";
        o.renderPresetDir = presets() / "renders";
        o.pluginPath = {kFixture, fs::path(STOCK_CLAP_DIR) / "Script Player.clap"};
        app = engine_fixture::createApp(o, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    ~NamesRig() { bus.reset(); }
    fs::path presets() const { return root.path / "presets"; }
    json::Value run(std::string name, Args args = "{}") {
        return requireValue(bus->execute({std::move(name), std::move(args.value), kTest}));
    }
    // What a branch did to the project, and nothing of its history.
    json::Value song(const char* branch = "main") const {
        auto s = j(model::serializeProject(*app->versions().head(branch)));
        s.asObject().erase("version");
        return s;
    }
    // Saves the song and opens it as one of an older build, whose steps say only the names.
    void age() {
        run("project.save", R"({"path":"song.json"})");
        auto song = j(requireValue(readTextFile(root.path / "work" / "song.json", 1 << 24)));
        song["schema"] = "supple.project/2.24";
        saved_song::forEachStep(song, "fx.patch.set",
                                [](json::Value& args) { args["name"] = "Quiet"; });
        for (const auto& [command, held] :
             {std::pair{"fx.chain.load", "effects"}, std::pair{"track.template.load", "document"},
              std::pair{"rack.preset.load", "preset"}, std::pair{"render.preset.load", "settings"},
              std::pair{"fx.patch.set", "patch"}, std::pair{"fx.preset.load", "patch"},
              std::pair{"fx.preset.load", "state"}, std::pair{"module.set", "preset_params"},
              std::pair{"module.add", "preset_params"}, std::pair{"rack.patch", "preset_params"}})
            saved_song::forEachStep(song, command, [&](json::Value& args) {
                saved_song::forEachObject(args,
                                          [&](json::Value& one) { one.asObject().erase(held); });
            });
        saved_song::signMain(song);
        REQUIRE(writeFileAtomic(root.path / "work" / "older.json", json::writeCompact(song)));
        run("project.open", R"({"path":"older.json"})");
    }
};

// An object of the song without what the other branch changed.
void checkSame(const json::Value& merged, const json::Value& branch, const char* objects,
               const std::vector<std::string>& except) {
    const json::Value *now = merged.find(objects), *was = branch.find(objects);
    REQUIRE(now);
    REQUIRE(was);
    CHECK(now->asObject().size() == was->asObject().size());
    for (const auto& object : was->asObject()) {
        if (std::find(except.begin(), except.end(), object.key) != except.end()) continue;
        CAPTURE(object.key);
        const json::Value* found = now->find(object.key);
        REQUIRE(found);
        CHECK(*found == object.value);
    }
}

std::string script(const char* kind, const char* name, const char* gain) {
    const bool module = std::string_view(kind) == "Module";
    return std::string("#include <supple/script.h>\nstruct Named : ") + kind + " {\n" +
           "    static constexpr " + (module ? "ModuleInfo" : "Info") + " info = {.name = \"" +
           name + "\", .id = \"com.example." + name + "\"};\n" +
           "    Param gain = decibels(\"Gain\", -24, 24, 0);\n" +
           "    Param other = percent(\"Other\", 50);\n" +
           (module ? "    Output out = audioOut(\"Out\");\n"
                     "    void process(int frames) {\n"
                     "        for (int i = 0; i < frames; ++i) out[0][i] = dbToGain(gain.at(i));\n"
                     "    }\n"
                   : "    void process(Block& io) {\n"
                     "        for (int c = 0; c < io.channels; ++c)\n"
                     "            for (int i = 0; i < io.frames; ++i)\n"
                     "                io[c][i] = io[c][i] * dbToGain(gain.at(i));\n"
                     "    }\n") +
           "    void factoryPatches(Patches& p) { p.add(\"Quiet\").set(gain, " + gain +
           "); }\n};\n";
}
}  // namespace

TEST_CASE("a merge adds what the presets and templates of a branch held, whatever is in them now") {
    for (const auto& [gone, older] : {std::pair{true, false}, std::pair{false, false},
                                      std::pair{true, true}, std::pair{false, true}}) {
        CAPTURE(gone);
        CAPTURE(older);
        NamesRig r;
        const model::Id plain{model::Kind::Fx, 2}, inRack{model::Kind::Fx, 3};
        r.run("track.add", R"({"name":"Source"})");
        r.run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
        r.run("fx.add", R"({"track":"tr_1","plugin":"Test Edge"})");
        r.run("rack.add");
        r.run("module.add", R"({"rack":"rk_1","type":"vca"})");
        r.run("cable.add", R"({"from":"mo_2.out","to":"mo_1.l"})");
        r.run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.edge"})");
        const auto save = [&](const char* gain, std::uint8_t state) {
            const std::string db = gain;
            r.run("fx.param.set", R"({"fx":"fx_1","values":{"gain":)" + db + "}}");
            setEdgeMode(*r.app, plain, state);
            setEdgeMode(*r.app, inRack, state);
            r.run("module.set", R"({"module":"mo_2","params":{"level":)" + db + "}}");
            r.run("track.set", R"({"track":"tr_1","volume_db":)" + db + "}");
            r.run("fx.chain.save", R"({"track":"tr_1","name":"Tone","replace":true})");
            r.run("track.template.save", R"({"track":"tr_1","name":"Strip","replace":true})");
            r.run("rack.preset.save", R"({"rack":"rk_1","name":"Patch","replace":true})");
            r.run("render.preset.save",
                  R"({"name":"Mine","settings":{"tail_s":)" + std::to_string(state) + "}}");
        };
        save("-9", 3);

        r.run("branch.create", R"({"name":"mine"})");
        r.run("track.add", R"({"name":"Target"})");
        r.run("fx.chain.load", R"({"track":"tr_2","name":"Tone"})");
        r.run("track.template.load", R"({"name":"Strip"})");
        r.run("rack.add");
        r.run("rack.preset.load", R"({"rack":"rk_2","name":"Patch"})");
        r.run("render.preset.load", R"({"name":"Mine"})");
        r.run("branch.switch", R"({"name":"main"})");
        save("-1", 5);  // which also moves main on
        if (gone) fs::remove_all(r.presets());
        if (older) r.age();
        r.run("branch.merge", R"({"from":"mine"})");

        const auto merged = r.song(), branch = r.song("mine");
        checkSame(merged, branch, "tracks", {"tr_1"});
        checkSame(merged, branch, "fx", {"fx_1", "fx_2", "fx_3"});
        checkSame(merged, branch, "modules", {"mo_2"});
        checkSame(merged, branch, "cables", {});
        CHECK(r.app->head().project->render == r.app->versions().head("mine")->project->render);
    }
}

TEST_CASE("a merge sets the knobs that a branch's factory presets had, not those they have now") {
    for (const bool older : {false, true}) {
        CAPTURE(older);
        NamesRig r;
        const auto write = [&](const char* gain) {
            for (const auto& [command, kind, name] :
                 {std::tuple{"dsp.write", "Effect", "named-gain"},
                  std::tuple{"module.write", "Module", "named-module"}})
                REQUIRE(
                    r.run(command, json::Value::object(
                                       {{"name", kind[0] == 'E' ? "named_gain" : "named_module"},
                                        {"source", script(kind, name, gain)}}))["ok"]
                        .asBool());
        };
        write("-9");
        r.run("track.add");
        for (int i = 0; i < 2; ++i)
            r.run("fx.add", R"({"track":"tr_1","plugin":"com.example.named-gain",
                                "patch":{"params":{"other":20}}})");
        r.run("rack.add");
        r.run("module.add", R"({"rack":"rk_1","type":"com.example.named-module",
                                "params":{"other":20}})");

        r.run("branch.create", R"({"name":"mine"})");
        r.run("fx.patch.set", R"({"fx":"fx_1","name":"Quiet"})");
        r.run("fx.preset.load", R"({"fx":"fx_2","name":"Quiet"})");
        r.run("module.set", R"({"module":"mo_2","preset":"Quiet"})");
        r.run("module.add", R"({"rack":"rk_1","type":"com.example.named-module","preset":"Quiet",
                                "params":{"other":70}})");
        r.run("rack.patch", R"({"rack":"rk_1","modules":{
            "a":{"type":"com.example.named-module","preset":"Quiet"}}})");
        REQUIRE(r.app->head().modules.find({model::Kind::Module, 2})->params ==
                j(R"({"gain":-9.0})"));
        r.run("branch.switch", R"({"name":"main"})");
        write("-1");
        r.run("track.set", R"({"track":"tr_1","volume_db":-3})");
        if (older) r.age();
        r.run("branch.merge", R"({"from":"mine"})");
        const auto branch = r.song("mine");
        checkSame(r.song(), branch, "fx", {});
        checkSame(r.song(), branch, "modules", {});
    }
}
