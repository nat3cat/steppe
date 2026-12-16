// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The player starts from one particular instrument and patch. An arrangement
// change can never turn the same draft into an edit of a different player.
#include "music_editor.h"

#include <supple/engine/music.h>
#include <supple/ui/root.h>
#include <supple/ui/text_area.h>
#include "music_widgets.h"

namespace supple::gui {
using namespace music_ui;

void MusicEditor::instrumentAction() {
    actions_.addUiFor("ui.music.instrument", "FX: edit instrument in music code", "fx",
                      [this](const Value& value) -> Status {
                          if (value.isString()) {
                              if (auto id = model::Id::parse(value.asString()))
                                  return fromInstrument(*id);
                          } else if (auto track = selectedTrack()) {
                              const auto& s = app_.head();
                              std::optional<model::Id> match;
                              for (const auto id : s.tracks.find(*track)->chain) {
                                  const auto* fx = s.fx.find(id);
                                  if (!fx || !engine::isMusicInstrument(fx->plugin)) continue;
                                  if (match) {
                                      match.reset();
                                      break;
                                  }
                                  match = id;
                              }
                              if (match) return fromInstrument(*match);
                          }
                          return Error("gui.music",
                                       "Choose Code on the instrument's row in the FX window.");
                      });
}

bool MusicEditor::matches(const Instrument& target) const {
    const auto& s = app_.head();
    const auto* entry = s.fx.entry(target.fx);
    if (!entry || !model::trackOfFx(s, target.fx)) return false;
    const auto& current = entry->value;
    if (current == target.base) return true;
    // Setting an untouched knob to its default or unfreezing can write
    // out a formerly implicit patch without changing the player's sound.
    if (target.base && current->plugin == target.base->plugin &&
        current->patch == target.base->patch && current->state == target.base->state)
        return true;
    if (!engine::sameInstrument(app_, target.fx, target.hash)) return false;
    target.base = current;
    return true;
}

Status MusicEditor::fromInstrument(model::Id fx) {
    if (publishing()) return show();
    if (w_.code && w_.code->adjusting())
        return Error("gui.music", "Finish adjusting the code first.");
    if (w_.code) panel_.root().focus(w_.code);
    if (draft_.dirty && draft_.instrument && draft_.instrument->fx == fx && valid()) return show();
    return readInstrument(fx);
}

Status MusicEditor::readInstrument(model::Id fx) {
    const auto& song = app_.head();
    const auto* entry = song.fx.entry(fx);
    if (!entry || !model::trackOfFx(song, fx))
        return Error("gui.music", "Choose a generated instrument on a track.");
    if (publishing()) return show();
    if (!w_.code && !draft_.dirty) {
        Draft blank;
        blank.project = app_.projectGeneration();
        blank.branch = app_.versions().branch();
        load(std::move(blank));
    }
    SUPPLE_TRY(show());
    stop();
    due_.reset();
    alert_.clear();
    Request request{Action::OpenFx};
    request.opening =
        Opening{{fx, entry->value, {}}, app_.projectGeneration(), app_.versions().branch()};
    auto args = Value::object({{"fx", fx.str()}, {"include_source", true}, {"job", true}});
    auto ticket = bus_.execute({"music.check", std::move(args), kOrigin});
    if (!ticket) {
        fail(cmd::encodeError(ticket.error(), cmd::ErrorFormat::Rpc), Action::OpenFx);
        return {};
    }
    job_ = Job{str(*ticket, "job"), std::move(request), revision_, {}, draft_};
    status("Opening the voice on the track…");
    return {};
}

void MusicEditor::openedInstrument(const Job& job, const Value& result) {
    if (!w_.code || w_.code->adjusting()) return;
    panel_.root().focus(w_.code);
    if (job.revision != revision_) return status("The draft changed. Open the instrument again.");
    auto opening = *job.request.opening;
    opening.target.hash = str(result, "fx_hash");
    const auto& names = result.find("instruments")->asArray();
    if (names.size() != 1 || opening.target.hash.empty())
        return status("Choose an instrument with its own editable voice.");
    opening.target.preferred = names.front().asString();
    const auto* input = result.find("input");
    status({});
    replace([this, opening = std::move(opening), source = str(result, "source"),
             name = names.front().asString(), seed = result.find("seed")->asInt(),
             sample = input ? str(*input, "selector") : std::string()] {
        if (!w_.code || publishing()) return;
        if (opening.project != app_.projectGeneration() ||
            opening.branch != app_.versions().branch() || !matches(opening.target))
            return status("The instrument changed. Open it again from the FX window.");
        Draft next;
        next.branch = opening.branch;
        next.project = opening.project;
        next.instrument = opening.target;
        next.track = model::trackOfFx(app_.head(), opening.target.fx);
        next.source = source;
        next.name = name;
        next.seed = std::to_string(seed);
        if (range) {
            const auto [position, length] = range();
            next.position = std::max(0., position);
            next.length = number(length);
        }
        if (!sample.empty()) {
            next.input = "installed";
            next.sampleInput = sample;
        }
        load(std::move(next));
        file_->voiceProgram = source;
    });
}

void MusicEditor::revised(const Job& job, const Value& result) {
    if (!draft_.instrument || draft_.project != app_.projectGeneration() ||
        draft_.branch != app_.versions().branch())
        return follow();
    auto& target = *draft_.instrument;
    // Even if another client edited this instrument between publication
    // and our poll, undoing that edit can bring our own revision back.
    const auto guard = str(result, "fx_hash");
    target.base.reset();
    if (!guard.empty() && str(result, "previous_fx_hash") == target.hash) {
        target.hash = guard;
        target.preferred = str(result, "instrument");
    }
    if (!matches(target)) {
        clean_.reset();
        draft_.dirty = true;
        ++revision_;
        return follow();
    }
    draft_.track = model::trackOfFx(app_.head(), target.fx);
    // Pin only uses of the recording we actually installed. Other
    // voices and local undo entries keep their own independent sample.
    if (const auto* sample = result.find("sample_input")) {
        const auto pin = [&](Sources& s) {
            if (!s.sameInput(job.sources)) return;
            s.input = "installed";
            s.sampleInput = sample->asString();
        };
        pin(draft_);
        for (auto& e : undo_) pin(e.content);
        for (auto& e : redo_) pin(e.content);
    }
    const bool newer = revision_ != job.revision;
    const bool whole = result.find("standalone")->asBool();
    if (!newer && whole) {
        clean_ = draft_;
        draft_.dirty = false;
        draft_.name = str(result, "instrument");
        clean_->name = draft_.name;
        file_->voiceProgram = draft_.source;
    } else {
        clean_.reset();
        draft_.dirty = true;
    }
    ++revision_;
    conflict_ = false;
    if (w_.code) schedule(Clock::now());
    std::string info =
        newer    ? "Voice updated. Your newer edits are still in the draft."
        : !whole ? "Voice updated. Save the whole score with Library to keep the draft."
        : result.find("changed")->asBool()
            ? "Voice updated on this track. Project Undo restores the previous sound."
            : "This track already has that sound.";
    if (const auto* warnings = result.find("warnings"); warnings && warnings->size())
        info += "    " + warnings->at(0).asString();
    status(std::move(info));
}
}  // namespace supple::gui
