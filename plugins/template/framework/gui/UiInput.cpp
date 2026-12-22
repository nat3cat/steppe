// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Ui: gestures, and what a press, drag, wheel turn or key does to a control.

#include "gui/Ui.h"

#include <algorithm>
#include <cmath>

namespace supple::gui {
namespace {

constexpr double kKnobTravelPixels = 220.0;  // a full sweep of a knob's range
constexpr double kFine = 0.2;                // Shift: five times finer
constexpr double kWheelStep = 0.02;
constexpr double kKeyStep = 0.01;
constexpr double kPageStep = 0.1;
constexpr float kPadInset = 8.0f;            // an XY pad's point stays this far inside its edge

// The envelope slot each handle moves sideways; the corner moves the
// sustain up and down as well.
constexpr int kHandleTime[] = {0, 1, 3};
constexpr int kSustain = 2;

}  // namespace

void Ui::beginGesture(int c0, int s0, int c1, int s1, bool timed) {
    Gesture& g = gesture_;
    const bool same = !g.drawing && g.entries.size() == 2 && g.entries[0].control == c0 &&
                      g.entries[0].slot == s0 && g.entries[1].control == c1 && g.entries[1].slot == s1;
    if (!same) {
        endGesture();
        g.entries = {{c0, s0, false}, {c1, s1, false}};
    }
    g.timed = timed;
    g.idle = 0.0;
}

void Ui::endGesture() {
    const bool active = gesture_.active();
    for (const Gesture::Entry& e : gesture_.entries)
        if (e.open) host_.endEdit(paramOf(e.control, e.slot));
    gesture_ = Gesture{};
    if (!active) return;
    wheelAccumulator_ = 0.0;
    wheelControl_ = -1;
    dirty_ = true;
}

// One of the open gesture's parameters to `host`: its begin goes with its
// first change, once for a parameter two entries share.
void Ui::send(int entry, double host) {
    Gesture::Entry& e = gesture_.entries[static_cast<size_t>(entry)];
    const ParamDef* p = def(e.control, e.slot);
    if (!p || p->isOutput()) return;
    const double v = sanitizeHost(*p, host);
    if (v == currentValue(e.control, e.slot)) return;
    const uint32_t id = paramOf(e.control, e.slot);
    const auto begun = [&](const Gesture::Entry& o) { return o.open && paramOf(o.control, o.slot) == id; };
    if (std::none_of(gesture_.entries.begin(), gesture_.entries.end(), begun)) {
        e.open = true;
        host_.beginEdit(id);
    }
    host_.setValue(id, v);
    dirty_ = true;
}

void Ui::edit(int i, int slot, double host, bool timed) {
    const ParamDef* p = def(i, slot);
    if (!p || sanitizeHost(*p, host) == currentValue(i, slot)) return;
    beginGesture(i, slot, -1, 0, timed);
    send(0, host);
}

void Ui::oneShot(int i, int slot, double host) {
    endGesture();
    const ParamDef* p = def(i, slot);
    if (!p || p->isOutput()) return;
    const double v = sanitizeHost(*p, host);
    if (v == currentValue(i, slot)) return;
    const uint32_t id = paramOf(i, slot);
    host_.beginEdit(id);
    host_.setValue(id, v);
    host_.endEdit(id);
    dirty_ = true;
}

void Ui::resetSlot(int i, int slot) {
    if (const ParamDef* p = def(i, slot)) oneShot(i, slot, hostDefault(*p));
}

void Ui::resetAll(int i) {
    for (int k = 0; k < Control::kSlots; ++k) resetSlot(i, k);
}

// A switch's or a choice's next value, the first after the last.
void Ui::cycle(int i) {
    const ParamDef& p = *def(i);
    const double next = currentValue(i) + 1.0;
    oneShot(i, next > p.hostMax() ? p.hostMin() : next);
}

// The drawing's gesture, held (a press's) or timed (a wheel burst's), with
// this parameter in it.
void Ui::drawingEdit(int i, double host, bool timed) {
    const ParamDef* p = def(i);
    if (!p || (!timed && drag_.control >= 0) || sanitizeHost(*p, host) == currentValue(i)) return;
    Gesture& g = gesture_;
    if (!g.drawing || g.timed != timed) {
        endGesture();
        g.drawing = true;
        g.timed = timed;
    }
    g.idle = 0.0;
    size_t k = 0;
    while (k < g.entries.size() && g.entries[k].control != i) ++k;
    if (k == g.entries.size()) g.entries.push_back({i, 0, false});
    send(static_cast<int>(k), host);
}

void Ui::step(int i, double normalDelta, int steps, int slot) {
    const ParamDef* p = def(i, slot);
    if (!p) return;
    const double now = currentValue(i, slot);
    edit(i, slot, p->stepped() ? now + steps : fromNormalized(*p, toNormalized(*p, now) + normalDelta), true);
}

bool Ui::pointerDown(float x, float y, int button, uint32_t mods, bool doubleClick) {
    pointerX_ = x;
    pointerY_ = y;
    hideTooltip();
    if (text_.open) {
        pressText(x, y, button, mods, doubleClick);
        return true;
    }
    if (menu_.open) {
        const int row = menuRowAt(x, y);
        if (!menu_.bounds.contains(x, y)) closeMenu();
        else if (selectableRow(row)) chooseMenu(row);
        return true;
    }
    if (button > 1) return false;
    const int i = controlAt(x, y);
    if (button == 1) {  // secondary: the context menu
        const bool file = i >= 0 && control(i).widget == Widget::File;
        if (i < 0 || (!file && parameterless(i))) return false;
        endGesture();
        setFocus(i);
        if (file) openFileMenu(i, x, y);
        else openContextMenu(i, x, y);
        return true;
    }
    endGesture();
    setFocus(i);
    if (i < 0) return false;
    press(i, x, y, mods, doubleClick);
    dirty_ = true;
    return true;
}

// A primary press on a control: what it does at once, or the drag it starts.
void Ui::press(int i, float x, float y, uint32_t mods, bool doubleClick) {
    const Control& c = control(i);
    const auto hold = [&](double normal = 0.0, double normal2 = 0.0) {
        drag_ = Drag{};
        drag_.control = i;
        drag_.normal = normal;
        drag_.normal2 = normal2;
        drag_.fine = (mods & mod::kShift) != 0;
        anchorDrag(x, y);
    };
    switch (c.widget) {
        case Widget::TextField: openTextEdit(i); break;
        case Widget::File: chooseFile(i); break;
        case Widget::PresetBar: presetAction(i, presetPartAt(i, x)); break;
        case Widget::Keyboard:
            hold();
            play(keyAt(c, x, y), y);
            drag_.handle = playing_;
            break;
        case Widget::Knob:
        case Widget::HSlider:
        case Widget::VSlider:
            if ((mods & (mod::kCtrl | mod::kSuper)) && textEditable(i)) openTextEdit(i);
            else if (doubleClick) resetAll(i);
            else hold(toNormalized(*def(i), currentValue(i)));
            break;
        case Widget::XYPad:
            if (doubleClick) {
                resetAll(i);
            } else {
                const ControlState s = state(i);
                hold(s.slots[0].normalized, s.slots[1].normalized);
                if (!drag_.fine) xyDrag(i, x, y);  // the point jumps to the press
            }
            break;
        case Widget::Envelope: {
            const int h = envelopeHandleAt(i, x, y);
            if (h < 0) break;
            if (doubleClick) {
                resetSlot(i, kHandleTime[h]);
                if (h == 1) resetSlot(i, kSustain);
            } else {
                hold();
                drag_.handle = h;
            }
            break;
        }
        case Widget::Toggle: cycle(i); break;
        case Widget::Segmented: oneShot(i, def(i)->hostMin() + segmentAt(i, x)); break;
        case Widget::Dropdown: openMenu(i); break;
        case Widget::Readout: break;  // never interactive
    }
}

// From here on the drag's distance counts from (x, y) and what it holds now.
void Ui::anchorDrag(float x, float y) {
    drag_.anchorX = x;
    drag_.anchorY = y;
    drag_.anchorNormal = drag_.normal;
    drag_.anchorNormal2 = drag_.normal2;
}

void Ui::xyDrag(int i, float x, float y) {
    const Control& c = control(i);
    const ParamDef* px = def(i, 0);
    const ParamDef* py = def(i, 1);
    const Rect area = c.bounds.inset(kPadInset);
    double nx, ny;
    if (drag_.fine || drag_.relative) {
        const double speed = drag_.fine ? kFine : 1.0;
        nx = drag_.anchorNormal + (x - drag_.anchorX) / std::max(1.0f, area.w) * speed;
        ny = drag_.anchorNormal2 - (y - drag_.anchorY) / std::max(1.0f, area.h) * speed;
    } else {
        nx = (x - area.x) / std::max(1.0f, area.w);
        ny = 1.0 - (y - area.y) / std::max(1.0f, area.h);
    }
    nx = std::clamp(nx, 0.0, 1.0);
    ny = std::clamp(ny, 0.0, 1.0);
    // Only an axis that moved is sent: a pad dragged sideways leaves the
    // vertical parameter (and its automation) alone.
    const bool movedX = nx != drag_.normal || !drag_.fine, movedY = ny != drag_.normal2 || !drag_.fine;
    drag_.normal = nx;
    drag_.normal2 = ny;
    beginGesture(i, 0, py ? i : -1, 1, false);
    if (px && movedX) send(0, fromNormalized(*px, nx));
    if (py && movedY) send(1, fromNormalized(*py, ny));
}

void Ui::envelopeDrag(int i, float x, float y) {
    const EnvelopeShape shape = envelopeShape(control(i), state(i));
    const int h = drag_.handle, slot = kHandleTime[h];
    const ParamDef* time = def(i, slot);
    const ParamDef* level = h == 1 ? def(i, kSustain) : nullptr;
    beginGesture(time ? i : -1, slot, level ? i : -1, kSustain, false);
    // A stage's time runs from the point it starts at.
    const float from = shape.x[h == 2 ? 3 : h];
    if (time) send(0, fromNormalized(*time, std::clamp((x - from) / std::max(1.0f, shape.segment), 0.0f, 1.0f)));
    if (level)
        send(1, fromNormalized(*level, std::clamp((shape.area.bottom() - y) / std::max(1.0f, shape.area.h), 0.0f, 1.0f)));
}

bool Ui::pointerMove(float x, float y, uint32_t mods) {
    pointerX_ = x;
    pointerY_ = y;
    if (text_.open && text_.selecting) {
        const int at = caretAt(x);
        if (at != text_.caret) {
            text_.caret = at;
            textChanged();
        }
        return true;
    }
    if (drag_.control >= 0) {
        dragTo(x, y, (mods & mod::kShift) != 0);
        return true;
    }
    if (menu_.open) {
        const int row = menuRowAt(x, y);
        if (selectableRow(row) && row != menu_.hover) {
            menu_.hover = row;
            dirty_ = true;
        }
        return true;
    }
    return hoverAt(x, y);
}

void Ui::dragTo(float x, float y, bool fine) {
    const int i = drag_.control;
    const Control& c = control(i);
    if (c.widget == Widget::Keyboard) {
        const int k = keyAt(c, x, y);
        if (k == playing_) return;
        play(k, y);
        drag_.handle = playing_;
        return;
    }
    if (c.widget == Widget::Envelope) {
        envelopeDrag(i, x, y);
        return;
    }
    if (fine != drag_.fine) {  // switching speed must not jump
        anchorDrag(x, y);
        drag_.fine = fine;
        drag_.relative = true;
    }
    if (c.widget == Widget::XYPad) {
        xyDrag(i, x, y);
        return;
    }
    double travel = kKnobTravelPixels, delta = drag_.anchorY - y;
    if (c.widget == Widget::HSlider) {
        travel = std::max(40.0f, c.bounds.w);
        delta = x - drag_.anchorX;
    } else if (c.widget == Widget::VSlider) {
        travel = std::max(40.0f, c.bounds.h);
    }
    const double normal = drag_.anchorNormal + delta / travel * (fine ? kFine : 1.0);
    drag_.normal = std::clamp(normal, 0.0, 1.0);
    // Pinned at a limit: from here, so that reversing responds at once.
    if (drag_.normal != normal) anchorDrag(x, y);
    const double v = fromNormalized(*def(i), drag_.normal);
    if (v == currentValue(i)) return;
    beginGesture(i, 0, -1, 0, false);
    send(0, v);
}

bool Ui::hoverAt(float x, float y) {
    const int i = controlAt(x, y);
    const int part = partAt(i, x, y);
    if (i == hover_ && part == hoverPart_) return false;
    if (i != hover_) {
        hideTooltip();
        const Control* c = i >= 0 ? &control(i) : nullptr;
        const ParamDef* p = def(i);
        tooltipArmed_ = c && (c->tooltip || c->widget == Widget::File || (p && p->description));
        tooltipWait_ = 0.0;
    }
    hover_ = i;
    hoverPart_ = part;
    dirty_ = true;
    return true;
}

bool Ui::pointerUp(float, float, int button, uint32_t) {
    if (button == 0 && text_.selecting) {
        text_.selecting = false;
        return true;
    }
    if (button != 0 || drag_.control < 0) return false;
    const int i = drag_.control;
    const Widget w = control(i).widget;
    if (w == Widget::Keyboard) {
        release();
    } else if (gesture_.involves(i)) {
        endGesture();
    }
    drag_ = Drag{};
    dirty_ = true;
    return true;
}

void Ui::pointerLeave() {
    // A drag survives leaving the window: every platform keeps delivering
    // motion and the release to the view that took the press.
    if (drag_.control >= 0) return;
    if (hover_ >= 0 || hoverPart_ >= 0) dirty_ = true;
    hover_ = -1;
    hoverPart_ = -1;
    hideTooltip();
    pointerX_ = pointerY_ = -1.0f;
}

bool Ui::wheel(float x, float y, float dx, float dy, uint32_t mods) {
    hideTooltip();
    if (drag_.control >= 0 || text_.open) return true;
    // macOS turns Shift+wheel into horizontal scrolling.
    const double d = dy != 0.0f ? dy : dx;
    if (menu_.open) {
        if (d != 0.0 && menu_.visible < menu_.count()) {
            menu_.first = std::clamp(menu_.first + (d > 0.0 ? -1 : 1), 0, menu_.count() - menu_.visible);
            const int row = menuRowAt(x, y);
            menu_.hover = selectableRow(row) ? row : -1;
            dirty_ = true;
        }
        return true;
    }
    const int i = controlAt(x, y);
    if (i < 0 || d == 0.0) return false;
    Control& c = control(i);
    // A pad's wheel moves it up and down.
    const int slot = c.widget == Widget::XYPad ? 1 : 0;
    const ParamDef* pp = def(i, slot);
    if (!pp || c.widget == Widget::Toggle || c.widget == Widget::Envelope) return false;
    const ParamDef& p = *pp;
    if (p.stepped()) {
        if (wheelControl_ != i) {
            wheelControl_ = i;
            wheelAccumulator_ = 0.0;
        }
        wheelAccumulator_ += d;
        const double steps = std::trunc(wheelAccumulator_);
        if (steps == 0.0) return true;
        wheelAccumulator_ -= steps;
        edit(i, slot, currentValue(i, slot) + steps, true);
        wheelControl_ = i;  // edit may have closed an older gesture
        return true;
    }
    const double scale = (mods & mod::kShift) ? kWheelStep * kFine : kWheelStep;
    edit(i, slot, fromNormalized(p, toNormalized(p, currentValue(i, slot)) + d * scale), true);
    return true;
}

bool Ui::key(uint32_t code, uint32_t mods) {
    hideTooltip();
    if (text_.open) return textKey(code, mods);
    if (menu_.open) return menuKey(code);
    if (drag_.control >= 0) return true;
    const bool shift = (mods & mod::kShift) != 0;
    if (code == key::kTab) {
        endGesture();
        moveFocus(shift ? -1 : 1);
        return true;
    }
    if (code == key::kEscape) {
        if (focus_ < 0) return false;
        endGesture();
        setFocus(-1);
        return true;
    }
    return focus_ >= 0 && interactive(focus_) && controlKey(focus_, code, shift);
}

bool Ui::controlKey(int i, uint32_t code, bool shift) {
    const Control& c = control(i);
    const bool enter = code == key::kEnter || code == key::kPadEnter;
    const bool erase = code == key::kBackspace || code == key::kDelete;
    const double normal = shift ? kKeyStep * kFine : kKeyStep;
    switch (c.widget) {
        case Widget::Keyboard: return false;
        case Widget::TextField:
            if (enter) openTextEdit(i);
            return enter;
        case Widget::File:
            if (enter) chooseFile(i);
            else if (erase) host_.setProperty(c.param, "");
            return enter || erase;
        case Widget::PresetBar:
            if (enter) presetAction(i, presetbar::kName);
            else if (code == key::kLeft || code == key::kUp) presetAction(i, presetbar::kPrevious);
            else if (code == key::kRight || code == key::kDown) presetAction(i, presetbar::kNext);
            else return false;
            return true;
        case Widget::Envelope:
            if (erase) resetAll(i);
            return erase;
        case Widget::XYPad:
            if (erase) resetAll(i);
            else if (code == key::kRight) step(i, normal, 1, 0);
            else if (code == key::kLeft) step(i, -normal, -1, 0);
            else if (code == key::kUp) step(i, normal, 1, 1);
            else if (code == key::kDown) step(i, -normal, -1, 1);
            else return false;
            return true;
        default: break;
    }
    const ParamDef* p = def(i);
    if (!p) return false;
    const int page = std::max(1, p->optionCount() / 10);
    switch (code) {
        case key::kEnter:
        case key::kPadEnter:
            if (c.widget == Widget::Dropdown) openMenu(i);
            else if (c.widget == Widget::Toggle || c.widget == Widget::Segmented) cycle(i);
            else if (textEditable(i)) openTextEdit(i);
            return true;
        case key::kUp:
        case key::kRight: step(i, normal, 1); return true;
        case key::kDown:
        case key::kLeft: step(i, -normal, -1); return true;
        case key::kPageUp: step(i, kPageStep, page); return true;
        case key::kPageDown: step(i, -kPageStep, -page); return true;
        case key::kHome: edit(i, 0, p->hostMin(), true); return true;
        case key::kEnd: edit(i, 0, p->hostMax(), true); return true;
        case key::kBackspace:
        case key::kDelete: resetAll(i); return true;
        default: return false;
    }
}

void Ui::moveFocus(int direction) {
    const int n = count();
    if (n == 0) return;
    int i = focus_ < 0 ? (direction > 0 ? -1 : n) : focus_;
    for (int k = 0; k < n; ++k) {
        i = ((i + direction) % n + n) % n;
        // A keyboard is played with the pointer; Tab passes it by.
        if (interactive(i) && control(i).widget != Widget::Keyboard) {
            setFocus(i);
            return;
        }
    }
}

void Ui::setFocus(int control) {
    if (control != focus_) dirty_ = true;
    focus_ = control;
}

void Ui::play(int key, float y) {
    if (key == playing_) return;
    release();
    if (key < 0 || drag_.control < 0) return;
    // Softer at the top of a key, harder towards the player, as on a piano.
    const Rect r = keyRect(control(drag_.control), key);
    const double velocity = std::clamp(0.25 + 0.75 * (y - r.y) / std::max(1.0f, r.h), 0.05, 1.0);
    host_.playNote(key, velocity, true);
    playing_ = key;
    dirty_ = true;
}

void Ui::release() {
    if (playing_ < 0) return;
    host_.playNote(playing_, 0.0, false);
    playing_ = -1;
    dirty_ = true;
}

void Ui::focusLost() {
    pointerUp(0.0f, 0.0f, 0, 0);
    endGesture();
    release();
    drag_ = Drag{};
    closeMenu();
    cancelText();
    hideTooltip();
    if (focus_ >= 0 || hover_ >= 0) dirty_ = true;
    focus_ = -1;
    hover_ = -1;
    hoverPart_ = -1;
}

}  // namespace supple::gui
