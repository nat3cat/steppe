// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's note edits and the note clipboard.
#include "midi/midi_editor.h"
#include "midi/midi_editor_internal.h"
#include "midi/midi_event_list.h"
#include "supple/model/schemas.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace supple::gui {

using namespace midi_editor_detail;

json::Value midi_editor_detail::selectionOf(const RollState& s) {
    json::Value notes = json::Value::array();
    for (std::size_t i : s.selected) notes.push_back(static_cast<std::int64_t>(i));
    return notes;
}

namespace {

// midi.edit's op that adds `n` at `start` engine beats.
json::Value addOf(const RollNote& n, double start) {
    auto op = json::Value::object({{"op", "add"},
                                   {"pitch", n.pitch},
                                   {"start", start},
                                   {"length", n.length},
                                   {"velocity", n.velocity}});
    if (n.channel != 1) op["channel"] = n.channel;
    if (n.turns) {
        auto turns = json::Value::array();
        for (const midi::Turn& turn : *n.turns)
            turns.push_back(json::Value::object(
                {{"knob", model::toJson(*turn.knob)}, {"amount", turn.amount}}));
        op["turns"] = std::move(turns);
    }
    return op;
}

}  // namespace

bool MidiEditor::notesHere() const {
    if (isOpen() && !state_.audio) return true;
    notices().error(isOpen() ? "MIDI: an audio clip has no notes"
                             : "MIDI: open a MIDI item or clip first");
    return false;
}

bool MidiEditor::notesSelected() const {
    if (!notesHere()) return false;
    if (state_.selected.empty()) notices().error("MIDI: select notes first");
    return !state_.selected.empty();
}

void MidiEditor::selectAll() {
    if (!notesHere()) return;
    state_.selected.clear();
    for (std::size_t i = 0; i < state_.notes.size(); ++i) state_.selected.insert(i);
    repaint();
}

void MidiEditor::selectNone() {
    state_.selected.clear();
    repaint();
}

void MidiEditor::editSelected(std::string_view op, const char* key, json::Value value) {
    if (!notesSelected()) return;
    (void)edit(json::Array{json::Value::object(
        {{"op", std::string(op)}, {"notes", selectionOf(state_)}, {key, std::move(value)}})});
}

void MidiEditor::quantize() {
    if (!notesHere()) return;
    auto op = json::Value::object({{"op", "quantize"}, {"grid", state_.grid}});
    if (!state_.selected.empty()) op["notes"] = selectionOf(state_);
    (void)edit(json::Array{std::move(op)});
}

void MidiEditor::transpose(int semitones) { editSelected("move", "semitones", semitones); }

void MidiEditor::transposeDegrees(int degrees) {
    editSelected("transpose_degrees", "degrees", degrees);
}

void MidiEditor::nudge(int steps) { editSelected("move", "beats", steps * state_.grid); }

void MidiEditor::removeSelected() {
    if (isOpen() && !state_.envSel.empty()) {  // a clip-time lane was clicked last
        deleteEnvSelection();
        return;
    }
    if (eventList_ && listPane_ && listPane_->visible) {  // its notes and controls
        eventList_->removeSelected();
        return;
    }
    if (!notesSelected()) return;
    (void)edit(
        json::Array{json::Value::object({{"op", "remove"}, {"notes", selectionOf(state_)}})});
}

void MidiEditor::duplicate() {
    if (!notesSelected()) return;
    double first = 1e18, end = -1e18;
    for (std::size_t i : state_.selected) {
        first = std::min(first, state_.notes[i].start);
        end = std::max(end, state_.notes[i].start + state_.notes[i].length);
    }
    // After the selection, on the grid: by the steps it takes, or whole bars where these
    // are less, as a full bar is in a metre the step does not divide.
    const auto rounded = [&](double step) {
        return std::max(1.0, std::ceil((end - first) / step - 1e-9)) * step;
    };
    const time::TimeMap& map = *state_.timeMap;
    const double bar = map.barLength(map.barBeat(state_.itemPosition + first).bar);
    const double span = std::min(rounded(state_.grid), rounded(bar));
    json::Value ops = json::Value::array();
    for (std::size_t i : state_.selected) {
        const RollNote& n = state_.notes[i];
        ops.push_back(addOf(n, n.start + span - state_.frameShift));
    }
    (void)edit(std::move(ops));
}

void MidiEditor::copySelected() {
    if (isOpen() && !state_.envSel.empty()) {  // a clip-time lane's points were picked last
        copyEnvSelection();
        return;
    }
    if (!notesSelected()) return;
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
    // The event list may have controls selected alone, which are not copied.
    if (state_.envSel.empty() && !notesSelected()) return;
    copySelected();
    removeSelected();
}

void MidiEditor::paste(std::optional<double> itemBeat) {
    // After a press on a clip-time lane its copied points paste there, at the
    // clip time they were copied from.
    if (!itemBeat && state_.envLastLane && pasteEnvPoints(*state_.envLastLane)) return;
    if (!notesHere()) return;
    if (clipboard_.empty()) return notices().error("MIDI: no notes are copied");
    const double at = itemBeat.value_or(
        state_.clip ? std::max(0.0, state_.playheadBeat)
                    : std::max(0.0, actions_.context().playheadBeats - state_.itemPosition));
    json::Value ops = json::Value::array();
    for (const RollNote& n : clipboard_) {
        ops.push_back(addOf(n, at + n.start - state_.frameShift));
    }
    (void)edit(std::move(ops));
}

}  // namespace supple::gui
