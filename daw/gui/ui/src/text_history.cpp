// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/ui/text_history.h"

namespace supple::ui {
namespace {

constexpr auto kPause = std::chrono::seconds(1);
constexpr std::size_t kSteps = 200;

}  // namespace

bool TextHistory::joins(bool typing) {
    const auto now = std::chrono::steady_clock::now();
    if (!typing || !typing_ || now - lastTyping_ >= kPause) return false;
    lastTyping_ = now;
    return true;
}

void TextHistory::begin(bool typing, std::optional<State> before) {
    if (before) {
        undo_.push_back(std::move(*before));
        if (undo_.size() > kSteps) undo_.erase(undo_.begin());
    }
    redo_.clear();
    typing_ = typing;
    lastTyping_ = std::chrono::steady_clock::now();
}

void TextHistory::clear() {
    undo_.clear();
    redo_.clear();
    typing_ = false;
}

std::optional<TextHistory::State> TextHistory::step(std::vector<State>& from,
                                                    std::vector<State>& to, State now) {
    if (from.empty()) return std::nullopt;
    to.push_back(std::move(now));
    State next = std::move(from.back());
    from.pop_back();
    typing_ = false;
    return next;
}

}  // namespace supple::ui
