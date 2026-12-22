// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_keyboard.h"
#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <cmath>
#include "supple/ui/canvas.h"

namespace supple::gui {
namespace {
constexpr int kDown = -2, kUp = -3;
constexpr float kButton = 19;
constexpr int kWhite[] = {0, 1, 1, 2, 2, 3, 4, 4, 5, 5, 6, 6};
bool black(int k) {
    const int i = k % 12;
    return i == 1 || i == 3 || i == 6 || i == 8 || i == 10;
}
}  // namespace

MusicKeyboard::MusicKeyboard() : Node("music.keys", ui::Role::Custom) {
    focusable = interactive = true;
    layout.height = ui::SizeRule::fixed(52);
    hint.name = "Instrument keyboard";
}

std::string MusicKeyboard::pitchName(int key) {
    if (key < 0 || key > 127) return {};
    constexpr const char* names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                     "F#", "G",  "G#", "A",  "A#", "B"};
    return names[key % 12] + std::to_string(key / 12 - 1);
}

void MusicKeyboard::setMap(const std::string& voice, std::bitset<128> keys) {
    if (voice == voice_ && keys == keys_) return;
    voice_ = voice;
    keys_ = keys;
    selected_ = keys_.all() ? 60 : next(-1, 1);
    touch_ = 1.;
    first_ = keys_.all() ? 48 : std::clamp((selected_ / 12) * 12, 0, 108);
    playing_ = -1;
    endGesture();
    invalidate();
}

void MusicKeyboard::endGesture() {
    dragging_ = false;
    wheel_ = 0;
    onHover(false);
}

void MusicKeyboard::onHover(bool hovered) {
    if (!hovered && hover_ != -1) {
        hover_ = -1;
        invalidate();
    }
}

void MusicKeyboard::setPlaying(int key) {
    if (playing_ == key) return;
    playing_ = key;
    invalidate();
}

bool MusicKeyboard::mapped(int key) const { return key >= 0 && key <= 127 && keys_.test(key); }

int MusicKeyboard::next(int from, int step) const {
    for (int k = from + step; k >= 0 && k <= 127; k += step)
        if (mapped(k)) return k;
    return -1;
}

void MusicKeyboard::shift(int step) {
    const int end = step > 0 ? first_ + 23 : first_;
    const int key = next(end, step);
    if (key < 0) return;
    first_ = std::clamp((key / 12 - (step > 0 ? 1 : 0)) * 12, 0, 108);
    if (selected_ < first_ || selected_ >= first_ + 24) selected_ = key;
    hover_ = -1;
    invalidate();
}

ui::Rect MusicKeyboard::keyRect(int key) const {
    const auto b = bounds();
    const float width = (b.w - 2 * kButton) / 14.f;
    const int index = ((key - first_) / 12) * 7 + kWhite[key % 12];
    const float x = b.x + kButton + width * static_cast<float>(index);
    if (black(key)) return {x - width * .315f, b.y, width * .63f, b.h * .60f};
    return {x, b.y, width, b.h};
}

int MusicKeyboard::hit(ui::Point point) const {
    const auto b = bounds();
    if (!b.contains(point)) return -1;
    if (point.x < b.x + kButton) return kDown;
    if (point.x >= b.right() - kButton) return kUp;
    for (const bool sharp : {true, false})
        for (int key = first_; key < first_ + 24; ++key)
            if (black(key) == sharp && keyRect(key).contains(point)) return mapped(key) ? key : -1;
    return -1;
}

std::string MusicKeyboard::valueText() const { return pitchName(selected_); }

ui::Hint MusicKeyboard::hintAt(ui::Point point) const {
    const int k = hit(point);
    if (k == kUp || k == kDown) return {k == kUp ? "Higher keys" : "Lower keys", {}};
    if (k < 0) return {"No sound mapped to this key", {}};
    return {pitchName(k) + "    MIDI " + std::to_string(k) +
                "    Strike near the bottom for a louder note.",
            {}};
}

void MusicKeyboard::strike(int key, double velocity) {
    if (!enabled || !mapped(key)) return;
    selected_ = key;
    touch_ = velocity;
    if (key < first_) first_ = key / 12 * 12;
    if (key > first_ + 23) first_ = key / 12 * 12 - 12;
    invalidate();
    if (onPlay) onPlay(key, velocity);
}

bool MusicKeyboard::onPointer(const ui::PointerEvent& e) {
    using Type = ui::PointerEvent::Type;
    if (!enabled) return false;
    if (e.type == Type::Wheel) {
        if (!e.wheelY) return false;
        wheel_ += std::clamp(e.wheelY, -10.f, 10.f);
        while (std::abs(wheel_) >= 1) {
            const int direction = wheel_ > 0 ? 1 : -1;
            shift(direction);
            wheel_ -= static_cast<float>(direction);
        }
        return true;
    }
    if (e.type == Type::Up || e.type == Type::Cancel) dragging_ = false;
    const bool down = e.type == Type::Down && e.button == 1;
    const int k = e.type == Type::Leave || e.type == Type::Cancel ? -1 : hit(e.pos);
    const bool crossed = hover_ != k;
    if (crossed) {
        hover_ = k;
        invalidate();
    }
    if (down && (k == kDown || k == kUp)) {
        shift(k == kDown ? -1 : 1);
        return true;
    }
    if (down) dragging_ = k >= 0;
    if (k >= 0 && dragging_ && (down || (crossed && e.type == Type::Move))) {
        const auto r = keyRect(k);
        strike(k, std::clamp(.2 + .85 * static_cast<double>((e.pos.y - r.y) / r.h), .2, 1.));
    }
    return true;
}

bool MusicKeyboard::onKey(const ui::KeyEvent& e) {
    if (!enabled || e.mods) return false;
    switch (e.key) {
        case SDLK_LEFT:
        case SDLK_RIGHT:
            strike(next(selected_, e.key == SDLK_LEFT ? -1 : 1), touch_);
            return true;
        case SDLK_UP:
        case SDLK_DOWN:
            shift(e.key == SDLK_UP ? 1 : -1);
            return true;
        case SDLK_SPACE:
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (!e.repeat) strike(selected_, touch_);
            return true;
        default:
            return false;
    }
}

void MusicKeyboard::paint(ui::Canvas& c) {
    const auto b = bounds();
    if (b.empty()) return;
    const auto& theme = c.theme();
    const auto light = theme.color("piano-white"), dark = theme.color("piano-black");
    const auto radius = theme.radius("s");
    const auto focus = theme.color("accent");
    const auto mappedInk = theme.color("track-teal");
    const auto quiet = theme.color("ink-quiet");
    c.save();
    c.clip(b);
    c.fillRound(b, radius, theme.color("field"));
    c.strokeRound(b.inset(0.5f), radius, theme.color("key-edge"));
    for (int dir : {-1, 1}) {
        const bool high = dir > 0;
        const bool more = next(high ? first_ + 23 : first_, dir) >= 0;
        const auto ink =
            !more ? quiet.withAlpha(.23f) : (hover_ == (high ? kUp : kDown) ? focus : quiet);
        const float x = high ? b.right() - kButton / 2 : b.x + kButton / 2;
        const float y = b.y + b.h * .5f, dx = static_cast<float>(dir) * 2;
        c.line({x - dx, y - 4}, {x + dx, y}, ink, 1.5f);
        c.line({x - dx, y + 4}, {x + dx, y}, ink, 1.5f);
    }
    c.fillRect({b.x + kButton, b.y, b.w - 2 * kButton, b.h}, theme.color("black"));
    for (bool sharp : {false, true}) {
        for (int key = first_; key < first_ + 24; ++key) {
            if (black(key) != sharp) continue;
            auto r = keyRect(key);
            if (!sharp) r.w -= .9f;
            const bool enabledKey = mapped(key) && enabled;
            const bool hot = enabledKey && (key == playing_ || (dragging_ && key == hover_));
            auto fill = hot ? focus : sharp ? dark : light;
            if (!sharp && !enabledKey) fill = fill.withAlpha(.37f);
            if (sharp) c.fillRound(r, 2, dark);
            if (theme.design() == ui::Design::Slate && enabledKey && !hot)
                c.gradient(r, 2, fill.toward(theme.color("black"), sharp ? 0.46f : 0.20f),
                           fill.toward(theme.color("white"), sharp ? 0.13f : 0.85f));
            else
                c.fillRound(r, 2, fill);
            if (enabledKey && !hot && hover_ == key) c.fillRound(r, 2, focus.withAlpha(.49f));
            if (sharp) c.strokeRound(r.inset(.4f), 2, light.withAlpha(.22f));
            if (!sharp && key % 12 == 0 && key <= 127)
                c.text({r.x, r.bottom() - 17, r.w, 15}, pitchName(key), ui::Font::UiBold, 10,
                       hot          ? theme.on(focus)
                       : enabledKey ? dark
                                    : light.withAlpha(.78f),
                       ui::kCenter | ui::kMiddle);
            if (enabledKey && !keys_.all() && !hot)
                c.fillCircle({r.x + r.w * .5f, r.bottom() - (sharp ? 6.f : 17.f)}, 2, mappedInk);
            if (enabledKey && focused() && selected_ == key)
                c.fillRound({r.x + 2, r.bottom() - 4, r.w - 4, 3}, 1, focus);
        }
    }
    c.restore();
}
}  // namespace supple::gui
