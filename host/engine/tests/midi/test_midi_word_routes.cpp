// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which player a word on the piano roll comes from, and what the history keeps
// of it: midi.words and midi.edit's word op through branches, layered and
// bypassed players, a take's own instrument, a pooled launcher clip and a
// sampler. The history must hold literal set_turns, so a replay never needs
// the instrument's voice.lua, and the words never depend on today's settings.
#include <supple/base/files.h>
#include <supple/json/write.h>
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "app_rig.h"

namespace {
using namespace app_test;
using json::Value;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";

// Two layers with the same controls and signal. Only their words differ.
std::string voice(const std::string& name, const std::string& words) {
    return "local lip,air=knob('Lip',.2,0,1),knob('Air',0,0,1)\n"
           "local v=instrument('" +
           name + "',(sine(pitch)*lip+triangle(pitch*2)*air*.1)*adsr(0,0,1,.04),{gain=.25,words={" +
           words +
           "}})\n"
           "play(v,0,'C4',.5)\nplay(v,1,'E4',.5)\n";
}
const std::string kPane = voice("Pane", "mm={Lip=.25},cry={Lip=.6,Air=.5}");
const std::string kGlass = voice("Glass", "mm={Lip=-.1},cry={Air=.3}");

struct WordRig : AppRig {
    WordRig() : AppRig(true) {}

    Value make(const std::string& source, const std::string& name, Value extra = Value::object()) {
        auto args = Value::object({{"source", source},
                                   {"target", "track"},
                                   {"length", 2},
                                   {"instrument", name},
                                   {"copy_notes", true}});
        for (const auto& [key, value] : extra.asObject()) args[key] = value;
        return run("music.instrument", args);
    }
    static Value ask(const Value& item, const std::string& fx = {}) {
        auto args = Value::object({{"item", item}});
        if (!fx.empty()) args["fx"] = fx;
        return args;
    }
    Value words(const Value& item, const std::string& fx = {}) {
        return run("midi.words", ask(item, fx));
    }
    static Value say(const Value& item, const std::string& word, json::Array notes,
                     const std::string& fx = {}) {
        auto op = Value::object({{"op", "word"}, {"word", word}, {"notes", std::move(notes)}});
        if (!fx.empty()) op["fx"] = fx;
        return Value::object({{"item", item}, {"ops", json::Array{op}}});
    }
    // Each note's turns by knob name, sorted: "Air 0.5, Lip 0.6".
    std::vector<std::string> turns(const Value& item) {
        std::vector<std::string> out;
        auto read = run("midi.notes", ask(item));
        for (const auto& note : read["notes"].asArray()) {
            std::vector<std::string> parts;
            if (const auto* list = note.find("turns"))
                for (const auto& t : list->asArray())
                    parts.push_back(t.find("knob")->find("name")->asString() + " " +
                                    json::formatDouble(t.find("amount")->asDouble()));
            std::sort(parts.begin(), parts.end());
            std::string text;
            for (const auto& p : parts) text += (text.empty() ? "" : ", ") + p;
            out.push_back(std::move(text));
        }
        return out;
    }
    // The installed folder that holds this effect's script and voice.lua.
    fs::path library(const Value& fx) {
        const auto id = model::Id::parse(fx.asString());
        REQUIRE(id);
        const auto& plugin = app->head().fx.find(*id)->plugin.id;
        return app->scriptDir() / ("music_" + plugin.substr(plugin.size() - 32));
    }
    // A refused word query or edit changes nothing.
    void refuses(const Value& item, const std::string& code, const std::string& fx = {}) {
        const auto version = app->head().version;
        CHECK(refusal("midi.words", ask(item, fx)).code == code);
        CHECK(refusal("midi.edit", say(item, "mm", {0}, fx)).code == code);
        CHECK(app->head().version == version);
    }
    std::string knobKey(const Value& vocabulary, const std::string& name) {
        for (const auto& k : vocabulary.find("knobs")->asArray())
            if (k.find("name")->asString() == name) return k.find("key")->asString();
        FAIL("no knob " << name);
        return {};
    }
};
using Turns = std::vector<std::string>;

TEST_CASE_FIXTURE(WordRig, "midi words: a saved branch replays its words without the voice") {
    if (!fs::exists(kPlayer)) return;
    auto made = make(kPane, "Pane");
    const auto item = made["item"];
    const auto plain = turns(item);
    REQUIRE(plain == Turns{"", ""});
    run("branch.create", Value::object({{"name", "agent/test/words"}}));
    run("midi.edit", say(item, "cry", {0}));
    const auto firstEdit = turns(item);
    run("midi.edit", say(item, "mm", {1}));
    const auto edited = turns(item);
    CHECK(edited == Turns{"Air 0.5, Lip 0.6", "Lip 0.25"});
    run("branch.switch", Value::object({{"name", "main"}}));
    CHECK(turns(item) == plain);
    run("track.set", Value::object({{"track", made["track"]}, {"mute", true}}));

    run("project.save", Value::object({{"path", "words.json"}}));
    const auto saved = requireValue(readTextFile(root.path / "words.json"));
    CHECK(saved.find("set_turns") != std::string::npos);
    run("project.open", Value::object({{"path", "words.json"}}));
    REQUIRE(fs::remove(library(made["fx"]) / "voice.lua"));
    refuses(item, "music.instrument");

    auto merged = run("branch.merge", Value::object({{"from", "agent/test/words"}}));
    CHECK_FALSE(merged["fast_forward"].asBool());
    CHECK(turns(item) == edited);
    run("history.undo");
    CHECK(turns(item) == firstEdit);
    run("history.undo");
    CHECK(turns(item) == plain);
    run("history.redo");
    CHECK(turns(item) == firstEdit);
    run("history.redo");
    CHECK(turns(item) == edited);
    // Plain knob edits still need no words.
    const auto restored = run("midi.notes", ask(item));
    const auto& note = restored.find("notes")->at(1);
    const auto knob = *note.find("turns")->at(0).find("knob");
    run("midi.edit",
        Value::object(
            {{"item", item},
             {"ops",
              json::Array{Value::object(
                  {{"op", "turn"}, {"notes", json::Array{1}}, {"knob", knob}, {"amount", 0}})}}}));
    CHECK(turns(item) == Turns{"Air 0.5, Lip 0.6", ""});
}

TEST_CASE_FIXTURE(WordRig, "midi words: a changed voice.lua cannot speak for its instrument") {
    if (!fs::exists(kPlayer)) return;
    auto made = make(kPane, "Pane");
    const auto item = made["item"];
    auto before = words(item);
    const auto path = library(made["fx"]) / "voice.lua";
    auto text = requireValue(readTextFile(path));
    const auto at = text.find("cry");
    REQUIRE(at != std::string::npos);
    // The same controls and signal, with one word renamed.
    text.replace(at, 3, "cri");
    REQUIRE(writeFileAtomic(path, text));
    refuses(item, "music.instrument");
    CHECK(turns(item) == Turns{"", ""});
    text.replace(at, 3, "cry");
    REQUIRE(writeFileAtomic(path, text));
    CHECK(words(item) == before);
}

TEST_CASE_FIXTURE(WordRig, "midi words: each layer keeps its own meaning for one name") {
    if (!fs::exists(kPlayer)) return;
    auto pane = make(kPane, "Pane");
    auto glass = make(kGlass, "Glass");
    CHECK_FALSE(pane["plugin"] == glass["plugin"]);  // the words alone tell them apart
    const auto item = pane["item"];
    const auto layer = run(
        "fx.add",
        Value::object({{"track", pane["track"]}, {"index", 1}, {"plugin", glass["plugin"]}}))["fx"];
    const auto paneFx = pane["fx"].asString(), glassFx = layer.asString();

    auto notes = run("midi.notes", Value::object({{"item", item}, {"knobs", true}}));
    CHECK(notes["turn_fx"] == paneFx);
    auto& players = notes["turn_players"].asArray();
    REQUIRE(players.size() == 2);
    CHECK(players[0]["fx"] == paneFx);
    CHECK(players[1]["fx"] == glassFx);
    CHECK(players[0]["name"].asString().find("Pane") != std::string::npos);
    CHECK(players[1]["name"].asString().find("Glass") != std::string::npos);

    auto first = words(item);
    CHECK(first == words(item, paneFx));
    CHECK(first["fx"] == paneFx);
    CHECK(first["instrument"] == "Pane");
    CHECK(first["words"]["mm"].asArray().at(0)["amount"] == .25);
    auto second = words(item, glassFx);
    CHECK(second["fx"] == glassFx);
    CHECK(second["instrument"] == "Glass");
    CHECK(second["words"]["mm"].asArray().at(0)["amount"] == -.1);
    CHECK(second["knobs"] == first["knobs"]);

    run("midi.edit", say(item, "mm", {0}, glassFx));
    run("midi.edit", say(item, "mm", {1}));
    CHECK(turns(item) == Turns{"Lip -0.1", "Lip 0.25"});
    // Glass's cry clears Lip, the other knob of its vocabulary.
    run("midi.edit", say(item, "cry", {0, 1}, glassFx));
    CHECK(turns(item) == Turns{"Air 0.3", "Air 0.3"});

    SUBCASE("a disabled layer still owns the first word") {
        run("plugin.override", Value::object({{"plugin", pane["plugin"]}, {"mode", "disable"}}));
        notes = run("midi.notes", Value::object({{"item", item}, {"knobs", true}}));
        CHECK(notes["turn_fx"] == paneFx);
        REQUIRE(notes["turn_players"].size() == 2);
        CHECK(notes["turn_players"].at(0).find("unavailable"));
        refuses(item, "plugin.disabled");
        refuses(item, "plugin.disabled", paneFx);
        CHECK(words(item, glassFx) == second);
        run("midi.edit", say(item, "mm", {0}, glassFx));
        CHECK(turns(item) == Turns{"Lip -0.1", "Air 0.3"});
    }
    SUBCASE("a frozen player cannot be mistaken for a plain channel") {
        run("track.freeze", Value::object({{"track", pane["track"]}}));
        refuses(item, "track.frozen");
        refuses(item, "track.frozen", glassFx);
        run("track.unfreeze", Value::object({{"track", pane["track"]}}));
        CHECK(words(item) == first);
    }
    SUBCASE("a bypassed layer leaves the next player") {
        run("fx.set", Value::object({{"fx", paneFx}, {"bypass", true}}));
        notes = run("midi.notes", Value::object({{"item", item}, {"knobs", true}}));
        CHECK(notes["turn_fx"] == glassFx);
        CHECK(notes["turn_players"].size() == 1);
        CHECK(words(item) == second);
        refuses(item, "midi.word", paneFx);
    }
    SUBCASE("a bypassed layer that its envelope plays has its words") {
        run("fx.set", Value::object({{"fx", paneFx}, {"bypass", true}}));
        const auto lane = run("env.add", Value::object({{"fx", paneFx},
                                                        {"param", "host.bypass"},
                                                        {"points", j(R"([{"beat":0,"value":true},
                                                                         {"beat":1,"value":false}])")}}));
        CHECK(words(item) == first);
        CHECK(words(item, paneFx) == first);
        notes = run("midi.notes", Value::object({{"item", item}, {"knobs", true}}));
        CHECK(notes["turn_players"].size() == 2);
        run("midi.edit", say(item, "mm", {0}));
        CHECK(turns(item) == Turns{"Lip 0.25", "Air 0.3"});
        // Switched off, the lane leaves it bypassed.
        run("env.set", Value::object({{"env", *lane.find("env")}, {"active", false}}));
        CHECK(words(item) == second);
    }
    SUBCASE("the take's instrument plays alone") {
        auto own =
            run("fx.add", Value::object({{"take", pane["take"]}, {"plugin", glass["plugin"]}}));
        const auto ownFx = own["fx"].asString();
        notes = run("midi.notes", Value::object({{"item", item}, {"knobs", true}}));
        CHECK(notes["turn_fx"] == ownFx);
        REQUIRE(notes["turn_players"].size() == 1);
        auto taken = words(item);
        CHECK(taken["fx"] == ownFx);
        CHECK(taken["instrument"] == "Glass");
        CHECK(taken["words"] == second["words"]);
        refuses(item, "midi.word", paneFx);
        refuses(item, "midi.word", glassFx);
        run("midi.edit", say(item, "mm", {0}));
        CHECK(turns(item) == Turns{"Lip -0.1", "Air 0.3"});
    }
}

TEST_CASE("midi words: a new studio cannot silently change the default layer") {
    if (!fs::exists(kPlayer)) return;
    engine_fixture::ProcessTempDir dest("supple-word-studio-", true);
    Value pane;
    std::string layer;
    {
        WordRig donor;
        pane = donor.make(kPane, "Pane");
        SUBCASE("without any other player") {}
        SUBCASE("with a second player that also knows mm") {
            auto glass = donor.make(kGlass, "Glass");
            layer = donor
                        .run("fx.add", Value::object({{"track", pane["track"]},
                                                      {"index", 1},
                                                      {"plugin", glass["plugin"]}}))["fx"]
                        .asString();
            const auto from = donor.library(glass["fx"]);
            fs::create_directories(dest.path / "scripts");
            fs::copy(from, dest.path / "scripts" / from.filename(), fs::copy_options::recursive);
        }
        donor.run("project.save", Value::object({{"path", "words.json"}}));
        fs::copy_file(donor.root.path / "words.json", dest.path / "words.json");
    }
    const auto item = pane["item"];
    auto studio = makeApp(dest.path, true);
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher receiver{registry, *studio};
    REQUIRE(receiver.execute({"project.open", Value::object({{"path", "words.json"}}), kTest}));
    auto notes = requireValue(
        receiver.execute({"midi.notes", Value::object({{"item", item}, {"knobs", true}}), kTest}));
    CHECK(notes["turn_fx"] == pane["fx"]);
    REQUIRE(notes["turn_players"].size() == (layer.empty() ? 1 : 2));
    CHECK(notes["turn_players"].at(0).find("unavailable"));
    const auto version = studio->head().version;
    for (const auto& fx : {std::string{}, pane["fx"].asString()}) {
        auto read = receiver.execute({"midi.words", WordRig::ask(item, fx), kTest});
        REQUIRE_FALSE(read);
        CHECK(read.error().code == "music.instrument");
        auto write = receiver.execute({"midi.edit", WordRig::say(item, "mm", {0}, fx), kTest});
        REQUIRE_FALSE(write);
        CHECK(write.error().code == "music.instrument");
    }
    CHECK(studio->head().version == version);
    if (!layer.empty()) {
        auto read =
            requireValue(receiver.execute({"midi.words", WordRig::ask(item, layer), kTest}));
        CHECK(read["instrument"] == "Glass");
        CHECK(read["words"]["mm"].asArray().at(0)["amount"] == -.1);
    }
}

TEST_CASE_FIXTURE(WordRig, "midi words: the name of a knob is never a sampler declaration") {
    if (!fs::exists(kPlayer)) return;
    auto made = make(R"lua(
local x = knob("    AudioFile material = audioFile(",.5,0,1)
local v = instrument("Trap",sine(pitch)*x*adsr(.002,0,1,.02),
                     {words={loud={["    AudioFile material = audioFile("]=.3}}})
play(v,0,69,1)
)lua",
                     "Trap");
    auto vocab = words(made["item"]);
    CHECK(vocab["words"]["loud"].asArray().at(0)["amount"] == .3);
}

TEST_CASE_FIXTURE(WordRig, "midi words: a pooled launcher clip shares the item's words and notes") {
    if (!fs::exists(kPlayer)) return;
    auto made = make(kPane, "Pane");
    const auto item = made["item"];
    run("scene.add", Value::object({{"name", "Verse"}}));
    const auto clip = run("clip.add", Value::object({{"track", made["track"]},
                                                     {"scene", "sc_1"},
                                                     {"item", item},
                                                     {"pooled", true}}))["clip"];
    auto notes = run("midi.notes", Value::object({{"item", clip}, {"knobs", true}}));
    CHECK(notes["turn_fx"] == made["fx"]);
    CHECK(notes["turn_players"].size() == 1);
    auto vocabulary = words(clip);
    CHECK(vocabulary == words(item));

    run("midi.edit", say(clip, "cry", {0}));
    const auto spoken = run("midi.notes", ask(item))["notes"];
    CHECK(turns(item) == Turns{"Air 0.5, Lip 0.6", ""});
    CHECK(run("midi.notes", ask(clip))["notes"] == spoken);
    run("history.undo");
    CHECK(turns(clip) == Turns{"", ""});
    // The word is exactly its literal settings, from either owner.
    run("midi.edit",
        Value::object(
            {{"item", item},
             {"ops", json::Array{Value::object({{"op", "set_turns"},
                                                {"notes", json::Array{0}},
                                                {"settings", vocabulary["words"]["cry"]}})}}}));
    CHECK(run("midi.notes", ask(clip))["notes"] == spoken);
}

TEST_CASE_FIXTURE(WordRig,
                  "midi words: a sampler's words ignore its settings, route and recording") {
    if (!fs::exists(kPlayer)) return;
    auto sound = run("music.write",
                     Value::object({{"source", "emit(sine(333),0,1,.3) emit(sine(555),1,1,.7)"},
                                    {"length", 2},
                                    {"new_track", true}}));
    run("track.set", Value::object({{"track", sound["track"]}, {"mute", true}}));
    run("item.split", Value::object({{"item", sound["item"]}, {"at", 1}}));
    const std::string source = R"lua(
local start = knob("Material", 0, 0, .4)
local lift = knob("Lift", .5, 0, 1)
local at = start + t*pitch/440
-- A probe played on a silent stand-in would divide by zero.
local relative = (sample(at, 1)*.5 + sample(at, 2)*.5) / abs(sample(.012))
local k = instrument("Flywheel", relative*lift,
                     {words={late={Material=.2}, soft={Lift=-.25}}})
play(k,0,69,1,.5)
play(k,1,72,1,.5)
)lua";
    auto made = make(source, "Flywheel", Value::object({{"input", "it_2"}}));
    const auto item = made["item"];
    auto before = words(item);
    CHECK(before["instrument"] == "Flywheel");
    CHECK(before["words"]["late"].asArray().at(0)["amount"] == .2);
    CHECK(before["words"]["soft"].asArray().at(0)["amount"] == -.25);

    const auto lift = knobKey(before, "Lift");
    const auto material = knobKey(before, "Material");
    run("fx.patch.merge",
        Value::object({{"fx", made["fx"]},
                       {"patch", Value::object({{"params", Value::object({{material, .3}})}})}}));
    auto route = Value::object({{"velocity>" + lift, Value::object({{"amount", .4}})}});
    run("fx.patch.merge",
        Value::object({{"fx", made["fx"]}, {"patch", Value::object({{"routes", route}})}}));
    CHECK(words(item) == before);

    // Words never open the recording, even one that no longer decodes.
    std::vector<fs::path> recordings;
    for (const auto& entry : fs::directory_iterator(library(made["fx"])))
        if (entry.path().extension() == ".wav") recordings.push_back(entry.path());
    REQUIRE(recordings.size() == 1);
    REQUIRE(writeFileAtomic(recordings[0], "hand edit"));
    CHECK(words(item) == before);
    run("midi.edit", say(item, "late", {0}));
    run("midi.edit", say(item, "soft", {1}));
    CHECK(turns(item) == Turns{"Material 0.2", "Lift -0.25"});
    run("history.undo");
    CHECK(turns(item) == Turns{"Material 0.2", ""});
}

TEST_CASE_FIXTURE(WordRig,
                  "midi words: an unavailable note receiver cannot expose the next vocabulary") {
    if (!fs::exists(kPlayer)) return;
    auto made = make(kPane, "Pane");
    std::string plugin;
    SUBCASE("an instrument") {
        plugin = "com.suppleaudio.test.sine";
        run("track.set", Value::object({{"track", made["track"]}, {"chain_midi", "instrument"}}));
    }
    SUBCASE("a note processor replacing notes on the bus") {
        plugin = "com.suppleaudio.test.note-echo";
    }
    run("fx.add", Value::object({{"track", made["track"]}, {"plugin", plugin}, {"index", 0}}));
    auto owner = made["item"];
    auto names = ask(owner);
    names["knobs"] = true;
    REQUIRE_FALSE(run("midi.notes", names).find("turn_players"));
    REQUIRE(words(owner)["words"].size() == 0);
    run("plugin.override", Value::object({{"plugin", plugin}, {"mode", "disable"}}));
    const auto version = app->head().version;
    auto behind = run("midi.notes", names);
    CHECK_FALSE(behind.find("turn_players"));
    CHECK(behind.find("turn_warning"));
    CHECK(refusal("midi.words", ask(owner)).code == "plugin.disabled");
    CHECK(refusal("midi.words", ask(owner, made["fx"].asString())).code == "plugin.disabled");
    CHECK(refusal("midi.edit", say(owner, "mm", {0})).code == "plugin.disabled");
    CHECK(app->head().version == version);
    run("plugin.override", Value::object({{"plugin", plugin}, {"mode", "normal"}}));
    CHECK(words(owner)["words"].size() == 0);
}

TEST_CASE_FIXTURE(WordRig, "midi words: a voice in a rack says why it offers none") {
    if (!fs::exists(kPlayer)) return;
    // tr_1 holds the phrase, and what plays it depends on the case.
    run("track.add", Value::object({{"name", "Keys"}}));
    run("track.add", Value::object({{"name", "Modular"}}));
    const auto item =
        run("item.add", R"({"track":"tr_1","bar":1,"notation":"1: C4:h E4:h"})")["item"];
    const auto rack = [&](const char* track) {
        run("rack.add", Value::object({{"track", track}}));
        run("music.instrument",
            Value::object(
                {{"source", kPane}, {"target", "rack"}, {"rack", "rk_1"}, {"instrument", "Pane"}}));
    };
    const auto notes = [&](Value extra = Value::object()) {
        auto args = Value::object({{"rack", "rk_1"}, {"type", "notes"}});
        for (const auto& [key, value] : extra.asObject()) args[key] = value;
        return run("module.add", args)["module"];
    };
    auto names = ask(item);
    names["knobs"] = true;
    const auto warned = [&] {
        const auto read = run("midi.notes", names);
        CHECK_FALSE(read.find("turn_players"));
        return read.find("turn_warning") != nullptr;
    };

    SUBCASE("the rack of the phrase's own track") {
        rack("tr_1");
        CHECK_FALSE(warned());  // nothing in the rack hears notes
        const auto module = notes();
        const auto text = run("midi.notes", names)["turn_warning"].asString();
        CHECK(text.find("Pane is in a rack") != std::string::npos);
        CHECK(text.find("Put it on the track") != std::string::npos);
        CHECK(refusal("midi.words", ask(item)).message == text);
        refuses(item, "midi.word");
        run("module.set", Value::object({{"module", module}, {"source", "none"}}));
        CHECK_FALSE(warned());
        CHECK(words(item)["words"].size() == 0);
    }
    SUBCASE("a rack elsewhere that names the track") {
        rack("tr_2");
        notes();
        CHECK_FALSE(warned());
        notes(Value::object({{"source", "tr_1"}}));
        CHECK(warned());
    }
    SUBCASE("a MIDI send into the rack") {
        rack("tr_2");
        const auto module = notes(Value::object({{"source", "none"}}));
        CHECK_FALSE(warned());
        run("route.add",
            Value::object({{"from", "tr_1"}, {"to", module}, {"midi", Value::object()}}));
        CHECK(warned());
    }
    SUBCASE("a voice on the track comes first") {
        rack("tr_1");
        notes();
        REQUIRE(warned());
        const auto plugin = (*app->head().fx.begin()).value->plugin.id;
        run("fx.add", Value::object({{"track", "tr_1"}, {"plugin", plugin}}));
        const auto read = run("midi.notes", names);
        CHECK(read.find("turn_players"));
        CHECK_FALSE(read.find("turn_warning"));
        CHECK(words(item)["words"].size() == 2);
    }
    // An ordinary plug-in in a rack has no words to miss.
    SUBCASE("an ordinary instrument in the rack") {
        run("rack.add", Value::object({{"track", "tr_1"}}));
        run("module.add",
            Value::object({{"rack", "rk_1"}, {"plugin", "com.suppleaudio.test.sine"}}));
        notes();
        CHECK_FALSE(warned());
    }
}

}  // namespace
