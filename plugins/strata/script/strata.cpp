// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Strata. The two coils listen to one moving string. See docs/specs/strata.md.
#include <supple/script.h>
#include "../../common/script/note_name.h"

#include "geometry.h"

#include "cabinets.h"
#include "wire.h"

#include "board.h"

struct Strata : Instrument {
    static constexpr Info info = {
        .name = "Strata",
        .id = "com.suppleaudio.strata",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Electric bass guitar with four wound strings, two pickups and a split amp. Overlap "
            "notes to hammer on, pull off or slide.",
        .features = {"com.suppleaudio:bass-guitar", "synthesizer", "stereo"},
        .channels = {2, 1},
        .voices = 4};

    Param stroke =
        choice("Stroke", {"Finger", "Thumb", "Pick"}, 0)
            .in("Right hand")
            .help("Pull with alternating fingers, roll off the thumb or strike with a pick.");
    Param pluck = percent("Pluck Point", 45)
                      .polyModulated()
                      .in("Right hand")
                      .help("Move the stroke from the bridge toward the neck for a rounder note.");
    Param mute =
        percent("Palm Mute", 0)
            .polyModulated()
            .in("Right hand")
            .help("Rest the palm across the saddles. Turn fully up for short dead strokes.");
    Param variation =
        percent("Variation", 42)
            .in("Right hand")
            .help("Vary contact, strength and pitch between strokes. Zero repeats exactly.");
    Param fingering = choice("Fingering", {"Line", "Slide", "Chords"}, 0)
                          .in("Left hand")
                          .help(
                              "Overlap nearby notes for hammer-ons in Line, glide in Slide or play "
                              "four strings in Chords.");
    Param home =
        integer("Home Fret", 0, 12, 0)
            .in("Left hand")
            .help("Prefer nearby frets. Zero starts near the nut, or near fret five in Slide.");
    Param slideTime =
        milliseconds("Slide Time", 25, 480, 104)
            .in("Left hand")
            .activeWhen(fingering, {"Slide"})
            .help("Time to travel six frets. Wider leaps take longer. Hard landings scrape more.");
    Param frets =
        percent("Fret Noise", 48)
            .in("Left hand")
            .help("Lower the action and hear the frets, finger drag and lift on each new note.");
    Param release = milliseconds("Release", 24, 540, 115)
                        .in("Left hand")
                        .help("Time to damp a released note by 60 dB unless held under the pedal.");
    Param bendRange = semitones("Bend Range", 1, 12, 2)
                          .in("Left hand")
                          .help("Pitch wheel travel either side of the fretted note.");
    Param freshness = percent("Freshness", 67)
                          .in("Strings")
                          .help("Fresh windings keep the high partials ringing after the stroke.");
    Param pickup = percent("Pickup", 51)
                       .smoothed(20)
                       .modulated()
                       .in("Signal")
                       .help("Blend from neck pickup alone to bridge pickup alone.");
    Param tone = percent("Tone", 98)
                     .smoothed(20)
                     .modulated()
                     .in("Signal")
                     .help("Roll back from the full pickup sound to a soft, round top.");
    Param amp = percent("Amp", 97).smoothed(20).in("Signal").help(
        "Blend the direct cable with a clean low amp and a driven bridge cabinet.");
    Param drive = decibels("Drive", -15, 22, 0)
                      .smoothed(20)
                      .in("Signal")
                      .activeAbove(amp, 0)
                      .help("Push the bridge channel into grit and round the neck peaks.");
    Param split =
        percent("Split", 14)
            .smoothed(20)
            .in("Signal")
            .help("Separate the pickups in stereo, neck to the left and bridge to the right.");
    Param output =
        decibels("Output", -42, 9, -2)
            .offAtMin()
            .smoothed(20)
            .in("Signal")
            .help("Final level after the tone circuit. Turn fully down to silence the bass.");
    Param neckLevel = decibels("Neck Level", -100, 12, -100)
                          .meter()
                          .in("Readings")
                          .help("Peak of the neck path before the tone circuit and output trim.");
    Param bridgeLevel =
        decibels("Bridge Level", -100, 12, -100)
            .meter()
            .in("Readings")
            .help("Peak of the bridge path before the tone circuit and output trim.");
    Param active = integer("Strings", 0, 4, 0)
                       .meter()
                       .in("Readings")
                       .help("Number of strings sounding, including releases.");

    Array<Wire, 8> strings;
    Array<int, 4> side;
    Rig leftRig, rightRig;
    Random variationSource;
    int strokes = 0;
    int stride = 1;
    int phase = 0;
    double period = 0.0;
    double fall = 0.0;
    double neckPeak = 0.0;
    double bridgePeak = 0.0;
    double lastBlend = 0.0;
    double lastTone = 0.0;
    double gate = 1.0;
    bool fresh = true;
    SharedArray<double, 4> fretboard;
    SharedArray<double, 4> energy;
    SharedArray<double, 4> struck;

#include "engine.h"
#include "panel.h"
#include "sounds.h"
};
