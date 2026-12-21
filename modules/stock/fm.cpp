// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Operator {
    Trigger edge;
    Oversampler filter;
    bool highRate = false;
    double phase = 0.0;
    double feedback1 = 0.0, feedback2 = 0.0;
    double lastMod = 0.0, lastCos = 1.0, right = 0.0;

    // The sine sweeps an arc between two phase samples. Integrate it
    // analytically against the two halves of a triangular window. This
    // attenuates foldback at the native rate, even on a reverse sweep.
    double integrate(double step, double modulation, double amount) {
        const double offset = modulation + amount * (feedback1 + feedback2) * 0.5;
        const double arc = twoPi * step + (offset - lastMod);
        phase += step;
        phase -= floor(phase);
        const double angle = twoPi * phase + offset;
        const double y = sin(angle);
        const double x = cos(angle);
        double left = 0.0, next = 0.0;
        if (abs(arc) < 0.001) {
            // The closed form divides by arc squared near a stationary point.
            left = 0.5 * feedback1 + arc * (lastCos / 6.0 - arc * feedback1 / 24.0);
            next = 0.5 * y - arc * (x / 6.0 + arc * y / 24.0);
        } else {
            const double slope = (y - feedback1) / arc;
            left = (lastCos - slope) / arc;
            next = (slope - x) / arc;
        }
        const double sample = right + left;
        right = next;
        feedback2 = feedback1;
        feedback1 = y;
        lastMod = offset;
        lastCos = x;
        return sample;
    }

    double render(double step, double modulation, double amount, bool useFilter) {
        if (highRate != useFilter) {
            filter.clear();
            highRate = useFilter;
        }
        if (!useFilter) return integrate(step, modulation, amount);
        filter.up(modulation);
        for (int k = 0; k < 4; ++k) {
            const double m = filter.sample(k);
            const double sample = integrate(step * 0.25, m, amount);
            filter.set(k, sample);
        }
        return filter.down();
    }
};

struct Fm : Module {
    static constexpr ModuleInfo info = {
        .name = "FM Operator",
        .id = "com.suppleaudio.rack.fm",
        .vendor = "Supple Audio",
        .description =
            "Shape one sine with another and chain operators into your own FM algorithms.",
        .tags = {"oscillator", "fm", "phase", "feedback"}};

    Param times = integer("Times", 1, 32, 1)
                      .in("Ratio")
                      .help("Multiply the pitched oscillator by this whole number.");
    Param divide =
        integer("Divide", 1, 16, 1).in("Ratio").help("Divide the frequency after multiplication.");
    Param fine =
        cents("Fine", -100, 100, 0).in("Ratio").help("Detune the ratio in cents for slow beating.");
    Param index = continuous("Index", 0, 16, 2)
                      .curved(Curve::Pow, 2)
                      .smoothed(3)
                      .in("Shape")
                      .help("Radians of phase shift at 1 on Mod. Raise it for more sidebands.");
    Param feedback =
        percent("Feedback", 0, -100, 100)
            .smoothed(3)
            .in("Shape")
            .help("Feed up to two radians of the previous sine back into its own phase.");
    Param level = percent("Level", 100)
                      .smoothed(4)
                      .in("Output")
                      .help("Output gain after feedback, independent of Tap.");
    Param oversample =
        toggle("4x", false)
            .in("Output")
            .help(
                "Run the operator at four times the sample rate to reduce aliases at high index.");

    Input pitch = pitchIn("Pitch").help("Octaves from C4 before applying the ratio.");
    Input phase =
        phaseIn("Phase").help("Read an external carrier ramp instead of Pitch, ratio and Reset.");
    Input reset = gateIn("Reset").help("A rising edge returns the internal carrier to phase zero.");
    Input mod = audioIn("Mod").help(
        "Phase modulator. Try the Out of another operator with a moving Level.");
    Input amp =
        unipolarIn("Amp").normal(1.0).help("Envelope for Out, normally 1. Tap keeps running.");
    Output out = audioOut("Out").help("Operator after Level and Amp. Use as audio or a modulator.");
    Output tap =
        audioOut("Tap").help("The modulated sine before Level and Amp, for a parallel path.");

    Array<Operator, 16> voices;

    void prepare() {
        for (int c = 0; c < 16; ++c) voices[c].filter.prepare(4);
    }

    void process(int frames) {
        const double concert = 261.6255653005986 / sampleRate();
        const bool driven = phase.connected();
        const bool highRate = oversample.on();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool restart = v.edge.rose(reset[c][i]);
                double step = 0.0;
                if (driven || restart) {
                    const double distance = (driven ? phase[c][i] : 0.0) - v.phase;
                    step = distance - round(distance);
                } else {
                    const double oct = pitch[c][i] + fine.at(i, c) / 1200.0;
                    const double scale = round(times.at(i, c)) / round(divide.at(i, c));
                    step = min(0.48, concert * scale * exp2(clamp(oct, -24.0, 16.0)));
                }
                const double shift = index.at(i, c) * clamp(mod[c][i], -16.0, 16.0);
                const double y = v.render(step, shift, 2.0 * feedback.at(i, c), highRate);
                tap[c][i] = y;
                out[c][i] = y * level.at(i, c) * clamp(amp[c][i], 0.0, 1.0);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Soft saw").set(feedback, 36);
        p.add("Glass modulator").set(times, 7).set(divide, 2).set(fine, 4).set(level, 60);
        p.add("Reed carrier").set(feedback, -16).set(index, 3.5);
    }
};
