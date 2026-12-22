// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The partials of a piano's string: decaying phasors, kHalf to a group.
// Included in a script's namespace, after kHalf.

// One partial (or one string's share of it): its state and its step.
struct Ph {
    double re = 0.0;
    double im = 0.0;
    double c = 1.0;  // the step now: r cos w, r sin w (with any pitch change)
    double s = 0.0;
    double cb = 1.0;  // the step at the note's own pitch
    double sb = 0.0;
    double th = 0.0;  // w, radians a sample

    // From an amplitude and a phase, turning w and falling to r each sample.
    void start(double amplitude, double w, double r, double phase) {
        re = amplitude * cos(phase);
        im = amplitude * sin(phase);
        cb = r * cos(w);
        sb = r * sin(w);
        c = cb;
        s = sb;
        th = w;
    }
};

// The steps of the first `count` phasors for a pitch change eps: a small
// change by series (wobble), a large one exactly (a bend).
void retune(Array<Ph, kHalf>& ps, int count, double eps) {
    int k = 0;
    const bool exact = abs(eps) > 0.004;
    for (Ph& p : ps) {
        if (k == count) break;
        ++k;
        const double d = p.th * eps;
        double cd = 0.0;
        double sd = 0.0;
        if (exact) {
            cd = cos(d);
            sd = sin(d);
        } else {
            const double d2 = d * d;
            cd = 1.0 - 0.5 * d2 + d2 * d2 / 24.0;
            sd = d * (1.0 - d2 / 6.0 + d2 * d2 / 120.0);
        }
        p.c = p.cb * cd - p.sb * sd;
        p.s = p.sb * cd + p.cb * sd;
    }
}

// The energy of the first `count` phasors, without those below thr2 (an
// amplitude squared).
double energyOver(const Array<Ph, kHalf>& ps, int count, double thr2) {
    double e = 0.0;
    int k = 0;
    for (const Ph& p : ps) {
        if (k == count) break;
        ++k;
        const double a2 = p.re * p.re + p.im * p.im;
        if (a2 >= thr2) e += a2;
    }
    return e;
}

// Drops the phasors below thr2; how many are left.
int cull(Array<Ph, kHalf>& ps, int count, double thr2) {
    int n = count;
    int j = 0;
    while (j < n) {
        const double a2 = ps[j].re * ps[j].re + ps[j].im * ps[j].im;
        if (a2 < thr2) {
            ps[j] = ps[n - 1];
            --n;
        } else {
            ++j;
        }
    }
    return n;
}
