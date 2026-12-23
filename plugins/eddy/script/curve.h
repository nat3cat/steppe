// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A closed pair of periodic monotone cubics. A right-angle corner in
// one channel cannot overshoot into the next interval or move the other.
constexpr int points = 12, unison = 5, pairs = 8, quantum = 8;

struct Knot {
    Param left =
        percent("Left", 0, -100, 100)
            .defaults({0, 50, 86.6, 100, 86.6, 50, 0, -50, -86.6, -100, -86.6, -50})
            .help("Horizontal coordinate. Position of the left sweep at this step in the cycle.");
    Param right =
        percent("Right", 0, -100, 100)
            .defaults({100, 86.6, 50, 0, -50, -86.6, -100, -86.6, -50, 0, 50, 86.6})
            .help("Vertical coordinate. Position of the right sweep at this step in the cycle.");
};

struct Orbit {
    Array<double, points> x, y, u, v;
    double slope(double a, double b) const { return a * b > 0.0 ? 2.0 * a * b / (a + b) : 0.0; }
    void build(const Group<Knot, points>& path) {
        for (int i = 0; i < points; ++i) {
            x[i] = path[i].left.value();
            y[i] = path[i].right.value();
        }
        for (int i = 0; i < points; ++i) {
            const int a = (i + points - 1) % points, b = (i + 1) % points;
            u[i] = slope(x[i] - x[a], x[b] - x[i]);
            v[i] = slope(y[i] - y[a], y[b] - y[i]);
        }
    }
    double pos(double phase, int channel) const {
        const double p = points * (phase - floor(phase));
        const int i = min(points - 1, floorToInt(p)), j = (i + 1) % points;
        const double t = p - i, h = t * (1.0 - t);
        const double a = t * t * (3.0 - 2.0 * t);
        if (channel == 0) return lerp(x[i], x[j], a) + h * ((1.0 - t) * u[i] - t * u[j]);
        return lerp(y[i], y[j], a) + h * ((1.0 - t) * v[i] - t * v[j]);
    }
};
