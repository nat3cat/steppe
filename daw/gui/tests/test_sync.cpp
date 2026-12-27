// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Timecode and sync in the GUI: the project timecode dialog, the tempo button's
// sync menu and state, and the sync settings dialog.
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include "dialog_fixture.h"
#include "product_fixture.h"

#include <filesystem>
#include <memory>
#include <string>

#include "shell/app_actions.h"
#include "supple/engine/app.h"
#include "supple/gui/window.h"
#include "supple/json/parse.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/theme.h"
#include "supple/ui/widgets.h"
#include "transport/sync_dialog.h"
#include "transport/timecode_dialog.h"
#include "transport/transport_bar.h"

using namespace supple;

namespace {

struct Fixture : gui::test::DialogFixture {
    views::Selection selection;
    std::unique_ptr<gui::AppActions> actions;

    Fixture() : DialogFixture("sync", 1200, 800) {
        if (!ok) return;
        actions = std::make_unique<gui::AppActions>(
            registry, *commands, selection, actions::Keymap::defaultFile(gui::test::slug()));
    }
    const sync::TimecodeMapping& timecode() { return app->head().project->timecode; }
};

}  // namespace

TEST_CASE("project timecode: the dialog edits the project's rate and start") {
    Fixture f;
    if (!f.ok) return;
    gui::TimecodeDialog dialog(*f.root, *f.commands);
    std::vector<std::string> errors;
    f.notices.onError = [&](const std::string& e) { errors.push_back(e); };
    dialog.open();
    f.root->frame(false);
    REQUIRE(dialog.isOpen());
    // The defaults: 30 fps from 00:00:00:00.
    CHECK(f.node("timecode.rate.set")->valueText() == "30 fps");
    CHECK(f.node("timecode.start.set")->valueText() == "00:00:00:00");
    // The rate menu: one edit.
    auto* rate = dynamic_cast<ui::Dropdown*>(f.node("timecode.rate.set"));
    REQUIRE(rate);
    rate->choose("25");
    f.root->frame(false);
    CHECK(f.timecode().rate == sync::FrameRate::Fps25);
    CHECK(f.node("timecode.rate.set")->valueText() == "25 fps");
    // The start: Enter commits it.
    auto* start = dynamic_cast<ui::TextField*>(f.node("timecode.start.set"));
    REQUIRE(start);
    REQUIRE(start->onSubmit);
    start->onSubmit("01:00:00:00");
    f.root->frame(false);
    CHECK(f.timecode().start == sync::Timecode{1, 0, 0, 0});
    CHECK(errors.empty());
    // A label the rate does not have is refused, shown, and changes nothing.
    start->onSubmit("01:00:00:25");
    f.root->frame(false);
    CHECK(f.timecode().start == sync::Timecode{1, 0, 0, 0});
    REQUIRE(errors.size() == 1);
    CHECK(f.node("timecode.status")->valueText().find("out of range") != std::string::npos);
    // Drop-frame refuses a start it skips; an agent's edit shows at once.
    CHECK(dialog.setRate("30"));  // 01:00:00:00 is a label at 30 too
    f.exec("project.set", R"({"timecode": {"rate": "29.97df", "start": "00:10:00;00"}})");
    dialog.refresh();
    f.root->frame(false);
    CHECK(f.node("timecode.rate.set")->valueText() == "29.97 fps drop-frame");
    CHECK(f.node("timecode.start.set")->valueText() == "00:10:00;00");
    // project.get reports it; undo restores the previous setting.
    auto info = f.exec("project.get", "{}");
    CHECK(info["timecode"]["rate"].asString() == "29.97df");
    CHECK(info["timecode"]["start"].asString() == "00:10:00;00");
    f.exec("history.undo", "{}");
    dialog.refresh();
    f.root->frame(false);
    CHECK(f.node("timecode.rate.set")->valueText() == "30 fps");
}

TEST_CASE("project timecode: leaving the start after Enter does not undo a later edit") {
    Fixture f;
    if (!f.ok) return;
    gui::TimecodeDialog dialog(*f.root, *f.commands);
    dialog.open();
    f.root->frame(false);
    f.root->focus(f.node("timecode.start.set"));
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("01:00:00:00");
    f.root->key(SDLK_RETURN);
    REQUIRE(f.timecode().start == sync::Timecode{1, 0, 0, 0});
    f.exec("history.undo", "{}");
    dialog.refresh();
    CHECK(f.node("timecode.start.set")->valueText() == "00:00:00:00");
    f.root->focus(nullptr);
    CHECK(f.timecode().start == sync::Timecode{0, 0, 0, 0});
}

TEST_CASE("sync: the tempo button's menu chooses the source and shows the state") {
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> opened;
    f.actions->addUi("ui.sync.settings", "Transport: sync settings…",
                     [&] { opened.push_back("settings"); });
    gui::TransportBar bar(*f.actions, *f.root);
    f.root->setContent(bar.build());
    bar.sync();
    f.root->frame(false);
    CHECK(f.node("transport.tempo")->valueText() == "120");
    // A right click opens the menu: the sources, Off checked, and the dialog.
    REQUIRE(f.root->click("transport.tempo", 3));
    f.root->frame(false);
    auto* menu = f.root->find("transport.sync.menu");
    REQUIRE(menu);
    const auto items = ui::menuItems(*menu);
    REQUIRE(items.size() == 6);
    CHECK(items[0].label == "External sync: Off");
    CHECK(items[0].checked);
    CHECK(items[2].label == "External sync: MTC");
    CHECK(items[5].label == "Sync settings...");
    items[2].run();
    f.root->closePopups();
    CHECK(f.app->sync().settings().source == "mtc");
    // On: "EXT" and the tempo heard, tinted red while nothing arrives (no engine).
    bar.sync();
    f.root->frame(false);
    CHECK(f.node("transport.tempo")->valueText() == "EXT 120.0");
    REQUIRE(f.root->click("transport.tempo", 3));
    f.root->frame(false);
    ui::menuItems(*f.root->find("transport.sync.menu"))[5].run();
    CHECK(opened.size() == 1);
    // A left click still edits the tempo.
    f.root->closePopups();
    REQUIRE(f.root->click("transport.tempo"));
    f.root->frame(false);
    CHECK(f.root->find("tempo.field"));
}

TEST_CASE("sync: the record button shows that a recording waits, and gives it up") {
    Fixture f;
    if (!f.ok) return;
    gui::TransportBar bar(*f.actions, *f.root);
    f.root->setContent(bar.build());
    f.exec("track.add", R"({"name": "Rec"})");
    f.exec("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1]})");
    f.exec("sync.set", R"({"source": "ltc", "ltc_input": 1})");
    // A device whose input is silent: the other machine stands still.
    f.exec("engine.start", R"({"backend": "dummy", "block": 256})");
    auto state = [&](const char* what) {
        bar.sync();
        f.root->frame(false);
        return f.exec("transport.get", "{}")[what].asBool();
    };
    auto* record = f.node("transport.record");
    CHECK_FALSE(state("waiting_for_sync"));
    const ui::Hint usual = record->hint;
    REQUIRE(f.root->click("transport.record"));
    CHECK(state("waiting_for_sync"));
    CHECK_FALSE(state("playing"));
    CHECK(record->valueText() == "wait");
    CHECK(record->hint.name.find("other machine") != std::string::npos);
    CHECK(bar.nextDeadline());  // it goes on looking
    gui::test::snapshot(*f.root, "transport-waiting.png");
    // Again: given up.
    REQUIRE(f.root->click("transport.record"));
    CHECK_FALSE(state("recording"));
    CHECK(record->valueText() == "rec");
    CHECK(record->hint == usual);
    // Play begins it at once.
    REQUIRE(f.root->click("transport.record"));
    CHECK(state("waiting_for_sync"));
    REQUIRE(f.root->click("transport.play"));
    CHECK(state("playing"));
    CHECK(state("recording"));
    CHECK_FALSE(state("waiting_for_sync"));
    CHECK(record->valueText() == "rec");
    f.exec("transport.stop", "{}");
    f.exec("engine.stop", "{}");
}

TEST_CASE("sync: the smallest transport shows tenths of the external tempo") {
    Fixture f;
    if (!f.ok) return;
    f.window->setSize(480, 400);
    gui::TransportBar bar(*f.actions, *f.root);
    bar.setFollow([] { return views::Follow::Page; });
    f.root->setContent(bar.build());
    f.exec("sync.set", R"({"source":"mtc"})");
    // With the transport alone, only the last digit changes. Checking the
    // rendered frame catches ellipses even when valueText() is complete.
    auto frame = [&](const std::string& bpm) {
        f.exec("tempo.set", R"({"points":[{"beat":0,"bpm":)" + bpm + "}]}");
        bar.sync();
        f.root->frame(false);
        CHECK(f.node("transport.tempo")->valueText() == "EXT " + bpm);
        return f.root->readBack().rgba;
    };
    for (auto design : ui::kDesigns) {
        CAPTURE(ui::designName(design));
        f.root->setTheme(ui::Theme::builtIn(design));
        const auto first = frame("120.0");
        const bool digitsChanged = first != frame("120.5");
        CHECK(digitsChanged);
    }
}

TEST_CASE("sync: the settings dialog sets, saves and follows an agent's changes") {
    Fixture f;
    if (!f.ok) return;
    std::vector<engine::SyncSettings> saved;
    gui::SyncDialog dialog(*f.root, *f.commands, [&](const engine::SyncSettings& s) {
        saved.push_back(s);
        return Status{};
    });
    bool timecode = false;
    dialog.onTimecode = [&] { timecode = true; };
    dialog.open();
    f.root->frame(false);
    REQUIRE(dialog.isOpen());
    CHECK(f.node("sync.source.set")->valueText() ==
          "Off (" + std::string(supple::product::kName) + " is the master)");
    CHECK(f.root->find("sync.midi.set") == nullptr);  // rows follow the source
    CHECK(f.node("sync.timecode.value")->valueText() == "30 fps from 00:00:00:00");
    // MIDI clock: its rows appear; each change is saved.
    dynamic_cast<ui::Dropdown*>(f.node("sync.source.set"))->choose("midi_clock");
    f.root->frame(false);
    REQUIRE(f.root->find("sync.midi.set"));
    REQUIRE(f.root->find("sync.follow.set"));
    CHECK(f.app->sync().settings().source == "midi_clock");
    REQUIRE(saved.size() == 1);
    CHECK(saved.back().source == "midi_clock");
    dynamic_cast<ui::Checkbox*>(f.node("sync.follow.set"))->toggle();
    CHECK_FALSE(f.app->sync().settings().followTempo);
    auto* offset = dynamic_cast<ui::TextField*>(f.node("sync.offset.set"));
    REQUIRE(offset);
    offset->onSubmit("-12.5");
    CHECK(f.app->sync().settings().offsetMs == -12.5);
    dynamic_cast<ui::Dropdown*>(f.node("sync.loss.set"))->choose("50");
    CHECK(f.app->sync().settings().onLoss == "freewheel");
    CHECK(f.app->sync().settings().freewheelFrames == 50);
    dynamic_cast<ui::Checkbox*>(f.node("sync.ltc_out.set"))->toggle();
    CHECK(f.app->sync().settings().ltcOutput);
    CHECK(saved.size() == 5);
    CHECK(saved.back() == f.app->sync().settings());
    // The status says what it waits for.
    CHECK(f.node("sync.status.0")->valueText() == "Start the audio engine to follow a master.");
    // The timecode row opens the project's timecode.
    f.root->frame(false);
    REQUIRE(f.root->click("sync.timecode.edit"));
    CHECK(timecode);
    // An agent's sync.set: saved, and shown when the dialog refreshes.
    dialog.open();
    f.exec("sync.set", R"({"source": "ltc", "ltc_input": 2})");
    dialog.refresh();
    f.root->frame(false);
    CHECK(saved.back().source == "ltc");
    REQUIRE(f.root->find("sync.ltc_input.set"));
    CHECK(f.node("sync.ltc_input.set")->valueText().find("Input 2") == 0);
    // A refused value shows its message and changes nothing.
    auto bad = json::Value::object({{"offset_ms", 99999}});
    CHECK_FALSE(dialog.set(bad));
    CHECK(f.app->sync().settings().offsetMs == -12.5);
}
