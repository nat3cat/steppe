// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/decay.h"
#include "../../common/script/entry.h"
#include "../../common/script/halfband.h"
#include "../../common/script/lettering.h"
#include "../../common/script/note_name.h"

#include "comb.h"
#include "listen.h"
#include "temper.h"

#include "dial.h"

struct Wren : Effect {
    static constexpr Info info = {
        .name = "Wren",
        .id = "com.suppleaudio.wren",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Strobe tuner for a single note. See pitch drift, partials and string stiffness, tune "
            "to a temperament or play a reference tone.",
        .features = {"analyzer", "utility", "stereo"}};

    Param course =
        choice("Target",
               {"Chromatic", "Fixed", "Guitar", "Drop D", "DADGAD", "Seven string", "Bass",
                "Violin", "Viola", "Cello"},
               0)
            .withKey("target")
            .keys({"chromatic", "fixed", "guitar", "drop_d", "dadgad", "seven", "bass", "violin",
                   "viola", "cello"})
            .help("Follow the closest note, lock one key or follow the nearest open string.");
    Param fixed =
        integer("Key", 12, 108, 69)
            .withKey("key")
            .help("MIDI key for the reference oscillator and for a fixed target. A4 is 69.");
    Param concert = continuous("A4", 392, 493, 440, Unit::Hertz)
                        .withKey("concert")
                        .help("A4 in Hertz. This pitch stays fixed in every temperament.");
    Param tuning = choice("Temperament", {"Equal", "Pure", "Fifths", "Meantone", "Custom"}, 0)
                       .withKey("temperament")
                       .help(
                           "Equal semitones, just ratios, pure fifths, quarter-comma meantone or "
                           "your own offsets.");
    Param tonic =
        choice("Root", {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"}, 0)
            .keys({"c", "cs", "d", "eb", "e", "f", "fs", "g", "ab", "a", "bb", "b"})
            .activeWhen(tuning, {"Pure", "Fifths", "Meantone"})
            .help("Place the pure or tempered intervals relative to this note.");
    Param stretch =
        cents("Octave", -20, 20, 0).help("Extra cents per octave above A4, subtracted below it.");
    Param window = cents("Tolerance", 0.1, 15, 2)
                       .help("The central band lights within this many cents of the target.");
    Param channel = choice("Input", {"Auto", "Left", "Right", "Mid", "Side"}, 0)
                        .help(
                            "Auto listens to the stronger channel. Choose Mid for the sum, Side "
                            "for the difference.");
    Param gate = decibels("Gate", -100, -24, -65)
                     .help("Weakest peak level at which a new note can register.");
    Param response = milliseconds("Smoothing", 0, 600, 78)
                         .help(
                             "Time for the needle to settle within 37 percent of its initial "
                             "error. Strobes always follow the measured phase.");
    Param monitor = choice("Monitor", {"Through", "Mute", "Tone", "Blend"}, 0)
                        .help(
                            "Pass the input, mute the output, play Key or add Key to the input. "
                            "Analysis stays on the input.");
    Param level = decibels("Tone level", -60, -6, -24)
                      .activeWhen(monitor, {"Tone", "Blend"})
                      .help("Peak level of the sine reference.");
    Param dC =
        cents("C offset", -45, 45, 0)
            .in("Custom")
            .withKey("c_offset")
            .activeWhen(tuning, {"Custom"})
            .help("Cents from equal temperament at C. The A offset is subtracted from every note.");
    Param dCs =
        cents("C# offset", -45, 45, 0)
            .in("Custom")
            .withKey("cs_offset")
            .activeWhen(tuning, {"Custom"})
            .help(
                "Cents from equal temperament at C#. The A offset is subtracted from every note.");
    Param dD =
        cents("D offset", -45, 45, 0)
            .in("Custom")
            .withKey("d_offset")
            .activeWhen(tuning, {"Custom"})
            .help("Cents from equal temperament at D. The A offset is subtracted from every note.");
    Param dEb =
        cents("Eb offset", -45, 45, 0)
            .in("Custom")
            .withKey("eb_offset")
            .activeWhen(tuning, {"Custom"})
            .help(
                "Cents from equal temperament at Eb. The A offset is subtracted from every note.");
    Param dE =
        cents("E offset", -45, 45, 0)
            .in("Custom")
            .withKey("e_offset")
            .activeWhen(tuning, {"Custom"})
            .help("Cents from equal temperament at E. The A offset is subtracted from every note.");
    Param dF =
        cents("F offset", -45, 45, 0)
            .in("Custom")
            .withKey("f_offset")
            .activeWhen(tuning, {"Custom"})
            .help("Cents from equal temperament at F. The A offset is subtracted from every note.");
    Param dFs =
        cents("F# offset", -45, 45, 0)
            .in("Custom")
            .withKey("fs_offset")
            .activeWhen(tuning, {"Custom"})
            .help(
                "Cents from equal temperament at F#. The A offset is subtracted from every note.");
    Param dG =
        cents("G offset", -45, 45, 0)
            .in("Custom")
            .withKey("g_offset")
            .activeWhen(tuning, {"Custom"})
            .help("Cents from equal temperament at G. The A offset is subtracted from every note.");
    Param dAb =
        cents("Ab offset", -45, 45, 0)
            .in("Custom")
            .withKey("ab_offset")
            .activeWhen(tuning, {"Custom"})
            .help(
                "Cents from equal temperament at Ab. The A offset is subtracted from every note.");
    Param dA =
        cents("A offset", -45, 45, 0)
            .in("Custom")
            .withKey("a_offset")
            .activeWhen(tuning, {"Custom"})
            .help("Cents from equal temperament at A. The A offset is subtracted from every note.");
    Param dBb =
        cents("Bb offset", -45, 45, 0)
            .in("Custom")
            .withKey("bb_offset")
            .activeWhen(tuning, {"Custom"})
            .help(
                "Cents from equal temperament at Bb. The A offset is subtracted from every note.");
    Param dB =
        cents("B offset", -45, 45, 0)
            .in("Custom")
            .withKey("b_offset")
            .activeWhen(tuning, {"Custom"})
            .help("Cents from equal temperament at B. The A offset is subtracted from every note.");

    Param frequencyIn = continuous("Pitch", 0, 5000, 0, Unit::Hertz)
                            .meter()
                            .help(
                                "Frequency of the first partial, estimated from the others when "
                                "absent. Zero for no lock.");
    Param noteIn =
        integer("Nearest", 0, 108, 0).meter().help("Target MIDI note. Zero for no lock.");
    Param aim = continuous("Aim", 0, 6200, 0, Unit::Hertz)
                    .meter()
                    .help("Target frequency for the selected temperament.");
    Param difference = cents("Deviation", -10800, 10800, 0)
                           .meter()
                           .help("Pitch error in cents. Positive means sharp.");
    Param beat =
        continuous("Beats", -6200, 5000, 0, Unit::Hertz)
            .meter()
            .help("Signed frequency difference from the target. Its magnitude is the beat rate.");
    Param confidence =
        percent("Clarity", 0).meter().help("How much of the measured power the partials explain.");
    Param stiffness =
        continuous("Stiffness", 0, 5000, 0)
            .meter()
            .help("Estimated stretch coefficient in parts per million from the resolved modes.");
    Param heard = integer("Partials", 0, 16, 0)
                      .meter()
                      .help("Number of resolved harmonics used for the reading.");
    Param strength =
        decibels("Level", -120, 48, -120)
            .meter()
            .help("Peak-equivalent level at the detector, before muting or the reference.");

#include "audio.h"
#include "controls.h"
#include "gauge.h"
#include "panel.h"

#include "instructions.h"

#include "face.h"
#include "gestures.h"
#include "patches.h"
};
