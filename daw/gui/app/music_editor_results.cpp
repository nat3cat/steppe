// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What each finished job changes in the draft and on the page.
#include "music_editor.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include "music_inside.h"
#include "music_keyboard.h"
#include "music_phrase.h"
#include "music_report.h"
#include "music_widgets.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
using namespace music_ui;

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
    if (analysis) {
        w_.summary->setText("Score report");
        w_.readings->setText(musicReport(report.report.value_or(Value::object())));
        return status("Add a note to hear a phrase, or open Report for all values.");
    }
    if (draft_.env) {
        static const std::vector<music_results::CurvePoint> none;
        const auto& points = report.points ? *report.points : none;
        const auto count = points.size();
        std::string summary =
            "Automation    " + std::to_string(count) + (count == 1 ? " point" : " points");
        if (count) {
            auto value = [](const music_results::CurvePoint& p) {
                return p.scaled.value.value_or(p.value);
            };
            const auto [lo, hi] = std::minmax_element(
                points.begin(), points.end(),
                [&](const auto& a, const auto& b) { return value(a) < value(b); });
            summary += "    " + number(value(*lo), 4);
            if (value(*lo) != value(*hi)) summary += " to " + number(value(*hi), 4);
            if (report.lane) summary += " " + report.lane->unit;
        }
        w_.summary->setText(summary);
        return refresh();
    }
    const bool midi = report.kind == "midi";
    const auto count = report.events;
    w_.summary->setText((midi ? "MIDI    " : "Audio    ") + std::to_string(count) +
                        (count == 1 ? " note    " : " notes    ") + number(report.seconds, 4) +
                        " s");
    const double pct = 100 * static_cast<double>(report.nodeSamples) /
                       static_cast<double>(std::max<std::int64_t>(report.renderBudget, 1));
    w_.cost->setText((pct < 1 ? "Under 1" : number(pct, 3)) + "% of render budget");
    w_.cost->setTextColor(pct > 100 ? "meter-hot" : "");
    w_.cost->hint.name = "Cost by voice. Choose a voice to find its source.";
    if (midi && count == 0) {
        w_.summary->setText("MIDI    ·    All notes removed");
        status("This take has no notes. Turn off Keep piano-roll edits to hear the original code.");
    } else if (count == 0) {
        w_.summary->setText("Instrument    ·    No phrase");
        if (draft_.instrument)
            refresh();
        else
            status(file_->voiceProgram == draft_.source
                       ? "Try a key, then choose Add phrase to hear it in a tune."
                       : "Try a key or make an instrument track. Add play() to write a phrase.");
    } else if (report.refusal) {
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
    std::optional<music_results::Check> check;
    if (action == Action::Check || action == Action::OpenFx || action == Action::OpenFile) {
        auto read = music_results::readCheck(result);
        if (!read) return unreadable(job, read.error());
        check = std::move(*read);
    }
    std::optional<music_results::Preview> heard;
    if (action == Action::Preview) {
        auto read = music_results::readPreview(result);
        if (!read) return unreadable(job, read.error());
        heard = std::move(*read);
    }
    switch (action) {
        case Action::OpenFx:
            openedInstrument(job, *check);
            break;
        case Action::Revise:
            revised(job, result);
            break;
        case Action::OpenFile:
            importVoice(job, *check);
            break;
        case Action::SaveFile:
            status("Saved " + str(result, "instrument") + "    " + str(result, "path"));
            break;
        case Action::Check:
            if (!w_.code) break;
            checked(std::move(*check));
            if (!job.preview && !inspecting() && !draft_.dirty && !w_.code->adjusting())
                markPlayhead(check_);
            if (job.preview && jobs_.current(job) && jobs_.auditionCurrent(job))
                request(*job.preview);
            break;
        case Action::Preview: {
            const auto& p = *heard;
            playing_ = p.audition.value_or("");
            audition_ = job.request;
            w_.keys->setPlaying(job.request.key);
            const auto& solo = p.solo;
            const double peak = p.peak;
            std::string info = job.request.key >= 0
                                   ? p.instrument.value_or("") + "    " +
                                         MusicKeyboard::pitchName(job.request.key) +
                                         "    Velocity " + number(job.request.velocity, 2)
                               : solo && solo->byHand ? "Piano-roll note"
                               : solo             ? "Dry note    Line " + std::to_string(solo->line)
                               : p.mix            ? "In mix"
                               : p.referenceVoice ? "MIDI reference voice"
                                                  : "Full score";
            if (job.request.key >= 0 && p.pressure)
                info += "    Pressure " + std::to_string(std::lround(*p.pressure * 127));
            info +=
                peak == 0 ? "    Silent" : "    Peak " + number(20 * std::log10(peak), 3) + " dBFS";
            const auto& word = solo ? solo->word : p.word;
            const auto& turns = solo ? solo->turn : p.turn;
            if (word) {
                info += "    (" + *word + ")";
                if (turns) info += turnText(*turns);
            }
            if (p.listenGainDb) {
                info = std::string(job.request.tap.empty() ? "Without    " : "Tap    ") + info;
                if (*p.listenGainDb < -.001)
                    info += "    Trim " + number(*p.listenGainDb, 3) + " dB";
                if (p.dcRemoved.value_or(false)) info += "    DC removed";
            }
            if (!job.request.stage.empty()) heardStage(job, p, info);
            if (peak > 1) info += "    Above full scale";
            if (p.truncated.value_or(false)) info += "    Preview shortened";
            if (p.warnings && !p.warnings->empty()) info += "    " + p.warnings->front();
            // A pending choice belongs to its job. Stop, a failed render
            // or a new request must leave the previous comparison intact.
            if (job.request.compareWord && checked_ && jobs_.current(job) &&
                job.request.event == strike_.event && noteWords()) {
                clearWordEdit();
                strike_.noteWord = job.request.noteWord;
                if (p.wordEdit) heardWord(job, *p.wordEdit, info);
                if (inspecting()) trace(true);
            }
            status(info);
            break;
        }
        case Action::Write: {
            if (draft_.project != app_.projectGeneration() ||
                draft_.branch != app_.versions().branch())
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
            const bool item = draft_.item.has_value();
            history_.apply(draft_,
                           [&](Sources& x) { music_draft::pinSources(x, job.sources, *next); });
            history_.setClean(*next);
            const bool revised = !jobs_.current(job);
            if (revised) music_draft::keepNewer(draft_, *next);
            draft_ = std::move(*next);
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
            if (revised)
                status("Previous revision written. Your newer edits are still in the draft.");
            else if (gesture)
                status("Drawing saved. Drag its points by hand or update them here.");
            else if (result.find("edits"))
                status(
                    "New take active with your piano-roll edits. The previous take is still "
                    "available.");
            else if (const auto* rack = result.find("rack"); rack && rack->isObject()) {
                const auto& now = app_.head();
                const auto rackId = model::Id::parse(str(*rack, "rack"));
                const auto module = model::Id::parse(str(*rack, "module"));
                const auto on = model::Id::parse(str(result, "track"));
                const auto name = module && now.modules.contains(*module)
                                      ? music_draft::notesName(now, *module) + " rack"
                                  : rackId && now.racks.contains(*rackId)
                                      ? model::rackLabel(now, *rackId) + " rack"
                                      : std::string("rack");
                const auto channel =
                    on && now.tracks.contains(*on) ? model::trackLabel(now, *on) : "its channel";
                status(str(*rack, "wiring") == "route"
                           ? "Notes written on " + channel + ", a new track routed to the " + name +
                                 ". Write again to add another take."
                           : "Notes written on " + channel + " for the " + name +
                                 ". Write again to add another take.");
            } else if (str(result, "kind") == "midi" && !item)
                status("MIDI item created. Add a track instrument to play the notes.");
            else
                status(item ? "New take active. The previous take is still available."
                            : "Item created. Write again to add another take.");
            break;
        }
        case Action::Rack:
            installedInRack(result);
            break;
        default: {
            std::string info = job.request.action == Action::Library
                                   ? "Saved " + voice_ + " to the instrument library."
                                   : "Created instrument track for " + voice_ + ".";
            if (job.request.action == Action::Library && result.find("requires_material"))
                info += " Choose the WAV next to the script as Material when loading it.";
            if (const auto* notes = result.find("notes"))
                info += "    " + std::to_string(notes->asInt()) + " notes copied.";
            if (const auto* warnings = result.find("warnings"))
                for (const auto& warning : warnings->asArray()) info += "    " + warning.asString();
            if (openEditor && w_.code)
                if (auto fx = model::Id::parse(str(result, "fx")))
                    if (auto opened = openEditor(*fx); !opened)
                        info += "    " + opened.error().message;
            status(info);
        }
    }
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
