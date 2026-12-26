// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The preferences: their file, what the engine is told, and the dialog.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "dialog_fixture.h"
#include "product_fixture.h"
#include "settings/mouse_dialog.h"
#include "settings/preferences.h"
#include "settings/preferences_dialog.h"
#include "supple/base/files.h"
#include "supple/engine/realtime.h"
#include "supple/json/write.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"
#include "supple/views/mouse_map.h"

using namespace supple;

namespace {

const cmd::Origin kTest{cmd::Origin::Type::Test, "preferences-test", {}};

bool near(float a, float b) { return std::fabs(a - b) < 0.6f; }

struct Fixture : gui::test::DialogFixture {
    explicit Fixture(std::shared_ptr<engine::RuntimeProtectionOps> operations = {})
        : DialogFixture("preferences", 1400, 900, [&](engine::AppOptions& options) {
              options.runtimeProtectionOps = std::move(operations);
          }) {}
};

}  // namespace

namespace {
gui::Preferences loadedPreferences(const std::filesystem::path& file) {
    auto loaded = gui::Preferences::load(file);
    for (const Error& problem : loaded.problems) FAIL_CHECK(problem.toString());
    return *loaded;
}
// What a file with one wrong setting is told about it.
Error skipped(const std::filesystem::path& file) {
    const auto loaded = gui::Preferences::load(file);
    REQUIRE(loaded.problems.size() == 1);
    return loaded.error();
}
}  // namespace

TEST_CASE("preferences: remembered plug-in choices are listed, forgotten one by one or all") {
    Fixture f;
    if (!f.ok) return;
    views::MouseMap map;
    gui::MouseDialog mouse(*f.root, map, f.notices);
    const auto file = f.dir / "config" / "preferences.json";
    gui::Preferences start;
    start.rememberedLoads = {
        {"clap", "com.acme.canary", "0123abcd", "bridge", "Canary Verb", "Acme", "1.2.0", 10},
        {"vst3", "com.acme.other", "ff00", "disable", "", "", "", 20},
        {"clap", "com.acme.fine", "aa", "normal", "Fine EQ", "Acme", "3.0", 30}};
    gui::PreferencesStore store(*f.app, start, file);
    gui::PreferencesDialog prefs(*f.root, store, mouse, f.notices);
    std::vector<std::string> problems;
    f.notices.onError = [&](const std::string& message) { problems.push_back(message); };
    prefs.open();
    f.root->frame(false);
    // A section of its own: the heading, the count, Forget all and a rule, then a row to a choice.
    REQUIRE(f.root->find("prefs.remembered"));
    CHECK(f.node("prefs.remembered.head.title")->valueText() == "Plug-in choices");
    CHECK(f.node("prefs.remembered.count")->valueText() == "3 choices");
    // Section draws its own divider, so the heading, line and count fit on one row.
    CHECK(dynamic_cast<ui::Section*>(f.node("prefs.remembered.head.title")));
    CHECK(f.node("prefs.remembered.row.0.name")->valueText() == "Canary Verb  Acme \u00b7 1.2.0");
    CHECK(f.node("prefs.remembered.row.0.choice")->valueText() == "In a separate process");
    CHECK(f.node("prefs.remembered.row.1.name")->valueText() == "Unknown plug-in");
    CHECK(f.node("prefs.remembered.row.1.choice")->valueText() == "Disabled");
    CHECK(f.node("prefs.remembered.row.2.choice")->valueText() == "Normally");
    // The columns sit on the form's grid: the choice where the other rows' controls start, Forget
    // at the right edge, Forget all at the right of the heading.
    CHECK(f.node("prefs.remembered.row.0.choice")->bounds().x ==
          f.node("prefs.monitor.set")->bounds().x);
    const float edge = f.node("prefs.monitor.set")->bounds().right();
    CHECK(std::abs(f.node("prefs.remembered.row.0.forget")->bounds().right() - edge) < 2.0f);
    CHECK(std::abs(f.node("prefs.remembered.forget_all")->bounds().right() - edge) < 2.0f);
    gui::test::snapshot(*f.root, "prefs-remembered.png");
    // Forget the middle one: saved, the rest keep their order.
    REQUIRE(f.root->click("prefs.remembered.row.1.forget"));
    f.root->frame(false);
    CHECK(problems.empty());
    REQUIRE(store.values().rememberedLoads.size() == 2);
    CHECK(store.values().rememberedLoads[1].id == "com.acme.fine");
    CHECK(f.node("prefs.remembered.row.1.name")->valueText().rfind("Fine EQ", 0) == 0);
    CHECK_FALSE(f.root->find("prefs.remembered.row.2"));
    auto saved = gui::Preferences::load(file);
    REQUIRE(saved);
    CHECK(saved->rememberedLoads.size() == 2);
    // Forget all: the sentence stands where the rows were, and no button to clear nothing.
    REQUIRE(f.root->click("prefs.remembered.forget_all"));
    f.root->frame(false);
    CHECK(store.values().rememberedLoads.empty());
    CHECK(f.root->find("prefs.remembered.empty"));
    CHECK_FALSE(f.root->find("prefs.remembered.forget_all"));
    CHECK(f.node("prefs.remembered.count")->valueText() == "none");
    saved = gui::Preferences::load(file);
    REQUIRE(saved);
    CHECK(saved->rememberedLoads.empty());
    // A new dialog on no choices says so too.
    prefs.open();
    f.root->frame(false);
    CHECK(f.root->find("prefs.remembered.empty"));
}

TEST_CASE("preferences: the dialog applies each setting at once and saves it") {
    Fixture f;
    if (!f.ok) return;
    views::MouseMap map;
    gui::MouseDialog mouse(*f.root, map, f.notices);
    const auto file = f.dir / "config" / "preferences.json";
    gui::PreferencesStore store(*f.app, gui::Preferences{}, file);
    gui::PreferencesDialog prefs(*f.root, store, mouse, f.notices);
    prefs.onLinux = true;  // the rows every platform can test
    CHECK(f.app->defaultMonitor() == model::Monitor::On);
    CHECK(f.app->copyImportedMedia());
    prefs.open();
    f.root->frame(false);
    REQUIRE(prefs.isOpen());
    // New channels' monitoring.
    REQUIRE(store.change([&](gui::Preferences& p) { p.defaultMonitor = model::Monitor::Off; }));
    CHECK(f.node("prefs.monitor.set")->valueText() == "Off");
    const json::Value added = f.exec("track.add", R"({"type":"channel","name":"A"})");
    const auto track = *model::Id::parse(added.find("track")->asString());
    CHECK(f.app->head().tracks.find(track)->record.monitor == model::Monitor::Off);
    // The low-level settings are under Advanced, closed until asked for; the
    // dialog grows to show them, and remembers while the app runs.
    for (const char* id : {"prefs.section.audio.title", "prefs.section.recording.title",
                           "prefs.section.plugins.title", "prefs.section.editing.title",
                           "prefs.section.advanced.title"})
        CHECK(f.node(id)->visible);
    CHECK(f.node("prefs.audio")->bounds().y < f.node("prefs.monitor")->bounds().y);
    CHECK(f.node("prefs.monitor")->bounds().y < f.node("prefs.stack")->bounds().y);
    CHECK(f.node("prefs.stack")->bounds().y < f.node("prefs.imports")->bounds().y);
    CHECK(f.node("prefs.monitor")->bounds().y < f.node("prefs.isolation")->bounds().y);
    CHECK_FALSE(f.node("prefs.advanced")->visible);
    CHECK(f.node("prefs.advanced.toggle")->valueText() == "Show");
    CHECK_FALSE(f.node("prefs.threads.set")->visibleInTree());
    const float folded = f.node("prefs")->bounds().h;
    // The everyday settings alone, the section of remembered plug-in choices with its
    // sentence among them.
    CHECK(folded < 540);
    REQUIRE(f.root->click("prefs.advanced.toggle"));
    f.root->frame(false);
    CHECK(f.node("prefs.advanced")->visible);
    CHECK(f.node("prefs.advanced.toggle")->valueText() == "Hide");
    CHECK(f.node("prefs")->bounds().h > folded + 100);
    CHECK(f.node("prefs.latency.set")->bounds().bottom() <= f.node("prefs")->bounds().bottom());
    // Their notes name Linux's files on Linux only; elsewhere one line says
    // that the setting is Linux's.
    CHECK(gui::PreferencesDialog::memoryNotes(true).size() == 3);
    CHECK(gui::PreferencesDialog::idleNotes(true).size() == 2);
    for (const auto& notes :
         {gui::PreferencesDialog::memoryNotes(false), gui::PreferencesDialog::idleNotes(false)}) {
        REQUIRE(notes.size() == 1);
        CHECK(notes[0].find("Linux only") == 0);
        CHECK(notes[0].find('/') == std::string::npos);
    }
    // Off Linux a row is there only while its setting is on.
    CHECK(gui::PreferencesDialog::showsLinuxOnly(true, false));
    CHECK(gui::PreferencesDialog::showsLinuxOnly(false, true));
    CHECK_FALSE(gui::PreferencesDialog::showsLinuxOnly(false, false));
    CHECK(f.node("prefs.latency.permission")->valueText().find("udev") != std::string::npos);
    // As macOS and Windows see it: neither row while both settings are off.
    REQUIRE(f.root->click("prefs.close"));
    prefs.onLinux = false;
    prefs.open();
    f.root->frame(false);
    CHECK(f.root->find("prefs.latency.set") == nullptr);
    CHECK(f.root->find("prefs.memory.set") == nullptr);
    CHECK(f.root->find("prefs.threads.set") != nullptr);
    REQUIRE(f.root->click("prefs.close"));
    prefs.onLinux = true;
    prefs.open();
    f.root->frame(false);
    // The window here holds it all: nothing to scroll.
    auto* scroll = dynamic_cast<ui::ScrollView*>(f.node("prefs.scroll"));
    REQUIRE(scroll);
    CHECK(scroll->contentHeight() <= scroll->bounds().h + 0.5f);
    REQUIRE(f.root->click("prefs.close"));
    // With less room than the settings need, the dialog stops growing and
    // the settings scroll under the header; the wheel brings the last one up.
    prefs.bodyLimit = 240;
    prefs.open();
    f.root->frame(false);
    scroll = dynamic_cast<ui::ScrollView*>(f.node("prefs.scroll"));
    REQUIRE(scroll);
    CHECK(scroll->bounds().h == doctest::Approx(240));
    CHECK(scroll->contentHeight() > 400);
    CHECK(f.node("prefs")->bounds().h < 320);
    CHECK(f.node("prefs.close")->bounds().bottom() <= scroll->bounds().y);
    const float before = f.node("prefs.latency.set")->bounds().y;
    CHECK(before > scroll->bounds().bottom());  // out of view
    ui::PointerEvent wheel;
    wheel.type = ui::PointerEvent::Type::Wheel;
    wheel.pos = f.centre(scroll);
    wheel.wheelY = -20;
    f.root->pointer(wheel);
    f.root->frame(false);
    CHECK(f.node("prefs.latency.set")->bounds().bottom() <= scroll->bounds().bottom() + 0.5f);
    CHECK(f.node("prefs.close")->bounds().bottom() <= scroll->bounds().y);  // the header stayed
    f.snapshot("preferences-scrolled.png");
    REQUIRE(f.root->click("prefs.close"));
    prefs.bodyLimit = 0;
    prefs.open();
    f.root->frame(false);
    // The window is the limit otherwise: in one too low for the settings the
    // dialog stays inside it and they scroll; it grows back with the window.
    const float whole = f.node("prefs")->bounds().h;
    f.window->setSize(1400, 420);
    f.root->frame(false);
    scroll = dynamic_cast<ui::ScrollView*>(f.node("prefs.scroll"));
    CHECK(f.node("prefs")->bounds().y >= 8);
    CHECK(f.node("prefs")->bounds().bottom() < 420);
    CHECK(scroll->bounds().bottom() <= f.node("prefs")->bounds().bottom());
    CHECK(scroll->contentHeight() > scroll->bounds().h + 100);
    CHECK(f.node("prefs.close")->bounds().bottom() <= scroll->bounds().y);
    f.snapshot("preferences-low-window.png");
    f.window->setSize(1400, 900);
    f.root->frame(false);
    CHECK(near(f.node("prefs")->bounds().h, whole));
    scroll = dynamic_cast<ui::ScrollView*>(f.node("prefs.scroll"));
    CHECK(scroll->contentHeight() <= scroll->bounds().h + 0.5f);
    CHECK(f.node("prefs.advanced")->visible);  // as it was left
    f.snapshot("preferences-advanced.png");
    // Audio threads, from the menu; out of range refused.
    REQUIRE(f.root->click("prefs.threads.set"));
    auto* menu = dynamic_cast<ui::List*>(f.root->find("prefs.threads.menu"));
    REQUIRE(menu);
    auto activate = menu->onActivate;  // activation closes/destroys the menu
    activate(3);                       // Limit: 4
    CHECK(f.app->engineHost().audioThreadLimit() == 4);
    CHECK_FALSE(store.change([&](gui::Preferences& p) { p.audioThreads = 65; }));
    // Copying imports, toggled.
    REQUIRE(f.root->click("prefs.imports.set"));
    CHECK_FALSE(f.app->copyImportedMedia());
    // Third-party plug-ins' isolation, from the menu.
    CHECK(f.node("prefs.isolation.set")->valueText() == "In the app");
    REQUIRE(f.root->click("prefs.isolation.set"));
    auto* isolationMenu = dynamic_cast<ui::List*>(f.root->find("prefs.isolation.menu"));
    REQUIRE(isolationMenu);
    auto choose = isolationMenu->onActivate;
    choose(1);  // In a shared bridge process
    CHECK(f.app->plugins().isolation() == model::Isolation::SharedBridge);
    CHECK(f.node("prefs.isolation.set")->valueText() == "In a shared bridge process");
    CHECK_FALSE(
        store.change([&](gui::Preferences& p) { p.pluginIsolation = model::Isolation::Inherit; }));
    CHECK(f.app->plugins().isolation() == model::Isolation::SharedBridge);
    // Recording over an item, from the menu: the engine's setting at once.
    CHECK(f.app->stackRecordedTakes());
    CHECK(f.node("prefs.stack.set")->valueText() == "New take");
    REQUIRE(f.root->click("prefs.stack.set"));
    auto* stackMenu = dynamic_cast<ui::List*>(f.root->find("prefs.stack.menu"));
    REQUIRE(stackMenu);
    REQUIRE(stackMenu->count() == 2);
    auto layer = stackMenu->onActivate;
    layer(1);  // Layer on top
    CHECK_FALSE(f.app->stackRecordedTakes());
    CHECK(f.node("prefs.stack.set")->valueText() == "Layer on top");
    // The row shows the engine's setting: an agent's record.set appears there,
    // and is not saved (the engine keeps it only while it runs).
    auto agent = f.dispatcher->execute(
        {"record.set", json::parse(R"({"stack_takes": true})").value(), kTest});
    REQUIRE(agent);
    prefs.refresh();
    CHECK(f.node("prefs.stack.set")->valueText() == "New take");
    // The render folder: absolute only.
    CHECK_FALSE(store.change([&](gui::Preferences& p) { p.renderDirectory = "relative/renders"; }));
    REQUIRE(store.change([&](gui::Preferences& p) { p.renderDirectory = f.dir / "my renders"; }));
    CHECK(f.app->rendersDir() == f.dir / "my renders");
    auto saved = loadedPreferences(file);
    CHECK(saved.defaultMonitor == model::Monitor::Off);
    CHECK(saved.audioThreads == 4);
    CHECK_FALSE(saved.copyImports);
    CHECK(saved.pluginIsolation == model::Isolation::SharedBridge);
    CHECK_FALSE(saved.stackRecordedTakes);  // the row's choice, not the agent's
    CHECK(saved.renderDirectory == f.dir / "my renders");
    // A failed save changes neither the shown nor the effective setting.
    std::filesystem::remove(file);
    std::filesystem::create_directory(file);
    CHECK_FALSE(store.change([&](gui::Preferences& p) { p.audioThreads = 8; }));
    CHECK(f.app->engineHost().audioThreadLimit() == 4);
    CHECK(f.node("prefs.threads.set")->valueText() == "Limit: 4");
    REQUIRE(f.root->click("prefs.close"));
    // A loaded file applies to the app when the dialog is made.
    f.app->setRendersDir({});
    gui::PreferencesStore againStore(*f.app, saved, {});
    gui::PreferencesDialog again(*f.root, againStore, mouse, f.notices);
    CHECK(f.app->rendersDir() == f.dir / "my renders");
    CHECK_FALSE(f.app->stackRecordedTakes());  // what record.set {stack_takes} sets
}

TEST_CASE("preferences: hybrid CPU scheduling is saved for the next engine start") {
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    Fixture f;
    if (!f.ok) return;
    views::MouseMap map;
    gui::MouseDialog mouse(*f.root, map, f.notices);
    const auto file = f.dir / "preferences.json";
    // A current file without the field keeps its settings and gets the default.
    REQUIRE(
        writeFileAtomic(file, std::string(R"({"audio_threads":0,"copy_imported_media":false,)") +
                                  R"("schema":"supple.preferences/1.14"})"));
    const auto stored = loadedPreferences(file);
    CHECK(stored.hybridScheduling);
    CHECK_FALSE(stored.copyImports);
    gui::PreferencesStore store(*f.app, stored, file);
    gui::PreferencesDialog prefs(*f.root, store, mouse, f.notices);
    CHECK(f.app->engineHost().hybridScheduling());
    prefs.open();
    f.root->frame(false);
    CHECK_FALSE(f.node("prefs.advanced")->visible);  // the default opens nothing
    REQUIRE(f.root->click("prefs.advanced.toggle"));
    f.root->frame(false);
    // Under the thread limit, on the same columns, above the note they share.
    const auto threads = f.node("prefs.threads.set")->bounds();
    const auto hybrid = f.node("prefs.hybrid.set")->bounds();
    CHECK(hybrid.x == threads.x);
    CHECK(hybrid.w == threads.w);
    CHECK(hybrid.y >= threads.bottom());
    CHECK(f.node("prefs.threads.note")->bounds().y >= hybrid.bottom());
    CHECK(f.node("prefs.hybrid.set")->valueText() == "Automatic (where supported)");
    CHECK(f.node("prefs.threads.note")->valueText().find("next time") != std::string::npos);
    // A choice made while the engine runs leaves that engine alone.
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {}, {.anticipative = false, .workers = 0}));
    const auto* running = f.app->engine();
    prefs.refresh();
    CHECK(f.node("prefs.threads.note")->valueText().find("operating system") != std::string::npos);
    REQUIRE(f.root->click("prefs.hybrid.set"));
    f.snapshot("preferences-hybrid-cpu-menu.png");
    auto* menu = dynamic_cast<ui::List*>(f.root->find("prefs.hybrid.menu"));
    REQUIRE(menu);
    REQUIRE(menu->count() == 2);
    auto choose = menu->onActivate;  // activation closes/destroys the menu
    choose(1);                       // Leave to the operating system
    CHECK_FALSE(f.app->engineHost().hybridScheduling());
    CHECK(f.app->engine() == running);
    CHECK(f.node("prefs.hybrid.set")->valueText() == "Leave to the operating system");
    const auto saved = loadedPreferences(file);
    CHECK_FALSE(saved.hybridScheduling);
    CHECK_FALSE(saved.copyImports);
    // A failed save changes neither the shown nor the effective setting.
    std::filesystem::remove(file);
    std::filesystem::create_directory(file);
    CHECK_FALSE(store.change([&](gui::Preferences& p) { p.hybridScheduling = true; }));
    CHECK_FALSE(store.values().hybridScheduling);
    CHECK_FALSE(f.app->engineHost().hybridScheduling());
    CHECK(f.node("prefs.hybrid.set")->valueText() == "Leave to the operating system");
    REQUIRE(f.root->click("prefs.close"));
    // A saved choice reaches the app as the dialog is made, and shows at once.
    f.app->engineHost().setHybridScheduling(true);
    gui::PreferencesStore againStore(*f.app, saved, {});
    gui::PreferencesDialog again(*f.root, againStore, mouse, f.notices);
    CHECK_FALSE(f.app->engineHost().hybridScheduling());
    again.open();
    f.root->frame(false);
    CHECK(f.node("prefs.advanced")->visible);
    CHECK(f.node("prefs.hybrid.set")->visibleInTree());
    f.snapshot("preferences-hybrid-cpu.png");
    REQUIRE(f.root->click("prefs.close"));
}

// A newer version's preferences file is not read (its settings may mean something this version
// does not know), and it is not lost either: it is kept beside itself, and the dialog says so.
TEST_CASE("preferences: a newer version's file is kept, and the dialog says so") {
    Fixture f;
    if (!f.ok) return;
    const auto file = f.dir / "config" / "preferences.json";
    const std::string newer =
        R"({"copy_imported_media":false,"future":{"a":1},"schema":"supple.preferences/1.15"})";
    REQUIRE(writeFileAtomic(file, newer));
    const auto loaded = gui::Preferences::load(file);
    REQUIRE_FALSE(loaded);
    CHECK(loaded.error().code == "config.newer");
    CHECK(loaded->copyImports);  // the defaults
    const auto backup = f.dir / "config" / "preferences.json.bak";
    CHECK(loaded.copy == backup);
    // The app starts on the defaults with that file, and says why above the settings.
    views::MouseMap map;
    gui::MouseDialog mouse(*f.root, map, f.notices);
    {
        gui::PreferencesStore store(*f.app, f.notices.settings(loaded), file);
        gui::PreferencesDialog prefs(*f.root, store, mouse, f.notices);
        prefs.open();
        f.root->frame(false);
        REQUIRE(f.root->find("prefs.file.note"));
        const std::string note = f.node("prefs.file.note")->valueText();
        CHECK(note.find("newer version (supple.preferences/1.15)") != std::string::npos);
        CHECK(note.find("kept as preferences.json.bak") != std::string::npos);
        CHECK(f.node("prefs.file.note")->bounds().y < f.node("prefs.audio")->bounds().y);
        // A save writes this version's file; the newer one is as it was.
        REQUIRE(store.change([](gui::Preferences& p) { p.copyImports = false; }));
        CHECK(readTextFile(backup).value() == newer);
        CHECK(gui::Preferences::load(file));
        REQUIRE(f.root->click("prefs.close"));
    }
    // Without a notice the dialog has no such line.
    const gui::Notices quiet;
    gui::PreferencesStore store(*f.app);
    gui::PreferencesDialog plain(*f.root, store, mouse, quiet);
    plain.open();
    f.root->frame(false);
    CHECK(f.root->find("prefs.file.note") == nullptr);
    REQUIRE(f.root->click("prefs.close"));
}

TEST_CASE("preferences: canonical round trip, older schemas and rejected values") {
    gui::test::ScratchDir scratch("prefs");
    const auto file = scratch.path / "preferences.json";
    // Every setting set: saving what was loaded writes the same bytes.
    gui::Preferences values;
    values.defaultMonitor = model::Monitor::Auto;
    values.audioThreads = 3;
    values.hybridScheduling = false;
    values.lockMemory = true;
    values.preventDeepIdle = true;
    values.renderDirectory = scratch.path / "renders";
    values.copyImports = false;
    values.stackRecordedTakes = false;
    values.clickVolumeDb = -12.5;
    values.automationFollowsItems = false;
    values.pluginIsolation = model::Isolation::Dedicated;
    values.renderOpenFolder = true;
    values.audio.backend = "portaudio";
    values.audio.hostApi = "Core Audio";
    values.audio.outputDevice = "Studio Out";
    values.audio.inputDevice = "Studio In";
    values.audio.record = false;
    values.audio.rate = 96000;
    values.audio.block = 128;
    values.audio.forceGraph = true;
    values.sync.source = "mtc";
    values.sync.midiInput = "Interface MIDI 1";
    values.sync.offsetMs = 12.5;
    values.sync.onLoss = "freewheel";
    values.sync.ltcOutput = true;
    values.sync.ltcOutputChannel = 4;
    values.rememberedLoads = {{"clap", "com.acme.canary", "0123abcd", "bridge", "Canary Verb",
                               "Acme", "1.2.0", 1763400000000},
                              {"vst3", "com.acme.other", "ff00", "disable", "", "", "", 5}};
    REQUIRE(values.save(file));
    auto loaded = loadedPreferences(file);
    CHECK(loaded.defaultMonitor == model::Monitor::Auto);
    CHECK(loaded.audioThreads == 3);
    CHECK_FALSE(loaded.hybridScheduling);
    CHECK(loaded.lockMemory);
    CHECK(loaded.preventDeepIdle);
    CHECK(loaded.renderDirectory == scratch.path / "renders");
    CHECK_FALSE(loaded.copyImports);
    CHECK_FALSE(loaded.stackRecordedTakes);
    CHECK(loaded.clickVolumeDb == -12.5);
    CHECK_FALSE(loaded.automationFollowsItems);
    CHECK(loaded.pluginIsolation == model::Isolation::Dedicated);
    CHECK(loaded.renderOpenFolder);
    CHECK(loaded.audio == values.audio);
    CHECK(loaded.sync == values.sync);
    CHECK(loaded.rememberedLoads == values.rememberedLoads);
    const auto bytes = readFile(file).value();
    CHECK(std::string(bytes.begin(), bytes.end()).find("supple.preferences/1.14") !=
          std::string::npos);
    REQUIRE(loaded.save(file));
    CHECK(readFile(file).value() == bytes);
    // Older schemas load, with defaults for what they lack.
    for (const char* version : {"1.0", "1.1", "1.2", "1.3", "1.4", "1.5", "1.6", "1.7", "1.8",
                                "1.9", "1.10", "1.11", "1.12", "1.13"}) {
        REQUIRE(writeFileAtomic(
            file, std::string("{\"schema\":\"supple.preferences/") + version + "\"}"));
        auto old = loadedPreferences(file);
        CHECK(old.audioThreads == 0);
        CHECK(old.hybridScheduling);
        CHECK_FALSE(old.lockMemory);
        CHECK_FALSE(old.preventDeepIdle);
        CHECK(old.renderDirectory.empty());
        CHECK(old.copyImports);
        CHECK(old.stackRecordedTakes);
        CHECK(old.automationFollowsItems);
        CHECK(old.pluginIsolation == model::Isolation::InProcess);
        CHECK_FALSE(old.renderOpenFolder);
        CHECK(old.audio == gui::AudioDeviceSettings{});
        CHECK(old.sync == engine::SyncSettings{});
        CHECK(old.rememberedLoads.empty());
    }
    // A wrong value names its field.
    for (auto [field, bad] : {std::pair{"audio_threads", "65"},
                              {"audio_threads", "1.5"},
                              {"hybrid_scheduling", "1"},
                              {"hybrid_scheduling", "\"auto\""},
                              {"lock_memory", "1"},
                              {"prevent_deep_idle", "\"true\""},
                              {"render_directory", "\"relative\""},
                              {"copy_imported_media", "1"},
                              {"stack_recorded_takes", "\"on\""},
                              {"automation_follows_items", "\"on\""},
                              {"plugin_isolation", "\"inherit\""},
                              {"plugin_isolation", "1"},
                              {"render_open_folder", "\"no\""}}) {
        REQUIRE(writeFileAtomic(file, std::string(R"({"schema":"supple.preferences/1.6",")") +
                                          field + "\":" + bad + "}"));
        const Error rejected = skipped(file);
        CHECK(rejected.path == std::string("/") + field);
        CHECK_FALSE(rejected.hint.empty());
    }
    // A remembered choice that cannot be read names its entry.
    for (const char* bad : {R"([{"format":"clap","id":"a","build_id":"b","mode":"maybe"}])",
                            R"([{"format":"clap","id":"a","mode":"bridge"}])", R"({"a":1})"}) {
        REQUIRE(writeFileAtomic(
            file,
            std::string(R"({"schema":"supple.preferences/1.10","plugin_overrides":)") + bad + "}"));
        const Error rejected = skipped(file);
        CHECK(rejected.path.rfind("/plugin_overrides", 0) == 0);
        CHECK_FALSE(rejected.hint.empty());
    }
    // So does a wrong audio device value, under /audio.
    for (auto [field, bad] : {std::pair{"backend", "\"alsa\""},
                              {"host_api", "1"},
                              {"record", "\"yes\""},
                              {"rate", "-1"},
                              {"rate", "\"48000\""},
                              {"block", "8"},
                              {"block", "256.5"},
                              {"force_graph", "0"}}) {
        REQUIRE(
            writeFileAtomic(file, std::string(R"({"schema":"supple.preferences/1.5","audio":{")") +
                                      field + "\":" + bad + "}}"));
        const Error rejected = skipped(file);
        CHECK(rejected.code == "preferences.audio");
        CHECK(rejected.path == std::string("/audio/") + field);
        CHECK_FALSE(rejected.hint.empty());
    }
    // And a wrong sync value, under /sync (1.7).
    for (auto [field, bad] : {std::pair{"source", "\"smpte\""},
                              {"offset_ms", "\"5\""},
                              {"ltc_input", "0"},
                              {"freewheel_frames", "1000"}}) {
        REQUIRE(
            writeFileAtomic(file, std::string(R"({"schema":"supple.preferences/1.7","sync":{")") +
                                      field + "\":" + bad + "}}"));
        const Error rejected = skipped(file);
        CHECK(rejected.code == "preferences.sync");
        CHECK(rejected.path == std::string("/sync/") + field);
        CHECK_FALSE(rejected.hint.empty());
    }
    // Each is skipped on its own; the settings beside it are used.
    REQUIRE(writeFileAtomic(file,
                            R"({"schema":"supple.preferences/1.10","lock_memory":"on",)"
                            R"("audio":{"block":8},"audio_threads":3,"plugin_overrides":[)"
                            R"({"format":"clap","id":"a","build_id":"b","mode":"maybe"},)"
                            R"({"format":"clap","id":"a","build_id":"b","mode":"bridge"}]})"));
    const auto partly = gui::Preferences::load(file);
    CHECK(partly.problems.size() == 3);
    CHECK(partly->audioThreads == 3);
    CHECK(partly->audio == gui::AudioDeviceSettings{});
    REQUIRE(partly->rememberedLoads.size() == 1);
    CHECK(partly->rememberedLoads[0].mode == "bridge");
}

TEST_CASE(
    "preferences: memory toggle shows intent and effective failure, and follows save-error "
    "pattern") {
    auto ops = std::make_shared<engine::RuntimeProtectionOps>();
    int lockError = EPERM, locks = 0, unlocks = 0;
    ops->lockMemory = [&](int) {
        ++locks;
        errno = lockError;
        return lockError ? -1 : 0;
    };
    ops->unlockMemory = [&] {
        ++unlocks;
        return 0;
    };
    ops->memoryLimit = [](engine::MemoryLimit* limit) {
        limit->rlim_cur = 0;
        return 0;
    };
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    Fixture f(ops);
    REQUIRE(f.ok);
    views::MouseMap map;
    gui::MouseDialog mouse(*f.root, map, f.notices);
    const auto file = f.dir / "preferences.json";
    gui::PreferencesStore store(*f.app, gui::Preferences{}, file);
    gui::PreferencesDialog prefs(*f.root, store, mouse, f.notices);
    prefs.onLinux = true;  // the rows every platform can test
    prefs.open();
    f.root->frame(false);
    REQUIRE(f.root->click("prefs.advanced.toggle"));  // the low-level settings
    f.root->frame(false);
    const float offHeight = f.node("prefs")->bounds().h;
    // No space reserved for empty notes (eight would add ~190); 832 with the
    // Hybrid CPU scheduling row.
    CHECK(offHeight < 832);
    CHECK_FALSE(f.node("prefs.memory.note.0")->visible);
    CHECK_FALSE(f.node("prefs.latency.note.0")->visible);
    for (const char* id : {"prefs.memory.set", "prefs.latency.set"}) {
        CHECK(f.node(id)->bounds().x == f.node("prefs.threads.set")->bounds().x);
        CHECK(f.node(id)->bounds().w == f.node("prefs.threads.set")->bounds().w);
    }
    REQUIRE(f.root->click("prefs.memory.set"));
    CHECK(store.values().lockMemory);
    CHECK(f.node("prefs.memory.set")->valueText() == "On");
    CHECK(f.node("prefs.memory.note.0")->valueText() == "Applies when the engine starts");
    CHECK(locks == 0);
    f.root->frame(false);
    const float pendingHeight = f.node("prefs")->bounds().h;
    CHECK(pendingHeight > offHeight);
    CHECK(f.node("prefs.memory.note.0")->visible);
    CHECK_FALSE(f.node("prefs.memory.note.1")->visible);
    REQUIRE(f.app->startEngine(backend, {}, {.anticipative = false, .workers = 0}));
    prefs.refresh();
    CHECK(f.node("prefs.memory.note.0")->valueText().find("errno") != std::string::npos);
    CHECK(gui::Preferences::load(file)->lockMemory);
    f.root->frame(false);
    CHECK(f.node("prefs")->bounds().h > pendingHeight);
    REQUIRE(store.change([&](gui::Preferences& p) { p.lockMemory = false; }));
    f.root->frame(false);
    CHECK_FALSE(f.node("prefs.memory.note.0")->visible);
    CHECK(f.node("prefs")->bounds().h == offHeight);
    lockError = 0;
    REQUIRE(store.change([&](gui::Preferences& p) { p.lockMemory = true; }));
    CHECK(f.node("prefs.memory.note.0")->valueText() == "Locked");
    f.root->frame(false);
    CHECK(f.node("prefs")->bounds().h == pendingHeight);
    f.app->stopEngine();
    prefs.refresh();
    CHECK(f.node("prefs.memory.note.0")->valueText() == "Applies when the engine starts");
    CHECK(unlocks == 1);
    std::filesystem::remove(file);
    std::filesystem::create_directory(file);
    CHECK_FALSE(store.change([&](gui::Preferences& p) { p.lockMemory = false; }));
    CHECK(store.values().lockMemory);
    CHECK(f.app->engineHost().memoryLock().requested);
}

TEST_CASE(
    "preferences: CPU idle toggle persists failures and refreshes effective lifecycle status") {
    auto ops = std::make_shared<engine::RuntimeProtectionOps>();
    int openError = EACCES, opens = 0, closes = 0;
    ops->openLatency = [&](const char*, int) {
        ++opens;
        errno = openError;
        return openError ? -1 : 73;
    };
    ops->writeLatency = [](int, const void*, std::size_t size) -> engine::ProtectionWriteSize {
        return static_cast<engine::ProtectionWriteSize>(size);
    };
    ops->closeLatency = [&](int) {
        ++closes;
        return 0;
    };
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    Fixture f(ops);
    REQUIRE(f.ok);
    views::MouseMap map;
    gui::MouseDialog mouse(*f.root, map, f.notices);
    const auto file = f.dir / "preferences.json";
    gui::PreferencesStore store(*f.app, gui::Preferences{}, file);
    gui::PreferencesDialog prefs(*f.root, store, mouse, f.notices);
    prefs.onLinux = true;  // the rows every platform can test
    prefs.open();
    f.root->frame(false);
    REQUIRE(f.root->click("prefs.advanced.toggle"));  // the low-level settings
    f.root->frame(false);
    const float offHeight = f.node("prefs")->bounds().h;
    CHECK_FALSE(f.node("prefs.latency.note.0")->visible);
    REQUIRE(f.root->click("prefs.latency.set"));
    CHECK(store.values().preventDeepIdle);
    CHECK(f.node("prefs.latency.note.0")->valueText() == "Applies when the engine starts");
    CHECK(opens == 0);
    REQUIRE(f.app->startEngine(backend, {}, {.anticipative = false, .workers = 0}));
    prefs.refresh();
    CHECK(f.node("prefs.latency.note.0")->valueText().find("errno 13") != std::string::npos);
    CHECK(gui::Preferences::load(file)->preventDeepIdle);
    REQUIRE(store.change([&](gui::Preferences& p) { p.preventDeepIdle = false; }));
    f.root->frame(false);
    CHECK_FALSE(f.node("prefs.latency.note.0")->visible);
    CHECK(f.node("prefs")->bounds().h == offHeight);
    CHECK_FALSE(store.change([&](gui::Preferences& p) { p.preventDeepIdle = true; }));
    CHECK(gui::Preferences::load(file)->preventDeepIdle);
    CHECK(store.values().preventDeepIdle);
    CHECK(f.node("prefs.latency.set")->valueText() == "On");
    REQUIRE(store.change([&](gui::Preferences& p) { p.preventDeepIdle = false; }));
    openError = 0;
    REQUIRE(store.change([&](gui::Preferences& p) { p.preventDeepIdle = true; }));
    CHECK(f.node("prefs.latency.note.0")->valueText() == "Requested: 20 µs");
    f.app->stopEngine();
    prefs.refresh();
    CHECK(f.node("prefs.latency.note.0")->valueText() == "Applies when the engine starts");
    CHECK(closes == 1);
    std::filesystem::remove(file);
    std::filesystem::create_directory(file);
    CHECK_FALSE(store.change([&](gui::Preferences& p) { p.preventDeepIdle = false; }));
    CHECK(store.values().preventDeepIdle);
    CHECK(f.app->engineHost().cpuIdleLatency().requested);
}
