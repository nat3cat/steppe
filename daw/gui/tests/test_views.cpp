// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The arrange view (docs/specs/gui-arrange.md) over a real session built through the
// command bus (the same commands an agent uses), drawn offscreen: golden
// images for the ruler and the item states, and scripted tests for zoom,
// alignment, the playhead overlay and virtualization.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "generated_media.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "meter_feed.h"
#include "supple/engine/app.h"
#include "supple/gui/gl_api.h"
#include "supple/gui/png.h"
#include "supple/model/session.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/launcher.h"
#include "supple/views/mouse_map.h"
#include "test_support.h"
#include "ui_persistence.h"
#include "views_fixture.h"

using namespace supple;
using namespace supple::gui::test::arrangement;

namespace {

// The time of the arrangement's passes here: no test in this file holds a
// drag at an edge, and a forced pass is not throttled, so one time serves.
constexpr std::chrono::steady_clock::time_point kPass{std::chrono::hours(1)};

}  // namespace

TEST_CASE("the arrange view draws every strip's items where the engine plays them") {
    Gl& g = gl();
    if (!g.ok) {
        MESSAGE("skipped: no offscreen GL");
        return;
    }
    Session& s = session6();
    if (!s.app) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    views::Viewport v;
    v.startSeconds = 0;
    v.pixelsPerSecond = 12;  // 768 px ≈ 64 s: the audio and MIDI items
    arrange->setViewport(v);
    settle(root, arrange->lanes());
    CHECK(arrange->lanes().stats().rows == 6);
    CHECK(arrange->lanes().stats().items == 12);  // an audio and a MIDI item per strip
    CHECK(arrange->lanes().stats().notes == 6 * 64);
    CHECK(arrange->lanes().stats().columns > 6 * 300);
    CHECK(arrange->lanes().stats().fades == 12);  // fade-in and fade-out per audio item
    CHECK(s.peaks->stats().built == 6);
    CHECK(arrange->trackLayout().rowCount() == 6);
}

TEST_CASE("which bars the ruler labels does not change as the view scrolls") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    // Zoomed out until a label cannot go on every bar, the labelled bars
    // were picked by what fitted after the first one on screen: a scroll of
    // a few pixels moved that start and the picks flickered. (The choice may
    // change when bars of another tempo or meter come into view: the session
    // has both from bar 33. These scrolls stay short of that.)
    for (double pps : {3.0, 6.0, 9.0, 14.0}) {
        std::map<int, bool> labelled;  // each bar seen: labelled or not
        int stride = 0;
        for (double start : {0.0, 0.13, 0.37, 0.81, 1.3, 1.77, 2.9}) {
            views::Viewport v;
            v.startSeconds = start;
            v.pixelsPerSecond = pps;
            arrange->setViewport(v);
            root.damageAll();
            root.frame(false);
            const std::vector<int>& bars = arrange->rulerStats().labelledBars;
            INFO("pps " << pps << " start " << start);
            REQUIRE(bars.size() > 2);
            CHECK(arrange->rulerStats().minBarSlack >= 0.0f);
            if (stride == 0) stride = bars[1] - bars[0];
            for (std::size_t i = 1; i < bars.size(); ++i) CHECK(bars[i] - bars[i - 1] == stride);
            for (int bar = bars.front() + 1; bar < bars.back(); ++bar) {
                const bool now = std::find(bars.begin(), bars.end(), bar) != bars.end();
                const auto [it, added] = labelled.emplace(bar, now);
                if (!added) CHECK(it->second == now);
            }
        }
        CHECK(stride > (pps < 10 ? 1 : 0));
    }
}

TEST_CASE("smooth following moves the picture in whole pixels, so nothing in it shimmers") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    Session& s = session6();
    views::Transport transport;
    auto owned = std::make_unique<views::ArrangeView>(*s.peaks, s.resolve(),
                                                      [&transport] { return transport; });
    views::ArrangeView* arrange = owned.get();
    arrange->show(s.app->head());
    root.setContent(std::move(owned));
    arrange->setFollow(views::Follow::Continuous);
    views::Viewport v;
    v.pixelsPerSecond = 37;  // waveforms in view, a label on every bar
    arrange->setViewport(v);
    root.frame(false);
    const double ratio = static_cast<double>(root.pixelRatio());
    const double half = static_cast<double>(arrange->lanesRect().w) / 2 / v.pixelsPerSecond;
    auto shot = [&](double seconds) {
        transport.playing = true;
        transport.seconds = seconds;
        arrange->poll(true, kPass);
        root.damageAll();
        root.frame(false);
        return root.readBack();
    };
    // Frames at 60 per second of playback: the view moves 37/60 of a unit at a time.
    // Every waveform in view first: one that arrives part way through would
    // differ from the first frame for a reason that is not scrolling.
    const double from = half + 3.0;
    (void)shot(from);
    settle(root, arrange->lanes());
    const gui::Image first = shot(from);
    const double firstStart = arrange->viewport().startSeconds;
    REQUIRE(firstStart > 0);
    // The ruler and the lanes, less a margin at each side for what scrolls in
    // and for what does not scroll: an item that begins before the view keeps
    // its label at the view's left edge.
    const ui::Rect ruler = arrange->ruler().bounds(), lanes = arrange->lanesRect();
    const int x0 = static_cast<int>((lanes.x + 120) * root.pixelRatio());
    const int x1 = static_cast<int>((lanes.right() - 60) * root.pixelRatio());
    const int y0 = static_cast<int>(ruler.y * root.pixelRatio());
    const int y1 = static_cast<int>(lanes.bottom() * root.pixelRatio());
    for (int k = 1; k <= 12; ++k) {
        const gui::Image next = shot(from + k / 60.0);
        const double moved = (arrange->viewport().startSeconds - firstStart) * v.pixelsPerSecond *
                             ratio;  // device pixels
        INFO("frame " << k << " moved " << moved);
        CHECK(moved == doctest::Approx(std::round(moved)));
        const int dx = static_cast<int>(std::lround(moved));
        std::size_t differ = 0, compared = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1 - dx; ++x) {
                const std::size_t a = 4 * (static_cast<std::size_t>(y) * first.width + x + dx);
                const std::size_t b = 4 * (static_cast<std::size_t>(y) * next.width + x);
                ++compared;
                if (std::memcmp(&first.rgba[a], &next.rgba[b], 3) != 0) ++differ;
            }
        CHECK(compared > 0);
        // A rasterizer may resolve a stray antialiased edge differently at the
        // new offset (macOS showed 2 pixels); a fractional scroll changes
        // hundreds to thousands of them (about 600 to 3200 here).
        CHECK(differ <= 16);
    }
}

TEST_CASE("rows and items outside the viewport are not drawn") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    arrange->trackLayout().setGlobalHeight(150);
    views::Viewport v;
    v.startSeconds = 40;  // the MIDI items only (bar 21 = 40 s at 120 BPM)
    v.pixelsPerSecond = 40;
    v.scrollY = 1e6f;  // clamped to the bottom: only the last rows show
    arrange->setViewport(v);
    settle(root, arrange->lanes());
    CHECK(arrange->lanes().stats().rows >= 1);
    CHECK(arrange->lanes().stats().rows < 6);  // the top rows scrolled away
    CHECK(arrange->lanes().stats().items > 0);
    CHECK(arrange->lanes().stats().notes > 0);
    CHECK(arrange->lanes().stats().columns == 0);  // the audio items end before 40 s
    CHECK(arrange->rowRect(0).bottom() <= arrange->lanesRect().y);  // row 1 is gone
}

TEST_CASE("the ruler adapts its tick density to the zoom without overlapping labels") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    auto frame = [&](double pps) {
        views::Viewport v;
        v.startSeconds = 0;
        v.pixelsPerSecond = pps;
        arrange->setViewport(v);
        root.damageAll();
        root.frame(false);
        return arrange->rulerStats();
    };
    const views::RulerStats bars = frame(4);     // out: bars only
    const views::RulerStats beats = frame(160);  // in: beats labelled
    const views::RulerStats subs = frame(400);   // closer: sub-beat ticks
    CHECK(bars.beatLabels == 0);
    CHECK(bars.subTicks == 0);
    CHECK(bars.barLabels > 2);
    CHECK(beats.beatLabels > 0);
    CHECK(subs.subTicks > beats.subTicks);
    // No two labels can touch: every gap clears the previous label's width by
    // at least the 12-unit gap the ruler enforces.
    CHECK(bars.minBarSlack >= 0.0f);
    CHECK(beats.minBarSlack >= 0.0f);
    CHECK(subs.minBarSlack >= 0.0f);
    CHECK(bars.minTimeSlack >= 0.0f);
    CHECK(beats.minTimeSlack >= 0.0f);
    CHECK(subs.minTimeSlack >= 0.0f);
    CHECK(bars.minTimeLabelGap > 30.0f);
    CHECK(subs.minTimeLabelGap > 30.0f);
}

TEST_CASE("the ruler shows the tempo and meter changes the session carries") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = session6();
    const time::TimeMap& tm = *s.app->head().timeMap;
    REQUIRE(tm.tempo().size() == 2);
    CHECK(tm.tempo()[1].bpm == doctest::Approx(140.0));
    CHECK(tm.tempo()[1].beat == doctest::Approx(128.0));
    // Bar 35 (the meter change) is where the 3/4 begins.
    const auto meter = tm.meterAt(35);
    CHECK(meter.numerator == 3);
    CHECK(meter.denominator == 4);
    CHECK(tm.meterAt(34).numerator == 4);
}

TEST_CASE(
    "wheel zoom anchors at the project cursor while the view follows it, else under the "
    "pointer; keys at the playhead") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    views::Viewport v;
    v.startSeconds = 40;
    v.pixelsPerSecond = 40;
    arrange->setFollow(views::Follow::Page);  // the default
    arrange->setViewport(v);
    arrange->setPlayhead(50);
    root.damageAll();
    root.frame(false);
    const double before = arrange->viewport().pixelsPerSecond;
    const double time = arrange->timeAt(600);
    ui::PointerEvent wheel{ui::PointerEvent::Type::Wheel, {600, 300}};  // anywhere on the lanes
    wheel.wheelY = 1;
    // Following (by page, the default): the cursor stays where it is on
    // screen, wherever the pointer is.
    const float cursorX = arrange->playheadX();
    root.pointer(wheel);
    CHECK(arrange->viewport().pixelsPerSecond == doctest::Approx(before * 1.25));
    CHECK(arrange->playheadX() == doctest::Approx(static_cast<double>(cursorX)).epsilon(0.001));
    CHECK(arrange->timeAt(600) != doctest::Approx(time).epsilon(0.001));
    wheel.wheelY = -1;  // and back out
    root.pointer(wheel);
    CHECK(arrange->viewport().pixelsPerSecond == doctest::Approx(before));
    CHECK(arrange->playheadX() == doctest::Approx(static_cast<double>(cursorX)).epsilon(0.001));
    // Smooth following holds the cursor too.
    arrange->setFollow(views::Follow::Continuous);
    root.pointer(wheel);
    CHECK(arrange->viewport().pixelsPerSecond == doctest::Approx(before * 0.8));
    CHECK(arrange->playheadX() == doctest::Approx(static_cast<double>(cursorX)).epsilon(0.001));
    wheel.wheelY = 1;
    root.pointer(wheel);
    // Following off: the time under the mouse pointer stays put.
    arrange->setFollow(views::Follow::Off);
    wheel.wheelY = 1;
    root.pointer(wheel);
    CHECK(arrange->viewport().pixelsPerSecond == doctest::Approx(before * 1.25));
    CHECK(arrange->timeAt(600) == doctest::Approx(time).epsilon(0.001));
    wheel.wheelY = -1;
    root.pointer(wheel);
    CHECK(arrange->viewport().pixelsPerSecond == doctest::Approx(before));
    // A cursor off screen cannot be held in place: the pointer anchors, as it
    // does with following off.
    arrange->setFollow(views::Follow::Page);
    arrange->setPlayhead(5);  // the view pages to it; scroll it away again
    arrange->setViewport(v);  // far left of the view (it starts at 40 s)
    root.frame(false);
    REQUIRE(arrange->playheadX() < arrange->lanesRect().x);
    wheel.wheelY = 1;
    root.pointer(wheel);
    CHECK(arrange->timeAt(600) == doctest::Approx(time).epsilon(0.001));
    arrange->setPlayhead(50);
    const float playhead = arrange->playheadX();
    arrange->zoomStep(true);
    CHECK(arrange->playheadX() == doctest::Approx(static_cast<double>(playhead)));
}

TEST_CASE("zooming back in returns the anchor to where the timeline's start pulled it from") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    views::Viewport v;
    v.startSeconds = 40;
    v.pixelsPerSecond = 40;
    arrange->setFollow(views::Follow::Page);  // the cursor anchors
    arrange->setViewport(v);
    arrange->setPlayhead(50);
    root.damageAll();
    root.frame(false);
    const float cursorX = arrange->playheadX();
    ui::PointerEvent wheel{ui::PointerEvent::Type::Wheel, {600, 300}};
    // Out until the start is a wall: the cursor slides left.
    wheel.wheelY = -1;
    for (int i = 0; i < 10; ++i) root.pointer(wheel);
    CHECK(arrange->viewport().startSeconds == 0);
    CHECK(arrange->playheadX() < cursorX - 50);
    // Back in step by step: the cursor moves right again, never past where it was,
    // and is back there at the scale it started from.
    wheel.wheelY = 1;
    float last = arrange->playheadX();
    for (int i = 0; i < 10; ++i) {
        root.pointer(wheel);
        CHECK(arrange->playheadX() >= last - 0.01f);
        CHECK(arrange->playheadX() <= cursorX + 0.01f);
        last = arrange->playheadX();
    }
    CHECK(arrange->viewport().pixelsPerSecond == doctest::Approx(40));
    CHECK(arrange->playheadX() == doctest::Approx(static_cast<double>(cursorX)).epsilon(0.001));
    // The keys hold the same anchor.
    for (int i = 0; i < 10; ++i) arrange->zoomStep(false);
    for (int i = 0; i < 10; ++i) arrange->zoomStep(true);
    CHECK(arrange->playheadX() == doctest::Approx(static_cast<double>(cursorX)).epsilon(0.001));
    // Anything else that moves the view in time starts afresh: out to the
    // wall again, a scroll right and back, and the cursor stays where it now is.
    wheel.wheelY = -1;
    for (int i = 0; i < 10; ++i) root.pointer(wheel);
    const float pulled = arrange->playheadX();
    REQUIRE(pulled < cursorX - 50);
    ui::PointerEvent scroll{ui::PointerEvent::Type::Wheel, {600, 300}};
    scroll.mods = ui::kShift;
    scroll.wheelY = -1;
    root.pointer(scroll);
    REQUIRE(arrange->viewport().startSeconds > 0);
    scroll.wheelY = 1;
    root.pointer(scroll);
    REQUIRE(arrange->viewport().startSeconds == doctest::Approx(0));
    REQUIRE(arrange->playheadX() == doctest::Approx(static_cast<double>(pulled)));
    wheel.wheelY = 1;
    root.pointer(wheel);
    CHECK(arrange->playheadX() == doctest::Approx(static_cast<double>(pulled)).epsilon(0.001));
    // The pointer anchor too: the time under a still pointer comes back to it.
    arrange->setFollow(views::Follow::Off);
    arrange->setViewport(v);
    const double underPointer = arrange->timeAt(600);
    wheel.wheelY = -1;
    for (int i = 0; i < 10; ++i) root.pointer(wheel);
    CHECK(arrange->viewport().startSeconds == 0);
    wheel.wheelY = 1;
    for (int i = 0; i < 10; ++i) root.pointer(wheel);
    CHECK(arrange->timeAt(600) == doctest::Approx(underPointer).epsilon(0.001));
}

TEST_CASE("a mouse file with the retired wheel zoom anchor still loads, without it") {
    // The anchor goes with the follow mode now; the mouse map has no such context.
    CHECK_FALSE(views::MouseMap::context("wheel.zoom"));
    CHECK_FALSE(views::MouseMap{}.set("wheel.zoom", 0, "mouse_pointer"));
    auto doc = requireValue(json::parse(R"({"schema": "supple.mouse/1.0", "contexts": {
        "wheel.zoom": {"": "mouse_pointer"}, "item.drag": {"alt": "copy"}}})"));
    auto loaded = *gui::test::reloaded<views::MouseMap>(doc);
    CHECK(loaded.behaviour("item.drag", ui::kAlt) == "copy");
    CHECK_FALSE(loaded.toJson()["contexts"].find("wheel.zoom"));
}

TEST_CASE("the TCP column and the lanes stay aligned through scroll and height changes") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    auto aligned = [&] {
        for (std::size_t i = 0; i < arrange->trackLayout().rowCount(); ++i) {
            const ui::Rect lanes = arrange->rowRect(i);
            const ui::Rect tcp = arrange->tcpRowRect(i);
            CHECK(lanes.y == tcp.y);
            CHECK(lanes.h == tcp.h);
            CHECK(lanes.x != tcp.x);  // different columns, same rows
        }
    };
    views::Viewport v;
    v.pixelsPerSecond = 40;
    v.scrollY = 120;
    arrange->setViewport(v);
    root.damageAll();
    root.frame(false);
    aligned();
    arrange->trackLayout().setGlobalHeight(48);
    arrange->trackLayout().setTrackHeight(arrange->trackLayout().rows()[1].track, 120);
    root.damageAll();
    root.frame(false);
    aligned();
    CHECK(arrange->rowRect(1).h == doctest::Approx(120));
    CHECK(arrange->rowRect(0).h == doctest::Approx(48));
}

TEST_CASE("the scrollbars move the view") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    arrange->setViewport({0, 40, 0});
    root.damageAll();
    root.frame(false);
    ui::Node* hbar = root.find("hscroll");
    ui::Node* vbar = root.find("vscroll");
    REQUIRE(hbar);
    REQUIRE(vbar);
    // The generated session is longer than the view: the horizontal bar is live.
    const ui::Rect hb = hbar->bounds();
    const double start = arrange->viewport().startSeconds;
    const ui::Point hmid{hb.x + 4, hb.y + hb.h / 2};
    const ui::Point hend{hb.right() - 4, hb.y + hb.h / 2};
    root.pointer({ui::PointerEvent::Type::Down, hmid, 1});
    root.pointer({ui::PointerEvent::Type::Move, hend});
    root.pointer({ui::PointerEvent::Type::Up, hend, 1});
    CHECK(arrange->viewport().startSeconds > start);
    // Taller rows overflow the view: the vertical bar scrolls them.
    arrange->trackLayout().setGlobalHeight(150);
    root.damageAll();
    root.frame(false);
    CHECK(arrange->trackLayout().contentHeight() > arrange->lanesRect().h);
    const ui::Rect vb = vbar->bounds();
    const ui::Point vtop{vb.x + vb.w / 2, vb.y + 4};
    const ui::Point vbottom{vb.x + vb.w / 2, vb.bottom() - 4};
    root.pointer({ui::PointerEvent::Type::Down, vtop, 1});
    root.pointer({ui::PointerEvent::Type::Move, vbottom});
    root.pointer({ui::PointerEvent::Type::Up, vbottom, 1});
    CHECK(arrange->viewport().scrollY > 0);
}

TEST_CASE("the arrange view's saved UI state round-trips") {
    // What the per-project UI file stores (gui.md §1.2): the follow mode by
    // name and the per-track height overrides.
    for (views::Follow mode :
         {views::Follow::Off, views::Follow::Page, views::Follow::Continuous}) {
        const auto name = std::string(views::followName(mode));
        REQUIRE(views::followFrom(name).has_value());
        CHECK(*views::followFrom(name) == mode);
    }
    CHECK_FALSE(views::followFrom("sideways").has_value());
    views::TrackLayout layout;
    layout.setGlobalHeight(48);
    model::Id track{model::Kind::Track, 1};
    layout.setTrackHeight(track, 120);
    REQUIRE(layout.heights().size() == 1);
    CHECK(layout.heights().at(track) == doctest::Approx(120));
    views::TrackLayout restored;
    restored.setGlobalHeight(48);
    for (const auto& [id, h] : layout.heights()) restored.setTrackHeight(id, h);
    CHECK(restored.heights() == layout.heights());
}

TEST_CASE("the view follows the playhead by page, not at all, or smoothly while playing") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    Session& s = session6();
    views::Transport transport;
    auto owned = std::make_unique<views::ArrangeView>(*s.peaks, s.resolve(),
                                                      [&transport] { return transport; });
    views::ArrangeView* arrange = owned.get();
    arrange->show(s.app->head());
    root.setContent(std::move(owned));
    root.frame(false);
    const double width = static_cast<double>(arrange->lanesRect().w) / 40.0;  // seconds in view
    REQUIRE(width > 4);
    auto at = [&](double seconds, bool playing, double start) {
        views::Viewport v = arrange->viewport();
        v.startSeconds = start;
        v.pixelsPerSecond = 40;
        arrange->setViewport(v);
        transport.playing = playing;
        transport.seconds = seconds;
        arrange->poll(true, kPass);
        return arrange->viewport().startSeconds;
    };
    // Page (the default): nothing moves until the playhead leaves the view,
    // then it is a quarter of the way in.
    CHECK(arrange->follow() == views::Follow::Page);
    CHECK(at(10 + width * 0.9, true, 10) == doctest::Approx(10));
    CHECK(at(10 + width * 1.1, true, 10) ==
          doctest::Approx(10 + width * 1.1 - width * 0.25).epsilon(0.01));
    // Off: the view stays where it is.
    arrange->setFollow(views::Follow::Off);
    CHECK(at(10 + width * 3, true, 10) == doctest::Approx(10));
    // Smooth: the playhead walks to the middle, then the view scrolls with it.
    arrange->setFollow(views::Follow::Continuous);
    CHECK(at(10 + width * 0.3, true, 10) == doctest::Approx(10));
    for (double past : {0.6, 0.7, 0.8}) {
        const double start = at(10 + width * past, true, at(10 + width * 0.5, true, 10));
        CHECK(start == doctest::Approx(10 + width * past - width / 2).epsilon(0.01));
    }
    CHECK(at(500, true, 10) == doctest::Approx(500 - width / 2).epsilon(0.01));  // a seek
    // Stopped, moving the cursor only pages: a click past the middle stays put.
    transport.playing = false;
    arrange->poll(true, kPass);
    CHECK(at(10 + width * 0.8, false, 10) == doctest::Approx(10));
    CHECK(at(10 + width * 1.5, false, 10) ==
          doctest::Approx(10 + width * 1.5 - width * 0.25).epsilon(0.01));
}

TEST_CASE("the playhead overlay moves without damaging the content") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    arrange->installOverlay(root);
    arrange->setFollow(views::Follow::Off);
    views::Viewport v;
    v.pixelsPerSecond = 40;
    arrange->setViewport(v);
    root.damageAll();
    root.frame(false);
    const std::uint64_t repaints = root.stats().repaints;
    const double area = root.stats().repaintedArea;
    const std::uint64_t frames = root.stats().frames;
    for (int i = 1; i <= 30; ++i) {
        arrange->setPlayhead(0.25 * i);
        CHECK(root.wantsFrame());  // the overlay asks for a frame...
        root.frame(false);
    }
    CHECK(root.stats().repaints == repaints);  // ...that repaints no content
    CHECK(root.stats().repaintedArea == area);
    CHECK(root.stats().frames == frames + 30);
    CHECK(arrange->playhead() == doctest::Approx(7.5));
}

TEST_CASE("the zoom keys' step keeps the playhead's time in place") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    arrange->setViewport({10, 40, 0});
    arrange->setPlayhead(12.0);
    const float x = arrange->playheadX();
    arrange->zoomStep(true);
    CHECK(arrange->viewport().pixelsPerSecond == doctest::Approx(50));
    CHECK(arrange->playheadX() == doctest::Approx(static_cast<double>(x)));
    arrange->zoomStep(false);
    CHECK(arrange->viewport().pixelsPerSecond == doctest::Approx(40));
}

TEST_CASE("the generated session builds past its first locked item with two takes") {
    // Track 18 is the first whose audio item is both locked (every seventh
    // from the fourth) and given a second take (every third from the third);
    // the benchmark's session has 64 tracks.
    Session s;
    REQUIRE(s.build(24));
    const model::Session head = s.app->head();
    std::size_t lockedWithTakes = 0;
    for (const auto& e : head.items)
        if (e.value->locked && e.value->takes.size() == 2) ++lockedWithTakes;
    CHECK(lockedWithTakes == 1);  // of 24 tracks, only the 18th
}

TEST_CASE("the arrangement renders a frame with 1000 generated tracks") {
    Gl& g = gl();
    if (!g.ok) return;
    // Built in one transaction: 1000 items through the bus would decode the
    // same 30 s file 1000 times (item.add reads it per call). The rows, the
    // item index and the draw path are the same the generate path produces.
    model::Session s = model::Session::create();
    model::EditTxn txn(s, 1);
    for (int i = 0; i < 1000; ++i) {
        model::Track t;
        t.type = model::StripType::Channel;
        t.parent = model::kMaster;
        t.name = "Track " + std::to_string(i + 1);
        const model::Id tid = txn.create(t);
        txn.modify<model::Track>(model::kMaster,
                                 [&](model::Track& m) { m.children.push_back(tid); });
        model::MidiSource midi;
        midi.sequence.ppq = 960;
        for (int k = 0; k < 4; ++k) {
            midi::Note note;
            note.start = k * 960;
            note.length = 480;
            note.pitch = static_cast<std::uint8_t>(48 + (i + k) % 24);
            note.velocity = 100;
            midi.sequence.notes.push_back(note);
        }
        const model::Id mi = txn.create(std::move(midi));
        const model::Id take = txn.create(model::Take{});
        txn.modify<model::Take>(take, [&](model::Take& tk) { tk.source = mi; });
        model::Item item;
        item.track = tid;
        item.length = 8;
        item.takes = {take};
        item.activeTake = take;
        txn.create(std::move(item));
    }
    auto committed = requireValue(txn.commit());
    peaks::PeakService peaks(std::filesystem::temp_directory_path() / "supple-arrange-1000-cache",
                             [](std::function<void()>) {});
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    auto arrange = std::make_unique<views::ArrangeView>(
        peaks, [](const model::MediaSource&) { return std::filesystem::path{}; },
        views::TransportSource{});
    arrange->show(committed);
    views::ArrangeView* view = arrange.get();
    root.setContent(std::move(arrange));
    views::Viewport v;
    v.pixelsPerSecond = 40;
    view->setViewport(v);
    root.damageAll();
    root.frame(false);
    CHECK(view->trackLayout().rowCount() == 1000);
    CHECK(view->lanes().stats().rows > 0);
    CHECK(view->lanes().stats().rows < 20);  // only what fits: virtualized
}

TEST_CASE("the mouse map: built-in defaults, per-combination overrides, the file round-trips") {
    views::MouseMap m;
    CHECK(m.behaviour("item.drag", 0) == "move");
    CHECK(m.behaviour("item.drag", ui::kAlt) == "slip");
    CHECK(m.behaviour("item.drag", ui::kCtrl | ui::kShift) == "copy_free");
    CHECK(m.behaviour("item.drag", ui::kCtrl | ui::kAlt) == "move");   // unbound: the plain press
    CHECK(m.behaviour("item.drag", ui::kAlt | ui::kSuper) == "slip");  // other modifiers ignored
    CHECK(m.behaviour("envelope", ui::kAlt) == "delete");
    CHECK(m.behaviour("nowhere", 0).empty());
    // The defaults write an empty contexts object.
    CHECK(m.toJson()["contexts"].asObject().empty());
    REQUIRE(m.set("item.drag", ui::kAlt, "copy"));
    REQUIRE(m.set("item.drag", ui::kShift, ""));  // back to the plain press
    REQUIRE(m.set("ruler.tempo", ui::kCtrl | ui::kAlt, "toggle_ramp"));
    CHECK(m.behaviour("item.drag", ui::kShift) == "move");
    json::Value doc = m.toJson();
    CHECK(doc["contexts"]["item.drag"]["alt"].asString() == "copy");
    CHECK(doc["contexts"]["item.drag"]["shift"].asString().empty());
    CHECK(doc["contexts"]["ruler.tempo"]["ctrl+alt"].asString() == "toggle_ramp");
    auto back = *gui::test::reloaded<views::MouseMap>(doc);
    CHECK(back == m);
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-mouse-test-" + std::to_string(testProcessId()));
    REQUIRE(m.save(dir / "mouse.json"));
    const auto loaded = views::MouseMap::load(dir / "mouse.json");
    REQUIRE(loaded);
    CHECK(*loaded == m);
    std::filesystem::remove_all(dir);
    // Errors name the place and the choices.
    auto bad = gui::test::reloaded<views::MouseMap>(
        json::parse(R"({"schema":"supple.mouse/1.0","contexts":{"fade":{"hyper":"drag"}}})")
            .value());
    REQUIRE_FALSE(bad);
    CHECK(bad.error().code == "mouse.combo");
    bad = gui::test::reloaded<views::MouseMap>(
        json::parse(
            R"({"schema":"supple.mouse/1.0","contexts":{"fade":{"alt":"spin","ctrl":"drag"}}})")
            .value());
    REQUIRE_FALSE(bad);
    CHECK(bad->behaviour("fade", ui::kCtrl) == "drag");  // the rest of the file is used
    CHECK(bad.error().path == "/contexts/fade/alt");
    CHECK(bad.error().hint.find("cycle_shape") != std::string::npos);
    CHECK_FALSE(gui::test::reloaded<views::MouseMap>(json::parse(R"({"schema":"x"})").value()));
}

TEST_CASE("unrelated FX edits in 200 tracks and 2000 items have bounded invalidation") {
    Gl& g = gl();
    REQUIRE(g.ok);
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-invalidation-" + std::to_string(testProcessId()));
    peaks::PeakService peaks(dir, [](std::function<void()>) {});
    auto initial = model::Session::create();
    model::EditTxn build(initial, 1);
    model::FxInstance fx;
    fx.plugin.id = "invalidation-test";
    const auto effect = build.create(fx);
    std::vector<model::Id> tracks, items;
    for (int i = 0; i < 200; ++i) {
        model::Track track;
        track.name = "Track " + std::to_string(i + 1);
        track.parent = model::kMaster;
        if (i == 0) track.chain.push_back(effect);
        const auto id = build.create(track);
        tracks.push_back(id);
        for (int j = 0; j < 10; ++j) {
            model::Item item;
            item.track = id;
            item.position = j * 4;
            item.length = 4;
            items.push_back(build.create(item));
        }
    }
    build.modify<model::Track>(model::kMaster, [&](auto& master) { master.children = tracks; });
    auto built = requireValue(build.commit());
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    auto owned = std::make_unique<views::ArrangeView>(peaks, views::ArrangeView::Resolve{});
    auto* arrange = owned.get();
    arrange->show(built);
    root.setContent(std::move(owned));
    root.frame(false);
    const auto layouts = arrange->trackLayout().rebuilds();
    const auto indexes = arrange->lanes().indexStats();
    const auto paints = root.stats();
    model::EditTxn edit(built, 2);
    REQUIRE(edit.modify<model::FxInstance>(effect, [](auto& value) { value.params[1] = 0.5; }));
    auto edited = requireValue(edit.commit());
    const auto fxChanges = edit.changes();
    arrange->show(edited, &fxChanges);
    root.frame(false);
    MESSAGE("layout rebuilds=" << arrange->trackLayout().rebuilds() - layouts << ", index rebuilds="
                               << arrange->lanes().indexStats().rebuilds - indexes.rebuilds
                               << ", indexed items="
                               << arrange->lanes().indexStats().items - indexes.items
                               << ", repaints=" << root.stats().repaints - paints.repaints
                               << ", repaint area="
                               << root.stats().repaintedArea - paints.repaintedArea);
    CHECK(arrange->trackLayout().rebuilds() - layouts == 0);
    CHECK(arrange->lanes().indexStats().rebuilds - indexes.rebuilds == 0);
    CHECK(arrange->lanes().indexStats().items - indexes.items == 0);
    CHECK(root.stats().repaints - paints.repaints == 0);
    CHECK(root.stats().repaintedArea == paints.repaintedArea);
    CHECK(arrange->session().fx.find(effect)->params.at(1) == 0.5);
    arrange->show(built, &fxChanges);  // undo, same change list in reverse
    root.frame(false);
    CHECK(root.stats().repaints == paints.repaints);
    arrange->show(edited);  // no history hint: persistent object identity fallback
    root.frame(false);
    CHECK(root.stats().repaints == paints.repaints);

    // A captured fader and a focused rename survive unrelated edits.
    std::vector<json::Value> writes;
    views::TcpCallbacks callbacks;
    callbacks.commit = [&](std::string_view, json::Value args, std::string) {
        writes.push_back(std::move(args));
    };
    arrange->setTcpCallbacks(std::move(callbacks));
    auto* fader = arrange->tcpPanel().controlNode(tracks[0], "fader");
    REQUIRE(fader);
    const auto faderBounds = fader->bounds();
    const ui::Point pressAt{faderBounds.x + faderBounds.w / 2, faderBounds.y + faderBounds.h / 2};
    root.pointer({ui::PointerEvent::Type::Down, pressAt, 1});
    root.frame(false);
    arrange->show(built, &fxChanges);
    CHECK(arrange->tcpPanel().controlNode(tracks[0], "fader") == fader);
    root.pointer({ui::PointerEvent::Type::Move, {pressAt.x + 10, pressAt.y}, 1});
    root.pointer({ui::PointerEvent::Type::Up, {pressAt.x + 10, pressAt.y}, 1});
    REQUIRE_FALSE(writes.empty());
    CHECK(writes.back()["track"].asString() == tracks[0].str());
    REQUIRE(arrange->tcpPanel().rename(tracks[0]));
    auto* rename = root.focused();
    root.text("kept rename");
    arrange->show(edited, &fxChanges);
    CHECK(root.focused() == rename);
    CHECK(rename->visible);
    CHECK(static_cast<ui::TextField*>(rename)->text() == "kept rename");
    root.key(SDLK_ESCAPE);
    root.frame(false);

    auto current = edited;
    std::uint64_t version = 3;
    // Every incremental frame must match a complete repaint of the same model.
    auto apply = [&](model::EditTxn& txn, bool geometry, bool reindex, bool visible) {
        INFO("version " << txn.version());
        const auto hints = txn.changes();
        auto next = requireValue(txn.commit());
        const auto oldLayouts = arrange->trackLayout().rebuilds();
        const auto oldIndexes = arrange->lanes().indexStats();
        const auto oldPaints = root.stats();
        arrange->show(next, &hints);
        root.frame(false);
        CHECK(arrange->trackLayout().rebuilds() - oldLayouts == (geometry ? 1 : 0));
        CHECK(arrange->lanes().indexStats().rebuilds - oldIndexes.rebuilds == (reindex ? 1 : 0));
        if (!geometry && reindex && std::none_of(hints.begin(), hints.end(), [](const auto& hint) {
                return hint.id.kind == model::Kind::TempoPoint ||
                       hint.id.kind == model::Kind::Meter;
            }))
            CHECK(arrange->lanes().indexStats().items - oldIndexes.items <= 20);
        CHECK((root.stats().repaints > oldPaints.repaints) == visible);
        if (!geometry && !reindex && visible)
            CHECK(root.stats().repaintedArea - oldPaints.repaintedArea < 100000);
        const auto incremental = root.readBack();
        root.damageAll();
        root.frame(false);
        const auto complete = root.readBack();
        if (incremental.rgba != complete.rgba) {
            std::size_t changed = 0;
            int largest = 0;
            REQUIRE(incremental.rgba.size() == complete.rgba.size());
            for (std::size_t i = 0; i < incremental.rgba.size(); ++i) {
                const int delta = std::abs(int(incremental.rgba[i]) - int(complete.rgba[i]));
                changed += delta != 0;
                largest = std::max(largest, delta);
            }
            MESSAGE("repaint version " << txn.version() << ": " << changed
                                       << " channels differ, largest delta " << largest);
            MESSAGE("renderer " << g.window->renderer() << ", dither "
                                << (glIsEnabled(GL_DITHER) != GL_FALSE));
            const auto suffix = std::to_string(txn.version()) + ".png";
            REQUIRE(gui::writePng("incremental-" + suffix, incremental));
            REQUIRE(gui::writePng("complete-" + suffix, complete));
        }
        CHECK((incremental.rgba == complete.rgba));
        current = next;
    };
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Item>(items[0], [](auto& item) { item.mute = true; });
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Item>(items[0], [&](auto& item) { item.track = tracks[1]; });
        txn.modify<model::Item>(items[10], [](auto& item) { item.length = 2; });
        apply(txn, false, true, true);
        const auto& from = arrange->lanes().itemsInRow(0);
        CHECK(std::find(from.begin(), from.end(), items[0]) == from.end());
        // Same start. The shorter, higher id stays on top even when the
        // longer one has just joined this row.
        const auto& to = arrange->lanes().itemsInRow(1);
        REQUIRE(to.size() == 11);
        CHECK(to[0] == items[0]);
        CHECK(to[1] == items[10]);
        const auto r = arrange->lanes().itemRect(1, *current.items.find(items[0]));
        const auto front = arrange->gestures().hit({r.x + r.w / 4, r.y + r.h / 2});
        const auto back = arrange->gestures().hit({r.x + 3 * r.w / 4, r.y + r.h / 2});
        REQUIRE(front);
        REQUIRE(back);
        CHECK(front->item == items[10]);
        CHECK(back->item == items[0]);
    }
    {
        model::EditTxn txn(current, version++);
        txn.remove<model::Item>(items[0]);
        apply(txn, false, true, true);
        CHECK(arrange->lanes().itemsInRow(1).size() == 10);
    }
    // Jump back over the move and delete without an adjacent-version hint.
    arrange->show(edited);
    root.frame(false);
    const auto restored = root.readBack();
    root.damageAll();
    root.frame(false);
    CHECK((restored.rgba == root.readBack().rgba));
    current = edited;
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Track>(tracks[0], [](auto& track) { track.mute = true; });
        apply(txn, false, false, true);
    }
    {  // the items wear their track's colour
        model::EditTxn txn(current, version++);
        txn.modify<model::Track>(tracks[0], [](auto& track) { track.color = "violet"; });
        apply(txn, false, false, true);
    }
    model::Id group;
    {  // a group is a tab on its members' rows
        model::EditTxn txn(current, version++);
        model::TrackGroup made;
        made.members = {tracks[0], tracks[2]};
        made.color = "green";
        group = txn.create(made);
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::TrackGroup>(group, [&](auto& changed) {
            changed.members = {tracks[2], tracks[1]};
            changed.color = "violet";
        });
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Item>(items.back(), [](auto& item) { item.mute = true; });
        apply(txn, false, false, false);  // offscreen edit damages no pixels
    }
    model::Id envelope;
    {
        model::EditTxn txn(current, version++);
        model::Envelope env;
        env.target = {tracks[0], "volume"};
        env.points = {{0, -12}, {4, 0}};
        envelope = txn.create(env);
        apply(txn, true, true, true);
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Envelope>(envelope, [](auto& env) { env.points[0].value = -24; });
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        model::AutomationItem ai;
        ai.envelope = envelope;
        ai.points = {{0, -6}, {4, 0}};
        txn.create(ai);
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Envelope>(envelope, [](auto& env) { env.visible = false; });
        apply(txn, true, true, true);
    }
    model::Id source, take, takeEnvelope;
    {
        // Prime the take index before adding the first take. Neither the
        // layout nor the time index needs rebuilding for the edit.
        CHECK_FALSE(arrange->trackLayout().activeItem({model::Kind::Take, 1}));
        model::EditTxn txn(current, version++);
        model::MidiSource midi;
        midi.sequence.notes.push_back({0, 960, 0, 60, 100});
        source = txn.create(midi);
        model::Take tk;
        tk.source = source;
        take = txn.create(tk);
        txn.modify<model::Item>(items[1], [&](auto& item) {
            item.takes = {take};
            item.activeTake = take;
        });
        apply(txn, false, false, true);
        CHECK(arrange->trackLayout().activeItem(take) == current.items.find(items[1]));
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::MidiSource>(source,
                                      [](auto& midi) { midi.sequence.notes[0].pitch = 72; });
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Take>(take, [](auto& tk) {
            tk.name = "edited take";
            tk.playrate = 2;
        });
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        model::Envelope env;
        env.target = {take, "pan"};
        env.points = {{0, -50}, {4, 50}};
        takeEnvelope = txn.create(env);
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Envelope>(takeEnvelope, [](auto& env) { env.points[0].value = 25; });
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Track>(tracks[0],
                                 [](auto& track) { track.timebase = model::TrackTimebase::Time; });
        apply(txn, false, true, true);
    }
    {
        model::EditTxn txn(current, version++);
        const auto tempo = current.tempo.begin()->id;
        txn.modify<model::TempoPointObj>(tempo, [](auto& point) { point.bpm = 90; });
        apply(txn, false, true, true);
    }
    {
        model::EditTxn txn(current, version++);
        model::Marker marker;
        marker.pos = 2;
        marker.name = "changed ruler";
        txn.create(marker);
        apply(txn, false, false, true);
    }
    {
        model::EditTxn txn(current, version++);
        txn.modify<model::Track>(tracks[0], [](auto& track) { track.hiddenTcp = true; });
        apply(txn, true, true, true);
    }
}

TEST_CASE("arrange and layout ignore version deltas across generations") {
    Gl& g = gl();
    REQUIRE(g.ok);
    Session s;
    REQUIRE(s.build(1));
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    auto node =
        std::make_unique<views::ArrangeView>(*s.peaks, s.resolve(), views::TransportSource{});
    auto* view = node.get();
    root.setContent(std::move(node));
    auto before = s.app->head();
    view->show(before, nullptr, 1);
    root.frame(false);
    auto track = before.tracks.begin()[1].id;
    auto args = json::Value::object({{"track", track.str()}, {"name", "replacement"}});
    REQUIRE(s.dispatcher->execute({"track.set", args, {}}));
    auto after = s.app->head();
    after.version = before.version;
    const auto rebuilds = view->trackLayout().rebuilds();
    std::vector<model::Change> emptyDelta;
    view->show(after, &emptyDelta, 2);
    CHECK(view->trackLayout().rebuilds() == rebuilds + 1);
    CHECK(view->session().tracks.find(track)->name == "replacement");
    CHECK_FALSE(view->trackLayout().show(after, 2));
    CHECK(view->trackLayout().show(after, 3));
}

TEST_CASE("the arrangement's wheel follows the mouse map over the lanes and the TCP") {
    Gl& g = gl();
    REQUIRE(g.ok);
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    auto* arrange = mount(root);
    arrange->trackLayout().setGlobalHeight(200);  // room to scroll
    arrange->setViewport({10, 40, 0});
    root.frame(false);
    ui::PointerEvent wheel{ui::PointerEvent::Type::Wheel,
                           {arrange->lanesRect().x + 100, arrange->lanesRect().y + 50}};
    wheel.wheelY = -1;
    // Plain over the lanes scrolls the tracks once rebound, instead of zooming.
    REQUIRE(arrange->gestures().mouse.set("arrange.wheel", 0, "scroll"));
    root.pointer(wheel);
    CHECK(arrange->viewport().scrollY > 0);
    CHECK(arrange->viewport().pixelsPerSecond == 40);
    // Over the TCP, a binding to zoom zooms in time.
    REQUIRE(arrange->gestures().mouse.set("tcp.wheel", ui::kAlt, "zoom"));
    wheel.pos.x = arrange->tcpRowRect(0).x + 20;
    wheel.mods = ui::kAlt;
    root.pointer(wheel);
    CHECK(arrange->viewport().pixelsPerSecond < 40);
    // Both are saved and read back.
    auto saved = *gui::test::reloaded<views::MouseMap>(arrange->gestures().mouse.toJson());
    CHECK(saved.behaviour("arrange.wheel", 0) == "scroll");
    CHECK(saved.behaviour("arrange.wheel", ui::kShift) == "scroll_time");
    CHECK(saved.behaviour("tcp.wheel", ui::kAlt) == "zoom");
}
