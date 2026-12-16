// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "music_editor.h"

#include <supple/ui/popup.h>
#include <supple/ui/text_area.h>
#include <algorithm>
#include "music_keyboard.h"
#include "music_phrase.h"
#include "music_widgets.h"

namespace supple::gui {
using namespace music_ui;

const Value* MusicEditor::words() const {
    const auto* definitions = result_.find("instrument_words");
    return definitions && !voice_.empty() ? definitions->find(voice_) : nullptr;
}

const Value* MusicEditor::writtenNote(int event) const {
    const auto* notes = result_.find("outline");
    return event > 0 && notes && static_cast<std::size_t>(event) <= notes->size()
               ? &notes->at(static_cast<std::size_t>(event - 1))
               : nullptr;
}

const Value* MusicEditor::noteWords() const {
    const auto* note = writtenNote(strike_.event);
    const auto* definitions = result_.find("instrument_words");
    return note && definitions ? definitions->find(str(*note, "instrument")) : nullptr;
}

void MusicEditor::wordWidgets(ui::Node& right) {
    auto& strip = row(right, "music.words", 24, 4);
    w_.words = &strip;
    w_.previousWord =
        &button(strip, "music.word.previous", "←", [this] { stepWord(-1, WordTarget::Key); }, 28);
    w_.previousWord->hint.name = "Try the previous word on the selected key";
    w_.word = &button(strip, "music.word", "", [this] { wordMenu(WordTarget::Key); });
    w_.word->layout.width = SizeRule::fraction();
    w_.nextWord =
        &button(strip, "music.word.next", "→", [this] { stepWord(1, WordTarget::Key); }, 28);
    w_.nextWord->hint.name = "Try the next word on the selected key";
}

void MusicEditor::wordDisplay(bool enabled) {
    const auto* turns = words()->find(word_);
    w_.word->setText(turns ? "Key   ·   " + word_ : "Word   ·   Plain key");
    w_.word->hint.name = turns ? word_ + (turns->size() ? turnText(*turns) : "    Plain key")
                               : "Choose a word for the keyboard";
    w_.word->hint.action = "Hear the selected key. The written phrase stays as it is.";
    for (auto* button : {w_.previousWord, w_.word, w_.nextWord}) enable(*button, enabled);
}

void MusicEditor::noteWordWidgets(ui::Node& bar) {
    auto& strip = row(bar, "music.note.words", 21, 4);
    strip.layout.width = SizeRule::fraction();
    w_.noteWords = &strip;
    w_.previousNoteWord =
        &button(strip, "music.note.previous", "←", [this] { stepWord(-1, WordTarget::Note); }, 26);
    w_.previousNoteWord->hint.name = "Try the previous word on this note";
    w_.noteWord = &button(strip, "music.note.word", "", [this] { wordMenu(WordTarget::Note); });
    w_.noteWord->layout.width = SizeRule::fraction();
    w_.nextNoteWord =
        &button(strip, "music.note.next", "→", [this] { stepWord(1, WordTarget::Note); }, 26);
    w_.nextNoteWord->hint.name = "Try the next word on this note";
    w_.useWord = &button(strip, "music.note.use", "Use here", [this] { useWord(); }, 129);
    w_.useWord->setTextColor("accent");
    w_.doneWord = &button(
        strip, "music.note.done", "Done",
        [this] {
            stop();
            clearWordEdit();
            strike_ = {Action::Preview};
            showCode();
            w_.phrase->setSelectedEvent(0);
            panel_.root().focus(w_.code);
            status({});
        },
        49);
    w_.doneWord->quiet = true;
    w_.doneWord->hint.name = "Leave the written note and return to the score";
}

std::string MusicEditor::selectedWord() const {
    // Rapid arrow presses walk from the pending choice. The comparison,
    // inspector and spelling stay on the last successfully heard word.
    const auto& trial = job_ && job_->request.compareWord && job_->request.event == strike_.event
                            ? job_->request
                            : strike_;
    return trial.noteWord.value_or(str(*writtenNote(strike_.event), "word"));
}

void MusicEditor::noteWordDisplay(bool enabled) {
    const auto& note = *writtenNote(strike_.event);
    const auto name = selectedWord();
    const auto* turns = noteWords()->find(name);
    auto pitch = MusicKeyboard::pitchName(static_cast<int>(note.find("pitch")->asInt()));
    w_.noteWord->setText(pitch + "    ·    " + (name.empty() ? "Plain" : name));
    w_.noteWord->hint.name = str(note, "instrument") + "    " + pitch + "    " +
                             (turns ? name + turnText(*turns) : "Without a word");
    w_.noteWord->hint.action =
        "Try a word at the same length and touch. Click the note to hear it as written.";
    for (auto* btn : {w_.previousNoteWord, w_.noteWord, w_.nextNoteWord}) enable(*btn, enabled);
    const auto count = wordEdit_ ? wordEdit_->count : 0;
    const bool trying = job_ && job_->request.compareWord;
    w_.useWord->setText(trying                     ? "Trying…"
                        : count > 1                ? "Use on " + std::to_string(count) + " notes"
                        : !wordEditReason_.empty() ? "Audition only"
                                                   : "Use here");
    w_.useWord->hint.name =
        trying  ? "Checking the word on this note."
        : count ? "Change the ringed notes in the draft. Undo restores the original spelling."
        : !wordEditReason_.empty() ? wordEditReason_
                                   : "Try a different word first.";
    enable(*w_.useWord, enabled && wordEdit_ && !job_);
    enable(*w_.doneWord, !publishing());
    w_.phrase->setSelectedEvent(strike_.event);
}

void MusicEditor::chooseWord(std::string name, WordTarget target) {
    const bool note = target == WordTarget::Note;
    follow();
    const auto* list = note ? noteWords() : words();
    if (!list || conflict_ || publishing() || (!name.empty() && !list->find(name))) return;
    if (note) {
        if (!checked_ || !w_.noteWords->visible || !w_.noteWord->enabled) return;
        Request trial{Action::Preview, strike_.event};
        trial.compareWord = true;
        if (name != str(*writtenNote(strike_.event), "word")) trial.noteWord = std::move(name);
        request(std::move(trial));
        return;
    }
    if (!w_.word->enabled || !w_.words->visible) return;
    word_ = std::move(name);
    wordDisplay(true);
    w_.keys->onPlay(w_.keys->selected(), w_.keys->touch());
}

void MusicEditor::stepWord(int amount, WordTarget target) {
    const bool note = target == WordTarget::Note;
    const auto* list = note ? noteWords() : words();
    if (!list) return;
    const auto current = note ? selectedWord() : word_;
    std::vector<std::string> choices{""};
    for (const auto& [name, turns] : list->asObject()) choices.push_back(name);
    const auto here = std::find(choices.begin(), choices.end(), current);
    const auto pos = static_cast<int>(here - choices.begin());
    const auto count = static_cast<int>(choices.size());
    chooseWord(choices[(pos + amount + count) % count], target);
}

void MusicEditor::wordMenu(WordTarget target) {
    const bool note = target == WordTarget::Note;
    const auto* list = note ? noteWords() : words();
    if (!list) return;
    const auto written = note ? str(*writtenNote(strike_.event), "word") : std::string{};
    const auto current = note ? selectedWord() : word_;
    std::vector<ui::MenuItem> items;
    const auto option = [&](std::string name, const Value* turns) {
        auto& item = items.emplace_back();
        item.label = name.empty() ? (note ? "Without a word" : "Plain key") : name;
        if (turns) item.shortcut = turns->size() ? turnText(*turns, 50) : "Plain key";
        if (note && name == written) item.shortcut = "As written    " + item.shortcut;
        item.checked = current == name;
        item.run = [this, name, target, event = strike_.event, voice = voice_, revision = revision_,
                    check = checkRevision_] {
            if (voice == voice_ && event == strike_.event && revision == revision_ &&
                check == checkRevision_)
                chooseWord(name, target);
        };
    };
    option("", nullptr);
    for (const auto& [name, turns] : list->asObject()) option(name, &turns);
    popup(note ? *w_.noteWord : *w_.word, std::move(items));
}

void MusicEditor::clearWordEdit() {
    strike_.noteWord.reset();
    wordEdit_.reset();
    wordEditReason_.clear();
    if (w_.phrase) w_.phrase->setWordEvents({});
}

void MusicEditor::heardWord(const Job& job, const Value& edit, std::string& info) {
    if (!checked_ || job.revision != revision_ || job.request.event != strike_.event ||
        !strike_.noteWord || job.request.noteWord != strike_.noteWord || !noteWords())
        return;
    if (const auto* reason = edit.find("reason")) {
        info = "Audition only    " + reason->asString() + "    " + info;
        wordEditReason_ = "Audition only    ·    " + reason->asString();
        w_.phrase->setWordEvents({}, wordEditReason_);
        return;
    }
    const auto& token = edit.find("patch")->at(0);
    const auto start = sourceOffset(draft_.source, static_cast<int>(token.find("line")->asInt()),
                                    static_cast<int>(token.find("column")->asInt()));
    const auto before = str(token, "old");
    if (start == draft_.source.npos || draft_.source.compare(start, before.size(), before)) return;
    std::vector<int> events;
    for (const auto& number : edit.find("events")->asArray())
        events.push_back(static_cast<int>(number.asInt()));
    wordEdit_ = WordEdit{checkRevision_,    strike_.event, *strike_.noteWord, before,
                         str(token, "new"), start,         events.size()};
    const auto original = str(*writtenNote(strike_.event), "word");
    const auto beforeName = original.empty() ? "plain" : "(" + original + ")";
    const auto afterName = strike_.noteWord->empty() ? "plain" : "(" + *strike_.noteWord + ")";
    w_.phrase->setWordEvents(std::move(events),
                             "Written " + beforeName + "    ·    Trying " + afterName);
}

void MusicEditor::useWord() {
    follow();
    if (!wordEdit_ || !checked_ || publishing() || job_ || conflict_ ||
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
    undo_.back().tune = replay;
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
