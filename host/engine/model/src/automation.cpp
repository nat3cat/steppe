// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Envelopes with their automation items, as they play.
#include "supple/model/launcher.h"
#include "supple/model/session.h"
#include "supple/model/take_owner.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "supple/model/env_shape.h"

namespace supple::model {

Status automationExpansionBudget(const Session& s) {
    constexpr std::size_t limit = kMaxEnvelopePoints;
    static const std::string most = std::to_string(limit);
    std::map<Id, std::size_t> totals;
    for (const auto& e : s.envelopes) {
        if (e.value->points.size() > limit)
            return Error("automation.budget", "envelope exceeds " + most + " expanded points",
                         "/envelopes/" + e.id.str() + "/points", "reduce the envelope points");
        totals[e.id] = e.value->points.size();
    }
    for (const auto& e : s.autoItems) {
        const auto& ai = *e.value;
        const double reps = ai.loop ? std::ceil(ai.length / ai.sourceLength) : 1;
        if (!std::isfinite(reps) || reps < 1 || reps > limit || ai.points.size() > limit)
            return Error("automation.budget",
                         "automation expansion exceeds " + most + " repetitions/points",
                         "/automation_items/" + e.id.str(),
                         "increase source_length or reduce length/points");
        const auto cost = static_cast<std::size_t>(reps) * (ai.points.size() + 2) + 2;
        auto& total = totals[ai.envelope];
        if (cost > limit || total > limit - cost)
            return Error("automation.budget", "envelope exceeds " + most + " expanded points",
                         "/automation_items/" + e.id.str(),
                         "reduce length/points or increase source_length");
        total += cost;
    }
    return {};
}

std::optional<Id> activePlayrateEnvelope(const Session& s) {
    for (const auto& e : s.envelopes) {
        const auto& env = *e.value;
        if (!env.active || env.target.object != kMaster || env.target.param != "playrate") continue;
        if (!env.points.empty()) return e.id;
        for (const auto& item : s.autoItems)
            if (item.value->envelope == e.id) return e.id;
    }
    return {};
}

Status validateRecordingPlayrate(const Session& s) {
    auto refused = [](std::string path) -> Status {
        return Error("record.playrate", "recording requires unity master playrate", std::move(path),
                     "set transport.playrate.set {rate: 1} and disable the master playrate "
                     "envelope with env.set {active: false} before recording");
    };
    if (s.project->playrate.rate != 1.0) return refused("/project/playrate/rate");
    if (const auto envelope = activePlayrateEnvelope(s)) {
        SUPPLE_TRY(automationExpansionBudget(s));
        for (const auto& pt : effectivePoints(s, *envelope))
            if (pt.value != 1.0) return refused("/envelopes/" + envelope->str() + "/points");
    }
    return {};
}

double pointsValueAt(const std::vector<EnvPoint>& pts, double pos, double fallback) {
    if (pts.empty()) return fallback;
    if (pos < pts.front().pos) return pts.front().value;
    if (pos >= pts.back().pos) return pts.back().value;
    const auto next = std::upper_bound(pts.begin(), pts.end(), pos,
                                       [](double b, const EnvPoint& p) { return b < p.pos; });
    const EnvPoint& b = *next;
    const EnvPoint& a = *(next - 1);
    if (b.pos <= a.pos) return b.value;
    return a.value +
           (b.value - a.value) * shapeCurve(a.shape, a.tension, (pos - a.pos) / (b.pos - a.pos));
}

bool recordable(const Session& s, const EnvTarget& target) {
    if (target.object.kind == Kind::Take) return false;
    if (target.object.kind != Kind::Fx) return true;
    for (const auto& e : s.takes)
        if (std::find(e.value->chain.begin(), e.value->chain.end(), target.object) !=
            e.value->chain.end()) {
            const auto owner = takeOwner(s, e.id);
            return !owner || owner->kind != Kind::Clip;
        }
    return true;
}

bool mixerEnvelope(const EnvTarget& target) {
    const auto kind = target.object.kind;
    return hostControl(target) ||
           ((kind == Kind::Track || kind == Kind::Route || kind == Kind::Group) &&
            target.param != "playrate");
}

bool switchEnvelope(const EnvTarget& target) {
    return mixerEnvelope(target) &&
           (target.param == "mute" || target.param == "pan_boost" || target.param == kBypassParam);
}

std::string unheardAutomation(const Session& s, const EnvTarget& target) {
    const Track* t = s.tracks.find(target.object);
    if (!t || panModeHears(*t, target.param)) return {};
    std::string mode = "pan mode; automate pan";
    if (t->type != StripType::Master && t->panMode == PanMode::Dual)
        mode = "dual pan mode; automate pan_left and pan_right";
    else if (t->type != StripType::Master && t->panMode == PanMode::Width)
        mode = "width mode; automate pan and width";
    return "automation of " + target.object.str() + " " + target.param + " does not play in " +
           mode;
}

double mixerValueAt(const std::vector<EnvPoint>& pts, const time::TimeMap& map, Timebase timebase,
                    double rate, double beat, double fallback) {
    if (pts.empty()) return fallback;
    const auto sample = time::samplesAt(map.secondsAt(beat), rate);
    auto frame = [&](const EnvPoint& p) {
        return time::samplesAt(timebase == Timebase::Time ? p.pos : map.secondsAt(p.pos), rate);
    };
    auto next = std::upper_bound(pts.begin(), pts.end(), sample,
                                 [&](auto x, const EnvPoint& p) { return x < frame(p); });
    if (next == pts.begin()) return pts.front().value;
    const auto& a = *std::prev(next);
    if (next == pts.end()) return a.value;
    const auto from = frame(a);
    const double t = double(sample - from) / double(frame(*next) - from);
    return a.value + (next->value - a.value) * shapeCurve(a.shape, a.tension, t);
}

std::vector<EnvPoint> effectivePoints(const Session& s, Id envelope,
                                      std::vector<EnvelopeCut>* cuts) {
    if (cuts) cuts->clear();
    if (!automationExpansionBudget(s)) return {};
    const Envelope* env = s.envelopes.find(envelope);
    if (!env) return {};
    std::vector<const AutomationItem*> items;
    for (const auto& e : s.autoItems)
        if (e.value->envelope == envelope) items.push_back(e.value.get());
    if (items.empty()) return env->points;
    std::stable_sort(
        items.begin(), items.end(),
        [](const AutomationItem* a, const AutomationItem* b) { return a->position < b->position; });
    const std::vector<EnvPoint>& under = env->points;
    std::vector<EnvPoint> out;
    // Automation items use beats regardless of the parent envelope's domain.
    // Expand/clip their repetitions in beats, then place their points in the
    // envelope domain. Underlying points and interpolation stay in that domain.
    auto position = [&](double beat) {
        return env->timebase == Timebase::Time ? s.timeMap->secondsAt(beat) : beat;
    };
    auto add = [&](double pos, double value, PointShape shape = PointShape::Linear,
                   double tension = 0.0) { out.push_back({position(pos), value, shape, tension}); };
    // Index the original anchors of a clipped segment. An item ending
    // inside a curve and a later one starting in it can expose just its
    // middle. An exact cut needs both anchors, even for a linear ramp
    // crossing a tempo change.
    const bool mixer = mixerEnvelope(env->target);
    auto exposed = [&](std::size_t left) {
        if (!mixer || left + 1 >= out.size() || under.empty()) return;
        auto& a = out[left];
        const auto& b = out[left + 1];
        if (a.pos >= b.pos) return;
        const auto next =
            std::upper_bound(under.begin(), under.end(), a.pos,
                             [](double pos, const EnvPoint& p) { return pos < p.pos; });
        if (next == under.begin() || next == under.end()) return;
        const auto& first = *std::prev(next);
        if (a.pos == first.pos) {
            a.shape = first.shape;
            a.tension = first.tension;
            if (b.pos == next->pos && b.value == next->value) return;
        } else if (first.shape == PointShape::Square) {
            a.shape = PointShape::Square;
        }
        if (cuts) cuts->push_back({left, static_cast<std::size_t>(next - under.begin() - 1)});
    };
    auto outside = [&](double after, double before) {
        const auto first = std::upper_bound(under.begin(), under.end(), after,
                                            [](double pos, const auto& p) { return pos < p.pos; });
        auto last = std::lower_bound(first, under.end(), before,
                                     [](const auto& p, double pos) { return p.pos < pos; });
        const auto start = out.size();
        out.insert(out.end(), first, last);
        if (start && out.size() > start) exposed(start - 1);
    };
    double prevEnd = -1e300;
    for (std::size_t k = 0; k < items.size(); ++k) {
        const AutomationItem& ai = *items[k];
        const double start = std::max(ai.position, prevEnd);
        double end = ai.position + ai.length;
        if (k + 1 < items.size()) end = std::min(end, items[k + 1]->position);  // cut by the next
        if (!(end > start)) continue;
        const double fromUnder =
            prevEnd == -1e300 ? -std::numeric_limits<double>::infinity() : position(prevEnd);
        const double nativeStart = position(start), nativeEnd = position(end);
        outside(fromUnder, nativeStart);
        if (!under.empty()) {
            add(start, pointsValueAt(under, nativeStart, 0.0));
            if (out.size() >= 2) exposed(out.size() - 2);
        }
        const double src = ai.sourceLength;
        auto mapped = [&](double v) { return ai.baseline + ai.amplitude * (v - ai.baseline); };
        auto local = [&](double x) {
            return mapped(pointsValueAt(ai.points, std::min(x, src), ai.baseline));
        };
        const double span = end - ai.position;
        const int reps = ai.loop ? std::max(1, static_cast<int>(std::ceil(span / src - 1e-9))) : 1;
        for (int r = 0; r < reps; ++r) {
            const double base = ai.position + r * src;
            const double segEnd = ai.loop ? std::min(base + src, end) : end;
            if (segEnd <= start) continue;
            const double from = std::max(base, start);
            add(from, local(from - base));
            for (const EnvPoint& p : ai.points) {
                const double at = base + p.pos;
                if (at > from && at < segEnd && p.pos < src)
                    add(at, mapped(p.value), p.shape, p.tension);
                else if (at == from && p.pos < src) {  // the segment's first point keeps its shape
                    out.back().shape = p.shape;
                    out.back().tension = p.tension;
                }
            }
            add(segEnd, local(segEnd - base));
        }
        if (!under.empty()) add(end, pointsValueAt(under, nativeEnd, 0.0));  // back to the envelope
        prevEnd = end;
    }
    outside(position(prevEnd), std::numeric_limits<double>::infinity());
    return out;
}

}  // namespace supple::model
