// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "music_editor.h"

#include <supple/ui/popup.h>
#include <algorithm>
#include "music_keyboard.h"
#include "music_widgets.h"

namespace supple::gui {
using namespace music_ui;

const Value* MusicEditor::words() const {
    const auto* definitions = result_.find("instrument_words");
    return definitions && !voice_.empty() ? definitions->find(voice_) : nullptr;
}

void MusicEditor::wordWidgets(ui::Node& right) {
    auto& strip = row(right, "music.words", 24, 4);
    w_.words = &strip;
    w_.previousWord = &button(strip, "music.word.previous", "←", [this] { stepWord(-1); }, 28);
    w_.previousWord->hint.name = "Try the previous word on the selected key";
    w_.word = &button(strip, "music.word", "", [this] { wordMenu(); });
    w_.word->layout.width = SizeRule::fraction();
    w_.nextWord = &button(strip, "music.word.next", "→", [this] { stepWord(1); }, 28);
    w_.nextWord->hint.name = "Try the next word on the selected key";
}

void MusicEditor::wordDisplay(bool enabled) {
    const auto* turns = words()->find(word_);
    w_.word->setText(turns ? "Word   ·   " + word_ : "Word   ·   Plain key");
    w_.word->hint.name = turns ? word_ + (turns->size() ? turnText(*turns) : "    Plain key")
                               : "Choose a word for the keyboard";
    w_.word->hint.action = "Hear the selected key. The written phrase stays as it is.";
    for (auto* button : {w_.previousWord, w_.word, w_.nextWord}) enable(*button, enabled);
}

void MusicEditor::chooseWord(std::string name) {
    const auto* list = words();
    if (!list || !w_.word->enabled || !w_.words->visible || (!name.empty() && !list->find(name)))
        return;
    word_ = std::move(name);
    wordDisplay(true);
    const auto key = w_.keys->selected();
    w_.keys->onPlay(key, strike_.key == key ? strike_.velocity : 1.);
}

void MusicEditor::stepWord(int amount) {
    const auto* list = words();
    if (!list) return;
    std::vector<std::string> choices{""};
    for (const auto& [name, turns] : list->asObject()) choices.push_back(name);
    const auto here = std::find(choices.begin(), choices.end(), word_);
    const auto pos = static_cast<int>(here - choices.begin());
    const auto count = static_cast<int>(choices.size());
    chooseWord(choices[(pos + amount + count) % count]);
}

void MusicEditor::wordMenu() {
    const auto* list = words();
    if (!list) return;
    std::vector<ui::MenuItem> items;
    const auto option = [&](std::string name, const Value* turns) {
        auto& item = items.emplace_back();
        item.label = name.empty() ? "Plain key" : name;
        if (turns) item.shortcut = turns->size() ? turnText(*turns, 50) : "Plain key";
        item.checked = word_ == name;
        item.run = [this, name, voice = voice_, revision = revision_, check = checkRevision_] {
            if (voice == voice_ && revision == revision_ && check == checkRevision_)
                chooseWord(name);
        };
    };
    option("", nullptr);
    for (const auto& [name, turns] : list->asObject()) option(name, &turns);
    popup(*w_.word, std::move(items));
}

}  // namespace supple::gui
