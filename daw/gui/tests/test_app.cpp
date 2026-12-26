// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The app's actions, their list and their menus, driven by keys and clicks as a
// person would, and what its strings and settings files hold.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "app_rig.h"
#include "help/help_actions.h"
#include "panels/actions_list.h"
#include "panels/history_panel.h"
#include "plugins/param_menu.h"
#include "plugins/plugin_browser.h"
#include "product_fixture.h"
#include "settings/control_map.h"
#include "settings/mouse_dialog.h"
#include "settings/preferences.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/engine/app.h"
#include "supple/gui/process.h"
#include "supple/host/app_paths.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/ui/controls.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/launcher.h"

using namespace supple;
using gui::test::App;
using gui::test::ids;

// The engine waits for a device to act on a transport request (1 s, then
// engine.transport); a healthy dummy device on a starved machine can take
// longer, so this binary waits as long as a test may.
namespace {
[[maybe_unused]] const bool kTransportPatient = [] {
    supple::engine::setTransportWaitSeconds(supple::engine::kPatientTransportSeconds);
    return true;
}();
}  // namespace

using namespace supple;
using gui::test::ids;
using gui::test::texts;

TEST_CASE("the app's command groups, the engine's and its own, each have a line") {
    auto registry = engine::engineCommands();
    views::Selection selection;
    gui::registerGuiCommands(registry, selection);
    std::set<std::string> prefixes;
    for (const auto& group : registry.groupInfos()) {
        INFO("group " << group.name << " has no line");
        CHECK_FALSE(group.summary.empty());
        prefixes.insert(group.name);
    }
    for (const auto& [name, line] : registry.groups()) {
        INFO("group line " << name << " has no commands");
        CHECK(prefixes.count(name) == 1);
    }
    CHECK(prefixes.count("gui") == 1);
}

TEST_CASE("GUI app test runtime prerequisites are staged") {
    const auto skill = host::skillDir();
    REQUIRE(skill);
    CHECK(std::filesystem::is_regular_file(*skill / "SKILL.md"));
    const auto helpers =
        gui::help::executables(gui::help::ownExecutable(), gui::help::nativePlatform());
    CHECK(std::filesystem::is_regular_file(helpers.mcp));
#ifdef SUPPLE_GUI_TEST_STOCK_PLUGINS
    for (const char* plugin : {"Hickory.clap", "Yarrow.clap", "Ghyll.clap", "Sundew.clap",
                               "Gorse.clap", "Treeline.clap", "Sorrel.clap", "Teasel.clap"})
        CHECK(std::filesystem::exists(std::filesystem::path(SUPPLE_SESSION_CLAP_DIR) / plugin));
#endif
}

TEST_CASE("GUI settings report filesystem lookup errors without throwing") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-gui-lookup-" + std::to_string(testProcessId()));
    std::filesystem::create_directories(dir);
    const auto file = dir / (std::string(256, 'x') + ".json");
    std::error_code ec;
    (void)std::filesystem::exists(file, ec);
#ifdef _WIN32
    // Windows reports an overlong name as missing rather than failing the lookup.
    if (!ec) {
        MESSAGE("skipped: Windows reports an overlong name as missing");
        std::filesystem::remove_all(dir);
        return;
    }
#endif
    REQUIRE(ec);
    auto check = [&](auto load) {
        CHECK(load({}));
        CHECK(load(dir / "missing.json"));
        CHECK_FALSE(load(file));
    };
    CHECK_NOTHROW(check(actions::Keymap::load));
    CHECK_NOTHROW(check(views::MouseMap::load));
    CHECK_NOTHROW(check(gui::ChromeLayout::load));
    CHECK_NOTHROW(check(gui::Preferences::load));
    CHECK_NOTHROW(check(gui::ControlMap::load));
    CHECK_NOTHROW(check(gui::Favourites::load));
    std::filesystem::remove_all(dir);
}

TEST_CASE("app actions: keys, the actions list, prompts, key binding and menus") {
    App a;
    if (!a.ok) return;
    const std::size_t channels = a.tracks("channel");
    a.key("Ctrl+T");  // default binding → track.add:channel
    CHECK(a.tracks("channel") == channels + 1);

    // The actions list: search, Enter runs the top match.
    a.key("Shift+/");
    REQUIRE(a.root->popupOpen());
    auto* search = dynamic_cast<ui::TextField*>(a.root->find("actions.search"));
    REQUIRE(search);
    CHECK(a.root->focused() == search);
    a.type("add buss");
    a.snapshot("actions-list.png");
    a.key("Return");
    CHECK_FALSE(a.root->popupOpen());
    CHECK(a.tracks("buss") == 1);

    // Plain keys type into the search field instead of firing shortcuts.
    a.key("Shift+/");
    const std::size_t before = a.tracks();
    a.type("t");
    a.key("Ctrl+A");  // select all in the field, not a global action
    CHECK(a.tracks() == before);
    search = dynamic_cast<ui::TextField*>(a.root->find("actions.search"));
    CHECK(search->text() == "t");
    a.key("Escape");
    CHECK_FALSE(a.root->popupOpen());

    // An action with a prompted argument opens a form; JSON values parse.
    a.key("Shift+/");
    a.type("tempo set");
    a.key("Return");
    REQUIRE(a.root->popupOpen());
    auto* points = dynamic_cast<ui::TextField*>(a.root->find("actions.prompt.points"));
    REQUIRE(points);
    a.type(R"([{"beat": 0, "bpm": 90}])");
    a.key("Return");
    CHECK_FALSE(a.root->popupOpen());
    CHECK(a.app->head().timeMap->bpmAt(0) == doctest::Approx(90));

    // Bind a key from the list (Ctrl+B, then the chord); it is saved and works.
    a.key("Shift+/");
    a.type("add master");
    a.key("Ctrl+B");
    a.key("F5");
    CHECK(a.actions->keysFor("track.add:master") == "F5");
    a.key("Escape");
    CHECK(std::filesystem::exists(paths::config() / gui::test::slug() / "keymap.json"));
    const std::size_t masters = a.tracks("master");
    a.key("F5");
    CHECK(a.tracks("master") == masters + 1);

    // Menus: click a title, pick an item with the keyboard.
    REQUIRE(a.root->click("menu.Track"));
    a.root->frame(false);
    REQUIRE(a.root->popupOpen());
    a.snapshot("menu.png");
    a.key("Down");  // nothing selected yet → Add channel
    a.key("Down");  // → Add buss
    a.key("Return");
    CHECK(a.tracks("buss") == 2);
    // Toolbar buttons run their actions. Adding a track and the racks are
    // the track panel header's, not the toolbar's; the Track
    // and View menus keep them.
    CHECK(a.root->find("tool.history.redo"));
    CHECK_FALSE(a.root->find("tool.track.add:channel"));
    CHECK_FALSE(a.root->find("tool.ui.rack"));
    const std::size_t all = a.tracks();
    REQUIRE(a.root->click("tool.ui.actions"));
    a.root->frame(false);
    REQUIRE(a.root->find("actions.search"));
    a.type("add channel");
    a.key("Return");
    CHECK(a.tracks() == all + 1);

    // Agents can read the selection.
    a.selection.selectTracks(ids({"tr_1"}));
    auto sel = requireValue(a.dispatcher->execute(
        {"gui.selection", json::Value::object(), {cmd::Origin::Type::Test, "t", {}}}));
    CHECK(sel["tracks"].asArray().size() == 1);
}

TEST_CASE("app actions: the context reads the playhead without servicing the engine") {
    // context() runs from paint (the panel header's Mixer and Racks toggles'
    // checked): servicing the engine there ran plug-in timers mid-frame, and
    // an in-process editor drawing in one left another GL context current,
    // blanking the window. It reads the engine's published position instead.
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-context-test-" + std::to_string(testProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    struct Cleanup {  // declared first, so removed after the engine
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } cleanup{dir};
    engine::AppOptions options;
    options.workdir = dir;
    options.pluginPath.push_back(FIXTURE_CLAP_PATH);
    auto created = requireValue(engine::EngineApp::create(options));
    auto& app = *created;
    auto registry = engine::engineCommands();
    views::Selection selection;
    gui::registerGuiCommands(registry, selection);
    cmd::Dispatcher dispatcher(registry, app);
    auto exec = [&](const char* command, const char* args) {
        auto result =
            dispatcher.execute({command, *json::parse(args), {cmd::Origin::Type::Ui, "test", {}}});
        REQUIRE(result);
    };
    exec("track.add", R"({"type": "channel"})");
    exec("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.edge"})");
    gui::Notices notices;
    gui::UiCommands commands(app, dispatcher, notices);
    gui::AppActions actions(registry, commands, selection,
                            actions::Keymap::defaultFile(gui::test::slug()));
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{app};
    REQUIRE(
        app.startEngine(backend, {.sampleRate = 48000, .blockSize = 64}, {.anticipative = false}));
    REQUIRE(app.transport().play());
    backend.run(300);  // the manual device stands still between runs
    app.tick();
    auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
    REQUIRE(instance);
    const auto* plugin = instance->raw();
    REQUIRE(plugin);
    const auto* host =
        static_cast<const clap_host_t*>(plugin->get_extension(plugin, "supple.test.edge-host"));
    REQUIRE(host);
    host->request_callback(host);  // main-thread work the engine's service would run
    const actions::Context c = actions.context();
    CHECK(instance->serviceMainThread());  // still pending: context() serviced nothing
    const auto t = requireValue(app.transport().state());
    CHECK(t.playing);
    CHECK(t.seconds > 0.0);
    CHECK(c.playheadSeconds == t.seconds);
    CHECK(c.playheadBeats == doctest::Approx(t.beat));
}

TEST_CASE("menu entries grey while their action does not apply") {
    App a;
    if (!a.ok) return;
    a.actions->addUi("item.split:playhead", "Item: split selected at playhead", [] {});
    a.actions->addUi("ui.test.gated", "Item: mix to new track", [] {});
    a.actions->setEnabled("ui.test.gated",
                          [](const actions::Context& c) { return !c.selectedItems.empty(); });
    gui::ChromeLayout layout;
    layout.menus = {{"Item", {"item.split:playhead", "ui.test.gated"}}};
    gui::Chrome chrome(*a.root, *a.actions, layout, {});
    a.root->setContent(chrome.build());
    a.root->frame(false);
    auto gated = [&] {
        a.root->closePopups();
        REQUIRE(a.root->click("menu.Item"));
        a.root->frame(false);
        const auto* menu = a.root->find("menu.Item.items");
        REQUIRE(menu);
        return ui::menuItems(*menu).back().enabled;
    };
    a.selection.selectItems({});
    CHECK_FALSE(gated());
    a.snapshot("menu-greyed.png");
    a.selection.selectItems(ids({"it_1"}));
    CHECK(gated());
}

TEST_CASE("the Item menu is built by its source; an older file's item entries are dropped") {
    App a;
    if (!a.ok) return;
    const auto file = a.dir / "old-menus.json";
    REQUIRE(writeFileAtomic(file, R"({"schema":"supple.menus/1.0","menus":[{"title":"Item",
        "items":["ui.midi.new","-","ui.item.cut","ui.item.merge","-","track.add:buss"]},
        {"title":"Track","items":["track.add:channel","-","ui.track.color","ui.fx.add",
        "track.duplicate:selected","-","track.remove:selected"]}]})"));
    const auto loaded = gui::ChromeLayout::load(file);
    REQUIRE(loaded);
    const gui::ChromeLayout& layout = *loaded;
    CHECK(layout.menus.front().items == std::vector<std::string>{"track.add:buss"});
    // A track's own edits are in its right-click menu, not here.
    CHECK(layout.menus[1].items == std::vector<std::string>{"track.add:channel"});
    gui::Chrome chrome(*a.root, *a.actions, layout, {});
    chrome.setMenuSource("Item", [] { return std::vector<ui::MenuItem>{{"Built", "", [] {}}}; });
    a.root->setContent(chrome.build());
    a.root->frame(false);
    REQUIRE(a.root->click("menu.Item"));
    a.root->frame(false);
    const auto* menu = a.root->find("menu.Item.items");
    REQUIRE(menu);
    const auto rows = ui::menuItems(*menu);
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].label == "Built");
    CHECK(rows[1].separator);
    CHECK_FALSE(rows[2].separator);
}

TEST_CASE("a saved layout gains defaults added since, in their place, but not ones removed") {
    gui::test::ScratchDir scratch("layout");
    const auto& dir = scratch.path;
    // Saved before the rack window: no "known"; Racks appears where the
    // defaults put it: in View. The toolbar does not have it by default, so
    // the file's own toolbar is kept as it was.
    const auto old = dir / "old.json";
    REQUIRE(writeFileAtomic(old, R"({"schema":"supple.menus/1.0","menus":[{"title":"View",
        "items":["ui.mixer","ui.routing","ui.history"]},{"title":"File",
        "items":["ui.file.save_as","ui.quit"]}],
        "toolbar":["history.undo","track.add:channel","ui.actions"]})"));
    auto layout = gui::ChromeLayout::load(old);
    REQUIRE(layout);
    CHECK(layout->menus.front().items == std::vector<std::string>{"ui.mixer", "ui.routing",
                                                                  "ui.rack", "ui.music.scores",
                                                                  "ui.history", "ui.theme"});
    CHECK(layout->toolbar ==
          std::vector<std::string>{"history.undo", "track.add:channel", "ui.actions"});
    REQUIRE(layout->menus.size() >= 2);
    CHECK(layout->menus[1].items ==
          std::vector<std::string>{"ui.file.save_as", "ui.file.save_cancel", "ui.music.instruments",
                                   "ui.music.open_instrument", "ui.file.collect_media",
                                   "ui.file.find_media", "ui.quit"});
    // Saving records every default as known.
    const json::Value saved = layout->toJson();
    REQUIRE(saved.find("known"));
    // The user then removes it: it stays removed.
    const auto later = dir / "later.json";
    REQUIRE(writeFileAtomic(later, R"({"schema":"supple.menus/1.0","menus":[{"title":"View",
        "items":["ui.mixer","ui.routing","ui.history"]}],
        "toolbar":["history.undo","track.add:channel","ui.actions"],
        "known":)" + json::writeCompact(*saved.find("known")) +
                                       "}"));
    layout = gui::ChromeLayout::load(later);
    REQUIRE(layout);
    CHECK(layout->menus.front().items ==
          std::vector<std::string>{"ui.mixer", "ui.routing", "ui.history"});
    CHECK(layout->toolbar ==
          std::vector<std::string>{"history.undo", "track.add:channel", "ui.actions"});
    // A saved toolbar that still matches a previous default moves to the new one.
    const auto prevDefault = dir / "prev-default.json";
    REQUIRE(writeFileAtomic(prevDefault,
                            R"({"schema":"supple.menus/1.0","menus":[],
            "toolbar":["history.undo","history.redo","track.add:channel","ui.rack","ui.actions"],
            "known":)" + json::writeCompact(*saved.find("known")) +
                                "}"));
    layout = gui::ChromeLayout::load(prevDefault);
    REQUIRE(layout);
    CHECK(layout->toolbar ==
          std::vector<std::string>{"history.undo", "history.redo", "ui.actions"});
    const auto preRackDefault = dir / "pre-rack-default.json";
    REQUIRE(writeFileAtomic(preRackDefault,
                            R"({"schema":"supple.menus/1.0","menus":[],
            "toolbar":["history.undo","history.redo","track.add:channel","ui.actions"]})"));
    layout = gui::ChromeLayout::load(preRackDefault);
    REQUIRE(layout);
    CHECK(layout->toolbar ==
          std::vector<std::string>{"history.undo", "history.redo", "ui.actions"});
    // The appearance chooser takes the first obsolete theme
    // entry's place, once, in the menus and the toolbar.
    const auto palette = dir / "palette.json";
    REQUIRE(writeFileAtomic(palette, R"({"schema":"supple.menus/1.0","menus":[{"title":"View",
        "items":["ui.mixer","ui.theme.palette","ui.theme.mode"]}],
        "toolbar":["ui.theme.palette"],"known":["ui.mixer","ui.theme.palette","ui.theme.mode"]})"));
    layout = gui::ChromeLayout::load(palette);
    REQUIRE(layout);
    const auto& view = layout->menus.front().items;
    CHECK(std::count(view.begin(), view.end(), "ui.theme") == 1);
    CHECK(std::find(view.begin(), view.end(), "ui.theme.palette") == view.end());
    CHECK(std::find(view.begin(), view.end(), "ui.theme.mode") == view.end());
    CHECK(std::find(view.begin(), view.end(), "ui.mixer") <
          std::find(view.begin(), view.end(), "ui.theme"));
    CHECK(std::count(layout->toolbar.begin(), layout->toolbar.end(), "ui.theme") == 1);
}

TEST_CASE("the toolbar and menus are edited in the app and saved") {
    App a;
    if (!a.ok) return;
    const auto file = a.dir / "config" / "menus.json";
    gui::Chrome chrome(*a.root, *a.actions, gui::ChromeLayout::defaults(), file);
    {
        auto frame = std::make_unique<ui::Node>("window");
        frame->layout.dir = ui::Layout::Dir::Column;
        frame->add(chrome.build());
        frame->emplace<ui::Node>("body");
        a.root->setContent(std::move(frame));
        a.root->frame(false);
    }
    CHECK_FALSE(a.root->find("tool.track.add:buss"));
    CHECK_FALSE(a.root->find("chrome.brand"));
    REQUIRE(a.root->find("menu.File"));
    CHECK(a.root->find("menu.File")->bounds().x <= 10);
    CHECK(chrome.inMenu("View", "ui.theme"));
    // The transport bar has these; the top row keeps only what it does not.
    CHECK_FALSE(a.root->find("tool.transport.toggle"));
    CHECK_FALSE(a.root->find("tool.transport.record"));
    CHECK_FALSE(a.root->find("tool.transport.loop.toggle"));
    CHECK(a.root->find("tool.history.undo"));
    CHECK(a.root->find("tool.ui.actions"));
    CHECK(gui::ChromeLayout::defaults().toolbar ==
          std::vector<std::string>{"history.undo", "history.redo", "ui.actions"});
    CHECK(chrome.inMenu("Track", "track.add:channel"));
    CHECK(chrome.inMenu("View", "ui.rack"));
    CHECK(chrome.inMenu("View", "ui.music.scores"));
    // Ctrl+T in the actions list puts the action on the toolbar.
    gui::openActionsList(*a.root, *a.actions, &chrome);
    a.type("add buss");
    a.key("Ctrl+T");
    a.key("Escape");
    REQUIRE(a.root->find("tool.track.add:buss"));
    const std::size_t busses = a.tracks("buss");
    REQUIRE(a.root->click("tool.track.add:buss"));
    CHECK(a.tracks("buss") == busses + 1);
    // Ctrl+M lists the menus; picking Edit adds it there.
    gui::openActionsList(*a.root, *a.actions, &chrome);
    a.type("add buss");
    a.key("Ctrl+M");
    REQUIRE(a.root->find("actions.menus"));
    a.key("Down");  // File
    a.key("Down");  // Edit
    a.key("Return");
    CHECK(chrome.inMenu("Edit", "track.add:buss"));
    a.key("Escape");
    // A right-click on a toolbar button moves or removes it.
    REQUIRE(a.root->click("tool.track.add:buss", 3));
    a.root->frame(false);
    REQUIRE(a.root->find("tool.menu"));
    a.key("Down");  // Move left
    a.key("Return");
    const auto& t = chrome.layout().toolbar;
    REQUIRE(t.size() >= 2);
    CHECK(t[t.size() - 2] == "track.add:buss");
    REQUIRE(a.root->click("tool.track.add:buss", 3));
    a.root->frame(false);
    a.key("Down");
    a.key("Down");
    a.key("Down");  // Remove from toolbar
    a.key("Return");
    a.root->frame(false);
    CHECK_FALSE(a.root->find("tool.track.add:buss"));
    // Every edit was saved; the file reads back as the chrome now is.
    const auto loaded = gui::ChromeLayout::load(file);
    REQUIRE(loaded);
    CHECK(loaded->toolbar == chrome.layout().toolbar);
    CHECK(loaded->toJson() == chrome.layout().toJson());
}

TEST_CASE("the mouse modifiers dialog edits the live map and saves it") {
    App a;
    if (!a.ok) return;
    views::MouseMap map;
    const auto file = a.dir / "config" / "mouse.json";
    gui::MouseDialog dialog(*a.root, map, a.notices, file);
    dialog.open("item.drag");
    a.root->frame(false);
    REQUIRE(a.root->find("mouse.set.alt"));
    CHECK(a.root->find("mouse.set.alt")->valueText() == "slip");
    CHECK(a.root->find("mouse.set.ctrl+alt")->valueText() == "move  (plain)");
    // Alt: pick "copy" (move, move off the grid, copy, ...).
    REQUIRE(a.root->click("mouse.set.alt"));
    a.root->frame(false);
    REQUIRE(a.root->find("mouse.behaviours"));
    a.key("Down");
    a.key("Down");
    a.key("Down");
    a.key("Return");
    CHECK(map.behaviour("item.drag", ui::kAlt) == "copy");
    CHECK(a.root->find("mouse.set.alt")->valueText() == "copy");
    auto saved = views::MouseMap::load(file);
    REQUIRE(saved);
    CHECK(*saved == map);
    // Another context from the picker; then reset puts the defaults back.
    REQUIRE(a.root->click("mouse.reset"));
    CHECK(map.behaviour("item.drag", ui::kAlt) == "slip");
    // The context picker is a dropdown: picking rebuilds the dialog on it.
    auto* contexts = dynamic_cast<ui::Dropdown*>(a.root->find("mouse.context"));
    REQUIRE(contexts);
    contexts->choose("envelope");
    a.root->frame(false);
    CHECK(a.root->find("mouse.set.alt")->valueText() == "delete");
    CHECK(a.root->find("mouse.context")->valueText() ==
          std::string(views::MouseMap::context("envelope")->label));
    // The wheel's zoom anchor goes with the follow button, not here: asked
    // for, the dialog opens on its first context.
    dialog.open("wheel.zoom");
    a.root->frame(false);
    CHECK(a.root->find("mouse.context")->valueText().find("Drag an item") == 0);
    dialog.open("tcp.wheel");
    a.root->frame(false);
    CHECK(a.root->find("mouse.set.ctrl")->valueText() == "resize all track heights");
    CHECK(a.root->find("mouse.set.alt")->valueText() == "resize all track heights");
    CHECK(a.root->find("mouse.set.ctrl+shift")->valueText() == "scroll the tracks  (plain)");
    dialog.set("tcp.wheel", ui::kCtrl, "scroll");
    saved = views::MouseMap::load(file);
    REQUIRE(saved);
    CHECK(saved->behaviour("tcp.wheel", ui::kCtrl) == "scroll");
    // The wheel over the arrangement, the mixer and the MIDI editor.
    dialog.open("arrange.wheel");
    a.root->frame(false);
    CHECK(a.root->find("mouse.set.")->valueText() == "zoom in time");
    CHECK(a.root->find("mouse.set.ctrl")->valueText() == "scroll the tracks");
    dialog.open("midi.wheel");
    a.root->frame(false);
    CHECK(a.root->find("mouse.set.")->valueText() == "zoom in time");
    CHECK(a.root->find("mouse.set.shift")->valueText() == "scroll in time");
    CHECK(a.root->find("mouse.set.ctrl")->valueText() == "scroll the pitches");
    CHECK(a.root->find("mouse.set.alt")->valueText() == "zoom the keys and rows");
    a.snapshot("mouse-midi-wheel.png");
}

TEST_CASE("actions list: keys after a click on a row, overriding defaults, and a reset") {
    App a;
    if (!a.ok) return;
    gui::Chrome chrome(*a.root, *a.actions, gui::ChromeLayout::defaults(), {});
    auto clickFirstRow = [&] {
        a.root->frame(false);
        auto* list = a.root->find("actions.results");
        REQUIRE(list);
        const ui::Point p{list->bounds().x + 40, list->bounds().y + 10};
        a.root->pointer({ui::PointerEvent::Type::Down, p, 1});
        a.root->pointer({ui::PointerEvent::Type::Up, p, 1});
        a.root->frame(false);
        REQUIRE(a.root->focused() == list);  // the click took the focus off the search
    };
    // Ctrl+B with the list focused: bind F6.
    gui::openActionsList(*a.root, *a.actions, &chrome);
    a.type("add master");
    clickFirstRow();
    a.key("Ctrl+B");
    a.key("F6");
    CHECK(a.actions->keysFor("track.add:master") == "F6");
    // Typing with the list focused goes on searching.
    a.type("x");
    CHECK(dynamic_cast<ui::TextField*>(a.root->find("actions.search"))->text() == "add masterx");
    a.key("Escape");
    // Ctrl+M with the list focused lists the menus.
    gui::openActionsList(*a.root, *a.actions, &chrome);
    a.type("add buss");
    clickFirstRow();
    a.key("Ctrl+M");
    CHECK(a.root->find("actions.menus"));
    a.root->closePopups();
    // A key an arrange default uses (S splits items) goes to the new action,
    // in the arrange view too.
    gui::openActionsList(*a.root, *a.actions, &chrome);
    a.type("add master");
    a.key("Ctrl+B");
    a.key("S");
    a.key("Escape");
    CHECK(a.actions->keysFor("item.split:playhead").empty());
    const std::size_t masters = a.tracks("master");
    CHECK(a.actions->key(SDLK_S, 0, false, {"arrange", "global"}));
    CHECK(a.tracks("master") == masters + 1);
    // Reset keys…: asks first; Cancel keeps them, Reset restores the defaults.
    gui::openActionsList(*a.root, *a.actions, &chrome);
    a.root->frame(false);  // a new popup has bounds after a frame
    REQUIRE(a.root->click("actions.keys.reset"));
    a.root->frame(false);
    REQUIRE(a.root->find("keys.reset"));
    REQUIRE(a.root->click("keys.reset.cancel"));
    CHECK(a.actions->keysFor("track.add:master") == "F6");
    REQUIRE(a.root->click("actions.keys.reset"));
    a.root->frame(false);
    REQUIRE(a.root->click("keys.reset.confirm"));
    CHECK(a.actions->keysFor("track.add:master").empty());
    CHECK(a.actions->keysFor("item.split:playhead") == "S");
    // Menus show an action's first key; the actions list shows them all.
    CHECK(a.actions->keysFor("edit.delete") == "Delete");
    CHECK(a.actions->keysFor("edit.delete", true) == "Delete, Alt+C");
    const auto saved = actions::Keymap::load(a.actions->keymapFile());
    REQUIRE(saved);
    CHECK(saved->bindings() == actions::Keymap::defaults().bindings());
    CHECK(a.root->find("actions"));  // the list stays open
}

TEST_CASE("an action binds the selected tracks ($selection.track)") {
    App a;
    if (!a.ok) return;
    auto add = json::Value::object({{"name", "Doomed"}});
    auto added = requireValue(a.dispatcher->execute(
        {"track.add", std::move(add), cmd::Origin{cmd::Origin::Type::Ui, "gui", {}}}));
    const std::string track = added["track"].asString();
    a.selection.selectTracks(ids({track}));  // the TCP puts the clicked strip here
    // track.remove's required argument is named `track`, so the registry binds
    // it to $selection.track: running the action removes what is selected.
    auto run = a.actions->run("track.remove");
    REQUIRE(run);
    CHECK(a.app->head().tracks.find(*model::Id::parse(track)) == nullptr);
}

TEST_CASE("history notices branches that share the current head") {
    App a;
    REQUIRE(a.ok);
    gui::HistoryPanel panel(*a.root, *a.commands);
    a.root->setContent(panel.build());
    panel.setVisible(true);
    panel.sync();
    auto args = json::Value::object({{"name", "same-head"}, {"switch", true}});
    REQUIRE(a.dispatcher->execute({"branch.create", args, {}}));
    panel.sync();
    CHECK(panel.branches() == std::vector<std::string>{"main", "same-head"});
    CHECK(a.root->find("history.branch")->valueText() == "Branch: same-head");
    args = json::Value::object();
    args["name"] = "main";
    REQUIRE(a.dispatcher->execute({"branch.switch", args, {}}));
    args["name"] = "same-head";
    REQUIRE(a.dispatcher->execute({"branch.delete", args, {}}));
    panel.sync();
    CHECK(panel.branches() == std::vector<std::string>{"main"});
}

TEST_CASE("mixer and MIDI editor key bindings run when their section is active") {
    App a;
    REQUIRE(a.ok);
    a.actions->keymap().bind({{*actions::parseChord("Ctrl+Alt+Q")}, "mixer", "track.add:channel"});
    const auto before = a.tracks("channel");
    CHECK_FALSE(a.actions->key(SDLK_Q, ui::kCtrl | ui::kAlt, false));  // arrange, global
    CHECK(a.tracks("channel") == before);
    CHECK(a.actions->key(SDLK_Q, ui::kCtrl | ui::kAlt, false, {"mixer", "arrange", "global"}));
    CHECK(a.tracks("channel") == before + 1);
}

TEST_CASE("toolbar, menu and key actions that need typed arguments ask for them") {
    App a;
    REQUIRE(a.ok);
    std::string seen;
    a.actions->onPrompt = [&](const actions::Action& action) {
        gui::openActionPrompt(*a.root, *a.actions, action);
    };
    a.actions->addUi("probe.prompt", "Prompt", "name", [&](const json::Value& v) -> Status {
        seen = v.isString() ? v.asString() : "?";
        return {};
    });
    gui::ChromeLayout layout;
    layout.toolbar = {"probe.prompt"};
    auto frame = std::make_unique<ui::Node>("window");
    gui::Chrome chrome(*a.root, *a.actions, layout, {});
    frame->add(chrome.build());
    a.root->setContent(std::move(frame));
    a.root->frame(false);
    auto* button = dynamic_cast<ui::Button*>(a.root->find("tool.probe.prompt"));
    REQUIRE(button);
    button->onClick();
    REQUIRE(a.root->popupOpen());  // the form, as in the actions list
    auto* field = dynamic_cast<ui::TextField*>(a.root->find("actions.prompt.name"));
    REQUIRE(field);
    field->setText("Lead");
    REQUIRE(field->onSubmit);
    field->onSubmit("Lead");
    CHECK(seen == "Lead");
    // What is typed is the value: a name may be a number or a JSON word.
    for (const char* name : {"808", "true", "null", "[1]"}) {
        button->onClick();
        field = dynamic_cast<ui::TextField*>(a.root->find("actions.prompt.name"));
        REQUIRE(field);
        field->setText(name);
        field->onSubmit(name);
        CHECK(seen == name);
    }
}

// The UI font (Inter, subset) lacks some symbols; a missing glyph draws as a
// gap ("Bells   Out 1"). Every character of the GUI's string literals is in
// both its weights: this scans the sources, the way the labels are written.
TEST_CASE("every character in the GUI's strings is in the UI font") {
    // The code points a TrueType font maps (its cmap, format 4).
    auto coverage = [](const std::filesystem::path& path) {
        std::set<std::uint32_t> cps;
        std::ifstream in(path, std::ios::binary);
        const std::string d((std::istreambuf_iterator<char>(in)), {});
        auto u16 = [&](std::size_t at) {
            return static_cast<std::uint32_t>(static_cast<unsigned char>(d.at(at)) << 8 |
                                              static_cast<unsigned char>(d.at(at + 1)));
        };
        auto u32 = [&](std::size_t at) { return u16(at) << 16 | u16(at + 2); };
        std::size_t cmap = 0;
        for (std::size_t i = 0, n = u16(4); i < n; ++i)
            if (d.compare(12 + 16 * i, 4, "cmap") == 0) cmap = u32(12 + 16 * i + 8);
        REQUIRE(cmap);
        for (std::size_t i = 0, n = u16(cmap + 2); i < n; ++i) {
            const std::size_t st = cmap + u32(cmap + 4 + 8 * i + 4);
            if (u16(st) != 4) continue;
            const std::size_t segs = u16(st + 6) / 2;
            for (std::size_t k = 0; k < segs; ++k) {
                const std::uint32_t end = u16(st + 14 + 2 * k);
                const std::uint32_t start = u16(st + 16 + 2 * segs + 2 * k);
                for (std::uint32_t c = start; c <= end && c != 0xffff; ++c) cps.insert(c);
            }
        }
        return cps;
    };
    const std::filesystem::path fonts = SUPPLE_GUI_FONTS_DIR;
    const auto regular = coverage(fonts / "Inter-Regular.ttf");
    const auto bold = coverage(fonts / "Inter-SemiBold.ttf");
    REQUIRE(regular.count('A'));
    // The code points in a string literal: UTF-8 bytes and \uXXXX escapes.
    auto codePoints = [](std::string_view s) {
        std::vector<std::uint32_t> out;
        for (std::size_t i = 0; i < s.size();) {
            const auto b = static_cast<unsigned char>(s[i]);
            if (b == '\\' && i + 1 < s.size()) {
                if (s[i + 1] == 'u' && i + 6 <= s.size())
                    out.push_back(static_cast<std::uint32_t>(
                        std::stoul(std::string(s.substr(i + 2, 4)), nullptr, 16)));
                i += s[i + 1] == 'u' ? 6 : 2;
            } else if (b >= 0x80) {
                const int extra = b >= 0xf0 ? 3 : b >= 0xe0 ? 2 : 1;
                std::uint32_t c = b & (0x3f >> extra);
                for (int k = 1; k <= extra && i + k < s.size(); ++k)
                    c = c << 6 | (static_cast<unsigned char>(s[i + k]) & 0x3f);
                out.push_back(c);
                i += 1 + extra;
            } else {
                ++i;
            }
        }
        return out;
    };
    const std::filesystem::path gui =
        std::filesystem::path(SUPPLE_GUI_GOLDEN_DIR).parent_path().parent_path();
    std::size_t scanned = 0;
    std::vector<std::string> missing;
    for (const auto& e : std::filesystem::recursive_directory_iterator(gui)) {
        const auto ext = e.path().extension();
        if (!e.is_regular_file() || (ext != ".cpp" && ext != ".h")) continue;
        if (e.path().generic_string().find("/tests/") != std::string::npos) continue;
        std::ifstream in(e.path());
        std::string line;
        for (int n = 1; std::getline(in, line); ++n) {
            line = line.substr(0, line.find("//"));  // comments are not shown
            for (std::size_t q = line.find('"'); q != std::string::npos;) {
                std::size_t end = q + 1;
                while (end < line.size() && line[end] != '"') end += line[end] == '\\' ? 2 : 1;
                if (end >= line.size()) break;
                for (std::uint32_t c :
                     codePoints(std::string_view(line).substr(q + 1, end - q - 1)))
                    if (c >= 0x80 && (!regular.count(c) || !bold.count(c))) {
                        char hex[16];
                        std::snprintf(hex, sizeof hex, " U+%04X", static_cast<unsigned>(c));
                        missing.push_back(e.path().filename().string() + ":" + std::to_string(n) +
                                          hex);
                    }
                q = line.find('"', end + 1);
            }
            ++scanned;
        }
    }
    CHECK(scanned > 10000);
    INFO("missing from Inter: " << [&] {
        std::string all;
        for (const auto& m : missing) all += m + "; ";
        return all;
    }());
    CHECK(missing.empty());
}

// The user's word is "track"; channel, buss and master are its types. "Strip"
// is the mixer's picture of a track in the code and the spec, and is not said
// in the UI: no string with a space in it (a label, a message, a tooltip:
// ids have none) holds the word.
TEST_CASE("the GUI's strings say track, never strip") {
    const std::filesystem::path gui =
        std::filesystem::path(SUPPLE_GUI_GOLDEN_DIR).parent_path().parent_path();
    std::size_t scanned = 0;
    std::vector<std::string> found;
    auto word = [](std::string text, const std::string& w) {
        for (char& ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        auto letter = [&](std::size_t i) {
            return i < text.size() && std::isalpha(static_cast<unsigned char>(text[i]));
        };
        for (std::size_t at = text.find(w); at != std::string::npos; at = text.find(w, at + 1)) {
            std::size_t end = at + w.size();
            if (end < text.size() && text[end] == 's') ++end;  // the plural
            if ((at == 0 || !letter(at - 1)) && !letter(end)) return true;
        }
        return false;
    };
    for (const auto& e : std::filesystem::recursive_directory_iterator(gui)) {
        const auto ext = e.path().extension();
        if (!e.is_regular_file() || (ext != ".cpp" && ext != ".h")) continue;
        if (e.path().generic_string().find("/tests/") != std::string::npos) continue;
        std::ifstream in(e.path());
        std::string line;
        for (int n = 1; std::getline(in, line); ++n) {
            line = line.substr(0, line.find("//"));  // comments are not shown
            for (std::size_t q = line.find('"'); q != std::string::npos;) {
                std::size_t end = q + 1;
                while (end < line.size() && line[end] != '"') end += line[end] == '\\' ? 2 : 1;
                if (end >= line.size()) break;
                const std::string text = line.substr(q + 1, end - q - 1);
                ++scanned;
                if (text.find(' ') != std::string::npos && word(text, "strip"))
                    found.push_back(e.path().filename().string() + ":" + std::to_string(n) + ": " +
                                    text);
                q = line.find('"', end + 1);
            }
        }
    }
    CHECK(scanned > 1000);
    for (const std::string& f : found) FAIL_CHECK(f);
}

TEST_CASE("edit.delete removes the launcher's selected clips in one undo step") {
    App a;
    if (!a.ok) return;
    const cmd::Origin origin{cmd::Origin::Type::Test, "t", {}};
    a.exec("track.add", R"({"type":"channel"})", origin);
    a.exec("scene.add", "{}", origin);
    a.exec("scene.add", "{}", origin);
    a.exec("clip.add", R"({"track":"tr_1","scene":"sc_1","notation":"voice midi; 1: c4:q r:*"})",
           origin);
    a.exec("clip.add", R"({"track":"tr_1","scene":"sc_2","notation":"voice midi; 1: d4:q r:*"})",
           origin);
    // Tracks selected last: Delete would take them; a launcher click hands it the clips.
    a.selection.selectTracks(ids({"tr_1"}));
    a.selection.selectClips(ids({"cl_1", "cl_2"}));
    const std::size_t tracks = a.app->head().tracks.size();
    REQUIRE(a.actions->run("edit.delete"));
    CHECK(a.app->head().clips.size() == 0);
    CHECK(a.app->head().tracks.size() == tracks);  // the track stays
    CHECK(a.selection.clips().empty());
    a.exec("history.undo", "{}", origin);
    CHECK(a.app->head().clips.size() == 2);  // both back in one step
    // A launcher click that left no clip selected (an empty cell): Delete
    // removes nothing, not the items selected before on the timeline.
    a.exec("item.add", R"({"track":"tr_1","position":0,"notation":"voice v; 1: c4:q r:*"})",
           origin);
    a.selection.selectItems(ids({"it_1"}));
    a.selection.selectClips({});
    (void)a.actions->run("edit.delete");
    CHECK(a.app->head().items.size() == 1);
    CHECK(a.app->head().clips.size() == 2);
}

TEST_CASE("the FX window's lane lookup finds an envelope added by the parameter's id") {
    // On a semantic plug-in an envelope named by id is stored by its key, so
    // the window's lookup by key finds it, and showing or hiding the lane edits
    // it instead of adding another.
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-lane-test-" + std::to_string(testProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    struct Cleanup {  // declared first, so removed after the engine
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } cleanup{dir};
    engine::AppOptions options;
    options.workdir = dir;
    options.pluginPath.push_back(FIXTURE_CLAP_PATH);
    auto created = requireValue(engine::EngineApp::create(options));
    auto& app = *created;
    auto registry = engine::engineCommands();
    cmd::Dispatcher dispatcher(registry, app);
    const cmd::Origin origin{cmd::Origin::Type::Ui, "test", {}};
    auto exec = [&](const char* command, json::Value args) {
        return requireValue(dispatcher.execute({command, std::move(args), origin}));
    };
    exec("track.add", *json::parse(R"({"type": "channel"})"));
    const auto fx = *model::Id::parse(
        exec("fx.add",
             *json::parse(R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})"))["fx"]
            .asString());
    json::Value add = *json::parse(R"({"param": "0", "points": [{"beat": 0, "value": 0.5}]})");
    add["fx"] = fx.str();
    exec("env.add", std::move(add));
    gui::Notices notices;
    gui::UiCommands commands(app, dispatcher, notices);
    const model::EnvTarget byKey{fx, "gain"};
    CHECK(gui::laneShown(app.head(), byKey));
    auto envArgs = json::Value::object({{"fx", fx.str()}});
    REQUIRE(gui::setLaneShown(commands, byKey, false, envArgs, 0.0));
    CHECK_FALSE(gui::laneShown(app.head(), byKey));
    REQUIRE(gui::setLaneShown(commands, byKey, true, envArgs, 0.0));
    CHECK(gui::laneShown(app.head(), byKey));
    CHECK(app.head().envelopes.size() == 1);
}
