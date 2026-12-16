// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <functional>
#include "supple/json/value.h"
#include "supple/ui/widgets.h"

namespace supple::gui {

// An inspector for one performance. It reads music.trace, has no graph or
// audio engine of its own and asks the music editor for every audition.
class MusicInside final : public ui::Node {
  public:
    MusicInside();
    enum class Listen { Dry, Tap, Without };
    std::function<void(int line)> onSource;
    std::function<void(Listen how, std::string address)> onListen;
    std::function<void()> onPage;
    bool onKey(const ui::KeyEvent& e) override;
    ui::Node* list() const;
    bool detail() const;
    int first() const;
    void reset();
    void pending();
    void failed(std::string message);
    void display(const json::Value& path);
    void playhead(double fraction);

  private:
    struct Stages;
    Stages* stages_;
    ui::Label *title_, *count_, *info_;
    ui::Button *details_, *back_, *next_, *dry_, *tap_, *without_, *second_, *line_;
    void update();
    void move(int page);
    void play(Listen how, int slot = 0);
    void jump();
};
}  // namespace supple::gui
