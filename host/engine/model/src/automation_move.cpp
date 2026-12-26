// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/automation_move.h"

#include <algorithm>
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

bool within(const AutomationItem& item, double from, double to) {
    return item.position >= from - kSame && item.position + item.length <= to + kSame;
}

bool holds(const std::vector<Id>& ids, Id id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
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
        for (const auto& item : s.autoItems) {
            if (item.value->envelope != e.id || !within(*item.value, stretch.from, stretch.to))
                continue;
            piece.items.push_back(*item.value);
            piece.items.back().position = std::max(0.0, offset(item.value->position));
            piece.itemIds.push_back(item.id);
        }
        if (!piece.points.empty() || !piece.items.empty()) out.push_back(std::move(piece));
    }
    return out;
}

double AutomationMove::position(const Lane& lane, double beat) const {
    return onPoint(lane.envelope.points,
                   lane.envelope.timebase == Timebase::Time ? s_.timeMap->secondsAt(beat) : beat);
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
    lanes_.push_back(std::move(made));
    return *lanes_.back();
}

void AutomationMove::clear(const EnvTarget& target, double start, double end) {
    Lane& l = lane(target);
    for (const auto& item : s_.autoItems)
        if (l.id && item.value->envelope == *l.id && within(*item.value, start, end))
            items_.try_emplace(item.id);
    Points& points = l.envelope.points;
    const double a = position(l, start), b = position(l, end);
    if (firstFrom(points, a) == firstAfter(points, b)) return;  // nothing is drawn there
    const EnvCurve curve(points, *s_.timeMap, l.envelope.timebase, scaleFor(scaleOf_, target));
    Points before = upTo(points, curve, a);
    const Points after = from(points, curve, b);
    before.back().shape = switchEnvelope(target) || before.back().shape == PointShape::Square
                              ? PointShape::Square
                              : PointShape::Linear;
    before.insert(before.end(), after.begin(), after.end());
    if (before == points) return;
    points = std::move(before);
    l.changed = true;
}

void AutomationMove::lay(const AutomationPiece& piece, double at) {
    Lane& l = lane(piece.target);
    const time::TimeMap& map = *s_.timeMap;
    const auto beat = [&](double pos) {
        return piece.keeps == Timebase::Time ? map.beatAt(map.secondsAt(at) + pos) : at + pos;
    };
    for (std::size_t i = 0; i < piece.items.size(); ++i) {
        AutomationItem item = piece.items[i];
        item.position = beat(item.position);
        if (i < piece.itemIds.size())
            items_[piece.itemIds[i]] = std::pair{std::move(item), &l};
        else
            l.items.push_back(std::move(item));
    }
    if (piece.points.empty()) return;
    Points& points = l.envelope.points;
    const double a = position(l, at), b = position(l, beat(piece.length));
    Points middle = piece.points;
    for (EnvPoint& p : middle)
        p.pos = l.envelope.timebase == Timebase::Time ? map.secondsAt(beat(p.pos)) : beat(p.pos);
    middle.front().pos = a;
    middle.back().pos = b;
    const double value = middle.front().value;
    Points before, after;
    if (points.empty()) {
        // A plug-in's parameter is known to its plug-in alone.
        const bool known = mixerEnvelope(piece.target);
        const double own = known ? mixerValue(s_, piece.target) : value;
        if (known && flat(middle, own)) return;
        if (known) {
            before = {{a, own}};
            after = {{b, own}};
        }
    } else {
        const EnvCurve curve(points, map, l.envelope.timebase, scaleFor(scaleOf_, piece.target));
        if (flat(middle, value) && flat(curve.piece(a, b), value)) return;
        before = upTo(points, curve, a);
        after = from(points, curve, b);
    }
    append(before, middle);
    append(before, after);
    points = std::move(before);
    l.changed = true;
}

void AutomationMove::commit(EditTxn& txn) {
    std::map<const Lane*, Id> ids;
    for (const auto& l : lanes_) {
        if (!l->id && (l->changed || !l->items.empty()))
            l->id = txn.create(l->envelope);
        else if (l->changed)
            txn.modify<Envelope>(*l->id, [&](Envelope& e) { e.points = l->envelope.points; });
        for (AutomationItem& item : l->items) {
            item.envelope = *l->id;
            txn.create(std::move(item));
        }
    }
    for (auto& [id, moved] : items_) {
        if (!moved) {
            txn.remove<AutomationItem>(id);
            continue;
        }
        auto& [item, to] = *moved;
        if (!to->id) to->id = txn.create(to->envelope);
        item.envelope = *to->id;
        txn.put(id, std::move(item));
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
        // What comes to lie before the song's start is cut off there.
        if (!points.empty() && moved(beatOf(points.front().pos)) < 0) {
            const double edge = keeps == Timebase::Beats
                                    ? start - to
                                    : was.beatAt(was.secondsAt(start) - now.secondsAt(to));
            const EnvCurve curve(e.value->points, was, e.value->timebase,
                                 scaleFor(scaleOf, e.value->target));
            points = from(e.value->points, curve, time ? was.secondsAt(edge) : edge);
        }
        for (EnvPoint& p : points) {
            const double beat = std::max(0.0, moved(beatOf(p.pos)));
            p.pos = time ? now.secondsAt(beat) : beat;
        }
        if (points != e.value->points)
            txn.modify<Envelope>(e.id, [&](Envelope& env) { env.points = std::move(points); });
        for (const auto& item : s.autoItems) {
            if (item.value->envelope != e.id) continue;
            const double at = moved(item.value->position);
            if (at + item.value->length <= 0)
                txn.remove<AutomationItem>(item.id);
            else if (at != item.value->position)
                txn.modify<AutomationItem>(item.id, [&](AutomationItem& ai) {
                    ai.length += std::min(0.0, at);
                    ai.position = std::max(0.0, at);
                });
        }
    }
}

}  // namespace supple::model
