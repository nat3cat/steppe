// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include "gui/Ui.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace supple::gui {
namespace {

constexpr float kHandleReach = 11.0f;  // how near an envelope handle a press must land

bool dragWidget(Widget w) { return w == Widget::Knob || w == Widget::HSlider || w == Widget::VSlider; }

}  // namespace

Ui::Ui(EditorHost& host, float designWidth, float designHeight)
    : host_(host), designW_(designWidth), designH_(designHeight) {}

Ui::~Ui() { focusLost(); }

// --- building ------------------------------------------------------------------

Control& Ui::add(uint32_t param, Widget widget, Rect bounds) {
    Control c;
    c.param = param;
    c.widget = widget;
    c.bounds = bounds;
    controls_.push_back(std::move(c));
    dirty_ = true;
    if (widget == Widget::PresetBar) syncPresets(true);
    return controls_.back();
}

Control& Ui::xyPad(uint32_t across, uint32_t up, Rect r) {
    Control& c = add(across, Widget::XYPad, r);
    c.more[0] = up;
    return c;
}

Control& Ui::keyboard(Rect r, int lowKey, int highKey) {
    Control& c = add(kNoParam, Widget::Keyboard, r);
    c.lowKey = std::clamp(std::min(lowKey, highKey), 0, 127);
    c.highKey = std::clamp(std::max(lowKey, highKey), 0, 127);
    return c;
}

Control& Ui::envelope(Rect r, uint32_t attack, uint32_t decay, uint32_t sustain, uint32_t release) {
    Control& c = add(attack, Widget::Envelope, r);
    c.more[0] = decay;
    c.more[1] = sustain;
    c.more[2] = release;
    return c;
}

// --- lookup ---------------------------------------------------------------------

uint32_t Ui::paramOf(int i, int slot) const {
    if (i < 0 || i >= count()) return kNoParam;
    const Control& c = control(i);
    return c.widget == Widget::TextField || c.widget == Widget::File ? kNoParam : c.paramAt(slot);
}

const ParamDef* Ui::def(int i, int slot) const {
    const uint32_t id = paramOf(i, slot);
    return id == kNoParam ? nullptr : host_.pluginDefinition().params().find(id);
}

bool Ui::parameterless(int i) const {
    for (int k = 0; k < Control::kSlots; ++k)
        if (def(i, k)) return false;
    return true;
}

int Ui::slots(int i) const {
    int n = 0;
    for (int k = 0; k < Control::kSlots; ++k)
        if (def(i, k)) ++n;
    return n;
}

int Ui::find(uint32_t param) const {
    for (int i = 0; i < count(); ++i) {
        const Control& c = control(i);
        if (c.widget == Widget::TextField || c.widget == Widget::File) continue;
        for (int k = 0; k < Control::kSlots; ++k)
            if (c.paramAt(k) == param && param != kNoParam) return i;
    }
    return -1;
}

double Ui::currentValue(int i, int slot) const { return host_.value(paramOf(i, slot)); }

bool Ui::shown(int i) const {
    if (i < 0 || i >= count()) return false;
    return control(i).visible;
}

ControlState Ui::state(int i) const {
    ControlState s;
    const Control& c = control(i);
    s.hover = hover_ == i;
    s.focused = focus_ == i;
    s.editing = text_.open && text_.control == i;
    s.hoverIndex = hover_ == i ? hoverPart_ : -1;
    s.activeIndex = drag_.control == i ? drag_.handle : -1;
    for (int k = 0; k < Control::kSlots; ++k) {
        ControlState::Slot& slot = s.slots[k];
        slot.def = def(i, k);
        if (!slot.def) continue;
        const uint32_t id = c.paramAt(k);
        slot.value = host_.value(id);
        slot.normalized = toNormalized(*slot.def, slot.value);
        const double m = host_.modulation(id);
        slot.modulated = m != 0.0 ? toNormalized(*slot.def, sanitizeHost(*slot.def, slot.value + m)) : slot.normalized;
    }
    s.def = s.slots[0].def;
    s.value = s.slots[0].value;
    s.normalized = s.slots[0].normalized;
    s.modulated = s.slots[0].modulated;
    s.active = drag_.control == i || gesture_.involves(i) || (menu_.open && menu_.control == i) || s.editing;
    switch (c.widget) {
        case Widget::TextField: s.text = host_.property(c.param); break;
        case Widget::File: {
            s.text = host_.property(c.param);
            const FileStatus status = host_.fileStatus(c.param);
            s.file = status.state;
            s.detail = status.state == FileStatus::State::Failed ? status.error : status.summary;
            break;
        }
        case Widget::PresetBar:
            s.text = presetName_;
            s.modified = presetModified_;
            s.slot = presetSlot_;
            s.available = host_.presetLibrary() != nullptr;
            break;
        case Widget::Keyboard:
            s.keys[0] = keysHeld_[0];
            s.keys[1] = keysHeld_[1];
            if (playing_ >= 0 && drag_.control == i) s.keys[playing_ >> 6] |= uint64_t{1} << (playing_ & 63);
            break;
        default: break;
    }
    return s;
}

int Ui::controlAt(float x, float y) const {
    for (int i = 0; i < count(); ++i)
        if (interactive(i) && control(i).bounds.contains(x, y)) return i;
    return -1;
}

int Ui::segmentAt(int i, float x) const {
    const ParamDef* p = def(i);
    if (!p) return -1;
    const Control& c = control(i);
    const int n = p->optionCount();
    const int s = static_cast<int>(std::floor((x - c.bounds.x) / (c.bounds.w / static_cast<float>(n))));
    return std::clamp(s, 0, n - 1);
}

int Ui::partAt(int i, float x, float y) const {
    if (i < 0) return -1;
    const Control& c = control(i);
    switch (c.widget) {
        case Widget::Segmented: return segmentAt(i, x);
        case Widget::PresetBar: return presetPartAt(i, x);
        case Widget::Keyboard: return keyAt(c, x, y);
        case Widget::Envelope: return envelopeHandleAt(i, x, y);
        default: return -1;
    }
}

bool Ui::interactive(int i) const {
    if (!shown(i)) return false;
    const Control& c = control(i);
    if (!c.enabled) return false;
    switch (c.widget) {
        case Widget::TextField: return host_.pluginDefinition().properties().indexOf(c.param) >= 0;
        case Widget::File: return fileProperty(c.param) != nullptr;
        case Widget::PresetBar: return host_.presetLibrary() != nullptr;
        case Widget::Keyboard: return true;
        case Widget::Readout: return false;
        default: break;
    }
    for (int k = 0; k < Control::kSlots; ++k)
        if (const ParamDef* p = def(i, k); p && !p->isOutput()) return true;
    return false;
}

bool Ui::textEditable(int i) const {
    const ParamDef* p = def(i);
    return p && dragWidget(control(i).widget) &&
           (p->kind == ParamKind::Continuous || p->kind == ParamKind::Integer);
}

// --- geometry ------------------------------------------------------------------------

bool Ui::blackKey(int key) {
    const int n = ((key % 12) + 12) % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

namespace {
int whitesBefore(int low, int key) {
    int n = 0;
    for (int k = low; k < key; ++k)
        if (!Ui::blackKey(k)) ++n;
    return n;
}
}  // namespace

Rect Ui::keyRect(const Control& c, int key) {
    const int whites = std::max(1, whitesBefore(c.lowKey, c.highKey + 1));
    const float ww = c.bounds.w / static_cast<float>(whites);
    const float x = c.bounds.x + ww * static_cast<float>(whitesBefore(c.lowKey, key));
    if (!blackKey(key)) return {x, c.bounds.y, ww, c.bounds.h};
    const float bw = ww * 0.62f;
    return {x - bw * 0.5f, c.bounds.y, bw, c.bounds.h * 0.62f};
}

int Ui::keyAt(const Control& c, float x, float y) {
    if (!c.bounds.contains(x, y)) return -1;
    for (int k = c.lowKey; k <= c.highKey; ++k)
        if (blackKey(k) && keyRect(c, k).contains(x, y)) return k;
    for (int k = c.lowKey; k <= c.highKey; ++k)
        if (!blackKey(k) && keyRect(c, k).contains(x, y)) return k;
    return -1;
}

Ui::EnvelopeShape Ui::envelopeShape(const Control& c, const ControlState& s) {
    const Rect a = c.bounds.inset(10.0f, 10.0f);
    // An attack, decay or release draws at most a quarter of the width, and
    // the sustain's plateau the rest.
    const float segment = a.w * 0.25f, plateau = a.w - 3.0f * segment;
    const bool hasA = s.slots[0].def, hasD = s.slots[1].def, hasS = s.slots[2].def, hasR = s.slots[3].def;
    const float na = hasA ? static_cast<float>(s.slots[0].normalized) : 0.0f;
    const float nd = hasD ? static_cast<float>(s.slots[1].normalized) : 0.0f;
    // No sustain: an AD envelope falls to nothing, an AR one holds the peak.
    const float ns = hasS ? static_cast<float>(s.slots[2].normalized) : hasD ? 0.0f : 1.0f;
    const float nr = hasR ? static_cast<float>(s.slots[3].normalized) : 0.0f;
    EnvelopeShape shape{};
    shape.area = a;
    shape.segment = segment;
    shape.x[0] = a.x;
    shape.y[0] = a.bottom();
    shape.x[1] = a.x + segment * na;
    shape.y[1] = a.y;
    shape.x[2] = shape.x[1] + segment * nd;
    shape.y[2] = a.bottom() - a.h * ns;
    shape.x[3] = shape.x[2] + plateau;
    shape.y[3] = shape.y[2];
    shape.x[4] = shape.x[3] + segment * nr;
    shape.y[4] = a.bottom();
    shape.has[0] = hasA;
    shape.has[1] = hasD || hasS;
    shape.has[2] = hasR;
    return shape;
}

Rect Ui::valueBox(const Control& c) {
    const float w = std::clamp(c.bounds.w * 0.8f, 72.0f, 120.0f);
    return {c.bounds.cx() - w * 0.5f, c.bounds.cy() - 12.0f, w, 24.0f};
}

int Ui::envelopeHandleAt(int i, float x, float y) const {
    const EnvelopeShape shape = envelopeShape(control(i), state(i));
    int best = -1;
    float nearest = kHandleReach * kHandleReach;
    for (int h = 0; h < 3; ++h) {
        if (!shape.has[h]) continue;
        const int point = h == 2 ? 4 : h + 1;
        const float dx = x - shape.x[point], dy = y - shape.y[point];
        if (dx * dx + dy * dy <= nearest) {
            nearest = dx * dx + dy * dy;
            best = h;
        }
    }
    return best;
}

void Ui::setKeysHeld(const uint64_t keys[2]) {
    if (keys[0] == keysHeld_[0] && keys[1] == keysHeld_[1]) return;
    keysHeld_[0] = keys[0];
    keysHeld_[1] = keys[1];
    for (int i = 0; i < count(); ++i)
        if (control(i).widget == Widget::Keyboard && shown(i)) dirty_ = true;
}

// --- time ----------------------------------------------------------------------------

void Ui::cancelInactiveOverlays() {
    if (menu_.open && menu_.control >= 0 && !interactive(menu_.control)) closeMenu();
    if (text_.open && text_.control >= 0 && !interactive(text_.control)) cancelText();
}

void Ui::applyRules() {
    for (Control& c : controls_) {
        if (!c.rule) continue;
        const bool enabled = c.rule();
        if (enabled != c.enabled) {
            c.enabled = enabled;
            dirty_ = true;
        }
    }
    cancelInactiveOverlays();
    // A control that just turned off lets go of what it held.
    if (drag_.control >= 0 && !interactive(drag_.control)) pointerUp(0.0f, 0.0f, 0, 0);
    if (focus_ >= 0 && !interactive(focus_)) {
        if (gesture_.involves(focus_)) endGesture();
        setFocus(-1);
    }
}

void Ui::idle(double seconds) {
    applyRules();
    // A file loads, or goes missing, without any property changing.
    fileStates_.resize(controls_.size(), 0xFF);
    for (size_t i = 0; i < controls_.size(); ++i) {
        if (controls_[i].widget != Widget::File) continue;
        const auto now = static_cast<uint8_t>(host_.fileStatus(controls_[i].param).state);
        if (now != fileStates_[i]) dirty_ = true;
        fileStates_[i] = now;
    }
    presetPoll_ += seconds;
    if (presetPoll_ >= 0.25) syncPresets(false);
    if (gesture_.active() && gesture_.timed) {
        gesture_.idle += seconds;
        if (gesture_.idle >= kGestureIdleSeconds) endGesture();
    }
    if (text_.open) {
        text_.blink += seconds;
        if (text_.blink >= 0.53) {
            text_.blink = 0.0;
            text_.caretOn = !text_.caretOn;
            dirty_ = true;
        }
    }
    if (tooltipArmed_ && !tooltip_.open && drag_.control < 0 && !menu_.open && !text_.open) {
        tooltipWait_ += seconds;
        if (tooltipWait_ >= kTooltipSeconds) {
            tooltipArmed_ = false;
            openTooltip();
        }
    }
}

bool Ui::takeDirty() {
    const bool d = dirty_;
    dirty_ = false;
    return d;
}

bool Ui::animating() const {
    return (gesture_.active() && gesture_.timed) || text_.open ||
           (tooltipArmed_ && !tooltip_.open);
}

Cursor Ui::cursor() const {
    if (text_.open) return text_.bounds.contains(pointerX_, pointerY_) ? Cursor::Caret : Cursor::Arrow;
    if (menu_.open) return menu_.bounds.contains(pointerX_, pointerY_) ? Cursor::Hand : Cursor::Arrow;
    const int i = drag_.control >= 0 ? drag_.control : hover_;
    if (i < 0) return Cursor::Arrow;
    switch (control(i).widget) {
        case Widget::Knob:
        case Widget::VSlider: return Cursor::UpDown;
        case Widget::HSlider: return Cursor::LeftRight;
        case Widget::TextField: return Cursor::Caret;
        case Widget::XYPad: return Cursor::Move;
        case Widget::Envelope:
            return drag_.control == i || hoverPart_ >= 0 ? Cursor::Move : Cursor::Arrow;
        default: return Cursor::Hand;
    }
}

}  // namespace supple::gui
