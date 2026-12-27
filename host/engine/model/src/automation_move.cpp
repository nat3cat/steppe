// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/automation_move.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace supple::model {
namespace {
constexpr double kSame = 1e-6;  // beats: a point this near to an edge lies on it

using Points = std::vector<EnvPoint>;

auto firstAfter(const Points& points, double pos) {
    return std::upper_bound(points.begin(), points.end(), pos,
                            [](double x, const EnvPoint& p) { return x < p.pos; });
}
auto firstFrom(const Points& points, double pos) {
    return std::lower_bound(points.begin(), points.end(), pos,
                            [](const EnvPoint& p, double x) { return p.pos < x; });
}

// An edge where a point is as good as on it is that point's.
double onPoint(const Points& points, double pos) {
    const auto near = firstFrom(points, pos - kSame);
    return near != points.end() && near->pos <= pos + kSame ? near->pos : pos;
}

EvenScale scaleFor(const ScaleOf& scaleOf, const EnvTarget& target) {
    return scaleOf ? scaleOf(target) : EvenScale{};
}

// The curve up to `edge`, which its last point is at.
Points upTo(const Points& points, const EnvCurve& curve, double edge) {
    const auto end = firstFrom(points, edge);
    if (end == points.begin()) return {{edge, curve.before(edge, 0)}};
    const auto last = std::prev(end);
    Points out(points.begin(), last);
    if (end == points.end()) {
        out.push_back(*last);
        out.push_back({edge, last->value, last->shape});
        return out;
    }
    const Points piece = curve.piece(last->pos, edge);
    out.insert(out.end(), piece.begin(), piece.end());
    if (last->shape == PointShape::Square) out.back().shape = PointShape::Square;
    return out;
}

// The curve from `edge` on, which its first point is at.
Points from(const Points& points, const EnvCurve& curve, double edge) {
    const auto next = firstAfter(points, edge);
    if (next == points.end()) return {{edge, curve.at(edge, 0), points.back().shape}};
    Points out = curve.piece(edge, next->pos);
    out.pop_back();
    out.insert(out.end(), next, points.end());
    return out;
}

// `right` after `left`, whose last point is where the first of `right` is: a step, where their
// values differ.
void append(Points& left, const Points& right) {
    if (!left.empty() && !right.empty() && left.back().value == right.front().value)
        left.pop_back();
    left.insert(left.end(), right.begin(), right.end());
}

bool flat(const Points& points, double value) {
    return std::all_of(points.begin(), points.end(),
                       [&](const EnvPoint& p) { return p.value == value; });
}

// Two values of a curve that differ only by how they were reckoned.
bool same(double a, double b, double scale) { return std::abs(a - b) <= 1e-9 * std::abs(scale); }

// Whether the curve plays the same without a point: `before` and `next` are its neighbours, null at
// an end of the curve, which is held from there.
bool idle(const EnvPoint* before, const EnvPoint& p, const EnvPoint* next, const auto& curveOf) {
    const auto level = [&](const EnvPoint* other) {
        return !other || same(other->value, p.value, p.value);
    };
    if (level(before) && level(next)) return true;
    if (!before || !next || before->shape != p.shape) return false;
    if (p.shape == PointShape::Square) return level(before);
    if (p.shape != PointShape::Linear) return false;
    const Points line{*before, *next};
    return same(curveOf(line).before(p.pos, 0), p.value,
                std::max(std::abs(before->value), std::abs(next->value)));
}

// The edges of a stretch that automation was taken from or laid on: a point there that the curve
// around it passes anyway goes, or each place would keep two for good. One stays, as the level.
void smooth(Points& points, double edge, const auto& curveOf) {
    for (auto p = firstFrom(points, edge); p != points.end() && p->pos == edge;) {
        if (points.size() == 1) return;
        const EnvPoint* before = p == points.begin() ? nullptr : &*std::prev(p);
        const EnvPoint* next = std::next(p) == points.end() ? nullptr : &*std::next(p);
        p = idle(before, *p, next, curveOf) ? points.erase(p) : std::next(p);
    }
}

bool within(const AutomationItem& item, double from, double to) {
    return item.position >= from - kSame && item.position + item.length <= to + kSame;
}

bool holds(const std::vector<Id>& ids, Id id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// Where the i-th of a lane's automation items ends as it plays: where the next one begins of those
// that `cuts` is true of. That is its own start where it never plays.
double playsUntil(const auto& items, std::size_t i, const auto& cuts) {
    const AutomationItem& item = items[i].item;
    double until = item.position + item.length;
    for (std::size_t k = 0; k < items.size(); ++k) {
        const double at = items[k].item.position;
        if ((at > item.position || (at == item.position && k > i)) && cuts(k))
            until = std::min(until, at);
    }
    return until;
}
constexpr auto kAnyCuts = [](std::size_t) { return true; };

// Which of a lane's automation items go along with a stretch: those that lie wholly in it, but for
// one that nobody hears there because of another that stays.
std::vector<bool> alongWith(const auto& items, double from, double to) {
    const auto stays = [&](std::size_t k) { return !within(items[k].item, from, to); };
    std::vector<bool> out;
    for (std::size_t i = 0; i < items.size(); ++i)
        out.push_back(!stays(i) && playsUntil(items, i, stays) > items[i].item.position + kSame);
    return out;
}

// The points of one pass of an automation item in the song, those before beat `end` and the one
// that the curve is on its way to there: an item that ends inside a segment plays the beginning of
// the whole one.
Points passOf(const AutomationItem& item, double pass, double end) {
    const auto played = [&](double value) {
        return item.baseline + item.amplitude * (value - item.baseline);
    };
    const EnvPoint held{pass + item.sourceLength,
                        played(pointsValueAt(item.points, item.sourceLength, item.baseline))};
    EnvPoint next = held;
    Points out;
    for (EnvPoint p : item.points) {
        const bool source = p.pos <= item.sourceLength;
        p.pos += pass;
        p.value = played(p.value);
        if (p.pos >= held.pos || p.pos >= end) {
            if (source) next = {p.pos, p.value};
            break;
        }
        out.push_back(p);
    }
    out.push_back(next);
    if (next.pos >= held.pos && next.value != held.value) out.push_back(held);
    return out;
}

// What the item plays between two beats, the first of them inside it: the passes that begin there,
// which are still the item's own, and before them the rest of the one that is under way.
std::vector<AutomationItem> behind(const AutomationItem& item, double start, double end,
                                   const time::TimeMap& map, const EvenScale& scale) {
    std::vector<AutomationItem> out;
    double pass = item.position, passEnd = end;
    if (item.loop) {
        pass += std::floor((start - pass + kSame) / item.sourceLength) * item.sourceLength;
        const bool whole = start - pass <= kSame;
        const double next = whole ? start : pass + item.sourceLength;
        if (next < end - kSame) {
            AutomationItem& passes = out.emplace_back(item);
            passes.position = next;
            passes.length = end - next;
        }
        if (whole) return out;
        passEnd = std::min(next, end);
    }
    const Points points = passOf(item, pass, passEnd);
    AutomationItem& rest = out.emplace_back(item);
    rest.position = start;
    rest.length = rest.sourceLength = passEnd - start;
    rest.loop = false;
    rest.pool = 0;
    rest.amplitude = 1;
    rest.points = EnvCurve(points, map, Timebase::Beats, scale).piece(start, passEnd);
    for (EnvPoint& p : rest.points) p.pos -= start;
    return out;
}

// The value the item arrives with at beat `until`, where it ends or is cut.
double arrivesWith(const AutomationItem& item, double until, const time::TimeMap& map,
                   const EvenScale& scale) {
    double pass = item.position;
    if (item.loop)
        pass += std::max(0.0, std::ceil((until - pass - kSame) / item.sourceLength) - 1) *
                item.sourceLength;
    return EnvCurve(passOf(item, pass, until), map, Timebase::Beats, scale).before(until, 0);
}
}  // namespace

std::optional<Id> automationTrack(const Session& s, const EnvTarget& target) {
    const auto home = [&](const RackModule& module) -> std::optional<Id> {
        const Rack* rack = s.racks.find(module.rack);
        return rack ? std::optional(rack->track) : std::nullopt;
    };
    switch (target.object.kind) {
        case Kind::Track:
            return target.param != "playrate" ? std::optional(target.object) : std::nullopt;
        case Kind::Route: {
            const Route* route = s.routes.find(target.object);
            return route ? route->from.track : std::nullopt;
        }
        case Kind::Module: {
            const RackModule* module = s.modules.find(target.object);
            return module ? home(*module) : std::nullopt;
        }
        case Kind::Fx: {
            if (const auto track = trackOfChainFx(s, target.object)) return track;
            for (const auto& module : s.modules)
                if (module.value->fx == target.object) return home(*module.value);
            return std::nullopt;
        }
        default:
            return std::nullopt;
    }
}

bool hasAutomation(const Session& s, Id track) {
    return std::any_of(s.envelopes.begin(), s.envelopes.end(), [&](const auto& e) {
        return automationTrack(s, e.value->target) == track && !levelEnvelope(s, e.id);
    });
}

std::vector<AutomationPiece> automationOver(const Session& s, const AutomationStretch& stretch,
                                            const ScaleOf& scaleOf) {
    std::vector<AutomationPiece> out;
    const time::TimeMap& map = *s.timeMap;
    for (const auto& e : s.envelopes) {
        const Envelope& env = *e.value;
        if (automationTrack(s, env.target) != stretch.track || levelEnvelope(s, e.id)) continue;
        const auto offset = [&](double beat) {
            return stretch.keeps == Timebase::Time
                       ? map.secondsAt(beat) - map.secondsAt(stretch.from)
                       : beat - stretch.from;
        };
        AutomationPiece piece{env.target, stretch.keeps, offset(stretch.to), {}, {}, {}};
        if (!env.points.empty()) {
            const bool time = env.timebase == Timebase::Time;
            const auto place = [&](double beat) {
                return onPoint(env.points, time ? map.secondsAt(beat) : beat);
            };
            const EnvCurve curve(env.points, map, env.timebase, scaleFor(scaleOf, env.target));
            piece.points = curve.piece(place(stretch.from), place(stretch.to));
            for (EnvPoint& p : piece.points)
                p.pos = std::clamp(offset(time ? map.beatAt(p.pos) : p.pos), 0.0, piece.length);
            piece.points.front().pos = 0;
            piece.points.back().pos = piece.length;
        }
        struct Here {
            Id id;
            const AutomationItem& item;
        };
        std::vector<Here> items;
        for (const auto& item : s.autoItems)
            if (item.value->envelope == e.id) items.push_back({item.id, *item.value});
        const auto along = alongWith(items, stretch.from, stretch.to);
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (!along[i]) continue;
            AutomationItem& item = piece.items.emplace_back(items[i].item);
            // What one that stays hides of it doesn't play where that isn't.
            item.length =
                playsUntil(items, i, [&](std::size_t k) { return !along[k]; }) - item.position;
            item.position = std::max(0.0, offset(item.position));
            piece.itemIds.push_back(items[i].id);
        }
        if (!piece.points.empty() || !piece.items.empty()) out.push_back(std::move(piece));
    }
    return out;
}

double AutomationMove::position(const Lane& lane, double beat) const {
    return lane.envelope.timebase == Timebase::Time ? s_.timeMap->secondsAt(beat) : beat;
}

void AutomationMove::smoothEdges(const Lane& l, std::vector<EnvPoint>& points, double a,
                                 double b) const {
    const auto curveOf = [&](const Points& line) {
        return EnvCurve(line, *s_.timeMap, l.envelope.timebase,
                        scaleFor(scaleOf_, l.envelope.target));
    };
    smooth(points, a, curveOf);
    smooth(points, b, curveOf);
}

AutomationMove::Lane& AutomationMove::lane(const EnvTarget& target) {
    for (const auto& known : lanes_)
        if (known->envelope.target == target) return *known;
    auto made = std::make_unique<Lane>();
    made->envelope.target = target;
    for (const auto& e : s_.envelopes)
        if (e.value->target == target) {
            made->id = e.id;
            made->envelope = *e.value;
        }
    if (made->id)
        for (const auto& item : s_.autoItems)
            if (item.value->envelope == *made->id) made->items.push_back({item.id, *item.value});
    made->held = made->envelope.points.empty() && !made->items.empty();
    lanes_.push_back(std::move(made));
    return *lanes_.back();
}

// A later automation item hides the rest of an earlier one, which must not come out when the later
// one goes: here, and where something is laid (makeRoom).
void AutomationMove::clear(const EnvTarget& target, double start, double end) {
    Lane& l = lane(target);
    auto goes = alongWith(l.items, start, end);
    const auto withoutThem = [&](std::size_t i) {
        return playsUntil(l.items, i, [&](std::size_t k) { return !goes[k]; });
    };
    // One that never played goes too. Only one behind it in the list can hide it whole.
    for (std::size_t i = l.items.size(); i-- > 0;) {
        const double at = l.items[i].item.position;
        if (playsUntil(l.items, i, kAnyCuts) <= at && withoutThem(i) > at) goes[i] = true;
    }
    std::vector<PlacedItem> kept;
    for (std::size_t i = 0; i < l.items.size(); ++i) {
        const PlacedItem& placed = l.items[i];
        if (goes[i]) {
            if (placed.id) gone_.insert(*placed.id);
            continue;
        }
        kept.push_back(placed);
        const double until = playsUntil(l.items, i, kAnyCuts);
        if (until >= withoutThem(i)) continue;
        kept.back().item.length = until - placed.item.position;
        kept.back().changed = true;
    }
    l.items = std::move(kept);
    Points& points = l.envelope.points;
    const double a = onPoint(points, position(l, start)), b = onPoint(points, position(l, end));
    if (firstFrom(points, a) == firstAfter(points, b)) return;  // nothing is drawn there
    const EnvCurve curve(points, *s_.timeMap, l.envelope.timebase, scaleFor(scaleOf_, target));
    Points before = upTo(points, curve, a);
    const Points after = from(points, curve, b);
    before.back().shape = switchEnvelope(target) || before.back().shape == PointShape::Square
                              ? PointShape::Square
                              : PointShape::Linear;
    before.insert(before.end(), after.begin(), after.end());
    smoothEdges(l, before, a, b);
    if (before == points) return;
    points = std::move(before);
    l.changed = true;
}

// Takes the lane's automation items away between two beats, and says whether there were any.
bool AutomationMove::makeRoom(Lane& l, double start, double end) {
    std::vector<PlacedItem> kept;
    bool cut = false;
    for (std::size_t i = 0; i < l.items.size(); ++i) {
        const PlacedItem& placed = l.items[i];
        const AutomationItem& item = placed.item;
        if (item.position + item.length <= start + kSame || item.position >= end - kSame) {
            kept.push_back(placed);
            continue;
        }
        cut = true;
        const double until = playsUntil(l.items, i, kAnyCuts);
        std::vector<AutomationItem> parts;
        if (const double edge = std::min(until, start); edge > item.position + kSame) {
            parts.push_back(item);
            parts.back().length = edge - item.position;
        }
        if (until > end + kSame)
            for (AutomationItem& part :
                 behind(item, end, until, *s_.timeMap, scaleFor(scaleOf_, l.envelope.target)))
                parts.push_back(std::move(part));
        if (parts.empty() && placed.id) gone_.insert(*placed.id);
        for (std::size_t k = 0; k < parts.size(); ++k) {
            if (k > 0) parts[k].music.reset();  // one of them is what the program made
            kept.push_back({k == 0 ? placed.id : std::nullopt, std::move(parts[k]), true,
                            placed.id ? placed.id : placed.of});
        }
    }
    l.items = std::move(kept);
    return cut;
}

// The curve that plays around the automation items of a lane that has nothing else: on from one to
// the next, and held before the first and behind the last.
std::vector<EnvPoint> AutomationMove::aroundItems(const Lane& l) const {
    struct Span {
        double from, to;
        double begins, ends;  // with these values
    };
    std::vector<Span> spans;
    const EvenScale scale = scaleFor(scaleOf_, l.envelope.target);
    for (std::size_t i = 0; i < l.items.size(); ++i) {
        const AutomationItem& item = l.items[i].item;
        const double until = playsUntil(l.items, i, kAnyCuts);
        if (until > item.position)
            spans.push_back({item.position, until, passOf(item, item.position, until).front().value,
                             arrivesWith(item, until, *s_.timeMap, scale)});
    }
    std::ranges::sort(spans, {}, &Span::from);
    Points out;
    for (const Span& span : spans)
        for (const EnvPoint& p : {EnvPoint{position(l, span.from), span.begins},
                                  EnvPoint{position(l, span.to), span.ends}})
            if (out.empty() || out.back() != p) out.push_back(p);
    return out;
}

bool AutomationMove::lay(const AutomationPiece& piece, double at) {
    Lane& l = lane(piece.target);
    Points& points = l.envelope.points;
    // The control's own value plays. (A lane that has nothing but automation items is held by them,
    // and stays so while it gets nothing else.)
    std::optional<double> own;
    if (points.empty() && l.items.empty() && (!piece.points.empty() || !l.held)) {
        own = ownOf_(piece.target);
        if (!own) return false;
    }
    const bool items = points.empty() && !l.items.empty();
    const Points drawn = items && !piece.points.empty() ? aroundItems(l) : points;
    const time::TimeMap& map = *s_.timeMap;
    const auto beat = [&](double pos) {
        return piece.keeps == Timebase::Time ? map.beatAt(map.secondsAt(at) + pos) : at + pos;
    };
    const bool cut = makeRoom(l, at, beat(piece.length));
    for (std::size_t i = 0; i < piece.items.size(); ++i) {
        PlacedItem placed{std::nullopt, piece.items[i], true};
        placed.item.position = beat(placed.item.position);
        if (piece.copies && i < piece.itemIds.size()) {
            placed.of = piece.itemIds[i];
        } else if (i < piece.itemIds.size()) {
            placed.id = piece.itemIds[i];
            gone_.erase(*placed.id);
        }
        l.items.push_back(std::move(placed));
    }
    const double a = onPoint(drawn, position(l, at)),
                 b = onPoint(drawn, position(l, beat(piece.length)));
    if (own && flat(piece.points, *own)) {
        if (piece.items.empty()) return true;
        points = {{a, *own}};
        return l.changed = true;
    }
    if (piece.points.empty()) return true;
    Points middle = piece.points;
    for (EnvPoint& p : middle)
        p.pos = l.envelope.timebase == Timebase::Time ? map.secondsAt(beat(p.pos)) : beat(p.pos);
    middle.front().pos = a;
    middle.back().pos = b;
    Points before, after;
    if (own) {
        before = {{a, *own}};
        after = {{b, *own}};
    } else {
        const double value = middle.front().value;
        const EnvCurve curve(drawn, map, l.envelope.timebase, scaleFor(scaleOf_, piece.target));
        // (Automation items that come or go change what a lane without points plays.)
        const bool stays = !items || (!cut && piece.items.empty());
        if (stays && flat(middle, value) && flat(curve.piece(a, b), value)) return true;
        before = upTo(drawn, curve, a);
        after = from(drawn, curve, b);
    }
    append(before, middle);
    append(before, after);
    smoothEdges(l, before, a, b);
    points = std::move(before);
    return l.changed = true;
}

void AutomationMove::commit(EditTxn& txn) {
    for (const auto& l : lanes_) {
        const bool more = std::any_of(l->items.begin(), l->items.end(),
                                      [](const PlacedItem& placed) { return !placed.id; });
        if (!l->id && (l->changed || more))
            l->id = txn.create(l->envelope);
        else if (l->changed)
            txn.modify<Envelope>(*l->id, [&](Envelope& e) { e.points = l->envelope.points; });
        for (PlacedItem& placed : l->items)
            if (!placed.id) {
                placed.item.envelope = *l->id;
                txn.create(std::move(placed.item), placed.of);
            }
    }
    for (const Id id : gone_) txn.remove<AutomationItem>(id);
    for (const auto& l : lanes_)
        for (PlacedItem& placed : l->items) {
            if (!placed.id || !placed.changed) continue;
            if (!l->id) l->id = txn.create(l->envelope);
            placed.item.envelope = *l->id;
            txn.put(*placed.id, std::move(placed.item));
        }
}

void moveTakeLanes(EditTxn& txn, const Session& s, const std::vector<Id>& takes, double start,
                   double to, Timebase keeps, const time::TimeMap& was, const ScaleOf& scaleOf) {
    const time::TimeMap& now = *s.timeMap;
    if (to == start && &was == &now) return;
    const auto moved = [&](double beat) {
        if (keeps == Timebase::Beats) return beat - start + to;
        return now.beatAt(now.secondsAt(to) + was.secondsAt(beat) - was.secondsAt(start));
    };
    const auto effect = [&](Id object) {
        return object.kind == Kind::Fx && std::any_of(takes.begin(), takes.end(), [&](Id id) {
                   const Take* take = s.takes.find(id);
                   return take && holds(take->chain, object);
               });
    };
    for (const auto& e : s.envelopes) {
        if (!effect(e.value->target.object)) continue;
        const bool time = e.value->timebase == Timebase::Time;
        const auto beatOf = [&](double pos) { return time ? was.beatAt(pos) : pos; };
        Points points = e.value->points;
        const EvenScale scale = scaleFor(scaleOf, e.value->target);
        // What comes to lie before the song's start is cut off there.
        const auto edge = [&] {
            return keeps == Timebase::Beats ? start - to
                                            : was.beatAt(was.secondsAt(start) - now.secondsAt(to));
        };
        if (!points.empty() && moved(beatOf(points.front().pos)) < 0) {
            const EnvCurve curve(e.value->points, was, e.value->timebase, scale);
            points = from(e.value->points, curve, time ? was.secondsAt(edge()) : edge());
        }
        for (EnvPoint& p : points) {
            const double beat = std::max(0.0, moved(beatOf(p.pos)));
            p.pos = time ? now.secondsAt(beat) : beat;
        }
        if (points != e.value->points)
            txn.modify<Envelope>(e.id, [&](Envelope& env) { env.points = std::move(points); });
        for (const auto& item : s.autoItems) {
            if (item.value->envelope != e.id) continue;
            const AutomationItem& ai = *item.value;
            const double at = moved(ai.position);
            if (at == ai.position) continue;
            if (at >= 0) {
                txn.modify<AutomationItem>(item.id, [&](AutomationItem& x) { x.position = at; });
                continue;
            }
            const double cut = edge(), end = ai.position + ai.length;
            std::vector<AutomationItem> parts;
            if (end > cut + kSame) parts = behind(ai, cut, end, was, scale);
            if (parts.empty()) txn.remove<AutomationItem>(item.id);
            for (std::size_t k = 0; k < parts.size(); ++k) {
                AutomationItem& part = parts[k];
                part.position = std::max(0.0, moved(part.position));
                if (k == 0) {
                    txn.put(item.id, std::move(part));
                } else {
                    part.music.reset();
                    txn.create(std::move(part), item.id);
                }
            }
        }
    }
}

}  // namespace supple::model
