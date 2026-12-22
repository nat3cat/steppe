// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's piano roll (Roll). Declared in midi_editor_internal.h.
#include "midi_editor_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "supple/harmony/harmony.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/gl.h"
#include "supple/views/item_body.h"

namespace supple::gui::midi_editor_detail {

namespace {

constexpr float kEdge = 5;  // px at a note's ends that resize it

// The pitch classes a key's rows show light, as a mask; where no key holds,
// the white keys' (so C major looks as the roll always has).
std::uint16_t scaleMask(const std::optional<harmony::Key>& key) {
    std::uint16_t mask = 0;
    if (!key) {
        for (int pc : {0, 2, 4, 5, 7, 9, 11}) mask = static_cast<std::uint16_t>(mask | 1u << pc);
        return mask;
    }
    for (int pc : harmony::keyPitchClasses(*key))
        mask = static_cast<std::uint16_t>(mask | 1u << pc);
    return mask;
}

// The scale degrees that take `pitch` nearest to `pitch + semitones` (the
// row under the pointer): what a degree drag previews and commits. Ties go to
// fewer degrees; none nearer than staying put: 0.
int nearestDegrees(int pitch, const harmony::Key& key, int semitones) {
    const int target = pitch + semitones;
    int best = 0, distance = std::abs(semitones);
    for (int d = 1; d <= 84 && distance > 0; ++d)
        for (int step : {d, -d})
            if (const auto moved = harmony::transposeDegrees(pitch, key, step);
                moved && std::abs(*moved - target) < distance) {
                best = step;
                distance = std::abs(*moved - target);
            }
    return best;
}

// The same for a following take's sounding view (gui.md §4.7): the written
// pitch steps by degrees of the take's own key (what midi.edit does), and
// the step chosen is the one whose result sounds nearest `target`, the
// row under the pointer. `sounds` is what a written pitch sounds as there.
int nearestSoundingDegrees(int written, const harmony::Key& key, int from, int target,
                           const std::function<int(int)>& sounds) {
    int best = 0, distance = std::abs(target - from);
    for (int d = 1; d <= 84 && distance > 0; ++d)
        for (int step : {d, -d})
            if (const auto moved = harmony::transposeDegrees(written, key, step);
                moved && std::abs(sounds(*moved) - target) < distance) {
                best = step;
                distance = std::abs(sounds(*moved) - target);
            }
    return best;
}

}  // namespace

Roll::Roll(RollState& s, MidiEditor& editor) : Node("midi.roll"), s_(s), editor_(editor) {
    focusable = true;
    interactive = true;
    drawsGl = true;  // an audio clip's waveform
    layout.width = ui::SizeRule::fraction();
    layout.height = ui::SizeRule::fraction();
}

void Roll::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const Geometry g{s_, bounds()};
    const ui::Rect b = bounds();
    theme_ = &t;
    c.save();
    c.clip(b);
    if (s_.audio) {
        paintAudio(c, g);
        c.restore();
        return;
    }
    // Rows: those in the scale on the panel, the others on the darker
    // ground, per span of constant key (ADR-0095). Where no key holds,
    // the black keys' rows are the dark ones, as on the keyboard beside
    // them, so C major looks the same. C lines stronger.
    c.fillRect(b, t.color("panel"));
    const int top = g.pitchOf(b.y), bottom = g.pitchOf(b.bottom());
    {
        std::vector<std::pair<float, std::uint16_t>> spans{{b.x, scaleMask(std::nullopt)}};
        for (const RollState::KeySpan& k : s_.keys) {
            const float x = std::max(b.x, g.xOf(k.beat - s_.itemPosition));
            if (x > b.right()) break;
            if (x <= b.x) spans.clear();  // it holds from the left edge
            spans.push_back({x, scaleMask(k.key)});
        }
        for (std::size_t i = 0; i < spans.size(); ++i) {
            const float xa = spans[i].first;
            const float xb = i + 1 < spans.size() ? spans[i + 1].first : b.right();
            if (xb <= xa) continue;
            for (int p = std::min(127, top); p >= std::max(0, bottom); --p)
                if (!(spans[i].second >> (p % 12) & 1u))
                    c.fillRect({xa, g.yOf(p), xb - xa, s_.rowHeight}, t.color("ground"));
        }
    }
    for (int p = std::min(127, top); p >= std::max(0, bottom); --p)
        if (p % 12 == 0) c.fillRect({b.x, g.yOf(p) + s_.rowHeight - 1, b.w, 1}, t.color("rule"));
    // Grid: project grid lines, beats, bars.
    const double first = g.beatOf(b.x), last = g.beatOf(b.right());
    if (s_.grid > 0 && s_.grid * s_.pixelsPerBeat >= 6) {
        const double p0 = std::floor((s_.itemPosition + first) / s_.grid) * s_.grid;
        for (double p = p0; p - s_.itemPosition <= last; p += s_.grid) {
            const float x = g.xOf(p - s_.itemPosition);
            const bool beat = std::abs(p - std::round(p)) < 1e-9;
            c.fillRect({x, b.y, 1, b.h}, t.color("rule").withAlpha(beat ? 0.9f : 0.4f));
        }
    }
    for (double bar : s_.barLines) {
        const float x = g.xOf(bar - s_.itemPosition);
        c.fillRect({x, b.y, 1, b.h}, t.color("ink-faint").withAlpha(.68f));
    }
    // Outside the item or clip: shaded over the grid, its end marked as an
    // audio clip's is; notes there are drawn dim (outsideItem).
    paintBounds(c, g);
    // Notes (selected on top), names when there is room.
    std::vector<std::size_t> order(s_.notes.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_partition(order.begin(), order.end(),
                          [&](std::size_t i) { return !s_.selected.contains(i); });
    // A following take: each note's other pitch (the written one in the
    // sounding view, the sounding one in the written) as an outline in
    // the notes' colour, under them, where the two differ.
    if (s_.following) {
        const ui::Color outline = (s_.color ? s_.color(t) : t.color("accent")).withAlpha(0.6f);
        for (std::size_t i : order) {
            const RollNote n = g.shown(i);
            const auto other = s_.outlinePitch(i, n);
            if (!other) continue;
            RollNote o = n;
            o.pitch = *other;
            const ui::Rect r = g.rectOf(o);
            if (r.right() < b.x || r.x > b.right() || r.bottom() < b.y || r.y > b.bottom())
                continue;
            c.strokeRound(r, 2, outline);
        }
    }
    for (std::size_t i : order) {
        const RollNote n = g.drawn(i);
        const ui::Rect r = g.rectOf(n);
        if (r.right() < b.x || r.x > b.right() || r.bottom() < b.y || r.y > b.bottom()) continue;
        const bool sel = s_.selected.contains(i);
        // Outside the item nothing is heard: the note is drawn dim, over
        // the shading, still where it can be grabbed.
        const bool outside = s_.outsideItem(i, s_.notes[i]);
        auto dim = [outside](ui::Color col) {
            if (outside) col.a *= 0.45f;
            return col;
        };
        const auto face = velocityColor(t, s_, n.velocity, sel);
        const auto ink = t.on(face);
        const float radius = std::min(t.radius("s"), r.h * .25f);
        c.fillRound(r, radius, dim(face));
        const bool outsideScale = s_.outsideKey(n);
        if (sel || outsideScale)
            c.strokeRound(r, radius, dim(t.color(sel ? "ink" : "meter-hot")), sel ? 1.8f : 1.25f);
        if (r.w > 12 && r.h >= 7) {
            // The front edge shows the onset even on contiguous notes.
            c.fillRound({r.x + 1, r.y + 1, 2, r.h - 2}, 1, dim(ink.withAlpha(sel ? .82f : .22f)));
        }
        if (n.turns && r.w > 12 && r.h >= 5) {
            const bool active =
                s_.turn && std::any_of(n.turns->begin(), n.turns->end(), [&](const auto& offset) {
                    return *offset.knob == s_.turn->knob;
                });
            c.fillRound({r.right() - 7, r.y + (r.h - 4) * .5f, 4, 4}, 2,
                        dim(ink.withAlpha(active ? 1.f : .55f)));
        }
        if (r.w > 34 && s_.rowHeight >= 11)
            c.text({r.x + 6, r.y, r.w - (n.turns ? 16 : 8), r.h},
                   harmony::spell(n.pitch, s_.namePlace(i, n)), ui::Font::UiBold,
                   std::min(r.h + 1, t.type("caption")), dim(ink), ui::kLeft | ui::kMiddle);
    }
    g.paintPassage(c);
    if (s_.drag == RollState::Drag::Marquee) {
        c.fillRect(s_.marquee, t.color("selection").withAlpha(0.35f));
        c.strokeRect(s_.marquee, t.color("focus"));
    }
    c.restore();
}

std::optional<std::size_t> Roll::noteAt(ui::Point p, int* edge) const {
    const Geometry g{s_, bounds()};
    for (bool selected : {true, false})
        for (std::size_t k = s_.notes.size(); k-- > 0;) {
            if (s_.selected.contains(k) != selected) continue;
            const ui::Rect r = g.rectOf(g.placed(k));
            if (!r.contains(p)) continue;
            if (edge)
                *edge = p.x >= r.right() - kEdge && r.w > 2 * kEdge ? 1
                        : p.x <= r.x + kEdge && r.w > 2 * kEdge     ? -1
                                                                    : 0;
            return k;
        }
    return std::nullopt;
}

ui::Cursor Roll::cursorAt(ui::Point p) const {
    switch (s_.drag) {
        case RollState::Drag::ResizeEnd:
        case RollState::Drag::ResizeStart:
            return ui::Cursor::ResizeHorizontal;
        case RollState::Drag::Move:
            return moved_ ? ui::Cursor::Move : ui::Cursor::Arrow;
        case RollState::Drag::Marquee:
        case RollState::Drag::Velocity:
        case RollState::Drag::Turn:
            return ui::Cursor::Arrow;
        case RollState::Drag::None:
            break;
    }
    int edge = 0;
    return noteAt(p, &edge) && edge != 0 ? ui::Cursor::ResizeHorizontal : ui::Cursor::Arrow;
}

bool Roll::onPointer(const ui::PointerEvent& e) {
    // An audio clip's waveform is not edited: the wheel zooms and
    // scrolls it, as the roll.
    if (e.type == ui::PointerEvent::Type::Down) {
        s_.envLastLane.reset();  // the editor's keys are the notes' again
        if (!s_.envSel.empty()) {
            s_.envSel.clear();  // a press on the roll takes the lanes' selection away
            editor_.repaintLanes();
        }
    }
    if (s_.audio && e.type != ui::PointerEvent::Type::Wheel) return false;
    const bool handled = handle(e);
    if (s_.audio) return handled;
    noteDrag(e);
    return handled;
}

void Roll::paintAudio(ui::Canvas& c, const Geometry& g) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    c.fillRect(b, t.color("panel"));
    // The snap grid faint, the ruler's labelled lines over it.
    for (const auto& [step, alpha] :
         {std::pair{s_.audioGrid(), 0.25f}, {timeStep(s_.pixelsPerBeat, 56), 0.6f}}) {
        const double first = std::floor(std::max(0.0, g.beatOf(b.x)) / step) * step;
        for (double at = first; g.xOf(at) <= b.right(); at += step)
            c.fillRect({g.xOf(at), b.y, 1, b.h}, t.color("rule").withAlpha(alpha));
    }
    paintBounds(c, g);
}

void Roll::paintBounds(ui::Canvas& c, const Geometry& g) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const float x0 = g.xOf(0), x1 = g.xOf(s_.itemLength);
    if (x0 > b.x) c.fillRect({b.x, b.y, x0 - b.x, b.h}, t.color("ground").withAlpha(0.6f));
    s_.endMarkX.reset();
    if (x1 < b.right()) {
        const float from = std::max(x1, b.x);
        c.fillRect({from, b.y, b.right() - from, b.h}, t.color("ground").withAlpha(0.6f));
        if (x1 >= b.x) {  // the end itself in view
            c.fillRect({x1, b.y, 1, b.h}, t.color("ink-quiet"));
            c.text({x1 + 4, b.y + 2, 60, 14}, "end", ui::Font::Ui, t.type("caption"),
                   t.color("ink-quiet"), ui::kLeft | ui::kMiddle);
            s_.endMarkX = x1;
        }
    }
}

void Roll::paintGl(const ui::GlFrame& frame) {
    s_.waveColumns = 0;
    if (!s_.audio || !s_.wave || glFailed_ || !theme_) return;
    peaks::PeakService* service = editor_.peaks();
    if (!service) return;
    if (!strips_) {
        auto made = ui::StripRenderer::create();
        if (!made) {
            glFailed_ = true;
            return;
        }
        strips_.emplace(std::move(*made));
    }
    const auto pyramid = service->get(s_.wave->hash, s_.wave->path);
    s_.wavePending = !pyramid;
    if (!pyramid) return;  // the service's delivery repaints (peaksReady)
    const ui::Rect b = bounds();
    const Geometry g{s_, b};
    const float x0 = std::max(b.x, g.xOf(0)), x1 = std::min(b.right(), g.xOf(s_.itemLength));
    if (x1 <= x0 || b.h < 16) return;
    const ui::Rect r{x0, b.y + 6, x1 - x0, b.h - 12};
    const views::AudioWindow window{[g](float x) { return g.beatOf(x); }, s_.pixelsPerBeat,
                                    s_.wave->loop};
    const ui::Color color = s_.color ? s_.color(*theme_) : theme_->color("accent");
    s_.waveColumns = views::drawAudioBody(*strips_, frame, r, *pyramid, s_.wave->take, window,
                                          s_.wave->gain, ui::packRgba(color.withAlpha(0.85f)));
    strips_->flush(frame);
}

bool Roll::autoScroll(double seconds) {
    if (!autoScrolling()) return false;
    if (!dragging()) {
        edgeVx_ = edgeVy_ = 0;
        return false;
    }
    const double beat = s_.scrollBeat, top = s_.topPitch;
    s_.scrollBeat += static_cast<double>(edgeVx_) * seconds / s_.pixelsPerBeat;
    // Leftwards it stops just before the item's start, where the view opens.
    if (edgeVx_ < 0) s_.scrollBeat = std::max(s_.scrollBeat, std::min(beat, kLeftLimit));
    s_.topPitch =
        std::clamp(top - static_cast<double>(edgeVy_) * seconds / static_cast<double>(s_.rowHeight),
                   12.0, 127.0);
    if (s_.scrollBeat == beat && s_.topPitch == top) return false;  // at an end of the range
    replayDrag();
    editor_.repaint();
    return true;
}

void Roll::replayDrag() {
    if (dragging()) handle(last_);
}

ui::Point Roll::pressPoint() const {
    return {Geometry{s_, bounds()}.xOf(press_.beat),
            bounds().y + static_cast<float>((s_.topPitch - press_.pitch) *
                                            static_cast<double>(s_.rowHeight))};
}

bool Roll::dragging() const {
    return s_.drag == RollState::Drag::Move || s_.drag == RollState::Drag::ResizeEnd ||
           s_.drag == RollState::Drag::ResizeStart || s_.drag == RollState::Drag::Marquee;
}

void Roll::noteDrag(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (!dragging() || e.type == T::Up || e.type == T::Cancel) edgeVx_ = edgeVy_ = 0;
    if (!dragging() || (e.type != T::Down && e.type != T::Move)) return;
    last_ = e;
    last_.type = T::Move;
    if (e.type == T::Down) return;  // a press scrolls nothing until it moves
    const ui::Rect b = bounds();
    const bool rows = s_.drag == RollState::Drag::Move || s_.drag == RollState::Drag::Marquee;
    edgeVx_ = ui::edgeScrollSpeed(e.pos.x, b.x, b.right());
    edgeVy_ = rows ? ui::edgeScrollSpeed(e.pos.y, b.y, b.bottom()) : 0.0f;
    if (autoScrolling() && root()) root()->requestAnimationFrame();  // sync advances it
}

bool Roll::handle(const ui::PointerEvent& e) {
    const Geometry g{s_, bounds()};
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel) {
        s_.cancelGesture();
        if (root()) root()->requestAnimationFrame();
        return true;
    }
    if (e.type == T::Down) s_.gestureVersion = editor_.beginGesture();
    if (e.type == T::Wheel) {
        // What each combination does is the mouse map's (midi.wheel).
        std::string_view behaviour = editor_.wheelBehaviour(e.mods);
        // A waveform has no pitch axis: scrolling it vertically moves in time.
        if (s_.audio && behaviour == "scroll_pitch") behaviour = "scroll_time";
        if (behaviour == "zoom" && e.wheelX != 0) {  // a sideways wheel scrolls in time
            s_.scrollBeat -= static_cast<double>(e.wheelX) * 60 / s_.pixelsPerBeat;
        } else if (behaviour == "zoom") {  // zoom in time around the pointer
            const double at = g.beatOf(e.pos.x);
            s_.pixelsPerBeat = std::clamp(s_.pixelsPerBeat * std::pow(1.15, e.wheelY), 8.0, 1200.0);
            s_.scrollBeat = at - static_cast<double>(e.pos.x - bounds().x) / s_.pixelsPerBeat;
        } else if (behaviour == "zoom_rows") {  // zoom the keys and rows around the pointer
            editor_.zoomRows(e.wheelY != 0 ? e.wheelY : e.wheelX, e.pos.y);
        } else if (behaviour == "scroll_time") {
            s_.scrollBeat -= static_cast<double>(e.wheelY + e.wheelX) * 60 / s_.pixelsPerBeat;
        } else {  // scroll_pitch; a sideways wheel scrolls in time
            editor_.scrollPitch(e.wheelY);
            s_.scrollBeat -= static_cast<double>(e.wheelX) * 60 / s_.pixelsPerBeat;
        }
        replayDrag();
        editor_.repaint();
        return true;
    }
    if (e.type == T::Down && e.button == 3) {
        focusSelf();
        if (const auto hit = noteAt(e.pos, nullptr); hit && !s_.selected.contains(*hit))
            s_.selected = {*hit};
        editor_.repaint();
        editor_.openNoteMenu(e.pos, std::max(0.0, s_.snapBeat(g.beatOf(e.pos.x))));
        return true;
    }
    if (e.type == T::Down && e.button == 1) {
        focusSelf();
        press_ = {g.beatOf(e.pos.x), s_.topPitch - static_cast<double>(e.pos.y - bounds().y) /
                                                       static_cast<double>(s_.rowHeight)};
        moved_ = false;
        int edge = 0;
        const auto hit = noteAt(e.pos, &edge);
        if (e.clicks >= 2) {
            if (hit) {  // double-click a note: delete it
                s_.selected = {*hit};
                editor_.removeSelected();
            } else {
                const double start = std::max(
                    0.0, std::floor((s_.itemPosition + g.beatOf(e.pos.x)) / s_.grid) * s_.grid -
                             s_.itemPosition);
                const double at = s_.snap ? start : std::max(0.0, g.beatOf(e.pos.x));
                int pitch = std::clamp(g.pitchOf(e.pos.y), 0, 127);
                // The sounding view draws where notes sound: the note
                // written is the one that sounds as the row clicked there.
                if (s_.soundingView()) {
                    const auto written = writtenFor(pitch, at);
                    if (!written) {
                        editor_.refuse("MIDI: nothing written sounds as " +
                                       harmony::spell(pitch, s_.heardPlace(at, s_.passShift)) +
                                       " here: draw it in Written");
                        s_.drag = RollState::Drag::None;
                        return true;
                    }
                    pitch = *written;
                }
                auto op = json::Value::object({{"op", "add"},
                                               {"pitch", pitch},
                                               {"start", at - s_.frameShift},
                                               {"length", s_.lastLength},
                                               {"velocity", s_.lastVelocity}});
                json::Value ops = json::Value::array();
                ops.push_back(std::move(op));
                (void)editor_.edit(std::move(ops), s_.gestureVersion);
            }
            s_.drag = RollState::Drag::None;
            return true;
        }
        if (hit) {
            if (e.mods & ui::kShift) {
                if (!s_.selected.erase(*hit)) s_.selected.insert(*hit);
            } else if (!s_.selected.contains(*hit)) {
                s_.selected = {*hit};
            }
            anchor_ = *hit;
            s_.drag = edge > 0   ? RollState::Drag::ResizeEnd
                      : edge < 0 ? RollState::Drag::ResizeStart
                                 : RollState::Drag::Move;
            s_.lastLength = s_.notes[*hit].length;
            s_.lastVelocity = s_.notes[*hit].velocity;
        } else {
            if (!(e.mods & ui::kShift)) s_.selected.clear();
            s_.drag = RollState::Drag::Marquee;
            marqueeBase_ = s_.selected;
            s_.marquee = {e.pos.x, e.pos.y, 0, 0};
        }
        s_.dBeats = s_.dLength = s_.dStart = 0;
        s_.dPitch = 0;
        if (Root()) Root()->capture(this);
        editor_.repaint();
        return true;
    }
    if (e.type == T::Move && s_.drag != RollState::Drag::None) {
        const ui::Point press = pressPoint();
        moved_ = moved_ || std::abs(e.pos.x - press.x) + std::abs(e.pos.y - press.y) > 3;
        const bool free = (e.mods & ui::kAlt) || !s_.snap;
        const double raw = g.beatOf(e.pos.x) - press_.beat;
        auto snapped = [&](double anchorBeat) {
            if (free) return raw;
            return s_.snapBeat(anchorBeat + raw) - anchorBeat;
        };
        switch (s_.drag) {
            case RollState::Drag::Move: {
                s_.dBeats = snapped(s_.notes[anchor_].start);
                s_.dPitch = static_cast<int>(std::lround((press.y - e.pos.y) / s_.rowHeight));
                // Degrees: the note in hand goes to the scale pitch nearest the
                // pointer's row, in the key where it lands; the others move as
                // many degrees.
                s_.dDegrees = 0;
                const RollNote& anchor = s_.notes[anchor_];
                const double at = s_.itemPosition + anchor.start + s_.dBeats;
                if (s_.degrees && s_.dPitch != 0)
                    if (const auto key = s_.degreeKeyAt(anchor_, at)) {
                        if (s_.soundingView()) {
                            // Steps of the written pitch in the take's key,
                            // the one that sounds nearest the pointer's row
                            // where the note lands.
                            RollNote moved = anchor;
                            moved.start += s_.dBeats;
                            const int from = s_.drawnPitch(anchor_, anchor);
                            s_.dDegrees = nearestSoundingDegrees(
                                anchor.pitch, *key, from, from + s_.dPitch, [&](int w) {
                                    moved.pitch = w;
                                    return s_.soundingPitch(anchor_, moved).value_or(w);
                                });
                        } else {
                            s_.dDegrees = nearestDegrees(anchor.pitch, *key, s_.dPitch);
                        }
                    }
                break;
            }
            case RollState::Drag::ResizeEnd:
                s_.dLength = snapped(s_.notes[anchor_].start + s_.notes[anchor_].length);
                break;
            case RollState::Drag::ResizeStart:
                s_.dStart = snapped(s_.notes[anchor_].start);
                break;
            case RollState::Drag::Marquee: {
                s_.marquee = {std::min(press.x, e.pos.x), std::min(press.y, e.pos.y),
                              std::abs(e.pos.x - press.x), std::abs(e.pos.y - press.y)};
                s_.selected = marqueeBase_;
                for (std::size_t i = 0; i < s_.notes.size(); ++i) {
                    const ui::Rect r = g.rectOf(g.placed(i));
                    if (r.x < s_.marquee.right() && r.right() > s_.marquee.x &&
                        r.y < s_.marquee.bottom() && r.bottom() > s_.marquee.y)
                        s_.selected.insert(i);
                }
                break;
            }
            default:
                break;
        }
        editor_.repaint();
        return true;
    }
    if (e.type == T::Up && s_.drag != RollState::Drag::None) {
        if (Root()) Root()->capture(nullptr);
        const auto drag = s_.drag;
        s_.drag = RollState::Drag::None;
        json::Value ops = json::Value::array();
        json::Value sel = json::Value::array();
        for (std::size_t i : s_.selected) sel.push_back(static_cast<std::int64_t>(i));
        auto op = json::Value::object({{"notes", sel}});
        const int pitchMove = s_.degrees ? s_.dDegrees : s_.dPitch;
        if (drag == RollState::Drag::Move && moved_ && (s_.dBeats != 0 || pitchMove != 0)) {
            // In time first: a degree op reads the key where the move left the note.
            if (s_.dBeats != 0 || !s_.degrees) {
                json::Value move = op;
                move["op"] = "move";
                if (s_.dBeats != 0) move["beats"] = s_.dBeats;
                if (!s_.degrees && s_.dPitch != 0) move["semitones"] = s_.dPitch;
                ops.push_back(std::move(move));
            }
            if (s_.degrees && s_.dDegrees != 0) {
                op["op"] = "transpose_degrees";
                op["degrees"] = s_.dDegrees;
                ops.push_back(std::move(op));
            }
        } else if (drag == RollState::Drag::ResizeEnd && moved_ && s_.dLength != 0) {
            op["op"] = "resize";
            op["length_delta"] = s_.dLength;
            ops.push_back(std::move(op));
            s_.lastLength = std::max(1.0 / 64, s_.notes[anchor_].length + s_.dLength);
        } else if (drag == RollState::Drag::ResizeStart && moved_ && s_.dStart != 0) {
            op["op"] = "resize";
            op["start_delta"] = s_.dStart;
            ops.push_back(std::move(op));
        } else if (drag == RollState::Drag::Move && !moved_ && !(e.mods & ui::kShift)) {
            s_.selected = {anchor_};  // a click on a selected note selects just it
        }
        // The sounding view, by semitones: where the note in hand lands on
        // a pitch that a neighbouring written pitch also sounds as there,
        // say so (the mapping merges them, gui.md §4.7). A degree step
        // lands in the scale, where a merge is with an alteration only.
        std::string merged;
        if (drag == RollState::Drag::Move && moved_ && !s_.degrees && s_.dPitch != 0 &&
            s_.soundingView()) {
            s_.drag = drag;  // the preview as it was drawn
            const RollNote landed = g.shown(anchor_);
            s_.drag = RollState::Drag::None;
            if (const auto heard = s_.soundingPitch(anchor_, landed))
                for (const int other : {landed.pitch - 1, landed.pitch + 1}) {
                    RollNote twin = landed;
                    twin.pitch = std::clamp(other, 0, 127);
                    if (twin.pitch == landed.pitch || s_.soundingPitch(anchor_, twin) != heard)
                        continue;
                    // The written pitches by the take's place, the
                    // sounding one by the song's, as each view names them.
                    const harmony::Place own =
                        s_.writtenPlace ? s_.writtenPlace(landed.start) : harmony::Place{};
                    const double shift =
                        anchor_ < s_.sounds.size() ? s_.sounds[anchor_].shift : s_.passShift;
                    const int lo = std::min(landed.pitch, twin.pitch);
                    const int hi = std::max(landed.pitch, twin.pitch);
                    merged = harmony::spell(lo, own) + " and " + harmony::spell(hi, own) +
                             " both sound as " +
                             harmony::spell(*heard, s_.heardPlace(landed.start, shift)) + " here";
                    break;
                }
        }
        s_.dBeats = s_.dLength = s_.dStart = 0;
        s_.dPitch = s_.dDegrees = 0;
        if (ops.size() > 0 && editor_.edit(std::move(ops), s_.gestureVersion) && !merged.empty())
            editor_.notice(merged);
        editor_.repaint();
        return true;
    }
    return false;
}

std::optional<int> Roll::writtenFor(int sounding, double at) const {
    if (!s_.soundsAt) return std::nullopt;
    for (int d = 0; d <= 12; ++d)
        for (const int w : {sounding - d, sounding + d}) {
            if (w < 0 || w > 127) continue;
            if (s_.soundsAt(w, 1, s_.itemPosition + at + s_.passShift) == sounding) return w;
            if (d == 0) break;
        }
    return std::nullopt;
}

void Roll::focusSelf() {
    if (ui::Root* r = root()) r->focus(this);
}

}  // namespace supple::gui::midi_editor_detail
