// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Diffuser : Module {
    static constexpr ModuleInfo info = {
        .name = "Diffuser",
        .id = "com.suppleaudio.rack.diffuser",
        .vendor = "Supple Audio",
        .description =
            "Scatter attacks through four all-pass sections and tap the cascade as it grows.",
        .tags = {"space", "allpass", "diffusion", "reverb"}};

    Param size = percent("Size", 100, 20, 200)
                     .smoothed(30)
                     .help("Scale all four paths. At 100% they total 28.6 ms.");
    Param density =
        percent("Density", 57, -84, 84)
            .smoothed(15)
            .help("Reflection strength. Zero gives pure delays. Negative flips the reflections.");
    Param drift = milliseconds("Drift", 0, 0.6, 0)
                      .smoothed(24)
                      .help("Delay modulation in ms. Each stage and channel moves separately.");
    Param speed = frequency("Speed", 0.04, 6, 0.32).smoothed(24).help("Base drift rate in Hz.");
    Input in = audioIn("In").help("Audio in, one independent cascade per channel.");
    Output out = audioOut("Deep").help("All four sections in series.");
    Output middle = audioOut("Mid").help("After two sections for a smaller room.");
    Output first = audioOut("First").help("First section alone, useful inside feedback loops.");

    struct Section {
        DelayLine line;
        double phase = 0.0;

        double pass(double x, double delay, double g, double b) {
            // Rotate input and returning sample together. At fixed integer
            // lengths even a moving coefficient conserves signal energy.
            double y = line.read(delay - 1.0);
            line.push(b * x - g * y);
            return g * x + b * y;
        }
    };

    struct Lane {
        Array<Section, 4> stage;
    };

    Array<Lane, 16> lanes;
    Array<double, 4> distance;

    void prepare() {
        distance[0] = 149.0;
        distance[1] = 271.0;
        distance[2] = 389.0;
        distance[3] = 563.0;
        for (int c = 0; c < 16; ++c) {
            for (int j = 0; j < 4; ++j) {
                auto& stage = lanes[c].stage[j];
                stage.phase = (c * 0.271 + j * 0.313);
                stage.phase -= floor(stage.phase);
                double longest = distance[j] / 24000.0 + 0.0006;
                stage.line.prepare(ceilToInt(sampleRate() * longest));
            }
        }
    }

    void process(int frames) {
        double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            for (int i = 0; i < frames; ++i) {
                double x = in[c][i];
                double scale = size.at(i, c) * sr / 48000.0;
                double g = density.at(i, c);
                double b = sqrt(1.0 - g * g);
                double amount = drift.at(i, c) * 0.001 * sr;
                double step = speed.at(i, c) / sr;
                for (int j = 0; j < 4; ++j) {
                    auto& stage = lanes[c].stage[j];
                    double d = scale * distance[j];
                    if (amount > 0.0) d += min(d * 0.3, amount) * sin(twoPi * stage.phase);
                    stage.phase += step * (1.0 + 0.137 * j);
                    if (stage.phase >= 1.0) stage.phase -= 1.0;
                    x = stage.pass(x, d, g, b);
                    g = -g;
                    if (j == 0) first[c][i] = x;
                    if (j == 1) middle[c][i] = x;
                }
                out[c][i] = x;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Narrow stairs").set(size, 40).set(density, -48);
        p.add("Loose tiles").set(size, 80).set(density, 67).set(drift, 0.19).set(speed, 0.7);
        p.add("Open canopy").set(size, 181).set(density, 71).set(drift, 0.45).set(speed, 0.18);
    }
};
