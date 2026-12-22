// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's bar and chord strip over the roll (BarStrip). Declared in
// midi_editor_internal.h.
#include "midi/midi_editor_internal.h"

#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace supple::gui::midi_editor_detail {

namespace {

constexpr float kChordRowHeight = 18;  // the strip's chord row, under the bar numbers

}  // namespace

BarStrip::BarStrip(const RollState& s, MidiEditor& editor, std::vector<int>& labelled,
                   std::vector<std::string>& chords)
    : Node("midi.bars"), s_(s), editor_(editor), labelled_(labelled), chordLabels_(chords) {
    interactive = true;
    layout.height = ui::SizeRule::fixed(kHeight);
}

void Geometry::paintPassage(ui::Canvas& c, bool ruler) const {
    if (!s.passage || area.w <= 0 || area.h <= 0) return;
    const auto left = xOf(s.passage->from), right = xOf(s.passage->to);
    if (right < area.x || left > area.right()) return;
    const auto ink = c.theme().color("focus");
    c.save();
    c.clip(area);
    c.fillRect({left, area.y, right - left, area.h}, ink.withAlpha(ruler ? .24f : .07f));
    if (ruler) c.fillRect({left, area.bottom() - 2, right - left, 2}, ink);
    for (auto x : {left, right})
        c.fillRect({x, area.y, ruler ? 2.f : 1.f, area.h}, ink.withAlpha(ruler ? 1.f : .8f));
    c.restore();
}

float BarStrip::chordX(double beat) const {
    const ui::Rect b = bounds();
    return Geometry{s_, {b.x + kKeysWidth, b.y, b.w - kKeysWidth, b.h}}.xOf(beat - s_.itemPosition);
}

ui::Hint BarStrip::hintAt(ui::Point p) const {
    const auto b = bounds();
    if (s_.audio || p.y >= b.y + kHeight) return {};
    if (s_.selected.empty())
        return {"Select notes, then drag over the bar numbers to hear a passage.", {}};
    return {s_.passage ? "A to hear the marked passage    Click the bar numbers to clear    Escape "
                         "cancels a drag"
                       : "Drag over the bar numbers to hear a passage    Alt ignores Snap",
            {}};
}

ui::Cursor BarStrip::cursorAt(ui::Point p) const {
    return !s_.audio && !s_.selected.empty() && p.y < bounds().y + kHeight &&
                   p.x >= bounds().x + kKeysWidth
               ? ui::Cursor::ResizeHorizontal
               : ui::Cursor::Arrow;
}

void BarStrip::endPassage(bool accept) {
    held_ = Held::None;
    if (auto* r = root()) {
        r->capture(nullptr);
        if (r->focused() == this) r->focus(editor_.roll());
    }
    editor_.endPassage(accept);
}

bool BarStrip::onKey(const ui::KeyEvent& e) {
    if (held_ != Held::Passage) return false;
    if (e.key == SDLK_ESCAPE) endPassage(false);
    return true;
}

bool BarStrip::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (held_ == Held::Passage) return dragPassage(e);
    if (s_.audio) return false;  // an audio clip's ruler: no chords or keys
    if (held_ != Held::None && e.type != T::Down) return dragPoint(e);
    if (e.type != T::Down || e.pos.x < bounds().x + kKeysWidth) return false;
    // The top strip is time. Leave the rows below and a clip's first
    // double click to the existing chord and key gestures.
    if (e.pos.y < bounds().y + kHeight && e.button == 1 && e.clicks == 1 &&
        editor_.beginPassage()) {
        held_ = Held::Passage;
        from_ = passageBeat(e);
        pressX_ = e.pos.x;
        moved_ = false;
        if (auto* r = root()) {
            r->focus(this);
            r->capture(this);
        }
        return true;
    }
    return pressRows(e);
}

// The roll's geometry over the strip: its beats at window x.
Geometry BarStrip::geometry() const {
    const ui::Rect b = bounds();
    return {s_, {b.x + kKeysWidth, b.y, b.w - kKeysWidth, b.h}};
}

double BarStrip::passageBeat(const ui::PointerEvent& e) const {
    const double at = geometry().beatOf(e.pos.x);
    return (e.mods & ui::kAlt) ? at : s_.snapBeat(at);
}

bool BarStrip::dragPassage(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel || s_.audio) {
        endPassage(false);
    } else if (e.type == T::Move || e.type == T::Up) {
        moved_ = moved_ || std::abs(e.pos.x - pressX_) >= 3;
        editor_.markPassage(from_, moved_ ? passageBeat(e) : from_);
        if (e.type == T::Up) endPassage(true);
    }
    return true;
}

// A clip's chord or key in hand (ADR-0098, as the ruler's): it lands on the
// grid beat it is dragged to, Alt copies a chord.
bool BarStrip::dragPoint(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel) {
        held_ = Held::None;
        invalidate();
        return true;
    }
    if (e.type == T::Move) {
        const Geometry g = geometry();
        double to = std::max(0.0, from_ + g.beatOf(e.pos.x) - g.beatOf(pressX_));
        if (s_.snap && s_.grid > 0) to = std::round(to / s_.grid) * s_.grid;
        moved_ = moved_ || std::abs(e.pos.x - pressX_) >= 3;
        if (to != draft_ || moved_) invalidate();
        draft_ = to;
        return true;
    }
    if (e.type != T::Up) return false;
    if (ui::Root* r = root()) r->capture(nullptr);
    const Held held = std::exchange(held_, Held::None);
    invalidate();
    if (moved_ && draft_ != from_)
        editor_.moveContextPoint(
            held == Held::Chord ? model::ContextType::Chord : model::ContextType::Key, from_,
            draft_, copy_ && held == Held::Chord);
    return true;
}

void BarStrip::takePoint(const ui::PointerEvent& e, Held what, double beat, std::string text) {
    held_ = what;
    from_ = draft_ = beat;
    pressX_ = e.pos.x;
    moved_ = false;
    copy_ = (e.mods & ui::kAlt) != 0;
    heldText_ = std::move(text);
    if (ui::Root* r = root()) r->capture(this);
}

// A press on the chord and key rows.
bool BarStrip::pressRows(const ui::PointerEvent& e) {
    auto under = [&](const std::vector<ChordHit>& hits) {
        std::optional<double> beat;
        for (const ChordHit& h : hits)
            if (h.label.contains(e.pos)) beat = h.beat;
        return beat;
    };
    const double at = std::max(0.0, s_.itemPosition + geometry().beatOf(e.pos.x));
    const double gridBeat = s_.grid > 0 ? std::round(at / s_.grid) * s_.grid : at;
    // A timeline item's take: its own row's chords are dragged,
    // double-clicked and right-clicked as a clip's, each edit one take.set
    // {context}.
    if (!s_.clip) {
        const auto take = under(takeHits_);
        const bool onTakeRow = takeRow_.h > 0 && takeRow_.contains(e.pos);
        // The take's row, or anywhere while the take has no context of
        // its own (no row yet): the song's row is edited on the ruler.
        if (e.button == 3 && (onTakeRow || s_.rowLabel.empty())) {
            editor_.openContextMenu(gridBeat, take, e.pos);
            return true;
        }
        if (onTakeRow && e.button == 1 && e.clicks == 1 && take) {
            takeHeld_ = true;
            takePoint(e, Held::Chord, *take, s_.heldTakeChord(*take));
            return true;
        }
        if (onTakeRow && e.button == 1 && e.clicks == 2) {
            editor_.editContextChord(take.value_or(gridBeat), e.pos);
            return true;
        }
    }
    const auto chord = under(chordHits_);
    const auto key = under(keyHits_);
    if (s_.clip && e.button == 1 && e.clicks == 1 && (chord || key)) {
        const double beat = chord ? *chord : *key;
        std::string text;
        for (const RollMark& m : chord ? s_.chords : s_.keyMarks)
            if (std::abs(m.beat - beat) < 1e-6) text = m.text.empty() ? "r" : m.text;
        takeHeld_ = false;
        takePoint(e, chord ? Held::Chord : Held::Key, beat, std::move(text));
        return true;
    }
    // A clip's own context (ADR-0098): its menu on a right-click.
    if (s_.clip && e.button == 3) {
        editor_.openContextMenu(gridBeat, chord, e.pos);
        return true;
    }
    // A double-click edits the chord there; on a clip with no chords yet,
    // anywhere on the strip starts its first.
    // The first row is the project's (or a clip's own) unless it is the
    // take's, handled above; the second row is the take's or read-only.
    const float rows = bounds().y + kHeight;
    const bool chordRow = !s_.chords.empty() && e.pos.y >= rows && s_.rowLabel != "take" &&
                          (s_.clip || e.pos.y < rows + kChordRowHeight);
    const bool firstChord = s_.clip && s_.chords.empty();
    if (e.button != 1 || e.clicks != 2 || !(chordRow || firstChord)) return false;
    const double beat = chord.value_or(gridBeat);
    s_.clip ? editor_.editContextChord(beat, e.pos) : editor_.editSongChord(beat, e.pos);
    return true;
}

float BarStrip::wanted() const {
    return kHeight + (s_.chords.empty() ? 0 : kChordRowHeight) +
           (s_.keyMarks.empty() ? 0 : kChordRowHeight) +
           (s_.otherChords.empty() ? 0 : kChordRowHeight);
}

void BarStrip::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect whole = bounds();
    const ui::Rect b{whole.x, whole.y, whole.w, std::min(whole.h, kHeight)};
    const ui::Rect area{b.x + kKeysWidth, b.y, std::max(0.0f, b.w - kKeysWidth), b.h};
    const Geometry g{s_, area};
    labelled_.clear();
    chordLabels_.clear();
    otherLabels_.clear();
    chordHits_.clear();
    takeHits_.clear();
    takeRow_ = {};
    c.fillRect(whole, t.color("chrome"));
    c.fillRect({whole.x, whole.bottom() - 1, whole.w, 1}, t.color("rule"));
    c.fillRect({area.x - 1, whole.y, 1, whole.h}, t.color("rule"));
    keyHits_.clear();
    {
        float y = b.bottom();
        const float chordH = s_.chords.empty() ? 0.0f : kChordRowHeight;
        const Geometry rowG{s_, area};
        // A clip's last chord ends with the clip, a take's with the item
        // (ADR-0098: their points lie inside them); the project's runs on.
        const std::optional<float> end = s_.clip ? std::optional<float>(rowG.xOf(s_.contextEnd))
                                         : s_.chordsEnd
                                             ? std::optional<float>(rowG.xOf(*s_.chordsEnd))
                                             : std::nullopt;
        if (chordH > 0 && whole.bottom() > y) {
            const ui::Rect row{area.x, y, area.w, std::min(chordH, whole.bottom() - y)};
            const bool take = s_.rowLabel == "take";
            paintChords(c, row, s_.chords, end, false, take ? &takeHits_ : &chordHits_);
            if (take) takeRow_ = row;
            rowLabel(c, row, s_.rowLabel);
        }
        y += chordH;
        if (!s_.keyMarks.empty() && whole.bottom() > y) {
            paintKeys(c, {area.x, y, area.w, std::min(kChordRowHeight, whole.bottom() - y)});
            y += kChordRowHeight;
        }
        // The context the view does not read (a take's, or the song's in
        // the written view), dim and read-only.
        if (!s_.otherChords.empty() && whole.bottom() > y) {
            const ui::Rect row{area.x, y, area.w, std::min(kChordRowHeight, whole.bottom() - y)};
            const bool take = s_.otherLabel == "take";
            paintChords(c, row, s_.otherChords,
                        s_.otherEnd ? std::optional<float>(rowG.xOf(*s_.otherEnd)) : std::nullopt,
                        true, take ? &takeHits_ : nullptr);
            if (take) takeRow_ = row;
            rowLabel(c, row, s_.otherLabel);
        }
        // A point in hand: where it lands.
        if ((held_ == Held::Chord || held_ == Held::Key) && moved_) {
            const float x = chordX(draft_);
            const ui::Rect rows{area.x, b.bottom(), area.w, whole.bottom() - b.bottom()};
            c.save();
            c.clip(rows);
            c.fillRect({x, rows.y, 1.5f, rows.h}, t.color("focus"));
            const float textY = takeHeld_ ? takeRow_.y : held_ == Held::Chord ? b.bottom() : y;
            c.text({x + 4, textY, 160, kChordRowHeight - 1}, heldText_, ui::Font::Ui,
                   t.type("caption"), t.color("focus"), ui::kLeft | ui::kMiddle);
            c.restore();
        }
    }
    if (s_.audio) {
        paintTime(c, b, area);
        return;
    }
    g.paintPassage(c, true);
    if (s_.barLines.empty()) return;
    const float size = t.type("caption");
    const int last = s_.firstBar + static_cast<int>(s_.barLines.size()) - 1;
    const std::string digits(std::to_string(std::max(last, 100)).size(), '8');
    const float widest = c.textWidth(digits, ui::Font::Mono, size);
    float narrowest = 1e9f;
    for (std::size_t i = 1; i < s_.barLines.size(); ++i)
        narrowest = std::min(narrowest, static_cast<float>((s_.barLines[i] - s_.barLines[i - 1]) *
                                                           s_.pixelsPerBeat));
    int stride = 1;
    while (stride < (1 << 20) && static_cast<float>(stride) * narrowest < widest + kGap)
        stride *= 2;
    c.save();
    c.clip(area);
    float lastX = -1e9f, lastW = 0;
    for (std::size_t i = 0; i < s_.barLines.size(); ++i) {
        const int bar = s_.firstBar + static_cast<int>(i);
        const float x = g.xOf(s_.barLines[i] - s_.itemPosition);
        if (x > area.right()) break;
        if (x < area.x - widest - kGap || (bar - 1) % stride != 0) continue;
        const std::string text = std::to_string(bar);
        const float w = c.textWidth(text, ui::Font::Mono, size);
        if (x - lastX < lastW + kGap) continue;
        c.fillRect({x, b.bottom() - 9, 1, 8}, t.color("ink-quiet"));
        c.text({x + 5, b.y, w + 4, b.h - 1}, text, ui::Font::MonoBold, size, t.color("ink"),
               ui::kLeft | ui::kMiddle);
        if (x + 3 + w > area.x) labelled_.push_back(bar);
        lastX = x;
        lastW = w;
    }
    c.restore();
}

void BarStrip::paintTime(ui::Canvas& c, const ui::Rect& b, const ui::Rect& area) {
    const ui::Theme& t = c.theme();
    const Geometry g{s_, area};
    const float size = t.type("caption");
    const double step = timeStep(s_.pixelsPerBeat, 56);
    c.save();
    c.clip(area);
    const double first = std::floor(std::max(0.0, g.beatOf(area.x)) / step) * step;
    for (double at = first; g.xOf(at) <= area.right(); at += step) {
        const float x = g.xOf(at);
        const std::string text = timeLabel(at, step);
        c.fillRect({x, b.bottom() - 6, 1, 5}, t.color("ink-quiet"));
        c.text({x + 3, b.y, c.textWidth(text, ui::Font::Mono, size) + 4, b.h - 1}, text,
               ui::Font::Mono, size, t.color("ink"), ui::kLeft | ui::kMiddle);
    }
    c.restore();
}

void BarStrip::rowLabel(ui::Canvas& c, const ui::Rect& row, const std::string& text) {
    if (text.empty()) return;
    const ui::Theme& t = c.theme();
    c.text({bounds().x + 4, row.y, kKeysWidth - 6, row.h - 1}, text, ui::Font::Ui,
           t.type("caption") - 1, t.color("ink-quiet"), ui::kLeft | ui::kMiddle);
}

void BarStrip::paintChords(ui::Canvas& c, const ui::Rect& row, const std::vector<RollMark>& marks,
                           std::optional<float> lastEnd, bool dim, std::vector<ChordHit>* hits) {
    const ui::Theme& t = c.theme();
    const Geometry g{s_, row};
    const float size = t.type("caption");
    c.save();
    c.clip(row);
    for (std::size_t i = 0; i < marks.size(); ++i) {
        const RollMark& m = marks[i];
        const float x = g.xOf(m.beat - s_.itemPosition);
        if (x > row.right()) break;
        const float end = i + 1 < marks.size() ? g.xOf(marks[i + 1].beat - s_.itemPosition)
                          : lastEnd            ? *lastEnd
                                               : row.right() + 2;
        if (end < row.x) continue;
        // A key change's own cell holds no chord point: nothing to grab.
        std::vector<ChordHit>* cellHits = m.keyOnly ? nullptr : hits;
        if (m.text.empty()) {
            c.fillRect({x, row.y + 4, 1, row.h - 8}, t.color("ink-faint"));
            if (cellHits) cellHits->push_back({m.beat, {x - 4, row.y, 8, row.h}});
            continue;
        }
        const ui::Rect cell{x + 1, row.y + 2, std::max(0.0f, end - x - 2), row.h - 5};
        c.fillRound(cell, 2, t.color("panel"));
        c.strokeRound(cell, 2, dim ? t.color("rule").withAlpha(0.6f) : t.color("rule"));
        const float room = std::max(0.0f, cell.w - 8);
        if (room <= 0) continue;
        // A cell that starts left of the roll keeps its name at the edge.
        const float textX = std::max(cell.x + 4, row.x + 4);
        // A name too long for its cell ends in an ellipsis, or goes.
        const float shown = std::min(room, cell.right() - 4 - textX);
        const std::string fit = c.elide(m.text, ui::Font::Ui, size, std::max(0.0f, shown));
        const float fitW = fit.empty() ? 0.0f : c.textWidth(fit, ui::Font::Ui, size);
        if (cellHits)
            cellHits->push_back(
                {m.beat, {x - 4, row.y, std::max(8.0f, textX + fitW + 8 - (x - 4)), row.h}});
        if (fit.empty()) continue;
        c.text({textX, row.y, shown + 4, row.h - 1}, fit, ui::Font::Ui, size,
               t.color(dim       ? "ink-quiet"
                       : m.known ? "ink"
                                 : "ink-quiet"),
               ui::kLeft | ui::kMiddle);
        (dim ? otherLabels_ : chordLabels_).push_back(fit);
    }
    c.restore();
}

void BarStrip::paintKeys(ui::Canvas& c, const ui::Rect& row) {
    const ui::Theme& t = c.theme();
    const Geometry g{s_, row};
    const float size = t.type("caption");
    c.save();
    c.clip(row);
    for (std::size_t i = 0; i < s_.keyMarks.size(); ++i) {
        const RollMark& m = s_.keyMarks[i];
        const float x = g.xOf(m.beat - s_.itemPosition);
        if (x > row.right()) break;
        const float next = i + 1 < s_.keyMarks.size()
                               ? g.xOf(s_.keyMarks[i + 1].beat - s_.itemPosition)
                               : row.right();
        const float room = std::max(0.0f, next - x - 8);
        const std::string fit = c.elide(m.text, ui::Font::Ui, size, room);
        const float w = fit.empty() ? 0.0f : c.textWidth(fit, ui::Font::Ui, size);
        c.fillRect({x, row.y + 3, 1, row.h - 6}, t.color("ink-quiet"));
        if (!fit.empty())
            c.text({x + 4, row.y, w + 4, row.h - 1}, fit, ui::Font::Ui, size,
                   t.color(m.known ? "ink-quiet" : "ink-faint"), ui::kLeft | ui::kMiddle);
        keyHits_.push_back({m.beat, {x - 4, row.y, std::max(8.0f, w + 12), row.h}});
    }
    c.restore();
}

}  // namespace supple::gui::midi_editor_detail
