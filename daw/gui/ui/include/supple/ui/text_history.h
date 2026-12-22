// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The undo of a text being edited (TextField, TextArea): the text, caret and
// selection before each step. Typing without a pause of a second is one step.
#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace supple::ui {

class TextHistory {
  public:
    struct State {
        std::string text;
        std::size_t caret = 0, anchor = 0;
    };

    // Whether the edit about to be made belongs to the step already open.
    bool joins(bool typing);
    // Opens a step for an edit that does not join. Without `before` the step
    // is not kept here: its owner has an undo history of its own.
    void begin(bool typing, std::optional<State> before);
    void endStep() { typing_ = false; }  // the next edit opens a step
    void clear();
    // The state to go to, `now` kept for the way back; nullopt at the end.
    std::optional<State> undo(State now) { return step(undo_, redo_, std::move(now)); }
    std::optional<State> redo(State now) { return step(redo_, undo_, std::move(now)); }

  private:
    std::optional<State> step(std::vector<State>& from, std::vector<State>& to, State now);

    std::vector<State> undo_, redo_;
    std::chrono::steady_clock::time_point lastTyping_{};
    bool typing_ = false;
};

}  // namespace supple::ui
