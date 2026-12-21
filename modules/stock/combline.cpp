// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double finiteSample(double x) { return isFinite(x) ? x : 0.0; }

struct CombLine : Module {
    static constexpr ModuleInfo info = {
        .name = "Tuned Comb",
        .id = "com.suppleaudio.rack.combline",
        .vendor = "Supple Audio",
        .description = "Tune a comb to a note, split its teeth from the gaps and patch the loop.",
        .tags = {"filter", "comb", "resonance", "flanger"}};

    Param tune =
        frequency("Tune", 16, 8000, 261.625565)
            .smoothed(8)
            .help("Spacing in Hz at zero Pitch. The delay is one period, at least four samples.");
    Param feedback =
        percent("Feedback", 48, -98, 98)
            .smoothed(6)
            .help("Return up to 98% per trip. Negative values ring halfway between harmonics.");
    Param damp = percent("Damp", 30)
                     .smoothed(6)
                     .help("Round the top of each repeat without shifting the delay time.");

    Input in = audioIn("In").help("Audio to colour. Try a short noise burst or a moving chord.");
    Input pitch = pitchIn("Pitch").help("One octave per unit. At the default Tune, zero is C4.");
    Input insert = audioIn("Return").help(
        "Replaces the internal feedback signal. Patch from Tap through an effect. Extra delay "
        "lowers the tuning.");
    Input clear =
        gateIn("Clear").help("A rising edge clears the old repeats before the next input.");
    Output out = audioOut("Teeth").help("Half In plus half Tap, favouring the harmonics.");
    Output gaps = audioOut("Gaps").help("Half In minus half Tap. Add back to Teeth to recover In.");
    Output tap =
        audioOut("Tap").help("One period late with damping. Send this to the loop effect.");

    Array<DelayLine, 16> lines;
    Array<Trigger, 16> reset;

    void prepare() {
        for (auto& line : lines) line.prepare(ceilToInt(sampleRate() / 16.0) + 2);
    }

    void process(int frames) {
        const double sr = sampleRate();
        const bool external = insert.connected();
        for (int c = 0; c < channels(); ++c) {
            DelayLine& line = lines[c];
            for (int i = 0; i < frames; ++i) {
                if (reset[c].rose(clear[c][i])) line.clear();
                const double hz =
                    tune.at(i, c) * exp2(clamp(finiteSample(pitch[c][i]), -16.0, 16.0));
                // Read before writing. Age zero is the previous sample. Centre
                // the loss filter around the tap for zero extra group delay.
                const double age = sr / clamp(hz, 16.0, 0.25 * sr) - 1.0;
                const double y = line.read(age);
                const double sides = line.read(age - 1.0) + line.read(age + 1.0);
                const double delayed = y + 0.25 * damp.at(i, c) * (sides - 2.0 * y);
                const double x = finiteSample(in[c][i]);
                const double f = feedback.at(i, c);
                const double loop = external ? finiteSample(insert[c][i]) : delayed;
                // At unity input a resonant peak need not get louder. Bound
                // the return as a guard against gain in an external insert.
                line.push((1.0 - abs(f)) * x + f * clamp(loop, -4.0, 4.0));
                tap[c][i] = delayed;
                out[c][i] = 0.5 * (x + delayed);
                gaps[c][i] = 0.5 * (x - delayed);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Open string").set(tune, 110).set(feedback, 89).set(damp, 65);
        p.add("Hollow fifth").set(tune, 392).set(feedback, -72).set(damp, 12);
        p.add("Sweep with Pitch").set(tune, 740).set(feedback, 24).set(damp, 0);
    }
};
