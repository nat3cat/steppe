// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double finiteSample(double x) { return isFinite(x) ? x : 0.0; }

// Two strings of all-pass sections, with alternating corner frequencies.
// Their phase difference stays close to a quarter cycle. Rotating this
// pair translates frequencies in Hz rather than multiplying their ratios.
struct Analytic {
    Array<double, 24> memory;
    Trigger reset;
    double phase = 0.0;

    double rotate(int j, double x, double pole) {
        const double y = pole * x + memory[j];
        memory[j] = x - pole * y;
        return y;
    }
};

struct Sideband : Module {
    static constexpr ModuleInfo info = {
        .name = "Sideband",
        .id = "com.suppleaudio.rack.sideband",
        .vendor = "Supple Audio",
        .description = "Shift each partial by the same number of hertz and take both sidebands.",
        .tags = {"filter", "frequency", "shifter", "quadrature"}};

    Param shift =
        frequency("Shift", 0.02, 12000, 7)
            .smoothed(8)
            .help("Frequency offset in Hz at Speed 1. Try 0.2 for motion or 130 for bells.");
    Param angle = degrees("Angle", -180, 180, 0)
                      .smoothed(5)
                      .help("Rotate by this many extra degrees, including with an external Phase.");

    Input in = audioIn("In").help("Audio to shift. Leave room below Nyquist for an upward shift.");
    Input speed = cvIn("Speed").normal(1.0).help(
        "Multiplies Shift. Defaults to 1. Zero stops the rotation, negative reverses it.");
    Input phase = phaseIn("Phase").help("External 0 to 1 phase replaces Shift, Speed and Reset.");
    Input reset = gateIn("Reset").help("A rising edge restarts the internal rotation at zero.");
    Output up = audioOut("Up").help("Upper sideband at positive Speed.");
    Output down =
        audioOut("Down").help("Lower sideband. Frequencies crossing zero reflect upward.");
    Output ring = audioOut("Ring").help("Both sidebands together at half level.");
    Output real = audioOut("I").help("Unity-gain phase reference. Use for parallel blends.");
    Output quad = audioOut("Q").help("Quarter cycle behind I over the audio band.");
    Output cycle = phaseOut("Cycle").help("Phase in use, including Angle, wrapped from 0 to 1.");

    Array<double, 24> poles;
    Array<Analytic, 16> voices;

    void polePair(int j, double center, double offset) {
        const double spread = exp(offset);
        const double lower = center / spread, upper = center * spread;
        poles[11 - j] = (lower - 1.0) / (lower + 1.0);
        poles[12 + j] = (upper - 1.0) / (upper + 1.0);
    }

    void prepare() {
        // Log offsets from an equal-ripple phase fit. For each pole at
        // exp(u) the lag at exp(x) is 2 atan(exp(x-u)). Solve for alternating
        // extrema of the lag difference about pi/2 over 16 Hz to 0.49 fs
        // at 384 kHz. Mirror the offsets, then shift the design at lower
        // rates to keep the lowest corner out of sub-Hz territory.
        const double center =
            sqrt(tan(pi * 16.0 / 384000.0) * tan(pi * 0.49)) * max(1.0, 192000.0 / sampleRate());
        polePair(0, center, 0.287240513857492);
        polePair(1, center, 0.861723378331245);
        polePair(2, center, 1.43621445594971);
        polePair(3, center, 2.01073221085041);
        polePair(4, center, 2.58533438032424);
        polePair(5, center, 3.16020303729871);
        polePair(6, center, 3.73591335968759);
        polePair(7, center, 4.31428803567505);
        polePair(8, center, 4.90115895437437);
        polePair(9, center, 5.51577221477069);
        polePair(10, center, 6.22858952595095);
        polePair(11, center, 7.43432151204216);
    }

    void process(int frames) {
        const double sr = sampleRate();
        const bool external = phase.connected();
        for (int c = 0; c < channels(); ++c) {
            Analytic& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                double a = finiteSample(in[c][i]), b = a;
                for (int j = 0; j < 24; j += 2) {
                    b = v.rotate(j, b, poles[j]);
                    a = v.rotate(j + 1, a, poles[j + 1]);
                }
                if (v.reset.rose(reset[c][i])) v.phase = 0.0;
                if (external) {
                    const double p = finiteSample(phase[c][i]);
                    v.phase = p - floor(p);
                }
                const double turns = v.phase + angle.at(i, c) / 360.0;
                const double p = turns - floor(turns);
                const double x = a * cos(twoPi * p), y = b * sin(twoPi * p);
                up[c][i] = x - y;
                down[c][i] = x + y;
                ring[c][i] = x;
                real[c][i] = a;
                quad[c][i] = b;
                cycle[c][i] = p;
                if (!external) {
                    v.phase += clamp(shift.at(i, c) * finiteSample(speed[c][i]) / sr, -0.45, 0.45);
                    v.phase -= floor(v.phase);
                }
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Slow orbit").set(shift, 0.27);
        p.add("Beating strings").set(shift, 3.6).set(angle, 90);
        p.add("Bronze").set(shift, 137);
    }
};
