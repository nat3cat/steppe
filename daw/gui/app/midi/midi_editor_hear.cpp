// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Hear selected notes on their own track, from the roll or a word trial.
#include "midi/midi_editor.h"

#include <algorithm>
#include "music/music_widgets.h"
#include "supple/engine/app.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {
using music_ui::str;
// midi.preview keeps this client's jobs out of the job list: the editor asks
// for its own by id and releases them.
const cmd::Origin kRoll = cmd::Origin::gui("midi");
}  // namespace

MidiEditor::Performance::Performance(MidiEditor& owner, std::uint64_t v)
    : editor(owner),
      version(v),
      generation(owner.app_.projectGeneration()),
      loadVersion(owner.app_.plugins().overridesVersion()),
      branch(owner.app_.versions().branch()),
      item(owner.state_.item),
      selected(owner.state_.selected) {
    const auto& roll = editor.state_;
    if (roll.following && roll.passesDiffer && !roll.clip) pass = roll.pass;
}

MidiEditor::Performance::~Performance() { stop(); }

bool MidiEditor::Performance::current() const {
    const auto& roll = editor.state_;
    const auto& app = editor.app_;
    return version == app.head().version && generation == app.projectGeneration() &&
           loadVersion == app.plugins().overridesVersion() && branch == app.versions().branch() &&
           item == roll.item && selected == roll.selected && (!pass || *pass == roll.pass);
}

json::Value MidiEditor::Performance::notes() const {
    auto indices = json::Value::array();
    for (auto i : selected) indices.push_back(static_cast<std::int64_t>(i));
    return json::Value::object({{"notes", std::move(indices)}});
}

Status MidiEditor::Performance::play(json::Value args) {
    stop();
    args["item"] = item;
    args["play"] = true;
    args["job"] = true;
    if (pass) args["pass"] = *pass;
    auto result = editor.commands_.tryRun("midi.preview", std::move(args), kRoll);
    if (!result) return std::move(result).error();
    job = str(*result, "job");
    return {};
}

void MidiEditor::Performance::stop() {
    if (!job.empty()) {
        // A worker may have claimed the audition since the last frame.
        auto& jobs = editor.commands_.dispatcher().jobs();
        const auto status = jobs.status(job);
        if (status && status->find("result")) playing = str(*status->find("result"), "audition");
        (void)jobs.cancel(job);
        jobs.release(job);
        job.clear();
    }
    // A new audition, even one of the very same notes, has its own ticket.
    if (!playing.empty() && editor.app_.audition().status().path == playing)
        (void)editor.commands_.tryRun("audition.stop");
    playing.clear();
}

std::optional<MidiEditor::Performance::Report> MidiEditor::Performance::poll() {
    if (!playing.empty()) {
        const auto heard = editor.app_.audition().status();
        if (!heard.playing || heard.path != playing) playing.clear();
    }
    if (job.empty()) return {};
    auto& jobs = editor.commands_.dispatcher().jobs();
    auto state = jobs.status(job);
    if (state && str(*state, "status") == "running") return {};
    jobs.release(job);
    job.clear();
    if (!state) return Report{state.error().code, state.error().message};
    if (const auto* error = state->find("error"))
        return Report{str(*error, "code"), str(*error, "message")};
    const auto* result = state->find("result");
    if (!result) return Report{{}, "Cancelled"};
    playing = str(*result, "audition");
    Report report;
    report.seconds = result->find("seconds")->asDouble();
    report.unchanged = result->find("changed")->asInt() == 0;
    if (const auto* warnings = result->find("warnings"); warnings && warnings->size())
        report.message = warnings->at(0).asString();
    else if (result->find("peak")->asDouble() < 1e-6)
        report.message = "No sound on this track. Check the instrument and fader.";
    else if (result->find("truncated")->asBool())
        report.message = "Only the beginning played";
    return report;
}

void MidiEditor::forgetPassage() {
    marking_.reset();
    previousPassage_.reset();
    passageSelection_.clear();
    if (!state_.passage) return;
    state_.passage.reset();
    if (panel_) panel_->invalidate();
}

void MidiEditor::refreshPassage() {
    if (marking_ && !marking_->current()) endPassage(false);
    if (!marking_ && state_.passage && passageSelection_ != state_.selected) forgetPassage();
}

bool MidiEditor::beginPassage() {
    const auto v = beginGesture();
    refreshPassage();
    if (words_ || !isOpen() || state_.audio || state_.selected.empty()) return false;
    marking_.emplace(*this, v);
    previousPassage_ = state_.passage;
    return true;
}

void MidiEditor::markPassage(double from, double to) {
    if (!marking_) return;
    state_.passage = RollState::Passage{std::min(from, to), std::max(from, to)};
    panel_->invalidate();
}

void MidiEditor::endPassage(bool accept) {
    if (!marking_) return;
    if (!accept || !marking_->current()) {
        state_.passage = previousPassage_;
        marking_.reset();
        previousPassage_.reset();
        panel_->invalidate();
        return;
    }
    marking_.reset();
    previousPassage_.reset();
    listening_.reset();
    if (!state_.passage || state_.passage->from == state_.passage->to) {
        forgetPassage();
        return;
    }
    passageSelection_ = state_.selected;
    hearSelection();
}

void MidiEditor::hearSelection() {
    if (words_ || marking_) return;
    if (listening_) {
        listening_.reset();
        notices().say("Stopped the selection.");
        return;
    }
    const auto v = beginGesture();
    if (!isOpen() || state_.audio || !roll_ || !roll_->visibleInTree() || state_.selected.empty() ||
        *state_.selected.rbegin() >= state_.notes.size())
        return notices().error("Select the notes you want to hear in the piano roll.");
    if (!app_.engine()) return notices().error("Start audio to hear the selection.");
    refreshPassage();
    auto& player = listening_.emplace(*this, v);
    auto args = player.notes();
    if (state_.passage) {
        args["from"] = state_.passage->from - state_.frameShift;
        args["to"] = state_.passage->to - state_.frameShift;
    }
    if (auto ok = player.play(std::move(args)); !ok) {
        listening_.reset();
        return notices().error(ok.error().message);
    }
    notices().say(state_.passage ? "Preparing the marked passage…" : "Preparing the selection…");
}

void MidiEditor::syncHearing() {
    refreshPassage();
    pollSelection();
    if (!rulerHear_) return;
    if (rulerHear_->visible == state_.audio) {
        rulerHear_->visible = !state_.audio;
        root_.relayout();
    }
    if (state_.audio) return;
    const bool active = listening_.has_value();
    for (auto* button : {rulerHear_, hear_}) {
        if (!button->visibleInTree()) continue;
        const bool clear = button == rulerHear_ && state_.passage;
        const bool enable = clear || active || (app_.engine() && !state_.selected.empty());
        const char* label = clear ? "Clear" : active ? "Stop" : "Hear";
        const char* hint =
            clear            ? "Clear the passage and hear whole notes with A"
            : !app_.engine() ? "Start audio to hear the selected notes."
            : active         ? "Stop the selection"
            : state_.passage ? "Hear only the passage marked above the roll"
            : state_.selected.empty()
                ? "Select the notes you want to hear."
                : "Hear the selected notes. Drag over the bar numbers to hear a passage.";
        if (button->enabled == enable && button->valueText() == label && button->hint.name == hint)
            continue;
        button->enabled = enable;
        button->setText(label);
        button->hint.name = hint;
        button->invalidate();
    }
}

void MidiEditor::pollSelection() {
    if (!listening_) return;
    if (!listening_->current() || !app_.engine() || !roll_->visibleInTree()) {
        listening_.reset();
        return;
    }
    if (auto report = listening_->poll()) {
        if (!report->code.empty())
            notices().error(report->message);
        else if (!report->message.empty())
            notices().say(report->message);
        else {
            const auto n = listening_->selected.size();
            std::string title = std::to_string(n) + " notes";
            if (n == 1) {
                auto i = *listening_->selected.begin();
                const auto& note = state_.notes[i];
                title = harmony::spell(state_.drawnPitch(i, note), state_.namePlace(i, note));
            }
            notices().say(title + " · " + music_ui::number(report->seconds, 3) + " s");
        }
    }
    if (!listening_->busy()) listening_.reset();
}
}  // namespace supple::gui
