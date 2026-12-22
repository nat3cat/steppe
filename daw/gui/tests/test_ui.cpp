// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gui_fixture.h"
#include "image_checks.h"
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
#include "ui_fixture.h"

using namespace supple;
using namespace supple::ui;
using namespace supple::gui::test::toolkit;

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

// What the pointer rests on is called by its own name, or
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

TEST_CASE("subtree release cancels capture without clicking and preserves outside focus") {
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

TEST_CASE("popup restoration refuses hidden or disabled prior focus") {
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

TEST_CASE("popup close cannot restore focus into a hidden dock") {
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
