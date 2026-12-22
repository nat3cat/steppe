// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <functional>

namespace supple::ui {
class Button;
class Node;
}  // namespace supple::ui

namespace supple::gui {
class MusicInside;

// Where the draft page shows MusicInside: in the code's place, with the
// button that switches between them. Measuring and auditions stay with
// the editor, which wires MusicInside's own callbacks.
class MusicInspector {
  public:
    MusicInspector() = default;
    MusicInspector(const MusicInspector&) = delete;
    MusicInspector& operator=(const MusicInspector&) = delete;

    std::function<void()> onToggle;

    // MusicInside starts hidden, directly after the code it replaces.
    void build(ui::Node& left);
    void buildButton(ui::Node& stats);
    // The panel closed and its widget tree is gone.
    void clear();
    bool built() const { return inside_ != nullptr; }
    bool open() const;
    MusicInside& inside() const { return *inside_; }
    // Keep the current stage when already open.
    void enter(ui::Node& code);
    void leave(ui::Node& code);
    void showButton(bool visible, bool enabled, bool keyOnly);

  private:
    MusicInside* inside_ = nullptr;
    ui::Button* button_ = nullptr;
};
}  // namespace supple::gui
