// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's keyboard column (Keys). Declared in midi_editor_internal.h.
#include "midi/midi_editor_internal.h"

#include <algorithm>
#include <string>

#include "supple/harmony/harmony.h"

namespace supple::gui::midi_editor_detail {

namespace {

bool blackKey(int pitch) {
    const int pc = ((pitch % 12) + 12) % 12;
    return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

std::string pitchName(int pitch) { return harmony::spell(pitch); }

}  // namespace

Keys::Keys(RollState& s, MidiEditor& editor) : Node("midi.keys"), s_(s), editor_(editor) {
    interactive = true;
    layout.width = ui::SizeRule::fixed(kKeysWidth);
    layout.height = ui::SizeRule::fraction();
}

bool Keys::onPointer(const ui::PointerEvent& e) {
    if (e.type != ui::PointerEvent::Type::Wheel || s_.audio || e.wheelY == 0) return false;
    const std::string_view behaviour = editor_.wheelBehaviour(e.mods);
    if (behaviour == "zoom_rows")
        return false;  // Panel handles row zoom around the pointer's pitch
    if (e.mods != 0 && behaviour != "scroll_pitch") return false;
    editor_.scrollPitch(e.wheelY);
    return true;
}

void Keys::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const Geometry g{s_, b};
    c.save();
    c.clip(b);
    c.fillRect(b, t.color("raised"));
    if (s_.audio) {  // an audio clip: its take's name, as a lane's title
        if (s_.wave)
            c.text({b.x + 6, b.y + 4, b.w - 8, 16}, s_.wave->label, ui::Font::Ui, t.type("caption"),
                   t.color("ink"), ui::kLeft | ui::kMiddle);
        c.fillRect({b.right() - 1, b.y, 1, b.h}, t.color("rule"));
        c.restore();
        return;
    }
    // White key tails extend behind the accidentals. Every semitone
    // keeps its exact grid height for pitch scrolling and hit testing.
    const auto offwhite = t.color("piano-white");
    const auto dark = t.color("piano-black");
    c.fillRect(b, offwhite);
    for (int p = std::min(127, g.pitchOf(b.y)); p >= std::max(0, g.pitchOf(b.bottom())); --p) {
        const float y = g.yOf(p);
        const float h = s_.rowHeight;
        if (blackKey(p)) {
            const ui::Rect key{b.x - 3, y, b.w * 0.66f, h};
            c.fillRound(key, std::min(2.5f, h / 4), dark);
            if (h >= 9 && t.design() == ui::Design::Slate)
                c.fillRect({key.x + 4, key.y + 1, key.w - 7, 1}, offwhite.withAlpha(.20f));
            c.fillRect({key.right(), y + std::floor(h / 2), b.right() - key.right(), 1},
                       dark.withAlpha(.42f));
        } else {
            if (p % 12 == 0 || p % 12 == 5)
                c.fillRect({b.x, y + h - 1, b.w, 1}, dark.withAlpha(.58f));
            if (p % 12 == 0 && h >= 8)
                c.text({b.x + 1, y, b.w - 6, h}, pitchName(p), ui::Font::MonoBold,
                       std::min(h + 1, t.type("caption")), dark, ui::kRight | ui::kMiddle);
        }
    }
    c.fillRect({b.right() - 1, b.y, 1, b.h}, t.color("rule"));
    c.restore();
}

}  // namespace supple::gui::midi_editor_detail
