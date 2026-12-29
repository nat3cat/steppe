// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/entry.h"
#include "../../common/script/lettering.h"
#include "crest.h"

struct Cornice : Effect {
    static constexpr Info info = {
        .name = "Cornice",
        .id = "com.suppleaudio.cornice",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "A soft clipper for the master buss. Round transients and colour sustained peaks "
            "at the project rate with one sample of latency.",
        .features = {"com.suppleaudio:soft-clipper", "mastering", "distortion", "stereo"},
        .latency = 1,
        .tail = crestTail,
        .retiredKeys = {"lookahead"}};

    Param drive =
        decibels("Drive", -12, 30, 0)
            .smoothed(8)
            .help("Gain before clipping. Raise it to push more of the mix into the bend.");
    Param ceiling =
        decibels("Ceiling", -12, 0, -1)
            .smoothed(5)
            .help("Maximum sample level. Allow headroom for reconstruction and encoding.");
    Param shoulder = decibels("Shoulder", 0.25, 16, 8)
                         .smoothed(8)
                         .help("Start the bend this far below Ceiling. Widen for a gentler onset.");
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
        p.add("Mix finish").set(drive, 0).set(ceiling, -1).set(shoulder, 8);
        p.add("Round the top").set(drive, 1.5).set(ceiling, -1.5).set(shoulder, 12);
        p.add("Drum peaks").set(drive, 3.5).set(ceiling, -0.5).set(shoulder, 4);
        p.add("Dense master").set(drive, 5).set(ceiling, -1).set(shoulder, 9);
        p.add("Hot print").set(drive, 8).set(ceiling, -0.3).set(shoulder, 14);
    }

    ShelterBank bank;
    Array<Crest, 2> lines;
    double requested = 1.0, previousCap = 1.0, previousFraction = 1.0;
    double lastDrive = 0.0, lastCeiling = 1.0, lastShoulder = 0.0;
    double boost = 1.0, fraction = 0.0, limit = 1.0;

    SharedArray<double, 256> before, after;
    Shared<int> newest;
    int column = 0, count = 0, window = 1;
    double highestIn = 0.0, highestOut = 0.0;

    void prepare() {
        bank.prepare();
        for (auto& line : lines) line.bloom.prepare(sampleRate());
        window = max(1, roundToInt(0.0025 * sampleRate()));
    }

    void update() { requested = ceiling.gain(); }

    void settings(int i) {
        const double d = drive.at(i);
        const double c = ceiling.at(i);
        const double w = shoulder.at(i);
        if (d != lastDrive) boost = dbToGain(d);
        if (c != lastCeiling) limit = dbToGain(c);
        if (w != lastShoulder) fraction = dbToGain(-w);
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
            // Drive belongs to the incoming sample, the curve to the one
            // buffered. A falling ceiling also covers the sample in flight.
            Petal arc;
            arc.cap = min(requested, previousCap);
            arc.joint = arc.cap * previousFraction;
            previousCap = limit;
            previousFraction = fraction;
            for (int c = 0; c < io.channels; ++c) {
                auto& line = lines[c];
                const double x = driven(io[c][i]);
                highestIn = max(highestIn, abs(line.forecast.last));
                const double y = line.process(x, arc, bank);
                io[c][i] = y;
                highestOut = max(highestOut, abs(y));
            }
            if (++count == window) record();
        }
    }

#include "panel.h"
};
