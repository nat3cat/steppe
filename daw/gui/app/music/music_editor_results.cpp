// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What each finished job changes in the draft and on the page.
#include "music/music_editor.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include "music/music_inside.h"
#include "music/music_keyboard.h"
#include "music/music_phrase.h"
#include "music/music_report.h"
#include "music/music_widgets.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
using namespace music_ui;
namespace {

// What the musician is hearing, in the status line's words.
std::string auditionText(const music_requests::Request& r, const music_results::Preview& p) {
    const auto& solo = p.solo;
    std::string text = r.key >= 0
                           ? p.instrument.value_or("") + "    " + MusicKeyboard::pitchName(r.key) +
                                 "    Velocity " + number(r.velocity, 2)
                       : solo && solo->byHand ? "Piano-roll note"
                       : solo                 ? "Dry note    Line " + std::to_string(solo->line)
                       : p.mix                ? "In mix"
                       : p.referenceVoice     ? "MIDI reference voice"
                                              : "Full score";
    if (r.key >= 0 && p.pressure)
        text += "    Pressure " + std::to_string(std::lround(*p.pressure * 127));
    text += p.peak == 0 ? "    Silent" : "    Peak " + number(20 * std::log10(p.peak), 3) + " dBFS";
    const auto& word = solo ? solo->word : p.word;
    const auto& turns = solo ? solo->turn : p.turn;
    if (word) {
        text += "    (" + *word + ")";
        if (turns) text += turnText(*turns);
    }
    if (p.listenGainDb) {
        text = (r.tap.empty() ? "Without    " : "Tap    ") + text;
        if (*p.listenGainDb < -.001) text += "    Trim " + number(*p.listenGainDb, 3) + " dB";
        if (p.dcRemoved.value_or(false)) text += "    DC removed";
    }
    return text;
}

// Where a write put the notes it wrote for a rack.
std::string rackText(const model::Session& s, const Value& rack, const std::string& track) {
    const auto id = model::Id::parse(str(rack, "rack"));
    const auto module = model::Id::parse(str(rack, "module"));
    const auto on = model::Id::parse(track);
    const auto name = module && s.modules.contains(*module)
                          ? music_draft::notesName(s, *module) + " rack"
                      : id && s.racks.contains(*id) ? model::rackLabel(s, *id) + " rack"
                                                    : std::string("rack");
    const auto channel =
        on && s.tracks.contains(*on) ? model::trackLabel(s, *on) : std::string("its channel");
    return "Notes written on " + channel +
           (str(rack, "wiring") == "route" ? ", a new track routed to the " : " for the ") + name +
           ". Write again to add another take.";
}
}  // namespace

void MusicEditor::installedInRack(const Value& result) {
    const auto& s = app_.head();
    const auto rack = model::Id::parse(str(result, "rack"));
    const auto module = model::Id::parse(str(result, "module"));
    std::string info =
        "Added " + voice_ + " to " +
        (rack && s.racks.contains(*rack) ? model::rackLabel(s, *rack) : std::string("the rack")) +
        " as a Plugin module.";
    if (const auto* warnings = result.find("warnings"); warnings && warnings->isArray())
        for (const auto& warning : warnings->asArray())
            if (warning.isString()) info += "    " + warning.asString();
    if (showModule && w_.code && module && s.modules.contains(*module))
        if (auto shown = showModule(*module); !shown) info += "    " + shown.error().message;
    status(info);
}

void MusicEditor::fail(const Value& error, Action action) {
    if (draft_.instrument && action != Action::OpenFx && str(error, "code") == "music.stale" &&
        str(error, "path").find("/fx") != std::string::npos) {
        draft_.instrument->base.reset();
        follow();
    }
    if (action == Action::Preview && inspecting() &&
        (str(error, "code") == "music.stage" || str(error, "code") == "music.harmonics")) {
        inspector_.inside().interrupted(str(error, "message"));
        return status(str(error, "hint"));
    }
    checkAlert_ = action == Action::Check;
    if (!checkAlert_) resumeCheck();
    // Write intentionally takes ownership immediately, even before a check.
    emptyWrite_ = !checked_ && action == Action::Write && str(error, "code") == "music.empty";
    if (!w_.code) {
        alert_ = str(error, "message");
        actions_.commands().notices().error("Music code: " + alert_);
        return;
    }
    const auto text = str(error, "message");
    const auto hint = str(error, "hint");
    if (const auto* line = error.find("line"); line && line->isInt() && line->asInt() > 0) {
        const auto* column = error.find("column");
        w_.code->setMarks({{static_cast<int>(line->asInt()),
                            column ? std::max(1, static_cast<int>(column->asInt())) : 1, text}});
    }
    if (!checked_) {
        if (action == Action::Check) showCode();
        w_.summary->setText("Check the score");
        if (action == Action::Check) w_.phrase->setScore({});
    }
    alert_ = text + (hint.empty() ? "" : "    " + hint);
    const auto code = str(error, "code");
    if (code == "music.busy")
        alert_ = text + "    Other large scores are running. Try again shortly.";
    else if (action == Action::Write && code == "music.stale" &&
             str(error, "path").find("/rack") != std::string::npos)
        alert_ =
            "The rack's Notes module was rewired while writing, so nothing was written.    "
            "Write again to follow its current settings.";
    else if (action == Action::Write && code == "music.rack")
        alert_ = text +
                 "    A rack plays notes: write them with note() or a MIDI part, or choose "
                 "a channel for audio.";
    if (draft_.keepEdits && str(error, "code").starts_with("music.edits"))
        alert_ = text + "    Turn off Keep piano-roll edits to try the code alone.";
    status(alert_);
}

void MusicEditor::checked(music_results::Check latest) {
    check_ = std::move(latest);
    const auto& report = check_;
    checkedSource_ = draft_.source;
    const bool analysis = report.kind == "analysis";
    const bool noPhrase = analysis || (!draft_.env && report.events == 0);
    if (std::exchange(emptyWrite_, false) && noPhrase) checkAlert_ = true;
    if (checkAlert_) {
        checkAlert_ = false;
        alert_.clear();
        status_.clear();
    }
    checked_ = true;
    showControls(report.controls);
    const auto& names = report.instruments;
    // A temporary single-voice result while typing may be a rename.
    // Never let that fallback decide which of several voices replaces an FX.
    const auto previousVoice = voice_;
    if (draft_.instrument) voice_ = draft_.instrument->preferred;
    if (std::none_of(names.begin(), names.end(), [this](const auto& s) { return s == voice_; }))
        voice_ = names.empty() || (draft_.instrument && names.size() != 1) ? "" : names.front();
    if (voice_ != previousVoice || !words() || !words()->contains(word_)) word_.clear();
    w_.phrase->setScore(report, tempo_);
    midiSelect();
    w_.code->setMarks({});
    if (report.kind != "audio" || draft_.env) showCode();
    w_.summary->setText(music_view::summary(report));
    if (analysis) {
        w_.readings->setText(musicReport(report.report.value_or(Value::object())));
        return status("Add a note to hear a phrase, or open Report for all values.");
    }
    if (draft_.env) return refresh();
    const double cost = music_view::budgetPercent(report);
    w_.cost->setText((cost < 1 ? "Under 1" : number(cost, 3)) + "% of render budget");
    w_.cost->setTextColor(cost > 100 ? "meter-hot" : "");
    w_.cost->hint.name = "Cost by voice. Choose a voice to find its source.";
    const bool midi = report.kind == "midi";
    if (midi && report.events == 0) {
        status("This take has no notes. Turn off Keep piano-roll edits to hear the original code.");
    } else if (report.events == 0 && !draft_.instrument) {
        status(file_->voiceProgram == draft_.source
                   ? "Try a key, then choose Add phrase to hear it in a tune."
                   : "Try a key or make an instrument track. Add play() to write a phrase.");
    } else if (report.events && report.refusal) {
        const auto& why = *report.refusal;
        if (why.line && *why.line > 0) w_.code->setMarks({{*why.line, 1, why.message}});
        status(midi ? "Too large for preview. You can still write the MIDI notes."
                    : why.message + (why.hint.empty() ? "" : "    " + why.hint));
    } else
        refresh();
    if (inspecting()) trace(true);
}

// A result the engine did not encode through its schema is a fault, never
// a crash: report it like any failed request.
void MusicEditor::unreadable(const Job& job, const Error& error) {
    if (!job.request.stage.empty() && inspecting()) inspector_.inside().interrupted(error.message);
    Error shown("gui.music", "unexpected music result: " + error.message, error.path,
                "check the engine and the editor are the same version");
    fail(cmd::encodeError(shown, cmd::ErrorFormat::Rpc), job.request.action);
}

void MusicEditor::completed(const Job& job, const Value& result) {
    const auto action = job.request.action;
    switch (action) {
        case Action::Check:
        case Action::OpenFx:
        case Action::OpenFile: {
            auto check = music_results::readCheck(result);
            if (!check) return unreadable(job, check.error());
            if (action == Action::OpenFx) return openedInstrument(job, *check);
            if (action == Action::OpenFile) return importVoice(job, *check);
            return checkFinished(job, std::move(*check));
        }
        case Action::Preview: {
            auto preview = music_results::readPreview(result);
            if (!preview) return unreadable(job, preview.error());
            return heard(job, *preview);
        }
        case Action::Write:
            return written(job, result);
        case Action::Revise:
            return revised(job, result);
        case Action::Rack:
            return installedInRack(result);
        case Action::SaveFile:
            return status("Saved " + str(result, "instrument") + "    " + str(result, "path"));
        case Action::Library:
        case Action::Keyboard:
        case Action::Phrase:
            return exported(job, result);
    }
}

void MusicEditor::checkFinished(const Job& job, music_results::Check check) {
    if (!w_.code) return;
    checked(std::move(check));
    if (!job.preview && !inspecting() && !draft_.dirty && !w_.code->adjusting())
        markPlayhead(check_);
    if (job.preview && jobs_.current(job) && jobs_.auditionCurrent(job)) request(*job.preview);
}

void MusicEditor::heard(const Job& job, const music_results::Preview& p) {
    const auto& r = job.request;
    playing_ = p.audition.value_or("");
    audition_ = r;
    w_.keys->setPlaying(r.key);
    auto info = auditionText(r, p);
    if (!r.stage.empty()) heardStage(job, p, info);
    if (p.peak > 1) info += "    Above full scale";
    if (p.truncated.value_or(false)) info += "    Preview shortened";
    if (p.warnings && !p.warnings->empty()) info += "    " + p.warnings->front();
    // A pending choice belongs to its job. Stop, a failed render
    // or a new request must leave the previous comparison intact.
    if (r.compareWord && checked_ && jobs_.current(job) && r.event == strike_.event &&
        noteWords()) {
        clearWordEdit();
        strike_.noteWord = r.noteWord;
        if (p.wordEdit) heardWord(job, *p.wordEdit, info);
        if (inspecting()) trace(true);
    }
    status(info);
}

void MusicEditor::written(const Job& job, const Value& result) {
    if (draft_.project != app_.projectGeneration() || draft_.branch != app_.versions().branch())
        return follow();
    const bool gesture = draft_.env.has_value();
    auto next = read(str(result, gesture ? "automation_item" : "item"));
    // A drawing keeps its ID across revisions. A second client can
    // replace the program between our job committing and this poll,
    // even with code that produces exactly the same points.
    if (gesture && (!next || next->recipeHash != str(result, "recipe_hash"))) {
        draft_.drawing = model::Id::parse(str(result, "automation_item"));
        draft_.base.reset();
        history_.forgetClean();
        draft_.dirty = true;
        ++revision_;
        follow();
        return schedule(Clock::now());
    }
    if (!next || (!gesture && (!next->take || next->take->str() != str(result, "take"))))
        return status(gesture ? "Written. The drawing has since changed."
                              : "Written. The active take has since changed.");
    const bool newTake = draft_.item.has_value();
    history_.apply(draft_, [&](Sources& x) { music_draft::pinSources(x, job.sources, *next); });
    history_.setClean(*next);
    const bool newer = !jobs_.current(job);
    if (newer) music_draft::keepNewer(draft_, *next);
    draft_ = std::move(*next);
    ids_.restart();
    rackNotes_.reset();
    cover_ = false;
    if (gesture) drawings_ = app_.head().autoItems;
    if (gesture || !draft_.midiHash.empty()) {
        // Recompute lane ownership against this take, even when the
        // notes we wrote sound identical to the previous check.
        checked_ = false;
        if (w_.code) due_ = Clock::now();
    }
    if (w_.code) {
        w_.length->setText(draft_.length);
        w_.seed->setText(draft_.seed);
    }
    ++revision_;
    conflict_ = false;
    takeRev_ = sourceRev_ = itemRev_ = 0;
    if (newer)
        status("Previous revision written. Your newer edits are still in the draft.");
    else if (gesture)
        status("Drawing saved. Drag its points by hand or update them here.");
    else if (result.find("edits"))
        status("New take active with your piano-roll edits. The previous take is still available.");
    else if (const auto* rack = result.find("rack"); rack && rack->isObject())
        status(rackText(app_.head(), *rack, str(result, "track")));
    else if (str(result, "kind") == "midi" && !newTake)
        status("MIDI item created. Add a track instrument to play the notes.");
    else
        status(newTake ? "New take active. The previous take is still available."
                       : "Item created. Write again to add another take.");
}

void MusicEditor::exported(const Job& job, const Value& result) {
    const bool library = job.request.action == Action::Library;
    std::string info = library ? "Saved " + voice_ + " to the instrument library."
                               : "Created instrument track for " + voice_ + ".";
    if (library && result.find("requires_material"))
        info += " Choose the WAV next to the script as Material when loading it.";
    if (const auto* notes = result.find("notes"))
        info += "    " + std::to_string(notes->asInt()) + " notes copied.";
    if (const auto* warnings = result.find("warnings"))
        for (const auto& warning : warnings->asArray()) info += "    " + warning.asString();
    if (openEditor && w_.code)
        if (auto fx = model::Id::parse(str(result, "fx")))
            if (auto opened = openEditor(*fx); !opened) info += "    " + opened.error().message;
    status(info);
}

// Navigation is silent. Pick the latest attack sounding now, or the
// nearest attack in a rest. The engine has already mapped the item through
// trims, loops, time stretches, audio warps and the played MIDI period.
void MusicEditor::markPlayhead(const music_results::Check& report) {
    if (report.at) {
        w_.phrase->setPlayhead(report.at->sourceBeat);
        jump(report.at->line);
        return;
    }
    if (!report.sourceBeat) return;
    const auto at = *report.sourceBeat;
    if (at < 0) return status("The playhead is outside the score's recorded span.");
    w_.phrase->setPlayhead(at);
    static const std::vector<music_results::Event> none;
    const auto& notes = report.outline ? *report.outline : none;
    const auto& active = report.active ? *report.active : none;
    const auto& choices = active.size() ? active : notes;
    if (choices.empty()) return;
    auto distance = [at](const music_results::Event& note) { return std::abs(note.beat - at); };
    const auto& nearest =
        *std::min_element(choices.begin(), choices.end(),
                          [&](const auto& a, const auto& b) { return distance(a) < distance(b); });
    const auto event = static_cast<int>(nearest.event);
    const auto line = nearest.line;
    const bool limited = event > static_cast<int>(notes.size()) ||
                         (active.empty() && static_cast<std::size_t>(report.events) > notes.size());
    if (limited && active.empty())
        return status("The playhead is in a rest. Only the first 1,024 notes are visible.");
    if (line > 0) jump(line, nearest.column.value_or(1));
    if (limited) return status("This note falls outside the first 1,024 shown below the code.");
    w_.phrase->setSelectedEvent(event);
    if (report.kind == "audio") {
        strike_ = {Action::Preview, event};
        refresh();
    }
    if (!line) status("This note came from the piano roll.");
}
}  // namespace supple::gui
