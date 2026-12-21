// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Beater {
    Trigger edge, mute;
    double phase = 0.0, power = 0.0, curve = 0.0;
};

struct Impact : Module {
    static constexpr ModuleInfo info = {
        .name = "Impact",
        .id = "com.suppleaudio.rack.impact",
        .vendor = "Supple Audio",
        .description =
            "Bend a drum tone up or down and send the same pitch sweep to another oscillator.",
        .tags = {"source", "percussion", "kick", "envelope"}};

    Param base = frequency("Base", 16, 3000, 58)
                     .in("Pitch")
                     .help("Resting frequency at a Pitch input of zero, in Hz.");
    Param sweep = semitones("Sweep", -48, 84, 41)
                      .in("Pitch")
                      .help("Initial pitch offset in semitones. Negative starts below Base.");
    Param fall = milliseconds("Fall", 1, 800, 52)
                     .in("Pitch")
                     .help("Time in ms for the pitch offset to fall to a thousandth.");
    Param decay = milliseconds("Decay", 5, 6000, 520)
                      .in("Sound")
                      .help("Time in ms for the body to fade by 60 dB.");
    Param start = degrees("Start", -180, 180, 0)
                      .in("Sound")
                      .help("Phase at each strike. Zero gives a round start and 90 a sharp click.");
    Param snap = percent("Snap", 24)
                     .smoothed(4)
                     .in("Sound")
                     .help("Blend in a brief second harmonic that recedes with the pitch sweep.");

    Input trigger =
        gateIn("Trigger").help("A rising edge restarts both contours and the oscillator.");
    Input pitch = pitchIn("Pitch").help("Transpose Base by one octave per unit.");
    Input velocity = unipolarIn("Vel").normal(1.0).help("Level sampled at the strike. Normally 1.");
    Input choke =
        gateIn("Choke").help("While high, block new hits and silence the tone over 4 ms.");
    Output out = audioOut("Out").help("Swept drum body with Snap mixed in.");
    Output knock = audioOut("Knock").help("The brief second harmonic before the Snap control.");
    Output env = unipolarOut("Env").help("Amplitude contour, starting at the sampled velocity.");
    Output bend = pitchOut("Bend").help("Pitch offset in octaves from Sweep back to zero.");

    Array<Beater, 16> drums;

    void process(int frames) {
        const double sr = sampleRate();
        const double decayScale = -6907.755278982137 / sr;
        for (int c = 0; c < channels(); ++c) {
            auto& v = drums[c];
            for (int i = 0; i < frames; ++i) {
                v.mute.rose(choke[c][i]);
                if (v.edge.rose(trigger[c][i]) && !v.mute.high()) {
                    v.phase = start.at(i, c) / 360.0;
                    v.power = clamp(velocity[c][i], 0.0, 1.0);
                    v.curve = 1.0;
                }
                const double shift = v.curve * sweep.at(i, c) / 12.0;
                const double oct = clamp(pitch[c][i] + shift, -24.0, 16.0);
                const double frequency = base.at(i, c) * exp2(oct) / sr;
                // Fade each component independently as it reaches Nyquist.
                // The gain of the fundamental returns as Snap recedes.
                const double low = clamp((0.49 - frequency) / 0.08, 0.0, 1.0);
                const double high = clamp((0.49 - 2.0 * frequency) / 0.08, 0.0, 1.0);
                const double fundamental = sin(twoPi * v.phase) * low;
                const double harmonic = sin(2.0 * twoPi * v.phase) * high;
                out[c][i] = v.power * lerp(fundamental, harmonic, v.curve * snap.at(i, c));
                knock[c][i] = v.power * v.curve * harmonic;
                env[c][i] = v.power;
                bend[c][i] = shift;
                v.phase += min(frequency, 0.49);
                v.phase -= floor(v.phase);
                const double limit = v.mute.high() ? 4.0 : decay.at(i, c);
                v.power *= exp(decayScale / limit);
                v.curve *= exp(decayScale / fall.at(i, c));
                if (v.power < 1e-10) v.power = 0.0;
                if (v.curve < 1e-10) v.curve = 0.0;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Deep and round")
            .set(base, 46)
            .set(sweep, 33)
            .set(fall, 84)
            .set(decay, 910)
            .set(snap, 0);
        p.add("Taut knock")
            .set(base, 176)
            .set(sweep, 16)
            .set(fall, 28)
            .set(decay, 193)
            .set(start, 32);
        p.add("Rising drop")
            .set(base, 820)
            .set(sweep, -25)
            .set(fall, 290)
            .set(decay, 480)
            .set(snap, 63);
    }
};
