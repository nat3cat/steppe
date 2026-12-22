// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the controls share about a press: a button's, which acts when it is let
// go over the control, and a value control's drag.
#pragma once

#include "supple/ui/node.h"
#include "supple/ui/root.h"

namespace supple::ui {

class Press {
  public:
    bool held() const { return held_; }
    // Takes the left button's press and release, and a cancel, and repaints
    // `node`. A release inside runs `act`, which may remove the node: nothing
    // of the control is touched after it.
    template <typename Act>
    bool handle(Node& node, const PointerEvent& e, Act&& act) {
        using T = PointerEvent::Type;
        if (e.type != T::Down && e.type != T::Up && e.type != T::Cancel) return false;
        if (e.type != T::Cancel && e.button != 1) return false;
        const bool fire = e.type == T::Up && held_ && node.bounds().contains(e.pos);
        held_ = e.type == T::Down;
        node.invalidate();
        if (fire) act();
        return true;
    }

  private:
    bool held_ = false;
};

// A drag relative to its press, so a press never jumps the value, ten times
// finer with Shift. It moves a control's value or, from its modulation bar,
// the depth.
class RangeDrag {
  public:
    enum class What { None, Value, Depth };
    void begin(Node& control, What what, Point at, double held) {
        what_ = what;
        press_ = at;
        held_ = held;
        if (Root* r = control.root()) r->capture(&control);
    }
    bool value() const { return what_ == What::Value; }
    bool depth() const { return what_ == What::Depth; }
    Point press() const { return press_; }
    double held() const { return held_; }  // at the press
    // What was held moved by `travel`, a share of the control's own travel,
    // where the whole travel is worth `range`.
    double moved(double travel, unsigned mods, double range = 1) const {
        return held_ + travel * range * ((mods & kShift) ? 0.1 : 1.0);
    }
    void end(Node& control) {
        what_ = What::None;
        if (Root* r = control.root()) r->capture(nullptr);
    }
    void drop() { what_ = What::None; }  // given up: nobody hears of it

  private:
    What what_ = What::None;
    Point press_{};
    double held_ = 0;
};

}  // namespace supple::ui
