// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window (gui-editors.md#racks) driven like a user: a patch made through the
// commands, drawn offscreen, moved, zoomed, cabled and turned through the
// root's pointer path, with the session read back.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <filesystem>
#include <map>
#include <set>
#include <tuple>

#include "gui_fixture.h"
#include "image_checks.h"
#include "panels/floating_panel.h"
#include "plugins/plugin_scales.h"
#include "product_fixture.h"
#include "rack/mod_source.h"
#include "rack/rack_browser.h"
#include "rack/rack_device.h"
#include "rack/rack_labels.h"
#include "rack/rack_plugin_params.h"
#include "rack/rack_window.h"
#include "racks_fixture.h"
#include "shell/app_actions.h"
#include "supple/gui/window.h"
#include "supple/script_code.h"
#include "supple/script_compiler.h"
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

// A realistic big patch (28 modules, 43 cables) as an agent makes it with
// rack.patch: two voices, drums, effects and modulation, laid out by the engine.
std::string bigPatch(Fixture& f, const std::string& rack, const std::string& out) {
    const std::string patch = R"({"rack":")" + rack + R"(","modules":{
        "clock":{"type":"pulsebank"}, "seq":{"type":"seedbed"}, "quant":{"type":"keyring"},
        "osc1":{"type":"vco"}, "osc2":{"type":"vco"}, "lfo1":{"type":"lfo"},
        "lfo2":{"type":"lfo"}, "env1":{"type":"adsr"}, "env2":{"type":"adsr"},
        "filt1":{"type":"filter"}, "filt2":{"type":"poles"}, "amp1":{"type":"vca"},
        "amp2":{"type":"vca"}, "euc1":{"type":"necklace"}, "euc2":{"type":"necklace"},
        "kick":{"type":"impact"}, "snare":{"type":"strike"}, "hat":{"type":"strike"},
        "noise":{"type":"static"}, "rnd":{"type":"chaosfield"}, "slew":{"type":"glide"},
        "shift":{"type":"garden"}, "mix":{"type":"desk"}, "drive":{"type":"diode"},
        "chorus":{"type":"echo","params":{"time":14,"mix":55}}, "delay":{"type":"echo"}, "verb":{"type":"chamber"},
        "atten":{"type":"affine"}},
      "cables":[
        ["clock.tick","seq.clock"], ["clock.beat","euc1.clock"], ["clock.tick","euc2.clock"],
        ["clock.down","kick.trigger"], ["euc1.gate","snare.trigger"], ["euc2.gate","hat.trigger"],
        ["clock.gate","rnd.clock"], ["clock.tick","shift.clock"],
        ["seq.pitch","quant.in"], ["quant.pitch","osc1.pitch"], ["quant.pitch","filt1.pitch"],
        ["seq.gate","env1.gate"], ["shift.pitch","osc2.pitch"], ["shift.gate","env2.gate"],
        ["osc1.saw","filt1.in"], ["osc1.pulse","filt1.in"], ["osc2.saw","filt2.in"],
        ["lfo1.out","osc1.pulse_width",20], ["lfo2.out","filt2.pole",1],
        ["env1.envelope","amp1.cv"], ["env1.envelope","filt1.cutoff",2],
        ["env2.envelope","amp2.cv"], ["filt1.low","amp1.in"], ["filt2.out","amp2.in"],
        ["rnd.y","slew.in"], ["slew.out","filt1.fm"], ["rnd.jump","env2.retrigger"],
        ["amp1.out","mix.in_1"], ["amp2.out","mix.in_2"], ["kick.out","mix.in_3"],
        ["snare.out","mix.in_4"], ["hat.out","drive.in"], ["drive.out","chorus.in_l"],
        ["mix.left","delay.in_l"], ["mix.right","delay.in_r"], ["delay.out_l","verb.in_l"],
        ["delay.out_r","verb.in_r"], ["chorus.out_l","verb.in_l"], ["lfo1.out","atten.a"],
        ["atten.out_a","chorus.rate",0.5], ["noise.pink","snare.surface"],
        {"from":"verb.out_l","to":")" +
                              out + R"(.l"}, {"from":"verb.out_r","to":")" + out + R"(.r"}]})";
    f.exec("rack.patch", patch);
    return rack;
}

}  // namespace

TEST_CASE("rack window: empty, then a rack's tab with its Out module on the patch grid") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.actions->run("ui.rack"));
    f.frame();
    REQUIRE(f.racks->isOpen());
    CHECK(f.racks->status() == "No racks");
    f.snapshot("rack-none.png");
    // Both options on the empty canvas are live even before the first rack.
    for (bool patches : {true, false}) {
        const auto key = f.racks->space()->startLinkAt(patches);
        REQUIRE(key);
        f.click(*key);
        f.frame();
        CHECK(f.racks->browser()->patches() == patches);
        CHECK(f.app->head().racks.empty());
    }
    // "+" adds a rack on a new channel; its Out module is the channel's input.
    REQUIRE(f.racks->addRack());
    f.frame();
    const model::Session& s = f.app->head();
    REQUIRE(s.racks.size() == 1);
    REQUIRE(f.racks->space()->scene().modules.size() == 1);
    const auto& out = f.racks->space()->scene().modules.front();
    CHECK(out.out);
    CHECK(out.subtitle == model::trackLabel(s, s.racks.begin()->value->track));
    CHECK(f.r().find("rack.tabs")->valueText().front() == '*');
    f.golden("rack-empty.png");
}

TEST_CASE("rack window: a rack is added also when the window cannot be made") {
    Fixture f;
    if (!f.ok) return;
    f.racks.reset();
    f.panel = std::make_unique<gui::FloatingPanel>(
        *f.platform, *f.window, *f.root, f.dir / "no-fonts", "Racks", 1180, 720, 640, 400);
    f.racks = std::make_unique<gui::RackWindow>(*f.panel, *f.actions);
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& text) { said.push_back(text); };
    f.exec("track.add", R"({"name":"Keys"})");
    REQUIRE(f.actions->tryRun("ui.rack.add"));
    CHECK(f.app->head().racks.size() == 1);
    CHECK_FALSE(f.racks->isOpen());
    REQUIRE(said.size() == 1);
    CHECK(said[0].find("font") != std::string::npos);
}

TEST_CASE("rack window: a patch draws its faces, cables and modulation") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    const auto& scene = f.racks->space()->scene();
    REQUIRE(scene.modules.size() == 6);
    CHECK(scene.cables.size() == 6);
    const auto* osc = scene.module(*model::Id::parse(p.osc));
    REQUIRE(osc);
    CHECK(osc->title == "Osc");
    CHECK(osc->values[1] == doctest::Approx(12));  // fine's default
    // Every jack and knob is somewhere in the window.
    CHECK(f.racks->space()->jackAt(*model::Id::parse(p.osc), "pitch", false));
    CHECK(f.racks->space()->controlAt(*model::Id::parse(p.osc), "fine"));
    f.golden("rack-patch.png");
    f.racks->space()->setView({200, 20, 1.6});
    f.snapshot("rack-patch-zoom.png");
    f.racks->space()->setView({560, 260, 1.8});
    f.snapshot("rack-scope-zoom.png");
}

TEST_CASE("rack window: the light theme") {
    Fixture f(ui::Theme::light());
    if (!f.ok) return;
    Patch p(f);
    f.open();
    f.golden("rack-patch-light.png");
    // Close up: the faces at 160 %.
    f.racks->space()->setView({200, 20, 1.6});
    f.snapshot("rack-patch-light-zoom.png");
}

TEST_CASE("rack window: the wheel under a drag leaves what is in hand under the pointer") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    using T = ui::PointerEvent::Type;
    gui::RackSpace& space = *f.racks->space();
    const model::Id vca = *model::Id::parse(p.vca);
    const auto shown = [&] {
        for (const auto& m : space.scene().modules)
            if (m.id == vca) return ui::Point{static_cast<float>(m.x), static_cast<float>(m.y)};
        return ui::Point{};
    };
    const ui::Point a = *space.bodyAt(vca), to{a.x + 12, a.y + 8};
    const ui::Point origin = shown(), pressed = space.toSpace(a);
    const ui::Point grab{pressed.x - origin.x, pressed.y - origin.y};
    const auto pinned = [&] {
        const ui::Point at = space.toSpace(to), m = shown();
        return std::abs(at.x - m.x - grab.x) <= 1 && std::abs(at.y - m.y - grab.y) <= 1;
    };
    f.pointer(T::Down, a);
    f.pointer(T::Move, to);
    REQUIRE(pinned());
    f.wheel(to, -3, 0);
    CHECK(shown().y > origin.y + 40);
    CHECK(pinned());
    f.wheel(to, 2, ui::kCtrl);  // a zoom holds the place under the pointer
    CHECK(pinned());
    SUBCASE("let go, the module lands there") {
        const ui::Point lands = shown();
        f.pointer(T::Up, to);
        CHECK(f.app->head().modules.find(vca)->y == doctest::Approx(static_cast<double>(lands.y)));
    }
    SUBCASE("a right-click meanwhile puts the module back, and opens no menu") {
        f.pointer(T::Down, to, {.button = 3});
        f.pointer(T::Up, to, {.button = 3});
        CHECK_FALSE(f.r().find("rack.module.menu"));
        CHECK(shown().y == origin.y);
        f.pointer(T::Up, to);
        CHECK(f.app->head().modules.find(vca)->y == doctest::Approx(static_cast<double>(origin.y)));
    }
    // A pan holds the place it took, through a zoom too.
    const ui::Rect b = space.bounds();
    const ui::Point corner{b.right() - 30, b.bottom() - 30}, on{corner.x - 50, corner.y - 20};
    const ui::Point held = space.toSpace(corner);
    f.pointer(T::Down, corner, {.button = 2});
    f.wheel(corner, 2, ui::kCtrl);
    f.pointer(T::Move, on);
    CHECK(std::abs(space.toSpace(on).x - held.x) < 0.1f);
    CHECK(std::abs(space.toSpace(on).y - held.y) < 0.1f);
    f.pointer(T::Up, on, {.button = 2});
}

TEST_CASE("rack window: a module held at the space's edge pans the view and goes with it") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    using T = ui::PointerEvent::Type;
    gui::RackSpace& space = *f.racks->space();
    const model::Id vca = *model::Id::parse(p.vca);
    const auto moduleX = [&] {
        for (const auto& m : space.scene().modules)
            if (m.id == vca) return m.x;
        return 0.0;
    };
    const double before = f.app->head().modules.find(vca)->x;
    const ui::Rect b = space.bounds();
    const ui::Point a = *space.bodyAt(vca);
    const gui::RackSpace::View v0 = space.view();
    const double grab = static_cast<double>(space.toSpace(a).x) - moduleX();
    const auto steps = f.steps();
    // In the middle a drag pans nothing.
    f.pointer(T::Move, a);
    f.pointer(T::Down, a);
    f.pointer(T::Move, {a.x + 10, a.y});
    CHECK_FALSE(space.autoScrolling());
    CHECK_FALSE(space.autoScroll(1.0));
    CHECK(space.view() == v0);
    // Held at the right edge the view pans on, sideways only, and the module
    // keeps its place under the pointer; further out is faster.
    const ui::Point edge{b.right() - 4, a.y};
    f.pointer(T::Move, edge);
    REQUIRE(space.autoScrolling());
    f.snapshot("rack-edge-scroll-1-held.png");
    CHECK(space.autoScroll(0.5));
    f.frame();
    f.snapshot("rack-edge-scroll-2-panned.png");
    const double once = space.view().x;
    CHECK(once > v0.x);
    CHECK(space.view().y == v0.y);
    CHECK(static_cast<double>(space.toSpace(edge).x) - moduleX() ==
          doctest::Approx(grab).epsilon(0.01));
    f.pointer(T::Move, {b.right() + 60, a.y});
    CHECK(space.autoScroll(0.5));
    CHECK(space.view().x - once > once - v0.x);
    // The window's tick steps it by the time since the tick before, and by
    // no more than the cap: a frame that stalled for two seconds is a short
    // step, not a jump. The first tick of a scroll only starts the clock.
    {
        namespace ch = std::chrono;
        const ch::steady_clock::time_point t0{ch::hours(1)};
        const double s0 = space.view().x;
        f.racks->tick(t0);
        CHECK(space.view().x == s0);
        f.racks->tick(t0 + ch::milliseconds(25));
        const double step = space.view().x - s0;
        CHECK(step > 0);
        f.racks->tick(t0 + ch::milliseconds(25) + ch::seconds(2));
        CHECK(space.view().x - s0 == doctest::Approx(3 * step));
    }
    // Back inside it stops, and the module lands where the pointer is.
    const ui::Point inside{b.x + b.w / 2, a.y};
    f.pointer(T::Move, inside);
    CHECK_FALSE(space.autoScrolling());
    const gui::RackSpace::View held = space.view();
    CHECK_FALSE(space.autoScroll(1.0));
    CHECK(space.view() == held);
    const double lands = static_cast<double>(space.toSpace(inside).x) - grab;
    f.pointer(T::Up, inside);
    CHECK_FALSE(space.autoScrolling());
    CHECK(f.app->head().modules.find(vca)->x == doctest::Approx(lands).epsilon(0.01));
    // The pan's distance and the pointer's, together.
    CHECK(lands - before ==
          doctest::Approx(held.x - v0.x + static_cast<double>(inside.x - a.x) / held.zoom)
              .epsilon(0.01));
    CHECK(held.x - v0.x > static_cast<double>(b.w) / held.zoom);  // further than one view
    CHECK(f.steps() == steps + 1);                                // one undo step

    // A marquee from empty space pans at the top edge too, and keeps its
    // first corner; a pan of the space itself does not edge-scroll.
    const ui::Point empty{b.x + b.w - 30, b.y + b.h - 30};
    f.pointer(T::Down, empty);
    f.pointer(T::Move, {empty.x - 40, b.y + 3});
    REQUIRE(space.autoScrolling());
    const double y0 = space.view().y;
    CHECK(space.autoScroll(0.25));
    CHECK(space.view().y < y0);
    f.pointer(T::Move, {empty.x - 40, b.y + b.h / 2});
    CHECK_FALSE(space.autoScrolling());
    f.pointer(T::Up, {empty.x - 40, b.y + b.h / 2});
    f.pointer(T::Down, empty, {.button = 2});
    f.pointer(T::Move, {b.right() - 2, empty.y});
    CHECK_FALSE(space.autoScrolling());
    f.pointer(T::Up, {b.right() - 2, empty.y}, {.button = 2});
}

TEST_CASE("rack window: a cable held at the space's edge pans the view, and still lands") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    using T = ui::PointerEvent::Type;
    gui::RackSpace& space = *f.racks->space();
    const model::Id osc = *model::Id::parse(p.osc), vca = *model::Id::parse(p.vca);
    const ui::Rect b = space.bounds();
    const gui::RackSpace::View v0 = space.view();
    const std::size_t cables = f.app->head().cables.size();
    const auto steps = f.steps();
    // A cable taken from the oscillator's sub output: in the middle of the
    // space it pans nothing.
    const ui::Point out = *space.jackAt(osc, "sub", true);
    f.pointer(T::Move, out);
    f.pointer(T::Down, out);
    f.pointer(T::Move, {b.x + b.w / 2, b.y + b.h / 2});
    CHECK_FALSE(space.autoScrolling());
    CHECK_FALSE(space.autoScroll(1.0));
    CHECK(space.view() == v0);
    // Held at the right edge the view pans on, sideways only; the cable
    // hangs from its jack, which goes with the modules.
    const ui::Point edge{b.right() - 4, b.y + b.h / 2};
    f.pointer(T::Move, edge);
    REQUIRE(space.autoScrolling());
    CHECK(space.autoScroll(0.05));
    const double once = space.view().x;
    CHECK(once > v0.x);
    CHECK(space.view().y == v0.y);
    CHECK(static_cast<double>(space.jackAt(osc, "sub", true)->x) ==
          doctest::Approx(static_cast<double>(out.x) - (once - v0.x) * space.view().zoom));
    // The window's tick steps it as it steps modules in hand.
    {
        namespace ch = std::chrono;
        const ch::steady_clock::time_point t0{ch::hours(1)};
        f.racks->tick(t0);
        CHECK(space.view().x == once);
        f.racks->tick(t0 + ch::milliseconds(25));
        CHECK(space.view().x > once);
    }
    // At the bottom edge it pans down.
    const double y0 = space.view().y;
    f.pointer(T::Move, {b.x + b.w / 2, b.bottom() - 4});
    REQUIRE(space.autoScrolling());
    CHECK(space.autoScroll(0.05));
    CHECK(space.view().y > y0);
    // Back inside it stops, and the cable lands on the VCA's input where the
    // pan has left it: one cable more, in one undo step.
    const ui::Point in = *space.jackAt(vca, "in", false);
    REQUIRE(b.contains(in));
    REQUIRE(in.x > b.x + 24);
    REQUIRE(in.x < b.right() - 24);
    REQUIRE(in.y > b.y + 24);
    REQUIRE(in.y < b.bottom() - 24);
    f.pointer(T::Move, in);
    CHECK_FALSE(space.autoScrolling());
    const gui::RackSpace::View held = space.view();
    CHECK_FALSE(space.autoScroll(1.0));
    CHECK(space.view() == held);
    f.pointer(T::Up, in);
    CHECK_FALSE(space.autoScrolling());
    REQUIRE(f.app->head().cables.size() == cables + 1);
    bool lands = false;
    for (const auto& e : f.app->head().cables)
        lands = lands || (e.value->from.object == osc && e.value->from.key == "sub" &&
                          e.value->to.object == vca && e.value->to.key == "in");
    CHECK(lands);
    CHECK(f.steps() == steps + 1);
}

TEST_CASE(
    "rack window: a drag moves the selection, one undo step; Ctrl+wheel zooms at the pointer") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    gui::RackSpace& space = *f.racks->space();
    const model::Id vca = *model::Id::parse(p.vca), osc = *model::Id::parse(p.osc);
    const auto before = *f.app->head().modules.find(vca);
    const ui::Point a = *space.bodyAt(vca);
    const double zoom = space.view().zoom;
    // The pointer is the move cursor once a module is in hand, and the arrow
    // again when it is let go.
    f.pointer(ui::PointerEvent::Type::Move, a);
    f.pointer(ui::PointerEvent::Type::Down, a);
    CHECK(f.r().cursor() == ui::Cursor::Arrow);
    f.pointer(ui::PointerEvent::Type::Move, {a.x + 8, a.y});
    CHECK(f.r().cursor() == ui::Cursor::Move);
    f.pointer(ui::PointerEvent::Type::Move, a);
    f.pointer(ui::PointerEvent::Type::Up, a);
    CHECK(f.r().cursor() == ui::Cursor::Arrow);
    f.drag(a, {a.x + static_cast<float>(30 * zoom), a.y + static_cast<float>(20 * zoom)});
    const auto& after = *f.app->head().modules.find(vca);
    CHECK(after.x == doctest::Approx(before.x + 30).epsilon(0.02));
    CHECK(after.y == doctest::Approx(before.y + 20).epsilon(0.02));
    CHECK(space.selection() == std::set<model::Id>{vca});
    // Ctrl+click adds the oscillator; both move together.
    f.click(*space.bodyAt(osc), {.mods = ui::kCtrl});
    CHECK(space.selection().size() == 2);
    const double oscX = f.app->head().modules.find(osc)->x;
    const ui::Point b = *space.bodyAt(vca);
    f.drag(b, {b.x + static_cast<float>(10 * zoom), b.y});
    CHECK(f.app->head().modules.find(osc)->x == doctest::Approx(oscX + 10).epsilon(0.05));
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(f.app->head().modules.find(osc)->x == doctest::Approx(oscX));
    // Zoom at a point keeps that point of the space under it.
    const ui::Point at{space.bounds().x + 300, space.bounds().y + 200};
    ui::PointerEvent wheel;
    wheel.type = ui::PointerEvent::Type::Wheel;
    wheel.pos = at;
    wheel.wheelY = 3;
    // A plain wheel scrolls vertically and leaves the zoom alone.
    const auto plain = space.view();
    f.r().pointer(wheel);
    CHECK(space.view().zoom == plain.zoom);
    CHECK(space.view().y == doctest::Approx(plain.y - 120 / plain.zoom));
    CHECK(space.view().x == plain.x);
    wheel.mods = ui::kCtrl;
    const ui::Point under = space.toSpace(at);
    f.r().pointer(wheel);
    CHECK(space.view().zoom > zoom);
    CHECK(space.toSpace(at).x == doctest::Approx(static_cast<double>(under.x)).epsilon(0.001));
    CHECK(space.toSpace(at).y == doctest::Approx(static_cast<double>(under.y)).epsilon(0.001));
    for (int k = 0; k < 40; ++k) f.r().pointer(wheel);
    CHECK(space.view().zoom == doctest::Approx(gui::RackSpace::kMaxZoom));
    // The plain wheel scrolls vertically; Shift scrolls horizontally without zooming.
    const auto scrolled = space.view();
    wheel.mods = 0;
    wheel.wheelY = 1;
    f.r().pointer(wheel);
    CHECK(space.view().zoom == scrolled.zoom);
    CHECK(space.view().y == doctest::Approx(scrolled.y - 40 / scrolled.zoom));
    const auto shifted = space.view();
    wheel.mods = ui::kShift;
    f.r().pointer(wheel);
    CHECK(space.view().zoom == shifted.zoom);
    CHECK(space.view().x == doctest::Approx(shifted.x - 40 / shifted.zoom));
    CHECK(space.view().y == shifted.y);
    f.snapshot("rack-wheel-navigation.png");
    // A plain sideways wheel pans without changing zoom or vertical position.
    const auto sideways = space.view();
    wheel.mods = 0;
    wheel.wheelY = 0;
    wheel.wheelX = 2;
    f.r().pointer(wheel);
    CHECK(space.view().x == doctest::Approx(sideways.x + 80 / sideways.zoom));
    CHECK(space.view().y == sideways.y);
    CHECK(space.view().zoom == sideways.zoom);
    // Middle-drag pans, under the move cursor.
    const auto v = space.view();
    f.pointer(ui::PointerEvent::Type::Down, at, {.button = 2});
    f.pointer(ui::PointerEvent::Type::Move, {at.x - 10, at.y});
    CHECK(f.r().cursor() == ui::Cursor::Move);
    f.pointer(ui::PointerEvent::Type::Move, at);
    f.pointer(ui::PointerEvent::Type::Up, at, {.button = 2});
    CHECK(f.r().cursor() == ui::Cursor::Arrow);
    CHECK(space.view().x == doctest::Approx(v.x));
    f.drag(at, {at.x - 40, at.y}, {.button = 2});
    CHECK(space.view().x == doctest::Approx(v.x + 40 / v.zoom));
}

TEST_CASE("rack window: knobs turn by dragging and reset by double-click; cables are drawn") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    gui::RackSpace& space = *f.racks->space();
    const model::Id osc = *model::Id::parse(p.osc), vca = *model::Id::parse(p.vca);
    const ui::Point tune = *space.controlAt(osc, "tune");
    f.drag(tune, {tune.x, tune.y - 40});  // a quarter of the travel up
    const json::Value* t = f.app->head().modules.find(osc)->params.find("tune");
    REQUIRE(t);
    CHECK(t->asDouble() == doctest::Approx(12));
    f.click(tune, {.clicks = 2});
    CHECK(!f.app->head().modules.find(osc)->params.find("tune"));
    // A cable from the oscillator's sub to the VCA's input: it sums with
    // the one there.
    const auto cables = f.app->head().cables.size();
    f.drag(*space.jackAt(osc, "sub", true), *space.jackAt(vca, "in", false));
    CHECK(f.app->head().cables.size() == cables + 1);
    // Picking up the VCA input's last cable and letting go on nothing removes it.
    const ui::Point in = *space.jackAt(vca, "in", false);
    f.drag(in, {in.x + 10, in.y + 120});
    CHECK(f.app->head().cables.size() == cables);
    // A cable dropped on a knob modulates it.
    f.drag(*space.jackAt(osc, "sub", true), *space.controlAt(vca, "level"));
    bool modulates = false;
    for (const auto& e : f.app->head().cables)
        if (e.value->to.object == vca && e.value->to.key == "level")
            modulates = e.value->amount.has_value();
    CHECK(modulates);
}

TEST_CASE("rack window: each rack keeps its view in the UI sidecar") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    f.racks->space()->setView({100, 50, 1.5});
    json::Value saved = f.racks->saveLayout();
    CHECK(saved["rack"].asString() == p.rack);
    CHECK(saved["views"][p.rack]["zoom"].asDouble() == doctest::Approx(1.5));
    f.racks->close();
    f.racks->loadLayout(saved);
    f.open();
    CHECK(f.racks->space()->view() == gui::RackSpace::View{100, 50, 1.5});
}

TEST_CASE("rack window: a cable that closes a loop is drawn as feedback") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.cable(p.vca + ".out", p.osc + ".fm");  // osc -> vca -> osc
    f.open();
    int feedback = 0;
    for (const auto& c : f.racks->space()->scene().cables) feedback += c.feedback ? 1 : 0;
    CHECK(feedback == 1);
    f.snapshot("rack-feedback.png");
}

TEST_CASE("rack window: a knob shows what a drawn curve plays, and a hand on it wins") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.exec("env.add", R"({"module":")" + p.vca +
                          R"(","param":"level","points":[{"beat":0,"value":-40},
                              {"beat":4,"value":-40},{"beat":4,"value":-10},{"beat":8,"value":-10}]})");
    f.open();
    gui::RackSpace& space = *f.racks->space();
    const model::Id vca = *model::Id::parse(p.vca);
    const auto shown = [&] {
        const auto* m = space.scene().module(vca);
        REQUIRE(m);
        return m->shown(m->type->param("level"));
    };
    auto now = std::chrono::steady_clock::now();
    (void)f.racks->tick(now);
    const auto at = [&](double beat) {
        f.exec("transport.seek", R"({"beat":)" + std::to_string(beat) + "}");
        const bool moved = f.racks->tick(now += std::chrono::seconds(1));
        f.r().frame(false);
        return std::pair{shown(), moved};
    };
    CHECK(shown() == doctest::Approx(-40));
    CHECK(at(6) == std::pair{-10.0, true});
    f.snapshot("rack-knob-drawn.png");
    CHECK(at(7) == std::pair{-10.0, false});  // nothing to draw
    // Turned from where it is seen, and not back while it is held.
    const ui::Point level = *space.controlAt(vca, "level");
    f.r().pointer({ui::PointerEvent::Type::Down, level, 1});
    f.r().pointer({ui::PointerEvent::Type::Move, {level.x, level.y - 4}, 1});
    f.racks->sync();
    const auto* own = f.app->head().modules.find(vca)->params.find("level");
    REQUIRE(own);
    CHECK(own->asDouble() > -10);
    CHECK(own->asDouble() < 0);
    at(1);
    CHECK(space.scene().module(vca)->value(space.scene().module(vca)->type->param("level")) ==
          doctest::Approx(own->asDouble()));
    f.r().pointer({ui::PointerEvent::Type::Up, {level.x, level.y - 4}, 1});
    f.frame();
    CHECK(shown() == doctest::Approx(-40));
}

TEST_CASE("rack window: Show lane on a knob makes an envelope, a lane on the home channel") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    gui::RackSpace& space = *f.racks->space();
    const model::Id vca = *model::Id::parse(p.vca);
    const ui::Point level = *space.controlAt(vca, "level");
    f.rightClick(level);
    REQUIRE(f.r().find("rack.param.menu"));
    // The strips' wording: Reset to the default, Show lane.
    {
        const auto items = ui::menuItems(*f.r().find("rack.param.menu"));
        REQUIRE(items.size() == 3);
        CHECK(items[0].label == "MIDI learn…");
        CHECK(items[1].label == "Show lane");
        CHECK(items[2].label == "Reset to 0.0 dB");
    }
    f.snapshot("rack-knob-menu.png");
    REQUIRE(f.pick("rack.param.menu", "Show lane"));
    const model::Envelope* env = nullptr;
    model::Id envId;
    for (const auto& e : f.app->head().envelopes)
        if (e.value->target.object == vca && e.value->target.param == "level") {
            env = e.value.get();
            envId = e.id;
        }
    REQUIRE(env);
    CHECK(env->visible);
    // It holds the knob's value (-6 dB) from the start.
    REQUIRE(env->points.size() == 1);
    // The arrange shows it as a lane under the rack's home channel, with
    // the knob's own scale.
    views::TrackLayout layout;
    layout.pluginScales = [scales = std::make_shared<gui::PluginScales>(*f.commands)](
                              const model::Envelope& e) { return (*scales)(e); };
    layout.show(f.app->head());
    const auto lane = layout.indexOfEnv(envId);
    REQUIRE(lane);
    const auto home = layout.indexOf(*model::Id::parse(p.track));
    REQUIRE(home);
    CHECK(*lane > *home);
    // The menu now hides (and shows) the lane instead.
    f.rightClick(level);
    REQUIRE(f.pick("rack.param.menu", "Hide lane"));
    CHECK_FALSE(f.app->head().envelopes.find(envId)->visible);
}

TEST_CASE("rack window: a plugin module shows the plug-in's name and a click opens its editor") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    const std::string sine = f.addPlugin(p.rack, "com.suppleaudio.test.sine", 440, 300);
    std::vector<model::Id> opened;
    f.racks->openEditor = [&](model::Id fx) -> Status {
        opened.push_back(fx);
        return {};
    };
    f.open();
    const model::Id id = *model::Id::parse(sine);
    const auto* m = f.racks->space()->scene().module(id);
    REQUIRE(m);
    CHECK(m->plugin);
    CHECK(m->title == "Test Sine");
    const model::RackModule* rm = f.app->head().modules.find(id);
    REQUIRE(rm);
    REQUIRE(rm->fx);
    // A click (not a drag) on it opens the plug-in's own window.
    const ui::Point at = *f.racks->space()->bodyAt(id);
    f.pointer(ui::PointerEvent::Type::Move, at);
    f.click(at);
    CHECK(opened == std::vector<model::Id>{*rm->fx});
    f.snapshot("rack-plugin.png");
}

TEST_CASE("rack window: a plug-in with channels past its pair shows the ports for them") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    const auto add = [&](const char* plugin, int x) {
        return *model::Id::parse(f.addPlugin(p.rack, plugin, x, 520));
    };
    const auto gain = add("com.suppleaudio.test.gain", 200),
               surround = add("com.suppleaudio.test.surround", 440),
               drums = add("com.suppleaudio.test.multiout", 680);
    f.open();
    auto& space = *f.racks->space();
    const auto shows = [&](model::Id module, const char* key, bool output) {
        const auto* m = space.scene().module(module);
        REQUIRE(m);
        const int port = output ? m->type->output(key) : m->type->input(key);
        REQUIRE(port >= 0);
        return std::ranges::any_of(m->face.items, [&](const auto& item) {
            using Kind = rack::PanelItem::Kind;
            return item.index == port && item.kind == (output ? Kind::Output : Kind::Input);
        });
    };
    for (const bool output : {false, true}) {
        const char* key = output ? "out_more" : "in_more";
        CHECK(shows(surround, key, output));
        CHECK(shows(drums, key, output));
        CHECK_FALSE(shows(gain, key, output));
    }
    CHECK(shows(drums, "pressure", false));

    // Dropped there, a cable brings the plug-in's third channel and those after it.
    const auto osc = *model::Id::parse(p.osc);
    f.drag(*space.jackAt(osc, "sub", true), *space.jackAt(surround, "in_more", false));
    const auto& cables = f.app->head().cables;
    CHECK(std::ranges::any_of(cables, [&](const auto& e) {
        return e.value->from.object == osc && e.value->to == model::CableEnd{surround, "in_more"};
    }));
    // A cable that is there has its port, whatever the plug-in.
    f.exec("cable.add",
           R"({"from":")" + surround.str() + R"(.out_more","to":")" + gain.str() + R"(.in_more"})");
    f.frame();
    CHECK(shows(gain, "in_more", false));
    CHECK_FALSE(shows(gain, "key_l", false));
    f.snapshot("rack-plugin-channels.png");
}

TEST_CASE("rack window: a plug-in that can be keyed shows the ports of its key") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    const auto add = [&](const char* plugin, int x) {
        return *model::Id::parse(f.addPlugin(p.rack, plugin, x, 520));
    };
    const auto gain = add("com.suppleaudio.test.gain", 200),
               ducker = add("com.suppleaudio.test.keymix", 440),
               surround = add("com.suppleaudio.test.surround-keymix", 680);
    f.open();
    auto& space = *f.racks->space();
    const auto shows = [&](model::Id module, const char* key) {
        const auto* m = space.scene().module(module);
        REQUIRE(m);
        const int port = m->type->input(key);
        REQUIRE(port >= 0);
        return std::ranges::any_of(m->face.items, [&](const auto& item) {
            return item.index == port && item.kind == rack::PanelItem::Kind::Input;
        });
    };
    for (const char* key : {"key_l", "key_r"}) {
        CHECK(shows(ducker, key));
        CHECK(shows(surround, key));
        CHECK_FALSE(shows(gain, key));
    }
    CHECK(shows(surround, "key_more"));
    CHECK_FALSE(shows(ducker, "key_more"));

    // Dropped there, a cable keys the plug-in.
    const auto osc = *model::Id::parse(p.osc);
    f.drag(*space.jackAt(osc, "sub", true), *space.jackAt(ducker, "key_l", false));
    f.drag(*space.jackAt(osc, "sub", true), *space.jackAt(surround, "key_more", false));
    const auto cable = [&](model::Id to, const char* key) {
        return std::ranges::any_of(f.app->head().cables, [&](const auto& e) {
            return e.value->from.object == osc && e.value->to == model::CableEnd{to, key};
        });
    };
    CHECK(cable(ducker, "key_l"));
    CHECK(cable(surround, "key_more"));
    // A cable that is there has its port, whatever the plug-in.
    f.exec("cable.add",
           R"({"from":")" + osc.str() + R"(.sub","to":")" + gain.str() + R"(.key_l"})");
    f.frame();
    CHECK(shows(gain, "key_l"));
    CHECK_FALSE(shows(gain, "key_more"));
    f.snapshot("rack-plugin-key.png");
    // Close up, with the names of the jacks.
    space.setView({400, 480, 1.4});
    f.snapshot("rack-plugin-key-zoom.png");
}

// music.instrument with target "rack" (docs/specs/gui-editors.md#music-code):
// the generated voice is a Plugin module whose menu opens it as code.
TEST_CASE("rack window: a generated voice's module opens it in music code") {
    const auto player = std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap";
    if (!std::filesystem::exists(player)) return;
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH, player});
    if (!f.ok) return;
    Patch p(f);
    auto made = f.exec(
        "music.instrument",
        R"j({"source":"instrument('Glass',sine(pitch)*decay(.3)*velocity)","instrument":"Glass",)j"
        R"("target":"rack","rack":")" +
            p.rack + R"("})");
    CHECK(made["rack"].asString() == p.rack);
    const auto voice = *model::Id::parse(made["module"].asString());
    const auto fx = *model::Id::parse(made["fx"].asString());
    const auto* held = f.app->head().modules.find(voice);
    REQUIRE(held);
    CHECK(held->type == model::kPluginModule);
    CHECK(held->fx == fx);
    CHECK(made["plugin"].asString() == f.app->head().fx.find(fx)->plugin.id);
    const auto sine = *model::Id::parse(f.addPlugin(p.rack, "com.suppleaudio.test.sine", 440, 300));
    std::vector<model::Id> edited;
    f.racks->editVoice = [&](model::Id which) -> Status {
        edited.push_back(which);
        return {};
    };
    REQUIRE(f.racks->showModule(voice));
    f.frame();
    CHECK(f.racks->rack() == model::Id::parse(p.rack));
    CHECK(f.racks->space()->selection() == std::set<model::Id>{voice});
    auto offers = [&](model::Id module) {
        const auto* popup = f.moduleMenu(module);
        REQUIRE(popup);
        auto items = ui::menuItems(*popup);
        const bool found = std::any_of(items.begin(), items.end(), [](const auto& i) {
            return i.label == "Edit in music code";
        });
        f.r().closePopups();
        f.frame();
        return found;
    };
    CHECK_FALSE(offers(sine));  // an ordinary plug-in has no score
    CHECK(offers(voice));
    REQUIRE(f.moduleMenu(voice));
    REQUIRE(f.pick("rack.module.menu", "Edit in music code"));
    CHECK(edited == std::vector<model::Id>{fx});
    // Without the music editor (no hook) the entry is not offered.
    f.racks->editVoice = nullptr;
    CHECK_FALSE(offers(voice));
    // A module removed meanwhile is an error, not a stale selection.
    f.exec("module.remove", R"({"module":")" + voice.str() + R"("})");
    f.frame();
    CHECK_FALSE(f.racks->showModule(voice));
}

// An instrument's Plugin module switches per_voice from its menu
// (docs/specs/music-racks.md#play-a-voice-note-by-note): checked when on, one undo step a pick,
// next to Edit in music code for a generated voice; not on an effect.
TEST_CASE("rack window: an instrument module's menu switches per-voice expression") {
    const auto player = std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap";
    if (!std::filesystem::exists(player)) return;
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH, player});
    if (!f.ok) return;
    Patch p(f);
    auto made = f.exec(
        "music.instrument",
        R"j({"source":"instrument('Glass',sine(pitch)*decay(.3)*velocity)","instrument":"Glass",)j"
        R"("target":"rack","rack":")" +
            p.rack + R"("})");
    const auto voice = *model::Id::parse(made["module"].asString());
    const auto gain = *model::Id::parse(f.addPlugin(p.rack, "com.suppleaudio.test.gain", 440, 300));
    f.racks->editVoice = [](model::Id) -> Status { return {}; };
    REQUIRE(f.racks->showModule(voice));
    f.frame();
    const std::string label = "Per-voice expression";
    // The menu's row for the switch, if offered; also whether Edit in music code is.
    struct Row {
        bool offered = false, checked = false, edit = false;
    };
    auto row = [&](model::Id module) {
        Row out;
        const auto* popup = f.moduleMenu(module);
        REQUIRE(popup);
        for (const auto& i : ui::menuItems(*popup)) {
            if (i.label == label) out = {true, i.checked, out.edit};
            if (i.label == "Edit in music code") out.edit = true;
        }
        f.r().closePopups();
        f.frame();
        return out;
    };
    auto perVoice = [&] {
        const auto* m = f.app->head().modules.find(voice);
        REQUIRE(m);
        const json::Value* v = m->params.isObject() ? m->params.find("per_voice") : nullptr;
        return v && v->isBool() && v->asBool();
    };
    CHECK_FALSE(row(gain).offered);  // an effect has no voices
    auto off = row(voice);
    CHECK(off.offered);
    CHECK_FALSE(off.checked);
    CHECK(off.edit);
    CHECK_FALSE(perVoice());

    const auto steps = f.steps();
    REQUIRE(f.moduleMenu(voice));
    REQUIRE(f.pick("rack.module.menu", label));
    CHECK(perVoice());
    CHECK(f.steps() == steps + 1);  // one undo step
    auto on = row(voice);
    CHECK(on.checked);
    CHECK(on.edit);  // Edit in music code stays

    REQUIRE(f.exec("history.undo", "{}").isObject());
    f.frame();
    CHECK_FALSE(perVoice());
    CHECK_FALSE(row(voice).checked);

    // Picked again it switches on, then off: canonical, no key left behind.
    REQUIRE(f.moduleMenu(voice));
    REQUIRE(f.pick("rack.module.menu", label));
    CHECK(perVoice());
    REQUIRE(f.moduleMenu(voice));
    REQUIRE(f.pick("rack.module.menu", label));
    CHECK_FALSE(perVoice());
    CHECK(f.app->head().modules.find(voice)->params.find("per_voice") == nullptr);
}

TEST_CASE("rack window: a plug-in that is bypassed or offline for itself is shown so") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    const auto id = *model::Id::parse(f.addPlugin(p.rack, "com.suppleaudio.test.gain", 260, 560));
    const model::Id fx = *f.app->head().modules.find(id)->fx;
    f.open();
    const auto module = [&] { return f.racks->space()->scene().module(id); };
    const auto set = [&](const char* what) {
        f.exec("fx.set", R"({"fx":")" + fx.str() + "\"," + what + "}");
        f.frame();
    };
    // Whether the menu has the row, and whether it is on.
    const auto row = [&](std::string_view label) {
        const auto* popup = f.moduleMenu(id);
        REQUIRE(popup);
        std::optional<bool> on;
        for (const auto& i : ui::menuItems(*popup))
            if (i.label == label) on = i.checked;
        f.r().closePopups();
        f.frame();
        return on;
    };
    CHECK_FALSE(module()->rests());
    CHECK(row("Bypass") == false);
    CHECK_FALSE(row("Offline"));

    set(R"("bypass":true)");
    CHECK(module()->bypass);
    CHECK(row("Bypass") == true);
    f.snapshot("rack-plugin-bypassed.png");
    REQUIRE(f.moduleMenu(id));
    REQUIRE(f.pick("rack.module.menu", "Bypass"));
    f.frame();
    CHECK_FALSE(f.app->head().fx.find(fx)->bypass);
    CHECK_FALSE(f.app->head().modules.find(id)->bypass);
    CHECK_FALSE(module()->rests());

    set(R"("offline":true)");
    CHECK(module()->offline);
    CHECK(row("Offline") == true);
    REQUIRE(f.moduleMenu(id));
    REQUIRE(f.pick("rack.module.menu", "Offline"));
    f.frame();
    CHECK_FALSE(f.app->head().fx.find(fx)->offline);
    CHECK_FALSE(module()->rests());

    // A drawn bypass, as the song comes to it.
    f.exec("env.add",
           R"({"fx":")" + fx.str() +
               R"(","param":"host.bypass","points":[{"beat":0,"value":false,"shape":"square"},
                              {"beat":4,"value":true}]})");
    auto now = std::chrono::steady_clock::now();
    (void)f.racks->tick(now);
    const auto at = [&](double beat) {
        f.exec("transport.seek", R"({"beat":)" + std::to_string(beat) + "}");
        (void)f.racks->tick(now += std::chrono::seconds(1));
        return module()->bypass;
    };
    CHECK_FALSE(at(1));
    CHECK(at(6));
    CHECK_FALSE(at(2));
}

TEST_CASE("rack window: enable a disabled plug-in or restart a failed one") {
    using Mark = gui::FxAttention::Mark;
    engine::FxFailures reports;
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    const auto id = *model::Id::parse(f.addPlugin(p.rack, "com.suppleaudio.test.sine", 260, 560));
    const auto fx = *f.app->head().modules.find(id)->fx;
    std::vector<model::Id> opened, enabled;
    f.racks->openEditor = [&](model::Id which) -> Status {
        opened.push_back(which);
        return {};
    };
    f.racks->enableFx = [&](model::Id which) { enabled.push_back(which); };
    f.racks->attention().reports = reports;
    f.open();
    const auto version = f.app->head().version;
    auto module = [&] { return f.racks->space()->scene().module(id); };
    auto menu = [&](bool restart) {
        const auto* popup = f.moduleMenu(id);
        REQUIRE(popup);
        auto items = ui::menuItems(*popup);
        REQUIRE_FALSE(items.empty());
        auto offers = [&](const char* text) {
            return std::any_of(items.begin(), items.end(),
                               [&](const auto& i) { return i.label == text; });
        };
        CHECK(offers("Restart") == restart);
        CHECK(offers("Open editor") == !restart);
        CHECK(offers("Enable") == (module()->mark == Mark::Disabled));
        if (module()->mark == Mark::Disabled) CHECK(items.front().label == "Enable");
    };
    REQUIRE(module());
    CHECK(module()->mark == Mark::None);
    // A failure notification changes no project data.
    reports[fx].reason = "it crashed";
    f.frame();
    CHECK(f.app->head().version == version);
    CHECK(module()->mark == Mark::Failed);
    CHECK(module()->subtitle == "failed");
    f.snapshot("rack-plugin-failed.png");
    const auto body = *f.racks->space()->bodyAt(id);
    f.pointer(ui::PointerEvent::Type::Move, body);
    f.click(body);
    CHECK(opened.empty());
    CHECK(f.racks->status() ==
          "Test Sine failed (it crashed). Right-click the module and choose Restart.");
    menu(true);
    REQUIRE(f.pick("rack.module.menu", "Restart"));
    // Reloading the rack may also log a rack.get.
    const auto& log = f.app->records();
    const auto record = std::find_if(log.rbegin(), log.rend(),
                                     [](const auto& r) { return r.command == "fx.restart"; });
    REQUIRE(record != log.rend());
    REQUIRE(record->ok);
    REQUIRE(record->args.find("fx"));
    CHECK(record->args.find("fx")->asString() == fx.str());
    CHECK(f.racks->status().find("failed") == std::string::npos);

    // A disabled override wins even while the old failure is still reported.
    f.exec("plugin.override", R"({"plugin":"com.suppleaudio.test.sine","mode":"disable"})");
    f.frame();
    CHECK(f.app->head().version == version);
    CHECK(module()->mark == Mark::Disabled);
    CHECK(module()->subtitle == "disabled");
    f.snapshot("rack-plugin-disabled.png");
    menu(false);
    REQUIRE(f.pick("rack.module.menu", "Enable"));
    CHECK(enabled == std::vector<model::Id>{fx});
    f.exec("plugin.override", R"({"plugin":"com.suppleaudio.test.sine","mode":"normal"})");
    f.frame();
    CHECK(module()->mark == Mark::Failed);
    reports.clear();
    f.frame();
    CHECK(module()->mark == Mark::None);
    CHECK(module()->subtitle != "disabled");
    CHECK(module()->subtitle != "failed");
    menu(false);
    REQUIRE(f.pick("rack.module.menu", "Open editor"));
    CHECK(opened == std::vector<model::Id>{fx});
}

TEST_CASE("rack window: a display hears the pointer; its edits are one undo step a press") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    gui::RackSpace& space = *f.racks->space();
    const model::Id scope = *model::Id::parse(p.scope);
    auto time = [&]() -> double {
        const json::Value* t = f.app->head().modules.find(scope)->params.find("time");
        return t ? t->asDouble() : 20.0;
    };
    // The display is at (10, 32) 130 x 64 on the module at (620, 300).
    auto at = [&](double x, double y) {
        return space.toWindow({620.0f + float(x), 300.0f + float(y)});
    };
    const std::size_t steps = f.steps();
    // A hover is heard (the display outlines itself) but edits nothing.
    f.pointer(ui::PointerEvent::Type::Move, at(70, 60));
    CHECK(time() == doctest::Approx(20));
    f.snapshot("rack-display-hover.png");
    // A drag across it sets Time, and the module stays where it is.
    f.drag(at(12, 60), at(138, 60));
    CHECK(time() > 800);  // 98 % across, on its log scale
    CHECK(f.app->head().modules.find(scope)->x == doctest::Approx(620));
    CHECK(f.steps() == steps + 1);
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(time() == doctest::Approx(20));
    // The wheel over it, one step; Ctrl+wheel zooms the space.
    ui::PointerEvent wheel;
    wheel.type = ui::PointerEvent::Type::Wheel;
    wheel.pos = at(70, 60);
    wheel.wheelY = 1;
    f.r().pointer(wheel);
    f.frame();
    CHECK(time() == doctest::Approx(30));
    const auto beforeScroll = space.view();
    wheel.mods = ui::kCtrl;
    f.r().pointer(wheel);
    CHECK(space.view().zoom > beforeScroll.zoom);
    CHECK(time() == doctest::Approx(30));
    // Elsewhere on the module, a drag still moves it.
    f.drag(at(75, 10), at(95, 10));
    CHECK(f.app->head().modules.find(scope)->x > 620);
}

TEST_CASE("rack window: one brush stroke edits a whole stock wave and undoes together") {
    Fixture f;
    if (!f.ok) return;
    auto made = f.exec("rack.add", R"({"name":"Drawing"})");
    const auto table = *model::Id::parse(f.add(made["rack"].asString(), "table", 42, 32));
    f.open();
    auto& space = *f.racks->space();
    space.setView({0, 0, 1.0});
    f.frame();
    const auto steps = f.steps();
    auto at = [&](float x, float y) { return space.toWindow({42 + x, 32 + y}); };
    // Just four mouse moves must paint every point between the two ends.
    f.drag(at(19, 41), at(349, 101));
    const auto& points = f.app->head().modules.find(table)->params;
    for (int i = 0; i < 16; ++i) {
        const auto* v = points.find("a_" + std::to_string(i + 1));
        REQUIRE(v);
        CHECK(v->asDouble() == doctest::Approx(100.0 - 200.0 * i / 15));
        CHECK_FALSE(points.find("b_" + std::to_string(i + 1)));
    }
    CHECK(f.steps() == steps + 1);
    f.snapshot("rack-wave-sketch.png");
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(f.app->head().modules.find(table)->params.size() == 0);
}

TEST_CASE("rack window: a knob learns a MIDI controller from its menu, shows it and forgets it") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    const model::Id vca = *model::Id::parse(p.vca);
    auto menu = [&] {
        const ui::Point level = *f.racks->space()->controlAt(vca, "level");
        f.rightClick(level);
        REQUIRE(f.r().find("rack.param.menu"));
    };
    menu();
    REQUIRE(f.pick("rack.param.menu", "MIDI learn"));
    REQUIRE(f.r().find("learn"));
    engine::EngineApp::ControlEvent e;
    e.midi.bytes[0] = 0xb0;
    e.midi.bytes[1] = 9;
    e.midi.bytes[2] = 127;
    f.actions->controls().hear({e});
    f.frame();
    REQUIRE(f.r().click("learn.ok"));
    f.frame();
    const auto& learn = f.app->head().modules.find(vca)->learn;
    REQUIRE(learn.size() == 1);
    CHECK(learn[0].param == "level");
    CHECK(learn[0].control.number == 9);
    CHECK(f.racks->space()->scene().module(vca)->learned.contains("level"));
    f.racks->space()->setView({420, 40, 2.0});
    f.snapshot("rack-learned.png");
    // The menu names the controller, and removes it.
    menu();
    const auto items = ui::menuItems(*f.r().find("rack.param.menu"));
    CHECK(std::any_of(items.begin(), items.end(), [](const ui::MenuItem& m) {
        return m.label.rfind("MIDI learn… (CC 9", 0) == 0;
    }));
    REQUIRE(f.pick("rack.param.menu", "Remove MIDI learn"));
    CHECK(f.app->head().modules.find(vca)->learn.empty());
    CHECK_FALSE(f.racks->space()->scene().module(vca)->learned.contains("level"));
}

TEST_CASE(
    "rack window: a cable dropped on a plugin module modulates a parameter picked from a list") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    const std::string gain = f.addPlugin(p.rack, "com.suppleaudio.test.gain", 840, 300);
    f.open();
    gui::RackSpace& space = *f.racks->space();
    space.frameAll();
    f.frame();
    const model::Id id = *model::Id::parse(gain), osc = *model::Id::parse(p.osc);
    const model::Id fx = *f.app->head().modules.find(id)->fx;
    const std::size_t cables = f.app->head().cables.size();
    // Dropped on the body: the plug-in's modulatable parameters (Gain; not
    // the stepped Latency), searchable.
    f.drag(*space.jackAt(osc, "out", true), *space.bodyAt(id));
    const ui::Node* picker = f.r().find("rack.params");
    REQUIRE(picker);
    CHECK(picker->valueText() == "Gain");
    f.snapshot("rack-plugin-params.png");
    f.r().text("lat");
    f.frame();
    CHECK(f.r().find("rack.params")->valueText().empty());
    f.r().key(SDLK_BACKSPACE);
    f.r().key(SDLK_BACKSPACE);
    f.r().key(SDLK_BACKSPACE);
    f.r().text("ga");
    f.frame();
    CHECK(f.r().find("rack.params")->valueText() == "Gain");
    f.r().key(SDLK_RETURN);
    f.frame();
    CHECK_FALSE(f.r().find("rack.params"));
    REQUIRE(f.app->head().cables.size() == cables + 1);
    std::optional<model::Id> made;
    for (const auto& c : f.app->head().cables)
        if (c.value->to.object == fx) made = c.id;
    REQUIRE(made);
    const model::Cable& cable = *f.app->head().cables.find(*made);
    CHECK(cable.to.key == "gain");
    CHECK(cable.amount == 0.5);
    // It ends in a socket on the module's edge, named on hover.
    const auto* m = space.scene().module(id);
    REQUIRE(m);
    CHECK(m->mods == std::vector<std::string>{"gain"});
    const ui::Point socket = *space.socketAt(id, "gain");
    f.pointer(ui::PointerEvent::Type::Move, socket);
    CHECK(space.hoverText() == "Gain · +50 %");
    space.setView({780, 220, 2.0});
    f.frame();
    f.pointer(ui::PointerEvent::Type::Move, *space.socketAt(id, "gain"));
    f.snapshot("rack-plugin-mod.png");
    // Its amount drags like a knob's ring: one undo step.
    {
        const ui::Point at = *space.socketAt(id, "gain");
        f.drag(at, {at.x, at.y - 40});
    }
    CHECK(f.app->head().cables.find(*made)->amount == doctest::Approx(0.75));
    REQUIRE(f.exec("history.undo", "{}").isObject());
    f.frame();
    CHECK(f.app->head().cables.find(*made)->amount == doctest::Approx(0.5));
    // The cable's right-click names the parameter, sets the amount, removes it.
    auto menu = [&] {
        const ui::Point at = *space.socketAt(id, "gain");
        f.rightClick(at);
        REQUIRE(f.r().find("rack.cable.menu"));
    };
    menu();
    const auto items = ui::menuItems(*f.r().find("rack.cable.menu"));
    REQUIRE(items.size() >= 2);
    CHECK(items[0].label == "Gain on Test Gain");
    CHECK(items[1].label == "Amount: +50 %…");
    REQUIRE(f.pick("rack.cable.menu", "Amount"));
    auto* amount = dynamic_cast<ui::TextField*>(f.r().find("rack.cable.amount"));
    REQUIRE(amount);
    amount->setText("-25 %");
    f.r().key(SDLK_RETURN);
    f.frame();
    CHECK(f.app->head().cables.find(*made)->amount == doctest::Approx(-0.25));
    // Right-clicking the cord itself opens the same menu.
    space.frameAll();
    f.frame();
    const ui::Point cord = *space.cableAt(*made);
    f.pointer(ui::PointerEvent::Type::Move, cord);
    f.rightClick(cord);
    REQUIRE(f.pick("rack.cable.menu", "Remove cable"));
    CHECK_FALSE(f.app->head().cables.find(*made));
    CHECK(space.scene().module(id)->mods.empty());
}

TEST_CASE("rack window: a plug-in without semantic keys is modulated by its parameter ids") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    // A third-party-style plug-in: CLAP parameters and no semantic keys.
    const std::string raw = f.addPlugin(p.rack, "com.suppleaudio.test.raw-gain", 840, 300);
    f.open();
    gui::RackSpace& space = *f.racks->space();
    space.frameAll();
    f.frame();
    const model::Id id = *model::Id::parse(raw), osc = *model::Id::parse(p.osc);
    const model::Id fx = *f.app->head().modules.find(id)->fx;
    // The list names its parameters; the cable reaches one by its CLAP id.
    f.drag(*space.jackAt(osc, "out", true), *space.bodyAt(id));
    const ui::Node* picker = f.r().find("rack.params");
    REQUIRE(picker);
    CHECK(picker->valueText() == "Gain");
    f.r().key(SDLK_RETURN);
    f.frame();
    CHECK_FALSE(f.r().find("rack.params"));
    std::optional<model::Id> made;
    for (const auto& c : f.app->head().cables)
        if (c.value->to.object == fx) made = c.id;
    REQUIRE(made);
    CHECK(f.app->head().cables.find(*made)->to.key == "0");
    CHECK(f.racks->status().rfind("Bells", 0) == 0);  // no error
    // The engine takes it: no problems with the rack.
    const json::Value got = f.exec("rack.get", R"({"rack":")" + p.rack + R"("})");
    const json::Value* problems = got.find("problems");
    CHECK((!problems || problems->size() == 0));
    // Its socket and its menu name the parameter.
    const auto* m = space.scene().module(id);
    REQUIRE(m);
    CHECK(m->mods == std::vector<std::string>{"0"});
    f.pointer(ui::PointerEvent::Type::Move, *space.socketAt(id, "0"));
    CHECK(space.hoverText() == "Gain · +50 %");
    // Saved and reopened: the same cable, still named.
    const std::string path = (f.dir / "raw.json").generic_string();
    f.exec("project.save", R"({"path":")" + path + R"("})");
    f.exec("project.open", R"({"path":")" + path + R"("})");
    f.frame();
    REQUIRE(f.app->head().cables.find(*made));
    CHECK(f.app->head().cables.find(*made)->to.key == "0");
    REQUIRE(f.racks->space()->scene().module(id));
    CHECK(f.racks->space()->scene().module(id)->modName("0") == "Gain");
    // A Macro driving it is named after the parameter too.
    const std::string macro = f.add(p.rack, "macro", 40, 520);
    f.cable(macro + ".out_1", fx.str() + ".0");
    gui::racks::PluginParamCache cache(*f.app);
    gui::RackDevice::Hooks hooks;
    hooks.paramName = [&](model::Id at, const std::string& key) { return cache.name(at, key); };
    const auto shown = gui::RackDevice(*f.app, *model::Id::parse(p.rack), hooks).shown();
    REQUIRE(shown.size() == 1);
    CHECK(shown[0].name == "Test Raw Gain Gain");
}

TEST_CASE("rack window: a parameter without modulation of its own takes a cable, and an envelope") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    const auto fixed =
        *model::Id::parse(f.addPlugin(p.rack, "com.suppleaudio.test.fixed-gain", 840, 300));
    f.open();
    gui::RackSpace& space = *f.racks->space();
    space.frameAll();
    f.frame();
    const model::Id fx = *f.app->head().modules.find(fixed)->fx;
    // As every parameter of a VST3: the continuous ones are listed, the stepped Latency is not.
    model::FxInstance vst3 = *f.app->head().fx.find(fx);
    vst3.plugin.format = "vst3";
    for (const auto& plugin : {*f.app->head().fx.find(fx), vst3}) {
        const auto params = gui::racks::pluginParams(*f.app, plugin);
        CHECK(params.note.empty());
        REQUIRE(params.params.size() == 2);
        CHECK(params.params[0].modulatable);
        CHECK_FALSE(params.params[1].modulatable);
    }
    f.drag(*space.jackAt(*model::Id::parse(p.osc), "out", true), *space.bodyAt(fixed));
    REQUIRE(f.r().find("rack.params"));
    CHECK(f.r().find("rack.params")->valueText() == "Gain");
    const auto version = f.app->head().version;
    f.r().key(SDLK_RETURN);
    f.frame();
    CHECK(f.app->head().version == version + 1);
    CHECK(std::any_of(f.app->head().envelopes.begin(), f.app->head().envelopes.end(),
                      [&](const auto& e) { return e.value->target.object == fx; }));
    CHECK(space.scene().module(fixed)->mods == std::vector<std::string>{"0"});
}

TEST_CASE("rack window: a knob learned in the window turns on screen when its controller moves") {
    MidiDevice device("nanoKONTROL2 CTRL");
    engine::DummyBackend& backend = device.backend;
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.app->attachCommands(*f.dispatcher);
    f.open();
    const model::Id vca = *model::Id::parse(p.vca);
    // Bound through the knob's menu and the learn dialog.
    const ui::Point level = *f.racks->space()->controlAt(vca, "level");
    f.rightClick(level);
    REQUIRE(f.pick("rack.param.menu", "MIDI learn"));
    engine::EngineApp::ControlEvent heard;
    heard.midi.bytes[0] = 0xb0;
    heard.midi.bytes[1] = 21;
    heard.midi.bytes[2] = 64;
    f.actions->controls().hear({heard});
    f.frame();
    REQUIRE(f.r().click("learn.ok"));
    f.frame();
    REQUIRE(f.app->head().modules.find(vca)->learn.size() == 1);
    // The controller turns it; the window's knob follows, along the same travel.
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                               {.anticipative = false}));
    auto turn = [&](std::uint8_t value) {
        device.send({.frame = 0, .port = 0, .size = 3, .bytes = {0xb0, 21, value}});
        backend.run(1);
        f.app->pollControl();
        f.frame();
        const auto* m = f.racks->space()->scene().module(vca);
        REQUIRE(m);
        const int index = m->type->param("level");
        REQUIRE(index >= 0);
        const auto& param = m->type->params()[static_cast<std::size_t>(index)];
        return std::pair{param, m->values[static_cast<std::size_t>(index)]};
    };
    for (std::uint8_t value : {std::uint8_t{127}, std::uint8_t{0}, std::uint8_t{90}}) {
        const auto [param, shown] = turn(value);
        INFO("CC value " << int(value));
        CHECK(shown == doctest::Approx(rack::knobValue(param, value / 127.0)));
        CHECK(rack::knobPosition(param, shown) == doctest::Approx(value / 127.0));
    }
    f.app->stopEngine();
}

TEST_CASE("rack window: a big patch at 1400x900 and at a small size") {
    for (const auto& [w, h, name] :
         {std::tuple{1400, 900, "rack-big.png"}, std::tuple{800, 500, "rack-big-small.png"}}) {
        Fixture f(ui::Theme::dark(), {}, w, h);
        if (!f.ok) return;
        auto r = f.exec("rack.add", R"({"name":"Big"})");
        bigPatch(f, r["rack"].asString(), r["out"].asString());
        f.open();
        f.racks->space()->frameAll();
        f.frame();
        gui::RackSpace& space = *f.racks->space();
        CHECK(space.scene().modules.size() >= 29);
        CHECK(space.scene().cables.size() >= 40);
        // Everything fits, however small the window: names stand in for faces.
        const ui::Rect all = space.scene().bounds();
        const ui::Rect seen = space.visibleSpace();
        CHECK(seen.contains({all.x, all.y}));
        CHECK(seen.contains({all.right(), all.bottom()}));
        f.snapshot(name);
        // Over a module, its cables stand out and the rest step back.
        for (const auto& m : space.scene().modules)
            if (m.title == "Mixer") {
                f.pointer(ui::PointerEvent::Type::Move, *space.bodyAt(m.id));
                break;
            }
        f.snapshot(w > 1000 ? "rack-big-hover.png" : "rack-big-small-hover.png");
        if (w > 1000) {  // at 100 %, on the voices
            for (const auto& m : space.scene().modules)
                if (m.title == "Filter") space.select({m.id});
            space.frame(space.selection());
            space.setView({space.view().x - 300, space.view().y - 100, 1.0});
            f.frame();
            f.snapshot("rack-big-100.png");
        }
    }
}

TEST_CASE("rack window: copy, paste, cut and duplicate keep the cables among the modules") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    gui::RackSpace& space = *f.racks->space();
    const model::Id osc = *model::Id::parse(p.osc), vca = *model::Id::parse(p.vca);
    auto count = [&](model::Id rack) {
        std::size_t modules = 0, cables = 0;
        for (const auto& m : f.app->head().modules) modules += m.value->rack == rack;
        for (const auto& c : f.app->head().cables)
            if (const auto* m = f.app->head().modules.find(c.value->from.object))
                cables += m->rack == rack;
        return std::pair{modules, cables};
    };
    const model::Id rack = *model::Id::parse(p.rack);
    const auto [modules, cables] = count(rack);
    // Osc and VCA, with the cable between them (not the ones from outside).
    space.select({osc, vca});
    f.r().key(SDLK_C, ui::kCtrl);
    const ui::Rect b = space.bounds();
    const ui::Point to{b.x + b.w - 260, b.y + b.h - 220};
    f.pointer(ui::PointerEvent::Type::Move, to);
    f.r().key(SDLK_V, ui::kCtrl);
    f.frame();
    CHECK(count(rack) == std::pair{modules + 2, cables + 1});
    REQUIRE(space.selection().size() == 2);
    double left = 1e9, top = 1e9;
    for (model::Id id : space.selection()) {
        left = std::min(left, space.scene().module(id)->x);
        top = std::min(top, space.scene().module(id)->y);
    }
    const ui::Point at = space.toSpace(to);
    CHECK(std::abs(left - double(at.x)) < 1);
    CHECK(std::abs(top - double(at.y)) < 1);
    // Ctrl+D duplicates what is selected, cables too.
    f.r().key(SDLK_D, ui::kCtrl);
    f.frame();
    CHECK(count(rack) == std::pair{modules + 4, cables + 2});
    // Into another rack, from the engine's clipboard (rack.paste).
    REQUIRE(f.racks->addRack());
    f.frame();
    const model::Id second = *f.racks->rack();
    const auto [modules2, cables2] = count(second);
    f.r().key(SDLK_V, ui::kCtrl);
    f.frame();
    CHECK(count(second) == std::pair{modules2 + 2, cables2 + 1});
    // Cut takes them away; paste brings them back.
    f.r().key(SDLK_X, ui::kCtrl);
    f.frame();
    CHECK(count(second) == std::pair{modules2, cables2});
    f.r().key(SDLK_V, ui::kCtrl);
    f.frame();
    CHECK(count(second) == std::pair{modules2 + 2, cables2 + 1});
    // Arrows nudge the selection (Shift: finely), one undo step a press.
    const model::Id one = *space.selection().begin();
    space.select({one});
    const double x = space.scene().module(one)->x;
    f.r().key(SDLK_RIGHT);
    f.frame();
    CHECK(f.app->head().modules.find(one)->x == doctest::Approx(x + 10));
    f.r().key(SDLK_LEFT, ui::kShift);
    f.frame();
    CHECK(f.app->head().modules.find(one)->x == doctest::Approx(x + 9));
    // Shift+Home fills the view with the selection.
    space.setView({-2000, -2000, 0.5});
    f.r().key(SDLK_HOME, ui::kShift);
    f.frame();
    const ui::Rect seen = space.visibleSpace();
    const auto* m = space.scene().module(one);
    CHECK(seen.contains({float(m->x), float(m->y)}));
    CHECK(space.view().zoom > 1.0);  // filled (at most 150 %)
    CHECK(space.view().zoom <= 1.5);
}

TEST_CASE("rack window: Delete, Backspace and Alt+C delete the selection, and stop there") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    gui::RackSpace& space = *f.racks->space();
    // What the window leaves unhandled reaches the app's keys (the arrange
    // view's edit.delete): none of these.
    std::vector<int> leaked;
    f.r().onUnhandledKey = [&](const ui::KeyEvent& e) {
        leaked.push_back(e.key);
        return false;
    };
    const struct {
        int key;
        unsigned mods;
        const std::string* module;
    } presses[] = {
        {SDLK_DELETE, 0, &p.osc}, {SDLK_BACKSPACE, 0, &p.vca}, {SDLK_C, ui::kAlt, &p.scope}};
    for (const auto& press : presses) {
        const model::Id id = *model::Id::parse(*press.module);
        REQUIRE(f.app->head().modules.find(id));
        space.select({id});
        f.r().key(press.key, press.mods);
        f.frame();
        CHECK_FALSE(f.app->head().modules.find(id));
        CHECK(space.selection().empty());
        // With nothing selected, the key deletes nothing and goes no further.
        const auto version = f.app->head().version;
        f.r().key(press.key, press.mods);
        f.frame();
        CHECK(f.app->head().version == version);
    }
    CHECK(leaked.empty());
}

TEST_CASE(
    "a Rack device names a Macro's plug-in parameter target after the parameter, "
    "asking the plug-in once") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    const std::string gain = f.addPlugin(p.rack, "com.suppleaudio.test.gain", 840, 300);
    const std::string macro = f.add(p.rack, "macro", 40, 520, R"(,"label":"Hands")");
    const model::Id fx = *f.app->head().modules.find(*model::Id::parse(gain))->fx;
    // By its key: named as the plug-in writes it.
    f.cable(macro + ".out_1", fx.str() + ".gain");
    f.cable(macro + ".out_2", p.vca + ".level");
    gui::racks::PluginParamCache cache(*f.app);
    gui::RackDevice::Hooks hooks;
    hooks.paramName = [&](model::Id id, const std::string& key) { return cache.name(id, key); };
    const model::Id rack = *model::Id::parse(p.rack);
    {
        gui::RackDevice device(*f.app, rack, hooks);
        const auto shown = device.shown();
        REQUIRE(shown.size() == 2);
        CHECK(shown[0].name == "Test Gain Gain");
        CHECK(shown[1].name == "VCA level");
    }
    CHECK(cache.asked() == 1);
    // Built again, and the rack window's sockets named: the plug-in is not
    // asked again (the views share the answers).
    gui::RackDevice again(*f.app, rack, hooks);
    CHECK(again.shown()[0].name == "Test Gain Gain");
    f.open();
    const auto* m = f.racks->space()->scene().module(*model::Id::parse(gain));
    REQUIRE(m);
    CHECK(m->modName("gain") == "Gain");
    CHECK(cache.asked() == 1);
    // Without the names: the key.
    CHECK(gui::RackDevice(*f.app, rack, {}).shown()[0].name == "Test Gain gain");
    // The same fx id holding another plug-in (a new project): asked again.
    REQUIRE(f.exec("project.new", "{}").isObject());
    const std::string rack2 = f.exec("rack.add", "{}")["rack"].asString();
    const std::string edge =
        f.exec("module.add",
               R"({"rack":")" + rack2 + R"(","plugin":"com.suppleaudio.test.edge"})")["module"]
            .asString();
    REQUIRE(*f.app->head().modules.find(*model::Id::parse(edge))->fx == fx);
    CHECK(cache.of(fx).find("gain") == nullptr);
    CHECK(cache.asked() == 2);
}

TEST_CASE("rack window: a cut plugin module pastes into another rack with its settings") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    Patch p(f);
    const std::string gain = f.addPlugin(p.rack, "com.suppleaudio.test.gain", 840, 300);
    const model::Id id = *model::Id::parse(gain), osc = *model::Id::parse(p.osc);
    f.cable(p.osc + ".out", gain + ".in_l");
    const std::string fx = f.app->head().modules.find(id)->fx->str();
    f.exec("fx.param.set", R"({"fx":")" + fx + R"(","values":{"gain":-17}})");
    f.open();
    gui::RackSpace& space = *f.racks->space();
    // Nothing copied yet: the space's Paste is off.
    auto pasteEnabled = [&] {
        const ui::Node* menu = f.spaceMenu();
        REQUIRE(menu);
        bool on = false;
        for (const auto& item : ui::menuItems(*menu))
            if (item.label == "Paste") on = item.enabled;
        f.r().closePopups();
        f.frame();
        return on;
    };
    CHECK_FALSE(pasteEnabled());
    space.select({id, osc});
    f.r().key(SDLK_X, ui::kCtrl);
    f.frame();
    CHECK_FALSE(f.app->head().modules.find(id));
    CHECK(pasteEnabled());
    REQUIRE(f.racks->addRack());
    f.frame();
    const model::Id second = *f.racks->rack();
    f.r().key(SDLK_V, ui::kCtrl);
    f.frame();
    REQUIRE(space.selection().size() == 2);
    std::optional<model::Id> pasted;
    for (model::Id m : space.selection()) {
        const auto* rm = f.app->head().modules.find(m);
        REQUIRE(rm);
        CHECK(rm->rack == second);
        if (rm->fx) pasted = rm->fx;
    }
    REQUIRE(pasted);
    // The plug-in keeps its gain, and the cable between them comes too.
    const auto value =
        f.exec("fx.param.get", R"({"fx":")" + pasted->str() + R"(","param":"gain"})")["value"];
    CHECK(value.asDouble() == doctest::Approx(-17));
    std::size_t cables = 0;
    for (const auto& c : f.app->head().cables)
        cables += space.selection().contains(c.value->from.object) &&
                  space.selection().contains(c.value->to.object);
    CHECK(cables == 1);
    // One undo step takes the paste away.
    const std::set<model::Id> made = space.selection();
    f.exec("history.undo", "{}");
    f.frame();
    for (model::Id m : made) CHECK_FALSE(f.app->head().modules.find(m));
    CHECK_FALSE(f.app->head().fx.find(*pasted));
    CHECK_FALSE(f.app->head().modules.find(id));  // the cut stays cut
}

TEST_CASE("rack window: stopped, a patch that follows the song says to press play") {
    Fixture f;
    if (!f.ok) return;
    auto made = f.exec("rack.add", R"({"name":"Bells"})");
    const std::string rack = made["rack"].asString();
    f.open();
    const std::string hint = "Stopped: press play to start the patch";
    auto hinted = [&] { return f.racks->status().find(hint) != std::string::npos; };
#if defined(__APPLE__)
    CHECK(f.racks->status().find("Cmd+wheel: zoom") != std::string::npos);
    CHECK(f.racks->status().find("Ctrl+wheel: zoom") == std::string::npos);
#else
    CHECK(f.racks->status().find("Ctrl+wheel: zoom") != std::string::npos);
    CHECK(f.racks->status().find("Cmd+wheel: zoom") == std::string::npos);
#endif
    CHECK_FALSE(hinted());  // nothing in it follows the song
    // An instrument plays from notes: no hint.
    f.exec("rack.preset.load", R"({"rack":")" + rack + R"(","name":"Ink Wash"})");
    f.frame();
    CHECK_FALSE(hinted());
    // Glass Orchard follows the song through Pulse Bank.
    f.exec("rack.remove", R"({"rack":")" + rack + R"("})");
    made = f.exec("rack.add", R"({"name":"Bells"})");
    f.exec("rack.preset.load",
           R"({"rack":")" + made["rack"].asString() + R"(","name":"Glass Orchard"})");
    f.racks->open(model::Id::parse(made["rack"].asString()));
    f.frame();
    CHECK(hinted());
    f.snapshot("rack-stopped-hint.png");
    // Playing, it goes, without any edit; stopped again, it is back.
    engine::DummyBackend backend(
        engine::DummyBackend::Options{.mode = engine::DummyBackend::Mode::Manual});
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    auto now = std::chrono::steady_clock::now();
    f.racks->tick(now += std::chrono::seconds(1));
    CHECK(hinted());
    f.app->engine()->play();
    backend.run(2);
    CHECK(f.racks->tick(now += std::chrono::seconds(1)));
    CHECK_FALSE(hinted());
    const auto* status = dynamic_cast<const ui::Label*>(f.r().find("rack.status"));
    REQUIRE(status);
    CHECK(status->valueText().find(hint) == std::string::npos);
    f.app->engine()->pause();
    backend.run(1);
    f.racks->tick(now += std::chrono::seconds(1));
    CHECK(hinted());
    CHECK(status->valueText().find(hint) != std::string::npos);
    f.app->stopEngine();
}

TEST_CASE("rack window: a cable glows with its source's signal, even from out of view") {
    Fixture f;
    if (!f.ok) return;
    const std::string rack = f.exec("rack.add", R"({"name":"Glow"})")["rack"].asString();
    const std::string lfo = f.add(rack, "lfo", 0, 0), vca = f.add(rack, "vca", 1600, 0);
    const std::string far = f.add(rack, "wander", -2000, 0);
    f.cable(lfo + ".out", vca + ".in");
    f.open();
    const model::Id lfoId = *model::Id::parse(lfo), vcaId = *model::Id::parse(vca);
    const model::Id farId = *model::Id::parse(far);
    auto watched = [&](model::Id id) {
        const rack::Instance* in = f.app->moduleInstance(id);
        REQUIRE(in);
        return in->watched();
    };

    SUBCASE("the source of a cable across the view is measured, not watched") {
        engine::DummyBackend backend(
            engine::DummyBackend::Options{.mode = engine::DummyBackend::Mode::Manual});
        REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                                   {.anticipative = false}));
        backend.run(1);
        // Neither end in view, the cable's middle is.
        f.racks->space()->setView({600, -40, 1.0});
        f.frame();
        const auto sources = f.racks->space()->cableSources(f.racks->space()->visibleSpace());
        CHECK(sources == std::vector<model::Id>{lfoId});
        auto now = std::chrono::steady_clock::now();
        auto lfoModule = [&] { return f.racks->space()->scene().module(lfoId); };
        // Stopped, there is no level to read.
        f.racks->tick(now += std::chrono::seconds(1));
        CHECK_FALSE(lfoModule()->measured);
        f.app->engine()->play();
        backend.run(8);
        f.racks->tick(now += std::chrono::seconds(1));
        CHECK_FALSE(watched(lfoId));  // no telemetry for it
        CHECK_FALSE(watched(vcaId));  // takes it, feeds nothing
        CHECK_FALSE(watched(farId));
        CHECK_FALSE(lfoModule()->live);
        REQUIRE(lfoModule()->measured);
        const int out = lfoModule()->type->output("out");
        REQUIRE(out >= 0);
        REQUIRE(static_cast<std::size_t>(out) < lfoModule()->levels.size());
        CHECK(lfoModule()->levels[static_cast<std::size_t>(out)] ==
              doctest::Approx(static_cast<double>(f.app->moduleOutputLevel(lfoId, "out"))));
        CHECK(lfoModule()->levels[static_cast<std::size_t>(out)] > 0.0f);
        CHECK_FALSE(f.racks->space()->scene().module(farId)->measured);
        // Out of view altogether, it is not measured.
        f.racks->space()->setView({-6000, -40, 1.0});
        f.frame();
        f.racks->tick(now += std::chrono::seconds(1));
        CHECK_FALSE(lfoModule()->measured);
        // In view, it is watched again.
        f.racks->space()->setView({-20, -40, 1.0});
        f.frame();
        f.racks->tick(now += std::chrono::seconds(1));
        CHECK(watched(lfoId));
        CHECK_FALSE(lfoModule()->measured);
        f.app->stopEngine();
    }

    SUBCASE("the glow follows the level") {
        f.racks->space()->setView({-20, -40, 1.0});
        f.frame();
        auto* m = f.racks->space()->scene().module(lfoId);
        REQUIRE(m);
        REQUIRE(m->type);
        const auto from =
            f.racks->space()->scene().endPoint(f.racks->space()->scene().cables.at(0).from, true);
        REQUIRE(from);
        const std::size_t n = m->type->outputs().size();
        const int out = m->type->output("out");
        REQUIRE(out >= 0);
        // The light around the cable, away from its jack (whose own glow
        // follows the same level).
        auto light = [&](double level, bool measured = false) {
            // From its telemetry, or measured (out of view): the same glow.
            m->live = !measured;
            m->measured = measured;
            m->levels.assign(n, 0.0f);
            m->levels[static_cast<std::size_t>(out)] = static_cast<float>(level);
            m->telemetry.outputs.assign(n, 0.0);
            m->telemetry.peaks.assign(n, 0.0f);
            m->telemetry.channels.assign(n, 1);
            m->telemetry.outputs[static_cast<std::size_t>(out)] = level;
            m->telemetry.peaks[static_cast<std::size_t>(out)] = static_cast<float>(level);
            f.racks->space()->telemetryChanged();
            f.r().damageAll();
            f.r().frame(false);
            const gui::Image image = f.r().readBack();
            const ui::Point a = f.racks->space()->toWindow(*from);
            const ui::Rect seen = f.racks->space()->bounds();
            long sum = 0;
            for (int y = static_cast<int>(seen.y); y < static_cast<int>(seen.bottom()); ++y)
                for (int x = static_cast<int>(a.x) + 120; x < static_cast<int>(a.x) + 320; ++x) {
                    if (x < 0 || y < 0 || x >= image.width || y >= image.height) continue;
                    const std::size_t i = (static_cast<std::size_t>(y) * image.width + x) * 4;
                    sum += image.rgba[i] + image.rgba[i + 1] + image.rgba[i + 2];
                }
            return sum;
        };
        const long dark = light(0), lit = light(1);
        f.snapshot("rack-cable-glow.png");
        CHECK(lit > dark + dark / 50);
        CHECK(light(0) == dark);
        f.snapshot("rack-cable-quiet.png");
        CHECK(light(1, true) == lit);
        CHECK(light(0, true) == dark);
    }
}

TEST_CASE("rack window: Tidy up lays out the rack, or the selection, in one undo step") {
    Fixture f;
    if (!f.ok) return;
    auto made = f.exec("rack.add", R"({"name":"Heap"})");
    const std::string rack = made["rack"].asString(), out = made["out"].asString();
    // A heap: every module on the same spot.
    const std::string lfo = f.add(rack, "lfo", 300, 200), vco = f.add(rack, "vco", 300, 200);
    const std::string vca = f.add(rack, "vca", 300, 200), adsr = f.add(rack, "adsr", 300, 200);
    f.exec("module.set", R"({"module":")" + out + R"(","x":300,"y":200})");
    f.cable(lfo + ".out", vco + ".exp_fm");
    f.cable(vco + ".sine", vca + ".in");
    f.cable(adsr + ".envelope", vca + ".cv");
    f.cable(vca + ".out", out + ".l");
    f.open();
    const std::vector<std::string> all{lfo, vco, vca, adsr, out};
    auto place = [&](const std::string& id) {
        const auto* m = f.app->head().modules.find(*model::Id::parse(id));
        REQUIRE(m);
        return std::pair{m->x, m->y};
    };
    auto rectOf = [&](const std::string& id) {
        const auto* m = f.racks->space()->scene().module(*model::Id::parse(id));
        REQUIRE(m);
        return m->rect();
    };
    auto menu = [&](const std::string& label) {
        f.spaceMenu();
        return f.pick("rack.space.menu", label);
    };
    SUBCASE("the whole rack") {
        REQUIRE(menu("Tidy up"));
        f.snapshot("rack-tidy.png");
        for (std::size_t i = 0; i < all.size(); ++i)
            for (std::size_t j = i + 1; j < all.size(); ++j) {
                CAPTURE(all[i]);
                CAPTURE(all[j]);
                CHECK(rectOf(all[i]).intersect(rectOf(all[j])).empty());
            }
        // From the heap's top-left, all in view.
        double left = 1e9, top = 1e9;
        for (const auto& id : all) {
            left = std::min(left, place(id).first);
            top = std::min(top, place(id).second);
        }
        CHECK(left == doctest::Approx(300));
        CHECK(top == doctest::Approx(200));
        const ui::Rect seen = f.racks->space()->visibleSpace();
        for (const auto& id : all) CHECK(!rectOf(id).intersect(seen).empty());
        // One undo step puts the heap back.
        f.exec("history.undo", "{}");
        f.frame();
        for (const auto& id : all) CHECK(place(id) == std::pair{300.0, 200.0});
    }

    SUBCASE("the selection") {
        f.racks->space()->select({*model::Id::parse(vco), *model::Id::parse(vca)});
        f.frame();
        REQUIRE(menu("Tidy up selection"));
        CHECK(rectOf(vco).intersect(rectOf(vca)).empty());
        for (const auto& id : {lfo, adsr, out}) CHECK(place(id) == std::pair{300.0, 200.0});
    }
}

TEST_CASE("face labels keep to their own room on every stock and host module") {
    Fixture f;
    if (!f.ok) return;
    const ui::Theme theme = ui::Theme::dark();
    ui::Canvas c(f.window->vg(), f.fonts, theme);
    const auto measure = [&](std::string_view s, float size) {
        return c.textWidth(s, ui::Font::Ui, size);
    };
    // Boxes may touch: a hair is not a collision.
    const auto meets = [](const ui::Rect& a, const ui::Rect& b) {
        const ui::Rect i = a.intersect(b);
        return i.w > 0.25f && i.h > 0.25f;
    };
    int types = 0, labels = 0;
    for (const auto* e : f.app->modules()->list()) {
        const rack::ModuleType& type = *e->type;
        if (type.origin() != rack::Origin::Stock && type.origin() != rack::Origin::Host) continue;
        ++types;
        const rack::PanelLayout& face = type.layout();
        const auto out = gui::racks::faceLabels(type, face, measure);
        for (std::size_t i = 0; i < out.size(); ++i) {
            const auto& l = out[i];
            CAPTURE(type.id());
            CAPTURE(l.text);
            ++labels;
            REQUIRE(!l.lines.empty());
            // Every label is shown whole, at a size that can be read.
            CHECK(l.lines[0].find("…") == std::string::npos);
            CHECK(l.size >= gui::racks::kLabelMin);
            float widest = 0;
            for (const auto& line : l.lines) widest = std::max(widest, measure(line, l.size));
            CHECK(widest <= l.box.w + 0.01f);
            CHECK(l.box.x >= 0);
            CHECK(l.box.right() <= static_cast<float>(face.width));
            for (std::size_t k = 0; k < face.items.size(); ++k)
                if (k != l.item && meets(l.box, gui::racks::footprint(face.items[k]))) {
                    CAPTURE(k);
                    CHECK_MESSAGE(false, "under another control");
                }
            for (std::size_t j = i + 1; j < out.size(); ++j)
                if (meets(l.box, out[j].box)) {
                    CAPTURE(out[j].text);
                    CHECK_MESSAGE(false, "into another label");
                }
        }
    }
    CHECK(types > 40);
    CHECK(labels > 400);
}

TEST_CASE("rack window: every stock module's face, at 100 %") {
    Fixture f(ui::Theme::dark(), {}, 1400, 900);
    if (!f.ok) return;
    auto made = f.exec("rack.add", R"({"name":"Faces"})");
    const std::string rack = made["rack"].asString();
    // In rows as wide as the space in the window, as many whole rows to a
    // page as fit its height.
    struct Row {
        std::vector<const rack::ModuleType*> types;
        double height = 0;
    };
    std::vector<Row> rows(1);
    double x = 0;
    for (const auto* e : f.app->modules()->list()) {
        if (e->type->origin() != rack::Origin::Stock) continue;
        const auto& l = e->type->layout();
        if (x > 0 && x + l.width > 1060) {
            rows.emplace_back();
            x = 0;
        }
        rows.back().types.push_back(e->type.get());
        rows.back().height = std::max(rows.back().height, static_cast<double>(l.height));
        x += l.width + 20;
    }
    std::vector<double> pages{0};
    double y = 0;
    int count = 0;
    for (const Row& r : rows) {
        if (y > pages.back() && y + r.height - pages.back() > 760) pages.push_back(y);
        x = 0;
        for (const rack::ModuleType* t : r.types) {
            f.add(rack, t->id(), static_cast<int>(x), static_cast<int>(y));
            x += t->layout().width + 20;
            ++count;
        }
        y += r.height + 30;
    }
    // The rack's own Out is a stock face too: after the rest.
    f.exec("module.set", R"({"module":")" + made["out"].asString() + R"(","x":0,"y":)" +
                             std::to_string(static_cast<int>(y)) + "}");
    if (y > pages.back() && y + 200 - pages.back() > 760) pages.push_back(y);
    CHECK(count > 40);
    f.open();
    for (std::size_t i = 0; i < pages.size(); ++i) {
        f.racks->space()->setView({-20, pages[i] - 20, 1.0});
        f.frame();
        const std::string name = "rack-faces-" + std::to_string(i + 1) + ".png";
        f.snapshot(name.c_str());
    }
}

TEST_CASE("modulation: a route's source is named, and shown picked in the rack window") {
    // The module cabled into the route's Mod Out input, else
    // "Mod N"; ui.modulation.source opens the rack on it.
    Fixture f;
    if (!f.ok) return;
    const std::string a =
        f.exec("track.add", R"({"type":"channel","name":"A"})")["track"].asString();
    json::Value made = f.exec(
        "modulate", R"({"target":{"track":")" + a + R"(","param":"volume"},"source":"lfo"})");
    const auto rack = *model::Id::parse(made["rack"].asString());
    const auto modOut = *model::Id::parse(made["mod_out"].asString());
    const auto lfo = *model::Id::parse(made["module"].asString());
    const auto first = *model::Id::parse(made["modulation"].asString());
    const auto second = *model::Id::parse(
        f.exec("modulation.add", R"({"source":{"module":")" + modOut.str() +
                                     R"(","input":"in_3"},"target":{"track":")" + a +
                                     R"(","param":"volume"},"depth":3})")["modulation"]
            .asString());
    const auto catalog = f.app->modules();
    const model::Session s = f.app->head();
    CHECK(gui::modSourceName(s, catalog.get(), first) == "LFO");
    CHECK(gui::modSourceName(s, catalog.get(), second) == "Mod 3");
    CHECK(gui::modRouteLabel(s, catalog.get(), first) == "LFO (" + model::rackLabel(s, rack) + ")");
    const auto view = gui::modSourceView(s, first);
    REQUIRE(view);
    CHECK(view->rack == rack);
    CHECK(view->modules == std::set<model::Id>{modOut, lfo});
    CHECK(gui::modSourceView(s, second)->modules == std::set<model::Id>{modOut});
    // The menu rows: one per route, named by source when there are several.
    const model::EnvTarget volume{*model::Id::parse(a), "volume"};
    auto rows = gui::modSourceItems(*f.actions, s, catalog.get(), volume);
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].label == "Show modulation source: LFO (" + model::rackLabel(s, rack) + ")");
    CHECK(rows[1].label == "Show modulation source: Mod 3 (" + model::rackLabel(s, rack) + ")");
    CHECK(gui::modSourceItems(*f.actions, s, catalog.get(), {volume.object, "pan"}).empty());
    // A row runs ui.modulation.source: the rack window opens on the rack with
    // the source and its Mod Out picked, in view.
    f.actions->addUiFor("ui.modulation.source", "Modulation: show source", "modulation",
                        [&](const json::Value& v) -> Status {
                            return f.racks->showModulationSource(*model::Id::parse(v.asString()));
                        });
    rows[0].run();
    f.frame();
    REQUIRE(f.racks->isOpen());
    CHECK(f.racks->rack() == rack);
    CHECK(f.racks->space()->selection() == std::set<model::Id>{modOut, lfo});
    f.snapshot("rack-modulation-source.png");
    const ui::Rect seen = f.racks->space()->visibleSpace();
    for (const auto& m : f.racks->space()->scene().modules)
        if (m.id == lfo || m.id == modOut) {
            CHECK(seen.contains({m.rect().x, m.rect().y}));
            CHECK(seen.contains({m.rect().right(), m.rect().bottom()}));
        }
    // A lane's "mod" with two routes: a menu of them.
    gui::openModSource(*f.root, *f.actions, f.app->head(), catalog.get(), volume, {10, 10, 1, 1});
    ui::Node* menu = f.root->find("modulation.source.menu");
    REQUIRE(menu);
    CHECK(ui::menuItems(*menu).size() == 2);
    f.root->closePopups();
    // One route alone is one click: its source at once, no menu.
    f.exec("modulation.remove", R"({"modulation":")" + second.str() + R"("})");
    rows = gui::modSourceItems(*f.actions, f.app->head(), catalog.get(), volume);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].label == "Show modulation source");
    f.racks->close();
    f.frame();
    gui::openModSource(*f.root, *f.actions, f.app->head(), catalog.get(), volume, {10, 10, 1, 1});
    f.frame();
    CHECK_FALSE(f.root->find("modulation.source.menu"));
    REQUIRE(f.racks->isOpen());
    CHECK(f.racks->space()->selection() == std::set<model::Id>{modOut, lfo});
    // A route that is gone is an error.
    CHECK_FALSE(f.racks->showModulationSource(second));
}

TEST_CASE("modulation: the GUI's signal range agrees with modulation.list on real routes") {
    // The lanes' and controls' spans run one way for a 0..1 source
    // (racks::unipolarSource, from the rack catalog); modulation.list reports
    // the engine's range. An LFO is -1..1, an ADSR 0..1, and an input with no
    // cable counts as -1..1 in both.
    Fixture f;
    if (!f.ok) return;
    const std::string a =
        f.exec("track.add", R"({"type":"channel","name":"A"})")["track"].asString();
    json::Value made = f.exec(
        "modulate", R"({"target":{"track":")" + a + R"(","param":"volume"},"source":"lfo"})");
    const std::string rack = made["rack"].asString(), modOut = made["mod_out"].asString();
    json::Value adsr = f.exec("module.add", R"({"rack":")" + rack + R"(","type":"adsr"})");
    const std::string out = adsr["outputs"].asArray().front().asString();
    f.exec("cable.add", R"({"from":")" + adsr["module"].asString() + "." + out + R"(","to":")" +
                            modOut + R"(.in_2"})");
    f.exec("modulation.add", R"({"source":{"module":")" + modOut +
                                 R"(","input":"in_2"},"target":{"track":")" + a +
                                 R"(","param":"pan"},"depth":30})");
    f.exec("modulation.add", R"({"source":{"module":")" + modOut +
                                 R"(","input":"in_3"},"target":{"track":")" + a +
                                 R"(","param":"pan"},"depth":10})");
    const auto catalog = f.app->modules();
    REQUIRE(catalog);
    const model::Session s = f.app->head();
    json::Value listed = f.exec("modulation.list", "{}");
    REQUIRE(listed["modulations"].asArray().size() == 3);
    std::map<std::string, std::string> ranges;
    for (const json::Value& m : listed["modulations"].asArray()) {
        const auto id = *model::Id::parse(m.find("modulation")->asString());
        const model::Modulation& route = *s.modulations.find(id);
        const bool gui = gui::racks::unipolarSource(s, *catalog, route.source);
        INFO(route.source.input);
        CHECK(m.find("range")->asString() == (gui ? "unipolar" : "bipolar"));
        ranges[route.source.input] = m.find("range")->asString();
    }
    CHECK(ranges == std::map<std::string, std::string>{
                        {"in_1", "bipolar"}, {"in_2", "unipolar"}, {"in_3", "bipolar"}});
}

TEST_CASE("rack window: understated latency visibility, Align readouts and hover details") {
    Fixture f;
    if (!f.ok) return;
    // Build a rack with Transport -> Spectral Cut (1023 smp) + dry -> Align -> Out, plus Mod Out.
    f.exec("rack.add");
    const std::string transport =
        f.exec("module.add", R"({"rack":"rk_1","type":"transport","x":20,"y":60})")["module"]
            .asString();
    const std::string spectral =
        f.exec("module.add", R"({"rack":"rk_1","type":"spectral","x":180,"y":40})")["module"]
            .asString();
    const std::string align =
        f.exec("module.add", R"({"rack":"rk_1","type":"align","x":470,"y":60})")["module"]
            .asString();
    const std::string modOut =
        f.exec("module.add", R"({"rack":"rk_1","type":"mod_out","x":670,"y":240})")["module"]
            .asString();
    f.exec("module.set", R"({"module":"mo_1","x":670,"y":60})");
    f.exec("cable.add",
           R"({"from":")" + transport + R"(.beat_phase","to":")" + align + R"(.in_1"})");
    f.exec("cable.add",
           R"({"from":")" + transport + R"(.beat_phase","to":")" + spectral + R"(.in"})");
    f.exec("cable.add", R"({"from":")" + spectral + R"(.out","to":")" + align + R"(.in_2"})");
    f.exec("cable.add", R"({"from":")" + align + R"(.out_1","to":"mo_1.l"})");
    f.exec("cable.add", R"({"from":")" + align + R"(.out_2","to":"mo_1.r"})");
    f.exec("cable.add", R"({"from":")" + align + R"(.out_1","to":")" + modOut + R"(.in_1"})");
    f.exec("modulation.add",
           R"({"source":{"module":")" + modOut +
               R"(","input":"in_1"},"target":{"track":"tr_1","param":"volume"},"depth":3})");

    f.open();
    f.racks->space()->frameAll();
    f.frame();

    const auto& scene = f.racks->space()->scene();
    CHECK(scene.latencyKnown);
    CHECK(scene.latencySamples == 1023);
    CHECK(f.racks->status().find("Latency 1023 smp (21.3 ms)") != std::string::npos);

    const auto specId = *model::Id::parse(spectral);
    const auto alignId = *model::Id::parse(align);
    const auto outId = model::Id{model::Kind::Module, 1};
    const auto modOutId = *model::Id::parse(modOut);
    const auto* specMod = scene.module(specId);
    const auto* alignMod = scene.module(alignId);
    const auto* outMod = scene.module(outId);
    const auto* modOutMod = scene.module(modOutId);
    REQUIRE(specMod);
    REQUIRE(alignMod);
    REQUIRE(outMod);
    REQUIRE(modOutMod);
    CHECK(specMod->ownLatency == 1023);
    CHECK(outMod->outputArrival == 1023);
    CHECK(modOutMod->outputArrival == 1023);
    CHECK(alignMod->align);
    CHECK(alignMod->alignInfo.applied == std::array<std::int64_t, 4>{1023, 0, 0, 0});
    CHECK(alignMod->alignInfo.target == 1023);

    // Save snapshot for visual inspection before hovering.
    f.snapshot("rack-latency-align.png");

    // Hover checks: Spectral Cut body, Match jack, Share jack, Align lane readouts, Out, Mod Out.
    auto hover = [&](std::optional<ui::Point> p) {
        REQUIRE(p);
        f.pointer(ui::PointerEvent::Type::Move, *p);
        f.frame();
        return f.racks->space()->hoverText();
    };
    CHECK(hover(f.racks->space()->jackAt(specId, "out", true)) ==
          "Match \u00b7 1023 smp (21.3 ms)");
    CHECK(hover(f.racks->space()->jackAt(specId, "share", true)) == "Share \u00b7 0 smp");
    CHECK(hover(f.racks->space()->controlAt(alignId, "lane_1")) ==
          "Lane 1 \u00b7 in 0 + 1023 = 1023 smp (21.3 ms)");
    CHECK(hover(f.racks->space()->controlAt(alignId, "lane_2")) ==
          "Lane 2 \u00b7 in 1023 + 0 = 1023 smp (21.3 ms)");
    CHECK(hover(f.racks->space()->controlAt(alignId, "lane_3")) == "Lane 3 \u00b7 unconnected");
    f.snapshot("rack-latency-hover.png");
    CHECK(hover(f.racks->space()->jackAt(modOutId, "in_1", false)) ==
          "In 1 \u00b7 arrival 1023 smp (21.3 ms)");
    CHECK(hover(f.racks->space()->bodyAt(outId)) == "Arrival 1023 smp (21.3 ms)");

    // Zero-latency rack omits the Latency segment from the status bar.
    f.exec("module.set", R"({"module":")" + spectral + R"(","bypass":true})");
    f.racks->sync();
    f.frame();
    CHECK(f.racks->space()->scene().latencySamples == 0);
    CHECK(f.racks->status().find("Latency") == std::string::npos);
}

TEST_CASE("rack window: signals that meet apart are tagged, and the tag inserts an Align") {
    Fixture f;
    if (!f.ok) return;
    f.exec("rack.add");                                                           // mo_1 Out
    f.exec("module.add", R"({"rack":"rk_1","type":"transport","x":20,"y":80})");  // mo_2
    f.exec("module.add", R"({"rack":"rk_1","type":"spectral","x":180,"y":40})");  // mo_3
    f.exec("module.set", R"({"module":"mo_1","x":670,"y":80})");
    f.exec("cable.add", R"({"from":"mo_2.beat_phase","to":"mo_3.in"})");
    f.exec("cable.add", R"({"from":"mo_3.out","to":"mo_1.l"})");
    f.open();
    const model::Id out{model::Kind::Module, 1};
    auto* space = f.racks->space();
    CHECK_FALSE(space->apartAt(out));
    f.exec("cable.add", R"({"from":"mo_2.beat_phase","to":"mo_1.l"})");
    f.racks->sync();
    space->frameAll();
    f.frame();
    const auto tag = space->apartAt(out);
    REQUIRE(tag);
    f.pointer(ui::PointerEvent::Type::Move, *tag);
    f.frame();
    CHECK(space->hoverText() ==
          "Signals of one source arrive 1023 smp (21.3 ms) apart \u00b7 click to align");
    f.snapshot("rack-apart.png");
    f.click(*tag);
    f.frame();
    REQUIRE(f.r().find("rack.apart.menu"));
    f.snapshot("rack-apart-menu.png");
    REQUIRE(f.pick("rack.apart.menu", "Insert Align module"));
    CHECK_FALSE(space->apartAt(out));
    CHECK(f.app->head().modules.size() == 4);
    const auto* late = f.app->head().cables.find({model::Kind::Cable, 2});
    REQUIRE(late);
    CHECK(late->from.str() == "mo_4.out_1");
    f.snapshot("rack-apart-aligned.png");
    f.exec("history.undo");
    f.frame();
    REQUIRE(space->apartAt(out));
    REQUIRE(f.moduleMenu(out));
    // The module's own menu offers the same, while there is something to align.
    REQUIRE(f.pick("rack.module.menu", "Insert Align module"));
    CHECK(f.app->head().modules.size() == 4);
    REQUIRE(f.moduleMenu(out));
    CHECK_FALSE(f.pick("rack.module.menu", "Insert Align module"));
}

TEST_CASE("rack window: plugin latency, PDC off badge and live tick updates") {
    Fixture f(ui::Theme::dark(), {FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    f.exec("rack.add");
    const std::string comp = f.addPlugin("rk_1", "com.suppleaudio.test.gain", 60, 40);
    const std::string ign = f.addPlugin("rk_1", "com.suppleaudio.test.gain", 60, 190);
    const std::string align =
        f.exec("module.add", R"({"rack":"rk_1","type":"align","x":280,"y":60})")["module"]
            .asString();
    f.exec("module.set", R"({"module":"mo_1","x":500,"y":60})");
    f.exec("cable.add", R"({"from":")" + comp + R"(.out_l","to":")" + align + R"(.in_1"})");
    f.exec("cable.add", R"({"from":")" + ign + R"(.out_l","to":")" + align + R"(.in_2"})");
    f.exec("cable.add", R"({"from":")" + align + R"(.out_1","to":"mo_1.l"})");
    const auto compId = *model::Id::parse(comp);
    const auto ignId = *model::Id::parse(ign);
    const auto alignId = *model::Id::parse(align);
    const auto compFx = *f.app->head().modules.find(compId)->fx;
    const auto ignFx = *f.app->head().modules.find(ignId)->fx;
    f.exec(
        "fx.patch.merge",
        R"({"fx":")" + compFx.str() +
            R"(","patch":{"schema":"supple.test-gain-patch/1.0","params":{"latency":"short"}}})");
    f.exec(
        "fx.patch.merge",
        R"({"fx":")" + ignFx.str() +
            R"(","patch":{"schema":"supple.test-gain-patch/1.0","params":{"latency":"short"}}})");
    {
        auto tx = f.app->beginTransaction(cmd::Origin::gui("test"), "Ignore PDC");
        REQUIRE(tx);
        f.app->txn().modify<model::FxInstance>(
            ignFx, [](model::FxInstance& fx) { fx.pdc = model::PdcMode::Ignore; });
        REQUIRE(f.app->commitTransaction(*tx));
    }

    f.open();
    // Cold before engine starts: latency unknown, no crash or cold probe.
    CHECK_FALSE(f.racks->space()->scene().latencyKnown);

    // Start the engine: tick() sees the new planGeneration() and populates live latency.
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false, .workers = 0}));
    REQUIRE(f.racks->tick(std::chrono::steady_clock::now()));
    f.racks->space()->setView({10, 0, 1.0});
    f.frame();

    const auto& scene = f.racks->space()->scene();
    CHECK(scene.latencyKnown);
    CHECK(scene.latencySamples == 64);
    CHECK(f.racks->status().find("Latency 64 smp (1.3 ms)") != std::string::npos);
    const auto* compMod = scene.module(compId);
    const auto* ignMod = scene.module(ignId);
    const auto* alignMod = scene.module(alignId);
    REQUIRE(compMod);
    REQUIRE(ignMod);
    REQUIRE(alignMod);
    CHECK(compMod->ownLatency == 64);
    CHECK_FALSE(compMod->pdcIgnored);
    CHECK(ignMod->ownLatency == 0);
    CHECK(ignMod->rawLatency == 64);
    CHECK(ignMod->pdcIgnored);
    CHECK(alignMod->alignInfo.applied == std::array<std::int64_t, 4>{0, 64, 0, 0});

    f.snapshot("rack-plugin-latency-100.png");

    // Hover over PDC-ignored plugin body shows uncompensated detail.
    const auto ignBody = f.racks->space()->bodyAt(ignId);
    REQUIRE(ignBody);
    f.pointer(ui::PointerEvent::Type::Move, *ignBody);
    f.frame();
    CHECK(f.racks->space()->hoverText() == "PDC ignored \u00b7 64 smp (1.3 ms) uncompensated");
    f.app->stopEngine();
}
