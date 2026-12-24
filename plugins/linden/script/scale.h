// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A string scale is continuous between the observations, including across the
// break from wound to plain wire. No spectrum or note recording is stored.
double span(double key, double a, double b) { return clamp((key - a) / (b - a), 0.0, 1.0); }

double curve(double key, const Array<double, 9>& points) {
    const double x = clamp((key - 21.0) / 11.0, 0.0, 7.999999);
    const int i = toInt(x);
    return lerp(points[i], points[i + 1], x - i);
}

// Knots at A0, G#1, G2, F#3, F4, E5, D#6, D7 and C#8. Stiffness in
// millionths, contact time in microseconds, initial and late slopes in dB/s.
struct Scale {
    Array<double, 9> stiffness;
    Array<double, 9> stretch;
    Array<double, 9> contact;
    Array<double, 9> mobility;
    Array<double, 9> prompt;
    Array<double, 9> late;
    Array<double, 9> share;
    Array<double, 9> split;
    Array<double, 9> weight;
    Array<double, 6> soundboard;
    double knee = 100.0;
    double order = 3.0;
    double compression = 0.5;
    double slopeLow = 0.6;
    double slopeMid = 0.7;
    double slopeHigh = 1.6;
};

// Anchor the stretched scale to the tuning fork without tilting either end.
double offsetAt(int key, const Scale& scale) {
    const double correction = 1.0 - span(abs(key - 69), 0, 12);
    return curve(key, scale.stretch) - correction * curve(69, scale.stretch);
}

// Stiffness changes by a similar factor, not a fixed amount, from one
// treble key to the next. Interpolate on the scale used for the fit.
double bending(int key, const Scale& scale) {
    const double x = (key - 21.0) / 11.0;
    const int j = toInt(x);
    return scale.stiffness[j] * pow(scale.stiffness[j + 1] / scale.stiffness[j], x - j);
}

struct Scales {
    Scale concert = {{231, 97, 74, 165, 451, 1188, 3126, 8468, 23005},
                     {-17.9, -8.7, -3.2, -2.4, 0.1, 4.9, 10.4, 18.1, 51.6},
                     {204, 212, 215, 188, 133, 91, 79, 62, 48},
                     {1.22, 1.55, 2.1, 2.35, 2.62, 2.55, 2.35, 2.2, 2.1},
                     {4.15, 6.2, 12.6, 9.6, 15.6, 32, 45, 77, 115},
                     {1.43, 1.79, 3.4, 4.52, 3.8, 5.4, 5.6, 8.65, 12},
                     {-11, -11, -11, -9.3, -14, -23.5, -17.7, -19, -16.8},
                     {0.24, 0.70, 1.19, 1.31, 1.50, 1.92, 1.69, 1.87, 2.30},
                     {-2.2, -1.2, 0.1, -0.6, 0.7, 2.3, 0.9, -1.0, -5.9},
                     {1.2, -5.2, -2.0, .0, 3.2, 3.3},
                     99,
                     2.9,
                     0.59,
                     0.74,
                     0.685,
                     1.91};

    Scale parlour = {{384, 234, 203, 251, 612, 1930, 5675, 12879, 29122},
                     {-7, -1.7, 3.6, -2, 0, -1, -1, 3, 13},
                     {242, 224, 201, 164, 122, 102, 95, 74, 54},
                     {0.65, 1.15, 1.55, 1.95, 2.32, 1.81, 1.33, 1.26, 1.2},
                     {5.1, 7.7, 12, 35, 48, 47, 52, 107, 162},
                     {1.56, 2.1, 2.8, 4, 4.79, 8.6, 11.9, 23, 33},
                     {-10, -9, -11, -13.6, -14, -15, -14, -16, -19},
                     {3.3, 5.7, 4.0, 2.69, 3.59, 4.24, 5.71, 7.22, 8.87},
                     {-2.2, -0.6, 1.7, 3.3, 4.4, 4.4, 0.7, -2.9, -7},
                     {0.3, 1.2, -2.4, -0.8, 0, 1.2},
                     111,
                     3.2,
                     0.54,
                     0.43,
                     0.69,
                     1.40};

    Scale console = {{557, 289, 196, 279, 477, 1159, 3381, 12657, 28221},
                     {2.6, -2.7, -5.1, -1.7, 1.5, 5.2, 10.7, 15.2, 44.4},
                     {288, 278, 265, 214, 163, 126, 98, 72, 51},
                     {1.08, 1.22, 1.37, 1.53, 1.7, 1.75, 1.79, 1.8, 1.8},
                     {5.6, 6.4, 10.6, 12.8, 19.8, 32, 40, 63, 92},
                     {1.72, 2.0, 2.74, 4.5, 4.02, 5.1, 7.52, 9, 16},
                     {-8, -10, -10, -10, -13.7, -18, -11.5, -17, -15},
                     {0.47, 1.56, 2.65, 1.56, 1.25, 1.68, 1.86, 2.87, 3.1},
                     {-1.6, -0.7, 0.7, 0.8, 1.5, 0.5, -2.3, -6.7, -10},
                     {2.4, 3.8, 0.4, -0.9, -0.2, -1.1},
                     108,
                     2.9,
                     0.51,
                     0.45,
                     0.74,
                     1.7};
};

double strikePoint(double key, int model) {
    if (model == 2) return 0.111;
    if (model == 1) return 0.123 - 0.013 * span(key, 35, 85);
    return 0.125 - 0.012 * span(key, 54, 66) - 0.009 * span(key, 66, 93);
}

// A lightly damped mode of the case, relative to its resonant peak.
double resonance(double hz, double centre, double q) {
    const double offset = q * (hz / centre - centre / hz);
    return 1. / (1. + offset * offset);
}

// The rim and the first air resonances sit on a broad radiation pattern.
// Adjacent keys can excite the same one on different partials.
double radiation(const Scale& a, double hz, int model) {
    const Array<double, 6> centres = {145, 285, 540, 1200, 2400, 4600};
    const Array<double, 6> widths = {0.45, 0.45, 0.45, 0.60, 0.50, 0.60};
    const double rim = log2(hz / 109) / 0.25;
    double gain = 2.36 * exp(-0.5 * rim * rim);
    if (model == 0)
        gain += 5.1 * resonance(hz, 87, 3.9) + 5.9 * resonance(hz, 592, 4.8) -
                2.35 * resonance(hz, 153, 3.1);
    else if (model == 1)
        gain += 3.2 * resonance(hz, 284, 5.7) + 2.1 * resonance(hz, 485, 3.7) -
                3.4 * resonance(hz, 83, 3.1);
    else
        gain += 4.6 * resonance(hz, 117, 4.5) + 4.55 * resonance(hz, 202, 4.6) -
                3.4 * resonance(hz, 158, 4.3);
    for (int j = 0; j < 6; ++j) {
        const double position = log2(hz / centres[j]) / widths[j];
        gain += a.soundboard[j] * exp(-0.5 * position * position);
    }
    return dbToGain(gain) / sqrt(1.0 + pow(a.knee / hz, 2.0 * a.order));
}

constexpr int kPartials = 96;
constexpr int kModes = 176;

// Four bending waves, one for each edge of the plate. At a given
// frequency each path is a lossy line with a clamped end. Positive real
// admittance takes power out of the wire. The quadrature part changes
// the phase of the displacement at the bridge.
struct Bridge {
    double along = 0., across = 0., x = 0., y = 0.;
    double conductance = 0., susceptance = 0.;
    void place(int key, int model) {
        const double pos = span(key, 18, 111);
        // The wound strings end on a second bridge set farther into the board.
        const double wound = 1 - span(key, 33, 46 - model);
        x = .24 + .46 * pos + .08 * wound;
        y = .16 + .50 * pos + .19 * wound;
        const double size = model == 0 ? 1. : (model == 1 ? .787 : .838);
        // Distances in round trips per square root of Hz. A flexural
        // wave travels faster along the grain than across it.
        along = .32 * size * twoPi;
        across = .59 * size * twoPi;
    }
    void path(double phase, double r) {
        const double scale = .25 / (1 + r * r + 2 * r * cos(phase));
        conductance += (1 - r * r) * scale;
        susceptance += 2 * r * sin(phase) * scale;
    }
    void load(double hz) {
        const double root = sqrt(hz);
        const double loss = exp(-.001565 * root);
        conductance = 0.;
        susceptance = 0.;
        path(root * along * x, .68 * loss);
        path(root * along * (1 - x), .76 * loss);
        path(root * across * y, .81 * loss);
        path(root * across * (1 - y), .57 * loss);
    }
};

struct Wire {
    double ratio = 1.0;
    double radiationGain = 1.0;
    double phase = 0.0;
    double spread = 0.0;
    double phaseWidth = 0.0;
    double loss = 1.0;
    double detune = 1.0;
    double recoil = 0.0;
};

// The tiny departures from a smooth scale belong to a key and its strings.
// They stay there on repeated blows and are independent of the voice allocator.
struct Course {
    int count = 0;
    double pitch = 0.0;
    double pin = 0.0;
    double contact = 0.0;
    double mobility = 0.0;
    double startLoss = 0.0;
    double endLoss = 0.0;
    double coupling = 0.0;
    double separation = 0.0;
    double weight = 0.0;
    Array<Wire, kPartials> wire;

    void cut(const Scale& scale, int key, int model) {
        Random build;
        build.seed(key * 1117 + model * 5929 + 23);
        count = 0;
        const double base = mtof(key);
        const double b = bending(key, scale) * 0.000001;
        // Adjacent turns of wrapping slip on short bending waves. Preserve
        // the fit around the middle of the measured band.
        const double slip = (model == 0 ? .000061 : .000013) * (1. - span(key, 21, 40));
        pitch = offsetAt(key, scale);
        pin = build.bipolar() * (model == 1 ? 4.9 : (model == 2 ? 1.66 : 1.01));
        // The old action has a tighter tenor than treble. A low Character
        // setting gives the same scale with the plate evenly tensioned.
        if (model == 1)
            pin += 11.4 * span(key, 21, 40) - 22.6 * span(key, 57, 84) + 6.3 * span(key, 92, 109);
        pin *= span(abs(key - 69), 0, 3);
        contact = curve(key, scale.contact) * 0.000001 * (1 + 0.032 * build.bipolar());
        mobility = curve(key, scale.mobility);
        startLoss = curve(key, scale.prompt) * (1 + 0.093 * build.bipolar());
        endLoss = curve(key, scale.late);
        coupling = dbToGain(curve(key, scale.share));
        separation = curve(key, scale.split) * (1.0 + 0.24 * build.bipolar());
        weight = dbToGain(curve(key, scale.weight) + 0.46 * build.bipolar());
        const double slope = lerp(lerp(scale.slopeLow, scale.slopeMid, span(key, 30, 54)),
                                  scale.slopeHigh, span(key, 54, 78));
        Bridge board;
        board.place(key, model);
        const double bottom = span(key, 26, 47);
        const double high = span(key, 65, 84);
        const double openness =
            model == 0 ? .90 + .18 * bottom + .30 * high
                       : (model == 1 ? .37 + .15 * bottom : .34 + .23 * bottom + .30 * high);
        for (int i = 0; i < kPartials; ++i) {
            Wire& w = wire[i];
            const double n = i + 1.0;
            const double rigidity = b * (1. + 289. * slip) / (1. + n * n * slip);
            w.ratio = n * sqrt((1.0 + rigidity * n * n) / (1.0 + rigidity));
            const double f = base * w.ratio;
            if (f > 14500) break;
            const double mobilityRipple = build.bipolar();
            board.load(f);
            const double motion = 2. * (board.conductance - .80) / (board.conductance + .80);
            const double angle = atan(board.susceptance / board.conductance);
            const double mix = .56 + .44 * span(n, 1, 3);
            const double scatter =
                (i == 0 ? 1.1 : 3.8) * mobilityRipple + (model == 2 ? 1.86 : 3.19) * mix * motion;
            w.radiationGain = radiation(scale, f, model) * pow(n, -slope) * dbToGain(scatter);
            // Opposite bridge end, with a phase lag from the flexural wave.
            w.phase = pi * (i % 2) + (0.79 + 0.68 * span(f, 650, 2800)) * build.bipolar() -
                      1.4 * atan(f / 410) + .59 * angle;
            w.spread = openness * (0.19 + 0.32 * span(f, 200, 1250)) * build.bipolar();
            w.phaseWidth =
                openness * sin(f * 0.0061 + build.bipolar()) * (0.69 + 0.31 * span(f, 100, 900));
            const double loading = (1 - .53 * span(key, 46, 84)) * (model == 2 ? .823 : 1.);
            w.loss =
                exp((.91 * loading * mix) * motion + .10 * mobilityRipple + .12 * build.bipolar());
            if (model == 0)
                w.loss *= 1. + .58 * resonance(f, 194, 4.1) + .43 * resonance(f, 139, 5.1);
            w.detune = 1.0 + 0.21 * build.bipolar();
            w.recoil = .62 * angle + .38 * sin(f * 0.039 + n * 14.267 + key * 0.81);
            ++count;
        }
    }
};
