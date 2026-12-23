// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Six mechanical resonances and the piston share a voice coil. A motion
// gives velocity = free velocity + b * current. The returned voltage is
// proportional to that same velocity. Solve all seven with the coil in
// place, including the instantaneous term of its inductance.
struct Driver {
    Array<Mode, 7> mode;
    Array<double, 7> back;
    double radius = .109, low = 0., high = 0., damping = 0., coupling = 0.;
    double resistance = 0., scale = 0., num = 0., den = 0., ge = 0., shade = 0.;
    double lastType = -1., lastEdge = -1., lastBrake = -1.;
    void size(int box, double rate) {
        const Array<double, 4> r = {.085, .109, .132, .168};
        const Array<double, 4> piston = {134., 91., 116., 52.};
        const Array<double, 4> loss = {2.6, 3.1, 3.7, 2.85};
        const Array<double, 4> wood = {442., 278., 203., 167.};
        const Array<double, 4> paper = {871., 654., 418., 322.};
        const Array<double, 4> shoulder = {1610., 1260., 893., 730.};
        const Array<double, 4> rim = {2730., 2180., 1790., 1380.};
        const Array<double, 4> cap = {4260., 3410., 2890., 2110.};
        const Array<double, 4> fold = {6930., 5140., 4490., 3570.};
        radius = r[box];
        scale = cap[box];
        mode[0].tune(piston[box], loss[box], rate);
        mode[1].tune(wood[box], 3.7, rate);
        mode[2].tune(paper[box], 2.1, rate);
        mode[3].tune(shoulder[box], 3.4, rate);
        mode[4].tune(rim[box], 4.6, rate);
        mode[5].tune(cap[box], 3.8, rate);
        mode[6].tune(fold[box], 5.8, rate);
        const Array<double, 4> load = {1.32, 1.01, .81, 1.18};
        back[0] = load[box];
        back[1] = .042;
        back[2] = .063;
        back[3] = .035;
        back[4] = .025;
        back[5] = .027;
        back[6] = .023;
        coupling = 0.;
        for (int k = 0; k < 7; ++k) coupling += back[k] * mode[k].b;
        high = bilinear(scale * .46, rate);
        damping = bilinear(scale * 1.37, rate);
    }
    void tune(int box, double brake, double edge, double breakup, double rate) {
        shade = breakup;
        if (lastType == box && lastEdge == edge && lastBrake == brake) return;
        if (lastType != box) size(box, rate);
        lastType = box;
        lastEdge = edge;
        lastBrake = brake;
        resistance = 1. + 2.9 * (1. - brake);
        ge = tan(pi * min(.42, scale * (.38 + 1.59 * edge) / rate));
        low = bilinear(scale * (.88 + 1.52 * edge), rate);
        num = ge * resistance;
        den = 1. / (1. + ge * (resistance + coupling));
    }
};

void radiate(double paper, double focus, double top, const Array<double, 7>& band, double w,
             Array<double, 4>& source) {
    // Signed mode shapes. A rim that stays still as the cap moves
    // can move against the cap in the next bending mode.
    source[0] = paper + w * (7.6 * focus + 2.3 * top + 1.55 * band[3] - 1.9 * band[4] +
                             9.4 * band[5] + 7.7 * band[6]);
    source[1] = paper + w * (3.7 * focus - .38 * top + .53 * band[3] + 4.2 * band[4] +
                             3.25 * band[5] - 1.34 * band[6]);
    source[2] = paper + w * (.84 * focus - .51 * top + 1.4 * band[3] + .42 * band[4] -
                             .91 * band[5] + .68 * band[6]);
    source[3] = paper + w * (-.76 * focus - .19 * top - .53 * band[3] + .71 * band[4] +
                             .28 * band[5] - .29 * band[6]);
}

struct Motor {
    Array<Motion, 7> modes;
    Array<double, 4> source;
    Capacitor outer, inner, ceiling;
    double coil = 0., excursion = 0.;
    void run(double x, const Driver& d) {
        double emf = 0.;
        for (int j = 0; j < 7; ++j) emf += d.back[j] * modes[j].offset(d.mode[j]);
        const double current = (coil + d.num * x - d.ge * emf) * d.den;
        coil = 2. * current - coil;
        excursion = modes[0].positionNow(current, d.mode[0]);
        const double piston =
            current - excursion - d.mode[0].loss * modes[0].step(current, d.mode[0]);
        Array<double, 7> band;
        for (int j = 1; j < 7; ++j) band[j] = modes[j].step(current, d.mode[j]) * d.mode[j].loss;
        const double paper = ceiling.low(piston + .41 * band[1] - .38 * band[2], d.low);
        const double focus = outer.high(paper, d.high);
        const double top = inner.high(paper, d.damping);
        radiate(paper, focus, top, band, d.shade, source);
    }
};
