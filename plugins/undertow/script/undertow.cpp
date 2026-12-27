// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/crest.h"
#include "../../common/script/decay.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/key_cuts.h"
#include "../../common/script/lettering.h"
#include "../../common/script/lookahead.h"

#include "dynamics.h"
#include "key_filter.h"

#include "layout.h"

struct Undertow : Effect {
    static constexpr Info info = {
        .name = "Undertow",
        .id = "com.suppleaudio.undertow",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Stereo and mid-side compression with programmable recovery and a filtered sidechain.",
        .features = {"compressor", "stereo"},
        .sidechain = true};

    Param threshold = decibels("Threshold", -60, 6, -18)
                          .in("Curve")
                          .modulated()
                          .smoothed(8)
                          .help("Detector level at the middle of the knee.");
    Param slope =
        ratio("Ratio", 1, 40, 3)
            .withKey("ratio")
            .in("Curve")
            .smoothed(8)
            .help("How many dB above the knee make one dB at the output, until Range is reached.");
    Param knee = decibels("Knee", 0, 36, 9)
                     .in("Curve")
                     .smoothed(8)
                     .help("Width of the bends into compression and back to unity slope.");
    Param range = decibels("Range", 0, 36, 24)
                      .in("Curve")
                      .smoothed(8)
                      .modulated()
                      .help("Maximum reduction, even on the loudest peaks.");
    Param attack = milliseconds("Attack", 0.025, 300, 12)
                       .in("Timing")
                       .help("Time to apply 63% of a step in gain reduction.");
    Param hold =
        milliseconds("Hold", 0, 500, 0)
            .in("Timing")
            .help("Wait this long after the last increase in gain reduction before releasing.");
    Param release = milliseconds("Release", 5, 3000, 105)
                        .in("Timing")
                        .help("Base time to recover 63% of the way toward a lower reduction.");
    Param memory = percent("Memory", 34)
                       .in("Timing")
                       .help(
                           "Sustained compression charges a slow envelope. At full charge release "
                           "can take four times as long.");
    Param lookahead = choice("Lookahead", {"Off", "1 ms", "3 ms", "6 ms", "12 ms"}, 0)
                          .keys({"off", "ms1", "ms3", "ms6", "ms12"})
                          .in("Timing")
                          .restarts()
                          .help(
                              "Let the detector see peaks ahead of time. Adds the selected delay "
                              "and restarts processing.");
    Param mode =
        choice("Channels", {"Stereo", "Mid + Side", "Mid", "Side"}, 0)
            .keys({"stereo", "mid_side", "mid", "side"})
            .withKey("channels")
            .in("Image")
            .help("Act on left and right, centre and width separately, or just one of the two.");
    Param link =
        percent("Link", 100)
            .in("Image")
            .smoothed(8)
            .activeWhen(mode, {"stereo", "mid_side"})
            .help("From independent gain changes to both following the stronger reduction.");
    Param key = choice("Source", {"Input", "External"}, 0)
                    .withKey("source")
                    .in("Detector")
                    .help(
                        "Use the programme or an external key. A disconnected key requests no "
                        "compression.");
    Param lowCut = frequency("Low Cut", 20, 8000, 20)
                       .withKey("low_cut")
                       .in("Detector")
                       .help("High-pass the key at 12 dB per octave. Fully left opens the filter.");
    Param highCut =
        frequency("High Cut", 150, 22000, 22000)
            .withKey("high_cut")
            .in("Detector")
            .help("Low-pass the key at 12 dB per octave. Fully right opens the filter.");
    Param tilt = decibels("Tilt", -18, 18, 0)
                     .in("Detector")
                     .help("Treble relative to bass in the key, split around 1.5 kHz.");
    Param average =
        percent("RMS", 32)
            .withKey("rms")
            .in("Detector")
            .smoothed(8)
            .help("Blend peak and mean-square energy. At 100% a sine reads 3 dB below its peak.");
    Param mix =
        percent("Mix", 100)
            .in("Listen")
            .modulated()
            .smoothed(10)
            .help("Blend the compressed signal with latency-aligned dry audio before output trim.");
    Param match =
        toggle("Match", false)
            .in("Listen")
            .help("Follow the power lost to compression with up to 12 dB of slow makeup gain.");
    Param output = decibels("Output", -24, 24, 0)
                       .in("Listen")
                       .modulated()
                       .smoothed(12)
                       .help("Final level after the blend and gain matching.");
    Param monitor = choice("Monitor", {"Result", "Key", "Removed", "Bypass"}, 0)
                        .in("Listen")
                        .help(
                            "Listen to the mix, filtered detector input, audio removed before "
                            "makeup, or clean input.");

    Param reduction = decibels("Reduction", 0, 36, 0)
                          .meter()
                          .help("Largest active gain reduction in dB before the blend.");
    Param keyLevel = decibels("Detector", -120, 24, -120)
                         .meter()
                         .help("Driving level after filtering, detection and lookahead.");
    Param makeup =
        decibels("Makeup", 0, 12, 0).meter().help("Gain from matching, before output trim.");

#include "audio.h"
#include "gesture.h"

#include "display.h"
#include "panel.h"

#include "patches.h"
};
