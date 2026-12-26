// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Follow the diagonal to joint. Above it the two legs of a right triangle
// are the excess and the remaining headroom. See docs/specs/cornice.md.
struct Shoulder {
    double cap = 0.0, joint = 0.0;

    double project(double x) const {
        const double d = abs(x) - joint;
        if (d <= 0.0) return x;
        const double h = cap - joint;
        return sign(x) * (joint + h * (d / sqrt(h * h + d * d)));
    }

    // Mean on a positive chord, a >= b. The primitive of the projected
    // part is h times the hypotenuse. Rationalizing the difference of
    // lengths gives the exact equal-input limit without a small divisor.
    double above(double a, double b) const {
        if (a <= joint) return 0.5 * (a + b);
        const double h = cap - joint;
        const double p = a - joint;
        const double r = sqrt(h * h + p * p);
        const double q = b - joint;
        if (q >= 0.0) return joint + h * ((p + q) / (r + sqrt(h * h + q * q)));
        // Split at the joint. The straight piece contributes a triangle.
        return joint + (h * p * (p / (r + h)) - 0.5 * q * q) / (p - q);
    }

    double mean(double x, double y) const {
        const double a = max(abs(x), abs(y));
        const double b = min(abs(x), abs(y));
        if (a <= joint) return 0.5 * (x + y);
        const double m = above(a, b);
        // On a crossing, the overlapping positive and negative areas cancel.
        if (x * y < 0.0) return sign(x + y) * m * ((a - b) / (a + b));
        return sign(x + y) * m;
    }

    // The ceiling can come down while a sample is in flight. Map the old
    // endpoint onto the new one with unit slope at the new joint. As the
    // two ceilings coincide this becomes the identity, even on the bend.
    double lower(double x, double oldCap) const {
        if (oldCap <= cap || abs(x) <= joint) return x;
        const double z = abs(x) - joint;
        const double h = cap - joint;
        const double t = z / (oldCap - joint);
        return sign(x) * (joint + h * (z / sqrt(z * z + h * h * (1.0 - t * t))));
    }
};

// Project a correction into the distance to the ceiling in its direction.
// Near the endpoint, subtract the unspent room to avoid rounding past it.
double deflect(double x, double step, double cap) {
    if (step == 0.0 || cap == 0.0) return x;
    const double room = cap - sign(step) * x;
    if (room <= 0.0) return x;
    const double length = sqrt(room * room + step * step);
    if (abs(step) < 0.5 * room) return x + step * (room / length);
    return sign(step) * (cap - room * (1.0 - abs(step) / length));
}

struct Chord {
    double input = 0.0, point = 0.0, area = 0.0;
    Shoulder arc;
};

constexpr int wing = 5;
struct Surface {
    Array<Chord, 16> path;

    void push(int head, double x, const Shoulder& arc) {
        auto& here = path[head & 15];
        here.input = x;
        here.arc = arc;
        here.point = arc.project(x);
        const double a = abs(path[(head - 1) & 15].input);
        const double b = abs(x);
        // Missing area on the chord between the two magnitudes. A sign
        // change must not disguise a deeply bent interval as a quiet one.
        here.area = max(0.0, 0.5 * (a + b) - arc.above(max(a, b), min(a, b)));
    }

    double shape(int at, double& bent) const {
        bent = 0.0;
        const auto& mid = path[at & 15];
        const auto& arc = mid.arc;
        if (arc.cap == 0.0) return 0.0;
        const auto& l = path[(at - 1) & 15];
        const auto& r = path[(at + 1) & 15];
        // At unity, no arithmetic at all on a straight stretch.
        double loss = 0.0;
        for (int i = 0; i < wing; ++i) {
            const double pair = path[(at - i) & 15].area + path[(at + i + 1) & 15].area;
            loss += pair * weights[i];
        }
        if (loss == 0.0) return mid.point;
        // Integrate on both sides of this sample. Compensate the same
        // average of a straight chord through the three projected points.
        // As the missing area grows the integral takes over completely.
        const double span = 0.72;
        const double x = mid.input;
        const double a = arc.mean(x, x + span * (l.input - x));
        const double b = arc.mean(x, x + span * (r.input - x));
        const double average = 0.5 * (a + b);
        const double chord = mid.point + 0.25 * span * (l.point + r.point - 2.0 * mid.point);
        const double compensated = deflect(mid.point, average - chord, arc.cap);
        const double scale = 0.014 * arc.cap;
        const double weight = scale / (scale + loss);
        bent = 1.0 - weight;
        return average + (compensated - average) * weight;
    }

    // A raised cosine over ten intervals, centred between its middle two.
    Array<double, wing> weights;
    void prepare() {
        for (int i = 0; i < wing; ++i) weights[i] = (0.5 + 0.5 * cos(pi * (i + 0.5) / wing)) / wing;
    }
};
