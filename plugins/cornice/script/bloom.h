// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Petal {
    double cap = 0.0, joint = 0.0;

    // Both chord integrals and the projection share the centre's length.
    double length(double p) const {
        const double run = 1.5 * (cap - joint);
        const double above = max(0.0, p);
        return sqrt(run * run + above * above);
    }

    // With a run of 3/2 shoulders, sin(t) (1 + cos²(t)/2) meets the
    // diagonal with unit slope. The slope then falls as cos⁵(t).
    double point(double x, double p, double r) const {
        if (p <= 0.0) return x;
        const double s = p / r;
        return sign(x) * min(cap, joint + (cap - joint) * s * (1.5 - 0.5 * s * s));
    }

    double project(double x) const {
        if (cap == 0.0) return 0.0;
        const double p = abs(x) - joint;
        return p > 0.0 ? point(x, p, length(p)) : x;
    }

    // Above the joint the excess has primitive h (r - run²/(2r)).
    // Rationalise both differences together, even for equal endpoints.
    double excess(double sum, double r, double s) const {
        const double h = cap - joint, run = 1.5 * h;
        const double ratio = 0.5 * run * run / (r * s);
        return h * (sum / (r + s)) * (1.0 + ratio);
    }

    double chord(double x, double y, double p, double r) const {
        const double q = abs(y) - joint;
        const double a = max(p, q), b = min(p, q);
        if (a <= 0.0) return 0.5 * (x + y);
        const double bend = cap > joint ? excess(a + max(b, 0.0), r, length(q)) : 0.0;
        const double m = joint + (b < 0.0 ? (a * bend - 0.5 * b * b) / (a - b) : bend);
        // Opposite signs cancel the area up to the smaller magnitude.
        return min(cap, m) * ((x + y) / (abs(x) + abs(y)));
    }

    double mean(double x, double y) const {
        if (cap == 0.0) return 0.0;
        if (x == y) return project(x);
        const double p = abs(x) - joint;
        return chord(x, y, p, length(p));
    }
};

// The attack reads both neighbours of the buffered sample. Repeated peaks
// open a second path whose low and high components share one ceiling.
struct BloomRates {
    double quick = 0.0, flow = 0.0, settle = 0.0, split = 0.0, shade = 0.0;
    double heat = 0.0, cool = 0.0;
};

struct Bloom {
    BloomRates rates;
    double earlier = 0.0, oldest = 0.0;
    double quick = 0.0, flow = 0.0, settled = 0.0;
    double scale = 1.0;
    double low = 0.0, bass = 0.0, treble = 0.0, shade = 0.0, warmth = 0.0;

    void prepare(double rate) {
        rates.quick = 1.0 - exp(-1.0 / (0.000185 * rate));
        rates.flow = 1.0 - exp(-1.0 / (0.0016 * rate));
        rates.settle = 1.0 - exp(-1.0 / (0.0042 * rate));
        rates.split = 1.0 - exp(-2.0 * pi * 1060.0 / rate);
        rates.shade = 1.0 - exp(-2.0 * pi * 2800.0 / rate);
        rates.heat = 1.0 - exp(-1.0 / (0.00026 * rate));
        rates.cool = 1.0 / (0.05 * rate);
    }

    // With P = t + t² + ..., P/(1+P) has unit slope and zero curvature
    // at the origin. The positive descending coefficients keep it below
    // both the diagonal and its allotment, even as the allotment shrinks.
    double colour(double x, double cap) const {
        if (cap <= 0.0) return 0.0;
        // Long after the ratio rounds to one, keep t⁶ finite.
        const double t = min(1e16, abs(x) / cap);
        const double t2 = t * t;
        const double p = t * (1.0 + t) + t2 * t * (0.875 + 0.75 * t + t2 * (0.5 + 0.25 * t));
        return sign(x) * cap * (p / (1.0 + p));
    }

    // When both components are loud at once, taper just the last
    // part of the combined crest. The slope at the join stays one.
    double combine(double x, double cap, double room) const {
        const double start = cap - room;
        const double p = abs(x) - start;
        if (p <= 0.0) return x;
        return sign(x) * (start + room * (p / sqrt(room * room + p * p)));
    }

    double process(double left, double centre, double right, double cap, double joint) {
        if (cap <= 0.0) return 0.0;
        scale = 1.0;
        const double square = cap * cap;
        // A floating-point overload can leave hundreds of dB in the
        // detector after the input has returned to normal. Keep the
        // ratios of its memories, but bound their distance from all
        // three samples. This stays clear of the whole Drive range.
        constexpr double headroom = 128.0;
        if (bass + treble + settled + quick + flow > headroom * headroom * square) {
            const double level = max(cap, max(abs(centre), max(abs(left), abs(right))));
            const double stored = max(bass + treble, max(quick, max(settled, flow)));
            if (stored > headroom * headroom * level * level) {
                const double k = headroom * level / sqrt(stored);
                low *= k;
                bass *= k * k;
                treble *= k * k;
                quick *= k * k;
                flow *= k * k;
                settled *= k * k;
            }
        }
        const double step = centre - low;
        low += rates.split * step;
        const double detail = (1.0 - 0.5 * rates.split) * step;
        const double body = centre - detail;
        bass += rates.settle * (body * body - bass);
        treble += rates.settle * (detail * detail - treble);

        // Confirm the level against an earlier, non-adjacent peak. One
        // kick sample, or even an opposite pair, leaves no gain reduction.
        const double confirmed = min(abs(centre), max(earlier, oldest));
        oldest = earlier;
        earlier = abs(left);
        const double threshold = max(joint, 0.85 * cap);
        const double power = max(0.0, confirmed * confirmed - threshold * threshold);
        const bool active = power > 0.0 || quick > 1e-12 || settled > 1e-12 || flow > 1e-12;
        if (!active) {
            quick = 0.0;
            settled = 0.0;
            flow = 0.0;
            warmth = 0.0;
            if (abs(centre) <= joint) {
                shade = centre;
                return centre;
            }
        }

        double mix = 0.0;
        if (active) {
            // Follow the sustained energy through two poles. The short pole
            // contributes only the rise that the other two have not caught.
            quick += rates.quick * (power - quick);
            flow += rates.flow * (power - flow);
            settled += rates.settle * (flow - settled);
            const double rise = max(0.0, quick - 2.45 * settled);
            const double extra = rise * (rise / (rise + 0.75 * settled + 0.35 * square));
            const double energy = 0.945 * settled + 0.63 * extra;
            mix = 5.0 * energy / (square + 5.0 * energy);
            scale = cap / sqrt(square + energy);
        }

        Petal arc;
        arc.cap = cap;
        arc.joint = joint * (1.0 - mix);
        const double x = centre * scale;
        const double p = abs(x) - arc.joint, radius = arc.length(p);
        const double point = arc.point(x, p, radius);
        const double l = left * scale, r = right * scale;
        double average = 0.0;
        // Across a driven crest both chords often lie entirely on one
        // shoulder. They share a sign and neither crosses the joint.
        const double positive = min(x, min(l, r));
        const double negative = -max(x, max(l, r));
        if (max(positive, negative) > arc.joint) {
            const double a = abs(l) - arc.joint, b = abs(r) - arc.joint;
            const double run = 1.5 * (cap - arc.joint);
            const double first = arc.excess(p + a, radius, sqrt(run * run + a * a));
            const double second = arc.excess(p + b, radius, sqrt(run * run + b * b));
            average = (x < 0.0 ? -0.5 : 0.5) *
                      (min(cap, arc.joint + first) + min(cap, arc.joint + second));
        } else {
            average = 0.5 * (arc.chord(x, l, p, radius) + arc.chord(x, r, p, radius));
        }
        const double lip = max(0.0, abs(point) - arc.joint) / cap;
        const double send = 0.85 * (mix + (1.0 - mix) * lip * lip);
        double y = point + send * (average - point);
        if (!active) {
            shade = y;
            return y;
        }

        // Share the curve in proportion to recent RMS. A bass crest can
        // now change the slope of its own bend without chopping up every
        // cymbal crossing it. Prefer the common curve near equal energies.
        const double fast = 1.08 * sqrt(treble);
        const double slow = sqrt(bass + 0.02 * square);
        const double upper = fast / (fast + slow);
        const double lower = 1.0 - upper;
        const double balance = 4.0 * lower * upper;
        const double share = 0.986 * mix * (1.0 - 0.74 * balance * balance);
        const double overlap = balance * (0.70 + 0.30 * balance);
        const double range = cap * (1.0 + 0.45 * overlap);
        const double sum =
            colour(body * scale, lower * range) + colour(0.87 * detail * scale, upper * range);
        y = combine(y + share * (sum - y), cap, 0.25 * cap * overlap * share);

        // A bright hit softens its own decay. Bass alone should leave a
        // quiet cymbal above it clear. A wider shoulder holds back more
        // of the top end when driven. Even a full charge clears in 50 ms.
        const double bright = clamp(5.0 * (upper - 0.12), 0.0, 1.0);
        const double delta = mix * bright - warmth;
        warmth += max(-rates.cool, min(0.0, delta)) + rates.heat * max(0.0, delta);
        const double width = 1.0 - joint / cap;
        const double depth = 0.2 * mix + (0.29 + 0.6 * width) * warmth;
        shade += rates.shade * (y - shade);
        return y + depth * (shade - y);
    }
};
