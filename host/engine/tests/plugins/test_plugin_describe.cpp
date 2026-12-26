// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// plugin.describe, which reads a plug-in without adding it to the project, and
// plugin.list's feature filter.
#include <doctest/doctest.h>
#include <supple/host/app_paths.h>
#include <supple/model/schemas.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cctype>
#include <set>

#include "app_rig.h"

using namespace app_test;

namespace {

constexpr const char* kGain = "com.suppleaudio.test.gain";         // semantic
constexpr const char* kRawGain = "com.suppleaudio.test.raw-gain";  // plain CLAP parameters
constexpr const char* kSine = "com.suppleaudio.test.sine";

json::Value ask(std::string_view plugin, std::string_view filter = {}) {
    auto args = json::Value::object({{"plugin", std::string(plugin)}});
    if (!filter.empty()) args["filter"] = std::string(filter);
    return args;
}

json::Value withPatch(std::string_view plugin, json::Value patch) {
    auto args = ask(plugin);
    args["patch"] = std::move(patch);
    return args;
}

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// The entries of a semantic parameter object whose key, name or group holds `filter`.
json::Value matching(const json::Value& params, const std::string& filter) {
    auto out = json::Value::object();
    for (const auto& entry : params.asObject()) {
        bool hit = lower(entry.key).find(lower(filter)) != std::string::npos;
        for (const char* field : {"name", "group"})
            if (const auto* text = entry.value.find(field))
                hit |= lower(text->asString()).find(lower(filter)) != std::string::npos;
        if (hit) out[entry.key] = entry.value;
    }
    return out;
}

struct DescribeRig : AppRig {
    DescribeRig() { run("track.add", R"({"name":"FX"})"); }
    json::Value add(json::Value args) {
        args["track"] = "tr_1";
        return run("fx.add", std::move(args));
    }
    // fx.add and plugin.describe refuse the same arguments the same way.
    Error bothRefuse(json::Value args) {
        const Error described = refusal("plugin.describe", args);
        args["track"] = "tr_1";
        const Error added = refusal("fx.add", std::move(args));
        CHECK(described.code == added.code);
        CHECK(described.path == added.path);
        REQUIRE(described.details.size() == added.details.size());
        for (std::size_t i = 0; i < added.details.size(); ++i)
            CHECK(described.details[i].path == added.details[i].path);
        return described;
    }
};

}  // namespace

TEST_CASE_FIXTURE(DescribeRig, "plugin.describe finds a plug-in by id or name") {
    auto byId = run("plugin.describe", ask(kGain));
    CHECK(byId["plugin"] == kGain);
    CHECK(byId["name"] == "Test Gain");
    CHECK(byId["format"] == "clap");
    CHECK(byId["semantic"] == json::Value(true));
    CHECK(byId["instrument"] == json::Value(false));
    CHECK(byId["params_total"].asInt() == 2);
    CHECK(run("plugin.describe", ask("Test Gain")) == byId);
    CHECK(run("plugin.describe", ask("test gain")) == byId);  // as fx.add takes it
}

TEST_CASE_FIXTURE(DescribeRig, "plugin.describe says what a plug-in takes and sends") {
    auto sine = run("plugin.describe", ask(kSine));
    CHECK(sine["instrument"] == json::Value(true));
    CHECK(sine["accepts_notes"] == json::Value(true));
    CHECK(sine["outputs_notes"] == json::Value(false));
    CHECK(sine["sidechain_channels"].asInt() == 0);
    CHECK(sine["params"] == json::Value::array());
    CHECK(sine["params_total"].asInt() == 0);

    auto echo = run("plugin.describe", ask("com.suppleaudio.test.note-echo"));
    CHECK(echo["instrument"] == json::Value(false));
    CHECK(echo["outputs_notes"] == json::Value(true));

    auto gain = run("plugin.describe", ask(kGain));
    CHECK(gain["accepts_notes"] == json::Value(false));
    CHECK(gain["outputs_notes"] == json::Value(false));

    // The key input's width is the one an added instance reports.
    auto key = run("plugin.describe", ask("com.suppleaudio.test.keymix"));
    add(ask("com.suppleaudio.test.keymix"));
    auto added = run("fx.describe", R"({"fx":"fx_1"})");
    REQUIRE(added.find("sidechain_channels"));
    CHECK(key["sidechain_channels"] == added["sidechain_channels"]);
    CHECK(key["sidechain_channels"].asInt() > 0);
}

TEST_CASE_FIXTURE(DescribeRig, "plugin.describe uses a fresh probe under a bridge override") {
    host::setBridgeExecutable(BRIDGE_PATH);
    auto args = withPatch(kGain, j(R"({"params":{"gain":-4}})"));
    const auto local = run("plugin.describe", args);
    CHECK_FALSE(app->plugins().keptProbe(kGain));
    auto mode = ask(kGain);
    mode["mode"] = "bridge";
    run("plugin.override", mode);
    auto count = app->plugins().instancesMade();
    CHECK(run("plugin.describe", args) == local);
    CHECK(run("plugin.describe", args) == local);
    CHECK(app->plugins().instancesMade() == count + 2);
    CHECK_FALSE(app->plugins().keptProbe(kGain));
}

TEST_CASE("plugin.describe finds a VST3 control by name and keeps its numeric id") {
    Root root;
    AppOptions options;
    options.workdir = root.path;
    options.pluginPath = {FIXTURE_VST3_PATH};
    auto app = engine_fixture::createApp(options, model::Project::linear());
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher d{registry, *app};
    auto find = [&](const char* name, const char* feature) {
        const auto listed = d.execute(
            {"plugin.list", json::Value::object({{"filter", name}, {"feature", feature}}), kTest});
        REQUIRE(listed);
        const auto& plugins = *listed->find("plugins");
        REQUIRE(plugins.size() == 1);
        CHECK(*plugins.at(0).find("name") == name);
    };
    find("Test VST3 Sine", "instrument");
    find("Test VST3 Sine", "INSTRUMENT");
    find("Test VST3 Gain", "audio-effect");
    find("Test VST3 Gain", "fx");
    const auto answer = d.execute({"plugin.describe", ask("Test VST3 Gain", "gain"), kTest});
    REQUIRE(answer);
    CHECK(*answer->find("format") == "vst3");
    CHECK_FALSE(answer->find("patch"));
    const auto& params = *answer->find("params");
    REQUIRE(params.isArray());
    REQUIRE(params.size() == 1);
    const auto& gain = params.at(0);
    CHECK(*gain.find("name") == "Gain");
    CHECK(gain.find("id")->asInt() == 1);
    CHECK_FALSE(gain.find("modulatable"));
    CHECK(*gain.find("modulatable_by_envelope") == true);
}

TEST_CASE_FIXTURE(DescribeRig, "plugin.describe lists and filters plain parameters") {
    auto all = run("plugin.describe", ask(kRawGain));
    CHECK(all["semantic"] == json::Value(false));
    CHECK_FALSE(all.find("patch"));
    REQUIRE(all["params"].isArray());
    REQUIRE(all["params"].size() == 2);
    CHECK(all["params_total"].asInt() == 2);
    auto gain = all["params"].at(0);
    CHECK(gain["id"].asInt() == 0);
    CHECK(gain["name"] == "Gain");
    CHECK(gain["modulatable"] == json::Value(true));
    CHECK_FALSE(gain.find("value"));  // no instance, so nothing saved
    auto latency = all["params"].at(1);
    CHECK(latency["stepped"] == json::Value(true));

    // Entry for entry what fx.describe lists for an instance at its defaults.
    add(ask(kRawGain));
    auto full = run("fx.describe", R"({"fx":"fx_1","full":true})");
    CHECK(all["params"] == full["params"]);
    CHECK(all["params_total"] == full["params_total"]);

    auto some = run("plugin.describe", ask(kRawGain, "LATE"));
    REQUIRE(some["params"].size() == 1);
    CHECK(some["params"].at(0) == latency);
    CHECK(some["params_total"].asInt() == 1);
    auto none = run("plugin.describe", ask(kRawGain, "cutoff"));
    CHECK(none["params"] == json::Value::array());
    CHECK(none["params_total"].asInt() == 0);
}

TEST_CASE_FIXTURE(DescribeRig, "plugin.describe filters semantic parameters, never the patch") {
    auto all = run("plugin.describe", ask(kGain));
    add(ask(kGain));
    CHECK(all["params"] == run("fx.describe", R"({"fx":"fx_1","full":true})")["params"]);
    CHECK(all["patch"] == run("fx.patch.get", R"({"fx":"fx_1"})")["patch"]);

    auto some = run("plugin.describe", ask(kGain, "GAI"));
    CHECK(some["params"] == matching(all["params"], "gai"));
    CHECK(some["params"].size() == 1);
    CHECK(some["params_total"].asInt() == 1);
    CHECK(some["patch"] == all["patch"]);
    auto none = run("plugin.describe", ask(kGain, "cutoff"));
    CHECK(none["params"] == json::Value::object());
    CHECK(none["params_total"].asInt() == 0);
    CHECK(none["patch"] == all["patch"]);
}

TEST_CASE("the application resolves saved plug-in IDs without offering them in the browser") {
    const auto stock = host::stockPluginDir();
    const auto readers = host::sessionPluginDir();
    if (!stock || !readers) {
        MESSAGE("partial build without installed plug-ins");
        return;
    }
    REQUIRE(fs::exists(*stock / "Cirrus.clap"));
    REQUIRE(fs::exists(*readers / "Yarrow.clap"));
    Root root;
    AppOptions options;
    options.workdir = root.path;
    options.pluginPath = {*stock, *readers};
    auto app = engine_fixture::createApp(options, model::Project::linear());
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher d{registry, *app};
    for (const char* name : {"plugin.list", "plugin.scan"}) {
        const auto result = d.execute(
            {name, name == std::string_view("plugin.scan") ? j(R"({"wait":true})") : j("{}"),
             kTest});
        REQUIRE(result);
        bool found = false;
        REQUIRE(result->find("plugins"));
        for (const auto& plugin : result->find("plugins")->asArray()) {
            REQUIRE(plugin.find("id"));
            found |= *plugin.find("id") == "com.suppleaudio.cirrus";
            CHECK(*plugin.find("id") != "com.suppleaudio.yarrow");
        }
        CHECK(found);
    }
    auto old = d.execute({"plugin.describe", ask("com.suppleaudio.yarrow"), kTest});
    REQUIRE(old);
    CHECK((*old)["name"] == "Yarrow");
    CHECK_FALSE(d.execute({"plugin.describe", ask("Yarrow"), kTest}));
    CHECK(d.execute({"plugin.describe", ask("Cirrus"), kTest}));
    // The unavailable electric piano must never resolve to an unrelated instrument.
    CHECK_FALSE(d.execute({"plugin.describe", ask("com.suppleaudio.alder"), kTest}));
    auto piano = d.execute({"plugin.describe", ask("com.suppleaudio.linden"), kTest});
    REQUIRE(piano);
    CHECK((*piano)["name"] == "Linden");
}

TEST_CASE("plugin.describe filters a session reader's parameters by group") {
    const auto module = fs::path(SESSION_CLAP_DIR) / "Hickory.clap";
    if (!fs::exists(module)) {
        MESSAGE("Hickory.clap not built: skipping the plugin.describe group test");
        return;
    }
    Root root;
    AppOptions options;
    options.workdir = root.path;
    options.pluginPath = {module};
    auto app = engine_fixture::createApp(options, model::Project::linear());
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher d{registry, *app};
    auto describe = [&](std::string_view filter) {
        auto r = d.execute({"plugin.describe", ask("com.suppleaudio.hickory", filter), kTest});
        REQUIRE(r);
        return std::move(*r);
    };
    auto all = describe({});
    CHECK(all["params_total"].asInt() == static_cast<std::int64_t>(all["params"].size()));
    auto lowEnd = describe("lOw eNd");
    const auto expected = matching(all["params"], "low end");
    CHECK(lowEnd["params"] == expected);
    CHECK(lowEnd["params_total"].asInt() == static_cast<std::int64_t>(expected.size()));
    CHECK(expected.size() < all["params"].size());
    // The "Low End" group's keys say low_end, so only the group itself can match.
    const auto& found = expected.asObject();
    CHECK(std::any_of(found.begin(), found.end(), [](const auto& entry) {
        return lower(entry.key).find("low end") == std::string::npos &&
               lower(entry.value.find("name")->asString()).find("low end") == std::string::npos;
    }));
    CHECK(lowEnd["patch"] == all["patch"]);
}

TEST_CASE_FIXTURE(DescribeRig, "plugin.describe's patch is what fx.add takes, and stays apart") {
    add(withPatch(kGain, j(R"({"params":{"gain":-3}})")));
    const auto existing = run("fx.patch.get", R"({"fx":"fx_1"})")["patch"];
    auto defaults = run("plugin.describe", ask(kGain));
    CHECK(defaults["patch"]["params"]["gain"].asDouble() == 0);

    // Each probe starts from the defaults: the second does not keep the first's gain.
    auto quiet = run("plugin.describe", withPatch(kGain, j(R"({"params":{"gain":-6}})")))["patch"];
    auto late =
        run("plugin.describe", withPatch(kGain, j(R"({"params":{"latency":"short"}})")))["patch"];
    CHECK(quiet["params"]["gain"].asDouble() == -6);
    CHECK(quiet["params"]["latency"] == "none");
    CHECK(late["params"]["gain"].asDouble() == 0);
    CHECK(late["params"]["latency"] == "short");
    CHECK(run("plugin.describe", ask(kGain)) == defaults);
    // A patch that changes nothing is the defaults.
    CHECK(run("plugin.describe", withPatch(kGain, json::Value::object())) == defaults);
    CHECK(run("fx.patch.get", R"({"fx":"fx_1"})")["patch"] == existing);

    // Unchanged, it goes into fx.add and back into plugin.describe.
    add(withPatch(kGain, quiet));
    CHECK(run("fx.patch.get", R"({"fx":"fx_2"})")["patch"] == quiet);
    CHECK(run("plugin.describe", withPatch(kGain, quiet))["patch"] == quiet);
    add(ask(kGain));
    CHECK(run("fx.patch.get", R"({"fx":"fx_3"})")["patch"] == defaults["patch"]);
}

TEST_CASE_FIXTURE(DescribeRig, "plugin.describe refuses what fx.add refuses") {
    auto defaults = run("plugin.describe", ask(kGain));
    CHECK(bothRefuse(ask("com.suppleaudio.test.gian")).code == "plugin.unknown");
    for (const char* patch :
         {R"({"params":{"gain":-6,"nope":1}})", R"({"params":{"gain":"loud"}})",
          R"({"params":{"gain":99}})", R"({"schema":"supple.other-patch/1.0"})", R"([1])"}) {
        CAPTURE(patch);
        CHECK(bothRefuse(withPatch(kGain, j(patch))).path.starts_with("/args/patch"));
    }
    CHECK(bothRefuse(withPatch(kRawGain, j(R"({"params":{"gain":-6}})"))).code ==
          "fx.not_semantic");
    // A refused patch leaves nothing behind.
    CHECK(run("plugin.describe", ask(kGain)) == defaults);

    auto mode = ask(kGain);
    mode["mode"] = "disable";
    run("plugin.override", mode);
    CHECK(bothRefuse(ask(kGain)).code == "plugin.disabled");
    CHECK(bothRefuse(ask("Test Gain")).code == "plugin.disabled");
    mode["mode"] = "normal";
    run("plugin.override", mode);
    CHECK(run("plugin.describe", ask(kGain)) == defaults);
}

TEST_CASE_FIXTURE(DescribeRig, "first-call errors show where to put a control and how to list it") {
    const auto knob = bothRefuse(withPatch(kGain, j(R"({"gain":-6})")));
    CHECK(knob.hint.find("patch.params") != std::string::npos);
    add(ask(kGain));
    auto invalid = j(R"({"params":{"gain":99,"nope":1}})");
    auto checkPaths = [](const Error& e) {
        CHECK(e.path == "/args/patch");
        REQUIRE(e.details.size() == 2);
        CHECK(e.details.front().path == "/args/patch/params/gain");
        CHECK(e.details.back().path == "/args/patch/params/nope");
    };
    checkPaths(bothRefuse(withPatch(kGain, invalid)));
    invalid["schema"] = "supple.test-gain-patch/1.0";
    for (const std::string command : {"fx.patch.merge", "fx.patch.set"}) {
        CAPTURE(command);
        checkPaths(refusal(command, json::Value::object({{"fx", "fx_1"}, {"patch", invalid}})));
    }
    const auto misplaced = refusal("fx.patch.merge", j(R"({"fx":"fx_1","patch":{"gain":-6}})"));
    CHECK(misplaced.hint == knob.hint);
    CHECK(misplaced.path == "/args/patch/gain");
    auto wrong = refusal("fx.describe", j(R"({"fx":"fx_1","detail":"full"})"));
    CHECK(wrong.hint.find("full:true") != std::string::npos);
    wrong = refusal("env.list", j(R"({"track":"tr_1"})"));
    CHECK(wrong.hint.find("as object") != std::string::npos);
}

TEST_CASE_FIXTURE(DescribeRig, "plugin.describe leaves the project and its history alone") {
    add(withPatch(kGain, j(R"({"params":{"gain":-3}})")));
    const auto before = model::serializeProject(app->head());
    const auto version = app->versions().headVersion("main");
    run("plugin.describe", ask(kGain));
    run("plugin.describe", withPatch(kGain, j(R"({"params":{"gain":-6}})")));
    run("plugin.describe", ask(kRawGain, "gain"));
    refusal("plugin.describe", withPatch(kGain, j(R"({"params":{"nope":1}})")));
    CHECK(model::serializeProject(app->head()) == before);
    CHECK(app->versions().headVersion("main") == version);
    CHECK(add(ask(kGain))["fx"] == "fx_2");  // and no id was used
}

TEST_CASE_FIXTURE(AppRig, "plugin.list's feature keeps plug-ins that declare exactly that") {
    auto all = run("plugin.list")["plugins"];
    auto declaring = [&](std::string_view feature) {
        auto out = json::Value::array();
        for (const auto& plugin : all.asArray())
            for (const auto& declared : plugin.find("features")->asArray())
                if (declared.asString() == feature) {
                    out.push_back(plugin);
                    break;
                }
        return out;
    };
    for (const char* feature : {"instrument", "note-effect", "audio-effect"}) {
        CAPTURE(feature);
        const auto listed =
            run("plugin.list", json::Value::object({{"feature", feature}}))["plugins"];
        CHECK(listed.size() > 0);
        CHECK(listed.size() < all.size());
        CHECK(listed == declaring(feature));
    }
    CHECK(run("plugin.list", R"({"feature":"instr"})")["plugins"].size() == 0);
    CHECK(run("plugin.list", R"({"feature":"InStRuMeNt"})")["plugins"] == declaring("instrument"));
    CHECK(refusal("plugin.list", j(R"({"feature":""})")).hint.find("nonempty") !=
          std::string::npos);
    // With filter, both must hold.
    auto both = run("plugin.list", R"({"feature":"instrument","filter":"test.sine"})");
    REQUIRE(both["plugins"].size() == 1);
    CHECK(*both["plugins"].at(0).find("id") == kSine);
    CHECK(
        run("plugin.list", R"({"feature":"note-effect","filter":"test.sine"})")["plugins"].size() ==
        0);
}

TEST_CASE("an older project's gains know which of the program's plug-ins play a take's notes") {
    const fs::path folders[] = {STOCK_CLAP_DIR, SESSION_CLAP_DIR};
    AppOptions options;
    Root root;
    options.workdir = root.path;
    options.pluginPath = {folders[0], folders[1]};
    auto app = engine_fixture::createApp(options, model::Project::linear());
    // One item each, with a gain and that plug-in alone on its take.
    std::string items, takes, fx, midi;
    std::set<std::string> ids;
    for (const auto& plugin : requireValue(host::scan(folders))) {
        if (!plugin.id.starts_with("com.suppleaudio.") || plugin.id.ends_with(".player")) continue;
        if (!ids.insert(plugin.id).second) continue;
        const std::string i = std::to_string(ids.size()), comma = items.empty() ? "" : ",";
        items += comma + R"("it_)" + i + R"(":{"track":"tr_1","position":)" + i +
                 R"(,"length":1,"gain_db":-6,"takes":["tk_)" + i + R"("],"active_take":"tk_)" + i +
                 R"("})";
        takes +=
            comma + R"("tk_)" + i + R"(":{"source":"mi_)" + i + R"(","chain":["fx_)" + i + R"("]})";
        fx +=
            comma + R"("fx_)" + i + R"(":{"plugin":{"format":"clap","id":")" + plugin.id + R"("}})";
        midi += comma + R"("mi_)" + i + R"(":{"sequence":{"ppq":960,"length":960,"notes":[]}})";
    }
    REQUIRE_FALSE(ids.empty());
    const std::string next = std::to_string(ids.size() + 1);
    std::vector<schema::Warning> warnings;
    const auto old = requireValue(model::parseProject(
        R"({"schema":"supple.project/2.32",
        "tempo":{"points":{"tp_1":{"beat":0,"bpm":60}},
                 "meters":{"ts_1":{"bar":1,"numerator":4,"denominator":4}}},
        "project":{"name":"Gains","masters":["tr_0"],"next_ids":{"tp":2,"ts":2,"tr":2,"tk":)" +
            next + R"(,"mi":)" + next + R"(,"it":)" + next + R"(,"fx":)" + next + R"(}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Keys","type":"channel","parent":"tr_0"}},
        "items":{)" +
            items + R"(},"takes":{)" + takes + R"(},"fx":{)" + fx + R"(},
        "sources":{"midi":{)" +
            midi + "}}}",
        &warnings));
    // Said of one the project's age doesn't know, so of one that is newer.
    std::set<std::string> newer;
    for (const auto& w : warnings)
        if (w.message.starts_with("kept")) newer.insert(w.path);
    for (const auto& item : old.items) {
        if (newer.contains("/items/" + item.id.str() + "/gain_db")) continue;
        const model::Id id{model::Kind::Fx, item.id.n};
        const auto& plugin = *old.fx.find(id);
        INFO(plugin.plugin.id);
        // The effects take none, so the track's instrument played the notes without the gain.
        CHECK(requireValue(app->fx().acceptsNotes(id, plugin)) == (item.value->gainDb != 0));
    }
    constexpr std::size_t kThen = 52;  // there were in 2.32; a partial build has fewer
    if (ids.size() >= kThen) CHECK(ids.size() - newer.size() == kThen);
}
