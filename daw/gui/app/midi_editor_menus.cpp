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
    auto add = [&](std::string label, bool checked, std::function<void()> run) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.checked = checked;
        m.run = std::move(run);
        items.push_back(std::move(m));
    };
    // An audio clip has no notes: no velocity or CC lane.
    if (!state_.audio)
        add("Velocity", state_.velocityShown && !state_.turn, [this] {
            if (state_.turn) return pickLane(nullptr);
            state_.velocityShown = !state_.velocityShown;
            applyLanes();
        });
    if (!state_.audio && !state_.knobs.empty()) {
        add("Turn a knob…", state_.velocityShown && state_.turn.has_value(), [this] {
            const auto b = lanesButton_->bounds();
            openTurnMenu({b.x, b.bottom()});
        });
        if (state_.turn && state_.velocityShown)
            add("Hide turns", false, [this] {
                state_.velocityShown = false;
                applyLanes();
            });
    }
    if (!state_.audio && (!wordLayers_.empty() || !wordPathIssue_.empty())) {
        add("Try a word…", false, [this] { openWords(); });
        items.back().enabled = !state_.selected.empty();
    }
    // The CC lane shows one controller: picking another switches it, picking
    // the shown one hides the lane.
    for (const auto& [number, name] : kCcs) {
        if (state_.audio) break;
        const int n = number;
        add("CC " + std::to_string(n) + " " + name,
            !pressureShown_ && state_.ccShown && state_.ccNumber == n, [this, n] {
                if (!pressureShown_ && state_.ccShown && state_.ccNumber == n) {
                    state_.ccShown = false;
                } else {
                    pressureShown_ = false;
                    state_.ccShown = true;
                    state_.ccNumber = n;
                    if (isOpen()) (void)reload();
                }
                applyLanes();
            });
    }
    if (!state_.audio)
        add("Finger pressure", pressureShown_, [this] { pressureLane(!pressureShown_); });
    // A MIDI clip's take envelopes and its take FX's parameters, in clip time.
    const auto owner = isOpen() ? midiOwner(app_.head(), state_.item) : std::nullopt;
    const ui::Rect b = lanesButton_ ? lanesButton_->bounds() : ui::Rect{};
    if (owner && owner->clip && owner->clip->activeTake) {
        const model::Session& head = app_.head();
        const model::Id take = *owner->clip->activeTake;
        auto shown = [&](const model::EnvTarget& target) {
            for (const auto& e : head.envelopes)
                if (e.value->target == target) return e.value->visible;
            return false;
        };
        // A MIDI take's envelope shapes what an instrument in its take FX
        // plays (env.take_midi otherwise); an audio take's shapes its audio.
        bool instrument = owner->audio != nullptr;
        for (model::Id fx : owner->take->chain)
            if (const model::FxInstance* f = head.fx.find(fx))
                if (auto info = app_.findPlugin(f->plugin.id)) instrument |= info->instrument;
        if (!items.empty()) items.push_back(ui::MenuItem::divider());
        for (const auto& [param, label] :
             {std::pair{"volume", "Take volume"}, {"pan", "Take pan"}, {"mute", "Take mute"}}) {
            const model::EnvTarget target{take, param};
            const bool on = shown(target);
            add(label, on, [this, target, on] { (void)showEnvelope(target, !on); });
            items.back().enabled = instrument;
        }
        if (!instrument) {
            ui::MenuItem why;
            why.label = "Take envelopes need an instrument in Take FX";
            why.enabled = false;
            items.push_back(why);
        }
        for (model::Id fx : owner->take->chain) {
            const model::FxInstance* f = head.fx.find(fx);
            if (!f) continue;
            const std::string effect = f->label.empty() ? f->plugin.name : f->label;
            items.push_back(ui::MenuItem::divider());
            // Its envelopes, then the whole parameter list.
            for (const auto& e : head.envelopes) {
                if (e.value->target.object != fx) continue;
                const auto scale = (*scales_)(*e.value);
                const std::string name = scale && scale->param && !scale->param->name.empty()
                                             ? scale->param->name
                                             : e.value->target.param;
                const model::EnvTarget target = e.value->target;
                const bool on = e.value->visible;
                add(effect + " \u00b7 " + name, on,
                    [this, target, on] { (void)showEnvelope(target, !on); });
            }
            // A parameter a route shows without an envelope (ADR-0096 M5).
            for (const RollEnvLane& l : state_.envLanes) {
                if (!l.modOnly || l.target.object != fx) continue;
                const model::EnvTarget target = l.target;
                const std::string name = l.scale.param && !l.scale.param->name.empty()
                                             ? l.scale.param->name
                                             : l.target.param;
                add(effect + " \u00b7 " + name, true,
                    [this, target] { (void)showEnvelope(target, false); });
            }
            const ui::Point at{b.x, b.bottom()};
            add(effect + ": parameters\u2026", false, [this, fx, at] { openFxParamsMenu(fx, at); });
        }
    }
    root_.openMenu("midi.lanes.menu", std::move(items), ui::Rect{b.x, b.bottom(), 0, 0});
}

void MidiEditor::openFxParamsMenu(model::Id fx, ui::Point at) {
    auto args = json::Value::object({{"fx", fx.str()}, {"full", true}});
    auto described = dispatcher_.execute({"fx.describe", std::move(args), kOrigin});
    if (!described) {
        if (actions_.onError) actions_.onError("Lanes: " + described.error().message);
        return;
    }
    const model::Session& head = app_.head();
    std::vector<ui::MenuItem> items;
    if (const json::Value* ps = described->find("params"); ps && ps->isObject())
        for (const auto& m : ps->asObject()) {
            auto d = params::fromDescription(m.key, m.value);
            if (!d || ((*d)->spec.flags & (params::kReadonly | params::kHidden))) continue;
            const model::EnvTarget target{fx, m.key};
            const bool on = laneShown(head, target);  // an envelope's or a route's lane
            ui::MenuItem item;
            item.label = (*d)->name.empty() ? m.key : (*d)->name;
            item.checked = on;
            item.run = [this, target, on] { (void)showEnvelope(target, !on); };
            items.push_back(std::move(item));
        }
    if (items.empty()) {
        ui::MenuItem none;
        none.label = "No described parameters";
        none.enabled = false;
        items.push_back(std::move(none));
    }
    root_.openMenu("midi.lanes.params", std::move(items), ui::Rect{at.x, at.y, 0, 0});
}

void MidiEditor::openPassMenu() {
    if (!passButton_ || state_.passes < 2) return;
    std::vector<ui::MenuItem> items;
    const auto& map = *app_.head().timeMap;
    for (int k = 0; k < state_.passes; ++k) {
        std::string text = "Pass " + std::to_string(k + 1);
        const auto i = static_cast<std::size_t>(k);
        if (i < state_.passStarts.size() && state_.passStarts[i] >= 0)
            text += " \u00b7 bar " + std::to_string(map.barBeat(state_.passStarts[i]).bar);
        items.push_back({std::move(text), "", [this, k] {
                             state_.pass = k;
                             (void)reload();
                         }});
    }
    root_.openMenu("midi.pass.menu", items, passButton_->bounds());
}

void MidiEditor::openNoteMenu(ui::Point at, double itemBeat) {
    const bool any = !state_.selected.empty();
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, const char* action, bool enabled, std::function<void()> run) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.shortcut = actions_.keysFor(action);
        m.enabled = enabled;
        m.run = std::move(run);
        items.push_back(std::move(m));
    };
    if (!wordLayers_.empty() || !wordPathIssue_.empty())
        add("Try a word…", "ui.midi.words", any, [this] { openWords(); });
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
