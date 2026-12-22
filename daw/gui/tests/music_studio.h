// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The Music window for its tests: its own input path and the real dispatcher.
// A manual device and job.wait keep timing out of them.
#pragma once
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/engine/music.h>
#include <supple/test/result.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include "gui_fixture.h"
#include "image_checks.h"
#include "midi_editor.h"
#include "music_editor.h"
#include "music_inside.h"
#include "product_fixture.h"
#include "supple/ui/controls.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui::test {
using Value = json::Value;
inline const cmd::Origin kTest{cmd::Origin::Type::Ui, "test", {}};

struct Studio : OffscreenWindow, TestEngine {
    using Clock = std::chrono::steady_clock;
    views::Selection selection;
    std::filesystem::path dir = freshConfigDir("music-editor");
    std::unique_ptr<ui::Root> root;
    std::unique_ptr<AppActions> actions;
    std::unique_ptr<FloatingPanel> panel;
    std::unique_ptr<MusicEditor> music;
    // The dispatcher can drain a fast worker's publication before the click
    // returns. Hold jobs until settle() to exercise edits or cancellation first.
    std::atomic<bool> holdJobs{false};
    void releaseJobs() {
        holdJobs.store(false);
        holdJobs.notify_all();
    }
    explicit Studio(bool device = false, bool small = false, bool player = false) {
        if (!openWindow("score", 1280, 860)) return;
        engine::AppOptions options;
        options.workdir = dir;
        options.jobStartedHook = [this] { holdJobs.wait(true); };
        options.pluginPath = {FIXTURE_CLAP_PATH};
        if (player)
            options.pluginPath.push_back(std::filesystem::path(SUPPLE_CLAP_DIR) /
                                         "Script Player.clap");
        startEngine(std::move(options), Attach::Yes);
        if (device) {
            manualBackend = std::make_unique<engine::DummyBackend>(engine::DummyBackend::Options{
                .mode = engine::DummyBackend::Mode::Manual, .captureFrames = 65536});
            REQUIRE(app->startEngine(*manualBackend, {.sampleRate = 48000, .blockSize = 256},
                                     {.anticipative = false}));
        }
        root = std::make_unique<ui::Root>(*window, fonts,
                                          small ? ui::Theme::light() : ui::Theme::dark());
        root->setContent(std::make_unique<ui::Node>("window"));
        actions = std::make_unique<AppActions>(registry, *commands, selection,
                                               actions::Keymap::defaultFile(slug()));
        panel = std::make_unique<FloatingPanel>(*platform, *window, *root, SUPPLE_GUI_FONTS_DIR,
                                                "Music code", small ? 820 : 1040, small ? 480 : 680,
                                                820, 480);
        music = std::make_unique<MusicEditor>(*panel, *actions, *dispatcher, *app, selection);
        music->range = [] { return std::pair{8., 4.}; };
    }
    ~Studio() {
        releaseJobs();  // A failed assertion may have skipped settle().
        music.reset();
        panel.reset();
        actions.reset();
        root.reset();
        if (app) app->stopEngine();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }
    ui::Root& r() { return panel->root(); }
    Value exec(const std::string& name, Value args = Value::object()) {
        auto v = dispatcher->execute({name, std::move(args), kTest});
        INFO(name << ' ' << (v ? "" : v.error().toString()));
        REQUIRE(v);
        return *v;
    }
    ui::Node& node(std::string_view id) {
        auto* n = r().find(id);
        INFO(id);
        REQUIRE(n);
        return *n;
    }
    std::string text(std::string_view id) { return node(id).valueText(); }
    // doctest formats INFO while reporting a failure. Calling REQUIRE
    // again from node() would deadlock the test's reporter.
    std::string diagnostic(std::string_view id) {
        auto* n = r().find(id);
        return n ? n->valueText() : std::string(id) + " is missing";
    }
    ui::TextArea& code() { return dynamic_cast<ui::TextArea&>(node("music.code")); }
    void frame() {
        music->sync(Clock::now() + std::chrono::seconds(1));
        if (panel->isOpen()) r().frame(false);
    }
    void settle() {
        releaseJobs();
        frame();
        for (int i = 0; i < 6 && !music->jobId().empty(); ++i) {
            exec("job.wait", Value::object({{"job", music->jobId()}}));
            frame();
        }
        REQUIRE(music->jobId().empty());
    }
    void create() {
        actions->invoke("ui.music.new");
        REQUIRE(panel->isOpen());
        settle();
    }
    void type(const std::string& source) {
        r().focus(&code());
        r().key(SDLK_A, ui::kCtrl);
        r().text(source);
        REQUIRE(code().text() == source);
    }
    void click(const char* id) {
        INFO(id);
        REQUIRE(r().click(id));
    }
    void fill(const char* id, const std::string& text) {
        r().focus(&node(id));
        r().key(SDLK_A, ui::kCtrl);
        r().text(text);
    }
    ui::Point digit(int line, int column) {
        const auto& theme = r().theme();
        ui::Canvas c(window->vg(), fonts, theme);
        const float cell = c.textWidth("M", ui::Font::Mono, theme.type("mono"));
        const auto b = code().bounds();
        return {b.x + 24 + (static_cast<float>(column) + 2.5f) * cell,
                b.y + 6 + (static_cast<float>(line) + .5f) * std::round(theme.type("mono") * 1.5f)};
    }
    void dragDigit(int line, int column, int steps, bool fine = false, bool release = true) {
        using Type = ui::PointerEvent::Type;
        auto pos = digit(line, column);
        const unsigned mods = ui::kCtrl | (fine ? ui::kShift : 0u);
        r().pointer({Type::Down, pos, 1, 1, mods});
        REQUIRE(code().adjusting());
        pos.x += static_cast<float>(steps) * 6;
        r().pointer({Type::Move, pos, 0, 1, mods});
        if (release) r().pointer({Type::Up, pos, 1, 1, mods});
        frame();
    }
    void beginSave() {
        click("music.library");
        frame();
        click("music.shelf.save");
        frame();
    }
    void choose(const char* label) {
        frame();
        auto list = ui::menuItems(node("music.menu"));
        for (const auto& entry : list) {
            if (entry.label != label) continue;
            REQUIRE(entry.enabled);
            auto run = entry.run;
            r().closePopup();
            run();
            frame();
            return;
        }
        FAIL("missing music menu entry " << label);
    }
    auto item() { return exec("music.get", Value::object({{"item", "it_1"}})); }
};

// Exercise the same installed script through the editor and dispatcher.
struct VoiceStudio : Studio {
    explicit VoiceStudio(bool small = false) : Studio(true, small, true) {}
    Value addVoice(bool sampler = false) {
        auto a = Value::object({{"target", "track"},
                                {"source",
                                 "local ring=knob('Ring',.25,.05,.8)\n"
                                 "local bell=instrument('Glass',sine(pitch)*decay(ring)*velocity)\n"
                                 "play(bell,2,66,.5)"}});
        if (sampler) {
            auto item = exec("music.write", Value::object({{"source", "emit(sine(440),0,.5)"},
                                                           {"name", "A"},
                                                           {"new_track", true}}));
            a["input"] = item["item"];
            a["source"] = "instrument('Ceramic',sample(t)*decay(.23)*oneshot(.5))";
        }
        return exec("music.instrument", a);
    }
    Value read(const Value& fx) {
        return exec("music.check", Value::object({{"fx", fx}, {"include_source", true}}));
    }
    void openVoice(const Value& fx) {
        REQUIRE(music->fromInstrument(*model::Id::parse(fx.asString())));
        settle();
        INFO(text("music.status"));
        REQUIRE(text("music.write") == "Update voice");
        REQUIRE(node("music.write").enabled);
    }
    void change(std::string_view from, std::string_view to) {
        auto source = code().text();
        auto at = source.find(from);
        REQUIRE(at != std::string::npos);
        source.replace(at, from.size(), to);
        type(source);
        settle();
    }
    void setRing(const Value& fx, double value) {
        exec("fx.param.set",
             Value::object({{"fx", fx}, {"values", Value::object({{"ring", value}})}}));
    }
};

struct WordStudio : Studio {
    explicit WordStudio(bool small = false) : Studio(true, small) {}
    void pane() {
        create();
        click("music.examples");
        choose("Pane");
        settle();
    }
    void listen(float x, float y, bool inside = false) {
        const auto b = node("music.phrase").bounds();
        const ui::Point at{b.x + b.w * x, b.y + y};
        const auto which = static_cast<unsigned char>(inside ? 3 : 1);
        r().pointer({.type = ui::PointerEvent::Type::Down, .pos = at, .button = which});
        r().pointer({.type = ui::PointerEvent::Type::Up, .pos = at, .button = which});
        settle();
    }
    void say(const char* name) {
        click("music.note.word");
        choose(name);
        settle();
    }
};

inline const std::string stageTune = R"lua(local colour=knob("Colour",.42,0,1)
local bow=sine(pitch)
local voice=lowpass(bow,500+colour*2400,2.2)*adsr(.01,0,.8,.12)
local a=instrument("String",voice,{words={open={Colour=.2}}})
local b=instrument("Echo",voice*.3)
play(a,phrase([[1: C4:q(open) E4:q G4:h]]))
play(b,2,"C3",1))lua";

struct InsideStudio : Studio {
    explicit InsideStudio(bool small = false, bool audio = true) : Studio(audio, small) {}
    void inspect(std::string source = stageTune) {
        create();
        type(source);
        settle();
        REQUIRE(node("music.inside").visible);
        click("music.inside");
        settle();
        REQUIRE(node("music.trace").visible);
    }
    void compare() {
        click("music.trace.change");
        frame();
        REQUIRE(node("music.trace.choices").visible);
        CHECK_FALSE(node("music.trace.use").enabled);
    }
    void bandpass() {
        click("music.trace.option.1");
        settle();
        INFO(diagnostic("music.status"));
        REQUIRE(node("music.trace.use").enabled);
    }
    void reach(std::string_view name) {
        r().focus(&node("music.trace.rows"));
        r().key(SDLK_HOME, 0);
        for (int i = 0; i < 20 && !text("music.trace.rows").starts_with(name); ++i)
            r().key(SDLK_DOWN, 0);
        REQUIRE(text("music.trace.rows").starts_with(name));
        frame();
    }
};

inline const auto kVoicePlayer = std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap";
}  // namespace supple::gui::test
