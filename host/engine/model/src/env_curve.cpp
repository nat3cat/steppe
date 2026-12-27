// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/env_curve.h"

#include <algorithm>

#include "supple/model/env_shape.h"

namespace supple::model {
namespace {
auto firstAfter(const std::vector<EnvPoint>& points, double pos) {
    return std::upper_bound(points.begin(), points.end(), pos,
                            [](double x, const EnvPoint& p) { return x < p.pos; });
}
auto firstFrom(const std::vector<EnvPoint>& points, double pos) {
    return std::lower_bound(points.begin(), points.end(), pos,
                            [](const EnvPoint& p, double x) { return p.pos < x; });
}
}  // namespace

double EnvCurve::seconds(double pos) const {
    return timebase_ == Timebase::Time ? pos : map_.secondsAt(pos);
}

double EnvCurve::position(double seconds) const {
    return timebase_ == Timebase::Time ? seconds : map_.beatAt(seconds);
}

double EnvCurve::along(const EnvPoint& a, const EnvPoint& b, double t) const {
    if (t <= 0) return a.value;
    if (t >= 1) return a.shape == PointShape::Square ? a.value : b.value;
    const double moved = shapeCurve(a.shape, a.tension, t);
    if (moved == 0) return a.value;
    if (!scale_.to) return a.value + (b.value - a.value) * moved;
    const double from = scale_.to(a.value), to = scale_.to(b.value);
    return scale_.from(from + (to - from) * moved);
}

double EnvCurve::at(double pos, double fallback) const {
    if (points_.empty()) return fallback;
    const auto next = firstAfter(points_, pos);
    if (next == points_.begin()) return next->value;
    const EnvPoint& a = *std::prev(next);
    if (next == points_.end()) return a.value;
    const double from = seconds(a.pos), to = seconds(next->pos);
    return along(a, *next, (seconds(pos) - from) / (to - from));
}

double EnvCurve::before(double pos, double fallback) const {
    if (points_.empty()) return fallback;
    const auto next = firstFrom(points_, pos);
    if (next == points_.begin()) return next->value;
    const EnvPoint& a = *std::prev(next);
    if (next == points_.end()) return a.value;
    if (next->pos == pos) return along(a, *next, 1);
    const double from = seconds(a.pos), to = seconds(next->pos);
    return along(a, *next, (seconds(pos) - from) / (to - from));
}

// The part of the segment from `a` to `b` between `lo` and `hi`, without its last point.
void EnvCurve::crop(std::vector<EnvPoint>& out, const EnvPoint& a, const EnvPoint& b, double lo,
                    double hi) const {
    if (lo <= a.pos && hi >= b.pos) return out.push_back(a);
    if (a.shape == PointShape::Linear || a.shape == PointShape::Square) {
        const double from = seconds(a.pos), to = seconds(b.pos);
        return out.push_back({lo, along(a, b, (seconds(lo) - from) / (to - from)), a.shape});
    }
    const double from = seconds(a.pos), length = seconds(b.pos) - from;
    const auto moved = [&](double t) {
        return shapeCurve(a.shape, a.tension, std::clamp(t, 0.0, 1.0));
    };
    // A piece of a quadratic is a quadratic, and its middle says which. The S-shape is a cubic:
    // a piece of width w misses it by at most a tenth of w cubed.
    const auto fit = [&](auto&& self, double x, double y, double pos) -> void {
        if (const double w = y - x; a.shape == PointShape::Slow && w * w * w > 0.01) {
            const double middle = (x + y) / 2;
            self(self, x, middle, pos);
            return self(self, middle, y, position(from + middle * length));
        }
        EnvPoint point{pos, along(a, b, x)};
        if (const double change = moved(y) - moved(x); change != 0) {
            point.shape = PointShape::Bezier;
            point.tension = std::clamp(4 * (moved((x + y) / 2) - moved(x)) / change - 2, -1.0, 1.0);
        }
        out.push_back(point);
    };
    fit(fit, (seconds(lo) - from) / length, (seconds(hi) - from) / length, lo);
}

std::vector<EnvPoint> EnvCurve::piece(double from, double to) const {
    std::vector<EnvPoint> out;
    if (points_.empty()) return out;
    auto next = firstAfter(points_, from);
    const auto end = firstFrom(points_, to);
    const auto segment = [&](std::vector<EnvPoint>::const_iterator a, double lo) {
        const auto b = std::next(a);
        if (b == points_.end())
            out.push_back({lo, a->value, a->shape, a->tension});
        else if (b->pos > a->pos)
            crop(out, *a, *b, lo, std::min(to, b->pos));
        else
            out.push_back(*a);  // the left side of a step
    };
    if (next == points_.begin())
        out.push_back({from, next->value});
    else
        segment(std::prev(next), from);
    for (; next < end; ++next) segment(next, next->pos);
    out.push_back({to, before(to, 0)});
    return out;
}

std::vector<EnvPoint> playedPoints(const Session& s, Id envelope) {
    std::vector<EnvelopeCut> cuts;
    std::vector<EnvPoint> played = effectivePoints(s, envelope, &cuts);
    if (cuts.empty()) return played;
    const Timebase timebase = s.envelopes.find(envelope)->timebase;
    std::vector<EnvPoint> out;
    std::size_t next = 0;
    for (const EnvelopeCut& cut : cuts) {
        if (cut.segment < next || cut.segment + 1 >= played.size()) continue;
        out.insert(out.end(), played.begin() + static_cast<std::ptrdiff_t>(next),
                   played.begin() + static_cast<std::ptrdiff_t>(cut.segment));
        const std::vector<EnvPoint> whole{cut.from, cut.to};
        EnvPoint& right = played[cut.segment + 1];
        auto piece =
            EnvCurve(whole, *s.timeMap, timebase).piece(played[cut.segment].pos, right.pos);
        // Before the end of the whole one its right edge has the value the curve comes to there.
        if (right.pos < cut.to.pos) right.value = piece.back().value;
        out.insert(out.end(), piece.begin(), std::prev(piece.end()));
        next = cut.segment + 1;
    }
    out.insert(out.end(), played.begin() + static_cast<std::ptrdiff_t>(next), played.end());
    return out;
}

std::vector<EnvPoint> playedPiece(const Session& s, Id envelope, double from, double to,
                                  const EvenScale& scale) {
    std::vector<EnvelopeCut> cuts;
    const auto played = effectivePoints(s, envelope, &cuts);
    if (played.empty()) return {};
    const time::TimeMap& map = *s.timeMap;
    const Timebase timebase = s.envelopes.find(envelope)->timebase;
    const auto place = [&](double beat) {
        return timebase == Timebase::Time ? map.secondsAt(beat) : beat;
    };
    const double start = place(from), end = place(to);
    std::vector<EnvPoint> out;
    const auto append = [&](const std::vector<EnvPoint>& piece) {
        // Where one ends and the next begins there are two points only for a step, and none for
        // one that a held value makes by itself.
        const bool held = out.size() > 1 && std::prev(out.end(), 2)->shape == PointShape::Square;
        if (!out.empty() && (held || out.back().value == piece.front().value)) out.pop_back();
        out.insert(out.end(), piece.begin(), piece.end());
    };
    // Between two cuts the points are the curve; a cut segment is a piece of its whole one.
    const auto run = [&](const std::vector<EnvPoint>& points, double lo, double hi) {
        lo = std::max(lo, start);
        hi = std::min(hi, end);
        if (lo < hi) append(EnvCurve(points, map, timebase, scale).piece(lo, hi));
    };
    double at = start;
    for (const EnvelopeCut& cut : cuts) {
        const double left = played[cut.segment].pos, right = played[cut.segment + 1].pos;
        run(played, at, left);
        run({cut.from, cut.to}, left, right);
        at = std::max(at, right);
    }
    run(played, at, end);
    for (EnvPoint& p : out) {
        const double beat = timebase == Timebase::Time ? map.beatAt(p.pos) : p.pos;
        p.pos = std::clamp(beat - from, 0.0, to - from);
    }
    out.front().pos = 0;
    out.back().pos = to - from;
    return out;
}

namespace {
bool hasItems(const Session& s, Id envelope) {
    return std::any_of(s.autoItems.begin(), s.autoItems.end(),
                       [&](const auto& item) { return item.value->envelope == envelope; });
}
}  // namespace

std::optional<Id> playingEnvelope(const Session& s, const EnvTarget& target) {
    std::optional<Id> playing;  // the last one, as in a plan
    for (const auto& e : s.envelopes)
        if (e.value->active && e.value->target == target &&
            (!e.value->points.empty() || hasItems(s, e.id)))
            playing = e.id;
    return playing;
}

bool staysBypassed(const Session& s, Id fx) {
    const FxInstance* effect = s.fx.find(fx);
    return effect && effect->bypass && !playingEnvelope(s, {fx, std::string(kBypassParam)});
}

bool levelEnvelope(const Session& s, Id envelope) {
    const Envelope* env = s.envelopes.find(envelope);
    return env && env->points.size() == 1 && !hasItems(s, envelope);
}

bool holdsControl(const EnvTarget& t) {
    using enum Kind;
    const Kind kind = t.object.kind;
    if (kind == Module || hostControl(t)) return true;
    if (t.param == "volume") return kind == Track || kind == Route || kind == Group;
    if (t.param == "pan") return kind == Track || kind == Route;
    return kind == Track && (t.param == "width" || t.param == "pan_left" ||
                             t.param == "pan_right" || t.param == "pan_boost");
}

double mixerValue(const Session& s, const EnvTarget& t) {
    if (t.object == kMaster && t.param == "playrate") return s.project->playrate.rate;
    if (const Track* track = s.tracks.find(t.object))
        return t.param == "volume"      ? track->volumeDb
               : t.param == "pan"       ? track->pan
               : t.param == "width"     ? track->width
               : t.param == "pan_left"  ? track->panLeft
               : t.param == "pan_right" ? track->panRight
               : t.param == "pan_boost" ? (panLawOf(*s.project, *track).boost ? 1.0 : 0.0)
                                        : (track->mute ? 1.0 : 0.0);
    if (const TrackGroup* group = s.groups.find(t.object); group && group->vca)
        return t.param == "volume" ? group->vca->volumeDb : (group->vca->mute ? 1.0 : 0.0);
    if (const FxInstance* fx = hostControl(t) ? s.fx.find(t.object) : nullptr)
        return t.param == kWetParam ? fx->wet : (fx->bypass ? 1.0 : 0.0);
    if (const Route* route = s.routes.find(t.object))
        return t.param == "volume" ? route->volumeDb
               : t.param == "pan"  ? route->pan.percent.value_or(0.0)
                                   : (route->mute ? 1.0 : 0.0);
    return 0.0;
}

}  // namespace supple::model
