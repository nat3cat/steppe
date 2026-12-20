// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A finger can lean into one note. MIDI addresses every sounding unison
// on its key and channel, including the other uses of a pooled sequence.
#include "midi_editor_internal.h"

#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <cmath>
#include "supple/model/session.h"

namespace supple::gui::midi_editor_detail {
namespace {
constexpr float kHeading = 18;
using Value = json::Value;
}  // namespace

PressureLane::PressureLane(RollState& s, MidiEditor& editor, ui::Node*& roll)
    : Node("midi.pressure"), s_(s), editor_(editor), roll_(roll) {
    interactive = focusable = true;
    layout.height = ui::SizeRule::fixed(68);
}

void PressureLane::refresh(bool reload) {
    std::optional<std::size_t> selected;
    if (visible && !s_.audio && s_.selected.size() == 1 && *s_.selected.begin() < s_.notes.size())
        selected = *s_.selected.begin();
    if (!reload && selected == note_) return;
    cancel();
    note_ = selected;
    points_.clear();
    key_.clear();
    caption_ = "Select one note to draw its pressure.";
    length_ = 0;
    if (!note_) return;

    const auto owner = midiOwner(editor_.head(), s_.item);
    if (!owner || !owner->source) {
        note_.reset();
        return;
    }
    const auto& sequence = owner->source->sequence;
    if (*note_ >= sequence.notes.size()) {
        note_.reset();
        return;
    }
    const auto& note = s_.notes[*note_];
    const auto& original = sequence.notes[*note_];
    const auto rate = owner->take->playrate > 0 ? owner->take->playrate : 1.;
    attack_ = note.start;
    ticksPerBeat_ = rate * sequence.ppq;
    length_ = original.length;
    channel_ = note.channel;
    pitch_ = s_.soundingPitch(*note_, note).value_or(note.pitch);
    const auto place = s_.following && *note_ < s_.sounds.size()
                           ? s_.heardPlace(note.start, s_.sounds[*note_].shift)
                           : s_.namePlace(*note_, note);
    key_ = harmony::spell(pitch_, place);
    if (length_ < 2) {
        caption_ = "Lengthen this note to leave a tick for pressure.";
        return;
    }
    caption_ = "Shared by unisons";
    if (owner->source->pooled) caption_ += " · Shared MIDI";
    if (s_.following) caption_ += " · " + key_ + " on every pass";
    if (owner->clip && owner->clip->follow != model::ClipFollow::None)
        caption_ += " · Fixed to the written key";
    // Like the note bars, read source ticks directly. The first message a
    // new voice receives comes strictly after its attack. Simultaneous
    // pressure has already reached any older voice on that key.
    for (const auto& control : sequence.controls) {
        if (control.kind != midi::ControlKind::PolyPressure || control.channel + 1 != channel_ ||
            control.number != pitch_)
            continue;
        const Tick t = control.tick - original.start;
        if (t > 0 && t < length_) points_[t] = control.value;
    }
}

ui::Rect PressureLane::area() const {
    const auto b = bounds();
    return {b.x + kKeysWidth, b.y + kHeading + 4, std::max(0.f, b.w - kKeysWidth),
            std::max(1.f, b.h - kHeading - 9)};
}

double PressureLane::beat(Tick tick) const {
    return attack_ + static_cast<double>(tick) / ticksPerBeat_;
}

std::pair<PressureLane::Tick, int> PressureLane::point(ui::Point p) const {
    const auto a = area();
    const Geometry g{s_, roll_ ? roll_->bounds() : a};
    const auto at = std::llround((g.beatOf(p.x) - attack_) * ticksPerBeat_);
    return {std::clamp<Tick>(at, 1, length_ - 1),
            static_cast<int>(std::lround(std::clamp((a.bottom() - p.y) / a.h, 0.f, 1.f) * 127))};
}

bool PressureLane::inside(ui::Point p) const {
    if (!note_ || length_ < 2 || p.x < area().x || p.y < bounds().y + kHeading) return false;
    const Geometry g{s_, roll_ ? roll_->bounds() : area()};
    const float start = g.xOf(attack_);
    return p.x >= start && p.x <= std::max(start + 3, g.xOf(beat(length_)));
}

ui::Hint PressureLane::hintAt(ui::Point p) const {
    if (!note_ || length_ < 2) return {caption_, {}};
    if (!drawing_ && !inside(p))
        return {"Draw under the selected note. Moving the note leaves the pressure on its key.",
                {}};
    return {key_ + "    Channel " + std::to_string(channel_) + "    Pressure " +
                std::to_string(point(p).second) +
                " / 127    Drag to draw    Right-drag to erase    Escape to cancel",
            {}};
}

ui::Cursor PressureLane::cursorAt(ui::Point p) const {
    return inside(p) ? ui::Cursor::ResizeVertical : ui::Cursor::Arrow;
}

void PressureLane::paint(ui::Canvas& c) {
    const auto& theme = c.theme();
    const auto a = area(), b = bounds();
    const auto ink = theme.color("ink"), faint = theme.color("ink-quiet");
    const auto accent = theme.color("accent"), rule = theme.color("rule");
    const auto size = theme.type("caption");
    paintLane(c, b, s_, {});
    c.fillRect({b.x, b.y + 1, b.w, kHeading + 1}, theme.color("panel"));
    ui::drawIcon(c, ui::Icon::Automation, {b.x + 6, b.y + 1, 16, kHeading}, accent, 15);
    c.text({b.x + 26, b.y + 1, 96, kHeading}, "Finger pressure", ui::Font::UiBold, size, ink);
    const auto message =
        drawing_ ? (erasing_ ? std::string("Erase") : std::to_string(value_) + " / 127") + "    " +
                       caption_
                 : caption_;
    c.text({b.x + 128, b.y + 1, std::max(0.f, b.w - 186), kHeading}, message, ui::Font::Ui, size,
           faint);
    if (!note_) return;
    c.text({b.x, a.y, kKeysWidth, a.h / 2}, key_, ui::Font::MonoBold, size, accent,
           ui::kCenter | ui::kMiddle);
    c.text({b.x, a.y + a.h / 2, kKeysWidth, a.h / 2}, "Ch " + std::to_string(channel_),
           ui::Font::Ui, size, faint, ui::kCenter | ui::kMiddle);
    if (length_ < 2) return;
    const Geometry g{s_, roll_ ? roll_->bounds() : a};
    const auto x = [&](Tick tick) { return g.xOf(beat(tick)); };
    const auto y = [&](int value) { return a.bottom() - a.h * static_cast<float>(value) / 127.f; };
    c.save();
    c.clip({a.x, a.y - 3, a.w, a.h + 6});
    c.fillRect({a.x, a.bottom(), a.w, 1}, rule);
    const float start = x(0), end = std::max(start + 3, x(length_));
    c.fillRect({start, a.y, end - start, a.h}, accent.withAlpha(.09f));
    c.fillRect({start, y(64), end - start, 1}, accent.withAlpha(.17f));
    for (float edge : {start, end}) c.fillRect({edge, a.y, 1, a.h}, accent.withAlpha(.6f));
    // The selection starts unpressed. Retain the held value through an
    // erased section and end the line at the release, even for a loop.
    float left = start, level = y(0);
    auto step = [&](float right, float next) {
        c.fillRect({left, level, std::max(0.f, right - left), a.bottom() - level},
                   accent.withAlpha(.28f));
        c.line({left, level}, {right, level}, accent, 1.6f);
        c.line({right, level}, {right, next}, accent, 1.6f);
        left = right;
        level = next;
    };
    auto drawRange = [&](auto i, auto stop) {
        for (; i != stop; ++i) step(x(i->first), y(i->second));
    };
    if (drawing_) {
        drawRange(points_.begin(), points_.lower_bound(first_));
        drawRange(draft_.begin(), draft_.end());
        drawRange(points_.upper_bound(last_), points_.end());
        if (erasing_)
            c.fillRect({x(first_), a.y, std::max(1.f, x(last_) - x(first_)), a.h},
                       theme.color("meter-clip").withAlpha(.22f));
        else
            c.fillRound({x(previous_) - 3, y(value_) - 3, 6, 6}, 3, theme.color("focus"));
    } else
        drawRange(points_.begin(), points_.end());
    step(end, level);
    c.restore();
    Geometry{s_, a}.paintPassage(c);
}

void PressureLane::draw(Tick tick, int value) {
    first_ = std::min(first_, tick);
    last_ = std::max(last_, tick);
    if (!erasing_) {
        // A quick sweep may arrive as a single motion event. Interpolate
        // from the last touch, overwriting the retraced segment on reversal.
        const auto lo = std::min(previous_, tick), hi = std::max(previous_, tick);
        if (hi > lo) draft_.erase(draft_.upper_bound(lo), draft_.lower_bound(hi));
        const auto stride = std::max<Tick>({1, std::llround(ticksPerBeat_ / 48), (hi - lo) / 2048});
        for (auto t = lo + stride; t < hi; t += stride) {
            const double f =
                static_cast<double>(t - previous_) / static_cast<double>(tick - previous_);
            draft_[t] = static_cast<int>(std::lround(value_ + f * (value - value_)));
        }
        draft_[tick] = value;
    }
    previous_ = tick;
    value_ = value;
    invalidate();
}

void PressureLane::cancel() {
    if (drawing_ && root()) root()->capture(nullptr);
    drawing_ = false;
    draft_.clear();
    invalidate();
}

void PressureLane::finish() {
    if (std::equal(points_.lower_bound(first_), points_.upper_bound(last_), draft_.begin(),
                   draft_.end()))
        return cancel();
    const auto selection = s_.selected;
    auto message = [&](Tick t) { return beat(t) - s_.frameShift; };
    Value ops = Value::array();
    ops.push_back(Value::object({{"op", "poly_pressure.clear"},
                                 {"pitch", pitch_},
                                 {"channel", channel_},
                                 {"from", message(first_)},
                                 {"to", message(last_ + 1)}}));
    if (!erasing_) {
        Value points = Value::array();
        for (const auto& [t, v] : draft_)
            points.push_back(Value::object({{"beat", message(t)}, {"value", v}}));
        ops.push_back(Value::object({{"op", "poly_pressure.set"},
                                     {"pitch", pitch_},
                                     {"channel", channel_},
                                     {"points", std::move(points)}}));
    }
    cancel();
    // Controller edits leave note indices alone. Keep the finger under
    // the pointer for another stroke.
    if (editor_.edit(std::move(ops), version_)) s_.selected = selection;
}

bool PressureLane::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel) {
        cancel();
        return true;
    }
    if (e.type == T::Down && (e.button == 1 || e.button == 3)) {
        version_ = editor_.beginGesture();
        refresh();
        if (!inside(e.pos)) return true;
        const auto [t, v] = point(e.pos);
        first_ = last_ = previous_ = t;
        value_ = v;
        erasing_ = e.button == 3 || (e.mods & ui::kAlt);
        drawing_ = true;
        draft_.clear();
        draw(t, v);
        if (root()) root()->capture(this);
        return true;
    }
    if (!drawing_) return false;
    refresh();
    if (!drawing_) return true;
    if (e.type == T::Move || e.type == T::Up) {
        const auto [t, v] = point(e.pos);
        draw(t, v);
        if (e.type == T::Up) finish();
    }
    return true;
}

bool PressureLane::onKey(const ui::KeyEvent& e) {
    if (!drawing_) return false;
    if (e.key == SDLK_ESCAPE) cancel();
    return true;
}

}  // namespace supple::gui::midi_editor_detail
