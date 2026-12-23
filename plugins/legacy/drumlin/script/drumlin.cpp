// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../../common/script/blend.h"
#include "../../../common/script/paint.h"

// Drumlin: Steppe's acoustic drum kit.
//
// A drumlin is a long, low hill shaped by a glacier, smooth and streamlined,
// that lies in swarms across the land it left. Drumlin plays a stave-shell
// drum kit and its cymbals without samples: every piece is synthesized from
// the way it vibrates, and the numbers are fits to measurements of a real
// kit recorded by a stereo pair overhead.
//
// The kit is eighteen persistent objects, one for each piece: a kick, two
// snares, four toms, a hi-hat, two rides, three crashes, two chinas, a
// splash, an accent bell cymbal and a cowbell. A note is a stroke: it puts
// energy into its piece over a few hundred milliseconds at most and is
// gone, and the piece goes on ringing by itself. So a second stroke adds to
// a drum that is still sounding, a closing hi-hat damps what is already
// there, a hand on a cymbal chokes it, and the work each sample depends on
// how many pieces ring, never on how many notes were played.
//
// A piece is two things. Its modes are the partials that ring true: a
// drumhead's and shell's, a cymbal's spaced low and bell partials. Each is a
// complex phasor z <- z r e^(jw) + stroke, a rotation and a decay in one
// multiply. A drum's pitch falls after the stroke and its ring is damped
// harder at first, the more so the harder it was struck. Its bands are
// everything that is noise: the stick's or beater's contact, a snare's
// wires. A band is noise through a two-pole filter, its level the sum of a
// fast and a slow decaying part that strokes add to, each channel with its
// own noise. A stroke delivers a band's energy through a raised-cosine swell
// whose length is the band's bloom. A drum's noise passes a high-pass under
// its lowest band, where the modes are, and a lid over its top: a four-pole
// low-pass that each stroke throws open and that closes after it. A drum's
// stroke also pushes the air itself: one short cycle, the thud before any
// mode has turned once.
//
// A cymbal is a third thing as well: its sheet. Measured, a cymbal's wash is
// a thousand partials and more, each standing apart from its neighbours and
// a harmonic of nothing, over a bed of bronze that is noise in every frame.
// The sheet draws its partials from a seed (no spectrum is stored): a
// sixth of them log-spaced up to 3.2 kHz, the rest evenly to 19.2 kHz, each
// a little off its place, each with a level from a log-normal spread, a
// decay class among six about its band's ring, and its own turn between the
// two channels. A stroke gives every partial a phase of its own and its
// band's measured amount; a band's share that blooms goes first into a
// reservoir that empties into the partials over the band's bloom time, so a
// crash's top swells after the stroke as it does in bronze. The turbulent
// continuum is the same in each band but as noise: its level a reservoir and
// a decay of its own, faster than the partials', its bins drawn afresh each
// frame with a little of the last frame's in them. Partials and continuum
// are summed into one spectrum per output, the left channel in its real part
// and the right in its imaginary part, every partial as six bins of a
// minimum-sidelobe window's kernel, and turned into sound by an inverse FFT
// in the script itself, a quarter frame apart under a Hann window. The work
// of a frame is sliced over the 32 control ticks of a hop, so no tick does
// much. The sheet's first frame sounds a little after the stroke; until it
// has risen, each band's noise carries the sheet's level and falls exactly
// as the frames rise (the two in power always sum to the sheet's), so
// nothing waits: the stroke is heard at once, with the stick's own fast
// attack in the same bands. That noise is white noise through a band-pass
// as wide as its band and no wider, running at a steady level under an
// envelope that starts at once. The sheet is passive by construction: every
// decay is a keep below one.
//
// How long a stroke rings decides how it is made. A frame of the sheet is
// 43 ms long and a partial rings 15 ms at the least, so a closed hi-hat,
// most of it gone in 35 ms, is over before the sheet has said anything
// about it; and what such a stroke is, measured, is each band's noise under
// an envelope a few milliseconds fine. So a stroke names the share of its
// bands' partials and continuum that its sheet rings (`sheetMix`, from its
// recording's decay time: none of a stroke gone in a quarter of a second,
// all of one that rings a second and a quarter, and evenly between), and
// the rest is its grain: the band's own noise under the same amounts,
// rings, reservoir, pedal and hand, a control tick at a time, arriving
// through its group's swell, as alike in the two channels as the recording
// is, with the stick's click over its top bands' first tick where the
// recording has one. Noise has no pitch and a struck hat has, so such a
// stroke's body holds, after its own modes, the damped lines its recording
// shows up to 16 kHz, at the grain's share. The two shares add in power, so a pedal between two
// steps, or a velocity between two layers, moves from one to the other
// with nothing to switch. A stroke that is all sheet is made exactly as it
// was without any of this, and one that is all grain never wakes its
// sheet.
//
// A cymbal's stroke is one recording of it as measured, and nothing is
// shared between a piece's strokes but the sheet they ring: each has its
// own amounts in every band (the partials', the continuum's, the attack's),
// its own rings for them, its own lean between the channels, its own draw
// of the sheet (how many partials, how widely their levels spread) and a
// body of its own, the few clean modes that stand out of its wash, struck
// at once and ringing in a pool that the piece's strokes share by
// frequency. A stroke between two velocities, and a hi-hat's between two of
// the pedal's steps, lies between its recordings' numbers; a band rings as
// the strokes in it do, each by its power. The hi-hat's pedal then scales
// what rings by how its steps' rings compare, so a stroke rings exactly as
// recorded until the pedal moves.
//
// Velocity picks the stroke's tone between the measured dynamic layers
// (contact time, brightness, bend, bloom, the wires' delay) and, apart from
// it, its level. Every stroke also varies a little, as a drummer's do: the
// deviations come from a hash of the piece and its stroke count, so a
// render is the same every time.
//
// After the pieces: their places on the stage (level differences as a
// coincident pair hears drums, uncorrelated channels with a time offset for
// the cymbals), the room (four early reflections, which carry what is above
// the drums' fundamentals, and an eight-line feedback network), and on the
// main output a tilt, a transient lift and a bus compressor. Everything runs
// at the session's rate with no latency.

// The kit: its pieces and how each is struck, and the numbers fitted to a real one.
#include "kit.h"
#include "kit_data.h"

// What sounds: the pieces, the strokes in flight, the sheets and the room.
#include "state.h"

// The engine: the cymbals' sheets, a setting's way into a piece, strokes,
// what each control tick does, and the sound of one.
#include "sheet.h"

#include "settings.h"

#include "strokes.h"

#include "ticks.h"

#include "sound.h"

struct Drumlin : Instrument {
    static constexpr Info info = {
        .name = "Drumlin",
        .id = "com.suppleaudio.drumlin",
        .vendor = "Supple Audio",
        .description =
            "Acoustic drum kit, synthesized without samples: a kick, two snares, four toms, a "
            "hi-hat with a pedal, two rides, three crashes, two chinas, a splash, an accent bell "
            "and a cowbell on remappable General MIDI drum keys, in a room, with eight extra "
            "outputs.",
        .features = {"drum-machine", "synthesizer"},
        .outputs = {"Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"},
        .voices = kHits,
        .latency = 0};

    // --- Kick ---------------------------------------------------------------------------

    Param kickTune = semitones("Kick Tune", -12, 12, 0).in("Kick").help("The kick's pitch.");
    Param kickDecay = percent("Kick Decay", 100, 25, 200)
                          .in("Kick")
                          .help("How long the kick rings: 100 is the measured drum.");
    Param kickBeater = percent("Kick Beater", 50, 0, 100)
                           .in("Kick")
                           .help("The beater, from soft felt to hard: its contact time and click.");
    Param kickLevel = decibels("Kick Level", -60, 12, 0)
                          .smoothed(20)
                          .offAtMin()
                          .in("Kick")
                          .role({"level"})
                          .help("The kick's level.");
    Param kickPan =
        percent("Kick Pan", 0, -100, 100).in("Kick").help("Where the kick stands, left to right.");
    Param kickOutput =
        choice("Kick Output",
               {"Main", "Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"}, 0)
            .keys({"main", "out1", "out2", "out3", "out4", "out5", "out6", "out7", "out8"})
            .in("Kick")
            .help("The output the kick plays on; the room stays on Main.");

    // --- Snare --------------------------------------------------------------------------

    Param snareTune = semitones("Snare Tune", -12, 12, 0).in("Snare").help("Both snares' pitch.");
    Param snareDecay =
        percent("Snare Decay", 100, 25, 200).in("Snare").help("How long both snares' shells ring.");
    Param snareWires = percent("Snare Wires", 100, 0, 200)
                           .in("Snare")
                           .help("The first snare's wires: 0 throws them off for every key.");
    Param snareWireTension =
        percent("Snare Wire Tension", 50, 0, 100)
            .activeAbove(snareWires, 0)
            .in("Snare")
            .help("The wires, from loose and long to tight, short and bright.");
    Param snareLevel = decibels("Snare Level", -60, 12, 0)
                           .smoothed(20)
                           .offAtMin()
                           .in("Snare")
                           .role({"level"})
                           .help("The first snare's level.");
    Param snare2Tune = semitones("Snare 2 Tune", -12, 12, 0)
                           .withKey("snare2_tune")
                           .in("Snare")
                           .help("The second snare's pitch against Snare Tune.");
    Param snare2Wires = percent("Snare 2 Wires", 100, 0, 200)
                            .withKey("snare2_wires")
                            .in("Snare")
                            .help("The second snare's wires: 0 throws them off.");
    Param snare2Level = decibels("Snare 2 Level", -60, 12, 0)
                            .smoothed(20)
                            .offAtMin()
                            .withKey("snare2_level")
                            .in("Snare")
                            .role({"level"})
                            .help("The second snare's level.");
    Param snarePan = percent("Snare Pan", -3, -100, 100)
                         .in("Snare")
                         .help("Where the snares stand, left to right.");
    Param snareOutput =
        choice("Snare Output",
               {"Main", "Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"}, 0)
            .keys({"main", "out1", "out2", "out3", "out4", "out5", "out6", "out7", "out8"})
            .in("Snare")
            .help("The output the snares play on; the room stays on Main.");

    // --- Toms ---------------------------------------------------------------------------

    Param tomsTune = semitones("Toms Tune", -12, 12, 0).in("Toms").help("The four toms' pitch.");
    Param tomsSpread = percent("Toms Spread", 100, 50, 150)
                           .in("Toms")
                           .help("The intervals between the four toms, drawn in or out.");
    Param tomsDecay =
        percent("Toms Decay", 100, 25, 200).in("Toms").help("How long the toms ring.");
    Param tomsBend = percent("Toms Bend", 100, 0, 200)
                         .in("Toms")
                         .help("How far a tom's pitch falls after a stroke.");
    Param tomsLevel = decibels("Toms Level", -60, 12, 0)
                          .smoothed(20)
                          .offAtMin()
                          .in("Toms")
                          .role({"level"})
                          .help("The toms' level.");
    Param tomsWidth = percent("Toms Width", 100, 0, 150)
                          .in("Toms")
                          .help("How far the toms spread across the stage.");
    Param tomsOutput =
        choice("Toms Output",
               {"Main", "Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"}, 0)
            .keys({"main", "out1", "out2", "out3", "out4", "out5", "out6", "out7", "out8"})
            .in("Toms")
            .help("The output the toms play on; the room stays on Main.");

    // --- Hi-hat -------------------------------------------------------------------------

    Param hatTune = semitones("Hi-Hat Tune", -12, 12, 0).in("Hi-Hat").help("The hi-hat's pitch.");
    Param hatDecay =
        percent("Hi-Hat Decay", 100, 25, 200).in("Hi-Hat").help("How long the hi-hat rings.");
    Param hatHalfOpen = percent("Hi-Hat Half Open", 45, 0, 100)
                            .modulated()
                            .in("Hi-Hat")
                            .help("How far the pedal is up for the half-open key, closed to open.");
    Param hatTightness = percent("Hi-Hat Tightness", 50, 0, 100)
                             .in("Hi-Hat")
                             .help("How hard the foot holds the closed hi-hat.");
    Param hatLevel = decibels("Hi-Hat Level", -60, 12, 0)
                         .smoothed(20)
                         .offAtMin()
                         .in("Hi-Hat")
                         .role({"level"})
                         .help("The hi-hat's level.");
    Param hatPan = percent("Hi-Hat Pan", -23, -100, 100)
                       .in("Hi-Hat")
                       .help("Where the hi-hat stands, left to right.");
    Param hatOutput =
        choice("Hi-Hat Output",
               {"Main", "Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"}, 0)
            .keys({"main", "out1", "out2", "out3", "out4", "out5", "out6", "out7", "out8"})
            .in("Hi-Hat")
            .help("The output the hi-hat plays on; the room stays on Main.");

    // --- Ride ---------------------------------------------------------------------------

    Param rideTune = semitones("Ride Tune", -12, 12, 0).in("Ride").help("Both rides' pitch.");
    Param rideDecay =
        percent("Ride Decay", 100, 25, 200).in("Ride").help("How long the rides ring.");
    Param rideBell = decibels("Ride Bell", -12, 12, 0)
                         .in("Ride")
                         .help("The rides' ringing tones against their wash.");
    Param rideWash = percent("Ride Wash", 100, 0, 200)
                         .in("Ride")
                         .help("The wash that builds under repeated strokes on the bow.");
    Param rideLevel = decibels("Ride Level", -60, 12, 0)
                          .smoothed(20)
                          .offAtMin()
                          .in("Ride")
                          .role({"level"})
                          .help("The rides' level.");
    Param ridePan =
        percent("Ride Pan", 0, -100, 100).in("Ride").help("Where the rides stand, left to right.");
    Param rideOutput =
        choice("Ride Output",
               {"Main", "Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"}, 0)
            .keys({"main", "out1", "out2", "out3", "out4", "out5", "out6", "out7", "out8"})
            .in("Ride")
            .help("The output the rides play on; the room stays on Main.");

    // --- Crash --------------------------------------------------------------------------

    Param crashTune = semitones("Crash Tune", -12, 12, 0)
                          .in("Crash")
                          .help("The crashes', chinas' and splash's pitch.");
    Param crashDecay = percent("Crash Decay", 100, 25, 200)
                           .in("Crash")
                           .help("How long the crashes, chinas and splash ring.");
    Param crashBloom = percent("Crash Bloom", 100, 0, 200)
                           .in("Crash")
                           .help("How late a crash's upper bands swell after the stroke.");
    Param crashLevel = decibels("Crash Level", -60, 12, 0)
                           .smoothed(20)
                           .offAtMin()
                           .in("Crash")
                           .role({"level"})
                           .help("The crashes' and the splash's level.");
    Param chinaLevel = decibels("China Level", -60, 12, 0)
                           .smoothed(20)
                           .offAtMin()
                           .in("Crash")
                           .role({"level"})
                           .help("The chinas' level.");
    Param crashWidth = percent("Crash Width", 100, 0, 150)
                           .in("Crash")
                           .help("How far the crashes spread: their places and time offsets.");
    Param crashOutput =
        choice("Crash Output",
               {"Main", "Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"}, 0)
            .keys({"main", "out1", "out2", "out3", "out4", "out5", "out6", "out7", "out8"})
            .in("Crash")
            .help("The output the crashes, chinas and splash play on; the room stays on Main.");

    // --- Perc ---------------------------------------------------------------------------

    Param percTune = semitones("Perc Tune", -12, 12, 0)
                         .in("Perc")
                         .help("The cowbell's and the accent bell's pitch.");
    Param percDecay = percent("Perc Decay", 100, 25, 200)
                          .in("Perc")
                          .help("How long the cowbell and the accent bell ring.");
    Param percLevel = decibels("Perc Level", -60, 12, 0)
                          .smoothed(20)
                          .offAtMin()
                          .in("Perc")
                          .role({"level"})
                          .help("The cowbell's and the accent bell's level.");
    Param percPan = percent("Perc Pan", 10, -100, 100)
                        .in("Perc")
                        .help("Where the cowbell and the accent bell stand, left to right.");
    Param percOutput =
        choice("Perc Output",
               {"Main", "Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"}, 0)
            .keys({"main", "out1", "out2", "out3", "out4", "out5", "out6", "out7", "out8"})
            .in("Perc")
            .help("The output the cowbell and accent bell play on; the room stays on Main.");

    // --- Kit ----------------------------------------------------------------------------

    Param humanize = percent("Humanize", 100, 0, 200)
                         .in("Kit")
                         .help("How much one stroke differs from the next: 100 is a drummer's.");
    Param dynamics = percent("Dynamics", 100, 0, 200)
                         .in("Kit")
                         .help("How far velocity moves a stroke's level; its tone follows anyway.");
    Param stick = percent("Stick", 50, 0, 100)
                      .in("Kit")
                      .help("The sticks' tips, from soft to hard: contact time and brightness.");
    Param sympathetic = percent("Sympathetic", 100, 0, 200)
                            .in("Kit")
                            .help("How much the drums and the snares' wires answer each other.");

    // --- Space --------------------------------------------------------------------------

    Param width = percent("Width", 100, 0, 150)
                      .smoothed(20)
                      .in("Space")
                      .help("The whole stage's width: 0 is mono, 100 as measured.");
    Param space = choice("Space", {"Studio", "Booth", "Live Room", "Hall", "Dry"}, 0)
                      .keys({"studio", "booth", "live_room", "hall", "dry"})
                      .in("Space")
                      .help("The room the kit stands in; Studio is the measured one.");
    Param spaceMix = percent("Space Mix", 100, 0, 150)
                         .smoothed(20)
                         .activeUnless(space, {"Dry"})
                         .in("Space")
                         .help("The room's level: 100 is the measured room's.");
    Param spaceDecay = percent("Space Decay", 100, 50, 200)
                           .activeUnless(space, {"Dry"})
                           .in("Space")
                           .help("How long the room rings.");

    // --- Bus ----------------------------------------------------------------------------

    Param tone = decibels("Tone", -6, 6, 0)
                     .in("Bus")
                     .help("A tilt about 1 kHz on the main output: positive brightens.");
    Param punch = percent("Punch", 0, 0, 100)
                      .in("Bus")
                      .help("Lifts the strokes' attacks on the main output.");
    Param glue =
        percent("Glue", 0, 0, 100).in("Bus").help("A gentle compressor on the main output.");
    Param output = decibels("Output", -36, 12, 0)
                       .smoothed(20)
                       .in("Bus")
                       .role({"level"})
                       .help("The level out.");

    // --- MIDI Map -----------------------------------------------------------------------
    // Each articulation's MIDI note number (0..127; -1 = Off). Defaults follow
    // General MIDI (35..59) plus extended articulations and chokes (21..34).

    Param mapKick = integer("Kick Note", -1, 127, 36)
                        .withKey("map_kick")
                        .offAtMin()
                        .notAutomatable()
                        .in("MIDI Map")
                        .help("MIDI note for Kick, hard beater (-1 = Off, default 36 / C2).");
    Param mapKickRound = integer("Kick Round Note", -1, 127, 35)
                             .withKey("map_kick_round")
                             .offAtMin()
                             .notAutomatable()
                             .in("MIDI Map")
                             .help("MIDI note for Kick, round beater (-1 = Off, default 35 / B1).");
    Param mapSnare = integer("Snare 1 Note", -1, 127, 38)
                         .withKey("map_snare")
                         .offAtMin()
                         .notAutomatable()
                         .in("MIDI Map")
                         .help("MIDI note for Snare 1 (-1 = Off, default 38 / D2).");
    Param mapSnareGhost =
        integer("Snare 1 Ghost Note", -1, 127, 25)
            .withKey("map_snare_ghost")
            .offAtMin()
            .notAutomatable()
            .in("MIDI Map")
            .help("MIDI note for Snare 1 ghost note (-1 = Off, default 25 / C#1).");
    Param mapSnareStick =
        integer("Snare 1 Cross-Stick Note", -1, 127, 37)
            .withKey("map_snare_stick")
            .offAtMin()
            .notAutomatable()
            .in("MIDI Map")
            .help("MIDI note for Snare 1 cross-stick (-1 = Off, default 37 / C#2).");
    Param mapSnareOff =
        integer("Snare 1 Wires Off Note", -1, 127, 27)
            .withKey("map_snare_off")
            .offAtMin()
            .notAutomatable()
            .in("MIDI Map")
            .help("MIDI note for Snare 1 wires off (-1 = Off, default 27 / D#1; GM alias 39).");
    Param mapSnare2 = integer("Snare 2 Note", -1, 127, 40)
                          .withKey("map_snare2")
                          .offAtMin()
                          .notAutomatable()
                          .in("MIDI Map")
                          .help("MIDI note for Snare 2 (-1 = Off, default 40 / E2).");
    Param mapSnare2Ghost =
        integer("Snare 2 Ghost Note", -1, 127, 28)
            .withKey("map_snare2_ghost")
            .offAtMin()
            .notAutomatable()
            .in("MIDI Map")
            .help("MIDI note for Snare 2 ghost note (-1 = Off, default 28 / E1).");
    Param mapSnare2Off = integer("Snare 2 Wires Off Note", -1, 127, 29)
                             .withKey("map_snare2_off")
                             .offAtMin()
                             .notAutomatable()
                             .in("MIDI Map")
                             .help("MIDI note for Snare 2 wires off (-1 = Off, default 29 / F1).");
    Param mapTomFloor =
        integer("Floor Tom Note", -1, 127, 41)
            .withKey("map_tom_floor")
            .offAtMin()
            .notAutomatable()
            .in("MIDI Map")
            .help("MIDI note for Floor Tom (-1 = Off, default 41 / F2; GM alias 43).");
    Param mapTomLow = integer("Low Tom Note", -1, 127, 45)
                          .withKey("map_tom_low")
                          .offAtMin()
                          .notAutomatable()
                          .in("MIDI Map")
                          .help("MIDI note for Low Tom (-1 = Off, default 45 / A2).");
    Param mapTomMid = integer("Mid Tom Note", -1, 127, 47)
                          .withKey("map_tom_mid")
                          .offAtMin()
                          .notAutomatable()
                          .in("MIDI Map")
                          .help("MIDI note for Mid Tom (-1 = Off, default 47 / B2; GM alias 48).");
    Param mapTomHigh = integer("High Tom Note", -1, 127, 50)
                           .withKey("map_tom_high")
                           .offAtMin()
                           .notAutomatable()
                           .in("MIDI Map")
                           .help("MIDI note for High Tom (-1 = Off, default 50 / D3).");
    Param mapHatClosed = integer("Hi-Hat Closed Note", -1, 127, 42)
                             .withKey("map_hat_closed")
                             .offAtMin()
                             .notAutomatable()
                             .in("MIDI Map")
                             .help("MIDI note for Hi-Hat Closed (-1 = Off, default 42 / F#2).");
    Param mapHatHalf =
        integer("Hi-Hat Half Open Note", -1, 127, 26)
            .withKey("map_hat_half")
            .offAtMin()
            .notAutomatable()
            .in("MIDI Map")
            .help(
                "MIDI note for Hi-Hat Half Open, following hat_half_open (-1 = Off, default 26 "
                "/ D1).");
    Param mapHatOpen = integer("Hi-Hat Open Note", -1, 127, 46)
                           .withKey("map_hat_open")
                           .offAtMin()
                           .notAutomatable()
                           .in("MIDI Map")
                           .help("MIDI note for Hi-Hat Open (-1 = Off, default 46 / A#2).");
    Param mapHatChick = integer("Hi-Hat Chick Note", -1, 127, 44)
                            .withKey("map_hat_chick")
                            .offAtMin()
                            .notAutomatable()
                            .in("MIDI Map")
                            .help("MIDI note for Hi-Hat Foot Chick (-1 = Off, default 44 / G#2).");
    Param mapHatSplash = integer("Hi-Hat Foot Splash Note", -1, 127, 24)
                             .withKey("map_hat_splash")
                             .offAtMin()
                             .notAutomatable()
                             .in("MIDI Map")
                             .help("MIDI note for Hi-Hat Foot Splash (-1 = Off, default 24 / C1).");
    Param mapHatTip =
        integer("Hi-Hat Tip Note", -1, 127, 54)
            .withKey("map_hat_tip")
            .offAtMin()
            .notAutomatable()
            .in("MIDI Map")
            .help("MIDI note for Hi-Hat light tip at current pedal (-1 = Off, default 54 / F#3).");
    Param mapRide = integer("Bright Ride Note", -1, 127, 51)
                        .withKey("map_ride")
                        .offAtMin()
                        .notAutomatable()
                        .in("MIDI Map")
                        .help("MIDI note for Bright Ride bow (-1 = Off, default 51 / D#3).");
    Param mapRideBell = integer("Bright Ride Bell Note", -1, 127, 53)
                            .withKey("map_ride_bell")
                            .offAtMin()
                            .notAutomatable()
                            .in("MIDI Map")
                            .help("MIDI note for Bright Ride bell (-1 = Off, default 53 / F3).");
    Param mapRide2 = integer("Dark Ride Note", -1, 127, 59)
                         .withKey("map_ride2")
                         .offAtMin()
                         .notAutomatable()
                         .in("MIDI Map")
                         .help("MIDI note for Dark Ride bow (-1 = Off, default 59 / B3).");
    Param mapRide2Bell = integer("Dark Ride Bell Note", -1, 127, 30)
                             .withKey("map_ride2_bell")
                             .offAtMin()
                             .notAutomatable()
                             .in("MIDI Map")
                             .help("MIDI note for Dark Ride bell (-1 = Off, default 30 / F#1).");
    Param mapRide2Edge = integer("Dark Ride Edge Note", -1, 127, 31)
                             .withKey("map_ride2_edge")
                             .offAtMin()
                             .notAutomatable()
                             .in("MIDI Map")
                             .help(
                                 "MIDI note for Dark Ride edge crash (-1 = Off, default 31 / "
                                 "G1).");
    Param mapCrash1 = integer("Crash 1 Note", -1, 127, 49)
                          .withKey("map_crash1")
                          .offAtMin()
                          .notAutomatable()
                          .in("MIDI Map")
                          .help("MIDI note for Crash 1 (-1 = Off, default 49 / C#3).");
    Param mapCrash2 = integer("Crash 2 Note", -1, 127, 57)
                          .withKey("map_crash2")
                          .offAtMin()
                          .notAutomatable()
                          .in("MIDI Map")
                          .help("MIDI note for Crash 2 (-1 = Off, default 57 / A3).");
    Param mapCrash3 = integer("Crash 3 Note", -1, 127, 32)
                          .withKey("map_crash3")
                          .offAtMin()
                          .notAutomatable()
                          .in("MIDI Map")
                          .help("MIDI note for Crash 3 (-1 = Off, default 32 / G#1).");
    Param mapChina1 = integer("China 1 Note", -1, 127, 52)
                          .withKey("map_china1")
                          .offAtMin()
                          .notAutomatable()
                          .in("MIDI Map")
                          .help("MIDI note for China 1 (-1 = Off, default 52 / E3).");
    Param mapChina2 = integer("China 2 Note", -1, 127, 33)
                          .withKey("map_china2")
                          .offAtMin()
                          .notAutomatable()
                          .in("MIDI Map")
                          .help("MIDI note for China 2 (-1 = Off, default 33 / A1).");
    Param mapSplash = integer("Splash Note", -1, 127, 55)
                          .withKey("map_splash")
                          .offAtMin()
                          .notAutomatable()
                          .in("MIDI Map")
                          .help("MIDI note for Splash (-1 = Off, default 55 / G3).");
    Param mapBell = integer("Accent Bell Note", -1, 127, 34)
                        .withKey("map_bell")
                        .offAtMin()
                        .notAutomatable()
                        .in("MIDI Map")
                        .help("MIDI note for Accent Bell (-1 = Off, default 34 / A#1).");
    Param mapCowbell = integer("Cowbell Note", -1, 127, 56)
                           .withKey("map_cowbell")
                           .offAtMin()
                           .notAutomatable()
                           .in("MIDI Map")
                           .help("MIDI note for Cowbell (-1 = Off, default 56 / G#3).");
    Param mapChokeRide = integer("Choke Rides Note", -1, 127, 21)
                             .withKey("map_choke_ride")
                             .offAtMin()
                             .notAutomatable()
                             .in("MIDI Map")
                             .help("MIDI note to choke both rides (-1 = Off, default 21 / A0).");
    Param mapChokeCrash =
        integer("Choke Crashes Note", -1, 127, 22)
            .withKey("map_choke_crash")
            .offAtMin()
            .notAutomatable()
            .in("MIDI Map")
            .help(
                "MIDI note to choke crashes, splash and accent bell (-1 = Off, default 22 / "
                "A#0).");
    Param mapChokeChina = integer("Choke Chinas Note", -1, 127, 23)
                              .withKey("map_choke_china")
                              .offAtMin()
                              .notAutomatable()
                              .in("MIDI Map")
                              .help("MIDI note to choke both chinas (-1 = Off, default 23 / B0).");

    // --- State --------------------------------------------------------------------------

    Kit kit;
    Engine eng;
    Controls ctl;
    Room room;
    bool unplayed = true;
    Array<int, kOuts> busOf;  // each group's output
    Array<int, kBuses> busUsed;
    Array<double, kLevels> levelWas;  // each level's gain at the tick's start
    Array<double, kLevels> levelTo;   // ... and at its end
    double widthWas = 1.0;
    double widthTo = 1.0;
    double mixWas = 1.0;
    double mixTo = 1.0;
    double outWas = 1.0;
    double outTo = 1.0;
    double glueWas = 1.0;
    double glueTo = 1.0;
    Array<Array<Frame, kMaxTick>, kBuses> acc;  // each output's frames this segment
    Array<Frame, kMaxTick> send;                // what goes to the room, and comes back from it
    Array<Biquad, 4> tilt;                      // Tone: a low and a high shelf each side
    bool tilted = false;
    double punchFast = 0.0;  // Punch: the level now and lately
    double punchSlow = 0.0;
    double punchGain = 1.0;
    double punchFastK = 0.0;  // ... and its followers' steps: 1 ms, 60 ms, the gain's 3 ms
    double punchSlowK = 0.0;
    double punchGainK = 0.0;
    double glueLevel = 0.0;    // Glue's detector
    double glueAttackK = 0.0;  // ... and its steps: 5 ms up, 120 ms down
    double glueReleaseK = 0.0;
    double peakKeep = 1.0;  // what a tick keeps of the peaks the editor shows
    int spaceWas = -1;
    double decayWas = 0.0;
    double peakL = 0.0;
    double peakR = 0.0;
    int tailNow = 0;

    // --- What the editor shows, sent by the audio code -------------------------------------

    SharedArray<float, kObjects> energy;  // each piece's level now, 0 .. 1
    Shared<double> hatOpen;               // the hi-hat's pedal, 0 closed .. 1 open
    Shared<double> wires1;                // the snares' wire beds, 0 .. 1
    Shared<double> wires2;
    Shared<double> outLeft;  // the main output's peak, dB, falling back
    Shared<double> outRight;

    // --- Hooks --------------------------------------------------------------------------

    void prepare() {
        fittedKit(kit);
        deriveToms(kit);
        readControls();
        sizeSheets(eng, kit, sampleRate(), false);
        prepareEngine(eng, kit, ctl, sampleRate());
        sizeRoom(room, sampleRate());
        spaceWas = space.index();
        decayWas = spaceDecay;
        setRoom(room, kit, spaceWas, decayWas, sampleRate());
        setTilt();
        levelWas.fill(1.0);
        levelTo.fill(1.0);
        const double fs = sampleRate();
        punchFastK = 1.0 - exp(-1.0 / (0.001 * fs));
        punchSlowK = 1.0 - exp(-1.0 / (0.060 * fs));
        punchGainK = 1.0 - exp(-1.0 / (0.003 * fs));
        glueAttackK = 1.0 - exp(-1.0 / (0.005 * fs));
        glueReleaseK = 1.0 - exp(-1.0 / (0.120 * fs));
        peakKeep = exp(-eng.dt / 0.3);
        readOutputs();
        reportTail();
    }

    void update() {
        setVoiceMode(VoiceMode::Poly);
        readControls();
        for (int o = 0; o < kObjects; ++o) configure(eng, kit, ctl, o, false);
        if (space.index() != spaceWas || spaceDecay != decayWas) {
            spaceWas = space.index();
            decayWas = spaceDecay;
            setRoom(room, kit, spaceWas, decayWas, sampleRate());
        }
        setTilt();
        readOutputs();
        reportTail();
    }

    void readControls() {
        ctl.kickTune = kickTune;
        ctl.kickDecay = kickDecay;
        ctl.kickBeater = kickBeater;
        ctl.kickPan = kickPan * 100.0;
        ctl.snareTune = snareTune;
        ctl.snareDecay = snareDecay;
        ctl.snareWires = snareWires;
        ctl.wireTension = snareWireTension;
        ctl.snare2Tune = snare2Tune;
        ctl.snare2Wires = snare2Wires;
        ctl.snarePan = snarePan * 100.0;
        ctl.tomsTune = tomsTune;
        ctl.tomsSpread = tomsSpread;
        ctl.tomsDecay = tomsDecay;
        ctl.tomsBend = tomsBend;
        ctl.tomsWidth = tomsWidth;
        ctl.hatTune = hatTune;
        ctl.hatDecay = hatDecay;
        ctl.hatHalf = hatHalfOpen;
        ctl.hatTight = hatTightness;
        ctl.hatPan = hatPan * 100.0;
        ctl.rideTune = rideTune;
        ctl.rideDecay = rideDecay;
        ctl.rideBell = rideBell;
        ctl.rideWash = rideWash;
        ctl.ridePan = ridePan * 100.0;
        ctl.crashTune = crashTune;
        ctl.crashDecay = crashDecay;
        ctl.crashBloom = crashBloom;
        ctl.crashWidth = crashWidth;
        ctl.percTune = percTune;
        ctl.percDecay = percDecay;
        ctl.percPan = percPan * 100.0;
        ctl.humanize = humanize;
        ctl.dynamics = dynamics;
        ctl.stick = stick;
        ctl.sympathetic = sympathetic;
        ctl.noteMap[aKickHard] = clamp(roundToInt(mapKick), -1, 127);
        ctl.noteMap[aKickRound] = clamp(roundToInt(mapKickRound), -1, 127);
        ctl.noteMap[aSnare1] = clamp(roundToInt(mapSnare), -1, 127);
        ctl.noteMap[aSnare1Ghost] = clamp(roundToInt(mapSnareGhost), -1, 127);
        ctl.noteMap[aSnare1Stick] = clamp(roundToInt(mapSnareStick), -1, 127);
        ctl.noteMap[aSnare1Off] = clamp(roundToInt(mapSnareOff), -1, 127);
        ctl.noteMap[aSnare2] = clamp(roundToInt(mapSnare2), -1, 127);
        ctl.noteMap[aSnare2Ghost] = clamp(roundToInt(mapSnare2Ghost), -1, 127);
        ctl.noteMap[aSnare2Off] = clamp(roundToInt(mapSnare2Off), -1, 127);
        ctl.noteMap[aTomFloor] = clamp(roundToInt(mapTomFloor), -1, 127);
        ctl.noteMap[aTomLow] = clamp(roundToInt(mapTomLow), -1, 127);
        ctl.noteMap[aTomMid] = clamp(roundToInt(mapTomMid), -1, 127);
        ctl.noteMap[aTomHigh] = clamp(roundToInt(mapTomHigh), -1, 127);
        ctl.noteMap[aHatClosed] = clamp(roundToInt(mapHatClosed), -1, 127);
        ctl.noteMap[aHatHalf] = clamp(roundToInt(mapHatHalf), -1, 127);
        ctl.noteMap[aHatOpen] = clamp(roundToInt(mapHatOpen), -1, 127);
        ctl.noteMap[aHatChick] = clamp(roundToInt(mapHatChick), -1, 127);
        ctl.noteMap[aHatSplash] = clamp(roundToInt(mapHatSplash), -1, 127);
        ctl.noteMap[aRide1] = clamp(roundToInt(mapRide), -1, 127);
        ctl.noteMap[aRide1Bell] = clamp(roundToInt(mapRideBell), -1, 127);
        ctl.noteMap[aRide2] = clamp(roundToInt(mapRide2), -1, 127);
        ctl.noteMap[aRide2Bell] = clamp(roundToInt(mapRide2Bell), -1, 127);
        ctl.noteMap[aRide2Edge] = clamp(roundToInt(mapRide2Edge), -1, 127);
        ctl.noteMap[aCrash1] = clamp(roundToInt(mapCrash1), -1, 127);
        ctl.noteMap[aCrash2] = clamp(roundToInt(mapCrash2), -1, 127);
        ctl.noteMap[aCrash3] = clamp(roundToInt(mapCrash3), -1, 127);
        ctl.noteMap[aChina1] = clamp(roundToInt(mapChina1), -1, 127);
        ctl.noteMap[aChina2] = clamp(roundToInt(mapChina2), -1, 127);
        ctl.noteMap[aSplash] = clamp(roundToInt(mapSplash), -1, 127);
        ctl.noteMap[aBell] = clamp(roundToInt(mapBell), -1, 127);
        ctl.noteMap[aCowbell] = clamp(roundToInt(mapCowbell), -1, 127);
        ctl.noteMap[aChokeRide] = clamp(roundToInt(mapChokeRide), -1, 127);
        ctl.noteMap[aChokeCrash] = clamp(roundToInt(mapChokeCrash), -1, 127);
        ctl.noteMap[aChokeChina] = clamp(roundToInt(mapChokeChina), -1, 127);
        ctl.noteMap[aHatTip] = clamp(roundToInt(mapHatTip), -1, 127);
    }

    void readOutputs() {
        busOf[0] = kickOutput.index();
        busOf[1] = snareOutput.index();
        busOf[2] = tomsOutput.index();
        busOf[3] = hatOutput.index();
        busOf[4] = rideOutput.index();
        busOf[5] = crashOutput.index();
        busOf[6] = percOutput.index();
        busUsed.fill(0);
        busUsed[0] = 1;
        for (int g = 0; g < kOuts; ++g) busUsed[clamp(busOf[g], 0, kBuses - 1)] = 1;
        for (int g = 0; g < kOuts; ++g) eng.outs[g] = busOf[g];
    }

    // Tone: lows down and highs up about 1 kHz, or the reverse.
    void setTilt() {
        const double t = tone;
        tilted = t != 0.0;
        for (int ch = 0; ch < 2; ++ch) {
            tilt[ch * 2].lowShelf(1000.0, 0.5, -0.5 * t);
            tilt[ch * 2 + 1].highShelf(1000.0, 0.5, 0.5 * t);
        }
    }

    // How long the output goes on once the notes stop: the longest ring of
    // any piece at these settings down to -80 dB, and the room after it.
    void reportTail() {
        double longest = 0.0;
        for (int o = 0; o < kObjects; ++o) {
            const Model& m = kit.model[o];
            if (m.sheetModes > 0) continue;
            const double scale = decayOf(ctl, o);
            for (int j = 0; j < m.modes; ++j) longest = max(longest, m.ms[j] * scale);
            for (int b = 0; b < m.bands; ++b) longest = max(longest, m.slowMs[b] * scale);
        }
        // A cymbal rings as its strokes do: a sheet's slowest partials a
        // little longer than their band (none past 5 s), its continuum by
        // itself, its body's modes. A bloom slower than the ring is its
        // tail's second slope, and Decay does not scale it.
        for (int i = 0; i < kRecipes; ++i) {
            const Recipe& r = kit.recipe[i];
            if (kit.model[r.object].sheetModes <= 0) continue;
            const double scale = decayOf(ctl, r.object);
            for (int n = 0; n < r.layers; ++n) {
                const Layer& l = r.layer[n];
                for (int b = 0; b < kBands; ++b) {
                    if (l.slow[b] > -119.0)
                        longest = max(longest, min(1.3 * l.slowMs[b], 5000.0) * scale);
                    if (l.turb[b] > -119.0) longest = max(longest, l.turbMs[b] * scale);
                    if (l.beta[b] > 0.0) longest = max(longest, l.bloomMs[b]);
                }
                if (l.body < 0) continue;
                const Body& body = kit.body[l.body];
                for (int j = 0; j < body.modes; ++j) longest = max(longest, body.ms[j] * scale);
            }
        }
        const double seconds =
            min(longest * 0.001 * 9.2, 60.0) + (room.on ? room.tail : 0.0) + 0.05;
        const int want = ceilToInt(seconds * sampleRate());
        if (want != tailNow) {
            tailNow = want;
            setTail(want);
        }
    }

    // --- Notes --------------------------------------------------------------------------

    void startVoice(int v) {
        if (artForKey(ctl, voiceKey(v)) == aHatHalf) ctl.hatHalf = hatHalfOpen.routed(0);
        strike(eng, kit, ctl, v, voiceKey(v), voiceVelocity(v));
    }

    // Drums play out whatever their keys do.
    void releaseVoice(int v) {
        if (!eng.hit[v].active) voiceFinished(v);
    }

    // Stolen: what it had not yet delivered is lost, and nothing clicks, as
    // the piece's levels only ever move in ramps.
    void stopVoice(int v) { eng.hit[v].active = false; }

    // A level parameter's gain at frame i: nothing at its minimum.
    double gainAt(const Param& p, int i) {
        const double db = p.at(i);
        return db <= -59.99 ? 0.0 : dbToGain(db);
    }

    // The control tick at frame i: the smoothed settings' next values, the
    // pedal under Half Open, then the kit's own tick.
    void controls(int i, bool jump) {
        for (int q = 0; q < kLevels; ++q) levelWas[q] = levelTo[q];
        widthWas = widthTo;
        mixWas = mixTo;
        outWas = outTo;
        glueWas = glueTo;
        levelTo[0] = gainAt(kickLevel, i);
        levelTo[1] = gainAt(snareLevel, i);
        levelTo[2] = gainAt(snare2Level, i);
        levelTo[3] = gainAt(tomsLevel, i);
        levelTo[4] = gainAt(hatLevel, i);
        levelTo[5] = gainAt(rideLevel, i);
        levelTo[6] = gainAt(crashLevel, i);
        levelTo[7] = gainAt(chinaLevel, i);
        levelTo[8] = gainAt(percLevel, i);
        for (int q = 0; q < kLevels; ++q) eng.levels[q] = levelTo[q];
        widthTo = width.at(i);
        mixTo = spaceMix.at(i);
        outTo = dbToGain(output.at(i));
        // Glue: up to 3:1 above -16 dB with a wide knee, and its make-up.
        const double squeeze = glue;
        glueTo =
            squeeze > 0.0
                ? dbToGain(compressorGainDb(gainToDb(glueLevel), -16.0, 1.0 + 2.0 * squeeze, 10.0) +
                           2.5 * squeeze)
                : 1.0;
        if (jump) {
            for (int q = 0; q < kLevels; ++q) levelWas[q] = levelTo[q];
            widthWas = widthTo;
            mixWas = mixTo;
            outWas = outTo;
            glueWas = glueTo;
        }
        if (eng.obj[kHat].follow) eng.obj[kHat].openTo = hatHalfOpen.routed(i);
        tickEngine(eng, kit, ctl);
        peakL *= peakKeep;
        peakR *= peakKeep;
    }

    void process(Block& io) {
        const bool jump = unplayed;
        unplayed = false;
        int at = 0;
        while (at < io.frames) {
            if (eng.phase == 0) controls(at, jump && at == 0);
            const int n = min(io.frames - at, eng.tick - eng.phase);
            segment(io, at, n);
            eng.phase += n;
            if (eng.phase >= eng.tick) eng.phase = 0;
            at += n;
        }
        for (int v = 0; v < voiceCount(); ++v)
            if (voicePlaying(v) && !eng.hit[v].active) voiceFinished(v);
        show();
    }

    // n frames from frame `at` of the block, within one tick: the pieces
    // into their outputs, then the stage, the room and the main bus.
    void segment(Block& io, int at, int n) {
        const double inTick = 1.0 / eng.tick;
        for (int b = 0; b < kBuses; ++b) {
            if (busUsed[b] == 0) continue;
            int i = 0;
            for (Frame& f : acc[b]) {
                if (i >= n) break;
                f.l = 0.0;
                f.r = 0.0;
                ++i;
            }
        }
        for (int o = 0; o < kObjects; ++o) {
            if (!eng.obj[o].ringing) continue;
            renderObject(eng, kit, o, eng.phase, n);
            const int q = levelOf(o);
            const double was = levelWas[q];
            const double step = (levelTo[q] - was) * inTick;
            int i = 0;
            for (Frame& f : acc[clamp(busOf[groupOf(o)], 0, kBuses - 1)]) {
                if (i >= n) break;
                const Frame& x = eng.out[i];
                const double g = was + step * (eng.phase + i + 1);
                f.l += x.l * g;
                f.r += x.r * g;
                ++i;
            }
        }
        // The cymbals' sheets, their place and level in them already.
        for (int s = 0; s < kSheetBuses; ++s)
            renderSheetBus(eng, s, acc[clamp(eng.bus[s].out, 0, kBuses - 1)], eng.phase, n);
        // The stage's width on every output (none of it at 100 %, where the
        // stage is as it was measured), and all of them into the room, whose
        // own width follows below.
        for (Frame& f : send) {
            f.l = 0.0;
            f.r = 0.0;
        }
        const bool plain = widthWas == 1.0 && widthTo == 1.0;
        const double widthStep = (widthTo - widthWas) * inTick;
        for (int b = 0; b < kBuses; ++b) {
            if (busUsed[b] == 0) continue;
            int i = 0;
            for (Frame& f : acc[b]) {
                if (i >= n) break;
                if (!plain) {
                    const double w = widthWas + widthStep * (eng.phase + i + 1);
                    const double mid = 0.5 * (f.l + f.r);
                    const double side = 0.5 * (f.l - f.r) * w;
                    f.l = mid + side;
                    f.r = mid - side;
                }
                Frame& to = send[i];
                to.l += f.l;
                to.r += f.r;
                ++i;
            }
        }
        runRoom(room, send, n);
        const double mixStep = (mixTo - mixWas) * inTick;
        const double outStep = (outTo - outWas) * inTick;
        const double glueStep = (glueTo - glueWas) * inTick;
        const double lift = punch;
        const double squeeze = glue;
        const bool mono = io.channels == 1;
        const Channel mainLeft = io[0];
        const Channel mainRight = io[io.channels - 1];
        int i = 0;
        for (Frame& f : acc[0]) {
            if (i >= n) break;
            // Each ramp from the tick's start, so a tick cut in two plays the same.
            const int since = eng.phase + i + 1;
            const double mix = mixWas + mixStep * since;
            const double out = outWas + outStep * since;
            const double squeezed = glueWas + glueStep * since;
            const Frame& wet = send[i];
            double wetL = wet.l;
            double wetR = wet.r;
            if (!plain) {
                // The room is part of the stage: at 0 % it is mono as well.
                const double w = widthWas + widthStep * since;
                const double mid = 0.5 * (wetL + wetR);
                const double side = 0.5 * (wetL - wetR) * w;
                wetL = mid + side;
                wetR = mid - side;
            }
            double l = f.l + mix * wetL;
            double r = f.r + mix * wetR;
            if (tilted) {
                l = tilt[1].process(tilt[0].process(l));
                r = tilt[3].process(tilt[2].process(r));
            }
            if (lift > 0.0) {
                // Punch: the gain rises while the level stands above its own
                // recent average, by up to 6 dB.
                const double loud = max(abs(l), abs(r));
                punchFast += (loud - punchFast) * punchFastK;
                punchSlow += (loud - punchSlow) * punchSlowK;
                const double over =
                    clamp((punchFast - punchSlow) / (punchFast + punchSlow + 1e-9), 0.0, 1.0);
                punchGain += (1.0 + lift * over - punchGain) * punchGainK;
                l *= punchGain;
                r *= punchGain;
            }
            if (squeeze > 0.0) {
                const double now = max(abs(l), abs(r));
                glueLevel += (now - glueLevel) * (now > glueLevel ? glueAttackK : glueReleaseK);
                l *= squeezed;
                r *= squeezed;
            }
            l = safety(l * out);
            r = safety(r * out);
            if (mono) {
                mainLeft[at + i] += 0.5 * (l + r);
            } else {
                mainLeft[at + i] += l;
                mainRight[at + i] += r;
            }
            peakL = max(peakL, abs(l));
            peakR = max(peakR, abs(r));
            ++i;
        }
        // The other outputs, dry.
        for (int b = 1; b < kBuses; ++b) {
            if (busUsed[b] == 0) continue;
            const Channel left = io.output(b - 1, 0);
            const Channel right = io.output(b - 1, io.channels - 1);
            int j = 0;
            for (Frame& f : acc[b]) {
                if (j >= n) break;
                const double g = outWas + outStep * (eng.phase + j + 1);
                const double l = safety(f.l * g);
                const double r = safety(f.r * g);
                if (mono) {
                    left[at + j] = 0.5 * (l + r);
                } else {
                    left[at + j] = l;
                    right[at + j] = r;
                }
                ++j;
            }
        }
    }

    // What the editor shows: each piece's level, the pedal, the wires and
    // the main output's peak.
    void show() {
        const double full = dbToGain(kOutDb);
        for (int o = 0; o < kObjects; ++o)
            energy[o] = static_cast<float>(clamp(sqrt(eng.obj[o].level / full), 0.0, 1.0));
        hatOpen.set(eng.obj[kHat].open);
        wires1.set(wireBed(kSnare1));
        wires2.set(wireBed(kSnare2));
        outLeft.set(gainToDb(peakL));
        outRight.set(gainToDb(peakR));
    }

    // A snare's wire bed now, 0 .. 1.
    double wireBed(int o) {
        const Model& m = kit.model[o];
        double sum = 0.0;
        for (int b = 0; b < m.bands; ++b)
            sum += eng.obj[o].slow[b * 2] + eng.obj[o].slow[b * 2 + 1];
        return clamp(sqrt(sum / dbToGain(kOutDb)) * 0.25, 0.0, 1.0);
    }

    // --- Factory patches ------------------------------------------------------------------

    void factoryPatches(Patches& p) {
        p.add("Studio Stave Kit").route("modwheel>hat_half_open", 55);
        p.add("Dry Close Booth")
            .set(space, "booth")
            .set(spaceMix, 60)
            .set(width, 70)
            .set(tomsDecay, 80)
            .set(crashDecay, 85)
            .route("modwheel>hat_half_open", 55);
        p.add("Tight Funk Kit")
            .set(kickDecay, 60)
            .set(kickBeater, 75)
            .set(snareTune, 2)
            .set(snareWireTension, 75)
            .set(snareDecay, 70)
            .set(hatTightness, 80)
            .set(hatDecay, 80)
            .set(tomsTune, 2)
            .set(punch, 35)
            .route("modwheel>hat_half_open", 55);
        p.add("Open Live Room")
            .set(space, "live_room")
            .set(spaceMix, 110)
            .set(tomsDecay, 125)
            .set(kickDecay, 120)
            .set(sympathetic, 140)
            .route("modwheel>hat_half_open", 55);
        p.add("Wires Off Tribal")
            .set(snareWires, 0)
            .set(snare2Wires, 0)
            .set(tomsTune, -2)
            .set(tomsBend, 150)
            .set(tomsDecay, 130)
            .set(stick, 30)
            .set(space, "live_room")
            .route("modwheel>hat_half_open", 55);
        p.add("Soft Jazz Kit")
            .set(stick, 30)
            .set(kickBeater, 20)
            .set(kickTune, 4)
            .set(kickDecay, 140)
            .set(snareTune, 1)
            .set(snareWireTension, 30)
            .set(rideWash, 140)
            .set(dynamics, 140)
            .set(tone, -1.5)
            .route("modwheel>hat_half_open", 55);
        p.add("Heavy Rock Punch")
            .set(kickBeater, 90)
            .set(kickTune, -1)
            .set(snareTune, -2)
            .set(snareDecay, 120)
            .set(crashBloom, 140)
            .set(crashLevel, 2)
            .set(dynamics, 70)
            .set(punch, 60)
            .set(glue, 45)
            .set(tone, 1.5)
            .route("modwheel>hat_half_open", 55);
        p.add("Deep Vintage Thud")
            .set(kickTune, -3)
            .set(kickBeater, 15)
            .set(kickDecay, 70)
            .set(snareTune, -3)
            .set(snareWires, 70)
            .set(tomsTune, -3)
            .set(tomsDecay, 70)
            .set(hatTune, -2)
            .set(tone, -3)
            .set(glue, 30)
            .route("modwheel>hat_half_open", 55);
        p.add("Low-Tuned Ballad Hall")
            .set(space, "hall")
            .set(spaceMix, 80)
            .set(snareTune, -4)
            .set(snareDecay, 130)
            .set(tomsTune, -4)
            .set(tomsDecay, 140)
            .set(crashDecay, 130)
            .set(humanize, 120)
            .route("modwheel>hat_half_open", 55);
        p.add("Separate Outs")
            .set(kickOutput, "out1")
            .set(snareOutput, "out2")
            .set(tomsOutput, "out3")
            .set(hatOutput, "out4")
            .set(rideOutput, "out5")
            .set(crashOutput, "out6")
            .set(percOutput, "out7")
            .set(spaceMix, 100)
            .route("modwheel>hat_half_open", 55);
    }

    // The editor: its controls and the pointer, the kit on its rug, and the
    // bar and the console around it.
#include "editor.h"

#include "drawing.h"

#include "console.h"
};
