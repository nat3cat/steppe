// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Split a signal by control amplitude. The spare output is the exact
// remainder, so two different processing paths can share a single envelope.
struct Vca : Module {
    static constexpr ModuleInfo info = {
        .name = "VCA",
        .id = "com.suppleaudio.rack.vca",
        .vendor = "Supple Audio",
        .description =
            "Open one path as another closes, or reverse polarity with a bipolar signal.",
        .tags = {"amplifier", "utility"}};

    Param level = decibels("Level", -60, 12, 0)
                      .smoothed(10)
                      .offAtMin()
                      .help("Overall gain before the split. Turn fully down to mute both paths.");
    Param response = choice("Response", {"Exponential", "Linear", "Bipolar", "Power"}, 0)
                         .keys({"exponential", "linear", "bipolar", "power"})
                         .help(
                             "Exponential spans 60 dB. Linear preserves a contour. Bipolar "
                             "multiplies signed signals. Power crossfades unrelated sounds.");
    Input in = audioIn("In").help("Audio or a control signal to scale.");
    Input cv = unipolarIn("CV").normal(1.0).help(
        "Opens from 0 to 1, or from -1 to 1 in Bipolar. Defaults to fully open.");
    Output out = audioOut("Out").help("The open path. Use Level alone for gain.");
    Output rest = audioOut("Rest").help(
        "What remains after Out. Power uses a cosine fade and Bipolar closes on either peak.");
    Output factor =
        cvOut("Factor").help("The shaped control before Level, to open another stage in step.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            for (int i = 0; i < frames; ++i) {
                const int law = roundToInt(response.at(i, c));
                const double x = clamp(cv[c][i], law == 2 ? -1.0 : 0.0, 1.0);
                // Subtract the toe so silence is continuous all the way down.
                double amount = x;
                if (law == 0) amount = (dbToGain(60.0 * x) - 1.0) / 999.0;
                if (law == 3) amount = sin(0.5 * pi * x);
                const double db = level.at(i, c);
                const double both = db <= -60.0 ? 0.0 : in[c][i] * dbToGain(db);
                const double other = law == 3 ? cos(0.5 * pi * x) : 1.0 - abs(amount);
                out[c][i] = both * amount;
                rest[c][i] = both * other;
                factor[c][i] = amount;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Envelope").set(response, "linear");
        p.add("Ring modulation").set(response, "bipolar");
        p.add("Equal power split").set(response, "power");
    }
};
