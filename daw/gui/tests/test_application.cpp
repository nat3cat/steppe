// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The app as a whole: the command line, the window with every part in it, its
// frame loop, what the project's UI file keeps, and the actions and edits
// that need more than one part.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "app_fixture.h"
#include "edit_runner.h"
#include "options.h"
#include "supple/json/write.h"

using namespace supple;
using gui::test::ids;
using gui::test::texts;
using gui::test::WholeApp;

namespace {

std::optional<gui::Options> parsed(std::vector<const char*> args) {
    args.insert(args.begin(), "app");
    return gui::parseOptions(static_cast<int>(args.size()), args.data());
}

std::vector<std::string> itemIds(const WholeApp& a) {
    std::vector<std::string> out;
    for (const auto& item : a->app->head().items) out.push_back(item.id.str());
    return out;
}

// A track with one MIDI item at bar 1.
void addItem(WholeApp& a) {
    a.exec("track.add", R"({"name":"Keys"})");
    a.exec("item.add", R"({"track":"tr_1","bar":1,"notation":"1: C4:q E4:q G4:h"})");
}

}  // namespace

TEST_CASE("command line: each option is read, and what makes no sense is refused") {
    const auto o = parsed({"song.json",  "--offscreen",   "--size",   "900x700",       "--frames",
                           "3",          "--view",        "2,40",     "--audio",       "none",
                           "--theme",    "ion",           "--action", "ui.mixer",      "--action",
                           "ui.history", "--generate",    "9999",     "--no-socket",   "--snapshot",
                           "out.png",    "--plugin-path", "/a",       "--plugin-path", "/b"});
    REQUIRE(o);
    CHECK(o->project == std::filesystem::absolute("song.json"));
    CHECK(o->offscreen);
    CHECK_FALSE(o->interactive());
    CHECK_FALSE(o->saveSettings);
    CHECK_FALSE(o->serve);
    CHECK((o->width == 900 && o->height == 700));
    CHECK(o->frames == 3);
    CHECK((o->viewStart == 2 && o->viewPps == 40));
    CHECK(o->design == ui::Design::Ion);
    CHECK(o->actions == std::vector<std::string>{"ui.mixer", "ui.history"});
    CHECK(o->generate == 1024);
    CHECK(o->pluginPath.size() == 2);
    const auto plain = parsed({});
    REQUIRE(plain);
    CHECK(plain->interactive());
    CHECK(plain->saveSettings);
    CHECK(plain->serve);
    for (const auto& bad : std::vector<std::vector<const char*>>{{"--frames"},
                                                                 {"--unknown"},
                                                                 {"--unknown", "x"},
                                                                 {"--audio", "alsa"},
                                                                 {"--theme", "beige"},
                                                                 {"--size", "900"},
                                                                 {"--size", "0x700"},
                                                                 {"--view", "2"},
                                                                 {"a.json", "b.json"}})
        CHECK_FALSE(parsed(bad));
    CHECK(gui::usageText().find("--plugin-path") != std::string::npos);
}

TEST_CASE("the app opens every panel, follows the project, and closes with them open") {
    WholeApp a;
    if (!a) return;
    addItem(a);
    for (const char* action : {"ui.mixer", "ui.inspector", "ui.browser", "ui.history", "ui.rack",
                               "ui.routing", "ui.preferences", "ui.render", "ui.actions"}) {
        CAPTURE(action);
        const auto r = a->actions.tryRun(action);
        CHECK_MESSAGE(r, (r ? std::string() : r.error().toString()));
        a.frame();
    }
    CHECK(a->root.find("actions"));
    CHECK(a->mixer.visible());
    a.exec("track.set", R"({"track":"tr_1","name":"Piano"})");
    CHECK(a.node("mixer.nameedit.tr_1").valueText() == "Piano");
    REQUIRE(a->midi.open("it_1"));
    a.frame();
    CHECK(a->root.find("midi.editor")->visibleInTree());
}

TEST_CASE("a project's UI file brings back its selection, panels and screensets") {
    WholeApp a;
    if (!a) return;
    addItem(a);
    const auto project = a.scratch.path / "song" / "song.json";
    a.exec("project.save", json::writeCompact(json::Value::object({{"path", project.string()}})));
    a->selection.selectTracks(ids({"tr_1"}));
    a->selection.selectItems(ids({"it_1"}));
    a->mixer.setVisible(true);
    a->side.show("history");
    REQUIRE(a->actions.tryRun("ui.screenset.save", json::Value::object({{"name", "Mix"}})));
    REQUIRE(a->state.flush(project));
    a.restart(project);
    REQUIRE(a);
    CHECK(texts(a->selection.tracks()) == std::vector<std::string>{"tr_1"});
    CHECK(texts(a->selection.items()) == std::vector<std::string>{"it_1"});
    CHECK(a->mixer.visible());
    CHECK(a->side.showing("history"));
    a->mixer.setVisible(false);
    REQUIRE(a->actions.tryRun("ui.screenset.load", json::Value::object({{"name", "Mix"}})));
    CHECK(a->mixer.visible());
    CHECK(a->screensets.names() == std::vector<std::string>{"Mix"});
}

TEST_CASE("settings changed in the app are there the next time it starts") {
    WholeApp a;
    if (!a) return;
    a->chrome.toggleToolbar("ui.marker.add");
    CHECK(a->root.find("tool.ui.marker.add"));
    REQUIRE(a->preferences.change([](gui::Preferences& p) { p.copyImports = false; }));
    a->mouseDialog.set("item.drag", ui::kAlt, "copy");
    a->preferencesDialog.onTransportPosition(true);
    a.restart();
    REQUIRE(a);
    CHECK(a->root.find("tool.ui.marker.add"));  // whichever part adds the action
    CHECK_FALSE(a->app->copyImportedMedia());
    CHECK(a->gestures().mouse.behaviour("item.drag", ui::kAlt) == "copy");
    CHECK(a->workspace.transportAtBottom());
    CHECK(a->notices.settingsNotice().empty());
}

TEST_CASE("the clipboard keys take what was pressed last: clips, automation points or items") {
    WholeApp a;
    if (!a) return;
    addItem(a);
    const auto before = itemIds(a);
    REQUIRE(before.size() == 1);
    a->gestures().setSelection({*model::Id::parse(before[0])});
    a->gestures().onSelection({*model::Id::parse(before[0])});
    a->arrange().setPlayhead(8);
    REQUIRE(a->actions.tryRun("ui.item.copy"));
    REQUIRE(a->actions.tryRun("ui.item.paste"));
    a.frame();
    CHECK(itemIds(a).size() == 2);
    // The launcher's clips once one is picked; a cut waits for its paste.
    a.exec("scene.add", R"({"name":"A"})");
    a.exec("scene.add", R"({"name":"B"})");
    a.exec("clip.add", R"({"track":"tr_1","scene":"sc_1","notation":"1: C4:w"})");
    a->arrange().selectClips({*model::Id::parse("cl_1")});
    a->arrange().launcherCallbacks().onSelection({*model::Id::parse("cl_1")});
    REQUIRE(a->actions.tryRun("ui.item.cut"));
    CHECK(a.note().find("Cut 1 clip") != std::string::npos);
    CHECK(a->app->head().clips.size() == 1);
    CHECK(itemIds(a).size() == 2);
}

TEST_CASE("markers and regions: the actions step to the previous and next start") {
    WholeApp a;
    if (!a) return;
    a.exec("marker.add", R"({"pos":4,"name":"Verse"})");  // 2 s and 6 s at 120 BPM
    a.exec("marker.add", R"({"pos":12,"name":"Chorus"})");
    a->arrange().setPlayhead(3);
    REQUIRE(a->actions.tryRun("ui.marker.next"));
    CHECK(a->arrange().playhead() == doctest::Approx(6));
    REQUIRE(a->actions.tryRun("ui.marker.next"));  // none after it
    CHECK(a->arrange().playhead() == doctest::Approx(6));
    REQUIRE(a->actions.tryRun("ui.marker.prev"));
    CHECK(a->arrange().playhead() == doctest::Approx(2));
}

TEST_CASE("a new MIDI item goes on the selected channel, over the loop when it is on") {
    WholeApp a;
    if (!a) return;
    const auto refused = requireError(a->actions.tryRun("ui.midi.new"));
    CHECK(refused.message == "add a channel first");
    a.exec("track.add", R"({"name":"A"})");
    a.exec("track.add", R"({"name":"B"})");
    a->selection.selectTracks(ids({"tr_2"}));
    a.exec("transport.loop", R"({"start_seconds":4,"end_seconds":8,"enabled":true})");
    REQUIRE(a->actions.tryRun("ui.midi.new"));
    a.frame();
    REQUIRE(a->app->head().items.size() == 1);
    const model::Item& made = *a->app->head().items.begin()->value;
    const auto& map = *a->app->head().timeMap;
    CHECK(made.track.str() == "tr_2");
    CHECK(made.position == doctest::Approx(map.beatAt(4)));
    CHECK(made.length == doctest::Approx(map.beatAt(8) - map.beatAt(4)));
    CHECK(a->root.find("midi.editor")->visibleInTree());  // opened
}

TEST_CASE("edit steps: a later step uses an earlier one's result, and all is one undo step") {
    WholeApp a;
    if (!a) return;
    a.exec("track.add", R"({"name":"Keys"})");
    const auto version = a->app->head().version;
    const auto done = requireValue(gui::runEditSteps(
        a->commands, "Add and move",
        {{"item.add", json::parse(R"({"track":"tr_1","bar":1,"notation":"1: C4:w"})").value()},
         {"item.move", json::parse(R"({"item":"$step0.item","position":8})").value()}}));
    REQUIRE(a->app->head().items.size() == 1);
    CHECK(a->app->head().items.begin()->value->position == doctest::Approx(8));
    CHECK(done.isObject());
    a.exec("history.undo");
    CHECK(a->app->head().items.empty());
    // A refused step takes the others back, and says which edit it was.
    const auto refused = requireError(gui::runEditSteps(
        a->commands, "Add and fail",
        {{"item.add", json::parse(R"({"track":"tr_1","bar":1,"notation":"1: C4:w"})").value()},
         {"item.move", json::parse(R"({"item":"it_99","position":8})").value()}}));
    CHECK_FALSE(refused.code.empty());
    CHECK(a->app->head().items.empty());
    CHECK(a->app->head().version >= version);
    CHECK(requireValue(gui::runEditSteps(a->commands, "Nothing", {})).isObject());
}

TEST_CASE("edit steps: an edit that names a whole group itself is not carried to it again") {
    WholeApp a;
    if (!a) return;
    a.exec("track.add", R"({"name":"A"})");
    a.exec("track.add", R"({"name":"B"})");
    a.exec("item.add", R"({"track":"tr_1","bar":1,"notation":"1: C4:w"})");
    a.exec("item.add", R"({"track":"tr_2","bar":1,"notation":"1: E4:w"})");
    a.exec("group.add", R"({"name":"Band","members":["tr_1","tr_2"],"links":["edit"]})");
    auto position = [&](const char* id) {
        return a->app->head().items.find(*model::Id::parse(id))->position;
    };
    auto move = [](const char* item, double to) {
        return views::EditStep{"item.move",
                               json::Value::object({{"item", item}, {"position", to}})};
    };
    // One of them alone takes the other along.
    REQUIRE(gui::runEditSteps(a->commands, "Move", {move("it_1", 6)}));
    CHECK(position("it_2") == doctest::Approx(6));
    // Each to its own place: carried to the group, the second would move the first again.
    REQUIRE(gui::runEditSteps(a->commands, "Move", {move("it_1", 4), move("it_2", 8)}));
    CHECK(position("it_1") == doctest::Approx(4));
    CHECK(position("it_2") == doctest::Approx(8));
}

TEST_CASE("a counted run draws its frames, writes its picture and ends") {
    WholeApp a;
    if (!a) return;
    a->options.frames = 2;
    a->options.snapshot = a.scratch.path / "out.png";
    a->options.actions = {"ui.mixer"};
    gui::BenchRun counted(a->options, a->loop, a->arrange());
    CHECK(a->run() == 0);
    CHECK(a->mixer.visible());
    CHECK(std::filesystem::exists(a->options.snapshot));
    CHECK(counted.report(a->peaks, *a->mainWindow.window, -1).find("\"frames\": 2") !=
          std::string::npos);
}
