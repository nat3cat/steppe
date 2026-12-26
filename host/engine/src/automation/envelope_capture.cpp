// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Capture the audible portion of a mixer envelope as ordinary editable
// points. A masked segment can start and finish outside the selected span.
#include "automation/env_domain.h"

#include <algorithm>
#include <cmath>
#include "supple/model/env_shape.h"
#include "supple/model/numeric.h"

namespace supple::engine {

Status captureMixer(const model::Session& s, model::AutomationItem& item) {
    using model::EnvPoint;
    using model::PointShape;
    using Frame = std::int64_t;
    const auto& env = *s.envelopes.find(item.envelope);
    const auto& map = *s.timeMap;
    const auto rate = s.project->sampleRate;
    const auto end = item.position + item.sourceLength;
    SUPPLE_TRY(model::checkedBeat(s, end, "/source_length"));
    std::vector<model::EnvelopeCut> cuts;
    const auto played = model::effectivePoints(s, item.envelope, &cuts);
    const auto first = time::samplesAt(map.secondsAt(item.position), rate);
    const auto last = time::samplesAt(map.secondsAt(end), rate);
    auto frame = [&](const EnvPoint& p) {
        const auto seconds = env.timebase == model::Timebase::Time ? p.pos : map.secondsAt(p.pos);
        return time::samplesAt(seconds, rate);
    };
    auto beat = [&](const EnvPoint& p) {
        const double at = env.timebase == model::Timebase::Time ? map.beatAt(p.pos) : p.pos;
        return std::clamp(at - item.position, 0., item.sourceLength);
    };
    auto& out = item.points;
    auto append = [&](EnvPoint point) {
        // Keep both sides of a step. Collapse only coincident, equal ends.
        if (!out.empty() && out.back().pos == point.pos && out.back().value == point.value)
            out.back() = point;
        else
            out.push_back(point);
    };
    if (played.empty() || first < frame(played.front()))
        append({0., played.empty() ? 0. : played.front().value});
    std::size_t cut = 0;
    for (std::size_t i = 0; i + 1 < played.size(); ++i) {
        const auto left = std::max(first, frame(played[i]));
        const auto right = std::min(last, frame(played[i + 1]));
        if (right <= left) continue;
        while (cut < cuts.size() && cuts[cut].segment < i) ++cut;
        const bool interrupted = cut < cuts.size() && cuts[cut].segment == i;
        const auto& a = interrupted ? env.points[cuts[cut].original] : played[i];
        const auto& b = interrupted ? env.points[cuts[cut].original + 1] : played[i + 1];
        const auto start = frame(a), finish = frame(b);
        const auto from = left == first ? 0. : beat(played[i]);
        const auto to = right == last ? item.sourceLength : beat(played[i + 1]);
        if (start == left && finish == right) {
            append({from, a.value, a.shape, a.tension});
            append({to, b.value});
        } else {
            const auto at = [&](Frame f) { return double(f - start) / double(finish - start); };
            const auto value = [&](double t) {
                if (t >= 1.) return b.value;
                return a.value + (b.value - a.value) * model::shapeCurve(a.shape, a.tension, t);
            };
            // A cropped quadratic is itself a quadratic. Its midpoint
            // determines the tension of the native bezier exactly. A piece
            // of smoothstep is cubic, so fit short quadratics. For a slice
            // of normalized width w the midpoint fit misses by at most
            // |delta| * w^3 / (6 sqrt(3)). Stop at half a thousandth
            // of a dB/percent or when no interior sample remains.
            const auto fit = [&](auto&& self, Frame lo, Frame hi, double pos, int depth) -> void {
                const auto x = at(lo), y = at(hi), w = y - x;
                if (a.shape == PointShape::Slow && hi - lo > 1 && depth < 10 &&
                    std::abs(b.value - a.value) * w * w * w > .005) {
                    const Frame mid = lo + (hi - lo) / 2;
                    self(self, lo, mid, pos, depth + 1);
                    self(self, mid, hi,
                         std::clamp(map.beatAt(double(mid) / rate) - item.position, from, to),
                         depth + 1);
                    return;
                }
                EnvPoint startPoint{pos, value(x)};
                const double change = value(y) - startPoint.value;
                if (a.shape == PointShape::Square)
                    startPoint.shape = PointShape::Square;
                else if (a.shape != PointShape::Linear && change != 0.) {
                    const double half = (value((x + y) * .5) - startPoint.value) / change;
                    startPoint.shape = PointShape::Bezier;
                    startPoint.tension = std::clamp(4. * half - 2., -1., 1.);
                }
                append(startPoint);
            };
            fit(fit, left, right, from, 0);
            append({to, value(at(right))});
        }
        if (out.size() > model::kMaxEnvelopePoints)
            return Error("automation.budget",
                         "the captured curve exceeds " + std::to_string(model::kMaxEnvelopePoints) +
                             " points",
                         "/source_length", "capture a shorter interval");
    }
    if (out.empty()) {
        const auto active = std::upper_bound(played.begin(), played.end(), first,
                                             [&](Frame f, const auto& p) { return f < frame(p); });
        append({0., active == played.begin() ? 0. : std::prev(active)->value});
    }
    if (out.back().pos < item.sourceLength) {
        if (!played.empty() && first < frame(played.back()) && last > frame(played.back()))
            append({beat(played.back()), played.back().value});
        append({item.sourceLength, out.back().value});
    }
    return {};
}

}  // namespace supple::engine
