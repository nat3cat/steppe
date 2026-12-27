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

#include "ear.h"
#include "wing.h"

struct Mark {
    Param keep = decibels("Keep", -60, 0, -60)
                     .offAtMin()
                     .help(
                         "Relative amplitude of this band in a sound to pass. All twelve off "
                         "disables Keep.");
    Param reject = decibels("Reject", -60, 0, -60)
                       .offAtMin()
                       .help(
                           "Relative amplitude of this band in a sound to suppress. All twelve off "
                           "disables Reject.");
};

struct Ibis : Effect {
    static constexpr Info info = {
        .name = "Ibis",
        .id = "com.suppleaudio.ibis",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Gate, expander, ducking and transient shaper that can learn which sounds to follow.",
        .features = {"gate", "expander", "transient-shaper", "stereo"},
        .sidechain = true};
    Param mode = choice("Mode", {"Gate", "Expand", "Duck", "Shape"}, 0)
                     .in("Action")
                     .help(
                         "Open above threshold, expand below it, duck underneath the key, or shape "
                         "individual attacks.");
    Param threshold =
        decibels("Threshold", -90, 6, -36)
            .in("Action")
            .modulated()
            .smoothed(6)
            .help("Level that opens the gate or triggers the shaper, after matching.");
    Param gap = decibels("Hysteresis", 0, 30, 6)
                    .withKey("hysteresis")
                    .in("Action")
                    .activeUnless(mode, {"expand"})
                    .smoothed(8)
                    .help("How far below Threshold the key must fall before Hold can begin.");
    Param depth = decibels("Range", 0, 96, 30)
                      .withKey("range")
                      .in("Action")
                      .activeUnless(mode, {"shape"})
                      .smoothed(6)
                      .modulated()
                      .help("Maximum attenuation. At 96 dB a fully closed gate is silent.");
    Param slope = ratio("Ratio", 1, 12, 2)
                      .withKey("ratio")
                      .in("Action")
                      .activeWhen(mode, {"expand"})
                      .smoothed(6)
                      .help(
                          "Below Threshold, how many dB to lose at the output for each dB lost at "
                          "the input.");
    Param attack = milliseconds("Attack", 0, 300, .6)
                       .in("Motion")
                       .help(
                           "Time for a full opening or duck. In Expand this is the time to recover "
                           "63% of lost gain.");
    Param hold = milliseconds("Hold", 0, 1500, 36)
                     .in("Motion")
                     .help(
                         "Stay open this long after the key drops. In Shape this also separates "
                         "successive strikes.");
    Param release = milliseconds("Release", .25, 3000, 144)
                        .in("Motion")
                        .help(
                            "Time for a full close or return from ducking. In Expand this is the "
                            "time to take on 63% of a cut.");
    Param preview = choice("Lookahead", {"Live", "3 ms", "9 ms", "18 ms", "36 ms"}, 2)
                        .keys({"live", "ms3", "ms9", "ms18", "ms36"})
                        .withKey("lookahead")
                        .in("Motion")
                        .restarts()
                        .help(
                            "Spend two thirds identifying the sound, the rest anticipating its "
                            "arrival. Live adds no delay.");
    Param strike = decibels("Strike", -24, 18, 5)
                       .in("Shape")
                       .activeWhen(mode, {"shape"})
                       .smoothed(8)
                       .help("Change the start of a recognized sound.");
    Param body = decibels("Body", -30, 18, -3)
                     .in("Shape")
                     .activeWhen(mode, {"shape"})
                     .smoothed(8)
                     .help("Gain after the initial strike while the key is present.");
    Param length =
        milliseconds("Length", 1, 300, 38)
            .in("Shape")
            .activeWhen(mode, {"shape"})
            .smoothed(8)
            .help("Time to move from Strike to Body. Each detected onset restarts the transition.");
    Param retrigger =
        decibels("Retrigger", 1, 24, 8)
            .in("Shape")
            .activeWhen(mode, {"shape"})
            .help("Rise over the recent level needed to strike again before the gate has shut.");
    Param key = choice("Key", {"Input", "External"}, 0)
                    .in("Detection")
                    .help(
                        "Follow this input or a separate stereo key. Without a connected send, "
                        "External leaves the programme alone.");
    Param hp = frequency("Low Cut", 20, 8000, 20)
                   .withKey("low_cut")
                   .in("Detection")
                   .help("12 dB per octave high-pass on the key level. At 20 Hz this is off.");
    Param lp = frequency("High Cut", 120, 22000, 22000)
                   .withKey("high_cut")
                   .in("Detection")
                   .help("12 dB per octave low-pass on the key level. At 22 kHz this is off.");
    Param focus = percent("Selectivity", 83)
                      .withKey("selectivity")
                      .in("Detection")
                      .smoothed(6)
                      .modulated()
                      .help("Reduce the key level for a poor match. Zero ignores both profiles.");
    Group<Mark, 12> band = group("Band");
    Param listen =
        choice("Listen", {"Result", "Key", "Change", "Dry"}, 0)
            .in("Monitor")
            .help("Hear the output, filtered key, difference from dry, or the aligned input.");
    Param meter = decibels("Detector", -144, 24, -144)
                      .withKey("detector")
                      .meter()
                      .help("Peak key level after the cuts and spectral match.");
    Param gain = decibels("Gain", -96, 18, 0)
                     .withKey("gain_meter")
                     .meter()
                     .help("Current gain applied to both channels.");
    Param discount =
        decibels("Rejection", 0, 144, 0)
            .withKey("rejection")
            .meter()
            .help("Key level lost to a poor match. The gate acts on the remaining level.");

#include "audio.h"
#include "patches.h"

#include "edit.h"

#include "art.h"
#include "chart.h"
#include "panel.h"
};
