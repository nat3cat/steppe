// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double finiteSample(double x) { return isFinite(x) ? x : 0.0; }

// A normalised first-order all-pass is an orthogonal map of the arriving
// sample and a stored value. Even fast sweeps conserve their combined energy.
struct Chain {
    Array<double, 8> memory;
    double stage(int j, double x, double g) {
        const double a = (g - 1.0) / (1.0 + g);
        const double b = 2.0 * sqrt(g) / (1.0 + g);
        const double z = memory[j];
        memory[j] = b * x - a * z;
        return a * x + b * z;
    }
};

struct PhaseStage : Module {
    static constexpr ModuleInfo info = {
        .name = "Phase Ladder",
        .id = "com.suppleaudio.rack.phasestage",
        .vendor = "Supple Audio",
        .description = "Tap an all-pass chain or scan a moving pattern of one to four notches.",
        .tags = {"filter", "phaser", "allpass", "notch"}};

    Param center = frequency("Center", 20, 16000, 900)
                       .smoothed(6)
                       .help("Center frequency in Hz. Patch an LFO here to sweep the notches.");
    Param spread = octaves("Spread", 0, 8, 3)
                       .smoothed(6)
                       .help("Octaves between the outer stages. Zero tunes them all together.");
    Param scan =
        percent("Scan", 50)
            .smoothed(6)
            .help("Crossfade the wet tap from two stages to four at 50% and eight at 100%.");

    Input in = audioIn("In").help("Signal for all eight stages.");
    Input pitch = pitchIn("Pitch").help("Move the center by one octave per unit.");
    Output pair = audioOut("Pair").help("Two stages. Mix equally with In for a notch at Center.");
    Output four = audioOut("Four").help("Four stages. Try a little feedback to In through a VCA.");
    Output eight =
        audioOut("Eight").help("Eight stages. Feed the next chain here for deeper sweeps.");
    Output plus = audioOut("Plus").help("Half In plus half the scanned tap for moving notches.");
    Output minus = audioOut("Minus").help("The complementary peaks. Plus and Minus sum to In.");

    Array<Chain, 16> chains;

    void process(int frames) {
        const double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            Chain& chain = chains[c];
            for (int i = 0; i < frames; ++i) {
                const double hz =
                    center.at(i, c) * exp2(clamp(finiteSample(pitch[c][i]), -16.0, 16.0));
                const double g = tan(pi * clamp(hz / sr, 8.0 / sr, 0.45));
                const double step = exp2(spread.at(i, c) / 8.0);
                const double x = finiteSample(in[c][i]);
                double y = x, distance = 1.0;
                double two = 0.0, middle = 0.0;
                for (int j = 0; j < 4; ++j) {
                    distance *= step;
                    y = chain.stage(2 * j, y, g / distance);
                    y = chain.stage(2 * j + 1, y, g * distance);
                    if (j == 0) two = y;
                    if (j == 1) middle = y;
                }
                pair[c][i] = two;
                four[c][i] = middle;
                eight[c][i] = y;
                const double t = 2.0 * scan.at(i, c);
                const double wet = t < 1.0 ? lerp(two, middle, t) : lerp(middle, y, t - 1.0);
                plus[c][i] = 0.5 * (x + wet);
                minus[c][i] = 0.5 * (x - wet);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Wah notch").set(center, 1400).set(spread, 0).set(scan, 0);
        p.add("Wide ripple").set(center, 650).set(spread, 5.5).set(scan, 100);
    }
};
