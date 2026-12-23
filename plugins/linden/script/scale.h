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

struct Scales {
    Scale concert = {{225, 86, 73, 156, 441, 1090, 3020, 7960, 20600},
                     {-19, -8, -3.7, -1.3, 0.0, 3.6, 10.4, 21, 45},
                     {204, 212, 215, 188, 133, 91, 79, 62, 48},
                     {1.22, 1.55, 2.1, 2.35, 2.62, 2.55, 2.35, 2.2, 2.1},
                     {4.8, 6.6, 11.7, 13.1, 18, 30, 49, 97, 151},
                     {1.56, 1.84, 2.9, 4.62, 3.98, 4.6, 5.6, 9.3, 13},
                     {-11, -11, -11, -12, -15, -21, -18, -22, -19},
                     {0.2, 0.6, 1.06, 1.41, 1.68, 2.10, 2.68, 4.25, 8.2},
                     {-2.2, -1.2, 0.1, -0.6, 0.7, 2.3, 0.9, -1.0, -5.9},
                     {1.2, -5.2, -2.0, 0.0, 3.2, 3.3},
                     99,
                     2.9,
                     0.59,
                     0.69,
                     0.60,
                     1.91};

    Scale parlour = {{430, 219, 211, 250, 604, 1740, 5180, 12900, 27000},
                     {-16, -2, 3, 1, 0, -1, 2, 7, 13},
                     {242, 224, 201, 164, 122, 102, 95, 74, 54},
                     {0.65, 1.15, 1.55, 1.95, 2.32, 1.81, 1.33, 1.26, 1.2},
                     {5.4, 8.6, 15, 38, 49, 44, 52, 112, 182},
                     {1.9, 2.3, 2.8, 4, 4.79, 8.6, 13.1, 26, 35},
                     {-10, -9, -11, -13.6, -14, -15, -14, -16, -19},
                     {1.3, 4.9, 5.0, 4.4, 4.9, 5.91, 7.3, 9.7, 13.5},
                     {-2.2, -0.6, 1.7, 3.3, 4.4, 4.4, 0.7, -2.9, -7},
                     {0.3, 1.2, -2.4, -0.8, 0, 1.2},
                     111,
                     3.2,
                     0.54,
                     0.43,
                     0.69,
                     1.40};

    Scale console = {{571, 258, 195, 276, 449, 1110, 3070, 11500, 26600},
                     {-3, -3, -4, -1.7, 1.0, 4.1, 10.1, 16, 37},
                     {288, 278, 265, 214, 163, 126, 98, 72, 51},
                     {1.08, 1.22, 1.37, 1.53, 1.7, 1.75, 1.79, 1.8, 1.8},
                     {6.2, 6.7, 11.8, 15, 22.6, 33, 45, 76, 121},
                     {1.79, 2.1, 2.6, 4, 4.15, 5.1, 7.8, 11, 20},
                     {-8.5, -10, -10, -11, -15, -16, -13, -20, -21},
                     {0.35, 1.0, 2.25, 1.72, 1.41, 1.91, 2.4, 3.5, 5.8},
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

// The low mode of the rim and six overlapping radiation bands. The
// frequency, not the partial index, determines which part of the board moves.
double radiation(const Scale& a, double hz) {
    const Array<double, 6> centres = {145, 285, 540, 1200, 2400, 4600};
    const Array<double, 6> widths = {0.45, 0.45, 0.45, 0.60, 0.50, 0.60};
    const double rim = log2(hz / 109) / 0.25;
    double gain = 2.36 * exp(-0.5 * rim * rim);
    for (int j = 0; j < 6; ++j) {
        const double position = log2(hz / centres[j]) / widths[j];
        gain += a.soundboard[j] * exp(-0.5 * position * position);
    }
    return dbToGain(gain) / sqrt(1.0 + pow(a.knee / hz, 2.0 * a.order));
}

constexpr int kPartials = 96;
constexpr int kModes = 176;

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
        const double b = curve(key, scale.stiffness) * 0.000001;
        pitch = offsetAt(key, scale);
        pin = build.bipolar() * (model == 1 ? 7.1 : (model == 2 ? 1.8 : 1.25));
        // The old action has a tighter tenor than treble. A low Character
        // setting gives the same scale with the plate evenly tensioned.
        if (model == 1)
            pin += 10.6 * span(key, 21, 40) - 22.8 * span(key, 58, 86) + 7.3 * span(key, 92, 109);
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
        const double openness = model == 0 ? 1.08 : (model == 1 ? 0.52 : 0.61);
        for (int i = 0; i < kPartials; ++i) {
            Wire& w = wire[i];
            const double n = i + 1.0;
            w.ratio = n * sqrt((1.0 + b * n * n) / (1.0 + b));
            const double f = base * w.ratio;
            if (f > 14500) break;
            const double mobilityRipple = build.bipolar();
            const double scatter = (i == 0 ? 1.3 : 4.7) * mobilityRipple;
            w.radiationGain = radiation(scale, f) * pow(n, -slope) * dbToGain(scatter);
            // Opposite bridge end, with a phase lag from the flexural wave.
            w.phase = pi * (i % 2) + (0.79 + 0.68 * span(f, 650, 2800)) * build.bipolar() -
                      1.4 * atan(f / 410);
            w.spread = openness * (0.19 + 0.32 * span(f, 200, 1250)) * build.bipolar();
            w.phaseWidth =
                openness * sin(f * 0.0061 + build.bipolar()) * (0.69 + 0.31 * span(f, 100, 900));
            w.loss = 1.0 + 0.24 * mobilityRipple + 0.12 * build.bipolar();
            w.detune = 1.0 + 0.21 * build.bipolar();
            w.recoil = sin(f * 0.039 + n * 14.267 + key * 0.81);
            ++count;
        }
    }
};
