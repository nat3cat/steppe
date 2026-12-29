// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Extra degrees of freedom of struck metal. They belong to Surface
// so all modes share one energy balance.

void impact(double weight) {
    if (kind == 3) {
        // During the blow, the part in contact with the mallet moves
        // as a heavier section of the ring. These short-lived modes
        // disappear before the main pair stop beating.
        pole(238.97, 0.238, 1.48, .355, .0);
        pole(1043.2, 0.296, 3.15, .361, .0);
        pole(962.3, 0.39, 1.08, .333, .0);
        pole(207.1, .061, 1.88, .37, .0);
        waves[2].time *= 0.71;
        waves[4].time *= 0.66;
        waves[0].projection = 0.21;
        waves[0].rise = 1.0 - exp(-dt / 0.012);
        waves[0].offset *= 1.18;
        waves[9].radiation *= 0.61;
    }
    if (kind != 1) return;
    // Long waves reach the outer ring first. At large deflections
    // more energy leaves the centre for the higher modes.
    blow = weight;
    const double load = sq(sq(weight));
    waves[0].time = 50.4 / (1.0 + 5.25 * load);
    const double strike = sq(load) / (0.146 + sq(load));
    const double middle = 4.0 * weight * (1.0 - weight);
    waves[1].time = 25.4 / (1.0 + 0.95 * sq(weight));
    for (int i = 0; i < count; ++i) {
        Wave& w = waves[i];
        const double f = w.pitch;
        const double high = sq(f) / (sq(f) + sq(721.0));
        w.time *= (1.0 - 0.22 * strike);
        w.projection = (0.23 + 0.28 * weight) / (1.0 + 3.84 * high);
        double lag = 0.009 + 0.19 * high;
        if (i == 0) {
            w.projection = 0.076 + 2.73 * weight * (1.0 - 0.66 * load);
            lag = 0.012 + 0.49 * sq(middle * weight) + 0.23 * weight;
        }
        if (i == 1 || i == 11 || i == 12) lag *= 0.47;
        if (i >= 11 && i <= 16) w.radiation *= 0.81;
        if (i >= 2 && i < 17) w.radiation *= 0.63 + 0.37 * load / (0.008 + load);
        if (i == 7) lag *= 0.73;
        if (i == 3 || i == 5 || i == 6 || i == 9) lag *= 1.45 + 0.51 * (1.0 - weight);
        if (i == 3) w.time *= 1.96 - 1.28 * load / (0.108 + load);
        if (i == 5 || i == 6) w.time *= 1.13 + 0.11 * middle;
        if (i == 7) w.time *= 1.51;
        if (i > 19) lag *= 0.82 + high;
        w.rise = 1.0 - exp(-dt / lag);
    }
    // Flexure while the head of the mallet still loads the
    // centre. The longer contact in a soft stroke damps the rim
    // and favours the mode just above the first octave.
    pole(295.38, 7.91, 0.53, .34, .0);
    pole(307.8 + 24.0 * weight, 0.55, 1.13, .427, .0);
    pole(261.7 - 16.48 * weight, 0.26, 1.02, .21, .0);
    pole(402.71, 0.37, 0.79, .449, .0);
    pole(568.54, 0.17, 0.74, .253, .0);
    for (int i = 30; i < count; ++i) {
        waves[i].pan *= 0.47;
        waves[i].offset *= 0.26;
    }
    // The blow also launches a packet of short flexural waves.
    // The first group dies with the contact. The last seven
    // resolve more slowly as they travel across the metal.
    pole(340.84, 1.83, 1.79, .321, .0);
    pole(451.67, 1.91, 0.85, .246, .0);
    pole(484.73, 2.29, 0.43, .553, .0);
    pole(671.64, 0.96, 1.09, .812, .0);
    pole(771.91, 1.12, 0.97, .639, .0);
    pole(1253.2, 1.89, 0.92, .426, .0);
    pole(682.4, 8.4, 0.54, .267, .0);
    pole(1153.68, 9.4, 0.55, .224, .0);
    pole(1555.3, 6.6, 0.41, .151, .0);
    pole(838.34, 7.49, 0.73, .172, .0);
    pole(1334.9, 10.63, 0.74, .314, .0);
    pole(1357.2, 9.83, 0.69, .295, .0);
    pole(698.8, 7.21, 0.57, .413, .0);
    for (int i = 35; i < count; ++i) {
        waves[i].rise = 1.0 - exp(-dt / ((i < 41 ? 0.008 : 0.089) + 0.000012 * waves[i].pitch));
        waves[i].projection = 0.27;
    }
}

double beat(int a, int b) const {
    const Wave& first = waves[a];
    const Wave& next = waves[b];
    return first.x * next.x + first.y * next.y;
}

void deform() {
    // Two close modes stretch the shell slowly at their difference
    // frequency. Orthogonal ripples see opposite changes in stiffness.
    const double along = beat(5, 6) + 0.41 * beat(2, 3);
    const double sway = beat(9, 10) + 0.82 * beat(4, 5);
    const double follow = 1.0 - exp(-254.0 * dt * kHop);
    warp += follow * (along / (0.0036 + abs(along)) - warp);
    twist += follow * (sway / (0.0037 + abs(sway)) - twist);
}

double deflection(int i) const {
    // The centre and its first overtone follow the shallow
    // bowl as it flexes. The stiff rim moves much less.
    double depth = 0.0;
    if (i < 2) depth = 1.0;
    if (i == 6 || i == 7) depth = 0.11;
    if (i == 3) depth = 0.14;
    if (i >= 35) depth = 1.71 * waves[i].skew;
    const double shimmer = i < 2 ? 0.0 : (i < 8 ? 0.54 : 1.0);
    const double stretch = 0.7 * shimmer * (waves[i].skew * warp + waves[i].spread * twist);
    return 1.0 + buckle * (stretch - depth);
}

// Long waves escape even a soft tip. The harder centre of the
// mallet only engages the short waves as the felt compresses.
double hammer(int i, double hardness, double footprint) const {
    const double load = sq(sq(blow));
    const double push = load / (0.257 + load);
    const double rim = clamp(0.46 * hardness + 1.08 * push, 0.0, 1.0);
    const double crown = 0.38 + 0.62 * rim;
    const double soft = 1.0 - rim;
    const double field = 0.12 + 1.18 * rim;
    if (i == 0) return (1.73 - 0.86 * rim) / (0.45 + 0.55 * footprint);
    if (i == 1) return 1.49;
    if (i == 2) return field * 1.43;
    if (i == 3) return field * (1.39 + 0.55 * soft);
    if (i == 4 || i == 6) return field * (1.58 + 0.41 * soft);
    if (i == 5) return field * (1.47 + 0.35 * soft);
    if (i == 7) return field * (0.76 + 0.5 * rim);
    if (i == 9 || i == 10) return field * 1.42;
    if (i <= 16) return field * (0.48 + 3.02 * soft * rim) * (i == 11 ? 0.45 : 1.0);
    if (i < 30) return field * (0.68 + 2.24 * sq(rim)) * (i > 23 ? 0.18 : 1.0);
    if (i >= 35) return 1.62 * rim * crown;
    const double centre = 0.31 + 0.69 * footprint;
    if (i == 30) return 1.06 * sq(soft) / centre;
    if (i == 31) return (0.58 + 1.73 * rim) / centre;
    return sq(crown) * (0.59 + 1.54 * rim) / centre;
}
