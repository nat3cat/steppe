// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A yielding spring splits a sample interval at the instant of impact.
// The straight line between clipped endpoints misses a triangle. Recover
// those triangles in continuous time and leave every other part alone.
struct Deposit {
    Array<double, 64> total;
    Array<double, 32> changed;
    int head = 0;
    double seventh(double x) const {
        const double xx = x * x;
        return xx * xx * xx * x;
    }
    // Half of a six-knot stencil. The other three weights are its mirror.
    // Integrate the triangle exactly against a centred quintic B-spline.
    // A second primitive is a sixth difference of positive seventh powers.
    void half(double u, double scale, int at, int towards) {
        const double a = seventh(u);
        const double b = seventh(1.0 + u);
        const double c = seventh(2.0 + u);
        total[at & 63] += scale * (u - a);
        total[(at + towards) & 63] += scale * (1.0 + 121.0 * u - b + 6.0 * a);
        total[(at + 2 * towards) & 63] += scale * (122.0 + 1312.0 * u - c + 6.0 * b - 15.0 * a);
    }
    void cross(double before, double after, double direction) {
        if ((before > 0.0) == (after > 0.0)) return;
        const double d = before - after;
        const double t = before / d;
        const double w = direction * abs(d) / 5040.0;
        half(1 - t, w, head - 3, 1);
        half(t, w, head + 2, -1);
    }
    double step(double loss) {
        changed[head & 31] = loss;
        const int n = head - 16;
        // Samples of a linear interpolant under that spline have stencil
        // [1 120 1191 2416 1191 120 1]/5040. Its symmetric inverse, cut
        // at 13 frames per side with unit sum, acts on corrections only.
        const Array<double, 14> undo = {
            4.970909431024547,   -3.094888016270977,  1.710083781046690,  -.9219273573862573,
            .4942927916237876,   -.2646836845261211,  .1416920592508379,  -.07584646484022312,
            .04059930954949219,  -.02173203810957612, .01163273744256773, -.006226777043094067,
            .003333071938972340, -.001784128188377732};
        double y = changed[n & 31] + undo[0] * total[n & 63];
        for (int i = 1; i <= 13; ++i) y += undo[i] * (total[(n - i) & 63] + total[(n + i) & 63]);
        total[(n - 13) & 63] = 0.0;
        head = (head + 1) & 63;
        return y / 12.0;
    }
};

double radius(int i, double hard) {
    // The mean force at full slip stays at 0.88 as the knees coalesce.
    const Array<double, 12> ranks = {.048664, .099199, .181553,  .308827,  .440780,  .614846,
                                     .800142, .990117, 1.181028, 1.435576, 1.745339, 2.713929};
    return lerp(ranks[i], .88, hard);
}

struct Spring {
    double held = 0.0, above = 0.0, below = 0.0;
    double strain = 0.0;
    bool ready = false;
    double bend(Deposit& deposit, double field, double top, double bottom, double limit,
                double relax) {
        const double stress = field - held;
        const double up = stress - top;
        const double down = -stress - bottom;
        // Before the first input the gap to each stop is its rest length.
        deposit.cross(ready ? above : -top, up, 1.0);
        deposit.cross(ready ? below : -bottom, down, -1.0);
        ready = true;
        above = up;
        below = down;
        const double slip = max(0.0, up) - max(0.0, down);
        const double displacement = held + slip;
        // Sliding moves the anchor. Nested reversals inside a spring's
        // travel retain it until some load takes it back to a stop.
        held = relax * clamp(displacement, -limit, limit);
        strain = max(strain, min(1.0, abs(stress) / (stress > 0.0 ? top : bottom)));
        return -displacement;
    }
};
