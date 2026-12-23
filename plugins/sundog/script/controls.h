// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Param core = choice("Shape", {"Sine", "Triangle", "Saw", "Pulse", "Noise"}, 2)
                 .in("Centre")
                 .help("The oscillator at the centre, in tune with the played key.");
Param level = percent("Centre", 36)
                  .polyModulated()
                  .in("Centre")
                  .help(
                      "Level of the single oscillator. Turn down to hear the painted harmonics on "
                      "their own.");
Param duty =
    percent("Pulse width", 44, 3, 97)
        .polyModulated()
        .in("Centre")
        .activeWhen(core, {"pulse"})
        .help("Fraction of the cycle above the centre line. A square wave sits at fifty percent.");
Param sub = percent("Sub", 12).polyModulated().in("Centre").help(
    "Add a pure sine an octave below the played key.");
Param pitch =
    semitones("Pitch", -24, 24, 0)
        .polyModulated()
        .routeRange(-60, 60)
        .in("Centre")
        .help("Transpose the whole instrument. A pitch route can travel a further three octaves.");
Param fine = cents("Fine", -100, 100, 0)
                 .polyModulated()
                 .in("Centre")
                 .help("Tune both the centre and the two side voices together.");
Param scatter =
    percent("Phase spread", 45)
        .in("Centre")
        .help("Vary each oscillator's starting phase per note. At zero, repeated notes line up.");

Param halo = percent("Halo", 78)
                 .polyModulated()
                 .in("Halo")
                 .help("Level of the pair of spectra flanking the centre.");
Param detune = cents("Detune", 0, 48, 6)
                   .polyModulated()
                   .in("Halo")
                   .help("How far each of the two side voices lies from the true pitch.");
Param spread = percent("Width", 81)
                   .polyModulated()
                   .in("Halo")
                   .help("Separate the rising and falling harmonics in stereo.");
Param interval =
    continuous("Spacing", .125, 5, 1)
        .polyModulated()
        .in("Halo")
        .help("Gap between adjacent lines in multiples of the root. Two gives odd harmonics.");
Param stiff =
    percent("Stretch", 0)
        .polyModulated()
        .in("Halo")
        .help("Raise high lines progressively as a stiff bar would, keeping the first in tune.");
Params<kRays> rays = percent("Line", 0)
                         .in("Harmonics")
                         .defaults({100, 58, 41, 25, 45, 11, 24, 21, 0, 9, 18, 0,
                                    16,  0,  14, 0,  7,  0,  0,  0,  6, 0, 0,  0})
                         .help(
                             "Strength at launch. Redrawing restarts the flight of held notes "
                             "without resetting phase.");

Param travel = percent("Travel", 32)
                   .polyModulated()
                   .in("Flight")
                   .help("Crossfade from the painted spectrum to the waves in flight.");
Param turn = percent("Turn", 27, -100, 100)
                 .polyModulated()
                 .in("Flight")
                 .help(
                     "Rotation at each meeting. At zero each wave crosses the whole row. At either "
                     "end it turns back on every step.");
Param reach = integer("Reach", 2, kRays, 11)
                  .in("Flight")
                  .help(
                      "Last line that can exchange energy with its neighbours. Lines above it stay "
                      "in place.");
Param sync =
    choice("Clock", {"Free", "Half", "Quarter", "Eighth", "Sixteenth", "Triplet", "Dotted"}, 0)
        .in("Flight")
        .help(
            "Time for one step, free or in note values. Triplet and dotted both refer to eighths.");
Param speed = frequency("Speed", .08, 65, 3.2)
                  .polyModulated()
                  .in("Flight")
                  .activeWhen(sync, {"free"})
                  .help("Steps per second between harmonics.");

Param mode =
    choice("Filter", {"Low pass", "Band pass", "High pass", "Open"}, 0)
        .in("Filter")
        .help("Response of the two-pole filter on each note. Open passes both sides unchanged.");
Param cutoff =
    frequency("Cutoff", 18, 21000, 2350)
        .polyModulated()
        .in("Filter")
        .activeUnless(mode, {"open"})
        .help("Filter corner for a middle C at medium velocity, with its contour at rest.");
Param resonance = percent("Resonance", 15)
                      .polyModulated()
                      .in("Filter")
                      .activeUnless(mode, {"open"})
                      .help("Emphasize the cutoff. High values make even a soft strike ring.");
Param follow = percent("Key follow", 58, -100, 100)
                   .polyModulated()
                   .in("Filter")
                   .activeUnless(mode, {"open"})
                   .help(
                       "How much the filter moves with the key. One hundred percent maintains the "
                       "same harmonics.");
Param depth =
    octaves("Contour", -7, 7, 2.4)
        .polyModulated()
        .in("Filter")
        .activeUnless(mode, {"open"})
        .help("Change in cutoff at the contour's peak. Negative values close the filter.");
Param touch = octaves("Accent", -4, 4, 1.25)
                  .in("Filter")
                  .activeUnless(mode, {"open"})
                  .help("Cutoff difference between the softest and hardest notes.");

Param attack = milliseconds("Attack", .25, 8000, 16)
                   .in("Amplitude")
                   .help("Time from the key press to full level.");
Param decay = milliseconds("Decay", 2, 12000, 1150)
                  .in("Amplitude")
                  .help("Time to fall from the peak to the sustained level.");
Param sustain = percent("Sustain", 67).in("Amplitude").help("Level at which a held note settles.");
Param release = milliseconds("Release", 3, 15000, 770)
                    .in("Amplitude")
                    .help("Time to fade away when the key or sustain pedal lifts.");
Param bendA =
    percent("Attack curve", 0, -100, 100)
        .in("Amplitude")
        .help("Positive bends move faster at first, negative bends accelerate towards the end.");
Param bendD =
    percent("Decay curve", 64, -100, 100)
        .in("Amplitude")
        .help("Positive bends move faster at first, negative bends accelerate towards the end.");
Param bendR =
    percent("Release curve", 68, -100, 100)
        .in("Amplitude")
        .help("Positive bends move faster at first, negative bends accelerate towards the end.");

Param rise = milliseconds("Rise", .25, 8000, 9)
                 .in("Contour")
                 .help("Time to the top of the filter and modulation envelope.");
Param fall = milliseconds("Fall", 2, 12000, 1350)
                 .in("Contour")
                 .help("Time to leave the contour peak and settle.");
Param hold = percent("Hold", 16).in("Contour").help("Value the contour holds after the fall.");
Param fade = milliseconds("Fade", 3, 15000, 420)
                 .in("Contour")
                 .help("Time for the contour to return to rest after the note.");

Param bendRise =
    percent("Rise curve", 0, -100, 100)
        .in("Contour")
        .help("Positive bends move faster at first, negative bends accelerate towards the end.");
Param bendFall =
    percent("Fall curve", 64, -100, 100)
        .in("Contour")
        .help("Positive bends move faster at first, negative bends accelerate towards the end.");
Param bendFade =
    percent("Fade curve", 68, -100, 100)
        .in("Contour")
        .help("Positive bends move faster at first, negative bends accelerate towards the end.");

Param lfoWave = choice("Wave", {"Sine", "Triangle", "Ramp", "Square", "Drift", "Steps"}, 0)
                    .in("Motion")
                    .help(
                        "A separate low frequency oscillator for each note. Drift joins random "
                        "points smoothly.");
Param lfoRate = frequency("Rate", .02, 30, 4.85)
                    .polyModulated()
                    .in("Motion")
                    .help("Oscillator cycles per second, starting afresh on a new note.");
Param vibrato =
    cents("Vibrato", 0, 100, 2)
        .polyModulated()
        .in("Motion")
        .help("Depth of pitch motion from Wave. A note's own vibrato can add a further half step.");

Param play = choice("Play", {"Poly", "Mono", "Legato"}, 0)
                 .in("Keys")
                 .help(
                     "Play chords, restart each note, or connect overlapping notes with a "
                     "continuous envelope.");
Param glide = milliseconds("Glide", 0, 1800, 70)
                  .in("Keys")
                  .activeUnless(play, {"poly"})
                  .help("Slide to the next key in single-note modes.");
Param bend =
    integer("Bend", 1, 48, 2).in("Keys").help("Pitch bend range in semitones to either side.");
Param velocity = percent("Velocity", 65)
                     .in("Keys")
                     .help("How much the strength of the key strike affects loudness.");
Param ensemble = percent("Ensemble", 20)
                     .smoothed(23)
                     .modulated()
                     .in("Sky")
                     .help("Four delayed images with slowly changing pitch.");
Param space = percent("Space", 14)
                  .smoothed(23)
                  .modulated()
                  .in("Sky")
                  .help("Amount of diffuse reflections behind the sound.");
Param time = milliseconds("Time", 300, 8000, 2300)
                 .in("Sky")
                 .help("Time for a reflection to lose sixty decibels at low frequencies.");
Param output = decibels("Output", -48, 6, -16)
                   .offAtMin()
                   .smoothed(17)
                   .modulated()
                   .in("Sky")
                   .help("Final level including the reflections.");

Source wave = voiceSource("LFO").help("The selected wave, starting at the note's attack.");
Source shape =
    voiceSource("Contour").unipolar().help("The four-stage contour that also moves the cutoff.");
Source amplitude =
    voiceSource("Amplitude").unipolar().help("This note's current envelope before velocity.");
