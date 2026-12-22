// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <bitset>
#include <functional>
#include <string>
#include "supple/ui/node.h"

namespace supple::gui {

// The draft's keyboard plays one dry strike at a time. It sends the same
// key and velocity as a music.preview client, without installing a plug-in.
class MusicKeyboard final : public ui::Node {
  public:
    MusicKeyboard();
    std::function<void(int, double)> onPlay;
    void setMap(const std::string& voice, std::bitset<128> keys);
    void setPlaying(int key);
    void endGesture();
    void onHover(bool hovered) override;
    bool mapped(int key) const;
    int selected() const { return selected_; }
    double touch() const { return touch_; }
    std::string valueText() const override;
    ui::Hint hintAt(ui::Point point) const override;
    void paint(ui::Canvas& canvas) override;
    bool onPointer(const ui::PointerEvent& e) override;
    bool coalescesDrag() const override { return true; }
    bool onKey(const ui::KeyEvent& e) override;
    void onFocus(bool) override { invalidate(); }
    static std::string pitchName(int key);

  private:
    int next(int from, int step) const;
    int hit(ui::Point point) const;
    ui::Rect keyRect(int key) const;
    void strike(int key, double velocity);
    void shift(int step);
    std::string voice_;
    std::bitset<128> keys_;
    int first_ = 48, selected_ = 60;
    int hover_ = -1, playing_ = -1;
    bool dragging_ = false;
    double touch_ = 1.;
    float wheel_ = 0;
};

}  // namespace supple::gui
