// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The app as a whole: the command line, the window with every part in it, its
// frame loop, what the project's UI file keeps, and the actions and edits
// that need more than one part.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "app_fixture.h"
#include "generated_media.h"
#include "shell/edit_runner.h"
#include "shell/generate.h"
#include "shell/options.h"
#include "shell/ui_persistence.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/host/instance.h"
#include "supple/host/scan.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/shortcut.h"
#include "supple/ui/text_field.h"
#include "supple/views/launcher.h"
#include "transport/transport_bar.h"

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
    CHECK(a.node("mixer.name.tr_1").valueText() == "Piano");
    REQUIRE(a->midi.open("it_1"));
    a.frame();
    CHECK(a->root.find("midi.editor")->visibleInTree());
}

TEST_CASE("the window has its keys, and every key, menu and shortcut runs an action there is") {
    WholeApp a("whole-app", 1400, 900);
    if (!a) return;
    const auto shown = [&](std::initializer_list<const char*> keys) {
        for (const char* id : keys) {
            const ui::Node& key = a.node(id);
            CHECK_MESSAGE(key.visibleInTree(), id);
            CHECK_MESSAGE((key.bounds().w > 0 && key.bounds().h > 0), id);
            CHECK_MESSAGE(key.interactive, id);
        }
    };
    const actions::ActionRegistry& known = a->actions.registry();
    const std::function<void(const ui::Node&)> check = [&](const ui::Node& node) {
        if (!node.hint.action.empty())
            CHECK_MESSAGE(known.find(node.hint.action), node.id() << ": " << node.hint.action);
        for (const auto& child : node.children()) check(*child);
    };
    shown({"arrange.empty.add", "arrange.empty.ui.file.import", "arrange.empty.ui.file.open"});
    check(*a->root.content());
    addItem(a);
    a->actions.run("ui.mixer");
    a.frame();
    shown({"tool.history.undo",
           "tool.history.redo",
           "tool.ui.actions",
           "chrome.sidebar",
           "transport.open",
           "transport.save",
           "transport.start",
           "transport.play",
           "transport.record",
           "transport.loop",
           "transport.punch",
           "transport.metronome",
           "transport.count",
           "transport.follow",
           "transport.render",
           "tcp-header.add",
           "tcp-header.mixer",
           "tcp-header.racks",
           "tcp-header.chords",
           "tcp-header.clips",
           "mixer.close",
           "status.ui.inspector",
           "status.ui.browser",
           "status.ui.history",
           "status.ui.arrange.zoom_out",
           "status.ui.arrange.zoom_in"});
    CHECK(a.node("chrome.engine").interactive);
    check(*a->root.content());

    // What the transport's and an input's menu, and the piano roll's Scores key run.
    for (const char* id :
         {"ui.master.envelopes", "ui.sync.settings", "ui.rack.add", "ui.music.update"})
        CHECK_MESSAGE(known.find(id), id);
    const auto bars = gui::ChromeLayout::defaults();
    for (const auto& menu : bars.menus)
        for (const std::string& id : menu.items)
            CHECK_MESSAGE((id == "-" || known.find(id)), menu.title << ": " << id);
    const auto keys = actions::Keymap::defaults();
    for (const actions::Binding& binding : keys.bindings())
        CHECK_MESSAGE(known.find(binding.action), binding.section << ": " << binding.action);
}

TEST_CASE("the whole window looks as it should with a generated session and the mixer open") {
    WholeApp a("whole-app", 1400, 900);
    if (!a) return;
    gui::test::linkGeneratedMedia(a->app->mediaDir());
    REQUIRE(gui::generateSession(a->dispatcher, a->app->mediaDir(), 6));
    a.frame();
    // The waveforms in view are read on a thread of their own.
    const auto ready = [&] {
        const auto now = a->peaks.stats();
        return now.built + now.loaded + now.failed >= 6;
    };
    const auto patience = std::chrono::steady_clock::now() + std::chrono::minutes(1);
    while (!ready() && std::chrono::steady_clock::now() < patience)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    REQUIRE(ready());
    a->actions.run("ui.mixer");
    a.frame();
    gui::test::golden(a->root, "whole-window.png", 48, 0.005, 0.1);
}

TEST_CASE(
    "a key a plug-in's editor has no use for runs the app's shortcut, and none of the "
    "arrangement's") {
    WholeApp a;
    if (!a) return;
    addItem(a);
    a->selection.selectItems(ids({"it_1"}));
    a.exec("engine.start", R"({"backend":"dummy"})");
    const std::filesystem::path path = FIXTURE_CLAP_PATH;
    host::ScanOptions scan;
    scan.forceInProcess = true;
    const auto found = requireValue(host::scan(std::span(&path, 1), scan));
    const auto info = std::ranges::find(found, "com.suppleaudio.test.edge", &host::PluginInfo::id);
    REQUIRE(info != found.end());
    const auto instance = requireValue(host::Instance::create(*info, {}));
    REQUIRE(instance->loadState(std::array<std::uint8_t, 4>{56, 0, 0, 0}));
    // Offscreen no window can take a plug-in's view; the fixture's editor draws nothing.
    a->editors.parentOf = [](const gui::Window&) {
        return NativeWindow{nativeWindowKind(), 0x1234};
    };
    REQUIRE(a->editors.open(*instance, "The edge"));
    const auto playing = [&] { return a.exec("transport.get")["playing"].asBool(); };
    const auto becomes = [&](bool on) {
        const auto patience = std::chrono::steady_clock::now() + std::chrono::minutes(1);
        while (playing() != on && std::chrono::steady_clock::now() < patience)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return playing() == on;
    };
    // Its editor hands over a Space and a key nothing is bound to as it opens.
    REQUIRE_FALSE(playing());
    a->editors.service();
    CHECK(a->editors.keysWaiting());
    a.frame();
    CHECK_FALSE(a->editors.keysWaiting());
    CHECK(becomes(true));

    // Keys that come to its window itself.
    SDL_WindowID id = 0;
    int count = 0;
    SDL_Window** all = SDL_GetWindows(&count);
    for (int i = 0; i < count; ++i)
        if (std::string_view(SDL_GetWindowTitle(all[i])) == "The edge")
            id = SDL_GetWindowID(all[i]);
    SDL_free(all);
    REQUIRE(id != 0);
    const auto press = [&](SDL_Keycode key, SDL_Keymod mods = SDL_KMOD_NONE) {
        SDL_Event e{};
        e.type = SDL_EVENT_KEY_DOWN;
        e.key.windowID = id;
        e.key.key = key;
        e.key.mod = mods;
        CHECK(a->editors.handle(e));  // the main window's focus never sees it
        a.frame();
    };
    press(SDLK_SPACE);
    CHECK(becomes(false));
    REQUIRE(texts(a->selection.items()) == std::vector<std::string>{"it_1"});
    for (const SDL_Keycode key : {SDLK_DELETE, SDLK_S, SDLK_M}) press(key);
    CHECK(itemIds(a) == std::vector<std::string>{"it_1"});
    CHECK(a->app->head().markers.empty());
#if defined(__APPLE__)
    constexpr SDL_Keymod kShortcut = SDL_KMOD_LGUI;
#else
    constexpr SDL_Keymod kShortcut = SDL_KMOD_LCTRL;
#endif
    press(SDLK_Z, kShortcut);
    CHECK(itemIds(a).empty());
    press(SDLK_Z, static_cast<SDL_Keymod>(kShortcut | SDL_KMOD_LSHIFT));
    CHECK(itemIds(a) == std::vector<std::string>{"it_1"});
    // What is typed and clicked there stays there.
    SDL_Event other{};
    other.type = SDL_EVENT_TEXT_INPUT;
    other.text.windowID = id;
    other.text.text = " ";
    CHECK(a->editors.handle(other));
    other = {};
    other.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    other.button.windowID = id;
    CHECK(a->editors.handle(other));
    CHECK_FALSE(a->editors.keysWaiting());
    a->editors.closeAll();
}

TEST_CASE("--generate starts with its session, and no question about leaving it") {
    gui::test::ScratchDir scratch("generated-app");
    gui::Options options;
    options.offscreen = true;
    options.serve = false;
    options.audio = "none";
    options.workdir = scratch.path;
    options.pluginPath = {scratch.path};  // none to look for
    options.generate = 1;
    auto app = gui::Application::create(std::move(options));
    if (!gui::test::offscreenStarted(app)) return;
    CHECK((*app)->app->head().items.size() == 2);
    CHECK_FALSE((*app)->files.unsaved.dirty());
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

TEST_CASE("a save in the background keeps the layout, also when another project follows it") {
    WholeApp a;
    if (!a) return;
    addItem(a);
    const auto project = a.scratch.path / "song" / "song.json";
    a->selection.selectItems(ids({"it_1"}));
    a->files.saveAs(project, false, [&] { a->actions.run("ui.file.new"); });
    REQUIRE(a->app->finishSave());
    a.frame();
    CHECK(a.note() == "Saved song.json");
    CHECK(a->app->projectPath() == project);
    a.frame();  // what follows a save is a pass of its own
    CHECK(a->app->projectPath().empty());
    CHECK(a->app->head().items.size() == 0);
    // The layout that is beside the project is its own, not the new one's.
    a.restart(project);
    REQUIRE(a);
    CHECK(texts(a->selection.items()) == std::vector<std::string>{"it_1"});
}

TEST_CASE("a template or a recovery leaves the UI file of the project it replaces as it was") {
    WholeApp a;
    if (!a) return;
    addItem(a);
    const auto project = a.scratch.path / "song" / "song.json";
    a.exec("project.save", json::writeCompact(json::Value::object({{"path", project.string()}})));
    a.exec("project.template.save", R"({"name":"Band"})");
    a->selection.selectItems(ids({"it_1"}));
    REQUIRE(a->state.flush(project));
    // As a menu does it: from input, so the loop sees which command runs.
    a->loop.input([&] {
        REQUIRE(
            a->dispatcher.execute({"project.template.load", json::Value::object({{"name", "Band"}}),
                                   cmd::Origin::gui()}));
    });
    a.frame();
    CHECK(a->app->projectPath() != project);
    const auto kept =
        requireValue(json::parse(requireValue(readTextFile(gui::UiPersistence::fileFor(project)))));
    REQUIRE(kept.find("selection")->find("items")->asArray().size() == 1);
    CHECK(kept.find("selection")->find("items")->asArray()[0].asString() == "it_1");
}

TEST_CASE("with audio stopped, an import lands at the playhead that shows, as a paste does") {
    WholeApp a;
    if (!a) return;
    REQUIRE_FALSE(a->app->engine());
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(1, std::vector<float>(4800, 0.25f));
    const auto file = a.scratch.path / "tone.wav";
    REQUIRE(audio::writeWav(file, tone));
    a.exec("transport.seek", R"({"beat":4})");
    a->files.import({file});
    while (!a->audioEdit.underway().empty()) a.frame();
    const auto items = itemIds(a);
    REQUIRE(items.size() == 1);
    CHECK(a->app->head().items.find(*model::Id::parse(items[0]))->position == doctest::Approx(4));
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

TEST_CASE("automation follows items until the Item menu says not to, also after a restart") {
    WholeApp a;
    if (!a) return;
    addItem(a);
    a.exec(
        "env.add",
        R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":0},{"beat":2,"value":-12},{"beat":4,"value":0}]})");
    const auto points = [&] { return a->app->head().envelopes.begin()->value->points.size(); };
    const auto duplicate = [&] {
        a->gestures().select({a->app->head().items.begin()->id});
        const auto steps = a->app->versions().history(100).size();
        REQUIRE(a->actions.tryRun("ui.item.duplicate"));
        a.frame();
        CHECK(a->app->versions().history(100).size() == steps + 1);
    };
    REQUIRE(points() == 3);
    duplicate();
    CHECK(points() > 3);
    a.exec("history.undo");
    REQUIRE(a->root.click("menu.Item"));
    a.frame();
    gui::test::snapshot(a->root, "item-menu-automation.png");
    a->root.closePopups();
    // Its start, typed into the inspector, takes the curve to bar 9.
    a->gestures().select({a->app->head().items.begin()->id});
    a->side.show("inspector");
    a.frame();
    const auto type = [&](const char* start) {
        REQUIRE(a->root.click("inspector.start"));
        auto* field = dynamic_cast<ui::TextField*>(a->root.find("inspector.start"));
        REQUIRE(field);
        field->setText(start);
        a.key("Return");
        a->root.focus(nullptr);
    };
    const auto lowest = [&] {
        const auto& all = a->app->head().envelopes.begin()->value->points;
        return std::ranges::min_element(all, {}, &model::EnvPoint::value)->pos;
    };
    type("9");
    CHECK(lowest() == 34);
    a.exec("history.undo");
    CHECK(points() == 3);
    REQUIRE(a->actions.tryRun("ui.item.automation_follows"));
    type("9");
    CHECK(lowest() == 2);
    a.exec("history.undo");
    duplicate();
    CHECK(points() == 3);
    a.restart();
    REQUIRE(a);
    CHECK_FALSE(a->gestures().automationFollows);
}

TEST_CASE("the clipboard keys take what was pressed last: clips, automation points or items") {
    WholeApp a;
    if (!a) return;
    addItem(a);
    const auto before = itemIds(a);
    REQUIRE(before.size() == 1);
    a->gestures().select({*model::Id::parse(before[0])});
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
    REQUIRE(a->actions.tryRun("ui.item.cut"));
    CHECK(a.note().find("Cut 1 clip") != std::string::npos);
    CHECK(a->app->head().clips.size() == 1);
    CHECK(itemIds(a).size() == 2);
}

TEST_CASE("the launcher keeps the keys once its last clip is gone, until a press on the lanes") {
    WholeApp a;
    if (!a) return;
    addItem(a);
    const model::Id item = a->app->head().items.begin()->id;
    a.exec("scene.add", R"({"name":"A"})");
    a.exec("clip.add", R"({"track":"tr_1","scene":"sc_1","notation":"1: C4:w"})");
    const model::Id clip = a->app->head().clips.begin()->id;
    auto press = [&](ui::Point p, int button = 1, unsigned mods = 0) {
        for (const auto type : {ui::PointerEvent::Type::Down, ui::PointerEvent::Type::Up}) {
            ui::PointerEvent e;
            e.type = type;
            e.pos = p;
            e.button = button;
            e.mods = mods;
            a->root.pointer(e);
        }
        a.frame();
    };
    views::LauncherPane& pane = a->arrange().launcherPane();
    REQUIRE(pane.visible);
    const ui::Rect body = views::LauncherPane::bodyRect(pane.cellRect(0, 0));
    const ui::Point onClip{body.x + body.w / 2, body.y + body.h / 2};
    // Deleted from its menu. Delete then finds no clip, and spares the item
    // that was selected before.
    a->gestures().select({item});
    press(onClip, 3);
    const auto rows = ui::menuItems(a.node("launcher.clip.menu"));
    const auto row = std::ranges::find(rows, "Delete", &ui::MenuItem::label);
    REQUIRE(row != rows.end());
    const auto run = row->run;  // the rows go with their menu
    a->root.closePopups();
    run();
    a.frame();
    CHECK(a->app->head().clips.empty());
    a.key("Delete");
    CHECK(a->app->head().items.size() == 1);
    // Taken back with Ctrl: the same.
    a.exec("history.undo");
    REQUIRE(a->app->head().clips.find(clip));
    a->gestures().select({item});
    press(onClip, 1, ui::kCtrl);
    CHECK(a->selection.hasClip(clip));
    press(onClip, 1, ui::kCtrl);
    CHECK(a->selection.clips().empty());
    a.key("Delete");
    CHECK(a->app->head().items.size() == 1);
    CHECK(a->app->head().clips.size() == 1);
    // Deleted with the key, then a press on empty lanes: a paste goes there.
    a->gestures().select({item});
    REQUIRE(a->actions.tryRun("ui.item.copy"));
    press(onClip);
    a.key("Delete");
    CHECK(a->app->head().clips.empty());
    const ui::Rect lanes = a->arrange().lanes().bounds();
    press({lanes.right() - 20, lanes.bottom() - 20});
    a.key("Ctrl+V");
    CHECK(a->app->head().items.size() == 2);
}

TEST_CASE("markers and regions: the actions step to the previous and next start") {
    WholeApp a;
    if (!a) return;
    a.exec("marker.add", R"({"pos":4,"name":"Verse"})");  // 2 s and 6 s at 120 BPM
    a.exec("marker.add", R"({"pos":12,"name":"Chorus"})");
    a.exec("transport.seek", R"({"seconds":3})");
    const auto to = [&](const char* action) {
        a->loop.input([&] { REQUIRE(a->actions.tryRun(action)); });
        a.frame();
        return a->arrange().playhead();
    };
    CHECK(to("ui.marker.next") == doctest::Approx(6));
    CHECK(to("ui.marker.next") == doctest::Approx(6));  // none after it
    CHECK(to("ui.marker.prev") == doctest::Approx(2));
}

TEST_CASE("without an audio device the playhead goes where it is sent, and stays there") {
    WholeApp a;
    if (!a) return;
    REQUIRE_FALSE(a->app->engine());
    a.exec("track.add");
    a.exec("item.add", R"({"track":"tr_1","bar":1,"notation":"voice a; 1: C4:w | C4:w | C4:w"})");
    a.exec("marker.add", R"({"pos":4,"name":"Verse"})");
    const auto stands = [&](double seconds) {
        for (int pass = 0; pass < 3; ++pass) a->loop.sync(true);
        a.frame();
        CHECK(a->arrange().playhead() == doctest::Approx(seconds));
        CHECK(a.exec("transport.get")["seconds"].asDouble() == doctest::Approx(seconds));
    };
    REQUIRE(a->actions.tryRun("ui.marker.next"));
    stands(2);
    CHECK(a.node("transport.position").valueText().starts_with("2.1."));
    a.key("Home");
    stands(0);
    REQUIRE(a->actions.tryRun("transport.seek:end"));
    stands(6);
    a.click("transport.start");
    stands(0);
    a.exec("transport.seek", R"({"bar":3})");
    stands(4);
    // A click on the ruler's top row.
    const ui::Rect ruler = a->arrange().ruler().bounds();
    const ui::Point at{a->arrange().xAt(1), ruler.y + 10};
    for (const auto type : {ui::PointerEvent::Type::Down, ui::PointerEvent::Type::Up})
        a->root.pointer({type, at, 1});
    stands(1);
    REQUIRE(a->actions.tryRun("ui.marker.add"));  // at the playhead
    const auto& markers = a->app->head().markers;
    CHECK(std::ranges::any_of(markers, [](const auto& m) { return m.value->pos == 2; }));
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

TEST_CASE("audio device: the app's wiring says Refresh's refusals in the status line") {
    WholeApp a;
    if (!a) return;
    gui::AudioDeviceDialog& audio = a->audioDevice;
    gui::AudioDeviceSettings native;
    native.backend = "portaudio";  // on every system
    REQUIRE(audio.apply(native));
    const cmd::Origin test{cmd::Origin::Type::Test, "t", {}};
    bool refuse = false;
    audio.enumerate = [] {
        return Result<std::vector<engine::AudioDevice>>(std::vector<engine::AudioDevice>{});
    };
    audio.startEngine = [&](const json::Value& args) -> Result<json::Value> {
        if (refuse)
            return Error("backend.device.not_found", "device was not found", "/output_device",
                         "choose an exact name from engine.devices");
        json::Value dummy = json::Value::object();  // a device-free engine stands in
        dummy["backend"] = "dummy";
        dummy["block"] = args.find("block")->asInt();
        return a->dispatcher.execute({"engine.start", dummy, test});
    };
    audio.stopEngine = [&] {
        (void)a->dispatcher.execute({"engine.stop", json::Value::object(), test});
    };
    REQUIRE(audio.start());
    auto status = [&] {
        a.frame();
        const ui::Node* line = a->root.find("status");
        return line ? line->valueText() : std::string();
    };
    // The Capture toggle armed: Refresh is off, refused, and says why there.
    REQUIRE(a->shell.capture().set(true));
    CHECK_FALSE(audio.refreshBlocked().empty());
    const Status held = audio.rescan();
    REQUIRE_FALSE(held);
    CHECK(held.error().code == "audio.capture");
    // What the line shows, and the note behind it, which a hint can cover.
    const std::string refusal = status();
    CAPTURE(refusal);
    CAPTURE(a.note());
    CHECK(refusal.find("off while the launcher captures") != std::string::npos);
    REQUIRE(a->app->backend() != nullptr);  // nothing was stopped
    REQUIRE(a->shell.capture().set(false));
    CHECK(audio.refreshBlocked().empty());
    // A refused start: the command's message in the status line.
    refuse = true;
    CHECK_FALSE(audio.rescan());
    // In the dialog's words with a next step; the command hint is not shown.
    INFO(status());
    CHECK(status().find("The default output device was not found. Choose another device") !=
          std::string::npos);
    CHECK(status().find("engine.devices") == std::string::npos);
    CHECK(a->app->backend() == nullptr);
    // The status line names ids at once, not from the next sync.
    a->shell.setStatus("no track tr_99");
    CHECK(a->root.find("status")->valueText() == "no track a removed track");
}

// The status line says what the pointer rests on, and the
// keys that do the same.
TEST_CASE("the status line names the control under the pointer and its keys") {
    WholeApp a;
    if (!a) return;
    a.key("Ctrl+T");  // a channel
    const ui::Node* status = a->root.find("status");
    REQUIRE(status);
    const std::string plain = status->valueText();  // the counts alone
    CHECK(plain.find("1 track") != std::string::npos);
    std::optional<model::Id> track;
    for (const auto& e : a->app->head().tracks)
        if (e.value->type == model::StripType::Channel) track = e.id;
    REQUIRE(track);
    auto& tcp = a->shell.arrange()->tcpPanel();
    // The pointer comes to rest on a node; what the line then says after the counts.
    auto rest = [&](const ui::Node* n) {
        REQUIRE(n);
        const ui::Rect b = n->bounds();
        a->root.pointer({ui::PointerEvent::Type::Move, {b.x + b.w / 2, b.y + b.h / 2}});
        a.frame();
        const std::string text = status->valueText();
        REQUIRE(text.starts_with(plain));
        return text.substr(plain.size());
    };

    // A row's buttons have names of their own.
    CHECK(rest(tcp.controlNode(*track, "mute")) == " · Mute");
    gui::test::snapshot(a->root, "status-names-1-mute.png");
    CHECK(rest(tcp.controlNode(*track, "solo")) == " · Solo");
    CHECK(rest(tcp.controlNode(*track, "polarity")) == " · Invert polarity");
    CHECK(rest(tcp.controlNode(*track, "arm")) == " · Arm for recording");
    CHECK(rest(tcp.controlNode(*track, "fader")) == " · Volume");
    CHECK(rest(tcp.controlNode(*track, "env")) == " · Automation lanes");
    // The monitor button says its mode, and the mode a click leaves it in.
    const ui::Node* monitor = tcp.controlNode(*track, "monitor");
    const std::string before = rest(monitor);
    CHECK(before == " · Monitor the input: " + monitor->valueText());
    const ui::Rect mb = monitor->bounds();
    a->root.pointer({ui::PointerEvent::Type::Down, {mb.x + mb.w / 2, mb.y + mb.h / 2}, 1});
    a->root.pointer({ui::PointerEvent::Type::Up, {mb.x + mb.w / 2, mb.y + mb.h / 2}, 1});
    a.frame();
    CHECK(status->valueText() == plain.substr(0, plain.find("version")) + "version " +
                                     std::to_string(a->app->head().version) +
                                     " · Monitor the input: " + monitor->valueText());
    CHECK(status->valueText().substr(status->valueText().find(" · ")) != before);
    const std::string counts = status->valueText().substr(0, status->valueText().find(" · "));
    auto after = [&](const ui::Node* n) {
        REQUIRE(n);
        const ui::Rect b = n->bounds();
        a->root.pointer({ui::PointerEvent::Type::Move, {b.x + b.w / 2, b.y + b.h / 2}});
        a.frame();
        const std::string text = status->valueText();
        REQUIRE(text.starts_with(counts));
        return text.substr(counts.size());
    };

    // A button that runs an action says the action's name and every key bound to it.
    CHECK(after(a->root.find("transport.play")) == " · Transport: play/stop (Space)");
    gui::test::snapshot(a->root, "status-names-2-play.png");
    CHECK(after(a->root.find("transport.start")) == " · Transport: go to start (Home, W)");
    // The primary modifier is said as the platform says it (Cmd on macOS).
    CHECK(after(a->root.find("tool.history.undo")) ==
          " · " + a->actions.registry().find("history.undo")->name +
              ui::shortcutLabel(" (Ctrl+Z)"));
    CHECK(after(a->root.find("tcp-header.mixer")) ==
          ui::shortcutLabel(" · View: mixer (Ctrl+M, Alt+D)"));
    CHECK(after(a->root.find("tcp-header.add")) == " · Add a track");
    // A row's button that an action can also reach says the keys once they are bound.
    CHECK(after(tcp.controlNode(*track, "fx")) == " · Plug-in chain");
    CHECK(after(a->root.find("transport.metronome")) == " · Metronome · Right-click for its level");

    // Off every named control the line is as it was: the counts, then the last note.
    CHECK(after(a->root.find("transport.position")) == "");
    a->shell.setStatus("Saved");
    CHECK(after(a->root.find("transport.position")) == " · Saved");
    // A name takes the note's place while the pointer rests on its control…
    CHECK(after(tcp.controlNode(*track, "solo")) == " · Solo");
    // …but a note that arrives while it rests there shows (a press's error is
    // not hidden behind the button's name), until the pointer goes elsewhere.
    a->shell.setStatus("Solo failed");
    CHECK(after(tcp.controlNode(*track, "solo")) == " · Solo failed");
    CHECK(after(tcp.controlNode(*track, "mute")) == " · Mute");
    CHECK(after(a->root.find("transport.position")) == " · Solo failed");
    // A carried thing (a drag with its own cursor) is not a pointer at rest.
    CHECK(after(tcp.controlNode(*track, "mute")) == " · Mute");
    a->root.setDragCursor(ui::Cursor::Move);
    a->shell.sync();
    CHECK(status->valueText() == counts + " · Solo failed");
    a->root.setDragCursor(std::nullopt);
    a->shell.sync();
    CHECK(status->valueText() == counts + " · Mute");
}

TEST_CASE("preferences move the transport immediately and keep its position across designs") {
    WholeApp a("whole-app", 880, 600);
    if (!a) return;
    auto* deck = a->root.find("transport");
    REQUIRE(deck);
    const float top = deck->bounds().y;  // under the menus
    const auto file = a->appearanceFile;
    a->setDesign(ui::Design::Linen);
    a->actions.invoke("ui.preferences");
    a.frame();
    REQUIRE(a->root.click("prefs.transport.bottom"));
    a.frame();
    REQUIRE(a->root.find("prefs.transport.bottom"));  // still open
    CHECK(deck->bounds().bottom() == a->root.find("status")->bounds().y);
    CHECK(gui::Appearance::load(file)->transportAtBottom);
    CHECK(gui::Appearance::load(file)->design == ui::Design::Linen);
    a->root.closePopups();
    a->setDesign(ui::Design::Ochre);
    a->mainWindow.window->setSize(480, 400);
    a.frame();
    CHECK(deck == a->root.find("transport"));
    CHECK(deck->bounds().bottom() == a->root.find("status")->bounds().y);
    a->actions.invoke("ui.preferences");
    a.frame();
    REQUIRE(a->root.click("prefs.transport.top"));
    a.frame();
    CHECK_FALSE(gui::Appearance::load(file)->transportAtBottom);
    CHECK(deck->bounds().y == top);
    a->root.closePopups();
}

TEST_CASE("the top bar shows the engine readout left of the Sidebar button") {
    WholeApp a("whole-app", 1200, 800);
    if (!a) return;
    gui::Chrome& chrome = a->chrome;
    auto text = [&](const char* id) {
        auto* label = dynamic_cast<ui::Label*>(a->root.find(id));
        REQUIRE(label);
        return label->text();
    };
    const gui::EngineReadout now = gui::engineReadout(a->app->engineStatus());
    CHECK(text("chrome.engine") == now.format);
    CHECK(text("chrome.engine.problems") == now.problems);
    CHECK_FALSE(a->root.find("transport.engine"));

    // Warnings, then the format, then the Sidebar button at the bar's end.
    chrome.setEngineReadout("48 kHz \xc2\xb7 256 samples", "2 dropouts");
    a->root.frame(false);  // drawn alone: a pass would set the engine's own again
    CHECK(text("chrome.engine") == "48 kHz \xc2\xb7 256 samples");
    CHECK(text("chrome.engine.problems") == "2 dropouts");
    auto bounds = [&](const char* id) {
        const ui::Node* n = a->root.find(id);
        REQUIRE(n);
        return n->bounds();
    };
    const ui::Rect bar = bounds("chrome"), problems = bounds("chrome.engine.problems"),
                   format = bounds("chrome.engine"), sidebar = bounds("chrome.sidebar");
    CHECK(problems.right() < format.x);
    CHECK(format.x - problems.right() >= 8);
    CHECK(format.right() < sidebar.x);
    CHECK(sidebar.x - format.right() >= 10);
    CHECK(sidebar.x - format.right() <= 16);  // beside it, not floating
    CHECK(bar.right() - sidebar.right() <= 8.5f);
    CHECK(problems.x > bounds("tool.ui.actions").right());
    // One centre line with the bar's buttons.
    auto middle = [](const ui::Rect& r) { return r.y + r.h / 2; };
    CHECK(std::abs(middle(format) - middle(sidebar)) <= 1.0f);
    CHECK(std::abs(middle(problems) - middle(sidebar)) <= 1.0f);
    // The same text again changes nothing.
    a->root.frame(false);
    chrome.setEngineReadout("48 kHz \xc2\xb7 256 samples", "2 dropouts");
    CHECK_FALSE(a->root.wantsFrame());
    // An edit of the toolbar or a menu source rebuilds the bar: the readout stays.
    chrome.toggleToolbar("track.add:buss");
    a->root.frame(false);
    CHECK(text("chrome.engine") == "48 kHz \xc2\xb7 256 samples");
    CHECK(text("chrome.engine.problems") == "2 dropouts");
    chrome.setMenuSource("Item", [] { return std::vector<ui::MenuItem>{}; });
    a->root.frame(false);
    CHECK(text("chrome.engine") == "48 kHz \xc2\xb7 256 samples");
    CHECK(bounds("chrome.engine").right() < bounds("chrome.sidebar").x);
    // All well: no warnings, and no gap kept for them.
    chrome.setEngineReadout("48 kHz \xc2\xb7 256 samples", "");
    a->root.frame(false);
    CHECK(text("chrome.engine.problems").empty());
    CHECK_FALSE(a->root.find("chrome.engine.gap")->visible);
    // Stopped: the warning alone.
    chrome.setEngineReadout("", "Audio stopped");
    a->root.frame(false);
    CHECK(text("chrome.engine.problems") == "Audio stopped");
    CHECK(bounds("chrome.engine.problems").right() < bounds("chrome.sidebar").x);
    CHECK_FALSE(a->root.find("chrome.engine.gap")->visible);
}

TEST_CASE("the track list's heading adds tracks and toggles the mixer, racks, chords and clips") {
    WholeApp a("whole-app", 1200, 800);
    if (!a) return;
    views::ArrangeView& view = a->arrange();
    ui::Node* header = a->root.find("tcp-header");
    ui::Node* add = a->root.find("tcp-header.add");
    ui::Node* mixer = a->root.find("tcp-header.mixer");
    ui::Node* racks = a->root.find("tcp-header.racks");
    ui::Node* chords = a->root.find("tcp-header.chords");
    ui::Node* clips = a->root.find("tcp-header.clips");
    for (ui::Node* n : {header, add, mixer, racks, chords, clips}) REQUIRE(n);
    // The track menu sits above one row of workspace tabs.
    const ui::Rect h = header->bounds();
    for (ui::Node* n : {add, mixer, racks, chords, clips}) {
        CHECK(h.contains({n->bounds().x, n->bounds().y}));
        CHECK(n->bounds().right() <= h.right());
        CHECK(n->bounds().bottom() <= h.bottom());
    }
    CHECK(add->bounds().bottom() <= mixer->bounds().y);
    CHECK(mixer->bounds().right() <= racks->bounds().x);
    CHECK(racks->bounds().right() <= chords->bounds().x);
    CHECK(chords->bounds().right() <= clips->bounds().x);
    CHECK(mixer->bounds().y == clips->bounds().y);
    CHECK_FALSE(a->root.find("tcp.foot"));
    // Add track opens the strip types below itself; Channel adds one.
    const std::size_t tracks = a->app->head().tracks.size();
    REQUIRE(a->root.click("tcp-header.add"));
    a.frame();
    ui::Node* menu = a->root.find("tcp.addmenu");
    REQUIRE(menu);
    CHECK(menu->bounds().y >= add->bounds().bottom() - 0.5f);
    a.key("Down");
    a.key("Return");
    CHECK(a->app->head().tracks.size() == tracks + 1);
    // Mixer and Racks: lit while their windows are open, by any route.
    CHECK(mixer->valueText() == "off");
    CHECK(racks->valueText() == "off");
    REQUIRE(a->root.click("tcp-header.mixer"));
    REQUIRE(a->root.click("tcp-header.racks"));
    a.frame();
    CHECK(a->mixer.visible());
    CHECK(a->racks.isOpen());
    CHECK(mixer->valueText() == "on");
    CHECK(racks->valueText() == "on");
    REQUIRE(a->actions.run("ui.mixer"));  // a key or a menu closes it
    a.frame();
    CHECK_FALSE(a->mixer.visible());
    CHECK(mixer->valueText() == "off");
    CHECK(racks->valueText() == "on");
    // A new project has neither; each button shows the view's state.
    CHECK_FALSE(view.chordRowShown());
    CHECK_FALSE(view.launcherShown());
    CHECK(chords->valueText() == "off");
    CHECK(clips->valueText() == "off");
    REQUIRE(a->root.click("tcp-header.chords"));
    a.frame();
    CHECK(view.chordRowShown());
    CHECK(chords->valueText() == "on");
    REQUIRE(a->root.click("tcp-header.clips"));
    a.frame();
    CHECK(view.launcherShown());
    CHECK(clips->valueText() == "on");
    // The View menu's entries are the same choice: the buttons follow them.
    REQUIRE(a->actions.run("ui.view.chords"));
    REQUIRE(a->actions.run("ui.clips"));
    a.frame();
    CHECK(chords->valueText() == "off");
    CHECK(clips->valueText() == "off");
    // A project with scenes shows the launcher by its own rule: so does Clips.
    view.setLauncherShown(std::nullopt);
    REQUIRE(a->dispatcher.execute(
        {"scene.add", json::Value::object(), {cmd::Origin::Type::Test, "t", {}}}));
    a.frame();
    CHECK(view.launcherShown());
    CHECK(clips->valueText() == "on");
    // The pointer on one says its action's name in the status line.
    ui::PointerEvent move;
    move.type = ui::PointerEvent::Type::Move;
    move.pos = {chords->bounds().x + chords->bounds().w / 2,
                chords->bounds().y + chords->bounds().h / 2};
    a->root.pointer(move);
    a.frame();
    CHECK(a->root.find("status")->valueText().find("View: chord row") != std::string::npos);
}

TEST_CASE("what is selected and open stays with its objects when a merge gives them other ids") {
    WholeApp a("whole-app", 1500, 1200);
    if (!a) return;
    gui::test::installScanned(*a->app, {FIXTURE_CLAP_PATH});
    a->editors.parentOf = [](const gui::Window&) {
        return NativeWindow{nativeWindowKind(), 0x1234};  // offscreen none can take a view
    };
    const auto id = [](const char* text) { return *model::Id::parse(text); };
    // The same ids on both branches, for other things.
    const auto fill = [&](const std::string& name) {
        a.exec("track.add", R"({"name":")" + name + "\"}");
        a.exec("item.add", R"({"track":"tr_2","bar":1,"notation":"1: C4:q E4:q G4:h"})");
        for (int k = 0; k < 2; ++k)
            a.exec("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.edge"})");
        a.exec("env.add", R"({"track":"tr_2","param":"volume","points":[{"beat":0,"value":-3}]})");
        a.exec("rack.add", R"({"track":"tr_2"})");
        a.exec("module.add", R"({"rack":"rk_1","type":"lfo"})");
    };
    a.exec("track.add", R"({"name":"Both"})");
    a.exec("branch.create", R"({"name":"empty","switch":false})");
    a.exec("branch.create", R"({"name":"idea"})");
    fill("Idea");
    a.exec("branch.switch", R"({"name":"main"})");
    fill("Keys");
    a.exec("branch.merge", R"({"from":"main","into":"idea"})");

    a->selection.selectTracks({id("tr_2")});
    a->selection.selectItems({id("it_1")});
    auto& view = a->arrange();
    view.trackLayout().setTrackHeight(id("tr_2"), 90);
    const auto& points = a->app->head().envelopes.find(id("en_1"))->points;
    view.gestures().selectPoints(id("en_1"), points);
    REQUIRE(a->midi.open("it_1"));
    a->midi.state().selected = {1};
    REQUIRE(a->fx.open(id("tr_2")));
    a->fx.press(id("fx_2"), 0);
    REQUIRE(a->editors.open(id("fx_2")));
    REQUIRE(a->music.create(id("tr_1"), 4, 4));
    REQUIRE(a->music.create(id("tr_2"), 4, 4));  // one in place of the other, with no edit between
    const auto target = [&] { return a->musicPanel.root().find("music.target")->valueText(); };
    a->racks.open(id("rk_1"));
    a.frame();
    a->racks.space()->select({id("mo_1")});
    a->routing.open();
    const auto cell = [&](const std::string& from) {
        const auto& model = a->routing.model();
        const auto row = std::ranges::find(model.sources, from, &gui::MatrixModel::Source::id);
        const auto col =
            std::ranges::find(model.destinations, "tr_1", &gui::MatrixModel::Destination::id);
        REQUIRE(row != model.sources.end());
        REQUIRE(col != model.destinations.end());
        return std::pair(static_cast<std::size_t>(row - model.sources.begin()),
                         static_cast<std::size_t>(col - model.destinations.begin()));
    };
    const auto [row, column] = cell("tr_2");
    REQUIRE(a->routing.clickCell(row, column));
    a.frame();
    REQUIRE(a->racks.space()->selection() == std::set{id("mo_1")});
    REQUIRE(a->fx.selected() == id("fx_2"));
    const auto shown = target();
    REQUIRE(shown.find("Keys") != std::string::npos);

    const auto merged = a.exec("branch.merge", R"({"from":"idea"})");
    a->editors.service();
    const auto now = [&](const char* was) {
        const auto* ids = merged.find("renumbered");
        const auto* to = ids ? ids->find(was) : nullptr;
        REQUIRE_MESSAGE(to, was);
        return id(to->asString().c_str());
    };
    const auto& head = a->app->head();
    REQUIRE(head.tracks.find(id("tr_2"))->name == "Idea");
    REQUIRE(head.tracks.find(now("tr_2"))->name == "Keys");
    CHECK(a->selection.tracks() == std::vector{now("tr_2")});
    CHECK(a->selection.items() == std::vector{now("it_1")});
    CHECK(view.trackLayout().heights() == std::map<model::Id, float>{{now("tr_2"), 90.f}});
    CHECK(view.gestures().selectedPoints(now("en_1")) == points);
    CHECK(a->midi.state().item == now("it_1").str());
    CHECK(a->midi.state().selected == std::set<std::size_t>{1});
    CHECK(a->fx.track() == now("tr_2"));
    CHECK(a->fx.selected() == now("fx_2"));
    CHECK(a->editors.isOpen(now("fx_2")));
    CHECK_FALSE(a->editors.isOpen(id("fx_2")));
    CHECK(target() == shown);
    CHECK(a->racks.rack() == now("rk_1"));
    REQUIRE(a->racks.space());
    CHECK(a->racks.space()->selection() == std::set{now("mo_1")});
    const auto [keys, both] = cell(now("tr_2").str());
    CHECK(a->routing.isSelected(keys, both));
    CHECK(a->routing.selectedCells() == 1);

    // A branch without any of it.
    a.exec("branch.switch", R"({"name":"empty"})");
    a->editors.service();
    CHECK(a->selection.tracks().empty());
    CHECK(a->selection.items().empty());
    CHECK_FALSE(a->midi.isOpen());
    CHECK(a->fx.selected().n == 0);
    CHECK_FALSE(a->editors.isOpen(now("fx_2")));
    CHECK(target() == "Changed");
    CHECK_FALSE(a->routing.selectedCells());
}

TEST_CASE("a hidden arrangement leaves no selection outline on the mixer after a resize") {
    WholeApp a("whole-app", 1200, 900);
    if (!a) return;
    a.exec("track.add", R"({"name":"Keys"})");
    a.exec("item.add", R"({"track":"tr_1","bar":1,"notation":"voice keys; 1: C4:w"})");
    a->mixer.setVisible(true);
    a.frame();
    auto& view = a->arrange();
    const auto id = *model::Id::parse("it_1");
    auto selectionVisible = [&] {
        a->selection.selectItems({id});
        a.frame();
        const auto selected = a->root.readBack();
        a->selection.selectItems({});
        a.frame();
        return selected.rgba != a->root.readBack().rgba;
    };
    // The overlay is attached to the window, outside the pages it draws for.
    REQUIRE(selectionVisible());
    a->selection.selectItems({id});
    a->mainWindow.window->setSize(780, 560);
    a.frame();
    REQUIRE_FALSE(view.visibleInTree());
    CHECK(view.gestures().selection().size() == 1);
    CHECK_FALSE(selectionVisible());
    REQUIRE(a->root.click("workspace.show.tracks"));
    a.frame();
    REQUIRE(view.visibleInTree());
    CHECK(selectionVisible());
}

TEST_CASE("a short mixer scrolls as a bank and only its visible tracks accept drops") {
    WholeApp a("whole-app", 480, 400);
    if (!a) return;
    gui::Mixer& mixer = a->mixer;
    for (int i = 0; i < 6; ++i) a.exec("track.add", R"({"name":"Bass"})");
    mixer.setVisible(true);
    a.frame();
    auto* view = dynamic_cast<ui::ScrollView*>(a->root.find("mixer.viewport"));
    REQUIRE(view);
    REQUIRE(view->visibleInTree());
    const auto b = view->bounds();
    REQUIRE(view->contentHeight() > b.h);
    for (float y : {view->contentHeight(), 24.f, 0.f}) {
        view->scrollTo(y);
        a.frame();
        CHECK(a->root.find("mixer.color.tr_1")->bounds().y == b.y);
        const auto name = a->root.find("mixer.namerow.tr_1")->bounds();
        CHECK(name.y >= b.y);
        CHECK(name.bottom() < b.bottom());
        CHECK_FALSE(mixer.trackTargetAt({b.x + 20, b.y - 3}));
        CHECK_FALSE(mixer.trackTargetAt({b.x + 20, b.bottom() + 3}));
        auto target = mixer.trackTargetAt({b.x + 20, b.y + b.h / 2});
        REQUIRE(target);
        CHECK(target->track.str() == "tr_1");
        CHECK(target->rect.y >= b.y);
        CHECK(target->rect.bottom() <= b.bottom());
    }
    // Tabbing to an insert must reveal the whole strip to the left of
    // the master and the focused button below the pinned track name.
    view->scrollTo(view->contentHeight());
    a.frame();
    auto* strip = a->root.find("mixer.strip.tr_5");
    auto* add = a->root.find("mixer.addfx.tr_5");
    auto* pinned = a->root.find("mixer.pinned");
    REQUIRE(strip->bounds().right() > pinned->bounds().x);
    a->root.focus(a->root.find("mixer.fxadd.tr_5"));
    a->root.key(SDLK_TAB, 0);
    a.frame();
    CHECK(a->root.focused() == add);
    CHECK(strip->bounds().right() <= pinned->bounds().x);
    CHECK(strip->bounds().x >= b.x);
    CHECK(add->bounds().y >= a->root.find("mixer.namerow.tr_5")->bounds().bottom());
    CHECK(add->bounds().bottom() <= b.bottom());
    a->mainWindow.window->setSize(1200, 900);
    a.frame();
    CHECK(view->scroll() == 0);
    CHECK_FALSE(a->root.find("mixer.viewport.scroll")->visibleInTree());
}

TEST_CASE("a fader held still keeps its touch, and the old curve returns when it is let go") {
    WholeApp a("touch-held", 1400, 900);
    if (!a) return;
    a.exec("track.add", R"({"name":"Vocal"})");
    a.exec(
        "env.add",
        R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-20},{"beat":64,"value":-20}]})");
    a.exec("env.set", R"({"env":"en_1","mode":"touch"})");
    a->actions.run("ui.mixer");
    std::uint64_t now = 1'000'000;
    a->app->setFixedClock(now);
    engine::DummyBackend backend{engine::DummyBackend::Options{}};
    const gui::test::EngineStop stop{*a->app};
    REQUIRE(a->app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256}, {.workers = 0}));
    const auto play = [&](int hundredths) {
        for (; hundredths > 0; hundredths -= 10) {
            REQUIRE(a->app->engine()->awaitRendered(19 * 256));
            backend.run(19);  // 0.1 s
            now += 100;
            a->app->setFixedClock(now);
            a.frame();
        }
    };
    a.exec("transport.play");
    play(50);

    const ui::Node& fader = a.node("mixer.fader.tr_1");
    ui::PointerEvent e;
    e.button = 1;
    e.pos = {fader.bounds().x + fader.bounds().w / 2, fader.bounds().y + fader.bounds().h / 2};
    e.type = ui::PointerEvent::Type::Down;
    a->root.pointer(e);
    e.type = ui::PointerEvent::Type::Move;
    e.pos.y += 20;
    a->root.pointer(e);
    a.frame();
    const double level = a->app->head().tracks.find(*model::Id::parse("tr_1"))->volumeDb;
    REQUIRE(level != -20);
    const auto written = [&] { return a->app->head().envelopes.begin()->value->points; };
    play(150);  // three times what ends a touch that nobody holds
    CHECK(std::ranges::count_if(written(), [](const model::EnvPoint& p) {
              return p.pos > 0 && p.pos < 64 && p.value == -20;
          }) == 1);  // where the touch began

    e.type = ui::PointerEvent::Type::Up;
    a->root.pointer(e);
    a.frame();
    const auto points = written();
    REQUIRE(points.size() >= 5);
    // Held to the end of the drag, about two seconds in at 120 bpm, then the curve that was there.
    const auto back = points.end() - 2;
    CHECK(back->value == -20);
    CHECK(back->pos == doctest::Approx(4).epsilon(0.05));
    CHECK(std::prev(back)->value == level);
    CHECK(points.back().value == -20);
}

TEST_CASE("faders, pans and mutes show what their automation plays at the playhead") {
    WholeApp a("automated-faders", 1400, 900);
    if (!a) return;
    a.exec("track.add", R"({"name":"Vocal"})");
    a.exec("track.add", R"({"name":"Double"})");
    a.exec("track.set", R"({"track":"tr_2","volume_db":-6})");
    a.exec(
        "env.add",
        R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-20},{"beat":8,"value":-4}]})");
    a.exec(
        "env.add",
        R"({"track":"tr_1","param":"pan","points":[{"beat":0,"value":-50},{"beat":8,"value":50}]})");
    a.exec(
        "env.add",
        R"({"track":"tr_1","param":"mute","points":[{"beat":0,"value":0},{"beat":4,"value":1}]})");
    a->actions.run("ui.mixer");
    a.frame();
    const auto fader = [&](const char* id) { return dynamic_cast<ui::Fader&>(a.node(id)).value(); };
    const auto panel = [&](const char* what) -> ui::Node& {
        auto* node = a->arrange().tcpPanel().controlNode(*model::Id::parse("tr_1"), what);
        REQUIRE(node);
        return *node;
    };
    const auto both = [&](double level, double pan, bool mute) {
        CHECK(fader("mixer.fader.tr_1") == doctest::Approx(level));
        CHECK(dynamic_cast<ui::Fader&>(panel("fader")).value() == doctest::Approx(level));
        CHECK(dynamic_cast<ui::PanControl&>(a.node("mixer.pan.tr_1")).value() ==
              doctest::Approx(pan));
        CHECK(dynamic_cast<ui::PanControl&>(panel("pan")).value() == doctest::Approx(pan));
        CHECK(dynamic_cast<ui::Toggle&>(a.node("mixer.mute.tr_1")).on() == mute);
        CHECK(dynamic_cast<ui::Toggle&>(panel("mute")).on() == mute);
        CHECK(fader("mixer.fader.tr_2") == -6);
    };
    both(-20, -50, false);
    engine::DummyBackend backend{engine::DummyBackend::Options{}};
    const gui::test::EngineStop stop{*a->app};
    REQUIRE(a->app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256}, {.workers = 0}));
    a.exec("transport.seek", R"({"seconds":2.5})");  // beat 5 at 120 bpm
    both(-10, 12.5, true);

    // A move is kept, though the curve plays on, and the status line says so.
    ui::Node& moved = a.node("mixer.fader.tr_1");
    ui::PointerEvent e;
    e.button = 1;
    e.pos = {moved.bounds().x + moved.bounds().w / 2, moved.bounds().y + moved.bounds().h / 2};
    e.type = ui::PointerEvent::Type::Down;
    a->root.pointer(e);
    e.type = ui::PointerEvent::Type::Move;
    e.pos.y += 20;
    a->root.pointer(e);
    a.frame();
    const double level = a->app->head().tracks.find(*model::Id::parse("tr_1"))->volumeDb;
    CHECK(level < -10);  // from where the fader stood
    CHECK(level > -30);
    e.type = ui::PointerEvent::Type::Up;
    a->root.pointer(e);
    a.frame();
    both(-10, 12.5, true);
    CHECK(a.note().find("The Volume automation of Vocal plays instead") == 0);

    // A selected neighbour goes the same way from its own level.
    a->selection.selectTracks(ids({"tr_1", "tr_2"}));
    gui::SelectionEdit edit(a->commands, a->selection);
    REQUIRE(edit.set(json::Value::object({{"track", "tr_1"}, {"volume_db", -13.0}}), "drag:1"));
    CHECK(a->app->head().tracks.find(*model::Id::parse("tr_2"))->volumeDb == doctest::Approx(-9));
}

TEST_CASE(
    "the playhead and what acts at it keep their beat while a new tempo waits for its audio") {
    WholeApp a("waiting-tempo");
    if (!a) return;
    a.exec("track.add", R"({"name":"Loop"})");
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(1, std::vector<float>(48000 * 8, 0.25f));
    const auto file = a.scratch.path / "tone.wav";
    REQUIRE(audio::writeWav(file, tone));
    auto item = json::Value::object({{"track", "tr_1"}, {"position", 0}});
    item["audio_file"] = file.string();
    a.exec("item.add", json::writeCompact(item));
    engine::DummyBackend backend{{.mode = engine::DummyBackend::Mode::Manual}};
    const gui::test::EngineStop stop{*a->app};
    REQUIRE(a->app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                                {.anticipative = false}));
    while (a->app->preparingAudio()) a.frame();
    a.exec("transport.seek", R"({"beat":8})");
    a->selection.selectItems(ids({"it_1"}));

    // Only the app's tick brings the new tempo in, and only the view asks for the position here.
    const auto run = [&](const char* command, const char* args) {
        return requireValue(a->dispatcher.execute(
            {command, json::parse(args).value(), {cmd::Origin::Type::Test, "whole-app", {}}}));
    };
    run("tempo.set", R"({"audio":"stretch","points":[{"beat":0,"bpm":60}]})");
    a->arrange().show(a->app->head());
    (void)a->arrange().poll(true, {});
    REQUIRE(a->app->preparingAudio());
    const auto beatAt = [&](double seconds) { return a->app->head().timeMap->beatAt(seconds); };
    CHECK(run("transport.get", "{}").find("beat")->asDouble() == doctest::Approx(8));
    CHECK(beatAt(a->arrange().playhead()) == doctest::Approx(8));
    CHECK(beatAt(a->commands.playhead()) == doctest::Approx(8));
    REQUIRE(a->actions.run("item.split:playhead"));
    REQUIRE(itemIds(a).size() == 2);
    CHECK(a->app->head().items.find(*model::Id::parse(itemIds(a)[1]))->position ==
          doctest::Approx(8));
}
