// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/launcher.h"
#include "supple/model/active_take.h"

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

std::vector<model::Id> scenesInOrder(const model::Session& session) {
    std::vector<std::pair<int, model::Id>> order;
    for (const auto& e : session.scenes) order.emplace_back(e.value->order, e.id);
    std::sort(order.begin(), order.end());
    std::vector<model::Id> out;
    for (const auto& [o, id] : order) out.push_back(id);
    return out;
}

LauncherGrid::LauncherGrid(const model::Session& session) : scenes_(scenesInOrder(session)) {
    for (const auto& e : session.clips) clips_[e.value->track][e.value->scene] = e.id;
}

std::optional<std::size_t> LauncherGrid::columnOf(model::Id scene) const {
    const auto at = std::find(scenes_.begin(), scenes_.end(), scene);
    if (at == scenes_.end()) return std::nullopt;
    return static_cast<std::size_t>(at - scenes_.begin());
}

std::optional<model::Id> LauncherGrid::clip(model::Id track, model::Id scene) const {
    const auto row = clips_.find(track);
    if (row == clips_.end()) return std::nullopt;
    const auto cell = row->second.find(scene);
    if (cell == row->second.end()) return std::nullopt;
    return cell->second;
}

bool LauncherGrid::scenePlaying(const LaunchViews& views, model::Id scene) const {
    bool any = false;
    for (const auto& [track, cells] : clips_) {
        const auto cell = cells.find(scene);
        if (cell == cells.end()) continue;
        const auto it = views.find(track);
        if (it == views.end() || it->second.plays != LaunchView::Plays::Clip ||
            it->second.clip != cell->second)
            return false;
        any = true;
    }
    return any;
}

std::optional<std::size_t> LauncherColumns::columnAt(float px) const {
    if (px < x || px >= scenesRight()) return std::nullopt;
    const float offset = px - x + scroll;
    if (offset < 0) return std::nullopt;
    const auto column = static_cast<std::size_t>(offset / kColumn);
    if (column >= count) return std::nullopt;
    return column;
}

ui::Color clipColor(const ui::Theme& theme, const model::Session& session,
                    const model::Clip& clip) {
    if (const auto own = theme.trackColor(clip.color)) return *own;
    if (const model::Track* t = session.tracks.find(clip.track))
        if (const auto own = theme.trackColor(t->color)) return *own;
    return theme.color("channel");
}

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

namespace {

// A cell's face: the cell less the gaps between it and its neighbours.
ui::Rect faceOf(const ui::Rect& cell) { return {cell.x + 2, cell.y + 2, cell.w - 4, cell.h - 5}; }

// A row with cells: clips are on channels only.
bool isChannel(const TrackRow& row) { return !row.lane() && row.type == model::StripType::Channel; }

}  // namespace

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
    const ui::Rect inner = faceOf(cell);
    const float bar = std::min(Lanes::kNameBar, inner.h);
    return {inner.x + 1, inner.y + bar + 1, inner.w - 2, std::max(0.0f, inner.h - bar - 2)};
}

LauncherColumns LauncherPane::columns() const { return view_.launcherColumns(bounds()); }

const LaunchView* LauncherPane::playsOn(model::Id track) const {
    const auto it = view_.launchState().find(track);
    return it == view_.launchState().end() ? nullptr : &it->second;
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
    const auto at = tracks.rowAt(p.y - bounds().y + view_.viewport().scrollY);
    if (!at || !isChannel(tracks.rows()[*at])) return hit;
    hit.row = *at;
    hit.track = tracks.rows()[*at].track;
    const LauncherColumns cols = columns();
    if (p.x >= cols.arrX()) {
        hit.kind = Hit::Kind::Arr;
        return hit;
    }
    const auto col = cols.columnAt(p.x);
    if (!col) return hit;
    const LauncherGrid& grid = view_.launcherGrid();
    hit.scene = grid.scenes()[*col];
    hit.clip = grid.clip(hit.track, *hit.scene);
    const ui::Rect cell = cellRect(*at, *col);
    if (hit.clip)
        hit.kind = playZone(cell).contains(p) ? Hit::Kind::Play : Hit::Kind::Body;
    else
        hit.kind = grid.hasClips(hit.track) && stopZone(cell).contains(p) ? Hit::Kind::Stop
                                                                          : Hit::Kind::Cell;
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
    const model::Clip* c = view_.session().clips.find(clip);
    if (!c || !view_.lanesRect().contains(p)) return std::nullopt;
    const TrackLayout& tracks = view_.trackLayout();
    const auto at = view_.rowAt(p.y);
    if (!at || !isChannel(tracks.rows()[*at])) return std::nullopt;
    const double start = view_.gestures().snappedBeatAt(p.x, free);
    return ItemGestures::ClipGhost{tracks.rows()[*at].track, start,
                                   laidEnd(view_.session(), *c, start)};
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

template <typename Draw>
void LauncherPane::eachChannelRow(float top, float bottom, Draw draw) const {
    const TrackLayout& tracks = view_.trackLayout();
    for (std::size_t i = 0; i < tracks.rowCount(); ++i) {
        const ui::Rect r = arrRect(i);
        if (r.bottom() <= top) continue;
        if (r.y >= bottom) break;
        if (isChannel(tracks.rows()[i])) draw(i, tracks.rows()[i].track);
    }
}

void LauncherPane::paint(ui::Canvas& c) {
    stats = {};
    const ui::Theme& t = c.theme();
    theme_ = &t;
    const ui::Rect b = bounds();
    const TrackLayout& tracks = view_.trackLayout();
    const LauncherGrid& grid = view_.launcherGrid();
    const LauncherColumns cols = columns();
    c.fillRect(b, t.color("ground"));
    c.fillRect({cols.arrX(), b.y, LauncherColumns::kArr, b.h}, t.color("chrome"));
    c.save();
    c.clip(b);
    for (std::size_t i = 0; i < tracks.rowCount(); ++i) {
        const ui::Rect r = arrRect(i);
        if (r.bottom() > b.y && r.y < b.bottom())
            c.fillRect({b.x, r.bottom() - 1, b.w, 1}, t.color("rule"));
    }
    eachChannelRow(b.y, b.bottom(), [&](std::size_t row, model::Id track) {
        const ui::Rect r = arrRect(row);
        c.save();
        c.clip({b.x, r.y, cols.scenesRight() - b.x, r.h});
        for (std::size_t col = 0; col < cols.count; ++col) {
            const ui::Rect cell = cellRect(row, col);
            if (cell.right() <= b.x || cell.x >= cols.scenesRight()) continue;
            ++stats.cells;
            const auto id = grid.clip(track, grid.scenes()[col]);
            if (const model::Clip* clip = id ? view_.session().clips.find(*id) : nullptr)
                paintClip(c, cell, *id, *clip);
            else
                paintEmpty(c, cell, track, grid.scenes()[col]);
        }
        c.restore();
        paintArr(c, r, track);
    });
    paintDrop(c);
    // The Arr column's rule, and the pane's edge against the lanes.
    c.fillRect({cols.arrX(), b.y, 1, b.h}, t.color("rule"));
    c.fillRect({b.right() - 1, b.y, 1, b.h}, t.color("rule"));
    c.restore();
}

void LauncherPane::paintEmpty(ui::Canvas& c, const ui::Rect& cell, model::Id track,
                              model::Id scene) {
    const ui::Theme& t = c.theme();
    const ui::Rect face = faceOf(cell);
    const float radius = t.radius("s");
    ++stats.empty;
    c.fillRound(face, radius, t.color("lane"));
    c.strokeRound(face, radius, t.color("rule").withAlpha(0.7f));
    if (view_.selectedCell() == ArrangeView::Cell{track, scene}) {
        c.strokeRound(face, radius, t.color("focus"), 2);
        ++stats.selected;
    }
    // The stop square. A track without clips always follows the arrangement,
    // so there is nothing to stop.
    if (!view_.launcherGrid().hasClips(track)) return;
    const float k = 7;
    c.fillRect({cell.x + (cell.w - k) / 2, cell.y + (cell.h - k) / 2, k, k},
               t.color("ink-quiet").withAlpha(0.6f));
    ++stats.squares;
}

void LauncherPane::paintClip(ui::Canvas& c, const ui::Rect& cell, model::Id id,
                             const model::Clip& clip) {
    const ui::Theme& t = c.theme();
    const ui::Rect face = faceOf(cell);
    const float radius = t.radius("s"), caption = t.type("caption");
    ++stats.clips;
    const LaunchView* plays = playsOn(clip.track);
    const bool playing = plays && plays->plays == LaunchView::Plays::Clip && plays->clip == id;
    const bool held = plays && plays->plays == LaunchView::Plays::Held && plays->clip == id;
    // A clip a press would be refused for draws as a muted one does; the
    // refusal of a click says why.
    const bool refused = view_.launchRefusals().clips.contains(id);
    if (refused) {
        ++stats.refused;
        stats.refusedClips.push_back(id);
    }
    const bool missing =
        fileMissing(view_.session(), model::activeTake(view_.session(), &clip), peaks_, resolve_);
    stats.missing += missing;
    const bool silent = clip.mute || refused || missing;
    const float dim = silent ? 0.45f : 1.0f;
    const auto style = ui::clipStyle(t, clipColor(t, view_.session(), clip), silent);
    c.fillRound(face, radius, style.face);
    const ui::Rect name{face.x, face.y, face.w, std::min(Lanes::kNameBar, face.h)};
    c.save();
    c.clip(name);
    c.fillRound(face, radius, style.title);
    c.restore();
    c.strokeRound(face, radius, style.rim);
    const ui::Rect symbol{name.x + 1, name.y, 14, name.h};
    if (playing)
        drawPlaying(c, symbol);
    else
        drawPlay(c, symbol, style.label.withAlpha(dim));
    const std::string keyMark = clipKeyMark(clip);
    const ui::Rect body = bodyRect(cell);
    const float strip = keyStrip(body, keyMark);
    if (strip > 0)
        c.text({body.x + 2, body.bottom() - strip, body.w - 4, strip}, keyMark, ui::Font::Ui,
               caption,
               style.content.withAlpha(dim * (clip.follow != model::ClipFollow::None ? 1.f : 0.8f)),
               ui::kRight | ui::kMiddle);
    stats.keys.push_back(strip > 0 ? keyMark : std::string());
    if (missing && body.h >= 15) drawMissing(c, body.right() - 1, body.y + 1);
    // An unnamed clip draws no name: its row and column say its track and
    // scene (a refusal calls it by objectName's words).
    const std::string fit =
        c.elide(clip.name, ui::Font::UiBold, caption, std::max(0.0f, name.w - 18));
    if (!fit.empty())
        c.text({name.x + 15, name.y, name.w - 16, name.h}, fit, ui::Font::UiBold, caption,
               style.label.withAlpha(dim), ui::kLeft | ui::kMiddle);
    stats.names.push_back(fit);
    if (playing || held) {
        c.strokeRound(face, radius, t.color("playing"), 2);
        ++(playing ? stats.playing : stats.held);
    }
    if (playing && plays->position && clip.length > 0) {
        const double done = std::clamp(*plays->position / clip.length, 0.0, 1.0);
        const ui::Rect line{face.x + 1, face.bottom() - 4, face.w - 2, 3};
        c.fillRect(line, t.on(t.color("playing")));
        c.fillRect({line.x, line.y, static_cast<float>(done) * line.w, line.h}, t.color("playing"));
    }
    if (plays && plays->queued == LaunchView::Queued::Clip && plays->queuedClip == id) {
        strokeDashed(c, face.inset(-1), t.color("playing"));
        ++stats.queued;
    }
    if (view_.selection().hasClip(id)) {
        c.strokeRound(face.inset(-1), radius, t.color("focus"), 2);
        if (face.w > 8 && face.h > 8) c.strokeRound(face.inset(1), radius, t.color("ground"), 1);
        ++stats.selected;
    }
}

void LauncherPane::paintArr(ui::Canvas& c, const ui::Rect& r, model::Id track) {
    const ui::Theme& t = c.theme();
    const LaunchView* plays = playsOn(track);
    const ui::Point dot{r.x + r.w / 2, r.y + r.h / 2};
    if (plays && plays->plays != LaunchView::Plays::Arrangement) {
        c.strokeCircle(dot, 3.5f, t.color("ink-faint"));
        return;
    }
    c.fillCircle(dot, 7, t.color("playing").withAlpha(0.15f));
    c.fillCircle(dot, 3.5f, t.color("playing"));
    ++stats.arrLit;
}

void LauncherPane::paintDrop(ui::Canvas& c) {
    if (dropAt_) {
        if (const Hit over = hitAt(*dropAt_); over.scene) paintItemsDrop(c, over);
        return;
    }
    if (!drag_ || !drag_->moving || !drag_->over.scene) return;
    const auto column = view_.launcherGrid().columnOf(*drag_->over.scene);
    if (!column) return;
    stats.dropTakes = dropAllowed(drag_->over);
    c.strokeRect(cellRect(drag_->over.row, *column).inset(2),
                 c.theme().color(stats.dropTakes ? "focus" : "meter-clip"), 1.5f);
    ++stats.dropShown;
}

// Items from the lanes: each one's cell, outlined as it would take its clip.
// One past the rows or the scenes, or on a lane, refuses the whole drop, and
// the cell under the pointer says so.
void LauncherPane::paintItemsDrop(ui::Canvas& c, const Hit& over) {
    const ui::Theme& t = c.theme();
    const TrackLayout& tracks = view_.trackLayout();
    const LauncherGrid& grid = view_.launcherGrid();
    const auto column = grid.columnOf(*over.scene);
    if (!column) return;
    const ui::Color takesIt = t.color("focus"), refusesIt = t.color("meter-clip");
    const ui::Rect b = bounds();
    const ui::Rect shown{b.x, b.y, columns().scenesRight() - b.x, b.h};
    const auto rows = static_cast<std::ptrdiff_t>(tracks.rowCount());
    const auto scenes = static_cast<std::ptrdiff_t>(grid.scenes().size());
    Hidden hidden;
    c.save();
    c.clip(shown);
    bool taken = !dropRefused_ && !over.clip;
    for (const DropCell& at : dropCells_) {
        const std::ptrdiff_t row = static_cast<std::ptrdiff_t>(over.row) + at.row;
        const std::ptrdiff_t scene = static_cast<std::ptrdiff_t>(*column) + at.scene;
        if (row < 0 || row >= rows || tracks.rows()[static_cast<std::size_t>(row)].lane() ||
            scene < 0 || scene >= scenes) {
            taken = false;
            continue;
        }
        if (at.row == 0 && at.scene == 0) continue;  // drawn last, with the drop's verdict
        const TrackRow& target = tracks.rows()[static_cast<std::size_t>(row)];
        const bool takes = isChannel(target) &&
                           !grid.clip(target.track, grid.scenes()[static_cast<std::size_t>(scene)]);
        const ui::Rect cell =
            cellRect(static_cast<std::size_t>(row), static_cast<std::size_t>(scene));
        if (cell.intersect(shown).empty()) {
            const bool beside = cell.x >= shown.right() || cell.right() <= shown.x;
            hidden.right += cell.x >= shown.right();
            hidden.left += cell.right() <= shown.x;
            hidden.below += !beside && cell.y >= shown.bottom();
            hidden.above += !beside && cell.bottom() <= shown.y;
            ++stats.dropHidden;
        }
        c.strokeRect(cell.inset(2), takes ? takesIt : refusesIt, 1.5f);
        ++stats.dropShown;
    }
    stats.dropTakes = taken;
    const ui::Rect under = cellRect(over.row, *column);
    c.strokeRect(under.inset(2), taken ? takesIt : refusesIt, 1.5f);
    ++stats.dropShown;
    if (stats.dropHidden > 0) paintHidden(c, hidden, shown, under);
    c.restore();
}

// On the pointer's row at the right or left, in its column at the bottom or
// top: the pane does not scroll under a drag.
void LauncherPane::paintHidden(ui::Canvas& c, const Hidden& hidden, const ui::Rect& shown,
                               const ui::Rect& under) const {
    const ui::Theme& t = c.theme();
    const float w = 26, h = 16;
    const float midY = std::clamp(under.y + under.h / 2, shown.y + h / 2, shown.bottom() - h / 2);
    const float midX = std::clamp(under.x + under.w / 2, shown.x + w / 2, shown.right() - w / 2);
    const std::size_t most = std::max({hidden.right, hidden.left, hidden.below, hidden.above});
    const ui::Rect tag = most == hidden.right  ? ui::Rect{shown.right() - w - 2, midY - h / 2, w, h}
                         : most == hidden.left ? ui::Rect{shown.x + 2, midY - h / 2, w, h}
                         : most == hidden.below
                             ? ui::Rect{midX - w / 2, shown.bottom() - h - 2, w, h}
                             : ui::Rect{midX - w / 2, shown.y + 2, w, h};
    c.fillRect(tag, t.color("panel"));
    c.strokeRect(tag, t.color("focus"), 1.0f);
    c.text(tag, "+" + std::to_string(stats.dropHidden), ui::Font::UiBold, t.type("caption"),
           t.color("focus"), ui::kCenter | ui::kMiddle);
}

// An audio clip's own fades over its body, as an item's are drawn: the period runs across `full`,
// each pass fading in from its start and out to its end, so the cell shows one pass's. A fade
// longer than the period is accepted (as the engine accepts it) and shows only the share a pass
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
    const LauncherGrid& grid = view_.launcherGrid();
    const LauncherColumns cols = columns();
    const ui::Rect clip = frame.clip.intersect(bounds());
    stats.notes = stats.columns = stats.pending = stats.fades = 0;
    eachChannelRow(clip.y, clip.bottom(), [&](std::size_t row, model::Id track) {
        for (std::size_t col = 0; col < cols.count; ++col)
            if (const auto id = grid.clip(track, grid.scenes()[col]))
                if (const model::Clip* held = view_.session().clips.find(*id))
                    paintBody(frame, cellRect(row, col), *id, *held, cols.scenesRight());
    });
    strips_->flush(frame);
    notes_->flush(frame);
}

void LauncherPane::paintBody(const ui::GlFrame& frame, const ui::Rect& cell, model::Id id,
                             const model::Clip& clip, float right) {
    const model::Session& s = view_.session();
    const model::Take* take = model::activeTake(s, &clip);
    if (clip.length <= 0 || !take || !take->source) return;
    const ui::Rect full = bodyRect(cell);  // the period's span
    ui::Rect body = full;
    body.h -= keyStrip(full, clipKeyMark(clip));
    body.w = std::min(full.right(), right) - full.x;
    if (body.w <= 2 || body.h < 4 || body.right() <= bounds().x) return;
    const ui::Theme& t = *theme_;
    const auto style = ui::clipStyle(t, clipColor(t, s, clip),
                                     clip.mute || view_.launchRefusals().clips.contains(id) ||
                                         fileMissing(s, take, peaks_, resolve_));
    const auto ink = ui::packRgba(style.content);
    if (const model::MidiSource* src = s.midi.find(*take->source)) {
        MidiWindow window;
        window.xAt = [&](double beat) {
            return full.x + static_cast<float>(beat / clip.length) * full.w;
        };
        window.length = clip.length;
        window.from = 0;
        window.to = clip.length;
        window.end = body.right();
        window.loop = clip.loop.on;
        stats.notes += drawMidiBody(*notes_, body, *take, *src, window, ink, 0);
        return;
    }
    const model::MediaSource* media = s.media.find(*take->source);
    if (!media) return;
    if (auto pyramid = peaks_.get(media->hash, resolve_(*media))) {
        const AudioWindow window = clipWindow(
            model::clipWindow(s, clip, *take),
            [&](float x) { return static_cast<double>((x - full.x) / full.w) * clip.length; },
            static_cast<double>(full.w) / clip.length);
        stats.columns += drawAudioBody(
            *strips_, frame, body, *pyramid, *take, window,
            static_cast<float>(std::pow(10.0, (clip.gainDb + take->gainDb) / 20.0)), ink);
    } else {
        ++stats.pending;  // the worker's delivery repaints
    }
    const std::uint32_t shade = ui::packRgba(t.color("ground").withAlpha(0.5f));  // as the lanes'
    stats.fades += drawClipFades(body, full, clip, ink, shade);
}

bool LauncherPane::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    switch (e.type) {
        case T::Wheel:
            return false;  // the view scrolls the rows
        case T::Cancel:
            resizing_ = false;
            if (drag_) view_.gestures().showClipGhost(std::nullopt);
            drag_.reset();
            invalidate();
            return true;
        case T::Down:
            if (!resizing_ && !drag_) press(e);
            return true;
        case T::Move:
            if (resizing_) view_.dragLauncherWidth(pressWidth_ + e.pos.x - pressX_);
            if (drag_) dragTo(e);
            return resizing_ || drag_;
        case T::Up:
            if ((resizing_ || drag_) && root()) root()->capture(nullptr);
            resizing_ = false;
            if (drag_) drop(e);
            return true;  // the lanes' gestures never start here
        default:
            return resizing_ || drag_;
    }
}

void LauncherPane::press(const ui::PointerEvent& e) {
    if (e.button == 1 && e.pos.x >= bounds().right() - kEdge) {
        resizing_ = true;
        pressX_ = e.pos.x;
        pressWidth_ = bounds().w;
        if (root()) root()->capture(this);
        return;
    }
    const Hit hit = hitAt(e.pos);
    if (e.button == 3 && hit.clip) {
        pickClip(*hit.clip);
        openClipMenu(*hit.clip, e.pos);
    }
    if (e.button != 1) return;
    switch (hit.kind) {
        case Hit::Kind::Play:  // the selection stays
            (void)view_.runLauncher("launch.clip",
                                    json::Value::object({{"clip", hit.clip->str()}}));
            break;
        case Hit::Kind::Body:
            pressClip(e, hit);
            break;
        case Hit::Kind::Stop:
            (void)view_.runLauncher("launch.stop",
                                    json::Value::object({{"track", hit.track.str()}}));
            break;
        case Hit::Kind::Cell:
            if (e.clicks >= 2)
                addClip(hit);
            else
                view_.selectCell(ArrangeView::Cell{hit.track, *hit.scene});
            break;
        case Hit::Kind::Arr:
            if (const LaunchView* plays = playsOn(hit.track);
                plays && plays->plays != LaunchView::Plays::Arrangement)
                (void)view_.runLauncher("launch.arrangement",
                                        json::Value::object({{"track", hit.track.str()}}));
            break;
        case Hit::Kind::None:
            break;
    }
}

// A press on a selected clip keeps the others selected: it may drag them, or
// open the menu for them all. The keys go to the clips either way.
void LauncherPane::pickClip(model::Id clip) {
    const Selection& selection = view_.selection();
    view_.selectClips(selection.hasClip(clip) ? selection.clips() : std::vector{clip});
}

void LauncherPane::pressClip(const ui::PointerEvent& e, const Hit& hit) {
    const model::Id clip = *hit.clip;
    if (e.clicks >= 2) {
        view_.selectClips({clip});
        if (view_.launcherCallbacks().open) view_.launcherCallbacks().open(clip);
        return;
    }
    if (e.mods & ui::kCtrl) {  // adds the clip, or takes it back
        std::vector<model::Id> selected = view_.selection().clips();
        if (std::erase(selected, clip) == 0) selected.push_back(clip);
        view_.selectClips(std::move(selected));
    } else {
        pickClip(clip);
    }
    drag_ = Drag{clip, e.pos, false, hit};
    if (root()) root()->capture(this);
}

// An empty one-bar MIDI clip, opened: one undo step.
void LauncherPane::addClip(const Hit& hit) {
    const auto made =
        view_.runLauncher("clip.add", json::Value::object({{"track", hit.track.str()},
                                                           {"scene", hit.scene->str()},
                                                           {"notation", "voice midi; 1: r:*"}}));
    const auto id = made ? idIn(*made, "clip") : std::nullopt;
    if (!id) return;
    view_.selectClips({*id});
    if (view_.launcherCallbacks().open) view_.launcherCallbacks().open(*id);
}

void LauncherPane::dragTo(const ui::PointerEvent& e) {
    if (std::hypot(e.pos.x - drag_->press.x, e.pos.y - drag_->press.y) > kDragStart)
        drag_->moving = true;
    if (!drag_->moving) return;
    drag_->over = hitAt(e.pos);
    view_.gestures().showClipGhost(timelineGhost(drag_->clip, e.pos, (e.mods & ui::kShift) != 0));
    invalidate();
}

void LauncherPane::drop(const ui::PointerEvent& e) {
    const Drag held = *drag_;
    drag_.reset();
    view_.gestures().showClipGhost(std::nullopt);
    invalidate();
    if (!held.moving) return;
    // Onto the timeline: a copy of the clip's takes as an item, snapped as an
    // item's drag is (Shift: free).
    if (const auto ghost = timelineGhost(held.clip, e.pos, (e.mods & ui::kShift) != 0)) {
        (void)view_.runLauncher("item.add", json::Value::object({{"track", ghost->track.str()},
                                                                 {"clip", held.clip.str()},
                                                                 {"position", ghost->start}}));
        return;
    }
    const Hit over = hitAt(e.pos);
    if (!dropAllowed(over)) return;
    const bool copy = (e.mods & ui::kCtrl) != 0;
    const auto done = view_.runLauncher(copy ? "clip.duplicate" : "clip.move",
                                        json::Value::object({{"clip", held.clip.str()},
                                                             {"track", over.track.str()},
                                                             {"scene", over.scene->str()}}));
    if (const auto id = done && copy ? idIn(*done, "id") : std::nullopt) view_.selectClips({*id});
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
