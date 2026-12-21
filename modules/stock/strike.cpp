// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Mallet {
    Trigger edge, stop;
    Pulse hit;
    Random texture;
    double position = 1.0, step = 1.0, strength = 0.0;
    double tail = 0.0, grain = 0.0;
    int remaining = 0, wait = 0;
    double gap = 0.0, next = 0.0;
};

struct Strike : Module {
    static constexpr ModuleInfo info = {
        .name = "Strike",
        .id = "com.suppleaudio.rack.strike",
        .vendor = "Supple Audio",
        .description =
            "Hit a surface with a solid pulse and a brush of noise, then let the mallet bounce.",
        .tags = {"source", "exciter", "percussion", "noise"}};

    Param length = milliseconds("Contact", 0.08, 25, 1.2)
                       .in("Contact")
                       .help("Duration of the rounded pressure pulse in ms, at least two frames.");
    Param rebound =
        percent("Bounce", 0)
            .in("Contact")
            .help("Retain up to 85% of the preceding hit, for as many as seven rebounds.");
    Param gap =
        milliseconds("Gap", 2, 300, 32)
            .in("Contact")
            .help("First rebound interval in ms. Later gaps shrink to fit the contact time.");
    Param decay = milliseconds("Tail", 1, 1200, 42)
                      .in("Texture")
                      .help("Time in ms for the noise envelope to fall by 60 dB.");
    Param color = frequency("Color", 100, 20000, 9400)
                      .smoothed(4)
                      .in("Texture")
                      .help("Low-pass corner of the noise or surface signal in Hz.");
    Param mix = percent("Mix", 25).smoothed(4).in("Texture").help(
        "Blend from a solid contact pulse to the brush alone.");

    Input trigger =
        gateIn("Trigger").help("A rising edge starts a new strike and replaces pending rebounds.");
    Input velocity =
        unipolarIn("Vel").normal(1.0).help("Strength sampled at the strike. Normally 1.");
    Input surface =
        audioIn("Surface").help("Replace the noise with an audio texture for each brush.");
    Input choke =
        gateIn("Choke").help("While high, block new hits, cancel bounces and damp the tail.");

    Output out = audioOut("Out").help("The blend. Try it on a string or resonating plate.");
    Output contact = audioOut("Tap").help("A rounded pulse of pressure for each hit.");
    Output noise =
        audioOut("Brush").help("Shaped noise or the patched surface, independent of the blend.");
    Output env = unipolarOut("Env").help("Brush envelope including velocity and rebounds.");
    Output hit = gateOut("Hit").help("A 1 ms gate for each contact, including rebounds.");

    Array<Mallet, 16> mallets;

    void prepare() {
        for (int c = 0; c < 16; ++c) mallets[c].texture.seed(seed() + 2671 * c);
    }

    void process(int frames) {
        const double ms = sampleRate() * 0.001;
        const bool external = surface.connected();
        for (int c = 0; c < channels(); ++c) {
            auto& v = mallets[c];
            for (int i = 0; i < frames; ++i) {
                const bool strike = v.edge.rose(trigger[c][i]);
                v.stop.rose(choke[c][i]);
                if (v.stop.high()) {
                    v.remaining = 0;
                } else if (strike) {
                    v.remaining = 8;
                    v.wait = 0;
                    v.next = clamp(velocity[c][i], 0.0, 1.0);
                    v.gap = ms * gap.at(i, c);
                }
                if (v.remaining > 0 && v.wait == 0) {
                    const double framesWide = max(2.0, ms * length.at(i, c));
                    v.position = 0.5 / framesWide;
                    v.step = 1.0 / framesWide;
                    v.strength = v.next;
                    v.tail = v.next;
                    v.hit.fire();
                    v.wait = max(ceilToInt(framesWide) + 1, roundToInt(v.gap));
                    v.gap *= 0.72;
                    v.next *= 0.85 * rebound.at(i, c);
                    --v.remaining;
                    if (v.next < 0.002) v.remaining = 0;
                }
                if (v.wait > 0) --v.wait;

                double solid = 0.0;
                if (v.position < 1.0) {
                    solid = v.strength * (0.5 - 0.5 * cos(twoPi * v.position));
                    v.position += v.step;
                }
                const double source =
                    external ? clamp(surface[c][i], -4.0, 4.0) : v.texture.bipolar();
                const double pole = exp(-twoPi * color.at(i, c) / sampleRate());
                v.grain = lerp(source, v.grain, pole);
                const double brush = v.grain * v.tail;
                contact[c][i] = solid;
                noise[c][i] = brush;
                out[c][i] = lerp(solid, brush, mix.at(i, c));
                env[c][i] = v.tail;
                hit[c][i] = v.hit.next();
                const double limit = v.stop.high() ? 3.0 : decay.at(i, c);
                const double loss = exp(-6.907755278982137 / (limit * ms));
                v.tail *= loss;
                if (v.stop.high()) v.strength *= loss;
                if (v.tail < 1e-10) v.tail = 0.0;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Felt tip").set(length, 4.2).set(color, 1600).set(mix, 12);
        p.add("Wire brush").set(length, 0.3).set(decay, 280).set(color, 13300).set(mix, 93);
        p.add("Ricochet").set(length, 0.7).set(rebound, 92).set(gap, 86).set(decay, 16);
    }
};
