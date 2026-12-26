// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The menus of a strip's controls: lanes, modulation, pan modes, groups and VCAs.
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "arrange/selection_edit.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "mixer/meter_feed.h"
#include "mixer/mixer.h"
#include "mixer_fixture.h"
#include "product_fixture.h"
#include "rack/mod_source.h"
#include "shell/app_actions.h"
#include "supple/engine/app.h"
#include "supple/gui/window.h"
#include "supple/json/parse.h"
#include "supple/ui/controls.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/envelope_lane.h"
#include "ui_driver.h"

using namespace supple;
using gui::test::ids;
using gui::test::texts;
using namespace supple::gui::test::mixer;

TEST_CASE("mixer: group faders deduplicate selected peers, Alt overrides and VCA stays separate") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "Kick"), b = f.addTrack("channel", "Snare");
    f.exec("track.set", R"({"track":"tr_2","volume_db":-6})");
    f.exec("group.add", R"({"name":"Drums","color":"teal","members":["tr_1","tr_2"]})");
    f.exec("vca.add", R"({"group":"gr_1"})");
    f.selection.selectTracks(ids({a, b}));
    f.refresh();
    REQUIRE(f.root->find("mixer.vca.gr_1"));
    REQUIRE(f.root->find("mixer.group.tr_1.gr_1"));
    auto rect = f.strip(a).fader->bounds();
    ui::Point cap{rect.x + rect.w / 2,
                  rect.bottom() - 8 -
                      static_cast<float>(ui::faderPosition(f.track(a).volumeDb)) * (rect.h - 16)};
    auto steps = f.steps();
    f.drag(cap, {cap.x, cap.y - 18});
    CHECK(f.track(b).volumeDb == doctest::Approx(-6 + f.track(a).volumeDb));
    CHECK(f.steps() == steps + 1);
    f.refresh();
    const auto other = f.track(b).volumeDb;
    rect = f.strip(a).fader->bounds();
    cap = {rect.x + rect.w / 2,
           rect.bottom() - 8 -
               static_cast<float>(ui::faderPosition(f.track(a).volumeDb)) * (rect.h - 16)};
    f.pointer(ui::PointerEvent::Type::Down, cap, {.mods = ui::kAlt});
    f.pointer(ui::PointerEvent::Type::Move, {cap.x, cap.y + 12}, {.mods = ui::kAlt});
    f.pointer(ui::PointerEvent::Type::Up, {cap.x, cap.y + 12}, {.mods = ui::kAlt});
    CHECK(f.track(b).volumeDb == other);
    f.refresh();
    const auto member = f.track(a).volumeDb;
    auto* vca = dynamic_cast<ui::Fader*>(f.node("mixer.vca.fader.gr_1"));
    REQUIRE(vca);
    const auto oldValue = vca->valueText();
    const auto from = f.centre(vca);
    f.drag(from, {from.x, from.y + 13});
    const auto moved = f.node("mixer.vca.fader.gr_1")->valueText();
    CHECK(moved != oldValue);
    CHECK(f.node("mixer.vca.value.gr_1")->valueText() + " dB" == moved);
    f.exec("history.undo", "{}");
    f.refresh();
    CHECK(f.node("mixer.vca.value.gr_1")->valueText() + " dB" == oldValue);
    REQUIRE(f.root->click("mixer.vca.mute.gr_1"));
    CHECK_FALSE(f.track(a).mute);
    CHECK(f.track(a).volumeDb == member);
    CHECK(f.app->head().groups.find({model::Kind::Group, 1})->vca->mute);
    f.exec("group.set", R"({"group":"gr_1","links":["volume","selection"]})");
    f.selection.selectTracks({});
    f.refresh();
    const auto at = f.empty(a);
    f.click(at);
    CHECK(texts(f.selection.tracks()) == std::vector<std::string>{a, b});
    f.click(at, {.mods = ui::kCtrl});
    CHECK(f.selection.tracks().empty());
    CHECK(f.errors.empty());
}

TEST_CASE(
    "mixer: a right-click on a fader or button opens its parameter menu, elsewhere the track "
    "menu") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    const auto open = [&](ui::Point p) { f.rightClick(p); };
    const auto labels = [](const ui::Node& menu) {
        std::vector<std::string> out;
        for (const auto& item : ui::menuItems(menu)) out.push_back(item.label);
        return out;
    };
    // MIDI learn first; a lane where the parameter can be automated; Reset
    // where the control has a default.
    using Rows = std::vector<std::string>;
    for (auto [node, rows] :
         {std::pair{static_cast<ui::Node*>(f.strip(a).fader),
                    Rows{"MIDI learn: Volume…", "Modulate: Volume…", "Show lane: Volume",
                         "Reset to 0 dB"}},
          {f.strip(a).mute, Rows{"MIDI learn: Mute…", "Modulate: Mute…", "Show lane: Mute"}},
          {f.strip(a).solo, Rows{"MIDI learn: Solo…"}},
          {f.strip(a).arm, Rows{"MIDI learn: Record arm…"}}}) {
        REQUIRE(node);
        open(f.centre(node));
        ui::Node* menu = f.root->find("strip.param.menu");
        REQUIRE(menu);
        CHECK(labels(*menu) == rows);
        if (rows.size() == 4) f.snapshot("param-menu-mixer-fader.png");
        f.root->closePopup();
    }
    open(f.empty(a));
    CHECK_FALSE(f.root->find("strip.param.menu"));
    CHECK(f.root->popupOpen());  // the track's menu
}

TEST_CASE("mixer: a pan's parameter menu sets its mode and law; its bars follow") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    const auto open = [&] {
        const ui::Point p = f.centre(f.strip(a).pan);
        f.rightClick(p);
        ui::Node* menu = f.root->find("strip.param.menu");
        REQUIRE(menu);
        return menu;
    };
    const auto labels = [](const ui::Node& menu) {
        std::vector<std::string> out;
        for (const auto& item : ui::menuItems(menu)) out.push_back(item.label);
        return out;
    };
    const auto row = [](ui::Node* menu, const std::string& label) {
        const auto items = ui::menuItems(*menu);
        const auto it = std::find_if(items.begin(), items.end(),
                                     [&](const auto& i) { return i.label == label; });
        REQUIRE(it != items.end());
        return *it;
    };
    const auto pick = [&](ui::Node* menu, const std::string& label) {
        auto run = row(menu, label).run;
        f.root->closePopup();
        run();
        f.refresh();
    };
    // The pan's own rows (learn, lane, reset), then its modes, then its law.
    ui::Node* menu = open();
    CHECK(labels(*menu) ==
          std::vector<std::string>{"MIDI learn: Pan…", "MIDI learn: Gain compensation…",
                                   "Modulate: Pan…", "Show lane: Pan", "Reset to centre", "",
                                   "Pan mode: pan", "Pan mode: dual pan", "Pan mode: pan and width",
                                   "", "Pan law: project (0 dB)", "Pan law: 0 dB",
                                   "Pan law: −2.5 dB", "Pan law: −3 dB", "Pan law: −4.5 dB",
                                   "Pan law: −6 dB", "Gain compensation (boost pans)"});
    CHECK(row(menu, "Pan mode: pan").checked);
    CHECK(row(menu, "Pan law: project (0 dB)").checked);
    CHECK_FALSE(row(menu, "Gain compensation (boost pans)").checked);
    f.snapshot("pan-menu-pan.png");
    pick(menu, "Pan mode: dual pan");
    CHECK(f.track(a).panMode == model::PanMode::Dual);
    CHECK(f.strip(a).pan->split() == ui::PanControl::Split::Dual);
    CHECK(f.strip(a).pan->value() == -100);
    CHECK(f.strip(a).pan->second() == 100);
    menu = open();
    auto rows = labels(*menu);
    REQUIRE(rows.size() >= 8);
    CHECK(std::vector<std::string>(rows.begin(), rows.begin() + 8) ==
          std::vector<std::string>{"MIDI learn: Pan left…", "MIDI learn: Pan right…",
                                   "MIDI learn: Gain compensation…", "Modulate: Pan left…",
                                   "Modulate: Pan right…", "Show lane: Pan left",
                                   "Show lane: Pan right", "Reset to full left and right"});
    // A dual pan's bars take no modulation (ADR-0096 targets pan and width).
    CHECK_FALSE(row(menu, "Modulate: Pan left…").enabled);
    CHECK_FALSE(row(menu, "Modulate: Pan right…").enabled);
    f.snapshot("pan-menu-dual.png");
    f.root->closePopup();
    pick(open(), "Pan law: −3 dB");  // -3 dB of its own
    REQUIRE(f.track(a).panLaw);
    CHECK(f.track(a).panLaw->db == -3);
    CHECK_FALSE(f.track(a).panLaw->boost);
    pick(open(), "Gain compensation (boost pans)");  // boost its own law
    CHECK(f.track(a).panLaw->boost);
    menu = open();
    CHECK(row(menu, "Gain compensation (boost pans)").checked);
    CHECK_FALSE(row(menu, "Pan law: project (0 dB)").checked);
    pick(menu, "Pan law: project (0 dB)");  // back to the project's
    CHECK_FALSE(f.track(a).panLaw);
    pick(open(), "Pan mode: pan and width");
    CHECK(f.strip(a).pan->split() == ui::PanControl::Split::Width);
    CHECK(f.strip(a).pan->second() == 100);
    menu = open();
    rows = labels(*menu);
    REQUIRE(rows.size() >= 8);
    CHECK(std::vector<std::string>(rows.begin(), rows.begin() + 8) ==
          std::vector<std::string>{"MIDI learn: Pan…", "MIDI learn: Width…",
                                   "MIDI learn: Gain compensation…", "Modulate: Pan…",
                                   "Modulate: Width…", "Show lane: Pan", "Show lane: Width",
                                   "Reset to centre, full width"});
    CHECK(row(menu, "Modulate: Pan…").enabled);
    CHECK(row(menu, "Modulate: Width…").enabled);
    f.snapshot("pan-menu-width.png");
    f.root->closePopup();
    // The right bar is the width: a drag left narrows the strip.
    const ui::Rect b = f.strip(a).pan->bounds();
    const ui::Point right{b.x + b.w * 0.9f, b.y + b.h / 2};
    f.pointer(ui::PointerEvent::Type::Down, right);
    f.pointer(ui::PointerEvent::Type::Move, {right.x - b.w * 0.2f, right.y});
    f.pointer(ui::PointerEvent::Type::Up, {right.x - b.w * 0.2f, right.y});
    f.refresh();
    CHECK(f.track(a).width < 100);
    CHECK(f.track(a).pan == 0);
    // Reset puts both bars home in one step.
    const auto before = f.steps();
    pick(open(), "Reset to centre, full width");
    CHECK(f.track(a).width == 100);
    CHECK(f.track(a).pan == 0);
    CHECK(f.steps() == before + 1);
    // A master's pan is a balance: learn, lane and reset, no modes or law.
    const ui::Point master = f.centre(f.strip("tr_0").pan);
    f.rightClick(master);
    menu = f.root->find("strip.param.menu");
    REQUIRE(menu);
    CHECK(labels(*menu) == std::vector<std::string>{"MIDI learn: Pan…", "Modulate: Pan…",
                                                    "Show lane: Pan", "Reset to centre"});
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: Show and Hide lane follow whatever holds the lane, a route or the envelope") {
    // A route with lane true keeps the target's lane, so the
    // menu reads and writes the routes' lane too.
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    json::Value made = f.exec(
        "modulate", R"({"target":{"track":")" + a + R"(","param":"volume"},"source":"lfo"})");
    const auto route = *model::Id::parse(made["modulation"].asString());
    f.refresh();
    const auto lane = [&] { return f.app->head().modulations.find(route)->lane; };
    const auto envelopes = [&] { return f.app->head().envelopes.size(); };
    const auto pick = [&](const std::string& label, bool mute = false) {
        const ui::Point p =
            f.centre(mute ? static_cast<ui::Node*>(f.strip(a).mute) : f.strip(a).fader);
        f.rightClick(p);
        ui::Node* menu = f.root->find("strip.param.menu");
        REQUIRE(menu);
        const auto items = ui::menuItems(*menu);
        const auto it = std::find_if(items.begin(), items.end(),
                                     [&](const auto& i) { return i.label == label; });
        REQUIRE_MESSAGE(it != items.end(), label);
        auto run = it->run;
        f.root->closePopup();
        const auto before = f.steps();
        run();
        f.refresh();
        CHECK(f.steps() == before + 1);
    };
    // The route holds the lane: Hide clears its lane and adds no envelope.
    REQUIRE(lane());
    REQUIRE(envelopes() == 0);
    pick("Hide lane: Volume");
    CHECK_FALSE(lane());
    CHECK(envelopes() == 0);
    // Show turns the route's lane back on rather than adding a flat envelope.
    pick("Show lane: Volume");
    CHECK(lane());
    CHECK(envelopes() == 0);
    // With an envelope too, Hide clears both in one step, and Show sets both.
    f.exec("env.add",
           R"({"track":")" + a + R"(","param":"volume","points":[{"beat":0,"value":0}]})");
    f.refresh();
    REQUIRE(envelopes() == 1);
    const auto visible = [&] { return f.app->head().envelopes.begin()->value->visible; };
    pick("Hide lane: Volume");
    CHECK_FALSE(lane());
    CHECK_FALSE(visible());
    pick("Show lane: Volume");
    CHECK(lane());
    CHECK(visible());
    // Without a route or an envelope, Show still adds the flat envelope.
    pick("Show lane: Mute", true);
    CHECK(envelopes() == 2);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a fader goes on setting the level of a track whose lane was only looked at") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    const auto pick = [&](const std::string& label) {
        f.rightClick(f.centre(f.strip(a).fader));
        f.menuRow("strip.param.menu", label);
        f.refresh();
    };
    const auto point = [&] {
        const auto& points = f.app->head().envelopes.begin()->value->points;
        REQUIRE(points.size() == 1);
        return points[0].value;
    };
    const auto pull = [&](float by) {
        const ui::Point at = f.centre(f.strip(a).fader);
        const auto before = f.steps();
        f.drag(at, {at.x, at.y + by});
        f.refresh();
        CHECK(f.steps() == before + 1);  // the fader and its lane together
        CHECK(f.track(a).volumeDb == f.strip(a).fader->value());
    };
    pick("Show lane: Volume");
    REQUIRE(f.app->head().envelopes.size() == 1);
    pull(30);
    CHECK(f.track(a).volumeDb < 0);
    CHECK(point() == f.track(a).volumeDb);
    pick("Hide lane: Volume");
    const double level = point();
    pull(30);
    CHECK(f.track(a).volumeDb < level);
    CHECK(point() == f.track(a).volumeDb);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: Modulate… on a fader opens the sources, and one makes the route (modulate)") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    f.addTrack("buss", "Verb");
    f.refresh();
    const auto open = [&](ui::Node* node) {
        const ui::Point p = f.centre(node);
        f.rightClick(p);
        ui::Node* menu = f.root->find("strip.param.menu");
        REQUIRE(menu);
        return menu;
    };
    const auto row = [](ui::Node* menu, const std::string& label) {
        const auto items = ui::menuItems(*menu);
        const auto it = std::find_if(items.begin(), items.end(),
                                     [&](const auto& i) { return i.label == label; });
        REQUIRE_MESSAGE(it != items.end(), label);
        return *it;
    };
    const auto labels = [](const ui::Node& menu) {
        std::vector<std::string> out;
        for (const auto& item : ui::menuItems(menu)) out.push_back(item.label);
        return out;
    };
    // Mute is a switch: greyed.
    CHECK_FALSE(row(open(f.strip(a).mute), "Modulate: Mute…").enabled);
    f.root->closePopup();
    // The fader's row opens the sources in its place: the followers are the
    // other channels and busses (a follower cannot hear its own track).
    ui::Node* menu = open(f.strip(a).fader);
    auto modulate = row(menu, "Modulate: Volume…");
    CHECK(modulate.enabled);
    f.root->closePopup();
    modulate.run();
    ui::Node* sources = f.root->find("param.modulate.menu");
    REQUIRE(sources);
    CHECK(labels(*sources) ==
          std::vector<std::string>{"LFO", "Random", "Macro", "", "Follower: B", "Follower: Verb"});
    f.snapshot("param-modulate-menu.png");
    auto lfo = row(sources, "LFO");
    f.root->closePopup();
    const auto before = f.steps();
    lfo.run();
    f.refresh();
    CHECK(f.steps() == before + 1);  // the whole gesture is one undo step
    const model::Session s = f.app->head();
    REQUIRE(s.modulations.size() == 1);
    const model::Modulation& route = *s.modulations.begin()->value;
    CHECK(route.target == model::EnvTarget{*model::Id::parse(a), "volume"});
    CHECK(route.depth == 6);  // modulate's default for a volume
    // A follower names the track it listens to (Verb: A would close a cycle
    // through the Modulators rack that already drives A, which modulate
    // refuses with a message in the status line).
    menu = open(f.strip(b).pan);
    modulate = row(menu, "Modulate: Pan…");
    f.root->closePopup();
    modulate.run();
    sources = f.root->find("param.modulate.menu");
    REQUIRE(sources);
    auto follow = row(sources, "Follower: Verb");
    f.root->closePopup();
    follow.run();
    f.refresh();
    for (const auto& e : f.errors) MESSAGE(e);
    CHECK(f.app->head().modulations.size() == 2);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a modulated fader's menu shows its source; a plain click on its bar opens none") {
    // "Show modulation source" in the control's right-click menu,
    // the routes listed when there are several; the bar itself stays a depth
    // drag.
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    std::vector<std::string> shown;
    f.actions->addUiFor("ui.modulation.source", "Modulation: show source", "modulation",
                        [&](const json::Value& v) -> Status {
                            shown.push_back(v.asString());
                            return {};
                        });
    const std::string route =
        f.exec("modulate", R"({"target":{"track":")" + a +
                               R"(","param":"volume"},"source":"lfo"})")["modulation"]
            .asString();
    f.refresh();
    ui::Fader* fader = f.strip(a).fader;
    REQUIRE(fader->modulation());
    auto menuAt = [&](ui::Point p) -> ui::Node* {
        f.rightClick(p);
        return f.root->find("strip.param.menu");
    };
    ui::Node* menu = menuAt(f.centre(fader));
    REQUIRE(menu);
    std::vector<std::string> sources;
    std::function<void()> run;
    for (const auto& item : ui::menuItems(*menu))
        if (item.label.starts_with("Show modulation source")) {
            sources.push_back(item.label);
            run = item.run;
        }
    CHECK(sources == std::vector<std::string>{"Show modulation source"});
    REQUIRE(run);
    // Then one Remove row, by source.
    std::vector<std::string> removes;
    for (const auto& item : ui::menuItems(*menu))
        if (item.label.starts_with("Remove modulation")) removes.push_back(item.label);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].starts_with("Remove modulation: LFO ("));
    f.root->closePopups();
    run();
    CHECK(shown == std::vector<std::string>{route});
    // A plain click on the depth bar opens nothing.
    const ui::Rect zone = fader->depthZone();
    const ui::Point onBar{zone.x + zone.w / 2, zone.y + zone.h / 2};
    f.click(onBar);
    CHECK(shown.size() == 1);
    // Two routes: one row each, by source.
    const std::string modOut =
        f.app->head().modulations.find(*model::Id::parse(route))->source.module.str();
    f.exec("modulation.add", R"({"source":{"module":")" + modOut +
                                 R"(","input":"in_4"},"target":{"track":")" + a +
                                 R"(","param":"volume"},"depth":2})");
    f.refresh();
    menu = menuAt(f.centre(f.strip(a).fader));
    REQUIRE(menu);
    sources.clear();
    for (const auto& item : ui::menuItems(*menu))
        if (item.label.starts_with("Show modulation source")) sources.push_back(item.label);
    REQUIRE(sources.size() == 2);
    CHECK(sources[0].starts_with("Show modulation source: LFO ("));
    CHECK(sources[1].starts_with("Show modulation source: Mod 4 ("));
    // One Remove row each, after the source rows; the second removes only
    // its own route, as one undo step.
    std::vector<std::string> labels;
    std::function<void()> removeSecond;
    for (const auto& item : ui::menuItems(*menu)) {
        labels.push_back(item.label);
        if (item.label.starts_with("Remove modulation: Mod 4 (")) removeSecond = item.run;
    }
    const auto at = [&](const std::string& prefix) {
        return std::find_if(labels.begin(), labels.end(),
                            [&](const std::string& l) { return l.starts_with(prefix); }) -
               labels.begin();
    };
    CHECK(at("Remove modulation: LFO (") > at("Show modulation source: Mod 4 ("));
    CHECK(at("Remove modulation: Mod 4 (") == at("Remove modulation: LFO (") + 1);
    REQUIRE(removeSecond);
    f.root->closePopups();
    const std::size_t before = f.steps();
    removeSecond();
    CHECK(f.steps() == before + 1);
    const model::Session after = f.app->head();
    REQUIRE(after.modulations.size() == 1);
    CHECK(after.modulations.find(*model::Id::parse(route)));
    f.exec("history.undo", "{}");
    CHECK(f.app->head().modulations.size() == 2);
    // Random is an LFO too: two rows that would read the same also name
    // their Mod Out input, so each says which route it removes.
    f.exec("modulate", R"({"target":{"track":")" + a + R"(","param":"volume"},"source":"random"})");
    f.refresh();
    menu = menuAt(f.centre(f.strip(a).fader));
    REQUIRE(menu);
    removes.clear();
    for (const auto& item : ui::menuItems(*menu))
        if (item.label.starts_with("Remove modulation: ")) removes.push_back(item.label);
    f.root->closePopups();
    REQUIRE(removes.size() == 3);
    CHECK(removes[0].starts_with("Remove modulation: LFO ("));
    CHECK(removes[0].ends_with(") \u00b7 Mod 1"));
    CHECK(removes[1].starts_with("Remove modulation: Mod 4 ("));
    CHECK(removes[1].find("\u00b7") == std::string::npos);
    CHECK(removes[2].starts_with("Remove modulation: LFO ("));
    CHECK_FALSE(removes[2].ends_with(") \u00b7 Mod 1"));
    CHECK(removes[2].find(") \u00b7 Mod ") != std::string::npos);
}

TEST_CASE("mixer: a modulated fader and pan bar show their routes; a bar drag sets the depth") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    CHECK_FALSE(f.strip(a).fader->modulation());
    CHECK_FALSE(f.strip(a).pan->modulation(0));
    json::Value made = f.exec(
        "modulate", R"({"target":{"track":")" + a + R"(","param":"volume"},"source":"lfo"})");
    const auto route = *model::Id::parse(made["modulation"].asString());
    f.exec("modulate", R"({"target":{"track":")" + a + R"(","param":"pan"},"source":"lfo"})");
    f.refresh();
    // An LFO is -1..1: ±6 dB on the fader, ±50 % on the pan bar.
    const auto& fader = f.strip(a).fader->modulation();
    REQUIRE(fader);
    CHECK(fader->low == -6);
    CHECK(fader->high == 6);
    CHECK(fader->depth == 6);
    REQUIRE(f.strip(a).pan->modulation(0));
    CHECK(f.strip(a).pan->modulation(0)->high == 50);
    CHECK_FALSE(f.strip(a).pan->modulation(1));  // no width in pan mode
    f.snapshot("mixer-modulated-strip.png");
    // A drag that starts on the fader's bar moves the depth, not the level:
    // one modulation.set per move, one undo step for the drag.
    const ui::Rect zone = f.strip(a).fader->depthZone();
    REQUIRE(zone.w > 0);
    const ui::Point p{zone.x + zone.w / 2, zone.y + zone.h / 2};
    const auto before = f.steps();
    const double volume = f.track(a).volumeDb;
    f.pointer(ui::PointerEvent::Type::Down, p);
    for (int i = 1; i <= 10; ++i) {
        f.pointer(ui::PointerEvent::Type::Move, {p.x, p.y - i * 3.0f});
        f.refresh();
    }
    f.pointer(ui::PointerEvent::Type::Up, {p.x, p.y - 30.0f});
    f.refresh();
    CHECK(f.steps() == before + 1);
    CHECK(f.track(a).volumeDb == volume);
    const double depth = f.app->head().modulations.find(route)->depth;
    CHECK(depth > 6);
    REQUIRE(f.strip(a).fader->modulation());
    CHECK(f.strip(a).fader->modulation()->depth == doctest::Approx(depth));
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a modulated fader shows the engine's live offset while it runs (telemetry)") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.exec("modulate", R"({"target":{"track":")" + a + R"(","param":"volume"},"source":"lfo"})");
    f.refresh();
    REQUIRE(f.strip(a).fader->modulation());
    CHECK_FALSE(f.strip(a).fader->modulation()->live);  // stopped: nothing applies it
    f.exec("engine.start", R"({"backend":"dummy"})");
    // The engine reports once its plan binds the route; the bound only keeps
    // a broken build from hanging (60 s of the clock, not a count of rounds: a
    // loaded or sanitized runner takes seconds to start the engine), the check
    // is on what arrives.
    std::optional<double> live;
    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!live && std::chrono::steady_clock::now() < giveUp) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        f.now += std::chrono::milliseconds(10);
        f.refresh();
        live = f.strip(a).fader->modulation()->live;
    }
    REQUIRE(live);
    CHECK(std::abs(*live) <= 6.0 + 1e-9);  // within the route's ±6 dB
    CHECK(f.app->modulationOffsets().size() == 1);
    f.exec("engine.stop", "{}");
    f.refresh();
    CHECK_FALSE(f.strip(a).fader->modulation()->live);
}

TEST_CASE("mixer: a route nothing feeds draws idle, and the fader's menu says why") {
    // A route whose Mod Out input has no cable is inert ("source"). The fader
    // keeps its span but never shows a live value for it, though the engine
    // reports one, and its menu names the reason in a greyed row.
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    json::Value made = f.exec(
        "modulate", R"({"target":{"track":")" + a + R"(","param":"volume"},"source":"lfo"})");
    const auto route = *model::Id::parse(made["modulation"].asString());
    std::string cable;  // the one into the route's Mod Out input
    for (const auto& c : f.app->head().cables)
        if (c.value->to.str() == made["mod_out"].asString() + "." + made["input"].asString())
            cable = c.id.str();
    REQUIRE(!cable.empty());
    f.exec("cable.remove", R"({"cable":")" + cable + R"("})");
    f.refresh();
    REQUIRE(f.strip(a).fader->modulation());
    const ui::Point p = f.centre(f.strip(a).fader);
    f.rightClick(p);
    ui::Node* menu = f.root->find("strip.param.menu");
    REQUIRE(menu);
    bool said = false;
    for (const auto& item : ui::menuItems(*menu))
        if (item.label == "Modulation idle: nothing is cabled into its source") {
            CHECK_FALSE(item.enabled);
            said = true;
        }
    CHECK(said);
    f.root->closePopup();
    f.exec("engine.start", R"({"backend":"dummy"})");
    // Until the engine reports the route's offset; the bound only keeps a
    // broken build from hanging (60 s of the clock, as above).
    bool reported = false;
    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!reported && std::chrono::steady_clock::now() < giveUp) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        f.now += std::chrono::milliseconds(10);
        f.refresh();
        reported = f.app->modulationOffsets().contains(route);
        CHECK_FALSE(f.strip(a).fader->modulation()->live);
    }
    f.refresh();
    CHECK_MESSAGE(reported, "the engine reports an offset for the idle route");
    CHECK_FALSE(f.strip(a).fader->modulation()->live);
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a right-click on a VCA's fader learns MIDI for it, elsewhere the group menu") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.exec("group.add", R"({"name":"Drums","members":[")" + a + R"("]})");
    f.exec("vca.add", R"({"group":"gr_1"})");
    f.refresh();
    const auto open = [&](ui::Point p) { f.rightClick(p); };
    open(f.centre(f.node("mixer.vca.fader.gr_1")));
    ui::Node* menu = f.root->find("strip.param.menu");
    REQUIRE(menu);
    {
        const auto items = ui::menuItems(*menu);
        REQUIRE(items.size() == 4);
        CHECK(items[0].label == "MIDI learn: Volume…");
        CHECK(items[1].label == "Modulate: Volume…");
        CHECK_FALSE(items[1].enabled);  // a VCA is no modulation target
        CHECK(items[2].label == "Show lane: Volume");
        CHECK(items[3].label == "Reset to 0 dB");
    }
    // The entry opens the learn dialog; a moved control and OK bind it.
    f.menuRow(menu, 0);
    REQUIRE(f.root->find("learn"));
    engine::EngineApp::ControlEvent e;
    e.midi.bytes[0] = 0xb0;
    e.midi.bytes[1] = 9;
    e.midi.bytes[2] = 127;
    f.actions->controls().hear({e});
    REQUIRE(f.root->click("learn.ok"));
    const model::Session s = f.app->head();
    const auto& learn = s.groups.find(*model::Id::parse("gr_1"))->vca->learn;
    REQUIRE(learn.size() == 1);
    CHECK(learn[0].param == "volume");
    CHECK(learn[0].control.number == 9);
    CHECK(f.errors.empty());

    open(f.centre(f.node("mixer.vca.name.gr_1")));
    CHECK_FALSE(f.root->find("strip.param.menu"));
    CHECK(f.root->popupOpen());  // the group's menu
}

TEST_CASE("mixer: an unnamed group is drawn as \"Group N\" wherever its name shows") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "Kick");
    f.exec("group.add", R"({"name":"Drums","members":[")" + a + R"("]})");
    f.exec("group.add", R"({"name":"","members":[")" + a + R"("]})");
    f.exec("vca.add", R"({"group":"gr_2"})");
    f.refresh();
    // The tab, the VCA strip's name and an envelope lane's title: as the
    // track menu and messages call it (views::objectName), by its place.
    CHECK(f.node("mixer.group.tr_1.gr_1")->valueText() == "Drums");
    CHECK(f.node("mixer.group.tr_1.gr_2")->valueText() == "Group 2");
    // Too narrow for "Group 2", the tab says "2"; a named one elides.
    const auto tab = [&](const char* id) { return dynamic_cast<ui::Button*>(f.node(id)); };
    REQUIRE(tab("mixer.group.tr_1.gr_2"));
    CHECK(tab("mixer.group.tr_1.gr_2")->narrowText() == "2");
    CHECK(tab("mixer.group.tr_1.gr_1")->narrowText().empty());
    CHECK(f.node("mixer.vca.name.gr_2")->valueText() == "Group 2");
    CHECK(f.node("mixer.vca.members.gr_2")->valueText() == "1 member");
    model::Envelope env;
    env.target.object = *model::Id::parse("gr_2");
    env.target.param = "volume";
    CHECK(views::laneTitle(env, f.app->head()).owner == "Group 2");
    f.exec("group.set", R"({"group":"gr_2","active":false})");
    f.refresh();
    CHECK(f.node("mixer.group.tr_1.gr_2")->valueText() == "· Group 2");
    CHECK(tab("mixer.group.tr_1.gr_2")->narrowText() == "· 2");
    // MIDI learn on its VCA fader names it too.
    const ui::Point fader = f.centre(f.node("mixer.vca.fader.gr_2"));
    f.rightClick(fader);
    ui::Node* menu = f.node("strip.param.menu");
    f.menuRow(menu, 0);
    CHECK(f.node("learn.title")->valueText() == "MIDI learn: Group 2 VCA · Volume");
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a group's tab and a VCA's members and env buttons open their menus beside them") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "Kick");
    f.exec("group.add", R"({"name":"Drums","members":[")" + a + R"("]})");
    f.exec("vca.add", R"({"group":"gr_1"})");
    std::optional<ui::Rect> envAnchor;
    f.mixer->envelopes = [&](const model::Id&, const ui::Rect& anchor) { envAnchor = anchor; };
    f.refresh();
    // The menu touches the button: below it, or above when there is no room.
    const auto beside = [&](const char* button) {
        const ui::Rect b = f.node(button)->bounds();
        f.click(f.centre(f.node(button)));
        const ui::Rect m = f.node("group.menu.gr_1")->bounds();
        CHECK(m.x < b.right());
        CHECK(m.right() > b.x);
        CHECK((std::abs(m.y - b.bottom()) < 4 || std::abs(m.bottom() - b.y) < 4));
        f.root->closePopup();
        f.root->frame(false);
    };
    beside("mixer.group.tr_1.gr_1");
    beside("mixer.vca.members.gr_1");
    f.click(f.centre(f.node("mixer.vca.env.gr_1")));
    REQUIRE(envAnchor);
    const ui::Rect env = f.node("mixer.vca.env.gr_1")->bounds();
    CHECK(envAnchor->x == env.x);
    CHECK(envAnchor->y == env.y);
    CHECK(envAnchor->w == env.w);
}

namespace {

// The first parameter of `fx` that fx.describe marks modulatable, or "".
static std::string modulatableParam(Fixture& f, const std::string& fx) {
    const json::Value d = f.exec("fx.describe", R"({"fx":")" + fx + R"(","full":true})");
    if (const json::Value* ps = d.find("params"); ps && ps->isObject())
        for (const auto& m : ps->asObject())
            if (const json::Value* mod = m.value.find("modulatable"); mod && mod->asBool())
                return m.key;
    return {};
}

}  // namespace

TEST_CASE("mixer: a modulated plug-in's slot and its strip's fx carry the modulation mark") {
    // views::kModMark in signal-cv; the same "fx" as the TCP's.
    Fixture f;
    if (!f.ok) return;
    const auto keys = f.addTrack("channel", "Keys");
    const auto plain = f.addFx(keys, "Hickory");
    const auto moved = f.addFx(keys, "Hickory");
    const std::string param = modulatableParam(f, moved);
    if (param.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    f.refresh();
    CHECK(f.strip(keys).fx->mark().empty());
    CHECK(f.node("mixer.fx." + moved)->valueText() == "Hickory");
    const std::string route = f.exec("modulate", R"({"target":{"fx":")" + moved + R"(","param":")" +
                                                     param + R"("},"source":"lfo"})")["modulation"]
                                  .asString();
    f.refresh();
    CHECK(f.strip(keys).fx->mark() == views::kModMark);
    CHECK(f.strip(keys).fx->valueText() == "FX");
    CHECK(f.node("mixer.fx." + moved)->valueText() == "Hickory (modulated)");
    CHECK(f.node("mixer.fx." + plain)->valueText() == "Hickory");
    f.snapshot("mixer-modulated-slot.png");
    CHECK(f.strip(keys).fx->markColor() == "signal-cv");
    // Every route off: still marked (its lane stays), the mark dimmed.
    f.exec("modulation.set", R"({"modulation":")" + route + R"(","enabled":false})");
    f.refresh();
    CHECK(f.node("mixer.fx." + moved)->valueText() == "Hickory (modulation off)");
    CHECK(f.strip(keys).fx->mark() == views::kModMark);
    CHECK(f.strip(keys).fx->markColor() == "ink-faint");
    f.snapshot("mixer-modulation-off.png");
    // On again: normal.
    f.exec("modulation.set", R"({"modulation":")" + route + R"(","enabled":true})");
    f.refresh();
    CHECK(f.node("mixer.fx." + moved)->valueText() == "Hickory (modulated)");
    CHECK(f.strip(keys).fx->markColor() == "signal-cv");
    // Without its route, no mark.
    f.exec("modulation.remove", R"({"modulation":")" + route + R"("})");
    f.refresh();
    CHECK(f.strip(keys).fx->mark().empty());
    CHECK(f.node("mixer.fx." + moved)->valueText() == "Hickory");
}

TEST_CASE("mixer: a strip's modulator racks show as mod slots") {
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> opened;
    f.mixer->openRack = [&](const model::Id& rack) { opened.push_back(rack.str()); };
    json::Value made = f.exec("rack.add", R"({"name":"Lead"})");
    const std::string lead = made["rack"].asString(), leadTrack = made["track"].asString();
    const auto keys = f.addTrack("channel", "Keys");
    const auto fx = f.addFx(keys, "Hickory");
    // Keys homes "Idle" (an LFO, no Mod Out), then "Mods" (a Mod Out), whose
    // Out takes over the channel's input (rack.add); the Lead rack, which
    // feeds its channel, gains a Mod Out too. (Only a channel homes a rack.)
    const std::string idle =
        f.exec("rack.add", R"({"track":")" + keys + R"(","name":"Idle"})")["rack"].asString();
    const std::string mods =
        f.exec("rack.add", R"({"track":")" + keys + R"(","name":"Mods"})")["rack"].asString();
    const std::string modOut =
        f.exec("module.add", R"({"rack":")" + mods + R"(","type":"mod_out"})")["module"].asString();
    f.exec("module.add", R"({"rack":")" + lead + R"(","type":"mod_out"})");
    f.exec("module.add", R"({"rack":")" + idle + R"(","type":"lfo"})");
    f.refresh();
    // Keys: one slot above its plug-ins, Mods, which feeds it and holds a
    // Mod Out, so it shows once, as a mod slot; Idle neither feeds it nor
    // holds a Mod Out.
    const auto& st = f.strip(keys);
    REQUIRE(st.racks.size() == 1);
    ui::Button* slot = st.racks.front();
    CHECK(slot->id() == "mixer.mod." + keys + "." + mods);
    CHECK(slot->valueText() == "Mods");
    CHECK_FALSE(f.root->find("mixer.rack." + keys + "." + idle));
    const ui::Rect r = slot->bounds(), plug = f.node("mixer.fx." + fx)->bounds();
    CHECK(near(r.h, plug.h));
    CHECK(r.bottom() <= plug.y);
    // A rack that feeds its channel and holds a Mod Out shows once, where it
    // feeds, as a mod slot.
    REQUIRE(f.strip(leadTrack).racks.size() == 1);
    CHECK(f.strip(leadTrack).racks.front()->id() == "mixer.mod." + leadTrack + "." + lead);
    f.snapshot("mixer-mod-slot.png");
    // A click opens the rack window on it.
    f.click(f.centre(slot));
    CHECK(opened == std::vector<std::string>{mods});
    // Without its Mod Out the rack is no modulator: its slot is a rack slot.
    f.exec("module.remove", R"({"module":")" + modOut + R"("})");
    f.refresh();
    REQUIRE(f.strip(keys).racks.size() == 1);
    CHECK(f.strip(keys).racks.front()->id() == "mixer.rack." + keys + "." + mods);
    REQUIRE(f.strip(leadTrack).racks.size() == 1);
}

TEST_CASE("pan controls: selected width drags keep offsets and skip masters") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("buss", "B");
    f.exec("track.set", R"({"track":")" + b + R"(","width":20})");
    f.selection.selectTracks(ids({a, b, "tr_0"}));
    gui::SelectionEdit edit(*f.commands, f.selection);
    for (double width : {80., 60., 40.}) {
        auto args = json::Value::object({{"track", a}, {"width", width}});
        REQUIRE(edit.set(args, "width:1"));
    }
    CHECK(f.track(a).width == 40);
    CHECK(f.track(b).width == -40);
    CHECK(f.track("tr_0").width == 100);
    auto args = json::Value::object({{"track", a}, {"pan_mode", "width"}});
    REQUIRE(edit.set(args, {}));
    CHECK(f.track(b).panMode == model::PanMode::Width);
    CHECK(f.track("tr_0").panMode == model::PanMode::Pan);
}

TEST_CASE("pan controls: a mixer's second bar records a writing envelope") {
    Fixture f;
    if (!f.ok) return;
    const auto track = f.addTrack("channel", "Stereo");
    f.exec("track.set", R"({"track":")" + track + R"(","pan_mode":"width"})");
    const auto lane = *model::Id::parse(
        f.exec("env.add", R"({"track":")" + track +
                              R"(","param":"width","points":[{"beat":0,"value":0}]})")["env"]
            .asString());
    f.exec("env.set", R"({"env":")" + lane.str() + R"(","mode":"latch"})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false, .workers = 0}));
    f.exec("transport.play", "{}");
    backend.run(4);
    f.refresh();
    const auto bar = f.strip(track).pan->bounds();
    f.drag({bar.x + .9f * bar.w, bar.y + bar.h / 2}, {bar.x + .65f * bar.w, bar.y + bar.h / 2});
    CHECK(f.track(track).width < 100);
    const auto* env = f.app->head().envelopes.find(lane);
    REQUIRE(env);
    CHECK(env->points.back().value == f.track(track).width);
    const model::EnvTarget target{*model::Id::parse(track), "width"};
    CHECK(f.app->engine()->writeHolds() == std::vector<model::EnvTarget>{target});
}

TEST_CASE("mixer: route rows from two racks that read the same still differ") {
    // No two rows of a menu of routes are alike. Two racks may
    // carry one name (rack.set takes any), and their first routes both use
    // their Mod Out's in_1: each rack's place among racks of that name.
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    json::Value made = f.exec(
        "modulate", R"({"target":{"track":")" + a + R"(","param":"volume"},"source":"lfo"})");
    const std::string first = made["rack"].asString();
    const std::string name = model::rackLabel(f.app->head(), *model::Id::parse(first));
    const std::string second =
        f.exec("rack.add", R"({"track":")" + a + R"(","name":")" + name + R"("})")["rack"]
            .asString();
    const std::string modOut =
        f.exec("module.add", R"({"rack":")" + second + R"(","type":"mod_out"})")["module"]
            .asString();
    json::Value lfo = f.exec("module.add", R"({"rack":")" + second + R"(","type":"lfo"})");
    f.exec("cable.add", R"({"from":")" + lfo["module"].asString() + "." +
                            lfo["outputs"].asArray().front().asString() + R"(","to":")" + modOut +
                            R"(.in_1"})");
    f.exec("modulation.add", R"({"source":{"module":")" + modOut +
                                 R"(","input":"in_1"},"target":{"track":")" + a +
                                 R"(","param":"volume"},"depth":2})");
    std::vector<std::string> removes;
    for (const auto& item :
         gui::modRemoveItems(*f.actions, f.app->head(), nullptr, {*model::Id::parse(a), "volume"}))
        removes.push_back(item.label);
    REQUIRE(removes.size() == 2);
    CHECK(removes[0] != removes[1]);
    CHECK(removes[0].ends_with(" · Mod 1 · rack 1"));
    CHECK(removes[1].ends_with(" · Mod 1 · rack 2"));
    // Renamed apart, the names alone tell them apart again.
    f.exec("rack.set", R"({"rack":")" + second + R"(","name":"Second"})");
    removes.clear();
    for (const auto& item :
         gui::modRemoveItems(*f.actions, f.app->head(), nullptr, {*model::Id::parse(a), "volume"}))
        removes.push_back(item.label);
    REQUIRE(removes.size() == 2);
    CHECK(removes[0].find("·") == std::string::npos);
    CHECK(removes[1].ends_with(" (Second)"));
}

TEST_CASE("mixer: a frozen print's route cannot be removed; refusals read in the GUI's words") {
    // The Remove row of a route in a frozen track's print is
    // greyed (the engine refuses it, track.frozen); a fader's route acts
    // after the print and stays removable. A refusal names no id.
    Fixture f;
    if (!f.ok) return;
    const auto keys = f.addTrack("channel", "Keys");
    const auto fx = f.addFx(keys, "Hickory");
    const std::string param = modulatableParam(f, fx);
    if (param.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    const std::string route = f.exec("modulate", R"({"target":{"fx":")" + fx + R"(","param":")" +
                                                     param + R"("},"source":"lfo"})")["modulation"]
                                  .asString();
    f.exec("modulate", R"({"target":{"track":")" + keys + R"(","param":"volume"},"source":"lfo"})");
    const model::EnvTarget fxTarget{*model::Id::parse(fx), param};
    const model::EnvTarget fader{*model::Id::parse(keys), "volume"};
    auto rows = [&](const model::EnvTarget& target) {
        return gui::modRemoveItems(*f.actions, f.app->head(), nullptr, target);
    };
    REQUIRE(rows(fxTarget).size() == 1);
    CHECK(rows(fxTarget).front().enabled);
    f.exec("item.add", R"({"track":")" + keys + R"(","bar":1,"notation":"voice v; 1: E4:w"})");
    f.exec("track.freeze", R"({"track":")" + keys + R"("})");
    REQUIRE(f.app->head().tracks.find(*model::Id::parse(keys))->freeze);
    auto frozenRows = rows(fxTarget);
    REQUIRE(frozenRows.size() == 1);
    CHECK_FALSE(frozenRows.front().enabled);
    // Run anyway (an agent's freeze after the menu opened): the refusal in
    // words, the route kept.
    f.errors.clear();
    frozenRows.front().run();
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors.back() == "Keys is frozen: unfreeze it to change its modulation");
    CHECK(f.app->head().modulations.find(*model::Id::parse(route)));
    // The fader's route is not in the print: its row stays, and removes it.
    auto faderRows = rows(fader);
    REQUIRE(faderRows.size() == 1);
    CHECK(faderRows.front().enabled);
    faderRows.front().run();
    CHECK(f.errors.size() == 1);
    CHECK(rows(fader).empty());
    // A row whose route went another way while the menu was open.
    f.exec("track.unfreeze", R"({"track":")" + keys + R"("})");
    auto stale = rows(fxTarget);
    REQUIRE(stale.size() == 1);
    REQUIRE(stale.front().enabled);
    f.exec("modulation.remove", R"({"modulation":")" + route + R"("})");
    stale.front().run();
    REQUIRE(f.errors.size() == 2);
    CHECK(f.errors.back() == "That modulation is already gone");
    for (const std::string& e : f.errors) CHECK(e.find("_") == std::string::npos);  // no ids
}

TEST_CASE("mixer: the status line says which automation another pan mode leaves unheard") {
    Fixture f;
    REQUIRE(f.ok);
    std::vector<std::string> said;
    f.notices.onSay = [&](const std::string& text) { said.push_back(text); };
    const std::string a = f.addTrack("channel", "Lead"), b = f.addTrack("channel", "Double");
    f.exec("group.add",
           R"({"name":"Voices","members":[")" + a + "\",\"" + b + R"("],"links":["pan"]})");
    for (const std::string& track : {a, b})
        f.exec("env.add",
               R"({"track":")" + track + R"(","param":"pan","points":[{"beat":0,"value":-20}]})");
    const auto mode = [&](const char* name) {
        said.clear();
        CHECK(
            f.commands->run("track.set", json::Value::object({{"track", a}, {"pan_mode", name}})));
        return said;
    };
    CHECK(mode("width").empty());
    CHECK(mode("dual") ==
          std::vector<std::string>{"The Pan automation of " + a +
                                   " is kept, but isn't heard in this pan mode. Nor is 1 more "
                                   "lane."});
    CHECK(mode("pan").empty());
}

TEST_CASE("mixer: the status line says which key a copied plug-in had to leave") {
    Fixture f;
    REQUIRE(f.ok);
    std::vector<std::string> said;
    f.notices.onSay = [&](const std::string& text) { said.push_back(text); };
    const std::string kick = f.addTrack("channel", "Kick"), bass = f.addTrack("channel", "Bass");
    const std::string duck = f.addFx(bass, "Hickory");
    model::Route key;
    key.from.track = *model::Id::parse(kick);
    key.to.fx = *model::Id::parse(duck);
    model::Id made;
    CHECK(f.commands->tryTransact("Key", [&]() -> Status {
        made = f.app->txn().create(key);
        return {};
    }));
    const auto copy = [&](const std::string& track) {
        said.clear();
        CHECK(f.commands->run("fx.copy", json::Value::object({{"fx", duck}, {"track", track}})));
        return said;
    };
    CHECK(copy(bass).empty());
    CHECK(copy(kick) ==
          std::vector<std::string>{"The key route " + made.str() +
                                   " was not copied with the plug-in: it comes from " + kick +
                                   ", the copy's own track."});
}
