// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/lanes.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/views/follow_words.h"

#include "supple/views/envelope_lane.h"
#include "supple/views/item_body.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/model/fade_shape.h"
#include "supple/model/note_gain.h"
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

// `draw(point, x)` for the points of a sorted curve from one x to another. A curve may hold a
// million: where more than four share half a pixel, the rest of them stay undrawn.
template <class Place, class Draw>
void forShownPoints(const std::vector<model::EnvPoint>& points, float from, float to,
                    const Place& place, const Draw& draw) {
    constexpr std::ptrdiff_t kCrowd = 4;
    const auto past = [&](auto first, float edge) {
        return std::partition_point(first, points.end(),
                                    [&](const auto& p) { return place(p) < edge; });
    };
    float crowd = from;  // where the present half pixel ends
    std::ptrdiff_t shared = 0;
    for (auto p = past(points.begin(), from); p != points.end();) {
        const float x = place(*p);
        if (x > to) return;
        if (x >= crowd) {
            crowd = x + 0.5f;
            shared = 0;
        }
        if (++shared > kCrowd) {
            p = past(p, crowd);
            continue;
        }
        draw(*p, x);
        ++p;
    }
}

// An envelope point: hollow over the lane, square in Linen and round elsewhere.
void drawEnvPoint(ui::Canvas& c, ui::Point at, ui::Color ink) {
    const auto& t = c.theme();
    if (t.design() == ui::Design::Linen) {
        c.fillRect({at.x - 3.5f, at.y - 3.5f, 7, 7}, t.color("ground"));
        c.strokeRect({at.x - 3, at.y - 3, 6, 6}, ink, 1.75f);
    } else {
        c.fillCircle(at, 3.75f, t.color("ground"));
        c.strokeCircle(at, 3.25f, ink, 1.8f);
    }
}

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
        // paintGl's reset never runs).
        lanes_.stats_.labels.clear();
        lanes_.stats_.missing = 0;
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
                const model::Take* take = model::activeTake(s, item);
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
                const bool laneMuted = owner && owner->laneMute;  // a master's prints (ADR-0056)
                const auto tint = Lanes::itemColor(t, *item, owner, lanes_.layout_.rows()[i].type);
                const bool missing = lanes_.missing(take);
                lanes_.stats_.missing += missing;
                const bool dim = item->mute || laneMuted || missing ||
                                 lanes_.layout_.heldTracks.contains(item->track);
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
                // Its file is not there: silent, whatever peaks are kept of it.
                if (missing && r.w > 60 && barShown) {
                    timebaseW += drawMissing(c, badgeRight - timebaseW, r.y + 2) + 3;
                }
                // A following take: the Follow mark and its own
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
                if (barShown)
                    c.text({textX, r.y, textW, Lanes::kNameBar}, name, ui::Font::UiBold,
                           t.type("caption"), labelInk, ui::kLeft | ui::kMiddle);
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
                        if (lanes_.missing(tk)) label += " (missing)";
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
                    const model::AudioWarpMap map(*take, model::loopSeconds(s, *item, *take));
                    const double pass = map.passSeconds();
                    const auto ticks = [&](double by) {
                        if (take->transients)
                            for (double pos : take->transients->positions)
                                tick(map.itemAt(pos) + by, false);
                        for (const auto& marker : take->stretchMarkers)
                            if (pass == 0 ||  // else the next pass begins there
                                map.inMarkedPass(marker.itemPos) == marker.itemPos)
                                tick(marker.itemPos + by, true);
                    };
                    if (pass > 0 && lanes_.xAt(start + pass) - lanes_.xAt(start) >= 8) {
                        // Every pass that shows. A hit can lie one before the marked one.
                        const auto passAt = [&](float x) {
                            const double at = lanes_.timeAt(x) - start;
                            return std::round((at - map.inMarkedPass(at)) / pass);
                        };
                        const ui::Rect seen = r.intersect(bounds());
                        for (double k = passAt(seen.x); k <= passAt(seen.right()) + 1; ++k)
                            ticks(k * pass);
                    } else  // too short to tell the passes apart
                        ticks(0);
                }
                if (item->activeTake) paintTakeEnvelopes(c, i, *item);
            }
        }
    }

  private:
    // The active take's visible envelopes over the item: the curve as the
    // engine plays it, and its points; volume, pan and mute each in a colour of
    // their own.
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
            forShownPoints(
                env.points, x0 - 3, x1 + 3,
                [&](const auto& pt) { return lanes_.xAt(s.timeMap->secondsAt(start + pt.pos)); },
                [&](const auto& pt, float x) { drawEnvPoint(c, {x, yOf(pt.value)}, ink); });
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

// Paints one automation lane: its modulation band, its automation items, the
// curve as it plays and its points.
class Lanes::EnvelopePainter {
  public:
    EnvelopePainter(Lanes& lanes, ui::Canvas& c, const TrackRow& lane, const ui::Rect& row)
        : lanes_(lanes), c_(c), t_(c.theme()), s_(lanes.layout_.session()), lane_(lane), row_(row) {
        env_ = lane.env ? s_.envelopes.find(*lane.env) : nullptr;
        scale_ = env_          ? lanes_.layout_.scaleOf(*env_)
                 : lane.target ? lanes_.layout_.scaleOf(*lane.target)
                               : std::nullopt;
        // The written curve in its track's colour, as the track's items and
        // notes are (its strip type's when it has none), a group's lanes in
        // the group's; the modulation band and live value keep signal-cv.
        ink_ = trackColor(t_, s_.tracks.find(lane.track), lane.type);
        if (const model::TrackGroup* g = s_.groups.find(lane.track))
            if (const auto own = t_.trackColor(g->color)) ink_ = *own;
        if (env_) ink_ = ink_.withAlpha(env_->active ? 1.0f : 0.35f);
    }
    void paint() {
        if (!scale_) return;
        if (env_)
            paintEnvelope();
        else
            paintValue();
    }

  private:
    float yOf(double value) const {
        return area_.bottom() - static_cast<float>(scale_->toNorm(value)) * area_.h;
    }
    float xOfBeat(double beat) const { return lanes_.xAt(s_.timeMap->secondsAt(beat)); }
    double beatOfX(float x) const { return s_.timeMap->beatAt(std::max(0.0, lanes_.timeAt(x))); }
    void paintTitle(const std::string& title, float room) {
        c_.text({row_.x + 6, row_.y, room, 14}, title, ui::Font::Ui, t_.type("caption"),
                t_.color("ink-quiet"));
    }
    void paintValue();
    void paintEnvelope();
    void paintBand(const std::function<double(float)>& baseAt);
    float paintItems();
    void paintCurve(const EnvelopeCurve& played, double fallback);
    void paintPoints();
    void dimSilent();

    Lanes& lanes_;
    ui::Canvas& c_;
    const ui::Theme& t_;
    const model::Session& s_;
    const TrackRow& lane_;
    const ui::Rect row_, area_ = envArea(row_);
    // The part of the lane in view.
    const float x0_ = std::max(area_.x, lanes_.bounds().x),
                x1_ = std::min(area_.right(), lanes_.bounds().right());
    const model::Envelope* env_ = nullptr;
    std::optional<EnvScale> scale_;
    ui::Color ink_;
};

// A modulated parameter without automation: its value, and the band.
void Lanes::EnvelopePainter::paintValue() {
    const double base = lane_.target ? targetValue(s_, *lane_.target, *scale_) : 0.0;
    paintBand([base](float) { return base; });
    c_.fillRect({x0_, yOf(base), std::max(0.0f, x1_ - x0_), 1}, ink_);
    dimSilent();
    model::Envelope probe;  // named as an envelope on the target would be
    if (lane_.target) probe.target = *lane_.target;
    paintTitle(envTitle(probe, s_, &*scale_), 200);
}

void Lanes::EnvelopePainter::paintEnvelope() {
    // The unity / centre line for orientation.
    c_.fillRect({area_.x, yOf(scale_->reference()), area_.w, 1}, t_.color("rule").withAlpha(0.35f));
    const double fallback = targetValue(s_, env_->target, *scale_);
    const EnvelopeCurve played(s_, *lane_.env, *scale_, {beatOfX(x0_), beatOfX(x1_)});
    paintBand([&](float x) { return played.valueAt(beatOfX(x), fallback); });
    const float titleRoom = paintItems();
    paintCurve(played, fallback);
    paintPoints();
    dimSilent();
    if (titleRoom > 0)
        paintTitle(envTitle(*env_, s_, &*scale_) + (env_->active ? "" : " (off)"), titleRoom);
}

// Modulation (ADR-0096): the band its routes can add around the base, faint
// signal-cv under the curve, as a modulated control's span.
void Lanes::EnvelopePainter::paintBand(const std::function<double(float)>& baseAt) {
    const auto band =
        lane_.target ? modulationBand(s_, *lane_.target, *scale_, lanes_.layout_.unipolarSource)
                     : std::nullopt;
    if (!band) return;
    const ui::Color bright = t_.color("signal-cv"), faint = bright.withAlpha(0.35f);
    // In the CLAP domain for a plug-in parameter, so a log cutoff's band
    // follows its curve.
    const auto y = [&](double value) {
        return area_.bottom() -
               static_cast<float>(std::clamp(scale_->toNorm(value), 0.0, 1.0)) * area_.h;
    };
    for (float x = x0_; x < x1_; x += 3) {
        const double base = baseAt(x);
        const float top = y(modulatedValue(*scale_, base, band->high)),
                    bottom = y(modulatedValue(*scale_, base, band->low));
        c_.fillRect({x, top, std::min(3.0f, x1_ - x), std::max(1.0f, bottom - top)}, faint);
    }
    // The live value (telemetry) at the playhead: bright, from the base to a
    // dot, as on a modulated control.
    const auto live = liveOffset(s_, *lane_.target, lanes_.layout_.liveOffsets);
    const float px = lanes_.xAt(lanes_.livePlayhead);
    if (!live || px < x0_ || px >= x1_) return;
    const double base = baseAt(px);
    const float from = y(base), to = y(modulatedValue(*scale_, base, *live));
    c_.fillRect({px - 1, std::min(from, to), 2, std::max(1.0f, std::abs(to - from))}, bright);
    c_.fillRect({px - 2.5f, to - 2.5f, 5, 5}, bright);
}

// Automation items replace the envelope where they sit: their boxes under the
// curve, a header band (name or pool), a tick at each loop pass. Returns the
// room they leave the lane's title.
float Lanes::EnvelopePainter::paintItems() {
    const ui::Rect& view = lanes_.bounds();
    const double from = beatOfX(view.x), to = beatOfX(view.right());
    float titleRoom = 200;
    for (const auto& e : s_.autoItems) {
        const model::AutomationItem& ai = *e.value;
        if (ai.envelope != *lane_.env) continue;
        const float left = xOfBeat(ai.position), right = xOfBeat(ai.position + ai.length);
        if (right < view.x || left > view.right()) continue;
        const ui::Rect box{left, row_.y + 1, std::max(2.0f, right - left), row_.h - 2};
        c_.fillRect(box, ink_.withAlpha(0.10f));
        c_.strokeRect(box, ink_.withAlpha(0.5f));
        c_.fillRect({box.x, box.y, box.w, kAutoHeader}, ink_.withAlpha(0.28f));
        std::string label = ai.name.empty() ? "item" : ai.name;
        if (ai.music) label = "</>  " + label;
        if (ai.pool > 0) label += "  pool " + std::to_string(ai.pool);
        // Keep the item's header readable after scrolling into a long curve.
        // The strip already names the lane if the item takes the whole row.
        const float shown = std::max(box.x, view.x), room = box.right() - shown - 6;
        titleRoom = std::min(titleRoom, shown - row_.x - 10);
        if (room > 0)
            c_.text({shown + 4, box.y - 1, room, kAutoHeader}, label, ui::Font::Ui,
                    t_.type("caption"), t_.color("ink"));
        std::size_t glyphs = 0;
        for (const double base :
             model::visibleLoopPasses(ai.position, ai.length, ai.sourceLength, ai.loop, from, to)) {
            if (ai.loop && base > ai.position)
                c_.fillRect({xOfBeat(base), box.y + kAutoHeader, 1, box.h - kAutoHeader},
                            ink_.withAlpha(0.4f));
            for (const auto& point : ai.points) {
                if (++glyphs > 8192) break;
                const double at = base + point.pos;
                if (point.pos > ai.sourceLength || at >= ai.position + ai.length || at < from ||
                    at > to)
                    continue;
                c_.strokeRect({xOfBeat(at) - 3, yOf(autoItemValue(ai, point.value)) - 3, 6, 6},
                              ink_);
            }
            if (glyphs > 8192) break;
        }
    }
    return titleRoom;
}

// One connected path: independent strokes leave seams on sharp changes of
// direction and cost a draw call for every sample.
void Lanes::EnvelopePainter::paintCurve(const EnvelopeCurve& played, double fallback) {
    std::vector<ui::Point> curve;
    curve.reserve(static_cast<std::size_t>(std::max(0.f, x1_ - x0_) / 3) + 4);
    for (float x = x0_; x <= x1_ + 3; x += 3) {
        const float px = std::min(x, x1_);
        curve.push_back({px, yOf(played.valueAt(beatOfX(px), fallback))});
        if (px >= x1_) break;
    }
    if (curve.size() < 2) return;
    curve.push_back({x1_, row_.bottom() - 1});
    curve.push_back({x0_, row_.bottom() - 1});
    c_.fillPath(curve, ink_.withAlpha(env_->active ? 0.11f : 0.04f));
    curve.resize(curve.size() - 2);
    c_.strokePath(curve, ink_, 1.6f, false);
}

// The envelope's own points; those under an automation item are not what plays.
void Lanes::EnvelopePainter::paintPoints() {
    const auto covered = [&](double pos) {
        return std::ranges::any_of(s_.autoItems, [&](const auto& e) {
            return e.value->envelope == *lane_.env && pos > e.value->position &&
                   pos < e.value->position + e.value->length;
        });
    };
    const auto beatOf = [&](const model::EnvPoint& point) {
        return env_->timebase == model::Timebase::Time ? s_.timeMap->beatAt(point.pos) : point.pos;
    };
    forShownPoints(
        env_->points, x0_ - 4, x1_ + 4, [&](const auto& point) { return xOfBeat(beatOf(point)); },
        [&](const auto& point, float x) {
            if (!covered(beatOf(point))) drawEnvPoint(c_, {x, yOf(point.value)}, ink_);
        });
}

// An item's take effect plays only over the item, while its take is the active
// one: elsewhere the lane is washed with ground as a held
// track's items are (0.45 of the ink shows); edits there work as anywhere. The
// title, drawn after, stays clear.
void Lanes::EnvelopePainter::dimSilent() {
    const model::EnvTarget* target = env_ ? &env_->target : lane_.target ? &*lane_.target : nullptr;
    if (!target || target->object.kind != model::Kind::Fx) return;
    const auto owner = lanes_.layout_.takeFxOwner(target->object);
    if (!owner) return;
    const model::Item* item = s_.items.find(owner->first);
    float x0 = row_.x, x1 = row_.x;  // played nowhere: all of it
    if (item && item->activeTake == owner->second) {
        const model::ItemSpan span = model::itemSpan(s_, *item);
        x0 = lanes_.xAt(span.startSec);
        x1 = lanes_.xAt(span.endSec);
    }
    const auto dim = [&](float from, float to) {
        from = std::max(from, std::max(row_.x, lanes_.bounds().x));
        to = std::min(to, std::min(row_.right(), lanes_.bounds().right()));
        if (to - from < 0.5f) return;
        const ui::Rect d{from, row_.y, to - from, row_.h - 1};
        c_.fillRect(d, t_.color("ground").withAlpha(0.55f));
        lanes_.dimmedLaneSpans_.push_back(d);
    };
    dim(row_.x, x0);
    dim(x1, row_.right());
}

void Lanes::drawEnvelope(ui::Canvas& c, std::size_t row, const ui::Rect& r) {
    c.fillRect(r, c.theme().color("ground").withAlpha(0.28f));
    c.fillRect({r.x, r.bottom() - 1, r.w, 1}, c.theme().color("rule").withAlpha(0.4f));
    EnvelopePainter(*this, c, layout_.rows()[row], r).paint();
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
    const model::Take* take = model::activeTake(session, &item);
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
            const model::Take* take = model::activeTake(s, item);
            const bool dim = item->mute || (owner && owner->laneMute) || missing(take) ||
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
            if (model::playsFades(take)) drawFades(fadeArea(r), *item, wave, shade);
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

bool Lanes::missing(const model::Take* take) const {
    return fileMissing(layout_.session(), take, peaks_, resolve_);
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
    // A following take: its notes where they sound.
    if (heard && take.follow != model::ClipFollow::None) {
        stats_.notes += drawSoundingBody(*notes_, r, soundingOf(*heard), take, source, window,
                                         itemBeat, rgba, border);
        return;
    }
    stats_.notes += drawMidiBody(*notes_, r, take, source, window, rgba, border);
}

}  // namespace supple::views
