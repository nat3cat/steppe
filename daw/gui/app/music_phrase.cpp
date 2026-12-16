// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_phrase.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace supple::gui {
namespace {
constexpr float kInset = 10, kTop = 26, kBottom = 11;
constexpr const char* kVoices[] = {"track-teal",   "track-orange", "track-violet", "track-blue",
                                   "track-yellow", "track-green",  "track-red"};
}  // namespace

MusicPhrase::MusicPhrase() : Node("music.phrase", ui::Role::Custom) {
    interactive = true;
    layout.height = ui::SizeRule::fixed(122);
}

void MusicPhrase::setScore(const json::Value& check) {
    notes_.clear();
    hover_ = -1;
    head_ = -1;
    invalidate();
    if (!check.find("outline")) return;
    beats_ = check.find("length")->asDouble();
    std::map<std::string, int> voices;
    low_ = 127;
    high_ = 0;
    for (const auto& e : check.find("outline")->asArray()) {
        const auto& name = e.find("instrument")->asString();
        auto& voice = voices.try_emplace(name, static_cast<int>(voices.size())).first->second;
        const int pitch = static_cast<int>(e.find("pitch")->asInt());
        const double at = e.find("beat")->asDouble();
        const float gain = static_cast<float>(e.find("gain")->asDouble());
        low_ = std::min(low_, pitch);
        high_ = std::max(high_, pitch);
        notes_.push_back({static_cast<int>(e.find("event")->asInt()),
                          static_cast<int>(e.find("line")->asInt()), pitch, voice, at,
                          at + e.find("length")->asDouble(), name, std::min(1.f, gain * 3)});
    }
    voices_ = static_cast<int>(voices.size());
    more_ = check.find("events")->asInt() > static_cast<std::int64_t>(notes_.size());
}

void MusicPhrase::setPlayhead(double beat) {
    if (head_ == beat) return;
    head_ = beat;
    invalidate();
}

void MusicPhrase::setLine(int line) {
    if (line_ == line) return;
    line_ = line;
    invalidate();
}

ui::Rect MusicPhrase::bar(const Note& note) const {
    const auto b = bounds();
    const float width = b.w - 2 * kInset;
    const float height = b.h - kTop - kBottom;
    // Percussion often shares one nominal pitch. Give each voice a row.
    const int span = high_ == low_ ? voices_ - 1 : high_ - low_;
    const int row = high_ == low_ ? note.voice : high_ - note.pitch;
    const float y =
        b.y + kTop +
        (height - 10) * (span ? static_cast<float>(row) / static_cast<float>(span) : .5f);
    const float x = b.x + kInset + width * static_cast<float>(note.start / beats_);
    const float w = width * static_cast<float>((note.end - note.start) / beats_);
    return {x, y, std::max(3.f, w - 1),
            std::clamp(height / static_cast<float>(span + 1), 3.f, 10.f)};
}

int MusicPhrase::hit(ui::Point point) const {
    int nearest = -1;
    float distance = 1e9f;
    for (int i = static_cast<int>(notes_.size()); i-- > 0;) {
        const auto r = bar(notes_[i]);
        if (point.x < r.x - 2 || point.x > r.right() + 2) continue;
        const auto dy = std::abs(point.y - (r.y + r.h / 2));
        if (dy > r.h / 2 + 2) continue;
        const auto d = dy * 100 + std::abs(point.x - r.x) * .01f;
        if (d < distance) {
            distance = d;
            nearest = i;
        }
    }
    return nearest;
}

std::string MusicPhrase::caption(int note) const {
    if (note < 0) return more_ ? "First 1024 events" : "Click a note to hear it and find its line";
    const auto& n = notes_[note];
    constexpr const char* names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                     "F#", "G",  "G#", "A",  "A#", "B"};
    return (n.name.empty() ? std::string() : n.name + "    ") + names[n.pitch % 12] +
           std::to_string(n.pitch / 12 - 1) + "    Line " + std::to_string(n.line);
}

void MusicPhrase::paint(ui::Canvas& c) {
    const auto b = bounds();
    const auto& theme = c.theme();
    const auto quiet = theme.color("ink-quiet");
    c.fillRound(b, 5, theme.color("well"));
    if (notes_.empty()) {
        c.text(b, "Notes appear here when the score is ready", ui::Font::Ui, 12, quiet,
               ui::kCenter | ui::kMiddle);
        return;
    }
    const float width = b.w - 2 * kInset;
    const float x0 = b.x + kInset;
    double stride = 1;
    while (beats_ / stride > std::max(1., static_cast<double>(width) / 32)) stride *= 2;
    for (double at = 0; at < beats_; at += stride) {
        const float x = x0 + width * static_cast<float>(at / beats_);
        c.line({x, b.y + kTop - 4}, {x, b.bottom() - kBottom + 3}, theme.color("rule"));
        if (x < b.x + b.w - 275)
            c.text({x, b.y + 2, 36, 18}, std::to_string(static_cast<int>(at) + 1), ui::Font::Mono,
                   11, quiet);
    }
    c.text({x0, b.y + 2, width, 18}, caption(hover_), ui::Font::Ui, 12,
           hover_ >= 0 ? theme.color("ink") : quiet, ui::kRight | ui::kMiddle);
    for (int i = 0; i < static_cast<int>(notes_.size()); ++i) {
        const auto& n = notes_[i];
        const auto r = bar(n);
        auto color = theme.color(kVoices[static_cast<std::size_t>(n.voice) % std::size(kVoices)]);
        const bool active = head_ >= n.start && head_ < n.end;
        if (i == hover_)
            color = theme.color("ink");
        else if (active)
            color = theme.color("accent");
        c.fillRound(r, 2, color.withAlpha(.40f + .4f * n.level));
        c.fillRound({r.x, r.y, std::min(5.f, r.w), r.h}, 2, color);
        if (line_ == n.line || i == hover_) c.strokeRound(r, 2, color);
    }
    if (head_ >= 0 && head_ < beats_) {
        const float x = x0 + width * static_cast<float>(head_ / beats_);
        c.line({x, b.y + kTop - 4}, {x, b.bottom() - 7}, theme.color("ink"), 1.5f);
    }
}

bool MusicPhrase::onPointer(const ui::PointerEvent& e) {
    using Type = ui::PointerEvent::Type;
    if (e.type == Type::Wheel) return false;
    const int note = e.type == Type::Leave || e.type == Type::Cancel ? -1 : hit(e.pos);
    if (hover_ != note) {
        hover_ = note;
        invalidate();
    }
    if (e.type == Type::Down && e.button == 1 && note >= 0 && onListen)
        onListen(notes_[note].number, notes_[note].line);
    return true;
}
ui::Hint MusicPhrase::hintAt(ui::Point point) const { return {caption(hit(point)), {}}; }
std::string MusicPhrase::valueText() const { return std::to_string(notes_.size()); }

}  // namespace supple::gui
