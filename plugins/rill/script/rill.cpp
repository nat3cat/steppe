// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/lettering.h"

#include "path.h"
#include "survey.h"

struct Rill : Effect {
    static constexpr Info info = {.name = "Rill",
                                  .id = "com.suppleaudio.rill",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Stereo gain, pan, width, polarity, phase and mono checks. "
                                      "Align microphones or a reference track.",
                                  .features = {"utility", "stereo"},
                                  .sidechain = true};

    Param trimA = decibels("Trim A", -24, 24, 0)
                      .in("Inputs")
                      .smoothed(6)
                      .help("Level of the left or mid input before the matrix.");
    Param trimB = decibels("Trim B", -24, 24, 0)
                      .in("Inputs")
                      .smoothed(6)
                      .help("Level of the right or side input before the matrix.");
    Param flipA =
        toggle("Invert A", false).in("Inputs").help("Reverse the polarity of the first input.");
    Param flipB =
        toggle("Invert B", false).in("Inputs").help("Reverse the polarity of the second input.");
    Param decode =
        toggle("Decode", false)
            .in("Inputs")
            .help("Read A as mid and B as side. Left is A plus B and right is A minus B.");
    Param swap = toggle("Swap", false).in("Inputs").help("Exchange left and right after decoding.");
    Param skew =
        continuous("Skew", -2048, 2048, 0, Unit::Samples)
            .in("Timing")
            .help("Positive delays B. Negative delays A. The earlier microphone should wait.");
    Param precision = toggle("Precision", false)
                          .in("Timing")
                          .restarts()
                          .help(
                              "Allow advances and full interpolation at small shifts. Adds 2064 "
                              "frames of latency.");
    Param offset = continuous("Offset", -2048, 2048, 0, Unit::Samples)
                       .in("Timing")
                       .activeWhen(precision)
                       .help("Move both inputs relative to the track. Negative advances the pair.");
    Param width = percent("Width", 100, 0, 200)
                      .in("Field")
                      .smoothed(8)
                      .modulated()
                      .help("Scale the difference signal. Zero folds to mono. The sum stays put.");
    Param low = toggle("Mono bass", false)
                    .withKey("mono_bass")
                    .in("Field")
                    .help("Remove low frequencies from the difference signal only.");
    Param corner = frequency("Below", 20, 720, 105)
                       .in("Field")
                       .activeWhen(low)
                       .smoothed(10)
                       .help("Corner of the 12 dB per octave high-pass on the side signal.");
    Param balance =
        percent("Balance", 0, -100, 100)
            .in("Field")
            .smoothed(6)
            .modulated()
            .help("Turn down the opposite channel. A positive balance favours the right.");
    Param gain = decibels("Gain", -90, 24, 0)
                     .in("Output")
                     .offAtMin()
                     .smoothed(8)
                     .modulated()
                     .help("Output level. Fully down silences the signal.");
    Param mute = toggle("Mute", false)
                     .in("Output")
                     .help("Fade the output to silence without losing the alignment display.");
    Param listen =
        choice("Listen", {"Stereo", "Mono", "Side", "Left", "Right", "Mid/Side"}, 0)
            .keys({"stereo", "mono", "side", "left", "right", "ms"})
            .in("Output")
            .help("Audition one component in both speakers or encode mid and side as A and B.");
    Param corr =
        continuous("Correlation", -1, 1, 0)
            .withKey("correlation")
            .meter()
            .help("Correlation of the stereo pair before Listen and Mute, averaged over 180 ms.");
    Param peak = decibels("Peak", -120, 48, -120)
                     .withKey("peak_meter")
                     .meter()
                     .help("Highest output sample with a short hold and a 24 dB per second fall.");

    void factoryPatches(Patches& p) {
        p.add("Straight through");
        p.add("Bass in the centre").set(low, true).set(corner, 124);
        p.add("Wide overheads").set(width, 127).set(gain, -1.8).set(low, true).set(corner, 171);
        p.add("A single speaker").set(listen, "mono");
        p.add("Side check").set(listen, "side");
        p.add("Mic pair").set(precision, true);
        p.add("Mid-side microphones").set(decode, true).set(trimB, -3).set(gain, -3);
        p.add("To mid-side").set(listen, "ms");
        p.add("From mid-side").set(decode, true);
        p.add("Exchange speakers").set(swap, true);
        p.add("Turn the pair over").set(flipA, true).set(flipB, true);
        p.add("Room on the right").set(skew, 302.5).set(trimB, -3).set(low, true);
    }

#include "audio.h"
#include "gesture.h"
#include "panel.h"
};
