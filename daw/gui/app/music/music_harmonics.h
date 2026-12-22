// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include "music/music_signals.h"

namespace supple::gui::music_ui {

// A local proposal for one oscillator. The editor always sends levels
// relative to the written strike, never the result of the previous trial.
class HarmonicDrawing final : public ui::Node {
  public:
    HarmonicDrawing();
    std::function<void()> onStart, onFinish;
    void begin(const Stage& stage);
    void reset();
    bool writable() const { return writable_; }
    bool drawing() const { return !backup_.empty(); }
    bool changed() const { return original_ != levels_; }
    Value changes() const;
    std::string advice() const;

    std::string valueText() const override;
    void paint(ui::Canvas&) override;
    bool onPointer(const ui::PointerEvent&) override;
    bool onKey(const ui::KeyEvent&) override;
    void onHover(bool) override;
    ui::Cursor cursorAt(ui::Point) const override;

  private:
    std::vector<double> original_, levels_, backup_;
    int index_ = 0, hover_ = -1;
    bool writable_ = false;
    double ceiling_ = 1;
    ui::Rect plot() const;
    int which(float x) const;
    double writtenLevel(int index, double level) const;
    void set(double level);
    void draw(ui::Point point, bool sweep);
    void finish(bool cancel);
};
}  // namespace supple::gui::music_ui
