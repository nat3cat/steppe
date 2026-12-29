// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/crest.h"
#include "../../common/script/decay.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/lettering.h"
#include "../../common/script/lookahead.h"
#include "../../common/script/window_mean.h"

constexpr int kTaps = 48, kHalf = 24;
#include "../../common/script/loudness.h"

#include "envelope.h"
#include "meter.h"
#include "reconstruction.h"

struct Kestrel : Effect {
    static constexpr Info info = {.name = "Kestrel",
                                  .id = "com.suppleaudio.kestrel",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Lookahead limiter with bass support, independent stereo "
                                      "recovery and an optional true peak detector.",
                                  .features = {"limiter", "mastering", "stereo"},
                                  .tail = 0};

    Param drive =
        decibels("Gain", -24, 36, 0)
            .withKey("gain")
            .in("Level")
            .smoothed(10)
            .modulated()
            .help("Gain before the limiter. Listen at equal gain to hear changes in shape.");
    Param limitDb = decibels("Ceiling", -36, 0, -1)
                        .withKey("ceiling")
                        .in("Level")
                        .smoothed(10)
                        .help(
                            "Maximum output sample in Limit mode. The optional 4x detector "
                            "estimates peaks between samples.");
    Param knee = decibels("Knee", 0, 12, 0)
                     .in("Level")
                     .smoothed(10)
                     .help("Spread the transition across this many dB, centred on the ceiling.");
    Param release = milliseconds("Release", 1, 1500, 85)
                        .in("Recovery")
                        .help("Time to give back 63% of the dB lost to an isolated peak.");
    Param weight =
        percent("Weight", 65)
            .in("Recovery")
            .smoothed(8)
            .help("Use energy over 32 ms to steady the reduction between the peaks of a low note.");
    Param impact =
        percent("Impact", 100)
            .in("Stereo")
            .smoothed(8)
            .help("Link the channels at an attack. At 100% both turn down by the same amount.");
    Param recovery = percent("Return", 100)
                         .withKey("return")
                         .in("Stereo")
                         .smoothed(8)
                         .help(
                             "Link the channels as the reduction lets go. Lower to let quiet "
                             "detail recover independently.");
    Param lead = choice("Lookahead", {"Live", "0.5 ms", "1.5 ms", "4 ms", "9 ms", "18 ms"}, 3)
                     .keys({"live", "ms05", "ms15", "ms4", "ms9", "ms18"})
                     .withKey("lookahead")
                     .in("Timing")
                     .restarts()
                     .help("Time to ease into the peak. Live has no delay with Sample detection.");
    Param detect = choice("Detector", {"Sample", "4x intersample"}, 0)
                       .keys({"sample", "x4"})
                       .withKey("detector")
                       .in("Timing")
                       .restarts()
                       .help("Oversample only the detector and peak meter at 4x. Adds 144 frames.");
    Param listen = choice("Listen", {"Limit", "Equal gain", "Removed", "Dry"}, 0)
                       .keys({"limit", "equal", "removed", "dry"})
                       .in("Listen")
                       .help(
                           "The limited output, the result with Gain undone, the difference from "
                           "dry, or the aligned input. Only Limit enforces the ceiling.");
    Param reduction = decibels("Reduction", 0, 96, 0)
                          .meter()
                          .help("Larger gain reduction of the pair, with a short peak hold.");
    Param peakMeter = decibels("Peak", -120, 36, -120)
                          .withKey("peak_meter")
                          .meter()
                          .help("Listening output, measured with the selected detector.");
    Param loud = decibels("Momentary", -120, 36, -120)
                     .withKey("momentary")
                     .meter()
                     .help("K-weighted loudness over the last 400 ms, in LUFS.");

#include "audio.h"
#include "factory.h"
#include "gesture.h"
#include "panel.h"
#include "scope.h"
};
