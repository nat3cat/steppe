// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double readGain(double x) { return isFinite(x) ? clamp(x, 0.0, 1.0) : 0.0; }

struct Attenuator {
    double db = 0.0;
    int left = 0;
};

struct GainCell : Module {
    static constexpr ModuleInfo info = {
        .name = "Gain Timing",
        .id = "com.suppleaudio.rack.gaincell",
        .vendor = "Supple Audio",
        .description =
            "Add attack, hold and release to a gain signal and link channels for stereo.",
        .tags = {"dynamics", "compressor", "release", "sidechain"}};

    Param attack = milliseconds("Attack", 0, 250, 4)
                       .help("Time in ms to apply 63% of a gain cut in dB. Zero acts immediately.");
    Param hold = milliseconds("Hold", 0, 1000, 10)
                     .help("Wait this many ms at maximum reduction before releasing.");
    Param release = milliseconds("Release", 0, 5000, 90)
                        .help("Time in ms to recover 63% of the remaining cut in dB.");
    Param link = percent("Link", 0).smoothed(5).help(
        "At 100% every voice follows the lowest target gain across the cable.");

    Input target = unipolarIn("Target").normal(1.0).help(
        "Linear gain from Gain Map or an inverted envelope. One is open, zero is mute.");
    Output gain = unipolarOut("Gain").help("Smoothed level from 0 to 1. Patch to a linear VCA.");
    Output rest = unipolarOut("Rest").help("One minus Gain. Open another sound during a cut.");
    Output holding = gateOut("Hold").help("High while recovery waits for the hold timer.");

    Array<Attenuator, 16> cells;

    void process(int frames) {
        const double perMs = sampleRate() * 0.001;
        const int targets = max(1, target.channels());
        for (int i = 0; i < frames; ++i) {
            double lowest = 1.0;
            for (int c = 0; c < targets; ++c) lowest = min(lowest, readGain(target[c][i]));
            for (int c = 0; c < channels(); ++c) {
                Attenuator& state = cells[c];
                const double local = readGain(target[c][i]);
                // At full link use the exact same value for every lane,
                // including the samples that decide when to start a hold.
                const double amount = link.at(i, c);
                const double db = gainToDb(amount >= 1.0 ? lowest : lerp(local, lowest, amount));
                const bool closing = db <= state.db;
                if (closing) state.left = roundToInt(hold.at(i, c) * perMs);
                const bool wait = !closing && state.left > 0;
                if (wait) {
                    --state.left;
                } else {
                    const double ms = closing ? attack.at(i, c) : release.at(i, c);
                    const double k = ms > 0.0 ? exp(-1.0 / (ms * perMs)) : 0.0;
                    state.db = db + k * (state.db - db);
                    if (abs(state.db - db) < 0.000001) state.db = db;
                }
                const double y = state.db <= -120.0 ? 0.0 : dbToGain(state.db);
                gain[c][i] = y;
                rest[c][i] = 1.0 - y;
                holding[c][i] = wait ? 1.0 : 0.0;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Stereo glue").set(attack, 12).set(hold, 0).set(release, 180).set(link, 100);
        p.add("Quick duck").set(attack, 0.4).set(hold, 50).set(release, 120);
        p.add("Snap and recover").set(attack, 0).set(hold, 4).set(release, 35);
    }
};
