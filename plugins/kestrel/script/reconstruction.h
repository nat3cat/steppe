// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The same digital signal can peak differently on two converters.
// Three transition bands agree over most of the audible range.
// Disagreement near Nyquist asks for additional headroom only
// in the neighbourhood of that transient.
constexpr int kRadius = 48;

struct PhaseBank {
    Array<Array<double, 96>, 3> taps;
    Array<double, 32> edge;
    void design(int half) {
        // Mix the Nyquist component down to DC under a Hann window.
        // A single integer peak may agree in every phase bank while
        // the neighbouring lobes of a longer reconstruction do not.
        for (int i = 0; i < 32; ++i)
            edge[i] = (i % 2 == 0 ? 1.0 : -1.0) * (1.0 - cos(twoPi * i / 32.0)) / 32.0;
        for (int p = 0; p < 3; ++p) {
            double sum = 0.0;
            for (int i = kRadius - half; i < kRadius + half; ++i) {
                const double u = i - kRadius + .25 * (p + 1);
                const double t = u / half;
                const double sinc = sin(pi * u) / (pi * u);
                const double h = sinc * besselI0(8.0 * sqrt(1.0 - t * t));
                taps[p][i] = h;
                sum += h;
            }
            for (int i = kRadius - half; i < kRadius + half; ++i) taps[p][i] /= sum;
        }
    }
};

struct Receiver {
    Array<double, 192> history;
    int cursor = 0;
    double edgeA = 0.0, edgeB = 0.0, edgeC = 0.0;
    double level = 0.0, variance = 0.0;

    double measure(const PhaseBank& bank, int half, double& previous) const {
        const int c = cursor + kRadius;
        const double a = abs(history[c]);
        const double b = abs(history[c - 1]);
        double l = 0.0, m = 0.0, r = 0.0;
        for (int i = kRadius - half; i < kRadius + half; ++i) {
            const double x = history[cursor + i];
            l += bank.taps[0][i] * x;
            m += bank.taps[1][i] * x;
            r += bank.taps[2][i] * x;
        }
        l = abs(l);
        m = abs(m);
        r = abs(r);
        double peak = max(max(a, b), max(l, max(m, r)));
        if (a >= previous && a >= l) peak = max(peak, vertex(previous, a, l));
        if (l >= a && l >= m) peak = max(peak, vertex(a, l, m));
        if (m >= l && m >= r) peak = max(peak, vertex(l, m, r));
        if (r >= m && r >= b) peak = max(peak, vertex(m, r, b));
        previous = r;
        return peak;
    }
    double push(double x, const PhaseBank& broad, const PhaseBank& middle,
                const PhaseBank& narrow) {
        cursor = cursor == 0 ? 95 : cursor - 1;
        history[cursor] = x;
        history[cursor + 96] = x;
        level = history[cursor + kRadius];
        const double a = measure(broad, 8, edgeA);
        const double b = measure(middle, kHalf, edgeB);
        const double c = measure(narrow, kRadius, edgeC);
        double edge = 0.0;
        for (int i = 0; i < 32; ++i) edge += middle.edge[i] * history[cursor + kRadius - 16 + i];
        const double upper = max(a, max(b, c));
        variance += .045 * (edge * edge - variance);
        return .24 * sqrt(variance) + 1.003 * upper + .75 * (upper - min(a, min(b, c)));
    }
};
