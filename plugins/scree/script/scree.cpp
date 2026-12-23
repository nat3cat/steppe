// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/entry.h"
#include "../../common/script/lettering.h"

#include "analysis.h"
#include "grain.h"

struct Point {
    Param weight = percent("Weight", 100)
                       .help(
                           "Fraction of the available reduction at this point. Points are a "
                           "quarter octave apart from 20 Hz.");
    Param colour = decibels("Colour", -48, 48, 0)
                       .help("Noise density relative to white noise at this point, for Hush.");
};

struct Scree : Effect {
    static constexpr Info info = {.name = "Scree",
                                  .id = "com.suppleaudio.scree",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Ease resonances and sibilance, make room for a track or "
                                      "remove a noise print. Paint the frequencies to treat.",
                                  .features = {"spectral", "stereo"},
                                  .sidechain = true};
    Param mode = choice("Mode", {"Tame", "De-ess", "Make room", "Hush"}, 0)
                     .keys({"tame", "ess", "space", "hush"})
                     .in("Reduction")
                     .help(
                         "Find protruding tones, incoherent treble, a competing key or the steady "
                         "background.");
    Param depth = decibels("Depth", 0, 36, 5)
                      .in("Reduction")
                      .modulated()
                      .help("Maximum reduction in a fully painted region.");
    Param threshold = decibels("Threshold", -96, 0, -50)
                          .in("Reduction")
                          .modulated()
                          .help(
                              "Minimum level of a peak, hiss or external key. In Hush, expected "
                              "RMS of white noise up to 20.48 kHz before Colour.");
    Param contrast =
        decibels("Contrast", 0, 30, 8)
            .in("Reduction")
            .activeWhen(mode, {"tame"})
            .help("How far a line must rise above both shoulders of the surrounding spectrum.");
    Param edge = frequency("Edge", 1500, 12000, 4100)
                     .in("Reduction")
                     .activeWhen(mode, {"ess"})
                     .help(
                         "Where to start looking for unpitched sibilance. The lower band supplies "
                         "a voice reference.");
    Param ratio = decibels("Excess", -36, 6, -14)
                      .withKey("excess")
                      .in("Reduction")
                      .activeWhen(mode, {"ess"})
                      .help(
                          "Treble energy relative to voice that triggers de-essing. Lower for "
                          "delicate consonants.");
    Param protect = percent("Protect", 55)
                        .in("Timing")
                        .activeWhen(mode, {"tame", "hush"})
                        .help(
                            "Spare attacks and moving tones in Tame or let new sounds rise above a "
                            "noise print in Hush.");
    Param spread = percent("Spread", 28)
                       .in("Timing")
                       .help("Widen the cut or, in Hush, the region protected around a note.");
    Param attack = milliseconds("Attack", 0, 250, 4)
                       .in("Timing")
                       .help(
                           "Time to apply 63 percent of a cut or open Hush for new sounds, plus "
                           "the analysis window.");
    Param release =
        milliseconds("Release", 2, 1800, 82)
            .in("Timing")
            .help(
                "Time to return 63 percent toward unity, or to resume suppressing noise in Hush.");
    Param place = choice("Placement", {"Stereo", "Mid", "Side", "Left", "Right"}, 0)
                      .withKey("placement")
                      .in("Signal")
                      .help(
                          "Stereo uses one mask for both channels. The other settings only analyse "
                          "and process the chosen component.");
    Param size = choice("Window", {"Short", "Medium", "Long", "Deep"}, 1)
                     .withKey("window")
                     .in("Signal")
                     .restarts()
                     .help(
                         "Longer windows separate low tones more precisely at the cost of timing "
                         "detail and latency.");
    Param amount = percent("Mix", 100)
                       .withKey("mix")
                       .smoothed(5)
                       .modulated()
                       .in("Signal")
                       .help("Blend the aligned input back in. Removed follows this setting.");
    Param listen = choice("Listen", {"Result", "Removed", "Dry", "Key"}, 0)
                       .in("Signal")
                       .help(
                           "Hear the processed sound, what the processor subtracted, the delayed "
                           "input or the delayed external key.");
    Group<Point, 41> contour = group("Contour");
    Param reduction = decibels("Reduction", 0, 36, 0)
                          .meter()
                          .help("Largest spectral cut in the latest analysis frame, before Mix.");
    Param noise =
        percent("Aperiodic", 0)
            .withKey("aperiodic")
            .meter()
            .help("Estimated proportion of unpredictable energy above Edge during de-essing.");
    Param detector = decibels("Detector", -120, 48, -120)
                         .meter()
                         .help(
                             "Peak line level, sibilant band level, peak external line or noise "
                             "reference level.");

#include "audio.h"
#include "patches.h"

#include "print.h"

#include "edit.h"
#include "face.h"

#include "drawing.h"
};
