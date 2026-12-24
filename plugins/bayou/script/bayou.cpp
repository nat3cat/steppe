// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/controller.h"
#include "../../common/script/divide.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/hash.h"
#include "../../common/script/keyboard.h"
#include "../../common/script/lettering.h"
#include "../../common/script/lookahead.h"
#include "../../common/script/note_name.h"
#include "../../common/script/ring.h"
#include "../../common/script/valve.h"

#include "../../common/script/travel.h"

#include "../../common/script/rotary.h"

#include "brush.h"
#include "loom.h"

#include "layout.h"
#include "wiring.h"

struct Bayou : Instrument {
    static constexpr Info info = {.name = "Bayou",
                                  .id = "com.suppleaudio.bayou",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Electric tonewheel organ with two sets of drawbars, contact "
                                      "percussion, scanner chorus and a rotary speaker.",
                                  .features = {"com.suppleaudio:organ", "synthesizer", "stereo"},
                                  .channels = {2, 1},
                                  .voices = kPlayers};
    Param routing = choice("Manuals", {"Blend", "Split", "Channels"}, 0)
                        .in("Console")
                        .help(
                            "Blend both registrations. In Split, low notes play B. In Channels, "
                            "MIDI channel 2 plays B.");
    Param blendAB = percent("Blend", 0)
                        .smoothed(23)
                        .modulated()
                        .withKey("blend")
                        .in("Console")
                        .activeWhen(routing, {"blend"})
                        .help("Move from registration A to registration B, including held notes.");
    Param splitKey = integer("Last B key", 24, 96, 48)
                         .in("Console")
                         .activeWhen(routing, {"split"})
                         .help("Highest key of the lower manual. Held notes keep their division.");
    Param swell = percent("Swell", 84)
                      .smoothed(18)
                      .modulated()
                      .in("Console")
                      .help("Open the expression pedal. Closing it also darkens the tone.");
    Param velocity =
        percent("Touch", 9)
            .in("Console")
            .help("How much velocity changes level. It always affects contact timing.");
    Param output = decibels("Output", -54, 9, -7)
                       .smoothed(15)
                       .in("Console")
                       .help("Trim the signal leaving the cabinet.");
    Param a1 = integer("A 16'", 0, 8, 6)
                   .in("Manual A")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param a2 = integer("A 5 1/3'", 0, 8, 8)
                   .in("Manual A")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param a3 = integer("A 8'", 0, 8, 7)
                   .in("Manual A")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param a4 = integer("A 4'", 0, 8, 4)
                   .in("Manual A")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param a5 = integer("A 2 2/3'", 0, 8, 0)
                   .in("Manual A")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param a6 = integer("A 2'", 0, 8, 0)
                   .in("Manual A")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param a7 = integer("A 1 3/5'", 0, 8, 0)
                   .in("Manual A")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param a8 = integer("A 1 1/3'", 0, 8, 2)
                   .in("Manual A")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param a9 = integer("A 1'", 0, 8, 3)
                   .in("Manual A")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param b1 = integer("B 16'", 0, 8, 8)
                   .in("Manual B")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param b2 = integer("B 5 1/3'", 0, 8, 3)
                   .in("Manual B")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param b3 = integer("B 8'", 0, 8, 8)
                   .in("Manual B")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param b4 = integer("B 4'", 0, 8, 0)
                   .in("Manual B")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param b5 = integer("B 2 2/3'", 0, 8, 0)
                   .in("Manual B")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param b6 = integer("B 2'", 0, 8, 0)
                   .in("Manual B")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param b7 = integer("B 1 3/5'", 0, 8, 2)
                   .in("Manual B")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param b8 = integer("B 1 1/3'", 0, 8, 3)
                   .in("Manual B")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");
    Param b9 = integer("B 1'", 0, 8, 7)
                   .in("Manual B")
                   .help("Pull from zero to eight. Adjacent live steps differ by three dB.");

    Param harmonic =
        choice("Percussion", {"Off", "Second", "Third"}, 2)
            .in("Percussion")
            .help("Add a decaying second or third harmonic to manual A or the blended sound.");
    Param relay = choice("Trigger", {"Phrase", "Every key"}, 0)
                      .keys({"phrase", "each"})
                      .in("Percussion")
                      .activeUnless(harmonic, {"off"})
                      .help(
                          "Use a shared capacitor that recharges only after all upper keys lift, "
                          "or strike every note separately.");
    Param impact = percent("Attack", 94)
                       .smoothed(12)
                       .in("Percussion")
                       .activeUnless(harmonic, {"off"})
                       .help("Level of the percussive harmonic.");
    Param fall = milliseconds("Decay", 40, 3300, 680)
                     .in("Percussion")
                     .activeUnless(harmonic, {"off"})
                     .help("Time for the percussive tone to fall by forty dB.");

    Param scanner = choice("Scanner", {"Off", "V1", "V2", "V3", "C1", "C2", "C3"}, 0)
                        .in("Line")
                        .help(
                            "Scan the electrical line for vibrato. Chorus adds the straight "
                            "signal. Higher numbers travel further.");
    Param pace = frequency("Scan rate", .15, 11, 6.72)
                     .in("Line")
                     .smoothed(25)
                     .activeUnless(scanner, {"off"})
                     .help("Turns of the scanner per second.");
    Param stereo = percent("Scan width", 12)
                       .smoothed(25)
                       .in("Line")
                       .activeUnless(scanner, {"off"})
                       .help("Separate the scan positions at the two outputs.");
    Param rotor = choice("Speaker", {"Park", "Slow", "Fast"}, 1)
                      .in("Cabinet")
                      .help("Change both belts. The treble rotor gets there first.");
    Param amount = percent("Cabinet", 76)
                       .smoothed(16)
                       .in("Cabinet")
                       .help("Blend the rotating cabinet with the straight console signal.");
    Param drive = percent("Drive", 24)
                      .smoothed(20)
                      .in("Cabinet")
                      .help("Valve drive in the rotating speaker.");
    Param angle = degrees("Mic angle", 0, 180, 114)
                      .smoothed(105)
                      .in("Cabinet")
                      .help("Spread of the microphone pair.");
    Param radius = continuous("Distance", .37, 3., 1.08, Unit::Meters)
                       .smoothed(110)
                       .in("Cabinet")
                       .help("Distance of the microphones from the axle.");
    Param inertia = percent("Inertia", 48)
                        .smoothed(35)
                        .in("Cabinet")
                        .help("Time the belts take to switch speeds.");
    Param tone = percent("Tone", 78)
                     .smoothed(24)
                     .in("Console")
                     .help("Open the treble control after the drawbars.");
    Param click = percent("Key click", 89)
                      .in("Contacts")
                      .help("Shorten the electrical rise and let the contact bounce.");
    Param release = milliseconds("Release", 3, 550, 26)
                        .in("Contacts")
                        .help("Time to lose sixty dB after the last contact opens.");
    Param leakage = percent("Leakage", 27)
                        .in("Generator")
                        .help("Pick up a little signal from the adjacent winding.");
    Param pickup = percent("Pickup", 42)
                       .in("Generator")
                       .help("Move the magnets closer to the teeth for more harmonics.");
    Param eccentric = percent("Runout", 14)
                          .in("Generator")
                          .help("A small shared speed variation in the drive shaft.");
    Param train = percent("Gear tuning", 100)
                      .in("Generator")
                      .help("Use equal temperament at zero or integer gear ratios at full travel.");
    Param reference = continuous("A4", 392, 490, 440, Unit::Hertz)
                          .in("Generator")
                          .help("Adjust the speed of the entire generator.");
    Param wire1 = integer("Contact 1", -24, 48, -12)
                      .in("Wiring")
                      .help(
                          "Semitones above the played key for the 16 foot contact. Applies on the "
                          "next key press.");
    Param wire2 = integer("Contact 2", -24, 48, 7)
                      .in("Wiring")
                      .help(
                          "Semitones above the played key for the 5 1/3 foot contact. Applies on "
                          "the next key press.");
    Param wire3 = integer("Contact 3", -24, 48, 0)
                      .in("Wiring")
                      .help(
                          "Semitones above the played key for the 8 foot contact. Applies on the "
                          "next key press.");
    Param wire4 = integer("Contact 4", -24, 48, 12)
                      .in("Wiring")
                      .help(
                          "Semitones above the played key for the 4 foot contact. Applies on the "
                          "next key press.");
    Param wire5 = integer("Contact 5", -24, 48, 19)
                      .in("Wiring")
                      .help(
                          "Semitones above the played key for the 2 2/3 foot contact. Applies on "
                          "the next key press.");
    Param wire6 = integer("Contact 6", -24, 48, 24)
                      .in("Wiring")
                      .help(
                          "Semitones above the played key for the 2 foot contact. Applies on the "
                          "next key press.");
    Param wire7 = integer("Contact 7", -24, 48, 28)
                      .in("Wiring")
                      .help(
                          "Semitones above the played key for the 1 3/5 foot contact. Applies on "
                          "the next key press.");
    Param wire8 = integer("Contact 8", -24, 48, 31)
                      .in("Wiring")
                      .help(
                          "Semitones above the played key for the 1 1/3 foot contact. Applies on "
                          "the next key press.");
    Param wire9 = integer("Contact 9", -24, 48, 36)
                      .in("Wiring")
                      .help(
                          "Semitones above the played key for the 1 foot contact. Applies on the "
                          "next key press.");

    Param capacitor = percent("Charge", 0).meter().help("Charge available for the next phrase.");
    Param treble = continuous("Horn rate", -14, 14, 0, Unit::Hertz)
                       .meter()
                       .help("Treble rotor speed in turns per second.");
    Param bass = continuous("Drum rate", -14, 14, 0, Unit::Hertz)
                     .meter()
                     .help("Bass rotor speed in turns per second.");

#include "cabinet.h"
#include "controls.h"
#include "engine.h"
#include "face.h"
#include "gestures.h"
#include "guide.h"
#include "manuals.h"
#include "sounds.h"
#include "switchboard.h"
};
