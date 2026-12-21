// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A small ringing grain. Keep displacement when reusing the oldest of
// the eight slots. A new collision changes velocity and resonance.
struct Drop {
    double x = 0.0, y = 0.0, level = 0.0;
    double re = 0.0, im = 0.0, loss = 0.0;
    double pan = 0.0;

    void hit(double step, double velocity, double samples) {
        loss = exp(-6.907755278982137 / samples);
        re = cos(twoPi * step) * loss;
        im = sin(twoPi * step) * loss;
        y = velocity * sqrt(max(0.0, 1.0 - x * x));
        level = sqrt(x * x + y * y);
    }
    void advance() {
        const double next = x * re + y * im;
        y = y * re - x * im;
        x = next;
        level *= loss;
    }
};

struct Shower {
    Array<Drop, 8> drops;
    int slot = 0;
    Random time, tone;
    Pulse ping;
    Trigger edge;
    double activity = 0.0, pitch = 0.0, velocity = 0.0;
};

struct Particle : Module {
    static constexpr ModuleInfo info = {
        .name = "Particle Rain",
        .id = "com.suppleaudio.rack.particle",
        .vendor = "Supple Audio",
        .description =
            "Scatter ringing drops in stereo and patch each drop's note into another voice.",
        .tags = {"source", "noise", "percussion", "stereo"}};

    Param rate = frequency("Rate", 0.2, 2000, 22)
                     .in("Rain")
                     .help("Mean drops per second with no cable in Trigger.");
    Param clump =
        percent("Clump", 32)
            .in("Rain")
            .help("Gather the same average rainfall into quick clusters and longer gaps.");
    Param center = frequency("Center", 20, 16000, 1600)
                       .in("Pitch")
                       .help("Center of the random pitch range at a Root of zero, in Hz.");
    Param span = octaves("Span", 0, 4, 1.7)
                     .in("Pitch")
                     .help("Maximum random shift in octaves above and below Center.");
    Param tail =
        milliseconds("Tail", 1, 1500, 86)
            .in("Sound")
            .help("Time in ms for one drop to fall by 60 dB. Eight per channel can overlap.");
    Param width = percent("Stereo", 90)
                      .smoothed(5)
                      .in("Sound")
                      .help("Stereo spread of the drops. Zero gives identical outputs.");

    Input root = pitchIn("Root").help("Transpose the field in octaves.");
    Input trigger =
        gateIn("Trigger").help("A cable replaces Rate and Clump. Each rising edge makes one drop.");
    Output left = audioOut("Left").help("The falling drops on the left.");
    Output right = audioOut("Right").help("The falling drops on the right.");
    Output pitch = pitchOut("Pitch").help("Pitch of the latest drop in octaves from C4.");
    Output gate = gateOut("Gate").help("One millisecond per drop. Close hits join.");
    Output velocity = unipolarOut("Vel").help("Strength of the latest drop, held until the next.");

    Array<Shower, 16> streams;
    double memory = 0.0;

    void prepare() {
        memory = exp(-1.0 / (0.022 * sampleRate()));
        for (int c = 0; c < 16; ++c) {
            auto& v = streams[c];
            v.time.seed(seed() + 9343 * c);
            v.tone.seed(seed() + 9343 * c + 3571);
            for (int j = 0; j < 8; ++j) v.drops[j].pan = 2.0 * ((5 * j) % 8) / 7.0 - 1.0;
        }
    }

    void process(int frames) {
        const double sr = sampleRate();
        const bool driven = trigger.connected();
        for (int c = 0; c < channels(); ++c) {
            auto& v = streams[c];
            for (int i = 0; i < frames; ++i) {
                // Each arrival briefly raises the chance of another.
                // Blending the target rate with the recent measured rate
                // keeps the expected density steady as clustering changes.
                bool hit = v.edge.rose(trigger[c][i]);
                if (!driven) {
                    const double hz = lerp(rate.at(i, c), v.activity, 0.88 * clump.at(i, c));
                    hit = v.time.next() < hz / sr;
                }
                v.activity *= memory;
                if (hit) {
                    v.activity += (1.0 - memory) * sr;
                    const double shift = root[c][i] + v.tone.bipolar() * span.at(i, c);
                    const double hz =
                        clamp(center.at(i, c) * exp2(clamp(shift, -24.0, 16.0)), 8.0, sr * 0.42);
                    v.pitch = log2(hz / 261.6255653005986);
                    const double draw = v.tone.next();
                    v.velocity = 0.22 + 0.78 * draw * draw;
                    v.drops[v.slot].hit(hz / sr, v.velocity, sr * 0.001 * tail.at(i, c));
                    v.slot = (v.slot + 1) % 8;
                    v.ping.fire();
                }
                const double side = width.at(i, c);
                double l = 0.0, r = 0.0, sum = 0.0;
                for (int j = 0; j < 8; ++j) {
                    auto& d = v.drops[j];
                    if (d.level < 1e-9) continue;
                    const double pan = d.pan * side;
                    l += (1.0 - pan) * d.x;
                    r += (1.0 + pan) * d.x;
                    sum += d.level;
                    d.advance();
                }
                const double gain = 0.5 / max(1.0, sum);
                left[c][i] = gain * l;
                right[c][i] = gain * r;
                pitch[c][i] = v.pitch;
                gate[c][i] = v.ping.next();
                velocity[c][i] = v.velocity;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Roof ticks").set(rate, 52).set(clump, 77).set(center, 4600).set(tail, 11);
        p.add("Cave drops").set(rate, 3).set(center, 780).set(span, 0.7).set(tail, 580);
        p.add("Wind shell").set(rate, 680).set(center, 3700).set(span, 2.2).set(tail, 27);
    }
};
