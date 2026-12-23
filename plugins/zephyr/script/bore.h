// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The coherent part of the flow is solved in the modes of the pipe. Each
// mode has a loss at mezzo forte and a change in loss with the air supply.
// See docs/specs/zephyr.md for the fit and the time-domain part of the bore.

constexpr int kFlute = 0;
constexpr int kPiccolo = 1;
constexpr int kClarinet = 2;
constexpr int kOboe = 3;
constexpr int kBassoon = 4;
constexpr int kVoices = 8;
constexpr int kModes = 40;
int bottomKey(int wind) {
    const Array<int, 5> lowest = {60, 74, 50, 58, 34};
    return lowest[wind];
}
int topKey(int wind) {
    const Array<int, 5> highest = {96, 108, 94, 89, 75};
    return highest[wind];
}

double square(double x) { return x * x; }
double ease(double x) {
    const double a = clamp(x, 0.0, 1.0);
    return a * a * (3.0 - 2.0 * a);
}
double crossing(double x, double a, double b) { return ease((x - a) / (b - a)); }

// The power in a damped oscillator relative to the power at resonance.
double resonance(double hz, double center, double q) {
    return 1.0 / (1.0 + square(q * (hz / center - center / hz)));
}
double roll(double x) { return log2(1.0 + square(square(x))); }

struct BoreMode {
    double loss = 0.0;
    double slope = 0.0;
    double tilt = 0.0;
    double phase = 0.0;
    double sensitivity = 0.0;
    double x = 0.0;
    double y = 0.0;
    double side = 0.0;
    double feed = 0.0;
    double twist = 0.0;
    double real = 0.0;
    double imag = 0.0;
    double realStep = 0.0;
    double imagStep = 0.0;
    double aim = 0.0;

    // Air jet. The finite thickness of the jet rounds each pulse (a loss
    // per mode). A jet centred on the edge favours the odd modes. The long
    // tube's first register opens out markedly as the jet gets faster.
    void jet(bool piccolo, int n, double hz, double key) {
        const double octave = log2(n);
        const double first = n == 1 ? 1.0 : 0.0;
        const double odd = n % 2 == 1 ? 1.0 : 0.0;
        if (piccolo) {
            const double upper = crossing(key, 81.0, 93.0);
            loss = -8.6 * octave - 1.85 * (n - 1) + first * (0.5 + 9.0 * upper) +
                   11.6 * (1.0 - upper) * resonance(hz, 2700.0, 2.1) - 1.9 * roll(hz / 3700.0) +
                   4.8 * odd;
            slope = 2.4 * octave - first * (3.8 - 2.0 * upper);
        } else {
            const double upper = crossing(key, 67.0, 81.0);
            const double longTube = 1.0 - crossing(key, 65.0, 76.0);
            const double middle = crossing(key, 67.0, 78.0) * (1.0 - crossing(key, 80.0, 87.0));
            const double head = (1.0 - upper) * resonance(hz, 1590.0, 1.1);
            loss = -8.9 * octave - 1.15 * (n - 1) +
                   first * (7.0 * upper + 2.0 * crossing(key, 79.0, 94.0) + 1.5 * longTube +
                            2.3 * middle) +
                   9.3 * (1.0 - upper) * resonance(hz, 690.0, 1.9) + 5.0 * head -
                   2.25 * roll(hz / 2300.0) + 0.6 * upper * roll(hz / 4600.0) + 0.6 * odd;
            // A long flute couples more strongly to the head joint.
            loss += 2.85 * longTube * (1.0 - first) * resonance(hz, 1510.0, 1.15) +
                    2.0 * longTube * crossing(hz, 900.0, 2300.0);
            slope = (1.85 + 2.0 * longTube) * octave -
                    first * (2.0 + 10.0 * longTube + 2.5 * (1.0 - upper)) + 4.2 * head;
            // The second mode speaks earlier when a strong jet crosses
            // the long tube. It retreats above the second register.
            if (n == 2) loss += 2.2 * (1.0 - upper) - 2.0 * upper + 5.5 * crossing(key, 80.0, 87.0);
        }
        phase = -1.5 * atan(hz / (piccolo ? 2800.0 : 1100.0)) + 0.6 * odd;
        tilt = 1.6 * octave + 0.6 * (1.0 - first);
        if (!piccolo) tilt += 1.15 * resonance(hz, 1560.0, 1.6) * (1.0 - first);
    }

    // Closed cylinder. Leakage through the open holes breaks the symmetry
    // at high frequency. The register vent changes both the reflection and
    // which of the bell and throat is most easily heard.
    void cylinder(int n, double hz, double key) {
        const double bell = 1.0 - crossing(key, 53.0, 63.0);
        const double vent = crossing(key, 70.0, 76.0);
        const double throat = (1.0 - bell) * (1.0 - vent);
        const double alt = crossing(key, 80.0, 88.0);
        const double octave = log2(n);
        const double first = n == 1 ? 1.0 : 0.0;
        const double even = n % 2 == 0 ? 1.0 : 0.0;
        const double bearing = resonance(hz, 1280.0, 2.5);
        const double joint = crossing(key, 50.0, 55.0) * (1.0 - crossing(key, 58.0, 63.0));
        const double clarion = crossing(key, 74.0, 78.0) * (1.0 - alt);
        const double leak = (1.0 - vent) / (1.0 + square(square(hz / 1060.0)));
        loss = -7.5 * octave - 6.4 * log2(1.0 + square(hz / 3150.0)) -
               0.95 * (1.0 - vent) * roll(hz / 1430.0) - 31.5 * even * leak - 1.7 * first +
               bell * (9.0 * resonance(hz, 525.0, 2.6) + 10.0 * resonance(hz, 740.0, 3.2) -
                       2.0 * roll(365.0 / hz) + 10.0 * bearing) +
               throat * (8.0 * first + 4.7 * resonance(hz, 1390.0, 4.0) -
                         4.4 * resonance(hz, 860.0, 2.8) + 0.6 * octave) +
               alt * 3.0 * resonance(hz, 2640.0, 3.7) +
               vent * ((n == 2 ? 2.7 - 7.0 * resonance(hz, 2310.0, 4.4) : 0.0) - first -
                       1.5 * roll(hz / 5000.0));
        // The junction of the two joints is most audible just
        // above the break. The vent initially favours odd modes too.
        loss += vent *
                (3.3 * resonance(hz, 1550.0, 2.6) - 7.5 * even * (1.0 - crossing(key, 73.0, 77.0)));
        // Open the throat as the bell loses leverage. Above the break
        // the second mode crosses a notch in the reed's response.
        const double throatLoss = joint * (0.72 * octave - 2.0 * first + 1.6 * bearing);
        const double cane = clarion * resonance(hz, 3700.0, 2.1);
        loss += throatLoss + 3.2 * cane;
        // The bell loads the first mode across its low impedance peak.
        // Higher up the tube, leakage into the joint limits the narrow
        // jet's upper partials even as blowing pressure rises.
        const double seat = bell * resonance(hz, 174.0, 6.0) * first;
        loss += first * bell - 5.7 * seat + 4.5 * joint * bell * bearing;
        loss -= (3.2 * bell + 2.5 * joint) * crossing(hz, 800.0, 1070.0) * (1.0 - 0.94 * bearing);
        loss += 3.2 * throat * resonance(hz, 1410.0, 3.0) +
                (n == 2 ? 3.85 * alt * crossing(key, 85.0, 91.0) : 0.0);
        if (n == 2)
            loss += vent * (2.1 * resonance(hz, 1670.0, 3.0) - 5.4 * resonance(hz, 2300.0, 7.1) +
                            5.8 * resonance(hz, 2870.0, 6.0));
        slope = 4.25 * octave - 3.1 * first + 3.1 * bearing * (1.0 - vent) + 1.45 * throatLoss +
                5.5 * cane - 1.05 * (bell + 0.9 * joint) * octave;
        phase = -1.1 * atan(hz / 1100.0) - 1.3 * atan2(hz / 2700.0, 1.0 - square(hz / 2400.0)) +
                0.8 * even;
        tilt = 1.4 * octave + 1.0 * bearing;
    }

    // The two double reeds radiate through cones. Their formants stay in
    // place as a different number of harmonics fits under each of them.
    void cone(bool low, int n, double hz, double key) {
        const double octave = log2(n);
        const double first = n == 1 ? 1.0 : 0.0;
        if (low) {
            const double bell = 1.0 - crossing(key, 36.0, 43.0);
            const double tenor = crossing(key, 48.0, 62.0);
            const double upper = crossing(key, 59.0, 73.0);
            loss = -3.1 * octave - first * (27.0 * bell + 6.8 * tenor + 8.0 * upper) -
                   3.6 * log2(1.0 + square(230.0 / hz)) + 10.9 * resonance(hz, 493.0, 1.6) +
                   4.3 * resonance(hz, 650.0, 2.3) + 2.3 * resonance(hz, 900.0, 2.5) -
                   5.6 * roll(hz / 850.0) + 1.65 * roll(hz / 2100.0) +
                   upper * (1.4 * roll(hz / 1250.0) + 9.5 * resonance(hz, 985.0, 2.8) +
                            5.0 * resonance(hz, 3000.0, 2.0));
            const double wing = crossing(key, 39.0, 45.0) * (1.0 - crossing(key, 47.0, 53.0));
            loss += 2.9 * (1.0 - wing) * (1.0 - tenor) * resonance(hz, 295.0, 1.7) -
                    6.8 * wing * resonance(hz, 190.0, 1.15) +
                    tenor * (1.0 - upper) * (6.0 * resonance(hz, 795.0, 2.5) + 3.9 * first) +
                    7.0 * upper * resonance(hz, 1270.0, 3.0);
            // As the middle register opens, sound escapes at the wing
            // joint as well as the bell. The third mode of the upper
            // register then crosses the radiation peak around 1.3 kHz.
            loss += 3.7 * wing * resonance(hz, 763.0, 4.0) - 2.75 * wing * first +
                    2.8 * tenor * resonance(hz, 1250.0, 2.0) -
                    3.9 * tenor * first * resonance(hz, 310.0, 3.5);
            loss -= 3.5 * crossing(key, 42.0, 48.0) * (1.0 - tenor) * resonance(hz, 750.0, 1.9);
            slope = 2.7 * octave + 1.1 * resonance(hz, 650.0, 1.3) + 0.9 * roll(hz / 1500.0);
            phase = -1.7 * atan2(hz / 820.0, 1.0 - square(hz / 520.0)) - 1.2 * atan(hz / 850.0);
            tilt = 2.2 * log2(1.0 + hz / 480.0);
        } else {
            const double bell = 1.0 - crossing(key, 57.0, 63.0);
            const double alt = crossing(key, 80.0, 90.0);
            const double vent = crossing(key, 69.0, 75.0);
            const double reed = resonance(hz, 1270.0 + 80.0 * vent, 2.5);
            loss = -4.35 * octave - first * (4.9 + 17.0 * bell) + (16.5 - 4.0 * bell) * reed +
                   2.4 * resonance(hz, 610.0, 1.8) - 2.45 * roll(hz / 1480.0) -
                   (10.7 - 5.1 * alt) * resonance(hz, 2050.0, 3.0) +
                   3.1 * resonance(hz, 3570.0, 1.8) - 2.7 * roll(hz / 4000.0) +
                   19.1 * alt * resonance(hz, 4250.0, 2.85);
            // The octave vent lets through more of the first mode. At
            // the bottom, only the bell has much leverage on the second.
            const double overlap = vent * (1.0 - crossing(key, 74.0, 78.0));
            loss += first * (1.25 + 6.8 * overlap - 5.3 * vent) -
                    (n == 2 ? 3.5 * (1.0 - vent) * (1.0 - bell) : 0.0);
            loss += 3.0 * resonance(hz, 1800.0, 2.1) * vent;
            slope = 1.45 * octave + 4.9 * reed - 2.7 * first + vent * 2.7 * first +
                    4.9 * overlap * first + 6.1 * alt * resonance(hz, 4250.0, 2.4);
            phase = -1.2 * atan2(hz / 2900.0, 1.0 - square(hz / 1330.0)) - atan(hz / 3200.0);
            tilt = 1.7 * octave + 0.8 * reed;
        }
    }

    void design(int family, int n, double hz, double key, double scatter) {
        if (family < kClarinet)
            jet(family == kPiccolo, n, hz, key);
        else if (family == kClarinet)
            cylinder(n, hz, key);
        else
            cone(family == kBassoon, n, hz, key);
        // Two paths from a vent to the listener. Part of the sound from
        // the bell reaches the pair in quadrature, leaving the mono sum.
        const double across = twoPi * hz * (family == kBassoon ? 0.00119 : 0.00039);
        const double angle = across + scatter + key * 0.37;
        loss += (family == kBassoon ? 2.4 : 1.4) * cos(angle);
        phase += 0.46 * sin(angle) + 0.18 * scatter;
        x = cos(phase);
        y = sin(phase);
        const double radiation = family < kClarinet ? 0.86 : (family == kBassoon ? 0.50 : 0.71);
        side = radiation * sin(across + 0.4 * key);
        // A lip displacement changes the balance of opposing sources.
        // The nulls between them move farther for the higher modes.
        const Array<double, 5> shading = {1.77, 2.20, 1.55, 1.40, 0.96};
        sensitivity = shading[family] * sin(1.82 * n + scatter) * min(3.0, n * 0.7);
        // Motion of the opening shifts the phase of the two paths
        // differently. Keep the playing pitch anchored on the first mode.
        const double reach = family == kBassoon ? 0.19 : (family == kPiccolo ? 0.91 : 0.55);
        twist = n == 1 ? 0.0 : reach * cos(0.85 * n + 0.5 * across + scatter);
        real = 0.0;
        imag = 0.0;
        realStep = 0.0;
        imagStep = 0.0;
    }

    // Rotate the mode without changing its strength. Interpolating
    // Cartesian components keeps both rays continuous across ticks.
    void move(double gain, double shift, double inv) {
        const double t = shift * twist;
        const double a = gain * (1.0 - t * t) / (1.0 + t * t);
        const double b = gain * 2.0 * t / (1.0 + t * t);
        realStep = (x * a - y * b - real) * inv;
        imagStep = (y * a + x * b - imag) * inv;
    }
};
