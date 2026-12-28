// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/entry.h"
#include "../../common/script/lettering.h"
#include "shoulder.h"

#include "live.h"
#include "ridge.h"

struct Cornice : Effect {
    static constexpr Info info = {
        .name = "Cornice",
        .id = "com.suppleaudio.cornice",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "A soft clipper for the master buss. Round peaks and reshape the crests "
            "between samples at the project rate, with optional lookahead.",
        .features = {"com.suppleaudio:soft-clipper", "mastering", "distortion", "stereo"},
        .tail = liveTail};

    Param drive =
        decibels("Drive", -12, 30, 0)
            .smoothed(8)
            .help("Gain before clipping. Raise it to push more of the mix into the bend.");
    Param ceiling =
        decibels("Ceiling", -12, 0, -1)
            .smoothed(5)
            .help("Maximum sample level. Allow headroom for reconstruction and encoding.");
    Param shoulder = decibels("Shoulder", 0.25, 6, 1.8)
                         .smoothed(8)
                         .help("Distance below the ceiling where the curve starts to round off.");
    Param lookahead =
        choice("Lookahead", {"Off", "200 samples"}, 0)
            .keys({"off", "samples200"})
            .restarts()
            .help(
                "Off responds immediately. Look ahead 200 samples to shape each crest "
                "from both sides. Changing this restarts the plug-in.");
    Param inputPeak = decibels("Driven peak", -120, 120, -120)
                          .meter()
                          .help("Peak sample level after Drive, before shaping.");
    Param outputPeak =
        decibels("Output peak", -120, 0, -120).meter().help("Peak sample level on the output.");
    Param removed =
        decibels("Removed", 0, 120, 0)
            .meter()
            .help("Difference between driven and output peak levels in the same interval.");

    void factoryPatches(Patches& p) {
        p.add("Mix finish").set(drive, 0).set(ceiling, -1).set(shoulder, 1.8);
        p.add("Round the top").set(drive, 1.5).set(ceiling, -1.5).set(shoulder, 4);
        p.add("Drum peaks").set(drive, 3.5).set(ceiling, -0.5).set(shoulder, 0.6);
        p.add("Dense master").set(drive, 5).set(ceiling, -1).set(shoulder, 2.5);
        p.add("Hot print").set(drive, 8).set(ceiling, -0.3).set(shoulder, 1);
    }

    Stencil stencil;
    Array<Ridge, 2> lines;
    ShelterBank bank;
    Array<Live, 2> live;
    bool delayed = false;
    int head = 0;
    Shoulder selected, arc;
    double lastDrive = 0.0, lastCeiling = 1.0, lastShoulder = 0.0;
    double boost = 1.0, fraction = 0.0;

    SharedArray<double, 256> before, after;
    Shared<int> newest;
    int column = 0, count = 0, window = 1;
    double highestIn = 0.0, highestOut = 0.0;

    void prepare() {
        delayed = lookahead.index() == 1;
        setLatency(delayed ? lag : 0);
        setTail(delayed ? wing : liveTail);
        if (delayed) {
            stencil.prepare();
            for (auto& line : lines) line.surface.prepare();
        } else {
            bank.prepare();
        }
        window = max(1, roundToInt(0.0025 * sampleRate()));
    }

    void update() {
        selected.cap = ceiling.gain();
        selected.joint = selected.cap * dbToGain(-shoulder.value());
    }

    void settings(int i) {
        const double d = drive.at(i);
        const double c = ceiling.at(i);
        const double w = shoulder.at(i);
        if (d != lastDrive) boost = dbToGain(d);
        if (c != lastCeiling) arc.cap = dbToGain(c);
        if (w != lastShoulder) fraction = dbToGain(-w);
        arc.joint = arc.cap * fraction;
        lastDrive = d;
        lastCeiling = c;
        lastShoulder = w;
    }

    // Even the largest finite float fits in every intermediate. Beyond
    // that range, keep doubles finite when squaring chord lengths.
    double driven(double x) const {
        if (!isFinite(x)) return 0.0;
        if (abs(x) > 1e120) x = sign(x) * 1e120 * (2.0 - 1e120 / abs(x));
        return x * boost;
    }

    void record() {
        const double from = gainToDb(highestIn);
        const double to = gainToDb(highestOut);
        inputPeak.set(min(120.0, from));
        outputPeak.set(to);
        removed.set(clamp(from - to, 0.0, 120.0));
        before[column] = highestIn;
        after[column] = highestOut;
        newest.set(column);
        column = (column + 1) & 255;
        highestIn = 0.0;
        highestOut = 0.0;
        count = 0;
    }

    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            settings(i);
            for (int c = 0; c < io.channels; ++c) {
                const double x = driven(io[c][i]);
                double y = 0.0;
                if (delayed) {
                    auto& line = lines[c];
                    y = line.process(head, x, arc, selected, stencil);
                    highestIn = max(highestIn, abs(line.inputs[(head - lag) & 255]));
                } else {
                    y = live[c].process(x, arc, selected, bank);
                    highestIn = max(highestIn, abs(x));
                }
                io[c][i] = y;
                highestOut = max(highestOut, abs(y));
            }
            if (++count == window) record();
            head = (head + 1) & 255;
        }
    }

#include "panel.h"
};
