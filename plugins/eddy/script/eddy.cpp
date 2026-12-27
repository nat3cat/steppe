// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/decay.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/lettering.h"
#include "../../common/script/lfo.h"
#include "../../common/script/lookahead.h"
#include "../../common/script/note_values.h"
#include "curve.h"
#include "face.h"
#include "paths.h"

struct Eddy : Effect {
    static constexpr Info info = {.name = "Eddy",
                                  .id = "com.suppleaudio.eddy",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Draw a stereo path through chorus, through-zero flanging, "
                                      "phase or tremolo. Let a second track steer it.",
                                  .features = {"chorus", "flanger", "phaser", "stereo"},
                                  .sidechain = true};
    Param mode =
        choice("Motion", {"Chorus", "Flange", "Phase", "Pulse"}, 0)
            .in("Motion")
            .help("Follow the path with moving voices, a short delay, phase notches or amplitude.");
    Param grid = choice("Cycle",
                        {"Free", "4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/8", "1/16", "1/32",
                         "1/4 T", "1/8 T", "1/16 T", "1/4 D", "1/8 D", "Park"},
                        0)
                     .keys({"free", "bar4", "bar2", "bar", "n2", "n4", "n8", "n16", "n32", "t4",
                            "t8", "t16", "d4", "d8", "park"})
                     .in("Motion")
                     .help(
                         "Clock one lap in Hz or note values. Park holds at Start until pushed by "
                         "a signal.");
    Param rate = frequency("Rate", .012, 16, .375)
                     .activeWhen(grid, {"Free"})
                     .in("Motion")
                     .help("Number of laps per second when Cycle is free.");
    Param start = degrees("Start", 0, 360, 0)
                      .in("Motion")
                      .help("Rotation along the path. In Park this sets the play position.");
    Param spread = percent("Separation", 100)
                       .smoothed(16)
                       .in("Motion")
                       .help(
                           "At zero both channels follow Left. At full separation each follows its "
                           "own coordinate.");
    Param drift = percent("Drift", 32)
                      .activeUnless(grid, {"park"})
                      .smoothed(25)
                      .in("Motion")
                      .help("Make the time between steps uneven over a slow second cycle.");
    Param source =
        choice("Follow", {"Off", "Input", "Key"}, 0)
            .in("Follow")
            .help(
                "Bend the movement in response to the program or a second track on the sidechain.");
    Param push = degrees("Push", -180, 180, 92)
                     .activeUnless(source, {"off"})
                     .in("Follow")
                     .help("Farthest the envelope can move the play position in either direction.");
    Param release = milliseconds("Settle", 12, 3400, 230)
                        .activeUnless(source, {"off"})
                        .in("Follow")
                        .help("Time for the envelope to fall by 20 dB when the sound stops.");

    Param time = milliseconds("Time", .5, 46, 12.3)
                     .smoothed(30)
                     .in("Chorus")
                     .activeWhen(mode, {"chorus"})
                     .help("Average delay of the chorus voices behind the dry sound.");
    Param depth = milliseconds("Travel", 0, 15, 3.6)
                      .curved(Curve::Pow, 2)
                      .smoothed(30)
                      .in("Chorus")
                      .activeWhen(mode, {"chorus"})
                      .help("Peak movement on either side of the nominal delay.");
    Param voices = integer("Voices", 1, unison, 2)
                       .in("Chorus")
                       .activeWhen(mode, {"chorus"})
                       .help(
                           "Number of read heads spaced around the path. A single fully wet head "
                           "gives vibrato.");
    Param fan = percent("Fan", 46)
                    .in("Chorus")
                    .activeWhen(mode, {"chorus"})
                    .activeAbove(voices, 1)
                    .help("Spread the resting delays of the voices on either side of Time.");

    Param offset = milliseconds("Offset", -7.75, 14, 2.3)
                       .curved(Curve::Linear)
                       .smoothed(32)
                       .in("Flange")
                       .activeWhen(mode, {"flange"})
                       .help(
                           "Centre of the moving comb relative to the dry sound. Enable Through "
                           "for negative delays.");
    Param span = milliseconds("Reach", 0, 8, 2.12)
                     .curved(Curve::Pow, 2)
                     .smoothed(32)
                     .in("Flange")
                     .activeWhen(mode, {"flange"})
                     .help(
                         "Maximum travel on either side of Offset. The reader stays at least four "
                         "frames behind the input.");
    Param through = toggle("Through", false)
                        .restarts()
                        .in("Flange")
                        .help(
                            "Make room for sweeps through zero. Adds eight milliseconds of latency "
                            "in every mode.");

    Param centre = frequency("Centre", 32, 12000, 830)
                       .smoothed(25)
                       .in("Phase")
                       .activeWhen(mode, {"phase"})
                       .help("Geometric centre of the all-pass tuning frequencies.");
    Param sweep = continuous("Sweep", 0, 5, 1.68)
                      .smoothed(22)
                      .in("Phase")
                      .activeWhen(mode, {"phase"})
                      .help("Octaves of travel up and down from Centre.");
    Param notches = integer("Notches", 1, pairs, 3)
                        .in("Phase")
                        .activeWhen(mode, {"phase"})
                        .help("One pair of energy-preserving all-pass sections per notch.");
    Param spacing = continuous("Spacing", 0, 7, 2.35)
                        .smoothed(22)
                        .in("Phase")
                        .activeWhen(mode, {"phase"})
                        .activeAbove(notches, 1)
                        .help("Total spread of the all-pass tuning frequencies in octaves.");

    Param action = choice("Pulse law", {"Gain", "Pan", "Bipolar"}, 0)
                       .in("Pulse")
                       .activeWhen(mode, {"pulse"})
                       .help(
                           "Level per channel, constant-power rotation by the channel difference, "
                           "or polarity-changing tremolo.");
    Param amount = percent("Amount", 82)
                       .smoothed(14)
                       .in("Pulse")
                       .activeWhen(mode, {"pulse"})
                       .help("Strength of the amplitude movement or pan rotation.");

    Param feedback =
        percent("Feedback", 0, -95, 95)
            .smoothed(20)
            .in("Return")
            .activeUnless(mode, {"pulse"})
            .help(
                "Send a share of the moving sound around again. Negative values flip the return.");
    Param twist = degrees("Turn", -90, 90, 0)
                      .in("Return")
                      .activeUnless(mode, {"pulse"})
                      .help(
                          "Rotate the stereo pair on each repeat. At 90 degrees left returns on "
                          "the right, right inverted on the left.");
    Param shade =
        frequency("Damping", 300, 22000, 10500)
            .in("Return")
            .activeUnless(mode, {"pulse"})
            .help("Roll off highs inside the feedback loop. Maximum leaves them unchanged.");
    Param low = frequency("Low cut", 20, 1900, 20)
                    .in("Output")
                    .help("Thin the wet path before blending. Minimum leaves bass intact.");
    Param invert = toggle("Invert", false)
                       .in("Output")
                       .help("Reverse the wet polarity. At half mix identical sounds cancel.");
    Param mix = percent("Mix", 50).smoothed(14).modulated().in("Output").help(
        "Use half for full-depth combs. Full wet for a send. Power changes the chorus blend.");
    Param power = toggle("Power", true)
                      .in("Output")
                      .activeWhen(mode, {"chorus"})
                      .help(
                          "Equal power when blending chorus voices with dry audio. Off gives a "
                          "linear crossfade.");
    Param output = decibels("Output", -24, 18, 0)
                       .smoothed(15)
                       .in("Output")
                       .help("Trim the result after blending.");
    Group<Knot, points> path = group("Knot");

    Param cursorL = percent("Sweep left", 0, -100, 100)
                        .meter()
                        .help("Horizontal position of the first moving voice.");
    Param cursorR = percent("Sweep right", 0, -100, 100)
                        .meter()
                        .help("Right sweep of the first moving voice after Separation.");
#include "controls.h"
#include "draw.h"
#include "engine.h"
#include "gestures.h"
#include "help.h"
#include "scope.h"
#include "sounds.h"
#include "switches.h"
};
