// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The notation pane: the take's text, compiled live and written back with midi.write.
#include "midi/midi_editor.h"
#include "midi/midi_editor_internal.h"
#include "supple/model/context.h"
#include "supple/notation/notation.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/shortcut.h"
#include "supple/ui/text_area.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace supple::gui {

using namespace midi_editor_detail;

namespace {
std::function<midi::Meter(int)> meterAtItem(const model::Session& session, double beat) {
    const auto map = session.timeMap;
    const int first = map->barBeat(std::max(0.0, beat)).bar;
    return [map, first](int bar) {
        const auto meter = map->meterAt(std::max(1, first + bar - 1));
        return midi::Meter{meter.numerator, meter.denominator};
    };
}
}  // namespace

std::optional<std::string> MidiEditor::modelText(bool named) const {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->source) return std::nullopt;
    notation::DecompileOptions options;
    options.meterAt = meterAtItem(
        app_.head(), owner->item ? model::itemSpan(app_.head(), *owner->item).startBeat : 0.0);
    if (named && state_.writtenPlace && owner->take) {
        // Each note by the place the roll's label reads (ADR-0095), from its
        // source tick to its roll beat.
        const double ppq = owner->source->sequence.ppq > 0
                               ? static_cast<double>(owner->source->sequence.ppq)
                               : 960.0;
        const double offset = owner->take->startOffset;
        const double rate = owner->take->playrate > 0 ? owner->take->playrate : 1.0;
        options.placeAt = [this, ppq, offset, rate](std::int64_t tick) {
            return state_.writtenPlace((static_cast<double>(tick) / ppq - offset) / rate +
                                       state_.frameShift);
        };
    }
    auto text = notation::decompile(owner->source->sequence, options);
    if (!text) return std::nullopt;
    return std::move(*text);
}

void MidiEditor::reloadText() {
    if (!text_) return;
    text_->readOnly = state_.turnedNotes != 0;
    if (textDirty_ && (state_.turnedNotes || turnDraft_) && text_->text() != appliedText_) {
        // The plain score cannot replace a turned sequence, even if its
        // printed notes are unchanged. Keep the incomplete draft copyable
        // across changes and focus loss, until it is explicitly dismissed.
        turnDraft_ = textConflict_ = true;
        compilePending_ = false;
        text_->onCancel = [this] {
            textDirty_ = false;
            reloadText();
        };
        showDiagnostics(
            {},
            state_.turnedNotes
                ? "Notes now have turns. Copy your draft or press Escape to see the notes."
                : ui::shortcutLabel("Draft kept. Ctrl+Enter applies it. Escape shows the notes."));
        return;
    }
    turnDraft_ = false;
    text_->onCancel = {};
    auto text = modelText(true);
    if (!text) {
        showDiagnostics({}, "notation unavailable: the item has no MIDI it can show");
        return;
    }
    // The pane names notes as the roll does; whether the MIDI changed under a
    // draft is judged on the default table's text, which a chord edit leaves
    // as it was.
    appliedText_ = std::move(*text);
    baseText_ = modelText().value_or(std::string());
    text_->setText(appliedText_);
    textDirty_ = textConflict_ = false;
    showDiagnostics(
        {}, state_.turnedNotes
                ? "Plain notation · read only while notes have knob turns. Edit in the roll."
                : "");
}

void MidiEditor::showDiagnostics(const std::vector<ui::TextArea::Mark>& marks,
                                 const std::string& summary) {
    if (text_) text_->setMarks(marks);
    if (diagnostics_) diagnostics_->setText(summary);
    root_.relayout();
}

void MidiEditor::compileText(bool write, bool submit) {
    if (!text_ || state_.item.empty()) return;
    const std::string text = text_->text();
    if (state_.turnedNotes || (turnDraft_ && !submit)) {
        reloadText();
        return;
    }
    notation::CompileContext cc;
    cc.ppq = app_.head().project->ppq;
    cc.meterAt = meterAtItem(app_.head(), state_.itemPosition);
    auto compiled = notation::compile(text, cc);
    if (!compiled) {
        const Error& e = compiled.error();
        std::vector<ui::TextArea::Mark> marks;
        std::string summary;
        auto addOne = [&](const Error& x) {
            if (x.loc) marks.push_back({x.loc->line, x.loc->column, x.message, true});
            if (!summary.empty()) summary += "\n";
            summary +=
                (x.loc ? std::to_string(x.loc->line) + ":" + std::to_string(x.loc->column) + "  "
                       : "") +
                x.message + (x.hint.empty() ? "" : " — " + x.hint);
        };
        if (e.details.empty()) addOne(e);
        for (const Error& d : e.details) addOne(d);
        showDiagnostics(marks, summary);
        return;
    }
    std::string summary;
    for (const auto& w : compiled->warnings) summary += (summary.empty() ? "" : "\n") + w.message;
    showDiagnostics(
        {}, summary.empty() ? std::to_string(compiled->sequence.notes.size()) + " notes" : summary);
    if (!write || text == appliedText_) {
        textDirty_ = text != appliedText_;
        return;
    }
    // The draft replaces the whole sequence: if the MIDI changed elsewhere
    // since it was loaded, only an explicit Enter overwrites that change.
    if (const auto current = modelText(); current && *current != baseText_ && !submit) {
        textConflict_ = true;
        textDirty_ = true;
        showDiagnostics(
            {}, ui::shortcutLabel("the MIDI changed elsewhere while you typed: Ctrl+Enter applies "
                                  "your text over that change"));
        return;
    }
    if (textConflict_ && !submit) return;
    auto args = json::Value::object({{"item", state_.item}, {"notation", text}});
    // One undo step per focus.
    const auto origin =
        cmd::Origin::gui("gui", "notation:" + state_.item + ":" + std::to_string(typingSession_));
    auto r = commands_.tryRun("midi.write", std::move(args), origin);
    if (!r) {
        showDiagnostics({}, r.error().message);
        return;
    }
    appliedText_ = text;
    baseText_ = modelText().value_or(std::string());
    textDirty_ = textConflict_ = turnDraft_ = false;
    text_->onCancel = {};
    (void)reload();
}

}  // namespace supple::gui
