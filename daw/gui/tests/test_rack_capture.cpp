// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A rack's notes captured to a track, their links, and Notes modules.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>

#include "gui_fixture.h"
#include "image_checks.h"
#include "panels/floating_panel.h"
#include "product_fixture.h"
#include "rack/rack_device.h"
#include "rack/rack_plugin_params.h"
#include "rack/rack_window.h"
#include "racks_fixture.h"
#include "shell/app_actions.h"
#include "supple/gui/window.h"
#include "supple/script_code.h"
#include "supple/ui/canvas.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/track_layout.h"
#include "ui_driver.h"

using namespace supple;
using namespace supple::gui::test::racks_window;

namespace {

const cmd::Origin kTest{cmd::Origin::Type::Ui, "test", {}};

}  // namespace

TEST_CASE("rack window: a Notes module's menu picks its MIDI input and the track it plays") {
    // A keyboard the test plays, its output kept.
    MidiDevice device("Keys", 48000 * 12);
    engine::DummyBackend& backend = device.backend;
    Fixture f;
    if (!f.ok) return;
    f.app->attachCommands(*f.dispatcher);
    auto made = f.exec("rack.add", R"({"name":"Voice"})");
    const std::string rack = made["rack"].asString();
    const model::Id home = *model::Id::parse(made["track"].asString());
    f.exec("rack.preset.load", R"({"rack":")" + rack + R"(","name":"Ink Wash"})");
    auto other = f.exec("track.add", R"({"name":"Part"})");
    const model::Id part = *model::Id::parse(other["track"].asString());
    std::optional<model::Id> found;
    for (const auto& e : f.app->head().modules)
        if (e.value->type == model::kNotesModule) found = e.id;
    REQUIRE(found);
    const model::Id notes = *found;
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                               {.anticipative = false}));
    f.open();
    auto openMenu = [&]() -> const ui::Node* {
        f.r().closePopups();
        f.frame();
        return f.moduleMenu(notes);
    };
    auto item = [](const ui::Node& menu, const std::string& label) -> const ui::MenuItem* {
        for (const auto& i : ui::menuItems(menu))
            if (i.label == label) return &i;
        return nullptr;
    };
    auto checked = [&](const char* id) {
        std::vector<std::string> out;
        if (const ui::Node* m = f.r().find(id))
            for (const auto& i : ui::menuItems(*m))
                if (i.checked) out.push_back(i.label);
        return out;
    };
    // Played: a C4 held for a fifth of a second, what reaches the output
    // meanwhile (the output's peak over those cycles; stopped, as a player
    // tries a patch).
    std::int64_t played = 0;
    auto play = [&] {
        for (int k = 0; k < 4; ++k) {
            f.app->tick();
            backend.run(1);
            played += 256;
        }
        device.send({.frame = 0, .port = 0, .size = 3, .bytes = {0x90, 60, 100}});
        const std::int64_t from = played;
        for (int k = 0; k < 40; ++k) backend.run(1);
        played += 40 * 256;
        device.send({.frame = 0, .port = 0, .size = 3, .bytes = {0x80, 60, 0}});
        for (int k = 0; k < 160; ++k) backend.run(1);  // the release dies away
        played += 160 * 256;
        float peak = 0;
        const auto& out = backend.capture().channels[0];
        for (std::int64_t i = from; i < from + 40 * 256 && i < std::int64_t(out.size()); ++i)
            peak = std::max(peak, std::fabs(out[static_cast<std::size_t>(i)]));
        return peak;
    };
    // At first it has no device of its own and plays its home channel.
    const ui::Node* menu = openMenu();
    REQUIRE(menu);
    const ui::MenuItem* input = item(*menu, "MIDI input…");
    const ui::MenuItem* plays = item(*menu, "Plays track…");
    REQUIRE(input);
    REQUIRE(plays);
    CHECK(input->shortcut == "none");
    CHECK(plays->shortcut == "home");
    CHECK(play() < 1e-4f);  // nothing selected anywhere: silent
    // A separate MIDI channel sends to Notes; the rack keeps its Out input.
    f.exec("route.add",
           R"({"from":")" + part.str() + R"(","to":")" + notes.str() + R"(","midi":{}})");
    f.exec("track.set",
           R"({"track":")" + part.str() + R"(","record_midi":"Keys","armed":true,"monitor":"on"})");
    f.frame();
    CHECK(play() > 0.01f);
    REQUIRE(f.app->head().tracks.find(home)->record.input);
    // Unarmed, the channel's input is not heard; the module's own device is.
    f.exec("track.set", R"({"track":")" + part.str() + R"(","armed":false})");
    f.frame();
    CHECK(play() < 1e-4f);
    REQUIRE(openMenu());
    REQUIRE(f.pick("rack.module.menu", "MIDI input"));
    CHECK(checked("rack.notes.input") == std::vector<std::string>{"None"});
    REQUIRE(f.r().find("rack.notes.input"));
    CHECK(item(*f.r().find("rack.notes.input"), "Keys"));
    f.snapshot("rack-notes-input.png");
    REQUIRE(f.pick("rack.notes.input", "Keys"));
    CHECK(f.app->head().modules.find(notes)->device == std::optional<std::string>("Keys"));
    CHECK(play() > 0.01f);
    REQUIRE(f.pick("rack.module.menu", "MIDI input") == false);  // the menu closed
    menu = openMenu();
    REQUIRE(menu);
    CHECK(item(*menu, "MIDI input…")->shortcut == "Keys");
    REQUIRE(f.pick("rack.module.menu", "MIDI input"));
    REQUIRE(f.pick("rack.notes.input", "Any MIDI input"));
    CHECK(f.app->head().modules.find(notes)->device == std::optional<std::string>(""));
    CHECK(play() > 0.01f);
    REQUIRE(openMenu());
    REQUIRE(f.pick("rack.module.menu", "MIDI input"));
    CHECK(checked("rack.notes.input") == std::vector<std::string>{"Any MIDI input"});
    REQUIRE(f.pick("rack.notes.input", "None"));  // device: null
    CHECK_FALSE(f.app->head().modules.find(notes)->device);
    CHECK(play() < 1e-4f);
    // Plays track: another channel's MIDI, then Home again (source: null).
    REQUIRE(openMenu());
    REQUIRE(f.pick("rack.module.menu", "Plays track"));
    CHECK(checked("rack.notes.source") == std::vector<std::string>{"Home", "Hear MIDI sends"});
    f.snapshot("rack-notes-source.png");
    REQUIRE(f.pick("rack.notes.source", model::trackLabel(f.app->head(), part)));
    CHECK(f.app->head().modules.find(notes)->source == part);
    menu = openMenu();
    REQUIRE(menu);
    CHECK(item(*menu, "Plays track…")->shortcut == model::trackLabel(f.app->head(), part));
    REQUIRE(f.pick("rack.module.menu", "Plays track"));
    REQUIRE(f.pick("rack.notes.source", "Home"));
    CHECK_FALSE(f.app->head().modules.find(notes)->source);
    // One undo step each.
    f.exec("history.undo", "{}");
    CHECK(f.app->head().modules.find(notes)->source == part);
    // Hear MIDI sends: on by default, checkable at the menu's end.
    REQUIRE(openMenu());
    REQUIRE(f.pick("rack.module.menu", "Plays track"));
    REQUIRE(f.pick("rack.notes.source", "Hear MIDI sends"));
    CHECK_FALSE(f.app->head().modules.find(notes)->sourceSends);
    CHECK(f.app->head().modules.find(notes)->source == part);
    REQUIRE(openMenu());
    REQUIRE(f.pick("rack.module.menu", "Plays track"));
    CHECK(checked("rack.notes.source") ==
          std::vector<std::string>{model::trackLabel(f.app->head(), part)});
    REQUIRE(f.pick("rack.notes.source", "Hear MIDI sends"));
    CHECK(f.app->head().modules.find(notes)->sourceSends);
    f.app->stopEngine();
}

namespace {

// Job barriers for capture tests: a worker can be held at its start, and
// the test waits for it to finish (the engine's job hooks).
struct JobGate {
    std::mutex mutex;
    std::condition_variable cv;
    bool hold = false, entered = false, finished = false;
    void configure(engine::AppOptions& o) {
        o.jobStartedHook = [this] {
            std::unique_lock lock(mutex);
            entered = true;
            cv.notify_all();
            cv.wait(lock, [this] { return !hold; });
        };
        o.jobFinishedHook = [this] {
            std::lock_guard lock(mutex);
            finished = true;
            cv.notify_all();
        };
    }
    void holdNext() {
        std::lock_guard lock(mutex);
        hold = true;
        entered = finished = false;
    }
    // The next job is waited for afresh (not held).
    void arm() {
        std::lock_guard lock(mutex);
        entered = finished = false;
    }
    void release() {
        std::lock_guard lock(mutex);
        hold = false;
        cv.notify_all();
    }
    bool waitEntered() {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, std::chrono::seconds(30), [this] { return entered; });
    }
    bool waitFinished() {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, std::chrono::seconds(30), [this] { return finished; });
    }
};

// Releases a held worker when a test ends early (declared after the fixture).
struct Unhold {
    JobGate& gate;
    ~Unhold() { gate.release(); }
};

}  // namespace

TEST_CASE("rack window: a sequencer's notes are captured to a track from its menu") {
    JobGate gate;
    Fixture f(ui::Theme::dark(), {}, 1100, 560, [&](engine::AppOptions& o) { gate.configure(o); });
    Unhold unhold{gate};
    if (!f.ok) return;
    const std::string rack = f.exec("rack.add", R"({"name":"Seq"})")["rack"].asString();
    const std::string seq = f.add(rack, "arpeggio", 40, 40), vca = f.add(rack, "vca", 400, 40);
    const model::Id track = f.app->head().racks.find(*model::Id::parse(rack))->track;
    f.open();
    auto menuOf = [&](const std::string& module) {
        const ui::Node* menu = f.moduleMenu(*model::Id::parse(module));
        REQUIRE(menu);
        std::vector<std::string> labels;
        for (const auto& item : ui::menuItems(*menu)) labels.push_back(item.label);
        return labels;
    };
    auto has = [](const std::vector<std::string>& labels, const std::string& label) {
        return std::find(labels.begin(), labels.end(), label) != labels.end();
    };
    // A VCA plays no notes; a sequencer has pitch and gate outputs.
    CHECK_FALSE(has(menuOf(vca), "Capture notes to track\u2026"));
    f.r().closePopups();
    f.frame();
    REQUIRE(has(menuOf(seq), "Capture notes to track\u2026"));
    REQUIRE(f.pick("rack.module.menu", "Capture notes to track"));
    REQUIRE(f.pick("rack.capture.track", model::trackLabel(f.app->head(), track)));
    const ui::Node* lengths = f.r().find("rack.capture.length");
    REQUIRE(lengths);
    CHECK(ui::menuItems(*lengths).front().label == "From bar 1");
    f.snapshot("rack-capture-menu.png");
    REQUIRE(f.pick("rack.capture.length", "1 bar"));
    // It renders as a job: the status bar says so, with Stop, and the loop
    // is asked to follow it.
    const auto statusText = [&] {
        const ui::Node* status = f.r().find("rack.status");
        REQUIRE(status);
        return static_cast<const ui::Label*>(status)->text();
    };
    CHECK(f.racks->capturing());
    CHECK(statusText().find("Capturing notes\u2026") != std::string::npos);
    const ui::Node* stop = f.r().find("rack.capture.stop");
    REQUIRE(stop);
    CHECK(stop->visible);
    CHECK(f.racks->nextDeadline());
    // A second capture waits for it.
    {
        const ui::Node* menu = f.moduleMenu(*model::Id::parse(seq));
        REQUIRE(menu);
        for (const auto& item : ui::menuItems(*menu))
            if (item.label == "Capture notes to track\u2026") CHECK_FALSE(item.enabled);
        f.r().closePopups();
        f.frame();
    }
    f.snapshot("rack-capturing.png");
    REQUIRE(gate.waitFinished());
    f.dispatcher->flushJobEvents();  // its edit lands on the model thread
    CHECK(f.racks->tick(std::chrono::steady_clock::now()));
    f.frame();
    CHECK_FALSE(f.racks->capturing());
    CHECK_FALSE(f.r().find("rack.capture.stop")->visible);
    // A MIDI item of a bar (4/4) on the channel, from the song's start:
    // the arpeggio's sixteenths, each step a note.
    const model::Session& s = f.app->head();
    const model::Item* item = nullptr;
    for (const auto& e : s.items)
        if (e.value->track == track) item = e.value.get();
    REQUIRE(item);
    REQUIRE(item->activeTake);
    const model::Take* take = s.takes.find(*item->activeTake);
    REQUIRE(take);
    const model::MidiSource* midi = take->source ? s.midi.find(*take->source) : nullptr;
    REQUIRE(midi);
    CHECK(midi->sequence.notes.size() == 16);
    CHECK(midi->sequence.length == 4 * midi->sequence.ppq);
    CHECK(statusText().find("Captured 16 notes to ") != std::string::npos);
    f.snapshot("rack-capture.png");
    // One undo step takes it away.
    f.exec("history.undo", "{}");
    for (const auto& e : f.app->head().items) CHECK(e.value->track != track);
    f.frame();

    // Stop: nothing is added, also when the render ends afterwards.
    auto capture = [&] {
        REQUIRE(has(menuOf(seq), "Capture notes to track\u2026"));
        REQUIRE(f.pick("rack.module.menu", "Capture notes to track"));
        REQUIRE(f.pick("rack.capture.track", model::trackLabel(f.app->head(), track)));
        REQUIRE(f.pick("rack.capture.length", "1 bar"));
        REQUIRE(f.racks->capturing());
        REQUIRE(gate.waitEntered());
    };
    auto items = [&] {
        std::size_t n = 0;
        for (const auto& e : f.app->head().items) n += e.value->track == track;
        return n;
    };
    gate.holdNext();
    capture();
    {
        const ui::Rect b = f.r().find("rack.capture.stop")->bounds();
        f.click({b.x + b.w / 2, b.y + b.h / 2});
    }
    CHECK_FALSE(f.racks->capturing());
    CHECK(statusText().find("Capture stopped") != std::string::npos);
    f.snapshot("rack-capture-stopped.png");
    gate.release();
    REQUIRE(gate.waitFinished());
    f.dispatcher->flushJobEvents();
    f.racks->tick(std::chrono::steady_clock::now());
    f.frame();
    CHECK(items() == 0);

    // The rack changes while it renders: nothing is added, and it says so.
    gate.holdNext();
    capture();
    f.add(rack, "vca", 400, 300);
    f.frame();
    gate.release();
    REQUIRE(gate.waitFinished());
    f.dispatcher->flushJobEvents();
    CHECK(f.racks->tick(std::chrono::steady_clock::now()));
    f.frame();
    CHECK_FALSE(f.racks->capturing());
    CHECK(items() == 0);
    CHECK(statusText() == "The rack or the channel changed while capturing; capture again");
    f.snapshot("rack-capture-stale.png");
}

// docs/specs/gui-editors.md#captures: a capture from the window keeps its link;
// Linked captures… lists what each says now and refreshes on request, guarded
// by the state hash it listed, and never discards notes edited by hand.
TEST_CASE("rack window: linked captures are listed and refreshed from the capture menu") {
    JobGate gate;
    Fixture f(ui::Theme::dark(), {}, 1100, 560, [&](engine::AppOptions& o) { gate.configure(o); });
    Unhold unhold{gate};
    if (!f.ok) return;
    const std::string rack = f.exec("rack.add", R"({"name":"Seq"})")["rack"].asString();
    const std::string seq = f.add(rack, "arpeggio", 40, 40);
    const model::Id track = f.app->head().racks.find(*model::Id::parse(rack))->track;
    const std::string trackLabel = model::trackLabel(f.app->head(), track);
    f.open();
    const auto statusText = [&] {
        const ui::Node* status = f.r().find("rack.status");
        REQUIRE(status);
        return static_cast<const ui::Label*>(status)->text();
    };
    auto finish = [&] {
        REQUIRE(gate.waitFinished());
        f.dispatcher->flushJobEvents();
        CHECK(f.racks->tick(std::chrono::steady_clock::now()));
        f.frame();
        CHECK_FALSE(f.racks->capturing());
    };
    // The links menu from `module`'s capture menu: its rows.
    auto links = [&](const std::string& module) {
        REQUIRE(f.moduleMenu(*model::Id::parse(module)));
        REQUIRE(f.pick("rack.module.menu", "Capture notes to track"));
        REQUIRE(f.pick("rack.capture.track", "Linked captures"));
        const ui::Node* menu = f.r().find("rack.capture.links");
        REQUIRE(menu);
        const auto rows = ui::menuItems(*menu);
        return std::vector<ui::MenuItem>(rows.begin(), rows.end());
    };
    auto close = [&] {
        f.r().closePopups();
        f.frame();
    };
    auto listed = [&] {
        return f.exec("rack.capture.links", R"({"rack":")" + rack + R"("})")["links"];
    };

    // Nothing captured yet: the menu says so.
    {
        const auto rows = links(seq);
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].label == "No linked captures of this rack");
        CHECK_FALSE(rows[0].enabled);
        close();
    }
    // A capture from the window is linked.
    gate.arm();
    REQUIRE(f.moduleMenu(*model::Id::parse(seq)));
    REQUIRE(f.pick("rack.module.menu", "Capture notes to track"));
    REQUIRE(f.pick("rack.capture.track", trackLabel));
    REQUIRE(f.pick("rack.capture.length", "1 bar"));
    finish();
    REQUIRE(listed().size() == 1);
    const std::string take = listed().asArray()[0]["take"].asString();
    const std::string rowLabel = trackLabel + ", bar 1";
    {
        const auto rows = links(seq);
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].label.rfind(rowLabel, 0) == 0);
        CHECK(rows[0].shortcut == "current");
        CHECK(rows[0].enabled);
        close();
    }
    // The rack changes: the link says what changed and still refreshes; nothing
    // renders until it is picked.
    const auto sourceOf = [&] {
        const model::Take* t = f.app->head().takes.find(*model::Id::parse(take));
        REQUIRE(t);
        REQUIRE(t->source);
        return *t->source;
    };
    const model::Id before = sourceOf();
    f.add(rack, "vca", 400, 40);
    f.frame();
    CHECK(sourceOf() == before);
    CHECK(listed().asArray()[0]["status"].asString() == "stale");
    {
        const auto rows = links(seq);
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].shortcut == "rack changed");
        CHECK(rows[0].enabled);
    }
    const auto steps = f.steps();
    gate.arm();
    REQUIRE(f.pick("rack.capture.links", rowLabel));
    CHECK(f.racks->capturing());
    CHECK(statusText().find("Refreshing capture\u2026") != std::string::npos);
    CHECK(f.r().find("rack.capture.stop")->visible);
    finish();
    CHECK(statusText().find("Refreshed: 16 notes on " + trackLabel) != std::string::npos);
    CHECK(sourceOf() != before);
    CHECK(listed().asArray()[0]["status"].asString() == "current");
    CHECK(listed().asArray()[0]["take"].asString() == take);  // the same take, a new source
    CHECK(f.steps() == steps + 1);                            // one undo step

    // Listed, then changed before the pick: the refresh is refused by the hash
    // it listed and nothing renders.
    {
        const auto rows = links(seq);
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].shortcut == "current");
    }
    f.add(rack, "vca", 400, 300);
    f.frame();  // the menu stays open
    const model::Id unchanged = sourceOf();
    REQUIRE(f.pick("rack.capture.links", rowLabel));
    CHECK_FALSE(f.racks->capturing());
    CHECK(sourceOf() == unchanged);
    CHECK(statusText() == "The capture changed since it was listed; open Linked captures again");

    // Notes edited by hand: listed, not offered, and kept.
    {
        auto tx = f.app->beginTransaction(kTest, "Hand edit");
        REQUIRE(tx);
        f.app->txn().modify<model::MidiSource>(
            unchanged, [](model::MidiSource& m) { m.sequence.notes[0].pitch = 72; });
        REQUIRE(f.app->commitTransaction(*tx));
    }
    f.frame();
    CHECK(listed().asArray()[0]["status"].asString() == "edited");
    {
        const auto rows = links(seq);
        REQUIRE(rows.size() == 3);
        CHECK(rows[0].shortcut == "edited by hand");
        CHECK_FALSE(rows[0].enabled);
        CHECK(rows[2].label == "Edited takes stay unchanged");
        CHECK_FALSE(f.pick("rack.capture.links", rowLabel));
        close();
    }
    CHECK(sourceOf() == unchanged);
    CHECK(f.app->head().midi.find(unchanged)->sequence.notes[0].pitch == 72);

    // Undo the edit, then remove the module it captured: missing, not offered;
    // the menu is reached from a new module in its place.
    f.exec("history.undo", "{}");
    CHECK(listed().asArray()[0]["status"].asString() == "stale");
    f.exec("module.remove", R"({"module":")" + seq + R"("})");
    const std::string other = f.add(rack, "arpeggio", 40, 40);
    f.frame();
    {
        const auto rows = links(other);
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].shortcut.rfind("missing: ", 0) == 0);
        CHECK_FALSE(rows[0].enabled);
        close();
    }
}

namespace {

// A track whose volume an LFO rack modulates (Alpha), two more channels, and
// the rack's window: the Notes gestures that would make a MIDI send from Alpha
// reach the rack close a modulation cycle.
struct NotesLoop {
    Fixture f;
    std::string a, b, c, rack, home;
    bool ok = false;
    NotesLoop() {
        if (!f.ok) return;
        a = f.exec("track.add", R"({"type":"channel","name":"Alpha"})")["track"].asString();
        b = f.exec("track.add", R"({"type":"channel","name":"Bravo"})")["track"].asString();
        c = f.exec("track.add", R"({"type":"channel","name":"Charlie"})")["track"].asString();
        json::Value made = f.exec(
            "modulate", R"({"target":{"track":")" + a + R"(","param":"volume"},"source":"lfo"})");
        rack = made["rack"].asString();
        home = f.app->head().racks.find(*model::Id::parse(rack))->track.str();
        ok = true;
    }
    void midiSend(const std::string& to) {
        f.exec("route.add", R"({"from":")" + a + R"(","to":")" + to + R"(","midi":{}})");
    }
    void open() {
        f.racks->open(*model::Id::parse(rack));
        f.frame();
    }
    bool moduleMenu(model::Id module) {
        f.r().closePopups();
        f.frame();
        return f.moduleMenu(module) != nullptr;
    }
    // The window's status, after a refusal that changed nothing.
    void refused(std::uint64_t version, const std::string& words) {
        CHECK(f.app->head().version == version);
        const std::string said = f.racks->status();
        INFO(said);
        CHECK(said.find(words) != std::string::npos);
        CHECK(said.find("In module") == std::string::npos);  // the engine's hint, not this edge
        for (const char* raw : {"tr_", "mr_", "rk_", "mo_", "modulation."})
            CHECK(said.find(raw) == std::string::npos);
    }
};

}  // namespace

TEST_CASE("racks: a Notes gesture that would loop a modulation is refused in the GUI's words") {
    // module.set's source and source_sends, module.add (a Notes
    // module playing its home), rack.set's track, rack.paste and
    // rack.preset.load each answer modulation.cycle at their argument; the
    // rack window says which, in the GUI's words, through its own menus.
    {
        NotesLoop p;  // Plays track > Charlie, which hears Alpha's MIDI send
        if (!p.ok) return;
        p.midiSend(p.c);
        const model::Id notes =
            *model::Id::parse(p.f.add(p.rack, "notes", 100, 300, R"(,"source":")" + p.b + "\""));
        p.open();
        REQUIRE(p.moduleMenu(notes));
        REQUIRE(p.f.pick("rack.module.menu", "Plays track"));
        const auto version = p.f.app->head().version;
        REQUIRE(p.f.pick("rack.notes.source", "Charlie"));
        p.refused(version, "Playing that track would loop its modulation");
    }
    {
        NotesLoop p;  // Hear MIDI sends on, its source Charlie
        if (!p.ok) return;
        const model::Id notes =
            *model::Id::parse(p.f.add(p.rack, "notes", 100, 300, R"(,"source":")" + p.c + "\""));
        p.f.exec("module.set", R"({"module":")" + notes.str() + R"(","source_sends":false})");
        p.midiSend(p.c);
        p.open();
        REQUIRE(p.moduleMenu(notes));
        REQUIRE(p.f.pick("rack.module.menu", "Plays track"));
        const auto version = p.f.app->head().version;
        REQUIRE(p.f.pick("rack.notes.source", "Hear MIDI sends"));
        p.refused(version, "Hearing MIDI sends would loop its modulation");
    }
    {
        NotesLoop p;  // Add module Notes, Alpha's MIDI send into the rack's home
        if (!p.ok) return;
        p.midiSend(p.home);
        p.open();
        const auto version = p.f.app->head().version;
        CHECK_FALSE(p.f.racks->addModule("notes"));
        p.refused(version, "A Notes module here would loop its modulation");
    }
    {
        NotesLoop p;  // the tab's Home: Charlie, with a Notes module playing its home
        if (!p.ok) return;
        p.midiSend(p.c);
        p.f.add(p.rack, "notes", 100, 300);
        p.open();
        const ui::Node* tabs = p.f.r().find("rack.tabs");
        REQUIRE(tabs);
        const ui::Rect t = tabs->bounds();
        const ui::Point at{t.x + 30, t.y + t.h / 2};
        p.f.rightClick(at);
        REQUIRE(p.f.r().find("rack.tab.menu"));
        const auto version = p.f.app->head().version;
        REQUIRE(p.f.pick("rack.tab.menu", "Home: Charlie"));
        p.refused(version, "Moving the rack's home there would loop its modulation");
    }
    {
        NotesLoop p;  // the space's Paste: a Notes module playing Charlie, from Bravo's rack
        if (!p.ok) return;
        p.midiSend(p.c);
        const std::string keys =
            p.f.exec("rack.add", R"({"track":")" + p.b + R"("})")["rack"].asString();
        const std::string notes = p.f.add(keys, "notes", 100, 300, R"(,"source":")" + p.c + "\"");
        p.f.exec("module.copy", R"({"modules":[")" + notes + R"("]})");
        p.open();
        REQUIRE(p.f.spaceMenu());
        const auto version = p.f.app->head().version;
        REQUIRE(p.f.pick("rack.space.menu", "Paste"));
        p.refused(version, "A pasted Notes module would loop its modulation");
    }
    {
        NotesLoop p;  // Load into rack: a patch whose Notes module plays its rack's channel
        if (!p.ok) return;
        const std::string keys =
            p.f.exec("rack.add", R"({"track":")" + p.b + R"("})")["rack"].asString();
        p.f.add(keys, "notes", 100, 300);
        p.f.exec("rack.preset.save", R"({"rack":")" + keys + R"(","name":"Keys"})");
        p.midiSend(p.home);
        p.open();
        const ui::Rect b = p.f.racks->space()->bounds();
        p.f.racks->browserMenu("preset:Keys", {b.x + 40, b.y + 40});
        const auto version = p.f.app->head().version;
        REQUIRE(p.f.pick("rack.browser.menu", "Load into rack"));
        p.refused(version, "The patch's Notes module would loop its modulation");
    }
}
