// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

AudioFile source =
    audioFile("Source")
        .forSampler()
        .withDefault("factory:firn.flac")
        .help("Drop a sound here. Playback, tuning and slicing use the file at the project rate.");
Param engine = choice("Motion", {"Tape", "Stretch", "Cloud"}, 0)
                   .in("Source")
                   .help(
                       "Tape follows pitch. Stretch matches waveforms on an independent clock. "
                       "Cloud layers grains.");
Param map = choice("Keys", {"Pitched", "Slices"}, 0)
                .in("Source")
                .help("Play the trim across the keyboard or one region per key from the root up.");
Param root =
    integer("Root", 0, 127, 60).in("Source").help("Original pitch, or the first slice key.");
Param backwards =
    toggle("Reverse", false).in("Source").help("Begin each new note at the far end of its region.");
Param once =
    toggle("One shot", false)
        .in("Source")
        .help("Let a hit play to the end even if the key lifts. Ignores loops and freeze.");
Param begin = percent("In", 0).in("Trim").help("First frame of the playable part of the file.");
Param end = percent("Out", 100).in("Trim").help("First frame past the playable part.");
Param loop =
    choice("Loop", {"Off", "Repeat", "Return"}, 0)
        .in("Trim")
        .activeUnless(once)
        .help("Repeat in one direction, or turn back and forth. A slice loops over its own span.");
Param loopIn = percent("Loop in", 25)
                   .in("Trim")
                   .activeUnless(loop, {"off"})
                   .activeWhen(map, {"pitched"})
                   .help("Near edge of the repeating part, as a position in the whole recording.");
Param loopOut = percent("Loop out", 85)
                    .in("Trim")
                    .activeUnless(loop, {"off"})
                    .activeWhen(map, {"pitched"})
                    .help("Far edge of the repeating part, as a position in the whole recording.");
Param splice = milliseconds("Splice", 0, 1000, 0)
                   .in("Trim")
                   .activeWhen(loop, {"repeat"})
                   .activeWhen(engine, {"tape"})
                   .help(
                       "Overlap the end and start of a tape repeat by this much source time. "
                       "Shortens the repeat.");
Param parts = integer("Slices", 1, 32, 16)
                  .in("Cuts")
                  .activeWhen(map, {"slices"})
                  .help("Up to 32 pieces from the root. Zero-valued cut points follow this grid.");
Params<31> cuts = percent("Cut", 0)
                      .in("Cuts")
                      .activeWhen(map, {"slices"})
                      .help(
                          "Position inside the trim. Zero follows the grid. Drag the numbered "
                          "flags to move individual cuts.");
Param sensitivity =
    percent("Sensitivity", 50)
        .in("Cuts")
        .help(
            "On Find Hits, higher values admit softer strokes. The resulting cuts stay editable.");
Param choke = toggle("Choke", true)
                  .in("Cuts")
                  .activeWhen(map, {"slices"})
                  .help("On a new slice, quickly fade those still ringing.");
Param snap = toggle("Zero snap", true)
                 .in("Trim")
                 .help("Pull a dragged edge toward a quiet crossing. Shift makes a fine edit.");
Param pitch = semitones("Pitch", -48, 48, 0)
                  .polyModulated()
                  .in("Pitch")
                  .help("Move every note by this many semitones.");
Param fine =
    cents("Tune", -100, 100, 0).polyModulated().in("Pitch").help("Correct the pitch between keys.");
Param follow = percent("Track", 100, 0, 200)
                   .in("Pitch")
                   .activeWhen(map, {"pitched"})
                   .help(
                       "Pitch travel across the keyboard. At zero only the wheel, bends and routes "
                       "change pitch.");
Param bend = integer("Bend", 1, 48, 2).in("Pitch").help("Pitch wheel range in semitones.");
Param freeze = toggle("Freeze", false)
                   .in("Clock")
                   .activeUnless(engine, {"tape"})
                   .activeUnless(once)
                   .help("Hold the transport at the scan point while the heads keep reading.");
Param scan = percent("Scan", 45)
                 .polyModulated()
                 .in("Clock")
                 .activeWhen(freeze)
                 .help(
                     "Position to sustain inside the current region. Scrub with a route or drag "
                     "the diamond.");
Param timing =
    choice("Clock", {"Free", "Half beat", "Beat", "Two", "Four", "Eight", "Sixteen", "Thirty two"},
           0)
        .in("Clock")
        .activeUnless(engine, {"tape"})
        .help(
            "Fit the trim to this many quarter notes, or set Speed directly. Each slice takes its "
            "share.");
Param speed =
    percent("Speed", 100, 1, 400)
        .polyModulated()
        .in("Clock")
        .activeWhen(timing, {"free"})
        .help(
            "Travel speed independent of pitch. At fifty percent a held note lasts twice as long.");
Param grain = milliseconds("Grain", 12, 420, 82)
                  .in("Grains")
                  .activeUnless(engine, {"tape"})
                  .help(
                      "Length of a grain. Longer windows keep low notes steady. Shorter ones "
                      "follow attacks.");
Param spray =
    milliseconds("Spray", 0, 1800, 59)
        .polyModulated()
        .in("Grains")
        .activeWhen(engine, {"cloud"})
        .help("Randomize where grains start, in milliseconds either side of the playhead.");
Param drift = cents("Drift", 0, 2400, 9)
                  .polyModulated()
                  .in("Grains")
                  .activeWhen(engine, {"cloud"})
                  .help("Random pitch radius of a grain, about its harmony note.");
Param width = percent("Fan", 67)
                  .polyModulated()
                  .in("Grains")
                  .activeWhen(engine, {"cloud"})
                  .help("Scatter grains across the stereo field and vary their spacing.");
Param harmony =
    choice("Stack", {"Single", "Octaves", "Open fifth", "Minor add9", "Major 7", "Fifths"}, 0)
        .in("Grains")
        .activeWhen(engine, {"cloud"})
        .help("Cycle grains through these intervals above and below each note.");

Param attack =
    milliseconds("Attack", 0, 8000, 2).in("Envelope").help("Rise to full amplitude at key down.");
Param decay = milliseconds("Decay", 1, 10000, 640)
                  .in("Envelope")
                  .help("Time to settle to Sustain after the attack.");
Param sustain =
    percent("Sustain", 100).in("Envelope").help("Amplitude after Decay while the key stays down.");
Param release = milliseconds("Release", 2, 15000, 315)
                    .in("Envelope")
                    .help("Fade after key up. The damper pedal holds the note.");
Param velocity = percent("Velocity", 73)
                     .in("Envelope")
                     .help("Depth of the velocity response. Zero plays at full strength.");
Param filter = choice("Tone", {"Low pass", "Band pass", "High pass", "Open"}, 3)
                   .in("Filter")
                   .help("A pair of two-pole filters per voice. Open leaves the recording flat.");
Param cutoff = frequency("Cutoff", 20, 21000, 4400)
                   .polyModulated()
                   .in("Filter")
                   .activeUnless(filter, {"open"})
                   .help("Corner at the middle of the velocity range.");
Param q = percent("Resonance", 18)
              .polyModulated()
              .in("Filter")
              .activeUnless(filter, {"open"})
              .help("Emphasize frequencies close to the corner.");
Param touch = octaves("Touch", -6, 6, 2)
                  .in("Filter")
                  .activeUnless(filter, {"open"})
                  .help("Cutoff movement from a soft to a hard note, in octaves.");
Param output = decibels("Output", -60, 12, -10)
                   .smoothed(12)
                   .modulated()
                   .in("Level")
                   .help("Trim the summed voices. Lowest position mutes.");
Source envelope = voiceSource("Envelope").unipolar().help("The amplitude contour of this note.");
Source position =
    voiceSource("Position").unipolar().help("Playhead in the region from left to right.");
