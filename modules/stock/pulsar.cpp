// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Packet {
    double phase = 0.0;
    double rate = 0.0;
    Trigger edge;
};

struct Pulsar : Module {
    static constexpr ModuleInfo info = {
        .name = "Pulsar",
        .id = "com.suppleaudio.rack.pulsar",
        .vendor = "Supple Audio",
        .description =
            "Repeat a short packet of sound at one pitch while its center sings at another.",
        .tags = {"oscillator", "formant", "pulsar"}};

    Param formant = frequency("Formant", 60, 16000, 1370)
                        .smoothed(4)
                        .help("Center frequency of the packet at C4, in Hz.");
    Param track =
        percent("Track", 30)
            .smoothed(4)
            .help("At zero the center stays in place. At 100% it follows pitch in octaves.");
    Param tight = percent("Tight", 55)
                      .smoothed(4)
                      .help("Shorten each packet to spread its energy over more harmonics.");
    Param doublet = percent("Doublet", 0, -100, 100)
                        .smoothed(4)
                        .help(
                            "Add a second packet half a cycle later. +100 keeps even harmonics and "
                            "-100 keeps odd.");

    Input pitch = pitchIn("Pitch").help("Repetition rate in octaves from C4.");
    Input phase = phaseIn("Phase").help(
        "An external 0 to 1 ramp supplies the cycle and replaces Pitch and Reset.");
    Input reset =
        gateIn("Reset").help("A rising edge returns the internal cycle to the center of a packet.");
    Output out = audioOut("Out").help("Windowed packets with the Doublet setting applied.");
    Output carrier =
        audioOut("Tone").help("The two harmonics straddling the formant, before windowing.");
    Output window =
        unipolarOut("Window").help("The first packet's envelope. Try it on another oscillator.");

    Array<Packet, 16> voices;

    void process(int frames) {
        const bool driven = phase.connected();
        const double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool restart = v.edge.rose(reset[c][i]);
                if (driven) {
                    const double p = phase[c][i] - floor(phase[c][i]);
                    const double distance = abs(p - v.phase);
                    const double delta = min(distance, 1.0 - distance);
                    if (delta > 0.0) v.rate = delta;
                    v.phase = p;
                } else {
                    v.rate =
                        min(0.48, 261.6255653005986 * exp2(clamp(pitch[c][i], -24.0, 16.0)) / sr);
                    v.phase = restart ? 0.0 : v.phase + v.rate;
                    v.phase -= floor(v.phase);
                }

                // Interpolate between two integer harmonics. Both meet
                // at the seam regardless of the requested formant.
                const double hz = max(1.0, v.rate * sr);
                const double ceiling = 0.49 * sr / hz;
                const double center =
                    formant.at(i, c) * pow(hz / 261.6255653005986, track.at(i, c));
                const double ratio = max(1.0, min(ceiling - 1.0, center / hz));
                const int k = floorToInt(ratio);
                const double angle = twoPi * v.phase;
                const double a = (1.0 - (ratio - k)) * sin(k * angle);
                const double b = (ratio - k) * sin((k + 1) * angle);
                const double first = a + b;
                const double second = k % 2 == 0 ? a - b : b - a;

                // A raised cosine to power n has exactly n sidebands
                // either side of the carrier. Pull the wider bands out
                // continuously as they approach the Nyquist limit.
                // Reserve a whole harmonic for the upper carrier so
                // the window can stay continuous when ratio crosses k.
                double x = 0.5 + 0.5 * cos(angle), y = 1.0 - x;
                double f = 1.0, g = 1.0;
                double order = 1.0;
                const double focus = tight.at(i, c) * 7.0;
                for (int j = 0; j < 7; ++j) {
                    const double t = min(1.0, min(focus - j, ceiling - 1.0 - ratio - order));
                    if (t <= 0.0) break;
                    f = lerp(f, x, t);
                    g = lerp(g, y, t);
                    x *= x;
                    y *= y;
                    order *= 2.0;
                }
                const double echo = doublet.at(i, c);
                out[c][i] = (f * first + echo * g * second) / (1.0 + abs(echo));
                carrier[c][i] = first;
                window[c][i] = f;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Fixed vowel").set(formant, 760).set(track, 0).set(tight, 42);
        p.add("Twin sparks").set(formant, 3150).set(tight, 91).set(doublet, 74);
        p.add("Hollow call").set(formant, 1180).set(track, 100).set(tight, 66).set(doublet, -100);
    }
};
