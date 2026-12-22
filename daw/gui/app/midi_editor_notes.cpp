// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's note edits and the note clipboard.
#include "midi_editor.h"
#include "midi_editor_internal.h"
#include "midi_event_list.h"
#include "supple/model/schemas.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace supple::gui {

using namespace midi_editor_detail;

namespace {
void copyTurns(const RollNote& n, json::Value& op) {
    if (!n.turns) return;
    auto list = json::Value::array();
    for (const auto& offset : *n.turns)
        list.push_back(json::Value::object(
            {{"knob", model::toJson(*offset.knob)}, {"amount", offset.amount}}));
    op["turns"] = std::move(list);
}
json::Value selectionOf(const RollState& s) {
    json::Value sel = json::Value::array();
    for (std::size_t i : s.selected) sel.push_back(static_cast<std::int64_t>(i));
    return sel;
}
}  // namespace

void MidiEditor::selectAll() {
    state_.selected.clear();
    for (std::size_t i = 0; i < state_.notes.size(); ++i) state_.selected.insert(i);
    repaint();
}

void MidiEditor::selectNone() {
    state_.selected.clear();
    repaint();
}

void MidiEditor::quantize() {
    if (!isOpen()) return;
    auto op = json::Value::object({{"op", "quantize"}, {"grid", state_.grid}});
    if (!state_.selected.empty()) op["notes"] = selectionOf(state_);
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
}

void MidiEditor::transpose(int semitones) {
    if (!isOpen() || state_.selected.empty()) return;
    auto op = json::Value::object(
        {{"op", "move"}, {"notes", selectionOf(state_)}, {"semitones", semitones}});
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
}

void MidiEditor::transposeDegrees(int degrees) {
    if (!isOpen() || state_.selected.empty()) return;
    auto op = json::Value::object(
        {{"op", "transpose_degrees"}, {"notes", selectionOf(state_)}, {"degrees", degrees}});
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
}

void MidiEditor::nudge(int steps) {
    if (!isOpen() || state_.selected.empty()) return;
    auto op = json::Value::object(
        {{"op", "move"}, {"notes", selectionOf(state_)}, {"beats", steps * state_.grid}});
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
}

void MidiEditor::removeSelected() {
    if (!isOpen()) return;
    if (!state_.envSel.empty()) {  // a clip-time lane was clicked last
        deleteEnvSelection();
        return;
    }
    if (eventList_ && listPane_ && listPane_->visible) {  // its notes and controls
        eventList_->removeSelected();
        return;
    }
    if (state_.selected.empty()) return;
    auto op = json::Value::object({{"op", "remove"}, {"notes", selectionOf(state_)}});
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
}

void MidiEditor::duplicate() {
    if (!isOpen() || state_.selected.empty()) return;
    double first = 1e18, end = -1e18;
    for (std::size_t i : state_.selected) {
        first = std::min(first, state_.notes[i].start);
        end = std::max(end, state_.notes[i].start + state_.notes[i].length);
    }
    // After the selection, on the grid.
    const double span =
        std::max(state_.grid, std::ceil((end - first) / state_.grid - 1e-9) * state_.grid);
    json::Value ops = json::Value::array();
    for (std::size_t i : state_.selected) {
        const RollNote& n = state_.notes[i];
        auto op = json::Value::object({{"op", "add"},
                                       {"pitch", n.pitch},
                                       {"start", n.start + span - state_.frameShift},
                                       {"length", n.length},
                                       {"velocity", n.velocity}});
        if (n.channel != 1) op["channel"] = n.channel;
        copyTurns(n, op);
        ops.push_back(std::move(op));
    }
    (void)edit(std::move(ops));
}

void MidiEditor::copySelected() {
    if (!isOpen()) return;
    if (!state_.envSel.empty()) {  // a clip-time lane's points were picked last
        copyEnvSelection();
        return;
    }
    if (state_.selected.empty()) return;
    double first = 1e18;
    for (std::size_t i : state_.selected) first = std::min(first, state_.notes[i].start);
    clipboard_.clear();
    for (std::size_t i : state_.selected) {
        RollNote n = state_.notes[i];
        n.start -= first;
        clipboard_.push_back(n);
    }
}

void MidiEditor::cutSelected() {
    copySelected();
    removeSelected();
}

void MidiEditor::paste(std::optional<double> itemBeat) {
    if (!isOpen()) return;
    // After a press on a clip-time lane its copied points paste there, at the
    // clip time they were copied from.
    if (!itemBeat && state_.envLastLane && pasteEnvPoints(*state_.envLastLane)) return;
    if (clipboard_.empty()) return;
    const double at = itemBeat.value_or(
        state_.clip ? std::max(0.0, state_.playheadBeat)
                    : std::max(0.0, actions_.context().playheadBeats - state_.itemPosition));
    json::Value ops = json::Value::array();
    for (const RollNote& n : clipboard_) {
        auto op = json::Value::object({{"op", "add"},
                                       {"pitch", n.pitch},
                                       {"start", at + n.start - state_.frameShift},
                                       {"length", n.length},
                                       {"velocity", n.velocity}});
        if (n.channel != 1) op["channel"] = n.channel;
        copyTurns(n, op);
        ops.push_back(std::move(op));
    }
    (void)edit(std::move(ops));
}

}  // namespace supple::gui
