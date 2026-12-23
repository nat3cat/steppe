// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/lettering.h"
#include "../../common/script/lookahead.h"

#include "projection.h"

#include "material.h"

struct Silt : Effect {
    static constexpr Info info = {
        .name = "Silt",
        .id = "com.suppleaudio.silt",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description = "Saturation from a bed of slipping springs with adjustable memory and load.",
        .features = {"distortion", "stereo"}};

    Param drive = decibels("Drive", -18, 42, 3)
                      .in("Pressure")
                      .smoothed(8)
                      .modulated()
                      .help("Push into the springs. The same gain comes off after shaping.");
    Param knee =
        percent("Hardness", 18)
            .withKey("hardness")
            .in("Pressure")
            .smoothed(15)
            .modulated()
            .help("Spread the points of first slip or bring every layer to the same hard limit.");
    Param bias = percent("Bias", 0, -100, 100)
                     .in("Pressure")
                     .smoothed(15)
                     .modulated()
                     .help("Positive softens the positive half first. Raises even harmonics.");
    Param drag = percent("Memory", 28)
                     .withKey("memory")
                     .in("Material")
                     .smoothed(10)
                     .help("How far a spring can move its rest position after it slips.");
    Param time = milliseconds("Relax", .15, 240, 24)
                     .withKey("relax")
                     .in("Material")
                     .smoothed(20)
                     .help(
                         "Time for a displaced anchor to recover by 63%. Heat cools on a longer "
                         "time scale.");
    Param sag = percent("Heat", 12)
                    .withKey("heat")
                    .in("Material")
                    .smoothed(10)
                    .help("Reduce the force needed for slip as a loud passage warms the material.");
    Param emphasis = decibels("Tilt", -18, 18, 0)
                         .withKey("tilt")
                         .in("Focus")
                         .smoothed(15)
                         .help(
                             "Positive drives the highs first, negative the lows. The opposite "
                             "tilt follows shaping.");
    Param pivot = frequency("Pivot", 40, 11000, 960)
                      .in("Focus")
                      .smoothed(15)
                      .help("Pole of the shelf before the springs. The return shelf undoes it.");
    Param dc = toggle("DC block", true)
                   .withKey("dc_block")
                   .in("Focus")
                   .help("Remove offset from the wet signal with a 5 Hz high-pass.");
    Param target = choice("Place", {"Stereo", "Mid", "Side"}, 0)
                       .withKey("place")
                       .in("Signal")
                       .help(
                           "Process the channels separately with shared heat, only their sum, or "
                           "only their difference.");
    Param recover = percent("Recover", 68)
                        .in("Signal")
                        .smoothed(12)
                        .help(
                            "Return the predicted fundamental lost on a quarter-scale sine without "
                            "changing gain with the music.");
    Param trim = decibels("Trim", -36, 24, 0)
                     .in("Signal")
                     .smoothed(8)
                     .help("Output level of the treated component before the parallel blend.");
    Param mix = percent("Mix", 100)
                    .in("Signal")
                    .smoothed(8)
                    .modulated()
                    .help("Blend in the treated signal. Zero gives exact delayed dry.");
    Param listen = choice("Listen", {"Mix", "Change", "Dry"}, 0)
                       .in("Signal")
                       .help("Listen to the blend, the change from dry, or latency-aligned dry.");
    Param quality = choice("Oversampling", {"Off", "2x", "4x", "8x"}, 0)
                        .keys({"off", "x2", "x4", "x8"})
                        .withKey("oversampling")
                        .in("Signal")
                        .restarts()
                        .help(
                            "Off processes at project rate. Higher rates add linear-phase "
                            "filtering and latency.");

    Param heatMeter =
        percent("Temperature", 0)
            .withKey("temperature")
            .meter()
            .help("Stored heat from the pressure at the springs, before the Heat control.");
    Param peak = decibels("Peak", -120, 60, -120)
                     .withKey("peak_meter")
                     .meter()
                     .help("Highest output sample with a short hold and slow return.");

#include "audio.h"
#include "factory.h"
#include "gesture.h"
#include "panel.h"
#include "plot.h"
};
