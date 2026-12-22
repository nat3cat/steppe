// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip-time envelope lanes' edits: points, copies, shapes and the lane's menu (gui.md §4.7).
#include "midi_editor.h"
#include "midi_editor_internal.h"
#include "param_menu.h"
#include "plugin_scales.h"
#include "supple/ui/popup.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/envelope_lane.h"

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
    // A modulated parameter: its envelope's `visible` and every route's
    // `lane` together, one undo step, as the parameter menus do (§2).
    for (const auto& m : head.modulations)
        if (m.value->target == target) {
            Status ok = setLaneShown(dispatcher_, head, target, shown, json::Value::object(), 0);
            if (!ok) {
                if (actions_.onError) actions_.onError("Lanes: " + ok.error().message);
                return ok;
            }
            return reload();
        }
    for (const auto& e : head.envelopes) {
        if (e.value->target != target) continue;
        if (e.value->visible == shown) return {};
        auto args = json::Value::object({{"env", e.id.str()}, {"visible", shown}});
        return command("env.set", std::move(args));
    }
    if (!shown) return {};
    // None yet: one point at the clip's start, at the parameter's value now.
    model::Envelope probe;
    probe.target = target;
    const auto scale =
        target.object.kind == model::Kind::Fx ? (*scales_)(probe) : views::envScale(probe);
    if (!scale) {
        Error error("gui.lanes", "the parameter has no lane", "/param",
                    "pick a parameter the plug-in describes");
        if (actions_.onError) actions_.onError("Lanes: " + error.message);
        return error;
    }
    json::Value args = json::Value::object(), points = json::Value::array(),
                point = json::Value::object();
    args[target.object.kind == model::Kind::Fx ? "fx" : "take"] = target.object.str();
    args["param"] = target.param;
    point[state_.audio ? "seconds" : "beat"] = 0.0;  // the clip's unit
    point["value"] = views::targetValue(head, target, *scale);
    points.push_back(std::move(point));
    args["points"] = std::move(points);
    return command("env.add", std::move(args));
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
    const RollEnvLane* lane = nullptr;
    for (const RollEnvLane& l : state_.envLanes)
        if (!l.modOnly && l.env == env) lane = &l;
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
