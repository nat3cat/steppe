// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "supple/engine/music_results.h"

namespace supple::ui {
class Button;
class Node;
struct MenuItem;
}  // namespace supple::ui

namespace supple::gui {
namespace music_results = engine::music_results;

// The word pickers: one for the keyboard's test key and one for a written
// note. Each owns its strip of buttons. A choice, step or menu goes back
// through the callbacks; the editor decides whether it is still current.
class MusicWords {
  public:
    enum class Target { Key, Note };
    using Turns = music_results::Turns;
    using Table = std::map<std::string, Turns>;  // one voice's words
    MusicWords() = default;
    MusicWords(const MusicWords&) = delete;
    MusicWords& operator=(const MusicWords&) = delete;

    std::function<void(int amount, Target)> onStep;
    std::function<void(Target)> onMenu;
    std::function<void()> onUse, onDone;

    void buildKey(ui::Node& right);
    void buildNote(ui::Node& bar);
    // The panel closed and its widget tree is gone.
    void clear();

    // turns is the definition of word in the voice's table, or null for a plain key.
    void showKey(const std::string& word, const Turns* turns, bool enabled);
    struct Note {
        std::string pitch, instrument, word;
        const Turns* turns = nullptr;  // the selected word's definition
        bool enabled = false;
        bool trying = false;    // a comparison of this note is being checked
        std::size_t count = 0;  // strikes the offered spelling would change
        std::string reason;     // why the trial can only be heard
        bool use = false, done = false;
    };
    void showNote(const Note& note);
    void setKeyVisible(bool visible);
    void setNoteVisible(bool visible);
    bool keyReady() const;
    bool noteReady() const;
    ui::Node& anchor(Target target) const;
    // A pointer over a stepping control keeps the just-heard trial in the status line.
    bool steppingKey(const ui::Node* hover) const;
    bool steppingNote(const ui::Node* hover, bool trial) const;

    // Choices run plain first, then the table in its own order.
    static std::string step(const Table& list, const std::string& current, int amount);
    static std::vector<ui::MenuItem> menu(const Table& list, Target target,
                                          const std::string& written, const std::string& current,
                                          const std::function<void(std::string)>& choose);

  private:
    ui::Node *keyStrip_ = nullptr, *noteStrip_ = nullptr;
    ui::Button *previousKey_ = nullptr, *key_ = nullptr, *nextKey_ = nullptr;
    ui::Button *previousNote_ = nullptr, *note_ = nullptr, *nextNote_ = nullptr;
    ui::Button *use_ = nullptr, *done_ = nullptr;
};
}  // namespace supple::gui
