// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "ruler.h"

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "supple/model/context.h"
#include "supple/ui/canvas.h"
#include "supple/ui/root.h"
#include "supple/ui/theme.h"
#include "supple/views/chord_field.h"

namespace supple::views {
namespace {

constexpr float kRangeEdge = 5;  // px beside a loop or punch range's end that drag it

constexpr float kMinBeatLabelPx = 62;
// The breathing space every pair of ruler labels keeps (design units).
constexpr float kLabelGap = 12;

// m:ss (decimals 0) or m:ss.s (decimals 1): the format coarsens with the
// step, so a label always states exactly where its tick is.
std::string formatTime(double seconds, int decimals) {
    if (seconds < 0) seconds = 0;
    const auto totalMs = std::llround(seconds * 1000.0);
    const int minutes = static_cast<int>(totalMs / 60000);
    const int rest = static_cast<int>(totalMs % 60000);
    char buf[32];
    if (decimals <= 0)
        std::snprintf(buf, sizeof buf, "%d:%02d", minutes, rest / 1000);
    else
        std::snprintf(buf, sizeof buf, "%d:%02d.%d", minutes, rest / 1000, (rest % 1000) / 100);
    return buf;
}

std::string formatBpm(double bpm) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%.4g", bpm);
    return buf;
}

ui::Color parseColor(const std::string& text, ui::Color fallback) {
    return ui::parseColor(text).value_or(fallback);
}

// The finest nice time interval whose labels clear the previous one by the
// label's own width plus the gap at `pps`.
double timeStepFor(const ui::Canvas& c, double pps, float fontSize) {
    static const double steps[] = {0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800};
    for (double s : steps) {
        const float w = c.textWidth(formatTime(0, s >= 1.0 ? 0 : 1), ui::Font::Mono, fontSize);
        if (s * pps >= static_cast<double>(w + kLabelGap)) return s;
    }
    return steps[sizeof(steps) / sizeof(steps[0]) - 1];
}

}  // namespace

std::string meterText(const time::MeterChange& m) {
    return std::to_string(m.numerator) + "/" + std::to_string(m.denominator);
}

void Ruler::addRegion() {
    if (view_.loopEnd() <= view_.loopStart()) return;
    auto args = json::Value::object({{"start", view_.session().timeMap->beatAt(view_.loopStart())},
                                     {"end", view_.session().timeMap->beatAt(view_.loopEnd())}});
    execute("region.add", std::move(args));
}

ui::Cursor Ruler::cursorAt(ui::Point p) const {
    switch (drag_) {
        case Drag::None:
            break;
        case Drag::LoopLeft:
        case Drag::LoopRight:
        case Drag::RegionLeft:
        case Drag::RegionRight:
            return ui::Cursor::ResizeHorizontal;
        case Drag::LoopNew:
            return ui::Cursor::Arrow;
        default:
            return moved_ ? ui::Cursor::Move : ui::Cursor::Arrow;
    }
    const Row row = rowAt(p.y);
    if (p.y < bounds().y || (row != Row::Loop && row != Row::Punch)) return ui::Cursor::Arrow;
    const Drag end = rangeHit(p.x, rangeOf(row == Row::Punch));
    return end == Drag::LoopLeft || end == Drag::LoopRight ? ui::Cursor::ResizeHorizontal
                                                           : ui::Cursor::Arrow;
}

bool Ruler::onKey(const ui::KeyEvent& e) {
    if (e.key != SDLK_ESCAPE || drag_ == Drag::None) return false;
    drag_ = Drag::None;
    if (root()) root()->capture(nullptr);
    invalidate();
    return true;
}

void Ruler::paint(ui::Canvas& c) {
    stats = {};
    const ui::Theme& t = c.theme();
    const float x0 = bounds().x;
    const RulerRows& rows = view_.rulerRows();
    const ui::Rect beatRow{x0, bounds().y, bounds().w, rows.beat};
    const ui::Rect timeRow{x0, bounds().y + rows.beat, bounds().w, rows.time};
    const ui::Rect tempoRow{x0, timeRow.bottom(), bounds().w, rows.tempo};
    const ui::Rect regionRow{x0, tempoRow.bottom(), bounds().w, rows.region};
    const ui::Rect chordRow{x0, regionRow.bottom(), bounds().w, rows.chord};
    const ui::Rect markRow{x0, chordRow.bottom(), bounds().w,
                           std::max(0.0f, bounds().bottom() - chordRow.bottom() - 1)};
    c.fillRect(bounds(), t.color("panel"));
    c.fillRect(beatRow, t.color("deck"));
    c.fillRect(timeRow, t.color("chrome"));
    c.fillRect(regionRow, t.color("lane-alt"));
    c.fillRect({x0, bounds().bottom() - 1, bounds().w, 1}, t.color("key-edge"));
    for (const auto& row : {timeRow, tempoRow})
        c.fillRect({row.x, row.bottom() - 1, row.w, 1}, t.color("rule").withAlpha(0.6f));
    // Labels near the right edge run past it: keep them out of the panel beside.
    c.save();
    c.clip(bounds());

    paintLoop(c);
    paintPunch(c, timeRow);
    paintBars(c, beatRow);
    paintTime(c, timeRow);
    paintTempo(c, tempoRow);
    paintKeys(c, tempoRow);
    paintKeyGhost(c, tempoRow);
    paintRegions(c, regionRow);
    if (rows.chord > 0) paintChords(c, chordRow);
    paintMarkers(c, markRow);
    c.restore();
}

// The loop range shades the whole ruler, with a bar along the top.
void Ruler::paintLoop(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const time::TimeMap& tm = *view_.session().timeMap;
    const float x0 = bounds().x, x1 = bounds().right();
    const bool ghost = isLoop(drag_) && !punch_ && moved_;
    const double start = ghost ? tm.secondsAt(draftStart_) : view_.loopStart();
    const double end = ghost ? tm.secondsAt(draftEnd_) : view_.loopEnd();
    if (end > start) {
        const float left = std::max(x0, view_.xAt(start));
        const float right = std::min(x1, view_.xAt(end));
        if (right > left) {
            c.fillRect({left, bounds().y, right - left, bounds().h},
                       t.color("accent").withAlpha(view_.loopEnabled() ? 0.12f : 0.06f));
            c.fillRect({left, bounds().y, right - left, 3}, t.color("accent"));
        }
    }
}

// The punch range: a record-coloured band in the time row, with a bar
// along its foot (drag in the time row to set it).
void Ruler::paintPunch(ui::Canvas& c, const ui::Rect& row) {
    const ui::Theme& t = c.theme();
    const time::TimeMap& tm = *view_.session().timeMap;
    const float x0 = bounds().x, x1 = bounds().right();
    const bool ghost = isLoop(drag_) && punch_ && moved_;
    const double start = ghost ? tm.secondsAt(draftStart_) : view_.punchStart();
    const double end = ghost ? tm.secondsAt(draftEnd_) : view_.punchEnd();
    if (end > start) {
        const float left = std::max(x0, view_.xAt(start));
        const float right = std::min(x1, view_.xAt(end));
        if (right > left) {
            const ui::Color rec = t.color("armed");
            c.fillRect({left, row.y, right - left, row.h - 1},
                       rec.withAlpha(view_.punchEnabled() ? 0.22f : 0.08f));
            c.fillRect({left, row.bottom() - 3, right - left, 2},
                       rec.withAlpha(view_.punchEnabled() ? 1.0f : 0.45f));
        }
    }
}

// Bars and beats. Bar and beat labels share one row, so they share one
// "last label" tracker: a label is placed only when the previous one's
// width plus the gap has passed (never two labels touching).
void Ruler::paintBars(ui::Canvas& c, const ui::Rect& row) {
    const ui::Theme& t = c.theme();
    const time::TimeMap& tm = *view_.session().timeMap;
    const float x0 = bounds().x, x1 = bounds().right();
    const ui::Color ink = t.color("ink"), quiet = t.color("ink-quiet"),
                    faint = t.color("ink-faint");
    const float captionSize = t.type("caption");
    const double pxPerBeat =
        60.0 / tm.bpmAt(tm.beatAt(view_.timeAt(x0))) * view_.viewport().pixelsPerSecond;
    const bool beatLabels = pxPerBeat >= static_cast<double>(kMinBeatLabelPx);
    const bool digital = t.design() == ui::Design::Ion;
    const auto numberFont = digital ? ui::Font::MonoBold : ui::Font::UiBold;
    const auto numberSize = t.type("body") - 1;
    // Reserve at least three digits to keep the phrase stable while
    // scrolling through a change in the number of digits.
    const auto& grid = view_.lanes().grid();
    const int last = grid.ticks.empty() ? 1 : grid.ticks.back().bar;
    const std::string digits(std::to_string(std::max(100, last)).size(), '8');
    const float widest = c.textWidth(digits + (beatLabels ? ".1" : ""), numberFont, numberSize);
    int stride = grid.stride;
    while (stride < (1 << 28) &&
           static_cast<float>(stride / grid.stride) * grid.narrowest < widest + kLabelGap)
        stride *= 2;
    float lastLabelX = -1e9f, lastLabelW = 0;
    for (const auto& tick : grid.ticks) {
        const auto x = std::round(tick.x);
        if (x < x0 - 1 || x > x1) continue;
        const bool bar = tick.beat == 1 && !tick.sub;
        const bool phrase = bar && (tick.bar - 1) % 4 == 0;
        const float height = tick.sub ? 4 : bar ? 10 : 6;
        c.fillRect({x, row.bottom() - height, 1, height},
                   phrase ? ink
                   : bar  ? quiet
                          : faint.withAlpha(tick.sub ? 0.5f : 0.76f));
        if (tick.sub) {
            ++stats.subTicks;
            continue;
        }
        if (bar ? (tick.bar - 1) % stride != 0 : !beatLabels || stride > 1) continue;
        const std::string label =
            std::to_string(tick.bar) + (beatLabels ? "." + std::to_string(tick.beat) : "");
        const auto font = bar ? numberFont : ui::Font::Mono;
        const float size = bar ? numberSize : captionSize;
        const auto w = c.textWidth(label, font, size);
        if (x - lastLabelX < lastLabelW + kLabelGap) continue;
        c.text({x + 5, row.y, w + 2, row.h - 4}, label, font, size, bar ? ink : quiet);
        if (lastLabelX > -1e8f) {
            const auto gap = x - lastLabelX;
            stats.minBarLabelGap = std::min(stats.minBarLabelGap, gap);
            stats.minBarSlack = std::min(stats.minBarSlack, gap - lastLabelW - kLabelGap);
        }
        ++(bar ? stats.barLabels : stats.beatLabels);
        if (bar) stats.labelledBars.push_back(tick.bar);
        lastLabelX = x;
        lastLabelW = w;
    }
}

// Time. The step coarsens as the zoom goes out and the format follows
// it (m:ss from 1 s up, m:ss.s below), so no two labels can touch.
void Ruler::paintTime(ui::Canvas& c, const ui::Rect& row) {
    const ui::Theme& t = c.theme();
    const float x0 = bounds().x, x1 = bounds().right();
    const float timeSize = t.type("micro");
    const double step = timeStepFor(c, view_.viewport().pixelsPerSecond, timeSize);
    const int decimals = step >= 1.0 ? 0 : 1;
    const double last = view_.timeAt(x1);
    const ui::Color quiet = t.color("ink-quiet");
    float lastTimeX = -1e9f, lastTimeW = 0;
    for (double ts = std::floor(view_.timeAt(x0) / step) * step; ts <= last; ts += step) {
        const float x = view_.xAt(ts);
        if (x < x0 - 1) continue;
        if (x > x1) break;
        const std::string label = formatTime(ts, decimals);
        const float w = c.textWidth(label, ui::Font::Mono, timeSize);
        if (lastTimeX > -1e8f && x - lastTimeX < lastTimeW + kLabelGap) continue;
        c.fillRect({x, row.bottom() - 5, 1, 5}, quiet);
        c.text({x + 5, row.y, w + 4, row.h}, label, ui::Font::Mono, timeSize, quiet,
               ui::kLeft | ui::kMiddle);
        ++stats.timeLabels;
        if (lastTimeX > -1e8f) {
            const float gap = x - lastTimeX;
            stats.minTimeLabelGap = std::min(stats.minTimeLabelGap, gap);
            stats.minTimeSlack = std::min(stats.minTimeSlack, gap - lastTimeW - kLabelGap);
        }
        lastTimeX = x;
        lastTimeW = w;
    }
}

// Tempo points and meter changes as flags; one being dragged is drawn
// in the focus colour where it would land.
void Ruler::paintTempo(ui::Canvas& c, const ui::Rect& row) {
    const ui::Theme& t = c.theme();
    const time::TimeMap& tm = *view_.session().timeMap;
    const float x0 = bounds().x, x1 = bounds().right();
    const bool tempoGhost = drag_ == Drag::Tempo && moved_;
    for (const time::TempoPoint& p : tm.tempo()) {
        const bool ghost = tempoGhost && p.beat == originalStart_;
        const float x = view_.xAt(tm.secondsAt(ghost ? draftStart_ : p.beat));
        if (x < x0 - 1 || x > x1) continue;
        const ui::Color col = t.color(ghost ? "focus" : "buss");
        c.fillRect({std::round(x), row.y + 1, 2, row.h / 2 - 1}, col);
        c.text({x + 5, row.y, 54, row.h / 2}, formatBpm(p.bpm), ui::Font::MonoBold,
               t.type("caption"), col);
    }
    const bool meterGhost = drag_ == Drag::Meter && moved_;
    for (const time::MeterChange& m : tm.meter()) {
        const bool ghost = meterGhost && m.bar == static_cast<int>(originalStart_);
        const double beat =
            ghost ? meterRest().beatOfBar(static_cast<int>(draftStart_)) : tm.beatOfBar(m.bar);
        const float x = view_.xAt(tm.secondsAt(beat));
        if (x < x0 - 1 || x > x1) continue;
        const float y = row.y + row.h / 2.0f;
        const ui::Color col = t.color(ghost ? "focus" : "master");
        c.fillRect({std::round(x), y, 2, row.h / 2 - 1}, col);
        c.text({x + 5, y, 54, row.h / 2.0f}, meterText(m), ui::Font::Mono, t.type("caption"), col,
               ui::kLeft | ui::kMiddle);
    }
}

void Ruler::paintRegions(ui::Canvas& c, const ui::Rect& row) {
    const ui::Theme& t = c.theme();
    const model::Session& s = view_.session();
    const time::TimeMap& tm = *view_.session().timeMap;
    const float x0 = bounds().x, x1 = bounds().right();
    for (const auto& e : s.regions) {
        const model::Region& rg = *e.value;
        const bool ghost = isRegion(drag_) && moved_ && id_ == e.id;
        const double a = atSeconds(tm, ghost ? draftStart_ : rg.start, rg.timebase);
        const double b = atSeconds(tm, ghost ? draftEnd_ : rg.end, rg.timebase);
        const float rx0 = std::max(x0, view_.xAt(a)), rx1 = std::min(x1, view_.xAt(b));
        if (rx1 <= rx0) continue;
        const auto col = parseColor(rg.color, t.color("accent"));
        const auto strip = t.color("panel").toward(col, ghost ? 0.24f : 0.45f);
        const ui::Rect band{rx0, row.y, rx1 - rx0, row.h};
        c.fillRound(band, 2, strip);
        c.fillRect({rx0, band.y, std::min(3.f, band.w), band.h}, col);
        c.fillRect({rx0, band.bottom() - 1, band.w, 1}, col);
        if (band.w > 24)
            c.text({rx0 + 7, band.y, band.w - 10, band.h}, rg.name, ui::Font::UiBold,
                   t.type("caption"), t.on(strip));
    }
}

void Ruler::paintMarkers(ui::Canvas& c, const ui::Rect& row) {
    const ui::Theme& t = c.theme();
    const model::Session& s = view_.session();
    const time::TimeMap& tm = *view_.session().timeMap;
    const float x0 = bounds().x, x1 = bounds().right();
    for (const auto& e : s.markers) {
        const model::Marker& mk = *e.value;
        const bool ghost = drag_ == Drag::Marker && moved_ && id_ == e.id;
        const float x = view_.xAt(atSeconds(tm, ghost ? draftStart_ : mk.pos, mk.timebase));
        if (x < x0 - 1 || x > x1) continue;
        const ui::Color col =
            parseColor(mk.color, t.color("accent")).withAlpha(ghost ? 0.6f : 1.0f);
        const float y = row.y + 3;
        c.fillRect({std::round(x), y, 1, row.h - 3}, col);
        c.fillPath({{x, y}, {x + 9, y}, {x + 6, y + 3}, {x + 9, y + 6}, {x, y + 6}}, col);
        c.text({x + 12, row.y, 105, row.h}, mk.name, ui::Font::UiBold, t.type("caption"),
               t.color("ink-quiet"));
    }
}

void Ruler::paintKeys(ui::Canvas& c, const ui::Rect& tempoRow) {
    keyFlags.clear();
    const ui::Theme& t = c.theme();
    const model::Session& s = view_.session();
    const time::TimeMap& tm = *s.timeMap;
    const auto& keys = s.contextView->keys;
    const float y = tempoRow.y + tempoRow.h / 2.0f, h = tempoRow.h / 2.0f - 1;
    const float size = t.type("caption");
    const ui::Color quiet = t.color("ink-quiet");
    const float x0 = bounds().x, x1 = bounds().right();
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const model::ContextPoint* p = s.context.find(keys[i].id);
        if (!p) continue;
        const float x = view_.xAt(tm.secondsAt(keys[i].beat));
        if (x > x1) break;
        const float next = i + 1 < keys.size() ? view_.xAt(tm.secondsAt(keys[i + 1].beat)) : x1 + 1;
        const bool held = x < x0 - 1;          // its change is left of the view
        if (held && next <= x0 + 1) continue;  // and another holds by the edge
        float textX = (held ? x0 : x) + 3, limit = x1;
        bool shared = false;
        for (const time::MeterChange& m : tm.meter()) {
            const float mx = view_.xAt(tm.secondsAt(tm.beatOfBar(m.bar)));
            if (!held && std::abs(mx - x) < 1) {
                textX += c.textWidth(meterText(m), ui::Font::Mono, size) + 9;
                shared = true;
            } else if (mx > textX - 3) {
                limit = std::min(limit, mx - 3);
            }
        }
        if (i + 1 < keys.size()) limit = std::min(limit, next - 3);
        std::string text = model::keyWords(*p);
        // Words too long for the room end in an ellipsis, or go.
        const std::string fit = c.elide(text, ui::Font::Ui, size, std::max(0.0f, limit - textX));
        const float shown = fit.empty() ? 0.0f : c.textWidth(fit, ui::Font::Ui, size);
        if (!shared && !held) c.fillRect({x, y, 1, h}, quiet);
        if (!fit.empty())
            c.text({textX, y, shown + 4, h}, fit, ui::Font::Ui, size, quiet,
                   ui::kLeft | ui::kMiddle);
        stats.keyLabels.push_back(text);
        stats.keyLabelXs.push_back(textX);
        if (held) continue;
        const float left = shared ? textX - 2 : x - 5;
        keyFlags.push_back(
            {keys[i].beat, std::move(text), {left, y, textX + std::max(shown, 8.0f) - left, h}});
    }
}

void Ruler::paintKeyGhost(ui::Canvas& c, const ui::Rect& tempoRow) {
    if (drag_ != Drag::Key || !moved_) return;
    const model::Session& s = view_.session();
    const auto id = model::keyPointAt(s, originalStart_);
    const model::ContextPoint* p = id ? s.context.find(*id) : nullptr;
    if (!p) return;
    const ui::Theme& t = c.theme();
    const float x = view_.xAt(s.timeMap->secondsAt(draftStart_));
    const float y = tempoRow.y + tempoRow.h / 2.0f, h = tempoRow.h / 2.0f - 1;
    c.fillRect({x, y, 1, h}, t.color("focus"));
    c.text({x + 3, y, 120, h}, model::keyWords(*p), ui::Font::Ui, t.type("caption"),
           t.color("focus"), ui::kLeft | ui::kMiddle);
}

void Ruler::paintChords(ui::Canvas& c, const ui::Rect& row) {
    chordCells.clear();
    const ui::Theme& t = c.theme();
    const model::Session& s = view_.session();
    const time::TimeMap& tm = *s.timeMap;
    struct Shown {
        double beat;
        const model::ContextPoint* point;
        bool ghost;
    };
    std::vector<Shown> shown;
    for (const auto& entry : s.contextView->chords)
        if (const model::ContextPoint* p = s.context.find(entry.id)) {
            const bool ghost = drag_ == Drag::Chord && moved_ && entry.beat == originalStart_;
            if (ghost && copy_) shown.push_back({entry.beat, p, false});  // it stays
            shown.push_back({ghost ? draftStart_ : entry.beat, p, ghost});
        }
    std::stable_sort(shown.begin(), shown.end(),
                     [](const Shown& a, const Shown& b) { return a.beat < b.beat; });
    const float size = t.type("caption");
    const float x0 = bounds().x, x1 = bounds().right();
    // The last chord holds to the project's end: the bar line after its
    // last item or section (the view's edge when it starts past that).
    const double projectEnd = tm.beatOfBar(barAfterArrangement(s));
    for (std::size_t i = 0; i < shown.size(); ++i) {
        const float x = view_.xAt(tm.secondsAt(shown[i].beat));
        if (x > x1) break;
        const float end = i + 1 < shown.size()         ? view_.xAt(tm.secondsAt(shown[i + 1].beat))
                          : projectEnd > shown[i].beat ? view_.xAt(tm.secondsAt(projectEnd))
                                                       : x1 + 2;
        const model::ContextPoint& p = *shown[i].point;
        const double endBeat = i + 1 < shown.size() ? shown[i + 1].beat : 1e300;
        const float alpha = shown[i].ghost ? 0.6f : 1.0f;
        if (p.symbol.empty()) {  // no chord from here
            c.fillRect({x, row.y + 4, 1, row.h - 8}, t.color("ink-faint").withAlpha(alpha));
            const ui::Rect tick{x - 4, row.y, 8, row.h};
            chordCells.push_back({shown[i].beat, endBeat, {}, tick, tick});
            continue;
        }
        const ui::Rect cell{x + 1, row.y + 2, std::max(0.0f, end - x - 2), row.h - 4};
        if (end >= x0) {
            c.fillRound(cell, 2, t.color("raised").withAlpha(alpha));
            c.strokeRound(cell, 2, t.color("rule").withAlpha(alpha));
            stats.chordSpans.push_back({cell.x, cell.right()});
        }
        const bool known = model::parseChordPoint(p).has_value();
        const std::string text = p.symbol + (known ? "" : "?");
        const float w = c.textWidth(text, ui::Font::Ui, size);
        // A chord that began left of the view names itself at its left
        // edge, so a held one is never a blank cell.
        const float textX = std::max(cell.x, x0) + 4;
        const float room = std::max(0.0f, cell.right() - textX - 4);
        // A name too long for its cell ends in an ellipsis, or goes.
        const std::string fit = end >= x0 ? c.elide(text, ui::Font::Ui, size, room) : "";
        if (!fit.empty()) {
            c.text({textX, row.y, room + 4, row.h}, fit, ui::Font::Ui, size,
                   t.color(known ? "ink" : "ink-quiet").withAlpha(alpha), ui::kLeft | ui::kMiddle);
            stats.chordLabels.push_back(fit);
            stats.chordLabelXs.push_back(textX);
        }
        chordCells.push_back({shown[i].beat,
                              endBeat,
                              p.symbol,
                              {x - 4, row.y, std::min(w + 12, std::max(8.0f, end - x)) + 4, row.h},
                              {x - 4, row.y, std::max(8.0f, end - x + 3), row.h}});
    }
}

Ruler::Row Ruler::rowAt(float y) const {
    const RulerRows& rows = view_.rulerRows();
    y -= bounds().y;
    if (y < rows.beat) return Row::Loop;
    if (y < rows.tempoTop()) return Row::Punch;
    if (y < rows.tempoTop() + rows.tempo / 2.0f) return Row::Tempo;
    if (y < rows.regionTop()) return Row::Meter;
    if (y < rows.chordTop()) return Row::Region;
    if (y < rows.markerTop()) return Row::Chord;
    return Row::Marker;
}

Ruler::Range Ruler::rangeOf(bool punch) const {
    if (punch) return {view_.punchStart(), view_.punchEnd(), view_.punchEnabled()};
    return {view_.loopStart(), view_.loopEnd(), view_.loopEnabled()};
}

Ruler::Drag Ruler::rangeHit(float x, const Range& range) const {
    if (range.end <= range.start) return Drag::LoopNew;
    const float left = view_.xAt(range.start), right = view_.xAt(range.end);
    if (std::abs(x - left) <= kRangeEdge) return Drag::LoopLeft;
    if (std::abs(x - right) <= kRangeEdge) return Drag::LoopRight;
    return x > left && x < right ? Drag::LoopMove : Drag::LoopNew;
}

// The closest flag's: labels overlap where changes crowd.
const time::TempoPoint* Ruler::tempoAt(float x) const {
    const auto& tm = *view_.session().timeMap;
    const time::TempoPoint* hit = nullptr;
    float distance = 1e9f;
    for (const auto& p : tm.tempo()) {
        const float px = view_.xAt(tm.secondsAt(p.beat));
        const float d = std::abs(x - px);
        if (x >= px - 5 && x <= px + 57 && d < distance) {
            hit = &p;
            distance = d;
        }
    }
    return hit;
}

const time::MeterChange* Ruler::meterAt(float x) const {
    const auto& tm = *view_.session().timeMap;
    for (const time::MeterChange& m : tm.meter()) {
        const float mx = view_.xAt(tm.secondsAt(tm.beatOfBar(m.bar)));
        if (x >= mx - 5 && x <= mx + 40) return &m;
    }
    return nullptr;
}

const Ruler::Region* Ruler::regionAt(float x) const {
    const model::Session& s = view_.session();
    for (const auto& entry : s.regions) {
        const model::Region& rg = *entry.value;
        if (x >= view_.xAt(atSeconds(*s.timeMap, rg.start, rg.timebase)) - 5 &&
            x <= view_.xAt(atSeconds(*s.timeMap, rg.end, rg.timebase)) + 5)
            return &entry;
    }
    return nullptr;
}

const Ruler::Marker* Ruler::markerAt(float x) const {
    const model::Session& s = view_.session();
    const Marker* hit = nullptr;
    float distance = 1e9f;
    for (const auto& entry : s.markers) {
        const float mx = view_.xAt(atSeconds(*s.timeMap, entry.value->pos, entry.value->timebase));
        const float d = std::abs(x - mx);
        if (x >= mx - 5 && x <= mx + 98 && d < distance) {
            hit = &entry;
            distance = d;
        }
    }
    return hit;
}

double Ruler::snapBeat(double beat) const {
    const double grid = view_.gestures().gridBeats();
    return std::round(beat / grid) * grid;
}

double Ruler::gridBeat(float x) const {
    return snapBeat(view_.session().timeMap->beatAt(std::max(0.0, view_.timeAt(x))));
}

double Ruler::positionAt(double seconds, bool free) const {
    const auto& tm = *view_.session().timeMap;
    double beat = tm.beatAt(std::max(0.0, seconds));
    if (!free) beat = snapBeat(beat);
    return timebase_ == model::Timebase::Time ? tm.secondsAt(beat) : beat;
}

time::TimeMap Ruler::meterRest() const {
    const time::TimeMap& tm = *view_.session().timeMap;
    std::vector<time::MeterChange> rest;
    for (const auto& m : tm.meter())
        if (m.bar != static_cast<int>(originalStart_)) rest.push_back(m);
    auto map = time::TimeMap::create(tm.tempo(), std::move(rest));
    return map ? std::move(*map) : tm;
}

int Ruler::meterBarAt(float x) const {
    const time::TimeMap rest = meterRest();
    const double beat = rest.beatAt(std::max(0.0, view_.timeAt(x)));
    int bar = rest.barBeat(beat).bar;
    if (beat - rest.beatOfBar(bar) > (rest.beatOfBar(bar + 1) - rest.beatOfBar(bar)) / 2) ++bar;
    return std::max(2, bar);
}

bool Ruler::handle(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    switch (e.type) {
        case T::Cancel:
            drag_ = Drag::None;
            moved_ = false;
            invalidate();
            return true;
        case T::Down:
            if (!bounds().contains(e.pos)) return false;
            if (e.button == 3) return contextMenu(e.pos);
            if (e.button != 1) return false;
            press(e);
            return true;
        case T::Move:
        case T::Up:
            if (drag_ == Drag::None) return false;
            moved_ = moved_ || std::abs(e.pos.x - view_.xAt(pressSeconds_)) >= 3;
            if (moved_) dragTo(e);
            if (e.type == T::Up) {
                const Drag held = std::exchange(drag_, Drag::None);
                drop(held);
            }
            invalidate();
            return true;
        default:
            return false;
    }
}

void Ruler::hold(Drag drag, double start, double end) {
    drag_ = drag;
    originalStart_ = draftStart_ = start;
    originalEnd_ = draftEnd_ = end;
}

// What a press takes hold of, and what a double-click or a modifier does at
// once. New changes start from the menu.
void Ruler::press(const ui::PointerEvent& e) {
    pressSeconds_ = view_.timeAt(e.pos.x);
    moved_ = false;
    drag_ = Drag::None;
    timebase_ = model::Timebase::Beats;
    const bool once = e.clicks == 1, twice = e.clicks == 2;
    const MouseMap& mouse = view_.gestures().mouse;
    free_ = mouse.behaviour("ruler.marker", e.mods) == "move_free";
    switch (rowAt(e.pos.y)) {
        case Row::Loop:
        case Row::Punch: {
            punch_ = rowAt(e.pos.y) == Row::Punch;
            const Range range = rangeOf(punch_);
            const Drag drag = rangeHit(e.pos.x, range);
            const auto& tm = *view_.session().timeMap;
            if (drag == Drag::LoopNew) {
                const double at = position(e.pos.x, (e.mods & ui::kShift) != 0);
                hold(drag, at, at);
            } else {
                hold(drag, tm.beatAt(range.start), tm.beatAt(range.end));
            }
            return;
        }
        case Row::Tempo: {
            const time::TempoPoint* hit = tempoAt(e.pos.x);
            if (!hit) return;
            if (once && mouse.behaviour("ruler.tempo", e.mods) == "toggle_ramp")
                setRamp(hit->beat, hit->shape != time::TempoShape::Ramp);
            else if (twice)
                bpmField(hit->beat, hit->bpm, e.pos);
            else if (once && hit->beat > 0)  // the first stays
                hold(Drag::Tempo, hit->beat, hit->beat);
            return;
        }
        case Row::Meter: {
            const KeyFlag* key = keyFlagAt(e.pos);
            const time::MeterChange* meter = meterAt(e.pos.x);
            if (key && once)
                hold(Drag::Key, key->beat, key->beat);
            else if (key && twice)
                keyField(key->beat, key->text, e.pos);
            else if (meter && twice)
                meterField(meter->bar, e.pos);
            else if (meter && once && meter->bar > 1)  // bar 1's stays
                hold(Drag::Meter, meter->bar, meter->bar);
            return;
        }
        case Row::Chord: {
            // A drag moves the chord (Alt: a copy); a double-click past its
            // start ends it there.
            const ChordCell* cell = chordAt(e.pos);
            if (!cell) return;
            if (!twice) {
                hold(Drag::Chord, cell->beat, cell->beat);
                copy_ = (e.mods & ui::kAlt) != 0;
                copySymbol_ = cell->symbol;
                return;
            }
            const double beat = gridBeat(e.pos.x);
            if (!cell->symbol.empty() && beat > cell->beat && beat < cell->end) endChordAt(beat);
            return;
        }
        case Row::Region:
            if (const Region* hit = regionAt(e.pos.x);
                hit && !pressNamed("region", hit->id, hit->value->name, e)) {
                const model::Region& rg = *hit->value;
                const auto& tm = *view_.session().timeMap;
                auto near = [&](double pos) {
                    return std::abs(e.pos.x - view_.xAt(atSeconds(tm, pos, rg.timebase))) <= 5;
                };
                timebase_ = rg.timebase;
                hold(near(rg.start) ? Drag::RegionLeft
                     : near(rg.end) ? Drag::RegionRight
                                    : Drag::RegionMove,
                     rg.start, rg.end);
            }
            return;
        case Row::Marker:
            if (const Marker* hit = markerAt(e.pos.x);
                hit && !pressNamed("marker", hit->id, hit->value->name, e)) {
                timebase_ = hit->value->timebase;
                hold(Drag::Marker, hit->value->pos, hit->value->pos);
            }
            return;
    }
}

// A press on a region or marker that is an edit by itself: true.
bool Ruler::pressNamed(const std::string& stem, model::Id id, const std::string& name,
                       const ui::PointerEvent& e) {
    id_ = id;
    if (view_.gestures().mouse.behaviour("ruler.marker", e.mods) == "remove")
        remove(stem, id);
    else if (e.clicks == 2)
        rename(stem, id, name, e.pos);
    else
        return false;
    return true;
}

void Ruler::dragTo(const ui::PointerEvent& e) {
    const auto& tm = *view_.session().timeMap;
    const bool free = isLoop(drag_) ? (e.mods & ui::kShift) != 0 : free_;
    const double at = position(e.pos.x, free);
    const double travel = position(e.pos.x, true) - positionAt(pressSeconds_, true);
    draftStart_ = originalStart_;
    draftEnd_ = originalEnd_;
    switch (drag_) {
        case Drag::LoopNew:
            draftStart_ = std::min(originalStart_, at);
            draftEnd_ = std::max(originalStart_, at);
            return;
        case Drag::LoopLeft:  // the edges may meet: no range
            draftStart_ = std::min(at, originalEnd_);
            return;
        case Drag::LoopRight:
            draftEnd_ = std::max(at, originalStart_);
            return;
        case Drag::RegionLeft:
            draftStart_ = std::min(at, originalEnd_ - std::min(1e-6, originalEnd_ / 2));
            return;
        case Drag::RegionRight:
            draftEnd_ = std::max(at, originalStart_ + 1e-6);
            return;
        case Drag::Meter:  // whole bars, after bar 1
            draftStart_ = draftEnd_ = meterBarAt(e.pos.x);
            return;
        case Drag::Tempo: {  // after the first point, never onto it
            double beat = originalStart_ + travel;
            if (!free) beat = snapBeat(beat);
            draftStart_ = draftEnd_ = beat > 0 ? beat : view_.gestures().gridBeats();
            return;
        }
        default: {
            const double start = std::max(0.0, originalStart_ + travel);
            draftStart_ = free ? start
                          : timebase_ == model::Timebase::Time
                              ? tm.secondsAt(snapBeat(tm.beatAt(start)))
                              : snapBeat(start);
            draftEnd_ = draftStart_ + originalEnd_ - originalStart_;
        }
    }
}

void Ruler::drop(Drag held) {
    if (!moved_) {  // a click in the ranges' rows seeks
        if (isLoop(held))
            execute("transport.seek",
                    json::Value::object({{"seconds", std::max(0.0, pressSeconds_)}}));
        return;
    }
    if (isLoop(held)) {
        if (draftEnd_ <= draftStart_) {
            // An edge dragged onto the other: the range is gone.
            if (held != Drag::LoopNew) clearRange(punch_);
            return;
        }
        const auto& tm = *view_.session().timeMap;
        // A new punch range turns punch on: it is set to be used.
        const bool on = rangeOf(punch_).enabled || (punch_ && held == Drag::LoopNew);
        setRange(punch_, std::pair{tm.secondsAt(draftStart_), tm.secondsAt(draftEnd_)}, on);
        return;
    }
    if (draftStart_ == originalStart_ && draftEnd_ == originalEnd_) return;
    switch (held) {
        case Drag::Chord:
            if (copy_)
                execute("chord.set",
                        json::Value::object({{"at", draftStart_}, {"symbol", copySymbol_}}));
            else
                execute("chord.set",
                        json::Value::object({{"at", originalStart_}, {"to", draftStart_}}));
            return;
        case Drag::Key:
            execute("key.set", json::Value::object({{"at", originalStart_}, {"to", draftStart_}}));
            return;
        case Drag::Tempo:
            moveTempo(originalStart_, draftStart_);
            return;
        case Drag::Meter:
            moveMeter(static_cast<int>(originalStart_), static_cast<int>(draftStart_));
            return;
        case Drag::Marker:
            execute("marker.set", json::Value::object({{"id", id_.str()}, {"pos", draftStart_}}));
            return;
        default:
            execute("region.set",
                    json::Value::object(
                        {{"id", id_.str()}, {"start", draftStart_}, {"end", draftEnd_}}));
    }
}

}  // namespace supple::views
