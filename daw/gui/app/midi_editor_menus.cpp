// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's menus: Lanes, a take effect's parameters, the passes and the notes.
#include "midi_editor.h"
#include "midi_editor_internal.h"
#include "param_menu.h"
#include "plugin_scales.h"
#include "supple/ui/popup.h"
#include "supple/ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace supple::gui {

using namespace midi_editor_detail;

void MidiEditor::openLanesMenu() {
    std::vector<ui::MenuItem> items;
    if (!state_.audio) addNoteLaneRows(items);
    addEnvLaneRows(items);
    const ui::Rect b = lanesButton_->bounds();
    root_.openMenu("midi.lanes.menu", std::move(items), ui::Rect{b.x, b.bottom(), 0, 0});
}

void MidiEditor::addNoteLaneRows(std::vector<ui::MenuItem>& items) {
    const bool shown = state_.velocityShown;
    items.push_back({.label = "Velocity",
                     .run =
                         [this] {
                             if (state_.turn) return pickLane(nullptr);
                             state_.velocityShown = !state_.velocityShown;
                             applyLanes();
                         },
                     .checked = shown && !state_.turn});
    if (!state_.knobs.empty())
        items.push_back({.label = "Turn a knob…",
                         .run =
                             [this] {
                                 const auto b = lanesButton_->bounds();
                                 openTurnMenu({b.x, b.bottom()});
                             },
                         .checked = shown && state_.turn.has_value()});
    if (!state_.knobs.empty() && state_.turn && shown)
        items.push_back({.label = "Hide turns", .run = [this] {
                             state_.velocityShown = false;
                             applyLanes();
                         }});
    if (canTryWords())
        items.push_back({.label = "Try a word…",
                         .run = [this] { openWords(); },
                         .enabled = !state_.selected.empty()});
    // One lane shows one controller: picking another switches it, picking the
    // shown one hides it.
    for (const auto& [number, name] : kCcs) {
        const bool on = !pressureShown_ && state_.ccShown && state_.ccNumber == number;
        items.push_back({.label = "CC " + std::to_string(number) + " " + name,
                         .run = [this, on, n = number] { showController(on ? 0 : n); },
                         .checked = on});
    }
    items.push_back({.label = "Finger pressure",
                     .run = [this] { pressureLane(!pressureShown_); },
                     .checked = pressureShown_});
}

void MidiEditor::showController(int number) {
    state_.ccShown = number != 0;
    if (number != 0) {
        pressureShown_ = false;
        state_.ccNumber = number;
        (void)reload();
    }
    applyLanes();
}

// A clip take's envelopes and its take FX's parameters, in clip time.
void MidiEditor::addEnvLaneRows(std::vector<ui::MenuItem>& items) {
    const model::Session& head = app_.head();
    const auto owner = midiOwner(head, state_.item);
    if (!owner || !owner->clip) return;
    const auto row = [&](std::string label, const model::EnvTarget& target, bool on) {
        items.push_back({.label = std::move(label),
                         .run = [this, target, on] { (void)showEnvelope(target, !on); },
                         .checked = on});
    };
    // A MIDI take's envelope shapes what an instrument in its take FX plays
    // (env.take_midi otherwise); an audio take's shapes its audio.
    const auto isInstrument = [&](model::Id id) {
        const model::FxInstance* fx = head.fx.find(id);
        if (!fx) return false;
        const auto info = app_.findPlugin(fx->plugin.id);
        return info && info->instrument;
    };
    const bool shapes = owner->audio || std::ranges::any_of(owner->take->chain, isInstrument);
    if (!items.empty()) items.push_back(ui::MenuItem::divider());
    for (const auto& [param, label] :
         {std::pair{"volume", "Take volume"}, {"pan", "Take pan"}, {"mute", "Take mute"}}) {
        const model::EnvTarget target{*owner->takeId, param};
        row(label, target, std::ranges::any_of(head.envelopes, [&](const auto& e) {
                return e.value->target == target && e.value->visible;
            }));
        items.back().enabled = shapes;
    }
    if (!shapes)
        items.push_back(
            {.label = "Take envelopes need an instrument in Take FX", .enabled = false});
    const ui::Rect b = lanesButton_->bounds();
    for (model::Id id : owner->take->chain) {
        const model::FxInstance* fx = head.fx.find(id);
        if (!fx) continue;
        const std::string effect = fx->label.empty() ? fx->plugin.name : fx->label;
        const auto named = [&](const std::optional<views::EnvScale>& scale,
                               const std::string& param) {
            const bool known = scale && scale->param && !scale->param->name.empty();
            return effect + " · " + (known ? scale->param->name : param);
        };
        items.push_back(ui::MenuItem::divider());
        for (const auto& e : head.envelopes)
            if (const model::EnvTarget& target = e.value->target; target.object == id)
                row(named((*scales_)(*e.value), target.param), target, e.value->visible);
        // A parameter a route shows without an envelope (ADR-0096).
        for (const RollEnvLane& l : state_.envLanes)
            if (l.modOnly && l.target.object == id)
                row(named(l.scale, l.target.param), l.target, true);
        items.push_back(
            {.label = effect + ": parameters…",
             .run = [this, id, at = ui::Point{b.x, b.bottom()}] { openFxParamsMenu(id, at); }});
    }
}

void MidiEditor::openFxParamsMenu(model::Id fx, ui::Point at) {
    auto args = json::Value::object({{"fx", fx.str()}, {"full", true}});
    auto described = dispatcher_.execute({"fx.describe", std::move(args), kOrigin});
    if (!described) return refuse("Lanes: " + described.error().message);
    std::vector<ui::MenuItem> items;
    if (const json::Value* listed = described->find("params"); listed && listed->isObject())
        for (const auto& m : listed->asObject()) {
            const auto param = params::fromDescription(m.key, m.value);
            if (!param || ((*param)->spec.flags & (params::kReadonly | params::kHidden))) continue;
            const model::EnvTarget target{fx, m.key};
            const bool on = laneShown(app_.head(), target);
            items.push_back({.label = (*param)->name.empty() ? m.key : (*param)->name,
                             .run = [this, target, on] { (void)showEnvelope(target, !on); },
                             .checked = on});
        }
    if (items.empty()) items.push_back({.label = "No described parameters", .enabled = false});
    root_.openMenu("midi.lanes.params", std::move(items), ui::Rect{at.x, at.y, 0, 0});
}

void MidiEditor::openPassMenu() {
    if (!passButton_ || state_.passes < 2) return;
    std::vector<ui::MenuItem> items;
    for (int pass = 0; pass < state_.passes; ++pass) {
        const double start = state_.passStarts[static_cast<std::size_t>(pass)];
        std::string label = "Pass " + std::to_string(pass + 1);
        if (start >= 0)
            label += " · bar " + std::to_string(app_.head().timeMap->barBeat(start).bar);
        items.push_back({.label = std::move(label), .run = [this, pass] {
                             state_.pass = pass;
                             (void)reload();
                         }});
    }
    root_.openMenu("midi.pass.menu", std::move(items), passButton_->bounds());
}

void MidiEditor::openNoteMenu(ui::Point at, double itemBeat) {
    const bool any = !state_.selected.empty();
    std::vector<ui::MenuItem> items;
    const auto add = [&](const char* label, const char* action, bool enabled,
                         std::function<void()> run) {
        items.push_back({.label = label,
                         .shortcut = actions_.keysFor(action),
                         .run = std::move(run),
                         .enabled = enabled});
    };
    if (canTryWords()) add("Try a word…", "ui.midi.words", any, [this] { openWords(); });
    add("Delete", "ui.midi.notes.delete", any, [this] { removeSelected(); });
    add("Copy", "ui.midi.notes.copy", any, [this] { copySelected(); });
    add("Cut", "ui.midi.notes.cut", any, [this] { cutSelected(); });
    add("Paste", "ui.midi.notes.paste", canPaste(), [this, itemBeat] { paste(itemBeat); });
    add("Duplicate", "ui.midi.notes.duplicate", any, [this] { duplicate(); });
    add(listening_       ? "Stop audition"
        : state_.passage ? "Hear marked passage"
                         : "Hear selection",
        "ui.midi.hear", listening_.has_value() || (any && app_.engine()),
        [this] { hearSelection(); });
    add(pressureShown_ ? "Hide finger pressure" : "Draw finger pressure", "ui.midi.pressure",
        pressureShown_ || state_.selected.size() == 1, [this] { pressureLane(!pressureShown_); });
    root_.openMenu("midi.menu", std::move(items), ui::Rect{at.x, at.y, 0, 0});
}

}  // namespace supple::gui
