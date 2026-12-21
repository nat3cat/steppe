// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double finiteSample(double x) { return isFinite(x) ? x : 0.0; }

// Rotate the two stored coordinates around the input. A half-angle
// projection gives the band signal at the centre of the sample. With zero
// loss this is a rigid rotation even when the angle changes every frame.
struct Rotor {
    double u = 0.0, v = 0.0;
    double lp = 0.0, bp = 0.0;

    void tick(double x, double s, double c, double loss) {
        const double projection = (c * u + s * (x - v)) / (1.0 + loss * s * c);
        bp = c * projection;
        lp = v + s * projection;
        u = 2.0 * bp - u;
        v += 2.0 * s * projection;

        // Bound stored energy under hard sync-like FM or sustained excitation.
        const double energy = u * u + v * v;
        if (energy > 4.0) {
            const double scale = 2.0 / sqrt(energy);
            u *= scale;
            v *= scale;
        }
    }
};

struct Filter : Module {
    static constexpr ModuleInfo info = {.name = "Filter",
                                        .id = "com.suppleaudio.rack.filter",
                                        .vendor = "Supple Audio",
                                        .description =
                                            "Sweep from low-pass through band-pass and high-pass "
                                            "to notch, or play a sine at cutoff.",
                                        .tags = {"filter", "resonance", "multimode", "fm"}};

    Param cutoff = frequency("Cutoff", 20, 20000, 1000)
                       .smoothed(4)
                       .help("Corner in Hz at zero Pitch and FM. Set to 261.63 Hz for C4.");
    Param resonance = percent("Resonance", 30)
                          .smoothed(4)
                          .help("Raises the peak at Cutoff. Above 97% a sine sustains on its own.");
    Param drive = percent("Drive", 0)
                      .smoothed(5)
                      .help("Rounds the input before filtering. Zero keeps it clean.");
    Param fmDepth = octaves("FM Depth", -8, 8, 2)
                        .smoothed(4)
                        .help("Cutoff change in octaves when FM reaches 1. Negative reverses it.");
    Param shape = percent("Scan", 0).smoothed(5).help(
        "Fade from Low through Band and High to Notch on the Scan output.");

    Input in = audioIn("In").help("Audio to filter or a short pulse to set it ringing.");
    Input pitch = pitchIn("Pitch").help("One octave per unit relative to Cutoff.");
    Input fm = cvIn("FM").help("Envelope, LFO or audio for cutoff sweeps set by FM Depth.");

    Output low = audioOut("Low").help("Low pass falling 12 dB per octave.");
    Output band = audioOut("Band").help("The resonant band around Cutoff.");
    Output high = audioOut("High").help("High pass falling 12 dB per octave.");
    Output notch = audioOut("Notch").help("Low and High together with a null at Cutoff.");
    Output low24 =
        audioOut("Low 24").withKey("low24").help("Steeper low pass at 24 dB per octave.");
    Output scan = audioOut("Scan").help("The blend of Low, Band, High and Notch set by Scan.");

    Array<Rotor, 16> main, steep;

    void process(int frames) {
        const double sr = sampleRate();
        const double settle = 1.0 - exp(-1.0 / (0.012 * sr));
        for (int c = 0; c < channels(); ++c) {
            Rotor& a = main[c];
            Rotor& b = steep[c];
            for (int i = 0; i < frames; ++i) {
                const double shift =
                    finiteSample(pitch[c][i]) + finiteSample(fm[c][i]) * fmDepth.at(i, c);
                const double hz = cutoff.at(i, c) * exp2(clamp(shift, -16.0, 16.0));
                const double angle = pi * clamp(hz / sr, 8.0 / sr, 0.45);
                const double s = sin(angle), co = cos(angle);
                const double r = resonance.at(i, c);
                const double loss = 2.0 * max(0.0, 1.0 - r / 0.97);
                const double d = drive.at(i, c);
                const double k = 18.0 * d * d;
                const double dry = finiteSample(in[c][i]);
                const double x = dry * sqrt((1.0 + k * k) / (1.0 + k * k * dry * dry));
                if (r > 0.97) {
                    // A radial gain keeps a free-running sine in tune. Seed only
                    // a resting core, without adding a continuous tuning bias.
                    const double sustain = (r - 0.97) / 0.03;
                    if (a.u == 0.0 && a.v == 0.0) a.u = 0.001 * sustain;
                    const double level = (a.u * a.u + a.v * a.v) / 0.49;
                    const double scale = 1.0 + settle * (sustain - level);
                    a.u *= scale;
                    a.v *= scale;
                }
                a.tick(x, s, co, loss);
                b.tick(a.lp, s, co, 1.4142135623730951);
                const double reject = x - loss * a.bp;
                const double hp = reject - a.lp;
                low[c][i] = a.lp;
                band[c][i] = a.bp;
                high[c][i] = hp;
                notch[c][i] = reject;
                low24[c][i] = b.lp;
                const double t = 3.0 * shape.at(i, c);
                scan[c][i] = t < 1.0   ? lerp(a.lp, a.bp, t)
                             : t < 2.0 ? lerp(a.bp, hp, t - 1.0)
                                       : lerp(hp, reject, t - 2.0);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Round bass").set(cutoff, 420).set(resonance, 24).set(fmDepth, 4);
        p.add("Reed").set(cutoff, 1750).set(resonance, 58).set(shape, 33);
        p.add("Glass edge").set(cutoff, 3200).set(resonance, 42).set(shape, 74);
    }
};
