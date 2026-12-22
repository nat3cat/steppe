// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/launcher.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "launcher_internal.h"
#include "supple/time/timeline.h"
#include "supple/ui/canvas.h"
#include "supple/ui/design.h"
#include "supple/ui/root.h"
#include "supple/ui/theme.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/follow_words.h"
#include "supple/views/item_body.h"
#include "supple/views/lanes.h"

namespace supple::views {

std::optional<std::size_t> LauncherColumns::columnAt(float px) const {
    if (px < x || px >= scenesRight()) return std::nullopt;
    const float offset = px - x + scroll;
    if (offset < 0) return std::nullopt;
    const auto column = static_cast<std::size_t>(offset / kColumn);
    if (column >= scenes.size()) return std::nullopt;
    return column;
}

LauncherColumns launcherColumns(const model::Session& session) {
    LauncherColumns out;
    std::vector<std::pair<int, model::Id>> order;
    for (const auto& e : session.scenes) order.emplace_back(e.value->order, e.id);
    std::sort(order.begin(), order.end());
    for (const auto& [o, id] : order) out.scenes.push_back(id);
    return out;
}

std::optional<model::Id> clipIn(const model::Session& session, model::Id track, model::Id scene) {
    for (const auto& e : session.clips)
        if (e.value->track == track && e.value->scene == scene) return e.id;
    return std::nullopt;
}

ui::Color clipColor(const ui::Theme& theme, const model::Session& session,
                    const model::Clip& clip) {
    if (const auto own = theme.trackColor(clip.color)) return *own;
    if (const model::Track* t = session.tracks.find(clip.track))
        if (const auto own = theme.trackColor(t->color)) return *own;
    return theme.color("channel");
}

// A solid backing holds the playing symbol apart from the arbitrary
// colour behind it. A queued launch has a dashed edge instead.
void drawPlay(ui::Canvas& c, const ui::Rect& box, ui::Color color) {
    ui::drawIcon(c, ui::Icon::Play, box, color, 13);
}

void drawPlaying(ui::Canvas& c, const ui::Rect& box) {
    const auto on = c.theme().color("playing");
    const float s = std::min({box.w, box.h, 14.0f});
    c.fillRound({std::round(box.x + (box.w - s) / 2), std::round(box.y + (box.h - s) / 2), s, s},
                c.theme().radius("s"), c.theme().on(on));
    drawPlay(c, box, on);
}

// A dashed outline (a queued launch): dashes of 4 with gaps of 3.
void strokeDashed(ui::Canvas& c, const ui::Rect& r, ui::Color color) {
    auto run = [&](ui::Point a, ui::Point b) {
        const float len = std::hypot(b.x - a.x, b.y - a.y);
        for (float d = 0; d < len; d += 7) {
            const float e = std::min(len, d + 4);
            c.line({a.x + (b.x - a.x) * d / len, a.y + (b.y - a.y) * d / len},
                   {a.x + (b.x - a.x) * e / len, a.y + (b.y - a.y) * e / len}, color, 1.5f);
        }
    };
    run({r.x, r.y}, {r.right(), r.y});
    run({r.right(), r.y}, {r.right(), r.bottom()});
    run({r.right(), r.bottom()}, {r.x, r.bottom()});
    run({r.x, r.bottom()}, {r.x, r.y});
}

bool hasClips(const model::Session& session, model::Id track) {
    for (const auto& e : session.clips)
        if (e.value->track == track) return true;
    return false;
}

// Whether every clip of a scene plays now (its header is outlined).
bool scenePlaying(const model::Session& session, const LaunchViews& views, model::Id scene) {
    bool any = false;
    for (const auto& e : session.clips) {
        if (e.value->scene != scene) continue;
        const auto it = views.find(e.value->track);
        if (it == views.end() || it->second.plays != LaunchView::Plays::Clip ||
            it->second.clip != e.id)
            return false;
        any = true;
    }
    return any;
}

LauncherPane::LauncherPane(ArrangeView& view, peaks::PeakService& peaks, Resolve resolve)
    : Node("launcher"), view_(view), peaks_(peaks), resolve_(std::move(resolve)) {
    interactive = true;
    clipsChildren = true;
    drawsGl = true;
}

float LauncherPane::keyStrip(const ui::Rect& body, const std::string& keyMark) {
    // A body too low to keep a preview over it shows no key.
    if (keyMark.empty() || body.h < 2 * kKeyStrip) return 0;
    return kKeyStrip;
}

ui::Rect LauncherPane::bodyRect(const ui::Rect& cell) {
    const ui::Rect inner{cell.x + 2, cell.y + 2, cell.w - 4, cell.h - 5};
    const float bar = std::min(Lanes::kNameBar, inner.h);
    return {inner.x + 1, inner.y + bar + 1, inner.w - 2, std::max(0.0f, inner.h - bar - 2)};
}

LauncherColumns LauncherPane::columns() const {
    LauncherColumns cols = launcherColumns(view_.session());
    cols.x = bounds().x;
    cols.w = bounds().w;
    cols.scroll = view_.launcherScroll();
    return cols;
}

ui::Rect LauncherPane::cellRect(std::size_t row, std::size_t column) const {
    const TrackLayout& tracks = view_.trackLayout();
    const LauncherColumns cols = columns();
    return {cols.columnX(column), bounds().y + tracks.yOf(row) - view_.viewport().scrollY,
            LauncherColumns::kColumn, tracks.heightOf(row)};
}

ui::Rect LauncherPane::playZone(const ui::Rect& cell) {
    return {cell.x + 2, cell.y + 2, 16, std::min(Lanes::kNameBar, cell.h - 5)};
}

ui::Rect LauncherPane::stopZone(const ui::Rect& cell) {
    const float k = 13;  // the square is 7; the zone gives it room
    return {cell.x + (cell.w - k) / 2, cell.y + (cell.h - k) / 2, k, k};
}

LauncherPane::Hit LauncherPane::hitAt(ui::Point p) const {
    Hit hit;
    if (!bounds().contains(p)) return hit;
    const TrackLayout& tracks = view_.trackLayout();
    const LauncherColumns cols = columns();
    for (std::size_t i = 0; i < tracks.rowCount(); ++i) {
        const ui::Rect r = arrRect(i);
        if (p.y < r.y || p.y >= r.bottom()) continue;
        const TrackRow& row = tracks.rows()[i];
        if (row.lane() || row.type != model::StripType::Channel) return hit;
        hit.row = i;
        hit.track = row.track;
        if (p.x >= cols.arrX()) {
            hit.kind = Hit::Kind::Arr;
            return hit;
        }
        const auto col = cols.columnAt(p.x);
        if (!col) return hit;
        hit.scene = cols.scenes[*col];
        hit.clip = clipIn(view_.session(), row.track, *hit.scene);
        const ui::Rect cell = cellRect(i, *col);
        if (hit.clip)
            hit.kind = playZone(cell).contains(p) ? Hit::Kind::Play : Hit::Kind::Body;
        else
            hit.kind = stopZone(cell).contains(p) && hasClips(view_.session(), row.track)
                           ? Hit::Kind::Stop
                           : Hit::Kind::Cell;
        return hit;
    }
    return hit;
}

void LauncherPane::showDrop(std::optional<ui::Point> at, std::vector<DropCell> cells,
                            bool refused) {
    if (!at && !dropAt_) return;
    dropAt_ = at;
    dropCells_ = at ? std::move(cells) : std::vector<DropCell>{};
    dropRefused_ = at && refused;
    invalidate();
}

std::optional<ItemGestures::ClipGhost> LauncherPane::timelineGhost(model::Id clip, ui::Point p,
                                                                   bool free) const {
    const model::Session& s = view_.session();
    const model::Clip* c = s.clips.find(clip);
    if (!c || !view_.lanesRect().contains(p)) return std::nullopt;
    const TrackLayout& tracks = view_.trackLayout();
    for (std::size_t i = 0; i < tracks.rowCount(); ++i) {
        const ui::Rect r = view_.rowRect(i);
        if (p.y < r.y || p.y >= r.bottom()) continue;
        const TrackRow& row = tracks.rows()[i];
        if (row.lane() || row.type != model::StripType::Channel) return std::nullopt;
        const double start = view_.gestures().snappedBeatAt(p.x, free);
        // A MIDI clip's length is in beats, an audio clip's in seconds.
        const double end = c->kind == model::ClipKind::Midi
                               ? start + c->length
                               : s.timeMap->beatAt(s.timeMap->secondsAt(start) + c->length);
        return ItemGestures::ClipGhost{row.track, start, end};
    }
    return std::nullopt;
}

bool LauncherPane::dropAllowed(const Hit& over) const {
    return over.scene && !over.clip && over.kind == Hit::Kind::Cell;
}

ui::Rect LauncherPane::arrRect(std::size_t row) const {
    const TrackLayout& tracks = view_.trackLayout();
    const LauncherColumns cols = columns();
    return {cols.arrX(), bounds().y + tracks.yOf(row) - view_.viewport().scrollY,
            LauncherColumns::kArr, tracks.heightOf(row)};
}

void LauncherPane::paint(ui::Canvas& c) {
    stats = {};
    const ui::Theme& t = c.theme();
    theme_ = &t;
    const ui::Rect b = bounds();
    const model::Session& s = view_.session();
    const TrackLayout& tracks = view_.trackLayout();
    const LauncherColumns cols = columns();
    c.fillRect(b, t.color("ground"));
    c.fillRect({cols.arrX(), b.y, LauncherColumns::kArr, b.h}, t.color("chrome"));
    const float radius = t.radius("s");
    const float caption = t.type("caption");
    // A clip a press would be refused for now (ArrangeView::launchRefusals,
    // the engine's own answer) draws as a muted one does, and a click's
    // refusal says why in the status line.
    stats.refused = 0;
    const auto& refusedClips = view_.launchRefusals().clips;
    c.save();
    c.clip(b);
    for (std::size_t i = 0; i < tracks.rowCount(); ++i) {
        const TrackRow& row = tracks.rows()[i];
        const ui::Rect r = arrRect(i);
        if (r.bottom() <= b.y) continue;
        if (r.y >= b.bottom()) break;
        c.fillRect({b.x, r.bottom() - 1, b.w, 1}, t.color("rule"));
        // Only a channel's own row has cells (clips are on channels only).
        if (row.lane() || row.type != model::StripType::Channel) continue;
        const bool rowHasClips = hasClips(s, row.track);
        c.save();
        c.clip({b.x, r.y, cols.scenesRight() - b.x, r.h});
        for (std::size_t col = 0; col < cols.scenes.size(); ++col) {
            const ui::Rect cell = cellRect(i, col);
            if (cell.right() <= b.x || cell.x >= cols.scenesRight()) continue;
            ++stats.cells;
            const ui::Rect inner{cell.x + 2, cell.y + 2, cell.w - 4, cell.h - 5};
            const auto id = clipIn(s, row.track, cols.scenes[col]);
            const model::Clip* clip = id ? s.clips.find(*id) : nullptr;
            if (!clip) {
                // The stop zone: a small square in quiet ink, nothing else, on
                // a track with clips (one without always follows the
                // arrangement, so there is nothing to stop).
                ++stats.empty;
                c.fillRound(inner, radius, t.color("lane"));
                c.strokeRound(inner, radius, t.color("rule").withAlpha(0.7f));
                const auto& sel = view_.selectedCell();
                if (sel && sel->track == row.track && sel->scene == cols.scenes[col]) {
                    c.strokeRound(inner, radius, t.color("focus"), 2);
                    ++stats.selected;
                }
                if (rowHasClips) {
                    const float k = 7;
                    c.fillRect({cell.x + (cell.w - k) / 2, cell.y + (cell.h - k) / 2, k, k},
                               t.color("ink-quiet").withAlpha(0.6f));
                    ++stats.squares;
                }
                continue;
            }
            ++stats.clips;
            const auto state = view_.launchState().find(row.track);
            const LaunchView* lv = state != view_.launchState().end() ? &state->second : nullptr;
            const bool playing = lv && lv->plays == LaunchView::Plays::Clip && lv->clip == id;
            const bool held = lv && lv->plays == LaunchView::Plays::Held && lv->clip == id;
            const bool queued =
                lv && lv->queued == LaunchView::Queued::Clip && lv->queuedClip == id;
            const ui::Color color = clipColor(t, s, *clip);
            const bool refused = refusedClips.contains(*id);
            stats.refused += refused;
            if (refused) stats.refusedClips.push_back(*id);
            const float dim = clip->mute || refused ? 0.45f : 1.0f;
            const auto style = ui::clipStyle(t, color, clip->mute || refused);
            c.fillRound(inner, radius, style.face);
            const float bar = std::min(Lanes::kNameBar, inner.h);
            const ui::Rect name{inner.x, inner.y, inner.w, bar};
            c.save();
            c.clip(name);
            c.fillRound(inner, radius, style.title);
            c.restore();
            c.strokeRound(inner, radius, style.rim);
            if (playing)
                drawPlaying(c, {name.x + 1, name.y, 14, name.h});
            else
                drawPlay(c, {name.x + 1, name.y, 14, name.h}, style.label.withAlpha(dim));
            // The clip's own key in a strip at the foot of the body, under the
            // preview (keyStrip), right-aligned, kFollowMark before it when it follows.
            const std::string keyMark = clipKeyMark(*clip);
            const ui::Rect body = bodyRect(cell);
            const float strip = keyStrip(body, keyMark);
            if (strip > 0)
                c.text({body.x + 2, body.bottom() - strip, body.w - 4, strip}, keyMark,
                       ui::Font::Ui, caption,
                       style.content.withAlpha(
                           dim * (clip->follow != model::ClipFollow::None ? 1.f : 0.8f)),
                       ui::kRight | ui::kMiddle);
            stats.keys.push_back(strip > 0 ? keyMark : std::string());
            // An unnamed clip draws no name: its row and column say its
            // track and scene (refusals still call it objectName's words).
            const std::string fit =
                c.elide(clip->name, ui::Font::UiBold, caption, std::max(0.0f, name.w - 18));
            if (!fit.empty())
                c.text({name.x + 15, name.y, name.w - 16, name.h}, fit, ui::Font::UiBold, caption,
                       style.label.withAlpha(dim), ui::kLeft | ui::kMiddle);
            stats.names.push_back(fit);
            // What plays: the outline (and a progress line while it plays) in
            // `playing`; a queued launch dashed until its boundary.
            if (playing || held) {
                c.strokeRound(inner, radius, t.color("playing"), 2);
                ++(playing ? stats.playing : stats.held);
            }
            if (playing && lv->position && clip->length > 0) {
                const double f = std::clamp(*lv->position / clip->length, 0.0, 1.0);
                c.fillRect({inner.x + 1, inner.bottom() - 4, inner.w - 2, 3},
                           t.on(t.color("playing")));
                c.fillRect(
                    {inner.x + 1, inner.bottom() - 4, static_cast<float>(f) * (inner.w - 2), 3},
                    t.color("playing"));
            }
            if (queued) {
                strokeDashed(c, inner.inset(-1), t.color("playing"));
                ++stats.queued;
            }
            const auto& picked = view_.selectedClips();
            if (std::find(picked.begin(), picked.end(), *id) != picked.end()) {
                c.strokeRound(inner.inset(-1), radius, t.color("focus"), 2);
                if (inner.w > 8 && inner.h > 8)
                    c.strokeRound(inner.inset(1), radius, t.color("ground"), 1);
                ++stats.selected;
            }
        }
        c.restore();
        // The Arr dot: lit while the track follows the arrangement.
        const auto state = view_.launchState().find(row.track);
        const bool follows = state == view_.launchState().end() ||
                             state->second.plays == LaunchView::Plays::Arrangement;
        const ui::Point dot{r.x + r.w / 2, r.y + r.h / 2};
        if (follows) {
            c.fillCircle(dot, 7, t.color("playing").withAlpha(0.15f));
            c.fillCircle(dot, 3.5f, t.color("playing"));
            ++stats.arrLit;
        } else {
            c.strokeCircle(dot, 3.5f, t.color("ink-faint"));
        }
    }
    // A clip in hand, or an item from the lanes: where it would land, or
    // that the cell refuses it.
    std::optional<Hit> over;
    if (drag_ && drag_->moving && drag_->over.scene) over = drag_->over;
    if (dropAt_) over = hitAt(*dropAt_);
    if (over && over->scene) {
        const auto col = std::find(cols.scenes.begin(), cols.scenes.end(), *over->scene);
        if (col != cols.scenes.end() && dropAt_) {
            // Items: each one's cell, outlined as it would take its clip (an
            // empty cell on a channel; the centre's stop square of an empty
            // cell counts as empty). One past the rows or the scenes, or on a
            // lane, refuses the drop, and the cell under the pointer says so.
            const auto column = static_cast<std::ptrdiff_t>(col - cols.scenes.begin());
            // The scene columns in view: a cell wholly outside them is out of
            // view, counted for the "+N" at the edge it lies beyond.
            const ui::Rect shown{b.x, b.y, cols.scenesRight() - b.x, b.h};
            std::size_t right = 0, left = 0, below = 0, above = 0;
            c.save();
            c.clip(shown);
            bool allIn = !dropRefused_;
            bool pointerTakes = !clipIn(s, tracks.rows()[over->row].track, *over->scene) &&
                                tracks.rows()[over->row].type == model::StripType::Channel &&
                                !tracks.rows()[over->row].lane();
            for (const DropCell& at : dropCells_) {
                const std::ptrdiff_t row = static_cast<std::ptrdiff_t>(over->row) + at.row;
                const std::ptrdiff_t scene = column + at.scene;
                if (row < 0 || static_cast<std::size_t>(row) >= tracks.rowCount() ||
                    tracks.rows()[static_cast<std::size_t>(row)].lane() ||
                    static_cast<std::size_t>(scene) >= cols.scenes.size()) {
                    allIn = false;
                    continue;
                }
                const TrackRow& target = tracks.rows()[static_cast<std::size_t>(row)];
                const model::Id sceneId = cols.scenes[static_cast<std::size_t>(scene)];
                const bool takes =
                    target.type == model::StripType::Channel && !clipIn(s, target.track, sceneId);
                if (at.row == 0 && at.scene == 0) {
                    pointerTakes = takes;  // drawn last, with the drop's verdict
                    continue;
                }
                const ui::Rect cell =
                    cellRect(static_cast<std::size_t>(row), static_cast<std::size_t>(scene));
                if (cell.intersect(shown).empty()) {
                    right += cell.x >= shown.right();
                    left += cell.right() <= shown.x;
                    below += cell.x < shown.right() && cell.right() > shown.x &&
                             cell.y >= shown.bottom();
                    above += cell.x < shown.right() && cell.right() > shown.x &&
                             cell.bottom() <= shown.y;
                    ++stats.dropHidden;
                }
                c.strokeRect(cell.inset(2), takes ? t.color("focus") : t.color("meter-clip"), 1.5f);
                ++stats.dropShown;
            }
            stats.dropTakes = allIn && pointerTakes;
            const ui::Rect under = cellRect(over->row, static_cast<std::size_t>(column));
            c.strokeRect(under.inset(2), stats.dropTakes ? t.color("focus") : t.color("meter-clip"),
                         1.5f);
            ++stats.dropShown;
            // The cells out of view, as "+N" at the edge most of them lie
            // beyond: on the pointer's row at the right or left, in its
            // column at the bottom or top. The pane does not scroll.
            if (stats.dropHidden > 0) {
                const std::string more = "+" + std::to_string(stats.dropHidden);
                const float w = 26, h = 16;
                const float midY =
                    std::clamp(under.y + under.h / 2, shown.y + h / 2, shown.bottom() - h / 2);
                const float midX =
                    std::clamp(under.x + under.w / 2, shown.x + w / 2, shown.right() - w / 2);
                const std::size_t most = std::max({right, left, below, above});
                const ui::Rect tag =
                    most == right   ? ui::Rect{shown.right() - w - 2, midY - h / 2, w, h}
                    : most == left  ? ui::Rect{shown.x + 2, midY - h / 2, w, h}
                    : most == below ? ui::Rect{midX - w / 2, shown.bottom() - h - 2, w, h}
                                    : ui::Rect{midX - w / 2, shown.y + 2, w, h};
                c.fillRect(tag, t.color("panel"));
                c.strokeRect(tag, t.color("focus"), 1.0f);
                c.text(tag, more, ui::Font::UiBold, t.type("caption"), t.color("focus"),
                       ui::kCenter | ui::kMiddle);
            }
            c.restore();
        } else if (col != cols.scenes.end()) {
            // A clip in hand: the cell under it takes it or refuses it.
            const auto column = static_cast<std::size_t>(col - cols.scenes.begin());
            stats.dropTakes = dropAllowed(*over);
            c.strokeRect(cellRect(over->row, column).inset(2),
                         stats.dropTakes ? t.color("focus") : t.color("meter-clip"), 1.5f);
            ++stats.dropShown;
        }
    }
    // The Arr column's rule, and the pane's edge against the lanes.
    c.fillRect({cols.arrX(), b.y, 1, b.h}, t.color("rule"));
    c.fillRect({b.right() - 1, b.y, 1, b.h}, t.color("rule"));
    c.restore();
}

// An audio clip's own fades over its body, as an item's are drawn (gui.md
// §4.3): the period runs across `full`, each pass fading in from its start and
// out to its end, so the cell shows one pass's. A fade longer than the period
// is accepted (as the engine accepts it) and shows only the share a pass
// reaches: a fade-in ends at fadeGain(P / L), a fade-out starts there, as the
// engine plays it (clipFade). Each fade is drawn on its own, overlapping or
// not, as an item's are. A fade is drawn when the body is at least kFadeRoom
// high and the part shown at least 2 units wide; the part past the body's
// right edge (cut at the Arr column) is not.
std::size_t LauncherPane::drawClipFades(const ui::Rect& body, const ui::Rect& full,
                                        const model::Clip& clip, std::uint32_t rgba,
                                        std::uint32_t shade) {
    if (clip.kind != model::ClipKind::Audio || clip.length <= 0 || body.h < kFadeRoom) return 0;
    // Not clamped: a longer fade reaches past the period, and the cut below
    // keeps the share inside it.
    auto xAt = [&](double seconds) {
        return full.x + static_cast<float>(seconds / clip.length) * full.w;
    };
    const float left = std::max(body.x, full.x), right = std::min(body.right(), full.right());
    std::size_t drawn = 0;
    auto curve = [&](float x0, float x1, float t0, float t1, const model::Fade& fade) {
        const float shown = std::min(x1, right) - std::max(x0, left);
        if (fade.length <= 0 || shown < 2) return;
        const int steps = static_cast<int>(std::clamp(std::ceil(shown / 1.5f), 2.0f, 256.0f));
        drawn += drawFadeCurve(*strips_, body, x0, x1, t0, t1, fade.shape, fade.curve, steps, rgba,
                               shade, left, right);
    };
    curve(full.x, xAt(clip.fadeIn.length), 0.0f, 1.0f, clip.fadeIn);
    curve(xAt(clip.length - clip.fadeOut.length), full.right(), 1.0f, 0.0f, clip.fadeOut);
    return drawn;
}

void LauncherPane::paintGl(const ui::GlFrame& frame) {
    if (glFailed_ || !theme_) return;
    if (!notes_) {
        auto n = ui::RectRenderer::create();
        auto s = ui::StripRenderer::create();
        if (!n || !s) {
            glFailed_ = true;
            return;
        }
        notes_.emplace(std::move(*n));
        strips_.emplace(std::move(*s));
    }
    const ui::Theme& t = *theme_;
    const model::Session& s = view_.session();
    const TrackLayout& tracks = view_.trackLayout();
    const LauncherColumns cols = columns();
    const ui::Rect clip = frame.clip.intersect(bounds());
    stats.notes = stats.columns = stats.pending = stats.fades = 0;
    const std::uint32_t shade = ui::packRgba(t.color("ground").withAlpha(0.5f));  // as the lanes'
    for (std::size_t i = 0; i < tracks.rowCount(); ++i) {
        const TrackRow& row = tracks.rows()[i];
        const ui::Rect rr = arrRect(i);
        if (rr.bottom() <= clip.y) continue;
        if (rr.y >= clip.bottom()) break;
        if (row.lane() || row.type != model::StripType::Channel) continue;
        for (std::size_t col = 0; col < cols.scenes.size(); ++col) {
            ui::Rect body = bodyRect(cellRect(i, col));
            const auto id = clipIn(s, row.track, cols.scenes[col]);
            const model::Clip* c = id ? s.clips.find(*id) : nullptr;
            if (!c || c->length <= 0 || !c->activeTake) continue;
            body.h -= keyStrip(body, clipKeyMark(*c));  // the key's strip, under the preview
            // Cut at the Arr column; a cell scrolled out of view is skipped.
            body.w = std::min(body.right(), cols.scenesRight()) - body.x;
            if (body.w <= 2 || body.h < 4 || body.right() <= bounds().x) continue;
            const model::Take* take = s.takes.find(*c->activeTake);
            if (!take || !take->source) continue;
            const auto style = ui::clipStyle(t, clipColor(t, s, *c),
                                             c->mute || view_.launchRefusals().clips.contains(*id));
            const auto ink = ui::packRgba(style.content);
            const ui::Rect full = bodyRect(cellRect(i, col));  // the period's span
            if (const model::MidiSource* src = s.midi.find(*take->source)) {
                MidiWindow window;
                window.xAt = [&](double beat) {
                    return full.x + static_cast<float>(beat / c->length) * full.w;
                };
                window.length = c->length;
                window.from = 0;
                window.to = c->length;
                window.end = body.right();
                window.loop = c->loop.on;
                stats.notes += drawMidiBody(*notes_, body, *take, *src, window, ink, 0);
            } else if (const model::MediaSource* m = s.media.find(*take->source)) {
                if (auto pyramid = peaks_.get(m->hash, resolve_(*m))) {
                    const AudioWindow window{[&](float x) {
                                                 return static_cast<double>((x - full.x) / full.w) *
                                                        c->length;
                                             },
                                             static_cast<double>(full.w) / c->length, c->loop.on};
                    stats.columns += drawAudioBody(
                        *strips_, frame, body, *pyramid, *take, window,
                        static_cast<float>(std::pow(10.0, (c->gainDb + take->gainDb) / 20.0)), ink);
                } else {
                    ++stats.pending;  // the worker's delivery repaints
                }
                stats.fades += drawClipFades(body, full, *c, ink, shade);
            }
        }
    }
    strips_->flush(frame);
    notes_->flush(frame);
}

bool LauncherPane::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Wheel) return false;  // the view scrolls the rows
    if (e.type == T::Cancel) {
        resizing_ = false;
        if (drag_) view_.gestures().showClipGhost(std::nullopt);
        drag_.reset();
        invalidate();
        return true;
    }
    if (e.type == T::Down && e.button == 1 && e.pos.x >= bounds().right() - kEdge) {
        resizing_ = true;
        pressX_ = e.pos.x;
        pressWidth_ = bounds().w;
        if (root()) root()->capture(this);
        return true;
    }
    if (resizing_) {
        if (e.type == T::Move) view_.dragLauncherWidth(pressWidth_ + e.pos.x - pressX_);
        if (e.type == T::Up) {
            resizing_ = false;
            if (root()) root()->capture(nullptr);
        }
        return true;
    }
    if (drag_) {
        if (e.type == T::Move) {
            if (!drag_->moving &&
                std::hypot(e.pos.x - drag_->press.x, e.pos.y - drag_->press.y) > 4)
                drag_->moving = true;
            if (drag_->moving) {
                drag_->over = hitAt(e.pos);
                view_.gestures().showClipGhost(
                    timelineGhost(drag_->clip, e.pos, (e.mods & ui::kShift) != 0));
                invalidate();
            }
            return true;
        }
        if (e.type == T::Up) {
            const Drag d = *drag_;
            drag_.reset();
            if (root()) root()->capture(nullptr);
            view_.gestures().showClipGhost(std::nullopt);
            invalidate();
            if (!d.moving) return true;
            // Onto the timeline: a copy of the clip's takes as an item there
            // (item.add {clip}), snapped as an item drag (Shift: free).
            if (const auto ghost = timelineGhost(d.clip, e.pos, (e.mods & ui::kShift) != 0)) {
                auto args = json::Value::object({{"track", ghost->track.str()},
                                                 {"clip", d.clip.str()},
                                                 {"position", ghost->start}});
                (void)view_.runLauncher("item.add", std::move(args));
                return true;
            }
            const Hit over = hitAt(e.pos);
            if (!dropAllowed(over)) return true;  // an occupied cell refuses it
            auto args = json::Value::object({{"clip", d.clip.str()},
                                             {"track", over.track.str()},
                                             {"scene", over.scene->str()}});
            const bool copy = (e.mods & ui::kCtrl) != 0;
            if (auto r = view_.runLauncher(copy ? "clip.duplicate" : "clip.move", std::move(args));
                r && copy)
                if (const json::Value* made = r->find("id"); made && made->isString())
                    if (auto id = model::Id::parse(made->asString())) view_.selectClips({*id});
            return true;
        }
        return true;
    }
    if (e.type != T::Down) return e.type == T::Up;  // the lanes' gestures never start here
    const Hit hit = hitAt(e.pos);
    if (e.button == 3) {
        if (hit.clip) {
            const auto& sel = view_.selectedClips();
            if (std::find(sel.begin(), sel.end(), *hit.clip) == sel.end())
                view_.selectClips({*hit.clip});
            openClipMenu(*hit.clip, e.pos);
        }
        return true;
    }
    if (e.button != 1) return true;
    json::Value args = json::Value::object();
    switch (hit.kind) {
        case Hit::Kind::Play:  // launch it; the selection stays
            args["clip"] = hit.clip->str();
            (void)view_.runLauncher("launch.clip", std::move(args));
            break;
        case Hit::Kind::Body:
            if (e.clicks >= 2) {
                view_.selectClips({*hit.clip});
                if (view_.launcherCallbacks().open) view_.launcherCallbacks().open(*hit.clip);
                break;
            }
            if (e.mods & ui::kCtrl) {  // Ctrl adds (or takes back) one
                std::vector<model::Id> sel = view_.selectedClips();
                const auto it = std::find(sel.begin(), sel.end(), *hit.clip);
                if (it != sel.end())
                    sel.erase(it);
                else
                    sel.push_back(*hit.clip);
                view_.selectClips(std::move(sel));
            } else {
                const auto& sel = view_.selectedClips();
                if (std::find(sel.begin(), sel.end(), *hit.clip) == sel.end())
                    view_.selectClips({*hit.clip});
            }
            drag_ = Drag{*hit.clip, e.pos, false, hit};
            if (root()) root()->capture(this);
            break;
        case Hit::Kind::Stop:  // stop the track; nothing else changes
            args["track"] = hit.track.str();
            (void)view_.runLauncher("launch.stop", std::move(args));
            break;
        case Hit::Kind::Cell:
            if (e.clicks >= 2) {
                // An empty one-bar MIDI clip, opened: one undo step.
                args["track"] = hit.track.str();
                args["scene"] = hit.scene->str();
                args["notation"] = "voice midi; 1: r:*";
                if (auto r = view_.runLauncher("clip.add", std::move(args))) {
                    const json::Value* made = r->find("clip");
                    if (auto id = made && made->isString() ? model::Id::parse(made->asString())
                                                           : std::nullopt) {
                        view_.selectClips({*id});
                        if (view_.launcherCallbacks().open) view_.launcherCallbacks().open(*id);
                    }
                }
                break;
            }
            view_.selectCell(ArrangeView::Cell{hit.track, *hit.scene});
            break;
        case Hit::Kind::Arr: {  // back to the arrangement, when it is not
            const auto it = view_.launchState().find(hit.track);
            if (it != view_.launchState().end() &&
                it->second.plays != LaunchView::Plays::Arrangement) {
                args["track"] = hit.track.str();
                (void)view_.runLauncher("launch.arrangement", std::move(args));
            }
            break;
        }
        case Hit::Kind::None:
            break;
    }
    return true;
}

ui::Cursor LauncherPane::cursorAt(ui::Point p) const {
    if (resizing_ || p.x >= bounds().right() - kEdge) return ui::Cursor::ResizeHorizontal;
    if (drag_ && drag_->moving) {  // a clip in hand: an occupied cell refuses it
        const Hit over = hitAt(p);
        return over.scene && !dropAllowed(over) ? ui::Cursor::NotAllowed : ui::Cursor::Move;
    }
    return ui::Cursor::Arrow;
}

}  // namespace supple::views
