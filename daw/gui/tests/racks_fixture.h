// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window with an engine and the stock modules, and what its tests
// share.
#pragma once
#include <doctest/doctest.h>

#include <algorithm>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>

#include "app_actions.h"
#include "floating_panel.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "product_fixture.h"
#include "rack_device.h"
#include "rack_plugin_params.h"
#include "rack_window.h"
#include "supple/gui/window.h"
#include "supple/script_compiler.hpp"
#include "supple/script_module.h"
#include "supple/ui/canvas.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/views/track_layout.h"
#include "ui_driver.h"

namespace supple::gui::test::racks_window {

// Two module types of the test's own, compiled by the JIT, so the faces
// show every kind of control whatever the stock modules become.
constexpr const char* kOsc = R"(#include <supple/script.h>
struct Osc : Module {
    static constexpr ModuleInfo info = {.name = "Osc", .id = "com.example.test.osc",
        .description = "A test oscillator.", .tags = {"oscillator"}};
    Input pitch = pitchIn("Pitch").help("1 per octave.");
    Input fm = cvIn("FM").help("Frequency modulation.");
    Input sync = gateIn("Sync").help("Restarts the cycle.");
    Param tune = semitones("Tune", -24, 24, 0).help("Coarse.");
    Param fine = cents("Fine", -100, 100, 12).help("Fine.");
    Param shape = choice("Shape", {"Sine", "Triangle", "Saw", "Square"}, 2).help("The wave.");
    Param level = percent("Level", 80).help("Output level.");
    Output out = audioOut("Out").help("The wave.");
    Output sub = audioOut("Sub").help("An octave down.");
    double phase = 0;
    void process(int frames) {
        for (int i = 0; i < frames; ++i) {
            phase += 220.0 * pow(2.0, pitch[0][i]) / sampleRate();
            if (phase >= 1) phase -= 1;
            out[0][i] = (2 * phase - 1) * level.at(i);
            sub[0][i] = phase < 0.5 ? 0.5 : -0.5;
        }
    }
};
)";

constexpr const char* kScope = R"(#include <supple/script.h>
struct Scope : Module {
    static constexpr ModuleInfo info = {.name = "Scope", .id = "com.example.test.scope",
        .description = "A test display.", .tags = {"utility", "visual"}};
    Input in = audioIn("In").help("What it shows.");
    Param time = milliseconds("Time", 1, 1000, 20).help("The window.");
    Param hold = toggle("Hold", false).help("Freezes it.");
    Output out = audioOut("Thru").help("The input.");
    SharedArray<float, 64> wave;
    int at = 0;
    void process(int frames) {
        for (int i = 0; i < frames; ++i) {
            out[0][i] = in[0][i];
            wave[at] = float(in[0][i]);
            at = (at + 1) % 64;
        }
    }
    void draw(Canvas& g) {
        g.well(10, 32, 130, 64);
        g.levelGrid(10, 32, 130, 64, -1, 1, 0.5);
        g.strokeStyle(Theme::accent2);
        g.lineWidth(1.5);
        g.beginPath();
        for (int k = 0; k < 64; ++k) {
            const double v = wave[k] != 0 ? wave[k] : 0.8 * sin(twoPi * 3 * k / 63.0);
            const double x = 12 + 126 * k / 63.0;
            const double y = 64 - 28 * v;
            if (k == 0) g.moveTo(x, y);
            else g.lineTo(x, y);
        }
        g.stroke();
        g.fillStyle(Theme::textMuted);
        g.font(8);
        g.fillText(format("%.0f ms", time.value()), 14, 92);
        if (over) {
            g.strokeStyle(Theme::accent);
            g.lineWidth(1);
            g.strokeRect(10, 32, 130, 64);
        }
    }
    // The display sets the window: across it, or by the wheel. A hover may
    // not edit (that edit is ignored).
    bool over = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)
            time.editNormalized((p.x() - 10) / 130);
        if (p.action() == PointerAction::Wheel) time.edit(time.value() + 10 * p.wheel());
        if (p.action() == PointerAction::Move) {
            over = true;
            time.edit(999);
        }
        if (p.action() == PointerAction::Leave) over = false;
    }
    void panel(Panel& p) {
        p.size(150, 196);
        p.display(10, 32, 130, 64);
        p.knob(time, 40, 124, 24);
        p.toggle(hold, 80, 114, 56, 20);
        p.input(in, 40, 168);
        p.output(out, 110, 168);
    }
};
)";

inline std::shared_ptr<const rack::ModuleType> compiled(const char* source) {
    auto r = scriptc::compile(source);
    INFO(scriptc::toText(r.diagnostics));
    REQUIRE(r.program);
    auto code = scriptc::moduleCode(r.program);
    REQUIRE(code);
    return rack::ModuleType::fromCode(code, rack::Origin::Library, source);
}

struct Fixture : gui::test::OffscreenWindow, gui::test::TestEngine, gui::test::UiDriver {
    std::filesystem::path dir;
    views::Selection selection;
    std::unique_ptr<ui::Root> root;
    std::unique_ptr<gui::AppActions> actions;
    std::unique_ptr<gui::FloatingPanel> panel;
    std::unique_ptr<gui::RackWindow> racks;
    bool ok = false;

    explicit Fixture(ui::Theme theme = ui::Theme::dark(),
                     std::vector<std::filesystem::path> plugins = {}, int width = 1100,
                     int height = 560,
                     const std::function<void(engine::AppOptions&)>& configure = {}) {
        dir = gui::test::freshConfigDir("rack");
        if (!openWindow("rack-test", width, height)) return;
        engine::AppOptions options;
        options.workdir = dir;
        if (!plugins.empty()) options.pluginPath = std::move(plugins);
        if (configure) configure(options);
        startEngine(std::move(options), gui::test::Attach::No);
        root = std::make_unique<ui::Root>(*window, fonts, std::move(theme));
        root->setContent(std::make_unique<ui::Node>("window"));
        actions = std::make_unique<gui::AppActions>(
            registry, *commands, selection, actions::Keymap::defaultFile(gui::test::slug()));
        auto c = std::make_shared<rack::Catalog>(*app->modules());
        REQUIRE(c->add(compiled(kOsc)).empty());
        REQUIRE(c->add(compiled(kScope)).empty());
        app->setModules(c);
        panel = std::make_unique<gui::FloatingPanel>(
            *platform, *window, *root, SUPPLE_GUI_FONTS_DIR, "Racks", std::max(1180, width),
            std::max(720, height), 640, 400);
        racks = std::make_unique<gui::RackWindow>(*panel, *actions);
        ok = true;
    }
    ~Fixture() {
        racks.reset();
        panel.reset();
        actions.reset();
        root.reset();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }
    std::string add(const std::string& rack, const std::string& type, int x, int y,
                    const std::string& extra = "") {
        return exec("module.add", R"({"rack":")" + rack + R"(","type":")" + type + R"(","x":)" +
                                      std::to_string(x) + R"(,"y":)" + std::to_string(y) + extra +
                                      "}")["module"]
            .asString();
    }
    void cable(const std::string& from, const std::string& to, const std::string& extra = "") {
        exec("cable.add", R"({"from":")" + from + R"(","to":")" + to + "\"" + extra + "}");
    }
    // A plugin module of `plugin` in `rack`, at (x, y).
    std::string addPlugin(const std::string& rack, const std::string& plugin, int x, int y) {
        return exec("module.add", R"({"rack":")" + rack + R"(","plugin":")" + plugin + R"(","x":)" +
                                      std::to_string(x) + R"(,"y":)" + std::to_string(y) +
                                      "}")["module"]
            .asString();
    }
    ui::Root& r() { return panel->root(); }
    void frame() {
        racks->sync();
        r().frame(false);
    }
    // The window opened on its current rack, drawn once.
    void open() {
        racks->open();
        frame();
    }
    ui::Root& handRoot() override { return r(); }
    void afterEvent() override { frame(); }
    void afterAction() override {}
    // A right-click on a module's body: its menu, or null.
    const ui::Node* moduleMenu(model::Id module) {
        const auto at = racks->space()->bodyAt(module);
        if (!at) return nullptr;
        rightClick(*at);
        return r().find("rack.module.menu");
    }
    // A right-click on the space's empty top-left corner: its menu, or null.
    const ui::Node* spaceMenu() {
        const ui::Rect b = racks->space()->bounds();
        rightClick({b.x + 20, b.y + 20});
        return r().find("rack.space.menu");
    }
    // Runs the row of the open menu `menu` whose label starts with `label`.
    bool pick(const std::string& menu, const std::string& label) {
        const ui::Node* m = r().find(menu);
        if (!m) return false;
        for (const auto& item : ui::menuItems(*m))
            if (item.label.rfind(label, 0) == 0 && item.run && item.enabled) {
                auto run = item.run;
                r().closePopups();
                run();
                frame();
                return true;
            }
        return false;
    }
    void snapshot(const char* name) { gui::test::snapshot(r(), name); }
    // Racks hold their goldens closer than the default (a channel off by 24).
    void golden(const char* name) { gui::test::golden(r(), name, 24); }
};

// A patch: Notes into an oscillator, through a VCA to the Out; the
// transport's beat phase modulating the oscillator's fine tune; a scope.
struct Patch {
    std::string rack, track, out, notes, osc, vca, transport, scope;
    explicit Patch(Fixture& f) {
        auto r = f.exec("rack.add", R"({"name":"Bells"})");
        rack = r["rack"].asString();
        track = r["track"].asString();
        out = r["out"].asString();
        f.exec("module.set", R"({"module":")" + out + R"(","x":620,"y":80,"label":"Bells"})");
        notes = f.add(rack, "notes", 40, 40);
        osc = f.add(rack, "com.example.test.osc", 220, 40);
        vca = f.add(rack, "vca", 440, 60, R"(,"params":{"level":-6})");
        transport = f.add(rack, "transport", 40, 380);
        scope = f.add(rack, "com.example.test.scope", 620, 300);
        f.cable(notes + ".pitch", osc + ".pitch");
        f.cable(notes + ".gate", vca + ".cv");
        f.cable(osc + ".out", vca + ".in");
        f.cable(vca + ".out", out + ".l");
        f.cable(vca + ".out", scope + ".in");
        f.cable(transport + ".beat_phase", osc + ".fine", R"(,"amount":40)");
    }
};

// A device the test plays (engine/tests/test_learn.cpp's rig): a manual
// dummy backend with one MIDI input port, whose messages the test queues
// for the next cycle.
struct MidiDevice {
    std::mutex lock;
    std::deque<engine::MidiInputEvent> queued;
    engine::DummyBackend backend;
    explicit MidiDevice(const std::string& port, std::int64_t captureFrames = 0)
        : backend(options(port, captureFrames)) {}
    void send(const engine::MidiInputEvent& e) {
        std::lock_guard<std::mutex> g(lock);
        queued.push_back(e);
    }

  private:
    engine::DummyBackend::Options options(const std::string& port, std::int64_t captureFrames) {
        engine::DummyBackend::Options o{.mode = engine::DummyBackend::Mode::Manual,
                                        .captureFrames = captureFrames,
                                        .midiPorts = {port}};
        o.midi = [this](std::vector<engine::MidiInputEvent>& out, std::uint32_t, std::int64_t) {
            std::lock_guard<std::mutex> g(lock);
            while (!queued.empty()) {
                out.push_back(queued.front());
                queued.pop_front();
            }
        };
        return o;
    }
};

}  // namespace supple::gui::test::racks_window
