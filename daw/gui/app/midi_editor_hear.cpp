// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Hear selected notes on their own track, from the roll or a word trial.
#include "midi_editor.h"

#include "music_widgets.h"
#include "supple/engine/app.h"

namespace supple::gui {
namespace {
using music_ui::str;
const cmd::Origin kRoll{cmd::Origin::Type::Ui, "midi", {}};
}  // namespace

MidiEditor::Performance::Performance(MidiEditor& owner, std::uint64_t v)
    : editor(owner),
      version(v),
      generation(owner.app_.projectGeneration()),
      loadVersion(owner.app_.loadOverridesVersion()),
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
           loadVersion == app.loadOverridesVersion() && branch == app.versions().branch() &&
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
    auto result = editor.dispatcher_.execute({"midi.preview", std::move(args), kRoll});
    if (!result) return std::move(result).error();
    job = str(*result, "job");
    return {};
}

void MidiEditor::Performance::stop() {
    if (!job.empty()) {
        // A worker may have claimed the audition since the last frame.
        auto& jobs = editor.dispatcher_.jobs();
        const auto status = jobs.status(job);
        if (status && status->find("result")) playing = str(*status->find("result"), "audition");
        (void)jobs.cancel(job);
        jobs.release(job);
        job.clear();
    }
    // A new audition, even one of the very same notes, has its own ticket.
    if (!playing.empty() && editor.app_.auditionStatus().path == playing)
        (void)editor.dispatcher_.execute({"audition.stop", json::Value::object(), kRoll});
    playing.clear();
}

std::optional<MidiEditor::Performance::Report> MidiEditor::Performance::poll() {
    if (!playing.empty()) {
        const auto heard = editor.app_.auditionStatus();
        if (!heard.playing || heard.path != playing) playing.clear();
    }
    if (job.empty()) return {};
    auto& jobs = editor.dispatcher_.jobs();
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

void MidiEditor::hearSelection() {
    if (words_) return;
    if (listening_) {
        listening_.reset();
        notice("Stopped the selection.");
        return;
    }
    const auto v = beginGesture();
    if (!isOpen() || state_.audio || !roll_ || !roll_->visibleInTree() || state_.selected.empty() ||
        *state_.selected.rbegin() >= state_.notes.size())
        return refuse("Select the notes you want to hear in the piano roll.");
    if (!app_.engine()) return refuse("Start audio to hear the selection.");
    auto& player = listening_.emplace(*this, v);
    if (auto ok = player.play(player.notes()); !ok) {
        listening_.reset();
        return refuse(ok.error().message);
    }
    notice("Preparing the selection…");
}

void MidiEditor::pollSelection() {
    if (!listening_) return;
    if (!listening_->current() || !app_.engine() || !roll_->visibleInTree()) {
        listening_.reset();
        return;
    }
    if (auto report = listening_->poll()) {
        if (!report->code.empty())
            refuse(report->message);
        else if (!report->message.empty())
            notice(report->message);
        else {
            const auto n = listening_->selected.size();
            std::string title = std::to_string(n) + " notes";
            if (n == 1) {
                auto i = *listening_->selected.begin();
                const auto& note = state_.notes[i];
                title = harmony::spell(state_.drawnPitch(i, note), state_.namePlace(i, note));
            }
            notice(title + " · " + music_ui::number(report->seconds, 3) + " s");
        }
    }
    if (!listening_->busy()) listening_.reset();
}
}  // namespace supple::gui
