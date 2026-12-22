// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip-time envelope lanes' edits: points, copies, shapes and the lane's menu
// (docs/specs/gui-editors.md#midi-editor).
#include "midi/midi_editor.h"
#include "midi/midi_editor_internal.h"
#include "plugins/param_menu.h"
#include "plugins/plugin_scales.h"
#include "supple/ui/popup.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/envelope_lane.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace supple::gui {

using namespace midi_editor_detail;

Status MidiEditor::setEnvPoints(model::Id env, const std::vector<model::EnvPoint>& points,
                                std::optional<std::uint64_t> expectedVersion) {
    auto args = json::Value::object(
        {{"env", env.str()},
         {"points", views::pointsJson(points, state_.audio ? "seconds" : "beat")}});
    return command("env.points.set", std::move(args), expectedVersion);
}

Status MidiEditor::showEnvelope(const model::EnvTarget& target, bool shown) {
    const model::Session& head = app_.head();
    const auto on = [&](const auto& entry) { return entry.value->target == target; };
    if (!shown || std::ranges::any_of(head.envelopes, on) ||
        std::ranges::any_of(head.modulations, on)) {
        Status done = setLaneShown(commands_, target, shown, json::Value::object(), 0);
        if (done) return reload();
        notices().error(done.error(), "Lanes");
        return done;
    }
    // None yet: one point at the clip's start, at the parameter's value now.
    const bool fx = target.object.kind == model::Kind::Fx;
    model::Envelope probe;
    probe.target = target;
    const auto scale = fx ? (*scales_)(probe) : views::envScale(probe);
    if (!scale) {
        Error error("gui.lanes", "the parameter has no lane", "/param",
                    "pick a parameter the plug-in describes");
        notices().error(error, "Lanes");
        return error;
    }
    const auto first = json::Value::object({{state_.audio ? "seconds" : "beat", 0.0},
                                            {"value", views::targetValue(head, target, *scale)}});
    return command("env.add", json::Value::object({{fx ? "fx" : "take", target.object.str()},
                                                   {"param", target.param},
                                                   {"points", json::Array{first}}}));
}

const RollEnvLane* MidiEditor::envLane(model::Id env) const {
    for (const RollEnvLane& l : state_.envLanes)
        if (!l.modOnly && l.env == env) return &l;
    return nullptr;
}

std::vector<model::EnvPoint> MidiEditor::selectedEnvPoints() const {
    std::vector<model::EnvPoint> out;
    if (const RollEnvLane* l = envLane(state_.envSelLane))
        for (std::size_t i : views::selectedIndices(l->envelope.points, state_.envSel))
            out.push_back(l->envelope.points[i]);
    return out;
}

void MidiEditor::copyEnvSelection() {
    const auto picked = selectedEnvPoints();
    if (picked.empty()) return;
    const RollEnvLane& l = *envLane(state_.envSelLane);
    envClip_ =
        views::copyPoints(l.envelope.points, picked, l.scale, views::envUnit(l.envelope, l.scale));
    envClipAt_ = picked.front().pos;
}

bool MidiEditor::pasteEnvPoints(model::Id env, std::optional<double> pos) {
    const RollEnvLane* l = envLane(env);
    if (envClip_.empty() || !l) return false;
    views::EnvEdit edit = views::pastePoints(l->envelope.points, envClip_, pos.value_or(envClipAt_),
                                             l->scale, views::envUnit(l->envelope, l->scale));
    state_.envSelLane = env;
    state_.envSel = std::move(edit.selected);
    (void)setEnvPoints(env, edit.points);
    return true;
}

void MidiEditor::deleteEnvSelection() {
    const auto picked = selectedEnvPoints();
    state_.envSel.clear();
    if (picked.empty()) return;
    const RollEnvLane& l = *envLane(state_.envSelLane);
    (void)setEnvPoints(l.env, views::deletePoints(l.envelope.points, picked).points);
}

void MidiEditor::shapeEnvSelection(model::PointShape shape) {
    const RollEnvLane* l = envLane(state_.envSelLane);
    if (!l) return;
    views::EnvEdit edit = views::shapePoints(l->envelope.points, state_.envSel, shape);
    if (edit.points != l->envelope.points) (void)setEnvPoints(l->env, edit.points);
}

void MidiEditor::openEnvLaneMenu(model::Id env, ui::Point at, double pos, double value) {
    const RollEnvLane* lane = envLane(env);
    if (!lane) return;
    const std::vector<model::EnvPoint> points = lane->envelope.points;
    views::EnvPointMenu menu;
    menu.anyPoints = !points.empty();
    menu.anySelected = state_.envSelLane == env && !state_.envSel.empty();
    menu.canPaste = canPasteEnv();
    menu.insert = [this, env, points, pos, value] {
        const auto drag = views::EnvPointDrag::add(points, {.pos = pos, .value = value});
        state_.envSelLane = env;
        state_.envSel = drag.held;
        (void)setEnvPoints(env, drag.base);
    };
    menu.selectAll = [this, env, points] {
        state_.envSelLane = env;
        state_.envSel = points;
        repaintLanes();
    };
    menu.copy = [this] { copyEnvSelection(); };
    menu.cut = [this] {
        copyEnvSelection();
        deleteEnvSelection();
    };
    menu.paste = [this, env, pos] { (void)pasteEnvPoints(env, pos); };
    menu.remove = [this] { deleteEnvSelection(); };
    menu.shape = [this, at] {
        // Opened from the lane's menu as it closes.
        root_.openMenu(
            "midi.env.shape.menu",
            views::pointShapeMenu(selectedEnvPoints(),
                                  [this](model::PointShape shape) { shapeEnvSelection(shape); }),
            {at.x, at.y, 1, 1});
    };
    menu.copyKeys = actions_.keysFor("ui.midi.notes.copy");
    menu.cutKeys = actions_.keysFor("ui.midi.notes.cut");
    menu.pasteKeys = actions_.keysFor("ui.midi.notes.paste");
    menu.removeKeys = actions_.keysFor("ui.midi.notes.delete");
    std::vector<ui::MenuItem> items = views::envPointMenu(std::move(menu));
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = "Hide", .run = [this, target = lane->envelope.target] {
                         (void)showEnvelope(target, false);
                     }});
    root_.openMenu("midi.env.menu", std::move(items), ui::Rect{at.x, at.y, 0, 0});
}

}  // namespace supple::gui
