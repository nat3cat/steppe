// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The window's layout: docks, designs, sizes and floating panels.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <supple/test/wait.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "app_rig.h"
#include "image_checks.h"
#include "mixer/mixer.h"
#include "panels/floating_panel.h"
#include "panels/history_panel.h"
#include "settings/appearance.h"
#include "shell/screensets.h"
#include "shell/ui_persistence.h"
#include "shell/workspace.h"
#include "supple/base/environment.h"
#include "supple/base/files.h"
#include "supple/gui/process.h"
#include "supple/json/parse.h"
#include "supple/ui/controls.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

using namespace supple;
using gui::test::App;
using gui::test::AppShell;

TEST_CASE("hidden docks release their own focus and preserve focus elsewhere") {
    App a;
    if (!a.ok) return;
    gui::HistoryPanel history(*a.root, *a.commands);
    gui::MeterFeed feed;
    gui::Mixer mixer(*a.root, *a.actions, feed);
    auto frame = std::make_unique<ui::Node>("window");
    auto& outside = frame->emplace<ui::TextField>("outside");
    frame->add(history.build());
    frame->add(mixer.build());
    a.root->setContent(std::move(frame));
    auto check = [&](auto& dock, const char* id) {
        dock.setVisible(true);
        a.root->frame(false);
        auto* target = a.root->find(id);
        REQUIRE(target);
        a.root->focus(target);
        dock.setVisible(false);
        CHECK(a.root->focused() == nullptr);
        if (auto* input = dynamic_cast<ui::TextField*>(target)) {
            const auto before = input->text();
            a.root->text("hidden");
            CHECK(input->text() == before);
        }
        dock.setVisible(true);
        a.root->focus(&outside);
        dock.setVisible(false);
        CHECK(a.root->focused() == &outside);
    };
    check(history, "history.newname");
    check(mixer, "mixer.close");
    mixer.setVisible(true);
    a.root->frame(false);
    auto* name = a.root->find("mixer.nameedit.tr_0");
    REQUIRE(name);
    REQUIRE(name->onPointer({ui::PointerEvent::Type::Down, {}, 1, 2}));
    auto* rename = dynamic_cast<ui::TextField*>(a.root->find("mixer.rename.tr_0"));
    REQUIRE(rename);
    REQUIRE(a.root->focused() == rename);
    mixer.setVisible(false);
    CHECK(a.root->focused() == nullptr);
    CHECK_FALSE(rename->visible);
}

TEST_CASE("a populated session switches designs without reopening the workspace") {
    App a(1280, 600);
    if (!a.ok) return;
    for (const auto* action : {"ui.file.open", "ui.file.save", "ui.render"})
        a.actions->addUi(action, action, [] {});
    a.exec("track.add", R"({"name":"Keybed"})");
    a.exec("track.add", R"({"name":"Bass"})");
    a.exec("track.add", R"({"name":"Bells"})");
    a.exec("track.set", R"({"track":"tr_1","color":"teal","volume_db":-6})");
    a.exec("track.set", R"({"track":"tr_2","color":"orange","pan":-15})");
    a.exec("track.set", R"({"track":"tr_3","color":"#935874","pan":24})");
    a.exec(
        "item.add",
        R"({"track":"tr_1","bar":1,"name":"Keys","notation":"voice keys; 1: [F3 A3 C4]:w | [C3 E3 G3]:w | [D3 F3 A3]:w | [G3 B3 D4]:w"})");
    a.exec(
        "item.add",
        R"({"track":"tr_2","bar":2,"name":"Bass","notation":"voice bass; 1: C2:q G2:q C2:h | D2:q F2:q E2:q D2:q"})");
    a.exec(
        "item.add",
        R"({"track":"tr_3","bar":3,"name":"Bells","notation":"voice bells; 1: F4:q E4:q D4:h | D4:q B4:q G4:h"})");
    AppShell rig(a);
    a.root->setContent(rig.shell.build(*a.root, *a.actions));
    rig.shell.sync();
    auto* view = rig.shell.arrange();
    views::Viewport v;
    v.pixelsPerSecond = 90;
    view->setViewport(v);
    a.root->frame(false);
    for (auto design : ui::kDesigns) {
        CAPTURE(ui::designName(design));
        a.root->setTheme(ui::Theme::builtIn(design));
        a.root->frame(false);
        REQUIRE(rig.shell.arrange() == view);
        CHECK(view->lanes().stats().items == 3);
        CHECK(view->lanes().stats().rows == 3);
        const auto file = "workspace-" + std::string(ui::designName(design)) + ".png";
        gui::test::checkGolden(a.root->readBack(), file.c_str());
    }
}

TEST_CASE("transport keeps its controls separate as the window grows in every design") {
    App a(880, 480);
    if (!a.ok) return;
    for (const auto* action : {"ui.file.open", "ui.file.save", "ui.render"})
        a.actions->addUi(action, action, [] {});
    AppShell rig(a);
    a.root->setContent(rig.shell.build(*a.root, *a.actions));
    auto* bar = a.root->find("transport");
    REQUIRE(bar);
    for (auto design : ui::kDesigns) {
        a.root->setTheme(ui::Theme::builtIn(design));
        bool metered = false;
        for (int w : {480,  487,  512,  569,  570,  640,  729,  730,  800,  947,  948,  1024,
                      1030, 1160, 1200, 1210, 1280, 1290, 1366, 1400, 1440, 1600, 1660, 1920}) {
            CAPTURE(w);
            CAPTURE(ui::designName(design));
            a.window->setSize(w, 480);
            a.root->frame(false);
            const auto& master = *a.root->find("transport.master");
            if (metered) CHECK(master.visibleInTree());
            metered = master.visibleInTree();
            if (w >= 800) CHECK(metered);
            if (w >= 1280) CHECK(a.root->find("transport.render")->visibleInTree());
            if (metered) {
                CHECK(master.bounds().h <= 16);
                CHECK(master.bounds().w >= 102);
            }
            const auto center = bar->bounds().y + bar->bounds().h / 2;
            float right = bar->bounds().x;
            for (const auto* id :
                 {"transport.start", "transport.play", "transport.record", "transport.loop",
                  "transport.punch", "transport.metronome", "transport.count", "transport.follow",
                  "transport.position", "transport.time", "transport.meter", "transport.tempo"}) {
                CAPTURE(id);
                const auto* control = a.root->find(id);
                REQUIRE(control);
                REQUIRE(control->visibleInTree());
                const auto b = control->bounds();
                CHECK(b.x >= right);
                CHECK(b.y + b.h / 2 == center);
                right = b.right();
            }
            const auto bars = a.root->find("transport.position")->bounds();
            float edge = bars.right();
            for (const auto* id : {"transport.time", "transport.meter", "transport.tempo"}) {
                const auto field = a.root->find(id)->bounds();
                CHECK(field.x == edge);
                edge = field.right();
            }
            // Keep the full track-column width for project and branch names
            // before using spare space to centre the readouts.
            if (w >= 1280) {
                CHECK(a.root->find("transport.project")->bounds().w >= 188);
                CHECK(a.root->find("transport.branch")->bounds().w >= 170);
                CHECK(a.root->find("transport.save")->bounds().right() == 270);
            }
            if (w >= 1660) CHECK(std::abs((bars.x + edge - w) / 2) <= 0.5f);
            CHECK(a.root->find("transport.rate")->bounds().x >= right);
            const ui::Canvas canvas(a.window->vg(), a.fonts, a.root->theme());
            const auto rate = a.root->find("transport.rate.value")->bounds();
            CHECK(rate.w >=
                  canvas.textWidth("1.0595", ui::Font::Mono, a.root->theme().type("small")));
            for (const auto& item : bar->children()) {
                if (!item->visible) continue;
                const auto b = item->bounds();
                CAPTURE(item->id());
                CHECK_FALSE(b.empty());
                CHECK(b.x >= bar->bounds().x);
                CHECK(b.right() <= bar->bounds().right());
                CHECK(b.y >= bar->bounds().y);
                CHECK(b.bottom() <= bar->bounds().bottom());
                for (const auto& other : bar->children()) {
                    if (item == other) break;
                    if (!other->visible) continue;
                    CHECK_MESSAGE(b.intersect(other->bounds()).empty(), other->id());
                }
            }
        }
    }
}

TEST_CASE("workspace keeps open editors accessible at laptop and desktop sizes") {
    App a(800, 600);
    if (!a.ok) return;
    AppShell rig(a);
    auto editor = std::make_unique<ui::Node>("midi.editor");
    auto mixer = std::make_unique<ui::Node>("mixer");
    auto sidebar = std::make_unique<ui::Node>("test.sidebar");
    editor->layout.height = ui::SizeRule::fixed(476);
    editor->layout.minHeight = 216;
    editor->focusable = true;
    mixer->layout.height = ui::SizeRule::fixed(480);
    mixer->layout.minHeight = 414;
    sidebar->layout.width = ui::SizeRule::fixed(560);
    a.root->setContent(rig.shell.build(*a.root, *a.actions,
                                       {std::move(editor), std::move(mixer), std::move(sidebar)}));
    auto visible = [&](const char* id) { return a.root->find(id)->visibleInTree(); };
    auto box = [&](const char* id) { return a.root->find(id)->bounds(); };
    auto click = [&](const char* id) {
        REQUIRE(a.root->click(id));
        a.root->frame(false);
    };
    a.root->frame(false);
    CHECK(visible("workspace.show.tracks"));
    CHECK_FALSE(visible("body"));
    CHECK(visible("mixer"));
    CHECK_FALSE(visible("midi.editor"));
    CHECK(box("transport").w == 800);
    CHECK(box("mixer").right() == box("test.sidebar").x);
    CHECK(box("mixer").w >= 460);
    CHECK(box("mixer").bottom() == box("status").y);
    click("workspace.show.tracks");
    CHECK(visible("body"));
    CHECK_FALSE(visible("mixer"));
    gui::revealDock(*a.root->find("midi.editor"));
    a.root->frame(false);
    CHECK(visible("midi.editor"));
    CHECK_FALSE(visible("body"));
    a.root->focus(a.root->find("midi.editor"));
    gui::revealDock(*a.root->find("mixer"));
    a.root->frame(false);
    // Only the front tab contributes a shortcut context at these coordinates.
    a.root->pointer({ui::PointerEvent::Type::Move, {100, 300}});
    CHECK(gui::keySections(*a.root).front() == "mixer");
    CHECK(a.root->focused() == nullptr);
    CHECK(visible("mixer"));
    a.window->setSize(1400, 800);
    a.root->frame(false);
    CHECK(visible("body"));
    CHECK_FALSE(visible("workspace.show.tracks"));
    CHECK(visible("workspace.show.editor"));
    click("workspace.show.editor");
    CHECK(visible("midi.editor"));
    CHECK_FALSE(visible("mixer"));
    CHECK(box("body").bottom() == box("workspace.tabs").y);
    a.window->setSize(1600, 1280);
    a.root->frame(false);
    CHECK_FALSE(visible("workspace.tabs"));
    CHECK(a.root->focused() == nullptr);
    CHECK(visible("midi.editor"));
    CHECK(visible("mixer"));
    CHECK(box("body").bottom() == box("midi.editor").y);
    CHECK(box("midi.editor").bottom() == box("mixer").y);
    CHECK(box("midi.editor").h == 476);
    CHECK(box("mixer").h == 480);
    CHECK(box("test.sidebar").w == 560);
    auto* workspace = dynamic_cast<gui::Workspace*>(a.root->find("shell"));
    REQUIRE(workspace);
    const auto trackHeight = box("body").h;
    for (bool bottom : {false, true, false}) {
        workspace->setTransportAtBottom(bottom);
        for (auto design : ui::kDesigns) {
            a.root->setTheme(ui::Theme::builtIn(design));
            a.root->frame(false);
            CHECK(workspace->transportAtBottom() == bottom);
            CHECK(box("body").h == trackHeight);
            CHECK(box("midi.editor").bottom() == box("mixer").y);
            CHECK(box("test.sidebar").y == box("body").y);
            CHECK(box("test.sidebar").bottom() == box("mixer").bottom());
            if (bottom) {
                CHECK(box("mixer").bottom() == box("transport").y);
                CHECK(box("transport").bottom() == box("status").y);
                CHECK(box("body").y == 0);
            } else {
                CHECK(box("transport").y == 0);
                CHECK(box("body").y == box("transport").bottom());
                CHECK(box("mixer").bottom() == box("status").y);
            }
        }
    }
}

TEST_CASE("appearance previews keep keyboard focus in the chooser and apply only on selection") {
    App a;
    if (!a.ok) return;
    int selected = 0;
    auto open = [&] {
        gui::openAppearance(*a.root, [&](ui::Design design) {
            ++selected;
            a.root->setTheme(ui::Theme::builtIn(design));
        });
        a.root->frame(false);
    };
    open();
    CHECK(a.root->focused() == a.root->find("appearance.slate"));
    a.root->key(SDLK_LEFT, 0);
    CHECK(a.root->focused() == a.root->find("appearance.ochre"));
    a.root->key(SDLK_LEFT, 0);
    CHECK(a.root->focused() == a.root->find("appearance.ion"));
    CHECK(a.root->theme().design() == ui::Design::Slate);
    a.root->key(SDLK_RETURN, 0);
    CHECK(selected == 1);
    CHECK(a.root->theme().design() == ui::Design::Ion);
    CHECK_FALSE(a.root->popupOpen());
    open();
    CHECK(a.root->focused() == a.root->find("appearance.ion"));
    a.root->key(SDLK_TAB, 0);
    CHECK(a.root->focused() == a.root->find("appearance.ochre"));
    a.root->key(SDLK_TAB, 0);
    CHECK(a.root->focused() == a.root->find("appearance.close"));
    a.root->key(SDLK_TAB, ui::kShift);
    CHECK(a.root->focused() == a.root->find("appearance.ochre"));
    a.root->key(SDLK_TAB, ui::kShift);
    CHECK(a.root->focused() == a.root->find("appearance.ion"));
    a.root->key(SDLK_RIGHT, 0);
    CHECK(a.root->focused() == a.root->find("appearance.ochre"));
    a.root->key(SDLK_RIGHT, 0);
    CHECK(a.root->focused() == a.root->find("appearance.slate"));
    a.root->key(SDLK_ESCAPE, 0);
    CHECK_FALSE(a.root->popupOpen());
    CHECK(selected == 1);
    open();
    REQUIRE(a.root->click("appearance.linen"));
    CHECK(a.root->theme().design() == ui::Design::Linen);
    CHECK(selected == 2);
}

TEST_CASE("appearance saves design and transport position; what it cannot use is the default") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-appearance-" + std::to_string(testProcessId()));
    const auto file = dir / "appearance.json";
    CHECK(gui::Appearance::load(file)->design == ui::Design::Slate);
    for (auto design : ui::kDesigns) {
        for (bool bottom : {false, true}) {
            REQUIRE((gui::Appearance{design, bottom}.save(file)));
            CHECK(gui::Appearance::load(file)->theme().design() == design);
            CHECK(gui::Appearance::load(file)->transportAtBottom == bottom);
            auto bytes = requireValue(readFile(file));
            const auto saved = requireValue(json::parse(
                std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())));
            REQUIRE(saved.find("design"));
            CHECK(saved.find("design")->asString() == ui::designName(design));
            CHECK_FALSE(saved.find("accent"));
            CHECK_FALSE(saved.find("palette"));
            REQUIRE(saved.find("transport"));
            CHECK(saved.find("transport")->asString() == (bottom ? "bottom" : "top"));
        }
    }
    for (auto contents :
         {R"({"schema":"supple.appearance/2.1","design":"ion"})",
          R"({"schema":"supple.appearance/2.1","design":"ion","transport":"side"})",
          R"({"schema":"supple.appearance/2.1","design":"ion","transport":true})"}) {
        REQUIRE(writeFileAtomic(file, contents));
        CHECK(gui::Appearance::load(file)->design == ui::Design::Ion);
        CHECK_FALSE(gui::Appearance::load(file)->transportAtBottom);
    }
    // The palettes of 1.0 have no design that stands for them: nothing to say about those.
    REQUIRE(writeFileAtomic(file, R"({"schema":"supple.appearance/1.0","mode":"light"})"));
    CHECK(gui::Appearance::load(file));
    for (auto other :
         {R"({"schema":"supple.appearance/1.0","mode":"light","accent":"rose"})", "{"}) {
        REQUIRE(writeFileAtomic(file, other));
        CHECK(gui::Appearance::load(file)->design == ui::Design::Slate);
        CHECK_FALSE(gui::Appearance::load(file)->transportAtBottom);
    }
    for (auto bad : {R"({"schema":"supple.appearance/2.1","design":7})",
                     R"({"schema":"supple.appearance/2.1","design":"bad"})"}) {
        REQUIRE(writeFileAtomic(file, bad));
        CHECK(gui::Appearance::load(file)->design == ui::Design::Slate);
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("screenset import trims names and keeps the first collision") {
    json::Value applied;
    gui::Screensets sets([] { return json::Value::object(); }, [&](const auto& v) { applied = v; });
    sets.fromJson(
        json::parse(R"({" mixing ":{"first":true},"mixing":{"first":false},"   ":{}})").value());
    CHECK(sets.names() == std::vector<std::string>{"mixing"});
    REQUIRE(sets.load(" mixing "));
    CHECK(applied["first"].asBool());
    REQUIRE(sets.remove("mixing"));
}

TEST_CASE("meter frames end at the floor including holds; hidden meters do not animate") {
    using Clock = std::chrono::steady_clock;
    const auto now = Clock::time_point(std::chrono::seconds(10));
    ui::Meter meter("test.meter");
    gui::MeterFeed feed;
    feed.attach("tr_1", &meter);
    feed.poll(now);
    CHECK_FALSE(feed.moving());
    const float peak[2] = {1.2f, 0.5f}, rms[2] = {0.4f, 0.3f};
    meter.push(peak, rms, now);
    CHECK(feed.moving());
    feed.poll(now + std::chrono::seconds(1));
    CHECK(feed.moving());  // includes peak hold before its 1.5 s expiry
    feed.poll(now + std::chrono::seconds(10));
    CHECK_FALSE(feed.moving());
    CHECK(meter.clipped());  // latch is stationary
    meter.push(peak, rms, now + std::chrono::seconds(10));
    meter.visible = false;
    feed.poll(now + std::chrono::seconds(10));
    CHECK_FALSE(feed.moving());
    CHECK_FALSE(feed.visible());
    feed.detach(&meter);
}

TEST_CASE("floating panels own their events, resize, sleep and persist placement") {
    App f;
    if (!f.ok) return;
    gui::FloatingPanel panel(*f.platform, *f.window, *f.root, SUPPLE_GUI_FONTS_DIR, "Panel", 840,
                             560, 640, 360);
    CHECK(panel.window() == nullptr);  // no GL resources before first use
    REQUIRE(panel.ensure());
    auto content = std::make_unique<ui::Node>("panel");
    content->layout.dir = ui::Layout::Dir::Column;
    content->emplace<ui::Button>("panel.ok", "OK", [] {});
    int closed = 0, shortcuts = 0;
    f.actions->addUi("ui.actions", "Actions", [&] { ++shortcuts; });
    panel.onUnhandledKey = [&](const ui::KeyEvent& e, ui::Root& source) {
        return f.actions->key(e.key, e.mods,
                              source.focused() && source.focused()->role() == ui::Role::TextField);
    };
    panel.open(std::move(content), [&] { ++closed; });
    CHECK(panel.root().focused() == panel.root().find("panel.ok"));
    REQUIRE(panel.window());
    CHECK(panel.window()->id() != f.window->id());
    CHECK((SDL_GetWindowFlags(panel.window()->sdl()) & SDL_WINDOW_UTILITY) != 0);
    if (std::string(SDL_GetCurrentVideoDriver()) != "offscreen")
        CHECK(SDL_GetWindowParent(panel.window()->sdl()) == f.window->sdl());
    panel.frame(false);
    auto checkSurface = [&] {
        const auto image = panel.root().readBack();
        REQUIRE(image.width > 8);
        REQUIRE(image.height > 8);
        const auto pixel =
            static_cast<std::size_t>((image.height - 4) * image.width + image.width / 2) * 4;
        const auto color = panel.root().theme().color("ground");
        std::size_t channel = 0;
        for (const float value : {color.r, color.g, color.b}) {
            CHECK(std::abs(static_cast<int>(image.rgba[pixel + channel]) -
                           static_cast<int>(std::lround(value * 255.0f))) <= 1);
            ++channel;
        }
    };
    checkSurface();
    CHECK_FALSE(f.root->find("panel"));
    panel.window()->setSize(1000, 650);
    panel.root().relayout();
    panel.frame(false);
    CHECK(panel.root().content()->bounds().w ==
          doctest::Approx(static_cast<double>(panel.window()->width())));
    CHECK(panel.root().content()->bounds().h ==
          doctest::Approx(static_cast<double>(panel.window()->height())));
    const auto frames = panel.root().stats().frames;
    panel.frame(false);
    CHECK(panel.root().stats().frames == frames);  // idle never schedules a frame
    for (auto design : ui::kDesigns) {
        f.root->setTheme(ui::Theme::builtIn(design));
        panel.setTheme(f.root->theme());
        CHECK(panel.root().wantsFrame());
        panel.frame(false);
        CHECK(panel.root().theme().design() == design);
        CHECK(panel.root().focused() == panel.root().find("panel.ok"));
        checkSurface();
    }
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.windowID = panel.window()->id();
    key.key.key = SDLK_F1;
    f.actions->keymap().bind({{*actions::parseChord("F1")}, "global", "ui.actions"});
    REQUIRE(panel.handle(key));
    CHECK(shortcuts == 1);
    const auto project = f.dir / "song.json";
    auto section = [&](gui::UiPersistence& file) {
        file.add(
            "windows", [&] { return json::Value::object({{"fx", panel.saveLayout()}}); },
            [&](const json::Value& v) {
                panel.loadLayout(v.find("fx") ? *v.find("fx") : json::Value());
            });
    };
    json::Value saved;
    {
        gui::UiPersistence file;
        section(file);
        file.tick(project);
        panel.window()->setSize(1010, 660);
        saved = panel.saveLayout();
        REQUIRE(file.flush(project));
    }
    SDL_Event close{};
    close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    close.window.windowID = f.window->id();
    CHECK_FALSE(panel.handle(close));
    close.window.windowID = panel.window()->id();
    REQUIRE(panel.handle(close));  // main's quit handler must never see this request
    CHECK_FALSE(panel.isOpen());
    CHECK(closed == 1);
    CHECK(SDL_GetWindowFromID(f.window->id()) == f.window->sdl());
    CHECK(panel.saveLayout() == saved);
    panel.loadLayout(json::Value());
    {
        gui::UiPersistence file;
        section(file);
        file.tick(project);
        CHECK(panel.saveLayout() == saved);
    }
    panel.open(std::make_unique<ui::Node>("reopened"), [&] { ++closed; });
    CHECK(panel.window()->width() == doctest::Approx(1010));
    CHECK(panel.window()->height() == doctest::Approx(660));
    panel.root().key(SDLK_ESCAPE);
    CHECK_FALSE(panel.isOpen());
    CHECK(closed == 2);
    auto invalid = saved;
    invalid["x"] = 1000000;
    invalid["y"] = 1000000;
    invalid["width"] = 1;
    invalid["height"] = 1;
    panel.loadLayout(invalid);
    panel.open(std::make_unique<ui::Node>("minimum"), [] {});
    CHECK(panel.window()->width() == doctest::Approx(640));
    CHECK(panel.window()->height() == doctest::Approx(360));
    CHECK(panel.window()->position().first != 1000000);
    CHECK(panel.window()->position().second != 1000000);
    panel.close();
}

TEST_CASE("native floating shortcut activates the main popup owner") {
    if (!environmentFlagEnabled("SUPPLE_GUI_DISPLAY_TEST")) {
        MESSAGE("skipped: set SUPPLE_GUI_DISPLAY_TEST=1 in a native desktop session");
        return;
    }
    App f(1000, 640, gui::Platform::Driver::Native);
    REQUIRE(f.ok);
    gui::FloatingPanel panel(*f.platform, *f.window, *f.root, SUPPLE_GUI_FONTS_DIR, "FX", 840, 560,
                             640, 360);
    REQUIRE(panel.ensure());
    panel.onUnhandledKey = [&](const ui::KeyEvent& e, ui::Root& source) {
        return f.actions->key(e.key, e.mods,
                              source.focused() && source.focused()->role() == ui::Role::TextField);
    };
    panel.open(std::make_unique<ui::Node>("panel"), [] {});
    // XWayland needs a presented buffer before these GL windows can map.
    f.root->frame();
    panel.frame();
    auto dispatch = [&](const SDL_Event& e) {
        if (!panel.handle(e)) f.root->handle(e);
    };
    auto focus = [&](SDL_Window* target) {
        const auto deadline = supple::test::patientDeadline();
        for (;;) {
            SDL_Window* current = SDL_GetKeyboardFocus();
            if (current && (!target || current == target)) return;
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       deadline - std::chrono::steady_clock::now())
                                       .count();
            REQUIRE_MESSAGE(remaining > 0, "timed out waiting for native keyboard focus (target "
                                               << (target ? SDL_GetWindowID(target) : 0)
                                               << ", current "
                                               << (current ? SDL_GetWindowID(current) : 0) << ")");
            SDL_Event e{};
            if (SDL_WaitEventTimeout(&e, static_cast<int>(remaining))) {
                REQUIRE(e.type != SDL_EVENT_QUIT);
                REQUIRE(e.type != SDL_EVENT_WINDOW_CLOSE_REQUESTED);
                dispatch(e);
            }
        }
    };
    // Wait for initial activation before testing focus handoff within the app.
    // A missing event fails with a diagnostic instead of hanging this opt-in test.
    focus(nullptr);
    panel.raise();
    focus(panel.window()->sdl());
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.windowID = panel.window()->id();
    key.key.key = SDLK_P;
#if defined(__APPLE__)
    key.key.mod = SDL_KMOD_GUI | SDL_KMOD_SHIFT;
#else
    key.key.mod = SDL_KMOD_CTRL | SDL_KMOD_SHIFT;
#endif
    dispatch(key);
    REQUIRE(f.root->find("actions"));
    focus(f.window->sdl());  // real SDL/WM focus, not just retained-tree focus
    CHECK(SDL_GetKeyboardFocus() == f.window->sdl());
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.windowID = SDL_GetWindowID(SDL_GetKeyboardFocus());
    text.text.text = "search";
    dispatch(text);
    CHECK(f.root->find("actions.search")->valueText() == "search");
    key.key.windowID = SDL_GetWindowID(SDL_GetKeyboardFocus());
    key.key.key = SDLK_ESCAPE;
    key.key.mod = SDL_KMOD_NONE;
    dispatch(key);
    CHECK_FALSE(f.root->find("actions"));
    CHECK(panel.isOpen());
}
