// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Ruler edits driven through the same pointer, keymap and text paths as the app.
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>
#include "test_support.h"

#include <filesystem>
#include <map>
#include <tuple>

#include "app_actions.h"
#include "supple/gui/window.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/views/arrange.h"

using namespace supple;

namespace {
const cmd::Origin kRulerUi{cmd::Origin::Type::Ui, "gui", {}};
using Pointer = ui::PointerEvent::Type;

struct RulerFixture {
    std::filesystem::path dir;
    std::unique_ptr<gui::Platform> platform;
    std::unique_ptr<gui::Window> window;
    std::unique_ptr<engine::EngineApp> app;
    cmd::Registry registry;
    std::unique_ptr<cmd::Dispatcher> dispatcher;
    gui::UiState state;
    std::unique_ptr<gui::AppActions> actions;
    std::unique_ptr<peaks::PeakService> peaks;
    std::unique_ptr<ui::Root> root;
    views::ArrangeView* view = nullptr;
    std::vector<std::string> commands;
    std::vector<Error> errors;

    RulerFixture() {
        dir = std::filesystem::temp_directory_path() /
              ("supple-ruler-test-" + std::to_string(testProcessId()));
        std::filesystem::create_directories(dir);
        auto p = gui::Platform::start(gui::Platform::Driver::Offscreen);
        REQUIRE(p);
        platform = std::move(*p);
        auto w = gui::Window::open(*platform, {"ruler-test", 1100, 600, true});
        REQUIRE(w);
        window = std::move(*w);
        auto fonts = gui::loadFonts(window->vg(), SUPPLE_GUI_FONTS_DIR);
        REQUIRE(fonts);
        engine::AppOptions options;
        options.workdir = dir;
        auto a = engine::EngineApp::create(options);
        REQUIRE(a);
        app = std::move(*a);
        engine::registerEngineCommands(registry);
        dispatcher = std::make_unique<cmd::Dispatcher>(registry, *app);
        app->attachCommands(*dispatcher);
        actions = std::make_unique<gui::AppActions>(registry, *dispatcher, *app, state,
                                                    dir / "keys.json");
        peaks = std::make_unique<peaks::PeakService>(dir / "cache", [](std::function<void()>) {});
        root = std::make_unique<ui::Root>(*window, *fonts, ui::Theme::dark());
        auto arrange = std::make_unique<views::ArrangeView>(
            *peaks, [](const model::MediaSource& s) { return std::filesystem::path(s.path); });
        view = arrange.get();
        root->setContent(std::move(arrange));
        view->setRulerCallbacks({[this](const std::string& command, json::Value args) {
                                     commands.push_back(command);
                                     return dispatcher->execute(
                                         {command, std::move(args), kRulerUi});
                                 },
                                 [this](const Error& error) { errors.push_back(error); }});
        actions->addUi("ui.marker.add", "Marker: add at playhead", [this] { view->addMarker(); });
        actions->addUi("ui.region.add", "Region: add over loop range",
                       [this] { view->addRegion(); });
        root->onUnhandledKey = [this](const ui::KeyEvent& e) {
            return actions->key(e.key, e.mods,
                                root->focused() && root->focused()->role() == ui::Role::TextField);
        };
        auto v = view->viewport();
        v.pixelsPerSecond = 80;  // 40 px per beat: quarter-beat grid
        view->setViewport(v);
        sync();
    }
    ~RulerFixture() {
        root.reset();
        peaks.reset();
        actions.reset();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }
    void sync() {
        view->show(app->head());
        const auto loop = app->loop();
        view->setLoopRange(loop.start, loop.end, loop.enabled);
        const auto punch = app->punch();
        view->setPunchRange(punch.start, punch.end, punch.enabled);
        root->frame(false);
    }
    void exec(const std::string& command, json::Value args) {
        REQUIRE(dispatcher->execute({command, std::move(args), kRulerUi}));
        sync();
    }
    std::size_t history() {
        auto r = dispatcher->execute({"history.list", json::Value::object(), kRulerUi});
        REQUIRE(r);
        return r->find("versions")->size();
    }
    ui::Point at(double beat, float rowY = 10) {
        return {view->xAt(app->head().timeMap->secondsAt(beat)), view->ruler().bounds().y + rowY};
    }
    void pointer(Pointer type, ui::Point p, unsigned mods = 0, int clicks = 1) {
        ui::PointerEvent e;
        e.type = type;
        e.pos = p;
        e.button = 1;
        e.mods = mods;
        e.clicks = clicks;
        root->pointer(e);
    }
    void click(ui::Point p, unsigned mods = 0, int clicks = 1) {
        pointer(Pointer::Down, p, mods, clicks);
        pointer(Pointer::Up, p, mods, clicks);
        sync();
    }
    void drag(ui::Point from, ui::Point to, unsigned mods = 0) {
        pointer(Pointer::Down, from, mods);
        const auto before = history();
        pointer(Pointer::Move, to, mods);
        root->frame(false);  // paint the ghost without a model edit
        CHECK(history() == before);
        pointer(Pointer::Up, to, mods);
        sync();
        CHECK(errors.empty());
    }
    void submit(const std::string& text) {
        REQUIRE(root->popupOpen());
        root->frame(false);
        root->text(text);
        root->key(SDLK_RETURN);
        sync();
    }
    void loop(double start, double end, bool enabled) {
        json::Value args = json::Value::object();
        args["start_beat"] = start;
        args["end_beat"] = end;
        args["enabled"] = enabled;
        exec("transport.loop", std::move(args));
    }
    void rightClick(ui::Point p) {
        ui::PointerEvent e;
        e.type = Pointer::Down;
        e.pos = p;
        e.button = 3;
        root->pointer(e);
        e.type = Pointer::Up;
        root->pointer(e);
        root->frame(false);
    }
    std::vector<std::string> menuRows() {
        std::vector<std::string> rows;
        ui::Node* menu = root->find("ruler.menu");
        REQUIRE(menu);
        for (const ui::MenuItem& m : ui::menuItems(*menu)) rows.push_back(m.label);
        return rows;
    }
    void pickRow(const std::string& label) {  // menu rows are 26 px
        INFO("pick " << label);
        ui::Node* menu = root->find("ruler.menu");
        REQUIRE(menu);
        int row = -1, i = 0;
        for (const ui::MenuItem& m : ui::menuItems(*menu)) {
            if (m.label == label) row = i;
            ++i;
        }
        REQUIRE(row >= 0);
        const ui::Point p{menu->bounds().x + 30,
                          menu->bounds().y + static_cast<float>(row) * 26 + 13};
        pointer(Pointer::Move, p);
        pointer(Pointer::Down, p);
        pointer(Pointer::Up, p);
        sync();
    }
    std::map<double, std::string> chords() {
        std::map<double, std::string> out;
        for (const auto& e : app->head().context)
            if (e.value->type == model::ContextType::Chord) out[e.value->beat] = e.value->symbol;
        return out;
    }
};
}  // namespace

TEST_CASE("ruler: loop selection, seek, edges, body and cancellation are transport actions") {
    RulerFixture f;
    json::Value start = json::Value::object();
    start["backend"] = "dummy";  // seek needs a running engine; no audio device
    f.exec("engine.start", std::move(start));
    const auto n = f.history();
    f.pointer(Pointer::Down, f.at(2.1));
    f.pointer(Pointer::Move, f.at(6.12));
    CHECK(f.app->loop().end == 0);
    f.pointer(Pointer::Up, f.at(6.12));
    f.sync();
    CHECK_FALSE(f.app->loop().enabled);
    CHECK(f.app->loop().start == doctest::Approx(1));
    CHECK(f.app->loop().end == doctest::Approx(3));
    CHECK(f.commands == std::vector<std::string>{"transport.loop"});
    f.drag(f.at(2), f.at(1));
    CHECK(f.app->loop().start == doctest::Approx(0.5));
    f.drag(f.at(6), f.at(7));
    CHECK(f.app->loop().end == doctest::Approx(3.5));
    f.drag(f.at(3), f.at(5));
    CHECK(f.app->loop().start == doctest::Approx(1.5));
    CHECK(f.app->loop().end == doctest::Approx(4.5));
    // The range's ends say they are dragged; its body and the punch row
    // (which has no range) keep the arrow.
    {
        auto over = [&](ui::Point p) {
            f.pointer(Pointer::Move, p);
            return f.root->cursor();
        };
        CHECK(over(f.at(3)) == ui::Cursor::ResizeHorizontal);
        CHECK(over(f.at(9)) == ui::Cursor::ResizeHorizontal);
        CHECK(over(f.at(6)) == ui::Cursor::Arrow);
        CHECK(over(f.at(3, 28)) == ui::Cursor::Arrow);
        f.pointer(Pointer::Down, f.at(9));
        f.pointer(Pointer::Move, f.at(10, 60));
        CHECK(f.root->cursor() == ui::Cursor::ResizeHorizontal);
        f.pointer(Pointer::Cancel, f.at(10, 60));
        f.root->capture(nullptr);
        CHECK(f.app->loop().end == doctest::Approx(4.5));
    }
    f.drag(f.at(9), f.at(11.13), ui::kShift);
    CHECK(f.app->loop().end == doctest::Approx(5.565));
    f.click(f.at(12.13));
    auto t = f.dispatcher->execute({"transport.get", json::Value::object(), kRulerUi});
    REQUIRE(t);
    CHECK(t->find("seconds")->asDouble() == doctest::Approx(6.065));
    const auto count = f.commands.size();
    f.pointer(Pointer::Down, f.at(15));
    f.pointer(Pointer::Move, f.at(18));
    f.root->key(SDLK_ESCAPE);
    f.pointer(Pointer::Up, f.at(18));
    CHECK(f.commands.size() == count);
    CHECK(f.history() == n);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: a range drawn to the lanes' edge scrolls on, and ends where the pointer is") {
    RulerFixture f;
    const ui::Rect lanes = f.view->lanesRect();
    const double shown = f.view->timeAt(lanes.right());  // the last time in view
    f.pointer(Pointer::Down, f.at(2));
    f.pointer(Pointer::Move, f.at(4));
    CHECK_FALSE(f.view->autoScrolling());
    const ui::Point edge{lanes.right() - 2, f.at(2).y};
    f.pointer(Pointer::Move, edge);
    REQUIRE(f.view->autoScrolling());
    const double start = f.view->viewport().startSeconds;
    CHECK(f.view->autoScroll(1.0));
    CHECK(f.view->autoScroll(1.0));
    CHECK(f.view->viewport().startSeconds > start);
    const double under = f.view->timeAt(edge.x);
    CHECK(under > shown);
    f.pointer(Pointer::Up, edge);
    f.sync();
    CHECK_FALSE(f.view->autoScrolling());
    // The range starts where it was pressed, at beat 2, and reaches the
    // pointer, past what the view showed at the press (snapped to the grid).
    CHECK(f.app->loop().start == doctest::Approx(1));
    CHECK(f.app->loop().end > shown);
    CHECK(f.app->loop().end == doctest::Approx(under).epsilon(0.05));
}

TEST_CASE("ruler: enabled reversed selection, tiny drag and grid at different zooms") {
    RulerFixture f;
    f.loop(2, 4, true);
    const auto n = f.history();
    f.drag(f.at(12), f.at(8));
    CHECK(f.app->loop().enabled);
    CHECK(f.app->loop().start == doctest::Approx(4));
    CHECK(f.app->loop().end == doctest::Approx(6));
    f.drag(f.at(15), f.at(15.1));  // both ends snap to the same point; no invalid command
    CHECK(f.errors.empty());
    f.loop(2, 4, false);
    auto v = f.view->viewport();
    v.pixelsPerSecond = 20;  // one beat per grid cell
    f.view->setViewport(v);
    f.sync();
    f.drag(f.at(8.4), f.at(12.4));
    CHECK(f.app->loop().start == doctest::Approx(4));
    CHECK(f.app->loop().end == doctest::Approx(6));
    CHECK(f.history() == n);
}

TEST_CASE("ruler: marker key, snapped and free drags, rename, cancel and removal") {
    RulerFixture f;
    CHECK(f.actions->keymap().conflicts().empty());
    f.view->setPlayhead(2);
    auto n = f.history();
    f.root->key(SDLK_M);
    f.sync();
    REQUIRE(f.app->head().markers.size() == 1);
    const auto id = f.app->head().markers.begin()->id;
    CHECK(f.app->head().markers.find(id)->pos == 4);
    CHECK(f.history() == ++n);
    f.drag(f.at(4, 80), f.at(6.12, 80));
    CHECK(f.app->head().markers.find(id)->pos == doctest::Approx(6));
    CHECK(f.history() == ++n);
    f.drag(f.at(6, 80), f.at(7.13, 80), ui::kShift);
    CHECK(f.app->head().markers.find(id)->pos == doctest::Approx(7.13));
    CHECK(f.history() == ++n);
    f.click(f.at(7.13, 80), 0, 2);
    f.submit("Chorus");
    CHECK(f.app->head().markers.find(id)->name == "Chorus");
    CHECK(f.history() == ++n);
    f.click(f.at(7.13, 80), 0, 2);
    f.root->text("Discarded");
    f.root->key(SDLK_ESCAPE);
    CHECK(f.history() == n);
    f.click(f.at(7.13, 80), ui::kAlt);
    CHECK(f.app->head().markers.empty());
    CHECK(f.history() == ++n);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: region key, body move, both edges, rename and removal") {
    RulerFixture f;
    f.loop(4, 8, false);
    auto n = f.history();
    f.root->key(SDLK_R, ui::kShift);
    f.sync();
    REQUIRE(f.app->head().regions.size() == 1);
    const auto id = f.app->head().regions.begin()->id;
    CHECK(f.app->head().regions.find(id)->start == 4);
    CHECK(f.app->head().regions.find(id)->end == 8);
    CHECK(f.history() == ++n);
    f.drag(f.at(6, 64), f.at(8.12, 64));
    CHECK(f.app->head().regions.find(id)->start == 6);
    CHECK(f.app->head().regions.find(id)->end == 10);
    CHECK(f.history() == ++n);
    f.drag(f.at(6, 64), f.at(5, 64));
    CHECK(f.app->head().regions.find(id)->start == 5);
    CHECK(f.history() == ++n);
    f.drag(f.at(10, 64), f.at(11.13, 64), ui::kShift);
    CHECK(f.app->head().regions.find(id)->end == doctest::Approx(11.13));
    CHECK(f.history() == ++n);
    f.click(f.at(8, 64), 0, 2);
    f.submit("Verse");
    CHECK(f.app->head().regions.find(id)->name == "Verse");
    CHECK(f.history() == ++n);
    f.click(f.at(8, 64), ui::kAlt);
    CHECK(f.app->head().regions.empty());
    CHECK(f.history() == ++n);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: its height is the rows' sum, read by the header, the lanes and the hit tests") {
    RulerFixture f;
    const views::RulerRows standard;
    CHECK(standard.height() == doctest::Approx(88));
    CHECK(f.view->ruler().bounds().h == doctest::Approx(static_cast<double>(standard.height())));
    CHECK(f.view->lanesRect().y ==
          doctest::Approx(static_cast<double>(f.view->ruler().bounds().bottom())));
    // A taller region row: the ruler grows by 15, the lanes move down with it,
    // and presses find the rows where they now are.
    views::RulerRows taller;
    taller.region = 30;
    f.view->setRulerRows(taller);
    f.sync();
    CHECK(f.view->ruler().bounds().h == doctest::Approx(103));
    CHECK(f.view->lanesRect().y ==
          doctest::Approx(static_cast<double>(f.view->ruler().bounds().bottom())));
    f.loop(4, 8, false);
    f.root->key(SDLK_R, ui::kShift);
    f.sync();
    REQUIRE(f.app->head().regions.size() == 1);
    const auto region = f.app->head().regions.begin()->id;
    f.drag(f.at(6, 80), f.at(8.12, 80));  // 80 was the marker row; it is the region's now
    CHECK(f.app->head().regions.find(region)->start == 6);
    f.view->setPlayhead(2);
    f.root->key(SDLK_M);
    f.sync();
    REQUIRE(f.app->head().markers.size() == 1);
    const auto marker = f.app->head().markers.begin()->id;
    f.drag(f.at(4, 95), f.at(6.12, 95));
    CHECK(f.app->head().markers.find(marker)->pos == doctest::Approx(6));
    CHECK(f.app->head().regions.find(region)->start == 6);  // the marker drag left it
    // Back to the standard rows: the standard height again.
    f.view->setRulerRows(standard);
    f.sync();
    CHECK(f.view->ruler().bounds().h == doctest::Approx(88));
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: tempo insertion and BPM field preserve other points and ramps") {
    RulerFixture f;
    auto args =
        json::parse(R"({"points":[{"beat":0,"bpm":120,"ramp":true},{"beat":12,"bpm":90}]})");
    REQUIRE(args);
    f.exec("tempo.set", *args);
    auto n = f.history();
    const double bpm = f.app->head().timeMap->bpmAt(6);
    // Tempo change here…: the BPM field, filled with the tempo there.
    f.rightClick(f.at(6, 42));
    f.pickRow("Tempo change here\u2026");
    REQUIRE(f.root->find("ruler-bpm"));
    CHECK(f.root->find("ruler-bpm")->valueText() == json::formatDouble(bpm));
    f.root->frame(false);
    f.root->key(SDLK_RETURN);
    f.sync();
    CHECK(f.history() == ++n);
    REQUIRE(f.app->head().timeMap->tempo().size() == 3);
    CHECK(f.app->head().timeMap->tempo()[0].shape == time::TempoShape::Ramp);
    CHECK(f.app->head().timeMap->tempo()[1].beat == 6);
    CHECK(f.app->head().timeMap->tempo()[1].bpm == doctest::Approx(bpm));
    CHECK(f.app->head().timeMap->tempo()[1].shape == time::TempoShape::Ramp);
    f.click(f.at(6, 42), 0, 2);
    f.submit("137.5");
    CHECK(f.history() == ++n);
    const auto& points = f.app->head().timeMap->tempo();
    CHECK(points[0].bpm == 120);
    CHECK(points[0].shape == time::TempoShape::Ramp);
    CHECK(points[1].bpm == 137.5);
    CHECK(points[2].beat == 12);
    CHECK(points[2].bpm == 90);
    f.click(f.at(6, 42), 0, 2);
    f.root->key(SDLK_ESCAPE);
    CHECK(f.history() == n);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: invalid BPM stays editable without a history entry") {
    RulerFixture f;
    const auto n = f.history();
    f.click(f.at(0, 42), 0, 2);
    f.submit("nan");
    CHECK(f.root->popupOpen());
    REQUIRE(f.errors.size() == 1);
    CHECK(f.history() == n);
    f.root->key(SDLK_A, ui::kCtrl);
    f.submit("140");
    CHECK_FALSE(f.root->popupOpen());
    CHECK(f.history() == n + 1);
    CHECK(f.app->head().timeMap->tempo()[0].bpm == 140);
}

TEST_CASE("ruler: nearby flags target the closest marker and tempo point") {
    RulerFixture f;
    f.view->setPlayhead(2);
    f.root->key(SDLK_M);
    f.sync();
    const auto first = f.app->head().markers.begin()->id;
    f.view->setPlayhead(2.5);
    f.root->key(SDLK_M);
    f.sync();
    const auto second = (f.app->head().markers.begin() + 1)->id;
    f.click(f.at(5, 80), 0, 2);
    f.submit("Second");
    CHECK(f.app->head().markers.find(first)->name.empty());
    CHECK(f.app->head().markers.find(second)->name == "Second");
    auto args = json::parse(R"({"points":[{"beat":0,"bpm":120},{"beat":1,"bpm":123.456789}]})");
    REQUIRE(args);
    f.exec("tempo.set", *args);
    f.click(f.at(1, 42), 0, 2);
    REQUIRE(f.root->focused());
    auto* field = dynamic_cast<ui::TextField*>(f.root->focused());
    REQUIRE(field);
    CHECK(field->text() == "123.456789");
    f.submit("140");
    CHECK(f.app->head().timeMap->tempo()[0].bpm == 120);
    CHECK(f.app->head().timeMap->tempo()[1].bpm == 140);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: region captures outside the ruler, clamps at zero and undoes once") {
    RulerFixture f;
    f.loop(4, 8, true);
    f.root->key(SDLK_R, ui::kShift);
    f.sync();
    const auto id = f.app->head().regions.begin()->id;
    const auto n = f.history();
    f.drag(f.at(6, 64), {f.view->ruler().bounds().x - 200, 400});
    CHECK(f.app->head().regions.find(id)->start == 0);
    CHECK(f.app->head().regions.find(id)->end == 4);
    CHECK(f.history() == n + 1);
    f.root->key(SDLK_Z, ui::kCtrl);
    f.sync();
    CHECK(f.app->head().regions.find(id)->start == 4);
    CHECK(f.app->head().regions.find(id)->end == 8);
    const auto count = f.commands.size();
    f.pointer(Pointer::Down, f.at(6, 64));
    f.pointer(Pointer::Move, f.at(9, 64));
    f.root->key(SDLK_ESCAPE);
    f.pointer(Pointer::Up, f.at(9, 64));
    CHECK(f.commands.size() == count);
    CHECK(f.app->head().regions.find(id)->start == 4);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: moving a loop across tempo changes preserves its beat span") {
    RulerFixture f;
    auto args = json::parse(R"({"points":[{"beat":0,"bpm":120},{"beat":8,"bpm":60}]})");
    REQUIRE(args);
    f.exec("tempo.set", *args);
    f.loop(4, 8, false);
    const auto n = f.history();
    f.drag(f.at(6), f.at(10));
    CHECK(f.app->loop().start == doctest::Approx(4));  // beat 8
    CHECK(f.app->loop().end == doctest::Approx(8));    // beat 12
    CHECK(f.history() == n);
    CHECK_FALSE(f.app->loop().enabled);
}

TEST_CASE("ruler: Alt+click on a tempo point toggles its ramp") {
    RulerFixture f;
    auto args = json::parse(R"({"points":[{"beat":0,"bpm":120},{"beat":12,"bpm":90}]})");
    REQUIRE(args);
    f.exec("tempo.set", *args);
    auto n = f.history();
    REQUIRE(f.app->head().timeMap->tempo()[0].shape == time::TempoShape::Step);
    f.click(f.at(0.2, 42), ui::kAlt, 1);
    CHECK(f.history() == ++n);
    CHECK(f.app->head().timeMap->tempo()[0].shape == time::TempoShape::Ramp);
    CHECK(f.app->head().timeMap->tempo()[1].bpm == 90);  // the others unchanged
    f.click(f.at(0.2, 42), ui::kAlt, 1);
    CHECK(f.app->head().timeMap->tempo()[0].shape == time::TempoShape::Step);
}

TEST_CASE("ruler: the menu adds a meter change; a double-click on its flag edits it") {
    RulerFixture f;
    auto n = f.history();
    // A double-click on empty space adds nothing (nor in the tempo half).
    f.click(f.at(8.5, 55), 0, 2);
    f.click(f.at(8.5, 42), 0, 2);
    CHECK_FALSE(f.root->popupOpen());
    CHECK(f.history() == n);
    CHECK(f.app->head().timeMap->meter().size() == 1);
    CHECK(f.app->head().timeMap->tempo().size() == 1);
    // Meter change here… at bar 3 (beat 8 in 4/4): filled with the meter there.
    f.rightClick(f.at(8.5, 55));
    f.pickRow("Meter change here\u2026");
    REQUIRE(f.root->find("ruler-meter"));
    CHECK(f.root->find("ruler-meter")->valueText() == "4/4");
    f.submit("3/4");
    CHECK(f.history() == ++n);
    const auto& meter = f.app->head().timeMap->meter();
    REQUIRE(meter.size() == 2);
    CHECK(meter[1].bar == 3);
    CHECK(meter[1].numerator == 3);
    // On its flag: that change is edited, not a new one.
    f.click(f.at(8.0, 55), 0, 2);
    f.submit("6/8");
    CHECK(f.history() == ++n);
    REQUIRE(f.app->head().timeMap->meter().size() == 2);
    CHECK(f.app->head().timeMap->meter()[1].numerator == 6);
    CHECK(f.app->head().timeMap->meter()[1].denominator == 8);
    // Edit meter… on its flag.
    f.rightClick(f.at(8.2, 55));
    CHECK(f.menuRows() == std::vector<std::string>{
                              "Edit meter\u2026", "Delete meter change", "", "Add chord here\u2026",
                              "Key change here\u2026", "Tempo change here\u2026",
                              "Add region here\u2026", "Add marker here\u2026"});
    f.pickRow("Edit meter\u2026");
    REQUIRE(f.root->find("ruler-meter"));
    CHECK(f.root->find("ruler-meter")->valueText() == "6/8");
    f.submit("5/4");
    CHECK(f.history() == ++n);
    REQUIRE(f.app->head().timeMap->meter().size() == 2);
    CHECK(f.app->head().timeMap->meter()[1].numerator == 5);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: a meter change's flag drags to another bar; bar 1's stays") {
    RulerFixture f;
    f.exec("timesig.set", json::parse(R"({"bar": 3, "meter": "3/4"})").value());  // beat 8
    f.exec("timesig.set", json::parse(R"({"bar": 5, "meter": "7/8"})").value());  // beat 14
    auto n = f.history();
    auto meters = [&] {
        std::map<int, std::string> out;
        for (const auto& m : f.app->head().timeMap->meter())
            out[m.bar] = std::to_string(m.numerator) + "/" + std::to_string(m.denominator);
        return out;
    };
    using Meters = std::map<int, std::string>;
    // Bar 3's 3/4 dragged right to bar 4 (beat 12 without it), one undo step.
    f.drag(f.at(8.2, 55), f.at(12.4, 55));
    CHECK(meters() == Meters{{1, "4/4"}, {4, "3/4"}, {5, "7/8"}});
    CHECK(f.history() == ++n);
    CHECK(f.commands.back() == "batch");
    // Undo puts it back in one step.
    f.root->key(SDLK_Z, ui::kCtrl);
    f.sync();
    CHECK(meters() == Meters{{1, "4/4"}, {3, "3/4"}, {5, "7/8"}});
    // Bar 5's 7/8 (beat 14) dragged left onto bar 2 (beat 4).
    f.drag(f.at(14.2, 55), f.at(4.3, 55));
    CHECK(meters() == Meters{{1, "4/4"}, {2, "7/8"}, {3, "3/4"}});
    // Never onto bar 1: it lands at bar 2, replacing the change there.
    n = f.history();
    f.drag(f.at(8.2, 55), f.at(0.1, 55));
    CHECK(meters() == Meters{{1, "4/4"}, {2, "3/4"}});
    CHECK(f.history() == ++n);
    // Bar 1's meter does not move, and a click alone moves nothing.
    const auto count = f.commands.size();
    f.drag(f.at(0.2, 55), f.at(6.2, 55));
    f.click(f.at(4.2, 55));
    CHECK(f.commands.size() == count);
    CHECK(f.history() == n);
    // Escape cancels a drag in flight.
    f.pointer(Pointer::Down, f.at(4.2, 55));
    f.pointer(Pointer::Move, f.at(12.2, 55));
    f.root->key(SDLK_ESCAPE);
    f.pointer(Pointer::Up, f.at(12.2, 55));
    CHECK(f.commands.size() == count);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: a tempo point drags to another beat with its BPM and ramp; the first stays") {
    RulerFixture f;
    f.exec("tempo.set", json::parse(R"({"points": [{"beat": 0, "bpm": 120},
        {"beat": 8, "bpm": 90, "ramp": true}, {"beat": 16, "bpm": 140}]})")
                            .value());
    auto n = f.history();
    auto points = [&] {
        std::vector<std::tuple<double, double, bool>> out;
        for (const auto& p : f.app->head().timeMap->tempo())
            out.emplace_back(p.beat, p.bpm, p.shape == time::TempoShape::Ramp);
        return out;
    };
    using Points = std::vector<std::tuple<double, double, bool>>;
    // A drag by two beats, from the middle of its label: by the delta.
    f.drag(f.at(8.4, 42), f.at(10.4, 42));
    CHECK(points() == Points{{0, 120, false}, {10, 90, true}, {16, 140, false}});
    CHECK(f.history() == ++n);
    CHECK(f.commands.back() == "tempo.set");
    // Never onto beat 0: it stops a grid step after it.
    f.drag(f.at(10.2, 42), f.at(0.0, 42));
    CHECK(points() == Points{{0, 120, false}, {0.25, 90, true}, {16, 140, false}});
    CHECK(f.history() == ++n);
    // The first point does not move; a click alone moves nothing.
    const auto count = f.commands.size();
    f.drag(f.at(0.05, 42), f.at(4.05, 42));
    f.click(f.at(16.2, 42));
    CHECK(f.commands.size() == count);
    CHECK(f.history() == n);
    // Dropped onto another point: that one gives way.
    f.drag(f.at(16.2, 42), f.at(0.45, 42));
    CHECK(points() == Points{{0, 120, false}, {0.25, 140, false}});
    CHECK(f.history() == ++n);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: key changes show in the meter half; a double-click or the menu edits them") {
    RulerFixture f;
    auto rightClick = [&](ui::Point p) {
        ui::PointerEvent e;
        e.type = Pointer::Down;
        e.pos = p;
        e.button = 3;
        f.root->pointer(e);
        e.type = Pointer::Up;
        f.root->pointer(e);
        f.root->frame(false);
    };
    auto menuRows = [&] {
        std::vector<std::string> rows;
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        for (const ui::MenuItem& m : ui::menuItems(*menu)) rows.push_back(m.label);
        return rows;
    };
    auto pick = [&](int row) {  // menu rows are 26 px
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        const ui::Point p{menu->bounds().x + 30,
                          menu->bounds().y + static_cast<float>(row) * 26 + 13};
        f.pointer(Pointer::Move, p);
        f.pointer(Pointer::Down, p);
        f.pointer(Pointer::Up, p);
        f.sync();
    };
    auto keyAt = [&](double beat) {
        for (const auto& e : f.app->head().context)
            if (e.value->type == model::ContextType::Key && e.value->beat == beat)
                return e.value->tonic + " " + e.value->scale;
        return std::string("none");
    };
    f.exec("timesig.set", json::parse(R"({"bar": 3, "meter": "3/4"})").value());  // beat 8
    f.exec("key.set", json::parse(R"({"at": 0, "tonic": "F", "scale": "major"})").value());
    f.exec("key.set", json::parse(R"({"at": 4, "tonic": "A", "scale": "minor"})").value());
    f.exec("key.set", json::parse(R"({"at": 8, "tonic": "D", "scale": "dorian"})").value());
    CHECK(f.view->rulerStats().keyLabels ==
          std::vector<std::string>{"F major", "A minor", "D dorian"});
    auto n = f.history();
    // A key change on its own tick: a double-click edits it.
    f.click(f.at(4.4, 55), 0, 2);
    REQUIRE(f.root->find("ruler-key"));
    CHECK(f.root->find("ruler-key")->valueText() == "A minor");
    f.submit("Eb harmonic minor");
    CHECK(keyAt(4) == "Eb harmonic_minor");
    CHECK(f.history() == ++n);
    // One that shares the meter change's beat follows its label: the label is
    // the key's, the meter's own flag still the meter's.
    f.click(f.at(8.85, 55), 0, 2);
    REQUIRE(f.root->find("ruler-key"));
    f.submit("E phrygian");
    CHECK(keyAt(8) == "E phrygian");
    CHECK(f.history() == ++n);
    f.click(f.at(8.05, 55), 0, 2);
    REQUIRE(f.root->find("ruler-meter"));
    f.root->closePopups();
    // Text that is not a key: an error, and the field stays for a fix.
    f.click(f.at(4.4, 55), 0, 2);
    REQUIRE(f.root->find("ruler-key"));
    f.root->frame(false);
    f.root->text("Gmajor");
    f.root->key(SDLK_RETURN);
    CHECK(f.root->popupOpen());
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "key.text");
    f.errors.clear();
    f.root->closePopups();
    CHECK(f.history() == n);
    // The menu: Change key…, Delete key change on a flag, then the other
    // creation rows; Key change here… elsewhere.
    rightClick(f.at(4.4, 55));
    CHECK(menuRows() == std::vector<std::string>{"Change key\u2026", "Delete key change", "",
                                                 "Add chord here\u2026", "Tempo change here\u2026",
                                                 "Meter change here\u2026", "Add region here\u2026",
                                                 "Add marker here\u2026"});
    pick(1);
    CHECK(keyAt(4) == "none");
    CHECK(f.history() == ++n);
    rightClick(f.at(14.1, 55));
    CHECK(menuRows() == std::vector<std::string>{"Add chord here\u2026", "Key change here\u2026",
                                                 "Tempo change here\u2026",
                                                 "Meter change here\u2026", "Add region here\u2026",
                                                 "Add marker here\u2026"});
    pick(1);
    REQUIRE(f.root->find("ruler-key"));
    CHECK(f.root->find("ruler-key")->valueText() == "E phrygian");  // the key holding there
    f.submit("G major");
    CHECK(keyAt(14) == "G major");  // on the grid
    CHECK(f.history() == ++n);
    CHECK(f.view->rulerStats().keyLabels ==
          std::vector<std::string>{"F major", "E phrygian", "G major"});
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: the chord row shows with the first chord; its cells edit, move and delete") {
    RulerFixture f;
    auto rightClick = [&](ui::Point p) {
        ui::PointerEvent e;
        e.type = Pointer::Down;
        e.pos = p;
        e.button = 3;
        f.root->pointer(e);
        e.type = Pointer::Up;
        f.root->pointer(e);
        f.root->frame(false);
    };
    auto menuRows = [&] {
        std::vector<std::string> rows;
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        for (const ui::MenuItem& m : ui::menuItems(*menu)) rows.push_back(m.label);
        return rows;
    };
    auto pick = [&](int row) {  // menu rows are 26 px
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        const ui::Point p{menu->bounds().x + 30,
                          menu->bounds().y + static_cast<float>(row) * 26 + 13};
        f.pointer(Pointer::Move, p);
        f.pointer(Pointer::Down, p);
        f.pointer(Pointer::Up, p);
        f.sync();
    };
    auto chords = [&] {
        std::map<double, std::string> out;
        for (const auto& e : f.app->head().context)
            if (e.value->type == model::ContextType::Chord) out[e.value->beat] = e.value->symbol;
        return out;
    };
    using Chords = std::map<double, std::string>;
    // Hidden until the project has a chord: the standard height.
    CHECK_FALSE(f.view->chordRowShown());
    CHECK(f.view->ruler().bounds().h == doctest::Approx(88));
    f.exec("chord.set", json::parse(R"({"at": 4, "symbol": "Am7"})").value());
    REQUIRE(f.view->chordRowShown());
    CHECK(f.view->ruler().bounds().h == doctest::Approx(106));
    CHECK(f.view->lanesRect().y ==
          doctest::Approx(static_cast<double>(f.view->ruler().bounds().bottom())));
    CHECK(f.view->rulerStats().chordLabels == std::vector<std::string>{"Am7"});
    constexpr float kRow = 81;  // the chord row: 72 to 90
    auto n = f.history();
    // A double-click on empty space in the row (before the first chord) adds nothing.
    f.click(f.at(2.1, kRow), 0, 2);
    CHECK_FALSE(f.root->popupOpen());
    CHECK(chords() == Chords{{4, "Am7"}});
    CHECK(f.history() == n);
    // Edit chord… on its name edits it.
    f.rightClick(f.at(4.2, kRow));
    f.pickRow("Edit chord\u2026");
    REQUIRE(f.root->find("chord-field"));
    CHECK(f.root->find("chord-field")->valueText() == "Am7");
    f.submit("Dmin7");
    CHECK(chords() == Chords{{4, "Dm7"}});  // stored canonical
    CHECK(f.history() == ++n);
    // Add chord here… inside its cell.
    f.rightClick(f.at(10.1, kRow));
    f.pickRow("Add chord here\u2026");
    REQUIRE(f.root->find("chord-field"));
    CHECK(f.root->find("chord-field")->valueText().empty());
    f.submit("G7");
    CHECK(chords() == Chords{{4, "Dm7"}, {10, "G7"}});  // on the grid
    CHECK(f.history() == ++n);
    // Tab writes the chord and moves the field to the next bar.
    f.rightClick(f.at(16.1, 98));  // the marker row
    f.pickRow("Add chord here\u2026");
    f.root->frame(false);
    f.root->text("C");
    f.root->key(SDLK_TAB);
    f.sync();
    CHECK(chords() == Chords{{4, "Dm7"}, {10, "G7"}, {16, "C"}});
    REQUIRE(f.root->find("chord-field"));
    f.submit("F");
    CHECK(chords() == Chords{{4, "Dm7"}, {10, "G7"}, {16, "C"}, {20, "F"}});  // bar 6
    CHECK(f.history() == (n += 2));
    // A symbol the grammar refuses: its message, and the field stays.
    f.rightClick(f.at(18.1, 98));
    f.pickRow("Add chord here\u2026");
    f.root->frame(false);
    f.root->text("H7");
    f.root->key(SDLK_RETURN);
    CHECK(f.root->popupOpen());
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "chord.bad_root");
    f.errors.clear();
    f.root->closePopups();
    // A drag on a chord's start moves it, one undo step.
    f.drag(f.at(10.05, kRow), f.at(12.05, kRow));
    CHECK(chords() == Chords{{4, "Dm7"}, {12, "G7"}, {16, "C"}, {20, "F"}});
    CHECK(f.history() == ++n);
    // The menu on a chord: Edit chord…, Delete chord, then Key change here…
    // (at its beat) and the other creation rows.
    rightClick(f.at(4.2, kRow));
    CHECK(menuRows() == std::vector<std::string>{"Edit chord\u2026", "Delete chord", "",
                                                 "Key change here\u2026", "Tempo change here\u2026",
                                                 "Meter change here\u2026", "Add region here\u2026",
                                                 "Add marker here\u2026"});
    pick(1);
    CHECK(chords() == Chords{{12, "G7"}, {16, "C"}, {20, "F"}});
    CHECK(f.history() == ++n);
    // Inside a cell, away from its name: Add chord here…, No chord from here.
    rightClick(f.at(13.5, kRow));
    CHECK(menuRows() == std::vector<std::string>{"Add chord here\u2026", "No chord from here",
                                                 "Key change here\u2026", "Tempo change here\u2026",
                                                 "Meter change here\u2026", "Add region here\u2026",
                                                 "Add marker here\u2026"});
    pick(1);
    CHECK(chords() == Chords{{12, "G7"}, {13.5, ""}, {16, "C"}, {20, "F"}});
    CHECK(f.history() == ++n);
    CHECK(f.view->rulerStats().chordLabels == std::vector<std::string>{"G7", "C", "F"});
    // A name too long for its cell ends in an ellipsis; no glyph is cut.
    const double pxPerBeat = static_cast<double>(f.at(17).x - f.at(16).x);
    const double narrow = 16 + 30 / pxPerBeat;  // a cell 30 units wide
    f.exec("chord.set", json::parse(R"({"at": 16, "symbol": "C#m7b5"})").value());
    f.exec("chord.set",
           json::parse(R"({"at": )" + json::formatDouble(narrow) + R"(, "symbol": "G"})").value());
    f.sync();
    {
        const auto& labels = f.view->rulerStats().chordLabels;
        REQUIRE(labels.size() == 4);
        CHECK(labels[1] != "C#m7b5");
        CHECK(labels[1].rfind("C", 0) == 0);
        CHECK(labels[1].ends_with("\u2026"));
    }
    f.exec("chord.remove", json::parse(R"({"at": )" + json::formatDouble(narrow) + "}").value());
    // With no chord left the row hides again.
    for (double at : {12.0, 13.5, 16.0, 20.0})
        f.exec("chord.remove", json::parse(R"({"at": )" + json::formatDouble(at) + "}").value());
    CHECK_FALSE(f.view->chordRowShown());
    CHECK(f.view->ruler().bounds().h == doctest::Approx(88));
    // View > Chords chooses for the project; the UI file keeps the choice.
    f.view->setChordRow(true);
    f.sync();
    CHECK(f.view->chordRowShown());
    CHECK(f.view->ruler().bounds().h == doctest::Approx(106));
    const json::Value saved = f.view->saveLayout();
    REQUIRE(saved.find("chords"));
    CHECK(saved.find("chords")->asBool());
    f.view->loadLayout(json::Value::object());  // a project that never chose
    f.sync();
    CHECK_FALSE(f.view->chordRowShown());
    f.view->loadLayout(saved);
    f.sync();
    CHECK(f.view->chordRowShown());
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: a right-click deletes a tempo change, a meter change, a region or a marker") {
    RulerFixture f;
    auto rightClick = [&](ui::Point p) {
        ui::PointerEvent e;
        e.type = Pointer::Down;
        e.pos = p;
        e.button = 3;
        f.root->pointer(e);
        e.type = Pointer::Up;
        f.root->pointer(e);
        f.root->frame(false);
    };
    auto pick = [&](int row) {  // menu rows are 26 px
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        const ui::Point p{menu->bounds().x + 30,
                          menu->bounds().y + static_cast<float>(row) * 26 + 13};
        f.pointer(Pointer::Move, p);
        f.pointer(Pointer::Down, p);
        f.pointer(Pointer::Up, p);
        f.sync();
    };
    f.exec(
        "tempo.set",
        json::parse(R"({"points": [{"beat": 0, "bpm": 120}, {"beat": 16, "bpm": 90}]})").value());
    f.exec("timesig.set", json::parse(R"({"bar": 3, "meter": "3/4"})").value());
    f.exec("marker.add", json::parse(R"({"pos": 4, "name": "Verse"})").value());
    f.exec("region.add", json::parse(R"({"start": 8, "end": 12, "name": "Hook"})").value());
    auto n = f.history();
    // The tempo half of the tempo row: Edit tempo…, Delete tempo change.
    rightClick(f.at(16.2, 41));
    CHECK(f.menuRows() == std::vector<std::string>{
                              "Edit tempo\u2026", "Delete tempo change", "", "Add chord here\u2026",
                              "Key change here\u2026", "Meter change here\u2026",
                              "Add region here\u2026", "Add marker here\u2026"});
    pick(1);
    CHECK(f.app->head().timeMap->tempo().size() == 1);
    CHECK(f.history() == ++n);
    rightClick(f.at(0.2, 41));  // the first point stays (its item is disabled)
    pick(1);
    CHECK(f.app->head().timeMap->tempo().size() == 1);
    CHECK(f.history() == n);
    f.root->closePopups();
    // Edit tempo… opens its BPM field.
    rightClick(f.at(0.2, 41));
    pick(0);
    REQUIRE(f.root->find("ruler-bpm"));
    CHECK(f.root->find("ruler-bpm")->valueText() == "120.0");
    f.submit("128");
    CHECK(f.app->head().timeMap->tempo()[0].bpm == 128);
    CHECK(f.history() == ++n);
    // The meter half.
    rightClick(f.at(8.2, 55));
    pick(1);
    CHECK(f.app->head().timeMap->meter().size() == 1);
    CHECK(f.history() == ++n);
    // Regions and markers: Rename…, Delete.
    rightClick(f.at(10, 64));
    pick(1);
    CHECK(f.app->head().regions.size() == 0);
    rightClick(f.at(4.2, 78));
    pick(1);
    CHECK(f.app->head().markers.size() == 0);
    CHECK(f.history() == n + 2);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: a drag in the time row sets the punch range; the menu copies ranges") {
    RulerFixture f;
    const auto n = f.history();
    // Bars 2-3 at 120 BPM: 2 s .. 6 s; the time row is y 22..37.
    f.drag(f.at(4.0, 30), f.at(12.0, 30));
    auto punch = f.app->punch();
    CHECK(punch.enabled);  // a new punch range is meant to be used
    CHECK(punch.start == doctest::Approx(2.0));
    CHECK(punch.end == doctest::Approx(6.0));
    CHECK(f.view->punchEnd() == doctest::Approx(6.0));
    CHECK_FALSE(f.app->loop().end > f.app->loop().start);  // the loop is untouched
    // Its right edge moves it.
    f.drag(f.at(12.0, 30), f.at(16.0, 30));
    CHECK(f.app->punch().end == doctest::Approx(8.0));
    CHECK(f.app->punch().start == doctest::Approx(2.0));
    // A bars-row drag still sets the loop.
    f.drag(f.at(16.0, 10), f.at(20.0, 10));
    CHECK(f.app->loop().start == doctest::Approx(8.0));
    CHECK(f.app->loop().end == doctest::Approx(10.0));
    // Right-click in the time row: "Punch range = loop range" (row 2).
    ui::PointerEvent e;
    e.type = Pointer::Down;
    e.pos = f.at(1.0, 30);
    e.button = 3;
    f.root->pointer(e);
    e.type = Pointer::Up;
    f.root->pointer(e);
    f.root->frame(false);
    ui::Node* menu = f.root->find("ruler.menu");
    REQUIRE(menu);
    const ui::Point row{menu->bounds().x + 30, menu->bounds().y + 2 * 26 + 13};
    f.pointer(Pointer::Move, row);
    f.pointer(Pointer::Down, row);
    f.pointer(Pointer::Up, row);
    f.sync();
    punch = f.app->punch();
    CHECK(punch.start == doctest::Approx(8.0));
    CHECK(punch.end == doctest::Approx(10.0));
    CHECK(punch.enabled);
    CHECK(f.history() == n);  // transport state, never an undo step
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: an edge dragged onto the other removes a range; the menu deletes ranges") {
    RulerFixture f;
    // A punch range at 2 s .. 6 s turns punch on; its left edge dragged past
    // its right one removes it and turns punch off.
    f.drag(f.at(4.0, 30), f.at(12.0, 30));
    REQUIRE(f.app->punch().enabled);
    f.drag(f.at(4.0, 30), f.at(16.0, 30));
    CHECK_FALSE(f.app->punch().enabled);
    CHECK_FALSE(f.app->punch().end > f.app->punch().start);
    CHECK_FALSE(f.view->punchEnd() > f.view->punchStart());
    // Right-click in the ruler: Delete loop (row 4), Delete punch (row 5),
    // Delete loop and punch (row 6).
    const auto choose = [&](int index) {
        ui::PointerEvent e;
        e.type = Pointer::Down;
        e.pos = f.at(1.0, 30);
        e.button = 3;
        f.root->pointer(e);
        e.type = Pointer::Up;
        f.root->pointer(e);
        f.root->frame(false);
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        const ui::Point row{menu->bounds().x + 30, menu->bounds().y + index * 26.0f + 13};
        f.pointer(Pointer::Move, row);
        f.pointer(Pointer::Down, row);
        f.pointer(Pointer::Up, row);
        f.sync();
    };
    f.loop(2, 4, true);
    f.drag(f.at(4.0, 30), f.at(12.0, 30));
    choose(5);
    CHECK_FALSE(f.app->punch().enabled);
    CHECK_FALSE(f.app->punch().end > f.app->punch().start);
    CHECK(f.app->loop().enabled);  // the loop is untouched
    choose(4);
    CHECK_FALSE(f.app->loop().enabled);
    CHECK_FALSE(f.app->loop().end > f.app->loop().start);
    f.loop(2, 4, true);
    f.drag(f.at(4.0, 30), f.at(12.0, 30));
    choose(6);
    CHECK_FALSE(f.app->loop().end > f.app->loop().start);
    CHECK_FALSE(f.app->punch().enabled);
    CHECK_FALSE(f.app->punch().end > f.app->punch().start);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: the key that holds at the view's left edge names itself there") {
    // gui.md §4.3: a key change scrolled out of view, its key still holding.
    RulerFixture f;
    f.exec("key.set", json::parse(R"({"at": 0, "tonic": "F", "scale": "major"})").value());
    f.exec("key.set", json::parse(R"({"at": 16, "tonic": "A", "scale": "minor"})").value());
    const auto& stats = f.view->rulerStats();
    const float left = f.view->ruler().bounds().x;
    auto scrollTo = [&](double beat) {
        auto v = f.view->viewport();
        v.startSeconds = f.app->head().timeMap->secondsAt(beat);
        f.view->setViewport(v);
        f.sync();
    };
    // At bar 3, F major (from bar 1) holds: named at the edge, then A minor.
    scrollTo(8);
    REQUIRE(stats.keyLabels == std::vector<std::string>{"F major", "A minor"});
    CHECK(stats.keyLabelXs[0] == doctest::Approx(static_cast<double>(left) + 3));
    CHECK(stats.keyLabelXs[1] == doctest::Approx(static_cast<double>(f.at(16).x) + 3));
    // At bar 7 only A minor holds; F major is not drawn.
    scrollTo(24);
    REQUIRE(stats.keyLabels == std::vector<std::string>{"A minor"});
    CHECK(stats.keyLabelXs[0] == doctest::Approx(static_cast<double>(left) + 3));
    // A change exactly at the edge is drawn as a flag, not as held.
    scrollTo(16);
    CHECK(stats.keyLabels == std::vector<std::string>{"A minor"});
}

TEST_CASE("ruler: the last chord holds to the project's end and keeps its name in view") {
    // gui.md §4.3: as the engine holds it, drawn as the other chords.
    RulerFixture f;
    f.exec("track.add", json::parse(R"({"type":"channel","name":"Keys"})").value());
    f.exec("chord.set", json::parse(R"({"at": 0, "symbol": "C"})").value());
    f.exec("chord.set", json::parse(R"({"at": 16, "symbol": "G"})").value());
    // The project ends at bar 9: an item over bars 1 to 8.
    f.exec("item.add",
           json::parse(R"({"track":"tr_1","position":0,"notation":"voice k; 1: C4:w; 8: C4:w"})")
               .value());
    auto v = f.view->viewport();
    v.pixelsPerSecond = 20;  // 10 px a beat: bars 1 to 25 in view
    v.startSeconds = 0;
    f.view->setViewport(v);
    f.sync();
    const auto& stats = f.view->rulerStats();
    CHECK(stats.chordLabels == std::vector<std::string>{"C", "G"});
    REQUIRE(stats.chordSpans.size() == 2);
    const float projectEnd = f.view->xAt(f.app->head().timeMap->secondsAt(32));
    CHECK(stats.chordSpans[1].second ==
          doctest::Approx(static_cast<double>(projectEnd) - 1).epsilon(0.01));
    // Scrolled to bar 7, G began left of the view: it still says so.
    v.startSeconds = f.app->head().timeMap->secondsAt(24);
    f.view->setViewport(v);
    f.sync();
    CHECK(stats.chordLabels == std::vector<std::string>{"G"});
    REQUIRE(stats.chordLabelXs.size() == 1);
    CHECK(stats.chordLabelXs[0] >= f.view->ruler().bounds().x);  // drawn where it is seen
}

TEST_CASE("ruler: a key change's flag drags to another beat; Alt-drag copies a chord") {
    RulerFixture f;
    auto keys = [&] {
        std::map<double, std::string> out;
        for (const auto& e : f.app->head().context)
            if (e.value->type == model::ContextType::Key)
                out[e.value->beat] = e.value->tonic + " " + e.value->scale;
        return out;
    };
    auto chords = [&] {
        std::map<double, std::string> out;
        for (const auto& e : f.app->head().context)
            if (e.value->type == model::ContextType::Chord) out[e.value->beat] = e.value->symbol;
        return out;
    };
    using Points = std::map<double, std::string>;
    f.exec("key.set", json::parse(R"({"at": 0, "tonic": "F", "scale": "major"})").value());
    f.exec("key.set", json::parse(R"({"at": 4, "tonic": "A", "scale": "minor"})").value());
    auto n = f.history();
    // A drag on its flag moves it on the grid, keeping its key: one undo step.
    f.drag(f.at(4.4, 55), f.at(6.4, 55));
    CHECK(keys() == Points{{0, "F major"}, {6, "A minor"}});
    CHECK(f.history() == ++n);
    // A click alone moves nothing; a double-click still edits it.
    f.click(f.at(6.4, 55));
    CHECK(f.history() == n);
    f.click(f.at(6.4, 55), 0, 2);
    REQUIRE(f.root->find("ruler-key"));
    f.root->closePopups();
    // The chord row: a drag moves a chord, Alt-drag leaves it and copies it.
    f.exec("chord.set", json::parse(R"({"at": 4, "symbol": "Am7"})").value());
    n = f.history();
    constexpr float kRow = 81;  // the chord row: 72 to 90
    f.drag(f.at(4.05, kRow), f.at(8.05, kRow), ui::kAlt);
    CHECK(chords() == Points{{4, "Am7"}, {8, "Am7"}});
    CHECK(f.history() == ++n);
    f.drag(f.at(8.05, kRow), f.at(12.05, kRow));
    CHECK(chords() == Points{{4, "Am7"}, {12, "Am7"}});
    CHECK(f.history() == ++n);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: a section's menu captures it as a launcher scene; a refusal says why") {
    RulerFixture f;
    auto rightClick = [&](ui::Point p) {
        ui::PointerEvent e;
        e.type = Pointer::Down;
        e.pos = p;
        e.button = 3;
        f.root->pointer(e);
        e.type = Pointer::Up;
        f.root->pointer(e);
        f.root->frame(false);
    };
    auto menuRows = [&] {
        std::vector<std::string> rows;
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        for (const ui::MenuItem& m : ui::menuItems(*menu)) rows.push_back(m.label);
        return rows;
    };
    auto pick = [&](int row) {  // menu rows are 26 px
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        const ui::Point p{menu->bounds().x + 30,
                          menu->bounds().y + static_cast<float>(row) * 26 + 13};
        f.pointer(Pointer::Move, p);
        f.pointer(Pointer::Down, p);
        f.pointer(Pointer::Up, p);
        f.sync();
    };
    f.exec("track.add", json::parse(R"({"type": "channel", "name": "Bass"})").value());
    f.exec("region.add", json::parse(R"({"start": 0, "end": 4, "name": "Verse"})").value());
    f.exec("region.add", json::parse(R"({"start": 8, "end": 12, "name": "Gap"})").value());
    // An empty section refuses, and says so.
    rightClick(f.at(10, 64));
    CHECK(menuRows() ==
          std::vector<std::string>{"Rename region…", "Delete region", "Capture as scene", "",
                                   "Add chord here…", "Key change here…", "Tempo change here…",
                                   "Meter change here…", "Add region here…", "Add marker here…"});
    pick(2);
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "scene.capture.empty");
    // Named as the launcher's refusals are (views::objectNames), not by id.
    CHECK(f.errors[0].message.starts_with("Gap ("));
    CHECK(f.errors[0].message.find("rg_") == std::string::npos);
    f.errors.clear();
    CHECK(f.app->head().scenes.size() == 0);
    // With an item filling it: a scene named after it, one clip.
    std::string track;
    for (const auto& e : f.app->head().tracks)
        if (e.value->type == model::StripType::Channel) track = e.id.str();
    f.exec("item.add", json::parse(R"({"track": ")" + track +
                                   R"(", "position": 0, "notation": "voice b; 1: C2:w"})")
                           .value());
    const auto n = f.history();
    rightClick(f.at(2, 64));
    pick(2);
    REQUIRE(f.app->head().scenes.size() == 1);
    CHECK(f.app->head().scenes.begin()->value->name == "Verse");
    CHECK(f.app->head().clips.size() == 1);
    CHECK(f.history() == n + 1);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: a right-click anywhere below the time row adds a chord, key, region or marker") {
    RulerFixture f;
    auto rightClick = [&](ui::Point p) {
        ui::PointerEvent e;
        e.type = Pointer::Down;
        e.pos = p;
        e.button = 3;
        f.root->pointer(e);
        e.type = Pointer::Up;
        f.root->pointer(e);
        f.root->frame(false);
    };
    auto menuRows = [&] {
        std::vector<std::string> rows;
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        for (const ui::MenuItem& m : ui::menuItems(*menu)) rows.push_back(m.label);
        return rows;
    };
    auto pick = [&](const std::string& label) {  // menu rows are 26 px
        INFO("pick " << label);
        ui::Node* menu = f.root->find("ruler.menu");
        REQUIRE(menu);
        int row = -1, i = 0;
        for (const ui::MenuItem& m : ui::menuItems(*menu)) {
            if (m.label == label) row = i;
            ++i;
        }
        REQUIRE(row >= 0);
        const ui::Point p{menu->bounds().x + 30,
                          menu->bounds().y + static_cast<float>(row) * 26 + 13};
        f.pointer(Pointer::Move, p);
        f.pointer(Pointer::Down, p);
        f.pointer(Pointer::Up, p);
        f.sync();
    };
    const std::vector<std::string> create{"Add chord here…",    "Key change here…",
                                          "Tempo change here…", "Meter change here…",
                                          "Add region here…",   "Add marker here…"};
    // Without the chord row: empty space in the tempo half (41), the meter
    // half (55), the region row (64) and the marker row (78).
    REQUIRE_FALSE(f.view->chordRowShown());
    for (const float y : {41.0f, 55.0f, 64.0f, 78.0f}) {
        INFO("row y " << y);
        rightClick(f.at(6.1, y));
        CHECK(menuRows() == create);
        f.root->closePopups();
    }
    // The loop and punch rows keep their own menu.
    rightClick(f.at(6.1, 10));
    CHECK(menuRows().front() == "Loop on");
    f.root->closePopups();
    auto n = f.history();
    // Add marker here…: a name field at the pointer, filled and selected;
    // Return adds it at the grid beat.
    rightClick(f.at(6.1, 64));
    pick("Add marker here…");
    REQUIRE(f.root->find("ruler-marker-name"));
    CHECK(f.root->find("ruler-marker-name")->valueText() == "Marker 1");
    f.root->frame(false);
    f.root->key(SDLK_RETURN);
    f.sync();
    REQUIRE(f.app->head().markers.size() == 1);
    CHECK(f.app->head().markers.begin()->value->pos == doctest::Approx(6.0));
    CHECK(f.app->head().markers.begin()->value->name == "Marker 1");
    CHECK(f.history() == ++n);
    CHECK(f.commands.back() == "marker.add");
    // Named in the field; the next default skips a name taken.
    rightClick(f.at(9.9, 78));
    pick("Add marker here…");
    REQUIRE(f.root->find("ruler-marker-name"));
    CHECK(f.root->find("ruler-marker-name")->valueText() == "Marker 2");
    f.submit("Bridge");
    REQUIRE(f.app->head().markers.size() == 2);
    bool bridge = false;
    for (const auto& e : f.app->head().markers)
        bridge = bridge || (e.value->name == "Bridge" && e.value->pos == 10.0);
    CHECK(bridge);
    CHECK(f.history() == ++n);
    // Add region here…: four bars from the bar under the pointer.
    rightClick(f.at(6.1, 41));
    pick("Add region here…");
    REQUIRE(f.root->find("ruler-region-name"));
    CHECK(f.root->find("ruler-region-name")->valueText() == "Region 1");
    f.submit("Verse");
    REQUIRE(f.app->head().regions.size() == 1);
    {
        const auto& rg = *f.app->head().regions.begin()->value;
        CHECK(rg.name == "Verse");
        CHECK(rg.start == doctest::Approx(4.0));  // bar 2
        CHECK(rg.end == doctest::Approx(20.0));   // bar 6
    }
    CHECK(f.commands.back() == "region.add");
    CHECK(f.history() == ++n);
    // Inside the loop range, over the loop range.
    f.loop(16, 20, false);
    n = f.history();
    rightClick(f.at(17.3, 55));
    pick("Add region here…");
    f.submit("Hook");
    REQUIRE(f.app->head().regions.size() == 2);
    bool hook = false;
    for (const auto& e : f.app->head().regions)
        hook = hook || (e.value->name == "Hook" && e.value->start == 16.0 && e.value->end == 20.0);
    CHECK(hook);
    CHECK(f.history() == ++n);
    // On a region or a marker: its own rows first, then the creation rows.
    rightClick(f.at(17.3, 64));
    CHECK(menuRows() ==
          std::vector<std::string>{"Rename region…", "Delete region", "Capture as scene", "",
                                   "Add chord here…", "Key change here…", "Tempo change here…",
                                   "Meter change here…", "Add region here…", "Add marker here…"});
    f.root->closePopups();
    rightClick(f.at(10.1, 78));
    CHECK(menuRows() == std::vector<std::string>{"Rename marker…", "Delete marker", "",
                                                 "Add chord here…", "Key change here…",
                                                 "Tempo change here…", "Meter change here…",
                                                 "Add region here…", "Add marker here…"});
    pick("Delete marker");
    CHECK(f.app->head().markers.size() == 1);
    CHECK(f.history() == ++n);
    // Add chord here… from the marker row while the chord row is hidden:
    // the chord field at the grid beat; the row then shows.
    rightClick(f.at(12.1, 78));
    pick("Add chord here…");
    REQUIRE(f.root->find("chord-field"));
    f.submit("Am7");
    bool chord = false;
    for (const auto& e : f.app->head().context)
        chord = chord || (e.value->type == model::ContextType::Chord && e.value->beat == 12.0 &&
                          e.value->symbol == "Am7");
    CHECK(chord);
    CHECK(f.history() == ++n);
    REQUIRE(f.view->chordRowShown());
    // With the chord row shown, the region row (64), the chord row's empty
    // space (81) and the marker row (now 96) offer the same rows.
    for (const float y : {64.0f, 81.0f, 96.0f}) {
        INFO("row y " << y);
        rightClick(f.at(2.1, y));
        CHECK(menuRows() == create);
        f.root->closePopups();
    }
    // Key change here… from the region row: key.set at the grid beat.
    rightClick(f.at(2.1, 64));
    pick("Key change here…");
    REQUIRE(f.root->find("ruler-key"));
    f.submit("D dorian");
    bool key = false;
    for (const auto& e : f.app->head().context)
        key = key || (e.value->type == model::ContextType::Key && e.value->beat == 2.0 &&
                      e.value->tonic == "D");
    CHECK(key);
    CHECK(f.history() == ++n);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: the menu adds tempo and meter changes from any row below the time row") {
    RulerFixture f;
    auto n = f.history();
    // Tempo change here… from the region row: at the grid beat, the tempo there.
    f.rightClick(f.at(6.1, 64));
    f.pickRow("Tempo change here…");
    REQUIRE(f.root->find("ruler-bpm"));
    CHECK(f.root->find("ruler-bpm")->valueText() == "120.0");
    f.submit("96");
    REQUIRE(f.app->head().timeMap->tempo().size() == 2);
    CHECK(f.app->head().timeMap->tempo()[1].beat == 6);
    CHECK(f.app->head().timeMap->tempo()[1].bpm == 96);
    CHECK(f.history() == ++n);
    // Meter change here… from the marker row: at the bar under the pointer.
    f.rightClick(f.at(13.0, 78));
    f.pickRow("Meter change here…");
    REQUIRE(f.root->find("ruler-meter"));
    f.submit("6/8");
    REQUIRE(f.app->head().timeMap->meter().size() == 2);
    CHECK(f.app->head().timeMap->meter()[1].bar == 4);  // beats 12..16
    CHECK(f.app->head().timeMap->meter()[1].numerator == 6);
    CHECK(f.history() == ++n);
    CHECK(f.errors.empty());
}

TEST_CASE("ruler: a double-click in a chord ends it there; its whole cell drags it") {
    RulerFixture f;
    using Chords = std::map<double, std::string>;
    f.exec("chord.set", json::parse(R"({"at": 4, "symbol": "Am7"})").value());
    f.exec("chord.set", json::parse(R"({"at": 12, "symbol": "G7"})").value());
    constexpr float kRow = 81;  // the chord row: 72 to 90
    auto n = f.history();
    // Past its start: No chord from here, at the grid beat; no field.
    f.click(f.at(9.1, kRow), 0, 2);
    CHECK_FALSE(f.root->popupOpen());
    CHECK(f.chords() == Chords{{4, "Am7"}, {9, ""}, {12, "G7"}});
    CHECK(f.history() == ++n);
    CHECK(f.commands.back() == "chord.set");
    // On its start (on the grid): the chord stays.
    f.click(f.at(4.05, kRow), 0, 2);
    CHECK_FALSE(f.root->popupOpen());
    CHECK(f.chords() == Chords{{4, "Am7"}, {9, ""}, {12, "G7"}});
    CHECK(f.history() == n);
    // After the cut, in the gap: nothing is added.
    f.click(f.at(10.6, kRow), 0, 2);
    CHECK(f.chords() == Chords{{4, "Am7"}, {9, ""}, {12, "G7"}});
    CHECK(f.history() == n);
    // A press in the middle of a cell drags the chord by the pointer's
    // travel, not to the pointer: Am7 from 4 by 1.5 beats.
    f.drag(f.at(7.2, kRow), f.at(8.7, kRow));
    CHECK(f.chords() == Chords{{5.5, "Am7"}, {9, ""}, {12, "G7"}});
    CHECK(f.history() == ++n);
    // Alt: a copy lands, the chord stays.
    f.drag(f.at(14.3, kRow), f.at(16.3, kRow), ui::kAlt);
    CHECK(f.chords() == Chords{{5.5, "Am7"}, {9, ""}, {12, "G7"}, {14, "G7"}});
    CHECK(f.history() == ++n);
    // The no-chord tick drags its cut-off point.
    f.drag(f.at(9.0, kRow), f.at(10.0, kRow));
    CHECK(f.chords() == Chords{{5.5, "Am7"}, {10, ""}, {12, "G7"}, {14, "G7"}});
    CHECK(f.history() == ++n);
    CHECK(f.errors.empty());
}
