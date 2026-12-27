// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The mixer's own gestures (docs/specs/gui-arrange.md#mixer): the fx button, a resizable chain
// section, plug-in reorder and copy by drag, strip reorder by drag; the
// reorder-index helper the TCP shares.
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "arrange/selection_edit.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "mixer/meter_feed.h"
#include "mixer/mixer.h"
#include "mixer_fixture.h"
#include "product_fixture.h"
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
#include "supple/views/control_names.h"
#include "supple/views/envelope_lane.h"
#include "ui_driver.h"

using namespace supple;
using gui::test::ids;
using gui::test::texts;
using namespace supple::gui::test::mixer;

TEST_CASE("mixer: a master stands apart; FX and + head the plug-in list") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto master = std::string("tr_0");
    f.refresh();
    const auto& sa = f.strip(a);
    const auto& sm = f.strip(master);
    // The master's raised surface differs even below the stripe.
    auto pixel = [&](const ui::Rect& r) {
        const gui::Image image = f.root->readBack();
        const float ratio = f.window->pixelRatio();
        const int x = static_cast<int>((r.x + 1) * ratio);
        const int y = static_cast<int>((r.y + 120) * ratio);
        const std::size_t at =
            (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) +
             static_cast<std::size_t>(x)) *
            4;
        return std::vector<std::uint8_t>(image.rgba.begin() + static_cast<std::ptrdiff_t>(at),
                                         image.rgba.begin() + static_cast<std::ptrdiff_t>(at) + 4);
    };
    CHECK(pixel(sm.node->bounds()) != pixel(sa.node->bounds()));
    CHECK(near(sm.node->bounds().w, sa.node->bounds().w));
    // The name has the strip's width; under it, small, "fx" at the left and
    // "+" at the right head the plug-in list.
    const ui::Rect strip = sa.node->bounds(), fx = sa.fx->bounds(), plus = sa.addFx->bounds();
    CHECK(sa.fx->valueText() == "FX");
    CHECK(sa.addFx->valueText() == "+");
    CHECK(fx.w <= 34);
    CHECK(near(fx.h, 20));
    CHECK(plus.right() >= strip.right() - 8);
    CHECK(fx.right() <= plus.x);
    CHECK(fx.x <= strip.x + 8);
    CHECK(fx.y >= sa.name->bounds().bottom() - 1);
    CHECK(fx.bottom() <= sa.chain->bounds().y);
    CHECK(sa.name->bounds().right() >= strip.right() - 8);
    // No plug-in count beside "fx", however long the chain.
    f.addFx(a, "Hickory");
    f.refresh();
    CHECK(f.strip(a).fx->valueText() == "FX");
}

TEST_CASE(
    "mixer: the chain section lists the whole chain, scrolled when it is longer than it fits") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    for (int i = 0; i < 12; ++i) f.addFx(a, "Hickory");
    f.refresh();
    ui::Node* list = f.strip(a).chain;
    // The default height fits five plug-ins whole.
    int whole = 0;
    for (const auto& c : list->children())
        if (c->id().rfind("mixer.fx.fx_", 0) == 0 &&
            c->bounds().bottom() <= list->bounds().bottom() + 0.5f)
            ++whole;
    CHECK(whole >= 5);
    CHECK(list->children().size() >= 13);  // twelve slots and the bar
    // The wheel scrolls the chain, not the strips.
    const float y0 = f.node("mixer.fx.fx_1")->bounds().y;
    ui::PointerEvent wheel;
    wheel.type = ui::PointerEvent::Type::Wheel;
    wheel.pos = f.centre(f.node("mixer.fx.fx_2"));
    wheel.wheelY = -2;
    f.root->pointer(wheel);
    f.root->frame(false);
    CHECK(f.node("mixer.fx.fx_1")->bounds().y < y0 - 10);
    // Slots that are scrolled out are not hit.
    CHECK(f.root->content()->hitTest({list->bounds().x + 5, list->bounds().y - 6}) !=
          f.node("mixer.fx.fx_1"));
}

TEST_CASE("mixer: a strip is one grid: routing, stereo, pan, the state row, then the fader") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    const auto bus = f.addTrack("buss", "Bus");
    const std::string master = "tr_0";
    f.exec("route.add", R"({"from":")" + b + R"(","to":")" + bus + R"("})");
    f.refresh();
    auto box = [&](const std::string& id) { return f.node(id)->bounds(); };
    // The rows under the plug-ins, top to bottom, a gap apart: routing (in
    // and out), stereo (polarity, pan, mono), the state row, the fader.
    CHECK_FALSE(f.node("mixer.sends." + a)->visible);
    const std::vector<ui::Rect> rows = {f.strip(a).chain->bounds(), box("mixer.io." + a),
                                        box("mixer.util." + a), box("mixer.state." + a),
                                        box("mixer.faderrow." + a)};
    for (std::size_t i = 1; i < rows.size(); ++i)
        CHECK_MESSAGE(near(rows[i].y - rows[i - 1].bottom(), 4), i);
    for (const auto& id : {a, b, bus, master}) {
        const auto meter = f.strip(id).meter->bounds();
        const auto scale = box("mixer.scale." + id);
        const float dividerBottom = box("mixer.faderrow." + id).y - 1;
        CHECK(near(meter.y - dividerBottom, 4));
        CHECK(near(box("mixer.values." + id).y - meter.bottom(), meter.y - dividerBottom));
        CHECK(near(scale.y, meter.y));
        CHECK(near(scale.bottom(), meter.bottom()));
    }
    // State buttons match a full track row. Routing controls keep their height.
    const float left = rows[1].x, right = rows[1].right();
    for (const char* id : {"mixer.input.", "mixer.out.", "mixer.polarity.", "mixer.mono."})
        CHECK_MESSAGE(near(box(id + a).h, 20), id);
    for (const char* id : {"mixer.mute.", "mixer.solo.", "mixer.arm.", "mixer.monitor."})
        CHECK_MESSAGE(near(box(id + a).h, 22), id);
    CHECK(near(box("mixer.mute." + bus).h, 22));
    CHECK(near(box("mixer.arm." + master).h, 22));
    CHECK(near(box("mixer.input." + a).x, left));
    CHECK(near(box("mixer.out." + a).right(), right));
    // Pan between the two utilities, including room to change its depth.
    CHECK(near(box("mixer.polarity." + a).x, left));
    CHECK(near(box("mixer.mono." + a).right(), right));
    CHECK(near(box("mixer.polarity." + a).w, box("mixer.mono." + a).w));
    // State: four equal cells in one order, arm, monitor, mute, solo.
    const std::vector<ui::Rect> cells = {box("mixer.arm." + a), box("mixer.monitor." + a),
                                         box("mixer.mute." + a), box("mixer.solo." + a)};
    CHECK(near(f.strip(a).node->bounds().w, 116));
    CHECK(near(cells.front().w, 24.5f));
    CHECK(near(cells.front().x, left));
    CHECK(near(cells.back().right(), right));
    for (std::size_t i = 1; i < cells.size(); ++i) {
        CHECK_MESSAGE(near(cells[i].w, cells[0].w), i);
        CHECK_MESSAGE(near(cells[i].x - cells[i - 1].right(), 2), i);
        CHECK_MESSAGE(near(cells[i].y, cells[0].y), i);
    }
    // Every cell takes a click anywhere inside it: its corner arms the track.
    {
        const bool was = f.strip(a).arm->on();
        f.click({cells[0].x + 1, cells[0].y + 1});
        f.refresh();
        CHECK(f.strip(a).arm->on() != was);
        f.click({cells[0].x + 1, cells[0].y + 1});
        f.refresh();
    }
    const auto pan = f.strip(a).pan->bounds();
    CHECK(pan.x > box("mixer.polarity." + a).right());
    CHECK(pan.right() < box("mixer.mono." + a).x);
    CHECK(near(pan.x + pan.w / 2, (left + right) / 2));
    CHECK(near(pan.h, rows[2].h));
    // A cell is a control's place. A buss has no arm, monitor or input and a
    // master no monitor or input: their cells stay empty, and mute and solo
    // are where they are on a channel.
    CHECK_FALSE(f.root->find("mixer.arm." + bus));
    CHECK_FALSE(f.root->find("mixer.monitor." + bus));
    CHECK_FALSE(f.root->find("mixer.input." + bus));
    CHECK_FALSE(f.root->find("mixer.monitor." + master));
    CHECK(near(box("mixer.out." + bus).w, right - left));
    for (const std::string& other : {bus, master}) {
        const float dx = f.strip(other).node->bounds().x - f.strip(a).node->bounds().x;
        CHECK(near(box("mixer.mute." + other).x - dx, cells[2].x));
        CHECK(near(box("mixer.solo." + other).x - dx, cells[3].x));
        CHECK(near(box("mixer.solo." + other).w, cells[3].w));
    }
    CHECK(near(box("mixer.arm." + master).x -
                   (f.strip(master).node->bounds().x - f.strip(a).node->bounds().x),
               cells[0].x));
    // Every type has the same rows, so every chain is as tall and every
    // fader lines up; a send takes one row out of its own strip's chain.
    CHECK(near(f.strip(bus).chain->bounds().h, f.strip(a).chain->bounds().h));
    CHECK(near(f.strip(master).chain->bounds().h, f.strip(a).chain->bounds().h));
    CHECK(near(f.strip(bus).fader->bounds().y, f.strip(a).fader->bounds().y));
    CHECK(f.node("mixer.sends." + b)->visible);
    CHECK(near(f.strip(a).chain->bounds().h - f.strip(b).chain->bounds().h, 18 + 4));
    // The type is a mark before the name, not a colour: none on a channel.
    CHECK_FALSE(f.root->find("mixer.type." + a));
    CHECK(f.node("mixer.type." + bus)->valueText() == "buss");
    CHECK(f.node("mixer.type." + master)->valueText() == "master");
    CHECK(f.node("mixer.type." + bus)->bounds().right() <= f.strip(bus).name->bounds().x);
    // The colour bar across the top is the track's own, the strip's width.
    CHECK(near(box("mixer.color." + a).y, f.strip(a).node->bounds().y));
    CHECK(box("mixer.color." + a).w >= f.strip(a).node->bounds().w - 1.5f);
}

// A strip's controls are called what the track's row calls them.
TEST_CASE("mixer: a strip's controls have the names the track panel gives its row's") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    auto over = [&](const std::string& id) {
        f.pointer(ui::PointerEvent::Type::Move, f.centre(f.node(id)));
        return f.root->hint();
    };
    namespace names = views::names;
    CHECK(over("mixer.mute." + a) == names::kMute);
    CHECK(over("mixer.solo." + a) == names::kSolo);
    CHECK(over("mixer.polarity." + a) == names::kPolarity);
    CHECK(over("mixer.mono." + a) == names::kMono);
    CHECK(over("mixer.pan." + a) == names::kPan);
    CHECK(over("mixer.fader." + a) == names::kVolume);
    CHECK(over("mixer.input." + a) == names::kInput);
    CHECK(over("mixer.out." + a) == names::kRouting);
    CHECK(over("mixer.fxadd." + a) == names::kChain);
    CHECK(over("mixer.addfx." + a) == names::kAddFx);
    CHECK(over("mixer.arm." + a).name == "Arm for recording");
    CHECK(over("mixer.monitor." + a).name.starts_with("Monitor the input: "));
    // A master's "out" picks a hardware output; it does not open the routing.
    CHECK(over("mixer.out.tr_0") == names::kHardwareOutput);
    // A strip's name, and the mixer's empty space, are called nothing.
    f.pointer(ui::PointerEvent::Type::Move, f.empty(a));
    CHECK(f.root->hint().empty());
}

TEST_CASE("mixer: a double-click on the strips' empty space adds a channel") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    const std::size_t before = f.app->head().tracks.size();
    auto doubleClick = [&](ui::Point at) {
        f.pointer(ui::PointerEvent::Type::Down, at);
        f.pointer(ui::PointerEvent::Type::Up, at);
        f.pointer(ui::PointerEvent::Type::Down, at, {.clicks = 2});
        f.pointer(ui::PointerEvent::Type::Up, at);
    };
    // On a strip, even its empty part: nothing.
    doubleClick(f.empty(a));
    CHECK(f.app->head().tracks.size() == before);
    // Between the last strip and the pinned masters: a channel.
    const ui::Rect strip = f.strip(a).node->bounds();
    doubleClick({strip.right() + 200, strip.y + strip.h / 2});
    CHECK(f.app->head().tracks.size() == before + 1);
    f.refresh();
    REQUIRE(f.mixer->strips().size() >= 3);
    const auto& added = f.track(f.mixer->strips()[1].track);
    CHECK(added.type == model::StripType::Channel);
    // A right-click there: channel, buss or master (the TCP's "+ track" menu).
    const ui::Point at{strip.right() + 200, strip.y + strip.h / 2};
    ui::PointerEvent right;
    right.type = ui::PointerEvent::Type::Down;
    right.pos = at;
    right.button = 3;
    f.root->pointer(right);
    right.type = ui::PointerEvent::Type::Up;
    f.root->pointer(right);
    f.root->frame(false);
    ui::Node* menu = f.node("mixer.addmenu");
    f.menuRow(menu, 2);
    CHECK(f.app->head().tracks.size() == before + 2);
    CHECK(f.app->head().project->masters.size() == 2);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: the header's Encode and Decode menus set the project's console summing") {
    Fixture f;
    if (!f.ok) return;
    f.refresh();
    auto* encode = dynamic_cast<ui::Dropdown*>(f.node("mixer.console.encode"));
    auto* decode = dynamic_cast<ui::Dropdown*>(f.node("mixer.console.decode"));
    REQUIRE(encode);
    REQUIRE(decode);
    CHECK(encode->label() == "Console 9");
    CHECK(decode->label() == "Console 9");
    const auto project = [&] { return *f.app->head().project; };
    // A click opens the eight algorithms, the current one checked; a row is
    // one project.set (one undo step) on that stage only.
    auto choose = [&](const std::string& id, const std::string& label) {
        REQUIRE(f.root->click(id));
        f.root->frame(false);
        ui::Node* menu = f.node(id + ".menu");
        const auto items = ui::menuItems(*menu);
        std::vector<std::string> labels;
        for (const auto& item : items) labels.push_back(item.label);
        CHECK(labels == std::vector<std::string>{"None", "Console 9", "Original", "Sin / Asin",
                                                 "Console 6", "Console 7", "BShifty",
                                                 "Console Zero"});
        auto* stage = dynamic_cast<ui::Dropdown*>(f.node(id));
        for (const auto& item : items) CHECK(item.checked == (item.label == stage->label()));
        const auto it = std::find_if(items.begin(), items.end(),
                                     [&](const auto& i) { return i.label == label; });
        REQUIRE(it != items.end());
        const std::size_t before = f.steps();
        auto run = it->run;  // as a click on the row: the menu closes first
        f.root->closePopup();
        run();
        f.refresh();
        CHECK(f.steps() == before + 1);
        CHECK_FALSE(f.root->find(id + ".menu"));
    };
    choose("mixer.console.encode", "Console 6");
    CHECK(project().consoleEncode == model::ConsoleAlgorithm::Console6);
    CHECK(project().consoleDecode == model::ConsoleAlgorithm::Console9);
    CHECK(encode->label() == "Console 6");
    CHECK(decode->label() == "Console 9");
    // A mismatched pair is allowed.
    choose("mixer.console.decode", "Console Zero");
    CHECK(project().consoleEncode == model::ConsoleAlgorithm::Console6);
    CHECK(project().consoleDecode == model::ConsoleAlgorithm::ConsoleZero);
    CHECK(decode->label() == "Console Zero");
    // None is the linear stage.
    choose("mixer.console.encode", "None");
    CHECK(project().consoleEncode == model::ConsoleAlgorithm::None);
    CHECK(encode->label() == "None");
    // Undo and redo reach both labels.
    f.exec("history.undo", "{}");
    f.refresh();
    CHECK(encode->label() == "Console 6");
    CHECK(decode->label() == "Console Zero");
    f.exec("history.undo", "{}");
    f.refresh();
    CHECK(encode->label() == "Console 6");
    CHECK(decode->label() == "Console 9");
    f.exec("history.redo", "{}");
    f.refresh();
    CHECK(decode->label() == "Console Zero");
    CHECK(project().consoleDecode == model::ConsoleAlgorithm::ConsoleZero);
    // The labels and menus sit inside the header, Close still at its right.
    const ui::Rect header = f.node("mixer.header")->bounds();
    const ui::Rect close = f.node("mixer.close")->bounds();
    for (const char* id : {"mixer.console.encode.label", "mixer.console.encode",
                           "mixer.console.decode.label", "mixer.console.decode"}) {
        CAPTURE(id);
        const ui::Rect b = f.node(id)->bounds();
        CHECK(b.y >= header.y);
        CHECK(b.bottom() <= header.bottom());
        CHECK(b.right() <= close.x);
    }
    CHECK(close.right() <= header.right());
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: strips select like the TCP's rows, and the menu deletes the selection") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    const auto c = f.addTrack("channel", "C");
    f.refresh();
    auto press = [&](const std::string& track, int button, unsigned mods) {
        ui::PointerEvent e;
        e.type = ui::PointerEvent::Type::Down;
        e.pos = f.empty(track);
        e.button = button;
        e.mods = mods;
        f.root->pointer(e);
        e.type = ui::PointerEvent::Type::Up;
        f.root->pointer(e);
        f.refresh();
    };
    using V = std::vector<std::string>;
    press(a, 1, 0);
    CHECK(texts(f.selection.tracks()) == V{a});
    press(c, 1, ui::kShift);  // a range, in strip order
    CHECK(texts(f.selection.tracks()) == V{a, b, c});
    press(b, 1, ui::kCtrl);  // toggled out
    CHECK(texts(f.selection.tracks()) == V{a, c});
    // Selected strips are highlighted.
    auto pixel = [&](const std::string& track) {
        f.root->damageAll();
        f.root->frame(false);
        const gui::Image image = f.root->readBack();
        const ui::Rect r = f.strip(track).node->bounds();
        const float ratio = static_cast<float>(image.width) / 1400.0f;
        const auto x = static_cast<std::size_t>((r.x + 2) * ratio);
        const auto y = static_cast<std::size_t>((r.y + r.h / 2) * ratio);
        const std::size_t at = (y * static_cast<std::size_t>(image.width) + x) * 4;
        return std::array<int, 3>{image.rgba[at], image.rgba[at + 1], image.rgba[at + 2]};
    };
    CHECK(pixel(a) == pixel(c));
    CHECK(pixel(a) != pixel(b));
    // A right-click on a selected strip keeps the selection; Delete removes it all.
    press(c, 3, 0);
    CHECK(texts(f.selection.tracks()) == V{a, c});
    ui::Node* menu = f.root->find("track.menu." + c);
    REQUIRE(menu);
    const auto before = f.steps();
    f.menuRow(menu, static_cast<int>(ui::menuItems(*menu).size()) - 1);  // Delete
    f.refresh();
    CHECK_FALSE(f.app->head().tracks.find(*model::Id::parse(a)));
    CHECK_FALSE(f.app->head().tracks.find(*model::Id::parse(c)));
    CHECK(f.app->head().tracks.find(*model::Id::parse(b)));
    CHECK(f.steps() == before + 1);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: Alt+click on a plug-in removes it, in one undo step") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto p1 = f.addFx(a, "Hickory");
    const auto p2 = f.addFx(a, "Hickory");
    f.refresh();
    const auto before = f.steps();
    ui::PointerEvent down;
    down.type = ui::PointerEvent::Type::Down;
    down.pos = f.centre(f.node("mixer.fx." + p1));
    down.button = 1;
    down.mods = ui::kAlt;
    f.root->pointer(down);
    ui::PointerEvent up = down;
    up.type = ui::PointerEvent::Type::Up;
    f.root->pointer(up);
    f.root->frame(false);
    CHECK(f.chain(a) == std::vector<std::string>{p2});
    CHECK(f.steps() == before + 1);
    f.refresh();
    CHECK(f.root->find("mixer.fx." + p1) == nullptr);
    f.exec("history.undo", "{}");
    CHECK(f.chain(a) == std::vector<std::string>{p1, p2});
}

TEST_CASE("mixer: dragging the top edge resizes only the chain section; double-click resets") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    ui::Node* panel = f.node("mixer");
    const float standard = panel->bounds().h;
    CHECK(near(standard, gui::Mixer::defaultHeight()));
    // About five plug-ins: the chain section is five rows tall.
    CHECK(near(f.strip(a).chain->bounds().h, 5 * 20 + 4 * 2));
    const ui::Rect fader = f.strip(a).fader->bounds();
    const float meter = f.strip(a).meter->bounds().h;
    const float chain = f.strip(a).chain->bounds().h;
    const float edge = f.node("mixer.grip")->bounds().y + 2;
    f.pointer(ui::PointerEvent::Type::Move, {700, edge});
    CHECK(f.root->cursor() == ui::Cursor::ResizeVertical);  // the panel's top edge is dragged
    f.drag({700, edge}, {700, edge - 120});
    CHECK(near(panel->bounds().h, standard + 120));
    CHECK(near(f.mixer->height(), standard + 120));
    CHECK(near(f.strip(a).chain->bounds().h, chain + 120));
    CHECK(near(f.strip(a).fader->bounds().h, fader.h));  // the rest stays
    CHECK(near(f.strip(a).meter->bounds().h, meter));
    // Down is shorter, to a floor of two plug-ins; up stops short of the arrange view.
    f.drag({700, f.node("mixer.grip")->bounds().y + 2}, {700, 899});
    CHECK(near(panel->bounds().h, gui::Mixer::defaultHeight() - 3 * 22));
    const float top = f.node("mixer.grip")->bounds().y + 2;
    f.drag({700, top}, {700, -500});
    CHECK(panel->bounds().h <= 900 - 120);
    CHECK(panel->bounds().h > standard + 120);
    // Double-click on the edge: the default again.
    const ui::Point grip = f.centre(f.node("mixer.grip"));
    f.pointer(ui::PointerEvent::Type::Down, grip);
    f.pointer(ui::PointerEvent::Type::Up, grip);
    f.pointer(ui::PointerEvent::Type::Down, grip, {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, grip);
    CHECK(near(panel->bounds().h, standard));
    CHECK(near(f.mixer->height(), standard));
    // The height is state the app saves and restores, within the window.
    f.mixer->setHeight(500);
    f.refresh();
    CHECK(near(panel->bounds().h, 500));
    f.mixer->setHeight(5000);
    f.refresh();
    CHECK(panel->bounds().h <= 900 - 120);
    f.mixer->setHeight(470);
    const json::Value saved = f.mixer->saveLayout();
    CHECK(near(static_cast<float>(saved.find("height")->asDouble()), 470));
    f.mixer->setHeight(500);
    f.mixer->loadLayout(saved);
    CHECK(near(f.mixer->height(), 470));
    f.mixer->setHeight(10);
    CHECK(f.mixer->height() >= gui::Mixer::defaultHeight() - 4 * 22);
}

TEST_CASE("mixer: a plug-in's right-click menu renames that instance") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto p1 = f.addFx(a, "Hickory");
    f.refresh();
    const ui::Point at = f.centre(f.node("mixer.fx." + p1));
    f.rightClick(at);
    CHECK_FALSE(f.root->find("track.menu." + a));  // its own menu, not the track's
    ui::Node* menu = f.node("mixer.fxmenu." + p1);
    f.menuRow(menu, 0);
    auto* field = dynamic_cast<ui::TextField*>(f.node("mixer.fxrename." + p1));
    REQUIRE(field);
    CHECK(field->text() == "Hickory");
    field->setText("Lead trim");
    f.root->key(SDLK_RETURN);
    f.refresh();
    CHECK(f.app->head().fx.find(*model::Id::parse(p1))->label == "Lead trim");
    CHECK(f.node("mixer.fx." + p1)->valueText() == "Lead trim");
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a disabled plug-in is marked on its strip, with Enable first in its menu") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto p1 = f.addFx(a, "Hickory");
    f.refresh();
    auto* slot = dynamic_cast<ui::Button*>(f.node("mixer.fx." + p1));
    auto* fxButton = dynamic_cast<ui::Button*>(f.node("mixer.fxadd." + a));
    REQUIRE(slot);
    REQUIRE(fxButton);
    CHECK(slot->valueText().find("(disabled)") == std::string::npos);
    CHECK(fxButton->textColor().empty());
    {
        // Nothing in the project changes, and the strip follows (an override is not in the model).
        const auto version = f.app->head().version;
        f.exec("plugin.override", R"({"plugin":"Hickory","mode":"disable"})");
        CHECK(f.app->head().version == version);
    }
    f.refresh();
    slot = dynamic_cast<ui::Button*>(f.node("mixer.fx." + p1));
    fxButton = dynamic_cast<ui::Button*>(f.node("mixer.fxadd." + a));
    REQUIRE(slot);
    CHECK(slot->valueText().ends_with(" (disabled)"));
    CHECK(fxButton->textColor() == "meter-hot");
    f.snapshot("mixer-disabled.png");
    // A click on it opens no editor: it says why instead.
    {
        const std::size_t shown = f.editors.size();
        const ui::Point click = f.centre(f.node("mixer.fx." + p1));
        f.click(click);
        CHECK(f.editors.size() == shown);
        REQUIRE_FALSE(f.errors.empty());
        CHECK(f.errors.back().find("not loaded") != std::string::npos);
        f.errors.clear();
    }
    // Enable comes first in the slot's menu.
    const ui::Point at = f.centre(f.node("mixer.fx." + p1));
    f.rightClick(at);
    ui::Node* menu = f.node("mixer.fxmenu." + p1);
    f.menuRow(menu, 0);
    REQUIRE(f.enables.size() == 1);
    CHECK(f.enables[0] == p1);
    // Loaded again: the marks go, and the menu has its three rows.
    f.exec("plugin.override", R"({"plugin":"Hickory","mode":"normal"})");
    f.refresh();
    CHECK(dynamic_cast<ui::Button*>(f.node("mixer.fx." + p1))->valueText().find("(disabled)") ==
          std::string::npos);
    CHECK(dynamic_cast<ui::Button*>(f.node("mixer.fxadd." + a))->textColor().empty());
}

namespace {

// The pixel at the middle of a slot's left edge, inside its outline: the bar's place.
std::array<int, 3> barPixel(Fixture& f, const std::string& slot) {
    f.root->damageAll();
    f.root->frame(false);
    const gui::Image image = f.root->readBack();
    const ui::Rect b = f.node(slot)->bounds();
    const int x = static_cast<int>(b.x) + 2, y = static_cast<int>(b.y + b.h / 2);
    const std::size_t at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) +
                            static_cast<std::size_t>(x)) *
                           4;
    return {image.rgba[at], image.rgba[at + 1], image.rgba[at + 2]};
}

}  // namespace

TEST_CASE(
    "mixer: a slot is disabled or failed in the same place and size, a bar inside its outline") {
    engine::FxFailures failures;
    Fixture f;
    if (!f.ok) return;
    f.mixer->attention().reports = failures;
    const auto a = f.addTrack("channel", "A");
    const auto p1 = f.addFx(a, "Hickory");
    const auto p2 = f.addFx(a, "Hickory");
    const auto p3 = f.addFx(a, "Hickory");
    f.exec("fx.set", R"({"fx":")" + p1 + R"(","bypass":true})");
    f.exec("fx.set", R"({"fx":")" + p2 + R"(","offline":true})");
    f.refresh();
    const ui::Theme& theme = f.root->theme();
    const ui::Rect before = f.node("mixer.fx." + p3)->bounds();
    const auto beforeX = static_cast<double>(before.x), beforeW = static_cast<double>(before.w),
               beforeH = static_cast<double>(before.h);
    CHECK(f.node("mixer.fx." + p1)->valueText().ends_with(" (bypassed)"));
    CHECK(f.node("mixer.fx." + p2)->valueText().ends_with(" (offline)"));
    CHECK_FALSE(is(barPixel(f, "mixer.fx." + p1), theme.color("meter-hot")));
    CHECK(f.node("mixer.fxadd." + a)->valueText() == "FX");
    CHECK(dynamic_cast<ui::Button*>(f.node("mixer.fxadd." + a))->textColor().empty());

    SUBCASE("disabled wins over bypassed and over offline; the bar is amber") {
        f.exec("plugin.override", R"({"plugin":"Hickory","mode":"disable"})");
        f.refresh();
        for (const auto& id : {p1, p2, p3}) {
            CHECK(f.node("mixer.fx." + id)->valueText().ends_with(" (disabled)"));
            CHECK(is(barPixel(f, "mixer.fx." + id), theme.color("meter-hot")));
        }
        // The slot keeps its place and its 20-unit height.
        CHECK(static_cast<double>(f.node("mixer.fx." + p3)->bounds().h) ==
              doctest::Approx(beforeH));
        CHECK(static_cast<double>(f.node("mixer.fx." + p3)->bounds().x) ==
              doctest::Approx(beforeX));
        CHECK(static_cast<double>(f.node("mixer.fx." + p3)->bounds().w) ==
              doctest::Approx(beforeW));
        CHECK(beforeH == doctest::Approx(20.0));
        f.snapshot("mixer-slot-states-disabled.png");
    }
    SUBCASE(
        "failed: the same slot, a red bar, \" (failed)\", and it wins over offline and bypassed") {
        failures[*model::Id::parse(p1)].reason = "the plugin produced non-finite audio output";
        failures.try_emplace(*model::Id::parse(p2));
        f.refresh();
        CHECK(f.node("mixer.fx." + p1)->valueText().ends_with(" (failed)"));
        CHECK(f.node("mixer.fx." + p2)->valueText().ends_with(" (failed)"));
        CHECK(is(barPixel(f, "mixer.fx." + p1), theme.color("meter-clip")));
        CHECK_FALSE(f.node("mixer.fx." + p3)->valueText().ends_with(" (failed)"));
        CHECK(static_cast<double>(f.node("mixer.fx." + p3)->bounds().h) ==
              doctest::Approx(beforeH));
        // "fx" is in the warning colour while the chain holds one: failed counts as disabled does.
        CHECK(dynamic_cast<ui::Button*>(f.node("mixer.fxadd." + a))->textColor() == "meter-hot");
        // A click opens no editor, and says why.
        const std::size_t shown = f.editors.size();
        const ui::Point click = f.centre(f.node("mixer.fx." + p1));
        f.click(click);
        CHECK(f.editors.size() == shown);
        REQUIRE_FALSE(f.errors.empty());
        CHECK(f.errors.back().find("non-finite audio output") != std::string::npos);
        CHECK(f.errors.back().ends_with("Restart it in the FX window."));
        // Older or incomplete status can have an id without a reason.
        f.click(f.centre(f.node("mixer.fx." + p2)));
        CHECK(f.editors.size() == shown);
        REQUIRE(f.errors.size() == 2);
        CHECK(f.errors.back().ends_with(" failed. Restart it in the FX window."));
        f.errors.clear();
        f.snapshot("mixer-slot-states-failed.png");
        // Restarted (no longer failed): the marks go.
        failures.clear();
        f.refresh();
        CHECK(f.node("mixer.fx." + p1)->valueText().ends_with(" (bypassed)"));
        CHECK(dynamic_cast<ui::Button*>(f.node("mixer.fxadd." + a))->textColor().empty());
    }
    SUBCASE("all the states in one strip, for the picture") {
        // Another plug-in for the ones that are not disabled: an override is per plug-in.
        std::string other;
        const auto listed = f.exec("plugin.list", "{}");
        for (const auto& p : listed.find("plugins")->asArray())
            if (other.empty() && p.find("name")->asString() != "Hickory")
                other = p.find("id")->asString();
        if (other.empty()) return;  // a partial build has one plug-in only
        const auto q1 =
            f.exec("fx.add", R"({"track":")" + a + R"(","plugin":")" + other + R"("})")["fx"]
                .asString();
        const auto q2 =
            f.exec("fx.add", R"({"track":")" + a + R"(","plugin":")" + other + R"("})")["fx"]
                .asString();
        f.exec("fx.set", R"({"fx":")" + q1 + R"(","bypass":true})");
        failures.try_emplace(*model::Id::parse(q2));
        f.exec("plugin.override", R"({"plugin":"Hickory","mode":"disable"})");
        f.refresh();
        CHECK(f.node("mixer.fx." + q1)->valueText().ends_with(" (bypassed)"));
        CHECK(f.node("mixer.fx." + q2)->valueText().ends_with(" (failed)"));
        CHECK(f.node("mixer.fx." + p1)->valueText().ends_with(" (disabled)"));
        f.snapshot("mixer-slot-states.png");
    }
    SUBCASE("a disabled plug-in that is also listed failed reads as disabled") {
        f.exec("plugin.override", R"({"plugin":"Hickory","mode":"disable"})");
        failures.try_emplace(*model::Id::parse(p1));
        f.refresh();
        CHECK(f.node("mixer.fx." + p1)->valueText().ends_with(" (disabled)"));
        CHECK(is(barPixel(f, "mixer.fx." + p1), theme.color("meter-hot")));
    }
}

TEST_CASE("mixer: a plug-in's right-click menu duplicates it after itself or deletes it") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto p1 = f.addFx(a, "Hickory");
    const auto p2 = f.addFx(a, "Hickory");
    f.exec("fx.set", R"({"fx":")" + p1 + R"(","label":"First"})");
    f.refresh();
    // The commands are Rename…, Duplicate and Delete.
    auto choose = [&](const std::string& fx, int row) {
        const ui::Point at = f.centre(f.node("mixer.fx." + fx));
        f.rightClick(at);
        ui::Node* menu = f.node("mixer.fxmenu." + fx);
        f.menuRow(menu, row);
        f.refresh();
    };
    const auto before = f.steps();
    choose(p1, 1);
    REQUIRE(f.chain(a).size() == 3);
    const auto copy = f.chain(a)[1];
    CHECK(f.chain(a) == std::vector<std::string>{p1, copy, p2});
    CHECK(f.app->head().fx.find(*model::Id::parse(copy))->label == "First");
    CHECK(f.steps() == before + 1);
    choose(p1, 2);
    CHECK(f.chain(a) == std::vector<std::string>{copy, p2});
    CHECK(f.steps() == before + 2);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: the track menu duplicates the selected strips, and selects the copies") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    const auto c = f.addTrack("channel", "C");
    f.addFx(a, "Hickory");
    f.refresh();
    f.selection.selectTracks(ids({a, c}));
    f.refresh();
    const ui::Point at = f.empty(c);
    f.rightClick(at);
    ui::Node* menu = f.node("track.menu." + c);
    const auto before = f.steps();
    f.menuRow(menu, static_cast<int>(ui::menuItems(*menu).size()) - 2);  // Duplicate
    f.refresh();
    const auto kids = f.children("tr_0");
    REQUIRE(kids.size() == 5);  // each copy right after its original
    CHECK(kids[0] == a);
    CHECK(kids[2] == b);
    CHECK(kids[3] == c);
    CHECK(f.track(kids[1]).name == "A");
    CHECK(f.chain(kids[1]).size() == 1);
    CHECK(f.track(kids[4]).name == "C");
    CHECK(texts(f.selection.tracks()) == std::vector<std::string>{kids[1], kids[4]});
    CHECK(f.steps() == before + 1);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a selected strip's controls act on every selected track, one undo step each") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    const auto bus = f.addTrack("buss", "Bus");
    const auto c = f.addTrack("channel", "C");
    f.exec("track.set", R"({"track":")" + b + R"(","volume_db":-6,"pan":-20})");
    f.selection.selectTracks(ids({a, b, bus}));
    f.refresh();
    auto steps = [&] { return f.steps(); };
    // Mute: all three, one step.
    auto s0 = steps();
    REQUIRE(f.root->click("mixer.mute." + a));
    CHECK(f.track(a).mute);
    CHECK(f.track(b).mute);
    CHECK(f.track(bus).mute);
    CHECK_FALSE(f.track(c).mute);
    CHECK(steps() == s0 + 1);
    f.refresh();
    // Arm and monitoring: the channels only (a buss records nothing).
    REQUIRE(f.root->click("mixer.arm." + b));
    CHECK(f.track(a).record.armed);
    CHECK(f.track(b).record.armed);
    CHECK_FALSE(f.track(c).record.armed);
    f.refresh();
    REQUIRE(f.root->click("mixer.monitor." + a));  // on (the default) -> auto
    CHECK(f.track(a).record.monitor == model::Monitor::Auto);
    CHECK(f.track(b).record.monitor == model::Monitor::Auto);
    CHECK(f.track(bus).record.monitor == model::Monitor::Off);
    CHECK(f.track(c).record.monitor == model::Monitor::On);
    f.refresh();
    // A fader drag moves each selected strip by the same amount; one step.
    s0 = steps();
    const ui::Rect fb = f.strip(a).fader->bounds();
    const ui::Point cap{fb.x + fb.w / 2,
                        fb.bottom() - 8 - static_cast<float>(ui::faderPosition(0)) * (fb.h - 16)};
    f.drag(cap, {cap.x, cap.y + 30});
    const double moved = f.track(a).volumeDb;
    CHECK(moved < -1);
    CHECK(f.track(b).volumeDb == doctest::Approx(-6 + moved));
    CHECK(f.track(bus).volumeDb == doctest::Approx(moved));
    CHECK(f.track(c).volumeDb == 0.0);
    CHECK(steps() == s0 + 1);
    f.refresh();
    // Pan the same way: relative, clamped.
    const ui::Rect pb = f.strip(a).pan->bounds();
    f.drag({pb.x + pb.w / 2, pb.y + 8}, {pb.right() - 2, pb.y + 8});
    CHECK(f.track(a).pan > 50);
    CHECK(f.track(b).pan == doctest::Approx(std::clamp(-20 + f.track(a).pan, -100.0, 100.0)));
    f.refresh();
    // A strip outside the selection acts alone.
    REQUIRE(f.root->click("mixer.solo." + c));
    CHECK(f.track(c).solo == model::Solo::On);
    CHECK(f.track(a).solo == model::Solo::Off);
    f.refresh();
    // Polarity and mono (docs/specs/session-model.md) spread like mute, busses
    // included.
    s0 = steps();
    REQUIRE(f.root->click("mixer.polarity." + bus));
    CHECK(f.track(a).phaseInvert);
    CHECK(f.track(b).phaseInvert);
    CHECK(f.track(bus).phaseInvert);
    CHECK_FALSE(f.track(c).phaseInvert);
    CHECK(steps() == s0 + 1);
    f.refresh();
    CHECK(f.strip(b).polarity->on());
    REQUIRE(f.root->click("mixer.mono." + c));
    CHECK(f.track(c).mono);
    CHECK_FALSE(f.track(a).mono);
    f.refresh();
    REQUIRE(f.root->click("mixer.mono.tr_0"));  // the master's: a mono check of the mix
    CHECK(f.track("tr_0").mono);
    f.refresh();
    CHECK(f.strip("tr_0").mono->on());
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a double-click on a name renames it in place; a click elsewhere keeps it") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    const ui::Point name = f.centre(f.node("mixer.name." + a));
    f.click(name);
    f.pointer(ui::PointerEvent::Type::Down, name, {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, name);
    auto* field = dynamic_cast<ui::TextField*>(f.root->find("mixer.rename." + a));
    REQUIRE(field);
    CHECK(field->visible);
    CHECK(f.root->focused() == field);
    f.root->text("Lead");  // replaces the selected name
    // A click on empty space elsewhere ends the edit and keeps it.
    const ui::Rect strips = f.node("mixer.strips")->bounds();
    f.click({strips.right() - 300, strips.y + 40});
    CHECK(f.track(a).name == "Lead");
    CHECK(f.root->focused() == nullptr);  // Space is play/stop again
    f.refresh();
    CHECK(f.strip(a).name->text() == "Lead");
    // Escape drops an edit.
    const ui::Point again = f.centre(f.node("mixer.name." + a));
    f.pointer(ui::PointerEvent::Type::Down, again, {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, again);
    f.root->text("Nope");
    f.root->key(SDLK_ESCAPE);
    CHECK(f.track(a).name == "Lead");
}

TEST_CASE("mixer: \"out\" opens the routing matrix; a drag onto a buss makes one send") {
    Fixture f;
    if (!f.ok) return;
    int routing = 0;
    f.actions->addUi("ui.routing", "View: routing matrix", [&] { ++routing; });
    const auto a = f.addTrack("channel", "A");
    const auto bus = f.addTrack("buss", "Bus");
    f.refresh();
    REQUIRE(f.root->click("mixer.out." + a));
    CHECK(routing == 1);
    const auto before = f.steps();
    f.hold(f.centre(f.node("mixer.out." + a)), f.centre(f.node("mixer.faderrow." + bus)));
    CHECK(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Send);
    CHECK(f.mixer->drag().target == bus);
    // A wire from "out" (as in the TCP), no label chip.
    CHECK(f.mixer->drag().label.empty());
    CHECK(f.mixer->drag().source.contains(f.centre(f.node("mixer.out." + a))));
    f.snapshot("mixer-send-wire.png");
    f.pointer(ui::PointerEvent::Type::Up, f.centre(f.node("mixer.faderrow." + bus)));
    CHECK(routing == 1);  // a drag is not a click
    CHECK(f.steps() == before + 1);
    bool sent = false;
    for (const auto& e : f.app->head().routes)
        sent = sent || (e.value->from.track && e.value->from.track->str() == a &&
                        e.value->to.track && e.value->to.track->str() == bus);
    CHECK(sent);
    // A second drag onto a strip it already feeds marks nothing and adds
    // nothing: the buss refuses it. Over its own strip nothing refuses it.
    f.pointer(ui::PointerEvent::Type::Down, f.centre(f.node("mixer.out." + a)));
    f.pointer(ui::PointerEvent::Type::Move, f.centre(f.node("mixer.faderrow." + a)));
    CHECK(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Send);
    CHECK(f.mixer->drag().home);
    CHECK(f.root->cursor() == ui::Cursor::Move);
    f.pointer(ui::PointerEvent::Type::Move, f.centre(f.node("mixer.faderrow." + bus)));
    CHECK(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Send);
    CHECK(f.mixer->drag().drop == gui::Mixer::DragView::Drop::None);
    CHECK_FALSE(f.mixer->drag().home);
    CHECK(f.root->cursor() == ui::Cursor::NotAllowed);
    f.pointer(ui::PointerEvent::Type::Up, f.centre(f.node("mixer.faderrow." + bus)));
    CHECK(f.steps() == before + 1);
    CHECK(f.app->head().routes.size() == 1);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: sends scroll past two; a click opens the matrix, Delete or Alt+click removes") {
    Fixture f;
    if (!f.ok) return;
    int routing = 0;
    f.actions->addUi("ui.routing", "View: routing matrix", [&] { ++routing; });
    const auto a = f.addTrack("channel", "A");
    std::vector<std::string> sends;
    for (const char* name : {"B1", "B2", "B3"}) {
        const auto bus = f.addTrack("buss", name);
        sends.push_back(
            f.exec("route.add", R"({"from":")" + a + R"(","to":")" + bus + R"("})")["id"]
                .asString());
    }
    f.refresh();
    // Two rows in view and a bar; the wheel brings the third in.
    ui::Node* list = f.node("mixer.sends." + a);
    CHECK(near(list->bounds().h, 36));
    CHECK(f.node("mixer.sends." + a + ".bar")->visible);
    CHECK(f.node("mixer.send." + sends[2])->bounds().y >= list->bounds().bottom() - 0.5f);
    f.pointer(ui::PointerEvent::Type::Move, f.centre(f.node("mixer.send." + sends[1])));
    f.snapshot("mixer-sends.png");  // the second brightened under the pointer
    ui::PointerEvent wheel;
    wheel.type = ui::PointerEvent::Type::Wheel;
    wheel.pos = f.centre(list);
    wheel.wheelY = -1;
    f.root->pointer(wheel);
    f.root->frame(false);
    CHECK(near(f.node("mixer.send." + sends[2])->bounds().bottom(), list->bounds().bottom()));
    // A level edit and undo update the row in place, preserving its scroll.
    const auto row = "mixer.send." + sends[2];
    const auto original = f.node(row)->valueText();
    f.exec("route.set", R"({"route":")" + sends[2] + R"(","volume_db":-9})");
    f.refresh();
    CHECK(f.node(row)->valueText().ends_with(" -9.0"));
    f.exec("history.undo", "{}");
    f.refresh();
    CHECK(f.node(row)->valueText() == original);
    CHECK(near(f.node(row)->bounds().bottom(), f.node("mixer.sends." + a)->bounds().bottom()));
    // A click opens the routing matrix.
    REQUIRE(f.root->click("mixer.send." + sends[2]));
    CHECK(routing == 1);
    // Its right-click menu has one item, Delete.
    const auto before = f.steps();
    const ui::Point at = f.centre(f.node("mixer.send." + sends[2]));
    f.rightClick(at);
    ui::Node* menu = f.node("mixer.sendmenu." + sends[2]);
    f.menuRow(menu, 0);
    f.refresh();
    CHECK_FALSE(f.app->head().routes.find(*model::Id::parse(sends[2])));
    CHECK(f.steps() == before + 1);
    // Two left: no bar. Alt+click removes one.
    CHECK_FALSE(f.node("mixer.sends." + a + ".bar")->visible);
    const ui::Point first = f.centre(f.node("mixer.send." + sends[0]));
    f.click(first, {.mods = ui::kAlt});
    f.refresh();
    CHECK_FALSE(f.app->head().routes.find(*model::Id::parse(sends[0])));
    CHECK(f.steps() == before + 2);
    CHECK(routing == 1);  // neither opened the matrix
    f.exec("history.undo", "{}");
    CHECK(f.app->head().routes.find(*model::Id::parse(sends[0])));
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: the chain's empty part takes a double-click (plugin browser); input picks") {
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> added;
    f.actions->addUi("ui.fx.add", "FX: add plugin…", "track", [&](const json::Value& v) -> Status {
        added.push_back(v.isString() ? v.asString() : v.find("track")->asString());
        return {};
    });
    std::vector<model::Id> picked, outputs;
    f.mixer->pickInput = [&](const model::Id& track, const ui::Rect&) { picked.push_back(track); };
    f.mixer->pickOutput = [&](const model::Id& track, const ui::Rect&) {
        outputs.push_back(track);
    };
    f.mixer->outputText = [](const model::Id&) { return std::string("out 1/2"); };
    f.mixer->inputText = [](const model::Id&) { return std::string("AUX0"); };
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    const auto strips = f.mixer->strips().size();
    const ui::Point chain = f.centre(f.strip(a).chain);
    f.click(chain);
    f.pointer(ui::PointerEvent::Type::Down, chain, {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, chain);
    CHECK(added == std::vector<std::string>{a});
    f.refresh();
    CHECK(f.mixer->strips().size() == strips);  // not a new channel
    REQUIRE(f.strip(a).input);
    CHECK(f.strip(a).input->valueText() == "AUX0");
    REQUIRE(f.root->click("mixer.input." + a));
    REQUIRE(picked.size() == 1);
    CHECK(picked[0].str() == a);
    // A master's out button: its hardware outputs, not a send.
    REQUIRE(f.strip(model::kMaster.str()).out);
    CHECK(f.strip(model::kMaster.str()).out->valueText() == "out 1/2");
    REQUIRE(f.root->click("mixer.out.tr_0"));
    REQUIRE(outputs.size() == 1);
    CHECK(outputs[0] == model::kMaster);
}

TEST_CASE("mixer: the strips match their golden picture") {
    Fixture f;
    if (!f.ok) return;
    // One strip of each kind and each state a strip can be at rest in: a
    // send, a mute, a solo, an armed input, a moved fader and pan, an empty
    // chain. No plug-in (the stock ones are not in every build) and no level.
    const auto drums = f.addTrack("channel", "Drums");
    const auto bass = f.addTrack("channel", "Bass");
    const auto vocal = f.addTrack("channel", "Lead vocal");
    const auto band = f.addTrack("buss", "Band");
    f.exec("route.add", R"({"from":")" + drums + R"(","to":")" + band + R"("})");
    f.exec("track.set", R"({"track":")" + drums + R"(","volume_db":-6,"pan":-20})");
    f.exec("track.set", R"({"track":")" + bass + R"(","mute":true})");
    f.exec("track.set", R"({"track":")" + vocal + R"(","solo":"on"})");
    f.exec("track.set", R"({"track":")" + vocal + R"(","armed":true})");
    f.selection.selectTracks(ids({bass}));
    f.refresh();
    CHECK(f.mixer->strips().size() == 5);
    f.snapshot("mixer-strips.png");
    f.golden("mixer-strips.png");
}

TEST_CASE("mixer: meters at rising levels, for the picture: green, yellow, orange, red") {
    Fixture f;
    if (!f.ok) return;
    // Six channels at -30, -18, -12, -6, -2 and +1 dB peak (the RMS 6 dB
    // under): the bars show where on the scale each colour begins.
    const float levels[] = {-30, -18, -12, -6, -2, 1};
    std::vector<std::string> tracks;
    for (const float level : levels) {
        char name[16];
        std::snprintf(name, sizeof name, "%+.0f dB", static_cast<double>(level));
        tracks.push_back(f.addTrack("channel", name));
    }
    f.refresh();
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const float peak = std::pow(10.0f, levels[i] / 20), rms = peak / 2;
        const float p[2] = {peak, peak * 0.7f}, r[2] = {rms, rms * 0.7f};
        f.strip(tracks[i]).meter->push(p, r);
    }
    f.root->frame(false);
    f.snapshot("mixer-levels.png");
    CHECK(f.strip(tracks.back()).meter->clipped());
    CHECK_FALSE(f.strip(tracks.front()).meter->clipped());
    // The scale has five marks, and the meter draws the same.
    CHECK(f.strip(tracks[0]).meter->marks() == std::vector<float>{0, -12, -24, -36, -48});
}

TEST_CASE("mixer: a strip shows its meter's highest peak under it; a click clears it") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    f.refresh();
    REQUIRE(f.strip(a).meter);
    REQUIRE(f.strip(a).peak);
    REQUIRE(f.node("mixer.scale." + a));
    CHECK(f.strip(a).peak->valueText().empty());  // nothing heard yet
    const float half[2] = {0.5f, 0.25f}, quiet[2] = {0.1f, 0.1f}, rms[2] = {0.1f, 0.1f};
    f.strip(a).meter->push(half, rms);
    CHECK(f.strip(a).peak->valueText() == "-6.0");
    f.strip(a).meter->push(quiet, rms);
    CHECK(f.strip(a).peak->valueText() == "-6.0");  // the highest, not the last
    const float over[2] = {0.5f, 1.2f};
    f.strip(a).meter->push(over, rms);
    CHECK(f.strip(a).peak->valueText() == "+1.6");
    f.root->frame(false);
    f.snapshot("mixer-peak.png");
    // The value under the fader is beside it, as before.
    CHECK(f.strip(a).value->valueText() == "+0.0");
    CHECK(f.strip(a).value->bounds().right() <= f.strip(a).peak->bounds().x + 0.5f);
    const ui::Point at = f.centre(f.strip(a).peak);
    f.click(at);
    CHECK(f.strip(a).peak->valueText().empty());
    CHECK_FALSE(f.strip(a).meter->clipped());
}

TEST_CASE("mixer: an empty chain is bare and a double-click adds; bypassed and offline say so") {
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> added;
    f.actions->addUi("ui.fx.add", "FX: add plugin…", "track", [&](const json::Value& v) -> Status {
        added.push_back(v.isString() ? v.asString() : v.find("track")->asString());
        return {};
    });
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    const auto p1 = f.addFx(b, "Hickory");
    const auto p2 = f.addFx(b, "Hickory");
    const auto p3 = f.addFx(b, "Hickory");
    f.exec("fx.set", R"({"fx":")" + p2 + R"(","bypass":true})");
    f.exec("fx.set", R"({"fx":")" + p3 + R"(","offline":true})");
    f.refresh();
    // An empty chain shows no text. One click on it, at its top as anywhere,
    // does nothing; a double-click adds a plug-in, as the strip's "+" does.
    const ui::Rect chain = f.strip(a).chain->bounds();
    for (const float y : {9.0f, 40.0f}) {
        const ui::Point at{chain.x + chain.w / 2, chain.y + y};
        const std::size_t before = added.size();
        f.click(at);
        CHECK(added.size() == before);
        f.pointer(ui::PointerEvent::Type::Down, at, {.clicks = 2});
        f.pointer(ui::PointerEvent::Type::Up, at);
        CHECK(added.size() == before + 1);
    }
    CHECK(added == std::vector<std::string>{a, a});
    // A plug-in's name is its own; its state is told apart from it.
    const std::string name = f.node("mixer.fx." + p1)->valueText();
    CHECK(name.find('~') == std::string::npos);
    CHECK(name.find('(') == std::string::npos);
    CHECK(f.node("mixer.fx." + p2)->valueText() == name + " (bypassed)");
    CHECK(f.node("mixer.fx." + p3)->valueText() == name + " (offline)");
    f.exec("fx.set", R"({"fx":")" + p2 + R"(","bypass":false})");
    f.refresh();
    CHECK(f.node("mixer.fx." + p2)->valueText() == name);
    f.snapshot("mixer-chain-states.png");
}

TEST_CASE("mixer: a plug-in's slot shows the bypass that a curve plays at the playhead") {
    Fixture f;
    if (!f.ok) return;
    const auto track = f.addTrack("channel", "Drawn");
    const auto fx = f.addFx(track, "Hickory");
    f.exec("fx.set", R"({"fx":")" + fx + R"(","bypass":true})");
    f.exec("env.add",
           R"({"fx":")" + fx +
               R"(","param":"host.bypass","points":[{"beat":0,"value":0,"shape":"square"},)"
               R"({"beat":4,"value":1,"shape":"square"}]})");
    const auto bypassed = [&](double beat) {
        f.exec("transport.seek", R"({"beat":)" + std::to_string(beat) + "}");
        f.refresh();
        return f.node("mixer.fx." + fx)->valueText().ends_with(" (bypassed)");
    };
    CHECK_FALSE(bypassed(1));
    CHECK(bypassed(5));
    CHECK_FALSE(bypassed(2));
}

TEST_CASE("audit3: hiding a mixer ends its captured fader gesture") {
    Fixture f;
    REQUIRE(f.ok);
    auto t = f.addTrack("channel", "hidden drag");
    f.refresh();
    auto p = f.centre(f.node("mixer.fader." + t));
    auto before = f.track(t).volumeDb;
    auto steps = f.steps();
    f.pointer(ui::PointerEvent::Type::Down, p);
    f.pointer(ui::PointerEvent::Type::Move, {p.x, p.y - 10});
    REQUIRE(f.track(t).volumeDb != before);
    before = f.track(t).volumeDb;
    f.mixer->setVisible(false);
    CHECK_FALSE(dynamic_cast<ui::Fader*>(f.node("mixer.fader." + t))->dragging());
    f.pointer(ui::PointerEvent::Type::Move, {p.x, p.y - 30});
    CHECK(f.track(t).volumeDb == before);
    f.pointer(ui::PointerEvent::Type::Up, {p.x, p.y - 30});
    CHECK(f.steps() == steps + 1);
    f.mixer->setVisible(true);
    f.refresh();
    f.pointer(ui::PointerEvent::Type::Move, {p.x, p.y - 40});
    CHECK(f.track(t).volumeDb == before);
}

TEST_CASE("mixer: a replacement project with the same ids and versions is read again") {
    Fixture f;
    REQUIRE(f.ok);
    const auto addVca = [&] {
        f.exec("group.add", R"({"name":"Mix","members":["tr_1"]})");
        f.exec("vca.add", R"({"group":"gr_1"})");
    };
    auto track = f.addTrack("channel", "old");
    addVca();
    f.exec("track.set", R"({"track":")" + track + R"(","volume_db":-6})");
    REQUIRE(f.app->save(f.dir / "old.json"));
    REQUIRE(f.app->newProject({}));
    REQUIRE(f.addTrack("channel", "new") == track);
    addVca();
    f.exec("track.set", R"({"track":")" + track + R"(","volume_db":-20})");
    REQUIRE(f.app->save(f.dir / "new.json"));
    REQUIRE(f.app->open(f.dir / "old.json"));
    f.refresh();
    auto version = f.app->head().version;
    const auto name = f.centre(f.node("mixer.name." + track));
    f.pointer(ui::PointerEvent::Type::Down, name, {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, name);
    f.root->text("old pending rename");
    REQUIRE(f.app->open(f.dir / "new.json"));
    REQUIRE(f.app->head().version == version);
    REQUIRE(f.root->click("mixer.vca.mute.gr_1"));
    CHECK_FALSE(f.app->head().groups.find({model::Kind::Group, 1})->vca->mute);
    f.mixer->setVisible(false);
    CHECK(f.track(track).name == "new");
    f.mixer->setVisible(true);
    f.refresh();
    auto* fader = dynamic_cast<ui::Fader*>(f.node("mixer.fader." + track));
    REQUIRE(fader);
    CHECK(fader->value() == -20);
}

TEST_CASE("mixer: a value reset preserves offsets in each selected group") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A"), b = f.addTrack("channel", "B"),
               c = f.addTrack("channel", "C"), d = f.addTrack("channel", "D");
    f.exec("track.set", R"({"track":"tr_1","volume_db":-6})");
    f.exec("track.set", R"({"track":"tr_2","volume_db":-9})");
    f.exec("track.set", R"({"track":"tr_3","volume_db":-12})");
    f.exec("track.set", R"({"track":"tr_4","volume_db":-15})");
    f.exec("group.add", R"({"name":"AB","members":["tr_1","tr_2"]})");
    f.exec("group.add", R"({"name":"CD","members":["tr_3","tr_4"]})");
    f.selection.selectTracks(ids({c, a}));
    f.refresh();
    const auto before = f.steps();
    f.strip(a).fader->onChange(0, ui::Gesture::Set);
    CHECK(f.track(a).volumeDb == 0);
    CHECK(f.track(b).volumeDb == -3);
    CHECK(f.track(c).volumeDb == 0);
    CHECK(f.track(d).volumeDb == -3);
    CHECK(f.steps() == before + 1);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: freeze and unfreeze use the track menu and keep the name visible") {
    Fixture f;
    if (!f.ok) return;
    const auto id = f.addTrack("channel", "Keys");
    f.exec("item.add", R"({"track":"tr_1","notation":"1: r:w"})");
    f.refresh();
    auto freezeRow = [&] {
        const auto at = f.empty(id);
        f.rightClick(at);
        const auto* menu = f.node("track.menu." + id);
        f.menuRow(menu, 3);
    };
    const auto before = f.steps();
    freezeRow();
    f.exec("job.wait", R"({"job":"jb_1","timeout_s":30})");
    f.refresh();
    REQUIRE(f.track(id).freeze);
    CHECK(f.steps() == before + 1);
    CHECK(f.root->find("mixer.frozen." + id));
    CHECK(f.strip(id).name->text() == "Keys");
    CHECK_FALSE(f.strip(id).addFx->enabled);
    freezeRow();
    f.refresh();
    CHECK_FALSE(f.track(id).freeze);
    CHECK_FALSE(f.root->find("mixer.frozen." + id));
    CHECK(f.strip(id).addFx->enabled);
    CHECK(f.steps() == before + 2);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a channel fed by a rack shows a rack slot above its plug-ins") {
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> opened;
    f.mixer->openRack = [&](const model::Id& rack) { opened.push_back(rack.str()); };
    json::Value made = f.exec("rack.add", R"({"name":"Lead"})");
    const std::string rack = made["rack"].asString(), track = made["track"].asString();
    const auto fx = f.addFx(track, "Hickory");
    const auto plain = f.addTrack("channel", "Plain");
    f.refresh();
    // One line, named after the rack, above the plug-ins; none elsewhere.
    const auto& st = f.strip(track);
    REQUIRE(st.racks.size() == 1);
    ui::Button* slot = st.racks.front();
    CHECK(slot->id() == "mixer.rack." + track + "." + rack);
    CHECK(slot->valueText() == "Lead");
    const ui::Rect r = slot->bounds(), plug = f.node("mixer.fx." + fx)->bounds();
    CHECK(near(r.h, plug.h));
    CHECK(r.bottom() <= plug.y);
    CHECK(near(r.x, plug.x));
    CHECK(f.strip(plain).racks.empty());
    f.snapshot("mixer-rack-slot.png");
    // A click: the rack window on it, not the chain window.
    f.click(f.centre(slot));
    CHECK(opened == std::vector<std::string>{rack});
    // A double-click's second press opens nothing more.
    f.click(f.centre(slot), {.clicks = 2});
    CHECK(opened == std::vector<std::string>{rack});
    CHECK(f.editors.empty());
    // Renamed, the slot follows.
    f.exec("rack.set", R"({"rack":")" + rack + R"(","name":"Bells"})");
    f.refresh();
    REQUIRE(f.strip(track).racks.size() == 1);
    CHECK(f.strip(track).racks.front()->valueText() == "Bells");
    // Another rack homed there becomes the channel's input: its slot.
    const std::string second =
        f.exec("rack.add", R"({"track":")" + track + R"(","name":"Pad"})")["rack"].asString();
    f.refresh();
    REQUIRE(f.strip(track).racks.size() == 1);
    CHECK(f.strip(track).racks.front()->id() == "mixer.rack." + track + "." + second);
    CHECK(f.strip(track).racks.front()->valueText() == "Pad");
}
