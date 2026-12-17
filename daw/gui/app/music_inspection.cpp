// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_inspector.h"

#include "music_editor.h"
#include "music_inside.h"
#include "music_keyboard.h"
#include "music_list_widgets.h"
#include "music_phrase.h"
#include "music_widgets.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"

namespace supple::gui {
using namespace music_ui;

void MusicInspector::build(ui::Node& left) { inside_ = &left.emplace<MusicInside>(); }

void MusicInspector::buildButton(ui::Node& stats) {
    button_ = &button(stats, "music.inside", "Inside note", [this] { onToggle(); }, 100);
    button_->quiet = true;
    button_->setTextColor("accent");
}

void MusicInspector::clear() {
    inside_ = nullptr;
    button_ = nullptr;
}

bool MusicInspector::open() const { return inside_ && inside_->visible; }

void MusicInspector::enter(ui::Node& code) {
    if (!open()) inside_->reset();
    code.visible = false;
    inside_->visible = true;
    inside_->relayout();
}

void MusicInspector::leave(ui::Node& code) {
    inside_->reset();
    inside_->visible = false;
    code.visible = true;
    code.relayout();
}

void MusicInspector::showButton(bool visible, bool enabled, bool keyOnly) {
    const bool inside = open();
    show(*button_, visible);
    enable(*button_, enabled);
    button_->setText(inside ? "Back to code" : keyOnly ? "Inside key" : "Inside note");
    button_->hint.name =
        inside ? "Return to the source. Escape steps back through the signal path."
               : "Measure one strike and listen at any stage. Right-click a note to choose it.";
}

bool MusicEditor::inspecting() const { return inspector_.open(); }

void MusicEditor::wireInspector() {
    inspector_.onToggle = [this] {
        if (inspecting())
            showCode();
        else
            inspect(strike_);
    };
    inspector_.inside().onPage = [this] { trace(true); };
    inspector_.inside().onKnobs = [this](ui::Node& button, const std::vector<std::string>& names) {
        std::vector<ui::MenuItem> menu;
        for (const auto& name : names) {
            ui::MenuItem entry;
            entry.label = name;
            entry.run = [this, name, check = checkRevision_] {
                if (!inspecting() || !checked_ || check != checkRevision_ || conflict_ || !valid())
                    return;
                int index = 0;
                auto& view = *w_.controls;
                for (const auto& c : knobs_.asArray()) {
                    const auto id = "music.ctrl." + std::to_string(++index);
                    if (str(c, "name") != name) continue;
                    auto* knob = view.content().find(id);
                    auto* title = view.content().find(id + ".row");
                    if (!knob || !title) return;
                    if (title->bounds().y < view.bounds().y ||
                        knob->bounds().bottom() > view.bounds().bottom())
                        view.scrollTo(view.scroll() + title->bounds().y - view.bounds().y);
                    panel_.root().focus(knob);
                    return;
                }
            };
            menu.push_back(std::move(entry));
        }
        popup(button, std::move(menu));
    };
    // A closer view should never interrupt a playing note or withdraw the
    // trial edit. Refresh the written path first for the next comparison.
    inspector_.inside().onWindow = [this] {
        if (!inspecting() || !checked_ || conflict_ || !valid()) return;
        cancelTrace();
        measurePath();
    };
    inspector_.inside().onTry = [this](std::string stage, std::string operation, Value levels) {
        auto r = strike_;
        r.stage = std::move(stage);
        r.operation = std::move(operation);
        r.levels = std::move(levels);
        request(std::move(r));
    };
    inspector_.inside().onLeave = [this] {
        if (measuringTrial()) cancelTrace();
        const auto* job = jobs_.active();
        if (job ? !job->request.stage.empty() : !audition_.stage.empty() && !playing_.empty())
            stop();
    };
    inspector_.inside().onUse = [this](Value edit) { useStage(std::move(edit)); };
    inspector_.inside().onSource = [this](int line) {
        if (line)
            jump(line);
        else
            showCode();
    };
    inspector_.inside().onListen = [this](MusicInside::Listen how, std::string address) {
        auto r = strike_;
        if (how == MusicInside::Listen::Tap) r.tap = std::move(address);
        if (how == MusicInside::Listen::Without) r.without = std::move(address);
        request(std::move(r));
    };
    w_.phrase->onWord = [this](int step) {
        if (!noteWords() || !checked_ || conflict_ || publishing()) return false;
        stepWord(step, WordTarget::Note);
        return true;
    };
    w_.phrase->onInspect = [this](int event, int) { inspect({Action::Preview, event}); };
    w_.phrase->onListen = [this](int event, int line) {
        if (publishing() || conflict_) return;
        if (inspecting()) {
            if (!checked_) return;
            inspect({Action::Preview, event});
        } else {
            clearWordEdit();
            strike_ = {Action::Preview, event};
            const auto* note = writtenNote(event);
            const auto* col = note ? note->find("column") : nullptr;
            if (line > 0) jump(line, col ? static_cast<int>(col->asInt()) : 1);
            w_.phrase->setSelectedEvent(event);
        }
        if (event > 0) request(strike_);
    };
    w_.keys->onPlay = [this](int key, double velocity) {
        if (publishing() || conflict_) return;
        clearWordEdit();
        w_.phrase->setSelectedEvent(0);
        strike_ = {Action::Preview, 0, key, velocity};
        if (inspecting()) {
            if (checked_) trace();
            hearChange();
        } else
            request(strike_);
    };
}

void MusicEditor::hearChange() {
    Request r{Action::Preview};
    r.followStrike = inspecting();
    request(std::move(r));
}

void MusicEditor::showCode() {
    if (!inspecting()) return;
    cancelTrace();
    inspector_.leave(*w_.code);
    // Returning from the signal path keeps the current word comparison.
    if (!noteWords()) w_.phrase->setSelectedEvent(0);
    panel_.root().focus(w_.code);
    refresh();
}

void MusicEditor::inspect(Request strike) {
    if (!inspector_.built() || !checked_ || publishing() || conflict_ || draft_.env ||
        check_.kind != "audio")
        return;
    if (strike_.event != strike.event || strike_.noteWord != strike.noteWord) clearWordEdit();
    strike_ = std::move(strike);
    inspector_.enter(*w_.code);
    panel_.root().focus(inspector_.inside().list());
    refresh();
    trace();
}

// Measuring a note does not replace or reserve an audition. A preview may
// finish before the waveforms, and a trace must not take the device from it.
void MusicEditor::cancelTrace() { trace_.release(); }

void MusicEditor::trace(bool sameStrike) {
    cancelTrace();
    if (!inspecting() || !checked_ || conflict_ || !valid()) return;
    const auto events = check_.events;
    if (!events || (strike_.key >= 0 && !voice_.empty())) {
        int key = strike_.key;
        if (key < 0 || !w_.keys->mapped(key)) key = w_.keys->selected();
        strike_ = {Action::Preview, 0, key, strike_.velocity};
    } else if (!strike_.event || strike_.event > events)
        strike_ = {Action::Preview, 1};
    w_.phrase->setSelectedEvent(strike_.event);
    refresh();
    inspector_.inside().pending(sameStrike);
    measurePath();
}

void MusicEditor::measurePath(const Value* patch) {
    auto args = arguments();
    if (!args) return;
    addStrike(*args, strike_);
    if (patch) (*args)["patch"] = *patch;
    (*args)["bins"] = 128;
    (*args)["connections"] = true;
    inspector_.inside().setWindow(*args);
    (*args)["detail"] = inspector_.inside().detail();
    (*args)["first"] = inspector_.inside().first();
    (*args)["limit"] = 64;
    if (auto started = trace_.start("music.trace", std::move(*args), {patch != nullptr});
        !started) {
        if (patch) return inspector_.inside().measured(nullptr);
        return inspector_.inside().failed(started.error().message);
    }
}

void MusicEditor::pollTrace() {
    auto finished = trace_.poll();
    if (!finished) return;
    if (!inspecting()) return;
    const auto& work = finished->snapshot;
    if (finished->job.trial) {
        // A trial that cannot be read shows the original waveforms.
        const auto* result = finished->result();
        auto read = result ? music_results::readTrace(*result)
                           : Result<music_results::Trace>(Error("gui.music", "no result"));
        return inspector_.inside().measured(read ? &*read : nullptr);
    }
    if (!work) return inspector_.inside().failed(work.error().message);
    if (const auto* error = work->find("error")) {
        // A control can shorten a note past the point under inspection.
        // Fall back to the whole note, without requesting an audition.
        if (str(*error, "code") == "music.trace" && str(*error, "path").ends_with("/seconds") &&
            inspector_.inside().resetWindow())
            return measurePath();
        inspector_.inside().failed(str(*error, "message") + "    " + str(*error, "hint"));
        return;
    }
    if (str(*work, "status") == "done") {
        const auto* result = work->find("result");
        if (!result) return inspector_.inside().failed("The measurement returned no result");
        inspector_.inside().display(*result);
        if (const auto* patch = inspector_.inside().trialPatch()) measurePath(patch);
    } else
        inspector_.inside().failed("Measurement cancelled");
}

void MusicEditor::heardStage(const Job& job, const music_results::Preview& heard,
                             const Value& result, std::string& info) {
    const auto& r = job.request;
    if (!inspecting() || !checked_ || conflict_ || !valid() || !jobs_.current(job) ||
        !inspector_.inside().comparing(r.stage) ||
        (r.levels.isArray() && !inspector_.inside().matches(r.levels)) ||
        r.event != strike_.event || r.key != strike_.key || r.noteWord != strike_.noteWord)
        return;
    // The reply was decoded through its schema, so a stage_edit has a patch.
    const auto* edit = heard.stageEdit ? result.find("stage_edit") : nullptr;
    inspector_.inside().heard(heard.stageEdit ? &*heard.stageEdit : nullptr, edit,
                              r.noteWord.has_value());
    if (!edit) return;
    info = "Trying " + r.operation + "    ·    " + info;
    // A pending zoom will pick up the latest trial when it completes.
    if (!r.levels.isArray() && !trace_.running()) measurePath(edit->find("patch"));
}

// The inspector discards its offer on every new measurement, strike or
// choice. Check the exact draft bytes again after following project edits.
void MusicEditor::useStage(Value edit) {
    follow();
    if (!inspecting() || !checked_ || jobs_.running() || conflict_ || !valid() ||
        !inspector_.inside().comparing(audition_.stage) || w_.code->adjusting() ||
        draft_.source != checkedSource_ || w_.code->text() != draft_.source)
        return;
    const auto* patch = edit.find("patch");
    if (!patch || !patch->isArray() || patch->size() != 1) return;
    const auto& token = patch->at(0);
    const auto* line = token.find("line");
    const auto* column = token.find("column");
    if (!line || !column || !line->isInt() || !column->isInt()) return;
    const auto start = sourceOffset(draft_.source, static_cast<int>(line->asInt()),
                                    static_cast<int>(column->asInt()));
    const auto before = str(token, "old"), after = str(token, "new");
    const bool drawing = audition_.operation == "harmonics";
    if (start == draft_.source.npos || draft_.source.compare(start, before.size(), before) ||
        (drawing ? !inspector_.inside().matches(audition_.levels) : after != audition_.operation))
        return;
    clearWordEdit();
    auto replay = strike_;
    if (replay.event) replay.eventLine = eventLine(replay.event);
    showCode();
    remember();
    history_.tune(replay);
    draft_.source.replace(start, before.size(), after);
    w_.code->setText(draft_.source);
    w_.code->setCaret(start);
    w_.code->setCaret(start + after.size(), true);
    changed();
    if (due_) due_ = Clock::now();
    strike_ = replay;
    if (drawing)
        status("In draft    New harmonic levels    ·    Undo to restore the written sound");
    else
        status("In draft    " + before + " → " + after);
}
}  // namespace supple::gui
