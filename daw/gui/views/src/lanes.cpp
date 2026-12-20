// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/lanes.h"
#include "supple/model/audio_warp.h"

#include "supple/views/envelope_lane.h"
#include "supple/views/item_body.h"
#include "supple/views/launcher.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/model/fade_shape.h"
#include "supple/model/source_mapping.h"
#include "supple/time/timeline.h"
#include "supple/ui/controls.h"
#include "supple/ui/design.h"

namespace supple::views {
namespace {

std::string_view typeToken(model::StripType t) {
    switch (t) {
        case model::StripType::Channel:
            return "channel";
        case model::StripType::Buss:
            return "buss";
        case model::StripType::Master:
            return "master";
    }
    return "ink";
}

double dbToGain(double db) { return std::pow(10.0, db / 20.0); }

}  // namespace

// Item chrome (names, take badges, lock marks) paints after the GL layer (a
// child paints after its parent).
class LaneLabels : public ui::Node {
  public:
    explicit LaneLabels(Lanes& lanes) : Node("lanes-labels"), lanes_(lanes) {}
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        const model::Session& s = lanes_.layout_.session();
        // The visible take envelopes by take, in the session's order within
        // one, gathered once: each item then finds its own without a scan.
        takeEnvelopes_.clear();
        // What this paint draws (also when the GL layers failed and
        // paintGl's reset never runs; round 165 F5).
        lanes_.stats_.labels.clear();
        lanes_.stats_.marks.clear();
        for (const auto& e : s.envelopes)
            if (e.value->visible && e.value->target.object.kind == model::Kind::Take)
                takeEnvelopes_.push_back({e.value->target.object, &*e.value});
        std::stable_sort(takeEnvelopes_.begin(), takeEnvelopes_.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (std::size_t i = 0; i < lanes_.layout_.rowCount(); ++i) {
            const ui::Rect row = lanes_.rowRect(i).intersect(bounds());
            if (row.empty()) continue;
            for (model::Id id : lanes_.rowItems_[i]) {
                const model::Item* item = s.items.find(id);
                if (!item) continue;
                const ui::Rect full = Lanes::clipFace(lanes_.itemRect(i, *item));
                const ui::Rect r = full.intersect(bounds());
                if (r.w < 24) continue;
                // The name bar is the item's top strip. Scrolled above the
                // view, it takes its label and marks with it: they are not
                // redrawn lower down, on the body.
                const bool barShown = full.y >= bounds().y - 0.5f;
                const model::Take* take =
                    item->activeTake ? s.takes.find(*item->activeTake) : nullptr;
                // An unnamed item draws no name on its lane (its place says
                // where it is); elsewhere views::objectName says it.
                std::string name = Lanes::itemLabel(s, *item);
                if (take && take->music) name = "</>  " + name;
                if (take && std::abs(take->playrate - 1.0) > 1e-6) {  // a stretched take says so
                    char rate[48];
                    std::snprintf(rate, sizeof rate, "%s%.3gx%s", name.empty() ? "" : "  \u00b7 ",
                                  take->playrate, take->preservePitch ? "" : " varispeed");
                    name += rate;
                }
                lanes_.stats_.labels.push_back(name);
                const auto* owner = s.tracks.find(item->track);
                const bool frozen = owner && owner->freeze;
                if (frozen) {
                    // Keep the label surface intact. The snowflake and broken
                    // baseline still identify a frozen take in a compact row.
                    if (Lanes::hasNameBar(full))
                        c.fillRect(Lanes::fadeArea(full).intersect(r),
                                   t.color("panel").withAlpha(.3f));
                    for (float x = r.x + 4; x < r.right(); x += 12)
                        c.fillRect({x, r.bottom() - 3, std::min(6.f, r.right() - x), 2},
                                   t.color("ink-quiet").withAlpha(.5f));
                }
                const bool laneMuted = owner && owner->laneMute;  // a master's prints (ADR-0057)
                const auto tint = Lanes::itemColor(t, *item, owner, lanes_.layout_.rows()[i].type);
                const bool dim =
                    item->mute || laneMuted || lanes_.layout_.heldTracks.contains(item->track);
                const auto style = ui::clipStyle(t, tint, dim);
                // In a compact row the label sits on the clip itself. In
                // Ochre its tape label can be much lighter than this face.
                const auto labelInk = Lanes::hasNameBar(full) ? style.label : t.on(style.face);
                // An item that does not follow the beat says what it follows: a
                // tempo change leaves "time" items at their seconds, and "pos"
                // items keep their length in seconds (their start follows).
                const model::Timebase tb = model::itemTimebase(s, *item);
                const char* follows = tb == model::Timebase::Time            ? "time"
                                      : tb == model::Timebase::BeatsPosition ? "pos"
                                                                             : nullptr;
                const float badgeRight = r.right() - (item->takes.size() > 1 ? 22.0f : 4.0f);
                float timebaseW = 0;
                if (follows && r.w > 70 && barShown) {
                    timebaseW = c.textWidth(follows, ui::Font::Mono, t.type("caption")) + 8;
                    const ui::Rect badge{badgeRight - timebaseW, r.y + 3, timebaseW, 12};
                    c.fillRound(badge, t.radius("s"), labelInk.withAlpha(0.11f));
                    c.text(badge, follows, ui::Font::Mono, t.type("caption"), labelInk,
                           ui::kCenter | ui::kMiddle);
                }
                // A following take (gui.md §4.3): the Follow mark and its own
                // key, as a launcher cell shows a following clip's, left of the
                // badges, in the name's ink.
                const std::string followMark = take ? takeFollowMark(*take) : std::string();
                float followW = 0;
                if (!followMark.empty() && r.w > 60 && barShown) {
                    followW = c.textWidth(followMark, ui::Font::UiBold, t.type("caption")) + 8;
                    c.text({badgeRight - timebaseW - followW, r.y, followW - 4, Lanes::kNameBar},
                           followMark, ui::Font::UiBold, t.type("caption"), labelInk,
                           ui::kRight | ui::kMiddle);
                }
                // Keep the label clear of the padlock and the snowflake an item may carry.
                const bool showType = barShown && r.w >= 96 && !item->locked && !frozen && take &&
                                      take->source && !take->music;
                if (showType)
                    ui::drawIcon(c, s.midi.find(*take->source) ? ui::Icon::Midi : ui::Icon::Audio,
                                 {r.x + 5, r.y, 14, Lanes::kNameBar}, labelInk.withAlpha(0.8f), 13);
                const float markX = r.x + (item->locked || showType ? 22.f : 6.f);
                if (frozen && barShown) ui::drawSnowflake(c, {markX + 5, r.y + 8}, 5.5f, labelInk);
                const float textX = frozen ? markX + 14.0f : markX;
                const float textW = std::max(0.0f, badgeRight - textX - 2.0f - timebaseW - followW);
                // A modulated FX of its heard take (ADR-0096 M5): the mark
                // right after the name, which elides before it; dimmed as a
                // slot's is, while every route is off or the track is frozen.
                const NameMark modMark =
                    kTakeNameMarksShown ? takeNameMark(s, item->activeTake) : NameMark{};
                const std::string markInk =
                    modMark.mark.empty() ? std::string()
                                         : (modMark.on && !frozen ? "signal-cv" : "ink-faint");
                lanes_.stats_.marks.push_back(markInk);
                const float modW =
                    modMark.mark.empty()
                        ? 0.0f
                        : c.textWidth(modMark.mark, ui::Font::UiBold, t.type("caption"));
                const float nameW = std::max(0.0f, textW - (modW > 0 ? modW + 4 : 0.0f));
                if (barShown)
                    c.text({textX, r.y, nameW, Lanes::kNameBar}, name, ui::Font::UiBold,
                           t.type("caption"), labelInk, ui::kLeft | ui::kMiddle);
                if (barShown && modW > 0 && textW >= modW) {
                    const float drawn =
                        name.empty()
                            ? -4.0f
                            : std::min(c.textWidth(name, ui::Font::UiBold, t.type("caption")),
                                       nameW);
                    c.fillRound({textX + drawn + 2, r.y + 2, modW + 4, Lanes::kNameBar - 4}, 3,
                                t.color("panel"));
                    c.text({textX + drawn + 4, r.y, modW + 1, Lanes::kNameBar}, modMark.mark,
                           ui::Font::UiBold, t.type("caption"), t.color(markInk),
                           ui::kLeft | ui::kMiddle);
                }
                // A badge when the item carries more than one take.
                if (item->takes.size() > 1 && barShown) {
                    const ui::Rect badge{r.right() - 18, r.y + 3, 14, 12};
                    c.fillRound(badge, t.radius("s"), t.color("raised"));
                    c.text(badge, std::to_string(item->takes.size()), ui::Font::Mono,
                           t.type("caption"), t.color("ink-quiet"), ui::kCenter | ui::kMiddle);
                }
                // A padlock for locked items.
                if (item->locked && barShown) {
                    ui::drawIcon(c, ui::Icon::Lock, {r.x + 4, r.y, 15, Lanes::kNameBar}, labelInk,
                                 14);
                }
                // Each take lane names its take (the heard one brighter).
                if (Lanes::showsTakeLanes(full, item->takes.size()))
                    for (std::size_t k = 0; k < item->takes.size(); ++k) {
                        const ui::Rect lane = Lanes::takeLaneRect(full, item->takes.size(), k);
                        if (lane.h < 18 || lane.bottom() < bounds().y || lane.y > bounds().bottom())
                            continue;
                        const model::Take* tk = s.takes.find(item->takes[k]);
                        std::string label =
                            tk && !tk->name.empty() ? tk->name : "Take " + std::to_string(k + 1);
                        const bool heard = item->activeTake == item->takes[k];
                        const float labelW = std::min(
                            r.w - 10, c.textWidth(label, ui::Font::Ui, t.type("caption")) + 9);
                        if (labelW < 16) continue;
                        const ui::Rect tag{r.x + 3, lane.y + 1, labelW, 14};
                        c.fillRound(tag, t.radius("s"),
                                    style.title.withAlpha(heard ? 0.96f : 0.77f));
                        c.text({tag.x + 4, tag.y, tag.w - 6, tag.h}, label, ui::Font::Ui,
                               t.type("caption"), labelInk.withAlpha(heard ? 1.f : 0.72f));
                    }
                if (take) {
                    const double start = model::itemSpan(s, *item).startSec;
                    auto tick = [&](double local, bool solid) {
                        const float x = lanes_.xAt(start + local);
                        if (x < r.x || x > r.right()) return;
                        const auto color = style.content;
                        c.fillRect({x, r.y + 18, 1, std::max(0.f, r.h - 18)},
                                   color.withAlpha(solid ? .8f : .6f));
                        if (solid) c.fillRect({x - 3, r.y + 17, 7, 5}, color);
                    };
                    const model::AudioWarpMap hitMap(*take);
                    if (take->transients)
                        for (double pos : take->transients->positions)
                            tick(item->loop ? (pos - take->startOffset) / model::audioSpeed(*take)
                                            : hitMap.itemAt(pos),
                                 false);
                    for (const auto& marker : take->stretchMarkers) tick(marker.itemPos, true);
                }
                if (item->activeTake) paintTakeEnvelopes(c, i, *item);
            }
        }
    }

  private:
    // The active take's visible envelopes over the item (gap log #22): the
    // curve as the engine plays it, its points; volume, pan and mute each in
    // a colour of their own.
    void paintTakeEnvelopes(ui::Canvas& c, std::size_t row, const model::Item& item) {
        const ui::Theme& t = c.theme();
        const model::Session& s = lanes_.layout_.session();
        const ui::Rect full = lanes_.itemRect(row, item);
        const ui::Rect area = Lanes::takeEnvArea(full);
        if (area.h < 8) return;
        const double start = model::itemSpan(s, item).startBeat;
        const float x0 = std::max(area.x, bounds().x),
                    x1 = std::min(area.right(), bounds().right());
        if (x1 <= x0) return;
        c.save();
        c.clip(full);
        const auto [first, last] = std::equal_range(
            takeEnvelopes_.begin(), takeEnvelopes_.end(), std::pair{*item.activeTake, nullptr},
            [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto e = first; e != last; ++e) {
            const model::Envelope& env = *e->second;
            const auto scale = envScale(env);
            if (!scale) continue;
            const ui::Color ink = t.color(env.target.param == "volume" ? "accent"
                                          : env.target.param == "pan"  ? "buss"
                                                                       : "armed")
                                      .withAlpha(env.active ? 1.0f : 0.4f);
            auto yOf = [&](double v) {
                return area.bottom() - static_cast<float>(scale->toNorm(v)) * area.h;
            };
            ui::Point prev{};
            bool have = false;
            for (float x = x0; x <= x1 + 3; x += 3) {
                const float px = std::min(x, x1);
                const double beat = s.timeMap->beatAt(std::max(0.0, lanes_.timeAt(px))) - start;
                const ui::Point p{px, yOf(envValueAt(env, beat, scale->reference()))};
                if (have) c.line(prev, p, ink, 1.5f);
                prev = p;
                have = true;
                if (px >= x1) break;
            }
            for (const model::EnvPoint& pt : env.points) {
                const float x = lanes_.xAt(s.timeMap->secondsAt(start + pt.pos));
                if (x < x0 - 3 || x > x1 + 3) continue;
                const ui::Point point{x, yOf(pt.value)};
                if (t.design() == ui::Design::Linen) {
                    c.fillRect({x - 3.5f, point.y - 3.5f, 7, 7}, t.color("ground"));
                    c.strokeRect({x - 3, point.y - 3, 6, 6}, ink, 1.75f);
                } else {
                    c.fillCircle(point, 3.75f, t.color("ground"));
                    c.strokeCircle(point, 3.25f, ink, 1.8f);
                }
            }
        }
        c.restore();
    }

    Lanes& lanes_;
    std::vector<std::pair<model::Id, const model::Envelope*>> takeEnvelopes_;
};

Lanes::Lanes(peaks::PeakService& peaks, Resolve resolve, const TrackLayout& rowLayout,
             const Viewport& view)
    : Node("lanes", ui::Role::Custom),
      peaks_(peaks),
      resolve_(std::move(resolve)),
      layout_(rowLayout),
      view_(view) {
    drawsGl = true;
    clipsChildren = true;
    emplace<LaneLabels>(*this);
}

void Lanes::rebuild() {
    sounding_.clear();
    soundingVersion_ = ~std::uint64_t{0};
    seams_.clear();
    seamsVersion_ = ~std::uint64_t{0};
    ++indexStats_.rebuilds;
    const model::Session& s = layout_.session();
    rowItems_.assign(layout_.rowCount(), {});
    indexStats_.items += s.items.size();
    for (const auto& e : s.items) {  // indexOf: the track's own row, never its lanes
        if (auto row = layout_.indexOf(e.value->track)) rowItems_[*row].push_back(e.id);
    }
    for (std::size_t row = 0; row < rowItems_.size(); ++row)
        if (rowItems_[row].size() > 1) sortRow(row);
    invalidate();
}

void Lanes::sortRow(std::size_t row) {
    // Resolve each timebase once. Drop moved or deleted ids in the same
    // pass, even when a whole group has left this track.
    const auto& s = layout_.session();
    auto& ids = rowItems_[row];
    std::vector<std::pair<double, model::Id>> starts;
    starts.reserve(ids.size());
    for (auto id : ids)
        if (const auto* item = s.items.find(id); item && item->track == layout_.rows()[row].track)
            starts.emplace_back(model::itemSpan(s, *item).startSec, id);
    std::sort(starts.begin(), starts.end());  // id breaks ties, last drawn wins
    ids.clear();
    for (const auto& start : starts) ids.push_back(start.second);
}

void Lanes::updateIndex(const model::Session& before, const std::set<model::Id>& items,
                        const std::set<model::Id>& tracks) {
    const auto& after = layout_.session();
    std::set<std::size_t> dirty;
    for (auto id : items) {
        const auto* old = before.items.find(id);
        const auto* now = after.items.find(id);
        const bool sameRow = old && now && old->track == now->track;
        if (sameRow &&
            model::itemSpan(before, *old).startSec == model::itemSpan(after, *now).startSec)
            continue;
        if (old && !sameRow)
            if (auto row = layout_.indexOf(old->track)) dirty.insert(*row);
        if (now)
            if (auto row = layout_.indexOf(now->track)) {
                if (!sameRow) rowItems_[*row].push_back(id);
                dirty.insert(*row);
            }
    }
    for (auto track : tracks)
        if (auto row = layout_.indexOf(track)) dirty.insert(*row);
    if (dirty.empty()) return;
    ++indexStats_.rebuilds;
    for (auto row : dirty) {
        sortRow(row);
        indexStats_.items += rowItems_[row].size();
    }
}

void Lanes::arrange(const ui::Canvas& canvas, const ui::Rect& r) {
    setBounds(r);
    for (const auto& c : children()) c->arrange(canvas, r);
}

ui::Rect Lanes::rowRect(std::size_t row) const {
    return {bounds().x, bounds().y + layout_.yOf(row) - view_.scrollY, bounds().w,
            layout_.heightOf(row)};
}

ui::Rect Lanes::itemRect(std::size_t row, const model::Item& item) const {
    const ui::Rect r = rowRect(row);
    const model::ItemSpan span = model::itemSpan(layout_.session(), item);
    const float x0 = xAt(span.startSec), x1 = xAt(span.endSec);
    return itemFrame(r, x0, x1);
}

const Lanes::Grid& Lanes::grid() {
    const auto b = bounds();
    const auto& map = layout_.session().timeMap;
    if (gridMap_ == map && gridStart_ == view_.startSeconds && gridZoom_ == view_.pixelsPerSecond &&
        gridX_ == b.x && gridWidth_ == b.w)
        return grid_;
    gridMap_ = map;
    gridStart_ = view_.startSeconds;
    gridZoom_ = view_.pixelsPerSecond;
    gridX_ = b.x;
    gridWidth_ = b.w;
    grid_.ticks.clear();
    grid_.stride = 1;
    grid_.narrowest = 1e9f;
    if (b.empty() || gridZoom_ <= 0 || !map) return grid_;
    const auto first = std::max(1, map->barBeat(map->beatAt(std::max(0.0, gridStart_))).bar);
    const auto last = std::max(first, map->barBeat(map->beatAt(timeAt(b.right()))).bar);
    // Keep work proportional to the screen even if hours fit in a window.
    // Phase is always relative to the first bar of the song.
    while (grid_.stride < (1 << 28) &&
           (last - first) / grid_.stride > std::max(1, static_cast<int>(b.w / 5)))
        grid_.stride *= 2;
    const std::int64_t start = 1 + (first - 1) / grid_.stride * grid_.stride;
    float previous = 0;
    for (std::int64_t n = start; n <= static_cast<std::int64_t>(last) + grid_.stride &&
                                 n <= std::numeric_limits<int>::max();
         n += grid_.stride) {
        const auto bar = static_cast<int>(n);
        const auto origin = map->beatOfBar(bar);
        const float left = xAt(map->secondsAt(origin));
        if (n > start) grid_.narrowest = std::min(grid_.narrowest, left - previous);
        previous = left;
        grid_.ticks.push_back({left, bar, 1, 0});
        if (bar > last || grid_.stride != 1) continue;
        const auto meter = map->meterAt(bar);
        const double unit = 4.0 / meter.denominator;
        for (int beat = 0; beat < meter.numerator; ++beat) {
            const double q = origin + beat * unit;
            const float x = beat ? xAt(map->secondsAt(q)) : left;
            const float next = xAt(map->secondsAt(q + unit));
            if (next < b.x || next - x < 10) continue;
            if (x > b.right()) break;
            if (beat) grid_.ticks.push_back({x, bar, beat + 1, 0});
            const int steps = next - x >= 110 ? 4 : next - x >= 52 ? 2 : 1;
            for (int k = 1; k < steps; ++k) {
                const auto fx = xAt(map->secondsAt(q + unit * k / steps));
                if (fx >= b.x && fx < b.right()) grid_.ticks.push_back({fx, bar, beat + 1, k});
            }
        }
    }
    return grid_;
}

void Lanes::paint(ui::Canvas& c) {
    c.save();
    c.clip(bounds());
    theme_ = &c.theme();
    const ui::Theme& t = c.theme();
    const auto b = bounds();
    c.fillRect(b, t.color("ground"));
    dimmedLaneSpans_.clear();
    for (std::size_t i = 0; i < layout_.rowCount(); ++i) {
        const ui::Rect r = rowRect(i);
        if (r.bottom() < b.y) continue;
        if (r.y > b.bottom()) break;
        const auto& row = layout_.rows()[i];
        c.fillRect(r, t.color(row.lane() || row.type == model::StripType::Buss ? "ground"
                              : i % 2                                          ? "lane-alt"
                                                                               : "lane"));
        c.fillRect({r.x, r.bottom() - 1, r.w, 1}, t.color("rule").withAlpha(0.68f));
    }
    for (const auto& tick : grid().ticks) {
        if (tick.x < b.x || tick.x >= b.right()) continue;
        const bool bar = tick.beat == 1 && !tick.sub;
        const bool major = bar && (tick.bar - 1) % 4 == 0;
        const auto line = t.color(bar ? "grid" : "grid-beat");
        c.fillRect({std::round(tick.x), b.y, 1, b.h}, major
                                                          ? line.toward(t.color("ink-faint"), 0.18f)
                                                          : line.withAlpha(tick.sub ? 0.55f
                                                                           : bar    ? 0.90f
                                                                                    : 0.82f));
    }
    for (std::size_t i = 0; i < layout_.rowCount(); ++i) {
        if (!layout_.rows()[i].lane()) continue;
        const ui::Rect r = rowRect(i);
        if (r.bottom() < b.y) continue;
        if (r.y > b.bottom()) break;
        c.save();
        c.clip(r);
        drawEnvelope(c, i, r);
        c.restore();
    }
    c.restore();
}

// An automation lane: the envelope's curve sampled every few pixels (so the
// segment shapes show as the engine plays them) and its points.
void Lanes::drawEnvelope(ui::Canvas& c, std::size_t row, const ui::Rect& r) {
    const ui::Theme& t = c.theme();
    const model::Session& s = layout_.session();
    c.fillRect(r, t.color("ground").withAlpha(0.28f));
    c.fillRect({r.x, r.bottom() - 1, r.w, 1}, t.color("rule").withAlpha(0.4f));
    const TrackRow& lane = layout_.rows()[row];
    const model::Envelope* env = lane.env ? s.envelopes.find(*lane.env) : nullptr;
    const auto scale = env           ? layout_.scaleOf(*env)
                       : lane.target ? layout_.scaleOf(*lane.target)
                                     : std::nullopt;
    if (!scale) return;
    // Modulation (ADR-0096): the band its routes can add around the base,
    // faint signal-cv under the curve, as a modulated control's span.
    const auto band = lane.target ? modulationBand(s, *lane.target, *scale, layout_.unipolarSource)
                                  : std::nullopt;
    const ui::Rect area = envArea(r);
    const float bx0 = std::max(area.x, bounds().x), bx1 = std::min(area.right(), bounds().right());
    // The written curve in its track's colour, as the track's items and notes
    // are (its strip type's when it has none), a group's lanes in the group's;
    // the modulation band and live value keep signal-cv.
    ui::Color trackInk = trackColor(t, s.tracks.find(lane.track), lane.type);
    if (const model::TrackGroup* g = s.groups.find(lane.track))
        if (const auto own = t.trackColor(g->color)) trackInk = *own;
    // An item's take effect plays only over the item, while its take is the
    // active one (session-model): elsewhere the lane is washed with ground
    // as a held track's items are (0.45 of the ink shows); edits there work
    // as anywhere. The title, drawn after, stays clear.
    auto dimSilent = [&] {
        const model::EnvTarget* target = env ? &env->target : lane.target ? &*lane.target : nullptr;
        if (!target || target->object.kind != model::Kind::Fx) return;
        const auto owner = layout_.takeFxOwner(target->object);
        if (!owner) return;
        const model::Item* item = s.items.find(owner->first);
        float x0 = r.x, x1 = r.x;  // played nowhere: all of it
        if (item && item->activeTake == owner->second) {
            const model::ItemSpan span = model::itemSpan(s, *item);
            x0 = xAt(span.startSec);
            x1 = xAt(span.endSec);
        }
        const ui::Color wash = t.color("ground").withAlpha(0.55f);
        auto dim = [&](float from, float to) {
            from = std::max(from, std::max(r.x, bounds().x));
            to = std::min(to, std::min(r.right(), bounds().right()));
            if (to - from < 0.5f) return;
            const ui::Rect d{from, r.y, to - from, r.h - 1};
            c.fillRect(d, wash);
            dimmedLaneSpans_.push_back(d);
        };
        dim(r.x, x0);
        dim(x1, r.right());
    };
    auto drawBand = [&](const std::function<double(float)>& baseAt) {
        if (!band) return;
        const ui::Color cv = t.color("signal-cv").withAlpha(0.35f);
        auto y = [&](double value) {
            return area.bottom() -
                   static_cast<float>(std::clamp(scale->toNorm(value), 0.0, 1.0)) * area.h;
        };
        for (float x = bx0; x < bx1; x += 3) {
            const double base = baseAt(x);
            // In the CLAP domain for a plug-in parameter (ADR-0096), so a
            // log cutoff's band follows its curve.
            const float top = y(modulatedValue(*scale, base, band->high)),
                        bottom = y(modulatedValue(*scale, base, band->low));
            c.fillRect({x, top, std::min(3.0f, bx1 - x), std::max(1.0f, bottom - top)}, cv);
        }
        // The live value (telemetry, M2) at the playhead: bright, from the
        // base to a dot, as on a modulated control.
        const auto live = liveOffset(s, *lane.target, layout_.liveOffsets);
        const float px = xAt(livePlayhead);
        if (!live || px < bx0 || px >= bx1) return;
        const double base = baseAt(px);
        const float from = y(base), to = y(modulatedValue(*scale, base, *live));
        const ui::Color bright = t.color("signal-cv");
        c.fillRect({px - 1, std::min(from, to), 2, std::max(1.0f, std::abs(to - from))}, bright);
        c.fillRect({px - 2.5f, to - 2.5f, 5, 5}, bright);
    };
    if (!env) {
        // A modulated parameter without automation: its value, and the band.
        const double base = lane.target ? targetValue(s, *lane.target, *scale) : 0.0;
        drawBand([base](float) { return base; });
        const float y = area.bottom() - static_cast<float>(scale->toNorm(base)) * area.h;
        c.fillRect({bx0, y, std::max(0.0f, bx1 - bx0), 1}, trackInk);
        dimSilent();
        model::Envelope probe;  // named as an envelope on the target would be
        if (lane.target) probe.target = *lane.target;
        c.text({r.x + 6, r.y, 200, 14}, envTitle(probe, s, &*scale), ui::Font::Ui,
               t.type("caption"), t.color("ink-quiet"));
        return;
    }
    const model::Id envId = *lane.env;
    double fallback = scale->reference();
    if (const model::Track* tr = s.tracks.find(env->target.object))
        fallback = env->target.param == "playrate" ? s.project->playrate.rate
                   : env->target.param == "volume" ? tr->volumeDb
                   : env->target.param == "pan"    ? tr->pan
                                                   : (tr->mute ? 1.0 : 0.0);
    if (const auto* g = s.groups.find(env->target.object); g && g->vca)
        fallback = env->target.param == "volume" ? g->vca->volumeDb : (g->vca->mute ? 1.0 : 0.0);
    const ui::Rect a = envArea(r);
    auto yOf = [&](double value) {
        return a.bottom() - static_cast<float>(scale->toNorm(value)) * a.h;
    };
    const ui::Color ink = trackInk.withAlpha(env->active ? 1.0f : 0.35f);
    // The unity / centre line for orientation.
    c.fillRect({a.x, yOf(scale->reference()), a.w, 1}, t.color("rule").withAlpha(0.35f));
    // Automation items replace the envelope where they sit: their boxes under
    // the curve, a header band (name or pool), a tick at each loop pass.
    const double visibleFrom = s.timeMap->beatAt(std::max(0.0, timeAt(bounds().x)));
    const double visibleTo = s.timeMap->beatAt(std::max(0.0, timeAt(bounds().right())));
    const EnvelopeCurve played(s, envId, *scale, visibleFrom, visibleTo);
    drawBand([&](float x) {
        return played.valueAt(s.timeMap->beatAt(std::max(0.0, timeAt(x))), fallback);
    });
    float titleRoom = 200;
    std::vector<std::pair<double, double>> covered;
    for (const auto& e : s.autoItems) {
        const model::AutomationItem& ai = *e.value;
        if (ai.envelope != envId) continue;
        covered.emplace_back(ai.position, ai.position + ai.length);
        const float ix0 = xAt(s.timeMap->secondsAt(ai.position)),
                    ix1 = xAt(s.timeMap->secondsAt(ai.position + ai.length));
        if (ix1 < bounds().x || ix0 > bounds().right()) continue;
        const ui::Rect box{ix0, r.y + 1, std::max(2.0f, ix1 - ix0), r.h - 2};
        c.fillRect(box, ink.withAlpha(0.10f));
        c.strokeRect(box, ink.withAlpha(0.5f));
        c.fillRect({box.x, box.y, box.w, kAutoHeader}, ink.withAlpha(0.28f));
        std::string label = ai.name.empty() ? "item" : ai.name;
        if (ai.music) label = "</>  " + label;
        if (ai.pool > 0) label += "  pool " + std::to_string(ai.pool);
        // Keep the item's header readable after scrolling into a long curve.
        // The strip already names the lane if the item takes the whole row.
        const float left = std::max(box.x, bounds().x);
        titleRoom = std::min(titleRoom, left - r.x - 10);
        const float w = box.right() - left - 6;
        if (w > 0)
            c.text({left + 4, box.y - 1, w, kAutoHeader}, label, ui::Font::Ui, t.type("caption"),
                   t.color("ink"));
        std::size_t glyphs = 0;
        for (const double base : model::visibleLoopPasses(ai.position, ai.length, ai.sourceLength,
                                                          ai.loop, visibleFrom, visibleTo)) {
            if (ai.loop && base > ai.position) {
                const float x = xAt(s.timeMap->secondsAt(base));
                c.fillRect({x, box.y + kAutoHeader, 1, box.h - kAutoHeader}, ink.withAlpha(0.4f));
            }
            for (const auto& point : ai.points) {
                if (++glyphs > 8192) break;
                const double at = base + point.pos;
                if (point.pos > ai.sourceLength || at >= ai.position + ai.length ||
                    at < visibleFrom || at > visibleTo)
                    continue;
                const float x = xAt(s.timeMap->secondsAt(at));
                c.strokeRect({x - 3, yOf(autoItemValue(ai, point.value)) - 3, 6, 6}, ink);
            }
            if (glyphs > 8192) break;
        }
    }
    const float x0 = std::max(a.x, bounds().x), x1 = std::min(a.right(), bounds().right());
    // Use one connected path. Independent strokes leave seams on sharp
    // changes of direction and cost a draw call for every sample.
    std::vector<ui::Point> curve;
    curve.reserve(static_cast<std::size_t>(std::max(0.f, x1 - x0) / 3) + 4);
    for (float x = x0; x <= x1 + 3; x += 3) {
        const float px = std::min(x, x1);
        const double beat = s.timeMap->beatAt(std::max(0.0, timeAt(px)));
        curve.push_back({px, yOf(played.valueAt(beat, fallback))});
        if (px >= x1) break;
    }
    if (curve.size() > 1) {
        curve.push_back({x1, r.bottom() - 1});
        curve.push_back({x0, r.bottom() - 1});
        c.fillPath(curve, ink.withAlpha(env->active ? 0.11f : 0.04f));
        curve.resize(curve.size() - 2);
        c.strokePath(curve, ink, 1.6f, false);
    }
    for (const model::EnvPoint& pt : env->points) {
        const float x = xAt(s.timeMap->secondsAt(pt.pos));
        if (x < x0 - 4 || x > x1 + 4) continue;
        if (std::any_of(covered.begin(), covered.end(), [&](const auto& span) {
                return pt.pos > span.first && pt.pos < span.second;
            }))
            continue;  // under an item: not what plays
        const ui::Point point{x, yOf(pt.value)};
        if (t.design() == ui::Design::Linen) {
            c.fillRect({x - 3.5f, point.y - 3.5f, 7, 7}, t.color("ground"));
            c.strokeRect({x - 3, point.y - 3, 6, 6}, ink, 1.75f);
        } else {
            c.fillCircle(point, 3.75f, t.color("ground"));
            c.strokeCircle(point, 3.25f, ink, 1.8f);
        }
    }
    dimSilent();
    if (titleRoom > 0)
        c.text({r.x + 6, r.y, titleRoom, 14},
               envTitle(*env, s, &*scale) + (env->active ? "" : " (off)"), ui::Font::Ui,
               t.type("caption"), t.color("ink-quiet"));
}

bool Lanes::showsTakeLanes(const ui::Rect& item, std::size_t takes) {
    return takes >= 2 && (item.h - kNameBar - 2) / static_cast<float>(takes) >= 14.0f;
}

ui::Rect Lanes::takeLaneRect(const ui::Rect& item, std::size_t takes, std::size_t index) {
    const float h =
        std::max(0.0f, item.h - kNameBar - 2) / static_cast<float>(std::max<std::size_t>(1, takes));
    return {item.x, item.y + kNameBar + h * static_cast<float>(index), item.w, h};
}

ui::Rect Lanes::takeEnvArea(const ui::Rect& item) {
    return {item.x, item.y + kNameBar + 1, item.w, std::max(1.0f, item.h - kNameBar - 4)};
}

ui::Rect Lanes::fadeArea(const ui::Rect& item) {
    if (!hasNameBar(item)) return item;
    return {item.x, item.y + kNameBar, item.w, item.h - kNameBar};
}

ui::Color Lanes::itemColor(const ui::Theme& theme, const model::Item& item,
                           const model::Track* track, model::StripType type) {
    if (const auto own = theme.trackColor(item.color)) return *own;
    return trackColor(theme, track, type);
}

ui::Color Lanes::trackColor(const ui::Theme& theme, const model::Track* track,
                            model::StripType type) {
    if (track)
        if (const auto own = theme.trackColor(track->color)) return *own;
    return theme.color(typeToken(type));
}

ui::Color Lanes::noteColor(const ui::Theme& theme, ui::Color item) {
    return ui::clipStyle(theme, item).content;
}

std::string Lanes::itemLabel(const model::Session& session, const model::Item& item) {
    const model::Take* take = item.activeTake ? session.takes.find(*item.activeTake) : nullptr;
    if (take && !take->name.empty()) return take->name;
    if (take && take->source)
        if (const model::MediaSource* media = session.media.find(*take->source)) {
            // The file's name without its folder and extension. Split by hand
            // on either separator: a project saved on Windows reads the same
            // on Linux and macOS, where std::filesystem would keep "C:\a\b".
            std::string_view name = media->path;
            if (const auto slash = name.find_last_of("/\\"); slash != std::string_view::npos)
                name.remove_prefix(slash + 1);
            if (const auto dot = name.rfind('.'); dot != std::string_view::npos && dot > 0)
                name = name.substr(0, dot);
            if (!name.empty()) return std::string(name);
        }
    return {};
}

const std::vector<CompSeam>& Lanes::compSeams(std::size_t row) const {
    const model::Session& s = layout_.session();
    if (s.version != seamsVersion_) {
        seams_.clear();
        seamsVersion_ = s.version;
    }
    auto it = seams_.find(row);
    if (it == seams_.end()) {
        auto seams =
            row < rowItems_.size() ? views::compSeams(s, rowItems_[row]) : std::vector<CompSeam>{};
        // Asked once per comp (its first seam's left piece stands for it) and
        // session version: the engine's read-back, through the app.
        if (compQuery) {
            std::map<model::Id, bool> asked;
            for (CompSeam& seam : seams) {
                const auto comp = compOf(s, seam.left);
                if (!comp) continue;
                const model::Id first = comp->pieces.front().item;
                auto found = asked.find(first);
                if (found == asked.end())
                    found =
                        asked.emplace(first, compDiffersFrom(s, seam.left, compQuery).has_value())
                            .first;
                seam.differs = found->second;
            }
        }
        it = seams_.emplace(row, std::move(seams)).first;
    }
    return it->second;
}

ui::Rect Lanes::envArea(const ui::Rect& row) {
    return {row.x, row.y + 4, row.w, std::max(1.0f, row.h - 8)};
}

void Lanes::paintGl(const ui::GlFrame& frame) {
    if (glFailed_ || !theme_) return;
    if (!bodies_) {
        auto b = ui::RectRenderer::create();
        auto n = ui::RectRenderer::create();
        auto s = ui::StripRenderer::create();
        if (!b || !n || !s) {
            std::fprintf(stderr, "lanes: GL layers unavailable: %s\n",
                         (!b   ? b.error()
                          : !n ? n.error()
                               : s.error())
                             .toString()
                             .c_str());
            glFailed_ = true;
            return;
        }
        bodies_.emplace(std::move(*b));
        notes_.emplace(std::move(*n));
        strips_.emplace(std::move(*s));
    }
    const model::Session& s = layout_.session();
    const ui::Theme& t = *theme_;
    stats_ = {};
    const ui::Rect clip = frame.clip.intersect(bounds());
    const double t0 = timeAt(clip.x), t1 = timeAt(clip.right());
    constexpr std::uint32_t noteBorder = 0;
    for (std::size_t i = 0; i < layout_.rowCount(); ++i) {
        const ui::Rect row = rowRect(i);
        if (row.bottom() <= clip.y) continue;
        if (row.y >= clip.bottom()) break;
        ++stats_.rows;
        const model::Track* rowTrack = s.tracks.find(layout_.rows()[i].track);
        const std::uint32_t shade = ui::packRgba(t.color("ground").withAlpha(0.5f));
        for (model::Id id : rowItems_[i]) {
            const model::Item* item = s.items.find(id);
            if (!item) continue;
            const model::ItemSpan span = model::itemSpan(s, *item);
            if (span.startSec >= t1) break;  // sorted by start
            if (span.endSec <= t0) continue;
            ++stats_.items;
            const model::Track* owner = s.tracks.find(item->track);
            const bool dim = item->mute || (owner && owner->laneMute) ||
                             layout_.heldTracks.contains(item->track);
            const ui::Color type = itemColor(t, *item, rowTrack, layout_.rows()[i].type);
            const auto style = ui::clipStyle(t, type, dim);
            const std::uint32_t note = ui::packRgba(style.content);
            const std::uint32_t wave = ui::packRgba(style.content.withAlpha(dim ? 1.f : 0.92f));
            const ui::Rect r = clipFace(itemRect(i, *item));
            bodies_->add(r, ui::packRgba(style.face), ui::packRgba(style.rim), t.radius("clip"),
                         hasNameBar(r) ? kNameBar : 0, ui::packRgba(style.title));
            if (t.design() == ui::Design::Linen && r.w >= 8)
                bodies_->add({r.x, r.y, r.w, 2}, ui::packRgba(style.rim));
            const model::Take* take = item->activeTake ? s.takes.find(*item->activeTake) : nullptr;
            if (!take || !take->source) continue;
            if (showsTakeLanes(r, item->takes.size())) {  // every take in its lane
                for (std::size_t ti = 0; ti < item->takes.size(); ++ti) {
                    const model::Take* tk = s.takes.find(item->takes[ti]);
                    if (!tk || !tk->source) continue;
                    const ui::Rect lane = takeLaneRect(r, item->takes.size(), ti);
                    const bool heard = item->activeTake == item->takes[ti];
                    if (heard)
                        bodies_->add(lane, ui::packRgba(style.face), ui::packRgba(style.rim));
                    const std::uint32_t ink =
                        heard ? wave : ui::packRgba(style.content.withAlpha(0.35f));
                    if (const model::MediaSource* m = s.media.find(*tk->source))
                        drawAudio(frame, lane, *item, *tk, *m, ink);
                    else if (const model::MidiSource* src = s.midi.find(*tk->source))
                        drawMidi(lane, *item, *tk, *src, heard ? note : ink, noteBorder,
                                 heard ? std::optional<model::Id>(id) : std::nullopt);
                }
            } else {
                const float top = hasNameBar(r) ? kNameBar + 2 : std::min(13.f, r.h * 0.52f);
                const float pad = r.w > 10 ? 2.f : 0.f;
                const ui::Rect inner{r.x + pad, r.y + top, r.w - 2 * pad,
                                     std::max(0.f, r.h - top - 3)};
                if (const model::MediaSource* m = s.media.find(*take->source))
                    drawAudio(frame, inner, *item, *take, *m, wave);
                else if (const model::MidiSource* src = s.midi.find(*take->source))
                    drawMidi(inner, *item, *take, *src, note, noteBorder, id);
            }
            drawFades(fadeArea(r), *item, wave, shade);
        }
        // A comp's seams: a line across the pieces at the seam's core, in
        // their outline colour, and a notch at its foot to take hold of.
        for (const CompSeam& seam : compSeams(i)) {
            const model::Item* left = s.items.find(seam.left);
            if (!left) continue;
            const float x = xAt(seam.seconds);
            if (x < clip.x - 4 || x > clip.right() + 4) continue;
            const ui::Rect r = itemRect(i, *left);
            const std::uint32_t edge =
                ui::packRgba(itemColor(t, *left, rowTrack, layout_.rows()[i].type).withAlpha(0.9f));
            if (seam.differs) {
                // Its comp differs from its edit group's (the engine's
                // read-back): the line is broken, every other 4 units.
                for (float y = r.y; y < r.bottom() - 4; y += 8) {
                    strips_->beginRun();
                    strips_->pair(x - 0.5f, y, std::min(y + 4, r.bottom() - 4), edge);
                    strips_->pair(x + 0.5f, y, std::min(y + 4, r.bottom() - 4), edge);
                    strips_->endRun();
                }
            } else {
                strips_->beginRun();
                strips_->pair(x - 0.5f, r.y, r.bottom(), edge);
                strips_->pair(x + 0.5f, r.y, r.bottom(), edge);
                strips_->endRun();
            }
            strips_->beginRun();
            strips_->pair(x - 3, r.bottom() - 4, r.bottom(), edge);
            strips_->pair(x + 3, r.bottom() - 4, r.bottom(), edge);
            strips_->endRun();
        }
    }
    bodies_->flush(frame);
    strips_->flush(frame);
    notes_->flush(frame);
}

// A fade is its gain curve over the item's body, and a shade over what the
// fade takes away (the part of the body above the curve).
void Lanes::drawFades(const ui::Rect& r, const model::Item& item, std::uint32_t rgba,
                      std::uint32_t shade) {
    const model::ItemSpan span = model::itemSpan(layout_.session(), item);
    auto curve = [&](double fromSec, double toSec, float t0, float t1, model::FadeShape shape,
                     double bend) {
        const float x0 = xAt(fromSec), x1 = xAt(toSec);
        const double secondsWide = std::abs((toSec - fromSec) * view_.pixelsPerSecond);
        const int steps = static_cast<int>(std::clamp(std::ceil(secondsWide / 1.5), 2.0, 256.0));
        if (drawFadeCurve(*strips_, r, x0, x1, t0, t1, shape, bend, steps, rgba, shade))
            ++stats_.fades;
    };
    if (item.fadeIn.length > 0)
        curve(span.startSec, span.startSec + item.fadeIn.length, 0.0f, 1.0f, item.fadeIn.shape,
              item.fadeIn.curve);
    if (item.fadeOut.length > 0)
        curve(span.endSec - item.fadeOut.length, span.endSec, 1.0f, 0.0f, item.fadeOut.shape,
              item.fadeOut.curve);
}

// The shared body drawing (item_body.h), placed by the timeline: content
// seconds and beats from the item's start, through the zoom, the scroll and
// the tempo map.
void Lanes::drawAudio(const ui::GlFrame& frame, const ui::Rect& r, const model::Item& item,
                      const model::Take& take, const model::MediaSource& source,
                      std::uint32_t rgba) {
    auto pyramid = peaks_.get(source.hash, resolve_(source));
    if (!pyramid) {
        ++stats_.pending;  // a placeholder until the worker delivers (onReady repaints)
        return;
    }
    const double itemStart = model::itemSpan(layout_.session(), item).startSec;
    const AudioWindow window{[&](float x) { return timeAt(x) - itemStart; }, view_.pixelsPerSecond,
                             item.loop};
    const float gain = static_cast<float>(dbToGain(item.gainDb + take.gainDb));
    stats_.columns += drawAudioBody(*strips_, frame, r, *pyramid, take, window, gain, rgba);
}

const std::vector<model::SoundingNote>& Lanes::soundingOf(model::Id item) {
    const model::Session& s = layout_.session();
    if (s.version != soundingVersion_) {
        sounding_.clear();
        soundingVersion_ = s.version;
    }
    auto it = sounding_.find(item);
    if (it == sounding_.end()) {
        const model::Item* found = s.items.find(item);
        std::vector<model::SoundingNote> heard;
        if (found) {
            const model::ItemSpan span = model::itemSpan(s, *found);
            heard = model::soundingNotes(s, item, span.startBeat, s.timeMap->beatAt(span.endSec));
        }
        it = sounding_.emplace(item, std::move(heard)).first;
    }
    return it->second;
}

void Lanes::drawMidi(const ui::Rect& r, const model::Item& item, const model::Take& take,
                     const model::MidiSource& source, std::uint32_t rgba, std::uint32_t border,
                     std::optional<model::Id> heard) {
    const time::TimeMap& tm = *layout_.session().timeMap;
    const model::ItemSpan span = model::itemSpan(layout_.session(), item);
    const double itemBeat = span.startBeat;
    MidiWindow window;
    window.xAt = [&](double beat) { return xAt(tm.secondsAt(itemBeat + beat)); };
    window.length = tm.beatAt(span.endSec) - itemBeat;
    window.from = std::max(0.0, tm.beatAt(std::max(0.0, timeAt(bounds().x))) - itemBeat);
    window.to =
        std::min(window.length, tm.beatAt(std::max(0.0, timeAt(bounds().right()))) - itemBeat);
    window.end = xAt(span.endSec);
    window.loop = item.loop;
    // A following take: its notes where they sound (gui.md §4.3).
    if (heard && take.follow != model::ClipFollow::None) {
        stats_.notes += drawSoundingBody(*notes_, r, soundingOf(*heard), take, source, window,
                                         itemBeat, rgba, border);
        return;
    }
    stats_.notes += drawMidiBody(*notes_, r, take, source, window, rgba, border);
}

}  // namespace supple::views
