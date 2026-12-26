// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The shell: the status line, input menus, the track list and drops.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "app_rig.h"
#include "mixer/mixer.h"
#include "panels/browser_drag.h"
#include "plugins/param_menu.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/ui/controls.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"
#include "supple/views/launcher.h"
#include "supple/views/modulation_words.h"
#include "transport/tap_tempo_button.h"

using namespace supple;
using gui::test::App;
using gui::test::AppShell;
using gui::test::ids;
using gui::test::pressAt;
using gui::test::texts;

TEST_CASE("recording writer errors stay visible while healthy targets continue") {
    App a;
    REQUIRE(a.ok);
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    auto payload = json::Value::object({{"file", "media/rec/Vocal-1.wav"},
                                        {"error", "file.write: short write"},
                                        {"message", "short write"}});
    shell.engineEvents({{"record.error", payload}});
    shell.sync();
    a.root->frame(false);
    const auto* status = a.root->find("status");
    REQUIRE(status);
    CHECK(status->valueText().find("Recording failed") != std::string::npos);
    CHECK(status->valueText().find("short write") != std::string::npos);
    CHECK(status->valueText().find("Vocal-1.wav") != std::string::npos);
    CHECK(status->valueText().find("kept") != std::string::npos);
    a.snapshot("recording-write-error.png");
    // So is a render that could not join the project after it was done.
    auto failed = json::Value::object({{"label", "render.add_to_project"},
                                       {"error", "render.stale_target: another project"},
                                       {"message", "another project"}});
    shell.engineEvents({{"bus.post_failed", failed}});
    shell.sync();
    CHECK(status->valueText().ends_with(
        "The rendered files were not added to the project: another project"));
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

// A recording's commit warnings reach the status line from the engine's record.warning events,
// whoever stopped it: here an agent's transport.stop, then the engine halting with nobody's
// command to answer. Every record.warning shows, each message once.
TEST_CASE("the status line shows a recording's warnings, whoever stopped it") {
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    App a;
    REQUIRE(a.ok);
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    auto status = [&] {
        shell.sync();
        a.root->frame(false);
        const auto* node = a.root->find("status");
        REQUIRE(node);
        return node->valueText();
    };
    // Every record.warning, whatever its code, each message once; other topics are not its.
    auto warning = [](const char* code, const char* message) {
        return json::Value::object({{"code", code}, {"message", message}});
    };
    shell.engineEvents({{"record.warning", warning("record.stack_skipped", "a new item")},
                        {"record.warning", warning("record.take_beyond_item", "past the end")},
                        {"session.changed", json::Value::object()},
                        {"record.warning", warning("record.stack_skipped", "a new item")}});
    CHECK(shell.note.text() == "a new item; past the end");
    CHECK(status().find(" · a new item; past the end") != std::string::npos);
    // A recording error in the same batch comes first; the warnings follow, never replace it.
    auto failure = json::Value::object({{"message", "short write"}, {"file", "rec/Vocal-1.wav"}});
    shell.engineEvents({{"record.warning", warning("record.stack_skipped", "a new item")},
                        {"record.error", failure}});
    CHECK(shell.note.text().rfind("Recording failed: short write", 0) == 0);
    CHECK(shell.note.text().find("; a new item") != std::string::npos);

    REQUIRE(a.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                               {.anticipative = false}));
    const cmd::Origin agent{cmd::Origin::Type::Agent, "agent", {}};
    a.exec("track.add", R"({"name":"Recorded"})", agent);
    a.exec("track.set", R"({"track":"tr_1","armed":true,"record_input":[1,2]})", agent);
    audio::AudioData tone;
    tone.channels.assign(2, std::vector<float>(96000, 0.25f));
    REQUIRE(writeFileAtomic(a.dir / "held.wav",
                            std::span<const std::uint8_t>(*audio::encodeWav(tone))));
    auto add = json::Value::object(
        {{"track", "tr_1"}, {"audio_file", (a.dir / "held.wav").string()}, {"position", 0}});
    const std::string item = a.exec("item.add", json::writeCompact(add), agent)["item"].asString();
    a.exec("item.set", R"({"item":")" + item + R"(","locked":true})", agent);
    for (const bool halt : {false, true}) {
        CAPTURE(halt);
        shell.setStatus("");
        a.exec("transport.seek", R"({"seconds":0.5})", agent);
        a.exec("transport.record", "{}", agent);
        backend.run(8);
        shell.engineEvents(a.app->takeEvents());
        CHECK(shell.note.text().empty());  // nothing while it records
        if (halt)
            a.app->stopEngine();  // the engine's own stop: no command, no reply
        else
            a.exec("transport.stop", "{}", agent);  // an agent's: the GUI did not ask
        shell.engineEvents(a.app->takeEvents());    // what the app does each pass
        // The note, which the status line shows once the new item's audio is prepared.
        const std::string text = shell.note.text();
        // The item by name, never its id (views::objectNames).
        CHECK(text.find("not a take of held") != std::string::npos);
        CHECK(text.find(item) == std::string::npos);
        CHECK(text.find("locked") != std::string::npos);
        if (halt) break;
    }
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

// A note is transient: it goes after StatusNote::kLife, and when another project opens (a
// launcher refusal once stayed on screen until the app was restarted).
TEST_CASE("the status line's note goes after a while and with its project") {
    App a;
    REQUIRE(a.ok);
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    // The shell's own clock, stepped by hand (no real time decides this test).
    std::chrono::steady_clock::time_point now{std::chrono::hours(1)};
    shell.note.clock = [&] { return now; };
    a.root->setContent(shell.build(*a.root, *a.actions));
    auto status = [&] {
        shell.sync();
        a.root->frame(false);
        const auto* node = a.root->find("status");
        REQUIRE(node);
        return node->valueText();
    };
    const char* refusal = "Clip launcher: 3 items need 3 scenes from Scene 1, and there is 1";
    shell.setStatus(refusal);
    CHECK(status().find(refusal) != std::string::npos);
    REQUIRE(shell.nextDeadline());  // the app wakes to clear it
    CHECK(*shell.nextDeadline() == now + gui::StatusNote::kLife);
    // Still there just before its life ends, gone at its end.
    now += gui::StatusNote::kLife - std::chrono::milliseconds(1);
    CHECK(status().find(refusal) != std::string::npos);
    now += std::chrono::milliseconds(1);
    CHECK(status().find(refusal) == std::string::npos);
    CHECK(shell.note.text().empty());
    CHECK_FALSE(shell.nextDeadline());
    // A newer note lives its own full life.
    shell.setStatus("first");
    now += std::chrono::seconds(5);
    shell.setStatus("second");
    now += std::chrono::seconds(5);
    CHECK(status().find("second") != std::string::npos);
    // Another project: the note goes at once, whatever its age.
    REQUIRE(a.dispatcher->execute(
        {"project.new", json::Value::object(), {cmd::Origin::Type::Ui, "gui", {}}}));
    CHECK(status().find("second") == std::string::npos);
    CHECK(shell.note.text().empty());
    // One said once the new project is open (a load's own note) stays.
    shell.setStatus("opened");
    CHECK(status().find("opened") != std::string::npos);
    // What goes on in the background is said when there is no note, for as long as it does.
    std::string saving = "Saving Song.json… 42%";
    shell.note.underway = [&] { return gui::StatusNote::Work{saving, {}}; };
    CHECK(status().find("opened") != std::string::npos);
    now += gui::StatusNote::kLife;
    CHECK(status().find(saving) != std::string::npos);
    now += 2 * gui::StatusNote::kLife;
    CHECK(status().find(saving) != std::string::npos);
    saving.clear();
    CHECK(status().find("Saving") == std::string::npos);
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("the status line shows what runs in the background and offers to cancel it") {
    App a;
    REQUIRE(a.ok);
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    std::string running, action, cancelled;
    for (const char* id : {"test.export", "test.save"})
        a.actions->addUi(id, id, [&cancelled, id] { cancelled = id; });
    shell.note.underway = [&] {
        return running.empty() ? gui::StatusNote::Work{} : gui::StatusNote::Work{running, action};
    };
    auto status = [&] {
        shell.sync();
        a.root->frame(false);
        return a.root->find("status")->valueText();
    };
    const auto offered = [&] { return a.root->find("status.cancel")->visible; };
    status();
    CHECK_FALSE(offered());
    // The note that says it began gives way to how far it is; another one stays its time.
    shell.setStatus("Exporting…");
    running = "Exporting… 42%";
    action = "test.export";
    CHECK(status().ends_with("Exporting… 42%"));
    CHECK(offered());
    // Cancel ends what is shown.
    REQUIRE(a.root->click("status.cancel"));
    CHECK(cancelled == "test.export");
    action = "test.save";
    status();
    REQUIRE(a.root->click("status.cancel"));
    CHECK(cancelled == "test.save");
    shell.setStatus("Item moved");
    CHECK(status().ends_with("Item moved"));
    shell.setStatus("");
    CHECK(status().ends_with("Exporting… 42%"));
    running.clear();
    CHECK(status().find("Exporting") == std::string::npos);
    CHECK_FALSE(offered());
}

TEST_CASE("the TCP's input menu lists the device's ports and picks one") {
    App a;
    if (!a.ok) return;
    // What engine.inputs answers: three capture ports and two MIDI devices,
    // named the way PipeWire's JACK reports them; empty while stopped.
    bool running = true;
    auto inputs = [&running] {
        auto v = json::Value::object({{"running", running}, {"backend", "stub"}});
        json::Value audio = json::Value::array();
        json::Value midi = json::Value::array();
        if (running) {
            for (int ch = 1; ch <= 3; ++ch) {
                audio.push_back(json::Value::object(
                    {{"channel", static_cast<std::int64_t>(ch)},
                     {"port", "M Series Pro:capture_AUX" + std::to_string(ch - 1)}}));
            }
            midi.push_back(json::Value("Keystation"));
            midi.push_back(json::Value("Launchpad"));
        }
        v["audio"] = std::move(audio);
        v["midi"] = std::move(midi);
        return v;
    };
    AppShell rig(a, inputs);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    const cmd::Origin ui{cmd::Origin::Type::Ui, "gui-test", {}};
    auto add = json::Value::object({{"name", "Gtr"}});
    auto created = requireValue(a.dispatcher->execute({"track.add", std::move(add), ui}));
    const std::string track = created["track"].asString();
    const model::Id id = *model::Id::parse(track);
    shell.sync();
    a.root->frame(false);
    // The TCP pools its rows, so the control is re-fetched after every change.
    auto inputButton = [&]() -> ui::Node* {
        return shell.arrange()->tcpPanel().controlNode(id, "input");
    };
    // The menu lives in the popup on the overlay: take the list out of it.
    auto openMenu = [&]() -> ui::List* {
        ui::Node* button = inputButton();
        REQUIRE(button);
        pressAt(*a.root, *button);
        a.root->frame(false);
        ui::Node* frame = a.root->find("popup");
        if (!frame) return nullptr;
        for (const auto& child : frame->children())
            if (auto* list = dynamic_cast<ui::List*>(child.get())) return list;
        return nullptr;
    };
    REQUIRE(inputButton());
    CHECK(inputButton()->valueText() == "in \u2014");  // nothing chosen yet
    auto checked = [](const ui::List& list) {
        std::vector<std::string> out;
        for (const auto& item : ui::menuItems(list))
            if (item.checked) out.push_back(item.label);
        return out;
    };
    auto choose = [&](const std::string& label) {
        auto* menu = openMenu();
        REQUIRE(menu);
        const auto items = ui::menuItems(*menu);
        const auto found = std::find_if(items.begin(), items.end(),
                                        [&](const auto& item) { return item.label == label; });
        REQUIRE(found != items.end());
        menu->onActivate(static_cast<int>(found - items.begin()));
        shell.sync();
        a.root->frame(false);
    };
    auto* menu = openMenu();
    REQUIRE(menu);
    CHECK(ui::menuItems(*menu).front().label == "No input");
    CHECK(ui::menuItems(*menu)[1].separator);
    CHECK(checked(*menu) == std::vector<std::string>{"No input"});
    a.snapshot("tcp-input-menu.png");
    a.root->closePopups();
    choose("M Series Pro:capture_AUX1");
    CHECK(inputButton()->valueText().rfind("AUX1", 0) == 0);
    choose("M Series Pro:capture_AUX0 + M Series Pro:capture_AUX1");
    CHECK(inputButton()->valueText().rfind("AUX0", 0) == 0);
    choose("Keystation");
    CHECK(shell.menus().inputLabel(id) == "Keystation");
    REQUIRE(model::midiInputRoute(a.app->head(), id));
    menu = openMenu();
    REQUIRE(menu);
    CHECK(checked(*menu) == std::vector<std::string>{"Keystation", "New take for each pass"});
    a.root->closePopups();
    running = false;
    menu = openMenu();
    REQUIRE(menu);
    CHECK_FALSE(ui::menuItems(*menu)[2].enabled);
    menu->onActivate(2);
    CHECK(shell.menus().inputLabel(id) == "Keystation");
    a.root->closePopups();
    auto rack = json::Value::object({{"name", "Bells"}});
    auto made = requireValue(a.dispatcher->execute({"rack.add", std::move(rack), ui}));
    const model::Id out = *model::Id::parse(made["out"].asString());
    shell.sync();
    a.root->frame(false);
    const std::string outLabel = "Bells \u00bb " + model::moduleLabel(a.app->head(), out);
    choose(outLabel);
    CHECK_FALSE(model::midiInputRoute(a.app->head(), id));
    CHECK(shell.menus().inputLabel(id) == outLabel);
    REQUIRE(a.app->head().tracks.find(id)->record.input);
    CHECK(a.app->head().routes.find(*a.app->head().tracks.find(id)->record.input)->from.module ==
          out);
    menu = openMenu();
    REQUIRE(menu);
    CHECK(checked(*menu) == std::vector<std::string>{outLabel});
    a.snapshot("tcp-input-rack.png");
    a.root->closePopups();
    running = true;
    choose("Launchpad");
    CHECK(shell.menus().inputLabel(id) == "Launchpad");
    CHECK(model::midiInputRoute(a.app->head(), id));
    choose("No input");
    CHECK_FALSE(a.app->head().tracks.find(id)->record.input);
    CHECK_FALSE(a.app->head().tracks.find(id)->record.midiInput);
    CHECK(inputButton()->valueText() == "in \u2014");
    CHECK(a.app->head().racks.find(*model::Id::parse(made["rack"].asString())));
    choose(outLabel);
    choose("No input");
    CHECK_FALSE(a.app->head().tracks.find(id)->record.input);
    choose("M Series Pro:capture_AUX0");
    choose("No input");
    CHECK_FALSE(a.app->head().tracks.find(id)->record.input);
    // Detach the shell's tree while the shell (and the meter feed it holds a
    // reference to) is still alive: its rows release their meters on the way
    // out.
    a.root->closePopups();
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

// Diagnostic tests asserting the observed buggy behavior; not proposed regressions.
TEST_CASE("same-version project replacement resnapshots the arrange") {
    App a;
    REQUIRE(a.ok);
    auto add = [&](const char* name) {
        auto args = json::Value::object({{"name", name}});
        auto r = requireValue(a.dispatcher->execute({"track.add", args, {}}));
        return *model::Id::parse(r["track"].asString());
    };
    const auto id = add("Old project");
    REQUIRE(a.app->save(a.dir / "old.json"));
    REQUIRE(a.app->newProject({}));
    REQUIRE(add("New project") == id);
    REQUIRE(a.app->save(a.dir / "new.json"));
    REQUIRE(a.app->open(a.dir / "old.json"));
    AppShell rig(a, {}, false);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    shell.sync();
    const auto shown = shell.arrange()->session().version;
    REQUIRE(a.app->open(a.dir / "new.json"));
    REQUIRE(a.app->head().version == shown);
    shell.sync();
    CHECK(a.app->head().tracks.find(id)->name == "New project");
    CHECK(shell.arrange()->session().tracks.find(id)->name == "New project");
}

TEST_CASE("input menu: No input clears channels in a mixed strip selection") {
    App a;
    if (!a.ok) return;
    const cmd::Origin origin{cmd::Origin::Type::Test, "inputs", {}};
    auto rack = a.exec("rack.add", R"({"name":"Voice"})", origin);
    const auto channel = rack["track"].asString();
    const auto midi = a.exec("track.add", R"({"name":"Keys"})", origin)["track"].asString();
    const auto buss = a.exec("track.add", R"({"type":"buss"})", origin)["track"].asString();
    a.exec("track.set", R"({"track":")" + midi + R"(","record_midi":"*"})", origin);
    const auto channelId = *model::Id::parse(channel), midiId = *model::Id::parse(midi);
    const auto input = a.app->head().tracks.find(channelId)->record.input;
    a.selection.selectTracks(ids({channel, midi, buss, "tr_0"}));
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    std::string error;
    a.notices.onError = [&](const std::string& text) { error = text; };
    a.root->setContent(shell.build(*a.root, *a.actions));
    shell.sync();
    a.root->frame(false);
    shell.menus().openInputs(channelId, {100, 100, 20, 20});
    a.root->frame(false);
    auto* menu = a.root->find("tcp.input." + channel);
    REQUIRE(menu);
    const auto items = ui::menuItems(*menu);
    REQUIRE(items.front().label == "No input");
    const auto clear = items.front().run;
    a.root->closePopups();
    clear();
    CHECK(error.empty());
    CHECK_FALSE(a.app->head().tracks.find(channelId)->record.input);
    CHECK_FALSE(a.app->head().tracks.find(midiId)->record.midiInput);
    if (error.empty()) {
        a.exec("history.undo", "{}", origin);
        CHECK(a.app->head().tracks.find(channelId)->record.input == input);
        CHECK(model::midiInputRoute(a.app->head(), midiId));
    }
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("input menu: recorded MIDI makes takes or adds to the notes, and notes sent here count") {
    App a;
    if (!a.ok) return;
    const cmd::Origin origin{cmd::Origin::Type::Test, "inputs", {}};
    const auto keys = a.exec("track.add", R"({"name":"Keys"})", origin)["track"].asString();
    const auto arp = a.exec("track.add", R"({"name":"Arp"})", origin)["track"].asString();
    const auto pads = a.exec("track.add", R"({"name":"Pads"})", origin)["track"].asString();
    const model::Id keysId = *model::Id::parse(keys), arpId = *model::Id::parse(arp);
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    using Rows = std::vector<std::string>;
    // The rows under the heading, the chosen one marked, after choosing `pick` of them if any.
    const auto rows = [&](const model::Id& track, const std::string& pick = {}) {
        for (const bool picking : {true, false}) {
            shell.sync();
            a.root->frame(false);
            shell.menus().openInputs(track, {100, 100, 20, 20});
            a.root->frame(false);
            auto* menu = a.root->find("tcp.input." + track.str());
            REQUIRE(menu);
            const auto span = ui::menuItems(*menu);
            const std::vector<ui::MenuItem> items(span.begin(), span.end());
            a.root->closePopups();
            Rows out;
            auto at = std::find_if(items.begin(), items.end(),
                                   [](const auto& item) { return item.label == "Recorded MIDI"; });
            if (at != items.end()) {
                CHECK_FALSE(at->enabled);
                for (++at; at != items.end() && !at->separator; ++at) {
                    if (picking && at->label == pick) at->run();
                    out.push_back((at->checked ? "* " : "") + at->label);
                }
            }
            if (!picking || pick.empty()) return out;
        }
        return Rows{};
    };
    const auto mode = [&](const model::Id& track) {
        return a.app->head().tracks.find(track)->record.mode;
    };
    // Nothing brings the track MIDI: there is nothing to choose.
    CHECK(rows(keysId).empty());
    a.exec("track.set", R"({"track":")" + keys + R"(","record_midi":"*"})", origin);
    CHECK(rows(keysId) == Rows{"* New take for each pass", "Add to the notes (overdub)"});
    CHECK(rows(keysId, "Add to the notes (overdub)") ==
          Rows{"New take for each pass", "* Add to the notes (overdub)"});
    CHECK(mode(keysId) == model::RecordMode::MidiOverdub);
    // A track that another one sends its notes to records them without an input of its own.
    a.exec("route.add", R"({"from":")" + pads + R"(","to":")" + keys + R"(","midi":{}})", origin);
    a.exec("route.add", R"({"from":")" + keys + R"(","to":")" + arp + R"(","midi":{}})", origin);
    CHECK(rows(arpId) == Rows{"* Not the notes sent here", "New take for each pass",
                              "Add to the notes (overdub)"});
    CHECK(rows(arpId, "New take for each pass") == Rows{"Not the notes sent here",
                                                        "* New take for each pass",
                                                        "Add to the notes (overdub)"});
    CHECK(mode(arpId) == model::RecordMode::MidiReplace);
    CHECK(rows(keysId, "New take for each pass, with the notes sent here") ==
          Rows{"New take for each pass", "* New take for each pass, with the notes sent here",
               "Add to the notes (overdub)"});
    shell.menus().openInputs(keysId, {100, 100, 20, 20});
    a.root->frame(false);
    a.snapshot("tcp-input-midi.png");
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("shell: a refused edit from the track panel or the timeline reaches the status line") {
    App a;
    if (!a.ok) return;
    const cmd::Origin origin{cmd::Origin::Type::Test, "refusals", {}};
    const auto midi = a.exec("track.add", R"({"name":"Keys"})", origin)["track"].asString();
    a.exec("track.set", R"({"track":")" + midi + R"(","record_midi":"*"})", origin);
    a.selection.selectTracks(ids({midi}));
    // The app sets no hook of its own: the shell's default is the status line.
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    shell.sync();
    a.root->frame(false);
    auto* status = dynamic_cast<ui::Label*>(a.root->find("status"));
    REQUIRE(status);
    // The track panel's input menu, run after another project has opened:
    // the shell refuses the stale edit, and says so.
    const model::Id midiId = *model::Id::parse(midi);
    shell.menus().openInputs(midiId, {100, 100, 20, 20});
    a.root->frame(false);
    auto* menu = a.root->find("tcp.input." + midi);
    REQUIRE(menu);
    const auto clear = ui::menuItems(*menu).front().run;
    a.root->closePopups();
    a.exec("project.new", "{}", origin);
    clear();
    CHECK(status->text() == "The project changed: open the menu again");
    // The timeline's gestures report there too.
    shell.sync();
    a.root->frame(false);
    REQUIRE(shell.arrange()->gestures().onError);
    shell.arrange()->gestures().onError(Error("item.locked", "it_1 is locked"));
    // Named at once (the new project has no it_1), never the id.
    CHECK(status->text() == "a removed item is locked");
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("input menu: replacing selected rack Outs reports the affected channels") {
    App a;
    if (!a.ok) return;
    const cmd::Origin origin{cmd::Origin::Type::Test, "inputs", {}};
    const auto voice = a.exec("rack.add", R"({"name":"Voice"})", origin)["track"].asString();
    const auto pad = a.exec("rack.add", R"({"name":"Pad"})", origin)["track"].asString();
    const auto channel = a.exec("track.add", R"({"name":"Keys"})", origin)["track"].asString();
    a.selection.selectTracks(ids({channel, voice, pad}));
    auto inputs = [] {
        return *json::parse(
            R"({"running":true,"audio":[{"channel":1,"port":"Mic"}],"midi":["Keyboard"]})");
    };
    AppShell rig(a, inputs);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    for (const char* label : {"Keyboard", "Mic"}) {
        shell.sync();
        a.root->frame(false);
        shell.menus().openInputs(*model::Id::parse(channel), {100, 100, 20, 20});
        a.root->frame(false);
        auto* menu = a.root->find("tcp.input." + channel);
        REQUIRE(menu);
        auto items = ui::menuItems(*menu);
        const auto at = std::find_if(items.begin(), items.end(),
                                     [&](const auto& i) { return i.label == label; });
        REQUIRE(at != items.end());
        const auto choose = at->run;
        a.root->closePopups();
        choose();
        shell.sync();
        a.root->frame(false);
        const auto text = a.root->find("status")->valueText();
        CHECK(text.find("rack inputs") != std::string::npos);
        CHECK(text.find("Voice") != std::string::npos);
        CHECK(text.find("Pad") != std::string::npos);
        for (const auto& id : {voice, pad}) {
            const auto* t = a.app->head().tracks.find(*model::Id::parse(id));
            REQUIRE(t->record.input);
            CHECK_FALSE(a.app->head().routes.find(*t->record.input)->from.module);
        }
        a.snapshot("input-replacements.png");
        a.exec("history.undo", "{}", origin);
    }
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("input menu: single-track changes preserve an earlier status note") {
    App a;
    if (!a.ok) return;
    const cmd::Origin origin{cmd::Origin::Type::Test, "inputs", {}};
    const auto channel = a.exec("track.add", R"({"name":"Keys"})", origin)["track"].asString();
    const auto rack = a.exec("rack.add", R"({"name":"Voice"})", origin);
    const auto out = *model::Id::parse(rack.find("out")->asString());
    const auto id = *model::Id::parse(channel);
    const auto outLabel = "Voice \u00bb " + model::moduleLabel(a.app->head(), out);
    a.selection.selectTracks(ids({channel}));
    auto inputs = [] {
        return *json::parse(
            R"({"running":true,"audio":[{"channel":1,"port":"Mic"}],"midi":["Keyboard"]})");
    };
    AppShell rig(a, inputs);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    for (const auto& label :
         {std::string("Keyboard"), std::string("Mic"), outLabel, std::string("No input")}) {
        shell.sync();
        a.root->frame(false);
        shell.setStatus("Render completed");
        shell.menus().openInputs(id, {100, 100, 20, 20});
        a.root->frame(false);
        auto* menu = a.root->find("tcp.input." + channel);
        REQUIRE(menu);
        const auto items = ui::menuItems(*menu);
        const auto at = std::find_if(items.begin(), items.end(),
                                     [&](const auto& item) { return item.label == label; });
        REQUIRE(at != items.end());
        const auto choose = at->run;
        a.root->closePopups();
        choose();
        shell.sync();
        a.root->frame(false);
        CHECK(a.root->find("status")->valueText().find("Render completed") != std::string::npos);
        CHECK(shell.menus().inputLabel(id) == (label == "No input" ? "in \u2014" : label));
    }
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("an empty project takes a dropped file and has + track; both track counts agree") {
    App a(1200, 800);
    REQUIRE(a.ok);
    const cmd::Origin origin{cmd::Origin::Type::Test, "t", {}};
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    shell.sync();
    a.root->frame(false);
    views::Lanes& lanes = shell.arrange()->lanes();
    // Both the track header and the empty canvas can start a session. The
    // illustration and shortcuts must leave the lanes available for a drop.
    const ui::Rect area = lanes.bounds();
    CHECK(shell.fileTargetAt({area.x + area.w / 2, area.y + area.h / 2}));
    bool named = false;
    std::function<void(ui::Node&)> walk = [&](ui::Node& node) {
        if (node.valueText() == "Add track") named = true;
        for (auto& child : node.children()) walk(*child);
    };
    walk(*a.root->content());
    CHECK(named);
    a.snapshot("empty-project.png");
    auto r = a.dispatcher->execute({"track.add",
                                    json::parse(R"({"name":"Bass"})").value(),
                                    {cmd::Origin::Type::Test, "t", {}}});
    REQUIRE(r);
    shell.sync();
    a.root->frame(false);
    // The status line counts the tracks (the panel's header has no count):
    // channels and busses, not the master, and not an automation lane.
    a.exec("track.add", R"({"name":"Keys"})", origin);
    a.exec("track.add", R"({"type":"buss","name":"Band"})", origin);
    a.exec("track.add", R"({"type":"master","name":"Cue"})", origin);
    a.exec("env.add", R"({"track":"tr_1","param":"volume","points":[{"bar":1,"value":0}]})",
           origin);
    shell.sync();
    a.root->frame(false);
    CHECK(views::countTracks(a.app->head()) == 3);
    CHECK(a.app->head().tracks.size() == 5);               // with the two masters
    CHECK(shell.arrange()->trackLayout().rowCount() > 3);  // the lane is a row
    CHECK(a.root->find("tcp-header")->valueText().find('3') == std::string::npos);
    CHECK(a.root->find("status")->valueText().rfind("3 tracks  ", 0) == 0);
}

TEST_CASE("the track list's \"fx\" takes the warning colour by the mixer's rule") {
    engine::FxFailures failures;
    App a(1200, 800);
    REQUIRE(a.ok);
    const cmd::Origin origin{cmd::Origin::Type::Test, "t", {}};
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    shell.attention().reports = failures;
    // Any installed plug-in will do: both tracks hold one of it (a partial build has none).
    auto listed = a.exec("plugin.list", "{}", origin);
    if (listed["plugins"].asArray().empty()) {
        MESSAGE("skipped: no plugins (a partial build)");
        return;
    }
    const std::string plugin = listed["plugins"].asArray().front()["id"].asString();
    const std::string track = a.exec("track.add", R"({"name":"Bass"})", origin)["track"].asString();
    const std::string quiet = a.exec("track.add", R"({"name":"Keys"})", origin)["track"].asString();
    const std::string fx =
        a.exec("fx.add", R"({"track":")" + track + R"(","plugin":")" + plugin + R"("})",
               origin)["fx"]
            .asString();
    (void)a.exec("fx.add", R"({"track":")" + quiet + R"(","plugin":")" + plugin + R"("})", origin);
    shell.sync();
    a.root->frame(false);
    auto colour = [&](const std::string& id) {
        auto* button = dynamic_cast<ui::Button*>(
            shell.arrange()->tcpPanel().controlNode(*model::Id::parse(id), "fx"));
        REQUIRE(button);
        return button->textColor();
    };
    CHECK(colour(track).empty());
    // Disabled: both tracks hold Hickory, so both marks; the rule is the chain's, as in the mixer.
    a.exec("plugin.override", R"({"plugin":")" + plugin + R"(","mode":"disable"})", origin);
    shell.sync();
    a.root->frame(false);
    CHECK(colour(track) == "meter-hot");
    CHECK(colour(quiet) == "meter-hot");
    a.exec("plugin.override", R"({"plugin":")" + plugin + R"(","mode":"normal"})", origin);
    shell.sync();
    CHECK(colour(track).empty());
    // Failed counts the same, and only for the track that holds the failed plug-in.
    failures.try_emplace(*model::Id::parse(fx));
    shell.sync();
    a.root->frame(false);
    CHECK(colour(track) == "meter-hot");
    CHECK(colour(quiet).empty());
    failures.clear();
    shell.sync();
    CHECK(colour(track).empty());
    // The rule is for both chains: a plug-in only in a track's input chain marks "fx" as well
    // (the input chain was left out of the rule and no test noticed).
    const std::string voice =
        a.exec("track.add", R"({"name":"Voice"})", origin)["track"].asString();
    const std::string tap =
        a.exec("fx.add",
               R"({"track":")" + voice + R"(","plugin":")" + plugin + R"(","chain":"input"})",
               origin)["fx"]
            .asString();
    shell.sync();
    a.root->frame(false);
    CHECK(colour(voice).empty());
    a.exec("plugin.override", R"({"plugin":")" + plugin + R"(","mode":"disable"})", origin);
    shell.sync();
    a.root->frame(false);
    CHECK(colour(voice) == "meter-hot");
    a.exec("plugin.override", R"({"plugin":")" + plugin + R"(","mode":"normal"})", origin);
    shell.sync();
    CHECK(colour(voice).empty());
    failures.try_emplace(*model::Id::parse(tap));
    shell.sync();
    a.root->frame(false);
    CHECK(colour(voice) == "meter-hot");
    CHECK(colour(track).empty());
    failures.clear();
    shell.sync();
    CHECK(colour(voice).empty());
}

TEST_CASE("a plugin dragged from the browser lands on the track row or strip under the pointer") {
    App a(1200, 800);
    REQUIRE(a.ok);
    const cmd::Origin origin{cmd::Origin::Type::Test, "t", {}};
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    gui::Mixer mixer(*a.root, *a.actions, rig.meters);
    struct Detach {
        ui::Root& root;
        ~Detach() { root.setContent(std::make_unique<ui::Node>("detached")); }
    } detach{*a.root};
    const model::Id bass =
        *model::Id::parse(a.exec("track.add", R"({"name":"Bass"})", origin)["track"].asString());
    const model::Id keys =
        *model::Id::parse(a.exec("track.add", R"({"name":"Keys"})", origin)["track"].asString());
    // Keys' volume is automated: its lane is a row of its own under it.
    a.exec("env.add",
           R"({"track":")" + keys.str() + R"(","param":"volume","points":[{"bar":1,"value":0}]})",
           origin);
    auto frame = std::make_unique<ui::Node>("window");
    frame->layout.dir = ui::Layout::Dir::Column;
    frame->add(shell.build(*a.root, *a.actions));
    frame->add(mixer.build());
    a.root->setContent(std::move(frame));
    auto sync = [&] {
        shell.sync();
        mixer.sync(
            std::chrono::steady_clock::time_point{std::chrono::hours(1)});  // nothing is held
        a.root->frame(false);
    };
    sync();
    views::ArrangeView& arrange = *shell.arrange();
    const auto bassRow = arrange.trackLayout().indexOf(bass);
    const auto keysRow = arrange.trackLayout().indexOf(keys);
    REQUIRE(bassRow);
    REQUIRE(keysRow);
    auto centre = [](const ui::Rect& r) { return ui::Point{r.x + r.w / 2, r.y + r.h / 2}; };

    // A track's row is one target, its control panel and its lane together.
    const ui::Rect tcp = arrange.tcpRowRect(*bassRow), lane = arrange.rowRect(*bassRow);
    const auto onPanel = shell.trackTargetAt(centre(tcp));
    const auto onLane = shell.trackTargetAt(centre(lane));
    REQUIRE(onPanel);
    REQUIRE(onLane);
    CHECK(onPanel->track == bass);
    CHECK(onLane->track == bass);
    CHECK(onPanel->rect.x == tcp.x);
    CHECK(onPanel->rect.right() == lane.right());
    CHECK(onPanel->rect.y == tcp.y);
    CHECK(onPanel->rect.h == tcp.h);
    CHECK(onLane->rect.x == onPanel->rect.x);
    const auto onKeys = shell.trackTargetAt(centre(arrange.rowRect(*keysRow)));
    REQUIRE(onKeys);
    CHECK(onKeys->track == keys);
    // Not a target: an automation lane, the ruler, the transport bar, the
    // band at the panel's foot and the empty space under the last row.
    const auto envRow = arrange.trackLayout().indexOfEnv(a.app->head().envelopes.begin()->id);
    REQUIRE(envRow);
    CHECK_FALSE(shell.trackTargetAt(centre(arrange.rowRect(*envRow))));
    CHECK_FALSE(shell.trackTargetAt(centre(arrange.ruler().bounds())));
    CHECK_FALSE(shell.trackTargetAt(centre(a.root->find("transport.play")->bounds())));
    const ui::Rect panel = arrange.tcpPanel().bounds();
    CHECK_FALSE(shell.trackTargetAt({panel.x + 20, panel.bottom() - 4}));
    CHECK_FALSE(shell.trackTargetAt({lane.x + 40, arrange.lanesRect().bottom() - 4}));

    // A file lands in a lane that holds items, or under the last row (a new
    // track); not on the control panel, an automation lane or a buss.
    const model::Id buss = *model::Id::parse(
        a.exec("track.add", R"({"name":"Verb","type":"buss"})", origin)["track"].asString());
    sync();
    const auto bussRow = arrange.trackLayout().indexOf(buss);
    REQUIRE(bussRow);
    const ui::Rect lanes = arrange.lanesRect();
    const auto inLane = shell.fileTargetAt(centre(arrange.rowRect(*bassRow)));
    REQUIRE(inLane);
    CHECK(inLane->x == lanes.x);
    CHECK(inLane->w == lanes.w);
    CHECK(inLane->y == arrange.rowRect(*bassRow).y);
    CHECK(inLane->h == arrange.rowRect(*bassRow).h);
    CHECK_FALSE(shell.fileTargetAt(centre(arrange.tcpRowRect(*bassRow))));
    CHECK_FALSE(shell.fileTargetAt(centre(arrange.rowRect(*envRow))));
    CHECK_FALSE(shell.fileTargetAt(centre(arrange.rowRect(*bussRow))));
    CHECK_FALSE(shell.fileTargetAt(centre(arrange.ruler().bounds())));
    float lastBottom = lanes.y;
    for (std::size_t i = 0; i < arrange.trackLayout().rowCount(); ++i)
        lastBottom = std::max(lastBottom, arrange.rowRect(i).bottom());
    REQUIRE(lastBottom + 8 < lanes.bottom());
    const auto under = shell.fileTargetAt({lanes.x + 40, lastBottom + 4});
    REQUIRE(under);
    CHECK(under->y == lastBottom);
    CHECK(under->bottom() == lanes.bottom());
    CHECK(under->w == lanes.w);

    // The mixer's strips are targets only while it is shown.
    CHECK_FALSE(mixer.visible());
    CHECK_FALSE(mixer.trackTargetAt({600, 700}));
    mixer.setVisible(true);
    sync();
    const gui::Mixer::Strip* strip = nullptr;
    for (const gui::Mixer::Strip& st : mixer.strips())
        if (st.track == keys.str()) strip = &st;
    REQUIRE(strip);
    const auto onStrip = mixer.trackTargetAt(centre(strip->node->bounds()));
    REQUIRE(onStrip);
    CHECK(onStrip->track == keys);
    CHECK(onStrip->rect.w == strip->node->bounds().w);
    CHECK_FALSE(mixer.trackTargetAt(centre(arrange.rowRect(*bassRow))));

    // The drag: a chip follows the pointer, the track under it is outlined,
    // and the release there runs the drop.
    gui::BrowserDrag drag(*a.root);
    drag.addTracks([&](ui::Point p) { return mixer.trackTargetAt(p); });
    drag.addTracks([&](ui::Point p) { return shell.trackTargetAt(p); });
    std::vector<model::Id> drops;
    auto move = [&](ui::DragPhase phase, ui::Point at) {
        drag.toTrack("Nothing", phase, at, [&](const model::Id& track) { drops.push_back(track); });
    };
    const ui::Point nowhere = centre(a.root->find("transport.play")->bounds());
    const auto overlays = a.root->overlay().children().size();

    move(ui::DragPhase::Begin, nowhere);
    CHECK(drag.view().active);
    CHECK(drag.view().label == "Nothing");
    CHECK_FALSE(drag.view().track);
    CHECK_FALSE(drag.view().place);
    CHECK(a.root->overlay().children().size() == overlays + 1);
    REQUIRE(a.root->overlay().find("browser.drag"));
    // The pointer: "not allowed" where a release would do nothing, the move
    // cursor over a track.
    CHECK(a.root->cursor() == ui::Cursor::NotAllowed);
    move(ui::DragPhase::Move, centre(lane));
    REQUIRE(drag.view().track);
    CHECK(*drag.view().track == bass);
    CHECK(a.root->cursor() == ui::Cursor::Move);
    a.snapshot("plugin-drag.png");
    move(ui::DragPhase::Move, centre(strip->node->bounds()));
    REQUIRE(drag.view().track);
    CHECK(*drag.view().track == keys);
    // Released over nothing: no drop.
    move(ui::DragPhase::End, nowhere);
    CHECK_FALSE(drag.view().active);
    CHECK_FALSE(a.root->dragCursor());  // the pointer is the nodes' again
    CHECK(a.root->overlay().children().size() == overlays);
    CHECK(drops.empty());
    // Cancelled over a track: the same. Over the place the thing was picked
    // from (the browser gives it) the pointer is the move cursor: its own
    // place refuses nothing.
    move(ui::DragPhase::Begin, nowhere);
    CHECK(a.root->dragCursor() == ui::Cursor::NotAllowed);
    drag.home = [&] { return a.root->find("transport.play")->bounds(); };
    move(ui::DragPhase::Move, nowhere);
    CHECK_FALSE(drag.view().track);
    CHECK(a.root->dragCursor() == ui::Cursor::Move);
    drag.home = {};
    move(ui::DragPhase::Move, centre(lane));
    CHECK(a.root->dragCursor() == ui::Cursor::Move);
    move(ui::DragPhase::Cancel, centre(lane));
    CHECK_FALSE(a.root->dragCursor());
    CHECK_FALSE(drag.view().active);
    CHECK(a.root->overlay().children().size() == overlays);
    CHECK(drops.empty());
    // A move or an end with no drag begun does nothing.
    move(ui::DragPhase::End, centre(lane));
    CHECK(drops.empty());
    // Released on a track: the drop runs once, with that track.
    move(ui::DragPhase::Begin, nowhere);
    move(ui::DragPhase::End, centre(lane));
    CHECK(drops == std::vector{bass});
    move(ui::DragPhase::Begin, nowhere);
    move(ui::DragPhase::End, centre(strip->node->bounds()));
    CHECK(drops == std::vector{bass, keys});

    // A drag to a place (a file): the place under the pointer is outlined,
    // and the release there hands over the point; elsewhere, nothing.
    std::vector<ui::Point> landed;
    const gui::BrowserDrag::Place where = [&](ui::Point p) { return shell.fileTargetAt(p); };
    auto carry = [&](ui::DragPhase phase, ui::Point at) {
        drag.toPlace("loop.wav", phase, at, where, [&](ui::Point p) { landed.push_back(p); });
    };
    const ui::Point inBass = centre(arrange.rowRect(*bassRow));
    carry(ui::DragPhase::Begin, nowhere);
    CHECK(drag.view().active);
    CHECK(drag.view().label == "loop.wav");
    CHECK_FALSE(drag.view().place);
    carry(ui::DragPhase::Move, inBass);
    REQUIRE(drag.view().place);
    CHECK(drag.view().place->y == arrange.rowRect(*bassRow).y);
    CHECK_FALSE(drag.view().track);
    carry(ui::DragPhase::End, inBass);
    CHECK_FALSE(drag.view().active);
    CHECK(a.root->overlay().children().size() == overlays);
    REQUIRE(landed.size() == 1);
    CHECK(landed[0].x == inBass.x);
    carry(ui::DragPhase::Begin, nowhere);
    carry(ui::DragPhase::End, centre(arrange.tcpRowRect(*bassRow)));
    CHECK(landed.size() == 1);
    carry(ui::DragPhase::Begin, nowhere);
    carry(ui::DragPhase::Cancel, inBass);
    CHECK(landed.size() == 1);
    CHECK_FALSE(drag.view().active);
}

TEST_CASE("a scene inserted from the launcher says in the status line what its clips' keys did") {
    // Wired as the app wires it: onNotice to Shell::setStatus.
    App a(1400, 900);
    REQUIRE(a.ok);
    const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    views::ArrangeView& arrange = *shell.arrange();
    std::vector<std::string> errors;
    views::LauncherCallbacks callbacks;
    callbacks.run = [&](const std::string& command, json::Value args) {
        return a.dispatcher->execute(
            {command, std::move(args), {cmd::Origin::Type::Ui, "gui", {}}});
    };
    callbacks.onError = [&](const Error& e) { errors.push_back(e.message); };
    callbacks.onNotice = [&](const std::string& notice) { shell.setStatus(notice); };
    arrange.setLauncherCallbacks(callbacks);
    for (const char* name : {"Drums", "Bass", "Keys"})
        a.exec("track.add", std::string(R"({"type":"channel","name":")") + name + R"("})", origin);
    a.exec("scene.add", R"({"name":"Verse"})", origin);
    a.exec("key.set", R"({"at": 0, "tonic": "D", "scale": "minor"})", origin);
    a.exec("clip.add",
           R"({"track":"tr_1","scene":"sc_1","name":"Kit",)"
           R"("notation":"voice d; 1: C2:q D2:q C2:q D2:q"})",
           origin);
    a.exec("clip.add",
           R"({"track":"tr_2","scene":"sc_1","name":"Bass","follow":"key",)"
           R"("context":"1: key C minor ~:w","notation":"voice b; 1: C2:h G1:h"})",
           origin);
    a.exec("clip.add",
           R"({"track":"tr_3","scene":"sc_1","name":"Keys",)"
           R"("context":"1: key C minor ~:w","notation":"voice k; 1: [C4 Eb4 G4]:w"})",
           origin);
    shell.sync();
    a.root->frame(false);
    // Verse's menu: Insert at playhead, at bar 1.
    views::LauncherHeader& header = arrange.launcherHeader();
    const ui::Rect verse = header.sceneRect(0);
    for (auto type : {ui::PointerEvent::Type::Down, ui::PointerEvent::Type::Up}) {
        ui::PointerEvent e{type, {verse.x + 40, verse.y + 8}, 3};
        a.root->pointer(e);
    }
    a.root->frame(false);
    ui::Node* menu = a.root->find("launcher.scene.menu");
    REQUIRE(menu);
    std::function<void()> insert;
    for (const auto& item : ui::menuItems(*menu))
        if (item.label == "Insert at playhead") insert = item.run;
    REQUIRE(insert);
    a.root->closePopups();
    insert();
    shell.sync();
    a.root->frame(false);
    CHECK(errors.empty());
    const ui::Node* status = a.root->find("status");
    REQUIRE(status);
    CHECK(
        status->valueText().ends_with(" · Verse at bar 1: Bass sounds in D minor, +2; Keys is laid "
                                      "as written: its key C minor differs "
                                      "from D minor at bar 1"));
    a.snapshot("launcher-follow-status.png");
}

TEST_CASE("status: a recording's dropped modulation routes are said in the GUI's words") {
    // A MIDI overdub's copy at record stop is
    // never refused at the route limit; the routes it drops come as
    // record.warning events, whose code, path and reason the status line words
    // (views::modulationNote), never their text. Shaped as the engine sends it
    // (app.cpp, settleCopiedRoutes with trimToLimit).
    App a;
    REQUIRE(a.ok);
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    auto warning = [](const std::string& route) {
        json::Value w = json::Value::object();
        w["code"] = "modulation.not_copied";
        w["message"] = route +
                       " (mo_2.out to cutoff) was not copied to fx_3: the project holds at most "
                       "4096 routes; remove routes, then add it again with modulation.add";
        w["path"] = "/modulations/" + route;
        w["hint"] = "";
        w["track"] = "tr_1";
        w["file"] = "";
        w["reason"] = "limit";
        return w;
    };
    shell.engineEvents({{"record.warning", warning("mr_1")}});
    const std::string one = shell.note.text();
    INFO(one);
    CHECK(one.starts_with("A modulation was not copied: the project holds the most routes it can"));
    for (const char* engine : {"modulation.add", "mo_2", "mr_1", "fx_3", "4096 routes;"})
        CHECK(one.find(engine) == std::string::npos);
    // Several in one batch: the first in full, then the count, once.
    shell.engineEvents({{"record.warning", warning("mr_1")},
                        {"record.warning", warning("mr_2")},
                        {"record.warning", warning("mr_3")}});
    INFO(shell.note.text());
    CHECK(shell.note.text().starts_with("A modulation was not copied: "));
    CHECK(shell.note.text().find("And 2 more modulations were not copied.") != std::string::npos);
    CHECK(shell.note.text().find("modulation.add") == std::string::npos);
    // Another warning keeps its words beside it.
    auto other = json::Value::object(
        {{"code", "record.overlap"}, {"message", "the take overlaps a locked item"}});
    shell.engineEvents({{"record.warning", other}, {"record.warning", warning("mr_1")}});
    CHECK(shell.note.text().starts_with("the take overlaps a locked item; A modulation"));
}

TEST_CASE("input menu: a rack's Out that would loop a modulation is refused in the GUI's words") {
    // track.set's record_rack, a rack's Out as the channel's input,
    // can close a modulation cycle: Cee feeds a follower that modulates Tee,
    // and Tee's MIDI send reaches Synth's Notes module, so Synth's Out as Cee's
    // input loops. The input menu says it in the GUI's words, as the rack's Out
    // and not the parent send, without ids.
    App a;
    if (!a.ok) return;
    const cmd::Origin origin{cmd::Origin::Type::Test, "inputs", {}};
    const auto cee = a.exec("track.add", R"({"name":"Cee"})", origin)["track"].asString();
    const auto tee = a.exec("track.add", R"({"name":"Tee"})", origin)["track"].asString();
    a.exec("modulate",
           R"({"target":{"track":")" + tee + R"(","param":"volume"},"source":"follower","from":")" +
               cee + R"("})",
           origin);
    auto rack = a.exec("rack.add", R"({"name":"Synth"})", origin);
    const std::string home = rack["track"].asString(), out = rack["out"].asString();
    a.exec("module.add", R"({"rack":")" + rack["rack"].asString() + R"(","type":"notes"})", origin);
    a.exec("route.add", R"({"from":")" + tee + R"(","to":")" + home + R"(","midi":{}})", origin);
    const auto ceeId = *model::Id::parse(cee);
    a.selection.selectTracks(ids({cee}));
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    std::string error;
    a.notices.onError = [&](const std::string& text) { error = text; };
    a.root->setContent(shell.build(*a.root, *a.actions));
    shell.sync();
    a.root->frame(false);
    shell.menus().openInputs(ceeId, {100, 100, 20, 20});
    a.root->frame(false);
    auto* menu = a.root->find("tcp.input." + cee);
    REQUIRE(menu);
    std::function<void()> pickOut;
    for (const auto& item : ui::menuItems(*menu))
        if (item.shortcut == "rack" && item.label.starts_with("Synth")) pickOut = item.run;
    REQUIRE(pickOut);
    a.root->closePopups();
    const auto version = a.app->head().version;
    pickOut();
    INFO(error);
    CHECK(a.app->head().version == version);
    CHECK(error.starts_with("Taking that rack's Out as the input would loop its modulation"));
    CHECK(error.find("parent send") == std::string::npos);
    for (const char* id : {"tr_", "mr_", "rk_", "mo_", "modulation."})
        CHECK(error.find(id) == std::string::npos);
    // With the parent send turned off in the same edit (an agent's), the
    // refusal is still the rack's Out's: a parent send turned off makes no
    // edge.
    auto both = requireError(a.dispatcher->execute(
        {"track.set",
         *json::parse(R"({"track":")" + cee + R"(","parent_send":false,"record_rack":")" + out +
                      R"("})"),
         origin}));
    CHECK(both.path == "/args/record_rack");
    const std::string said = views::modulationRefusal("track.set", both).message;
    CHECK(said.starts_with("Taking that rack's Out as the input would loop its modulation"));
    CHECK(a.app->head().version == version);
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("another project starts with nothing selected in the launcher") {
    App a;
    REQUIRE(a.ok);
    AppShell rig(a);
    a.root->setContent(rig.shell.build(*a.root, *a.actions));
    const char* kClip = R"({"track":"tr_1","scene":"sc_1","notation":"voice midi; 1: c4:q r:*"})";
    auto project = [&] {
        a.exec("track.add", R"({"type":"channel"})");
        a.exec("scene.add");
        a.exec("clip.add", kClip);
        rig.shell.sync();
    };
    project();
    rig.shell.arrange()->selectClips({*model::Id::parse("cl_1")});
    a.exec("project.new");
    project();
    REQUIRE(a.app->head().clips.size() == 1);  // cl_1 again, another clip
    CHECK(a.selection.clips().empty());
    (void)a.actions->run("edit.delete");
    CHECK(a.app->head().clips.size() == 1);
    // A refused delete keeps the selection.
    a.selection.selectClips(ids({"cl_99"}));
    CHECK_FALSE(a.actions->run("edit.delete"));
    CHECK(texts(a.selection.clips()) == std::vector<std::string>{"cl_99"});
}
