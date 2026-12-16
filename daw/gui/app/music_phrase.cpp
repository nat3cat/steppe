// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_phrase.h"

#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <tuple>
#include "music_widgets.h"
#include "supple/model/env_shape.h"
#include "supple/model/schemas.h"
#include "supple/ui/root.h"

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
    focusable = false;
    order_.clear();
    controller_.clear();
    points_.clear();
    profile_.clear();
    tempo_ = std::move(tempo);
    more_ = waiting_ = false;
    instrument_ = check.find("instruments") && check.find("instruments")->size() > 0;
    audio_ = music_ui::str(check, "kind") == "audio";
    hover_ = -1;
    selected_ = 0;
    wordEvents_.clear();
    wordCaption_.clear();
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
        notes_.push_back(
            {static_cast<int>(e.find("event")->asInt()), static_cast<int>(e.find("line")->asInt()),
             pitch, voice, at, at + e.find("length")->asDouble(),
             at + (e.find("ring") ? e.find("ring")->asDouble() : e.find("length")->asDouble()),
             name, std::min(1.f, gain * 3)});
        if (const auto* word = e.find("word"))
            notes_.back().turns = "    (" + word->asString() + ")";
        if (const auto* turns = e.find("turn")) notes_.back().turns += music_ui::turnText(*turns);
    }
    focusable = audio_ && !notes_.empty();
    if (focusable) {
        order_.resize(notes_.size());
        std::iota(order_.begin(), order_.end(), std::size_t{0});
        std::sort(order_.begin(), order_.end(), [&](auto a, auto b) {
            const auto& x = notes_[a];
            const auto& y = notes_[b];
            return std::tie(x.start, x.pitch, x.number) < std::tie(y.start, y.pitch, y.number);
        });
    }
    voices_ = static_cast<int>(voices.size());
    more_ = check.find("events")->asInt() > static_cast<std::int64_t>(notes_.size());
}

void MusicPhrase::setMidiLane(const json::Value& report, const json::Value* lane) {
    controller_.clear();
    hover_ = -1;
    invalidate();
    const auto* points = report.find("midi_outline");
    if (!lane || !points) return;
    const auto id = music_ui::str(*lane, "id");
    byHand_ = music_ui::str(*lane, "owner") == "played";
    bend_ = id.ends_with(":bend");
    std::size_t count = 0;
    std::string kind;
    std::int64_t number = -1;
    for (const auto& c : points->asArray()) {
        if (music_ui::str(c, "lane") != id) continue;
        const auto tag = music_ui::str(c, "kind");
        const auto n = c.find("number")->asInt();
        if (kind.empty()) {
            kind = tag;
            number = n;
        }
        // A bank plus a program or a fine pair is one edit but not one
        // seven-bit curve. Never join different messages with a line.
        if (tag != kind || n != number) {
            controller_.clear();
            return;
        }
        ++count;
        const auto beat = c.find("beat")->asDouble();
        if (beat >= 0 && beat < beats_)
            controller_.push_back({beat, static_cast<int>(c.find("value")->asInt())});
    }
    cropped_ = count < static_cast<std::size_t>(lane->find("events")->asInt());
}

void MusicPhrase::drawController(ui::Canvas& c) const {
    const auto b = bounds();
    const float left = b.x + kInset, width = b.w - 2 * kInset;
    const float bottom = b.bottom() - 7, top = bottom - 19;
    const auto& theme = c.theme();
    const auto color = theme.color(byHand_ ? "track-orange" : "track-teal");
    c.fillRound({left, top - 3, width, bottom - top + 6}, 2, theme.color("rule").withAlpha(.35f));
    if (bend_) c.line({left, top + 9.5f}, {left + width, top + 9.5f}, theme.color("ink-faint"));
    auto x = [&](double beat) { return left + width * static_cast<float>(beat / beats_); };
    auto y = [&](int v) {
        const float value =
            bend_ ? static_cast<float>(v + 8192) / 16383.f : static_cast<float>(v) / 127.f;
        return bottom - (bottom - top) * std::clamp(value, 0.f, 1.f);
    };
    for (std::size_t i = 0; i < controller_.size(); ++i) {
        const auto& v = controller_[i];
        const float a = x(v.beat), level = y(v.value);
        const bool last = i + 1 == controller_.size();
        const float end = last ? (cropped_ ? a : left + width) : x(controller_[i + 1].beat);
        if (end > a) {
            c.fillRect({a, level, end - a, bottom - level}, color.withAlpha(.18f));
            c.line({a, level}, {end, level}, color, 1.6f);
        }
        if (!last) c.line({end, level}, {end, y(controller_[i + 1].value)}, color, 1.4f);
        if (controller_.size() < 48 || !i || last) c.fillCircle({a, level}, 2.4f, color);
    }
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
    wordEvents_.clear();
    wordCaption_.clear();
    invalidate();
}

void MusicPhrase::setWordEvents(std::vector<int> events, std::string caption) {
    if (wordEvents_ == events && wordCaption_ == caption) return;
    wordCaption_ = std::move(caption);
    wordEvents_ = std::move(events);
    invalidate();
}

ui::Rect MusicPhrase::bar(const Note& note) const {
    const auto b = bounds();
    const float width = b.w - 2 * kInset;
    const float height = b.h - kTop - kBottom - (controller_.empty() ? 0.f : 29.f);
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
           (n.line ? "    Line " + std::to_string(n.line) : "    Piano roll") +
           (n.heldUntil > n.end ? "    Pedal to beat " + music_ui::number(n.heldUntil, 4) : "") +
           n.turns;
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
               instrument_ ? "Try the instrument on the keyboard below its name"
                           : "Notes appear here when the score is ready",
               ui::Font::Ui, 12, quiet, ui::kCenter | ui::kMiddle);
        return;
    }
    const float width = b.w - 2 * kInset;
    const float x0 = b.x + kInset;
    auto title = caption(hover_);
    if (focused()) {
        c.strokeRound(b, 5, theme.color("accent"));
        title = "← →  Hear notes    ·    Space  As written";
        if (selected_ > 0 && wordCaption_.empty()) {
            for (std::size_t i = 0; i < notes_.size(); ++i)
                if (notes_[i].number == selected_) title = caption(static_cast<int>(i));
        }
    }
    if (!wordCaption_.empty() && (focused() || hover_ < 0 || notes_[hover_].number == selected_)) {
        title = wordCaption_;
        const auto outside =
            wordEvents_.end() - std::upper_bound(wordEvents_.begin(), wordEvents_.end(),
                                                 static_cast<int>(notes_.size()));
        if (outside) title += "    ·    " + std::to_string(outside) + " outside this view";
    }
    const float reserve = std::max(275.f, c.textWidth(title, ui::Font::Ui, 12) + kInset + 40.f);
    double stride = 1;
    while (beats_ / stride > std::max(1., static_cast<double>(width) / 32)) stride *= 2;
    for (double at = 0; at < beats_; at += stride) {
        const float x = x0 + width * static_cast<float>(at / beats_);
        c.line({x, b.y + kTop - 4}, {x, b.bottom() - kBottom + 3}, theme.color("rule"));
        if (x < b.x + b.w - reserve)
            c.text({x, b.y + 2, 36, 18}, std::to_string(static_cast<int>(at) + 1), ui::Font::Mono,
                   11, quiet);
    }
    c.text({x0, b.y + 2, width, 18}, title, ui::Font::Ui, 12,
           hover_ >= 0 ? theme.color("ink") : quiet, ui::kRight | ui::kMiddle);
    if (!points_.empty()) drawCurve(c);
    if (!controller_.empty()) drawController(c);
    for (int i = 0; i < static_cast<int>(notes_.size()); ++i) {
        const auto& n = notes_[i];
        const auto r = bar(n);
        auto color = theme.color(kVoices[static_cast<std::size_t>(n.voice) % std::size(kVoices)]);
        if (!n.line) color = theme.color("track-orange");
        const bool active = head_ >= n.start && head_ < n.heldUntil;
        if (i == hover_)
            color = theme.color("ink");
        else if (active)
            color = theme.color("accent");
        if (n.heldUntil > n.end) {
            const auto end = x0 + width * static_cast<float>(std::min(1., n.heldUntil / beats_));
            const auto mid = r.y + r.h / 2;
            if (end > r.right()) c.line({r.right(), mid}, {end, mid}, color.withAlpha(.8f), 2.f);
        }
        c.fillRound(r, 2, color.withAlpha(.40f + .4f * n.level));
        c.fillRound({r.x, r.y, std::min(5.f, r.w), r.h}, 2, color);
        if ((n.line && line_ == n.line) || !n.line || i == hover_) c.strokeRound(r, 2, color);
    }
    // Outside the bar and over its neighbours: a line's highlight is on the edge.
    if (selected_ > 0)
        for (const auto& n : notes_) {
            const bool here = n.number == selected_;
            if (!here && !std::binary_search(wordEvents_.begin(), wordEvents_.end(), n.number))
                continue;
            const auto r = bar(n);
            c.strokeRound({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, 4,
                          theme.color(here ? "ink" : "accent"), 1.5f);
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

// A chord or a unison can cover another note completely. Visit every
// visible strike, left to right, bottom to top and then in score order.
bool MusicPhrase::onKey(const ui::KeyEvent& e) {
    if (!enabled || !focusable || waiting_ || e.mods || order_.empty() || !onListen) return false;
    if (e.key == SDLK_UP || e.key == SDLK_DOWN) {
        return selected_ && onWord && onWord(e.key == SDLK_UP ? 1 : -1);
    }
    const bool next = e.key == SDLK_RIGHT;
    const bool previous = e.key == SDLK_LEFT;
    if (!next && !previous && e.key != SDLK_SPACE && e.key != SDLK_RETURN && e.key != SDLK_KP_ENTER)
        return false;
    auto at = std::find_if(order_.begin(), order_.end(),
                           [&](std::size_t i) { return notes_[i].number == selected_; });
    if (at == order_.end())
        at = previous ? order_.end() - 1 : order_.begin();
    else if (next && at + 1 != order_.end())
        ++at;
    else if (previous && at != order_.begin())
        --at;
    else if (next || previous || e.repeat)
        return true;
    const auto& n = notes_[*at];
    setSelectedEvent(n.number);
    onListen(n.number, n.line);
    if (root()) root()->focus(this);
    return true;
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
    if (!waiting_ && !controller_.empty() && point.y >= bounds().bottom() - 29) {
        const auto b = bounds();
        const auto at = beats_ * static_cast<double>((point.x - b.x - kInset) /
                                                     std::max(1.f, b.w - 2 * kInset));
        const auto next =
            std::upper_bound(controller_.begin(), controller_.end(), at,
                             [](double beat, const ControlPoint& c) { return beat < c.beat; });
        if (next == controller_.begin()) return {"No controller value yet", {}};
        if (cropped_ && next == controller_.end())
            return {"Only the first 1024 MIDI changes are shown", {}};
        const auto& value = *std::prev(next);
        return {"Value " + std::to_string(value.value) + "    From beat " +
                    music_ui::number(value.beat, 6),
                {}};
    }
    const int note = hit(point);
    auto text = caption(note);
    if (note >= 0 && !wordCaption_.empty() &&
        (notes_[note].number == selected_ ||
         std::binary_search(wordEvents_.begin(), wordEvents_.end(), notes_[note].number)))
        text += "    " + wordCaption_;
    if (note >= 0 && audio_ && points_.empty() && onInspect)
        text += "    Right-click to look inside";
    return {std::move(text), {}};
}

std::string MusicPhrase::valueText() const {
    return std::to_string(points_.empty() ? notes_.size() : points_.size());
}

}  // namespace supple::gui
