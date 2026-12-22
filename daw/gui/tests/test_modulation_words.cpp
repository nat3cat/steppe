// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The GUI's own words for what modulation adds to a command's refusals and
// warnings, and for a rack knob's refusals.
#include <doctest/doctest.h>
#include <algorithm>
#include <fstream>
#include <map>
#include <set>

#include "fx_fixture.h"
#include "rack_controls.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"

using namespace supple;

namespace {

using Fixture = gui::test::FxFixture;
using Words = gui::test::WordsFixture;
using gui::test::ids;

}  // namespace

TEST_CASE("every refusal a rack knob's commands declare or answer has the GUI's words") {
    Words f;
    const std::string text = "the engine's message", hint = "the engine's hint";
    // What their runs answer for the arguments the GUI gives (a module or
    // a lane gone, a type gone, a value, a binding or a lane changed by
    // another client, a frozen channel), beside what the registry declares.
    const std::set<std::string> answered{
        "module.unknown",       "module.unknown", "module.unknown",      "env.unknown",
        "rack.unknown_type",    "rack.param",     "params.out_of_range", "env.value",
        "module.learn_unknown", "env.exists",     "env.param",           "track.frozen"};
    std::size_t walked = 0, declared = 0;
    for (std::string_view name : gui::racks::kKnobCommands) {
        const cmd::CommandInfo* command = f.registry.find(name);
        REQUIRE_MESSAGE(command, std::string(name));
        ++walked;
        std::set<std::string> codes = answered;
        for (const cmd::ErrorSpec& e : command->errors) {
            codes.insert(e.code);
            ++declared;
        }
        for (const std::string& code : codes)
            for (const char* path : {"", "/args/module", "/args/param", "/args/params/macro_1",
                                     "/args/env", "/args/visible", "/args/source"}) {
                INFO(name << " " << code << " at " << path);
                const std::string words =
                    gui::racks::knobRefusalWords(name, Error(code, text, path, hint));
                CHECK_FALSE(words.empty());
                CHECK(words.find(text) == std::string::npos);
                CHECK(words.find(hint) == std::string::npos);
                CHECK(words.find(code) == std::string::npos);  // worded, not the last resort
                for (std::string_view other : gui::racks::kKnobCommands)
                    CHECK(words.find(other) == std::string::npos);
                CHECK(words.find("/args") == std::string::npos);
                CHECK(words.ends_with("."));
            }
    }
    CHECK(walked == 5);
    CHECK(declared >= 1);  // module.set's modulation.cycle (its Notes source)
    // A code with no words of its own (one the GUI's arguments never meet)
    // says what was being done and the code, never the engine's message.
    const std::string last =
        gui::racks::knobRefusalWords("module.set", Error("schema.type", text, "/args", hint));
    CHECK(last == "The knob could not be set (schema.type).");
    CHECK(gui::racks::knobRefusalWords("env.set", Error("made.up", text, "", hint)) ==
          "The knob's lane could not be shown or hidden (made.up).");
}

TEST_CASE("a rack knob's rack.param refusal is worded by the argument it is refused at") {
    Fixture f;
    if (!f.ok) return;
    const std::string rack = f.exec("rack.add", R"({"name":"Lead"})")["rack"].asString();
    const auto add = [&](const char* type) {
        return f
            .exec("module.add", R"({"rack":")" + rack + R"(","type":")" + type + R"("})")["module"]
            .asString();
    };
    const std::string filter = add("filter"), adsr = add("adsr");
    // The engine's own refusal of `args`, worded.
    const auto refused = [&](const char* command, const std::string& args, const std::string& at) {
        auto r = requireError(f.run(command, json::parse(args).value()));
        CHECK(r.code == "rack.param");
        CHECK(r.path.ends_with(at));
        const std::string words = gui::racks::knobRefusalWords(command, r);
        CHECK(words.find(r.message) == std::string::npos);
        return words;
    };
    // A knob the module does not have, and a value or choice key a knob
    // does not take, are refused at the same argument (/params/<key>): one
    // sentence true for both.
    const std::string either =
        "The knob could not be set: the knob does not take that value, or "
        "its module no longer has that knob.";
    CHECK(refused("module.set", R"({"module":")" + filter + R"(","params":{"nope":1}})",
                  "/params/nope") == either);
    CHECK(refused("module.set", R"({"module":")" + adsr + R"(","params":{"mode":"sideways"}})",
                  "/params/mode") == either);
    CHECK(refused("module.set", R"({"module":")" + filter + R"(","params":{"cutoff":"loud"}})",
                  "/params/cutoff") == either);
    // MIDI learn names the knob apart (/param): only a knob it lacks.
    CHECK(refused("module.learn.set",
                  R"({"module":")" + filter +
                      R"(","param":"nope","midi":{"kind":"cc","channel":1,"number":21}})",
                  "/param") ==
          "The knob's MIDI controller could not be set: its module no longer has that knob.");
    // Every knob at once (a type not installed, a plug-in's module) and a
    // plug-in's module for learn, as the engine names them.
    CHECK(gui::racks::knobRefusalWords("module.set", Error("rack.param", "x", "/params")) ==
          "The knob could not be set: its module's type is not installed, or its knobs are a "
          "plug-in's.");
    CHECK(gui::racks::knobRefusalWords("module.learn.set", Error("rack.param", "x", "/module")) ==
          "The knob's MIDI controller could not be set: its knobs are a plug-in's.");
}

TEST_CASE("modulation words: each M5 code a command the GUI runs declares has the GUI's words") {
    // gui.md §2, "Modulation words" (ADR-0096 M5): the registry gives each
    // command's declared codes; every one among modulation.limit,
    // modulation.cycle and item.heal_fx on a command the GUI runs has words
    // keyed on the command and the code, with no engine message, hint, code,
    // command name, path or id. A command that declares one and is in neither
    // list fails here until it is placed in one. The cycle's words are walked
    // by session-model's table of the edits that can close one, row by row.
    Words f;
    // The commands the GUI runs that copy, move or join takes, each with the
    // argument a copy's limit refusal is at (session-model, "the argument
    // that names what a command copies").
    const std::map<std::string, std::string> runs{{"item.paste", "/items"},
                                                  {"item.duplicate", "/item"},
                                                  {"item.split", "/item"},
                                                  {"item.consolidate", "/items"},
                                                  {"item.add", "/clip"},
                                                  {"clip.add", "/item"},
                                                  {"clip.duplicate", "/clip"},
                                                  {"clip.move", ""},
                                                  {"scene.capture", "/region"},
                                                  {"scene.insert", "/scene"},
                                                  {"arrangement.build", "/sequence"},
                                                  {"track.duplicate", "/tracks"},
                                                  {"launch.commit", "/performance"},
                                                  {"item.move", ""},
                                                  {"take.extract", ""},
                                                  {"item.explode-takes", ""},
                                                  {"item.heal", ""},
                                                  {"fx.move", ""},
                                                  {"route.add", ""},
                                                  {"route.set", ""},
                                                  {"track.move", ""},
                                                  {"track.set", ""},
                                                  {"module.add", ""},
                                                  {"module.set", ""},
                                                  {"rack.set", ""},
                                                  {"rack.paste", ""},
                                                  {"rack.preset.load", ""},
                                                  {"track.remove", ""}};
    // Those that declare one and the GUI does not run with routes to copy:
    // take.add {from} only in the --generate demo, the consolidation's commit
    // inside its job (its refusal is the job's, said as item.consolidate's),
    // rack.patch (an agent's: the rack window adds modules one by one), and
    // the route commands, which keep their own words.
    const std::set<std::string> notRun{"take.add", "item.consolidate.commit", "rack.patch",
                                       "modulate", "modulation.add",          "modulation.set"};
    const std::set<std::string> m5{"modulation.limit", "modulation.cycle", "item.heal_fx"};
    const char* text = "engine text tr_3 it_4";
    const char* hint = "a hint for command callers";
    const model::Session s = f.app->head();
    // A command not known here keeps its caller's words for every M5 code (a
    // generic verb worded a send as a take's move).
    for (const char* code : {"modulation.limit", "modulation.cycle", "item.heal_fx"})
        for (const char* other : {"track.add", "route.remove", "item.merge", "clip.remove"}) {
            INFO(other << " " << code);
            CHECK_FALSE(views::modulationRefusalWords(other, Error(code, text, "", hint)));
        }
    std::set<std::string> worded;
    for (const cmd::CommandInfo* command : f.registry.all()) {
        bool declares = false;
        for (const cmd::ErrorSpec& e : command->errors) declares |= m5.contains(e.code);
        if (!declares) continue;
        INFO(command->name);
        const bool runByGui = runs.contains(command->name);
        CHECK((runByGui || notRun.contains(command->name)));
        if (!runByGui) continue;
        for (const cmd::ErrorSpec& e : command->errors) {
            // The cycle by the table's rows, below.
            if (!m5.contains(e.code) || e.code == "modulation.cycle") continue;
            const std::string path =
                e.code == "modulation.limit" ? runs.at(command->name) : "/items";
            INFO(e.code << " at " << path);
            const auto words = views::modulationRefusalWords(
                command->name, Error(e.code, text, "/args" + path, hint));
            REQUIRE(words);
            CHECK_FALSE(words->empty());
            CHECK(words->find("engine text") == std::string::npos);
            CHECK(words->find(hint) == std::string::npos);
            CHECK(words->find("modulation.") == std::string::npos);  // no code or command
            CHECK(words->find(command->name) == std::string::npos);
            CHECK(words->find("/args") == std::string::npos);
            CHECK(words->find("tr_") == std::string::npos);
            CHECK(words->find("it_") == std::string::npos);
            // The remedy names what the GUI offers.
            CHECK(words->find("Remove modulation") != std::string::npos);
            // modulationRefusal puts the words in and takes the hint out.
            const Error said =
                views::modulationRefusal(command->name, Error(e.code, text, "/args" + path, hint));
            CHECK(said.message == *words);
            CHECK(said.hint.empty());
            worded.insert(command->name + " " + e.code);
        }
    }
    // Every copy declares the limit, the join its own.
    for (const char* copy :
         {"item.paste", "item.duplicate", "item.split", "item.consolidate", "item.add", "clip.add",
          "clip.duplicate", "scene.capture", "scene.insert", "arrangement.build", "track.duplicate",
          "launch.commit"})
        CHECK_MESSAGE(worded.contains(std::string(copy) + " modulation.limit"), copy);
    CHECK(worded.contains("item.heal item.heal_fx"));
    // The edits that can close a modulation cycle: session-model's table,
    // which the engine's test holds to its rows in code (detail::kCycleRows)
    // and the registry. Each row's refusal, at its argument, has words, or
    // the row is listed here as one the GUI does not dispatch; so a new row
    // fails until it is one or the other. The route commands' rows keep
    // their own words.
    const std::filesystem::path specs = std::filesystem::path(SUPPLE_GUI_GOLDEN_DIR)
                                            .parent_path()
                                            .parent_path()
                                            .parent_path()
                                            .parent_path() /
                                        "docs" / "specs";
    std::ifstream table(specs / "session-model.md");
    REQUIRE(table);
    const std::map<std::pair<std::string, std::string>, std::string> notDispatched{
        {{"route.set", "/to"},
         "the routing matrix sets a send's tap, polarity, mute, pan and "
         "channels, never its ends"},
        {{"route.set", "/from"}, "as /to"},
        {{"route.set", "/fx"}, "as /to"},
        {{"module.add", "/source"}, "Add module gives no source (the module plays its home)"},
        {{"rack.patch", "/modules"}, "the rack window never patches; it adds modules one by one"}};
    const std::set<std::string> takeMoves{"item.move", "clip.move", "take.extract",
                                          "item.explode-takes"};
    std::map<std::string, std::set<std::string>> argumentsOf, wordsOf;
    std::size_t rows = 0;
    bool inTable = false;
    for (std::string line; std::getline(table, line);) {
        if (line.starts_with("| Edge | Command | Argument | Refused at | Hint |")) {
            inTable = true;
            continue;
        }
        if (!inTable || line.starts_with("|---")) continue;
        if (!line.starts_with("| ")) break;  // the table's end
        std::vector<std::string> cells;
        for (std::size_t at = 1, bar; (bar = line.find('|', at)) != std::string::npos;
             at = bar + 1) {
            std::string cell = line.substr(at, bar - at);
            std::erase(cell, '`');
            while (!cell.empty() && cell.front() == ' ') cell.erase(cell.begin());
            while (!cell.empty() && cell.back() == ' ') cell.pop_back();
            cells.push_back(cell);
        }
        REQUIRE(cells.size() >= 5);
        const std::string& command = cells[1];
        const std::string& at = cells[3];
        ++rows;
        INFO("cycle row " << command << " at " << at);
        if (command == "modulate" || command.starts_with("modulation.")) continue;
        const auto words = views::modulationRefusalWords(
            command, Error("modulation.cycle", text, "/args" + at, hint));
        CHECK((words || notDispatched.contains({command, at})));
        if (!words) continue;
        CHECK(words->find("loop") != std::string::npos);
        CHECK(words->find("engine text") == std::string::npos);
        CHECK(words->find(hint) == std::string::npos);
        CHECK(words->find("modulation.") == std::string::npos);
        CHECK(words->find(command) == std::string::npos);
        CHECK(words->find("tr_") == std::string::npos);
        CHECK(words->find("Remove modulation") != std::string::npos);
        // A take is named only where a take moves.
        CHECK((takeMoves.contains(command) || words->find("take") == std::string::npos));
        argumentsOf[command].insert(at);
        wordsOf[command].insert(*words);
    }
    CHECK(rows >= 29);
    // Each argument of a command reads apart (track.set's parent send is not
    // its rack's Out; route.add's send is not its key route).
    for (const auto& [command, arguments] : argumentsOf) {
        INFO(command);
        CHECK(wordsOf[command].size() == arguments.size());
    }
    // The lists against the GUI's sources: a file that names a declaring
    // command runs it through the words (UiCommands puts them in; a file that
    // executes on a dispatcher itself includes modulation_words.h) or is listed
    // here with the path it runs it by; a command listed as not run is named
    // only where that holds. What this cannot see: a call through a variable
    // command name, or a listed file whose words skip one of its call sites.
    const std::filesystem::path gui =
        std::filesystem::path(SUPPLE_GUI_GOLDEN_DIR).parent_path().parent_path();
    const std::map<std::string, std::string> through{
        {"item_gestures.cpp", "ItemGestures::run (main's runner)"},
        {"item_edits.cpp", "ItemGestures::run"},
        {"item_menus.cpp", "ItemGestures::run"},
        {"drag_items.cpp", "ItemGestures::run and ArrangeView::runLauncher"},
        {"drag_comp.cpp", "ItemGestures::run"},
        {"launcher.cpp", "ArrangeView::runLauncher"},
        {"launcher_header.cpp", "ArrangeView::runLauncher"},
        {"launcher_menus.cpp", "ArrangeView::runLauncher"},
        {"lay_out_dialog.cpp", "ArrangeView::runLauncher"},
        {"follow_words.cpp", "none: it words what they did to clips that follow"},
        {"generate.cpp", "the --generate demo, whose project has no routes"},
        {"file_actions.cpp", "item.add of a media file, which copies no route"},
        {"render_dialog.cpp", "item.add of a rendered file, which copies no route"},
        {"tcp.cpp", "Shell::commit (a reorder) and the shell's addSend refusal"},
        {"rack_device.cpp", "its exec hook, which the FX window words (racks::knobRefusalWords)"},
        {"rack_menus.cpp", "RackWindow::exec"},
        {"rack_controls.h", "racks::kKnobCommands, which racks::knobRefusalWords words (its .cpp)"},
    };
    // Where a command listed as not run may be named.
    const std::map<std::string, std::set<std::string>> notRunAt{
        {"take.add", {"generate.cpp"}}, {"item.consolidate.commit", {}}, {"rack.patch", {}}};
    std::size_t scanned = 0;
    for (const char* dir : {"app", "views/src"})
        for (const auto& entry : std::filesystem::directory_iterator(gui / dir)) {
            const std::string file = entry.path().filename().string();
            if (!file.ends_with(".cpp") && !file.ends_with(".h")) continue;
            if (file == "modulation_words.cpp") continue;  // the words, by command name
            std::ifstream in(entry.path());
            const std::string source((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>());
            ++scanned;
            auto has = [&](std::string_view text) {
                return source.find(text) != std::string::npos;
            };
            const bool own = has("dispatcher_.execute(") || has("dispatcher().execute(") ||
                             has("dispatcher.execute(");
            const bool words =
                has("supple/views/modulation_words.h") ||
                (!own && (has("commands_.") || has("commands.") || has("commands().")));
            for (const auto& [name, path] : runs) {
                // track.set raises modulation.cycle only for its parent_send
                // and record_rack, which the next check follows; its other
                // fields are many.
                if (name == "track.set") continue;
                if (source.find("\"" + name + "\"") == std::string::npos) continue;
                INFO(file << " names " << name);
                CHECK((words || through.contains(file)));
            }
            for (const char* field : {"parent_send", "record_rack"})
                if (source.find("[\"" + std::string(field) + "\"] =") != std::string::npos) {
                    INFO(file << " sets track.set's " << field);
                    CHECK(words);
                }
            for (const auto& [name, at] : notRunAt)
                if (source.find("\"" + name + "\"") != std::string::npos) {
                    INFO(file << " names " << name << ", listed as not run");
                    CHECK(at.contains(file));
                }
        }
    CHECK(scanned > 50);
    // Any other code keeps its caller's words; so do the route commands.
    CHECK_FALSE(views::modulationRefusalWords("item.paste", Error("item.locked", text, "/args")));
    CHECK_FALSE(
        views::modulationRefusalWords("modulate", Error("modulation.cycle", text, "/args/target")));
    CHECK(views::modulationRefusal("item.paste", Error("item.locked", text, "/args", hint)).hint ==
          hint);
}

TEST_CASE("modulation words: the warnings say which route and why, from the model") {
    // gui.md §2 (ADR-0096 M5): warnings have no registry; session-model
    // lists modulation.not_copied, modulation.stacked and
    // modulation.removed. The first and the last have words at their path
    // (stacked is a route command's, which keep their own words), and the note says the first in
    // full and counts the rest.
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id keys = f.addTrack("Keys");
    auto added = requireValue(f.run(
        "item.add", f.args({{"track", keys.str()}, {"bar", 1}, {"notation", "voice v; 1: E4:w"}})));
    const std::string item = added["item"].asString();
    const model::Id take = *f.app->head().items.find(*model::Id::parse(item))->activeTake;
    auto made = requireValue(
        f.run("fx.add", f.args({{"take", take.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    const std::string key = f.modulatableParam(fx);
    if (key.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    auto target = json::Value::object({{"fx", fx.str()}, {"param", key}});
    auto routed = requireValue(f.run("modulate", f.args({{"target", target}, {"source", "lfo"}})));
    const std::string route = routed["modulation"].asString();
    const model::Session s = f.app->head();
    // The take's plug-in is named by its item, and so is the route.
    CHECK(views::objectName(s, fx) ==
          "Hickory on " + views::objectName(s, *model::Id::parse(item)));
    const auto plain = [](const std::string& words) {
        CHECK(words.find("tr_") == std::string::npos);
        CHECK(words.find("it_") == std::string::npos);
        CHECK(words.find("fx_") == std::string::npos);
        CHECK(words.find("mr_") == std::string::npos);
        CHECK(words.find("md_") == std::string::npos);
        CHECK(words.find("modulation.") == std::string::npos);
        CHECK(words.find("/modulations") == std::string::npos);
    };
    // The cause is the warning's reason, never read from the model: the
    // route here, with its rack, reads as each reason says.
    const std::string at = "/modulations/" + route;
    const std::map<std::string, std::string> notCopied{
        {"cycle", "would loop"},
        {"source", "its rack is not where the copy is"},
        {"limit", "the project holds the most routes it can (4096)"},
        {"", "was not copied. Modulate the copy again"},
        {"later_cause", "was not copied. Modulate the copy again"}};
    for (const auto& [reason, says] : notCopied) {
        INFO("not_copied, reason " << reason);
        const auto words = views::modulationWarningWords(s, "modulation.not_copied", at, reason);
        REQUIRE(words);
        CHECK(words->starts_with("The modulation of the "));
        CHECK(words->find("Hickory on ") != std::string::npos);
        CHECK(words->find(says) != std::string::npos);
        plain(*words);
    }
    // A route `s` does not hold (a retained version's) is "A modulation".
    const auto gone =
        views::modulationWarningWords(s, "modulation.not_copied", "/modulations/mr_999", "source");
    REQUIRE(gone);
    CHECK(gone->starts_with("A modulation was not copied: its rack is not where"));
    plain(*gone);
    const std::map<std::string, std::string> removedSays{
        {"source_removed", "A modulation route went with it."},
        {"target_removed", "A modulation route went with it."},
        {"", "A modulation route went with it."},
        {"source_unfit",
         "A modulation route was removed: its rack's output can no longer "
         "modulate."},
        {"target_unfit",
         "A modulation route was removed: what it modulated can no longer "
         "be modulated (a send turned MIDI, for instance)."}};
    for (const auto& [reason, says] : removedSays) {
        INFO("removed, reason " << reason);
        const auto removed =
            views::modulationWarningWords(s, "modulation.removed", "/modulations/mr_998", reason);
        REQUIRE(removed);
        CHECK(*removed == says);
        plain(*removed);
    }
    CHECK_FALSE(views::modulationWarningWords(s, "modulation.stacked", "/target"));
    CHECK_FALSE(views::modulationWarningWords(s, "take.comp_short", "/spans/0"));
    // The note: the first not copied in full, then the count; the removed
    // counted; another command's warnings left to it.
    json::Value result = json::Value::object(), warnings = json::Value::array();
    auto warn = [&](const char* code, const std::string& path, const char* reason = "") {
        auto w = json::Value::object({{"code", code}, {"message", "engine text"}, {"path", path}});
        if (*reason) w["reason"] = reason;
        warnings.push_back(std::move(w));
    };
    CHECK(views::modulationNote(s, result).empty());
    warn("take.comp_short", "/spans/0");
    result["warnings"] = warnings;
    CHECK(views::modulationNote(s, result).empty());
    for (int i = 0; i < 3; ++i) warn("modulation.not_copied", "/modulations/" + route, "cycle");
    warn("modulation.removed", "/modulations/mr_998");
    warn("modulation.removed", "/modulations/mr_997");
    result["warnings"] = warnings;
    const std::string note = views::modulationNote(s, result);
    CHECK(note.starts_with(*views::modulationWarningWords(s, "modulation.not_copied",
                                                          "/modulations/" + route, "cycle")));
    CHECK(note.find("would loop") != std::string::npos);  // the note reads the reason
    CHECK(note.find("And 2 more modulations were not copied.") != std::string::npos);
    CHECK(note.find("2 modulation routes went with it.") != std::string::npos);
    CHECK(note.find("engine text") == std::string::npos);
    plain(note);
}

TEST_CASE("modulation words: a delete that takes routes with it names them in a note") {
    // gui.md §2, "Modulation words" (ADR-0096): a delete whose object a
    // route reaches removes the route with it (modulation.removed); the
    // note names the route from the session before the delete, at each
    // delete path: here the FX window's Remove and Item: remove selected.
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id keys = f.addTrack("Keys");
    auto modulate = [&](model::Id fx, const std::string& key) {
        auto target = json::Value::object({{"fx", fx.str()}, {"param", key}});
        auto routed =
            requireValue(f.run("modulate", f.args({{"target", target}, {"source", "lfo"}})));
        return *model::Id::parse(routed["modulation"].asString());
    };
    // A track's plug-in, removed from the FX window.
    auto made = requireValue(
        f.run("fx.add", f.args({{"track", keys.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    const std::string key = f.modulatableParam(fx);
    if (key.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    const model::Id route = modulate(fx, key);
    const std::string named = views::objectName(f.app->head(), route);
    REQUIRE(f.fx->open(keys));
    f.frame();
    REQUIRE(f.click("fx.remove." + fx.str()));
    f.frame();
    CHECK_FALSE(f.app->head().fx.find(fx));
    CHECK_FALSE(f.app->head().modulations.find(route));
    std::string first = named;
    first[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(first[0])));
    CHECK(f.fxStatus() == first + " went with it.");
    CHECK(f.fxStatus().find("mr_") == std::string::npos);
    CHECK(f.fxStatus().find("fx_") == std::string::npos);
    // An item whose take's plug-in two routes reach, removed by the action.
    auto added = requireValue(f.run(
        "item.add", f.args({{"track", keys.str()}, {"bar", 1}, {"notation", "voice v; 1: E4:w"}})));
    const std::string item = added["item"].asString();
    const model::Id take = *f.app->head().items.find(*model::Id::parse(item))->activeTake;
    auto onTake = requireValue(
        f.run("fx.add", f.args({{"take", take.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id takeFx = *model::Id::parse(onTake["fx"].asString());
    (void)modulate(takeFx, key);
    (void)modulate(takeFx, key);  // stacked: a second route
    std::vector<std::string> notes;
    f.notices.onSay = [&](const std::string& note) { notes.push_back(note); };
    f.selection.selectItems(ids({item}));
    REQUIRE(f.actions->run("item.remove:selected"));
    CHECK(f.app->head().modulations.size() == 0);
    REQUIRE_FALSE(notes.empty());
    CHECK(notes.back() == "2 modulation routes went with it.");
    // A track whose plug-in a route reaches, removed by Track: delete
    // selected (a builtin action: its steps' warnings, collected).
    const model::Id pad = f.addTrack("Pad");
    auto onPad = requireValue(
        f.run("fx.add", f.args({{"track", pad.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id padFx = *model::Id::parse(onPad["fx"].asString());
    const model::Id padRoute = modulate(padFx, key);
    std::string padNamed = views::objectName(f.app->head(), padRoute);
    padNamed[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(padNamed[0])));
    notes.clear();
    f.selection.selectTracks(ids({pad.str()}));
    REQUIRE(f.actions->run("track.remove:selected"));
    CHECK_FALSE(f.app->head().tracks.find(pad));
    REQUIRE_FALSE(notes.empty());
    CHECK(notes.back() == padNamed + " went with it.");
    // The words: a route the session still holds is named, else said plainly.
    const model::Session now = f.app->head();
    CHECK(
        *views::modulationWarningWords(now, "modulation.removed", "/modulations/" + route.str()) ==
        "A modulation route went with it.");
}

TEST_CASE("names: a copy of a named take reads apart from the original") {
    // gui.md §4.1: take.add {from} keeps the take's name, so a name two takes
    // of one item share adds each one's place, wherever a take is named: its
    // plug-in's name, the take FX lane's note, the label.
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id keys = f.addTrack("Keys");
    auto added = requireValue(f.run(
        "item.add", f.args({{"track", keys.str()}, {"bar", 1}, {"notation", "voice v; 1: E4:w"}})));
    const model::Id item = *model::Id::parse(added["item"].asString());
    const model::Id take = *f.app->head().items.find(item)->activeTake;
    auto made = requireValue(
        f.run("fx.add", f.args({{"take", take.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    const std::string key = f.modulatableParam(fx);
    if (key.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    json::Value points = json::Value::array(), point = json::Value::object();
    point["beat"] = 0.0;
    point["value"] = 0.5;
    points.push_back(point);
    REQUIRE(f.run("env.add", f.args({{"fx", fx.str()}, {"param", key}, {"points", points}})));
    REQUIRE(f.run("take.set", f.args({{"take", take.str()}, {"name", "Stabs"}})));
    // Alone, the name is the name.
    CHECK(views::takeLabel(f.app->head(), take) == "Stabs");
    REQUIRE(f.run("take.add", f.args({{"item", item.str()}, {"from", take.str()}})));
    const model::Session s = f.app->head();
    const model::Item& it = *s.items.find(item);
    REQUIRE(it.takes.size() == 2);
    const model::Id copy = it.takes[1];
    CHECK(s.takes.find(copy)->name == "Stabs");
    CHECK(views::takeLabel(s, take) == "Stabs, take 1");
    CHECK(views::takeLabel(s, copy) == "Stabs, take 2");
    CHECK(views::objectName(s, copy) == "Stabs, take 2");
    const model::Id copyFx = s.takes.find(copy)->chain.front();
    CHECK(views::objectName(s, fx) != views::objectName(s, copyFx));
    CHECK(views::objectName(s, fx).starts_with("Hickory on Stabs, take 1 of "));
    CHECK(views::objectName(s, copyFx).starts_with("Hickory on Stabs, take 2 of "));
    std::vector<std::string> notes;
    for (const auto& e : s.envelopes)
        if (e.value->target.param == key && e.value->target.object.kind == model::Kind::Fx)
            notes.push_back(views::laneTitle(*e.value, s).note);
    std::sort(notes.begin(), notes.end());
    CHECK(notes == std::vector<std::string>{"(take: Stabs, take 1)", "(take: Stabs, take 2)"});
}

TEST_CASE("modulation words: a built-in action's own words stand on the action path") {
    // A built-in action (Track: duplicate selected) words its refusal with the
    // verb of what it ran: it must not be worded again without a command
    // ("The copy would…").
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& message) { said.push_back(message); };
    const std::string own =
        "Duplicating the track would make more than 4096 modulation routes, the most a "
        "project holds.";
    actions::Action builtin;
    builtin.id = "test.duplicate";
    builtin.name = "Test: duplicate";
    builtin.builtin = [own](const actions::Context&) -> Result<json::Value> {
        return Error("modulation.limit", own, "/args/tracks");
    };
    f.actions->registry().add(builtin);
    CHECK(requireError(f.actions->tryRun("test.duplicate")).message == own);
    CHECK_FALSE(f.actions->run("test.duplicate"));
    REQUIRE(said.size() == 1);
    CHECK(said.back() == "Test: duplicate: " + own);
    CHECK(said.back().find("The copy") == std::string::npos);
}

TEST_CASE(
    "modulation words: a plug-in moved where its rack hears it is refused in the GUI's words") {
    // gui.md §2: fx.move of a modulated track plug-in onto a track its rack
    // hears is refused (modulation.cycle); the GUI says it as a plug-in's move,
    // not a take's.
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id keys = f.addTrack("Keys");
    const model::Id drums = f.addTrack("Drums");
    auto made = requireValue(
        f.run("fx.add", f.args({{"track", keys.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    const std::string key = f.modulatableParam(fx);
    if (key.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    auto target = json::Value::object({{"fx", fx.str()}, {"param", key}});
    REQUIRE(f.run("modulate",
                  f.args({{"target", target}, {"source", "follower"}, {"from", drums.str()}})));
    const auto version = f.app->head().version;
    auto moved = requireError(
        f.run("fx.move", f.args({{"fx", fx.str()}, {"track", drums.str()}, {"index", 0}})));
    CHECK(moved.code == "modulation.cycle");
    CHECK(f.app->head().version == version);
    const Error said = views::modulationRefusal("fx.move", moved);
    INFO(said.message);
    CHECK(said.message.starts_with("Moving the plug-in there would loop its modulation"));
    CHECK(said.message.find("take") == std::string::npos);
    CHECK(said.message.find("fx_") == std::string::npos);
    CHECK(said.hint.empty());
}

TEST_CASE("modulation words: a send or a track move that would loop says so as itself") {
    // route.add and track.move answer modulation.cycle when the edit closes a
    // loop; the GUI says it as a send's or a track's move, never a take's (the
    // mixer, the routing matrix and the track panel run them). From the
    // engine's real refusals.
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id keys = f.addTrack("Keys");
    auto buss = requireValue(f.run("track.add", f.args({{"name", "Listened"}, {"type", "buss"}})));
    const std::string listened = buss["track"].asString();
    auto made = requireValue(
        f.run("fx.add", f.args({{"track", keys.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    const std::string key = f.modulatableParam(fx);
    if (key.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    auto target = json::Value::object({{"fx", fx.str()}, {"param", key}});
    REQUIRE(f.run("modulate",
                  f.args({{"target", target}, {"source", "follower"}, {"from", listened}})));
    struct Edit {
        json::Value args;
        std::string at, says;
    };
    const std::map<std::string, Edit> edits{
        {"route.add",
         {f.args({{"from", keys.str()}, {"to", listened}}), "/to", "The send would loop"}},
        {"track.move",
         {f.args({{"track", keys.str()}, {"parent", listened}}), "/parent",
          "Moving the track there would loop"}}};
    for (const auto& [command, edit] : edits) {
        INFO(command);
        auto r = requireError(f.run(command.c_str(), edit.args));
        CHECK(r.code == "modulation.cycle");
        CHECK(r.path.ends_with(edit.at));  // declared, at its argument
        const Error said = views::modulationRefusal(command, r);
        INFO(said.message);
        CHECK(said.message.starts_with(edit.says));
        CHECK(said.message.find("take") == std::string::npos);
        CHECK(said.message.find("mr_") == std::string::npos);
        CHECK(said.message.find("tr_") == std::string::npos);
    }
}

TEST_CASE("modulation words: a bound action's refusal is worded by its command") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id keys = f.addTrack("Keys");
    const model::Id drums = f.addTrack("Drums");
    auto added = requireValue(f.run(
        "item.add", f.args({{"track", keys.str()}, {"bar", 1}, {"notation", "voice v; 1: E4:w"}})));
    const std::string item = added["item"].asString();
    const model::Id take = *f.app->head().items.find(*model::Id::parse(item))->activeTake;
    auto made = requireValue(
        f.run("fx.add", f.args({{"take", take.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    const std::string key = f.modulatableParam(fx);
    if (key.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    auto target = json::Value::object({{"fx", fx.str()}, {"param", key}});
    REQUIRE(f.run("modulate",
                  f.args({{"target", target}, {"source", "follower"}, {"from", drums.str()}})));
    actions::Action move;  // a bound move with its track given, as a keymap binds one
    move.id = "test.move_to_drums";
    move.name = "Item: move to Drums";
    move.command = "item.move";
    move.args = json::Value::object();
    move.args["item"] = "$selection.item";
    move.args["track"] = drums.str();
    f.actions->registry().add(move);
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& message) { said.push_back(message); };
    const std::string words = "Moving the item there would loop its modulation";
    f.selection.selectItems(ids({item}));
    const auto version = f.app->head().version;
    auto r = requireError(f.actions->tryRun("test.move_to_drums"));
    CHECK(r.code == "modulation.cycle");
    CHECK(r.message.starts_with(words));
    CHECK_FALSE(f.actions->run("test.move_to_drums"));
    REQUIRE(said.size() == 1);
    INFO(said.back());
    CHECK(said.back().find(words) != std::string::npos);
    CHECK(said.back().find("mr_") == std::string::npos);
    CHECK(said.back().find("tr_") == std::string::npos);
    CHECK(f.app->head().version == version);
}

TEST_CASE("modulation words: every route warning reason has its own words") {
    // A warning's reason has words of its own, never the plain fallback, for
    // every reason the engine has (model::kRouteWarningReasons, the one list
    // its emitters and the record.warning schema use), so a reason added there
    // fails here until it is worded.
    Words f;
    const model::Session s = f.app->head();
    std::size_t checked = 0;
    for (const auto& [reason, word] : model::kRouteWarningReasons) {
        // Source, Cycle and Limit are modulation.not_copied's; the rest
        // modulation.removed's (session.h).
        const bool notCopied = reason == model::RouteWarningReason::Source ||
                               reason == model::RouteWarningReason::Cycle ||
                               reason == model::RouteWarningReason::Limit;
        const char* code = notCopied ? "modulation.not_copied" : "modulation.removed";
        INFO(code << " reason " << word);
        const auto with = views::modulationWarningWords(s, code, "/modulations/mr_1", word);
        const auto without = views::modulationWarningWords(s, code, "/modulations/mr_1", "");
        REQUIRE(with);
        REQUIRE(without);
        // removed's two "removed" reasons share the plain "went with it" on
        // purpose: the route went with what the delete took.
        if (reason == model::RouteWarningReason::SourceRemoved ||
            reason == model::RouteWarningReason::TargetRemoved)
            CHECK(*with == *without);
        else
            CHECK(*with != *without);
        ++checked;
    }
    CHECK(checked >= 7);
}

TEST_CASE("modulation words: deleting a track a Notes module plays, when that would loop") {
    // A Notes module that played the deleted track then plays its rack's
    // channel; when a MIDI send from what the rack modulates reaches that
    // channel, the delete is refused. Track: delete selected says so in the
    // GUI's words.
    Fixture f;
    if (!f.ok) return;
    const model::Id alpha = f.addTrack("Alpha");
    const model::Id bravo = f.addTrack("Bravo");
    auto target = json::Value::object({{"track", alpha.str()}, {"param", "volume"}});
    auto made = requireValue(f.run("modulate", f.args({{"target", target}, {"source", "lfo"}})));
    const std::string rack = made["rack"].asString();
    const std::string home = f.app->head().racks.find(*model::Id::parse(rack))->track.str();
    REQUIRE(
        f.run("module.add", f.args({{"rack", rack}, {"type", "notes"}, {"source", bravo.str()}})));
    REQUIRE(f.run("route.add",
                  f.args({{"from", alpha.str()}, {"to", home}, {"midi", json::Value::object()}})));
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& message) { said.push_back(message); };
    f.selection.selectTracks(ids({bravo.str()}));
    const auto version = f.app->head().version;
    auto r = requireError(f.actions->tryRun("track.remove:selected"));
    CHECK(r.code == "modulation.cycle");
    CHECK_FALSE(f.actions->run("track.remove:selected"));
    CHECK(f.app->head().version == version);
    REQUIRE(said.size() == 1);
    INFO(said.back());
    CHECK(said.back().find("Deleting the track would loop its modulation") != std::string::npos);
    for (const char* raw : {"tr_", "mr_", "rk_", "mo_", "modulation."})
        CHECK(said.back().find(raw) == std::string::npos);
}
