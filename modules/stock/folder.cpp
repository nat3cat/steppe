// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A triangle with cubic rounding at its corners. Its primitive is zero
// at every turn, so subtracting endpoint values also accounts for all
// the intervening folds. Each period has zero area.
double turn(double x) { return x - 4.0 * floor(0.25 * (x + 1.0)); }

double shapeAt(double x, double smooth) {
    const double phase = turn(x);
    const double t = phase < 1.0 ? phase : 2.0 - phase;
    return t + 0.5 * smooth * t * (1.0 - t * t);
}

double area(double x, double smooth) {
    const double phase = turn(x);
    const double t = phase < 1.0 ? phase : 2.0 - phase;
    const double delta = t * t - 1.0;
    const double value = delta * (0.5 - 0.125 * smooth * delta);
    return phase < 1.0 ? value : -value;
}

double average(double x, double previous, double smooth) {
    const double distance = x - previous;
    if (abs(distance) < 0.00001) return shapeAt(0.5 * (x + previous), smooth);
    return (area(x, smooth) - area(previous, smooth)) / distance;
}

struct Folder : Module {
    static constexpr ModuleInfo info = {
        .name = "Wave Folder",
        .id = "com.suppleaudio.rack.folder",
        .vendor = "Supple Audio",
        .description =
            "Fold a wave into rounded peaks and patch its odd and even parts separately.",
        .tags = {"shaper", "wavefolder", "harmonics", "distortion"}};

    Param folds = continuous("Folds", 1, 16, 3)
                      .smoothed(5)
                      .help("Multiply the input before folding at each odd integer. Try a sine.");
    Param bias =
        percent("Bias", 20, -100, 100)
            .smoothed(5)
            .help("Offset up to one turn for even harmonics. Zero gives a symmetric fold.");
    Param roundness =
        percent("Round", 60).smoothed(5).help("Round sharp triangle corners into smooth crests.");

    Input in = audioIn("In").help("Audio to fold. A wave peaking at 1 fills the first turn.");
    Output out = audioOut("Out").help(
        "Folded signal averaged over each sample interval to reduce aliasing.");
    Output odd = audioOut("Odd").help("The symmetric drive's odd part. Add Even to recover Out.");
    Output even = audioOut("Even").help("The part unchanged by reversing In. Silent at zero Bias.");

    Array<double, 16> last;
    Array<bool, 16> started;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double raw = in[c][i];
                const double x = isFinite(raw) ? clamp(raw, -64.0, 64.0) * folds.at(i, c) : 0.0;
                const double previous = started[c] ? last[c] : x;
                last[c] = x;
                started[c] = true;
                const double b = bias.at(i, c);
                const double smooth = roundness.at(i, c);
                const double forward = average(b + x, b + previous, smooth);
                const double reverse = average(b - x, b - previous, smooth);
                // A change of bias must not make a silent input produce DC.
                const double zero = shapeAt(b, smooth);
                const double scale = 1.0 / (1.0 + abs(zero));
                const double total = (forward - zero) * scale;
                const double symmetric = 0.5 * (forward - reverse) * scale;
                out[c][i] = total;
                odd[c][i] = symmetric;
                even[c][i] = total - symmetric;
            }
    }

    void factoryPatches(Patches& p) {
        p.add("Triangle turns").set(folds, 4).set(bias, 0).set(roundness, 0);
        p.add("Velvet octave").set(folds, 1.8).set(bias, -75).set(roundness, 100);
        p.add("Wire buzz").set(folds, 9).set(bias, 12).set(roundness, 32);
    }
};
