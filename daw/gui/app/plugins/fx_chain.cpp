// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The FX window's chain page: the racks that feed the track, its input chain
// and its chain, an effect a row (docs/specs/gui-editors.md#fx-window).
#include <supple/engine/music.h>

#include <algorithm>
#include <cstdio>
#include <utility>

#include "plugins/fx_chain_rows.h"
#include "plugins/fx_window.h"
#include "supple/engine/plugin_layout.h"
#include "supple/model/session_edits.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/object_name.h"

namespace supple::gui {

using namespace fx_detail;

namespace {
std::string wetText(double percent) {
    char text[24];
    std::snprintf(text, sizeof text, "wet %3.0f%%", percent);
    return text;
}

// How many channels of its key, from the first on, the pins and the key routes of `fx` name.
std::size_t keyed(const model::Session& s, model::Id fx, const model::PinMap& pins) {
    std::size_t named = pins.key.size();
    for (const auto& e : s.routes) {
        if (e.value->to.fx != fx) continue;
        named = std::max<std::size_t>(named, 2);
        for (const int channel : e.value->channels.to)
            named = std::max(named, static_cast<std::size_t>(std::max(channel, 0)));
    }
    return named;
}

}  // namespace

void FxWindow::buildChain(ui::Node& body) {
    if (take_) {  // a take has one chain, and no input chain
        body.emplace<ui::Section>("fx.section.take", "Take chain · before the track input",
                                  ui::Icon::Audio);
    } else {
        const model::Track& track = *app_.head().tracks.find(track_);
        buildRacks(body);
        buildInputChain(body, track);
        buildChainHeader(body, track);
    }
    const auto effects = chain();
    if (effects.empty()) body.emplace<EmptyFlow>();
    for (std::size_t i = 0; i < effects.size(); ++i) buildRow(body, effects[i], i, false);
}

// The racks that feed the channel (its input): each a Rack device with its
// Macro modules' knobs.
void FxWindow::buildRacks(ui::Node& body) {
    for (model::Id rack : racks::racksFeeding(app_.head(), track_)) {
        RackDevice::Hooks hooks;
        hooks.open = [this](model::Id r) {
            if (hooks_.openRack) hooks_.openRack(r);
        };
        hooks.exec = [this](const std::string& command, json::Value args,
                            const std::string& gesture) {
            auto done =
                commands_.tryRun(command, std::move(args), cmd::Origin::gui("gui", gesture));
            // In the GUI's words, never the engine's (a refusal changes
            // nothing, so the head is the session it ran on).
            if (!done) setStatus(racks::knobRefusalWords(command, done.error()));
        };
        hooks.learn = [this](LearnRequest request) {
            if (hooks_.openLearn) hooks_.openLearn(std::move(request));
        };
        hooks.paramName = [this](model::Id fx, const std::string& key) {
            return pluginParams_.name(fx, key);
        };
        hooks.menu = [this](std::vector<ui::MenuItem> items, ui::Point at) {
            root().openMenu("fx.rack.menu", std::move(items), {at.x, at.y, 1, 1});
        };
        devices_.push_back(&body.emplace<RackDevice>(app_, rack, std::move(hooks)));
    }
}

// The input chain (fx.add {chain:"input"}): always shown, so it can be
// started from here.
void FxWindow::buildInputChain(ui::Node& body, const model::Track& track) {
    auto& header = line(body, "fx.input.header", 28);
    header.emplace<ui::Section>("fx.section.input", "Input chain · recorded input",
                                ui::Icon::Record);
    auto& add =
        header.emplace<ui::Button>("fx.add.input", "Add input FX", [this] { openBrowser(true); });
    add.quiet = true;
    add.icon = ui::Icon::Plus;
    for (std::size_t i = 0; i < track.inputChain.size(); ++i)
        buildRow(body, track.inputChain[i], i, true);
    body.emplace<EmptyInputSpace>([this] { openBrowser(true); });
}

// What the chain does with the track's MIDI is shown where it matters (a
// plug-in that sends notes, or two that take them) or where the mode is
// already set.
void FxWindow::buildChainHeader(ui::Node& body, const model::Track& track) {
    const bool instrumentOnly = track.chainMidi == model::ChainMidi::Instrument;
    const auto sends = [this](model::Id fx) { return ports_.of(fx).outputsNotes; };
    const auto takes = [this](model::Id fx) { return ports_.of(fx).acceptsNotes; };
    const bool matters =
        track.chain.size() >= 2 &&
        (std::ranges::any_of(track.chain, sends) || std::ranges::count_if(track.chain, takes) >= 2);
    const bool shown = matters || instrumentOnly;
    ui::Node& at = shown ? line(body, "fx.chain.header", 28) : body;
    at.emplace<ui::Section>("fx.section.chain", "Main chain", ui::Icon::Effects);
    if (!shown) return;
    auto& midi = at.emplace<ui::Button>(
        "fx.chain.midi", instrumentOnly ? "MIDI: instrument only" : "MIDI: through the chain");
    midi.onClick = [this, button = &midi] { openChainMidiMenu(button->bounds()); };
}

void FxWindow::buildRow(ui::Node& body, model::Id fx, std::size_t index, bool input) {
    const model::FxInstance* inst = app_.head().fx.find(fx);
    if (!inst) return;
    const std::string prefix = input ? "ifx." : "fx.", id = fx.str();
    auto& row = body.emplace<Row>(prefix + "row." + id, fx, [this, fx](unsigned mods, int clicks) {
        press(fx, mods, clicks);
    });
    row.selected = picked(fx);
    if (!input)  // drag the row to reorder the chain
        row.onDrag = [this, fx](ui::DragPhase phase, ui::Point p) { dragRow(fx, phase, p); };
    const auto mark = attention_.markOf(fx, *inst);
    row.disabledMark = mark == FxAttention::Mark::Disabled;
    row.slot = index + 1;
    model::FxInstance shown = *inst;
    shown.wet = playedLevel(fx, model::kWetParam).value_or(inst->wet);
    if (const auto bypass = playedLevel(fx, model::kBypassParam)) shown.bypass = *bypass >= 0.5;
    row.running =
        !row.disabledMark && mark != FxAttention::Mark::Failed && !shown.bypass && !shown.offline;
    row.onContext = [this, fx, prefix](ui::Point p) {
        for (const auto& [node, param] : {std::pair{"wet.", model::kWetParam},
                                          {"wetlabel.", model::kWetParam},
                                          {"bypass.", model::kBypassParam}})
            if (const ui::Node* at = root().find(prefix + node + fx.str());
                at && at->bounds().contains(p)) {
                params_->openHostMenu(fx, std::string(param), p);
                return true;
            }
        return false;
    };
    buildRowKeys(line(row, prefix + "line1." + id), prefix, fx, shown, input);
    buildRowState(line(row, prefix + "line2." + id), prefix, fx, shown);
}

std::optional<double> FxWindow::playedLevel(model::Id fx, std::string_view param) const {
    const auto at = automated_.find(fx);
    if (at == automated_.end()) return std::nullopt;
    const auto value = at->second.find(param);
    return value == at->second.end() ? std::nullopt : std::optional(value->second);
}

// The rows show what a drawn curve plays: a wet level moves in place, a bypass that changes makes
// the row again.
void FxWindow::followAutomation() {
    const auto before = std::exchange(automated_, liveAutomation_.read());
    if (before == automated_ || tab_ != Tab::Chain) return;
    for (model::Id fx : rowOrder()) {
        const model::FxInstance* inst = app_.head().fx.find(fx);
        if (!inst) continue;
        const auto was = before.find(fx);
        const auto old = [&](std::string_view param, double own) {
            if (was == before.end()) return own;
            const auto value = was->second.find(param);
            return value == was->second.end() ? own : value->second;
        };
        const double own = inst->bypass ? 1.0 : 0.0;
        if ((playedLevel(fx, model::kBypassParam).value_or(own) >= 0.5) !=
            (old(model::kBypassParam, own) >= 0.5))
            return refresh();
        const double wet = playedLevel(fx, model::kWetParam).value_or(inst->wet);
        if (wet == old(model::kWetParam, inst->wet)) continue;
        const std::string prefix = isInput(fx) ? "ifx." : "fx.";
        auto* slider = dynamic_cast<ui::Slider*>(body_->find(prefix + "wet." + fx.str()));
        auto* label = dynamic_cast<ui::Label*>(body_->find(prefix + "wetlabel." + fx.str()));
        if (!slider || !label || slider->dragging()) continue;
        slider->setValue(wet / 100.0);
        label->setText(wetText(wet));
    }
}

// The row's first line: the effect's name and its buttons.
void FxWindow::buildRowKeys(ui::Node& keys, const std::string& prefix, model::Id fx,
                            const model::FxInstance& inst, bool input) {
    const std::string id = fx.str();
    const auto mark = attention_.markOf(fx, inst);
    const bool disabled = mark == FxAttention::Mark::Disabled;
    const auto button = [&](const char* name, const std::string& text,
                            std::function<void()> click) -> ui::Button& {
        return keys.emplace<ui::Button>(prefix + name + "." + id, text, std::move(click));
    };

    auto& name =
        keys.emplace<RowName>(prefix + "name." + id, nameOf(fx), disabled ? "ink-quiet" : "ink");
    name.layout.width = ui::SizeRule::fraction();
    const model::Track* owner = app_.head().tracks.find(track_);
    name.setModulation(views::fxModulated(app_.head(), fx), views::fxModulationOn(app_.head(), fx),
                       owner && owner->freeze);
    auto& latency = keys.emplace<ui::Label>(prefix + "latency." + id, latencyOf(fx), ui::Font::Mono,
                                            "caption", "ink-quiet");
    latency.layout.width = ui::SizeRule::fixed(64);

    // A disabled plug-in has nothing to restart: what is wanted is to load it again.
    if (disabled && hooks_.enableFx)
        button("enable", "Enable", [this, fx] { hooks_.enableFx(fx); });
    if (mark == FxAttention::Mark::Failed) {
        // The two answers to a failure side by side: restart it, or read what it left.
        button("restart", "Restart", [this, fx] { restart(fx); });
        if (const std::string report = attention_.failed().at(fx).incident;
            hooks_.showCrashReport && !report.empty())
            button("report", "Show report", [this, report] {
                hooks_.showCrashReport(report);
            }).quiet = true;
    }

    // Acting on a plug-in that is not loaded means nothing: these are off, and
    // Enable is the one boxed button the row has.
    const auto toggle = [&](const char* field, bool on, const char* set,
                            const char* unset) -> ui::Button& {
        auto& b =
            button(field, on ? set : unset, [this, fx, field, on] { setEach(fx, field, !on); });
        b.enabled = !disabled;
        b.quiet = true;
        if (on) b.setTextColor("meter-hot");
        return b;
    };
    toggle("bypass", inst.bypass, "Bypassed", "Bypass").icon = ui::Icon::Power;
    toggle("offline", inst.offline, "Offlined", "Offline");
    button("editor", "Editor", [this, fx] { openEditor(fx); }).enabled = !disabled;
    if (hooks_.editVoice && !input && !take_ && engine::isMusicInstrument(inst.plugin))
        button("code", "Code…", [this, fx] {
            if (auto opened = hooks_.editVoice(fx); !opened) setStatus(opened.error().message);
        }).hint.name = "Edit this instrument in Music code";
    button("params", "Controls", [this, fx] {
        selected_ = fx;
        showParamsTab();
    }).enabled = !disabled;
    button("presets", "Presets", [this, fx] { presetMenu(fx); }).enabled = !disabled;
    button("remove", "Remove", [this, fx] { remove(fx); }).symbol(ui::Icon::Trash);
}

// The row's second line: how the effect runs, how wet, and where its audio
// and MIDI go.
void FxWindow::buildRowState(ui::Node& state, const std::string& prefix, model::Id fx,
                             const model::FxInstance& inst) {
    const std::string id = fx.str(), badgeId = prefix + "badge." + id;
    const auto mark = attention_.markOf(fx, inst);
    const std::string runs = badgeText(inst, app_.effectiveIsolation(fx), false);
    const host::PluginPorts& ports = ports_.of(fx);
    // A disabled plug-in does not run anywhere: the badge says why instead.
    // A failed one says "failed" in red after the mode in quiet ink, and no more red than that.
    ui::Node* badge = nullptr;
    if (mark == FxAttention::Mark::Disabled) {
        badge = &state.emplace<ui::Label>(
            badgeId, "disabled after an unexpected close · audio passes through", ui::Font::Ui,
            "caption", "ink-quiet");
    } else {
        std::vector<ui::TextRun> text{{runs, ui::Font::Mono, "ink-quiet"}};
        if (mark == FxAttention::Mark::Failed)
            text.push_back({" · failed", ui::Font::Mono, "meter-clip"});
        // A plug-in wider than what its pins connect: it plays, but not all it could.
        if (const auto some = engine::mainChannels(ports, inst.pins.in.size(), inst.pins.out.size(),
                                                   keyed(app_.head(), fx, inst.pins))
                                  .shortfall();
            !some.empty())
            text.push_back({" · " + some, ui::Font::Mono, "meter-hot"});
        badge = &state.emplace<RunsBadge>(badgeId, std::move(text), [this, fx, badgeId] {
            if (const ui::Node* at = root().find(badgeId)) openIsolationMenu(fx, at->bounds());
        });
    }
    // Room for the longest: "shared bridge (default) · offline · failed".
    badge->layout.width =
        ui::SizeRule::fraction(mark == FxAttention::Mark::Disabled ? 1.6f : 1.15f);
    if (instrument(fx, inst.plugin))  // no dry sound to mix with: the place stays empty
        state.emplace<ui::Node>(prefix + "nowet." + id).layout.width = ui::SizeRule::fraction();
    else
        buildWet(state, prefix, fx, inst.wet);

    const auto chain = model::chainOf(app_.head(), fx);
    if (!chain) return;
    const model::PinPlace place = model::pinPlace(app_.head(), *chain);
    const bool strip = place.kind == model::PinPlace::Kind::Track;
    // Pins: shown where there is a choice — more channels than the pair, a plug-in wider than it
    // on a strip, which can be given them, or pins already set.
    if (place.channels > 2 || !inst.pins.empty() ||
        (strip && (ports.in > 2 || ports.outPastPair > 0))) {
        auto& pins = state.emplace<ui::Button>(prefix + "pins." + id, pinsText(inst.pins));
        pins.onClick = [this, fx, at = &pins] { openPinsMenu(fx, at->bounds()); };
    }
    // A plug-in that sends notes on a track's chain: what the plug-ins after
    // it, and the post-FX MIDI sends, hear.
    if (strip && ports.outputsNotes) {
        const bool merge = inst.midiOutput == model::MidiOutputMode::Merge;
        auto& midi = state.emplace<ui::Button>(prefix + "midiout." + id,
                                               merge ? "MIDI out: merge" : "MIDI out: replace");
        midi.onClick = [this, fx, at = &midi] { openMidiOutputMenu(fx, at->bounds()); };
    }
}

// By the plug-in that runs, else as the last scan found it.
bool FxWindow::instrument(model::Id fx, const model::PluginRef& plugin) const {
    if (const host::Instance* running = app_.instanceOf(fx)) return running->info().instrument;
    return std::ranges::any_of(app_.plugins().known(), [&](const host::PluginInfo& known) {
        return known.id == plugin.id && known.instrument;
    });
}

void FxWindow::buildWet(ui::Node& state, const std::string& prefix, model::Id fx, double wet) {
    auto& label = state.emplace<ui::Label>(prefix + "wetlabel." + fx.str(), wetText(wet),
                                           ui::Font::Mono, "caption", "ink-quiet");
    label.layout.width = ui::SizeRule::fixed(76);
    label.align = ui::kRight | ui::kMiddle;
    auto& slider = state.emplace<ui::Slider>(prefix + "wet." + fx.str());
    slider.setValue(wet / 100.0);
    slider.setDefault(1.0);  // a double click returns to fully wet
    slider.layout.width = ui::SizeRule::fraction();
    slider.onChange = [this, fx, &label](double normalized, ui::Gesture g) {
        if (g == ui::Gesture::End) {
            gesture_.clear();
        } else if (g == ui::Gesture::Begin) {
            gesture_ = "fx.wet:" + fx.str() + ":" + std::to_string(++gestureSerial_);
        } else {
            const double percent = 100.0 * normalized;
            label.setText(wetText(percent));
            run("fx.set", json::Value::object({{"fx", fx.str()}, {"wet", percent}}));
        }
    };
}

// A chain row dragged among the others: the insertion bar follows the pointer
// (in front of the first row whose middle is below it); the drop is one fx.move.
void FxWindow::dragRow(model::Id fx, ui::DragPhase phase, ui::Point p) {
    const std::vector<model::Id> c = chain();
    std::vector<Row*> rows;
    for (model::Id id : c)
        if (auto* row = dynamic_cast<Row*>(root().find("fx.row." + id.str()))) rows.push_back(row);
    const auto from = static_cast<std::size_t>(std::ranges::find(c, fx) - c.begin());
    if (rows.size() != c.size() || from >= c.size()) return;
    const auto gap = static_cast<std::size_t>(std::ranges::count_if(
        rows, [&](Row* row) { return row->bounds().y + row->bounds().h / 2 < p.y; }));
    const std::size_t index = gap > from ? gap - 1 : gap;
    const bool dragging = phase == ui::DragPhase::Move, moves = dragging && index != from;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        rows[i]->dragged = dragging && i == from;
        rows[i]->markerTop = moves && i == gap;
        rows[i]->markerBottom = moves && gap == rows.size() && i + 1 == rows.size();
    }
    root().damageAll();
    if (phase == ui::DragPhase::End && index != from) moveTo(fx, index);
}

std::string FxWindow::badgeText(const model::FxInstance& fx, model::Isolation effective,
                                bool failed) {
    std::string text;
    switch (fx.isolation == model::Isolation::Inherit ? effective : fx.isolation) {
        case model::Isolation::Dedicated:
            text = "isolated";
            break;
        case model::Isolation::SharedBridge:
            text = "shared bridge";
            break;
        case model::Isolation::InProcess:
        case model::Isolation::Inherit:
            text = "in-process";
            break;
    }
    if (fx.isolation == model::Isolation::Inherit) text += " (default)";
    if (fx.oversampling > 1) text += " · " + std::to_string(fx.oversampling) + "×";
    if (fx.parallel) text += " · parallel";
    if (fx.autoBypassOnSilence) text += " · rests";
    if (fx.offline) text += " · offline";
    if (failed) text += " · failed";
    return text;
}

std::string FxWindow::latencyOf(model::Id fx) {
    const auto* model = app_.head().fx.find(fx);
    if (!model) {
        latency_.erase(fx);
        return "-";
    }
    auto* live = app_.instanceOf(fx);
    const double rate = app_.head().project->sampleRate;
    const auto observed = live && live->active() ? std::optional(live->latency()) : std::nullopt;
    auto& cached = latency_[fx];
    if (cached.model == model && cached.live == live && cached.rate == rate &&
        (!observed || cached.samples == observed))
        return cached.text;
    cached = {model, live, rate, observed, "-"};
    auto measured =
        observed ? Result<std::uint32_t>(*observed) : app_.fx().latencySamples(fx, *model);
    if (measured) {
        cached.samples = *measured;
        cached.text = std::to_string(*measured) + " spl";
    }
    return cached.text;
}

}  // namespace supple::gui
