// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "music/music_words.h"

#include <supple/ui/popup.h>
#include <algorithm>
#include "music/music_list_widgets.h"
#include "music/music_widgets.h"

namespace supple::gui {
using namespace music_ui;

void MusicWords::buildKey(ui::Node& right) {
    auto& strip = row(right, "music.words", 24, 4);
    keyStrip_ = &strip;
    previousKey_ =
        &button(strip, "music.word.previous", "←", [this] { onStep(-1, Target::Key); }, 28);
    previousKey_->hint.name = "Try the previous word on the selected key";
    key_ = &button(strip, "music.word", "", [this] { onMenu(Target::Key); });
    key_->layout.width = SizeRule::fraction();
    nextKey_ = &button(strip, "music.word.next", "→", [this] { onStep(1, Target::Key); }, 28);
    nextKey_->hint.name = "Try the next word on the selected key";
}

void MusicWords::buildNote(ui::Node& bar) {
    auto& strip = row(bar, "music.note.words", 21, 4);
    strip.layout.width = SizeRule::fraction();
    noteStrip_ = &strip;
    previousNote_ =
        &button(strip, "music.note.previous", "←", [this] { onStep(-1, Target::Note); }, 26);
    previousNote_->hint.name = "Try the previous word on this note";
    note_ = &button(strip, "music.note.word", "", [this] { onMenu(Target::Note); });
    note_->layout.width = SizeRule::fraction();
    nextNote_ = &button(strip, "music.note.next", "→", [this] { onStep(1, Target::Note); }, 26);
    nextNote_->hint.name = "Try the next word on this note";
    use_ = &button(strip, "music.note.use", "Use here", [this] { onUse(); }, 129);
    use_->setTextColor("accent");
    done_ = &button(strip, "music.note.done", "Done", [this] { onDone(); }, 49);
    done_->quiet = true;
    done_->hint.name = "Leave the written note and return to the score";
}

void MusicWords::clear() {
    keyStrip_ = noteStrip_ = nullptr;
    previousKey_ = key_ = nextKey_ = nullptr;
    previousNote_ = note_ = nextNote_ = use_ = done_ = nullptr;
}

void MusicWords::showKey(const std::string& word, const Turns* turns, bool enabled) {
    key_->setText(turns ? "Key   ·   " + word : "Word   ·   Plain key");
    key_->hint.name = turns ? word + (turns->size() ? turnText(*turns) : "    Plain key")
                            : "Choose a word for the keyboard";
    key_->hint.action = "Hear the selected key. The written phrase stays as it is.";
    for (auto* b : {previousKey_, key_, nextKey_}) enable(*b, enabled);
}

void MusicWords::showNote(const Note& n) {
    note_->setText(n.pitch + "    ·    " + (n.word.empty() ? "Plain" : n.word));
    note_->hint.name = n.instrument + "    " + n.pitch + "    " +
                       (n.turns ? n.word + turnText(*n.turns) : "Without a word");
    note_->hint.action =
        "Try a word at the same length and touch. Click the note to hear it as written.";
    for (auto* b : {previousNote_, note_, nextNote_}) enable(*b, n.enabled);
    use_->setText(n.trying            ? "Trying…"
                  : n.count > 1       ? "Use on " + std::to_string(n.count) + " notes"
                  : !n.reason.empty() ? "Audition only"
                                      : "Use here");
    use_->hint.name =
        n.trying  ? "Checking the word on this note."
        : n.count ? "Change the ringed notes in the draft. Undo restores the original spelling."
        : !n.reason.empty() ? n.reason
                            : "Try a different word first.";
    enable(*use_, n.use);
    enable(*done_, n.done);
}

void MusicWords::setKeyVisible(bool visible) { show(*keyStrip_, visible); }
void MusicWords::setNoteVisible(bool visible) { show(*noteStrip_, visible); }
bool MusicWords::keyReady() const { return key_->enabled && keyStrip_->visible; }
bool MusicWords::noteReady() const { return noteStrip_->visible && note_->enabled; }
ui::Node& MusicWords::anchor(Target target) const {
    return target == Target::Note ? *note_ : *key_;
}
bool MusicWords::steppingKey(const ui::Node* hover) const {
    return hover && (hover == previousKey_ || hover == nextKey_);
}
bool MusicWords::steppingNote(const ui::Node* hover, bool trial) const {
    return hover && (hover == previousNote_ || hover == nextNote_ || (hover == note_ && trial));
}

std::string MusicWords::step(const Table& list, const std::string& current, int amount) {
    std::vector<std::string> choices{""};
    for (const auto& [name, turns] : list) choices.push_back(name);
    const auto here = std::find(choices.begin(), choices.end(), current);
    const auto pos = static_cast<int>(here - choices.begin());
    const auto count = static_cast<int>(choices.size());
    return choices[static_cast<std::size_t>((pos + amount + count) % count)];
}

std::vector<ui::MenuItem> MusicWords::menu(const Table& list, Target target,
                                           const std::string& written, const std::string& current,
                                           const std::function<void(std::string)>& choose) {
    const bool note = target == Target::Note;
    std::vector<ui::MenuItem> items;
    const auto option = [&](std::string name, const Turns* turns) {
        auto& item = items.emplace_back();
        item.label = name.empty() ? (note ? "Without a word" : "Plain key") : name;
        if (turns) item.shortcut = turns->size() ? turnText(*turns, 50) : "Plain key";
        if (note && name == written) item.shortcut = "As written    " + item.shortcut;
        item.checked = current == name;
        item.run = [choose, name] { choose(name); };
    };
    option("", nullptr);
    for (const auto& [name, turns] : list) option(name, &turns);
    return items;
}
}  // namespace supple::gui
