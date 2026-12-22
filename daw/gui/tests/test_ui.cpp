// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <stb_image.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "gui_fixture.h"
#include "image_checks.h"
#include "supple/gui/png.h"
#include "supple/json/parse.h"
#include "supple/ui/controls.h"
#include "supple/ui/edge_scroll.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/shortcut.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

using namespace supple;
using namespace supple::ui;

namespace {

// One offscreen window shared by the tests (GL contexts are not free).
struct Fixture : gui::test::OffscreenWindow {
    bool ok = false;
    Fixture() { ok = openWindow("ui-test", 320, 200); }
};

Fixture& fixture() {
    static Fixture f;
    return f;
}

#define REQUIRE_GL()                                             \
    if (!fixture().ok) {                                         \
        MESSAGE("skipped: no offscreen GL in this environment"); \
        return;                                                  \
    }

Node& panel(Node& n, std::string id, Layout::Dir dir) {
    auto& p = n.emplace<Node>(std::move(id));
    p.layout.dir = dir;
    return p;
}

// A filled box that records how often it paints.
struct Box : Node {
    explicit Box(std::string id, std::string token = "raised")
        : Node(std::move(id)), color(std::move(token)) {}
    std::string color;
    int paints = 0;
    void paint(Canvas& c) override {
        ++paints;
        c.fillRect(bounds(), c.theme().color(color));
    }
};

[[maybe_unused]] double pixelDistance(const gui::Image& a, const gui::Image& b) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    double worst = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        worst = std::max(worst,
                         std::abs(static_cast<double>(a.rgba[i]) - static_cast<double>(b.rgba[i])));
    return worst;
}

}  // namespace

TEST_CASE("a list shorter than one row pages by one row") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
    List list("short-list");
    list.setCount(10);
    list.arrange(canvas, {0, 0, 100, 10});
    list.select(0);
    CHECK(list.onKey({SDLK_PAGEDOWN}));
    CHECK(list.selected() == 1);
    CHECK(list.onKey({SDLK_PAGEUP}));
    CHECK(list.selected() == 0);
}

TEST_CASE("a list selected before its first layout shows its first row") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
    List list("early-list");
    list.setCount(20);
    list.select(0);
    list.arrange(canvas, {0, 0, 100, 280});
    CHECK(list.scroll() == 0);
}

TEST_CASE("root dispatch defers deletion and resolves targets after callbacks") {
    REQUIRE_GL();
    struct Reactive : Node {
        explicit Reactive(std::string id, bool& dead) : Node(std::move(id)), dead_(dead) {
            focusable = interactive = true;
            layout.width = SizeRule::fixed(100);
        }
        ~Reactive() override { dead_ = true; }
        void onFocus(bool value) override {
            if (auto callback = focusChanged) callback(value);
        }
        void onHover(bool value) override {
            if (auto callback = hoverChanged) callback(value);
        }
        std::function<void(bool)> focusChanged, hoverChanged;
        bool& dead_;
    };
    bool oldDead = false, nextDead = false;
    int clicks = 0;
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("content");
    content->layout.dir = Layout::Dir::Row;
    auto& old = content->emplace<Reactive>("old", oldDead);
    auto& next = content->emplace<Reactive>("next", nextDead);
    root.setContent(std::move(content));
    root.frame(false);
    SUBCASE("blur replaces content during a click") {
        root.focus(&old);
        old.focusChanged = [&](bool focused) {
            if (focused) return;
            auto replacement = std::make_unique<Node>("replacement");
            replacement->layout.dir = Layout::Dir::Row;
            replacement->emplace<Node>("spacer").layout.width = SizeRule::fixed(100);
            auto& button = replacement->emplace<Button>("new", "New", [&] { ++clicks; });
            button.layout.width = SizeRule::fixed(100);
            button.layout.height = SizeRule::fraction();
            root.setContent(std::move(replacement));
            CHECK_FALSE(oldDead);
            CHECK_FALSE(nextDead);
        };
        CHECK(root.click("next"));
        CHECK(oldDead);
        CHECK(nextDead);
        CHECK(clicks == 1);
        CHECK(root.focused() == root.find("new"));
    }
    SUBCASE("hover exit removes the next target") {
        bool entered = false;
        next.hoverChanged = [&](bool hovered) {
            if (hovered) entered = true;
        };
        old.hoverChanged = [&](bool hovered) {
            if (hovered) return;
            (void)root.content()->remove(&next);
            CHECK_FALSE(nextDead);
        };
        root.pointer({PointerEvent::Type::Move, {50, 50}});
        root.pointer({PointerEvent::Type::Move, {150, 50}});
        CHECK(nextDead);
        CHECK_FALSE(entered);
        CHECK(root.hovered() == nullptr);
    }
}

TEST_CASE("stack layout: fixed, content and fractions with padding, gaps and alignment") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    content->layout.padding = Insets::all(10);
    content->layout.gap = 4;
    auto& top = content->emplace<Box>("top");
    top.layout.height = SizeRule::fixed(30);
    auto& row = panel(*content, "row", Layout::Dir::Row);  // takes the rest
    row.layout.gap = 2;
    auto& a = row.emplace<Box>("a");
    a.layout.width = SizeRule::fraction(1);
    auto& b = row.emplace<Box>("b");
    b.layout.width = SizeRule::fraction(3);
    auto& c = row.emplace<Box>("c");
    c.layout.width = SizeRule::fixed(50);
    c.layout.height = SizeRule::fixed(20);
    row.layout.align = Layout::Align::Center;
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(top.bounds() == Rect{10, 10, 300, 30});
    CHECK(row.bounds() == Rect{10, 44, 300, 146});
    // 300 − 50 fixed − 2 × 2 gap = 246 shared 1:3.
    CHECK(a.bounds().w == doctest::Approx(61.5));
    CHECK(b.bounds().w == doctest::Approx(184.5));
    CHECK(c.bounds().x == doctest::Approx(10 + 61.5 + 2 + 184.5 + 2));
    CHECK(c.bounds().y == doctest::Approx(44 + (146 - 20) / 2.0));  // centred cross axis
    CHECK(a.bounds().h == doctest::Approx(146));                    // fraction cross: stretch
}

TEST_CASE("a label sizes to its text; a button sizes to its label plus padding") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& label = content->emplace<Label>("label", "Tempo");
    auto& button = content->emplace<Button>("button", "Render…");
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(label.bounds().w > 20);
    CHECK(label.bounds().w < 80);
    CHECK(button.bounds().w > label.bounds().w);
    CHECK(button.bounds().h == 28);
    label.setText("A much longer tempo label");
    root.frame(false);
    CHECK(label.bounds().w > 120);  // content size follows the text
}

TEST_CASE("a button's mark sits after its text, in its own colour, and widens it") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& plain = content->emplace<Button>("plain", "fx");
    auto& marked = content->emplace<Button>("marked", "fx");
    marked.setMark("~", "signal-cv");
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(marked.bounds().w > plain.bounds().w);
    CHECK(marked.valueText() == "fx");  // the mark is not the text
    CHECK(marked.mark() == "~");
    // The mark's colour is drawn: some pixel of the button is signal-cv's.
    const gui::Image img = root.readBack();
    const float ratio = static_cast<float>(img.width) / fixture().window->width();
    const Color cv = Theme::dark().color("signal-cv");
    // signal-cv is the only violet here; the mark's thin strokes blend into
    // the ground, so its hue is what is looked for, not its exact value.
    (void)cv;
    auto near = [&](float x, float y) {
        const std::size_t i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(img.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        const int r = img.rgba[i], g = img.rgba[i + 1], b = img.rgba[i + 2];
        return b - g > 25 && r - g > 10;
    };
    auto hasCv = [&](const Rect& b) {
        for (float y = b.y; y < b.bottom(); y += 0.5f)
            for (float x = b.x; x < b.right(); x += 0.5f)
                if (near(x, y)) return true;
        return false;
    };
    CHECK(hasCv(marked.bounds()));
    CHECK_FALSE(hasCv(plain.bounds()));
    marked.setMark("");
    root.frame(false);
    CHECK(marked.bounds().w == plain.bounds().w);
}

TEST_CASE("a label's mark follows its text, and a long text elides before it") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& shortName = content->emplace<Label>("short", "Gain", Font::Ui, "small");
    auto& longName = content->emplace<Label>("long", "Hickory on the vocal bus, the long way round",
                                             Font::Ui, "small");
    for (Label* l : {&shortName, &longName}) {
        l->layout.width = SizeRule::fixed(110);
        l->setMark("~", "signal-cv");
    }
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(longName.valueText() == "Hickory on the vocal bus, the long way round");
    CHECK(longName.mark() == "~");
    CHECK(longName.markColor() == "signal-cv");
    gui::Image img = root.readBack();
    const float ratio = static_cast<float>(img.width) / fixture().window->width();
    auto pixel = [&](float x, float y) {
        const std::size_t i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(img.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        return std::array<int, 3>{img.rgba[i], img.rgba[i + 1], img.rgba[i + 2]};
    };
    auto violet = [&](float x, float y) {
        const auto [r, g, b] = pixel(x, y);
        return b - g > 25 && r - g > 10;
    };
    auto ink = [&](float x, float y) {  // the text's light neutral grey
        const auto [r, g, b] = pixel(x, y);
        return r > 110 && std::abs(r - g) < 14 && std::abs(b - g) < 14;
    };
    auto any = [&](const Rect& b, auto&& test) {
        for (float y = b.y; y < b.bottom(); y += 0.5f)
            for (float x = b.x; x < b.right(); x += 0.5f)
                if (test(x, y)) return true;
        return false;
    };
    // The long name: its mark at the column's right end, and no ink of the
    // elided text under it.
    const Rect lb = longName.bounds();
    const Rect markRoom{lb.right() - 9, lb.y, 9, lb.h};
    CHECK(any(markRoom, violet));
    CHECK_FALSE(any(markRoom, ink));
    CHECK(any(Rect{lb.x, lb.y, lb.w - 14, lb.h}, ink));
    // The short name: its mark right after it, not at the column's end.
    const Rect sb = shortName.bounds();
    CHECK(any(Rect{sb.x, sb.y, 60, sb.h}, violet));
    CHECK_FALSE(any(Rect{sb.x + 60, sb.y, sb.w - 60, sb.h}, violet));
    // No mark: the text has the whole column again.
    longName.setMark("");
    root.frame(false);
    img = root.readBack();
    CHECK_FALSE(any(longName.bounds(), violet));
    CHECK(any(Rect{lb.right() - 9, lb.y, 9, lb.h}, ink));
}

TEST_CASE("damage repaints only what changed") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& left = content->emplace<Box>("left");
    auto& right = content->emplace<Box>("right", "panel");
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(left.paints == 1);
    CHECK(right.paints == 1);
    CHECK_FALSE(root.wantsFrame());
    const double before = root.stats().repaintedArea;
    right.invalidate();
    CHECK(root.wantsFrame());
    root.frame(false);
    CHECK(left.paints == 1);  // culled: outside the damage
    CHECK(right.paints == 2);
    CHECK(root.stats().repaintedArea - before == doctest::Approx(160.0 * 200.0));
    // The cache keeps the undamaged half: the frame matches a full repaint.
    const gui::Image partial = root.readBack();
    root.damageAll();
    root.frame(false);
    CHECK(pixelDistance(partial, root.readBack()) == 0);
}

TEST_CASE("damage that joins two regions repaints them once") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    root.setContent(std::make_unique<Node>("root"));
    root.frame(false);
    const double before = root.stats().repaintedArea;
    root.damage({0, 0, 20, 20});
    root.damage({40, 0, 20, 20});
    root.damage({10, 0, 40, 20});  // over both
    root.frame(false);
    CHECK(root.stats().repaintedArea - before == doctest::Approx(60.0 * 20.0));
}

TEST_CASE("presented frames are at least the minimum frame interval apart") {
    using std::chrono::microseconds;
    auto us = [](float hz) {
        return std::chrono::duration_cast<microseconds>(minFrameInterval(hz)).count();
    };
    CHECK(us(60) == 12500);
    CHECK(us(0) == 12500);    // unknown: as 60 Hz
    CHECK(us(144) == 10416);  // 72 fps, every second refresh
    CHECK(us(240) == 6250);   // 120 fps
    // A window that does not wait for vsync is paced at the whole period.
    CHECK(std::chrono::duration_cast<microseconds>(frameInterval(60)).count() == 16666);
    CHECK(std::chrono::duration_cast<microseconds>(frameInterval(144)).count() == 13888);
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    root.setContent(std::make_unique<Node>("root"));
    CHECK(root.frameReady({}));  // the first frame is never held back
    CHECK_FALSE(root.frameDeadline());
    root.frame();
    CHECK_FALSE(root.frameDeadline());  // nothing wanted
    root.requestAnimationFrame();
    const auto deadline = root.frameDeadline();
    REQUIRE(deadline);
    CHECK_FALSE(root.frameReady(*deadline - microseconds(1)));
    CHECK(root.frameReady(*deadline));
}

TEST_CASE("clicks, focus traversal and keys reach the right nodes") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.gap = 8;
    int ok = 0, cancel = 0;
    content->emplace<Button>("ok", "OK", [&] { ++ok; });
    auto& cancelButton = content->emplace<Button>("cancel", "Cancel", [&] { ++cancel; });
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(root.click("ok"));
    CHECK(ok == 1);
    CHECK(root.focused() == root.find("ok"));  // a click focuses a focusable target
    root.key(SDLK_TAB);
    CHECK(root.focused() == &cancelButton);
    root.key(SDLK_RETURN);
    CHECK(cancel == 1);
    root.key(SDLK_TAB, kShift);
    CHECK(root.focused() == root.find("ok"));
    CHECK_FALSE(root.click("missing"));
    cancelButton.enabled = false;
    CHECK_FALSE(root.click("cancel"));
    CHECK(cancel == 1);
    // A press that ends outside the button does not click it.
    const Rect b = root.find("ok")->bounds();
    root.pointer({PointerEvent::Type::Down, {b.x + 2, b.y + 2}, 1});
    root.pointer({PointerEvent::Type::Up, {b.x + 200, b.y + 2}, 1});
    CHECK(ok == 1);
}

TEST_CASE("input addressed to another window (a plug-in editor) never reaches the root") {
    REQUIRE_GL();
    auto other = requireValue(gui::Window::open(*fixture().platform, {"other", 200, 120, false}));
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    int clicks = 0, keys = 0;
    content->emplace<Button>("ok", "OK", [&] { ++clicks; });
    root.setContent(std::move(content));
    root.onUnhandledKey = [&](const KeyEvent&) { return ++keys, true; };
    root.frame(false);
    const Rect b = root.find("ok")->bounds();
    REQUIRE(b.w > 4);
    auto press = [&](SDL_WindowID window) {
        for (const auto type : {SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP}) {
            SDL_Event e{};
            e.type = type;
            e.button.windowID = window;
            e.button.button = SDL_BUTTON_LEFT;
            e.button.clicks = 1;
            e.button.x = b.x + 2;
            e.button.y = b.y + 2;
            root.handle(e);
        }
        SDL_Event k{};
        k.type = SDL_EVENT_KEY_DOWN;
        k.key.windowID = window;
        k.key.key = SDLK_T;
        root.handle(k);
    };
    press(other->id());
    CHECK(clicks == 0);
    CHECK(keys == 0);
    press(fixture().window->id());
    CHECK(clicks == 1);
    CHECK(keys == 1);
}

TEST_CASE("the built-in designs name complete palettes with legible ink and distinct tracks") {
    for (const auto design : kDesigns) {
        const auto theme = Theme::builtIn(design);
        CAPTURE(theme.name());
        CHECK(designFrom(theme.name()) == design);
        CHECK(theme.design() == design);
        CHECK(theme.color("playing") == theme.color("meter"));
        CHECK(theme.color("missing") == Color::hex(0xff00ff));
        CHECK(theme.on(Color::hex(0xffffff)) == theme.color("black"));
        CHECK(theme.on(Color::hex(0)) == theme.color("white"));
        CHECK(theme.on(theme.color("accent")) ==
              theme.color(design == Design::Linen ? "white" : "black"));
        for (auto role :
             {"panel",        "well",        "raised",       "ground",       "ink",
              "ink-quiet",    "ink-faint",   "rule",         "grid",         "grid-beat",
              "accent",       "focus",       "selection",    "playing",      "armed",
              "meter-hot",    "meter-clip",  "key",          "key-edge",     "field",
              "lane",         "signal-cv",   "signal-audio", "signal-pitch", "signal-unipolar",
              "signal-phase", "signal-gate", "module",       "module-title", "module-well",
              "jack-hole"}) {
            CAPTURE(role);
            CHECK_FALSE(theme.color(role) == theme.color("missing"));
        }
        for (auto track : {"red", "orange", "yellow", "green", "teal", "blue", "violet", "grey"}) {
            auto colour = theme.trackColor(track);
            REQUIRE(colour);
            for (auto token : {"accent", "focus"}) {
                auto a = theme.color(token), b = *colour;
                CHECK(255 * std::hypot(a.r - b.r, a.g - b.g, a.b - b.b) >= 15);
            }
        }
        CHECK(theme.trackColor("#102030") == Color::hex(0x102030));
        CHECK_FALSE(theme.trackColor(""));
        CHECK_FALSE(theme.trackColor("pink"));
    }
    CHECK_FALSE(designFrom("custom.json"));
    CHECK_FALSE(designFrom(""));
    CHECK_FALSE(designFrom("blue"));
}

TEST_CASE("modulation: a span sums its routes, bipolar both ways, unipolar one way") {
    const ModulationRoute lfo{6, false}, follower{3, true}, down{-12, true};
    const ModulationView one = modulationSpan(std::array{lfo});
    CHECK(one.low == -6);
    CHECK(one.high == 6);
    CHECK(one.depth == 6);
    const ModulationView neg = modulationSpan(std::array{down});
    CHECK(neg.low == -12);
    CHECK(neg.high == 0);
    const ModulationView sum = modulationSpan(std::array{lfo, follower});
    CHECK(sum.low == -6);
    CHECK(sum.high == 9);
    CHECK(sum.depth == 3);  // the last route's: the one a bar drag edits
    CHECK_FALSE(sum.live);
    CHECK(modulationSpan({}) == ModulationView{});
}

TEST_CASE(
    "modulation: faders, a slider, a knob and pan bars draw it in signal-cv; the bar drags depth") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(12);
    content->layout.gap = 16;
    auto& fader = content->emplace<Fader>("vfader");
    auto& plain = content->emplace<Fader>("plain");  // never modulated
    auto& col = panel(*content, "col", Layout::Dir::Column);
    col.layout.width = SizeRule::fraction();
    col.layout.gap = 12;
    auto& hfader = col.emplace<Fader>("hfader", Fader::Orientation::Horizontal);
    auto& slider = col.emplace<Slider>("slider");
    auto& knob = col.emplace<Knob>("knob");
    auto& pan = col.emplace<PanControl>("pan");
    root.setContent(std::move(content));
    fader.setValue(-6);
    plain.setValue(-6);
    hfader.setValue(-3);
    slider.setValue(0.4);
    pan.setSplit(PanControl::Split::Width);
    // An LFO on the fader (±6 dB), a follower pulling the horizontal one down
    // (0..-12 dB), the slider ±0.2, the knob 0..0.3, the pan ±50% and the
    // width 0..-60%; each playing partway.
    auto with = [](ModulationView v, double live) {
        v.live = live;
        return v;
    };
    fader.setModulation(with(modulationSpan(std::array{ModulationRoute{6, false}}), 3));
    hfader.setModulation(with(modulationSpan(std::array{ModulationRoute{-12, true}}), -4));
    slider.setModulation(with(modulationSpan(std::array{ModulationRoute{0.2, false}}), 0.1));
    knob.setModulation(with(modulationSpan(std::array{ModulationRoute{0.3, true}}), 0.15));
    pan.setModulation(0, with(modulationSpan(std::array{ModulationRoute{50, false}}), -20));
    pan.setModulation(1, with(modulationSpan(std::array{ModulationRoute{-60, true}}), -30));
    root.frame(false);
    gui::test::snapshot(root, "modulated-controls.png");
    // The bar beside the fader's track, between the base and the live value,
    // is signal-cv; the unmodulated fader has nothing there.
    const ui::Rect bar = fader.modulationBar();
    REQUIRE(bar.h > 0);
    CHECK(plain.modulationBar().h == 0);
    const float baseY = bar.bottom() - static_cast<float>(faderPosition(-6)) * bar.h;
    const float liveY = bar.bottom() - static_cast<float>(faderPosition(-3)) * bar.h;
    const gui::Image image = root.readBack();
    const float ratio = static_cast<float>(image.width) / fixture().window->width();
    auto pixel = [&](float x, float y) {
        const std::size_t i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(image.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        return std::array<int, 3>{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
    };
    const Color cv = Theme::dark().color("signal-cv");
    const auto near = [](std::array<int, 3> got, Color want) {
        return std::abs(got[0] - static_cast<int>(want.r * 255)) < 24 &&
               std::abs(got[1] - static_cast<int>(want.g * 255)) < 24 &&
               std::abs(got[2] - static_cast<int>(want.b * 255)) < 24;
    };
    const float midX = bar.x + bar.w / 2;
    CHECK(near(pixel(midX, (baseY + liveY) / 2), cv));  // live: bright
    const float plainX = plain.bounds().x + (midX - fader.bounds().x);
    CHECK_FALSE(near(pixel(plainX, (baseY + liveY) / 2), cv));
    // A drag from the bar, clear of the cap, reports a depth gesture; the
    // value stays.
    std::vector<std::pair<double, Gesture>> depths;
    int changes = 0;
    fader.onDepth = [&](double d, Gesture g) { depths.emplace_back(d, g); };
    fader.onChange = [&](double, Gesture) { ++changes; };
    const float lowY = bar.bottom() - static_cast<float>(faderPosition(-30)) * bar.h;
    root.pointer({PointerEvent::Type::Down, {midX, lowY}, 1});
    root.pointer({PointerEvent::Type::Move, {midX, lowY - bar.h * 0.1f}, 1});
    root.pointer({PointerEvent::Type::Up, {midX, lowY - bar.h * 0.1f}, 1});
    REQUIRE(depths.size() == 3);
    CHECK(depths[0] == std::pair{6.0, Gesture::Begin});
    CHECK(depths[1].second == Gesture::Move);
    CHECK(depths[1].first == doctest::Approx(6 + 0.1 * 72));  // a tenth of the travel: 7.2 dB
    CHECK(depths[2] == std::pair{depths[1].first, Gesture::End});
    CHECK(changes == 0);
    CHECK(fader.value() == -6);
    CHECK(fader.modulation()->depth == doctest::Approx(13.2));
    // The same press on a fader without modulation moves its value as before.
    plain.onChange = [&](double, Gesture) { ++changes; };
    root.pointer({PointerEvent::Type::Down, {plainX, lowY}, 1});
    root.pointer({PointerEvent::Type::Move, {plainX, lowY - bar.h * 0.1f}, 1});
    root.pointer({PointerEvent::Type::Up, {plainX, lowY - bar.h * 0.1f}, 1});
    CHECK(changes == 3);
    CHECK(plain.value() > -6);
    // The width bar's modulation, under its track: depth in percent.
    std::vector<std::tuple<int, double, Gesture>> panDepths;
    pan.onDepth = [&](int part, double d, Gesture g) { panDepths.emplace_back(part, d, g); };
    const ui::Rect widthBar = pan.modulationBar(1);
    REQUIRE(widthBar.w > 0);
    const ui::Point under{widthBar.x + widthBar.w / 2, widthBar.y + 1};
    root.pointer({PointerEvent::Type::Down, under, 1});
    root.pointer({PointerEvent::Type::Move, {under.x + widthBar.w / 4, under.y}, 1});
    root.pointer({PointerEvent::Type::Up, {under.x + widthBar.w / 4, under.y}, 1});
    REQUIRE(panDepths.size() == 3);
    CHECK(std::get<0>(panDepths[1]) == 1);
    CHECK(std::get<1>(panDepths[1]) == doctest::Approx(-60 + 50));  // a quarter bar: +50%
    CHECK(pan.second() == 100);
    // A knob's ring, outside its face, takes the depth drag too.
    double knobDepth = 0;
    knob.onDepth = [&](double d, Gesture) { knobDepth = d; };
    const ui::Rect kb = knob.bounds();
    root.pointer({PointerEvent::Type::Down, {kb.x + 1, kb.y + kb.h / 2}, 1});
    root.pointer({PointerEvent::Type::Move, {kb.x + 1, kb.y + kb.h / 2 - 15}, 1});
    root.pointer({PointerEvent::Type::Up, {kb.x + 1, kb.y + kb.h / 2 - 15}, 1});
    CHECK(knobDepth == doctest::Approx(0.3 + 0.1));  // 15 of the knob's 150 units
    CHECK(knob.value() == doctest::Approx(0.5));
    // The zone is 8 units across the bar: 2.5 beside it still grabs depth,
    // 3.5 beside it is the fader's own.
    depths.clear();
    root.pointer({PointerEvent::Type::Down, {bar.right() + 2.4f, lowY}, 1});
    root.pointer({PointerEvent::Type::Up, {bar.right() + 2.4f, lowY}, 1});
    CHECK(depths.size() == 2);
    depths.clear();
    root.pointer({PointerEvent::Type::Down, {bar.right() + 3.6f, lowY}, 1});
    root.pointer({PointerEvent::Type::Up, {bar.right() + 3.6f, lowY}, 1});
    CHECK(depths.empty());
    // Alt keeps its meaning on a modulated fader: an Alt-drag on the cap
    // moves the value, and the caller reads Alt ("this member alone").
    const ui::Rect fb = fader.bounds();
    const float capY = bar.bottom() - static_cast<float>(faderPosition(-6)) * bar.h;
    const ui::Point onCap{fb.x + fb.w / 2 - 4, capY};
    root.pointer({PointerEvent::Type::Down, onCap, 1, 1, kAlt});
    root.pointer({PointerEvent::Type::Move, {onCap.x, onCap.y + bar.h * 0.1f}, 1, 1, kAlt});
    root.pointer({PointerEvent::Type::Up, {onCap.x, onCap.y + bar.h * 0.1f}, 1, 1, kAlt});
    CHECK(depths.empty());
    CHECK(fader.value() < -6);
    CHECK(fader.gestureModifiers() == kAlt);
    // A knob's ring reaches past its bounds, as the rack knob's does (face
    // edge + 1 to + 7): 3 units above the knob still grabs it.
    knobDepth = 0;
    const ui::Point above{kb.x + kb.w / 2, kb.y - 3};
    root.pointer({PointerEvent::Type::Down, above, 1});
    root.pointer({PointerEvent::Type::Move, {above.x, above.y - 15}, 1});
    root.pointer({PointerEvent::Type::Up, {above.x, above.y - 15}, 1});
    CHECK(knobDepth == doctest::Approx(0.4 + 0.1));
    CHECK(knob.value() == doctest::Approx(0.5));
    // Without modulation nothing is drawn and the zone is gone.
    fader.setModulation(std::nullopt);
    CHECK(fader.modulationBar().h == 0);
    CHECK(fader.depthZone().w == 0);
    depths.clear();
    root.pointer({PointerEvent::Type::Down, {bar.x + 1, lowY}, 1});
    root.pointer({PointerEvent::Type::Up, {bar.x + 1, lowY}, 1});
    CHECK(depths.empty());
}

TEST_CASE("golden image: a small panel in the dark theme") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    content->layout.padding = Insets::all(16);
    content->layout.gap = 12;
    content->emplace<Label>("title", "Render", Font::UiBold, "title");
    auto& row = panel(*content, "row", Layout::Dir::Row);
    row.layout.height = SizeRule::fixed(28);
    row.layout.gap = 8;
    row.emplace<Button>("go", "Render 1 file");
    row.emplace<Button>("dry", "Dry run");
    content->emplace<Label>("hint", "renders/song.wav", Font::Mono, "mono", "ink-quiet");
    root.setContent(std::move(content));
    root.frame(false);
    const gui::Image image = root.readBack();
#if !defined(__linux__)
    REQUIRE(image.width > 0);
    REQUIRE(image.height > 0);
    REQUIRE(image.rgba.size() == static_cast<std::size_t>(image.width * image.height * 4));
    bool varied = false;
    for (std::size_t i = 4; i < image.rgba.size(); i += 4)
        if (image.rgba[i] != image.rgba[0] || image.rgba[i + 1] != image.rgba[1] ||
            image.rgba[i + 2] != image.rgba[2]) {
            varied = true;
            break;
        }
    CHECK(varied);
    return;
#endif

    const std::filesystem::path golden =
        std::filesystem::path(SUPPLE_GUI_GOLDEN_DIR) / "panel-dark.png";
    if (std::getenv("SUPPLE_UPDATE_GOLDEN") || !std::filesystem::exists(golden)) {
        REQUIRE(gui::writePng(golden, image));
        MESSAGE("golden written: " << golden.string());
        return;
    }
    int w = 0, h = 0, n = 0;
    unsigned char* data = stbi_load(golden.string().c_str(), &w, &h, &n, 4);
    REQUIRE(data);
    gui::Image expected{
        w, h, std::vector<std::uint8_t>(data, data + static_cast<std::size_t>(w * h * 4))};
    stbi_image_free(data);
    // Antialiasing may differ by driver; layout or colour regressions do not.
    CHECK(pixelDistance(image, expected) <= 48);
}

TEST_CASE("a text field edits by UTF-8 character and word, with selection and clipboard") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    content->layout.padding = Insets::all(8);
    auto& field = content->emplace<TextField>("field", "", "Search");
    std::string submitted;
    int changes = 0;
    field.onChange = [&](const std::string&) { ++changes; };
    field.onSubmit = [&](const std::string& s) { submitted = s; };
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(root.click("field"));
    CHECK(root.focused() == &field);
    root.text("héllo wörld");
    CHECK(field.text() == "héllo wörld");
    CHECK(changes == 1);
    root.key(SDLK_BACKSPACE);  // one character, two bytes
    CHECK(field.text() == "héllo wörl");
    root.key(SDLK_BACKSPACE, kCtrl);  // a word
    CHECK(field.text() == "héllo ");
    root.key(SDLK_HOME);
    root.key(SDLK_RIGHT);
    root.key(SDLK_RIGHT, kShift);  // select "é"
    CHECK(field.selection() == std::pair<std::size_t, std::size_t>{1, 3});
    root.text("e");
    CHECK(field.text() == "hello ");
    root.key(SDLK_A, kCtrl);
    root.key(SDLK_C, kCtrl);
    root.key(SDLK_END);
    root.key(SDLK_V, kCtrl);
    CHECK(field.text() == "hello hello ");
    root.key(SDLK_RETURN);
    CHECK(submitted == "hello hello ");
    // IME: composition shows inline and does not change the text until committed.
    root.composition("にほ", 2);
    CHECK(field.composition() == "にほ");
    CHECK(field.text() == "hello hello ");
    root.frame(false);  // paints with the composition
    root.text("日本");
    CHECK(field.composition().empty());
    CHECK(field.text() == "hello hello 日本");
}

TEST_CASE("a text field undoes its own edits and keeps the key from the project's undo") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& field = content->emplace<TextField>("field", "Bass");
    std::vector<std::string> changes;
    field.onChange = [&](const std::string& s) { changes.push_back(s); };
    int unhandled = 0;
    root.onUnhandledKey = [&](const KeyEvent&) {
        ++unhandled;
        return true;
    };
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(root.click("field"));
    root.key(SDLK_END);
    root.text(" DI");
    root.key(SDLK_HOME, kShift);  // the selection ends the step
    root.text("Kick");
    CHECK(field.text() == "Kick");
    changes.clear();
    root.key(SDLK_Z, kCtrl);
    CHECK(field.text() == "Bass DI");
    CHECK(field.selection() == std::pair<std::size_t, std::size_t>{0, 7});  // as it was replaced
    root.key(SDLK_Z, kCtrl);
    CHECK(field.text() == "Bass");
    root.key(SDLK_Z, kCtrl);  // nothing left: the key is still the field's
    CHECK(field.text() == "Bass");
    root.key(SDLK_Z, kCtrl | kShift);
    root.key(SDLK_Y, kCtrl);
    CHECK(field.text() == "Kick");
    CHECK(changes == std::vector<std::string>{"Bass DI", "Bass", "Bass DI", "Kick"});
    CHECK(unhandled == 0);
    // A text its owner sets is not an edit to go back from.
    field.setText("Snare");
    root.key(SDLK_Z, kCtrl);
    CHECK(field.text() == "Snare");
}

TEST_CASE("a list row dragged past the slop reports its drag; a click does not") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& list = content->emplace<List>("list");
    list.rowHeight = 20;
    list.setCount(50);
    struct Heard {
        std::size_t row;
        DragPhase phase;
        Point at;
    };
    std::vector<Heard> heard;
    std::size_t activated = 0;
    list.onActivate = [&](std::size_t) { ++activated; };
    root.setContent(std::move(content));
    root.frame(false);
    const Rect b = list.bounds();
    const Point press{b.x + 30, b.y + 2 * 20 + 10};  // the third row
    auto send = [&](PointerEvent::Type type, Point at, int clicks = 1) {
        root.pointer({type, at, 1, clicks});
    };
    // No listener: a press and a move only select.
    send(PointerEvent::Type::Down, press);
    send(PointerEvent::Type::Move, {press.x + 40, press.y + 40});
    send(PointerEvent::Type::Up, {press.x + 40, press.y + 40});
    CHECK(list.selected() == std::optional<std::size_t>(2));

    list.onDrag = [&](std::size_t row, DragPhase phase, Point at) {
        heard.push_back({row, phase, at});
    };
    // A click, and a press that stays within the slop: no drag.
    send(PointerEvent::Type::Down, press);
    send(PointerEvent::Type::Move, {press.x + List::kDragSlop, press.y - List::kDragSlop});
    send(PointerEvent::Type::Up, {press.x + List::kDragSlop, press.y});
    CHECK(heard.empty());
    // Past it: Begin once, then Move, then End where it was released, far
    // outside the list; the row is the one pressed throughout.
    send(PointerEvent::Type::Down, press);
    send(PointerEvent::Type::Move, {press.x + 6, press.y});
    send(PointerEvent::Type::Move, {press.x - 200, press.y + 300});
    send(PointerEvent::Type::Up, {press.x - 210, press.y + 310});
    REQUIRE(heard.size() == 3);
    CHECK(heard[0].phase == DragPhase::Begin);
    CHECK(heard[1].phase == DragPhase::Move);
    CHECK(heard[2].phase == DragPhase::End);
    for (const Heard& h : heard) CHECK(h.row == 2);
    CHECK(heard[2].at.x == press.x - 210);
    CHECK(heard[2].at.y == press.y + 310);
    CHECK(list.selected() == std::optional<std::size_t>(2));
    // Motion after the release is not a drag.
    send(PointerEvent::Type::Move, {press.x + 50, press.y});
    CHECK(heard.size() == 3);
    // A gesture taken away ends it with Cancel.
    heard.clear();
    send(PointerEvent::Type::Down, press);
    send(PointerEvent::Type::Move, {press.x + 20, press.y});
    root.releaseWithin(&list);
    REQUIRE(heard.size() == 2);
    CHECK(heard[1].phase == DragPhase::Cancel);
    send(PointerEvent::Type::Up, press);
    CHECK(heard.size() == 2);
    // A double click still activates, and its second press starts no drag.
    heard.clear();
    send(PointerEvent::Type::Down, press);
    send(PointerEvent::Type::Up, press);
    send(PointerEvent::Type::Down, press, 2);
    send(PointerEvent::Type::Move, {press.x + 30, press.y});
    send(PointerEvent::Type::Up, {press.x + 30, press.y}, 2);
    CHECK(activated == 1);
    CHECK(heard.empty());
}

TEST_CASE("a list paints only visible rows and navigates by keys") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& list = content->emplace<List>("list");
    list.rowHeight = 20;
    std::size_t activated = 99999;
    list.onActivate = [&](std::size_t i) { activated = i; };
    list.paintRow = [](Canvas& c, std::size_t i, const Rect& r, bool) {
        c.text(r, "row " + std::to_string(i), Font::Ui, 12, c.theme().color("ink"));
    };
    list.setCount(100000);
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(list.rowsPainted() == 10);  // 200 units tall / 20
    root.click("list");
    CHECK(list.selected() == std::optional<std::size_t>(5));  // the centre row of 10
    root.key(SDLK_END);
    CHECK(list.selected() == std::optional<std::size_t>(99999));
    CHECK(list.scroll() == doctest::Approx(100000.0 * 20 - 200));
    root.key(SDLK_PAGEUP);
    CHECK(*list.selected() < 99999);
    root.key(SDLK_RETURN);
    CHECK(activated == *list.selected());
    root.frame(false);
    CHECK(list.rowsPainted() <= 11);
}

TEST_CASE("popups: menus run items, outside clicks and Escape close them, focus returns") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& button = content->emplace<Button>("open", "Open");
    root.setContent(std::move(content));
    root.frame(false);
    root.click("open");
    CHECK(root.focused() == &button);
    int ran = 0;
    std::vector<MenuItem> items = {{"First", "Ctrl+1", [&] { ran = 1; }},
                                   MenuItem::divider(),
                                   {"Disabled", "", [&] { ran = 2; }, false},
                                   {"Third", "", [&] { ran = 3; }}};
    root.openMenu("menu", items, button.bounds());
    Node& menu = *root.find("menu");
    root.frame(false);
    CHECK(root.popupOpen());
    CHECK(root.focused() == &menu);
    CHECK(menu.bounds().y >= button.bounds().bottom());  // below its anchor
    auto& list = dynamic_cast<List&>(menu);
    CHECK(list.rowBounds(1).h < list.rowBounds(0).h / 2);
    const auto first = menuRowCentre(menu, 0);
    const auto separator = menuRowCentre(menu, 1);
    const auto unavailable = menuRowCentre(menu, 2);
    root.pointer({PointerEvent::Type::Move, first});
    root.pointer({PointerEvent::Type::Down, first, 1});
    root.pointer({PointerEvent::Type::Move, separator});
    root.pointer({PointerEvent::Type::Up, separator, 1});
    REQUIRE(root.popupOpen());
    CHECK_FALSE(list.selected());
    root.pointer({PointerEvent::Type::Down, unavailable, 1});
    root.pointer({PointerEvent::Type::Up, unavailable, 1});
    REQUIRE(root.popupOpen());
    CHECK(ran == 0);
    root.key(SDLK_DOWN);
    CHECK(list.selected() == 0);
    root.key(SDLK_DOWN);
    CHECK(list.selected() == 3);
    root.key(SDLK_UP);
    CHECK(list.selected() == 0);
    root.key(SDLK_END);
    root.key(SDLK_RETURN);
    CHECK(ran == 3);
    CHECK_FALSE(root.popupOpen());
    CHECK(root.focused() == &button);  // focus came back
    // Outside click closes without reaching what is under it.
    root.openMenu("menu2", items, button.bounds());
    root.frame(false);
    int clicked = 0;
    button.onClick = [&] { ++clicked; };
    root.click("open");
    CHECK_FALSE(root.popupOpen());
    CHECK(clicked == 0);
    root.openMenu("menu3", items, button.bounds());
    root.key(SDLK_ESCAPE);
    CHECK_FALSE(root.popupOpen());
    // In a dialog, a press outside its menu closes only the menu, and the
    // button under it does not open another.
    auto dialog = std::make_unique<Node>("dialog");
    dialog->layout.dir = Layout::Dir::Row;  // the menu below "a" leaves "b" clear
    dialog->layout.width = SizeRule::fixed(300);
    dialog->layout.height = SizeRule::fixed(200);
    int menus = 0;
    for (const char* id : {"a", "b"})
        dialog->emplace<Button>(id, id, [&, id] {
            ++menus;
            root.openMenu(std::string(id) + ".menu", items, root.find(id)->bounds());
        });
    root.openPopup(std::move(dialog), {}, Placement::Center);
    root.frame(false);
    root.click("a");
    root.frame(false);
    CHECK(menus == 1);
    CHECK(root.find("a.menu"));
    root.click("a");  // the same button closes its menu
    CHECK(menus == 1);
    CHECK_FALSE(root.find("a.menu"));
    CHECK(root.find("dialog"));
    root.click("a");
    root.frame(false);
    root.click("b");  // another button closes it too, without opening its own
    CHECK(menus == 2);
    CHECK_FALSE(root.find("a.menu"));
    CHECK_FALSE(root.find("b.menu"));
    CHECK(root.find("dialog"));
    root.closePopups();
}

TEST_CASE("a menu closes with the widget it belongs to, before a row can call back into it") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& page = content->emplace<Node>("page");
    page.layout.dir = Layout::Dir::Row;
    page.layout.height = SizeRule::fixed(40);
    root.setContent(std::move(content));
    std::string chosen;
    auto pick = [&] {
        auto& choice = page.emplace<Dropdown>(
            "format", std::vector<Choice>{{"wav", "WAV"}, {"flac", "FLAC"}}, "wav");
        choice.onChange = [&](const std::string& value) { chosen = value; };
        root.frame(false);
        root.click("format");
        root.frame(false);
        REQUIRE(root.find("format.menu"));
    };

    SUBCASE("a row runs while the widget is there") {
        pick();
        root.key(SDLK_END);
        root.key(SDLK_RETURN);
        CHECK(chosen == "flac");
        CHECK_FALSE(root.popupOpen());
    }
    SUBCASE("rebuilding the page under the menu closes it at the next frame") {
        pick();
        page.clear();
        root.frame(false);
        CHECK_FALSE(root.popupOpen());
    }
    SUBCASE("a key before that frame reaches no row") {
        pick();
        page.clear();
        root.key(SDLK_END);
        root.key(SDLK_RETURN);
        CHECK(chosen.empty());
        CHECK_FALSE(root.popupOpen());
    }
    SUBCASE("nor does a click") {
        pick();
        const Point row = menuRowCentre(*root.find("format.menu"), 1);
        page.clear();
        root.pointer({PointerEvent::Type::Down, row, 1});
        root.pointer({PointerEvent::Type::Up, row, 1});
        CHECK(chosen.empty());
    }
    SUBCASE("hiding the page closes it, with a menu opened over it") {
        bool closed = false;
        pick();
        root.openMenu("over", {{.label = "Over"}}, {10, 10, 1, 1}, Placement::Below,
                      [&] { closed = true; });
        page.visible = false;
        root.relayout();
        root.frame(false);
        CHECK_FALSE(root.popupOpen());
        CHECK(closed);
    }
}

TEST_CASE("a text prompt submits on Enter, stays while refused, and Escape drops the edit") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& button = content->emplace<Button>("rename", "Rename");
    root.setContent(std::move(content));
    root.frame(false);
    root.focus(&button);
    std::vector<std::string> sent;
    auto prompt = [&]() -> TextField& {
        return openTextPrompt(root, {.id = "name",
                                     .text = "Bass",
                                     .anchor = button.bounds(),
                                     .submit = [&](const std::string& text) {
                                         sent.push_back(text);
                                         return text != "Bass";
                                     }});
    };
    TextField& field = prompt();
    root.frame(false);
    CHECK(root.focused() == &field);
    CHECK(field.selection() == std::pair<std::size_t, std::size_t>{0, 4});  // typing replaces it
    root.key(SDLK_RETURN);
    CHECK(root.popupOpen());
    root.text("Keys");
    root.key(SDLK_RETURN);
    CHECK_FALSE(root.popupOpen());
    CHECK(root.focused() == &button);
    CHECK(sent == std::vector<std::string>{"Bass", "Keys"});
    prompt();
    root.text("Pad");
    root.key(SDLK_ESCAPE);
    CHECK_FALSE(root.popupOpen());
    CHECK(sent.size() == 2);
}

TEST_CASE("form rows line their controls up after a label column") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("form");
    content->layout.dir = Layout::Dir::Column;
    auto& a =
        formRow(*content, "rate", "Rate", {.labelWidth = 90}).emplace<Button>("rate.set", "48k");
    auto& b = formRow(*content, "size", "Block size", {.labelWidth = 90, .height = 30})
                  .emplace<Button>("size.set", "256");
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(a.bounds().x == b.bounds().x);
    CHECK(a.bounds().x == 98);  // the column and the gap
    CHECK(root.find("size")->bounds().h == 30);
    CHECK(dynamic_cast<Label*>(root.find("rate.label"))->text() == "Rate");
}

TEST_CASE("a scroll bar pages on track clicks and reports drags") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& bar = content->emplace<ScrollBar>("bar", ScrollBar::Axis::Vertical);
    bar.layout.width = SizeRule::fixed(ScrollBar::kThickness);
    float last = -1;
    bar.onScroll = [&](float v) { last = v; };
    root.setContent(std::move(content));
    root.frame(false);
    bar.setRange(1000, 200);
    CHECK(bar.needed());
    const Rect b = bar.bounds();
    root.pointer({PointerEvent::Type::Down, {b.x + 5, b.bottom() - 5}, 1});
    root.pointer({PointerEvent::Type::Up, {b.x + 5, b.bottom() - 5}, 1});
    CHECK(last == doctest::Approx(200));  // one page
    bar.setValue(0);
    root.pointer({PointerEvent::Type::Down, {b.x + 5, b.y + 5}, 1});  // on the thumb
    root.pointer({PointerEvent::Type::Move, {b.x + 5, b.y + 5 + (b.h - 40) / 2}});
    root.pointer({PointerEvent::Type::Up, {b.x + 5, b.y + 5 + (b.h - 40) / 2}, 1});
    CHECK(last == doctest::Approx(400).epsilon(0.02));  // half the travel of an 800-unit range
}

TEST_CASE("a text area edits across lines: vertical motion, indentation, undo, marks") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& area = content->emplace<TextArea>("area", "voice v\n  1: C4:q\nend");
    area.layout.height = SizeRule::fraction();
    std::string submitted;
    int changes = 0;
    area.onChange = [&](const std::string&) { ++changes; };
    area.onSubmit = [&](const std::string& s) { submitted = s; };
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(area.lineCount() == 3);
    root.focus(&area);
    root.key(SDLK_HOME, kCtrl);
    root.key(SDLK_DOWN);
    root.key(SDLK_END);
    CHECK(area.caretLineColumn() == std::pair{2, 10});
    // Enter keeps the indentation.
    root.key(SDLK_RETURN);
    root.text("E4:q");
    CHECK(area.text() == "voice v\n  1: C4:q\n  E4:q\nend");
    // Up keeps the column where it can; shorter lines clamp.
    root.key(SDLK_DOWN);
    CHECK(area.caretLineColumn().first == 4);
    CHECK(area.caretLineColumn().second == 4);  // "end" is 3 long: clamped to its end
    root.key(SDLK_UP);
    CHECK(area.caretLineColumn() == std::pair{3, 7});  // back to the wanted column
    // A selection across lines, replaced.
    root.key(SDLK_HOME, kCtrl);
    root.key(SDLK_DOWN, kShift);
    root.key(SDLK_DOWN, kShift);
    root.text("x\n");
    CHECK(area.text() == "x\n  E4:q\nend");
    // Undo: the replacement, then the typing burst together with the newline.
    root.key(SDLK_Z, kCtrl);
    CHECK(area.text() == "voice v\n  1: C4:q\n  E4:q\nend");
    root.key(SDLK_Z, kCtrl);
    root.key(SDLK_Z, kShift | kCtrl);
    CHECK(changes > 0);
    root.key(SDLK_RETURN, kCtrl);
    CHECK(submitted == area.text());
    // Marks paint and are kept; setText keeps the caret's line.
    area.setMarks({{2, 4, "unknown pitch", true}});
    root.frame(false);
    CHECK(area.marks().size() == 1);
    area.setText("a\nb\nc\nd");
    CHECK(area.lineCount() == 4);
}

TEST_CASE("text area replacement preserves the UTF-8 caret column") {
    TextArea area("text", "é界Z\nold");
    REQUIRE(area.onKey({SDLK_RIGHT, 0}));
    REQUIRE(area.onKey({SDLK_RIGHT, 0}));
    CHECK(area.caretLineColumn() == std::pair{1, 6});  // byte column after two code points
    area.setText("é界Z\nnew");
    CHECK(area.caretLineColumn() == std::pair{1, 6});
    area.setText("abcd\nnew");
    CHECK(area.caretLineColumn() == std::pair{1, 3});  // same code-point column
}

namespace {

// The syntax colours' tokens, each with the colour given here.
Theme syntaxTheme(const Theme& base, const std::string& only, const std::string& hex) {
    Theme result = base;
    for (const char* token :
         {"track-violet", "track-teal", "track-orange", "track-blue", "ink-quiet"})
        if (only.empty() || only == token)
            result.setColor(token, hex.empty() ? base.color("ink") : parseColor(hex).value());
    return result;
}

// A text area alone in the window, set up by `setup`, as it paints.
gui::Image paintArea(const Theme& theme, const std::string& text, bool lua,
                     const std::function<void(Root&, TextArea&)>& setup = {},
                     bool beforeLayout = false) {
    Root root(*fixture().window, fixture().fonts, theme);
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& area = content->emplace<TextArea>("area", text);
    area.layout.height = SizeRule::fraction();
    area.lineNumbers = false;
    area.lua = lua;
    if (beforeLayout && setup) setup(root, area);
    root.setContent(std::move(content));
    root.frame(false);
    if (!beforeLayout && setup) setup(root, area);
    root.frame(false);
    CHECK(area.lua == lua);
    return root.readBack();
}

// `text` (ASCII) with every character that is not drawn in `token` as a dot:
// the cells whose pixels change with that token's colour.
std::string drawnIn(const std::string& token, const std::string& text) {
    const Theme dark = Theme::dark();
    const gui::Image a = paintArea(syntaxTheme(dark, token, "#ff0000"), text, true);
    const gui::Image b = paintArea(syntaxTheme(dark, token, "#00ff00"), text, true);
    REQUIRE(a.rgba.size() == b.rgba.size());
    Canvas canvas(fixture().window->vg(), fixture().fonts, dark);
    const float size = dark.type("mono");
    const float cell = canvas.textWidth("M", Font::Mono, size), row = std::round(size * 1.5f);
    const float ratio = static_cast<float>(a.width) / 320.0f;
    std::string out;
    int line = 0, column = 0;
    for (const char ch : text) {
        if (ch == '\n') {
            out += ch;
            ++line;
            column = 0;
            continue;
        }
        // The middle of the cell: a neighbour's edge may reach into the rest.
        const float x = 6 + static_cast<float>(column++) * cell;
        const float y = 6 + static_cast<float>(line) * row;
        bool changed = false;
        for (int py = static_cast<int>(y * ratio); py < static_cast<int>((y + row) * ratio); ++py)
            for (int px = static_cast<int>((x + 2) * ratio);
                 px < static_cast<int>((x + cell - 2) * ratio); ++px) {
                REQUIRE(px < a.width);
                REQUIRE(py < a.height);
                const auto i = (static_cast<std::size_t>(py) * static_cast<std::size_t>(a.width) +
                                static_cast<std::size_t>(px)) *
                               4;
                changed = changed || a.rgba[i] != b.rgba[i];
            }
        out += changed ? ch : '.';
    }
    return out;
}

}  // namespace

TEST_CASE("a text area colours Lua tokens when asked") {
    REQUIRE_GL();
    const std::string source =
        "local n = 0x1F + 2.5e-3 .. x\n"
        "endless = play(\"a\\\"end\", 'b')\n"
        "note{4} s:up (n) t[1] = nil\n"
        "--[[ if 1\n"
        "\"end\" ]] do\n"
        "t = [=[ 7 ]]\n"
        "end ]=] 8 -- for \"9\"\n"
        "print(\"open\n"
        "return";
    CHECK(drawnIn("track-violet", source) ==
          "local.......................\n"
          ".............................\n"
          "........................nil\n"
          ".........\n"
          ".........do\n"
          "............\n"
          "....................\n"
          "...........\n"
          "return");
    CHECK(drawnIn("track-orange", source) ==
          "..........0x1F...2.5e-3.....\n"
          ".............................\n"
          ".....4.............1.......\n"
          ".........\n"
          "...........\n"
          "............\n"
          "........8...........\n"
          "...........\n"
          "......");
    CHECK(drawnIn("track-blue", source) ==
          "............................\n"
          "..........play...............\n"
          "note......up...............\n"
          ".........\n"
          "...........\n"
          "............\n"
          "....................\n"
          "print......\n"
          "......");
    CHECK(drawnIn("track-teal", source) ==
          "............................\n"
          "...............\"a\\\"end\"..'b'.\n"
          "...........................\n"
          ".........\n"
          "...........\n"
          "....[=[.7.]]\n"
          "end.]=].............\n"
          "......\"open\n"
          "......");
    CHECK(drawnIn("ink-quiet", source) ==
          "............................\n"
          ".............................\n"
          "...........................\n"
          "--[[.if.1\n"
          "\"end\".]]...\n"
          "............\n"
          "..........--.for.\"9\"\n"
          "...........\n"
          "......");
}

TEST_CASE("a text area's Lua colours follow edits and leave the text alone") {
    REQUIRE_GL();
    const Theme dark = Theme::dark();
    const std::string source = "local a = 1\nplay(a)";
    const gui::Image plain = paintArea(dark, source, false);
    CHECK(pixelDistance(plain, paintArea(dark, source, true)) > 0);
    auto focus = [](Root& root, TextArea& area) { root.focus(&area); };
    const gui::Image typed = paintArea(dark, source, true, [&](Root& root, TextArea& area) {
        focus(root, area);
        root.frame(false);  // coloured once before the edit
        root.text("--[[");
        CHECK(area.text() == "--[[" + source);
    });
    const gui::Image fresh =
        paintArea(dark, "--[[" + source, true, [&](Root& root, TextArea& area) {
            focus(root, area);
            area.setCaret(4);
        });
    CHECK(pixelDistance(typed, fresh) == 0);
    // Past the bound the text shows plain.
    const std::string large = source + "\n" + std::string(TextArea::kLuaMaxBytes, ' ');
    CHECK(pixelDistance(paintArea(dark, large, false), paintArea(dark, large, true)) == 0);
}

TEST_CASE("a text area's Lua colours move no glyph, mark, caret or selection") {
    REQUIRE_GL();
    const std::string source =
        "local é界 = \"ü界…\" -- naïve 界 note\n"
        "for i = 1, 16 do play(\"C4\", i * 0.25, { velocity = 0.5 }) wait(1) end\n"
        "\tlead:note{'é', 2} return x";
    const std::vector<std::function<void(Root&, TextArea&)>> states = {
        {},
        [](Root&, TextArea& area) {
            area.lineNumbers = true;
            area.setMarks({{1, 7, "unknown", true}, {2, 18, "late", false}});
        },
        [](Root& root, TextArea& area) {  // a selection across lines, from inside a token
            root.focus(&area);
            area.setCaret(2);
            area.setCaret(area.text().find("play") + 2, true);
        },
        [](Root& root, TextArea& area) {  // scrolled sideways
            root.focus(&area);
            area.setCaret(area.text().find(" end\n") + 4);
        },
        [](Root& root, TextArea& area) {  // a composition inside a token
            root.focus(&area);
            area.setCaret(area.text().find("cal "));
            area.onComposition("に1", 1);
            area.invalidate();
        },
        [](Root& root, TextArea& area) {  // and at the end of the text
            root.focus(&area);
            area.setCaret(area.text().size());
            area.onComposition("end", 3);
            area.invalidate();
        },
    };
    for (const Theme& base : {Theme::dark(), Theme::light()}) {
        // With every syntax token in ink, only the placement could differ.
        const Theme theme = syntaxTheme(base, "", "");
        REQUIRE(theme.color("track-blue") == theme.color("ink"));
        for (std::size_t i = 0; i < states.size(); ++i) {
            CAPTURE(base.name());
            CAPTURE(i);
            CHECK(pixelDistance(paintArea(theme, source, false, states[i]),
                                paintArea(theme, source, true, states[i])) == 0);
        }
    }
}

TEST_CASE("a read-only text area navigates, selects and copies, and changes nothing") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    const std::string source = "local a = 1\n  play(a)\nend";
    auto& area = content->emplace<TextArea>("area", source);
    area.layout.height = SizeRule::fraction();
    area.lineNumbers = false;
    area.readOnly = true;
    auto& next = content->emplace<TextField>("next");
    next.layout.height = SizeRule::fixed(24);
    int edits = 0, cancels = 0;
    area.onChange = [&](const std::string&) { ++edits; };
    area.onUndoPoint = [&] { ++edits; };
    area.onSubmit = [&](const std::string&) { ++edits; };
    std::vector<int> unhandled;
    root.onUnhandledKey = [&](const KeyEvent& e) {
        unhandled.push_back(e.key);
        return false;
    };
    root.setContent(std::move(content));
    root.frame(false);
    using Selection = std::pair<std::size_t, std::size_t>;

    // The pointer: a click focuses, three select the line, a drag selects.
    const Rect b = area.bounds();
    const Point top{b.x + 6, b.y + 10};
    root.pointer({PointerEvent::Type::Down, top, 1, 3});
    root.pointer({PointerEvent::Type::Up, top, 1, 3});
    CHECK(root.focused() == &area);
    CHECK(area.selection() == Selection{0, 12});
    root.pointer({PointerEvent::Type::Down, top, 1});
    root.pointer({PointerEvent::Type::Move, {b.right() - 2, b.bottom() - 2}});
    root.pointer({PointerEvent::Type::Up, {b.right() - 2, b.bottom() - 2}, 1});
    CHECK(area.selection() == Selection{0, source.size()});

    // The keyboard: motion by line and word, with a selection, and copy.
    root.key(SDLK_HOME, kCtrl);
    root.key(SDLK_DOWN);
    root.key(SDLK_HOME);
    CHECK(area.caretLineColumn() == std::pair{2, 3});
    root.key(SDLK_RIGHT, kCtrl | kShift);
    CHECK(area.selection() == Selection{14, 18});
    root.key(SDLK_C, kCtrl);
    CHECK(root.clipboard() == "play");

    // No edit, with a selection or without; the keys go no further.
    for (const bool selected : {true, false}) {
        CAPTURE(selected);
        root.key(SDLK_HOME, kCtrl);
        root.key(SDLK_RIGHT, selected ? kShift : 0u);
        const auto before = area.selection();
        root.text("x");
        for (const unsigned mods : {0u, +kShift, +kCtrl, kCtrl | kShift})
            for (const int key : {SDLK_BACKSPACE, SDLK_DELETE, SDLK_RETURN, SDLK_KP_ENTER})
                root.key(key, mods);
        for (const int key : {SDLK_X, SDLK_V, SDLK_Z, SDLK_Y}) root.key(key, kCtrl);
        root.key(SDLK_Z, kCtrl | kShift);
        CHECK(area.text() == source);
        CHECK(area.selection() == before);
    }
    CHECK(root.clipboard() == "play");  // cut copies nothing either
    CHECK(edits == 0);
    root.key(SDLK_A, kCtrl);
    CHECK(area.selection() == Selection{0, source.size()});
    CHECK(unhandled.empty());

    // Other chords go on to the app, as from an editor.
    root.key(SDLK_S, kCtrl);
    CHECK(unhandled == std::vector<int>{SDLK_S});
    // Tab leaves the area instead of indenting.
    root.key(SDLK_TAB);
    CHECK(root.focused() == &next);
    root.key(SDLK_TAB, kShift);
    CHECK(root.focused() == &area);
    // Escape is the owner's.
    unhandled.clear();
    area.onCancel = [&] { ++cancels; };
    root.key(SDLK_ESCAPE);
    CHECK(cancels == 1);
    CHECK(unhandled.empty());

    // The owner replaces the text; there is nothing to undo.
    area.setCaret(14);
    area.setText("one\n  two");
    CHECK(area.text() == "one\n  two");
    CHECK(area.caretLineColumn() == std::pair{2, 3});
    root.key(SDLK_Z, kCtrl);
    CHECK(area.text() == "one\n  two");
    CHECK(edits == 0);
}

TEST_CASE("a text area made read-only keeps its undo for when it is editable again") {
    TextArea area("area", "a");
    area.setCaret(1);
    area.onText("b");
    REQUIRE(area.text() == "ab");
    area.readOnly = true;
    CHECK(area.onKey({SDLK_Z, kCtrl}));
    CHECK(area.text() == "ab");
    area.readOnly = false;
    CHECK(area.onKey({SDLK_Z, kCtrl}));
    CHECK(area.text() == "a");
    area.readOnly = true;
    CHECK(area.onKey({SDLK_Y, kCtrl}));
    CHECK(area.text() == "a");
}

namespace {

// A text area whose runs of digits a Ctrl+drag changes, by one a unit (ten
// with Shift), and the calls it makes, in order.
struct AdjustArea {
    Root root{*fixture().window, fixture().fonts, Theme::dark()};
    TextArea* area = nullptr;
    float cell = 0, row = 0;
    std::vector<std::string> log;
    std::vector<std::size_t> asked;

    explicit AdjustArea(const std::string& text) {
        auto content = std::make_unique<Node>("root");
        content->layout.dir = Layout::Dir::Column;
        area = &content->emplace<TextArea>("area", text);
        area->layout.height = SizeRule::fraction();
        area->onChange = [this](const std::string& s) { log.push_back("change " + s); };
        area->onUndoPoint = [this] { log.push_back("undo " + area->text()); };
        area->onAdjusted = [this] { log.push_back("adjusted " + area->text()); };
        area->onAdjust = [this](std::string_view s,
                                std::size_t byte) -> std::optional<TextArea::Adjustment> {
            asked.push_back(byte);
            auto digit = [s](std::size_t i) { return i < s.size() && s[i] >= '0' && s[i] <= '9'; };
            if (!digit(byte)) return std::nullopt;
            std::size_t a = byte, z = byte;
            while (a > 0 && digit(a - 1)) --a;
            while (digit(z)) ++z;
            const int value = std::stoi(std::string(s.substr(a, z - a)));
            return TextArea::Adjustment{
                a, z, [value](float dx, unsigned mods) {
                    const int step = (mods & kShift) ? 10 : 1;
                    return std::to_string(value + step * static_cast<int>(std::lround(dx)));
                }};
        };
        root.setContent(std::move(content));
        root.frame(false);
        const Theme theme = Theme::dark();
        Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
        cell = canvas.textWidth("M", Font::Mono, theme.type("mono"));
        row = std::round(theme.type("mono") * 1.5f);
    }
    // `column` in cells from the text's left edge, at the middle of the line.
    Point at(float column, int line = 0) const {
        const float gutter = area->lineNumbers ? 2 * cell + 18 : 0;
        return {area->bounds().x + gutter + 6 + column * cell,
                area->bounds().y + 6 + (static_cast<float>(line) + 0.5f) * row};
    }
    void down(Point p, unsigned mods = kCtrl) {
        root.pointer({PointerEvent::Type::Down, p, 1, 1, mods});
    }
    void move(Point p, unsigned mods = kCtrl) {
        root.pointer({PointerEvent::Type::Move, p, 0, 1, mods});
    }
    void up(Point p, unsigned mods = kCtrl) {
        root.pointer({PointerEvent::Type::Up, p, 1, 1, mods});
    }
};

using Selection = std::pair<std::size_t, std::size_t>;

}  // namespace

TEST_CASE("a Ctrl+drag adjusts the token under the pointer as one edit") {
    REQUIRE_GL();
    AdjustArea t("a 10 b\nc 98 d");
    t.area->setCaret(1);
    const Point press = t.at(2.5f, 1);
    t.down(press);
    CHECK(t.area->adjusting());
    CHECK(t.asked == std::vector<std::size_t>{9});
    CHECK(t.area->selection() == Selection{9, 11});
    auto by = [&](float dx) { return Point{press.x + dx, press.y}; };
    t.move(by(1));
    CHECK(t.area->text() == "a 10 b\nc 99 d");
    t.move(by(2));  // a longer replacement
    CHECK(t.area->text() == "a 10 b\nc 100 d");
    CHECK(t.area->selection() == Selection{9, 12});
    t.move(by(2), kCtrl | kShift);  // from the press, with the modifiers held now
    CHECK(t.area->text() == "a 10 b\nc 118 d");
    t.move({press.x - 95, press.y + 500});  // only the horizontal distance counts
    CHECK(t.area->text() == "a 10 b\nc 3 d");
    CHECK(t.area->selection() == Selection{9, 10});
    CHECK(t.area->adjusting());
    CHECK(t.log.empty());  // provisional
    t.up({press.x - 95, press.y + 500}, 0);
    CHECK_FALSE(t.area->adjusting());
    CHECK(t.log == std::vector<std::string>{"undo a 10 b\nc 98 d", "change a 10 b\nc 3 d",
                                            "adjusted a 10 b\nc 3 d"});
    CHECK(t.area->selection() == Selection{9, 10});
    t.move(by(40));  // over
    CHECK(t.area->text() == "a 10 b\nc 3 d");
    CHECK(t.asked.size() == 1);

    // A release further on than the last move ends where it was.
    t.log.clear();
    t.down(press);
    t.up(by(4));
    CHECK(t.area->text() == "a 10 b\nc 7 d");
    CHECK(t.log.size() == 3);

    // Back at the start, or never moved: no edit.
    t.log.clear();
    t.down(press);
    t.move(by(5));
    t.move(press);
    t.up(press);
    t.down(press);
    t.up(press);
    CHECK_FALSE(t.area->adjusting());
    CHECK(t.area->text() == "a 10 b\nc 7 d");
    CHECK(t.log.empty());
}

TEST_CASE("an adjustment is one step of the text area's own undo") {
    REQUIRE_GL();
    AdjustArea t("v 10");
    t.area->onUndoPoint = nullptr;
    t.area->setCaret(1);
    const Point press = t.at(2.5f);
    t.down(press);
    for (int i = 1; i <= 5; ++i) t.move({press.x + static_cast<float>(i), press.y});
    t.up({press.x + 5, press.y});
    CHECK(t.area->text() == "v 15");
    t.root.key(SDLK_Z, kCtrl);
    CHECK(t.area->text() == "v 10");
    CHECK(t.area->selection() == Selection{1, 1});
    t.root.key(SDLK_Z, kCtrl);
    CHECK(t.area->text() == "v 10");
    t.root.key(SDLK_Y, kCtrl);
    CHECK(t.area->text() == "v 15");
}

TEST_CASE("an adjustment starts only on a glyph of the text") {
    REQUIRE_GL();
    AdjustArea t("°1 x2\n\n3");
    auto ask = [&](Point p) {
        t.asked.clear();
        t.down(p);
        t.up(p);
        return t.asked;
    };
    using Bytes = std::vector<std::size_t>;
    CHECK(ask(t.at(0.9f)) == Bytes{0});  // the glyph, not the caret nearest to it
    CHECK(ask(t.at(1.1f)) == Bytes{2});
    CHECK(ask(t.at(1.9f)) == Bytes{2});
    CHECK(ask(t.at(4.9f)) == Bytes{5});
    CHECK(ask(t.at(0.9f, 2)) == Bytes{8});
    CHECK(ask(t.at(5.5f)).empty());      // past the line's end
    CHECK(ask(t.at(0.5f, 1)).empty());   // an empty line
    CHECK(ask(t.at(0.5f, 3)).empty());   // below the text
    CHECK(ask(t.at(-1.5f, 2)).empty());  // the gutter

    // A character from another face is not one cell wide: the glyph drawn
    // under the pointer is meant all the same.
    const std::string wide = "\xE2\x80\xA6\xE2\x80\xA6\xE2\x80\xA6\xE2\x80\xA6";
    t.area->setText(wide + "12 34");
    t.root.frame(false);
    const Theme theme = Theme::dark();
    Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
    const float before = canvas.textWidth(wide, Font::Mono, theme.type("mono"));
    const std::vector<std::pair<float, std::size_t>> glyphs = {
        {0.5f, 12}, {1.5f, 13}, {3.5f, 15}, {4.5f, 16}};
    for (const auto& glyph : glyphs)
        CHECK(ask(t.at(before / t.cell + glyph.first)) == Bytes{glyph.second});
    CHECK(t.log.empty());
}

TEST_CASE("a declined or unusable adjustment leaves the press to the selection") {
    REQUIRE_GL();
    AdjustArea t("°10 word");
    auto drags = [&](unsigned mods) {
        t.area->setCaret(0);
        t.down(t.at(1.1f), mods);
        CHECK_FALSE(t.area->adjusting());
        t.move(t.at(5.1f), mods);
        t.up(t.at(5.1f), mods);
        CHECK(t.area->selection() == Selection{2, 6});
        CHECK(t.area->text() == "°10 word");
    };
    drags(0);
    CHECK(t.asked.empty());  // a plain drag never asks
    auto render = [](float, unsigned) { return std::string("!"); };
    const std::size_t npos = std::string::npos;
    std::optional<TextArea::Adjustment> answer;
    t.area->onAdjust = [&](std::string_view, std::size_t) { return answer; };
    drags(kCtrl);
    const std::vector<Selection> unusable = {{2, 2}, {3, 4},  {0, 2},    {1, 4},
                                             {4, 2}, {2, 10}, {2, npos}, {npos, npos}};
    for (const Selection& range : unusable) {
        CAPTURE(range.first);
        CAPTURE(range.second);
        answer = TextArea::Adjustment{range.first, range.second, render};
        drags(kCtrl);
    }
    answer = TextArea::Adjustment{2, 4, {}};  // nothing to show
    drags(kCtrl);
    answer = TextArea::Adjustment{2, 4, render};
    t.area->readOnly = true;
    drags(kCtrl);
    t.area->readOnly = false;
    t.area->onAdjust = nullptr;
    drags(kCtrl);
    CHECK(t.log.empty());

    // While composing, the glyphs on show are not all the text's.
    t.area->onAdjust = [&](std::string_view, std::size_t) { return answer; };
    t.root.composition("に", 3);
    t.down(t.at(1.5f));
    CHECK_FALSE(t.area->adjusting());
    t.up(t.at(1.5f));
    t.root.composition("", 0);

    // An end inside a character: "°" from its first byte to its second.
    answer = TextArea::Adjustment{0, 1, render};
    t.down(t.at(0.5f));
    CHECK_FALSE(t.area->adjusting());
    t.up(t.at(0.5f));
    answer = TextArea::Adjustment{0, 2, render};
    t.down(t.at(0.5f));
    CHECK(t.area->adjusting());
    t.move(t.at(1.5f));
    CHECK(t.area->text() == "!10 word");
    t.root.focus(nullptr);
    CHECK(t.area->text() == "°10 word");
}

TEST_CASE("an abandoned adjustment puts the text back without an edit") {
    REQUIRE_GL();
    AdjustArea t("v 10 w");
    int cancels = 0;
    t.area->onCancel = [&] { ++cancels; };
    const Point press = t.at(2.5f), far{press.x + 30, press.y};
    auto start = [&] {
        t.area->setCaret(1);
        t.area->setCaret(5, true);
        t.down(press);
        t.move(far);
        REQUIRE(t.area->adjusting());
        REQUIRE(t.area->text() == "v 40 w");
    };
    auto restored = [&] {
        CHECK_FALSE(t.area->adjusting());
        CHECK(t.area->text() == "v 10 w");
        CHECK(t.area->selection() == Selection{1, 5});
        t.move({far.x + 9, far.y});  // the rest of the drag does nothing
        t.up(far);
        CHECK(t.area->text() == "v 10 w");
        CHECK(t.area->selection() == Selection{1, 5});
        CHECK(t.log.empty());
    };
    start();
    t.root.key(SDLK_ESCAPE);
    CHECK(cancels == 0);  // Escape ended the drag, and only that
    restored();
    start();
    t.root.pointer({PointerEvent::Type::Cancel, {}, 1});
    restored();
    start();
    t.root.focus(nullptr);
    restored();
    start();
    t.root.releaseWithin(t.area);  // hidden
    restored();
    start();
    t.root.pointer({PointerEvent::Type::Down, far, 3});
    restored();
    start();
    t.area->readOnly = true;
    t.move(far);
    t.area->readOnly = false;
    restored();
    start();
    t.area->setText("v 10 w");  // the text it had
    restored();
    start();
    t.area->setText("new 5");
    CHECK_FALSE(t.area->adjusting());
    t.up(far);
    CHECK(t.area->text() == "new 5");
    CHECK(t.log.empty());
}

TEST_CASE("typing does not reach a provisional adjustment") {
    REQUIRE_GL();
    AdjustArea t("v 10");
    const Point press = t.at(2.5f);
    t.down(press);
    t.move({press.x + 2, press.y});
    t.root.text("x");
    t.root.composition("に", 3);
    for (const auto key : {SDLK_BACKSPACE, SDLK_DELETE, SDLK_RETURN, SDLK_TAB, SDLK_LEFT})
        t.root.key(static_cast<int>(key));
    t.root.key(SDLK_Z, kCtrl);
    t.root.key(SDLK_LSHIFT, kShift);
    CHECK(t.area->adjusting());
    CHECK(t.area->text() == "v 12");
    CHECK(t.area->selection() == Selection{2, 4});
    t.up({press.x + 2, press.y});
    CHECK(t.log == std::vector<std::string>{"undo v 10", "change v 12", "adjusted v 12"});
    t.root.text("x");  // and it is an editor again
    CHECK(t.area->text() == "v x");
}

TEST_CASE("an adjustment paints its replacement as the selected text, and nothing before") {
    REQUIRE_GL();
    const Theme dark = Theme::dark();
    const std::string source = "a \xE2\x80\xA6 10";
    auto picture = [&](const std::string& text, const std::function<void(AdjustArea&)>& setup) {
        AdjustArea t(text);
        t.root.focus(t.area);
        setup(t);
        t.root.frame(false);
        return t.root.readBack();
    };
    const gui::Image plain = picture(source, [](AdjustArea& t) {
        t.area->onAdjust = nullptr;
        t.area->invalidate();
    });
    CHECK(pixelDistance(plain, picture(source, [](AdjustArea&) {})) == 0);
    const gui::Image adjusting = picture("a 10 b", [](AdjustArea& t) {
        const Point press = t.at(2.5f);
        t.down(press);
        t.move({press.x + 90, press.y});
        CHECK(t.area->text() == "a 100 b");
    });
    const gui::Image selected = picture("a 100 b", [](AdjustArea& t) {
        t.area->setCaret(2);
        t.area->setCaret(5, true);
    });
    CHECK(pixelDistance(adjusting, selected) == 0);
}

TEST_CASE("a text area reveals a caret requested before its first layout") {
    REQUIRE_GL();
    std::string source;
    for (int i = 0; i < 50; ++i) source += "note(" + std::to_string(i) + ", 61, .5)\n";
    for (auto pos : {std::size_t{0}, source.size()}) {
        auto place = [pos](Root&, TextArea& area) { area.setCaret(pos); };
        const auto normal = paintArea(Theme::dark(), source, true, place);
        CHECK(pixelDistance(normal, paintArea(Theme::dark(), source, true, place, true)) == 0);
    }
}

TEST_CASE("the wheel scrolls a text area sideways no further than its longest line") {
    REQUIRE_GL();
    const Theme dark = Theme::dark();
    using Setup = std::function<void(Root&, TextArea&)>;
    const auto across = [](float notches) -> Setup {
        return [notches](Root& root, TextArea&) {
            PointerEvent e{PointerEvent::Type::Wheel, {100, 100}};
            e.wheelX = -notches;
            root.pointer(e);
        };
    };
    const gui::Image still = paintArea(dark, "one line\n", false, across(0));
    CHECK(pixelDistance(still, paintArea(dark, "one line\n", false, across(20))) == 0);
    const std::string wide = std::string(300, 'x') + "end\n";
    const gui::Image end = paintArea(dark, wide, false, across(200));
    CHECK(pixelDistance(end, paintArea(dark, wide, false, across(400))) == 0);
    CHECK(pixelDistance(end, paintArea(dark, wide, false, across(0))) > 0);
}

TEST_CASE("a read-only text area paints as an editor does, scrolls, and shows no composition") {
    REQUIRE_GL();
    const Theme dark = Theme::dark();
    std::string source;
    for (int i = 0; i < 40; ++i) source += "play(" + std::to_string(i) + ") -- note\n";
    using Setup = std::function<void(Root&, TextArea&)>;
    const Setup select = [](Root& root, TextArea& area) {
        root.focus(&area);
        area.setCaret(2);
        area.setCaret(30, true);
    };
    const Setup wheel = [&](Root& root, TextArea& area) {
        select(root, area);
        PointerEvent e{PointerEvent::Type::Wheel, {100, 100}};
        e.wheelY = -2;
        root.pointer(e);
        CHECK(area.selection() == std::pair<std::size_t, std::size_t>{2, 30});
    };
    const Setup end = [](Root& root, TextArea& area) {
        root.focus(&area);
        root.key(SDLK_END, kCtrl);
    };
    auto viewer = [](const Setup& setup) -> Setup {
        return [setup](Root& root, TextArea& area) {
            area.readOnly = true;
            setup(root, area);
        };
    };
    for (const bool lua : {false, true}) {
        CAPTURE(lua);
        const gui::Image still = paintArea(dark, source, lua, viewer(select));
        for (const Setup& setup : {select, wheel, end})
            CHECK(pixelDistance(paintArea(dark, source, lua, setup),
                                paintArea(dark, source, lua, viewer(setup))) == 0);
        CHECK(pixelDistance(still, paintArea(dark, source, lua, viewer(wheel))) > 0);
        CHECK(pixelDistance(still, paintArea(dark, source, lua, viewer(end))) > 0);
        const Setup compose = [&](Root& root, TextArea& area) {
            select(root, area);
            root.composition("にほ", 2);
        };
        CHECK(pixelDistance(still, paintArea(dark, source, lua, viewer(compose))) == 0);
    }
}

TEST_CASE("the pointer's shape is the cursor of the node under it, its parents or a drag") {
    if (!fixture().ok) return;
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    // A node whose right 10 units resize it, and which holds a drag.
    struct Edge : Node {
        using Node::Node;
        bool dragging = false;
        Cursor cursorAt(Point p) const override {
            return dragging || p.x >= bounds().right() - 10 ? Cursor::ResizeHorizontal
                                                            : Cursor::Arrow;
        }
        bool onPointer(const PointerEvent& e) override {
            if (e.type == PointerEvent::Type::Down) dragging = p(e) >= bounds().right() - 10;
            if (e.type == PointerEvent::Type::Up) dragging = false;
            return true;
        }
        static float p(const PointerEvent& e) { return e.pos.x; }
    };
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    content->layout.gap = 8;
    auto& edge = content->emplace<Edge>("edge");
    edge.interactive = true;
    edge.layout.dir = Layout::Dir::Column;
    edge.layout.width = SizeRule::fixed(100);
    auto& inner = edge.emplace<Box>("inner");  // a child with nothing to say
    inner.interactive = true;
    auto& field = content->emplace<TextField>("field", "text");
    field.layout.width = SizeRule::fixed(100);
    auto& plain = content->emplace<Box>("plain");
    plain.interactive = true;
    plain.layout.width = SizeRule::fixed(100);
    root.setContent(std::move(content));
    root.frame(false);
    auto move = [&](Point at) { root.pointer({PointerEvent::Type::Move, at}); };
    auto mid = [](const Node& n) {
        return Point{n.bounds().x + n.bounds().w / 2, n.bounds().y + n.bounds().h / 2};
    };
    CHECK(root.cursor() == Cursor::Arrow);
    move(mid(plain));
    CHECK(root.cursor() == Cursor::Arrow);
    move(mid(field));
    CHECK(root.cursor() == Cursor::Text);
    CHECK(fixture().window->cursor() == Cursor::Text);  // shown on the window
    // The child covers its parent and says nothing: the parent's edge shows.
    const Rect e = edge.bounds();
    REQUIRE(root.hovered() != &edge);
    move({e.x + 20, e.y + 10});
    CHECK(root.hovered() == &inner);
    CHECK(root.cursor() == Cursor::Arrow);
    move({e.right() - 3, e.y + 10});
    CHECK(root.cursor() == Cursor::ResizeHorizontal);
    // A drag keeps its holder's cursor wherever the pointer goes, and the
    // release gives the node under the pointer its say again.
    root.pointer({PointerEvent::Type::Down, {e.right() - 3, e.y + 10}, 1});
    move(mid(field));
    CHECK(root.cursor() == Cursor::ResizeHorizontal);
    root.pointer({PointerEvent::Type::Up, mid(field), 1});
    CHECK(root.cursor() == Cursor::Text);
    // A drag that carries a thing sets the pointer itself, at once and over
    // any node; given back, the node under the pointer has its say again.
    root.setDragCursor(Cursor::NotAllowed);
    CHECK(root.cursor() == Cursor::NotAllowed);
    CHECK(fixture().window->cursor() == Cursor::NotAllowed);
    move(mid(plain));
    CHECK(root.cursor() == Cursor::NotAllowed);
    root.setDragCursor(Cursor::Move);
    CHECK(root.cursor() == Cursor::Move);
    move(mid(field));
    CHECK(root.cursor() == Cursor::Move);
    root.setDragCursor(std::nullopt);
    CHECK(root.cursor() == Cursor::Text);
    // One left behind by an owner that went away ends with the next press.
    root.setDragCursor(Cursor::NotAllowed);
    root.pointer({PointerEvent::Type::Down, mid(plain), 1});
    CHECK_FALSE(root.dragCursor());
    CHECK(root.cursor() == Cursor::Arrow);
    root.pointer({PointerEvent::Type::Up, mid(plain), 1});
    move(mid(field));
    // A disabled node has no cursor of its own.
    field.enabled = false;
    move({mid(field).x + 1, mid(field).y});
    CHECK(root.cursor() == Cursor::Arrow);
}
// gui.md §2, Names: what the pointer rests on is called by its own name, or
// by the first of its parents that has one.
TEST_CASE("the root names the node under the pointer, or the first parent with a name") {
    if (!fixture().ok) return;
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    content->layout.gap = 8;
    auto& group = content->emplace<Box>("group");
    group.interactive = true;
    group.layout.dir = Layout::Dir::Column;
    group.layout.width = SizeRule::fixed(100);
    group.hint = {"Group", {}};
    auto& inner = group.emplace<Box>("inner");  // a child with no name of its own
    inner.interactive = true;
    auto& named = content->emplace<Button>("named", "M");
    named.layout.width = SizeRule::fixed(100);
    named.hint = {"Mute", "track.mute"};
    auto& plain = content->emplace<Box>("plain");
    plain.interactive = true;
    plain.layout.width = SizeRule::fixed(100);
    root.setContent(std::move(content));
    root.frame(false);
    auto move = [&](Point at) { root.pointer({PointerEvent::Type::Move, at}); };
    auto mid = [](const Node& n) {
        return Point{n.bounds().x + n.bounds().w / 2, n.bounds().y + n.bounds().h / 2};
    };
    CHECK(root.hint().empty());  // before any pointer event
    move(mid(named));
    CHECK(root.hint() == Hint{"Mute", "track.mute"});
    move(mid(inner));
    CHECK(root.hint() == Hint{"Group", {}});
    move(mid(plain));
    CHECK(root.hint().empty());
    // A pressed control keeps its name wherever the pointer is dragged.
    root.pointer({PointerEvent::Type::Down, mid(named), 1});
    move(mid(plain));
    CHECK(root.hint() == Hint{"Mute", "track.mute"});
    root.pointer({PointerEvent::Type::Up, mid(plain), 1});
    move(mid(plain));
    CHECK(root.hint().empty());
    // A drag that carries a thing over other nodes names none of them.
    move(mid(named));
    root.setDragCursor(Cursor::Move);
    CHECK(root.hint().empty());
    root.setDragCursor(std::nullopt);
    CHECK(root.hint() == Hint{"Mute", "track.mute"});
    // The arm and monitor buttons name themselves; the monitor says its mode.
    ArmButton arm("arm");
    CHECK(arm.hintAt({}).name == "Arm for recording");
    MonitorButton monitor("monitor");
    CHECK(monitor.hintAt({}).name == "Monitor the input: off");
    monitor.setMode(MonitorButton::Mode::Auto);
    CHECK(monitor.hintAt({}).name == "Monitor the input: auto");
}

TEST_CASE("mixer controls: fader taper and gestures, pan, meter hold and clip, toggle") {
    // The taper round-trips over its range; -inf at the bottom.
    for (double db = -60; db <= 12; db += 0.5)
        CHECK(faderDb(faderPosition(db)) == doctest::Approx(db).epsilon(1e-9));
    CHECK(faderPosition(kFaderSilenceDb) == 0.0);
    CHECK(faderDb(0.0) == kFaderSilenceDb);
    CHECK(faderPosition(0.0) > 0.6);
    CHECK(faderPosition(0.0) < 0.8);
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    content->layout.gap = 8;
    auto& fader = content->emplace<Fader>("fader");
    auto& meter = content->emplace<Meter>("meter");
    auto& col = content->emplace<Node>("col");
    col.layout.dir = Layout::Dir::Column;
    col.layout.width = SizeRule::fixed(120);
    auto& pan = col.emplace<PanControl>("pan");
    bool soloed = false;
    auto& solo = col.emplace<Toggle>("solo", "S", "meter-hot", [&](bool on) { soloed = on; });
    std::vector<std::pair<double, Gesture>> calls;
    fader.onChange = [&](double db, Gesture g) { calls.emplace_back(db, g); };
    root.setContent(std::move(content));
    root.frame(false);
    // A drag up: Begin, Moves, End; the value rises; model updates are ignored meanwhile.
    const Rect b = fader.bounds();
    const Point cap{b.x + b.w / 2,
                    b.bottom() - 8 - static_cast<float>(faderPosition(0)) * (b.h - 16)};
    root.pointer({PointerEvent::Type::Down, cap, 1});
    root.pointer({PointerEvent::Type::Move, {cap.x, cap.y - 20}, 1});
    fader.setValue(-30);  // the model echoing an older value mid-drag
    root.pointer({PointerEvent::Type::Move, {cap.x, cap.y - 40}, 1});
    root.pointer({PointerEvent::Type::Up, {cap.x, cap.y - 40}, 1});
    REQUIRE(calls.size() >= 3);
    CHECK(calls.front().second == Gesture::Begin);
    CHECK(calls.back().second == Gesture::End);
    CHECK(fader.value() > 0.5);
    // Double-click resets to unity.
    PointerEvent dbl{PointerEvent::Type::Down, cap, 1};
    dbl.clicks = 2;
    root.pointer(dbl);
    root.pointer({PointerEvent::Type::Up, cap, 1});
    CHECK(fader.value() == 0.0);
    CHECK(calls.back().second == Gesture::Set);
    // Pan: a drag right of the centre pans right.
    const Rect pb = pan.bounds();
    root.pointer({PointerEvent::Type::Down, {pb.x + pb.w / 2, pb.y + 8}, 1});
    root.pointer({PointerEvent::Type::Move, {pb.x + pb.w * 0.75f, pb.y + 8}, 1});
    root.pointer({PointerEvent::Type::Up, {pb.x + pb.w * 0.75f, pb.y + 8}, 1});
    CHECK(pan.value() > 30);
    CHECK(pan.valueText().back() == 'R');
    // Meter: a hot reading shows, clips latch until clicked.
    const float peak[2] = {1.2f, 0.5f}, rms[2] = {0.5f, 0.2f};
    meter.push(peak, rms);
    CHECK(meter.clipped());
    CHECK(meter.shownPeakDb(1) == doctest::Approx(20 * std::log10(0.5)).epsilon(0.01));
    // Its highest peak stays until a click or a reset, and is told in tenths.
    int told = 0;
    meter.onPeak = [&] { ++told; };
    CHECK(meter.maxPeakDb() == doctest::Approx(20 * std::log10(1.2)).epsilon(0.01));
    const float lower[2] = {0.25f, 0.25f};
    meter.push(lower, rms);
    CHECK(meter.maxPeakDb() == doctest::Approx(20 * std::log10(1.2)).epsilon(0.01));
    CHECK(told == 0);
    const float barely[2] = {1.2001f, 0.5f}, higher[2] = {1.5f, 0.5f};
    meter.push(barely, rms);
    CHECK(told == 0);  // under a tenth of a dB: nothing new to show
    meter.push(higher, rms);
    CHECK(told == 1);
    CHECK(Meter::position(-60) == doctest::Approx(0));
    CHECK(Meter::position(6) == doctest::Approx(1));
    CHECK(Meter::position(0) > Meter::position(-6));
    // A bar's colour belongs to the level: green low down, then yellow,
    // orange and, from just under 0 dB up, red; blended between them.
    {
        const Theme theme = Theme::dark();
        auto same = [](Color one, Color other) {
            return std::abs(one.r - other.r) + std::abs(one.g - other.g) +
                       std::abs(one.b - other.b) <
                   0.01f;
        };
        const Color green = theme.color("meter"), yellow = theme.color("meter-hot"),
                    red = theme.color("meter-clip");
        CHECK(same(Meter::colorAt(theme, -60), green));
        CHECK(same(Meter::colorAt(theme, -18), green));
        CHECK(same(Meter::colorAt(theme, -9), yellow));
        CHECK(same(Meter::colorAt(theme, -1), red));
        CHECK(same(Meter::colorAt(theme, 0), red));
        CHECK(same(Meter::colorAt(theme, 6), red));
        // Orange sits between yellow and red, and the steps between are blends.
        const Color orange = Meter::colorAt(theme, -4);
        CHECK(orange.g < yellow.g);
        CHECK(orange.g > red.g);
        const Color between = Meter::colorAt(theme, -13.5f);
        CHECK(between.r > green.r);
        CHECK(between.r < yellow.r);
        // It never goes back towards green on the way up.
        float last = Meter::colorAt(theme, -60).g;
        for (float db = -60; db <= 6; db += 0.5f) {
            const float g = Meter::colorAt(theme, db).g;
            CHECK(g <= last + 1e-4f);
            last = g;
        }
    }
    root.frame(false);
    CHECK(root.click("meter"));
    CHECK_FALSE(meter.clipped());
    CHECK(meter.maxPeakDb() == Meter::kNoPeak);
    CHECK(told == 2);
    meter.reset();  // nothing held: nothing to tell
    CHECK(told == 2);
    meter.onPeak = {};
    // Toggle.
    CHECK(root.click("solo"));
    CHECK(soloed);
    CHECK(solo.on());
}

TEST_CASE("a vertical meter draws its scale's levels as lines, on the well and on a bar") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Root root(*fixture().window, fixture().fonts, theme);
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    auto& meter = content->emplace<Meter>("meter");
    meter.layout.width = SizeRule::fixed(12);
    meter.layout.height = SizeRule::fixed(164);
    root.setContent(std::move(content));
    root.frame(false);
    REQUIRE(meter.bounds().h == 164);
    // A pixel's colour is the token's, within what blending and rounding give.
    auto shows = [&](const gui::Image& image, float x, float y, const char* token) {
        const float ratio = root.pixelRatio();
        const auto i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(image.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        const Color want = theme.color(token);
        return std::abs(image.rgba[i] - static_cast<int>(std::lround(want.r * 255))) +
                   std::abs(image.rgba[i + 1] - static_cast<int>(std::lround(want.g * 255))) +
                   std::abs(image.rgba[i + 2] - static_cast<int>(std::lround(want.b * 255))) <=
               6;
    };
    // Where the meter draws the line of `db`: the middle of its one-unit row,
    // in the left lane.
    auto row = [&](float db) {
        const Rect b = meter.bounds();
        return Point{b.x + 2, std::round(b.y + Meter::kClipLight +
                                         (1 - Meter::position(db)) * (b.h - Meter::kClipLight)) +
                                  0.5f};
    };
    const std::vector<float> marks{0, -12, -24, -36, -48};
    // Without a scale an idle meter is its well, but for the line at 0 dB.
    root.frame(false);
    const gui::Image bare = root.readBack();
    for (float db : marks)
        CHECK_MESSAGE(shows(bare, row(db).x, row(db).y, db == 0 ? "ink-faint" : "well"), db);
    // With one, each level is a line in the panel's colour, and the well
    // shows between the lines.
    meter.setMarks(marks);
    root.frame(false);
    const gui::Image scaled = root.readBack();
    for (float db : marks) {
        CHECK_MESSAGE(shows(scaled, row(db).x, row(db).y, db == 0 ? "ink-faint" : "panel"), db);
        CHECK_MESSAGE(shows(scaled, row(db).x, row(db).y + 4, "well"), db);
        CHECK_MESSAGE(shows(scaled, row(db).x, row(db).y - 4, "well"), db);
    }
    // A bar does not hide them: at -6 dB it covers the lines from -12 down,
    // which still show, and it shows between them.
    const float level[2] = {0.5f, 0.5f};
    meter.push(level, level);
    root.frame(false);
    const gui::Image lit = root.readBack();
    for (float db : marks) {
        if (db == 0) continue;
        CHECK_MESSAGE(shows(lit, row(db).x, row(db).y, "panel"), db);
        CHECK_FALSE_MESSAGE(shows(lit, row(db).x, row(db).y + 4, "panel"), db);
        CHECK_FALSE_MESSAGE(shows(lit, row(db).x, row(db).y + 4, "well"), db);
    }
}

TEST_CASE("a button too narrow for its text draws its narrow text, else the text") {
    REQUIRE_GL();
    // The button alone in a row, `width` wide; the frame read back.
    auto draw = [](float width, const char* text, const char* narrow) {
        Root root(*fixture().window, fixture().fonts, Theme::dark());
        auto content = std::make_unique<Node>("root");
        content->layout.dir = Layout::Dir::Row;
        content->layout.padding = Insets::all(16);
        auto& button = content->emplace<Button>("b", text);
        button.setNarrowText(narrow);
        button.layout.width = SizeRule::fixed(width);
        button.layout.height = SizeRule::fixed(14);
        root.setContent(std::move(content));
        root.frame(false);
        return root.readBack();
    };
    // Narrow: "2" in place of an elided "Group 2", as a button saying "2".
    CHECK(pixelDistance(draw(24, "Group 2", "2"), draw(24, "2", "")) == 0);
    CHECK(pixelDistance(draw(24, "Group 2", "2"), draw(24, "Group 2", "")) > 0);
    // Wide enough: the text, the narrow text unused.
    CHECK(pixelDistance(draw(120, "Group 2", "2"), draw(120, "Group 2", "")) == 0);
}

TEST_CASE("a disabled text field lies flat and its text is faint; it takes no click or text") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Root root(*fixture().window, fixture().fonts, theme);
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(16);
    content->layout.gap = 16;
    auto make = [&](const char* id) -> TextField& {
        auto& f = content->emplace<TextField>(id, "Bass line");
        f.layout.width = SizeRule::fixed(120);
        f.layout.height = SizeRule::fixed(22);
        return f;
    };
    TextField& live = make("live");
    TextField& off = make("off");
    off.enabled = false;
    root.setContent(std::move(content));
    root.frame(false);
    const gui::Image image = root.readBack();
    const float ratio = root.pixelRatio();
    // The light a field gives off: its red channel summed over its bounds,
    // one unit inside (the two share an outline colour).
    auto light = [&](const Node& node) {
        const Rect r = node.bounds().inset(1.5f);
        long sum = 0;
        for (float y = r.y; y < r.bottom(); y += 1 / ratio)
            for (float x = r.x; x < r.right(); x += 1 / ratio)
                sum += image.rgba[(static_cast<std::size_t>(y * ratio) *
                                       static_cast<std::size_t>(image.width) +
                                   static_cast<std::size_t>(x * ratio)) *
                                  4];
        return sum;
    };
    CHECK(light(off) < light(live));  // a darker face and fainter text
    CHECK_FALSE(root.click("off"));
    CHECK(root.focused() == nullptr);
    CHECK(root.click("live"));
    CHECK(root.focused() == &live);
    root.text("!");
    CHECK(off.text() == "Bass line");
}

TEST_CASE("colour is state: an off pill and a quiet button at rest are ink alone") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Root root(*fixture().window, fixture().fonts, theme);
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(16);
    content->layout.gap = 16;
    auto pill = [&](const char* id, bool on) -> Toggle& {
        auto& t = content->emplace<Toggle>(id, "S", "solo");
        t.cell = true;
        t.layout.width = SizeRule::fixed(24);
        t.layout.height = SizeRule::fixed(16);
        t.setOn(on);
        return t;
    };
    Toggle& off = pill("off", false);
    Toggle& on = pill("on", true);
    auto& quiet = content->emplace<Button>("quiet", "fx");
    quiet.quiet = true;
    auto& boxed = content->emplace<Button>("boxed", "fx");
    root.setContent(std::move(content));
    root.frame(false);
    const gui::Image image = root.readBack();
    const float ratio = root.pixelRatio();
    auto at = [&](float x, float y) {
        const auto i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(image.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        return std::array<int, 3>{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
    };
    // The share of a node's pixels that are plainly coloured: the theme's inks
    // and grounds are warm greys, their channels within 24 of each other.
    auto coloured = [&](const Node& node) {
        const Rect b = node.bounds();
        int n = 0, all = 0;
        for (float y = b.y; y < b.bottom(); y += 1 / ratio)
            for (float x = b.x; x < b.right(); x += 1 / ratio) {
                const auto p = at(x, y);
                ++all;
                if (std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) > 60) ++n;
            }
        return static_cast<double>(n) / all;
    };
    CHECK(coloured(off) == 0.0);  // neither its outline nor its letter
    CHECK(coloured(on) > 0.5);    // filled with the state's colour
    // A quiet button has no box at rest: its edge is the surface it lies on.
    const Rect q = quiet.bounds(), b = boxed.bounds();
    const auto surface = at(q.x - 4, q.y + q.h / 2);
    CHECK(at(q.x + 0.5f, q.y + q.h / 2) == surface);
    CHECK(at(b.x + 0.5f, b.y + b.h / 2) != surface);
    // Its text is quiet ink at rest and full ink with emphasis: more light.
    auto light = [&](const Node& node) {
        const Rect r = node.bounds();
        long sum = 0;
        for (float y = r.y; y < r.bottom(); y += 1 / ratio)
            for (float x = r.x; x < r.right(); x += 1 / ratio) sum += at(x, y)[0];
        return sum;
    };
    const long rest = light(quiet);
    CHECK_FALSE(quiet.emphasis());
    quiet.setEmphasis(true);
    root.frame(false);
    const gui::Image lit = root.readBack();
    long sum = 0;
    for (float y = q.y; y < q.bottom(); y += 1 / ratio)
        for (float x = q.x; x < q.right(); x += 1 / ratio)
            sum += lit.rgba[(static_cast<std::size_t>(y * ratio) *
                                 static_cast<std::size_t>(lit.width) +
                             static_cast<std::size_t>(x * ratio)) *
                            4];
    CHECK(sum > rest);
}

TEST_CASE("a split pan control: two bars, each its own value and home (ADR-0066)") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    auto& col = content->emplace<Node>("col");
    col.layout.dir = Layout::Dir::Column;
    col.layout.width = SizeRule::fixed(200);
    auto& pan = col.emplace<PanControl>("pan");
    std::vector<std::pair<double, Gesture>> first, second;
    pan.onChange = [&](double v, Gesture g) { first.emplace_back(v, g); };
    pan.onSecondChange = [&](double v, Gesture g) { second.emplace_back(v, g); };
    pan.setSplit(PanControl::Split::Dual);
    pan.setValue(-100);
    pan.setSecond(100);
    root.setContent(std::move(content));
    root.frame(false);
    const Rect b = pan.bounds();
    // A drag in the right half moves the second bar only.
    const Point right{b.x + b.w * 0.9f, b.y + 8};
    root.pointer({PointerEvent::Type::Down, right, 1});
    root.pointer({PointerEvent::Type::Move, {right.x - b.w * 0.2f, right.y}, 1});
    root.pointer({PointerEvent::Type::Up, {right.x - b.w * 0.2f, right.y}, 1});
    CHECK(first.empty());
    REQUIRE_FALSE(second.empty());
    CHECK(pan.second() < 100);
    CHECK(pan.part() == 1);
    CHECK(pan.value() == -100);
    // A double-click in the left half sends dual's left input home: hard left.
    pan.setValue(20);
    PointerEvent dbl{PointerEvent::Type::Down, {b.x + b.w * 0.1f, b.y + 8}, 1};
    dbl.clicks = 2;
    root.pointer(dbl);
    root.pointer({PointerEvent::Type::Up, {b.x + b.w * 0.1f, b.y + 8}, 1});
    REQUIRE_FALSE(first.empty());
    CHECK(first.back().first == -100);
    CHECK(first.back().second == Gesture::Set);
    // Width: the second bar's home is 100%, and the text names both.
    pan.setSplit(PanControl::Split::Width);
    pan.setValue(0);
    pan.setSecond(40);
    CHECK(pan.valueText() == "C, width 40%");
    PointerEvent home{PointerEvent::Type::Down, right, 1};
    home.clicks = 2;
    root.pointer(home);
    root.pointer({PointerEvent::Type::Up, right, 1});
    CHECK(pan.second() == 100);
    // Keys move the chosen bar: down picks the second, up the first.
    root.focus(&pan);
    root.key(SDLK_DOWN);
    root.key(SDLK_LEFT);
    CHECK(pan.second() == 95);
    root.key(SDLK_UP);
    root.key(SDLK_RIGHT);
    CHECK(pan.value() == 5);
    // Unsplit, it is one bar again.
    pan.setSplit(PanControl::Split::None);
    pan.setValue(-30);
    CHECK(pan.valueText() == "30L");
}

TEST_CASE("the normalized slider: relative drags, a default, keys") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    content->layout.width = SizeRule::fixed(400);
    auto& slider = content->emplace<Slider>("slider");
    slider.layout.width = SizeRule::fixed(300);
    std::vector<std::pair<double, Gesture>> calls;
    slider.onChange = [&](double v, Gesture g) { calls.emplace_back(v, g); };
    root.setContent(std::move(content));
    root.frame(false);
    const Rect b = slider.bounds();
    // A press never jumps the value; it opens the gesture instead.
    slider.setValue(0.6);
    slider.setDefault(0.25);
    root.pointer({PointerEvent::Type::Down, {b.x + 20, b.y + 8}, 1});
    CHECK(slider.value() == doctest::Approx(0.6));
    CHECK(calls.back().second == Gesture::Begin);
    // The drag is relative to the press: +half the travel.
    root.pointer({PointerEvent::Type::Move, {b.x + 20 + 150, b.y + 8}, 1});
    CHECK(calls.back().second == Gesture::Move);
    CHECK(slider.value() > 0.8);
    const double mid = slider.value();
    slider.setValue(0.9);  // the model echoing an older value mid-drag is ignored
    root.pointer({PointerEvent::Type::Move, {b.x + 20 + 150, b.y + 8}, 1});
    CHECK(slider.value() == doctest::Approx(mid).epsilon(1e-9));
    root.pointer({PointerEvent::Type::Up, {b.x + 20 + 150, b.y + 8}, 1});
    CHECK(calls.back().second == Gesture::End);
    // A double click returns to the caller's default.
    PointerEvent dbl{PointerEvent::Type::Down, {b.x + 40, b.y + 8}, 1};
    dbl.clicks = 2;
    root.pointer(dbl);
    root.pointer({PointerEvent::Type::Up, {b.x + 40, b.y + 8}, 1});
    CHECK(slider.value() == doctest::Approx(0.25));
    CHECK(calls.back().second == Gesture::Set);
    // Keys and the wheel are one-shot Sets; Home/End snap to the ends.
    calls.clear();
    root.focus(&slider);
    root.key(SDLK_HOME);
    CHECK(slider.value() == 0.0);
    root.key(SDLK_END);
    CHECK(slider.value() == 1.0);
    root.key(SDLK_LEFT);
    CHECK(slider.value() == doctest::Approx(0.99));
    CHECK(calls.back().second == Gesture::Set);
    CHECK_FALSE(slider.valueText().empty());
}

TEST_CASE("the wheel takes a fader down to silence and back") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& fader = content->emplace<Fader>("fader");
    root.setContent(std::move(content));
    root.frame(false);
    PointerEvent wheel{PointerEvent::Type::Wheel, {fader.bounds().x + 5, fader.bounds().y + 5}};
    const auto turn = [&](float y) {
        wheel.wheelY = y;
        root.pointer(wheel);
        return fader.value();
    };
    fader.setValue(-59.8);
    CHECK(turn(-1) == kFaderSilenceDb);
    CHECK(fader.valueText() == "-inf dB");
    CHECK(turn(-1) == kFaderSilenceDb);
    CHECK(turn(1) > kFaderSilenceDb);
}

TEST_CASE("another button cancels the press in hand, and does nothing else") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    struct Probe : Button {
        using Button::Button;
        using Button::pressed;
    };
    struct Log : Node {
        using Node::Node;
        bool onPointer(const PointerEvent& e) override {
            events.push_back({e.type, e.button});
            return true;
        }
        std::vector<std::pair<PointerEvent::Type, int>> events;
    };
    int clicks = 0;
    auto& button = content->emplace<Probe>("button", "Go", [&] { ++clicks; });
    auto& log = content->emplace<Log>("log");
    log.interactive = true;
    log.layout.width = log.layout.height = SizeRule::fixed(40);
    root.setContent(std::move(content));
    root.frame(false);
    using T = PointerEvent::Type;
    const auto centre = [](const Node& n) {
        return Point{n.bounds().x + n.bounds().w / 2, n.bounds().y + n.bounds().h / 2};
    };
    const Point at = centre(button), in = centre(log);
    root.pointer({T::Down, at, 1});
    REQUIRE(button.pressed());
    root.pointer({T::Down, at, 3});
    CHECK_FALSE(button.pressed());
    root.pointer({T::Up, at, 3});
    root.pointer({T::Up, at, 1});
    CHECK(clicks == 0);
    root.click("button");
    CHECK(clicks == 1);
    root.pointer({T::Down, in, 1});
    root.capture(&log);
    root.pointer({T::Down, in, 3});
    root.pointer({T::Up, in, 3});
    CHECK(log.events == std::vector<std::pair<T, int>>{{T::Down, 1}, {T::Cancel, 1}});
    log.events.clear();
    // The same button again: its release was lost, and this is a new press.
    root.pointer({T::Down, in, 1});
    root.capture(&log);
    root.pointer({T::Down, in, 1});
    CHECK(log.events == std::vector<std::pair<T, int>>{{T::Down, 1}, {T::Cancel, 1}, {T::Down, 1}});
}

TEST_CASE("the round knob: vertical relative drag, fine adjustment, readback and reset") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    auto& knob = content->emplace<Knob>("knob");
    std::vector<std::pair<double, Gesture>> calls;
    knob.onChange = [&](double v, Gesture g) { calls.emplace_back(v, g); };
    root.setContent(std::move(content));
    root.frame(false);
    const Rect b = knob.bounds();
    const Point p{b.x + b.w / 2, b.y + b.h / 2};
    root.pointer({PointerEvent::Type::Down, p, 1});
    CHECK(knob.value() == 0.5);
    CHECK(calls.back().second == Gesture::Begin);
    root.pointer({PointerEvent::Type::Move, {p.x + 100, p.y - 30}, 1});
    CHECK(knob.value() == doctest::Approx(0.7));
    CHECK(calls.back().second == Gesture::Move);
    knob.setValue(0.1);
    CHECK(knob.value() == doctest::Approx(0.7));
    root.pointer({PointerEvent::Type::Up, p, 1});
    CHECK(calls.back().second == Gesture::End);
    knob.setValue(0.5);
    root.pointer({PointerEvent::Type::Down, p, 1});
    root.pointer({PointerEvent::Type::Move, {p.x, p.y - 30}, 1, 1, kShift});
    CHECK(knob.value() == doctest::Approx(0.52));
    root.pointer({PointerEvent::Type::Cancel, p, 1});
    CHECK_FALSE(knob.dragging());
    CHECK(calls.back().second == Gesture::End);
    root.pointer({PointerEvent::Type::Down, p, 1, 2});
    root.pointer({PointerEvent::Type::Up, p, 1});
    CHECK(knob.value() == 0.5);
    CHECK(calls.back().second == Gesture::Set);
    const auto beforeReset = calls.size();
    root.pointer({PointerEvent::Type::Down, p, 1, 2});
    root.pointer({PointerEvent::Type::Up, p, 1});
    CHECK(calls.size() == beforeReset + 1);
    CHECK(calls.back().second == Gesture::Set);
    root.focus(&knob);
    root.key(SDLK_UP);
    CHECK(knob.value() > 0.5);
    root.frame(false);
}

TEST_CASE("a plugin editor switching GL contexts behind SDL's back cannot break the next frame") {
    REQUIRE_GL();
    Fixture& f = fixture();
    Root root(*f.window, f.fonts, Theme::dark());
    auto content = std::make_unique<Node>("content");
    content->layout.dir = Layout::Dir::Row;  // the box fills the window
    Box& box = content->emplace<Box>("box");
    root.setContent(std::move(content));
    root.frame(false);
    REQUIRE(box.paints > 0);
    // What a Pugl editor's timer does on the UI thread: leave GL with another
    // context (here: none) without telling SDL, which then believes ours is
    // still current.
    using MakeCurrent = unsigned (*)(void*, void*, void*, void*);
    auto makeCurrent = reinterpret_cast<MakeCurrent>(SDL_EGL_GetProcAddress("eglMakeCurrent"));
    void* display = SDL_EGL_GetCurrentDisplay();
    if (!makeCurrent || !display) {
        MESSAGE("skipped: the offscreen driver does not use EGL here");
        return;
    }
    REQUIRE(makeCurrent(display, nullptr, nullptr, nullptr));
    const int painted = box.paints;
    f.window->setSize(360, 230);  // a new size needs a new framebuffer
    root.frame(false);
    CHECK(box.paints > painted);
    const gui::Image image = root.readBack();
    CHECK(image.width >= 360);
    // Resized offscreen EGL surfaces may still have their original drawable
    // size. A non-presented frame captures the whole new root, including the
    // newly exposed corner and the top edge, rather than reading past it.
    REQUIRE(image.rgba.size() >= 4);
    CHECK(image.rgba[0] > 0);
    CHECK(image.rgba[image.rgba.size() - 4] > 0);
    f.window->setSize(320, 200);
    root.frame(false);
}

TEST_CASE("a paint callback that leaves GL with another context cannot blank the frame") {
    REQUIRE_GL();
    using MakeCurrent = unsigned (*)(void*, void*, void*, void*);
    auto makeCurrent = reinterpret_cast<MakeCurrent>(SDL_EGL_GetProcAddress("eglMakeCurrent"));
    void* display = SDL_EGL_GetCurrentDisplay();
    if (!makeCurrent || !display) {
        MESSAGE("skipped: the offscreen driver does not use EGL here");
        return;
    }
    // What a toolbar toggle's paint once reached through the engine's service:
    // a Pugl editor's timer drawing, which leaves no context current without
    // telling SDL. Here: after painting itself, mid-frame.
    struct Leaver : Box {
        using Box::Box;
        std::function<void()> leave;
        void paint(Canvas& c) override {
            Box::paint(c);
            if (leave) leave();
        }
    };
    struct GlLayer : Box {  // a GL layer (a lane's waveforms) flushes NanoVG first
        explicit GlLayer(std::string id) : Box(std::move(id), "panel") { drawsGl = true; }
    };
    Fixture& f = fixture();
    Root root(*f.window, f.fonts, Theme::dark());
    auto content = std::make_unique<Node>("content");
    content->layout.dir = Layout::Dir::Row;
    auto& left = content->emplace<Box>("left");
    auto& right = content->emplace<Node>("right");
    right.layout.dir = Layout::Dir::Column;
    right.layout.width = SizeRule::fraction();
    auto& leaver = right.emplace<Leaver>("leaver", "meter-hot");
    leaver.layout.height = SizeRule::fraction();
    auto& layer = right.emplace<GlLayer>("layer");
    layer.layout.height = SizeRule::fraction();
    root.setContent(std::move(content));
    auto pop = std::make_unique<Leaver>("pop", "accent");
    pop->layout.width = SizeRule::fixed(60);
    pop->layout.height = SizeRule::fixed(30);
    Leaver& popup = static_cast<Leaver&>(root.openPopup(std::move(pop), {10, 10, 20, 20}));
    // A frame with the leaver in `color`, after one in the other colour, so
    // a frame that lands nowhere shows (the snapshot would keep the last).
    const auto leave = [&] { REQUIRE(makeCurrent(display, nullptr, nullptr, nullptr)); };
    auto paintAs = [&](const char* color, bool inContent, bool inOverlay, bool all) {
        leaver.leave = nullptr;
        popup.leave = nullptr;
        leaver.color = std::string(color) == "accent" ? "meter-hot" : "accent";
        leaver.invalidate();
        root.frame(false);
        leaver.color = color;
        if (inContent) leaver.leave = leave;
        if (inOverlay) popup.leave = leave;
        if (all) root.damageAll();
        leaver.invalidate();
        layer.invalidate();  // its GL layer flushes what the leaver painted
        root.frame(false);
        return root.readBack();
    };
    const gui::Image expected = paintAs("accent", false, false, false);
    CHECK(pixelDistance(paintAs("meter-hot", false, false, false), expected) > 0);
    // Leaving in the content (before a GL layer's flush and the cache's),
    // in the overlay, in both, and with the whole window damaged: the frame
    // lands, the cleared damage included, and the cache keeps the rest.
    const int leftPaints = left.paints;
    CHECK(pixelDistance(paintAs("accent", true, false, false), expected) == 0);
    CHECK(left.paints == leftPaints);  // undamaged: kept from the cache
    CHECK(pixelDistance(paintAs("accent", false, true, false), expected) == 0);
    CHECK(pixelDistance(paintAs("accent", true, true, false), expected) == 0);
    CHECK(pixelDistance(paintAs("accent", true, true, true), expected) == 0);
    CHECK(left.paints > leftPaints);
    leaver.leave = nullptr;
    popup.leave = nullptr;
    root.closePopups();
    root.frame(false);
}

TEST_CASE("widget callbacks survive removing their own node") {
    auto token = std::make_shared<int>(42);
    std::weak_ptr<int> weak = token;
    bool kept = false;
    SUBCASE("button key") {
        auto button = std::make_unique<Button>("self", "B");
        button->onClick = [&, held = token] {
            button.reset();
            kept = !weak.expired();
        };
        token.reset();
        CHECK(button->onKey({SDLK_RETURN}));
    }
    SUBCASE("toggle") {
        auto toggle = std::make_unique<Toggle>("self", "T", "accent");
        toggle->onToggle = [&, held = token](bool) {
            toggle.reset();
            kept = !weak.expired();
        };
        token.reset();
        CHECK(toggle->onKey({SDLK_RETURN}));
    }
    SUBCASE("slider") {
        auto slider = std::make_unique<Slider>("self");
        slider->onChange = [&, held = token](double, Gesture) {
            slider.reset();
            kept = !weak.expired();
        };
        token.reset();
        CHECK(slider->onKey({SDLK_END}));
    }
    SUBCASE("list activation") {
        auto list = std::make_unique<List>("self");
        list->setCount(1);
        list->select(0);
        list->onActivate = [&, held = token](std::size_t) {
            list.reset();
            kept = !weak.expired();
        };
        token.reset();
        CHECK(list->onKey({SDLK_RETURN}));
    }
    SUBCASE("scroll bar") {
        auto bar = std::make_unique<ScrollBar>("self", ScrollBar::Axis::Vertical);
        bar->setRange(100, 20);
        bar->onScroll = [&, held = token](float) {
            bar.reset();
            kept = !weak.expired();
        };
        token.reset();
        CHECK(bar->onPointer({PointerEvent::Type::Down, {1, 1}, 1}));
    }
    SUBCASE("text field submit keeps its text") {
        const std::string expected(200, 'x');
        auto field = std::make_unique<TextField>("self", expected);
        field->onSubmit = [&, held = token](const std::string& text) {
            field.reset();
            kept = !weak.expired();
            CHECK(text == expected);
        };
        token.reset();
        CHECK(field->onKey({SDLK_RETURN}));
    }
    SUBCASE("text field forwarded key") {
        auto field = std::make_unique<TextField>("self");
        field->onOtherKey = [&, held = token](const KeyEvent&) {
            field.reset();
            kept = !weak.expired();
            return true;
        };
        token.reset();
        CHECK(field->onKey({SDLK_DOWN}));
    }
    SUBCASE("text area submit keeps its text") {
        const std::string expected(200, 'x');
        auto area = std::make_unique<TextArea>("self", expected);
        area->onSubmit = [&, held = token](const std::string& text) {
            area.reset();
            kept = !weak.expired();
            CHECK(text == expected);
        };
        token.reset();
        CHECK(area->onKey({SDLK_RETURN, kCtrl}));
    }
    SUBCASE("text area adjustment") {
        auto area = std::make_unique<TextArea>("self", "10");
        area->lineNumbers = false;
        {
            REQUIRE_GL();
            const Theme theme = Theme::dark();
            Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
            area->arrange(canvas, {0, 0, 100, 100});
        }
        area->onAdjust = [](std::string_view, std::size_t) {
            return std::optional(
                TextArea::Adjustment{0, 2, [](float, unsigned) { return std::string("11"); }});
        };
        SUBCASE("owner closes the editor at the undo point") {
            area->onUndoPoint = [&, held = token] {
                area.reset();
                kept = !weak.expired();
            };
        }
        SUBCASE("owner closes the editor at the change") {
            area->onChange = [&, held = token](const std::string& text) {
                area.reset();
                kept = !weak.expired();
                CHECK(text == "11");
            };
        }
        token.reset();
        CHECK(area->onPointer({PointerEvent::Type::Down, {8, 8}, 1, 1, kCtrl}));
        CHECK(area->onPointer({PointerEvent::Type::Move, {9, 8}, 0, 1, kCtrl}));
        CHECK(area->onPointer({PointerEvent::Type::Up, {9, 8}, 1, 1, kCtrl}));
    }
    CHECK(kept);
    CHECK(weak.expired());
}

TEST_CASE("collapsed fader and slider tracks keep finite drag values") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
    Fader fader("small");
    Slider slider("small");
    for (Node* node : {static_cast<Node*>(&fader), static_cast<Node*>(&slider)}) {
        node->arrange(canvas, {0, 0, 0, 0});
        CHECK(node->onPointer({PointerEvent::Type::Down, {0, 0}, 1}));
        CHECK(node->onPointer({PointerEvent::Type::Move, {0, 0}, 1}));
        CHECK(node->onPointer({PointerEvent::Type::Up, {0, 0}, 1}));
    }
    CHECK(std::isfinite(fader.value()));
    CHECK(std::isfinite(slider.value()));
}

TEST_CASE("text ellipsis removes whole UTF-8 characters") {
    REQUIRE_GL();
    struct Text : Node {
        std::string text;
        float width = 0;
        Text() : Node("text") {}
        void paint(Canvas& c) override {
            c.text({0, 0, width, 30}, text, Font::Ui, 14, c.theme().color("ink"));
        }
    };
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto node = std::make_unique<Text>();
    Text* text = node.get();
    const Theme theme = Theme::dark();
    Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
    text->width = canvas.textWidth("é…", Font::Ui, 14) + 0.25f;
    text->text = "é…";
    root.setContent(std::move(node));
    root.frame(false);
    const auto expected = root.readBack();
    text->text = "éééééé";
    text->invalidate();
    root.frame(false);
    CHECK(pixelDistance(expected, root.readBack()) == 0);
}

TEST_CASE("canvas: a character the mono face lacks is drawn from the UI face") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
    auto width = [&](std::string_view text, Font font) {
        return static_cast<double>(canvas.textWidth(text, font, 14));
    };
    // The mono subset has no ellipsis; a shortened value still shows one.
    const std::string ellipsis = "\xE2\x80\xA6";
    const double cell = width("0", Font::Mono);
    CHECK(width("m", Font::Mono) == doctest::Approx(cell));  // it is mono
    CHECK(width(ellipsis, Font::Mono) == doctest::Approx(width(ellipsis, Font::Ui)));
    CHECK(width(ellipsis, Font::MonoBold) == doctest::Approx(width(ellipsis, Font::UiBold)));
    CHECK(width(ellipsis, Font::Mono) != doctest::Approx(cell));
    // What the face has is still its own.
    CHECK(width("i", Font::Mono) != doctest::Approx(width("i", Font::Ui)));
}

TEST_CASE("unchanged button text and scrollbar ranges leave the content cache intact") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("unchanged-controls");
    content->layout.dir = Layout::Dir::Row;
    auto& button = content->emplace<Button>("button", "read");
    auto& bar = content->emplace<ScrollBar>("bar", ScrollBar::Axis::Vertical);
    bar.layout.width = SizeRule::fixed(ScrollBar::kThickness);
    bar.layout.height = SizeRule::fraction();
    bar.setRange(500, 100);
    bar.setValue(20);
    root.setContent(std::move(content));
    root.frame(false);
    const auto repaints = root.stats().repaints;
    button.setText("read");
    bar.setRange(500, 100);
    CHECK_FALSE(root.wantsFrame());
    root.frame(false);
    CHECK(root.stats().repaints == repaints);
    button.setText("write");
    CHECK(root.wantsFrame());
    root.frame(false);
    bar.setRange(10, 100);  // changed range also clamps its value
    CHECK(bar.value() == 0);
    CHECK(root.wantsFrame());
}

TEST_CASE("a responsive panel releases a hidden control after layout, including mid-click") {
    REQUIRE_GL();
    auto& f = fixture();
    Root root(*f.window, f.fonts, Theme::builtIn(Design::Ochre));
    auto content = std::make_unique<Node>("content");
    content->layout.dir = Layout::Dir::Row;
    auto& bar = content->emplace<PanelBar>("tools");
    bar.layout.width = SizeRule::fixed(305);
    int clicks = 0;
    auto& tool = bar.emplace<Button>("quick", "Quick", [&] { ++clicks; });
    bar.showFrom(tool, 250);
    root.setContent(std::move(content));
    root.frame(false);
    const Point hit{tool.bounds().x + 5, tool.bounds().y + 5};
    root.pointer({PointerEvent::Type::Move, hit});
    root.pointer({PointerEvent::Type::Down, hit, 1});
    REQUIRE(root.focused() == &tool);
    REQUIRE(root.hovered() == &tool);
    bar.layout.width = SizeRule::fixed(193);
    bar.relayout();
    root.frame(false);
    CHECK_FALSE(tool.visibleInTree());
    CHECK(root.focused() == nullptr);
    CHECK(root.hovered() == nullptr);
    // Even if the pointer is back over the same button before release.
    bar.layout.width = SizeRule::fixed(305);
    bar.relayout();
    root.frame(false);
    root.pointer({PointerEvent::Type::Up, hit, 1});
    CHECK(clicks == 0);
    CHECK(root.click("quick"));
    CHECK(clicks == 1);
}

TEST_CASE("audit3: subtree release cancels capture without clicking and preserves outside focus") {
    REQUIRE_GL();
    auto& f = fixture();
    Root root(*f.window, f.fonts, Theme::dark());
    auto content = std::make_unique<Node>("content");
    content->layout.dir = Layout::Dir::Column;
    auto& dock = content->emplace<Node>("dock");
    dock.layout.dir = Layout::Dir::Column;
    int clicks = 0, ends = 0;
    auto& button = dock.emplace<Button>("button", "Button", [&] { ++clicks; });
    auto& fader = dock.emplace<Fader>("fader");
    fader.onChange = [&](double, Gesture g) {
        if (g == Gesture::End) ++ends;
    };
    auto& outside = content->emplace<TextField>("outside", "");
    root.setContent(std::move(content));
    root.frame(false);
    auto centre = [](const Node& n) {
        return Point{n.bounds().x + n.bounds().w / 2, n.bounds().y + n.bounds().h / 2};
    };
    const auto b = centre(button);
    root.pointer({PointerEvent::Type::Move, b});
    CHECK(root.hovered() == &button);
    root.pointer({PointerEvent::Type::Down, b, 1});
    root.focus(&outside);
    dock.visible = false;
    root.releaseWithin(&dock);
    CHECK(root.hovered() == nullptr);
    CHECK(root.focused() == &outside);
    root.pointer({PointerEvent::Type::Up, b, 1});
    CHECK(clicks == 0);
    dock.visible = true;
    root.frame(false);
    auto p = centre(fader);
    root.pointer({PointerEvent::Type::Down, p, 1});
    REQUIRE(fader.dragging());
    fader.enabled = false;
    root.releaseWithin(&dock);
    CHECK_FALSE(fader.dragging());
    CHECK(ends == 1);
    CHECK(root.focused() == nullptr);
    root.releaseWithin(&dock);
    CHECK(ends == 1);
}
TEST_CASE("audit3: popup restoration refuses hidden or disabled prior focus") {
    REQUIRE_GL();
    auto& f = fixture();
    Root root(*f.window, f.fonts, Theme::dark());
    auto content = std::make_unique<Node>("content");
    auto& field = content->emplace<TextField>("field", "");
    root.setContent(std::move(content));
    root.frame(false);
    for (int mode = 0; mode < 4; ++mode) {
        field.visible = true;
        field.enabled = true;
        root.content()->enabled = true;
        root.focus(&field);
        root.openPopup(std::make_unique<TextField>("popup.field", ""), {});
        if (mode == 0)
            field.visible = false;
        else if (mode == 1)
            field.enabled = false;
        if (mode == 3) root.content()->enabled = false;
        root.closePopup();
        CHECK(root.focused() == (mode == 2 ? &field : nullptr));
    }
}

TEST_CASE("audit3: popup close cannot restore focus into a hidden dock") {
    REQUIRE_GL();
    auto& f = fixture();
    Root root(*f.window, f.fonts, Theme::dark());
    auto content = std::make_unique<Node>("window");
    auto& dock = content->emplace<Node>("dock");
    auto& field = dock.emplace<TextField>("dock.field");
    root.setContent(std::move(content));
    root.frame(false);
    root.focus(&field);
    root.openPopup(std::make_unique<Node>("popup"), {}, Placement::Center);
    dock.visible = false;
    root.releaseWithin(&dock);
    root.closePopup();
    CHECK(root.focused() == nullptr);
}

TEST_CASE("track colour literals are strictly validated") {
    for (const auto* colour : {"#-00001", "#+00001", "# 00001", "#12345g"})
        CHECK_FALSE(ui::Theme::dark().trackColor(colour));
    CHECK(parseColor("#aBcD12") == Color::hex(0xabcd12));
    CHECK_FALSE(parseColor("#1234567"));
    CHECK_FALSE(parseColor("#12345"));
}

TEST_CASE("SDL primary-modifier keys map to the portable shortcut bits") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    unsigned mods = 0;
    root.onUnhandledKey = [&](const KeyEvent& key) {
        mods = key.mods;
        return true;
    };
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.key = SDLK_S;
    event.key.mod = SDL_KMOD_GUI;
    root.handle(event);
#if defined(__APPLE__)
    CHECK(mods == kCtrl);
#else
    CHECK(mods == kSuper);
#endif
    event.key.mod = SDL_KMOD_CTRL;
    root.handle(event);
#if defined(__APPLE__)
    CHECK(mods == kSuper);
#else
    CHECK(mods == kCtrl);
#endif
}

TEST_CASE("instructional shortcuts show the platform primary modifier") {
#if defined(__APPLE__)
    CHECK(shortcutLabel("Ctrl+Shift+S / Ctrl+click") == "Cmd+Shift+S / Cmd+click");
#else
    CHECK(shortcutLabel("Ctrl+Shift+S / Ctrl+click") == "Ctrl+Shift+S / Ctrl+click");
#endif
}

TEST_CASE("form controls: dropdown, editable dropdown, checkbox, fold section, checklist") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& format = content->emplace<Dropdown>(
        "format", std::vector<Choice>{{"wav", "WAV"}, {"flac", "FLAC"}, {"mp3", "MP3", false}},
        "wav");
    auto& rate = content->emplace<EditableDropdown>(
        "rate", std::vector<Choice>{{"44100", "44100"}, {"48000", "48000"}}, "", "Project");
    auto& box = content->emplace<Checkbox>("box", "Only turn down");
    auto& fold = content->emplace<FoldSection>("fold", "Loudness");
    fold.body().emplace<Label>("fold.inner", "inside");
    auto& list = content->emplace<Checklist>("list");
    root.setContent(std::move(content));
    std::vector<std::string> changes;
    format.onChange = [&](const std::string& v) { changes.push_back(v); };
    rate.onChange = [&](const std::string& v) { changes.push_back("rate " + v); };
    bool toggled = false;
    box.onToggle = [&](bool on) { toggled = on; };
    std::vector<std::string> checked;
    list.onChange = [&](const std::vector<std::string>& c) { checked = c; };
    list.setItems({{"tr_1", "Drums"}, {"tr_2", "Bass"}}, {"tr_2"});
    root.frame(false);
    // The dropdown opens a menu with the current choice checked; a pick calls back.
    CHECK(format.valueText() == "WAV");
    root.click("format");
    root.frame(false);
    Node* menu = root.find("format.menu");
    REQUIRE(menu);
    auto items = menuItems(*menu);
    REQUIRE(items.size() == 3);
    CHECK(items[0].checked);
    CHECK_FALSE(items[2].enabled);
    items[1].run();
    CHECK(changes == std::vector<std::string>{"flac"});
    CHECK(format.value() == "flac");
    root.closePopups();
    format.setValue("wav");  // from the owner: no callback
    CHECK(changes.size() == 1);
    // The editable dropdown: typed text is free; a suggestion fills it.
    CHECK(rate.field().placeholder() == "Project");
    rate.setPlaceholder("Project (48000)");
    CHECK(rate.field().placeholder() == "Project (48000)");
    root.click("rate.pick");
    root.frame(false);
    REQUIRE(root.find("rate.menu"));
    menuItems(*root.find("rate.menu"))[0].run();
    CHECK(rate.text() == "44100");
    CHECK(changes.back() == "rate 44100");
    root.closePopups();
    // The checkbox toggles on a click, not from the owner.
    root.click("box");
    CHECK(toggled);
    CHECK(box.checked());
    box.setChecked(false);
    CHECK(toggled);
    // The fold section hides its body and shows its summary.
    CHECK_FALSE(fold.isOpen());
    CHECK_FALSE(fold.body().visible);
    fold.setSummary("-14 LUFS");
    root.click("fold.toggle");
    CHECK(fold.isOpen());
    CHECK(fold.body().visible);
    // The checklist: All / None and single boxes report the checked values.
    CHECK(list.valueText() == "tr_2");
    root.frame(false);
    root.click("list.all");
    CHECK(checked == std::vector<std::string>{"tr_1", "tr_2"});
    root.click("list.none");
    CHECK(checked.empty());
    root.frame(false);
    root.click("list.item.0");
    CHECK(checked == std::vector<std::string>{"tr_1"});
}

TEST_CASE("a control's drag reaches its callback once per frame, the latest position first") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    auto& fader = content->emplace<Fader>("fader");
    int plainMoves = 0;
    struct Probe : Node {
        int* moves;
        Probe(int* m) : Node("probe"), moves(m) { interactive = true; }
        bool onPointer(const PointerEvent& e) override {
            if (e.type == PointerEvent::Type::Down) {
                if (Root* r = root()) r->capture(this);
                return true;
            }
            if (e.type == PointerEvent::Type::Move) ++*moves;
            return true;
        }
    };
    auto& probe = content->emplace<Probe>(&plainMoves);
    probe.layout.width = SizeRule::fixed(100);
    probe.layout.height = SizeRule::fixed(40);
    std::vector<std::pair<double, Gesture>> calls;
    fader.onChange = [&](double db, Gesture g) { calls.emplace_back(db, g); };
    root.setContent(std::move(content));
    root.frame(false);
    const float scale = fixture().window->inputScale();
    auto sdl = [&](SDL_EventType type, Point p) {
        SDL_Event e{};
        e.type = type;
        if (type == SDL_EVENT_MOUSE_MOTION) {
            e.motion.x = p.x * scale;
            e.motion.y = p.y * scale;
        } else {
            e.button.button = SDL_BUTTON_LEFT;
            e.button.clicks = 1;
            e.button.x = p.x * scale;
            e.button.y = p.y * scale;
        }
        root.handle(e);
    };
    const Rect b = fader.bounds();
    const Point cap{b.x + b.w / 2,
                    b.bottom() - 8 - static_cast<float>(faderPosition(0)) * (b.h - 16)};
    sdl(SDL_EVENT_MOUSE_BUTTON_DOWN, cap);
    REQUIRE(calls.size() == 1);
    CHECK(calls.back().second == Gesture::Begin);
    for (float dy : {10.f, 20.f, 30.f}) sdl(SDL_EVENT_MOUSE_MOTION, {cap.x, cap.y - dy});
    CHECK(calls.size() == 1);  // held for the frame
    CHECK(root.motionPending());
    CHECK(root.wantsFrame());
    root.frame(false);
    REQUIRE(calls.size() == 2);
    CHECK(calls.back().second == Gesture::Move);
    const double top = calls.back().first;
    CHECK(top > 0);
    // A release follows the drag's latest position.
    sdl(SDL_EVENT_MOUSE_MOTION, {cap.x, cap.y - 35});
    sdl(SDL_EVENT_MOUSE_MOTION, {cap.x, cap.y - 40});
    sdl(SDL_EVENT_MOUSE_BUTTON_UP, {cap.x, cap.y - 40});
    REQUIRE(calls.size() == 4);
    CHECK(calls[2].second == Gesture::Move);
    CHECK(calls[2].first > top);
    CHECK(calls[3].second == Gesture::End);
    CHECK_FALSE(root.motionPending());
    // A capture that does not coalesce sees every motion.
    const Rect pb = probe.bounds();
    REQUIRE(pb.h > 10);
    sdl(SDL_EVENT_MOUSE_BUTTON_DOWN, {pb.x + 5, pb.y + 5});
    for (float dx : {1.f, 2.f, 3.f}) sdl(SDL_EVENT_MOUSE_MOTION, {pb.x + 5 + dx, pb.y + 5});
    CHECK(plainMoves == 3);
    sdl(SDL_EVENT_MOUSE_BUTTON_UP, {pb.x + 8, pb.y + 5});
    // A control hidden mid-drag takes no more of it.
    sdl(SDL_EVENT_MOUSE_BUTTON_DOWN, cap);
    const auto before = calls.size();
    sdl(SDL_EVENT_MOUSE_MOTION, {cap.x, cap.y - 50});
    root.releaseWithin(&fader);
    CHECK_FALSE(root.motionPending());
    root.frame(false);
    REQUIRE(calls.size() == before + 1);
    CHECK(calls.back().second == Gesture::End);
}

TEST_CASE("rich text wraps across runs, keeps the spaces between them and grows with its lines") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.align = Layout::Align::Start;
    auto& column = content->emplace<Node>("column");
    column.layout.dir = Layout::Dir::Column;
    column.layout.width = SizeRule::fixed(300);
    auto& text = column.emplace<RichText>(
        "rich", std::vector<TextRun>{{"The ", Font::Ui, "ink"},
                                     {"Canary Verb", Font::UiBold, "ink"},
                                     {" was running when it closed, and what follows is quiet.",
                                      Font::Ui, "ink-quiet"}});
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(text.valueText() ==
          "The Canary Verb was running when it closed, and what follows is quiet.");
    const float wide = text.bounds().h;
    CHECK(wide > 0);
    // A narrower paragraph is taller.
    column.layout.width = SizeRule::fixed(120);
    root.relayout();
    root.frame(false);
    CHECK(text.bounds().h > wide);
    // A single word is a single line, of the height of one line of text.
    text.setRuns({{"Short", Font::UiBold, "ink"}});
    root.frame(false);
    CHECK(text.bounds().h < wide);
    CHECK(text.valueText() == "Short");
}

TEST_CASE("edge scroll: the speed by depth, and a clock that caps a stalled frame") {
    // No scroll in the middle; from the zone's start it grows with depth, the
    // same at both ends, and stops growing far outside.
    CHECK(ui::edgeScrollSpeed(300, 100, 500) == 0);
    CHECK(ui::edgeScrollSpeed(500 - ui::kEdgeScrollZone, 100, 500) == 0);
    CHECK(ui::edgeScrollSpeed(480, 100, 500) == doctest::Approx(240));  // 4 units in
    CHECK(ui::edgeScrollSpeed(120, 100, 500) == doctest::Approx(-240));
    CHECK(ui::edgeScrollSpeed(500, 100, 500) > ui::edgeScrollSpeed(480, 100, 500));
    CHECK(ui::edgeScrollSpeed(560, 100, 500) > ui::edgeScrollSpeed(500, 100, 500));  // past it
    CHECK(ui::edgeScrollSpeed(5000, 100, 500) == 2400);
    CHECK(ui::edgeScrollSpeed(-5000, 100, 500) == -2400);

    using namespace std::chrono;
    ui::EdgeScrollClock clock;
    const steady_clock::time_point t0{hours(1)};
    CHECK(clock.step(t0) == 0);  // the first pass only starts it
    CHECK(clock.step(t0 + milliseconds(16)) == doctest::Approx(0.016));
    CHECK(clock.step(t0 + milliseconds(16) + seconds(2)) == ui::EdgeScrollClock::kMaxStep);
    CHECK(clock.step(t0) == 0);  // a time that went back is no step
    clock.reset();
    CHECK(clock.step(t0 + seconds(9)) == 0);  // a new scroll starts again
}
