// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The arrange view's editing gestures, driven like a user: pointer events
// through the root; the model read back; one history entry each.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cmath>
#include <filesystem>

#include "arrange/audio_edit.h"
#include "generated_media.h"
#include "gestures_fixture.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/gui/png.h"
#include "supple/gui/window.h"
#include "supple/json/write.h"
#include "supple/midi/midi.h"
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/list.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/tcp.h"
#include "ui_driver.h"

using namespace supple;
using gui::test::kUser;
using namespace supple::gui::test::arrange;
using Zone = views::ItemGestures::Zone;

TEST_CASE("arrange gestures: copy validates the unselected anchor's destination") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id anchor = f.itemOnRow(0), selected = f.itemOnRow(1);
    const auto env =
        f.dispatcher->execute({"env.add",
                               json::parse(R"({"track":")" + f.item(anchor).track.str() +
                                           R"(","param":"volume","points":[]})")
                                   .value(),
                               kUser});
    REQUIRE(env);
    f.sync();
    g.select({selected});
    const ui::Rect r = f.rectOf(anchor);
    const ui::Point press{r.x + 14, r.y + r.h / 2};
    const ui::Rect lane = f.view->rowRect(1);
    f.pointer(ui::PointerEvent::Type::Down, press, {.mods = ui::kCtrl});
    f.pointer(ui::PointerEvent::Type::Move, {press.x + 16, lane.y + lane.h / 2},
              {.mods = ui::kCtrl});
    CHECK(g.dragInfo().rows == 0);  // the anchor would land on an envelope lane
    f.pointer(ui::PointerEvent::Type::Up, {press.x + 16, lane.y + lane.h / 2}, {.mods = ui::kCtrl});
}

TEST_CASE(
    "arrange gestures: track deletion between preview and release cannot index a missing row") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id anchor = f.itemOnRow(1), selected = f.itemOnRow(0);
    g.select({selected});
    const ui::Rect r = f.rectOf(anchor);
    const ui::Point press{r.x + 14, r.y + r.h / 2};
    const ui::Point target{press.x + 16, f.view->rowRect(4).y + r.h / 2};
    f.pointer(ui::PointerEvent::Type::Down, press, {.mods = ui::kCtrl});
    f.pointer(ui::PointerEvent::Type::Move, target, {.mods = ui::kCtrl});
    REQUIRE(g.dragInfo().rows == 3);
    for (std::size_t row : {5u, 4u}) {
        const auto track = f.view->trackLayout().rows()[row].track;
        REQUIRE(f.dispatcher->execute(
            {"track.remove", json::parse(R"({"track":")" + track.str() + R"("})").value(), kUser}));
    }
    f.sync();
    const auto count = f.app->head().items.size();
    f.pointer(ui::PointerEvent::Type::Up, target, {.mods = ui::kCtrl});
    CHECK(f.app->head().items.size() == count);
}

TEST_CASE("arrange gestures: select, move (snapped, free, across tracks), trim, slip, fades") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id a = f.itemOnRow(0), b = f.itemOnRow(1);
    const ui::Rect ra = f.rectOf(a);
    REQUIRE(ra.w > 40);
    // Click selects; Shift adds; Ctrl toggles.
    f.click({ra.x + ra.w / 2, ra.y + ra.h / 2});
    REQUIRE(g.selection() == std::vector<model::Id>{a});
    const ui::Rect rb = f.rectOf(b);
    f.click({rb.x + rb.w / 2, rb.y + rb.h / 2}, {.mods = ui::kShift});
    CHECK(g.selection().size() == 2);
    f.click({rb.x + rb.w / 2, rb.y + rb.h / 2}, {.mods = ui::kCtrl});
    CHECK(g.selection() == std::vector<model::Id>{a});

    // Move one item two beats later: snapped to the grid, one history entry.
    const double grid = g.gridBeats();
    const double posA = f.item(a).position;
    auto s0 = f.steps();
    const ui::Point mid{ra.x + ra.w / 2, ra.y + ra.h / 2};
    f.drag(mid, {mid.x + 2 * f.beatPx() + 1, mid.y});
    CHECK(f.steps() == s0 + 1);
    const double moved = f.item(a).position - posA;
    CHECK(moved > 0);
    CHECK(std::abs(std::round(f.item(a).position / grid) * grid - f.item(a).position) <
          1e-9);  // on the grid

    // Trim the end two grid steps shorter, then the start later (the take's
    // offset follows so the audio stays where it was).
    const ui::Rect rt = f.rectOf(a);
    const double len0 = f.item(a).length;
    const float step = static_cast<float>(grid) * f.beatPx();
    f.drag({rt.right() - 2, rt.y + rt.h / 2}, {rt.right() - 2 - 2 * step, rt.y + rt.h / 2});
    CHECK(f.item(a).length == doctest::Approx(len0 - 2 * grid));
    const ui::Rect rl = f.rectOf(a);
    const model::Take& take0 = *f.app->head().takes.find(*f.item(a).activeTake);
    const double offset0 = take0.startOffset, pos0 = f.item(a).position, len1 = f.item(a).length;
    s0 = f.steps();
    f.drag({rl.x + 2, rl.y + rl.h / 2}, {rl.x + 2 + step, rl.y + rl.h / 2});
    CHECK(f.steps() == s0 + 1);  // item.set and take.set together
    const double d = f.item(a).position - pos0;
    CHECK(d > 0);
    CHECK(f.item(a).length == doctest::Approx(len1 - d));
    const model::Session& sn = f.app->head();
    const double seconds = sn.timeMap->secondsAt(f.item(a).position) - sn.timeMap->secondsAt(pos0);
    CHECK(sn.takes.find(*f.item(a).activeTake)->startOffset == doctest::Approx(offset0 + seconds));

    // Slip: Alt-drag moves the source under the item, not the item (right:
    // earlier material comes into view, the offset shrinks; not snapped).
    const ui::Rect rs = f.rectOf(a);
    const double posS = f.item(a).position;
    const double offS = f.app->head().takes.find(*f.item(a).activeTake)->startOffset;
    REQUIRE(offS > 0.4);
    f.drag({rs.x + rs.w / 2, rs.y + rs.h / 2}, {rs.x + rs.w / 2 + f.beatPx() / 2, rs.y + rs.h / 2},
           {.mods = ui::kAlt});
    CHECK(f.item(a).position == posS);
    CHECK(f.app->head().takes.find(*f.item(a).activeTake)->startOffset ==
          doctest::Approx(offS - 0.25));

    // Fade in from the top-left handle.
    const ui::Rect rf = f.rectOf(a);
    f.drag({rf.x + 3, rf.y + 3}, {rf.x + 3 + 2 * f.beatPx(), rf.y + 3});
    CHECK(f.item(a).fadeIn.length > 0.3);

    // Ctrl-drag copies the item two grid steps later, on the same track; the
    // original stays (one undo step).
    {
        const std::size_t count = f.app->head().items.size();
        const ui::Rect rc = f.rectOf(a);
        const double posC = f.item(a).position;
        auto s1 = f.steps();
        f.drag({rc.x + rc.w / 2, rc.y + rc.h / 2}, {rc.x + rc.w / 2 + 2 * step, rc.y + rc.h / 2},
               {.mods = ui::kCtrl});
        CHECK(f.app->head().items.size() == count + 1);
        CHECK(f.item(a).position == posC);
        CHECK(f.steps() == s1 + 1);
    }

    // Down one row (last: row 1 has items of its own over this one) (row 1 is a channel), the item
    // lands on that track.
    const model::Id trackB = f.item(b).track;
    const ui::Rect ra2 = f.rectOf(a);
    const ui::Rect row1 = f.view->rowRect(1);
    f.drag({ra2.x + 14, ra2.y + ra2.h / 2}, {ra2.x + 14, row1.y + row1.h / 2});  // left of the copy
    CHECK(f.item(a).track == trackB);

    // A locked item does not move.
    REQUIRE(f.dispatcher->execute(
        {"item.set", json::parse(R"({"item":")" + b.str() + R"(","locked":true})").value(),
         kUser}));
    f.sync();
    const ui::Rect rlk = f.rectOf(b);
    const double posB = f.item(b).position;
    f.drag({rlk.x + rlk.w / 2, rlk.y + rlk.h / 2},
           {rlk.x + rlk.w / 2 + 3 * f.beatPx(), rlk.y + rlk.h / 2});
    CHECK(f.item(b).position == posB);
}

TEST_CASE("arrange gestures: an item lands on the bar lines drawn, whatever the metre") {
    Fixture f;
    if (!f.ok) return;
    const auto meter = [&](int bar, const char* value) {
        REQUIRE(f.dispatcher->execute(
            {"timesig.set", json::Value::object({{"bar", bar}, {"meter", value}}), kUser}));
    };
    SUBCASE("in 3/4") { meter(1, "3/4"); }
    SUBCASE("in 7/8") { meter(1, "7/8"); }
    SUBCASE("after one bar of 2/4") {
        meter(2, "2/4");
        meter(3, "4/4");
    }
    f.sync();
    auto& g = f.view->gestures();
    const model::Id a = f.itemOnRow(0);
    const auto map = f.app->head().timeMap;
    for (const float beat : {12.f, 6.f, 4.f}) {  // a step of 1, of 2 and of 4 beats
        views::Viewport v = f.view->viewport();
        v.pixelsPerSecond *= static_cast<double>(beat / f.beatPx());
        f.view->setViewport(v);
        f.sync();
        CAPTURE(g.gridBeats());
        for (int bar = 6; bar >= 1; --bar) {
            CAPTURE(bar);
            const ui::Rect r = f.rectOf(a);
            const ui::Point press{r.x + r.w / 2, r.y + r.h / 2};
            const double to = map->beatOfBar(bar);
            f.drag(press,
                   {press.x + f.view->xAtBeat(to) - f.view->xAtBeat(f.item(a).position), press.y});
            CHECK(f.item(a).position == doctest::Approx(to));
        }
    }
}

TEST_CASE("arrange gestures: the snap step follows the tempo in view") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.dispatcher->execute(
        {"tempo.set",
         json::parse(R"({"points": [{"beat": 0, "bpm": 60}, {"beat": 40, "bpm": 480}]})").value(),
         kUser}));
    f.sync();
    auto& g = f.view->gestures();
    views::Viewport v = f.view->viewport();
    v.pixelsPerSecond = 40;
    v.startSeconds = 0;
    f.view->setViewport(v);
    f.sync();
    CHECK(g.gridBeats() == 0.25);  // 40 to a beat, 10 to a quarter of it
    v.startSeconds = 1000;
    f.view->setViewport(v);
    f.sync();
    CHECK(g.gridBeats() == 2);  // 5 to a beat
}

TEST_CASE("arrange gestures: a marquee selects as it grows, in row order") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const ui::Rect lanes = f.view->lanesRect();
    const ui::Rect r0 = f.view->rowRect(0), r1 = f.view->rowRect(1);
    const ui::Point from{lanes.x + 4, r0.y + 4}, to{lanes.x + 200, r1.bottom() - 4};
    using T = ui::PointerEvent::Type;
    f.pointer(T::Down, from, {.button = 3});
    f.pointer(T::Move, {(from.x + to.x) / 2, (from.y + to.y) / 2});
    f.pointer(T::Move, to);
    const std::vector<model::Id> published = f.view->selection().items();
    CHECK(published.size() >= 2);
    f.pointer(T::Up, to, {.button = 3});
    CHECK(g.selection() == published);
    // The time index accelerates the search. Commands still receive the
    // selection in row order and then id order within the row.
    auto key = [&](model::Id id) {
        return std::pair{f.view->trackLayout().indexOf(f.item(id).track), id};
    };
    CHECK(std::is_sorted(published.begin(), published.end(),
                         [&](model::Id a, model::Id b) { return key(a) < key(b); }));
}

TEST_CASE("arrange gestures: marquee, click to seek, take badge, double-click MIDI, file drop") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    // A right-drag marquee over the first two rows selects their items.
    const ui::Rect lanes = f.view->lanesRect();
    const ui::Rect r0 = f.view->rowRect(0), r1 = f.view->rowRect(1);
    f.drag({lanes.x + 4, r0.y + 4}, {lanes.x + 200, r1.bottom() - 4}, {.button = 3});
    CHECK(g.selection().size() >= 2);
    // A click on empty space clears the selection and seeks there.
    const model::Id midi = f.itemOnRow(0, true);
    const ui::Rect rm = f.rectOf(midi);
    const ui::Point empty{rm.x - 20, rm.y + rm.h / 2};  // between the audio item and the MIDI item
    REQUIRE_FALSE(g.hit(empty));
    f.click(empty);
    CHECK(g.selection().empty());
    REQUIRE(f.seeks.size() == 1);
    CHECK(f.seeks[0] == doctest::Approx(f.view->timeAt(empty.x)));
    // Double-click on a MIDI item asks to open it.
    f.pointer(ui::PointerEvent::Type::Down, {rm.x + rm.w / 2, rm.y + rm.h / 2}, {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, {rm.x + rm.w / 2, rm.y + rm.h / 2});
    REQUIRE(f.opened.size() == 1);
    CHECK(f.opened[0] == midi);
    // The take badge cycles the active take.
    std::optional<model::Id> twoTakes;
    for (const auto& e : f.app->head().items)
        if (e.value->takes.size() > 1) twoTakes = e.id;
    REQUIRE(twoTakes);
    const model::Id before = *f.item(*twoTakes).activeTake;
    const ui::Rect rt = f.rectOf(*twoTakes);
    auto s0 = f.steps();
    f.click({rt.right() - 16, rt.y + 8});
    CHECK(*f.item(*twoTakes).activeTake != before);
    CHECK(f.steps() == s0 + 1);
    // Files dropped: the first on the channel under the point, at the grid line there.
    std::optional<model::Id> onto;
    double beat = -1;
    std::size_t files = 0;
    g.onImport = [&](const auto& paths, auto track, double at, auto ended) {
        files = paths.size();
        onto = track;
        beat = at;
        if (ended) ended(okStatus());
    };
    g.drop({f.dir / "x.wav", f.dir / "y.wav"}, {lanes.x + 300, r1.y + r1.h / 2});
    CHECK(files == 2);
    CHECK(onto == f.view->trackLayout().rows()[1].track);
    CHECK(beat == doctest::Approx(g.snappedBeatAt(lanes.x + 300, false)));
    // Below the tracks it gets a new one. Who asked hears how it went.
    bool heard = false;
    g.drop({f.dir / "z.MID"}, {lanes.x + 300, 4000}, [&](const Status& s) { heard = s.ok(); });
    CHECK_FALSE(onto);
    CHECK(files == 1);
    CHECK(heard);
}

TEST_CASE("arrange gestures: the mouse map rebinds modifiers per context") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id a = f.itemOnRow(0);
    const float step = static_cast<float>(g.gridBeats()) * f.beatPx();
    // Alt-drag copies instead of slipping; Ctrl-drag moves.
    REQUIRE(g.mouse.set("item.drag", ui::kAlt, "copy"));
    REQUIRE(g.mouse.set("item.drag", ui::kCtrl, "move"));
    const std::size_t count = f.app->head().items.size();
    auto offsetOf = [&] { return f.app->head().takes.find(*f.item(a).activeTake)->startOffset; };
    const double pos = f.item(a).position, offset = offsetOf();
    ui::Rect r = f.rectOf(a);
    f.drag({r.x + r.w / 2, r.y + r.h / 2}, {r.x + r.w / 2 + 2 * step, r.y + r.h / 2},
           {.mods = ui::kAlt});
    CHECK(f.app->head().items.size() == count + 1);
    CHECK(f.item(a).position == pos);
    CHECK(offsetOf() == offset);  // not slipped
    r = f.rectOf(a);
    f.drag({r.x + 14, r.y + r.h / 2}, {r.x + 14 + step, r.y + r.h / 2}, {.mods = ui::kCtrl});
    CHECK(f.app->head().items.size() == count + 1);
    CHECK(f.item(a).position == doctest::Approx(pos + g.gridBeats()));
    // Ctrl+click on an item now extends the selection (it toggled by default).
    REQUIRE(g.mouse.set("item.click", ui::kCtrl, "extend"));
    const model::Id b = f.itemOnRow(1);
    f.click({f.rectOf(a).x + 14, f.rectOf(a).y + f.rectOf(a).h / 2});
    f.click({f.rectOf(b).x + 14, f.rectOf(b).y + f.rectOf(b).h / 2}, {.mods = ui::kCtrl});
    f.click({f.rectOf(b).x + 14, f.rectOf(b).y + f.rectOf(b).h / 2}, {.mods = ui::kCtrl});
    CHECK(g.selection().size() == 2);
    // Unknown behaviours are refused with the context's choices.
    const auto bad = g.mouse.set("item.drag", ui::kAlt, "fly");
    REQUIRE_FALSE(bad);
    CHECK(bad.error().hint.find("slip") != std::string::npos);
    REQUIRE(g.mouse.set("item.drag", 0, "copy"));
    REQUIRE(g.mouse.set("item.drag", ui::kAlt, ""));
    CHECK(g.mouse.behaviour("item.drag", ui::kAlt) == "copy");
    CHECK(g.mouse.behaviour("item.drag", ui::kCtrl | ui::kAlt | ui::kShift) == "copy");
    auto restored = *gui::test::reloaded<views::MouseMap>(g.mouse.toJson());
    CHECK(restored.behaviour("item.drag", ui::kAlt) == "copy");
}

TEST_CASE("arrange gestures: Alt on an item's right edge stretches it (length and play rate)") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id a = f.itemOnRow(0);
    const ui::Rect r = f.rectOf(a);
    const double len0 = f.item(a).length;
    const float step = static_cast<float>(g.gridBeats()) * f.beatPx();
    auto steps = f.steps();
    // Longer by two grid steps: the take plays slower so its material fills it.
    f.drag({r.right() - 2, r.y + r.h / 2}, {r.right() - 2 + 2 * step, r.y + r.h / 2},
           {.mods = ui::kAlt});
    const double len1 = f.item(a).length;
    CHECK(len1 == doctest::Approx(len0 + 2 * g.gridBeats()));
    const model::Take& take = *f.app->head().takes.find(*f.item(a).activeTake);
    CHECK(take.playrate == doctest::Approx(len0 / len1));  // one tempo: beats scale as seconds
    CHECK(f.steps() == steps + 1);
}

namespace {
// `source` again, later on its track, where nothing is.
model::Id copyBehind(Fixture& f, model::Id source, double beats) {
    const double to = f.item(source).position + f.item(source).length + beats;
    const auto made = f.dispatcher->execute(
        {"item.duplicate", json::Value::object({{"item", source.str()}, {"to", to}}), kUser});
    f.sync();
    return *model::Id::parse(requireValue(made)["id"].asString());
}
// Drags an item by its middle to `beat`, off the grid.
void moveTo(Fixture& f, model::Id id, double beat) {
    const ui::Rect r = f.rectOf(id);
    const float x = r.x + 24, y = r.y + r.h / 2;
    f.drag({x, y}, {x + static_cast<float>(beat - f.item(id).position) * f.beatPx(), y});
    REQUIRE(f.item(id).position == doctest::Approx(beat));
}
}  // namespace

TEST_CASE("arrange gestures: a move that overlaps another item crossfades both over the overlap") {
    Fixture f;
    if (!f.ok) return;
    const model::Id a = f.itemOnRow(0);
    const double end = f.item(a).position + f.item(a).length;
    const model::Id b = copyBehind(f, a, 4);
    // Drag the later item back so it starts 4 beats before the earlier one ends.
    const double target = end - 4;
    auto steps = f.steps();
    moveTo(f, b, target);
    const model::Session& s = f.app->head();
    const double overlap = s.timeMap->secondsAt(end) - s.timeMap->secondsAt(target);
    CHECK(f.item(a).fadeOut.length == doctest::Approx(overlap));
    CHECK(f.item(b).fadeIn.length == doctest::Approx(overlap));
    CHECK(f.steps() == steps + 1);  // the move and both fades: one undo step
    // Off: a move makes no fades.
    f.view->gestures().autoCrossfade = false;
    moveTo(f, b, target - 2 * f.view->gestures().gridBeats());
    CHECK(f.item(a).fadeOut.length == doctest::Approx(overlap));  // unchanged
}

namespace {
// Makes the item on the first row so short that several fit into the window.
void shorten(Fixture& f) {
    REQUIRE(f.dispatcher->execute(
        {"item.set", json::Value::object({{"item", f.itemOnRow(0).str()}, {"length", 12}}),
         kUser}));
    f.sync();
}
// Two audio items on the first row, `b` dragged over the end of `a`.
struct Overlap {
    Fixture& f;
    model::Id a, b;
    double apart = 0, together = 0, seconds = 0;  // where b was, is, and how long both sound

    explicit Overlap(Fixture& fixture) : f(fixture), a(f.itemOnRow(0)), b(copyBehind(f, a, 4)) {
        set(a, "fade_out", 0);
        set(b, "fade_in", 0);
        apart = f.item(b).position;
        const double end = f.item(a).position + f.item(a).length;
        together = end - 4;
        moveTo(f, b, together);
        const auto& map = *f.app->head().timeMap;
        seconds = map.secondsAt(end) - map.secondsAt(together);
        check(seconds, seconds);
    }
    void set(model::Id item, const char* member, double value) {
        REQUIRE(f.dispatcher->execute(
            {"item.set", json::Value::object({{"item", item.str()}, {member, value}}), kUser}));
        f.sync();
    }
    void check(double out, double in) {
        CHECK(f.item(a).fadeOut.length == doctest::Approx(out));
        if (f.app->head().items.contains(b)) CHECK(f.item(b).fadeIn.length == doctest::Approx(in));
    }
};
}  // namespace

TEST_CASE("arrange gestures: a crossfade is taken back when its items part") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    REQUIRE(f.dispatcher->execute(
        {"track.add", json::Value::object({{"name", "Empty"}, {"index", 1}}), kUser}));
    f.sync();
    Overlap o(f);
    const auto steps = f.steps();
    const ui::Rect r = f.rectOf(o.b);
    const float y = r.y + r.h / 2, beat = f.beatPx();
    SUBCASE("moved away") { moveTo(f, o.b, o.apart); }
    SUBCASE("moved to another track") {
        const float x = r.x + 24;
        f.drag({x, y}, {x, f.view->rowRect(1).y + r.h / 2});
        REQUIRE(f.item(o.b).track != f.item(o.a).track);
    }
    SUBCASE("trimmed off") {
        f.drag({r.x + 2, y}, {r.x + 2 + 5 * beat, y});
        REQUIRE(f.item(o.b).position >= o.together + 4);
    }
    SUBCASE("deleted") {
        g.select({o.b});
        REQUIRE(g.deleteSelection());
    }
    SUBCASE("deleted with the selected points") {
        g.select({o.b});
        REQUIRE(g.deleteAll());
    }
    SUBCASE("cut") {
        g.select({o.b});
        REQUIRE(g.cutSelection());
    }
    f.sync();
    o.check(0, 0);
    CHECK(f.steps() == steps + 1);
    REQUIRE(f.dispatcher->execute({"history.undo", json::Value::object(), kUser}));
    f.sync();
    o.check(o.seconds, o.seconds);
}

TEST_CASE("arrange gestures: a crossfade follows the overlap, and a fade set by hand stays") {
    Fixture f;
    if (!f.ok) return;
    Overlap o(f);
    const double end = f.item(o.a).position + f.item(o.a).length;
    const auto over = [&](double beats) {
        const auto& map = *f.app->head().timeMap;
        return map.secondsAt(end) - map.secondsAt(end - beats);
    };
    SUBCASE("both by itself") {
        moveTo(f, o.b, end - 6);
        o.check(over(6), over(6));
        moveTo(f, o.b, end - 2);
        o.check(over(2), over(2));
    }
    SUBCASE("one of them shorter, as long as the overlap has room for it") {
        o.set(o.a, "fade_out", over(3));
        moveTo(f, o.b, end - 6);
        o.check(over(3), over(6));
        gui::test::snapshot(*f.root, "crossfade-by-hand.png");
        moveTo(f, o.b, end - 2);
        o.check(over(2), over(2));
    }
    SUBCASE("one of them longer") {
        o.set(o.b, "fade_in", over(7));
        moveTo(f, o.b, end - 6);
        o.check(over(6), over(7));
        moveTo(f, o.b, end - 2);
        o.check(over(2), over(7));
        moveTo(f, o.b, o.apart);
        o.check(0, over(7));
        moveTo(f, o.b, end - 2);
        o.check(over(2), over(7));
    }
    SUBCASE("one of them taken out") {
        o.set(o.b, "fade_in", 0);
        moveTo(f, o.b, end - 6);
        o.check(over(6), 0);
    }
    SUBCASE("trimmed") {
        o.set(o.a, "fade_out", over(2));
        const ui::Rect r = f.rectOf(o.b);
        const float y = r.y + r.h / 2, beat = f.beatPx();
        f.drag({r.x + 2, y}, {r.x + 2 - 2 * beat, y});
        REQUIRE(f.item(o.b).position == doctest::Approx(end - 6));
        o.check(over(2), over(6));
    }
}

TEST_CASE("arrange gestures: a crossfade that a third item leaves is that of the two that stay") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    shorten(f);
    Overlap o(f);
    const model::Id c = copyBehind(f, o.b, 4);
    o.set(c, "fade_in", 0);
    o.set(c, "fade_out", 0);
    const double end = f.item(o.a).position + f.item(o.a).length, clear = f.item(c).position;
    moveTo(f, c, end - 2);  // over the ends of both
    const auto& map = *f.app->head().timeMap;
    const double shorter = map.secondsAt(end) - map.secondsAt(end - 2);
    REQUIRE(f.item(o.b).position + f.item(o.b).length > end);
    o.check(shorter, o.seconds);
    CHECK(f.item(o.b).fadeOut.length > o.seconds);
    const auto steps = f.steps();
    SUBCASE("moved away") { moveTo(f, c, clear); }
    SUBCASE("deleted") {
        g.select({c});
        REQUIRE(g.deleteSelection());
    }
    SUBCASE("cut") {
        g.select({c});
        REQUIRE(g.cutSelection());
    }
    SUBCASE("the two that move together") {
        // The third faded as the first, which stays, ends. Now it does as the second does.
        o.set(c, "fade_in", shorter);
        const double longer = f.item(o.b).fadeOut.length;
        g.select({o.b, c});
        const ui::Rect r = f.rectOf(o.b);
        const float y = r.y + r.h / 2, x = r.x + 24;
        f.drag({x, y}, {x + 8 * f.beatPx(), y});
        REQUIRE(f.item(o.b).position == doctest::Approx(o.together + 8));
        o.check(0, 0);
        CHECK(f.item(o.b).fadeOut.length == doctest::Approx(longer));
        CHECK(f.item(c).fadeIn.length == doctest::Approx(longer));
        return;
    }
    f.sync();
    o.check(o.seconds, o.seconds);
    CHECK(f.item(o.b).fadeOut.length == 0);
    CHECK(f.steps() == steps + 1);
}

TEST_CASE("arrange gestures: a locked item is copied as another is, and the copy is locked too") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    REQUIRE(f.dispatcher->execute(
        {"track.add", json::Value::object({{"name", "Empty"}, {"index", 1}}), kUser}));
    f.sync();
    shorten(f);
    Overlap o(f);
    REQUIRE(f.dispatcher->execute(
        {"item.set", json::Value::object({{"item", o.b.str()}, {"locked", true}}), kUser}));
    f.sync();
    std::string refused;
    g.onError = [&](const Error& error) { refused = error.code; };
    std::set<model::Id> before;
    for (const auto& e : f.app->head().items) before.insert(e.id);
    const auto steps = f.steps();
    const ui::Rect r = f.rectOf(o.b);
    const float x = r.x + 24, y = r.y + r.h / 2;
    const double end = f.item(o.b).position + f.item(o.b).length;
    double at = end + 2, in = 0;
    float to = y;
    SUBCASE("where nothing is") {}
    SUBCASE("on another track") { to = f.view->rowRect(1).y + r.h / 2; }
    SUBCASE("over the end of a third item") {
        o.set(o.a, "fade_out", o.seconds);
        const model::Id c = copyBehind(f, o.a, 12);
        before.insert(c);
        at = f.item(c).position + f.item(c).length - 2;
        in = f.app->head().timeMap->secondsAt(at + 2) - f.app->head().timeMap->secondsAt(at);
    }
    f.drag({x, y}, {x + static_cast<float>(at - f.item(o.b).position) * f.beatPx(), to},
           {.mods = ui::kCtrl});
    CHECK(refused.empty());
    std::vector<model::Id> made;
    for (const auto& e : f.app->head().items)
        if (!before.contains(e.id)) made.push_back(e.id);
    REQUIRE(made.size() == 1);
    const model::Item& copy = f.item(made.front());
    CHECK(copy.position == doctest::Approx(at));
    CHECK(copy.locked);
    CHECK((copy.track == f.item(o.b).track) == (to == y));
    CHECK(copy.fadeIn.length == doctest::Approx(in));
    o.check(o.seconds, o.seconds);
    CHECK(f.steps() > steps);
}

TEST_CASE("arrange gestures: what is no crossfade of the program's stays when items part") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    Overlap o(f);
    SUBCASE("a fade set by hand") {
        o.set(o.a, "fade_out", o.seconds / 3);
        moveTo(f, o.b, o.apart);
        o.check(o.seconds / 3, 0);
    }
    SUBCASE("a crossfade whose items move together") {
        const double at = f.item(o.a).position;
        g.select({o.a, o.b});
        const ui::Rect r = f.rectOf(o.a);
        f.drag({r.x + 24, r.y + r.h / 2}, {r.x + 24 + 4 * f.beatPx(), r.y + r.h / 2});
        REQUIRE(f.item(o.a).position > at);
        o.check(o.seconds, o.seconds);
    }
    SUBCASE("with automatic crossfades off") {
        g.autoCrossfade = false;
        moveTo(f, o.b, o.apart);
        o.check(o.seconds, o.seconds);
        g.select({o.b});
        REQUIRE(g.deleteSelection());
        o.check(o.seconds, 0);
    }
    SUBCASE("the partner of an item that is locked") {
        REQUIRE(f.dispatcher->execute(
            {"item.set", json::Value::object({{"item", o.a.str()}, {"locked", true}}), kUser}));
        f.sync();
        moveTo(f, o.b, o.apart);
        o.check(o.seconds, 0);
    }
}

TEST_CASE("arrange gestures: a pasted item crossfades with what it lands on, and no other") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    g.pinVersion = [&](std::uint64_t version) { return f.app->versions().pin(version); };
    Overlap o(f);
    const model::Id track = f.item(o.a).track;
    g.select({o.b});
    REQUIRE(g.copySelection());
    const auto steps = f.steps();
    const double end = f.item(o.b).position + f.item(o.b).length;
    // Where nothing is, the copy has no fade left of its item's crossfade.
    REQUIRE(g.paste(end + 8, track));
    f.sync();
    REQUIRE(g.selection().size() == 1);
    CHECK(f.item(g.selection().front()).fadeIn.length == 0);
    o.check(o.seconds, o.seconds);
    // Over the end of an item, both fade.
    REQUIRE(g.paste(end - 2, track));
    f.sync();
    const auto& map = *f.app->head().timeMap;
    const double seconds = map.secondsAt(end) - map.secondsAt(end - 2);
    CHECK(f.item(o.b).fadeOut.length == doctest::Approx(seconds));
    CHECK(f.item(g.selection().front()).fadeIn.length == doctest::Approx(seconds));
    CHECK(f.steps() == steps + 2);
    // Cut and put back where it was, it is as it was.
    REQUIRE(f.dispatcher->execute({"history.undo", json::Value::object(), kUser}));
    f.sync();
    g.select({o.b});
    REQUIRE(g.cutSelection());
    f.sync();
    CHECK(f.item(o.a).fadeOut.length == 0);
    REQUIRE(g.paste(o.together, track));
    f.sync();
    CHECK(f.item(o.a).fadeOut.length == doctest::Approx(o.seconds));
    CHECK(f.item(g.selection().front()).fadeIn.length == doctest::Approx(o.seconds));
}

TEST_CASE("arrange gestures: MIDI has no fades, so an overlap with it makes none") {
    Fixture f;
    if (!f.ok) return;
    const model::Id audio = f.itemOnRow(0), midi = f.itemOnRow(0, true);
    const double end = f.item(audio).position + f.item(audio).length;
    const double fade = f.item(audio).fadeOut.length;
    REQUIRE(f.item(midi).position > end);
    const ui::Rect corner = f.rectOf(midi);
    CHECK(f.view->gestures().hit({corner.x + 8, corner.y + 2})->zone == Zone::Move);
    CHECK(f.view->gestures().hit({f.rectOf(audio).x + 8, f.rectOf(audio).y + 2})->zone ==
          Zone::FadeIn);
    moveTo(f, midi, end - 4);
    CHECK(f.item(audio).fadeOut.length == fade);
    CHECK(f.item(midi).fadeIn.length == 0);
}

TEST_CASE("arrange gestures: a generated release rings under the next score's downbeat") {
    Fixture f;
    if (!f.ok) return;
    auto command = [&](const char* name, json::Value args) {
        return requireValue(f.dispatcher->execute({name, std::move(args), kUser}));
    };
    auto track =
        command("track.add", json::Value::object({{"index", 0}, {"name", "Tines"}}))["track"]
            .asString();
    const auto write = [&](int beat) {
        auto made =
            command("music.write",
                    json::Value::object({{"track", track},
                                         {"position", beat},
                                         {"length", 8},
                                         {"source", "play(sine(pitch)*adsr(0,0,1,1),0,60,6)"}}));
        return *model::Id::parse(made["item"].asString());
    };
    const auto earlier = write(0), later = write(10);
    command("item.set", json::Value::object({{"item", earlier.str()}, {"fade_out", .04}}));
    auto v = f.view->viewport();
    v.pixelsPerSecond = 64;
    f.view->setViewport(v);
    f.sync();
    const ui::Rect r = f.rectOf(later);
    const float y = r.y + r.h / 2;
    const float d = 4 * f.beatPx();
    auto shift = [&](unsigned mods = 0) {
        f.drag({r.x + 22, y}, {r.x + 22 - d, y}, {.mods = mods});
    };
    SUBCASE("move") {
        shift();
        REQUIRE(f.item(later).position == doctest::Approx(6));
    }
    SUBCASE("duplicate") {
        shift(ui::kCtrl);
        REQUIRE(f.item(later).position == doctest::Approx(10));
        bool copied = false;
        for (const auto& e : f.app->head().items)
            if (e.value->track.str() == track && e.id != earlier && e.id != later) {
                copied = true;
                CHECK(e.value->position == doctest::Approx(6));
                CHECK(e.value->fadeIn.length == 0);
                CHECK(e.value->fadeOut.length == 0);
            }
        REQUIRE(copied);
    }
    SUBCASE("extend the opening") {
        f.drag({r.x + 2, y}, {r.x + 2 - d, y});
        REQUIRE(f.item(later).position == doctest::Approx(6));
    }
    SUBCASE("extend the tail") {
        const float x = f.rectOf(earlier).right() - 2;
        f.drag({x, y}, {x + d, y});
        REQUIRE(f.item(earlier).length == doctest::Approx(12));
    }
    SUBCASE("a warped loop ends with its score, in the second pass") {
        // The end of the audio is heard at beat 1.5 of a pass of 8, not at 2.
        const auto take = f.item(earlier).activeTake->str();
        const auto beats = [&](double n) { return f.app->head().timeMap->secondsAt(n); };
        command("item.set",
                json::Value::object({{"item", earlier.str()}, {"length", 9.5}, {"loop", true}}));
        command("take.set", json::Value::object({{"take", take}, {"start_offset", beats(6)}}));
        command("take.stretch.add",
                json::Value::object(
                    {{"take", take}, {"source_pos", beats(8)}, {"item_pos", beats(1.5)}}));
        f.sync();
        shift();
        REQUIRE(f.item(later).position == doctest::Approx(6));
    }
    SUBCASE("a cut tail meets an intact attack") {
        command("item.set", json::Value::object({{"item", earlier.str()}, {"length", 7}}));
        f.sync();
        shift();
        CHECK(f.item(earlier).fadeOut.length ==
              doctest::Approx(f.app->head().timeMap->secondsAt(1)));
        CHECK(f.item(later).fadeIn.length == f.item(earlier).fadeOut.length);
        return;
    }
    SUBCASE("an intact tail meets a cut attack") {
        command("take.set", json::Value::object(
                                {{"take", f.item(later).activeTake->str()}, {"start_offset", .2}}));
        f.sync();
        shift();
        CHECK(f.item(earlier).fadeOut.length ==
              doctest::Approx(f.app->head().timeMap->secondsAt(2)));
        CHECK(f.item(later).fadeIn.length == f.item(earlier).fadeOut.length);
        return;
    }
    SUBCASE("an intact attack meets the middle of a repeated note") {
        command("item.set",
                json::Value::object({{"item", earlier.str()}, {"length", 9}, {"loop", true}}));
        f.sync();
        shift();
        CHECK(f.item(earlier).fadeOut.length ==
              doctest::Approx(f.app->head().timeMap->secondsAt(3)));
        CHECK(f.item(later).fadeIn.length == f.item(earlier).fadeOut.length);
        return;
    }
    SUBCASE("ordinary recorded audio still crossfades after detaching") {
        command("music.detach", json::Value::object({{"item", later.str()}}));
        f.sync();
        shift();
        REQUIRE(f.item(later).position == doctest::Approx(6));
        CHECK(f.item(earlier).fadeOut.length > .04);
        CHECK(f.item(later).fadeIn.length == f.item(earlier).fadeOut.length);
        return;
    }
    CHECK(f.item(earlier).fadeOut.length == doctest::Approx(.04));
    CHECK(f.item(later).fadeIn.length == 0);
}

TEST_CASE("arrange gestures: cut edges of a score crossfade across a split") {
    Fixture f;
    if (!f.ok) return;
    auto run = [&](const char* name, json::Value args) {
        return requireValue(f.dispatcher->execute({name, std::move(args), kUser}));
    };
    auto track =
        run("track.add", json::Value::object({{"index", 0}, {"name", "Long note"}}))["track"]
            .asString();
    auto result =
        run("music.write",
            json::Value::object(
                {{"track", track}, {"length", 16}, {"source", "emit(.4*sine(221.3),0,16)"}}));
    const auto left = *model::Id::parse(result["item"].asString());
    auto split = run("item.split", json::Value::object({{"item", left.str()}, {"at", 8}}));
    const auto right = *model::Id::parse(split["right"].asString());
    auto v = f.view->viewport();
    v.pixelsPerSecond = 64;
    f.view->setViewport(v);
    f.sync();
    const auto a = f.rectOf(left), b = f.rectOf(right);
    const float d = 2 * f.beatPx(), y = b.y + b.h / 2;
    SUBCASE("slide the right half") {
        f.drag({b.x + 22, y}, {b.x + 22 - d, y});
        REQUIRE(f.item(right).position == doctest::Approx(6));
    }
    SUBCASE("extend the left edge of the right half") {
        f.drag({b.x + 2, y}, {b.x + 2 - d, y});
        REQUIRE(f.item(right).position == doctest::Approx(6));
    }
    SUBCASE("extend the tail of the left half") {
        f.drag({a.right() - 2, y}, {a.right() - 2 + d, y});
        REQUIRE(f.item(left).length == doctest::Approx(10));
    }
    SUBCASE("slide the left half") {
        f.drag({a.x + 22, y}, {a.x + 22 + d, y});
        REQUIRE(f.item(left).position == doctest::Approx(2));
    }
    CHECK(f.item(left).fadeOut.length == doctest::Approx(f.app->head().timeMap->secondsAt(2)));
    CHECK(f.item(right).fadeIn.length == doctest::Approx(f.item(left).fadeOut.length));
}

TEST_CASE(
    "arrange gestures: a double-click on empty channel space makes an empty MIDI item there") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id audio = f.itemOnRow(0), midi = f.itemOnRow(0, true);
    const ui::Rect ra = f.rectOf(audio), rm = f.rectOf(midi);
    const ui::Point empty{(ra.right() + rm.x) / 2, rm.y + rm.h / 2};
    REQUIRE_FALSE(g.hit(empty));
    const std::size_t items = f.app->head().items.size();
    auto steps = f.steps();
    f.pointer(ui::PointerEvent::Type::Down, empty, {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, empty);
    f.sync();
    REQUIRE(f.app->head().items.size() == items + 1);
    REQUIRE(f.opened.size() == 1);
    const model::Item& made = f.item(f.opened[0]);
    const model::Session& s = f.app->head();
    const int bar = s.timeMap->barBeat(s.timeMap->beatAt(f.view->timeAt(empty.x))).bar;
    CHECK(made.position == doctest::Approx(s.timeMap->beatOfBar(bar)));  // from the bar's start
    CHECK(made.length ==
          doctest::Approx(s.timeMap->beatOfBar(bar + 1) - s.timeMap->beatOfBar(bar)));
    const model::Take* take = s.takes.find(*made.activeTake);
    REQUIRE(take);
    REQUIRE(take->source);
    CHECK(take->source->kind == model::Kind::Midi);
    CHECK(s.midi.find(*take->source)->sequence.notes.empty());
    CHECK(g.selection() == std::vector<model::Id>{f.opened[0]});
    CHECK(f.steps() == steps + 1);
    // Over a range: from the start of the bar holding the start to the end.
    auto ranged = requireValue(g.newMidiItem(f.view->trackLayout().rows()[1].track, 5.0, 13.0));
    CHECK(f.item(ranged).position == doctest::Approx(4.0));
    CHECK(f.item(ranged).length == doctest::Approx(9.0));
}

TEST_CASE("arrange gestures: Ctrl+click on a fade handle cycles the fade's shape") {
    Fixture f;
    if (!f.ok) return;
    const model::Id a = f.itemOnRow(0);
    const ui::Rect r = f.rectOf(a);
    REQUIRE(f.item(a).fadeIn.shape == model::FadeShape::Linear);
    auto steps = f.steps();
    f.click({r.x + 3, r.y + 3}, {.mods = ui::kCtrl});
    CHECK(f.item(a).fadeIn.shape == model::FadeShape::Slow);
    CHECK(f.steps() == steps + 1);
    f.click({r.x + 3, r.y + 3}, {.mods = ui::kCtrl});
    CHECK(f.item(a).fadeIn.shape == model::FadeShape::Fast);
    CHECK(f.item(a).fadeOut.shape == model::FadeShape::Linear);  // the other end untouched
}

TEST_CASE("cursors: an item's ends and fade corners, a locked item, a move, a row's lower edge") {
    Fixture f;
    if (!f.ok) return;
    using C = ui::Cursor;
    const model::Id a = f.itemOnRow(0);
    const ui::Rect r = f.rectOf(a);
    REQUIRE(r.w > 60);
    auto over = [&](ui::Point p) {
        f.pointer(ui::PointerEvent::Type::Move, p);
        return f.root->cursor();
    };
    const ui::Point body{r.x + r.w / 2, r.y + r.h / 2};
    const ui::Point right{r.right() - 2, r.y + r.h / 2}, left{r.x + 2, r.y + r.h / 2};
    const ui::Point fadeIn{r.x + 3, r.y + 3}, fadeOut{r.right() - 3, r.y + 3};
    CHECK(over(body) == C::Arrow);
    CHECK(over(right) == C::ResizeHorizontal);
    CHECK(over(left) == C::ResizeHorizontal);
    CHECK(over(fadeIn) == C::ResizeHorizontal);
    CHECK(over(fadeOut) == C::ResizeHorizontal);
    CHECK(over({r.x + r.w / 2, f.view->lanesRect().bottom() - 2}) == C::Arrow);  // empty lanes
    // A locked item is not trimmed or faded, and says so.
    auto lock = [&](bool on) {
        REQUIRE(f.dispatcher->execute({"item.set",
                                       json::parse(R"({"item":")" + a.str() + R"(","locked":)" +
                                                   (on ? "true" : "false") + "}")
                                           .value(),
                                       kUser}));
        f.sync();
    };
    lock(true);
    CHECK(over(right) == C::Arrow);
    CHECK(over(fadeIn) == C::Arrow);
    lock(false);
    CHECK(over(right) == C::ResizeHorizontal);
    // A press on the body is still a click; once it moves, the item moves.
    // (A drag given up, as when the window loses the pointer: the gesture is
    // cancelled and the root lets go of it.)
    auto cancel = [&](ui::Point at) {
        f.pointer(ui::PointerEvent::Type::Cancel, at);
        f.root->capture(nullptr);
        f.sync();
    };
    const auto steps = f.steps();
    f.pointer(ui::PointerEvent::Type::Down, body);
    CHECK(f.root->cursor() == C::Arrow);
    f.pointer(ui::PointerEvent::Type::Move, {body.x + 30, body.y});
    CHECK(f.root->cursor() == C::Move);
    cancel({body.x + 30, body.y});
    CHECK(f.steps() == steps);
    CHECK(over(body) == C::Arrow);
    // A trim keeps its cursor while the pointer is away from the edge.
    f.pointer(ui::PointerEvent::Type::Down, right);
    f.pointer(ui::PointerEvent::Type::Move, {right.x - 40, right.y + 50});
    CHECK(f.root->cursor() == C::ResizeHorizontal);
    cancel({right.x - 40, right.y + 50});
    CHECK(f.steps() == steps);
    // The track panel: a row's lower edge sets its height.
    const ui::Node* row = f.view->tcpPanel().rowNode(f.view->trackLayout().rows()[0].track);
    REQUIRE(row);
    const ui::Rect rb = row->bounds();
    using G = views::TcpRowGeometry;
    CHECK(over({rb.x + 100, rb.bottom() - 2}) == C::ResizeVertical);
    CHECK(over({rb.x + 100, rb.y + (G::kMixTop + G::kCellHeight + G::kLinkTop) / 2}) == C::Arrow);
}

TEST_CASE("a drag held at the lanes' edge scrolls the view and takes the item with it") {
    Fixture f;
    if (!f.ok) return;
    using T = ui::PointerEvent::Type;
    using views::ArrangeView;
    auto& g = f.view->gestures();
    const model::Id a = f.itemOnRow(0);
    const ui::Rect r = f.rectOf(a);
    const ui::Rect lanes = f.view->lanesRect();
    const ui::Point body{r.x + r.w / 2, r.y + r.h / 2};
    const double position = f.item(a).position;
    const double start = f.view->viewport().startSeconds;
    // In the middle of the lanes a drag scrolls nothing, however long it waits.
    f.pointer(T::Down, body);
    f.pointer(T::Move, {body.x + 40, body.y});
    CHECK_FALSE(f.view->autoScrolling());
    CHECK_FALSE(f.view->autoScroll(1.0));
    CHECK(f.view->viewport().startSeconds == start);
    // Held in the zone at the right edge it scrolls on, and the item, still
    // under the pointer, is further along the timeline each time.
    const ui::Point edge{lanes.right() - 4, body.y};
    // How far (beats) the item in hand is from where the pointer holds it:
    // no more than half of what is between two lines of the grid, which is a
    // whole bar where the step doesn't divide the bar (3/4 from bar 35 on).
    const auto beatAt = [&](float x) { return f.app->head().timeMap->beatAt(f.view->timeAt(x)); };
    const double grab = beatAt(body.x) - position;
    const auto pinned = [&](ui::Point pointer) {
        return position + g.dragInfo().beats - (beatAt(pointer.x) - grab);
    };
    const auto snapped = [&](ui::Point pointer) {
        const auto& map = *f.app->head().timeMap;
        const double bar = map.barLength(map.barBeat(beatAt(pointer.x) - grab).bar);
        const double step = g.gridBeats();
        return (step > 1 && std::fmod(bar, step) != 0 ? bar : step) / 2;
    };
    f.pointer(T::Move, edge);
    REQUIRE(f.view->autoScrolling());
    CHECK(std::abs(pinned(edge)) <= snapped(edge));
    const double before = g.dragInfo().beats;
    CHECK(f.view->autoScroll(0.5));
    const double once = f.view->viewport().startSeconds;
    CHECK(once > start);
    CHECK(g.dragInfo().beats > before);
    // The item stayed under the pointer: it moved by what the view scrolled,
    // many grid steps.
    CHECK(g.dragInfo().beats - before > 10 * g.gridBeats());
    CHECK(std::abs(pinned(edge)) <= snapped(edge));
    CHECK(f.view->autoScroll(0.5));
    CHECK(f.view->viewport().startSeconds > once);
    // Further out is faster: the same time scrolls more.
    const double near = f.view->viewport().startSeconds;
    f.pointer(T::Move, {lanes.right() + 60, body.y});
    CHECK(f.view->autoScroll(0.5));
    CHECK(f.view->viewport().startSeconds - near > near - once);
    CHECK(std::abs(pinned({lanes.right() + 60, body.y})) <= snapped({lanes.right() + 60, body.y}));
    // The loop's pass steps it by the time since the pass before, and by no
    // more than the cap: a frame that stalled for two seconds is a short
    // step, not a jump. The first pass of a scroll only starts the clock.
    {
        using namespace std::chrono;
        const steady_clock::time_point t0{hours(1)};
        const double s0 = f.view->viewport().startSeconds;
        f.view->poll(true, t0);
        CHECK(f.view->viewport().startSeconds == s0);
        f.view->poll(true, t0 + milliseconds(25));
        const double step = f.view->viewport().startSeconds - s0;
        CHECK(step > 0);
        f.view->poll(true, t0 + milliseconds(25) + seconds(2));
        CHECK(f.view->viewport().startSeconds - s0 == doctest::Approx(3 * step));
    }
    // Back inside, it stops; the drop lands where the pointer is.
    f.pointer(T::Move, {lanes.x + lanes.w / 2, body.y});
    CHECK_FALSE(f.view->autoScrolling());
    const double held = f.view->viewport().startSeconds;
    CHECK_FALSE(f.view->autoScroll(1.0));
    CHECK(f.view->viewport().startSeconds == held);
    const double delta = g.dragInfo().beats;
    const auto steps = f.steps();
    f.pointer(T::Up, {lanes.x + lanes.w / 2, body.y});
    f.sync();
    CHECK(f.steps() == steps + 1);
    CHECK(f.item(a).position == doctest::Approx(position + delta));
    CHECK(f.view->timeAt(lanes.x + lanes.w / 2) >
          f.app->head().timeMap->secondsAt(position) + 1.0);  // it went past the old view
    CHECK_FALSE(f.view->autoScrolling());

    // At the left edge of a view already at the project's start there is
    // nothing to scroll: no move, and no frames asked for.
    views::Viewport home = f.view->viewport();
    home.startSeconds = 0;
    f.view->setViewport(home);
    f.root->frame(false);
    const model::Id other = f.itemOnRow(1);  // still near the start
    const ui::Rect r2 = f.rectOf(other);
    REQUIRE(f.view->lanesRect().contains({r2.x + r2.w / 2, r2.y + r2.h / 2}));
    f.pointer(T::Down, {r2.x + r2.w / 2, r2.y + r2.h / 2});
    f.pointer(T::Move, {lanes.x + 3, r2.y + r2.h / 2});
    CHECK(f.view->autoScrolling());
    CHECK_FALSE(f.view->autoScroll(1.0));
    CHECK(f.view->viewport().startSeconds == 0);
    f.pointer(T::Cancel, {lanes.x + 3, r2.y + r2.h / 2});
    f.root->capture(nullptr);
    CHECK_FALSE(f.view->autoScrolling());  // a drag given up scrolls no more

    // Rows: with more tracks than fit, a move held at the bottom scrolls
    // down; a trim, which stays on its row, does not.
    f.view->trackLayout().setGlobalHeight(200);
    f.root->frame(false);
    const ui::Rect tall = f.rectOf(other);
    const ui::Rect lanes2 = f.view->lanesRect();
    const ui::Point mid{tall.x + tall.w / 2, tall.y + tall.h / 2};
    REQUIRE(f.view->viewport().scrollY == 0);
    f.pointer(T::Down, mid);
    f.pointer(T::Move, {mid.x, lanes2.bottom() - 3});
    REQUIRE(f.view->autoScrolling());
    CHECK(f.view->autoScroll(0.25));
    CHECK(f.view->viewport().scrollY > 0);
    f.pointer(T::Cancel, {mid.x, lanes2.bottom() - 3});
    f.root->capture(nullptr);
    f.sync();
    views::Viewport top = f.view->viewport();
    top.scrollY = 0;
    f.view->setViewport(top);
    f.root->frame(false);
    const ui::Rect again = f.rectOf(other);
    f.pointer(T::Down, {again.right() - 2, again.y + again.h / 2});
    f.pointer(T::Move, {again.right() - 30, lanes2.bottom() - 3});
    CHECK_FALSE(f.view->autoScrolling());
    f.pointer(T::Cancel, {again.right() - 30, lanes2.bottom() - 3});
    f.root->capture(nullptr);
}

TEST_CASE("the view may scroll, zoom or play on under a drag: what is in hand stays put") {
    Fixture f;
    if (!f.ok) return;
    using T = ui::PointerEvent::Type;
    auto& g = f.view->gestures();
    const model::Id a = f.itemOnRow(0);
    const ui::Rect r = f.rectOf(a);
    const ui::Point body{r.x + r.w / 2, r.y + r.h / 2};
    const double position = f.item(a).position;
    const auto beatAt = [&](float x) { return f.app->head().timeMap->beatAt(f.view->timeAt(x)); };
    const double grab = beatAt(body.x) - position;
    // How far (beats) the item in hand is from where the pointer holds it.
    const ui::Point to{body.x + 60, body.y};
    const auto pinned = [&] {
        return std::abs(position + g.dragInfo().beats - (beatAt(to.x) - grab));
    };
    const auto wheel = [&](float y, unsigned mods) {
        ui::PointerEvent e;
        e.type = T::Wheel;
        e.pos = to;
        e.wheelY = y;
        e.mods = mods;
        f.root->pointer(e);
    };
    f.pointer(T::Down, body);
    f.pointer(T::Move, to);
    REQUIRE(pinned() <= g.gridBeats() / 2);
    SUBCASE("a wheel scroll") {
        const double before = g.dragInfo().beats, start = f.view->viewport().startSeconds;
        wheel(-4, ui::kShift);
        REQUIRE(f.view->viewport().startSeconds > start);
        CHECK(g.dragInfo().beats > before + 1);
        CHECK(pinned() <= g.gridBeats() / 2);
    }
    SUBCASE("a zoom") {
        f.view->setPlayhead(0);
        const double before = f.view->viewport().pixelsPerSecond;
        wheel(-2, 0);  // out: the pointer's beat moves later, away from the start
        REQUIRE(f.view->viewport().pixelsPerSecond < before);
        CHECK(pinned() <= g.gridBeats() / 2);
    }
    SUBCASE("the song playing out of view, which waits for the drop to be followed") {
        REQUIRE(f.view->follow() == views::Follow::Page);
        const views::Viewport view = f.view->viewport();
        const double before = g.dragInfo().beats;
        const double far = f.view->timeAt(f.view->lanesRect().right()) + 5;
        f.view->setPlayhead(far);
        CHECK(f.view->viewport().startSeconds == view.startSeconds);
        CHECK(g.dragInfo().beats == before);
        f.pointer(T::Up, to);
        f.sync();
        CHECK(f.item(a).position == doctest::Approx(position + before));
        f.view->setPlayhead(far + 0.01);
        CHECK(f.view->viewport().startSeconds > view.startSeconds);
        return;
    }
    const double delta = g.dragInfo().beats;
    f.pointer(T::Up, to);
    f.sync();
    CHECK(f.item(a).position == doctest::Approx(position + delta));
}

TEST_CASE("a press on a frozen track's item selects it") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id a = f.itemOnRow(0), b = f.itemOnRow(1);
    const auto press = [&](model::Id item) {
        const ui::Rect r = f.rectOf(item);
        f.click({r.x + r.w / 2, r.y + r.h / 2});
    };
    press(a);
    REQUIRE(g.selection() == std::vector<model::Id>{a});
    REQUIRE(f.dispatcher->execute(
        {"track.freeze", json::Value::object({{"track", f.item(b).track.str()}}), kUser}));
    f.sync();
    press(b);
    CHECK(g.selection() == std::vector<model::Id>{b});
}

TEST_CASE("dragging a selected item gives the keys back to the items") {
    Fixture f;
    if (!f.ok) return;
    const model::Id item = f.itemOnRow(0);
    views::Selection& selection = f.view->selection();
    f.view->gestures().select({item});
    selection.selectTracks({f.item(item).track});  // Delete would remove the track
    const ui::Rect r = f.rectOf(item);
    const ui::Point from{r.x + r.w / 2, r.y + r.h / 2};
    f.drag(from, {from.x + 2 * f.beatPx(), from.y});
    CHECK(selection.focusOn(views::Selection::Focus::Items));
    CHECK(selection.items() == std::vector<model::Id>{item});
}

TEST_CASE("a click on empty lane space seeks to the time that was pressed") {
    Fixture f;
    if (!f.ok) return;
    using T = ui::PointerEvent::Type;
    const ui::Rect lanes = f.view->lanesRect();
    const ui::Point empty{lanes.right() - 200, f.view->rowRect(0).y + 10};
    REQUIRE_FALSE(f.view->gestures().hit(empty));
    const double pressed = f.view->timeAt(empty.x);
    f.pointer(T::Down, empty);
    f.view->setPlayhead(f.view->timeAt(lanes.right()) + 5);  // a page on, while playing
    f.pointer(T::Up, empty);
    REQUIRE(f.seeks.size() == 1);
    CHECK(f.seeks[0] == doctest::Approx(pressed));
}

TEST_CASE("left trim moves every take offset at its own play rate in one undo step") {
    Fixture f;
    REQUIRE(f.ok);
    std::optional<model::Id> id;
    for (const auto& entry : f.app->head().items)
        if (entry.value->takes.size() == 2) id = entry.id;
    REQUIRE(id);
    const auto takes = f.item(*id).takes;
    REQUIRE(f.dispatcher->execute(
        {"take.set", json::parse(R"({"take":")" + takes[1].str() + R"(","playrate":2})").value(),
         kUser}));
    f.sync();
    const auto before = f.app->head();
    const auto span = model::itemSpan(before, f.item(*id));
    const auto steps = f.steps();
    const auto rect = f.rectOf(*id);
    f.drag({rect.x + 2, rect.y + rect.h / 2}, {rect.x + 10, rect.y + rect.h / 2});
    REQUIRE(f.steps() == steps + 1);
    const double delta = model::itemSpan(f.app->head(), f.item(*id)).startSec - span.startSec;
    REQUIRE(delta > 0);
    for (auto take : takes)
        CHECK(f.app->head().takes.find(take)->startOffset ==
              doctest::Approx(before.takes.find(take)->startOffset +
                              delta * before.takes.find(take)->playrate));
    REQUIRE(f.dispatcher->execute({"history.undo", json::Value::object(), kUser}));
    for (auto take : takes)
        CHECK(f.app->head().takes.find(take)->startOffset == before.takes.find(take)->startOffset);
}

TEST_CASE("a trim moves the same edge of every selected item, audio and MIDI, in one step") {
    Fixture f;
    REQUIRE(f.ok);
    const model::Id audio = f.itemOnRow(0), midi = f.itemOnRow(1, true);
    f.view->gestures().select({audio, midi});
    const double len0 = f.item(audio).length, len1 = f.item(midi).length;
    const double pos0 = f.item(audio).position, pos1 = f.item(midi).position;
    const float step = f.beatPx();
    auto steps = f.steps();
    ui::Rect r = f.rectOf(audio);
    f.drag({r.right() - 2, r.y + r.h / 2}, {r.right() - 2 - 2 * step, r.y + r.h / 2});
    CHECK(f.steps() == steps + 1);
    const double cut = len0 - f.item(audio).length;
    CHECK(cut > 0);
    CHECK(f.item(midi).length == doctest::Approx(len1 - cut));
    // The start, from the MIDI item's edge: both start later by the same beats.
    steps = f.steps();
    r = f.rectOf(midi);
    f.drag({r.x + 2, r.y + r.h / 2}, {r.x + 2 + step, r.y + r.h / 2});
    CHECK(f.steps() == steps + 1);
    const double d = f.item(midi).position - pos1;
    CHECK(d > 0);
    CHECK(f.item(audio).position == doctest::Approx(pos0 + d));
}

TEST_CASE("the left edge extends an item before its material; slip goes both ways") {
    Fixture f;
    REQUIRE(f.ok);
    for (bool midi : {false, true}) {
        CAPTURE(midi);
        model::Id id = f.itemOnRow(0, midi);
        // Somewhere with room before it: two bars in, the offset at zero.
        REQUIRE(f.dispatcher->execute(
            {"item.move", json::parse(R"({"item":")" + id.str() + R"(","position":8})").value(),
             kUser}));
        REQUIRE(f.dispatcher->execute(
            {"take.set",
             json::parse(R"({"take":")" + f.item(id).activeTake->str() + R"(","start_offset":0})")
                 .value(),
             kUser}));
        f.sync();
        const auto before = f.app->head();
        const double start = model::itemSpan(before, f.item(id)).startBeat;
        const double end = model::itemEndBeat(before, f.item(id));
        auto rect = f.rectOf(id);
        // The left edge two beats earlier: longer, starting earlier, the
        // material where it was (silence first).
        const auto steps = f.steps();
        f.drag({rect.x + 2, rect.y + rect.h / 2},
               {rect.x + 2 - 2 * f.beatPx(), rect.y + rect.h / 2});
        REQUIRE(f.steps() == steps + 1);
        const model::Session& s = f.app->head();
        CHECK(model::itemSpan(s, f.item(id)).startBeat == doctest::Approx(start - 2));
        CHECK(model::itemEndBeat(s, f.item(id)) == doctest::Approx(end));
        const double offset = s.takes.find(*f.item(id).activeTake)->startOffset;
        CHECK(offset < 0);
        CHECK(offset ==
              doctest::Approx(
                  midi ? -2.0 : -(s.timeMap->secondsAt(start) - s.timeMap->secondsAt(start - 2))));
        // Slip right: the material moves later under the item (silence first).
        rect = f.rectOf(id);
        const ui::Point mid{rect.x + rect.w / 2, rect.y + rect.h / 2};
        f.drag(mid, {mid.x + f.beatPx(), mid.y}, {.mods = ui::kAlt});
        REQUIRE(f.steps() == steps + 2);
        CHECK(f.app->head().takes.find(*f.item(id).activeTake)->startOffset < offset);
    }
}

namespace {
const model::Take& taken(const Fixture& f, model::Id take) {
    return *f.app->head().takes.find(take);
}
}  // namespace

TEST_CASE("audio warp handles are dragged in any pass of a loop") {
    Fixture f;
    if (!f.ok) return;
    const auto item = f.itemOnRow(0);
    const auto take = *f.item(item).activeTake;
    const auto run = [&](const char* name, json::Value args) {
        REQUIRE(f.dispatcher->execute({name, std::move(args), kUser}));
    };
    run("take.set", json::Value::object({{"take", take.str()}, {"start_offset", 0}}));
    run("item.set", json::Value::object({{"item", item.str()}, {"loop", true}}));
    const double pass = model::loopSeconds(f.app->head(), f.item(item), taken(f, take));
    REQUIRE(pass > 1);
    const auto span = model::itemSpan(f.app->head(), f.item(item));
    run("item.set",
        json::Value::object({{"item", item.str()},
                             {"length", f.app->head().timeMap->beatAt(span.startSec + 2.5 * pass) -
                                            span.startBeat}}));
    run("take.hits.set",
        json::Value::object({{"take", take.str()}, {"positions", *json::parse("[0.3]")}}));
    run("take.stretch.add",
        json::Value::object({{"take", take.str()}, {"source_pos", .7}, {"item_pos", .6}}));
    const auto drag = [&](double from, double to) {
        auto viewport = f.view->viewport();
        viewport.pixelsPerSecond = 150;
        viewport.startSeconds = span.startSec + from - 1;
        f.view->setViewport(viewport);
        f.sync();
        const float y = f.rectOf(item).y + 25;
        const auto steps = f.steps();
        f.drag({f.view->xAt(span.startSec + from), y}, {f.view->xAt(span.startSec + to), y},
               {.mods = ui::kShift});
        CHECK(f.steps() == steps + 1);
        f.sync();
    };
    drag(pass + .6, pass + .7);
    REQUIRE(taken(f, take).stretchMarkers.size() == 3);
    CHECK(taken(f, take).stretchMarkers[1].itemPos == doctest::Approx(.7).epsilon(.002));
    // A hit of the third pass gets a marker, which every pass has.
    drag(2 * pass + .3, 2 * pass + .25);
    REQUIRE(taken(f, take).stretchMarkers.size() == 4);
    CHECK(taken(f, take).stretchMarkers[1].sourcePos == doctest::Approx(.3));
    CHECK(taken(f, take).stretchMarkers[1].itemPos == doctest::Approx(.25).epsilon(.002));
    CHECK(taken(f, take).stretchMarkers[3].itemPos == doctest::Approx(pass));
}

TEST_CASE("audio warp handles drag once and render hits on the waveform") {
    Fixture f;
    if (!f.ok) return;
    const auto item = f.itemOnRow(0);
    const auto take = *f.item(item).activeTake;
    auto set = json::Value::object({{"item", item.str()}, {"loop", false}});
    REQUIRE(f.dispatcher->execute({"item.set", set, kUser}));
    auto hits =
        json::Value::object({{"take", take.str()}, {"positions", *json::parse("[0.4,0.7,1.1]")}});
    REQUIRE(f.dispatcher->execute({"take.hits.set", hits, kUser}));
    auto anchor = json::Value::object({{"take", take.str()}, {"source_pos", .7}, {"item_pos", .6}});
    REQUIRE(f.dispatcher->execute({"take.stretch.add", anchor, kUser}));
    auto viewport = f.view->viewport();
    viewport.pixelsPerSecond = 150;
    f.view->setViewport(viewport);
    f.sync();
    const auto rect = f.rectOf(item);
    const double start = model::itemSpan(f.app->head(), f.item(item)).startSec;
    const auto steps = f.steps();
    f.drag({f.view->xAt(start + .6), rect.y + 25}, {f.view->xAt(start + .7), rect.y + 25},
           {.mods = ui::kShift});
    CHECK(f.app->head().takes.find(take)->stretchMarkers[1].itemPos == doctest::Approx(.7));
    CHECK(f.steps() == steps + 1);
    if (const char* out = std::getenv("SUPPLE_SCREENSHOT_DIR")) {
        REQUIRE(gui::writePng(std::filesystem::path(out) / "audio-warp.png", f.root->readBack()));
        // Keep a portable one-item scene for a full-app render after this fixture
        // and its private media directory have been removed.
        model::EditTxn snapshot(model::Session::create(), 1);
        model::Track track;
        track.parent = model::kMaster;
        const auto trackId = snapshot.create(track);
        snapshot.modify<model::Track>(model::kMaster,
                                      [&](auto& master) { master.children.push_back(trackId); });
        auto tk = *f.app->head().takes.find(take);
        auto source = *f.app->head().media.find(*tk.source);
        const auto file = std::filesystem::path(out) / "warp-source.wav";
        std::filesystem::copy_file(f.app->mediaDir() / source.path, file,
                                   std::filesystem::copy_options::overwrite_existing);
        source.path = file.string();
        tk.source = snapshot.create(source);
        const auto takeId = snapshot.create(tk);
        auto it = f.item(item);
        it.track = trackId;
        it.takes = {takeId};
        it.activeTake = takeId;
        snapshot.create(it);
        auto project = requireValue(snapshot.commit());
        REQUIRE(writeFileAtomic(std::filesystem::path(out) / "warp-project.json",
                                model::serializeProject(project)));
    }
}
