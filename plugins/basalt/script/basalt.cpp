// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/lettering.h"
#include "../../common/script/lookahead.h"
#include "../../common/script/valve.h"

#include "amplifier.h"

#include "motor.h"

#include "air.h"

#include "panel.h"
#include "response.h"

struct Basalt : Effect {
    static constexpr Info info = {.name = "Basalt",
                                  .id = "com.suppleaudio.basalt",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "An electric guitar, bass and keyboard amp. Move two "
                                      "microphones over a working loudspeaker.",
                                  .features = {"distortion", "stereo"}};

    Param stage = choice("Head", {"Line", "Single", "Twin", "Stack"}, 1)
                      .in("Head")
                      .help(
                          "Run the enclosure alone or drive one, two or three preamp stages into "
                          "the power pair.");
    Param drive =
        decibels("Drive", -12, 42, 7)
            .smoothed(12)
            .modulated()
            .in("Head")
            .activeUnless(stage, {"line"})
            .help(
                "Input gain before the first grid. Each extra stage drives its successor harder.");
    Param cut =
        frequency("Tight", 18, 390, 62)
            .smoothed(16)
            .in("Head")
            .activeUnless(stage, {"line"})
            .help("Low cut before saturation. Keep the low strings from breaking up first.");
    Param bias =
        percent("Bias", 28, -100, 100)
            .smoothed(15)
            .in("Head")
            .activeUnless(stage, {"line"})
            .help(
                "Favor one half of the waveform. At zero, the rails and overload recovery match.");
    Param bass = decibels("Bass", -15, 15, 1.5)
                     .smoothed(16)
                     .in("Tone")
                     .activeUnless(stage, {"line"})
                     .help("Low shelf at 170 Hz before the power pair.");
    Param mid = decibels("Middle", -15, 15, -2.5)
                    .smoothed(16)
                    .in("Tone")
                    .activeUnless(stage, {"line"})
                    .help("Broad mid boost or cut before the power pair.");
    Param centre = frequency("Centre", 180, 3100, 660)
                       .smoothed(16)
                       .in("Tone")
                       .activeUnless(stage, {"line"})
                       .help("Frequency of the mid band.");
    Param treble = decibels("Treble", -15, 15, 2)
                       .smoothed(16)
                       .in("Tone")
                       .activeUnless(stage, {"line"})
                       .help("High shelf at 1.9 kHz before the power pair.");
    Param power = decibels("Power", -18, 24, 1)
                      .smoothed(12)
                      .modulated()
                      .in("Head")
                      .activeUnless(stage, {"line"})
                      .help(
                          "Drive the output pair and the shared supply. Turn up for power-stage "
                          "compression.");
    Param sag = percent("Sag", 38)
                    .smoothed(16)
                    .in("Head")
                    .activeUnless(stage, {"line"})
                    .help("Let a loud chord lower the supply voltage for the next note.");
    Param cone = choice("Speaker", {"Pocket", "Open", "Closed", "Deep"}, 1)
                     .in("Cabinet")
                     .help(
                         "Choose a small eight, open ten, closed twelve or deep fifteen inch "
                         "driver and enclosure.");
    Param brake = percent("Brake", 79)
                      .smoothed(24)
                      .in("Cabinet")
                      .help(
                          "Lower the amplifier's output impedance. More damping shortens the bass "
                          "resonance.");
    Param breakup = percent("Breakup", 55)
                        .smoothed(24)
                        .in("Cabinet")
                        .help(
                            "Move from smooth piston motion towards independent modes of the paper "
                            "cone and cap.");
    Param edge = percent("Edge", 52)
                     .smoothed(24)
                     .in("Cabinet")
                     .help("Admit more upper harmonics through the voice coil and the cone.");
    Param aKind = choice("A mic", {"Coil", "Ribbon", "Pencil"}, 0)
                      .in("Mic A")
                      .withKey("a.mic")
                      .help(
                          "Moving coil with a presence peak, a figure-eight ribbon or a small "
                          "cardioid condenser.");
    Param aRadius =
        percent("A radius", 19, 0, 120)
            .in("Mic A")
            .withKey("a.radius")
            .help("Across the cone from its centre. 100% is the outer edge of the surround.");
    Param aDepth = continuous("A distance", .012, .8, 0.045, Unit::Meters)
                       .curved(Curve::Log)
                       .in("Mic A")
                       .withKey("a.distance")
                       .help("Metres from the front of the grille. Move closer for more bass.");
    Param aAim = degrees("A angle", -70, 70, 0)
                     .in("Mic A")
                     .withKey("a.angle")
                     .help("Point a positive angle towards the centre of the cone.");
    Param bKind = choice("B mic", {"Coil", "Ribbon", "Pencil"}, 1)
                      .in("Mic B")
                      .withKey("b.mic")
                      .help(
                          "Moving coil with a presence peak, a figure-eight ribbon or a small "
                          "cardioid condenser.");
    Param bRadius =
        percent("B radius", 66, 0, 120)
            .in("Mic B")
            .withKey("b.radius")
            .help("Across the cone from its centre. 100% is the outer edge of the surround.");
    Param bDepth = continuous("B distance", .012, .8, 0.144, Unit::Meters)
                       .curved(Curve::Log)
                       .in("Mic B")
                       .withKey("b.distance")
                       .help("Metres from the front of the grille. Move closer for more bass.");
    Param bAim = degrees("B angle", -70, 70, 28)
                     .in("Mic B")
                     .withKey("b.angle")
                     .help("Point a positive angle towards the centre of the cone.");
    Param align = toggle("Align", true)
                      .in("Pair")
                      .help(
                          "Delay the nearer microphone until the average path lengths agree. Keeps "
                          "the colour of each mic.");
    Param invert = toggle("Flip B", false)
                       .in("Pair")
                       .help("Reverse B polarity, including when listening to it alone.");
    Param balance = percent("Blend", 27)
                        .smoothed(12)
                        .modulated()
                        .in("Pair")
                        .help("Crossfade from A to B. The midpoint gives them equal voltage.");
    Param spread = percent("Spread", 0, -100, 100)
                       .smoothed(12)
                       .in("Pair")
                       .help(
                           "Separate the mics in stereo. At full spread and equal blend, A is on "
                           "the left and B on the right. Negative swaps them.");
    Param listen = choice("Listen", {"Pair", "A", "B", "Head", "Dry"}, 0)
                       .in("Output")
                       .help(
                           "Hear the microphone mix, either microphone, the amp without the "
                           "cabinet, or the unprocessed input.");
    Param output =
        decibels("Output", -42, 18, -6)
            .smoothed(8)
            .in("Output")
            .help("Final trim for the microphone and head taps. Dry always stays at unity.");
    Param quality = choice("Oversampling", {"Off", "2x", "4x", "8x"}, 0)
                        .keys({"off", "x2", "x4", "x8"})
                        .withKey("oversampling")
                        .restarts()
                        .in("Output")
                        .help(
                            "Off runs at project rate. Raise the processing rate in the head for "
                            "greater alias rejection, at extra latency and CPU cost.");
    Param supply =
        percent("Voltage", 100)
            .meter()
            .in("Meters")
            .help("Fraction of the unloaded supply voltage available at the power pair.");
    Param peak = decibels("Peak", -120, 60, -120)
                     .meter()
                     .in("Meters")
                     .help("Highest output sample in either channel, with hold and return.");

#include "audio.h"
#include "controls.h"

#include "head.h"
#include "studio.h"

#include "guide.h"
#include "monitor.h"

#include "gestures.h"

#include "draw.h"
#include "sounds.h"
};
