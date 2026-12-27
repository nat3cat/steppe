// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/decay.h"
#include "../../common/script/divide.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/lettering.h"
#include "../../common/script/lookahead.h"
#include "../../common/script/ring.h"
#include "../../common/script/valve.h"

#include "../../common/script/travel.h"

#include "../../common/script/rotary.h"

#include "layout.h"

struct Whorl : Effect {
    static constexpr Info info = {
        .name = "Whorl",
        .id = "com.suppleaudio.whorl",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Rotary speaker. Spin the horn and bass drum independently and move the microphones "
            "around the cabinet.",
        .features = {"com.suppleaudio:rotary-speaker", "chorus", "stereo"}};
    Param speed = choice("Speed", {"Park", "Slow", "Fast"}, 1)
                      .in("Motors")
                      .help("Switch both belts together. Park brakes and then indexes the rotors.");
    Param direction = choice("Rotation", {"Oppose", "Pair", "Flip", "Back"}, 0)
                          .withKey("direction")
                          .keys({"counter", "together", "reverse", "both_back"})
                          .in("Motors")
                          .help(
                              "Horn clockwise and drum opposite, both clockwise, the opposite pair "
                              "or both counterclockwise.");
    Param wear = percent("Belt play", 12)
                     .smoothed(40)
                     .in("Motors")
                     .help(
                         "A slightly eccentric pulley varies the speed a little more on one side "
                         "of the orbit.");

    Param hornGear = choice("Horn clutch", {"Follow", "Park", "Slow", "Fast"}, 0)
                         .in("Horn")
                         .help("Follow Speed or hold just this motor in one gear.");
    Param hornSlow =
        frequency("Horn slow", .034, 3., 0.79).in("Horn").help("Low gear in turns per second.");
    Param hornFast =
        frequency("Horn fast", 1., 12., 6.73).in("Horn").help("High gear in turns per second.");
    Param hornRamp = milliseconds("Horn ramp", 25, 12000, 940)
                         .in("Horn")
                         .help(
                             "Approximate time to reach ninety percent of a new speed. Coasting "
                             "down takes longer.");
    Param hornArm =
        continuous("Horn radius", 0., .30, 0.157, Unit::Meters)
            .in("Horn")
            .smoothed(140)
            .help(
                "Distance from axle to acoustic centre. A larger circle bends the pitch further.");
    Param hornMark =
        degrees("Horn mark", 0, 360, 36)
            .in("Horn")
            .help("Direction at rest and at the start of playback. Zero faces forward.");
    Param twin = percent("Second horn", 13)
                     .smoothed(25)
                     .in("Horn")
                     .help(
                         "Open the other end of the treble rotor. At full level the horn pattern "
                         "repeats twice a turn.");

    Param drumGear = choice("Drum clutch", {"Follow", "Park", "Slow", "Fast"}, 0)
                         .in("Drum")
                         .help("Follow Speed or hold just this motor in one gear.");
    Param drumSlow =
        frequency("Drum slow", .034, 3., 0.63).in("Drum").help("Low gear in turns per second.");
    Param drumFast =
        frequency("Drum fast", 1., 12., 5.68).in("Drum").help("High gear in turns per second.");
    Param drumRamp = milliseconds("Drum ramp", 25, 12000, 4850)
                         .in("Drum")
                         .help(
                             "Approximate time to reach ninety percent of a new speed. Coasting "
                             "down takes longer.");
    Param drumArm =
        continuous("Drum radius", 0., .30, 0.152, Unit::Meters)
            .in("Drum")
            .smoothed(140)
            .help(
                "Distance from axle to acoustic centre. A larger circle bends the pitch further.");
    Param drumMark =
        degrees("Drum mark", 0, 360, 214)
            .in("Drum")
            .help("Direction at rest and at the start of playback. Zero faces forward.");
    Param port = percent("Bass port", 64)
                     .smoothed(25)
                     .in("Drum")
                     .help("Send deep bass through a stationary port instead of the drum opening.");
    Param distance =
        continuous("Mic distance", .36, 3., 1.16, Unit::Meters)
            .smoothed(110)
            .in("Space")
            .help("Radius of the microphone pair. Move in for stronger level changes.");
    Param angle = degrees("Mic angle", 0., 180., 94.)
                      .smoothed(90)
                      .in("Space")
                      .help("Angle between the left and right microphones as seen from the axle.");
    Param beam =
        percent("Directivity", 53)
            .smoothed(45)
            .in("Space")
            .help(
                "Narrow the high-frequency beam. At zero only distance changes the direct sound.");
    Param reflection = percent("Reflection", 51)
                           .smoothed(25)
                           .in("Space")
                           .help("Level of the damped return from the wall behind the cabinet.");
    Param wall =
        continuous("Wall distance", .36, 5., .95, Unit::Meters)
            .smoothed(260)
            .in("Space")
            .help("Axle to rear wall. Move the image of both rotors further from the microphones.");
    Param width =
        percent("Source width", 100)
            .smoothed(20)
            .in("Input")
            .help(
                "At zero feed the sum to both pickups. At full width preserve the input channels.");
    Param drive = percent("Drive", 22)
                      .smoothed(20)
                      .in("Input")
                      .help(
                          "Push the valve ahead of the crossover. The supply yields as the level "
                          "rises. Minimum is clean.");
    Param split = frequency("Crossover", 320, 2700, 820)
                      .smoothed(50)
                      .in("Input")
                      .help("Frequency shared equally by the drum and the horn.");
    Param balance = percent("Balance", 0, -100, 100)
                        .smoothed(20)
                        .in("Output")
                        .help("Lean toward the drum on the left or the horn on the right.");
    Param listen = choice("Listen", {"Both", "Horn", "Drum"}, 0)
                       .keys({"cabinet", "horn", "drum"})
                       .in("Output")
                       .help("Isolate either motor in the processed sound.");
    Param mix = percent("Mix", 100)
                    .smoothed(18)
                    .modulated()
                    .in("Output")
                    .help("Add stationary sound aligned to the centre of the cabinet.");
    Param output =
        decibels("Output", -30, 12, -2)
            .smoothed(16)
            .in("Output")
            .help("Adjust the output after mixing. Close microphones can add considerable level.");

    Param hornHz = continuous("Horn rate", -14, 14, 0, Unit::Hertz)
                       .meter()
                       .help("Signed horn speed. Positive moves clockwise.");
    Param drumHz = continuous("Drum rate", -14, 14, 0, Unit::Hertz)
                       .meter()
                       .help("Signed drum speed. Positive moves clockwise.");
    Param hornHead =
        degrees("Horn direction", 0, 360, 0).meter().help("Bearing of the main horn mouth.");
    Param drumHead =
        degrees("Drum direction", 0, 360, 0).meter().help("Bearing of the bass opening.");
    Param hornGap = milliseconds("Horn difference", -2., 2., 0.)
                        .meter()
                        .help("Right minus left arrival time of the direct horn.");
    Param drumGap = milliseconds("Drum difference", -2., 2., 0.)
                        .meter()
                        .help("Right minus left arrival time of the direct drum.");

#include "engine.h"

#include "controls.h"

#include "console.h"

#include "machine.h"

#include "guide.h"

#include "face.h"
#include "gestures.h"
#include "sounds.h"
};
