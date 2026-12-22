// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The mixer and the history docked in the same window.
#include <doctest/doctest.h>
#include "midi_fixture.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <iterator>

#include "history_panel.h"
#include "midi_editor.h"
#include "mixer.h"
#include "supple/ui/widgets.h"

using namespace supple;
using Fixture = gui::test::MidiFixture;

TEST_CASE("mixer: grouped strips, a fader drag is one undo step, toggles, pan, Console 9, meters") {
    Fixture f;
    if (!f.ok) return;
    const std::string buss =
        f.exec("track.add", R"({"type":"buss","name":"Drums"})")["track"].asString();
    std::vector<gui::StripReading> readings;
    gui::MeterFeed feed([&] { return readings; });
    gui::Mixer mixer(*f.root, *f.actions, *f.dispatcher, *f.app, feed);
    // Swap the editor's dock for the mixer's in the fixture's window.
    auto* window = f.root->content();
    window->add(mixer.build());
    f.editor->close();
    mixer.setVisible(true);
    f.root->frame(false);
    const auto& strips = mixer.strips();
    REQUIRE(strips.size() == 3);
    CHECK(strips[0].type == "channel");  // channels, busses, masters
    const auto route =
        f.exec("route.add", R"({"from":")" + strips[0].track + R"(","to":")" + buss + R"("})")["id"]
            .asString();
    mixer.sync(f.now);
    auto* send = dynamic_cast<ui::Button*>(f.root->find("mixer.send." + route));
    REQUIRE(send);
    const auto originalSend = send->valueText();
    auto* originalFader = strips[0].fader;
    f.exec("route.set", R"({"route":")" + route + R"(","volume_db":-12})");
    mixer.sync(f.now);
    CHECK(send->valueText().find("-12.0") != std::string::npos);
    CHECK(strips[0].fader == originalFader);
    f.exec("history.undo", "{}");
    mixer.sync(f.now);
    CHECK(send->valueText() == originalSend);
    f.root->frame(false);
    // The masters stay pinned to the right edge; the others start at the left.
    const ui::Rect row = f.root->find("mixer.strips")->bounds();
    CHECK(static_cast<double>(strips[0].node->bounds().x) ==
          doctest::Approx(static_cast<double>(row.x)));
    CHECK(static_cast<double>(strips[2].node->bounds().right()) ==
          doctest::Approx(static_cast<double>(row.right() - 2)));
    CHECK(strips[2].node->bounds().x > strips[1].node->bounds().right() + 100);
    // "fx" on every strip: the plugin browser for an empty chain.
    auto* fxButton = f.root->find("mixer.fxadd." + strips[0].track);
    REQUIRE(fxButton);
    CHECK(fxButton->valueText() == "FX");
    // The track's colour is a bar across the strip's top, over the name.
    f.exec("track.set", R"({"track":")" + strips[0].track + R"(","color":"teal"})");
    mixer.sync(f.now);
    f.root->frame(false);
    auto* stripe = f.root->find("mixer.color." + strips[0].track);
    REQUIRE(stripe);
    CHECK(stripe->bounds().y == strips[0].node->bounds().y);
    CHECK(stripe->bounds().w >= strips[0].node->bounds().w - 1.5f);
    CHECK(stripe->bounds().bottom() <= f.root->find("mixer.name." + strips[0].track)->bounds().y);
    // A right-click on the strip opens the track menu.
    const ui::Rect fxNow = f.root->find("mixer.fxadd." + strips[0].track)->bounds();  // rebuilt
    ui::PointerEvent rc;
    rc.type = ui::PointerEvent::Type::Down;
    rc.button = 3;
    rc.pos = {fxNow.x + 4, fxNow.y + 4};
    f.root->pointer(rc);
    rc.type = ui::PointerEvent::Type::Up;
    f.root->pointer(rc);
    f.root->frame(false);
    CHECK(f.root->find("track.menu." + strips[0].track));
    f.root->key(SDLK_ESCAPE);
    CHECK(strips[1].track == buss);
    CHECK(strips[2].track == "tr_0");
    CHECK(strips[0].arm != nullptr);
    CHECK(strips[1].arm == nullptr);  // only channels arm
    const std::string keys = strips[0].track;
    auto track = [&](const std::string& id) {
        return f.app->head().tracks.find(*model::Id::parse(id));
    };

    // A fader drag: many moves, one undo step; a second drag is another.
    const auto s0 = f.steps();
    const ui::Rect fb = strips[0].fader->bounds();
    REQUIRE(fb.h > 60);
    const ui::Point cap{fb.x + fb.w / 2,
                        fb.bottom() - 8 - static_cast<float>(ui::faderPosition(0)) * (fb.h - 16)};
    f.pointer(ui::PointerEvent::Type::Down, cap);
    for (int i = 1; i <= 10; ++i)
        f.pointer(ui::PointerEvent::Type::Move, {cap.x, cap.y + static_cast<float>(i) * 3});
    f.pointer(ui::PointerEvent::Type::Up, {cap.x, cap.y + 30});
    mixer.sync(f.now);
    CHECK(track(keys)->volumeDb < -3);
    CHECK(f.steps() == s0 + 1);
    const double dragged = track(keys)->volumeDb;
    const ui::Point cap2{cap.x, cap.y + 30};
    f.pointer(ui::PointerEvent::Type::Down, cap2);
    for (int i = 1; i <= 5; ++i)
        f.pointer(ui::PointerEvent::Type::Move, {cap2.x, cap2.y + static_cast<float>(i) * 3});
    f.pointer(ui::PointerEvent::Type::Up, {cap2.x, cap2.y + 15});
    CHECK(f.steps() == s0 + 2);
    f.exec("history.undo", "{}");
    CHECK(track(keys)->volumeDb == doctest::Approx(dragged));  // only the second drag undone
    mixer.sync(f.now);
    // Double-click: unity, its own step.
    f.pointer(ui::PointerEvent::Type::Down, cap2, {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, cap2);
    CHECK(track(keys)->volumeDb == 0.0);
    // Toggles.
    REQUIRE(f.root->click("mixer.mute." + keys));
    CHECK(track(keys)->mute);
    REQUIRE(f.root->click("mixer.solo." + buss));
    CHECK(track(buss)->solo == model::Solo::On);
    REQUIRE(f.root->click("mixer.arm." + keys));
    CHECK(track(keys)->record.armed);
    CHECK(track(keys)->record.monitor == model::Monitor::On);  // the default
    REQUIRE(f.root->click("mixer.monitor." + keys));
    CHECK(track(keys)->record.monitor == model::Monitor::Auto);
    // Pan drag right.
    const ui::Rect pb = strips[0].pan->bounds();
    f.drag({pb.x + pb.w / 2, pb.y + 8}, {pb.right() - 2, pb.y + 8});
    CHECK(track(keys)->pan > 50);
    // The console stages are project menus (ADR-0106; test_mixer.cpp has the rest).
    REQUIRE(f.root->click("mixer.console.encode"));
    CHECK(f.root->find("mixer.console.encode.menu"));
    f.root->closePopups();
    // Changes from elsewhere reach the strips; a new track adds a strip.
    f.exec("track.set", R"({"track":")" + keys + R"(","volume_db":-12})");
    mixer.sync(f.now);
    CHECK(strips[0].fader->value() == doctest::Approx(-12.0));
    f.exec("track.add", R"({"name":"Bass"})");
    mixer.sync(f.now);
    CHECK(mixer.strips().size() == 4);
    // Meters: readings land on the strip's meter.
    readings = {{keys, {0.5f, 0.25f}, {0.3f, 0.1f}}};
    feed.poll();
    CHECK(mixer.strips()[0].meter->shownPeakDb(0) ==
          doctest::Approx(20 * std::log10(0.5)).epsilon(0.02));
    f.snapshot("mixer.png");
}

TEST_CASE("history: versions, jump back, redo, branches, the command log with agents attributed") {
    Fixture f;
    if (!f.ok) return;
    gui::HistoryPanel history(*f.root, *f.commands);
    f.editor->close();
    {  // the app's layout: a full-height column on the right
        auto frame = std::make_unique<ui::Node>("window");
        frame->layout.dir = ui::Layout::Dir::Row;
        frame->emplace<ui::Node>("arrange").layout.width = ui::SizeRule::fraction();
        frame->add(history.build()).layout.width = ui::SizeRule::fixed(360);
        f.root->setContent(std::move(frame));
    }
    history.setVisible(true);
    const cmd::Origin agent{cmd::Origin::Type::Agent, "panel", "model-x"};
    f.exec("track.add", R"({"name":"A"})");
    f.exec("track.add", R"({"name":"B"})");
    REQUIRE(f.dispatcher->execute({"track.add", json::parse(R"({"name":"C"})").value(), agent}));
    history.sync();
    f.root->frame(false);
    REQUIRE(history.versions().size() >= 4);
    CHECK(history.versions().front().origin.rfind("agent:", 0) == 0);  // the head, by the agent
    // The log: newest last, the agent's command attributed.
    REQUIRE(!history.entries().empty());
    CHECK(history.entries().back().origin == "agent:panel/model-x");
    CHECK(history.entries().back().command == "track.add");
    f.snapshot("history.png");
    // Jump back two versions, then redo one.
    const std::size_t tracks = f.app->head().tracks.size();
    REQUIRE(history.jumpTo(2));
    CHECK(f.app->head().tracks.size() == tracks - 2);
    REQUIRE(f.root->click("history.redo"));
    CHECK(f.app->head().tracks.size() == tracks - 1);
    // Branches: create, edit there, back to main.
    REQUIRE(history.createBranch("idea"));
    history.sync();
    CHECK(std::find(history.branches().begin(), history.branches().end(), "idea") !=
          history.branches().end());
    f.exec("track.add", R"({"name":"Idea"})");
    REQUIRE(history.switchBranch("main"));
    CHECK(f.app->head().tracks.size() == tracks - 1);
    history.sync();
    CHECK(history.entries().back().command == "branch.switch");
}
