// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_editor.h"

#include <supple/ui/popup.h>
#include <supple/ui/text_area.h>
#include "music/music_keyboard.h"
#include "music/music_phrase.h"
#include "music/music_widgets.h"

namespace supple::gui {
using namespace music_ui;
namespace {
const MusicWords::Turns* definition(const MusicWords::Table& words, const std::string& name) {
    const auto it = words.find(name);
    return it == words.end() ? nullptr : &it->second;
}
}  // namespace

const MusicWords::Table* MusicEditor::wordsOf(const std::string& voice) const {
    if (!check_.instrumentWords) return nullptr;
    const auto it = check_.instrumentWords->find(voice);
    return it == check_.instrumentWords->end() ? nullptr : &it->second;
}

const MusicWords::Table* MusicEditor::words() const {
    return voice_.empty() ? nullptr : wordsOf(voice_);
}

const music_results::Event* MusicEditor::writtenNote(int event) const {
    const auto& notes = check_.outline;
    return event > 0 && notes && static_cast<std::size_t>(event) <= notes->size()
               ? &(*notes)[static_cast<std::size_t>(event - 1)]
               : nullptr;
}

const MusicWords::Table* MusicEditor::noteWords() const {
    const auto* note = writtenNote(strike_.event);
    return note ? wordsOf(note->instrument) : nullptr;
}

std::string MusicEditor::writtenWord() const {
    return writtenNote(strike_.event)->word.value_or("");
}

void MusicEditor::wordWidgets(ui::Node& right) {
    words_.onStep = [this](int amount, WordTarget target) { stepWord(amount, target); };
    words_.onMenu = [this](WordTarget target) { wordMenu(target); };
    words_.buildKey(right);
}

void MusicEditor::wordDisplay(bool enabled) {
    words_.showKey(word_, definition(*words(), word_), enabled);
}

void MusicEditor::noteWordWidgets(ui::Node& bar) {
    words_.onUse = [this] { useWord(); };
    words_.onDone = [this] {
        stop();
        clearWordEdit();
        strike_ = {Action::Preview};
        showCode();
        w_.phrase->setSelectedEvent(0);
        panel_.root().focus(w_.code);
        status({});
    };
    words_.buildNote(bar);
}

std::string MusicEditor::selectedWord() const {
    // Rapid arrow presses walk from the pending choice. The comparison,
    // inspector and spelling stay on the last successfully heard word.
    const auto* job = jobs_.active();
    const auto& trial = job && job->request.compareWord && job->request.event == strike_.event
                            ? job->request
                            : strike_;
    return trial.noteWord.value_or(writtenWord());
}

void MusicEditor::noteWordDisplay(bool enabled) {
    const auto& note = *writtenNote(strike_.event);
    MusicWords::Note view;
    view.word = selectedWord();
    view.turns = definition(*noteWords(), view.word);
    view.pitch = MusicKeyboard::pitchName(note.pitch);
    view.instrument = note.instrument;
    view.enabled = enabled;
    view.count = wordEdit_ ? wordEdit_->count : 0;
    const auto* job = jobs_.active();
    view.trying = job && job->request.compareWord;
    view.reason = wordEditReason_;
    view.use = enabled && wordEdit_ && !jobs_.running();
    view.done = !publishing();
    words_.showNote(view);
    w_.phrase->setSelectedEvent(strike_.event);
}

void MusicEditor::chooseWord(std::string name, WordTarget target) {
    const bool note = target == WordTarget::Note;
    follow();
    const auto* list = note ? noteWords() : words();
    if (!list || conflict_ || publishing() || (!name.empty() && !list->contains(name))) return;
    if (note) {
        if (!checked_ || !words_.noteReady()) return;
        Request trial{Action::Preview, strike_.event};
        trial.compareWord = true;
        if (name != writtenWord()) trial.noteWord = std::move(name);
        request(std::move(trial));
        return;
    }
    if (!words_.keyReady()) return;
    word_ = std::move(name);
    wordDisplay(true);
    w_.keys->onPlay(w_.keys->selected(), w_.keys->touch());
}

void MusicEditor::stepWord(int amount, WordTarget target) {
    const bool note = target == WordTarget::Note;
    const auto* list = note ? noteWords() : words();
    if (!list) return;
    chooseWord(MusicWords::step(*list, note ? selectedWord() : word_, amount), target);
}

void MusicEditor::wordMenu(WordTarget target) {
    const bool note = target == WordTarget::Note;
    const auto* list = note ? noteWords() : words();
    if (!list) return;
    const auto written = note ? writtenWord() : std::string{};
    const auto current = note ? selectedWord() : word_;
    popup(words_.anchor(target),
          MusicWords::menu(*list, target, written, current,
                           [this, target, event = strike_.event, voice = voice_,
                            revision = revision_, check = checkRevision_](std::string name) {
                               if (voice == voice_ && event == strike_.event &&
                                   revision == revision_ && check == checkRevision_)
                                   chooseWord(std::move(name), target);
                           }));
}

void MusicEditor::clearWordEdit() {
    strike_.noteWord.reset();
    wordEdit_.reset();
    wordEditReason_.clear();
    if (w_.phrase) w_.phrase->setWordEvents({});
}

void MusicEditor::heardWord(const Job& job, const music_results::WordEdit& edit,
                            std::string& info) {
    if (!checked_ || !jobs_.current(job) || job.request.event != strike_.event ||
        !strike_.noteWord || job.request.noteWord != strike_.noteWord || !noteWords())
        return;
    if (edit.reason) {
        info = "Audition only    " + *edit.reason + "    " + info;
        wordEditReason_ = "Audition only    ·    " + *edit.reason;
        w_.phrase->setWordEvents({}, wordEditReason_);
        return;
    }
    // One replacement with the strikes it changes, or nothing to offer.
    if (!edit.patch || edit.patch->size() != 1 || !edit.events) return;
    const auto& token = edit.patch->front();
    const auto start = sourceOffset(draft_.source, token.line, token.column);
    const auto& before = token.before;
    if (start == draft_.source.npos || draft_.source.compare(start, before.size(), before)) return;
    std::vector<int> events = *edit.events;
    wordEdit_ = WordEdit{checkRevision_, strike_.event, *strike_.noteWord, before,
                         token.after,    start,         events.size()};
    const auto original = writtenWord();
    const auto beforeName = original.empty() ? "plain" : "(" + original + ")";
    const auto afterName = strike_.noteWord->empty() ? "plain" : "(" + *strike_.noteWord + ")";
    w_.phrase->setWordEvents(std::move(events),
                             "Written " + beforeName + "    ·    Trying " + afterName);
}

void MusicEditor::useWord() {
    follow();
    if (!wordEdit_ || !checked_ || publishing() || jobs_.running() || conflict_ ||
        wordEdit_->check != checkRevision_ || wordEdit_->event != strike_.event ||
        strike_.noteWord != wordEdit_->word || w_.code->adjusting() ||
        checkedSource_ != draft_.source || w_.code->text() != draft_.source ||
        draft_.source.compare(wordEdit_->start, wordEdit_->before.size(), wordEdit_->before))
        return;
    const auto edit = std::move(*wordEdit_);
    clearWordEdit();
    showCode();
    remember();
    Request replay{Action::Preview, edit.event};
    replay.eventLine = eventLine(edit.event);
    history_.tune(replay);
    draft_.source.replace(edit.start, edit.before.size(), edit.after);
    panel_.root().focus(w_.code);
    w_.code->setText(draft_.source);
    const auto end = edit.start + edit.after.size();
    w_.code->setCaret(edit.word.empty() ? end : end - edit.word.size() - 2);
    if (!edit.word.empty()) w_.code->setCaret(end, true);
    changed();
    if (due_) due_ = Clock::now();
    strike_ = replay;
    status(std::string(edit.count > 1 ? "Changed " + std::to_string(edit.count) + " notes"
                                      : "Changed one note") +
           " in the draft    ·    Ctrl+Z to undo");
}
}  // namespace supple::gui
