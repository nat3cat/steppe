// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double squareOf(double x) { return x * x; }

double smoothStep(double x) {
    double t = clamp(x, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

int openNote(int course) { return 28 + 5 * course; }

double bendingStiffness(int course) {
    if (course == 0) return 0.000159;
    if (course == 1) return 0.000074;
    if (course == 2) return 0.000050;
    return 0.000047;
}

// Distances from the bridge in fractions of the open length.
constexpr double neckCoil = 0.246;
constexpr double bridgeCoil = 0.121;
constexpr double pointSpan = 0.238;

double handPoint(int stroke, double point) {
    return (stroke == 1 ? 0.119 : (stroke == 2 ? 0.038 : 0.058)) + pointSpan * point;
}

double stoppedRatio(double fret) { return exp2(clamp(fret, 0.0, 21.0) / 12.0); }

struct Magnet {
    double neck = 0.0;
    double bridge = 0.0;

    void add(double n, double b, double amount) {
        neck += amount * n;
        bridge += amount * b;
    }
};

// u is displacement times angular frequency. In these coordinates the
// energy is (u^2 + v^2) / 2 at *every* length, including during a slide.
struct Mode {
    double u = 0.0;
    double v = 0.0;
    double n = 1.0;
    double split = 1.0;
    double push = 0.0;
    double tug = 0.0;
    double contact = 0.0;
    double lever = 0.0;
    double nearNeck = 0.0;
    double nearBridge = 0.0;
    double fret = 0.0;
    double deflection = 0.0;
    double neck = 0.0;
    double bridge = 0.0;
    double loss = 0.0;
    double palm = 0.0;
    double angle = 0.0;
    double cosBase = 1.0;
    double sinBase = 0.0;
    double re = 1.0;
    double im = 0.0;

    void length(double ratio, double rigidity, double hz, double dt, double worn) {
        double order = n * sqrt(1.0 + rigidity * ratio * ratio * (n * n - 1.0)) * split;
        double f = order * hz;
        double k = f * 0.001;
        // Bending and winding losses, with a lossy patch near a neck mode.
        double sink = 2.35 / (1.0 + squareOf((f - 111.0) / 21.0));
        double winding = 1.66 / (1.0 + squareOf((k - 1.31) / 0.84));
        double fall = 2.17 + sink + winding + (4.5 + worn * 11.6) * k + 1.57 * k * k;
        // A stopped string loses energy into the player's finger at each
        // return. Shortening the active length brings the returns closer.
        const double stopped = smoothStep((ratio - 1.21) / .68);
        const double heavy = smoothStep((rigidity - .000052) / .00008);
        fall += (2.41 + 2.98 * min(k, 3.)) * stopped + .83 * heavy * min(1., k * 3.);
        fall -= 1.48 * (1. - stopped) / (1. + squareOf((f - 79.) / 20.));
        if (split != 1.0) fall *= 0.79;
        loss = fall * dt * 0.11512925;
        // A broad strip near the bridge damps modes in proportion to their
        // local kinetic energy. Even a node has some motion under the strip.
        palm = dt * (5.0 + 17.0 * squareOf(sin(0.151 * ratio * n)) + 7.0 * k);
        lever = contact / order;
        double coverage = 1.0 / (1.0 + squareOf(0.019 * n * ratio));
        nearNeck = coverage * sin(pi * neckCoil * ratio * n);
        nearBridge = coverage * sin(pi * bridgeCoil * ratio * n);
        angle = twoPi * f * dt;
        cosBase = cos(angle);
        sinBase = sin(angle);
    }

    void tune(double bend, double damping, double stopped) {
        // A wheel bend can move a mode out of the pickup bandwidth. Fade
        // it out at both sensors and at the contact before it can fold.
        double visible = 1.0 - smoothStep((angle * bend / twoPi - 0.30) / 0.13);
        neck = visible * nearNeck;
        bridge = visible * nearBridge;
        fret = visible * contact;
        deflection = visible * lever;
        double d = angle * (bend - 1.0);
        double radius = 1.0 / (1.0 + loss + palm * damping + stopped);
        if (abs(d) < 0.10) {
            double a = d * d;
            double c = 1.0 - a * (0.5 - a / 24.0);
            double s = d * (1.0 - a * (1.0 / 6.0 - a / 120.0));
            re = radius * (cosBase * c - sinBase * s);
            im = radius * (sinBase * c + cosBase * s);
        } else {
            re = radius * cos(angle * bend);
            im = radius * sin(angle * bend);
        }
    }
};

struct Stroke {
    int kind = 0;
    int key = 0;
    int course = 0;
    double speed = 0.0;
    double point = 0.0;
    double mute = 0.0;
    double metal = 0.0;
    double wear = 0.0;
    double variation = 0.0;
    double drift = 0.0;
    int count = 0;
};

// The fingertip sticks and slips on the winding. Pressure feeds energy
// back into the contact, bounded by the grip of the skin.
struct Scrape {
    double x = 0.0;
    double v = 0.0;

    void clear() {
        x = 0.0;
        v = 0.0;
    }

    double ring(double omega, double input, double grip, double damping) {
        double pull = grip * v / sqrt(1.0 + v * v);
        // Solve at the midpoint so even the fastest contact stays
        // damped as its frequency moves at a low session rate.
        double half = 0.5 * omega;
        double mean = (v + half * (input + pull - x)) / (1.0 + half * (damping + half));
        x += omega * mean;
        v = 2.0 * mean - v;
        return x;
    }
};
