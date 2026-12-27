// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The FX window: chains, parameters, presets, rack devices and take FX, driven
// by keys and clicks through the bus.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>

#include "../../../host/clap-host/tests/preset_files.h"
#include "fx_fixture.h"
#include "generated_media.h"
#include "plugins/learn_dialog.h"
#include "plugins/plugin_scales.h"
#include "supple/audio/audio_file.h"
#include "supple/gui/png.h"
#include "supple/host/bridge.h"
#include "supple/json/write.h"
#include "supple/ui/list.h"
#include "supple/ui/text_field.h"
#include "supple/views/object_name.h"

using namespace supple;

namespace {

using Fixture = gui::test::FxFixture;
using gui::test::ids;
using gui::test::kTestOrigin;

}  // namespace

TEST_CASE("FX and render hidden subpanels release focus; popup close releases it too") {
    Fixture f;
    if (!f.ok) return;
    const auto track = f.app->head().project->masters.front();
    REQUIRE(f.fx->open(track));
    REQUIRE(f.click("fx.chain.save"));
    auto* name = dynamic_cast<ui::TextField*>(f.uiRoot().find("fx.chain.name"));
    REQUIRE(name);
    REQUIRE(f.uiRoot().focused() == name);
    REQUIRE(f.fx->open(track));
    CHECK(f.uiRoot().focused() == nullptr);
    const auto before = name->text();
    f.uiRoot().text("hidden");
    CHECK(name->text() == before);
    f.uiRoot().focus(f.uiRoot().find("fx.close"));
    f.fx->close();
    CHECK(f.uiRoot().focused() == nullptr);
    f.render->open();
    f.render->setSource(gui::RenderDialog::Source::Regions);
    f.frame();
    // A field of the regions section (handles) has focus; switching the source
    // removes the section, and focus goes with it.
    auto* handles = dynamic_cast<ui::TextField*>(f.uiRoot().find("render.handles.text"));
    REQUIRE(handles);
    f.uiRoot().focus(handles);
    f.render->setSource(gui::RenderDialog::Source::Master);
    CHECK(f.uiRoot().focused() == nullptr);
    CHECK_FALSE(f.uiRoot().find("render.handles.text"));
    f.uiRoot().text("hidden");
    CHECK(f.render->settings().find("handles_s")->asDouble() == 0);
    f.uiRoot().focus(f.uiRoot().find("render.pattern"));
    f.render->close();
    CHECK(f.uiRoot().focused() == nullptr);
}

TEST_CASE("FX drags survive model refresh and separate drags have separate undo steps") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Drag");
    auto added =
        f.run("fx.add", f.args({{"track", track.str()}, {"plugin", f.pluginId("Hickory")}}));
    REQUIRE(added);
    REQUIRE(f.fx->open(track));
    REQUIRE(f.fx->chain().size() == 1);
    const auto effect = f.fx->chain().front();
    auto drag = [&](const std::string& id, bool right) {
        f.frame();
        auto* slider = f.uiRoot().find(id);
        REQUIRE(slider);
        const auto b = slider->bounds();
        const float y = b.y + b.h / 2;
        const float from = right ? b.x + 12 : b.right() - 12;
        const float to = right ? b.right() - 12 : b.x + 12;
        const auto history = f.historyCount();
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, {from, y}, 1});
        for (int i = 1; i <= 5; ++i) {
            const float x = from + (to - from) * i / 5;
            f.uiRoot().pointer({ui::PointerEvent::Type::Move, {x, y}, 1});
            f.fx->tick();
            f.uiRoot().frame(false);
            CHECK(f.uiRoot().find(id) == slider);
        }
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, {to, y}, 1});
        f.fx->tick();
        f.frame();
        CHECK(f.historyCount() == history + 1);
    };
    drag("fx.wet." + effect.str(), false);
    CHECK(f.app->head().fx.find(effect)->wet < 10);
    drag("fx.wet." + effect.str(), true);
    CHECK(f.app->head().fx.find(effect)->wet > 90);
    f.fx->select(effect);
    f.fx->showParamsTab();
    drag("fx.param.gain", true);
    drag("fx.param.gain", false);
    REQUIRE(f.run("track.remove", f.args({{"track", track.str()}})));
    f.fx->tick();
    CHECK_FALSE(f.uiRoot().find("fx.param.gain"));
}

// Sundew and Sorrel both have "attack" (to 250 ms and to 50 ms), so a write
// meant for one is taken by the other.
TEST_CASE("replacing an FX plug-in ends a parameter drag without writing to the new one") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Drag");
    const auto effect = f.addFx(track, "Sundew");
    REQUIRE(
        f.run("modulate", f.args({{"target", f.args({{"fx", effect.str()}, {"param", "attack"}})},
                                  {"source", "lfo"}})));
    const auto route = f.app->head().modulations.begin()->id;
    REQUIRE(f.fx->open(track));
    f.fx->select(effect);
    f.fx->showParamsTab();
    auto title = [&] { return f.uiRoot().find("fx.params.title")->valueText(); };
    auto send = [&](ui::PointerEvent::Type type, ui::Point at) {
        f.uiRoot().pointer({type, at, 1});
    };
    // Presses attack's slider (or its modulation bar), runs `change`, then
    // moves and releases: nothing may reach the model after the change.
    auto interrupted = [&](bool depth, bool sync, const std::function<void()>& change) {
        auto* slider = f.paramSlider("attack");
        REQUIRE(slider->modulation());
        const auto b = slider->bounds();
        const bool left = slider->value() > 0.5;  // the bar's end away from the cap
        const float end = left ? b.x + ui::Slider::kInset + 6 : b.right() - ui::Slider::kInset - 6;
        const ui::Point at = depth ? ui::Point{end, b.y + b.h / 2 + 4.5f}
                                   : ui::Point{b.x + b.w / 2, b.y + b.h / 2 - 3};
        const ui::Point to{at.x + (left ? 40.0f : -40.0f), at.y};
        send(ui::PointerEvent::Type::Down, at);
        REQUIRE(slider->dragging() != depth);
        REQUIRE(slider->depthDragging() == depth);
        change();
        if (sync)
            f.fx->syncProject();
        else
            f.fx->tick();
        const auto version = f.app->head().version;
        send(ui::PointerEvent::Type::Move, to);
        send(ui::PointerEvent::Type::Up, to);
        f.fx->tick();
        f.frame();
        CHECK(f.app->head().version == version);
        CHECK(f.uiRoot().focused() == nullptr);  // the arrow keys would write too
    };
    for (const bool sync : {true, false})
        for (const bool depth : {false, true}) {
            INFO("sync " << sync << ", depth " << depth);
            REQUIRE(title() == "Sundew");
            interrupted(depth, sync, [&] { f.replacePlugin(effect, "Sorrel"); });
            CHECK(title() == "Sorrel");
            interrupted(depth, sync, [&] { REQUIRE(f.app->history().undo()); });
            CHECK(title() == "Sundew");
        }
    CHECK(f.app->head().modulations.find(route)->depth == doctest::Approx(0.25));

    // The rebuilt slider drags the new plug-in.
    f.replacePlugin(effect, "Sorrel");
    f.fx->syncProject();
    auto* slider = f.paramSlider("attack");
    const auto b = slider->bounds();
    const float y = b.y + b.h / 2 - 3;
    const auto history = f.historyCount();
    send(ui::PointerEvent::Type::Down, {b.x + 20, y});
    send(ui::PointerEvent::Type::Move, {b.x + 120, y});
    send(ui::PointerEvent::Type::Up, {b.x + 120, y});
    CHECK(f.historyCount() == history + 1);
}

TEST_CASE("replacing another FX plug-in leaves a parameter drag and its menu alone") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Pair");
    const auto effect = f.addFx(track, "Sundew"), other = f.addFx(track, "Hickory");
    REQUIRE(f.fx->open(track));
    f.fx->select(effect);
    f.fx->showParamsTab();
    auto* slider = f.paramSlider("attack");
    const auto b = slider->bounds();
    const float y = b.y + b.h / 2;
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, {b.x + 20, y}, 1});
    f.replacePlugin(other, "Yarrow");
    f.fx->syncProject();
    f.fx->tick();
    REQUIRE(f.uiRoot().find("fx.param.attack") == slider);
    CHECK(slider->dragging());
    const auto version = f.app->head().version;
    f.uiRoot().pointer({ui::PointerEvent::Type::Move, {b.x + 120, y}, 1});
    CHECK(f.app->head().version != version);
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, {b.x + 120, y}, 1});
    f.fx->tick();

    const auto at = f.paramSlider("attack")->bounds();
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, {at.x + 20, at.y + at.h / 2}, 3});
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, {at.x + 20, at.y + at.h / 2}, 3});
    REQUIRE(f.panel->root().find("fx.param.menu"));
    f.replacePlugin(other, "Hickory");
    f.fx->syncProject();
    CHECK(f.panel->root().find("fx.param.menu"));
    f.replacePlugin(effect, "Sorrel");
    f.fx->syncProject();
    CHECK_FALSE(f.panel->root().popupOpen());
}

TEST_CASE("replacing an FX plug-in closes its learn dialog, presets and unsent text") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    gui::FxWindow::Hooks hooks;
    hooks.openLearn = [&](gui::LearnRequest request) {
        gui::openLearnDialog(f.panel->root(), *f.actions, *f.app, std::move(request));
    };
    f.fx = std::make_unique<gui::FxWindow>(*f.commands, *f.root, *f.panel, std::move(hooks),
                                           gui::Favourites::defaultFile(gui::test::slug()));
    const auto track = f.addTrack("Popups");
    const auto effect = f.addFx(track, "Sundew"), other = f.addFx(track, "Hickory");
    REQUIRE(f.fx->open(track));
    auto& root = f.panel->root();

    // On the Chain tab: the presets menu, then the preset's name field.
    REQUIRE(f.click("fx.presets." + effect.str()));
    REQUIRE(root.find("fx.preset.menu"));
    f.replacePlugin(other, "Yarrow");
    f.fx->syncProject();
    CHECK(root.find("fx.preset.menu"));  // another effect's plug-in
    f.replacePlugin(effect, "Sorrel");
    f.fx->syncProject();
    CHECK_FALSE(root.popupOpen());
    f.frame();
    CHECK(root.find("fx.name." + effect.str())->valueText() == "Sorrel");
    REQUIRE(f.click("fx.presets." + effect.str()));
    f.key("End");
    f.key("Return");
    REQUIRE(root.find("fx.preset.prompt")->visible);
    f.type("Old settings");
    REQUIRE(f.app->history().undo());
    f.fx->syncProject();
    CHECK_FALSE(root.find("fx.preset.prompt")->visible);
    CHECK(root.find("fx.name." + effect.str())->valueText() == "Sundew");

    // On the Parameters tab: the MIDI learn dialog, then a value half typed.
    f.fx->select(effect);
    f.fx->showParamsTab();
    f.paramSlider("attack");
    REQUIRE(f.click("fx.param.learn.attack"));
    REQUIRE(root.find("learn"));
    REQUIRE(f.app->learning());
    f.replacePlugin(effect, "Sorrel");
    f.fx->syncProject();
    CHECK_FALSE(root.popupOpen());
    CHECK_FALSE(f.app->learning());
    CHECK_FALSE(f.actions->controls().learning());
    f.paramSlider("attack");
    root.focus(root.find("fx.param.text.attack"));
    f.key("Ctrl+A");
    f.type("7");
    REQUIRE(f.app->history().undo());
    f.fx->syncProject();
    const auto version = f.app->head().version;
    f.key("Return");
    CHECK(f.app->head().version == version);
    CHECK(f.app->head().fx.find(effect)->learn.empty());
}

TEST_CASE("replacing an FX plug-in under a wet drag keeps the drag and then shows the new one") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Wet");
    const auto effect = f.addFx(track, "Sundew");
    REQUIRE(f.fx->open(track));
    f.frame();
    auto& root = f.panel->root();
    auto* wet = dynamic_cast<ui::Slider*>(root.find("fx.wet." + effect.str()));
    REQUIRE(wet);
    const auto b = wet->bounds();
    const float y = b.y + b.h / 2;
    root.pointer({ui::PointerEvent::Type::Down, {b.right() - 12, y}, 1});
    f.replacePlugin(effect, "Sorrel");
    f.fx->syncProject();
    f.fx->tick();
    REQUIRE(root.find("fx.wet." + effect.str()) == wet);
    root.pointer({ui::PointerEvent::Type::Move, {b.x + 12, y}, 1});
    root.pointer({ui::PointerEvent::Type::Up, {b.x + 12, y}, 1});
    f.fx->tick();
    CHECK(f.app->head().fx.find(effect)->wet < 10);
    CHECK(root.find("fx.name." + effect.str())->valueText() == "Sorrel");
}

TEST_CASE("a plug-in parameter's scale follows the plug-in its effect holds") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto effect = f.addFx(f.addTrack("Scales"), "Sundew");
    gui::PluginScales scales(*f.commands);
    model::Envelope attack, hold;
    attack.target = {effect, "attack"};
    hold.target = {effect, "hold"};  // Sorrel's alone: no lane is remembered too
    auto check = [&](double max, bool holds) {
        const auto scale = scales(attack);
        REQUIRE(scale);
        CHECK(scale->param->spec.max == doctest::Approx(max));
        CHECK(scales(hold).has_value() == holds);
    };
    check(250, false);
    f.replacePlugin(effect, "Sorrel");
    check(50, true);
    REQUIRE(f.app->history().undo());
    check(250, false);
    REQUIRE(f.app->history().redo());
    check(50, true);
}

TEST_CASE("a plug-in parameter gets its scale once the effect can be asked") {
    for (const bool disabled : {false, true}) {
        CAPTURE(disabled);
        Fixture f(true);
        if (!f.ok) return;
        const model::Id track = f.addTrack("Away");
        const std::string fx =
            f.call("fx.add",
                   f.args({{"track", track.str()}, {"plugin", "com.suppleaudio.test.gain"}}))
                .find("fx")
                ->asString();
        f.exec("env.add", R"({"fx":")" + fx +
                              R"(","param":"gain","points":[{"beat":0,"value":-24},)"
                              R"({"beat":4,"value":-24},{"beat":4,"value":-6}]})");
        f.exec("item.add", R"({"track":")" + track.str() +
                               R"(","position":0,"length":4,"notation":"1: C4:w"})");
        const auto away = [&](bool on) {
            if (disabled)
                f.exec("plugin.override",
                       std::string(R"({"plugin":"com.suppleaudio.test.gain","mode":")") +
                           (on ? "disable" : "normal") + "\"}");
            else
                f.exec(on ? "track.freeze" : "track.unfreeze",
                       R"({"track":")" + track.str() + "\"}");
        };
        away(true);
        // The arrange view's lane, and the page of parameters open from here on.
        gui::PluginScales scales(*f.commands);
        const model::Envelope env = *f.app->head().envelopes.begin()->value;
        CHECK_FALSE(scales(env));
        REQUIRE(f.fx->open(track));
        f.fx->select(*model::Id::parse(fx));
        f.fx->showParamsTab();
        const auto pass = [&] {
            f.fx->tick();
            f.frame();
        };
        pass();
        away(false);
        pass();
        CHECK(scales(env));
        const auto at = [&](double beat) {
            f.exec("transport.seek", R"({"beat":)" + std::to_string(beat) + "}");
            pass();
            auto* slider = dynamic_cast<ui::Slider*>(f.uiRoot().find("fx.param.gain"));
            REQUIRE(slider);
            return slider->value();
        };
        const double low = at(1), high = at(6);
        CHECK(low < high);
    }
}

TEST_CASE("the FX chain: browser, bypass/offline, reorder, remove, parameters, favourites") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id track = f.addTrack("Guitar");
    const std::string hickory = f.pluginId("Hickory");
    const std::string yarrow = f.pluginId("Yarrow");

    REQUIRE(f.fx->open(track));
    REQUIRE(f.fx->isOpen());
    CHECK(f.fx->chain().empty());
    // Add a stock plugin from the browser.
    f.click("fx.add");
    REQUIRE(f.fx->browser().isOpen());
    auto* search = dynamic_cast<ui::TextField*>(f.uiRoot().find("browser.search"));
    REQUIRE(search);
    f.type("Hickory");
    f.key("Return");
    CHECK_FALSE(f.fx->browser().isOpen());
    REQUIRE(f.fx->chain().size() == 1);
    const model::Id fx1 = f.fx->chain()[0];
    CHECK(f.app->head().fx.find(fx1)->plugin.name == "Hickory");
    CHECK(f.app->head().fx.find(fx1)->plugin.id == hickory);

    // Add a second one and reorder it by dragging (fx.move).
    f.click("fx.add");
    f.type("Yarrow");
    f.key("Return");
    REQUIRE(f.fx->chain().size() == 2);
    const model::Id fx2 = f.fx->chain()[1];
    CHECK(f.app->head().fx.find(fx2)->plugin.id == yarrow);
    const auto secondSelected = f.uiRoot().readBack();
    f.fx->select(fx1);
    f.frame();
    CHECK(f.uiRoot().readBack().rgba != secondSelected.rgba);
    // Drag the second row above the first (one fx.move), then back below it.
    auto dragRow = [&](const model::Id& fx, const model::Id& over, bool above) {
        const ui::Rect from = f.uiRoot().find("fx.row." + fx.str())->bounds();
        const ui::Rect to = f.uiRoot().find("fx.row." + over.str())->bounds();
        const ui::Point start{from.x + 40, from.y + from.h / 2};
        const ui::Point end{to.x + 40, above ? to.y + 2 : to.bottom() - 2};
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, start, 1});
        for (int i = 1; i <= 8; ++i)
            f.uiRoot().pointer({ui::PointerEvent::Type::Move,
                                {start.x, start.y + (end.y - start.y) * static_cast<float>(i) / 8},
                                1});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, end, 1});
        f.frame();
    };
    CHECK_FALSE(f.uiRoot().find("fx.up." + fx2.str()));  // no arrow buttons: drag instead
    dragRow(fx2, fx1, true);
    REQUIRE(f.fx->chain().size() == 2);
    CHECK(f.fx->chain()[0] == fx2);
    CHECK(f.fx->chain()[1] == fx1);
    dragRow(fx2, fx1, false);
    CHECK(f.fx->chain()[0] == fx1);
    // A cancelled drag lets the row go: a pointer moving on carries nothing.
    {
        const ui::Rect from = f.uiRoot().find("fx.row." + fx2.str())->bounds();
        const ui::Rect to = f.uiRoot().find("fx.row." + fx1.str())->bounds();
        const ui::Point start{from.x + 40, from.y + from.h / 2}, end{to.x + 40, to.y + 2};
        using T = ui::PointerEvent::Type;
        f.uiRoot().pointer({T::Down, start, 1});
        f.uiRoot().pointer({T::Move, {start.x, start.y - 8}, 1});
        f.uiRoot().pointer({T::Cancel, start, 1});
        f.uiRoot().pointer({T::Move, {from.x + 60, from.y + 4}, 1});
        f.uiRoot().pointer({T::Move, end, 1});
        f.uiRoot().pointer({T::Up, end, 1});
        f.frame();
        CHECK(f.fx->chain()[0] == fx1);
    }

    // Reorder by keyboard too: Alt+Down / Alt+Up (the keymap's fx section)
    // move the selected effect.
    f.fx->select(fx1);
    f.uiRoot().focus(f.uiRoot().find("fx.row." + fx1.str()));
    f.key("Alt+Down");
    CHECK(f.fx->chain()[0] == fx2);
    f.key("Alt+Up");
    CHECK(f.fx->chain()[0] == fx1);

    // Bypass and offline are distinct fields (fx.set).
    f.click("fx.bypass." + fx1.str());
    CHECK(f.app->head().fx.find(fx1)->bypass);
    CHECK_FALSE(f.app->head().fx.find(fx1)->offline);
    f.click("fx.offline." + fx1.str());
    CHECK(f.app->head().fx.find(fx1)->bypass);
    CHECK(f.app->head().fx.find(fx1)->offline);
    CHECK(f.app->head().fx.find(fx2)->bypass == false);

    // A wet/dry drag is one undo step too (the cap sits at 100 %: drag left).
    ui::Node* wet = f.uiRoot().find("fx.wet." + fx1.str());
    REQUIRE(wet);
    const std::size_t wetBefore = f.historyCount();
    const float wetY = wet->bounds().y + wet->bounds().h / 2;
    const float wetX = wet->bounds().x + wet->bounds().w - 12;
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, {wetX, wetY}, 1});
    for (int i = 1; i <= 20; ++i)
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, {wetX - i * 6.0f, wetY}, 1});
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, {wetX - 140.0f, wetY}, 1});
    CHECK(f.historyCount() == wetBefore + 1);
    CHECK(f.app->head().fx.find(fx1)->wet < 100.0);

    // The semantic parameter panel: a value set with units.
    f.click("fx.params." + fx1.str());
    auto* gainText = dynamic_cast<ui::TextField*>(f.uiRoot().find("fx.param.text.gain"));
    REQUIRE(gainText);
    f.uiRoot().focus(gainText);
    f.key("Ctrl+A");  // the field holds the formatted value: replace it
    f.type("-6 dB");
    f.key("Return");
    auto gain = requireValue(f.run("fx.param.get", f.args({{"fx", fx1.str()}, {"param", "gain"}})));
    CHECK(gain["value"].asDouble() == doctest::Approx(-6.0));

    // A 20-move slider drag is one undo step (Origin::gesture).
    ui::Node* slider = f.uiRoot().find("fx.param.gain");
    REQUIRE(slider);
    const std::size_t before = f.historyCount();
    const float y = slider->bounds().y + slider->bounds().h / 2;
    const float x0 = slider->bounds().x + 12;
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, {x0, y}, 1});
    for (int i = 1; i <= 20; ++i)
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, {x0 + i * 8.0f, y}, 1});
    f.uiRoot().pointer(
        {ui::PointerEvent::Type::Move, {slider->bounds().x + slider->bounds().w - 12, y}, 1});
    const std::string held =
        dynamic_cast<ui::TextField*>(f.uiRoot().find("fx.param.text.gain"))->text();
    f.uiRoot().pointer(
        {ui::PointerEvent::Type::Up, {slider->bounds().x + slider->bounds().w - 12, y}, 1});
    CHECK(f.historyCount() == before + 1);
    // The value beside it followed the pointer.
    f.frame();
    CHECK(held == dynamic_cast<ui::TextField*>(f.uiRoot().find("fx.param.text.gain"))->text());
    CHECK(held != "-6.0 dB");
    auto moved =
        requireValue(f.run("fx.param.get", f.args({{"fx", fx1.str()}, {"param", "gain"}})));
    CHECK(moved["value"].asDouble() > -6.0);

    // An out-of-range value is rejected by the plugin and the reason shown.
    f.uiRoot().focus(gainText);
    f.key("Ctrl+A");
    f.type("9999 dB");
    f.key("Return");
    CHECK_FALSE(f.fxStatus().empty());

    // Favourites persist to the user config.
    f.click("fx.add");
    f.type("Hickory");
    f.click("browser.fav");
    const auto favFile = gui::Favourites::defaultFile(gui::test::slug());
    CHECK(std::filesystem::exists(favFile));
    const auto loaded = gui::Favourites::load(favFile);
    REQUIRE(loaded);
    CHECK(loaded->has(hickory));
    CHECK(f.fx->browser().favourites().has(hickory));
    f.key("Escape");  // close the browser
    CHECK_FALSE(f.fx->browser().isOpen());

    // The input chain: add one from here (fx.add {chain:"input"}), and its
    // rows use the same controls (ifx. ids).
    f.click("fx.tab.chain");
    f.click("fx.add.input");
    REQUIRE(f.fx->browser().isOpen());
    f.type("Hickory");
    f.key("Return");
    CHECK(f.fx->inputChain().size() == 1);
    CHECK(f.fx->chain().size() == 2);  // the main chain is untouched
    const model::Id inputFx = f.fx->inputChain()[0];
    CHECK(f.app->head().fx.find(inputFx)->plugin.name == "Hickory");
    CHECK(f.uiRoot().find("ifx.row." + inputFx.str()) != nullptr);
    f.click("ifx.remove." + inputFx.str());
    CHECK(f.fx->inputChain().empty());
    f.fx->close();
    views::Selection selection;
    selection.selectTracks(ids({track.str()}));
    // The strips' "+": the browser alone (no chain window), with its own Close.
    REQUIRE(f.fx->openToAdd(selection, json::Value::object()));
    f.frame();
    CHECK_FALSE(f.fx->isOpen());
    REQUIRE(f.fx->browser().isOpen());
    CHECK(f.uiRoot().find("browser.title")->valueText() == "Add plugin to Guitar");
    f.click("browser.close");
    CHECK_FALSE(f.fx->browser().isOpen());
    REQUIRE(f.fx->openToAdd(selection, json::Value::object()));
    f.frame();
    f.type("Hickory");
    f.key("Return");
    CHECK_FALSE(f.fx->browser().isOpen());
    CHECK(f.fx->inputChain().empty());
    REQUIRE(f.fx->chain().size() == 3);
    REQUIRE(f.fx->open(track));
    f.frame();
    f.click("fx.remove." + f.fx->chain().back().str());

    // Remove (from the chain tab: the rows live there).
    f.click("fx.tab.chain");
    f.click("fx.remove." + fx1.str());
    REQUIRE(f.fx->chain().size() == 1);
    CHECK(f.fx->chain()[0] == fx2);
}

TEST_CASE(
    "the FX chain: Ctrl and Shift+click select several for bypass, offline and remove; a double "
    "click opens one editor") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    std::vector<model::Id> opened;
    f.fx = std::make_unique<gui::FxWindow>(*f.commands, *f.root, *f.panel,
                                           gui::FxWindow::Hooks{[&](model::Id id) -> Status {
                                               opened.push_back(id);
                                               return {};
                                           }},
                                           gui::Favourites::defaultFile(gui::test::slug()));
    const model::Id track = f.addTrack("Keys");
    std::vector<model::Id> fx;
    for (const char* name : {"Hickory", "Yarrow", "Hickory"}) {
        auto made = requireValue(
            f.run("fx.add", f.args({{"track", track.str()}, {"plugin", f.pluginId(name)}})));
        fx.push_back(*model::Id::parse(made["fx"].asString()));
    }
    REQUIRE(f.fx->open(track));
    f.frame();
    auto press = [&](const model::Id& id, unsigned mods, int clicks = 1) {
        f.frame();
        const ui::Rect r = f.uiRoot().find("fx.row." + id.str())->bounds();
        const ui::Point at{r.x + 6, r.y + 8};
        ui::PointerEvent down{ui::PointerEvent::Type::Down, at, 1, clicks, mods};
        ui::PointerEvent up{ui::PointerEvent::Type::Up, at, 1, clicks, mods};
        f.uiRoot().pointer(down);
        f.uiRoot().pointer(up);
        f.frame();
    };
    auto inst = [&](const model::Id& id) { return f.app->head().fx.find(id); };
    press(fx[0], 0);
    CHECK(f.fx->selection() == std::vector<model::Id>{fx[0]});
    press(fx[2], ui::kCtrl);
    CHECK(f.fx->selection() == std::vector<model::Id>{fx[0], fx[2]});
    // Bypass on a selected row bypasses both, in one undo step.
    std::size_t before = f.historyCount();
    REQUIRE(f.click("fx.bypass." + fx[2].str()));
    CHECK(inst(fx[0])->bypass);
    CHECK_FALSE(inst(fx[1])->bypass);
    CHECK(inst(fx[2])->bypass);
    CHECK(f.historyCount() == before + 1);
    // On a row outside the selection it acts on that row alone.
    REQUIRE(f.click("fx.bypass." + fx[1].str()));
    CHECK(inst(fx[1])->bypass);
    CHECK(inst(fx[0])->bypass);
    // Shift extends from the last row clicked (the third) to the first.
    press(fx[0], ui::kShift);
    CHECK(f.fx->selection() == fx);
    REQUIRE(f.click("fx.offline." + fx[1].str()));
    for (const model::Id& id : fx) CHECK(inst(id)->offline);
    // Ctrl takes one out again; Remove goes for the other two.
    press(fx[1], ui::kCtrl);
    CHECK(f.fx->selection() == std::vector<model::Id>{fx[0], fx[2]});
    before = f.historyCount();
    REQUIRE(f.click("fx.remove." + fx[0].str()));
    CHECK(f.fx->chain() == std::vector<model::Id>{fx[1]});
    CHECK(f.historyCount() == before + 1);
    CHECK(f.fx->selection() == std::vector<model::Id>{fx[1]});
    CHECK(opened.empty());
    // A double click opens that effect's editor, and only that one.
    auto more = requireValue(
        f.run("fx.add", f.args({{"track", track.str()}, {"plugin", f.pluginId("Yarrow")}})));
    const model::Id fx4 = *model::Id::parse(more["fx"].asString());
    f.fx->refresh();
    press(fx[1], 0);
    press(fx4, ui::kCtrl);
    REQUIRE(f.fx->selection().size() == 2);
    press(fx4, 0, 2);
    CHECK(opened == std::vector<model::Id>{fx4});
    CHECK(f.fx->selection() == std::vector<model::Id>{fx4});
}

TEST_CASE("FX selection drops toggled and moved effects") {
    Fixture f;
    if (!f.ok) return;
    const auto track = f.addTrack("Source"), other = f.addTrack("Destination");
    auto transaction = requireValue(f.app->beginTransaction(kTestOrigin, "Offline FX fixture"));
    model::FxInstance effect;
    effect.plugin.id = "com.suppleaudio.test.unavailable";
    effect.offline = true;
    const auto first = f.app->txn().create(effect), second = f.app->txn().create(effect);
    f.app->txn().modify<model::Track>(track, [&](auto& t) { t.chain = {first, second}; });
    REQUIRE(f.app->commitTransaction(transaction));
    REQUIRE(f.fx->open(track));

    f.fx->press(second, 0);
    f.fx->press(first, ui::kCtrl);
    REQUIRE(f.fx->selection() == std::vector<model::Id>{first, second});
    f.fx->press(first, ui::kCtrl);
    CHECK(f.fx->selection() == std::vector<model::Id>{second});
    CHECK(f.fx->selected() == second);

    f.fx->press(first, ui::kCtrl);
    REQUIRE(f.run("fx.move", f.args({{"fx", first.str()}, {"track", other.str()}, {"index", 0}})));
    f.fx->tick();
    CHECK(f.fx->selected() == second);
    CHECK(f.fx->selection() == std::vector<model::Id>{second});
    f.fx->press(second, ui::kCtrl);
    CHECK(f.fx->selection().empty());
    CHECK(f.fx->selected().n == 0);

    // A queued row event can precede the next refresh after agent deletion.
    REQUIRE(f.run("fx.move", f.args({{"fx", first.str()}, {"track", track.str()}, {"index", 0}})));
    f.fx->refresh();
    f.fx->press(second, 0);
    f.fx->press(first, ui::kCtrl);
    REQUIRE(f.run("fx.remove", f.args({{"fx", first.str()}})));
    REQUIRE(f.run("fx.remove", f.args({{"fx", second.str()}})));
    f.fx->press(first, ui::kCtrl);
    CHECK(f.fx->selection().empty());
    CHECK(f.fx->selected().n == 0);
}

TEST_CASE("the FX window's MIDI button learns a controller for a parameter (fx.learn.set)") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    f.fx = std::make_unique<gui::FxWindow>(
        *f.commands, *f.root, *f.panel,
        gui::FxWindow::Hooks{.openLearn =
                                 [&](gui::LearnRequest request) {
                                     gui::openLearnDialog(f.panel->root(), *f.actions, *f.app,
                                                          std::move(request));
                                 }},
        gui::Favourites::defaultFile(gui::test::slug()));
    const model::Id track = f.addTrack("Keys");
    auto made = requireValue(
        f.run("fx.add", f.args({{"track", track.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    // A writable parameter of the plug-in.
    auto described = requireValue(f.run("fx.describe", f.args({{"fx", fx.str()}, {"full", true}})));
    std::string key;
    for (const auto& m : described["params"].asObject()) {
        const json::Value* flags = m.value.find("flags");
        const std::string text = flags ? json::writeCompact(*flags) : "";
        if (text.find("readonly") == std::string::npos &&
            text.find("hidden") == std::string::npos) {
            key = m.key;
            break;
        }
    }
    REQUIRE_FALSE(key.empty());
    REQUIRE(f.fx->open(track));
    f.fx->select(fx);
    f.fx->showParamsTab();
    f.frame();
    REQUIRE(f.uiRoot().find("fx.param.learn." + key));
    CHECK(f.uiRoot().find("fx.param.learn." + key)->valueText() == "MIDI");
    REQUIRE(f.click("fx.param.learn." + key));
    REQUIRE(f.uiRoot().find("learn"));
    CHECK(f.uiRoot().find("learn.soft"));  // a parameter's options
    CHECK(f.app->learning());
    engine::EngineApp::ControlEvent e;
    e.midi.bytes[0] = 0xb1;
    e.midi.bytes[1] = 21;
    e.midi.bytes[2] = 64;
    e.device = "nanoKONTROL2";
    f.actions->controls().hear({e});
    f.frame();
    CHECK(f.uiRoot().find("learn.control.value")->valueText() == "CC 21 · ch 2 · nanoKONTROL2");
    f.snapshot("fx-midi-learn.png");
    REQUIRE(f.click("learn.mode.set"));
    REQUIRE(f.uiRoot().find("learn.mode.menu"));
    f.uiRoot().closePopup();
    REQUIRE(f.click("learn.soft.set"));
    CHECK(f.uiRoot().find("learn.soft.set")->valueText() == "On");
    REQUIRE(f.click("learn.ok"));
    CHECK_FALSE(f.app->learning());
    const model::FxInstance& bound = *f.app->head().fx.find(fx);
    REQUIRE(bound.learn.size() == 1);
    CHECK(bound.learn[0].param == key);
    CHECK(bound.learn[0].control == model::MidiControl{model::ControlKind::Cc, 2, 21, ""});
    CHECK(bound.learn[0].softTakeover);
    f.fx->tick();
    f.frame();
    CHECK(f.uiRoot().find("fx.param.learn." + key)->valueText() == "CC 21");
    f.snapshot("fx-midi-learn-params.png");
    // Remove from the same button.
    REQUIRE(f.click("fx.param.learn." + key));
    REQUIRE(f.click("learn.remove"));
    CHECK(f.app->head().fx.find(fx)->learn.empty());
}

TEST_CASE(
    "the FX window's parameter menu: MIDI learn, Modulate (greyed unless modulatable), lane") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id track = f.addTrack("Keys");
    // A stock plug-in that marks a parameter modulatable (fx.describe), and
    // one writable parameter of it that is not.
    model::Id fx;
    std::string modulatable, fixed, modulatableName;
    auto listed = requireValue(f.run("plugin.list", json::Value::object()));
    for (const char* name : {"Marram", "Coppice"}) {
        std::string plugin;  // a partial build may not have it
        for (const json::Value& p : listed["plugins"].asArray())
            if (const json::Value* n = p.find("name"); n && n->isString() && n->asString() == name)
                plugin = p.find("id")->asString();
        if (plugin.empty()) continue;
        auto made =
            requireValue(f.run("fx.add", f.args({{"track", track.str()}, {"plugin", plugin}})));
        const model::Id id = *model::Id::parse(made["fx"].asString());
        auto described =
            requireValue(f.run("fx.describe", f.args({{"fx", id.str()}, {"full", true}})));
        modulatable.clear();
        fixed.clear();
        for (const auto& m : described["params"].asObject()) {
            const json::Value* flags = m.value.find("flags");
            const std::string text = flags ? json::writeCompact(*flags) : "";
            if (text.find("readonly") != std::string::npos ||
                text.find("hidden") != std::string::npos)
                continue;
            const json::Value* mod = m.value.find("modulatable");
            const json::Value* viaEnvelope = m.value.find("modulatable_by_envelope");
            if (viaEnvelope && viaEnvelope->isBool() && viaEnvelope->asBool()) continue;
            if (mod && mod->isBool() && mod->asBool()) {
                if (modulatable.empty()) {
                    modulatable = m.key;
                    const json::Value* n = m.value.find("name");
                    modulatableName = n && n->isString() ? n->asString() : m.key;
                }
            } else if (fixed.empty()) {
                fixed = m.key;
            }
        }
        if (!modulatable.empty() && !fixed.empty()) {
            fx = id;
            break;
        }
    }
    if (fx == model::Id{}) {
        MESSAGE("skipped: neither Marram nor Coppice is built (a partial build)");
        return;
    }
    REQUIRE(!modulatable.empty());
    REQUIRE(f.fx->open(track));
    f.fx->select(fx);
    f.fx->showParamsTab();
    f.frame();
    const auto menuFor = [&](const std::string& key) -> ui::Node* {
        ui::Node* name = f.uiRoot().find("fx.param.name." + key);
        REQUIRE(name);
        // A long list: scroll the row into view first.
        for (ui::Node* n = name->parent(); n; n = n->parent())
            if (auto* view = dynamic_cast<ui::ScrollView*>(n)) {
                view->scrollTo(view->scroll() + name->bounds().y - view->bounds().y - 20);
                f.frame();
                break;
            }
        const ui::Point p{name->bounds().x + 4, name->bounds().y + name->bounds().h / 2};
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, p, 3});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, p, 3});
        f.frame();
        return f.uiRoot().find("fx.param.menu");
    };
    const auto row = [](ui::Node* menu, const std::string& prefix) {
        const auto items = ui::menuItems(*menu);
        const auto it = std::find_if(items.begin(), items.end(),
                                     [&](const auto& i) { return i.label.rfind(prefix, 0) == 0; });
        REQUIRE_MESSAGE(it != items.end(), prefix);
        return *it;
    };
    ui::Node* menu = menuFor(fixed);
    REQUIRE(menu);
    CHECK_FALSE(row(menu, "Modulate: ").enabled);
    CHECK(row(menu, "Show lane: ").enabled);
    f.uiRoot().closePopup();
    menu = menuFor(modulatable);
    REQUIRE(menu);
    auto modulate = row(menu, "Modulate: ");
    CHECK(modulate.label == "Modulate: " + modulatableName + "…");
    CHECK(modulate.enabled);
    f.uiRoot().closePopup();
    modulate.run();
    ui::Node* sources = f.uiRoot().find("param.modulate.menu");
    REQUIRE(sources);
    auto lfo = row(sources, "LFO");
    f.uiRoot().closePopup();
    const std::size_t before = f.historyCount();
    lfo.run();
    CHECK(f.historyCount() == before + 1);
    const model::Session s = f.app->head();
    REQUIRE(s.modulations.size() == 1);
    CHECK(s.modulations.begin()->value->target == model::EnvTarget{fx, modulatable});
    // The route holds the lane: the menu offers to hide it, not to add one.
    f.fx->tick();
    f.frame();
    menu = menuFor(modulatable);
    REQUIRE(menu);
    CHECK(row(menu, "Hide lane: ").enabled);
    f.uiRoot().closePopup();
    // Its slider shows the route on its travel (an LFO at a quarter of the
    // range: ±0.25), and a drag on the bar under the track sets the depth in
    // one undo step while the panel holds still.
    auto* slider = dynamic_cast<ui::Slider*>(f.uiRoot().find("fx.param." + modulatable));
    REQUIRE(slider);
    REQUIRE(slider->modulation());
    CHECK(slider->modulation()->low == doctest::Approx(-0.25));
    CHECK(slider->modulation()->high == doctest::Approx(0.25));
    const model::Id route = s.modulations.begin()->id;
    const ui::Rect b = slider->bounds();
    const bool left = slider->value() > 0.5;  // away from the cap
    const ui::Point p{left ? b.x + ui::Slider::kInset + 6 : b.right() - ui::Slider::kInset - 6,
                      b.y + b.h / 2 + 4.5f};
    const std::size_t steps = f.historyCount();
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, p, 1});
    for (int i = 1; i <= 10; ++i) {
        f.uiRoot().pointer(
            {ui::PointerEvent::Type::Move, {p.x + (left ? 1 : -1) * i * 4.0f, p.y}, 0});
        f.fx->tick();
        f.frame();
    }
    CHECK(f.uiRoot().find("fx.param." + modulatable) == slider);  // not rebuilt mid-drag
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, {p.x + (left ? 40.0f : -40.0f), p.y}, 1});
    f.fx->tick();
    f.frame();
    CHECK(f.historyCount() == steps + 1);
    CHECK(f.app->head().modulations.find(route)->depth != doctest::Approx(0.25));
}

TEST_CASE("a plain CLAP plug-in's modulatable parameter is editable in the FX window") {
    // A plug-in without semantic keys lists its CLAP parameters; a modulatable
    // one gets a slider over its declared range (fx.param.set by id, a drag
    // one undo step) and the menu's Modulate.
    Fixture f(true);
    if (!f.ok) return;
    const model::Id track = f.addTrack("Raw");
    auto made = requireValue(f.run(
        "fx.add", f.args({{"track", track.str()}, {"plugin", "com.suppleaudio.test.raw-gain"}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    auto described = requireValue(f.run("fx.describe", f.args({{"fx", fx.str()}, {"full", true}})));
    REQUIRE(described["params"].isArray());
    std::string key;
    for (const json::Value& p : described["params"].asArray())
        if (const json::Value* m = p.find("modulatable"); m && m->isBool() && m->asBool())
            key = std::to_string(static_cast<std::uint32_t>(p.find("id")->asDouble()));
    REQUIRE_MESSAGE(!key.empty(), "the raw gain marks its gain modulatable");
    REQUIRE(f.fx->open(track));
    f.fx->select(fx);
    f.fx->showParamsTab();
    f.frame();
    auto* slider = dynamic_cast<ui::Slider*>(f.uiRoot().find("fx.param." + key));
    REQUIRE(slider);
    // A drag sets the value by id, one undo step.
    const std::size_t before = f.historyCount();
    const ui::Rect b = slider->bounds();
    const float y = b.y + b.h / 2 - 3;  // the track, above the modulation bar's place
    const float x0 = b.x + ui::Slider::kInset +
                     static_cast<float>(slider->value()) * (b.w - 2 * ui::Slider::kInset);
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, {x0, y}, 1});
    for (int i = 1; i <= 10; ++i)
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, {x0 - i * 5.0f, y}, 0});
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, {x0 - 50.0f, y}, 1});
    f.fx->tick();
    f.frame();
    CHECK(f.historyCount() == before + 1);
    const auto& params = f.app->head().fx.find(fx)->params;
    const auto saved = params.find(static_cast<std::uint32_t>(std::stoul(key)));
    REQUIRE(saved != params.end());
    // Its menu has Modulate (no lane: a plain parameter has none), which
    // routes the parameter by its CLAP id.
    ui::Node* name = f.uiRoot().find("fx.plain.name.0");
    REQUIRE(name);
    const ui::Point p{name->bounds().x + 4, name->bounds().y + name->bounds().h / 2};
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, p, 3});
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, p, 3});
    f.frame();
    ui::Node* menu = f.uiRoot().find("fx.param.menu");
    REQUIRE(menu);
    std::vector<std::string> labels;
    std::function<void()> modulate;
    for (const auto& item : ui::menuItems(*menu)) {
        labels.push_back(item.label);
        if (item.label.rfind("Modulate: ", 0) == 0) {
            CHECK(item.enabled);
            modulate = item.run;
        }
    }
    CHECK(std::none_of(labels.begin(), labels.end(),
                       [](const std::string& l) { return l.find("lane") != std::string::npos; }));
    REQUIRE(modulate);
    f.uiRoot().closePopup();
    modulate();
    ui::Node* sources = f.uiRoot().find("param.modulate.menu");
    REQUIRE(sources);
    std::function<void()> lfo;
    for (const auto& item : ui::menuItems(*sources))
        if (item.label == "LFO") lfo = item.run;
    REQUIRE(lfo);
    f.uiRoot().closePopup();
    lfo();
    REQUIRE(f.app->head().modulations.size() == 1);
    CHECK(f.app->head().modulations.begin()->value->target == model::EnvTarget{fx, key});
    f.fx->tick();
    f.frame();
    slider = dynamic_cast<ui::Slider*>(f.uiRoot().find("fx.param." + key));
    REQUIRE(slider);
    REQUIRE(slider->modulation());
    CHECK(slider->modulation()->high == doctest::Approx(0.25));
}

TEST_CASE("a parameter's env button adds its envelope, also where a route has the lane") {
    Fixture f;
    if (!f.ok) return;
    const model::Id track = f.addTrack("Bass");
    if (!f.stockPlugins()) return;
    const model::Id fx = f.addFx(track, "Hickory");
    const std::string key = f.modulatableParam(fx);
    REQUIRE_FALSE(key.empty());
    REQUIRE(f.run("modulate", f.args({{"target", f.args({{"fx", fx.str()}, {"param", key}})},
                                      {"source", "lfo"}})));
    REQUIRE(f.app->head().modulations.size() == 1);
    REQUIRE(f.app->head().modulations.begin()->value->lane);
    REQUIRE(f.app->head().envelopes.empty());
    REQUIRE(f.fx->open(track));
    f.fx->select(fx);
    f.fx->showParamsTab();
    f.frame();
    const json::Value now =
        f.call("fx.param.get", f.args({{"fx", fx.str()}, {"param", key}}))["value"];
    REQUIRE(now.isNumber());
    auto* env = dynamic_cast<ui::Button*>(f.uiRoot().find("fx.param.automate." + key));
    REQUIRE(env);
    env->onClick();
    f.frame();
    REQUIRE(f.app->head().envelopes.size() == 1);
    const model::Id made = f.app->head().envelopes.begin()->id;
    const model::Envelope& envelope = *f.app->head().envelopes.begin()->value;
    CHECK(envelope.target == model::EnvTarget{fx, key});
    CHECK(envelope.visible);
    REQUIRE(envelope.points.size() == 1);
    CHECK(envelope.points[0].value == doctest::Approx(now.asDouble()));
    // Hidden, the button shows the same one again.
    f.call("env.set", f.args({{"env", made.str()}, {"visible", false}}));
    f.fx->tick();
    f.frame();
    env = dynamic_cast<ui::Button*>(f.uiRoot().find("fx.param.automate." + key));
    REQUIRE(env);
    env->onClick();
    REQUIRE(f.app->head().envelopes.size() == 1);
    CHECK(f.app->head().envelopes.begin()->value->visible);
}

TEST_CASE("an effect's wet level and bypass have a lane, MIDI learn, and follow what is drawn") {
    Fixture f(true);
    if (!f.ok) return;
    const model::Id track = f.addTrack("Vocal");
    const auto add = [&](const char* plugin) {
        return *model::Id::parse(
            f.call("fx.add", f.args({{"track", track.str()}, {"plugin", plugin}}))["fx"]
                .asString());
    };
    const model::Id synth = add("com.suppleaudio.test.sine"),
                    gain = add("com.suppleaudio.test.gain");
    REQUIRE(f.fx->open(track));
    f.frame();
    const auto menuOf = [&](const std::string& node) {
        const ui::Node* on = f.uiRoot().find(node);
        REQUIRE(on);
        const ui::Point at{on->bounds().x + on->bounds().w / 2,
                           on->bounds().y + on->bounds().h / 2};
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, at, 3});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, at, 3});
        f.frame();
        auto* menu = f.root->find("fx.host.menu");
        if (!menu) menu = f.uiRoot().find("fx.host.menu");
        REQUIRE(menu);
        return ui::menuItems(*menu);
    };
    const auto choose = [&](const std::string& node, std::string_view label) {
        const auto items = menuOf(node);
        const auto row = std::ranges::find(items, label, &ui::MenuItem::label);
        REQUIRE(row != items.end());
        CHECK(row->enabled);
        const auto pick = row->run;
        f.snapshot("fx-host-menu.png");
        f.key("Escape");
        pick();
        f.fx->tick();
        f.frame();
    };
    choose("fx.wet." + gain.str(), "Show lane: Wet level");
    choose("fx.bypass." + gain.str(), "Show lane: Bypass");
    REQUIRE(f.app->head().envelopes.size() == 2);
    const auto& lanes = f.app->head().envelopes;
    CHECK(lanes.begin()->value->target == model::EnvTarget{gain, "host.wet"});
    CHECK(lanes.begin()->value->points == std::vector<model::EnvPoint>{{0, 100}});
    CHECK(std::next(lanes.begin())->value->target == model::EnvTarget{gain, "host.bypass"});
    // An instrument has no dry sound to mix with: its row has no wet level, and the rest of it
    // stands where that of an effect does.
    CHECK_FALSE(f.uiRoot().find("fx.wet." + synth.str()));
    CHECK(f.uiRoot().find("fx.bypass." + synth.str())->bounds().x ==
          f.uiRoot().find("fx.bypass." + gain.str())->bounds().x);
    // Drawn, the row shows what plays at the playhead.
    f.call("env.points.set",
           json::parse(R"({"env":")" + lanes.begin()->id.str() +
                       R"(","points":[{"beat":0,"value":20},{"beat":4,"value":20}]})")
               .value());
    f.call("env.points.set",
           json::parse(R"({"env":")" + std::next(lanes.begin())->id.str() +
                       R"(","points":[{"beat":0,"value":1},{"beat":4,"value":1}]})")
               .value());
    f.fx->tick();
    f.frame();
    auto* slider = dynamic_cast<ui::Slider*>(f.uiRoot().find("fx.wet." + gain.str()));
    REQUIRE(slider);
    CHECK(slider->value() == doctest::Approx(0.2));
    auto* bypass = dynamic_cast<ui::Button*>(f.uiRoot().find("fx.bypass." + gain.str()));
    REQUIRE(bypass);
    CHECK(bypass->valueText() == "Bypassed");
    f.snapshot("fx-host-drawn.png");
}

TEST_CASE("an instrument that sound goes into has a wet level in its row") {
    Fixture f(true);
    if (!f.ok) return;
    const model::Id track = f.addTrack("Heard");
    const auto add = [&](const char* plugin) {
        return f.call("fx.add", f.args({{"track", track.str()}, {"plugin", plugin}}))
            .find("fx")
            ->asString();
    };
    const auto plays = add("com.suppleaudio.test.sine"),
               hears = add("com.suppleaudio.test.heard-gain");
    REQUIRE(f.app->plugins().find("com.suppleaudio.test.heard-gain")->instrument);
    REQUIRE(f.fx->open(track));
    CHECK_FALSE(f.uiRoot().find("fx.wet." + plays));
    CHECK(f.uiRoot().find("fx.wet." + hears));
}

TEST_CASE("the parameter page shows what a drawn curve plays, and a hand on a control wins") {
    // One with named parameters, one with a slider for each that it has, of which this one's goes
    // from 0 to 1.
    for (const char* plugin : {"com.suppleaudio.test.gain", "com.suppleaudio.test.fixed-gain"}) {
        CAPTURE(plugin);
        Fixture f(true);
        if (!f.ok) return;
        const model::Id track = f.addTrack("Drawn");
        const json::Value made =
            f.call("fx.add", f.args({{"track", track.str()}, {"plugin", plugin}}));
        const std::string fx = made.find("fx")->asString();
        const bool named = std::string_view(plugin).ends_with(".gain");
        const std::string key = named ? "gain" : "0";
        REQUIRE(f.fx->open(track));
        f.fx->select(*model::Id::parse(fx));
        f.fx->showParamsTab();
        const auto slider = [&] {
            auto* node = dynamic_cast<ui::Slider*>(f.uiRoot().find("fx.param." + key));
            REQUIRE(node);
            return node;
        };
        const auto text = [&] {
            const auto* node =
                f.uiRoot().find(named ? "fx.param.text.gain" : std::string("fx.plain.value.0"));
            REQUIRE(node);
            return node->valueText();
        };
        const auto pass = [&] {  // one turn of the window's loop
            f.fx->tick();
            f.frame();
        };
        const auto set = [&](double value) {
            f.exec("fx.param.set", R"({"fx":")" + fx + R"(","values":{")" + key +
                                       "\":" + std::to_string(value) + "}}");
            pass();
            return std::pair{slider()->value(), text()};
        };
        const double quiet = named ? -24 : 0.1, loud = named ? -6 : 0.4;
        const auto low = set(quiet), high = set(loud), own = set(named ? 0 : 0.6);
        REQUIRE(low.first < high.first);
        const auto point = [](double beat, double value) {
            return "{\"beat\":" + std::to_string(beat) + ",\"value\":" + std::to_string(value) +
                   "}";
        };
        f.exec("env.add", R"({"fx":")" + fx + R"(","param":")" + key + R"(","points":[)" +
                              point(0, quiet) + "," + point(4, quiet) + "," + point(4, loud) + "," +
                              point(8, loud) + "]}");
        const auto at = [&](double beat) {
            f.exec("transport.seek", R"({"beat":)" + std::to_string(beat) + "}");
            pass();
            return std::pair{slider()->value(), text()};
        };
        CHECK(at(1) == low);
        CHECK(at(6) == high);
        f.snapshot("fx-params-drawn.png");
        // Where nothing moves, nothing is drawn.
        f.fx->tick();
        CHECK_FALSE(f.uiRoot().wantsFrame());

        const auto b = slider()->bounds();
        const ui::Point from{b.x + b.w / 2, b.y + b.h / 2}, to{b.x + b.w * 0.9f, from.y};
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, from, 1});
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, to, 1});
        const auto held = std::pair{slider()->value(), text()};
        CHECK(held.first > high.first);
        CHECK(at(1) == held);
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, to, 1});
        pass();
        CHECK(std::pair{slider()->value(), text()} == low);

        if (named) {  // a value half typed stays, and Escape takes it back
            f.uiRoot().focus(f.uiRoot().find("fx.param.text.gain"));
            f.key("Ctrl+A");
            f.type("-1");
            CHECK(at(6) == std::pair{high.first, std::string("-1")});
            const auto version = f.app->head().version;
            f.key("Escape");
            CHECK(f.fx->isOpen());
            CHECK(text() == high.second);
            f.uiRoot().focus(nullptr);
            CHECK(f.app->head().version == version);
        }
        f.exec("env.remove", R"({"env":"en_1"})");
        pass();
        CHECK(slider()->value() > high.first);  // its own again: where the hand left it
        CHECK(own.first > high.first);
    }
}

TEST_CASE("a parameter reached through its envelope takes Modulate; an idle route says why") {
    // A plug-in parameter that is automatable but not modulatable (the fixed
    // gain's, as any VST3 one) is marked modulatable_by_envelope. Its row is
    // editable and its Modulate enabled; modulate adds the one-point envelope
    // that carries the route, and with that envelope off the route is idle and
    // the menu names the reason.
    Fixture f(true);
    if (!f.ok) return;
    const model::Id track = f.addTrack("Fixed");
    auto made = requireValue(f.run(
        "fx.add", f.args({{"track", track.str()}, {"plugin", "com.suppleaudio.test.fixed-gain"}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    auto described = requireValue(f.run("fx.describe", f.args({{"fx", fx.str()}, {"full", true}})));
    REQUIRE(described["params"].isArray());
    std::string key;
    for (const json::Value& p : described["params"].asArray())
        if (const json::Value* m = p.find("modulatable_by_envelope");
            m && m->isBool() && m->asBool())
            key = std::to_string(static_cast<std::uint32_t>(p.find("id")->asDouble()));
    REQUIRE_MESSAGE(!key.empty(), "the fixed gain's gain is reached through its envelope");
    REQUIRE(f.fx->open(track));
    f.fx->select(fx);
    f.fx->showParamsTab();
    f.frame();
    REQUIRE(dynamic_cast<ui::Slider*>(f.uiRoot().find("fx.param." + key)));
    auto openMenu = [&]() -> ui::Node* {
        ui::Node* name = f.uiRoot().find("fx.plain.name.0");
        REQUIRE(name);
        const ui::Point p{name->bounds().x + 4, name->bounds().y + name->bounds().h / 2};
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, p, 3});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, p, 3});
        f.frame();
        return f.uiRoot().find("fx.param.menu");
    };
    auto labels = [](ui::Node* menu) {
        std::vector<std::string> out;
        for (const auto& item : ui::menuItems(*menu)) out.push_back(item.label);
        return out;
    };
    ui::Node* menu = openMenu();
    REQUIRE(menu);
    std::function<void()> modulate;
    for (const auto& item : ui::menuItems(*menu))
        if (item.label.rfind("Modulate: ", 0) == 0) {
            CHECK(item.enabled);
            modulate = item.run;
        }
    REQUIRE(modulate);
    f.uiRoot().closePopup();
    modulate();
    ui::Node* sources = f.uiRoot().find("param.modulate.menu");
    REQUIRE(sources);
    std::function<void()> lfo;
    for (const auto& item : ui::menuItems(*sources))
        if (item.label == "LFO") lfo = item.run;
    REQUIRE(lfo);
    f.uiRoot().closePopup();
    lfo();
    const model::Session s = f.app->head();
    REQUIRE(s.modulations.size() == 1);
    CHECK(s.modulations.begin()->value->target == model::EnvTarget{fx, key});
    std::optional<model::Id> env;
    for (const auto& e : s.envelopes)
        if (e.value->target == model::EnvTarget{fx, key}) env = e.id;
    REQUIRE_MESSAGE(env, "modulate added the envelope that carries the route");
    f.fx->tick();
    f.frame();
    // Its row carries the mixer slot's modulation mark after the name, in
    // signal-cv; dimmed while every route is off.
    // The rows are on the chain tab: the name's accessible text there.
    std::string plain;  // the name as drawn
    const auto mark = [&]() -> std::string {
        f.fx->showChainTab();
        f.frame();
        std::string out;
        if (const auto* name = dynamic_cast<ui::Label*>(f.uiRoot().find("fx.name." + fx.str()))) {
            plain = name->text();
            out = name->valueText();
        }
        f.fx->showParamsTab();
        f.frame();
        return out;
    };
    REQUIRE_FALSE(mark().empty());
    CHECK(mark() == plain + " (modulated)");
    const std::string route = s.modulations.begin()->id.str();
    REQUIRE(f.run("modulation.set", f.args({{"modulation", route}, {"enabled", false}})));
    f.fx->tick();
    CHECK(mark() == plain + " (modulation off)");
    REQUIRE(f.run("modulation.set", f.args({{"modulation", route}, {"enabled", true}})));
    f.fx->tick();
    f.frame();
    // It plays: no idle row. The route's source is a row away.
    menu = openMenu();
    REQUIRE(menu);
    for (const std::string& l : labels(menu)) CHECK(l.find("idle") == std::string::npos);
    {
        const auto all = labels(menu);
        CHECK(std::count(all.begin(), all.end(), "Show modulation source") == 1);
    }
    f.uiRoot().closePopup();
    // With its envelope off the route is idle, and the menu says why.
    REQUIRE(f.run("env.set", f.args({{"env", env->str()}, {"active", false}})));
    f.fx->tick();
    f.frame();
    menu = openMenu();
    REQUIRE(menu);
    bool said = false;
    for (const auto& item : ui::menuItems(*menu))
        if (item.label == "Modulation idle: the envelope that carries it is off") {
            CHECK_FALSE(item.enabled);
            said = true;
        }
    std::string rows;
    for (const std::string& l : labels(menu)) rows += l + " | ";
    CHECK_MESSAGE(said, "menu rows: " << rows);
    // Remove modulation: <source> removes the route, one undo step, and
    // leaves the envelope that carried it.
    std::function<void()> remove;
    for (const auto& item : ui::menuItems(*menu))
        if (item.label.starts_with("Remove modulation: ")) {
            CHECK_FALSE(remove);  // one route: one row
            remove = item.run;
        }
    REQUIRE_MESSAGE(remove, "menu rows: " << rows);
    f.uiRoot().closePopup();
    remove();
    CHECK(f.app->head().modulations.size() == 0);
    CHECK(f.app->head().envelopes.find(*env));
    f.fx->tick();
    f.frame();
    CHECK(mark() == plain);  // nothing modulated: no mark
    menu = openMenu();
    REQUIRE(menu);
    for (const std::string& l : labels(menu)) {
        CHECK_FALSE(l.starts_with("Remove modulation"));
        CHECK_FALSE(l.starts_with("Show modulation source"));
    }
    f.uiRoot().closePopup();
    REQUIRE(f.run("history.undo", json::Value::object()));
    CHECK(f.app->head().modulations.size() == 1);
}

TEST_CASE("a knob bound to the last touched parameter follows the panel's last edit") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id track = f.addTrack("Keys");
    auto made = requireValue(
        f.run("fx.add", f.args({{"track", track.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    for (const auto& [number, mode] : {std::pair{16, model::ControlMode::Relative2},
                                       std::pair{17, model::ControlMode::Absolute}}) {
        gui::ActionControl binding;
        binding.action = "control.fx.last";
        binding.control = {model::ControlKind::Cc, 1, number, ""};
        binding.mode = mode;
        f.actions->controls().map().bind(binding);
    }
    auto cc = [&](std::uint8_t number, std::uint8_t value) {
        engine::EngineApp::ControlEvent e;
        e.midi.bytes[0] = 0xb0;
        e.midi.bytes[1] = number;
        e.midi.bytes[2] = value;
        f.actions->controls().hear({e});
    };
    // Nothing touched yet: the action says so.
    std::string error;
    f.notices.onError = [&](const std::string& message) { error = message; };
    cc(16, 65);
    CHECK(error.find("no plug-in parameter was touched") != std::string::npos);
    // An edit in the parameter panel (a typed value) makes it the target.
    REQUIRE(f.fx->open(track));
    f.fx->select(fx);
    f.fx->showParamsTab();
    f.frame();
    auto* field = dynamic_cast<ui::TextField*>(f.uiRoot().find("fx.param.text.gain"));
    REQUIRE(field);
    f.uiRoot().focus(field);
    field->setText("-6");
    REQUIRE(field->onSubmit);
    field->onSubmit("-6");
    f.fx->tick();
    f.frame();
    CHECK(f.uiRoot().find("fx.touched")->valueText() == "Last touched: Hickory · Gain");
    f.snapshot("fx-last-touched.png");
    auto gain = [&] {
        const model::FxInstance& inst = *f.app->head().fx.find(fx);
        return inst.patch->find("params")->find("gain")->asDouble();
    };
    CHECK(gain() == doctest::Approx(-6.0));
    // An encoder nudges it up.
    cc(16, 65);
    const double nudged = gain();
    CHECK(nudged > -6.0);
    // A knob far from the value waits (soft takeover), then follows once it
    // passes the value.
    cc(17, 127);
    CHECK(gain() == doctest::Approx(nudged));
    cc(17, 0);  // crossed it on the way down
    CHECK(gain() < nudged);
    cc(17, 127);  // and now it holds it: straight back up
    CHECK(gain() > nudged);
}

TEST_CASE("golden image: the FX chain") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 2));
    const model::Id track = f.firstChannel();

    REQUIRE(f.fx->open(track));
    f.click("fx.add");
    f.type("Hickory");
    f.key("Return");
    f.click("fx.add");
    f.type("Yarrow");
    f.key("Return");
    CHECK(f.fxStatus() == "Added Yarrow");
    f.click("fx.offline." + f.fx->chain()[0].str());
    f.frame();
    f.golden("fx-chain-dark.png");
}

TEST_CASE("the FX chain badges each effect's state, and a failed one offers a restart") {
    Fixture f;
    if (!f.ok) return;
    const model::Id track = f.addTrack("Guitar");
    REQUIRE(f.fx->open(track));
    f.click("fx.add");
    f.type("Hickory");
    f.key("Return");
    REQUIRE(f.fx->chain().size() == 1);
    const model::Id fx = f.fx->chain()[0];
    CHECK(f.uiRoot().find("fx.badge." + fx.str())->valueText() == "in-process (default)");
    f.click("fx.offline." + fx.str());
    CHECK(f.uiRoot().find("fx.badge." + fx.str())->valueText() == "in-process (default) · offline");
    f.click("fx.offline." + fx.str());  // back on
    CHECK(f.uiRoot().find("fx.badge." + fx.str())->valueText() == "in-process (default)");
    // The isolation modes and a failed instance compose the same badge.
    model::FxInstance inst;
    inst.isolation = model::Isolation::Dedicated;
    CHECK(gui::FxWindow::badgeText(inst, model::Isolation::Dedicated, false) == "isolated");
    inst.isolation = model::Isolation::SharedBridge;
    inst.offline = true;
    CHECK(gui::FxWindow::badgeText(inst, model::Isolation::SharedBridge, true) ==
          "shared bridge · offline · failed");
    // On inherit: where the preference put it, marked as the default.
    inst.isolation = model::Isolation::Inherit;
    inst.offline = false;
    CHECK(gui::FxWindow::badgeText(inst, model::Isolation::SharedBridge, false) ==
          "shared bridge (default)");
    CHECK(gui::FxWindow::badgeText(inst, model::Isolation::InProcess, false) ==
          "in-process (default)");
    // A healthy engine reports no failure: no Restart button, and tick() keeps
    // the set empty.
    f.fx->tick();
    CHECK(f.fx->attention().failed().empty());
    CHECK(f.uiRoot().find("fx.restart." + fx.str()) == nullptr);
}

TEST_CASE("an effect's badge offers where it runs, and what that is by the preference") {
    Fixture f(true);
    if (!f.ok) return;
    struct Bridge {
        Bridge() { host::setBridgeExecutable(SUPPLE_BRIDGE_PATH); }
        ~Bridge() { host::setBridgeExecutable({}); }
    } bridge;
    const model::Id track = f.addTrack("Bridged");
    const auto fx = *model::Id::parse(
        f.call("fx.add",
               f.args({{"track", track.str()}, {"plugin", "com.suppleaudio.test.sine"}}))["fx"]
            .asString());
    REQUIRE(f.fx->open(track));
    const std::string badge = "fx.badge." + fx.str();
    const auto open = [&]() -> const ui::Node& {
        REQUIRE(f.click(badge));
        const ui::Node* menu = f.uiRoot().find("fx.isolation.menu");
        REQUIRE(menu);
        return *menu;
    };
    // The one row that is checked, once `label` was chosen.
    const auto choose = [&](std::string_view label) {
        const ui::Node& menu = open();
        const auto rows = ui::menuItems(menu);
        const auto row = std::ranges::find(rows, label, &ui::MenuItem::label);
        REQUIRE(row != rows.end());
        CHECK(row->enabled);
        const auto at = ui::menuRowCentre(menu, static_cast<std::size_t>(row - rows.begin()));
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, at});
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, at, 1});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, at, 1});
        f.frame();
        const auto after = ui::menuItems(open());
        CHECK(std::ranges::count_if(after, &ui::MenuItem::checked) == 1);
        const auto checked = std::ranges::find_if(after, &ui::MenuItem::checked)->label;
        f.key("Escape");
        CHECK_FALSE(f.uiRoot().popupOpen());
        return checked;
    };
    const auto isolation = [&] { return f.app->head().fx.find(fx)->isolation; };
    const auto first = ui::menuItems(open())[0];
    CHECK(first.label == "As in Preferences (in the app)");
    CHECK(first.checked);
    f.key("Escape");
    const auto steps = f.historyCount();
    CHECK(choose("In its own process") == "In its own process");
    CHECK(isolation() == model::Isolation::Dedicated);
    CHECK(f.historyCount() == steps + 1);
    CHECK(f.uiRoot().find(badge)->valueText() == "isolated");
    CHECK(choose("In a shared bridge process") == "In a shared bridge process");
    CHECK(isolation() == model::Isolation::SharedBridge);
    // The preference moves what leaves it to the preference, and says where to.
    REQUIRE(f.app->setPluginIsolation(model::Isolation::Dedicated));
    CHECK(choose("In the app") == "In the app");
    CHECK(f.uiRoot().find(badge)->valueText() == "in-process");
    CHECK(choose("As in Preferences (in its own process)") ==
          "As in Preferences (in its own process)");
    CHECK(isolation() == model::Isolation::Inherit);
    CHECK(f.uiRoot().find(badge)->valueText() == "isolated (default)");
    REQUIRE(f.run("history.undo", json::Value::object()));
    CHECK(isolation() == model::Isolation::InProcess);
    // Without the bridge there is one place, and the others say why.
    host::setBridgeExecutable({});
    const auto rows = ui::menuItems(open());
    CHECK(rows[0].label == "As in Preferences (in the app)");
    CHECK(rows[2].enabled);
    CHECK_FALSE(rows[3].enabled);
    CHECK(rows[4].label == "In its own process (the bridge is not installed)");
    CHECK_FALSE(rows[4].enabled);
    f.snapshot("fx-isolation-menu.png");
}

TEST_CASE("an effect's badge oversamples it and runs it beside the one above, and says so") {
    Fixture f(true);
    if (!f.ok) return;
    const model::Id track = f.addTrack("Drums");
    for (int k = 0; k < 2; ++k)
        REQUIRE(f.run("fx.add", f.args({{"track", track.str()},
                                        {"plugin", "com.suppleaudio.test.tremolo"}})));
    REQUIRE(f.fx->open(track));
    f.frame();
    const auto chain = f.app->head().tracks.find(track)->chain;
    const auto row = [&](model::Id fx, std::string_view label) -> std::optional<ui::MenuItem> {
        REQUIRE(f.click("fx.badge." + fx.str()));
        std::optional<ui::MenuItem> found;
        for (const auto& item : ui::menuItems(*f.uiRoot().find("fx.isolation.menu")))
            if (item.label == label) found = item;
        f.uiRoot().closePopup();
        return found;
    };
    const auto choose = [&](model::Id fx, std::string_view label) {
        const auto item = row(fx, label);
        REQUIRE(item);
        item->run();
        f.frame();
    };
    const auto badge = [&](model::Id fx) {
        return f.uiRoot().find("fx.badge." + fx.str())->valueText();
    };
    constexpr std::string_view kBeside = "In parallel with the one above";
    CHECK_FALSE(row(chain[0], kBeside));  // there is none
    choose(chain[1], kBeside);
    choose(chain[1], "Oversample 4×");
    CHECK(f.app->head().fx.find(chain[1])->parallel);
    CHECK(f.app->head().fx.find(chain[1])->oversampling == 4);
    CHECK(badge(chain[1]) == "in-process (default) · 4× · parallel");
    CHECK(row(chain[1], "Oversample 4×")->checked);
    CHECK_FALSE(row(chain[1], "Oversample 2×")->checked);
    constexpr std::string_view kRest = "Rest while it hears nothing";
    choose(chain[0], kRest);
    CHECK(f.app->head().fx.find(chain[0])->autoBypassOnSilence);
    CHECK(badge(chain[0]) == "in-process (default) · rests");
    choose(chain[0], kRest);
    REQUIRE(f.click("fx.badge." + chain[1].str()));
    f.snapshot("fx-how-it-runs.png");
    f.uiRoot().closePopup();
    // Each again turns it off.
    choose(chain[1], kBeside);
    choose(chain[1], "Oversample 4×");
    CHECK(badge(chain[1]) == "in-process (default)");
    CHECK(badge(chain[0]) == "in-process (default)");
}

TEST_CASE("the stock plug-ins, which never say that they may rest, don't offer it") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id track = f.addTrack("Stock");
    const auto fx = f.addFx(track, "Hickory");
    REQUIRE(f.fx->open(track));
    f.frame();
    REQUIRE(f.click("fx.badge." + fx.str()));
    const auto rows = ui::menuItems(*f.uiRoot().find("fx.isolation.menu"));
    CHECK(std::ranges::count(rows, "Oversample 2×", &ui::MenuItem::label) == 1);
    CHECK(std::ranges::count(rows, "Rest while it hears nothing", &ui::MenuItem::label) == 0);
}

TEST_CASE("a disabled plug-in is marked in the FX chain, with Enable on its row") {
    Fixture f;
    if (!f.ok) return;
    std::vector<model::Id> enabled;
    gui::FxWindow::Hooks hooks;
    hooks.enableFx = [&](model::Id fx) { enabled.push_back(fx); };
    f.fx = std::make_unique<gui::FxWindow>(*f.commands, *f.root, *f.panel, std::move(hooks),
                                           gui::Favourites::defaultFile(gui::test::slug()));
    const model::Id track = f.addTrack("Guitar");
    REQUIRE(f.fx->open(track));
    f.click("fx.add");
    f.type("Hickory");
    f.key("Return");
    REQUIRE(f.fx->chain().size() == 1);
    const std::string id = f.fx->chain()[0].str();
    CHECK(f.uiRoot().find("fx.enable." + id) == nullptr);
    CHECK(f.uiRoot().find("fx.badge." + id)->valueText() == "in-process (default)");
    REQUIRE(
        f.run("plugin.override", f.args({{"plugin", f.pluginId("Hickory")}, {"mode", "disable"}})));
    f.fx->tick();  // the window follows the override with no change to the project
    f.frame();
    REQUIRE(f.uiRoot().find("fx.enable." + id));
    CHECK(
        f.uiRoot().find("fx.badge." + id)->valueText().find("disabled after an unexpected close") ==
        0);
    CHECK(f.uiRoot().find("fx.badge." + id)->valueText().find("audio passes through") !=
          std::string::npos);
    f.snapshot("fx-disabled.png");
    // It is not loaded, so there is no editor to open: the button is off, and a double click on
    // the row says why in the status line.
    CHECK_FALSE(f.uiRoot().find("fx.editor." + id)->enabled);
    // Everything that acts on a plug-in that is not loaded is off; Enable and Remove are not.
    for (const char* button : {"bypass", "offline", "params", "presets"})
        CHECK_FALSE(f.uiRoot().find(std::string("fx.") + button + "." + id)->enabled);
    CHECK(f.uiRoot().find("fx.enable." + id)->enabled);
    CHECK(f.uiRoot().find("fx.remove." + id)->enabled);
    CHECK(f.uiRoot().find("fx.badge." + id)->valueText().find("disabled") == 0);
    {
        const ui::Rect r = f.uiRoot().find("fx.row." + id)->bounds();
        const ui::Point at{r.x + 6, r.y + 8};
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, at, 1, 2, 0});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, at, 1, 2, 0});
        f.frame();
        CHECK(f.uiRoot().find("fx.status")->valueText().find("not loaded") != std::string::npos);
    }
    REQUIRE(f.click("fx.enable." + id));
    REQUIRE(enabled.size() == 1);
    CHECK(enabled[0].str() == id);
    // Loaded again: the marker goes with no other change.
    REQUIRE(
        f.run("plugin.override", f.args({{"plugin", f.pluginId("Hickory")}, {"mode", "normal"}})));
    f.fx->tick();
    f.frame();
    CHECK(f.uiRoot().find("fx.enable." + id) == nullptr);
    CHECK(f.uiRoot().find("fx.badge." + id)->valueText() == "in-process (default)");
}

TEST_CASE("a failed effect links to the report its bridge's death left") {
    engine::FxFailures failures;
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> shown;
    gui::FxWindow::Hooks hooks;
    hooks.showCrashReport = [&](const std::string& incident) { shown.push_back(incident); };
    hooks.openEditor = [](model::Id) -> Status {
        FAIL_CHECK("cannot open a failed plug-in");
        return {};
    };
    f.fx = std::make_unique<gui::FxWindow>(*f.commands, *f.root, *f.panel, std::move(hooks),
                                           gui::Favourites::defaultFile(gui::test::slug()));
    const model::Id track = f.addTrack("Guitar");
    REQUIRE(f.fx->open(track));
    f.click("fx.add");
    f.type("Hickory");
    f.key("Return");
    REQUIRE(f.fx->chain().size() == 1);
    const std::string id = f.fx->chain()[0].str();
    const auto fx = f.fx->chain().front();
    f.fx->attention().reports = failures;
    // A failure that left no report offers a restart and no link.
    failures[fx].reason = "the plugin reported a processing error";
    f.fx->tick();
    f.frame();
    CHECK(f.uiRoot().find("fx.restart." + id));
    CHECK(f.uiRoot().find("fx.report." + id) == nullptr);
    CHECK(f.fx->attention().failed().at(fx).incident.empty());
    REQUIRE(f.click("fx.editor." + id));
    CHECK(f.fxStatus().find("processing error") != std::string::npos);
    f.fx->press(f.fx->chain().front(), 0, 2);
    CHECK(f.fxStatus().ends_with("Choose Restart to try again."));
    // One that did gets "Report", which opens the viewer on that incident.
    failures[fx] = {"the bridge ended", "0123456789abcdef0123456789abcdef"};
    f.fx->tick();
    f.frame();
    REQUIRE(f.uiRoot().find("fx.report." + id));
    CHECK(f.uiRoot().find("fx.report." + id)->valueText() == "Show report");
    // Next to Restart on the first line; the mode stays quiet and only "failed" is red.
    CHECK(f.uiRoot().find("fx.report." + id)->parent() ==
          f.uiRoot().find("fx.restart." + id)->parent());
    CHECK(f.uiRoot().find("fx.badge." + id)->valueText() == "in-process (default) \u00b7 failed");
    const auto* badge = dynamic_cast<ui::RichText*>(f.uiRoot().find("fx.badge." + id));
    REQUIRE(badge);
    REQUIRE(badge->runs().size() == 2);
    CHECK(badge->runs()[0].colorToken == "ink-quiet");
    CHECK(badge->runs()[1].colorToken == "meter-clip");
    // One that fails is the one to move out of the app: its badge offers that too.
    REQUIRE(f.click("fx.badge." + id));
    CHECK(f.uiRoot().find("fx.isolation.menu"));
    f.key("Escape");
    f.snapshot("fx-failed-report.png");
    CHECK(f.fx->attention().failed().at(fx).incident == "0123456789abcdef0123456789abcdef");
    REQUIRE(f.click("fx.report." + id));
    REQUIRE(shown.size() == 1);
    CHECK(shown[0] == "0123456789abcdef0123456789abcdef");
    failures.clear();  // restarted: both go
    f.fx->tick();
    f.frame();
    CHECK(f.uiRoot().find("fx.restart." + id) == nullptr);
    CHECK(f.uiRoot().find("fx.report." + id) == nullptr);
}

TEST_CASE("the FX chain's pins choose a plugin's channels on a strip with aux channels") {
    Fixture f;
    if (!f.ok) return;
    const model::Id track = f.addTrack("Guitar");
    REQUIRE(f.fx->open(track));
    f.click("fx.add");
    f.type("Hickory");
    f.key("Return");
    REQUIRE(f.fx->chain().size() == 1);
    const model::Id fx = f.fx->chain()[0];
    // A stereo strip: no pins button.
    CHECK(f.uiRoot().find("fx.pins." + fx.str()) == nullptr);
    REQUIRE(f.run("track.set", f.args({{"track", track.str()}, {"channels", 4}})));
    f.fx->refresh();
    f.frame();
    REQUIRE(f.uiRoot().find("fx.pins." + fx.str()));
    CHECK(f.uiRoot().find("fx.pins." + fx.str())->valueText() == "pins 1/2");
    // Rows: In 1/2, In 3/4, rule, Out 1/2, Out 3/4, rule, Key (routes), Key 1/2, Key 3/4.
    std::vector<std::string> ticked;  // the rows the menu ticks, as it opens
    auto pick = [&](int row) {
        REQUIRE(f.click("fx.pins." + fx.str()));
        ui::Node* menu = f.uiRoot().find("fx.pins.menu");
        REQUIRE(menu);
        ticked.clear();
        for (const auto& item : ui::menuItems(*menu))
            if (item.checked) ticked.push_back(item.label);
        const ui::Point p = ui::menuRowCentre(*menu, static_cast<std::size_t>(row));
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, p});
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, p, 1});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, p, 1});
        f.frame();
    };
    using Rows = std::vector<std::string>;
    pick(1);
    CHECK(ticked == Rows{"In 1/2", "Out 1/2", "Key: from key routes only"});
    CHECK(f.app->head().fx.find(fx)->pins.in == std::vector<int>{3, 4});
    CHECK(f.uiRoot().find("fx.pins." + fx.str())->valueText() == "3/4 → 1/2");
    pick(0);  // back to 1/2: stored as the default
    CHECK(ticked == Rows{"In 3/4", "Out 1/2", "Key: from key routes only"});
    CHECK(f.app->head().fx.find(fx)->pins.empty());
    CHECK(gui::FxWindow::pinsText({{3, 4}, {1, 2}, {3, 4}}) == "3/4 → 1/2 · key 3/4");
}

TEST_CASE("a plug-in wider than what its strip connects says so in its row") {
    Fixture f(true);
    if (!f.ok) return;
    const model::Id track = f.addTrack("Film");
    for (const char* plugin : {"com.suppleaudio.test.surround", "com.suppleaudio.test.meter"})
        REQUIRE(f.run("fx.add", f.args({{"track", track.str()}, {"plugin", plugin}})));
    REQUIRE(f.fx->open(track));
    f.frame();
    const auto chain = f.app->head().tracks.find(track)->chain;
    const auto badge = [&](model::Id fx) {
        return f.uiRoot().find("fx.badge." + fx.str())->valueText();
    };
    CHECK(badge(chain[0]).ends_with(" · 2 of 6 channels"));
    // The meter has all it can use, and no output is nothing to warn of.
    CHECK(badge(chain[1]).find(" of ") == std::string::npos);

    // Its pins menu connects them all, and gives the strip the channels, in one step to undo.
    const std::string pins = "fx.pins." + chain[0].str();
    CHECK(f.uiRoot().find("fx.pins." + chain[1].str()) == nullptr);
    const auto choose = [&](const std::string& label) {
        REQUIRE(f.click(pins));
        const auto items = ui::menuItems(*f.uiRoot().find("fx.pins.menu"));
        const auto item = std::ranges::find(items, label, &ui::MenuItem::label);
        REQUIRE(item != items.end());
        const auto run = item->run;
        f.uiRoot().closePopup();
        run();
        f.frame();
    };
    const auto before = f.historyCount();
    choose("All 6 channels");
    const std::vector<int> all{1, 2, 3, 4, 5, 6};
    CHECK(f.historyCount() == before + 1);
    CHECK(f.app->head().tracks.find(track)->channels == 6);
    CHECK(f.app->head().fx.find(chain[0])->pins.in == all);
    CHECK(f.app->head().fx.find(chain[0])->pins.out == all);
    CHECK(badge(chain[0]).find(" of ") == std::string::npos);
    CHECK(f.uiRoot().find(pins)->valueText() == "pins 1/2 · +4 ins · +4 outs");
    f.snapshot("fx-surround.png");
    REQUIRE(f.click(pins));
    CHECK(ui::menuItems(*f.uiRoot().find("fx.pins.menu")).front().checked);
    f.key("Escape");
    choose("In 3/4");  // the first pair alone; the channels after it stay
    CHECK(f.app->head().fx.find(chain[0])->pins.in == std::vector<int>{3, 4, 3, 4, 5, 6});
    CHECK(f.app->head().fx.find(chain[0])->pins.out == all);
    REQUIRE(f.run("history.undo", json::Value::object()));
    REQUIRE(f.run("history.undo", json::Value::object()));
    CHECK(f.app->head().tracks.find(track)->channels == 2);
    CHECK(f.app->head().fx.find(chain[0])->pins.empty());
}

TEST_CASE("the pins menu gives a key with more channels than two as many of the strip's") {
    Fixture f(true);
    if (!f.ok) return;
    const model::Id track = f.addTrack("Film");
    for (const char* plugin :
         {"com.suppleaudio.test.surround-keymix", "com.suppleaudio.test.keymix"})
        REQUIRE(f.run("fx.add", f.args({{"track", track.str()}, {"plugin", plugin}})));
    REQUIRE(f.run("track.set", f.args({{"track", track.str()}, {"channels", 10}})));
    REQUIRE(f.fx->open(track));
    f.frame();
    const auto chain = f.app->head().tracks.find(track)->chain;
    const auto menu = [&](model::Id fx) {
        REQUIRE(f.click("fx.pins." + fx.str()));
        const auto shown = ui::menuItems(*f.uiRoot().find("fx.pins.menu"));
        std::vector<ui::MenuItem> items(shown.begin(), shown.end());
        f.uiRoot().closePopup();
        return items;
    };
    const auto labelled = [&](const std::vector<ui::MenuItem>& items, const char* label) {
        return std::ranges::find(items, label, &ui::MenuItem::label);
    };
    auto items = menu(chain[0]);
    CHECK(labelled(items, "Key 1–6") != items.end());
    const auto rest = labelled(items, "Key 7–10");  // the strip has four of the six
    REQUIRE(rest != items.end());
    rest->run();
    f.frame();
    CHECK(f.app->head().fx.find(chain[0])->pins.key == std::vector<int>{7, 8, 9, 10, 0, 0});
    CHECK(f.uiRoot().find("fx.pins." + chain[0].str())->valueText() == "pins 1/2 · key 7/8 +2");
    items = menu(chain[0]);
    CHECK(labelled(items, "Key 7–10")->checked);
    CHECK_FALSE(labelled(items, "Key 7/8")->checked);
    // A key that has less than all of it says so in the row, whatever keys it.
    const auto badge = [&] { return f.uiRoot().find("fx.badge." + chain[0].str())->valueText(); };
    CHECK(badge().find("key channels") == std::string::npos);
    labelled(items, "Key 7/8")->run();
    f.frame();
    CHECK(badge().ends_with(" and 2 of 6 key channels"));
    labelled(items, "Key: from key routes only")->run();
    f.frame();
    CHECK(badge().find("key channels") == std::string::npos);
    const model::Id bed = f.addTrack("Bed");
    REQUIRE(f.run("route.add", f.args({{"from", bed.str()}, {"fx", chain[0].str()}})));
    f.fx->refresh();
    f.frame();
    CHECK(badge().ends_with(" and 2 of 6 key channels"));
    // A stereo key has pairs to choose from.
    items = menu(chain[1]);
    CHECK(labelled(items, "Key 7/8") != items.end());
    CHECK(labelled(items, "Key 1–6") == items.end());
}

TEST_CASE("the pins of take FX and input FX reach the channels their file or input has") {
    Fixture f(true);
    if (!f.ok) return;
    const model::Id track = f.addTrack("Film");
    const auto item = [&](std::size_t channels) {
        audio::AudioData a;
        a.sampleRate = 48000;
        a.channels.assign(channels, std::vector<float>(4800, 0.1f));
        const auto path = f.dir / ("wide" + std::to_string(channels) + ".wav");
        REQUIRE(audio::writeWav(path, a));
        auto added = requireValue(
            f.run("item.add", f.args({{"track", track.str()}, {"audio_file", path.string()}})));
        return *model::Id::parse(added["take"].asString());
    };
    const auto addTo = [&](const char* place, const std::string& where, const char* chain) {
        auto args = f.args({{place, where}, {"plugin", "com.suppleaudio.test.surround"}});
        if (chain) args["chain"] = chain;
        return *model::Id::parse(requireValue(f.run("fx.add", args))["fx"].asString());
    };
    const auto pinsButton = [&](model::Id fx) {
        f.fx->refresh();
        f.frame();
        const auto* button = f.uiRoot().find("fx.pins." + fx.str());
        return button ? button : f.uiRoot().find("ifx.pins." + fx.str());
    };
    const auto labels = [&](model::Id fx) {
        const auto* button = pinsButton(fx);
        REQUIRE(button);
        REQUIRE(f.click(button->id()));
        return ui::menuItems(*f.uiRoot().find("fx.pins.menu"));
    };

    // A take of six channels: all of them, and nothing about the track changes.
    const model::Id wide = item(6), stereo = item(2);
    const model::Id onWide = addTo("take", wide.str(), nullptr);
    REQUIRE(f.fx->openTake(wide));
    auto items = labels(onWide);
    REQUIRE(items.front().label == "All 6 channels");
    const auto run = items.front().run;
    f.uiRoot().closePopup();
    run();
    f.frame();
    CHECK(f.app->head().fx.find(onWide)->pins.in == std::vector<int>{1, 2, 3, 4, 5, 6});
    CHECK(f.app->head().fx.find(onWide)->pins.out == std::vector<int>{1, 2, 3, 4, 5, 6});
    CHECK(f.app->head().tracks.find(track)->channels == 2);
    CHECK(pinsButton(onWide)->valueText() == "pins 1/2 · +4 ins · +4 outs");
    f.snapshot("fx-take-surround.png");

    // One of two channels has nothing to choose.
    const model::Id onStereo = addTo("take", stereo.str(), nullptr);
    REQUIRE(f.fx->openTake(stereo));
    CHECK(pinsButton(onStereo) == nullptr);

    // An input has the channels the track records; the plug-in's others stay unconnected.
    const model::Id onInput = addTo("track", track.str(), "input");
    REQUIRE(f.fx->open(track));
    CHECK(pinsButton(onInput) == nullptr);
    f.exec("track.set", R"({"track":")" + track.str() + R"(","record_input":[1,2,3,4]})");
    items = labels(onInput);
    REQUIRE(items.front().label == "The input's 4 channels");
    items.front().run();
    CHECK(f.app->head().fx.find(onInput)->pins.in == std::vector<int>{1, 2, 3, 4, 0, 0});
}

TEST_CASE("the FX chain's MIDI out chooses replace or merge for a plug-in that sends notes") {
    Fixture f(true);
    if (!f.ok) return;
    const model::Id track = f.addTrack("Arp");
    REQUIRE(f.run("fx.add",
                  f.args({{"track", track.str()}, {"plugin", "com.suppleaudio.test.note-echo"}})));
    REQUIRE(
        f.run("fx.add", f.args({{"track", track.str()}, {"plugin", "com.suppleaudio.test.sine"}})));
    REQUIRE(f.fx->open(track));
    f.frame();
    const auto& chain = f.app->head().tracks.find(track)->chain;
    REQUIRE(chain.size() == 2);
    const model::Id echo = chain[0], sine = chain[1];
    REQUIRE(f.app->head().fx.find(echo)->plugin.id == "com.suppleaudio.test.note-echo");
    // Only the plug-in that sends notes has the control.
    CHECK(f.uiRoot().find("fx.midiout." + sine.str()) == nullptr);
    REQUIRE(f.uiRoot().find("fx.midiout." + echo.str()));
    CHECK(f.uiRoot().find("fx.midiout." + echo.str())->valueText() == "MIDI out: replace");
    auto pick = [&](int row) {
        REQUIRE(f.click("fx.midiout." + echo.str()));
        ui::Node* menu = f.uiRoot().find("fx.midiout.menu");
        REQUIRE(menu);
        std::vector<std::string> checked;
        for (const auto& item : ui::menuItems(*menu))
            if (item.checked) checked.push_back(item.label);
        CHECK(checked.size() == 1);
        f.snapshot("fx-midi-out.png");
        const ui::Point p = ui::menuRowCentre(*menu, static_cast<std::size_t>(row));
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, p});
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, p, 1});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, p, 1});
        f.frame();
    };
    pick(1);
    CHECK(f.app->head().fx.find(echo)->midiOutput == model::MidiOutputMode::Merge);
    CHECK(f.uiRoot().find("fx.midiout." + echo.str())->valueText() == "MIDI out: merge");
    pick(0);
    CHECK(f.app->head().fx.find(echo)->midiOutput == model::MidiOutputMode::Replace);
    // The chain's MIDI mode (the track's chain_midi), beside the Chain heading.
    REQUIRE(f.uiRoot().find("fx.chain.midi"));
    CHECK(f.uiRoot().find("fx.chain.midi")->valueText() == "MIDI: through the chain");
    auto chainMode = [&](int row) {
        REQUIRE(f.click("fx.chain.midi"));
        ui::Node* menu = f.uiRoot().find("fx.chainmidi.menu");
        REQUIRE(menu);
        f.snapshot("fx-chain-midi.png");
        const ui::Point p = ui::menuRowCentre(*menu, static_cast<std::size_t>(row));
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, p});
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, p, 1});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, p, 1});
        f.frame();
    };
    chainMode(1);
    CHECK(f.app->head().tracks.find(track)->chainMidi == model::ChainMidi::Instrument);
    CHECK(f.uiRoot().find("fx.chain.midi")->valueText() == "MIDI: instrument only");
    chainMode(0);
    CHECK(f.app->head().tracks.find(track)->chainMidi == model::ChainMidi::Bus);
    // A single plug-in, or plug-ins that neither send notes nor two of
    // which take them: nothing to choose.
    REQUIRE(f.run("fx.remove", f.args({{"fx", echo.str()}})));
    f.fx->refresh();
    f.frame();
    CHECK(f.uiRoot().find("fx.chain.midi") == nullptr);
    REQUIRE(
        f.run("fx.add", f.args({{"track", track.str()}, {"plugin", "com.suppleaudio.test.gain"}})));
    f.fx->refresh();
    f.frame();
    CHECK(f.uiRoot().find("fx.chain.midi") == nullptr);
    // A second instrument after the first: both hear notes on the bus.
    REQUIRE(
        f.run("fx.add", f.args({{"track", track.str()}, {"plugin", "com.suppleaudio.test.sine"}})));
    f.fx->refresh();
    f.frame();
    CHECK(f.uiRoot().find("fx.chain.midi") != nullptr);
}

TEST_CASE("FX chain preset buttons save, append and Shift-replace through the bus") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto source = f.addTrack("Source");
    const auto target = f.addTrack("Target");
    REQUIRE(f.run("fx.add", f.args({{"track", source.str()},
                                    {"plugin", f.pluginId("Hickory")},
                                    {"patch", json::parse(R"({"params":{"gain":-6}})").value()}})));
    REQUIRE(f.fx->open(source));
    f.frame();
    const auto beforeSave = f.historyCount();
    REQUIRE(f.click("fx.chain.save"));
    REQUIRE(f.uiRoot().focused()->id() == "fx.chain.name");
    f.type("Guitar");
    f.key("Return");
    CHECK(f.historyCount() == beforeSave);
    CHECK(f.fxStatus() == "Saved Guitar");
    auto listed = requireValue(f.run("fx.chain.list", json::Value::object()));
    CHECK(listed["chains"].size() == 1);
    REQUIRE(f.fx->open(target));
    const auto beforeLoad = f.historyCount();
    REQUIRE(f.click("fx.chain.load"));
    REQUIRE(f.uiRoot().find("fx.chain.menu"));
    f.key("Home");
    f.key("Return");
    CHECK(f.historyCount() == beforeLoad + 1);
    REQUIRE(f.fx->chain().size() == 1);
    const auto loaded = f.fx->chain()[0];
    CHECK(f.app->head().fx.find(loaded)->plugin.id == f.pluginId("Hickory"));
    auto patch = f.run("fx.patch.get", f.args({{"fx", loaded.str()}}));
    auto original = f.run("fx.patch.get", f.args({{"fx", "fx_1"}}));
    REQUIRE(patch);
    REQUIRE(original);
    CHECK(*patch == *original);
    REQUIRE(f.click("fx.chain.load"));
    f.key("Home");
    f.key("Return");
    REQUIRE(f.fx->chain().size() == 2);
    const auto beforeReplace = f.historyCount();
    REQUIRE(f.click("fx.chain.load"));
    f.key("Home");
    f.key("Shift+Return");
    CHECK(f.historyCount() == beforeReplace + 1);
    CHECK(f.fx->chain().size() == 1);
    REQUIRE(f.run("history.undo", json::Value::object()));
    f.fx->refresh();
    CHECK(f.fx->chain().size() == 2);
    // The same controls can target the input chain without changing main FX.
    REQUIRE(f.click("fx.chain.target"));
    REQUIRE(f.click("fx.chain.load"));
    f.key("Home");
    f.key("Return");
    CHECK(f.app->head().tracks.find(target)->inputChain.size() == 1);
    CHECK(f.app->head().tracks.find(target)->chain.size() == 2);
    REQUIRE(f.click("fx.chain.save"));
    f.type("Input");
    f.key("Return");
    CHECK(f.fxStatus() == "Saved Input");
}

TEST_CASE("FX chain preset buttons toggle their popups; a right click deletes a preset") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Source");
    REQUIRE(f.run("fx.add", f.args({{"track", track.str()}, {"plugin", f.pluginId("Hickory")}})));
    REQUIRE(f.fx->open(track));
    for (const char* name : {"Keep", "Drop"}) {
        REQUIRE(f.run("fx.chain.save", f.args({{"track", track.str()}, {"name", name}})));
    }
    // Save chain… shows its name field; pressed again, hides it.
    REQUIRE(f.click("fx.chain.save"));
    CHECK(f.uiRoot().find("fx.chain.prompt")->visible);
    REQUIRE(f.click("fx.chain.save"));
    CHECK_FALSE(f.uiRoot().find("fx.chain.prompt")->visible);
    // Load chain… opens one menu; pressed again, closes it (never a second).
    REQUIRE(f.click("fx.chain.load"));
    REQUIRE(f.uiRoot().find("fx.chain.menu"));
    REQUIRE(f.click("fx.chain.load"));
    CHECK_FALSE(f.uiRoot().find("fx.chain.menu"));
    CHECK(f.uiRoot().find("fx"));  // the FX window itself stays
    REQUIRE(f.click("fx.chain.load"));
    REQUIRE(f.click("fx.chain.load"));
    REQUIRE(f.click("fx.chain.load"));
    CHECK(f.uiRoot().find("fx.chain.menu"));
    // Sorted by name: Drop first. A right click offers to delete it.
    const auto before = f.historyCount();
    f.pressFirstRow("fx.chain.menu", 3);
    REQUIRE(f.click("fx.chain.menu.context"));  // its one item, Delete
    CHECK_FALSE(std::filesystem::exists(f.dir / "chains" / "Drop.json"));
    CHECK(std::filesystem::exists(f.dir / "chains" / "Keep.json"));
    CHECK(f.historyCount() == before);
    CHECK(f.fxStatus() == "Deleted Drop");
    auto* menu = dynamic_cast<ui::List*>(f.uiRoot().find("fx.chain.menu"));
    REQUIRE(menu);
    CHECK(menu->count() == 1);
    // Deleting the last one closes the menu.
    f.pressFirstRow("fx.chain.menu", 3);
    REQUIRE(f.click("fx.chain.menu.context"));
    CHECK_FALSE(f.uiRoot().find("fx.chain.menu"));
    CHECK_FALSE(std::filesystem::exists(f.dir / "chains" / "Keep.json"));
}

TEST_CASE("the FX window shows a take's chain (take FX): add, reorder, no input chain") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Synth");
    auto item = requireValue(f.run("item.add", f.args({{"track", track.str()},
                                                       {"position", 0.0},
                                                       {"length", 4.0},
                                                       {"notation", "1: C4:w"}})));
    const auto take = *model::Id::parse(item["take"].asString());
    REQUIRE(f.run("fx.add", f.args({{"take", take.str()}, {"plugin", f.pluginId("Hickory")}})));
    REQUIRE(f.run("fx.add", f.args({{"take", take.str()}, {"plugin", f.pluginId("Yarrow")}})));
    REQUIRE(f.fx->openTake(take));
    f.frame();
    REQUIRE(f.fx->take());
    CHECK(f.uiRoot().find("fx.title")->valueText().rfind("Take FX: Synth", 0) == 0);
    CHECK(f.fx->chain().size() == 2);
    CHECK(f.fx->inputChain().empty());
    CHECK(f.uiRoot().find("fx.add.input") == nullptr);  // a take has no input chain
    // Preset buttons are for track chains.
    f.click("fx.chain.save");
    CHECK(f.fxStatus() == "Chain presets are for track chains");
    // Opening a track's chain leaves take mode.
    REQUIRE(f.fx->open(track));
    CHECK_FALSE(f.fx->take());
    CHECK(f.fx->chain().empty());
}

TEST_CASE("the FX window shows a launcher clip's take chain") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Keys");
    auto scene = requireValue(f.run("scene.add", f.args({{"name", "Chorus"}})));
    auto clip = requireValue(f.run("clip.add", f.args({{"track", track.str()},
                                                       {"scene", scene["id"].asString()},
                                                       {"notation", "1: C4:q E4:q G4:q E4:q"}})));
    const model::Clip* c = f.app->head().clips.find(*model::Id::parse(clip["clip"].asString()));
    REQUIRE(c);
    REQUIRE(c->activeTake);
    const model::Id take = *c->activeTake;
    REQUIRE(f.run("fx.add", f.args({{"take", take.str()}, {"plugin", f.pluginId("Teasel")}})));
    // A clip's take has no item: the window opens on the clip's track.
    REQUIRE(f.fx->openTake(take));
    f.frame();
    REQUIRE(f.fx->take() == take);
    CHECK(f.uiRoot().find("fx.title")->valueText().rfind("Take FX: Keys", 0) == 0);
    CHECK(f.fx->chain().size() == 1);
    CHECK(f.fx->inputChain().empty());
}

TEST_CASE("FX latency badge follows an effect edit and undo without reopening") {
    Fixture f;
    REQUIRE(f.ok);
    if (!f.stockPlugins()) return;
    const auto track = f.addTrack("Latency");
    REQUIRE(f.run("fx.add", f.args({{"track", track.str()}, {"plugin", f.pluginId("Sundew")}})));
    REQUIRE(f.fx->open(track));
    f.frame();
    const auto effect = f.fx->chain().front();
    auto text = [&] {
        auto* label = f.uiRoot().find("fx.latency." + effect.str());
        REQUIRE(label);
        return label->valueText();
    };
    CHECK(text() == "0 spl");
    auto values = json::Value::object({{"lookahead", "ms2"}});
    REQUIRE(f.run("fx.param.set", f.args({{"fx", effect.str()}, {"values", values}})));
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));

    f.fx->tick();
    f.frame();
    CHECK(text() == "96 spl");
    REQUIRE(f.run("history.undo", json::Value::object()));
    REQUIRE(f.run("fx.restart", f.args({{"fx", effect.str()}})));
    f.fx->tick();
    f.frame();
    CHECK(text() == "0 spl");
}

TEST_CASE("an effect's presets menu loads factory presets and saves and deletes the user's") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Source");
    REQUIRE(f.run("fx.add", f.args({{"track", track.str()}, {"plugin", f.pluginId("Hickory")}})));
    REQUIRE(f.fx->open(track));
    auto factory = requireValue(f.run("fx.patch.list", f.args({{"fx", "fx_1"}})));
    const std::size_t factoryCount = factory["patches"].size();
    REQUIRE(factoryCount > 0);
    // Rows: "Factory", its presets, ["Saved", the user's,] a rule, "Save preset…".
    auto row = [&](std::size_t i, float x = 30) {
        auto* menu = dynamic_cast<ui::List*>(f.uiRoot().find("fx.preset.menu"));
        REQUIRE(menu);
        const auto b = menu->rowBounds(i);
        return ui::Point{x < 0 ? b.right() + x : b.x + x, b.y + b.h / 2};
    };
    auto press = [&](ui::Point at, int button = 1) {
        f.frame();
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, at, 0});
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, at, button});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, at, button});
        f.frame();
    };

    // The button toggles the menu; a click on a factory preset loads it in one step.
    REQUIRE(f.click("fx.presets.fx_1"));
    REQUIRE(f.uiRoot().find("fx.preset.menu"));
    REQUIRE(f.click("fx.presets.fx_1"));
    CHECK_FALSE(f.uiRoot().find("fx.preset.menu"));
    REQUIRE(f.click("fx.presets.fx_1"));
    const auto beforeLoad = f.historyCount();
    press(row(1));
    CHECK_FALSE(f.uiRoot().find("fx.preset.menu"));
    CHECK(f.historyCount() == beforeLoad + 1);
    const std::string first = factory["patches"].at(0).find("name")->asString();
    CHECK(f.fxStatus() == "Loaded " + first);
    // A factory preset has no delete: a right click offers nothing.
    REQUIRE(f.click("fx.presets.fx_1"));
    press(row(1), 3);
    CHECK_FALSE(f.uiRoot().find("fx.preset.menu.context"));
    f.key("Escape");

    // "Save preset…" shows the name field; a taken name needs a second Save.
    REQUIRE(f.run("fx.param.set", f.args({{"fx", "fx_1"}, {"values", f.args({{"gain", -6}})}})));
    if (!f.uiRoot().find("fx.preset.menu")) REQUIRE(f.click("fx.presets.fx_1"));
    press(row(factoryCount + 2));
    CHECK(f.uiRoot().find("fx.preset.prompt")->visible);
    REQUIRE(f.uiRoot().focused()->id() == "fx.preset.name");
    const auto beforeSave = f.historyCount();
    f.type("Mine");
    f.key("Return");
    CHECK(f.fxStatus() == "Saved Mine");
    CHECK_FALSE(f.uiRoot().find("fx.preset.prompt")->visible);
    CHECK(f.historyCount() == beforeSave);
    REQUIRE(f.click("fx.presets.fx_1"));
    press(row(factoryCount + 4));  // past the Saved heading and Mine
    f.type("Mine");
    f.snapshot("fx-presets-save.png");
    f.key("Return");
    CHECK(f.fxStatus() == "“Mine” exists: Save again to replace it");
    f.key("Return");
    CHECK(f.fxStatus() == "Saved Mine");
    auto listed = requireValue(f.run("fx.preset.list", f.args({{"fx", "fx_1"}})));
    REQUIRE(listed["presets"].size() == factoryCount + 1);
    const std::string file = listed["presets"].at(factoryCount).find("path")->asString();
    CHECK(file.starts_with((f.dir / "presets").string()));

    // Loading it back; then its delete mark asks, and Delete removes the file.
    REQUIRE(f.run("fx.param.set", f.args({{"fx", "fx_1"}, {"values", f.args({{"gain", 0}})}})));
    REQUIRE(f.click("fx.presets.fx_1"));
    press(row(factoryCount + 2));
    CHECK(f.fxStatus() == "Loaded Mine");
    auto gain = requireValue(f.run("fx.param.get", f.args({{"fx", "fx_1"}, {"param", "gain"}})));
    CHECK(gain["value"].asDouble() == doctest::Approx(-6));
    // A drawn curve plays on in place of what the preset sets.
    const auto drawn = json::parse(
        R"({"fx":"fx_1","param":"gain","points":[{"beat":0,"value":0},{"beat":8,"value":-3}]})");
    REQUIRE(f.run("env.add", *drawn));
    REQUIRE(f.run("fx.param.set", f.args({{"fx", "fx_1"}, {"values", f.args({{"gain", 0}})}})));
    REQUIRE(f.click("fx.presets.fx_1"));
    press(row(factoryCount + 2));
    CHECK(f.fxStatus() == "Loaded Mine; automation plays one of its settings");
    REQUIRE(f.run("env.remove", f.args({{"env", "en_1"}})));
    REQUIRE(f.click("fx.presets.fx_1"));
    f.uiRoot().pointer({ui::PointerEvent::Type::Move, row(factoryCount + 2, -19), 0});
    f.snapshot("fx-presets.png");
    press(row(factoryCount + 2, -19));
    REQUIRE(f.click("fx.preset.menu.context"));
    CHECK_FALSE(std::filesystem::exists(file));
    CHECK(f.fxStatus() == "Deleted Mine");
    auto* menu = dynamic_cast<ui::List*>(f.uiRoot().find("fx.preset.menu"));
    REQUIRE(menu);
    CHECK(menu->count() == factoryCount + 3);  // the Saved heading went with it
}

TEST_CASE("the presets menu shows a plug-in's own library, by group, and a field filters it") {
    Fixture f(false, Fixture::Bundle::Archived, {FIXTURE_PRESETS_PATH});
    if (!f.ok) return;
    struct Bridge {
        Bridge() { host::setBridgeExecutable(SUPPLE_BRIDGE_PATH); }
        ~Bridge() { host::setBridgeExecutable({}); }
    } bridge;
    const auto banks = f.dir / "banks";
    const auto write = [&](const char* name, const char* text) {
        std::filesystem::create_directories((banks / name).parent_path());
        std::ofstream(banks / name, std::ios::binary) << text;
    };
    write("Bass/Low.bank", "0.25 Deep\n0.375 Same\n");
    write("Lead/Same.bank", "0.75\n");
    const auto folder = banks.u8string();
    const preset_files::Variable where("SUPPLE_PRESET_FIXTURE_FOLDER",
                                       {folder.begin(), folder.end()});
    const auto track = f.addTrack("Source");
    const auto fx = f.addFx(track, "Test Bank");
    REQUIRE(f.run("fx.preset.save", f.args({{"fx", fx.str()}, {"name", "Mine"}})));
    REQUIRE(f.fx->open(track));
    const std::string button = "fx.presets." + fx.str();
    const auto rows = [&] {
        auto* menu = dynamic_cast<ui::List*>(f.uiRoot().find("fx.preset.menu"));
        REQUIRE(menu);
        return menu->count();
    };
    const auto note = [&]() -> const ui::Node& {
        const auto* label = f.uiRoot().find("fx.preset.note");
        REQUIRE(label);
        return *label;
    };
    // The search that runs ends (a caller who asks for one meanwhile shares it), and the window
    // sees it.
    const auto searched = [&] {
        const auto known = f.call("fx.preset.list",
                                  f.args({{"fx", fx.str()}, {"refresh", true}, {"wait", false}}));
        f.call("job.wait", f.args({{"job", *known.find("job")}}));
        f.fx->tick();
        f.frame();
    };
    const auto level = [&] {
        const auto& state = f.app->head().fx.find(fx)->state;
        REQUIRE(state);
        float value = 0;
        std::memcpy(&value, f.app->head().blobs.at(*state)->data.data(), sizeof value);
        return value;
    };

    // The menu is there at once, with what is known: "Saved", Mine, a rule, "Save preset…".
    REQUIRE(f.click(button));
    CHECK(rows() == 4);
    CHECK(note().visible);
    CHECK(note().valueText() == "Searching the plug-in’s library…");
    CHECK(f.uiRoot().focused()->id() == "fx.preset.search");
    searched();
    // "Plug-in library", and Bass (Deep, Same), Lead (Same), Loud (Half) and Soft (Eighth).
    CHECK(rows() == 4 + 1 + 4 + 5);
    CHECK_FALSE(note().visible);
    f.snapshot("fx-presets-library.png");
    f.type("deep");
    CHECK(rows() == 3);  // its heading, its group and itself
    const auto before = f.historyCount();
    f.key("Return");
    CHECK_FALSE(f.uiRoot().find("fx.preset.menu"));
    CHECK(f.fxStatus() == "Loaded Deep");
    CHECK(f.historyCount() == before + 1);
    CHECK(level() == 0.25f);

    // Opened again it shows them while it searches again. A group is found by its name, and the
    // one of two of a name that is chosen is the one that loads.
    REQUIRE(f.click(button));
    CHECK(rows() == 14);
    CHECK(note().visible);
    f.type("LEAD");
    CHECK(rows() == 3);
    f.key("Down");
    f.key("Return");
    CHECK(f.fxStatus() == "Loaded Same");
    CHECK(level() == 0.75f);
    REQUIRE(f.click(button));
    f.type("nothing like it");
    CHECK(rows() == 1);
    f.key("Return");
    CHECK(f.uiRoot().find("fx.preset.menu"));
    f.key("Escape");
    CHECK_FALSE(f.uiRoot().find("fx.preset.menu"));
    searched();

    // A plug-in that cannot say what it has: the line says why, and what was found stays.
    const preset_files::Variable fault("SUPPLE_PRESET_FIXTURE", "crash");
    REQUIRE(f.click(button));
    searched();
    CHECK(rows() == 14);
    CHECK(note().visible);
    CHECK(note().valueText().starts_with("the plugin crashed its preset search with "));
    f.snapshot("fx-presets-failed.png");
    f.key("Escape");
}

TEST_CASE("double clicking empty FX chain space adds to its main, input or take chain") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Empty chain");
    REQUIRE(f.fx->open(track));
    auto doubleClick = [&](ui::Point p, int clicks = 2, int button = 1) {
        f.panel->root().pointer({ui::PointerEvent::Type::Down, p, button, clicks, 0});
        f.panel->root().pointer({ui::PointerEvent::Type::Up, p, button, clicks, 0});
        f.frame();
    };
    f.frame();
    // An empty chain says nothing (no hint line): its space is the body
    // below the section's heading.
    CHECK_FALSE(f.panel->root().find("fx.empty"));
    f.snapshot("fx-empty-chain.png");
    const auto body = f.panel->root().find("fx.body")->bounds();
    const ui::Point empty{body.x + 20, body.bottom() - 20};
    doubleClick(empty, 1);
    CHECK_FALSE(f.fx->browser().isOpen());
    doubleClick(empty, 2, 3);
    CHECK_FALSE(f.fx->browser().isOpen());
    doubleClick(empty);
    REQUIRE(f.fx->browser().isOpen());
    CHECK(f.panel->root().find("browser"));
    CHECK_FALSE(f.root->find("browser"));
    f.fx->browser().onAdd()(f.pluginId("Hickory"));
    f.fx->browser().close();
    CHECK(f.fx->chain().size() == 1);
    f.frame();
    const auto list = f.panel->root().find("fx.body")->bounds();
    doubleClick({list.x + 20, list.bottom() - 20});
    REQUIRE(f.fx->browser().isOpen());  // below the final effect row
    f.fx->browser().close();
    f.frame();
    const auto input = f.panel->root().find("ifx.empty")->bounds();
    doubleClick({input.x + 20, input.y + input.h / 2});
    REQUIRE(f.fx->browser().isOpen());
    f.fx->browser().onAdd()(f.pluginId("Hickory"));
    f.fx->browser().close();
    CHECK(f.fx->inputChain().size() == 1);
    auto made = requireValue(f.run("item.add", f.args({{"track", track.str()},
                                                       {"position", 0.0},
                                                       {"length", 4.0},
                                                       {"notation", "1: C4:w"}})));
    const auto take = *model::Id::parse(made["take"].asString());
    REQUIRE(f.fx->openTake(take));
    f.frame();
    CHECK_FALSE(f.panel->root().find("fx.empty"));
    f.snapshot("fx-empty-take-chain.png");
    const auto takeBody = f.panel->root().find("fx.body")->bounds();
    doubleClick({takeBody.x + 20, takeBody.bottom() - 20});
    REQUIRE(f.fx->browser().isOpen());
    f.fx->browser().onAdd()(f.pluginId("Hickory"));
    f.fx->browser().close();
    CHECK(f.fx->chain().size() == 1);
    CHECK(f.app->head().tracks.find(track)->chain.size() == 1);
    CHECK(f.app->head().tracks.find(track)->inputChain.size() == 1);
    views::Selection selection;
    REQUIRE(f.fx->openToAdd(selection, track.str()));
    CHECK(f.root->find("browser"));  // the strip's standalone browser stays on main
    CHECK_FALSE(f.panel->root().find("browser"));
}

TEST_CASE("FX header arrows and menu switch among the strips in mixer order") {
    Fixture f;
    if (!f.ok) return;
    const auto first = f.addTrack("First");
    const auto added =
        requireValue(f.run("track.add", f.args({{"type", "buss"}, {"name", "Bus"}})));
    const auto bus = *model::Id::parse(added.find("track")->asString());
    const auto second = f.addTrack("Second");
    const model::Id master = f.app->head().project->masters.front();
    REQUIRE(f.fx->open(first));
    REQUIRE(f.click("fx.tab.params"));
    // Project order with masters pinned last, wrapping at both ends.
    for (model::Id want : {bus, second, master, first}) {
        REQUIRE(f.click("fx.track.next"));
        CHECK(f.fx->track() == want);
    }
    REQUIRE(f.click("fx.track.prev"));
    CHECK(f.fx->track() == master);
    CHECK(f.panel->root().find("fx.params.chooser"));  // still on Parameters
    REQUIRE(f.click("fx.title"));
    const auto* menu = f.panel->root().find("fx.track.menu");
    REQUIRE(menu);
    f.snapshot("fx-track-menu.png");
    std::vector<std::string> rows;
    for (const auto& item : ui::menuItems(*menu))
        rows.push_back(item.separator ? "-" : item.label + (item.checked ? "*" : ""));
    CHECK(rows == std::vector<std::string>{"First", "Bus", "Second", "-", "Master*"});
    const auto pick = ui::menuItems(*menu)[2].run;  // the menu goes as it runs
    pick();
    CHECK(f.fx->track() == second);
    CHECK_FALSE(f.panel->root().popupOpen());
    // One divider for all the masters.
    f.call("track.add", f.args({{"type", "master"}, {"name", "Cue"}}));
    f.fx->tick();
    REQUIRE(f.click("fx.title"));
    menu = f.panel->root().find("fx.track.menu");
    REQUIRE(menu);
    const auto two = ui::menuItems(*menu);
    CHECK(two.size() == 6);
    CHECK(std::ranges::count(two, true, &ui::MenuItem::separator) == 1);
}

TEST_CASE("FX native title follows track switches, renames and take headers") {
    Fixture f;
    if (!f.ok) return;
    const auto first = f.addTrack("First"), second = f.addTrack("Second");
    REQUIRE(f.fx->open(first));
    const auto window = f.panel->window()->id();
    auto title = [&] { return std::string(SDL_GetWindowTitle(f.panel->window()->sdl())); };
    auto matchesHeader = [&] { CHECK(title() == f.panel->root().find("fx.title")->valueText()); };
    CHECK(title() == "FX: First");
    matchesHeader();
    REQUIRE(f.fx->open(second));
    CHECK(f.panel->window()->id() == window);
    CHECK(title() == "FX: Second");
    matchesHeader();
    REQUIRE(f.run("track.set", f.args({{"track", second.str()}, {"name", "Renamed"}})));
    f.fx->tick();
    CHECK(title() == "FX: Renamed");
    matchesHeader();
    const auto item = requireValue(f.run("item.add", f.args({{"track", second.str()},
                                                             {"position", 0.0},
                                                             {"length", 4.0},
                                                             {"notation", "1: C4:w"}})));
    const auto take = *model::Id::parse(item.find("take")->asString());
    REQUIRE(f.fx->openTake(take));
    // An unnamed take is called by its item's words; no id.
    CHECK(title() == "Take FX: Renamed's item at bar 1");
    CHECK(title().find(take.str()) == std::string::npos);
    matchesHeader();
    REQUIRE(f.run("track.set", f.args({{"track", second.str()}, {"name", "Take track"}})));
    f.fx->tick();
    CHECK(title() == "Take FX: Take track's item at bar 1");
    matchesHeader();
    // An unnamed take called by its file keeps the track.
    audio::AudioData tone;
    tone.sampleRate = 8000;
    tone.channels.assign(1, std::vector<float>(8000, 0.25f));
    const auto kick = f.dir / "kick.wav";
    REQUIRE(audio::writeWav(kick, tone));
    const auto sample = requireValue(
        f.run("item.add",
              f.args({{"track", second.str()}, {"position", 8.0}, {"audio_file", kick.string()}})));
    const auto sampleTake = *model::Id::parse(sample.find("take")->asString());
    REQUIRE(f.fx->openTake(sampleTake));
    CHECK(title() == "Take FX: Take track / kick");
    // In an item of several takes, an unnamed take is "Take N" by its place,
    // as the inspector's take list says it, not the heard take's file.
    const auto extra =
        requireValue(f.run("take.add", f.args({{"item", sample.find("item")->asString()}})));
    const auto otherTake = *model::Id::parse(extra.find("id")->asString());
    REQUIRE(f.fx->openTake(otherTake));
    CHECK(title() == "Take FX: Take track / Take 2");
    CHECK(views::takeLabel(f.app->head(), otherTake) == "Take 2");
    REQUIRE(f.fx->openTake(sampleTake));
    CHECK(title() == "Take FX: Take track / Take 1");
    matchesHeader();
}

TEST_CASE("FX project replacement closes overlays and clears pending prompts") {
    Fixture f;
    if (!f.ok) return;
    const auto track = f.addTrack("Old project");
    REQUIRE(f.fx->open(track));
    REQUIRE(f.click("fx.chain.save"));
    f.type("Old chain");
    REQUIRE(f.click("fx.add"));
    REQUIRE(f.panel->root().find("browser"));
    bool applied = false;
    gui::LearnRequest request;
    request.title = "Old parameter";
    request.onOk = [&](const gui::LearnChoice&) { applied = true; };
    gui::openLearnDialog(f.panel->root(), *f.actions, *f.app, std::move(request));
    REQUIRE(f.panel->root().find("learn"));
    REQUIRE(f.app->learning());
    REQUIRE(f.run("project.new", json::Value::object()));
    CHECK(f.addTrack("Replacement") == track);  // the old captured id is reused
    f.fx->syncProject();                        // before another event, without waiting for a frame
    CHECK(f.fx->isOpen());
    CHECK_FALSE(f.panel->root().popupOpen());
    CHECK_FALSE(f.panel->root().find("browser"));
    CHECK_FALSE(f.panel->root().find("learn"));
    CHECK_FALSE(f.panel->root().find("fx.chain.prompt")->visible);
    CHECK_FALSE(f.panel->root().find("fx.preset.prompt")->visible);
    CHECK(f.panel->root().find("fx.chain.name")->valueText().empty());
    CHECK_FALSE(f.fx->browser().onAdd());
    CHECK_FALSE(f.app->learning());
    CHECK_FALSE(f.actions->controls().learning());
    CHECK_FALSE(applied);
}

TEST_CASE(
    "a channel fed by a rack shows a Rack device: its Macro knobs, named after what they drive") {
    Fixture f;
    if (!f.ok) return;
    std::vector<model::Id> opened;
    f.fx = std::make_unique<gui::FxWindow>(
        *f.commands, *f.root, *f.panel,
        gui::FxWindow::Hooks{.openRack = [&](model::Id rack) { opened.push_back(rack); }},
        gui::Favourites::defaultFile(gui::test::slug()));
    json::Value made = f.exec("rack.add", R"({"name":"Lead"})");
    const std::string rack = made["rack"].asString(), track = made["track"].asString();
    auto add = [&](const char* type, const char* label) {
        return f
            .exec("module.add", R"({"rack":")" + rack + R"(","type":")" + type + R"(","label":")" +
                                    label + R"("})")["module"]
            .asString();
    };
    const std::string filter = add("filter", "Filter"), amp = add("vca", "Amp");
    const std::string macro = add("macro", "Performance");
    add("macro", "Spare");  // nothing cabled: not shown
    f.exec("cable.add",
           R"({"from":")" + macro + R"(.out_1","to":")" + filter + R"(.cutoff","amount":24})");
    f.exec("cable.add", R"({"from":")" + macro + R"(.out_2","to":")" + amp + R"(.cv"})");
    f.exec("cable.add",
           R"({"from":")" + macro + R"(.out_2","to":")" + filter + R"(.resonance","amount":0.3})");
    f.exec("module.set", R"({"module":")" + macro + R"(","params":{"macro_2":40}})");
    REQUIRE(f.fx->open(*model::Id::parse(track)));
    f.frame();
    auto devices = f.fx->rackDevices();
    REQUIRE(devices.size() == 1);
    gui::RackDevice& device = *devices.front();
    auto shown = device.shown();
    REQUIRE(shown.size() == 2);
    CHECK(shown[0].group == "Performance");
    CHECK(shown[0].name == "Filter cutoff");
    CHECK(shown[0].key == "macro_1");
    CHECK(shown[0].value == "0 %");
    CHECK(shown[1].name == "Amp CV +1");  // a name in capitals stays
    CHECK(shown[1].value == "40 %");
    f.snapshot("fx-rack-device.png");
    // Open: the rack window on that rack.
    REQUIRE(f.click("fx.rack.open." + rack));
    CHECK(opened == std::vector<model::Id>{*model::Id::parse(rack)});
    // So does a double-click anywhere else on the device (here its name),
    // as on a plug-in's row; a single press opens nothing.
    const ui::Point name{device.bounds().x + 8, device.bounds().y + 8};
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, name, 1, 1});
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, name, 1, 1});
    CHECK(opened.size() == 1);
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, name, 1, 2});
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, name, 1, 2});
    CHECK(opened.size() == 2);
    CHECK(opened.back() == *model::Id::parse(rack));
    // A drag turns module.set, one undo step.
    const auto at = device.knobAt("Filter cutoff");
    REQUIRE(at);
    const auto history = f.historyCount();
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, *at, 1});
    for (int i = 1; i <= 5; ++i) {
        f.uiRoot().pointer({ui::PointerEvent::Type::Move, {at->x, at->y - 12.0f * i}, 1});
        f.fx->tick();
        f.uiRoot().frame(false);
    }
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, {at->x, at->y - 60}, 1});
    f.fx->tick();
    f.frame();
    CHECK(f.historyCount() == history + 1);
    const auto* m = f.app->head().modules.find(*model::Id::parse(macro));
    REQUIRE(m);
    const json::Value* v = m->params.find("macro_1");
    REQUIRE(v);
    CHECK(v->asDouble() > 20);
    // Its right-click: what a rack knob offers.
    devices = f.fx->rackDevices();
    REQUIRE(devices.size() == 1);
    const auto knob = devices.front()->knobAt("Filter cutoff");
    REQUIRE(knob);
    f.uiRoot().pointer({ui::PointerEvent::Type::Down, *knob, 3});
    f.uiRoot().pointer({ui::PointerEvent::Type::Up, *knob, 3});
    f.frame();
    const ui::Node* menu =
        f.root->popupOpen() ? f.root->find("fx.rack.menu") : f.panel->root().find("fx.rack.menu");
    REQUIRE(menu);
    std::vector<std::string> labels;
    for (const auto& item : ui::menuItems(*menu)) labels.push_back(item.label);
    CHECK(std::find(labels.begin(), labels.end(), "Show lane") != labels.end());
    CHECK(std::find(labels.begin(), labels.end(), "MIDI learn…") != labels.end());
    for (const auto& item : ui::menuItems(*menu))
        if (item.label == "Show lane") {
            auto run = item.run;
            f.panel->root().closePopups();
            run();
            break;  // closing the popup freed the menu and its items
        }
    bool automated = false;
    for (const auto& e : f.app->head().envelopes)
        automated = automated || (e.value->target.object == *model::Id::parse(macro) &&
                                  e.value->target.param == "macro_1");
    CHECK(automated);
}

TEST_CASE("a Rack device's refusals are in the GUI's words, never the engine's") {
    Fixture f;
    if (!f.ok) return;
    f.fx = std::make_unique<gui::FxWindow>(*f.commands, *f.root, *f.panel, gui::FxWindow::Hooks{},
                                           gui::Favourites::defaultFile(gui::test::slug()));
    json::Value made = f.exec("rack.add", R"({"name":"Lead"})");
    const std::string rack = made["rack"].asString(), track = made["track"].asString();
    const std::string filter =
        f.exec("module.add",
               R"({"rack":")" + rack + R"(","type":"filter","label":"Filter"})")["module"]
            .asString();
    const std::string macro =
        f.exec("module.add",
               R"({"rack":")" + rack + R"(","type":"macro","label":"Performance"})")["module"]
            .asString();
    f.exec("cable.add", R"({"from":")" + macro + R"(.out_1","to":")" + filter + R"(.cutoff"})");
    f.exec("module.learn.set",
           R"({"module":")" + macro +
               R"(","param":"macro_1","midi":{"kind":"cc","channel":1,"number":21}})");
    REQUIRE(f.fx->open(*model::Id::parse(track)));
    f.frame();
    // The knob's menu, then `row` run after another client (an agent) has
    // done what it does: the engine refuses, and the status line says so.
    const auto runAfter = [&](const std::string& row, const char* command,
                              const std::string& args) {
        auto devices = f.fx->rackDevices();
        REQUIRE(devices.size() == 1);
        const auto knob = devices.front()->knobAt("Filter cutoff");
        REQUIRE(knob);
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, *knob, 3});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, *knob, 3});
        f.frame();
        const ui::Node* menu = f.root->popupOpen() ? f.root->find("fx.rack.menu")
                                                   : f.panel->root().find("fx.rack.menu");
        REQUIRE(menu);
        std::function<void()> run;
        for (const auto& item : ui::menuItems(*menu))
            if (item.label == row) run = item.run;
        REQUIRE(run);
        f.panel->root().closePopups();
        f.root->closePopups();
        f.exec(command, args);
        run();
        return f.fxStatus();
    };
    // Show lane, the knob's lane made meanwhile (env.exists).
    std::string said = runAfter(
        "Show lane", "env.add",
        R"({"module":")" + macro + R"(","param":"macro_1","points":[{"beat":0,"value":10}]})");
    CHECK(said == "The knob's lane could not be shown: the knob already has a lane.");
    CHECK(said.find("automates") == std::string::npos);  // the engine's message
    CHECK(said.find("env.") == std::string::npos);
    // Remove MIDI learn, removed meanwhile (module.learn_unknown).
    f.frame();
    said = runAfter("Remove MIDI learn", "module.learn.remove",
                    R"({"module":")" + macro + R"(","param":"macro_1"})");
    CHECK(said ==
          "The knob's MIDI learn could not be removed: the knob has no MIDI controller now.");
    CHECK(said.find("macro_1") == std::string::npos);
    CHECK(said.find("module.") == std::string::npos);
}

TEST_CASE("a Rack device without Macro modules shows its name and Open; knobs follow playback") {
    Fixture f;
    if (!f.ok) return;
    json::Value made = f.exec("rack.add", R"({"name":"Plain"})");
    const std::string rack = made["rack"].asString(), track = made["track"].asString();
    const std::string vco =
        f.exec("module.add", R"({"rack":")" + rack + R"(","type":"vco"})")["module"].asString();
    REQUIRE(f.fx->open(*model::Id::parse(track)));
    f.frame();
    REQUIRE(f.fx->rackDevices().size() == 1);
    CHECK(f.fx->rackDevices().front()->shown().empty());
    CHECK(f.uiRoot().find("fx.rack.open." + rack));
    CHECK_FALSE(f.fx->nextDeadline());  // nothing to follow
    f.snapshot("fx-rack-plain.png");
    // A Macro whose first knob is automated from 0 to 100 % over 4 beats.
    const std::string macro =
        f.exec("module.add", R"({"rack":")" + rack + R"(","type":"macro"})")["module"].asString();
    f.exec("cable.add", R"({"from":")" + macro + R"(.out_1","to":")" + vco + R"(.exp_fm"})");
    f.exec("env.add",
           R"({"module":")" + macro +
               R"(","param":"macro_1","points":[{"beat":0,"value":0},{"beat":4,"value":100}]})");
    f.fx->tick();
    f.frame();
    REQUIRE(f.fx->rackDevices().size() == 1);
    REQUIRE(f.fx->rackDevices().front()->shown().size() == 1);
    CHECK(f.fx->nextDeadline());
    engine::DummyBackend backend(
        engine::DummyBackend::Options{.mode = engine::DummyBackend::Mode::Manual});
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 512},
                               {.anticipative = false}));
    f.app->engine()->play();
    backend.run(1);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    f.fx->tick();  // the running Macro is watched from here
    // Two beats at 120 bpm: a second.
    for (int i = 0; i < 93; ++i) backend.run(1);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    f.fx->tick();
    const auto shown = f.fx->rackDevices().front()->shown();
    REQUIRE(shown.size() == 1);
    const double value = std::stod(shown[0].value);
    CHECK(value > 30);
    CHECK(value < 70);
    f.snapshot("fx-rack-playing.png");
    f.app->stopEngine();
}

TEST_CASE("a modulated row's mark dims on a frozen track, as the mixer slot's does") {
    // The mark is drawn dimmed while every route is off or its
    // track is frozen; the accessible text keeps "(modulated)".
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id track = f.addTrack("Keys");
    REQUIRE(f.run("item.add",
                  f.args({{"track", track.str()}, {"bar", 1}, {"notation", "voice v; 1: E4:w"}})));
    auto made = requireValue(
        f.run("fx.add", f.args({{"track", track.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    const std::string key = f.modulatableParam(fx);
    if (key.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    auto target = json::Value::object({{"fx", fx.str()}, {"param", key}});
    auto args = json::Value::object({{"target", std::move(target)}, {"source", "lfo"}});
    REQUIRE(f.run("modulate", args));
    REQUIRE(f.fx->open(track));
    f.fx->tick();
    f.frame();
    auto name = [&] { return dynamic_cast<ui::Label*>(f.uiRoot().find("fx.name." + fx.str())); };
    REQUIRE(name());
    CHECK(name()->mark() == views::kModMark);
    CHECK(name()->markColor() == "signal-cv");
    REQUIRE(f.run("track.freeze", f.args({{"track", track.str()}})));
    f.fx->tick();
    f.frame();
    REQUIRE(name());
    CHECK(name()->markColor() == "ink-faint");
    CHECK(name()->valueText().ends_with(" (modulated)"));
}

TEST_CASE("a take's FX: Modulate leaves out its own track, and an unheard take's route says why") {
    // A take FX's track is its item's; a follower of that track would close a
    // cycle, so the menu does not offer it. A route into the FX of a take the
    // plan does not play is inert "take" (modulation.list), worded from the
    // model: another take heard, or the item muted.
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id keys = f.addTrack("Keys");
    (void)f.addTrack("Pad");
    auto added = requireValue(f.run(
        "item.add", f.args({{"track", keys.str()}, {"bar", 1}, {"notation", "voice v; 1: E4:w"}})));
    const std::string item = added["item"].asString();
    const model::Id take = *f.app->head().items.find(*model::Id::parse(item))->activeTake;
    auto made = requireValue(
        f.run("fx.add", f.args({{"take", take.str()}, {"plugin", f.pluginId("Hickory")}})));
    const model::Id fx = *model::Id::parse(made["fx"].asString());
    const std::string key = f.modulatableParam(fx);
    if (key.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    auto openMenu = [&]() -> std::vector<ui::MenuItem> {
        REQUIRE(f.fx->openTake(take));
        f.fx->select(fx);
        f.fx->showParamsTab();
        f.fx->tick();
        f.frame();
        ui::Node* name = f.uiRoot().find("fx.param.name." + key);
        REQUIRE(name);
        const ui::Point p{name->bounds().x + 4, name->bounds().y + name->bounds().h / 2};
        f.uiRoot().pointer({ui::PointerEvent::Type::Down, p, 3});
        f.uiRoot().pointer({ui::PointerEvent::Type::Up, p, 3});
        f.frame();
        ui::Node* menu = f.uiRoot().find("fx.param.menu");
        REQUIRE(menu);
        std::vector<ui::MenuItem> rows;
        for (const auto& row : ui::menuItems(*menu)) rows.push_back(row);
        return rows;
    };
    std::function<void()> modulate;
    for (const auto& row : openMenu())
        if (row.label.starts_with("Modulate: ")) {
            CHECK(row.enabled);
            modulate = row.run;
        }
    REQUIRE(modulate);
    f.uiRoot().closePopup();
    modulate();
    ui::Node* sources = f.uiRoot().find("param.modulate.menu");
    REQUIRE(sources);
    std::vector<std::string> labels;
    std::function<void()> lfo;
    for (const auto& row : ui::menuItems(*sources)) {
        labels.push_back(row.label);
        if (row.label == "LFO") lfo = row.run;
    }
    CHECK(std::count(labels.begin(), labels.end(), "Follower: Pad") == 1);
    CHECK(std::count(labels.begin(), labels.end(), "Follower: Keys") == 0);
    REQUIRE(lfo);
    f.uiRoot().closePopup();
    lfo();
    REQUIRE(f.app->head().modulations.size() == 1);
    CHECK(f.app->head().modulations.begin()->value->target == model::EnvTarget{fx, key});
    auto idleRow = [&] {
        std::string out;
        for (const auto& row : openMenu())
            if (row.label.starts_with("Modulation idle: ")) out = row.label;
        f.uiRoot().closePopup();
        return out;
    };
    CHECK(idleRow().empty());  // its take plays
    // Another take heard: the first take's route sends nothing.
    auto second = requireValue(f.run("take.add", f.args({{"item", item}, {"from", take.str()}})));
    REQUIRE(f.run("take.activate", f.args({{"item", item}, {"take", second["id"].asString()}})));
    CHECK(idleRow() == "Modulation idle: another take of its item plays");
    // Heard again but its item muted.
    REQUIRE(f.run("take.activate", f.args({{"item", item}, {"take", take.str()}})));
    REQUIRE(f.run("item.set", f.args({{"item", item}, {"mute", true}})));
    CHECK(idleRow() == "Modulation idle: its item is muted");
}

TEST_CASE("FX Code opens the exact generated instrument on this channel") {
    if (!std::filesystem::exists(std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap"))
        return;
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    auto made = f.call("music.instrument",
                       f.args({{"target", "track"},
                               {"source", "instrument('Water piano',sine(pitch)*decay(.35))"}}));
    auto track = *model::Id::parse(made["track"].asString());
    auto first = made["fx"].asString();
    auto second =
        f.call("fx.add", f.args({{"track", track.str()}, {"plugin", made["plugin"]}}))["fx"]
            .asString();
    auto ordinary = f.addFx(track, "Sundew");
    REQUIRE(f.fx->open(track));
    f.frame();
    CHECK_FALSE(f.uiRoot().find("fx.code." + ordinary.str()));
    auto version = f.app->head().version;
    gui::test::snapshot(f.uiRoot(), "fx-track-instrument.png");
    REQUIRE(f.click("fx.code." + second));
    REQUIRE(f.editVoice);
    CHECK(f.editVoice->str() == second);
    REQUIRE(f.click("fx.code." + first));
    CHECK(f.editVoice->str() == first);
    CHECK(f.app->head().version == version);
}
