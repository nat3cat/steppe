// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Four low modes of a circular head. The strike couples to each in
// proportion to J_m at the strike radius. Evaluate its power series
// only when the strike point moves. The arguments never exceed 5.53.
double coupling(int j, double radius) {
    const int order = j == 3 ? 0 : j;
    const double zero = j == 0   ? 2.4048255577
                        : j == 1 ? 3.8317059702
                        : j == 2 ? 5.1356223018
                                 : 5.5200781103;
    const double z = 0.5 * zero * radius;
    double term = order == 0 ? 1.0 : order == 1 ? z : 0.5 * z * z;
    double sum = term;
    for (int k = 1; k <= 14; ++k) {
        term *= -z * z / (k * (k + order));
        sum += term;
    }
    return sum * (order == 1 ? 1.71861 : order == 2 ? 2.05550 : 1.0);
}

struct Resonance {
    double x = 0.0, y = 0.0;
    double re = 0.0, im = 0.0, gain = 0.0;

    void set(double f, double r) {
        const double t = clamp((0.49 - f) / 0.09, 0.0, 1.0);
        gain = t * t * (3.0 - 2.0 * t);
        re = f < 0.49 ? r * cos(twoPi * f) : 0.0;
        im = f < 0.49 ? r * sin(twoPi * f) : 0.0;
    }
    void move(double scale) {
        const double old = x;
        x = scale * (re * old + im * y);
        y = scale * (re * y - im * old);
    }
    double energy() { return x * x + y * y; }
};

// Two heads coupled by an air spring. Diagonalize their squared-frequency
// matrix into a low mode moving together and a high mode moving apart.
// At matching tuning the first keeps exactly the pitch of one free head.
struct Pair {
    Resonance low, high;
    double c = 1.0, s = 0.0, contact = 0.0;

    void tune(double freq, double bottom, double air, double decay) {
        const double delta = 0.5 * (bottom * bottom - 1.0);
        const double half = 1.0 + delta + air;
        const double split = sqrt(delta * delta + air * air);
        const double share = split > 0.0 ? clamp(0.5 + 0.5 * delta / split, 0.0, 1.0) : 1.0;
        const double nextC = sqrt(share), nextS = sqrt(1.0 - share);
        if (nextC != c || nextS != s) {
            // Project the moving heads onto the new pair of modes.
            // Without this rotation two uncoupled heads swap their
            // vibrations when one is tuned through the other.
            const double a = nextC * c + nextS * s;
            const double b = nextC * s - nextS * c;
            const double x = low.x, y = low.y;
            low.x = a * x + b * high.x;
            low.y = a * y + b * high.y;
            high.x = a * high.x - b * x;
            high.y = a * high.y - b * y;
            c = nextC;
            s = nextS;
        }
        low.set(freq * sqrt(half - split), decay);
        high.set(freq * sqrt(half + split), decay);
    }
    void play(double force, double damping) {
        low.y += force * contact * c;
        high.y += force * contact * s;
        const double scale = damping / sqrt(max(1.0, low.energy() + high.energy()));
        low.move(scale);
        high.move(scale);
    }
};

struct Drum {
    Array<Pair, 4> modes;
    Trigger edge;
    Random rng;
    int tick = 0;
    double lastPoint = -1.0;
    double wire = 0.0, noise = 0.0;
    double energy = 0.0;
    double lastFreq = 0.0, lastRatio = 0.0, lastAir = 0.0, lastTime = 0.0;

    void configure(double fundamental, double ratio, double air, double time, double point) {
        if (point != lastPoint) {
            lastPoint = point;
            for (int j = 0; j < 4; ++j) modes[j].contact = coupling(j, point);
        }
        if (fundamental == lastFreq && ratio == lastRatio && air == lastAir && time == lastTime)
            return;
        lastFreq = fundamental;
        lastRatio = ratio;
        lastAir = air;
        lastTime = time;
        for (int j = 0; j < 4; ++j) {
            const double f = j == 0 ? 1.0 : j == 1 ? 1.5933405 : j == 2 ? 2.1355488 : 2.2954173;
            const double loss = exp(-6.907755278982137 * (1.0 + 0.54 * j) / time);
            modes[j].tune(fundamental * f, ratio, air * (j == 0 ? 0.22 : 0.027), loss);
        }
    }
};

struct Membrane : Module {
    static constexpr ModuleInfo info = {
        .name = "Twin Heads",
        .id = "com.suppleaudio.rack.membrane",
        .vendor = "Supple Audio",
        .description =
            "Play two drumheads coupled by air, with rattling wires against the lower skin.",
        .tags = {"instrument", "percussion", "snare", "modal"}};

    Param tune = semitones("Tune", -36, 24, -12)
                     .in("Heads")
                     .help("Transpose the free upper head in semitones.");
    Param lower = semitones("Lower", -12, 12, 1.5)
                      .smoothed(5)
                      .in("Heads")
                      .help("Tune the lower head relative to the upper in semitones.");
    Param air = percent("Air", 36).smoothed(5).in("Heads").help(
        "Coupling between the heads. At zero the lower head and wires are silent.");
    Param flex = semitones("Flex", 0, 12, 3)
                     .in("Heads")
                     .help("Pitch rise in semitones at full vibrational energy.");
    Param radius =
        percent("Radius", 28, 0, 98)
            .in("Sound")
            .help("Excite the center at zero or move toward the rim for more overtones.");
    Param decay = milliseconds("Decay", 30, 4000, 510)
                      .in("Sound")
                      .help("Time in ms for the lowest pair to fall by 60 dB.");
    Param wires = percent("Wires", 24)
                      .smoothed(4)
                      .in("Sound")
                      .help("Blend the upper head with noise from the sympathetic wires.");

    Input pitch = pitchIn("Pitch").help("Octaves from C4 before Tune.");
    Input strike = gateIn("Strike").help("Hit the upper head on each rising edge.");
    Input velocity = unipolarIn("Vel").normal(1.0).help("Strike strength. Normally 1.");
    Input in = audioIn("In").help("Play the upper head with external sound at the chosen radius.");
    Input damp =
        unipolarIn("Damp").help("Shorten both heads and the rattle by pressing from 0 to 1.");

    Output out = audioOut("Out").help("Upper head with the Wires blend.");
    Output skin = audioOut("Skin").help("Upper head by itself.");
    Output under = audioOut("Under").help("Vibration transmitted to the lower head.");
    Output rattle = audioOut("Rattle").help("Wire noise following the lower head's motion.");
    Output energy = unipolarOut("Energy").help("Vibrational energy driving the pitch rise.");

    Array<Drum, 16> drums;
    double release = 0.0;

    void prepare() {
        release = exp(-1.0 / (0.012 * sampleRate()));
        for (int c = 0; c < 16; ++c) drums[c].rng.seed(seed() + 4769 * c);
    }

    void process(int frames) {
        const double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& d = drums[c];
            for (int i = 0; i < frames; ++i) {
                const bool hit = d.edge.rose(strike[c][i]);
                const double force = (hit ? clamp(velocity[c][i], 0.0, 1.0) : 0.0) +
                                     (680.0 / sr) * clamp(in[c][i], -8.0, 8.0);
                if (hit || d.tick == 0) {
                    const double power = hit ? max(d.energy, min(1.0, force * force)) : d.energy;
                    const double oct = pitch[c][i] + (tune.at(i, c) + flex.at(i, c) * power) / 12.0;
                    const double f = 261.6255653005986 * exp2(clamp(oct, -24.0, 16.0)) / sr;
                    d.configure(f, exp2(lower.at(i, c) / 12.0), air.at(i, c),
                                sr * 0.001 * decay.at(i, c), radius.at(i, c));
                }
                d.tick = (d.tick + 1) % 8;
                const double press =
                    exp(-6.907755278982137 * clamp(damp[c][i], 0.0, 1.0) / (0.016 * sr));
                double top = 0.0, bottom = 0.0, total = 0.0;
                for (int j = 0; j < 4; ++j) {
                    auto& m = d.modes[j];
                    m.play(force, press);
                    const double weight = j == 0 ? 0.54 : j == 1 ? 0.23 : j == 2 ? 0.14 : 0.09;
                    const double a = m.low.x * m.low.gain, b = m.high.x * m.high.gain;
                    top += weight * (m.c * a + m.s * b);
                    bottom += weight * (m.s * a - m.c * b);
                    total += weight * (m.low.energy() + m.high.energy());
                }
                d.energy = min(1.0, total);
                d.wire = max(clamp(3.5 * abs(bottom) - 0.015, 0.0, 1.0), d.wire * release * press);
                const double sample = d.rng.bipolar();
                const double noise = (sample - d.noise) * 0.5 * d.wire;
                d.noise = sample;
                out[c][i] = lerp(top, noise, wires.at(i, c));
                skin[c][i] = top;
                under[c][i] = bottom;
                rattle[c][i] = noise;
                energy[c][i] = d.energy;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Open tom")
            .set(tune, -16)
            .set(lower, 3)
            .set(wires, 0)
            .set(decay, 910)
            .set(radius, 14);
        p.add("Wire bed").set(tune, -6).set(lower, 0).set(wires, 53).set(air, 72).set(decay, 650);
        p.add("Rim").set(tune, -3).set(radius, 71).set(flex, 0).set(wires, 7).set(decay, 240);
    }
};
