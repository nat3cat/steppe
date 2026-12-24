// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/keyboard.h"
#include "../../common/script/note_name.h"
#include "../../common/script/paint.h"
#include "../../common/script/room.h"

#include "lip.h"

#include "bell.h"
#include "winds.h"

#include "player.h"

#include "stage.h"

#include "illustration.h"

struct Aurora : Instrument {
    static constexpr Info info = {
        .name = "Aurora",
        .id = "com.suppleaudio.aurora",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Orchestral brass with vibrating lips and a resonant air column. Play trumpet, French "
            "horn, concert or bandstand tenor trombone or tuba.",
        .features = {"com.suppleaudio:brass", "synthesizer", "stereo"},
        .channels = {2, 1},
        .voices = kNotes,
    };

    Param instrument = choice("Instrument", {"Trumpet", "Horn", "Trombone", "Tuba"}, 0)
                           .in("Brass")
                           .help("Choose the bore and bell for the next note, at concert pitch.");
    Param tenor = choice("Tenor", {"Concert", "Bandstand"}, 0)
                      .in("Brass")
                      .activeWhen(instrument, {"trombone"})
                      .help(
                          "Concert has a broad ring. Bandstand puts a closer, brighter bell on the "
                          "slide with a second band of resonance.");
    Param mute = choice("Mute", {"Open", "Straight", "Wah", "Stopped"}, 0)
                     .in("Brass")
                     .help("Change the bell load on the next note. Move Opening to shape a wah.");
    Param players =
        choice("Players", {"Solo", "Pair", "Section"}, 0)
            .in("Brass")
            .help("One, two or three independent players per note, seated across the stage.");
    Param articulation =
        choice("Articulation",
               {"Sustain", "Legato", "Marcato", "Staccato", "Swell", "Fall", "Lyrical"}, 0)
            .in("Brass")
            .help(
                "Legato connects overlapping keys. Fall bends down on release. Lyrical shapes a "
                "breath for each instrument.");
    Param breath = percent("Breath", 60)
                       .polyModulated()
                       .in("Player")
                       .help(
                           "Ride blowing pressure from silence to full brass. Pressure expression "
                           "adds force.");
    Param touch = percent("Touch", 85)
                      .in("Player")
                      .help("How much key velocity moves the breath around its setting.");
    Param tongue = percent("Tongue", 56)
                       .polyModulated()
                       .in("Player")
                       .help("From a rounded entry to a quick, sharply tongued attack.");
    Param buzz =
        percent("Buzz", 50)
            .polyModulated()
            .in("Player")
            .help("Tighten the lip closure to bring out upper harmonics without blowing harder.");
    Param air = percent("Air", 29).polyModulated().in("Player").help(
        "Turbulence through the lip opening and the puff at each attack.");
    Param opening =
        percent("Opening", 50)
            .polyModulated()
            .in("Player")
            .help("Drag the bell to the right to open the hand and raise the upper resonance.");
    Param motion =
        percent("Motion", 51)
            .in("Expression")
            .help("Small independent movements of jaw, breath and pitch in a held note.");
    Param vibrato =
        cents("Vibrato", 0, 45, 3.6)
            .polyModulated()
            .in("Expression")
            .help("Pitch depth after the note settles. Note vibrato adds up to 28 cents.");
    Param rate = frequency("Rate", 3, 8, 5.2)
                     .in("Expression")
                     .help("Vibrato speed before each player's small variations.");
    Param flutter = percent("Flutter", 0)
                        .polyModulated()
                        .in("Expression")
                        .help("Roll the tongue. Turn up Buzz with Flutter for a faster growl.");
    Param release = milliseconds("Release", 35, 620, 158)
                        .activeUnless(articulation, {"Staccato"})
                        .in("Expression")
                        .help("Time to let the air go. Longer values draw out a fall.");
    Param length = percent("Length", 100, 40, 400)
                       .curved(Curve::Log)
                       .activeWhen(articulation, {"Staccato"})
                       .in("Expression")
                       .help("Shorten or lengthen the next staccato. An early lift still ends it.");
    Param glide = milliseconds("Glide", 0, 350, 21)
                      .activeWhen(articulation, {"Legato"})
                      .in("Expression")
                      .help("Travel time between overlapping keys in a legato line.");
    Param swell =
        milliseconds("Swell Time", 150, 4800, 960)
            .activeWhen(articulation, {"Swell", "Lyrical"})
            .in("Expression")
            .help("Time to reach full breath in a swell. In Lyrical, scale the whole phrase.");
    Param hall = percent("Hall", 33)
                     .smoothed(20)
                     .in("Stage")
                     .help(
                         "Move back from the bell into a chamber with early reflections and a "
                         "diffuse tail.");
    Param level =
        decibels("Level", -48, 6, -9).smoothed(20).in("Stage").help("Output level after the room.");
    Param peakL = decibels("Left Peak", -100, 0, -100)
                      .meter()
                      .in("Stage")
                      .help("Left output peak with a slow return.");
    Param peakR = decibels("Right Peak", -100, 0, -100)
                      .meter()
                      .in("Stage")
                      .help("Right output peak with a slow return.");

    Array<Note, kNotes> notes;
    Seats seats;
    Stage stage;
    SharedArray<int, kNotes> keyLight;
    SharedArray<float, kNotes> keyForce;
    SharedArray<float, kNotes> keyOpening;
    int strokes = 0, frames = 1;
    double peakLeft = 0.0, peakRight = 0.0, decay = 0.0;

#include "engine.h"
#include "face.h"
#include "sounds.h"
};
