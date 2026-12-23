// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Complementary, linear-phase crossover with a fixed centre tap.
// T(n) is a symmetric triangle, the autocorrelation of n equal taps.
// T(2n) = T(n) cos²(n w/2). Subtract just enough of the wider triangle
// to cancel the quadratic term of T(n) at DC. The residue then has
// four zeros at DC, including between two integer lengths.
struct SplitLaw {
    int size = 1, centre = 2;
    double rate = 48000., previous = -1.;
    Array<double, 4> weight;
    void prepare(double sr, double lowest) {
        rate = sr;
        centre = 2 * (ceilToInt(.59 * rate / lowest) + 2);
    }
    double terms(int i, int n, double w) {
        const double f = sin(n * w);
        const double r = 1. / (n * n);
        const double correction = (1. - r) / 3.;
        weight[i] = r * (1. + correction);
        weight[i + 1] = -.25 * r * correction;
        const double a = f / sin(w);
        return a * a * r * (1. + correction * f * f);
    }
    void set(double hz) {
        if (previous == hz) return;
        previous = hz;
        const double f = clamp(hz / rate, 1. / centre, .24);
        // The half-amplitude frequency in cycles per sample approaches
        // .51868/n. Test the actual discrete responses either side of it.
        const double w = pi * f;
        size = clamp(floorToInt(.51867989089 / f), 1, idiv(centre, 2) - 2);
        double a = terms(0, size, w);
        double b = terms(2, size + 1, w);
        if (b > .5) {
            ++size;
            a = terms(0, size, w);
            b = terms(2, size + 1, w);
        }
        const double mix = clamp((a - .5) / max(1.e-12, a - b), 0., 1.);
        weight[0] *= 1. - mix;
        weight[1] *= 1. - mix;
        weight[2] *= mix;
        weight[3] *= mix;
    }
};

// Second differences of the twice-integrated input give a whole
// triangle in three reads. Start the integrals again every turn of
// the ring. The preceding turn shares the new origin after subtracting
// the old value and tangent. No unbounded sums, even on DC.
struct Splitter {
    Buffer<double> curve, raw;
    double sum = 0., integral = 0., base = 0., slope = 0.;
    int length = 0, head = 0;
    double low = 0., high = 0.;
    void prepare(const SplitLaw& s) {
        length = 2 * s.centre + 4;
        curve.resize(length);
        raw.resize(length);
    }
    double value(int i) const {
        if (i >= 0) return curve[i];
        return curve[i + length] - base - (i + 1) * slope;
    }
    double box(int p, int n, double centre) const {
        return value(p + n) + value(p - n) - 2. * centre;
    }
    void push(double x, const SplitLaw& s) {
        sum += x;
        integral += sum;
        raw[head] = x;
        curve[head] = integral;
        const int p = head - s.centre - 1;
        const double q = value(p);
        const int n = s.size;
        low = s.weight[0] * box(p, n, q) + s.weight[1] * box(p, 2 * n, q) +
              s.weight[2] * box(p, n + 1, q) + s.weight[3] * box(p, 2 * n + 2, q);
        const int k = head - s.centre;
        high = raw[k < 0 ? k + length : k] - low;
        ++head;
        if (head == length) {
            slope = sum;
            base = integral;
            head = 0;
            sum = 0.;
            integral = 0.;
        }
    }
};
