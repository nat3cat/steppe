// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_phrase.h"

#include <algorithm>
#include <cmath>
#include <map>
#include "music_widgets.h"
#include "supple/model/env_shape.h"
#include "supple/model/schemas.h"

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

void MusicPhrase::setScore(const json::Value& check,
                           std::shared_ptr<const model::SessionTimeMap> tempo) {
    notes_.clear();
    points_.clear();
    profile_.clear();
    tempo_ = std::move(tempo);
    more_ = waiting_ = false;
    instrument_ = check.find("instruments") && check.find("instruments")->size() > 0;
    audio_ = music_ui::str(check, "kind") == "audio";
    hover_ = -1;
    selected_ = 0;
    head_ = -1;
    invalidate();
    if (const auto* lane = check.find("lane"); lane && check.find("points")) {
        beats_ = check.find("length")->asDouble();
        origin_ = check.find("position")->asDouble();
        unit_ = music_ui::str(*lane, "unit");
        floor_ = ceiling_ = lane->find("start")->asDouble();
        auto include = [this](double v) {
            floor_ = std::min(floor_, v);
            ceiling_ = std::max(ceiling_, v);
        };
        if (const auto* profile = lane->find("profile"))
            for (const auto& p : profile->asArray()) {
                profile_.push_back(p.asDouble());
                include(p.asDouble());
            }
        for (const auto& p : check.find("points")->asArray()) {
            const auto shape = model::schemaOf<model::PointShape>().decode(*p.find("shape"));
            const auto* scaled = p.find("scaled");
            const double v =
                (scaled && scaled->isNumber()) ? scaled->asDouble() : p.find("value")->asDouble();
            points_.push_back(
                {{p.find("beat")->asDouble(), v, shape ? *shape : model::PointShape::Linear,
                  p.find("tension")->asDouble()},
                 p.find("base")->asDouble(),
                 static_cast<int>(p.find("line")->asInt())});
            include(v);
        }
        const double margin = std::max(unit_ == "dB" ? .5 : 2., (ceiling_ - floor_) * .12);
        floor_ -= margin;
        ceiling_ += margin;
        return;
    }
    if (!check.find("outline")) return;
    beats_ = check.find("length")->asDouble();
    if (const auto* edits = check.find("edits"); edits && edits->find("period"))
        beats_ = std::max(1. / 960, edits->find("period")->asDouble());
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
        if (e.find("by_hand")) beats_ = std::max(beats_, at + e.find("length")->asDouble());
        notes_.push_back({static_cast<int>(e.find("event")->asInt()),
                          static_cast<int>(e.find("line")->asInt()), pitch, voice, at,
                          at + e.find("length")->asDouble(), name, std::min(1.f, gain * 3)});
    }
    voices_ = static_cast<int>(voices.size());
    more_ = check.find("events")->asInt() > static_cast<std::int64_t>(notes_.size());
}

void MusicPhrase::setPending(bool waiting) {
    if (waiting_ == waiting) return;
    waiting_ = waiting;
    hover_ = -1;
    invalidate();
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

void MusicPhrase::setSelectedEvent(int event) {
    if (selected_ == event) return;
    selected_ = event;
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
    if (waiting_) return -1;
    float distance = 1e9f;
    if (!points_.empty()) {
        for (std::size_t i = 0; i < points_.size(); ++i) {
            const auto& p = points_[i].value;
            const auto at = anchor(p.pos, p.value);
            const auto d = std::hypot(point.x - at.x, point.y - at.y);
            if (d < distance && d < 9) {
                distance = d;
                nearest = static_cast<int>(i);
            }
        }
        return nearest;
    }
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
    if (waiting_) return "Checking changes…";
    if (!points_.empty()) {
        if (note < 0) return "Click a point to find its line";
        const auto& p = points_[note];
        return reading(p.base) + "  →  " + reading(p.value.value) + "    Line " +
               std::to_string(p.line);
    }
    if (note < 0) return more_ ? "First 1024 events" : "Click a note to hear it and find its line";
    const auto& n = notes_[note];
    constexpr const char* names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                     "F#", "G",  "G#", "A",  "A#", "B"};
    return (n.name.empty() ? std::string() : n.name + "    ") + names[n.pitch % 12] +
           std::to_string(n.pitch / 12 - 1) +
           (n.line ? "    Line " + std::to_string(n.line) : "    Piano roll");
}

std::string MusicPhrase::reading(double v) const {
    return music_ui::number(v, 4) + (unit_ == "%" ? "%" : " " + unit_);
}

ui::Point MusicPhrase::anchor(double beat, double value) const {
    const auto b = bounds();
    return {
        b.x + kInset + (b.w - 2 * kInset) * static_cast<float>(beat / beats_),
        b.y + kTop +
            (b.h - kTop - kBottom) * static_cast<float>((ceiling_ - value) / (ceiling_ - floor_))};
}

void MusicPhrase::drawCurve(ui::Canvas& c) const {
    const auto& theme = c.theme();
    const auto ink = theme.color("track-teal");
    const auto quiet = theme.color("ink-quiet").withAlpha(.8f);
    const auto frame = theme.color("well");
    // The dotted trace belongs to the underlying envelope even when
    // the drawing has only two knots. One source period is shown.
    for (std::size_t i = 0; i < profile_.size(); i += 2) {
        const double b = beats_ * double(i) / double(profile_.size() - 1);
        c.fillCircle(anchor(b, profile_[i]), 1.05f, quiet);
    }
    auto clock = [&](double beat) { return tempo_ ? tempo_->secondsAt(origin_ + beat) : beat; };
    auto last = anchor(0, points_.front().value.value);
    for (std::size_t i = 0; i < points_.size(); ++i) {
        const auto& p = points_[i].value;
        const auto a = anchor(p.pos, p.value);
        if (i == 0)
            c.line(last, a, ink, 2);
        else {
            const auto& prev = points_[i - 1].value;
            if (prev.shape == model::PointShape::Square) {
                c.line(last, {a.x, last.y}, ink, 2);
                c.line({a.x, last.y}, a, ink, 2);
            } else {
                const auto from = clock(prev.pos), to = clock(p.pos);
                const auto n = std::max(1, static_cast<int>(std::ceil((a.x - last.x) / 3)));
                for (int step = 1; step <= n; ++step) {
                    const double beat = std::lerp(prev.pos, p.pos, double(step) / n);
                    const auto t = to == from ? 1. : (clock(beat) - from) / (to - from);
                    const auto point =
                        anchor(beat, std::lerp(prev.value, p.value,
                                               model::shapeCurve(prev.shape, prev.tension, t)));
                    c.line(last, point, ink, 2);
                    last = point;
                }
            }
        }
        last = a;
    }
    c.line(last, anchor(beats_, points_.back().value.value), ink, 2);
    for (std::size_t i = 0; i < points_.size(); ++i) {
        const auto& p = points_[i];
        const auto a = anchor(p.value.pos, p.value.value);
        const bool active = static_cast<int>(i) == hover_ || p.line == line_;
        const float r = active ? 4.f : points_.size() > 48 ? 1.75f : 3.5f;
        c.fillCircle(a, r + 1.3f, frame);
        c.fillCircle(a, r, active ? theme.color("ink") : ink);
    }
}

void MusicPhrase::paint(ui::Canvas& c) {
    const auto b = bounds();
    const auto& theme = c.theme();
    const auto quiet = theme.color("ink-quiet");
    c.fillRound(b, 5, theme.color("well"));
    if (notes_.empty() && points_.empty()) {
        c.text(b,
               instrument_ ? "Try the instrument on the keyboard, or add notes with play()"
                           : "Notes appear here when the score is ready",
               ui::Font::Ui, 12, quiet, ui::kCenter | ui::kMiddle);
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
    if (!points_.empty()) drawCurve(c);
    for (int i = 0; i < static_cast<int>(notes_.size()); ++i) {
        const auto& n = notes_[i];
        const auto r = bar(n);
        auto color = theme.color(kVoices[static_cast<std::size_t>(n.voice) % std::size(kVoices)]);
        if (!n.line) color = theme.color("track-orange");
        const bool active = head_ >= n.start && head_ < n.end;
        if (i == hover_)
            color = theme.color("ink");
        else if (active)
            color = theme.color("accent");
        c.fillRound(r, 2, color.withAlpha(.40f + .4f * n.level));
        c.fillRound({r.x, r.y, std::min(5.f, r.w), r.h}, 2, color);
        if ((n.line && line_ == n.line) || !n.line || i == hover_) c.strokeRound(r, 2, color);
    }
    // Outside the bar and over its neighbours: a line's highlight is on the edge.
    if (audio_ && selected_ > 0)
        for (const auto& n : notes_) {
            if (n.number != selected_) continue;
            const auto r = bar(n);
            c.strokeRound({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, 4, theme.color("ink"), 1.5f);
            break;
        }
    if (waiting_) c.fillRound(b, 5, theme.color("well").withAlpha(.34f));
    if (head_ >= 0 && head_ < beats_) {
        const float x = x0 + width * static_cast<float>(head_ / beats_);
        c.line({x, b.y + kTop - 4}, {x, b.bottom() - 7}, theme.color("ink"), 1.5f);
    }
}

void MusicPhrase::onHover(bool hovered) {
    if (!hovered && hover_ != -1) {
        hover_ = -1;
        invalidate();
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
    if (e.type == Type::Down && e.button == 1 && note >= 0 && onListen) {
        if (!points_.empty())
            onListen(0, points_[note].line);
        else
            onListen(notes_[note].number, notes_[note].line);
    } else if (e.type == Type::Down && e.button == 3 && note >= 0 && audio_ && points_.empty() &&
               onInspect) {
        onInspect(notes_[note].number, notes_[note].line);
    }
    return true;
}

ui::Hint MusicPhrase::hintAt(ui::Point point) const {
    const int note = hit(point);
    auto text = caption(note);
    if (note >= 0 && audio_ && points_.empty() && onInspect)
        text += "    Right-click to look inside";
    return {std::move(text), {}};
}

std::string MusicPhrase::valueText() const {
    return std::to_string(points_.empty() ? notes_.size() : points_.size());
}

}  // namespace supple::gui
