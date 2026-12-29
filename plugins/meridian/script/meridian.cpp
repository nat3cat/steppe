// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/entry.h"
#include "../../common/script/lettering.h"
#include "../../common/script/note_name.h"
#include "../../common/script/spectrum.h"

constexpr int kTaps = 48, kHalf = 24;
#include "../../common/script/loudness.h"

#include "gates.h"

#include "balance.h"
#include "map.h"

struct Meridian : Effect {
    static constexpr Info info = {.name = "Meridian",
                                  .id = "com.suppleaudio.meridian",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Loudness meter with LUFS, true peak, stereo image and tonal "
                                      "balance. Compare with a reference.",
                                  .features = {"analyzer", "mastering", "stereo"},
                                  .sidechain = true,
                                  .tail = 0};
    Param aim = continuous("Target", -40, -5, -14)
                    .withKey("target")
                    .in("Programme")
                    .help("Loudness goal in LUFS. No gain is applied to either signal.");
    Param run = choice("Measure", {"Always", "Play", "Hold"}, 0)
                    .withKey("measure")
                    .in("Programme")
                    .help("Accumulate continuously, restart at each Play, or hold every reading.");
    Param clear = toggle("Reset", false)
                      .withKey("reset")
                      .notAutomatable()
                      .in("Programme")
                      .help("A change starts a fresh comparison. Both positions measure normally.");
    Param peakMode = choice("Peak", {"Sample", "4x ISP"}, 0)
                         .withKey("peak_mode")
                         .keys({"sample", "x4"})
                         .in("Programme")
                         .help(
                             "Sample stays at project rate. Optional 4x peak analysis starts a new "
                             "measurement.");
    Param screen = choice("View", {"Spectrum", "Image", "History"}, 0)
                       .withKey("view")
                       .in("Display")
                       .help(
                           "Compare frequency curves, inspect the stereo field or review the "
                           "loudness timeline.");
    Param reference =
        toggle("Match", true)
            .withKey("match")
            .in("Display")
            .help(
                "Line up reference and mix curves by gated loudness. Raw readings stay unchanged.");
    Param span = choice("Range", {"48 dB", "72 dB", "96 dB", "120 dB"}, 1)
                     .keys({"db48", "db72", "db96", "db120"})
                     .withKey("range")
                     .in("Display")
                     .activeWhen(screen, {"spectrum"})
                     .help("Vertical range of the spectrum.");
    Param average = choice("Average", {"Live", "1 s", "5 s"}, 0)
                        .keys({"live", "s1", "s5"})
                        .in("Display")
                        .help(
                            "Power averaging time for the frequency and stereo views. Live keeps "
                            "the bass steady and the top fast.");
    Param tilt = choice("Slope", {"Flat", "1.5 dB/oct", "3 dB/oct", "4.5 dB/oct", "6 dB/oct"}, 0)
                     .keys({"flat", "db1_5", "db3", "db4_5", "db6"})
                     .withKey("slope")
                     .in("Display")
                     .activeWhen(screen, {"spectrum"})
                     .help("Presentation slope about 1 kHz. The readout keeps the real level.");
    Param broad = toggle("Broad", true)
                      .in("Display")
                      .activeWhen(screen, {"image"})
                      .help(
                          "Average the channel energies and cross term over neighbouring "
                          "frequencies before calculating ratios.");
    Param scale = choice("Time", {"15 s", "1 min", "5 min"}, 1)
                      .keys({"s15", "m1", "m5"})
                      .withKey("time")
                      .in("Display")
                      .activeWhen(screen, {"history"})
                      .help("How far back to look in the level history.");

    Param momentary =
        continuous("Momentary", -120, 48, -120).meter().help("K-weighted LUFS over 400 ms.");
    Param shortTerm = continuous("Short term", -120, 48, -120)
                          .withKey("short_term")
                          .meter()
                          .help("K-weighted LUFS over three seconds.");
    Param integrated = continuous("Integrated", -120, 48, -120)
                           .meter()
                           .help("Programme LUFS after the absolute and relative gates.");
    Param lra = continuous("Loudness range", 0, 120, 0)
                    .meter()
                    .help("10th to 95th percentile of gated short-term loudness in LU.");
    Param gate = continuous("Relative gate", -120, 48, -120)
                     .meter()
                     .help("Active threshold for the integrated measurement in LUFS.");
    Param samplePeak = decibels("Sample peak", -120, 48, -120)
                           .withKey("sample_peak")
                           .meter()
                           .help("Highest absolute input sample.");
    Param maximum = decibels("Maximum", -120, 48, -120)
                        .meter()
                        .help("Highest peak in the chosen mode, in dBFS or dBTP.");
    Param gap = continuous("Headroom", -96, 96, 0)
                    .withKey("headroom")
                    .meter()
                    .help(
                        "dB available below full scale at Target if the whole programme is shifted "
                        "by one gain.");
    Param crest =
        decibels("Crest", 0, 100, 0).meter().help("Peak above unweighted RMS over 400 ms.");
    Param balance = percent("Balance", 0, -100, 100)
                        .meter()
                        .help("Right energy minus left, relative to the total.");
    Param phase = continuous("Correlation", -1, 1, 0)
                      .withKey("correlation")
                      .meter()
                      .help("Left and right normalized cross product over 400 ms.");
    Param width = percent("Side power", 0)
                      .withKey("side_power")
                      .meter()
                      .help("Fraction of total power in the difference channel.");
    Param loss = decibels("Mono loss", -120, 0, 0)
                     .withKey("mono_loss")
                     .meter()
                     .help("RMS level change on summing to mono with equal gains of one half.");
    Param offset = decibels("DC", -120, 48, -120)
                       .withKey("dc")
                       .meter()
                       .help("Larger mean channel offset over 400 ms.");
    Param measured = milliseconds("Measured", 0, 86400000, 0)
                         .meter()
                         .help("Audio included in this pass, up to one day on the display.");
    Param other = continuous("Reference", -120, 48, -120)
                      .withKey("reference")
                      .meter()
                      .help("Integrated loudness of the connected key in LUFS.");
    Param distance = continuous("Difference", -120, 120, 0)
                         .withKey("difference")
                         .meter()
                         .help("Integrated LUFS of the mix minus the live reference.");

#include "audio.h"
#include "patches.h"

#include "compare.h"

#include "interact.h"

#include "frame.h"
#include "readout.h"

#include "frequency.h"

#include "field.h"
#include "timeline.h"

#include "panel.h"
};
