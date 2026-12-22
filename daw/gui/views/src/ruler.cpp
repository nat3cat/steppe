// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "ruler.h"

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "supple/model/context.h"
#include "supple/ui/canvas.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/theme.h"
#include "supple/views/chord_field.h"
#include "supple/views/launcher.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"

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

std::string meterText(const time::MeterChange& m) {
    return std::to_string(m.numerator) + "/" + std::to_string(m.denominator);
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

// The next free "Region n" or "Marker n".
template <typename Map>
std::string nextName(const Map& map, const std::string& stem) {
    for (std::size_t n = map.size() + 1;; ++n) {
        const std::string name = stem + " " + std::to_string(n);
        bool taken = false;
        for (const auto& entry : map) taken = taken || entry.value->name == name;
        if (!taken) return name;
    }
}

}  // namespace

void Ruler::addRegion() {
    if (view_.loopEnd() <= view_.loopStart()) return;
    auto args = json::Value::object({{"start", view_.session().timeMap->beatAt(view_.loopStart())},
                                     {"end", view_.session().timeMap->beatAt(view_.loopEnd())}});
    execute("region.add", std::move(args));
}

ui::Cursor Ruler::cursorAt(ui::Point p) const {
    switch (drag_) {
        case Drag::LoopLeft:
        case Drag::LoopRight:
        case Drag::RegionLeft:
        case Drag::RegionRight:
            return ui::Cursor::ResizeHorizontal;
        case Drag::LoopMove:
        case Drag::RegionMove:
        case Drag::Marker:
        case Drag::Chord:
        case Drag::Key:
        case Drag::Tempo:
        case Drag::Meter:
            return moved_ ? ui::Cursor::Move : ui::Cursor::Arrow;
        case Drag::LoopNew:
            return ui::Cursor::Arrow;
        case Drag::None:
            break;
    }
    const RulerRows& rows = view_.rulerRows();
    const float y = p.y - bounds().y;
    if (y < 0 || y >= rows.tempoTop()) return ui::Cursor::Arrow;
    const bool punch = y >= rows.beat;
    const double start = punch ? view_.punchStart() : view_.loopStart();
    const double end = punch ? view_.punchEnd() : view_.loopEnd();
    if (end <= start) return ui::Cursor::Arrow;
    return std::abs(p.x - view_.xAt(start)) <= kRangeEdge ||
                   std::abs(p.x - view_.xAt(end)) <= kRangeEdge
               ? ui::Cursor::ResizeHorizontal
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
    const model::Session& s = view_.session();
    const time::TimeMap& tm = *s.timeMap;
    const double pps = view_.viewport().pixelsPerSecond;
    const float x0 = bounds().x, x1 = bounds().right();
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

    const ui::Color ink = t.color("ink");
    const ui::Color quiet = t.color("ink-quiet");
    const ui::Color faint = t.color("ink-faint");
    const double t0 = view_.timeAt(x0), t1 = view_.timeAt(x1);

    // The loop range shades the whole ruler, with a bar along the top.
    const bool loopDrag = isLoop();
    const bool loopGhost = loopDrag && !punch_ && moved_;
    const double loopStart = loopGhost ? tm.secondsAt(draftStart_) : view_.loopStart();
    const double loopEnd = loopGhost ? tm.secondsAt(draftEnd_) : view_.loopEnd();
    if (loopEnd > loopStart) {
        const float lx0 = std::max(x0, view_.xAt(loopStart));
        const float lx1 = std::min(x1, view_.xAt(loopEnd));
        if (lx1 > lx0) {
            c.fillRect({lx0, bounds().y, lx1 - lx0, bounds().h},
                       t.color("accent").withAlpha(view_.loopEnabled() ? 0.12f : 0.06f));
            c.fillRect({lx0, bounds().y, lx1 - lx0, 3}, t.color("accent"));
        }
    }

    // The punch range: a record-coloured band in the time row, with a bar
    // along its foot (drag in the time row to set it).
    const bool punchDrag = loopDrag && punch_;
    const double punchStart = punchDrag && moved_ ? tm.secondsAt(draftStart_) : view_.punchStart();
    const double punchEnd = punchDrag && moved_ ? tm.secondsAt(draftEnd_) : view_.punchEnd();
    if (punchEnd > punchStart) {
        const float px0 = std::max(x0, view_.xAt(punchStart));
        const float px1 = std::min(x1, view_.xAt(punchEnd));
        if (px1 > px0) {
            const ui::Color rec = t.color("armed");
            c.fillRect({px0, timeRow.y, px1 - px0, timeRow.h - 1},
                       rec.withAlpha(view_.punchEnabled() ? 0.22f : 0.08f));
            c.fillRect({px0, timeRow.bottom() - 3, px1 - px0, 2},
                       rec.withAlpha(view_.punchEnabled() ? 1.0f : 0.45f));
        }
    }

    // Bars and beats. Bar and beat labels share one row, so they share one
    // "last label" tracker: a label is placed only when the previous one's
    // width plus the gap has passed (never two labels touching).
    const float captionSize = t.type("caption");
    const double pxPerBeat = 60.0 / tm.bpmAt(tm.beatAt(t0)) * pps;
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
        c.fillRect({x, beatRow.bottom() - height, 1, height},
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
        c.text({x + 5, beatRow.y, w + 2, beatRow.h - 4}, label, font, size, bar ? ink : quiet);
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

    // Time. The step coarsens as the zoom goes out and the format follows
    // it (m:ss from 1 s up, m:ss.s below), so no two labels can touch.
    const float timeSize = t.type("micro");
    const double step = timeStepFor(c, pps, timeSize);
    const int decimals = step >= 1.0 ? 0 : 1;
    float lastTimeX = -1e9f, lastTimeW = 0;
    for (double ts = std::floor(t0 / step) * step; ts <= t1; ts += step) {
        const float x = view_.xAt(ts);
        if (x < x0 - 1) continue;
        if (x > x1) break;
        const std::string label = formatTime(ts, decimals);
        const float w = c.textWidth(label, ui::Font::Mono, timeSize);
        if (lastTimeX > -1e8f && x - lastTimeX < lastTimeW + kLabelGap) continue;
        c.fillRect({x, timeRow.bottom() - 5, 1, 5}, quiet);
        c.text({x + 5, timeRow.y, w + 4, timeRow.h}, label, ui::Font::Mono, timeSize, quiet,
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

    // Tempo points and meter changes as flags; one being dragged is drawn
    // in the focus colour where it would land.
    const bool tempoGhost = drag_ == Drag::Tempo && moved_;
    for (const time::TempoPoint& p : tm.tempo()) {
        const bool ghost = tempoGhost && p.beat == originalStart_;
        const float x = view_.xAt(tm.secondsAt(ghost ? draftStart_ : p.beat));
        if (x < x0 - 1 || x > x1) continue;
        const ui::Color col = t.color(ghost ? "focus" : "buss");
        c.fillRect({std::round(x), tempoRow.y + 1, 2, tempoRow.h / 2 - 1}, col);
        c.text({x + 5, tempoRow.y, 54, tempoRow.h / 2}, formatBpm(p.bpm), ui::Font::MonoBold,
               t.type("caption"), col);
    }
    const bool meterGhost = drag_ == Drag::Meter && moved_;
    for (const time::MeterChange& m : tm.meter()) {
        const bool ghost = meterGhost && m.bar == static_cast<int>(originalStart_);
        const double beat =
            ghost ? meterRest().beatOfBar(static_cast<int>(draftStart_)) : tm.beatOfBar(m.bar);
        const float x = view_.xAt(tm.secondsAt(beat));
        if (x < x0 - 1 || x > x1) continue;
        const float y = tempoRow.y + tempoRow.h / 2.0f;
        const ui::Color col = t.color(ghost ? "focus" : "master");
        c.fillRect({std::round(x), y, 2, tempoRow.h / 2 - 1}, col);
        c.text({x + 5, y, 54, tempoRow.h / 2.0f}, meterText(m), ui::Font::Mono, t.type("caption"),
               col, ui::kLeft | ui::kMiddle);
    }
    paintKeys(c, tempoRow);
    paintKeyGhost(c, tempoRow);

    // Regions on their own row, markers below it.
    for (const auto& e : s.regions) {
        const model::Region& rg = *e.value;
        const bool ghost = isRegion() && moved_ && id_ == e.id;
        const double a = atSeconds(tm, ghost ? draftStart_ : rg.start, rg.timebase);
        const double b = atSeconds(tm, ghost ? draftEnd_ : rg.end, rg.timebase);
        const float rx0 = std::max(x0, view_.xAt(a)), rx1 = std::min(x1, view_.xAt(b));
        if (rx1 <= rx0) continue;
        const auto col = parseColor(rg.color, t.color("accent"));
        const auto strip = t.color("panel").toward(col, ghost ? 0.24f : 0.45f);
        const ui::Rect band{rx0, regionRow.y, rx1 - rx0, regionRow.h};
        c.fillRound(band, 2, strip);
        c.fillRect({rx0, band.y, std::min(3.f, band.w), band.h}, col);
        c.fillRect({rx0, band.bottom() - 1, band.w, 1}, col);
        if (band.w > 24)
            c.text({rx0 + 7, band.y, band.w - 10, band.h}, rg.name, ui::Font::UiBold,
                   t.type("caption"), t.on(strip));
    }
    if (rows.chord > 0) paintChords(c, chordRow);
    for (const auto& e : s.markers) {
        const model::Marker& mk = *e.value;
        const bool ghost = drag_ == Drag::Marker && moved_ && id_ == e.id;
        const float x = view_.xAt(atSeconds(tm, ghost ? draftStart_ : mk.pos, mk.timebase));
        if (x < x0 - 1 || x > x1) continue;
        const ui::Color col =
            parseColor(mk.color, t.color("accent")).withAlpha(ghost ? 0.6f : 1.0f);
        const float y = markRow.y + 3;
        c.fillRect({std::round(x), y, 1, markRow.h - 3}, col);
        c.fillPath({{x, y}, {x + 9, y}, {x + 6, y + 3}, {x + 9, y + 6}, {x, y + 6}}, col);
        c.text({x + 12, markRow.y, 105, markRow.h}, mk.name, ui::Font::UiBold, t.type("caption"),
               quiet);
    }
    c.restore();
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

void Ruler::keyField(double beat, const std::string& text, ui::Point at) {
    if (!root()) return;
    ui::openTextPrompt(
        *root(),
        {.id = "ruler-key",
         .text = text,
         .anchor = {at.x, at.y, 1, 1},
         .submit = [this, beat](const std::string& typed) {
             const auto parts = splitKeyText(typed);
             if (!parts) {
                 if (callbacks.onError)
                     callbacks.onError(Error("key.text", "'" + typed + "' is not a key", "",
                                             "a tonic and a scale: Eb major, F# dorian"));
                 return false;
             }
             return execute("key.set",
                            json::Value::object(
                                {{"at", beat}, {"tonic", parts->first}, {"scale", parts->second}}));
         }});
}

std::string Ruler::keyTextAt(double beat) const {
    const model::Session& s = view_.session();
    if (const auto id = model::keyPointAt(s, beat))
        if (const model::ContextPoint* p = s.context.find(*id)) return model::keyWords(*p);
    return "C major";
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

void Ruler::chordField(double beat, ui::Point at) {
    if (!root()) return;
    openChordField(*root(),
                   {[this]() -> const model::Session& { return view_.session(); },
                    [this](const std::string& command, json::Value args) {
                        return execute(command, std::move(args));
                    },
                    [this](double b) { return view_.xAt(view_.session().timeMap->secondsAt(b)); }},
                   beat, at);
}

double Ruler::positionAt(double seconds, bool free) const {
    const auto& tm = *view_.session().timeMap;
    double beat = tm.beatAt(std::max(0.0, seconds));
    if (!free) {
        const double grid = view_.gestures().gridBeats();
        beat = std::round(beat / grid) * grid;
    }
    return timebase_ == model::Timebase::Time ? tm.secondsAt(beat) : beat;
}

bool Ruler::execute(const std::string& command, json::Value args) {
    if (!callbacks.run) return false;
    auto result = callbacks.run(command, std::move(args));
    if (!result && callbacks.onError) callbacks.onError(result.error());
    return static_cast<bool>(result);
}

bool Ruler::contextMenu(ui::Point at) {
    if (!root()) return true;
    const auto& s = view_.session();
    const auto& tm = *s.timeMap;
    const float y = at.y - bounds().y;
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, std::function<void()> run, bool allowed = true) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.run = std::move(run);
        m.enabled = allowed;
        items.push_back(std::move(m));
    };
    const RulerRows& rows = view_.rulerRows();
    const float tempoTop = rows.tempoTop();
    // What the creation rows leave out: one the item's own row already
    // offers (Change key… on a key flag, Edit chord… on a chord's name).
    // On a chord's name a key change starts at its beat; inside a chord's
    // cell, the chord can end where the pointer is (No chord from here).
    bool onKey = false, onChord = false, onTempo = false, onMeter = false;
    std::optional<double> keyBeat, unchordAt;
    // The loop (bars) and punch (time) rows.
    if (y < tempoTop) {
        const double ls = view_.loopStart(), le = view_.loopEnd();
        const double ps = view_.punchStart(), pe = view_.punchEnd();
        add(
            view_.loopEnabled() ? "Loop off" : "Loop on",
            [this, on = !view_.loopEnabled()] { setRange(false, std::nullopt, on); }, le > ls);
        add(
            view_.punchEnabled() ? "Punch off" : "Punch on",
            [this, on = !view_.punchEnabled()] { setRange(true, std::nullopt, on); }, pe > ps);
        add(
            "Punch range = loop range", [this, ls, le] { setRange(true, std::pair{ls, le}, true); },
            le > ls);
        add(
            "Loop range = punch range",
            [this, ps, pe] { setRange(false, std::pair{ps, pe}, view_.loopEnabled()); }, pe > ps);
        add("Delete loop", [this] { clearRange(false); }, le > ls);
        add("Delete punch", [this] { clearRange(true); }, pe > ps);
        add(
            "Delete loop and punch",
            [this] {
                clearRange(false);
                clearRange(true);
            },
            le > ls || pe > ps);
    }
    if (y >= tempoTop && y < tempoTop + rows.tempo / 2.0f) {
        if (const time::TempoPoint* hit = tempoAt(at.x)) {
            onTempo = true;
            add("Edit tempo\u2026",
                [this, beat = hit->beat, bpm = hit->bpm, at] { bpmField(beat, bpm, at); });
            add(
                "Delete tempo change", [this, beat = hit->beat] { removeTempo(beat); },
                hit->beat > 0);
        }
    } else if (y >= tempoTop && y < tempoTop + rows.tempo) {
        // The meter half: a key change's flag, else a meter change's; and a
        // key change can start at the beat under the pointer.
        const KeyFlag* key = keyFlagAt(at);
        onKey = key != nullptr;
        if (key) {
            add("Change key\u2026",
                [this, beat = key->beat, text = key->text, at] { keyField(beat, text, at); });
            add("Delete key change", [this, beat = key->beat] {
                auto args = json::Value::object({{"at", beat}});
                execute("key.remove", std::move(args));
            });
        }
        if (const time::MeterChange* m = key ? nullptr : meterAtX(at.x)) {
            onMeter = true;
            add("Edit meter\u2026", [this, bar = m->bar, at] { meterField(bar, at); });
            add(
                "Delete meter change",
                [this, bar = m->bar] {
                    auto args = json::Value::object({{"bar", static_cast<std::int64_t>(bar)}});
                    execute("timesig.remove", std::move(args));
                },
                m->bar > 1);
        }
    } else if (y >= rows.chordTop() && y < rows.markerTop()) {
        // The chord row: the chord under the pointer (its cell runs to the
        // next chord point); inside a cell, away from its name, it can
        // end there (a "no chord" point).
        const ChordCell* hit = nullptr;
        for (const ChordCell& cell : chordCells)
            if (cell.label.x <= at.x) hit = &cell;
        if (hit && hit->label.contains(at)) {
            onChord = true;
            keyBeat = hit->beat;
            add("Edit chord\u2026", [this, beat = hit->beat, at] { chordField(beat, at); });
            add("Delete chord", [this, beat = hit->beat] {
                auto args = json::Value::object({{"at", beat}});
                execute("chord.remove", std::move(args));
            });
        } else if (hit && !hit->symbol.empty()) {
            unchordAt = gridBeat(at.x);
        }
    } else if (y >= rows.regionTop() && y < rows.chordTop()) {
        for (const auto& entry : s.regions) {
            const auto& rg = *entry.value;
            const float left = view_.xAt(atSeconds(tm, rg.start, rg.timebase));
            const float right = view_.xAt(atSeconds(tm, rg.end, rg.timebase));
            if (at.x < left - 5 || at.x > right + 5) continue;
            add("Rename region\u2026",
                [this, id = entry.id, name = rg.name, at] { rename("region", id, name, at); });
            add("Delete region", [this, id = entry.id] { remove("region", id); });
            // A section's items as a new launcher scene (scene.capture);
            // a refusal names what is in the way.
            if (rg.section)
                add("Capture as scene", [this, id = entry.id] {
                    auto args = json::Value::object({{"region", id.str()}});
                    if (!callbacks.run) return;
                    // Its refusal names what is in the way, as the pane's do;
                    // a route the capture cannot copy is a note (ADR-0096 M5).
                    const model::Session before = view_.session();
                    auto r = callbacks.run("scene.capture", std::move(args));
                    if (!r && callbacks.onError)
                        callbacks.onError(objectNames(
                            before, modulationRefusal(before, "scene.capture", r.error())));
                    if (r)
                        if (const auto& notice = view_.launcherCallbacks().onNotice)
                            if (const std::string mod = modulationNote(before, "scene.capture", *r);
                                !mod.empty())
                                notice(mod);
                });
            break;
        }
    } else if (y >= rows.markerTop()) {
        std::optional<model::Id> hit;
        std::string name;
        float distance = 1e9f;
        for (const auto& entry : s.markers) {
            const auto& mk = *entry.value;
            const float x = view_.xAt(atSeconds(tm, mk.pos, mk.timebase));
            const float d = std::abs(at.x - x);
            if (at.x >= x - 5 && at.x <= x + 98 && d < distance) {
                hit = entry.id;
                name = mk.name;
                distance = d;
            }
        }
        if (hit) {
            add("Rename marker\u2026",
                [this, id = *hit, name, at] { rename("marker", id, name, at); });
            add("Delete marker", [this, id = *hit] { remove("marker", id); });
        }
    }
    if (y >= tempoTop) {
        if (!items.empty()) items.push_back(ui::MenuItem::divider());
        const double beat = gridBeat(at.x);
        if (!onChord) add("Add chord here\u2026", [this, beat, at] { chordField(beat, at); });
        if (unchordAt)
            add("No chord from here", [this, beat = *unchordAt] {
                auto args = json::Value::object({{"at", beat}, {"symbol", ""}});
                execute("chord.set", std::move(args));
            });
        if (!onKey)
            add("Key change here\u2026",
                [this, beat = keyBeat.value_or(beat), at] { keyField(beat, keyTextAt(beat), at); });
        if (!onTempo)
            add("Tempo change here\u2026",
                [this, beat, at] { bpmField(beat, view_.session().timeMap->bpmAt(beat), at); });
        if (!onMeter)
            add("Meter change here\u2026",
                [this, bar = tm.barBeat(tm.beatAt(std::max(0.0, view_.timeAt(at.x)))).bar, at] {
                    meterField(bar, at);
                });
        add("Add region here\u2026", [this, x = at.x, at] { regionField(x, at); });
        add("Add marker here\u2026", [this, beat, at] { markerField(beat, at); });
    }
    if (items.empty()) return true;
    ui::openMenu(*this, "ruler.menu", std::move(items), {at.x, at.y, 1, 1});
    return true;
}

void Ruler::nameField(const std::string& id, std::string name, ui::Point at,
                      std::function<bool(const std::string&)> submit) {
    if (!root()) return;
    ui::openTextPrompt(*root(), {.id = id,
                                 .text = std::move(name),
                                 .anchor = {at.x, at.y, 1, 1},
                                 .width = 240,
                                 .submit = std::move(submit)});
}

void Ruler::markerField(double beat, ui::Point at) {
    nameField("ruler-marker-name", nextName(view_.session().markers, "Marker"), at,
              [this, beat](const std::string& name) {
                  auto args = json::Value::object({{"pos", beat}});
                  if (!name.empty()) args["name"] = name;
                  return execute("marker.add", std::move(args));
              });
}

void Ruler::regionField(float x, ui::Point at) {
    const auto& tm = *view_.session().timeMap;
    const double seconds = std::max(0.0, view_.timeAt(x));
    double start = 0, end = 0;
    if (view_.loopEnd() > view_.loopStart() && seconds >= view_.loopStart() &&
        seconds < view_.loopEnd()) {
        start = tm.beatAt(view_.loopStart());
        end = tm.beatAt(view_.loopEnd());
    } else {
        const int bar = tm.barBeat(tm.beatAt(seconds)).bar;
        start = tm.beatOfBar(bar);
        end = tm.beatOfBar(bar + kNewRegionBars);
    }
    nameField("ruler-region-name", nextName(view_.session().regions, "Region"), at,
              [this, start, end](const std::string& name) {
                  auto args = json::Value::object({{"start", start}, {"end", end}});
                  if (!name.empty()) args["name"] = name;
                  return execute("region.add", std::move(args));
              });
}

void Ruler::setRange(bool punch, std::optional<std::pair<double, double>> range, bool on) {
    json::Value args = json::Value::object();
    if (range) {
        args["start_seconds"] = range->first;
        args["end_seconds"] = range->second;
    }
    args["enabled"] = on;
    if (!execute(punch ? "transport.punch" : "transport.loop", std::move(args))) return;
    const double start = range ? range->first : punch ? view_.punchStart() : view_.loopStart();
    const double end = range ? range->second : punch ? view_.punchEnd() : view_.loopEnd();
    if (punch)
        view_.setPunchRange(start, end, on);
    else
        view_.setLoopRange(start, end, on);
}

void Ruler::clearRange(bool punch) {
    auto args = json::Value::object({{"clear", true}});
    if (!execute(punch ? "transport.punch" : "transport.loop", std::move(args))) return;
    if (punch)
        view_.setPunchRange(0, 0, false);
    else
        view_.setLoopRange(0, 0, false);
}

bool Ruler::removeTempo(double beat) {
    json::Value points = json::Value::array();
    for (const auto& p : view_.session().timeMap->tempo()) {
        if (p.beat == beat) continue;
        points.push_back(json::Value::object(
            {{"beat", p.beat}, {"bpm", p.bpm}, {"ramp", p.shape == time::TempoShape::Ramp}}));
    }
    auto args = json::Value::object({{"points", std::move(points)}});
    return execute("tempo.set", std::move(args));
}

bool Ruler::setRamp(double beat, bool ramp) {
    json::Value points = json::Value::array();
    for (const auto& p : view_.session().timeMap->tempo()) {
        points.push_back(json::Value::object(
            {{"beat", p.beat},
             {"bpm", p.bpm},
             {"ramp", p.beat == beat ? ramp : p.shape == time::TempoShape::Ramp}}));
    }
    auto args = json::Value::object({{"points", std::move(points)}});
    return execute("tempo.set", std::move(args));
}

bool Ruler::tempo(double beat, double bpm) {
    // Inserting into a ramp splits it without changing its trajectory.
    bool ramp = false;
    for (const auto& p : view_.session().timeMap->tempo()) {
        if (p.beat > beat) break;
        ramp = p.shape == time::TempoShape::Ramp;
    }
    json::Value points = json::Value::array();
    bool inserted = false;
    for (const auto& p : view_.session().timeMap->tempo()) {
        if (!inserted && p.beat >= beat) {
            auto point = json::Value::object({{"beat", beat}, {"bpm", bpm}, {"ramp", ramp}});
            points.push_back(std::move(point));
            inserted = true;
        }
        if (p.beat == beat) continue;
        points.push_back(json::Value::object(
            {{"beat", p.beat}, {"bpm", p.bpm}, {"ramp", p.shape == time::TempoShape::Ramp}}));
    }
    if (!inserted) {
        points.push_back(json::Value::object({{"beat", beat}, {"bpm", bpm}, {"ramp", ramp}}));
    }
    auto args = json::Value::object({{"points", std::move(points)}});
    return execute("tempo.set", std::move(args));
}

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

const time::MeterChange* Ruler::meterAtX(float x) const {
    const auto& tm = *view_.session().timeMap;
    for (const time::MeterChange& m : tm.meter()) {
        const float mx = view_.xAt(tm.secondsAt(tm.beatOfBar(m.bar)));
        if (x >= mx - 5 && x <= mx + 40) return &m;
    }
    return nullptr;
}

void Ruler::bpmField(double beat, double bpm, ui::Point at) {
    if (!root()) return;
    auto submit = [this, beat](const std::string& text) {
        char* end = nullptr;
        const double typed = std::strtod(text.c_str(), &end);
        while (end && std::isspace(static_cast<unsigned char>(*end))) ++end;
        if (end == text.c_str() || (end && *end) || !std::isfinite(typed) || typed < 1 ||
            typed > 1000) {
            if (callbacks.onError)
                callbacks.onError(
                    Error("tempo.bpm", "BPM must be between 1 and 1000", "/bpm", "enter a number"));
            return false;
        }
        return tempo(beat, typed);
    };
    ui::openTextPrompt(*root(), {.id = "ruler-bpm",
                                 .text = json::formatDouble(bpm),
                                 .anchor = {at.x, at.y, 1, 1},
                                 .width = 140,
                                 .submit = std::move(submit)});
}

void Ruler::meterField(int bar, ui::Point at) {
    if (!root()) return;
    const time::MeterChange now = view_.session().timeMap->meterAt(bar);
    auto submit = [this, bar](const std::string& text) {
        return execute("timesig.set", json::Value::object({{"bar", static_cast<std::int64_t>(bar)},
                                                           {"meter", text}}));
    };
    ui::openTextPrompt(*root(), {.id = "ruler-meter",
                                 .text = meterText(now),
                                 .anchor = {at.x, at.y, 1, 1},
                                 .width = 100,
                                 .submit = std::move(submit)});
}

bool Ruler::moveTempo(double from, double to) {
    const auto& points = view_.session().timeMap->tempo();
    const auto moved = std::find_if(points.begin(), points.end(),
                                    [from](const time::TempoPoint& p) { return p.beat == from; });
    if (moved == points.end() || from <= 0 || to <= 0 || from == to) return false;
    std::vector<time::TempoPoint> next;
    for (const auto& p : points)
        if (p.beat != from && p.beat != to) next.push_back(p);
    time::TempoPoint placed = *moved;
    placed.beat = to;
    next.insert(std::upper_bound(next.begin(), next.end(), to,
                                 [](double b, const time::TempoPoint& p) { return b < p.beat; }),
                placed);
    json::Value list = json::Value::array();
    for (const auto& p : next) {
        list.push_back(json::Value::object(
            {{"beat", p.beat}, {"bpm", p.bpm}, {"ramp", p.shape == time::TempoShape::Ramp}}));
    }
    auto args = json::Value::object({{"points", std::move(list)}});
    return execute("tempo.set", std::move(args));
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

bool Ruler::moveMeter(int from, int to) {
    const auto& tm = *view_.session().timeMap;
    const auto& meters = tm.meter();
    const auto moved = std::find_if(meters.begin(), meters.end(),
                                    [from](const time::MeterChange& m) { return m.bar == from; });
    if (moved == meters.end() || from <= 1 || to <= 1 || from == to) return false;
    json::Value remove = json::Value::object();
    remove["command"] = "timesig.remove";
    remove["args"] = json::Value::object();
    remove["args"]["bar"] = static_cast<std::int64_t>(from);
    json::Value set = json::Value::object();
    set["command"] = "timesig.set";
    set["args"] = json::Value::object();
    set["args"]["bar"] = static_cast<std::int64_t>(to);
    set["args"]["meter"] = meterText(*moved);
    json::Value steps = json::Value::array();
    steps.push_back(std::move(remove));
    steps.push_back(std::move(set));
    auto args = json::Value::object({{"label", "Move meter change"}, {"steps", std::move(steps)}});
    return execute("batch", std::move(args));
}

bool Ruler::handle(const ui::PointerEvent& e) {
    if (e.type == ui::PointerEvent::Type::Cancel) {
        drag_ = Drag::None;
        moved_ = false;
        invalidate();
        return true;
    }
    if (e.type == ui::PointerEvent::Type::Wheel) return false;
    if (e.type == ui::PointerEvent::Type::Down && e.button == 3 && bounds().contains(e.pos))
        return contextMenu(e.pos);
    if (e.type == ui::PointerEvent::Type::Down) {
        if (e.button != 1 || !bounds().contains(e.pos)) return false;
        pressSeconds_ = view_.timeAt(e.pos.x);
        moved_ = false;
        drag_ = Drag::None;
        timebase_ = model::Timebase::Beats;
        const auto& s = view_.session();
        const auto& tm = *s.timeMap;
        const float y = e.pos.y - bounds().y;
        const RulerRows& rows = view_.rulerRows();
        const bool free = (e.mods & ui::kShift) != 0;
        punch_ = false;
        (void)markerMods(e.mods);  // a marker or region press drags by these modifiers
        if (y < rows.tempoTop()) {
            // The bars row sets the loop range, the time row the punch range.
            punch_ = y >= rows.beat;
            const double rangeStart = punch_ ? view_.punchStart() : view_.loopStart();
            const double rangeEnd = punch_ ? view_.punchEnd() : view_.loopEnd();
            originalStart_ = tm.beatAt(rangeStart);
            originalEnd_ = tm.beatAt(rangeEnd);
            loopEnabled_ = punch_ ? view_.punchEnabled() : view_.loopEnabled();
            const float left = view_.xAt(rangeStart), right = view_.xAt(rangeEnd);
            drag_ = Drag::LoopNew;
            if (originalEnd_ > originalStart_) {
                if (std::abs(e.pos.x - left) <= kRangeEdge)
                    drag_ = Drag::LoopLeft;
                else if (std::abs(e.pos.x - right) <= kRangeEdge)
                    drag_ = Drag::LoopRight;
                else if (e.pos.x > left && e.pos.x < right)
                    drag_ = Drag::LoopMove;
            }
            if (drag_ == Drag::LoopNew) originalStart_ = originalEnd_ = position(e.pos.x, free);
        } else if (y < rows.regionTop() && y >= rows.tempoTop() + rows.tempo / 2.0f &&
                   e.clicks == 1 && keyFlagAt(e.pos)) {
            // A key change's flag drags it to another beat (key.set {to}).
            originalStart_ = originalEnd_ = keyFlagAt(e.pos)->beat;
            drag_ = Drag::Key;
        } else if (y < rows.regionTop() && y >= rows.tempoTop() + rows.tempo / 2.0f) {
            // The meter half: a double-click edits the key change or the meter
            // change under the pointer; a drag moves a meter change after bar
            // 1's to another bar. New ones start from the menu.
            const time::MeterChange* meter = meterAtX(e.pos.x);
            if (e.clicks == 1) {
                if (meter && meter->bar > 1) {
                    originalStart_ = originalEnd_ = meter->bar;
                    drag_ = Drag::Meter;
                }
            } else if (e.clicks == 2) {
                if (const KeyFlag* key = keyFlagAt(e.pos))
                    keyField(key->beat, key->text, e.pos);
                else if (meter)
                    meterField(meter->bar, e.pos);
                return true;
            }
        } else if (y < rows.regionTop()) {
            // The tempo half: a double-click edits the point under the
            // pointer, Alt+click toggles its ramp, a drag moves one after the
            // first to another beat. New ones start from the menu.
            const time::TempoPoint* hit = tempoAt(e.pos.x);
            if (e.clicks == 1 &&
                view_.gestures().mouse.behaviour("ruler.tempo", e.mods) == "toggle_ramp") {
                if (hit) setRamp(hit->beat, hit->shape != time::TempoShape::Ramp);
                return true;
            }
            if (e.clicks == 2) {
                if (hit) bpmField(hit->beat, hit->bpm, e.pos);
                return true;
            }
            if (e.clicks == 1 && hit && hit->beat > 0) {
                originalStart_ = originalEnd_ = hit->beat;
                drag_ = Drag::Tempo;
            }
        } else if (y >= rows.chordTop() && y < rows.markerTop()) {
            // A chord's cell or a no-chord tick: a drag moves it (Alt: a copy);
            // a double-click inside a chord past its start ends it there (No
            // chord from here). Chords start, and are edited, from the menu.
            if (const ChordCell* cell = chordAt(e.pos)) {
                if (e.clicks == 2) {
                    const double beat = gridBeat(e.pos.x);
                    if (!cell->symbol.empty() && beat > cell->beat && beat < cell->end) {
                        auto args = json::Value::object({{"at", beat}, {"symbol", ""}});
                        execute("chord.set", std::move(args));
                    }
                    return true;
                }
                originalStart_ = originalEnd_ = cell->beat;
                drag_ = Drag::Chord;
                copy_ = (e.mods & ui::kAlt) != 0;
                copySymbol_ = cell->symbol;
            }
        } else if (y < rows.chordTop()) {
            for (const auto& entry : s.regions) {
                const auto& rg = *entry.value;
                const float left = view_.xAt(atSeconds(tm, rg.start, rg.timebase));
                const float right = view_.xAt(atSeconds(tm, rg.end, rg.timebase));
                if (e.pos.x < left - 5 || e.pos.x > right + 5) continue;
                id_ = entry.id;
                if (markerMods(e.mods) == "remove") {
                    auto args = json::Value::object({{"id", id_.str()}});
                    execute("region.remove", std::move(args));
                    return true;
                }
                if (e.clicks == 2) {
                    rename("region", id_, rg.name, e.pos);
                    return true;
                }
                timebase_ = rg.timebase;
                originalStart_ = rg.start;
                originalEnd_ = rg.end;
                drag_ = std::abs(e.pos.x - left) <= 5    ? Drag::RegionLeft
                        : std::abs(e.pos.x - right) <= 5 ? Drag::RegionRight
                                                         : Drag::RegionMove;
                break;
            }
        } else {
            const model::Marker* hit = nullptr;
            float distance = 1e9f;
            for (const auto& entry : s.markers) {
                const auto& mk = *entry.value;
                const float x = view_.xAt(atSeconds(tm, mk.pos, mk.timebase));
                const float d = std::abs(e.pos.x - x);
                if (e.pos.x >= x - 5 && e.pos.x <= x + 98 && d < distance) {
                    id_ = entry.id;
                    hit = &mk;
                    distance = d;
                }
            }
            if (hit) {
                const auto& mk = *hit;
                if (markerMods(e.mods) == "remove") {
                    auto args = json::Value::object({{"id", id_.str()}});
                    execute("marker.remove", std::move(args));
                    return true;
                }
                if (e.clicks == 2) {
                    rename("marker", id_, mk.name, e.pos);
                    return true;
                }
                timebase_ = mk.timebase;
                originalStart_ = originalEnd_ = mk.pos;
                drag_ = Drag::Marker;
            }
        }
        draftStart_ = originalStart_;
        draftEnd_ = originalEnd_;
        return true;
    }
    if (drag_ == Drag::None) return false;
    if (e.type == ui::PointerEvent::Type::Move || e.type == ui::PointerEvent::Type::Up) {
        moved_ = moved_ || std::abs(e.pos.x - view_.xAt(pressSeconds_)) >= 3;
        if (moved_) {
            const bool ranged = drag_ == Drag::LoopNew || drag_ == Drag::LoopLeft ||
                                drag_ == Drag::LoopRight || drag_ == Drag::LoopMove;
            const bool free = ranged ? (e.mods & ui::kShift) != 0 : markerFree_;
            const double at = position(e.pos.x, free);
            const double raw = position(e.pos.x, true) - positionAt(pressSeconds_, true);
            draftStart_ = originalStart_;
            draftEnd_ = originalEnd_;
            if (drag_ == Drag::LoopNew) {
                draftStart_ = std::min(originalStart_, at);
                draftEnd_ = std::max(originalStart_, at);
            } else if (drag_ == Drag::LoopLeft) {  // the edges may meet: no range
                draftStart_ = std::min(at, originalEnd_);
            } else if (drag_ == Drag::LoopRight) {
                draftEnd_ = std::max(at, originalStart_);
            } else if (drag_ == Drag::RegionLeft) {
                draftStart_ = std::min(at, originalEnd_ - std::min(1e-6, originalEnd_ / 2));
            } else if (drag_ == Drag::RegionRight) {
                draftEnd_ = std::max(at, originalStart_ + 1e-6);
            } else if (drag_ == Drag::Meter) {  // whole bars, after bar 1
                draftStart_ = draftEnd_ = meterBarAt(e.pos.x);
            } else if (drag_ == Drag::Tempo) {  // after the first point, never onto it
                const double grid = view_.gestures().gridBeats();
                double beat = originalStart_ + raw;
                if (!free) beat = std::round(beat / grid) * grid;
                draftStart_ = draftEnd_ = beat > 0 ? beat : grid;
            } else {
                const auto& tm = *view_.session().timeMap;
                double start = std::max(0.0, originalStart_ + raw);
                if (!free) {
                    const double grid = view_.gestures().gridBeats();
                    double beat = timebase_ == model::Timebase::Time ? tm.beatAt(start) : start;
                    beat = std::round(beat / grid) * grid;
                    start = timebase_ == model::Timebase::Time ? tm.secondsAt(beat) : beat;
                }
                draftStart_ = start;
                draftEnd_ = start + originalEnd_ - originalStart_;
            }
            invalidate();
        }
        if (e.type == ui::PointerEvent::Type::Up && e.button == 1) {
            json::Value args = json::Value::object();
            if (!moved_ && isLoop()) {
                args["seconds"] = std::max(0.0, pressSeconds_);
                execute("transport.seek", std::move(args));
            } else if (moved_ && isLoop() && draftEnd_ > draftStart_) {
                const auto& tm = *view_.session().timeMap;
                const double start = tm.secondsAt(draftStart_), end = tm.secondsAt(draftEnd_);
                args["start_seconds"] = start;
                args["end_seconds"] = end;
                // A new punch range turns punch on: it is set to be used.
                const bool on = punch_ ? (loopEnabled_ || drag_ == Drag::LoopNew) : loopEnabled_;
                args["enabled"] = on;
                if (execute(punch_ ? "transport.punch" : "transport.loop", std::move(args))) {
                    if (punch_)
                        view_.setPunchRange(start, end, on);
                    else
                        view_.setLoopRange(start, end, on);
                }
            } else if (moved_ && (drag_ == Drag::LoopLeft || drag_ == Drag::LoopRight)) {
                clearRange(punch_);  // an edge dragged onto the other: the range is gone
            } else if (moved_ && drag_ == Drag::Chord && draftStart_ != originalStart_) {
                if (copy_) {  // Alt: the same chord again where it is dropped
                    args["at"] = draftStart_;
                    args["symbol"] = copySymbol_;
                } else {
                    args["at"] = originalStart_;
                    args["to"] = draftStart_;
                }
                execute("chord.set", std::move(args));
            } else if (moved_ && drag_ == Drag::Tempo && draftStart_ != originalStart_) {
                moveTempo(originalStart_, draftStart_);
            } else if (moved_ && drag_ == Drag::Meter && draftStart_ != originalStart_) {
                moveMeter(static_cast<int>(originalStart_), static_cast<int>(draftStart_));
            } else if (moved_ && drag_ == Drag::Key && draftStart_ != originalStart_) {
                args["at"] = originalStart_;
                args["to"] = draftStart_;
                execute("key.set", std::move(args));
            } else if (moved_ && (drag_ == Drag::Marker || isRegion()) &&
                       (draftStart_ != originalStart_ || draftEnd_ != originalEnd_)) {
                args["id"] = id_.str();
                if (drag_ == Drag::Marker)
                    args["pos"] = draftStart_;
                else {
                    args["start"] = draftStart_;
                    args["end"] = draftEnd_;
                }
                execute(drag_ == Drag::Marker ? "marker.set" : "region.set", std::move(args));
            }
            drag_ = Drag::None;
            invalidate();
        }
        return true;
    }
    return false;
}

}  // namespace supple::views
