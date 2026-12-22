// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plug-ins and strips dragged in the mixer, and the scrolling that brings a drop
// into view.
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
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
#include "supple/views/envelope_lane.h"
#include "ui_driver.h"

using namespace supple;
using gui::test::ids;
using gui::test::texts;
using namespace supple::gui::test::mixer;

TEST_CASE("mixer: a click on a plug-in still opens it; a drag within the chain reorders it") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto p1 = f.addFx(a, "Hickory"), p2 = f.addFx(a, "Hickory"), p3 = f.addFx(a, "Hickory");
    f.refresh();
    const auto before = f.steps();
    // A click, or a nudge under the threshold, is not a drag.
    REQUIRE(f.root->click("mixer.fx." + p2));
    CHECK(f.editors == std::vector<std::string>{p2});
    const ui::Point c = f.centre(f.node("mixer.fx." + p1));
    f.pointer(ui::PointerEvent::Type::Down, c);
    f.pointer(ui::PointerEvent::Type::Move, {c.x + 2, c.y + 1});
    f.pointer(ui::PointerEvent::Type::Up, {c.x + 2, c.y + 1});
    CHECK(f.editors.size() == 2);
    CHECK(f.steps() == before);
    // The first plug-in dragged below the last: the chain's end, one step.
    const ui::Point from = f.centre(f.node("mixer.fx." + p1));
    const ui::Rect last = f.node("mixer.fx." + p3)->bounds();
    f.hold(from, {last.x + 20, last.bottom() + 1});
    CHECK(f.mixer->drag().active);
    CHECK(f.mixer->drag().drop == gui::Mixer::DragView::Drop::Reorder);
    f.snapshot("mixer-drag-fx.png");
    f.pointer(ui::PointerEvent::Type::Up, {last.x + 20, last.bottom() + 1});
    CHECK_FALSE(f.mixer->drag().active);
    CHECK(f.editors.size() == 2);  // the release was not a click
    CHECK(f.chain(a) == std::vector<std::string>{p2, p3, p1});
    CHECK(f.steps() == before + 1);
    f.refresh();
    // Back to the front.
    const ui::Point again = f.centre(f.node("mixer.fx." + p1));
    f.drag(again, {again.x, f.node("mixer.fx." + p2)->bounds().y - 1});
    CHECK(f.chain(a) == std::vector<std::string>{p1, p2, p3});
    // Dropped where it already is: nothing, and the pointer does not call
    // its own place refused.
    f.refresh();
    const auto steps = f.steps();
    const ui::Point same = f.centre(f.node("mixer.fx." + p2));
    f.hold(same, {same.x + 20, same.y});
    CHECK(f.mixer->drag().drop == gui::Mixer::DragView::Drop::None);
    CHECK(f.mixer->drag().home);
    CHECK(f.root->cursor() == ui::Cursor::Move);
    f.pointer(ui::PointerEvent::Type::Up, {same.x + 20, same.y});
    CHECK(f.steps() == steps);
    // Escape cancels the drag, and the release after it is no click.
    const ui::Point esc = f.centre(f.node("mixer.fx." + p1));
    f.hold(esc, {esc.x, esc.y + 50});
    CHECK(f.mixer->drag().active);
    f.root->key(SDLK_ESCAPE);
    CHECK_FALSE(f.mixer->drag().active);
    f.pointer(ui::PointerEvent::Type::Up, {esc.x, esc.y + 50});
    CHECK(f.chain(a) == std::vector<std::string>{p1, p2, p3});
    CHECK(f.steps() == steps);
    CHECK(f.editors.size() == 2);
    // Dropped somewhere that is nobody's strip: cancelled, and "not allowed"
    // on the way.
    f.hold(f.centre(f.node("mixer.fx." + p1)), {700, 20});
    CHECK_FALSE(f.mixer->drag().home);
    CHECK(f.root->cursor() == ui::Cursor::NotAllowed);
    f.pointer(ui::PointerEvent::Type::Up, {700, 20});
    CHECK(f.chain(a) == std::vector<std::string>{p1, p2, p3});
    CHECK(f.steps() == steps);
    CHECK(f.errors.empty());
}

TEST_CASE(
    "mixer: dragging a plug-in onto another strip copies it, settings and all, last in its chain") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    const auto master = std::string("tr_0");
    const auto p1 = f.addFx(a, "Hickory");
    const auto b1 = f.addFx(b, "Hickory");
    f.exec("fx.set", R"({"fx":")" + p1 + R"(","label":"Mine","wet":40})");
    f.refresh();
    const auto before = f.steps();
    // Onto any part of the other strip: here its meter column.
    f.hold(f.centre(f.node("mixer.fx." + p1)), f.centre(f.node("mixer.faderrow." + b)));
    CHECK(f.mixer->drag().drop == gui::Mixer::DragView::Drop::Copy);
    CHECK(f.mixer->drag().target == b);
    f.snapshot("mixer-drag-copy.png");
    f.pointer(ui::PointerEvent::Type::Up, f.centre(f.node("mixer.faderrow." + b)));
    REQUIRE(f.chain(b).size() == 2);
    CHECK(f.chain(b)[0] == b1);
    CHECK(f.chain(a) == std::vector<std::string>{p1});  // the original stays
    const auto& copy = *f.app->head().fx.find(*model::Id::parse(f.chain(b)[1]));
    CHECK(copy.label == "Mine");
    CHECK(copy.wet == 40);
    CHECK(f.steps() == before + 1);
    f.refresh();
    CHECK(f.chain(b).size() == 2);
    // Onto a master too; and one undo takes the copy away.
    f.drag(f.centre(f.node("mixer.fx." + p1)), f.empty(master));
    CHECK(f.chain(master).size() == 1);
    f.exec("history.undo", "{}");
    CHECK(f.chain(master).empty());
    CHECK(f.errors.empty());
    f.refresh();
    f.snapshot("mixer-chain.png");
}

TEST_CASE("mixer: Ctrl+dragging a plug-in onto another strip copies its whole chain") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    const auto p1 = f.addFx(a, "Hickory");
    const auto p2 = f.addFx(a, "Hickory");
    const auto b1 = f.addFx(b, "Hickory");
    f.exec("fx.set", R"({"fx":")" + p2 + R"(","label":"Second"})");
    f.refresh();
    const auto before = f.steps();
    const ui::Point to = f.centre(f.node("mixer.faderrow." + b));
    f.hold(f.centre(f.node("mixer.fx." + p1)), to, {.mods = ui::kCtrl});
    CHECK(f.mixer->drag().drop == gui::Mixer::DragView::Drop::Copy);
    CHECK(f.mixer->drag().chain);
    CHECK(f.mixer->drag().label == "chain (2)");
    f.pointer(ui::PointerEvent::Type::Up, to, {.mods = ui::kCtrl});
    REQUIRE(f.chain(b).size() == 3);  // its own first, then the chain in order
    CHECK(f.chain(b)[0] == b1);
    CHECK(f.app->head().fx.find(*model::Id::parse(f.chain(b)[2]))->label == "Second");
    CHECK(f.chain(a) == std::vector<std::string>{p1, p2});
    CHECK(f.steps() == before + 1);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a strip drag tolerates a deleted destination before refresh") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A"), b = f.addTrack("channel", "B"),
               c = f.addTrack("channel", "C");
    f.refresh();
    const auto from = f.empty(c);
    const auto to = f.empty(b);
    f.pointer(ui::PointerEvent::Type::Down, from);
    // A model edit earlier in the input batch can leave the old strip nodes
    // visible until Mixer::sync. The deleted B is the candidate after the gap.
    f.exec("track.remove", "{\"track\":\"" + b + "\"}");
    f.pointer(ui::PointerEvent::Type::Move, {to.x - 8, to.y});
    CHECK(f.mixer->drag().active);
    f.pointer(ui::PointerEvent::Type::Up, {to.x - 8, to.y});
    CHECK(f.children("tr_0") == std::vector<std::string>{a, c});
    CHECK(f.errors.empty());
    f.refresh();
    CHECK_FALSE(f.mixer->drag().active);
}

namespace {

void pickRow(Fixture& f, const std::string& key, std::string_view label) {
    auto* menu = f.node(key);
    const auto rows = ui::menuItems(*menu);
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i].label == label) {
            REQUIRE(rows[i].enabled);
            f.menuRow(menu, static_cast<int>(i));
            return;
        }
    FAIL("Missing menu item " << label);
}

void pickTrack(Fixture& f, const std::string& id, std::string_view label) {
    f.rightClick(f.empty(id));
    pickRow(f, "track.menu." + id, label);
}

}  // namespace

TEST_CASE(
    "mixer: buss grouping follows track order, preserves sends and folds without routing edits") {
    Fixture f;
    if (!f.ok) return;
    const auto kick = f.addTrack("channel", "Kick"), snare = f.addTrack("channel", "Snare"),
               vox = f.addTrack("channel", "Vocal"), verb = f.addTrack("buss", "Reverb");
    f.exec("route.add", R"({"from":")" + snare + R"(","to":")" + verb + R"("})");
    f.mixer->trackNumber = [](model::Id) { return std::size_t{1}; };
    f.selection.selectTracks(ids({snare, kick}));
    f.refresh();
    auto steps = f.steps();
    pickTrack(f, kick, "Group into new buss…");
    f.root->text("Drums");
    f.root->key(SDLK_RETURN);
    f.refresh();
    REQUIRE(f.errors.empty());
    REQUIRE(f.steps() == steps + 1);
    REQUIRE(f.selection.tracks().size() == 1);
    const auto bus = f.selection.tracks().front().str();
    CHECK(f.track(bus).name == "Drums");
    CHECK(f.children("tr_0") == std::vector<std::string>{bus, vox, verb});
    CHECK(f.children(bus) == std::vector<std::string>{kick, snare});
    CHECK(f.track(kick).parentSend.enabled);
    CHECK(f.track(snare).parentSend.enabled);
    CHECK(f.app->head().routes.size() == 1);
    REQUIRE(f.mixer->strips().size() == 6);
    CHECK(f.mixer->strips()[0].track == bus);
    CHECK(f.mixer->strips()[1].track == kick);
    CHECK(f.mixer->strips()[2].track == snare);
    CHECK(f.mixer->strips()[3].track == vox);
    CHECK(f.node("mixer.number." + bus)->bounds().right() <=
          f.node("mixer.type." + bus)->bounds().x);
    CHECK_FALSE(f.root->find("mixer.number.tr_0"));
    f.click(f.centre(f.node("mixer.fold." + bus)));
    f.refresh();
    CHECK(f.track(bus).folderCompact == 2);
    CHECK(f.mixer->strips().size() == 4);
    CHECK_FALSE(f.root->find("mixer.strip." + kick));
    CHECK(f.children(bus).size() == 2);
    f.click(f.centre(f.node("mixer.fold." + bus)));
    f.refresh();
    CHECK(f.track(bus).folderCompact == 0);
    pickTrack(f, kick, "Move out of buss");
    f.refresh();
    CHECK(f.children("tr_0") == std::vector<std::string>{bus, kick, vox, verb});
    pickTrack(f, kick, "Move to buss…");
    pickRow(f, "track.buss.targets", "Drums");
    f.refresh();
    CHECK(f.children(bus) == std::vector<std::string>{snare, kick});
    pickTrack(f, bus, "Ungroup tracks");
    f.refresh();
    CHECK(f.children(bus).empty());
    CHECK(f.children("tr_0") == std::vector<std::string>{bus, snare, kick, vox, verb});
    f.exec("history.undo", "{}");
    CHECK(f.children(bus) == std::vector<std::string>{snare, kick});
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: moving to a buss rolls back the whole selection on a duplicate send") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A"), b = f.addTrack("channel", "B"),
               bus = f.addTrack("buss", "Sum");
    f.exec("route.add", R"({"from":")" + b + R"(","to":")" + bus + R"("})");
    f.selection.selectTracks(ids({a, b}));
    f.refresh();
    const auto steps = f.steps();
    pickTrack(f, a, "Move to buss…");
    pickRow(f, "track.buss.targets", "Sum");
    REQUIRE_FALSE(f.errors.empty());
    CHECK(f.errors.back().find("already sends") != std::string::npos);
    CHECK(f.steps() == steps);
    CHECK(f.children(bus).empty());
    CHECK(f.children("tr_0") == std::vector<std::string>{a, b, bus});
    f.exec("track.set", R"({"track":")" + b + R"(","parent_send":false})");
    f.refresh();
    pickTrack(f, a, "Move to buss…");
    pickRow(f, "track.buss.targets", "Sum");
    f.refresh();
    CHECK(f.children(bus) == std::vector<std::string>{a, b});
    CHECK_FALSE(f.track(b).parentSend.enabled);
    CHECK(f.app->head().routes.size() == 1);
}

TEST_CASE("mixer: dragging a strip's empty part reorders it among its siblings, in the model") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A"), b = f.addTrack("channel", "B"),
               c = f.addTrack("channel", "C");
    const auto bus = f.addTrack("buss", "Bus");
    const auto master = std::string("tr_0");
    f.refresh();
    // Channels, then the buss, then the master.
    REQUIRE(f.mixer->strips().size() == 5);
    CHECK(f.children(master) == std::vector<std::string>{a, b, c, bus});
    const auto before = f.steps();
    // A to after C: the insertion bar is shown while it moves.
    const ui::Rect rc = f.strip(c).node->bounds();
    f.hold(f.empty(a), {rc.x + rc.w - 10, rc.y + 200});
    CHECK(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Strip);
    f.snapshot("mixer-drag-strip.png");
    CHECK(f.mixer->drag().drop == gui::Mixer::DragView::Drop::Reorder);
    CHECK(f.root->cursor() == ui::Cursor::Move);  // a release here moves it
    f.pointer(ui::PointerEvent::Type::Move, f.empty(bus));
    CHECK(f.mixer->drag().drop == gui::Mixer::DragView::Drop::Reorder);
    CHECK(f.root->cursor() == ui::Cursor::Move);
    // Over its own place a release changes nothing, and nothing refuses it.
    f.pointer(ui::PointerEvent::Type::Move, f.empty(a));
    CHECK(f.mixer->drag().drop == gui::Mixer::DragView::Drop::None);
    CHECK(f.mixer->drag().home);
    CHECK(f.root->cursor() == ui::Cursor::Move);
    f.pointer(ui::PointerEvent::Type::Move, {rc.x + rc.w - 10, rc.y + 200});
    CHECK(f.root->cursor() == ui::Cursor::Move);
    f.pointer(ui::PointerEvent::Type::Up, {rc.x + rc.w - 10, rc.y + 200});
    CHECK_FALSE(f.root->dragCursor());
    CHECK(f.children(master) == std::vector<std::string>{b, c, a, bus});  // not after the buss
    CHECK(f.steps() == before + 1);
    f.refresh();
    CHECK(f.mixer->strips()[0].track == b);
    CHECK(f.mixer->strips()[2].track == a);
    // C to the front.
    f.drag(f.empty(c), {f.strip(b).node->bounds().x + 5, f.empty(b).y});
    CHECK(f.children(master) == std::vector<std::string>{c, b, a, bus});
    f.refresh();
    // Over the master: no drop. Escape: none either.
    const auto steps = f.steps();
    f.drag(f.empty(c), f.empty(master));
    CHECK(f.children(master) == std::vector<std::string>{c, b, a, bus});
    f.hold(f.empty(c), f.empty(a));
    CHECK(f.root->dragCursor());
    f.root->key(SDLK_ESCAPE);
    CHECK_FALSE(f.root->dragCursor());  // given up: the pointer is the nodes' again
    f.pointer(ui::PointerEvent::Type::Up, f.empty(a));
    CHECK(f.children(master) == std::vector<std::string>{c, b, a, bus});
    // A drag of the empty bottom (nobody's strip): cancelled.
    f.drag(f.empty(c), {700, 20});
    CHECK(f.steps() == steps);
    // The master (tr_0) stays put; a button press is not a drag.
    f.drag(f.empty(master), f.empty(c));
    CHECK(f.steps() == steps);
    f.drag(f.centre(f.node("mixer.mute." + c)), f.empty(a));
    CHECK(f.steps() == steps);  // a control is not a handle: nothing moved
    CHECK(f.children(master) == std::vector<std::string>{c, b, a, bus});
    // Undo restores the order, a step at a time.
    f.exec("history.undo", "{}");
    CHECK(f.children(master) == std::vector<std::string>{b, c, a, bus});
    f.exec("history.undo", "{}");
    CHECK(f.children(master) == std::vector<std::string>{a, b, c, bus});
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: dragging one of several selected strips moves them all, one undo step") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    const auto c = f.addTrack("channel", "C");
    f.refresh();
    f.selection.selectTracks(ids({a, b}));
    f.refresh();
    const auto before = f.steps();
    const ui::Rect last = f.strip(c).node->bounds();
    f.drag(f.empty(a), {last.right() - 10, last.y + 200});
    f.refresh();
    CHECK(f.children("tr_0") == std::vector<std::string>{c, a, b});
    CHECK(f.steps() == before + 1);
    CHECK(texts(f.selection.tracks()) == std::vector<std::string>{a, b});
    // A click without a drag selects the strip alone.
    f.click(f.empty(b));
    CHECK(texts(f.selection.tracks()) == std::vector<std::string>{b});
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a strip held at the strips' edge scrolls them, and drops out of first view") {
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> ids;
    for (int i = 0; i < 30; ++i) ids.push_back(f.addTrack("channel", "T"));
    f.refresh();
    using T = ui::PointerEvent::Type;
    const ui::Rect area = f.node("mixer.scrolled")->bounds();
    const std::string first = ids.front(), last = ids.back();
    // More strips than fit: the last one starts out of view.
    REQUIRE(f.strip(last).node->bounds().x > area.right());
    const auto x = [&](const std::string& id) { return f.strip(id).node->bounds().x; };
    const float y = f.empty(first).y;
    // In the middle a drag scrolls nothing.
    f.pointer(T::Down, f.empty(first));
    f.pointer(T::Move, {area.x + area.w / 2, y});
    REQUIRE(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Strip);
    CHECK_FALSE(f.mixer->autoScrolling());
    CHECK_FALSE(f.mixer->autoScroll(1.0));
    // Held at the right edge the strips scroll on; further out is faster.
    const float start = x(last);
    f.pointer(T::Move, {area.right() - 4, y});
    REQUIRE(f.mixer->autoScrolling());
    // The insertion bar stays among the strips that scroll, off the master.
    CHECK(f.mixer->drag().marker.right() <= area.right());
    f.snapshot("mixer-edge-scroll-1-held.png");
    CHECK(f.mixer->autoScroll(0.25));
    f.root->frame(false);
    const float once = x(last);
    CHECK(once < start);
    f.pointer(T::Move, {area.right() + 40, y});
    CHECK(f.mixer->autoScroll(0.25));
    f.root->frame(false);
    CHECK(once - x(last) > start - once);
    // The loop's pass steps it by the time since the pass before, and by no
    // more than the cap: a frame that stalled for two seconds is a short
    // step, not a jump. The first pass of a scroll only starts the clock.
    {
        using namespace std::chrono;
        const auto at = [&] {
            f.root->frame(false);
            return x(last);
        };
        const float s0 = at();
        // No pass has run since this scroll began; the last one before it was
        // the fixture's, ten seconds earlier.
        f.mixer->sync(f.now += seconds(10));
        CHECK(at() == s0);
        f.mixer->sync(f.now += milliseconds(25));
        const double step = static_cast<double>(s0 - at());
        CHECK(step > 0);
        f.mixer->sync(f.now += seconds(2));
        CHECK(static_cast<double>(s0 - at()) == doctest::Approx(3.0 * step).epsilon(0.02));
    }
    // Back inside it stops.
    f.pointer(T::Move, {area.x + area.w / 2, y});
    CHECK_FALSE(f.mixer->autoScrolling());
    const float held = x(last);
    CHECK_FALSE(f.mixer->autoScroll(1.0));
    f.root->frame(false);
    CHECK(x(last) == held);
    // To the end: it stops there by itself, rests, and the drop lands after
    // the last strip, which the first view did not show.
    f.pointer(T::Move, {area.right() - 2, y});
    for (int i = 0; i < 400 && f.mixer->autoScroll(0.05); ++i) f.root->frame(false);
    f.root->frame(false);
    CHECK(f.strip(last).node->bounds().right() <= area.right() + 1);
    CHECK_FALSE(f.mixer->autoScroll(0.05));  // nothing more until the pointer moves
    CHECK(f.mixer->autoScrolling());         // still held at the edge
    f.snapshot("mixer-edge-scroll-2-at-the-end.png");
    const auto before = f.app->head().version;
    f.pointer(T::Move, {area.right() - 3, y});
    CHECK(f.mixer->drag().drop == gui::Mixer::DragView::Drop::Reorder);
    f.pointer(T::Up, {area.right() - 3, y});
    CHECK_FALSE(f.mixer->autoScrolling());
    CHECK(f.app->head().version == before + 1);  // one edit
    CHECK(f.children("tr_0").back() == first);
    f.refresh();
    // And back: held at the left edge the strips return to the start.
    const float scrolled = x(ids[1]);
    f.pointer(T::Down, f.empty(first));
    f.pointer(T::Move, {area.x + 3, y});
    REQUIRE(f.mixer->autoScrolling());
    CHECK(f.mixer->autoScroll(0.25));
    f.root->frame(false);
    CHECK(x(ids[1]) > scrolled);
    f.root->key(SDLK_ESCAPE);
    CHECK_FALSE(f.mixer->autoScrolling());  // a drag given up scrolls no more
    f.pointer(T::Up, {area.x + 3, y});
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a plug-in held at an end of its strip's plug-in list scrolls the list") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    std::vector<std::string> fx;
    for (int i = 0; i < 20; ++i) fx.push_back(f.addFx(a, "Hickory"));
    // The other strip's chain is longer than its list shows too.
    std::vector<std::string> others;
    for (int i = 0; i < 12; ++i) others.push_back(f.addFx(b, "Hickory"));
    f.refresh();
    using T = ui::PointerEvent::Type;
    using Drop = gui::Mixer::DragView::Drop;
    const ui::Rect list = f.strip(a).chain->bounds();
    const std::string last = fx.back();
    const auto slot = [&](const std::string& id) { return f.node("mixer.fx." + id)->bounds(); };
    const auto y = [&](const std::string& id) { return slot(id).y; };
    // A chain longer than the list shows: its last plug-in starts out of view.
    REQUIRE(y(last) > list.bottom());
    REQUIRE(y(others.back()) > f.strip(b).chain->bounds().bottom());
    const float otherAt = y(others.front());
    const float x = list.x + list.w / 2, middle = list.y + list.h / 2;
    // The third plug-in, picked up in the list's middle: no scroll there.
    REQUIRE(std::abs(slot(fx[2]).y + slot(fx[2]).h / 2 - middle) < list.h / 2 - 24);
    f.pointer(T::Down, f.centre(f.node("mixer.fx." + fx[2])));
    f.pointer(T::Move, {x, middle});
    REQUIRE(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Fx);
    CHECK_FALSE(f.mixer->autoScrolling());
    CHECK_FALSE(f.mixer->autoScroll(1.0));
    // Held at the list's bottom it scrolls on; further out is faster.
    const float start = y(last);
    f.pointer(T::Move, {x, list.bottom() - 4});
    REQUIRE(f.mixer->autoScrolling());
    f.snapshot("mixer-fx-edge-scroll-1-held.png");
    CHECK(f.mixer->autoScroll(0.05));
    f.root->frame(false);
    const float once = y(last);
    CHECK(once < start);
    f.pointer(T::Move, {x, list.bottom() + 40});
    CHECK(f.mixer->autoScroll(0.05));
    f.root->frame(false);
    CHECK(once - y(last) > start - once);
    // Only the dragged plug-in's own list scrolls: the other strip's, which
    // could scroll as far, stays where it is.
    CHECK(y(others.front()) == otherAt);
    // The loop's pass steps it by the time since the pass before, and by no
    // more than the cap: a frame that stalled for two seconds is a short
    // step, not a jump. The first pass of a scroll only starts the clock.
    f.pointer(T::Move, {x, list.bottom() - 20});
    {
        using namespace std::chrono;
        const auto at = [&] {
            f.root->frame(false);
            return y(last);
        };
        const float s0 = at();
        // No pass has run since this scroll began; the last one before it was
        // the fixture's, ten seconds earlier.
        f.mixer->sync(f.now += seconds(10));
        CHECK(at() == s0);
        f.mixer->sync(f.now += milliseconds(25));
        const double step = static_cast<double>(s0 - at());
        CHECK(step > 0);
        f.mixer->sync(f.now += seconds(2));
        CHECK(static_cast<double>(s0 - at()) == doctest::Approx(3.0 * step).epsilon(0.02));
    }
    // Back in the middle it stops, and off its own strip too (a held plug-in
    // scrolls no list but its own).
    f.pointer(T::Move, {x, middle});
    CHECK_FALSE(f.mixer->autoScrolling());
    const float held = y(last);
    CHECK_FALSE(f.mixer->autoScroll(1.0));
    f.root->frame(false);
    CHECK(y(last) == held);
    const ui::Rect other = f.strip(b).chain->bounds();
    f.pointer(T::Move, {other.x + other.w / 2, other.bottom() - 4});
    CHECK(f.mixer->drag().drop == Drop::Copy);
    CHECK_FALSE(f.mixer->autoScrolling());
    // To the end: it stops there by itself, rests, and the drop lands after
    // the last plug-in, which the first view did not show. The insertion bar
    // is in view all the way.
    f.pointer(T::Move, {x, list.bottom() + 6});
    CHECK(f.mixer->drag().drop == Drop::Reorder);
    CHECK(f.mixer->drag().marker.h >= 2.5f);
    CHECK(f.mixer->drag().marker.bottom() <= list.bottom());
    for (int i = 0; i < 400 && f.mixer->autoScroll(0.05); ++i) f.root->frame(false);
    f.root->frame(false);
    CHECK(slot(last).bottom() <= list.bottom() + 1);
    CHECK_FALSE(f.mixer->autoScroll(0.05));  // nothing more until the pointer moves
    CHECK(f.mixer->autoScrolling());         // still held at the end
    CHECK(y(others.front()) == otherAt);     // and the other strip's list has not moved
    f.snapshot("mixer-fx-edge-scroll-2-at-the-end.png");
    const auto before = f.app->head().version;
    f.pointer(T::Move, {x, list.bottom() - 3});
    CHECK(f.mixer->drag().drop == Drop::Reorder);
    f.pointer(T::Up, {x, list.bottom() - 3});
    CHECK_FALSE(f.mixer->autoScrolling());
    CHECK(f.app->head().version == before + 1);  // one edit
    CHECK(f.chain(a).back() == fx[2]);
    // The rebuilt list is where the old one was scrolled to: the plug-in is
    // in view where it was dropped.
    f.refresh();
    CHECK(slot(fx[2]).bottom() <= list.bottom() + 1);
    CHECK(slot(fx[2]).y >= list.y);
    f.snapshot("mixer-fx-edge-scroll-3-dropped.png");
    // A plug-in picked up in the list's last row is inside the bottom zone:
    // that zone waits until the pointer has left it once.
    const ui::Point low = f.centre(f.node("mixer.fx." + fx[2]));
    REQUIRE(low.y > list.bottom() - 24);
    f.pointer(T::Down, low);
    f.pointer(T::Move, {low.x + 12, low.y});
    REQUIRE(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Fx);
    CHECK_FALSE(f.mixer->autoScrolling());
    f.pointer(T::Move, {low.x + 12, low.y + 3});  // still in it
    CHECK_FALSE(f.mixer->autoScrolling());
    f.pointer(T::Move, {x, middle});
    f.pointer(T::Move, {x, list.y + 4});  // the other zone was never held
    REQUIRE(f.mixer->autoScrolling());
    const float down = y(fx.front());
    CHECK(f.mixer->autoScroll(0.05));
    f.root->frame(false);
    CHECK(y(fx.front()) > down);
    f.pointer(T::Move, {low.x + 12, low.y});  // and the first one scrolls now
    CHECK(f.mixer->autoScrolling());
    f.root->key(SDLK_ESCAPE);
    CHECK_FALSE(f.mixer->autoScrolling());  // a drag given up scrolls no more
    f.pointer(T::Up, {low.x + 12, low.y});
    // Picked up in the last row and taken straight past the list's end: it
    // has left the zone, and scrolls.
    f.pointer(T::Down, low);
    f.pointer(T::Move, {low.x + 12, low.y});
    CHECK_FALSE(f.mixer->autoScrolling());
    f.pointer(T::Move, {low.x + 12, list.bottom() + 10});
    CHECK(f.mixer->autoScrolling());
    f.root->key(SDLK_ESCAPE);
    f.pointer(T::Up, {low.x + 12, list.bottom() + 10});
    CHECK(f.chain(a).back() == fx[2]);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a plug-in or an output held over a pinned master scrolls no strips") {
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> ids;
    for (int i = 0; i < 30; ++i) ids.push_back(f.addTrack("channel", "T"));
    const auto m2 = f.addTrack("master", "M2");
    const std::string first = ids.front();
    const auto fx = f.addFx(first, "Hickory");
    f.refresh();
    using T = ui::PointerEvent::Type;
    using Drop = gui::Mixer::DragView::Drop;
    const ui::Rect area = f.node("mixer.scrolled")->bounds();
    // More strips than fit, and the masters pinned past the edge of the
    // strips that scroll.
    REQUIRE(f.strip(ids.back()).node->bounds().x > area.right());
    const ui::Point master = f.centre(f.node("mixer.faderrow." + m2));
    REQUIRE(master.x > area.right());
    const auto x = [&] {
        f.root->frame(false);
        return f.strip(ids[1]).node->bounds().x;
    };
    const float x0 = x();
    const auto rests = [&] {
        CHECK_FALSE(f.mixer->autoScrolling());
        CHECK_FALSE(f.mixer->autoScroll(0.25));
        CHECK(x() == x0);
    };
    // A plug-in: at the edge of the strips that scroll it would scroll them;
    // over the master, where it can be dropped, it scrolls nothing.
    f.pointer(T::Down, f.centre(f.node("mixer.fx." + fx)));
    f.pointer(T::Move, {area.right() - 4, master.y});
    REQUIRE(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Fx);
    CHECK(f.mixer->autoScrolling());
    f.pointer(T::Move, master);
    CHECK(f.mixer->drag().drop == Drop::Copy);
    CHECK(f.mixer->drag().target == m2);
    rests();
    f.root->key(SDLK_ESCAPE);
    f.pointer(T::Up, master);
    // An output, held over the master to send to it.
    f.pointer(T::Down, f.centre(f.node("mixer.out." + first)));
    f.pointer(T::Move, master);
    REQUIRE(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Send);
    CHECK(f.mixer->drag().drop == Drop::Copy);
    CHECK(f.mixer->drag().target == m2);
    rests();
    f.root->key(SDLK_ESCAPE);
    f.pointer(T::Up, master);
    // A strip there is past the edge of its own kind's strips: they scroll
    // on, so that it can be put last.
    f.pointer(T::Down, f.empty(first));
    f.pointer(T::Move, {master.x, f.empty(first).y});
    REQUIRE(f.mixer->drag().kind == gui::Mixer::DragView::Kind::Strip);
    CHECK(f.mixer->autoScrolling());
    CHECK(f.mixer->autoScroll(0.25));
    CHECK(x() < x0);
    f.root->key(SDLK_ESCAPE);
    f.pointer(T::Up, master);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a drag held still at the edge shows its target as the strips scroll under it") {
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> ids;
    for (int i = 0; i < 30; ++i) ids.push_back(f.addTrack("channel", "T"));
    const std::string first = ids.front();
    const auto fx = f.addFx(first, "Hickory");
    f.refresh();
    using T = ui::PointerEvent::Type;
    using namespace std::chrono;
    using DragView = gui::Mixer::DragView;
    const ui::Rect area = f.node("mixer.scrolled")->bounds();
    REQUIRE(f.strip(ids.back()).node->bounds().x > area.right());
    const ui::Point edge{area.right() - 4, f.empty(first).y};
    const ui::Point middle{area.x + area.w / 2, edge.y};
    // The strip under a point, from where the layout has put the strips.
    const auto over = [&](ui::Point p) {
        for (const auto& s : f.mixer->strips())
            if (s.node->bounds().contains(p)) return s.track;
        return std::string();
    };
    const auto pass = [&](milliseconds step) {  // the loop's
        f.mixer->sync(f.now += step);
        f.root->frame(false);
    };
    const auto same = [](const ui::Rect& a, const ui::Rect& b) {
        return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
    };

    // A plug-in held at the right edge, and not moved again: the strips
    // scroll under it, and the strip it would be copied to is the one that
    // has come under the pointer.
    f.pointer(T::Down, f.centre(f.node("mixer.fx." + fx)));
    f.pointer(T::Move, edge);
    REQUIRE(f.mixer->drag().kind == DragView::Kind::Fx);
    REQUIRE(f.mixer->autoScrolling());
    const std::string began = over(edge);
    REQUIRE_FALSE(began.empty());
    CHECK(f.mixer->drag().target == began);
    for (int i = 0; i < 200 && (over(edge).empty() || over(edge) == began); ++i)
        pass(milliseconds(25));
    const std::string now = over(edge);
    REQUIRE_FALSE(now.empty());
    REQUIRE(now != began);
    pass(milliseconds(0));  // a pass that takes no time moves nothing
    REQUIRE(over(edge) == now);
    CHECK(f.mixer->drag().drop == DragView::Drop::Copy);
    CHECK(f.mixer->drag().target == now);
    const ui::Rect strip = f.strip(now).node->bounds();
    CHECK(same(f.mixer->drag().marker, strip.intersect(f.strip(now).node->parent()->bounds())));
    f.snapshot("mixer-edge-scroll-3-still-pointer.png");
    f.root->key(SDLK_ESCAPE);
    f.pointer(T::Up, edge);

    // A strip held there: the insertion bar and the moves a release would
    // make are those a fresh look at the same point gives.
    std::string held;
    for (const auto& id : ids)
        if (held.empty() && f.strip(id).node->bounds().x >= area.x + 8) held = id;
    REQUIRE_FALSE(held.empty());
    f.pointer(T::Down, f.empty(held));
    f.pointer(T::Move, edge);
    REQUIRE(f.mixer->drag().kind == DragView::Kind::Strip);
    REQUIRE(f.mixer->autoScrolling());
    const auto moves = [&] {
        std::vector<std::pair<std::string, std::size_t>> out;
        for (const auto& m : f.mixer->drag().moves) out.emplace_back(m.track.str(), m.index);
        return out;
    };
    const auto moves0 = moves();
    REQUIRE_FALSE(moves0.empty());
    const float x0 = f.strip(ids.back()).node->bounds().x;
    for (int i = 0; i < 12; ++i) pass(milliseconds(25));
    CHECK(x0 - f.strip(ids.back()).node->bounds().x > 96 + 48);  // more than a strip and a half
    pass(milliseconds(0));
    const DragView still = f.mixer->drag();
    const auto stillMoves = moves();
    CHECK(still.drop == DragView::Drop::Reorder);
    CHECK(stillMoves != moves0);
    f.pointer(T::Move, edge);  // the fresh look
    CHECK(f.mixer->drag().drop == still.drop);
    CHECK(same(f.mixer->drag().marker, still.marker));
    CHECK(moves() == stillMoves);

    // Leaving the zone ends the scroll's clock: held at the edge again after
    // a pause in the middle, the first pass only starts it, however long the
    // pause was.
    const auto at = [&] {
        f.root->frame(false);
        return f.strip(ids.back()).node->bounds().x;
    };
    f.pointer(T::Move, middle);
    CHECK_FALSE(f.mixer->autoScrolling());
    pass(milliseconds(10));
    f.pointer(T::Move, edge);
    REQUIRE(f.mixer->autoScrolling());
    const float s0 = at();
    pass(seconds(10));
    CHECK(at() == s0);
    pass(milliseconds(25));
    CHECK(at() < s0);
    f.root->key(SDLK_ESCAPE);
    f.pointer(T::Up, edge);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: a plug-in list keeps its place when the strips are rebuilt") {
    Fixture f;
    if (!f.ok) return;
    const auto a = f.addTrack("channel", "A");
    const auto b = f.addTrack("channel", "B");
    std::vector<std::string> fx;
    for (int i = 0; i < 12; ++i) fx.push_back(f.addFx(a, "Hickory"));
    f.refresh();
    ui::PointerEvent wheel;
    wheel.type = ui::PointerEvent::Type::Wheel;
    wheel.pos = f.centre(f.node("mixer.fx." + fx[2]));
    wheel.wheelY = -3;
    f.root->pointer(wheel);
    f.root->frame(false);
    const ui::Node* old = f.node("mixer.fx." + fx[0]);
    const float y = old->bounds().y;
    REQUIRE(y < f.strip(a).chain->bounds().y - 10);
    // Another strip gets a plug-in: every strip is rebuilt.
    f.addFx(b, "Hickory");
    f.refresh();
    CHECK(f.node("mixer.fx." + fx[0])->bounds().y == y);
    // A chain that got shorter than the list shows comes back to its top.
    for (int i = 3; i < 12; ++i) f.exec("fx.remove", R"({"fx":")" + fx[i] + R"("})");
    f.refresh();
    CHECK(f.node("mixer.fx." + fx[0])->bounds().y == f.strip(a).chain->bounds().y);
    CHECK(f.errors.empty());
}

TEST_CASE("mixer: masters reorder among masters; tr_0 stays first") {
    Fixture f;
    if (!f.ok) return;
    const auto m2 = f.addTrack("master", "M2"), m3 = f.addTrack("master", "M3");
    f.refresh();
    const auto order = [&] {
        std::vector<std::string> out;
        for (model::Id m : f.app->head().project->masters) out.push_back(m.str());
        return out;
    };
    REQUIRE(order() == std::vector<std::string>{"tr_0", m2, m3});
    // M3 to the left of M2 (tr_0 still first).
    f.drag(f.empty(m3), {f.strip(m2).node->bounds().x + 5, f.empty(m2).y});
    CHECK(order() == std::vector<std::string>{"tr_0", m3, m2});
    f.refresh();
    // Left of tr_0 is not allowed: it stays first.
    f.drag(f.empty(m2), {f.strip("tr_0").node->bounds().x + 5, f.empty("tr_0").y});
    CHECK(order()[0] == "tr_0");
    CHECK(f.errors.empty());
}
