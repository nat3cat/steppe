// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double finiteSample(double x) { return isFinite(x) ? x : 0.0; }

// Two cascaded Butterworth sections make a fourth-order Linkwitz-Riley
// low pass. Its matching high pass is the difference between that and
// the first section's all-pass, so the two always sum to the same phase.
struct Section {
    double a = 0.0, b = 0.0;
    double low = 0.0;
    double run(double x, double g, double inv) {
        const double band = (a + g * (x - b)) * inv;
        low = b + g * band;
        a = 2.0 * band - a;
        b = 2.0 * low - b;
        return x - 2.8284271247461903 * band;
    }
};

struct Split {
    Section first, second;
    double low = 0.0;
    double run(double x, double g, double inv) {
        const double all = first.run(x, g, inv);
        second.run(first.low, g, inv);
        low = second.low;
        return all - low;
    }
};

struct Voice {
    Split lower, upper;
    Section bassPhase, refLower, refUpper;
};

struct Crossover : Module {
    static constexpr ModuleInfo info = {
        .name = "Crossover",
        .id = "com.suppleaudio.rack.crossover",
        .vendor = "Supple Audio",
        .description =
            "Split three bands with a flat sum and match a parallel path to their phase.",
        .tags = {"filter", "multiband", "crossover", "eq"}};

    Param lowCut =
        frequency("Low Cut", 20, 18000, 200)
            .smoothed(8)
            .help("First split in Hz, 24 dB per octave. The lower knob sets the bass edge.");
    Param highCut =
        frequency("High Cut", 20, 18000, 2400)
            .smoothed(8)
            .help("Second split in Hz. The higher frequency always sets the treble edge.");
    Input in =
        audioIn("In").help("Audio to split. Add Low, Mid and High at unity for a flat response.");
    Input ref = audioIn("Ref").help("Optional second signal to phase match. Follows In if empty.");
    Output low = audioOut("Low").help("Below the first split, phase matched through the second.");
    Output mid = audioOut("Mid").help("Between the two splits.");
    Output high = audioOut("High").help("Above both splits.");
    Output aligned =
        audioOut("Aligned").help("Ref with the phase of the three bands added together.");

    Array<Voice, 16> voices;

    void process(int frames) {
        const double sr = sampleRate();
        const bool external = ref.connected();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const double a = lowCut.at(i, c), b = highCut.at(i, c);
                const double g = tan(pi * min(min(a, b) / sr, 0.45));
                const double h = tan(pi * min(max(a, b) / sr, 0.45));
                const double ig = 1.0 / (1.0 + g * (g + 1.4142135623730951));
                const double ih = 1.0 / (1.0 + h * (h + 1.4142135623730951));
                const double x = finiteSample(in[c][i]);
                const double rest = v.lower.run(x, g, ig);
                low[c][i] = v.bassPhase.run(v.lower.low, h, ih);
                high[c][i] = v.upper.run(rest, h, ih);
                mid[c][i] = v.upper.low;
                const double parallel =
                    v.refLower.run(external ? finiteSample(ref[c][i]) : x, g, ig);
                aligned[c][i] = v.refUpper.run(parallel, h, ih);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Protect the sub").set(lowCut, 80).set(highCut, 900);
        p.add("Vocal presence").set(lowCut, 1400).set(highCut, 6500);
    }
};
