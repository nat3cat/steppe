// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Larch, an antique upright piano: an old honky-tonk saloon upright
// synthesized from physics, with no samples. Each note is a bank of
// decaying partials at the stiff string's inharmonic frequencies; the
// lowest six are played once per unison string, each a few cents apart, so
// the strings beat against each other as a tired upright's do, and a fast
// "prompt" share of each partial dies away before the slow aftersound
// (the double decay of coupled unisons). The hammer's knock, a sympathetic
// harp that blooms while many strings ring undamped, a pair of coincident
// stereo microphones at the pianist's head and a small saloon (or a closer
// parlor) room surround it.
//
// The numbers below are fits to measurements of an antique upright
// recorded with coincident stereo microphones: its tuning (a sagging bass,
// a flat treble against the tenor, and about 10 cents of drift per key),
// the unison strings' offsets, the inharmonicity, the two-stage decays per
// register and per partial frequency, the spectrum of the hammer's
// excitation, the strike point and the body, the knock, the direct sound's
// pan across the keyboard and the room's reflections and decay.
//
// A voice, per sample: every partial is a complex phasor z <- z * r e^(jw),
// a rotation and a decay in one multiply, with no sine call per sample. Its
// imaginary part is the partial's sound. The phasors are split into two
// groups, panned apart a little by key (the soundboard's modes reach the
// two microphones differently); the hammer's contact is a raised-cosine
// rise, the damper a gain falling at its own rate, and the voice's pan
// moves from the direct sound's toward the sustain's in the first tens of
// milliseconds. Partials too quiet to hear are dropped as they fall.

constexpr int kVoices = 32;
constexpr int kTick = 32;    // frames between a voice's control updates
constexpr int kHalf = 44;    // phasors in each of a voice's two groups
constexpr int kLowKey = 21;  // A0
constexpr int kKeys = 88;    // A0..C8
constexpr int kMaxPartial = 64;
constexpr int kBudget = 1100;  // phasors across the voices before quiet ones are trimmed sooner
constexpr int kHarp = 12;      // the sympathetic harp's resonators (A1..G#2)
constexpr int kLines = 8;      // the room's feedback lines
constexpr int kTaps = 12;      // its early reflections, per side
constexpr double kOut = 0.15;  // a reference strike's level at the output
constexpr double kOutTrimDb = -7.0;   // output trim to match the other stock instruments
constexpr double kToneBias = 6.0;     // baseline tilt (dB) baked in at Tone 0 dB
constexpr double kKnockScale = 0.75;  // overall knock/thump trim (-2.5 dB)
constexpr double kLn10Over20 = 0.11512925464970229;
constexpr double kRefVelocity = 100.0;  // the measured strike, MIDI velocity
constexpr int kTopDamper = 90;          // F#6: the highest key with a damper

// One partial (or one string's share of it): its state and its step.
struct Ph {
    double re = 0.0;
    double im = 0.0;
    double c = 1.0;  // the step now: r cos w, r sin w (with any pitch change)
    double s = 0.0;
    double cb = 1.0;  // the step at the note's own pitch
    double sb = 0.0;
    double th = 0.0;  // w, radians a sample
};

struct Voice {
    Array<Ph, kHalf> pa;  // the two groups
    Array<Ph, kHalf> pb;
    int na = 0;
    int nb = 0;
    bool active = false;
    bool released = false;
    bool choked = false;
    int key = 60;
    int idx = 39;
    int tick = 0;
    int n = 0;           // samples since the strike
    int contactN = 1;    // the hammer's contact, samples
    double bend0 = 1.0;  // the pitch bend (and tuning expression) at the strike
    double eps = 0.0;    // the pitch change applied to the phasors' steps
    double gain = 0.0;   // its output level
    double expr = 1.0;   // the note's volume expression
    double damp = 1.0;   // the damper's gain
    double mulD = 1.0;
    double wob1 = 0.0;  // its wobble's two phases and rates (radians a tick)
    double wob2 = 0.0;
    double wobStep1 = 0.0;
    double wobStep2 = 0.0;
    // Pan: the gains of the two groups, now and their steps a sample.
    double gal = 1.0;
    double gar = 1.0;
    double gbl = 1.0;
    double gbr = 1.0;
    double dgal = 0.0;
    double dgar = 0.0;
    double dgbl = 0.0;
    double dgbr = 0.0;
    // The second group's phase at the right capsule (cosine, sine): the
    // board radiates from many places at once, so the capsules hear its
    // partials at somewhat different phases.
    double rotC = 1.0;
    double rotS = 0.0;
    double ildDirect = 0.0;  // dB, L over R
    double ildA = 0.0;       // the sustain's, per group
    double ildB = 0.0;
    double ildMix = 1.0;  // the direct sound's share, falling
    double ildFall = 0.99;
    // The knock: band-passed noise with a rise and a fall, and a low thump.
    double knockAmp = 0.0;
    double knockMul = 1.0;
    double knockRise = 0.0;
    double knockRiseK = 1.0;
    double knockL = 1.0;
    double knockR = 1.0;
    double thumpRe = 0.0;
    double thumpIm = 0.0;
    double thumpC = 1.0;
    double thumpS = 0.0;
    double level = 0.0;     // its loudness against full scale, 0..1, for the editor
    double cullThr = 1e-5;  // output-level threshold for culling quiet partials
    double lastL = 0.0;     // what it last added, for a stolen voice's fade
    double lastR = 0.0;
};

struct Larch : Instrument {
    static constexpr Info info = {
        .name = "Larch",
        .id = "com.suppleaudio.larch",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Antique upright piano: a synthesized honky-tonk saloon upright with beating "
            "unison strings, stiff-string partials, hammer and keybed knock, sympathetic "
            "resonance, coincident stereo microphones, and a saloon or parlor room.",
        .features = {"synthesizer"},
        .voices = kVoices};

    // --- Piano --------------------------------------------------------------------------

    Param hammer = percent("Hammer", 50, 0, 100)
                       .in("Piano")
                       .help(
                           "The hammers' felt: 50% is the measured piano, lower soft and "
                           "round, higher hard and bright with a shorter contact.");
    Param tone = decibels("Tone", -6, 6, 0)
                     .in("Piano")
                     .help(
                         "A tilt around 1 kHz for each new note: positive lifts the upper "
                         "partials, negative darkens them.");
    Param knock = percent("Knock", 100, 0, 200)
                      .in("Piano")
                      .help(
                          "The hammer, key and keybed's wooden knock against the measured "
                          "action at 100%.");
    Param damper = percent("Damper", 50, 0, 100)
                       .in("Piano")
                       .help(
                           "How fast the felt dampers silence a released key: 0% tight, 50% "
                           "the measured piano, 100% old and leaky. Keys above F#6 have none.");
    Param sympathetic = percent("Sympathetic", 30, 0, 100)
                            .in("Piano")
                            .help(
                                "The undamped strings ringing along while several notes "
                                "sound, as under the sustain pedal.");

    // --- Character ----------------------------------------------------------------------

    Param honkyTonk = percent("Honky-Tonk", 100, 0, 200)
                          .in("Character")
                          .help(
                              "How far each key's unison strings stray from each other: 0% "
                              "in tune, 100% the measured saloon piano, 200% a wild barroom.");
    Param age = percent("Age", 100, 0, 100)
                    .in("Character")
                    .help(
                        "The instrument's years: its drifted tuning, sagging bass, stiffer "
                        "strings and jangling treble. 0% is a freshly tuned upright.");
    Param wobble = percent("Wobble", 0, 0, 100)
                       .in("Character")
                       .help(
                           "A slow, dreamy pitch wander and flutter, as of a worn recording: "
                           "0% is steady.");

    // --- Space --------------------------------------------------------------------------

    Param space = choice("Space", {"Saloon", "Parlor", "Dry"}, 0)
                      .keys({"saloon", "parlor", "dry"})
                      .in("Space")
                      .help(
                          "Where the piano stands: the measured saloon, a closer, smaller "
                          "parlor, or no room at all.");
    Param spaceMix = percent("Space Mix", 100, 0, 150)
                         .smoothed(20)
                         .activeUnless(space, {"dry"})
                         .in("Space")
                         .help("The room against the piano: 100% as measured.");
    Param spaceDecay = percent("Space Decay", 100, 50, 200)
                           .activeUnless(space, {"dry"})
                           .in("Space")
                           .help("How long the room rings, against its measured decay.");
    Param width = percent("Width", 100, 0, 150)
                      .smoothed(20)
                      .in("Space")
                      .help(
                          "The stereo width of the microphones: 0% is mono, 100% the measured "
                          "pair.");
    Param volume = decibels("Volume", -48, 12, 0)
                       .smoothed(20)
                       .offAtMin()
                       .in("Space")
                       .help("The output level.");

    // --- What an editor shows ---------------------------------------------------------------

    SharedArray<float, 88> activeKeys;  // A0..C8: each key's level, 0..1
    Shared<double> outLevel;            // the output's peak, dB, falling back
    Shared<double> roomLevel;           // the room's energy, 0..1

    // --- The measured curves, per key A0..C8 ---------------------------------------------------

    // The measured tuning, cents from equal temperament at A440 (A0..C8)
    Array<double, 88> stretchCents = {
        -42.82, -33.55, -26.20, -20.37, -15.73, -12.01, -8.98, -6.47, -4.34, -2.47, -0.78,
        0.79,   2.27,   3.69,   5.04,   6.32,   7.50,   8.54,  9.40,  10.06, 10.48, 10.66,
        10.59,  10.30,  9.81,   9.17,   8.44,   7.67,   6.93,  6.26,  5.71,  5.32,  5.09,
        5.03,   5.09,   5.24,   5.44,   5.64,   5.81,   5.90,  5.89,  5.75,  5.49,  5.08,
        4.53,   3.86,   3.09,   2.27,   1.44,   0.64,   -0.08, -0.69, -1.18, -1.53, -1.77,
        -1.89,  -1.95,  -1.96,  -1.98,  -2.04,  -2.18,  -2.43, -2.80, -3.29, -3.87, -4.50,
        -5.13,  -5.71,  -6.20,  -6.55,  -6.74,  -6.75,  -6.57, -6.21, -5.69, -5.02, -4.23,
        -3.35,  -2.40,  -1.43,  -0.46,  0.48,   1.38,   2.23,  3.04,  3.87,  4.77,  5.87};

    // Each key's own drift around it (measured; the ten keys the recording lacks dealt from a seed)
    Array<double, 88> driftCents = {
        -26.89, 4.42,  30.50, 23.89, 13.66, -0.63, 8.46,  4.95,   8.98,  -14.66, -9.28,
        -7.11,  -4.16, 14.84, -7.90, 9.15,  -1.99, -6.31, 5.54,   1.62,  -2.77,  3.13,
        -10.22, 4.77,  6.15,  8.26,  14.63, -9.58, -8.62, -14.37, 0.49,  1.31,   -4.72,
        -1.83,  -8.06, 0.96,  3.34,  3.19,  11.29, -0.98, 1.07,   -3.24, -5.62,  8.59,
        0.43,   7.37,  -3.45, 1.29,  9.22,  -4.83, -3.74, -3.78,  1.12,  -6.16,  9.45,
        -11.03, -9.70, -9.14, -8.33, 11.59, 17.70, 7.21,  14.62,  2.98,  -5.40,  -2.90,
        -4.02,  -9.99, -6.45, 5.03,  -1.26, -9.80, 4.15,  10.77,  -0.75, 2.05,   -17.91,
        -3.14,  10.87, -3.97, 17.77, -5.07, 14.00, -2.56, -38.12, 14.28, 7.59,   9.63};

    // Inharmonicity B, x1e-4
    Array<double, 88> inharm = {
        4.162,  3.892,  3.653,  3.442,  3.256,  3.093,  2.950,  2.825,  2.718,  2.625,  2.546,
        2.479,  2.422,  2.373,  2.332,  2.296,  2.265,  2.239,  2.217,  2.199,  2.185,  2.175,
        2.172,  2.174,  2.184,  2.204,  2.233,  2.275,  2.330,  2.399,  2.485,  2.587,  2.708,
        2.848,  3.010,  3.196,  3.406,  3.645,  3.915,  4.220,  4.562,  4.946,  5.376,  5.858,
        6.397,  7.000,  7.675,  8.431,  9.279,  10.230, 11.300, 12.500, 13.850, 15.360, 17.040,
        18.920, 20.970, 23.200, 25.560, 28.010, 30.480, 32.900, 35.190, 37.320, 39.280, 41.080,
        42.750, 44.320, 45.810, 47.240, 48.610, 49.920, 51.190, 52.460, 53.790, 55.240, 56.890,
        58.730, 60.720, 62.730, 64.590, 66.080, 67.030, 67.280, 66.810, 65.640, 63.920, 61.870};

    // The unison strings' offsets, cents at Honky-Tonk 100% (measured where resolved, else seeded
    // at the measured spread)
    Array<double, 88> string1 = {
        0.00,  0.00,  0.00,  -2.45, -6.59, -6.73, -3.04, -10.83, -2.22, -2.29, -3.22, -2.12,  -3.61,
        -2.60, -2.42, -5.81, -2.47, -2.10, -2.45, -4.25, -2.21,  -1.87, -1.94, -3.62, -2.74,  -1.72,
        -2.00, -2.19, -1.70, -2.77, -3.98, -3.50, -4.35, -2.99,  -1.73, -5.02, -3.87, -4.62,  -4.60,
        -6.43, -4.64, -5.65, -3.48, -4.15, -2.28, -4.58, -4.66,  -4.91, -4.50, -5.60, -5.04,  -3.70,
        -5.50, -2.27, -3.56, -5.03, -2.28, -2.31, -2.96, -3.69,  -4.41, -7.84, -2.14, -13.65, -4.76,
        -2.72, -4.87, -2.11, -3.79, -2.65, -8.17, -5.96, -4.23,  -6.62, -7.57, -8.14, -7.02,  -7.29,
        -7.90, -6.81, -6.76, -7.13, -7.33, -7.32, -6.11, -5.13,  -6.89, -5.34};

    Array<double, 88> string2 = {
        0.00,  0.00,  0.00,  2.45,  6.59,  6.73,  3.04,  10.83, 2.22,  2.29,  3.22,  2.12,  3.61,
        2.60,  2.42,  5.82,  2.46,  2.10,  2.45,  4.25,  2.21,  1.87,  1.94,  3.62,  2.74,  1.72,
        2.00,  0.07,  0.13,  -0.35, -0.26, -0.05, -0.14, -0.40, -0.06, -0.40, 0.15,  -0.09, -0.89,
        1.36,  -1.63, 1.20,  -0.57, -0.34, 0.03,  0.49,  -0.15, 0.14,  0.63,  0.03,  -0.13, -0.10,
        -0.96, -0.76, 0.06,  -0.96, -0.24, -0.61, 0.17,  -0.59, 0.72,  -0.17, -0.64, 0.30,  -0.24,
        -0.98, -1.11, -0.50, 0.10,  -0.88, -0.84, -1.18, 0.19,  0.52,  -0.37, -0.77, -1.50, -1.41,
        -1.05, 0.53,  0.50,  1.19,  0.99,  0.88,  1.13,  -1.29, 0.34,  -0.90};

    Array<double, 88> string3 = {
        0.00, 0.00, 0.00, 0.00,  0.00, 0.00, 0.00, 0.00, 0.00, 0.00, 0.00, 0.00, 0.00, 0.00, 0.00,
        0.00, 0.00, 0.00, 0.00,  0.00, 0.00, 0.00, 0.00, 0.00, 0.00, 0.00, 0.00, 2.12, 1.57, 3.11,
        4.24, 3.55, 4.48, 3.39,  1.79, 5.42, 3.73, 4.71, 5.49, 5.08, 6.28, 4.44, 4.04, 4.50, 2.26,
        4.09, 4.80, 4.77, 3.88,  5.57, 5.17, 3.80, 6.46, 3.03, 3.50, 6.00, 2.52, 2.92, 2.79, 4.28,
        3.68, 8.01, 2.78, 13.35, 4.99, 3.70, 5.97, 2.61, 3.69, 3.53, 9.00, 7.14, 4.05, 6.10, 7.94,
        8.91, 8.52, 8.70, 8.95,  6.28, 6.26, 5.94, 6.34, 6.44, 4.99, 6.42, 6.55, 6.24};

    // Partial decay past the eighth, by frequency: lossA + lossB * (f / 1 kHz)^1.4 (dB/s)
    Array<double, 88> lossA = {
        4.53,  4.54,  4.55,  4.57,  4.59,  4.62,  4.65,   4.68,   4.70,   4.71,   4.71,
        4.70,  4.67,  4.64,  4.59,  4.53,  4.47,  4.41,   4.35,   4.31,   4.29,   4.29,
        4.33,  4.40,  4.50,  4.65,  4.83,  5.03,  5.22,   5.38,   5.50,   5.55,   5.55,
        5.49,  5.38,  5.23,  5.07,  4.90,  4.74,  4.61,   4.51,   4.41,   4.30,   4.17,
        4.00,  3.79,  3.56,  3.35,  3.25,  3.32,  3.65,   4.26,   5.16,   6.32,   7.70,
        9.31,  11.14, 13.21, 15.49, 17.91, 20.34, 22.60,  24.58,  26.24,  27.63,  28.88,
        30.15, 31.57, 33.30, 35.47, 38.18, 41.54, 45.61,  50.39,  55.78,  61.60,  67.55,
        73.38, 78.86, 83.91, 88.52, 92.76, 96.74, 100.54, 104.23, 107.86, 111.43, 114.91};

    Array<double, 88> lossB = {
        6.40, 6.29, 6.08, 5.77, 5.36, 4.86, 4.30, 3.71, 3.11, 2.52, 2.00, 2.00, 2.00, 2.00, 2.00,
        2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00,
        2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.10, 2.33, 2.53, 2.71, 2.87, 3.03, 3.20, 3.39, 3.60,
        3.85, 4.11, 4.36, 4.59, 4.77, 4.88, 4.92, 4.88, 4.78, 4.62, 4.41, 4.13, 3.80, 3.43, 3.05,
        2.68, 2.36, 2.10, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00,
        2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00, 2.00};

    // Partials 1-8's single-slope decay, dB/s ([n - 1][key])
    Array<double, 704> partialRate = {
        6.08,   7.58,   9.41,   11.65,  14.38,  17.67,  21.42,  25.12,  27.73,  28.13,  26.15,
        22.70,  18.86,  15.34,  12.42,  10.12,  8.41,   7.20,   6.41,   5.96,   5.75,   5.73,
        5.85,   6.11,   6.48,   6.95,   7.48,   7.95,   8.29,   8.40,   8.30,   7.99,   7.56,
        7.06,   6.57,   6.13,   5.77,   5.52,   5.37,   5.30,   5.30,   5.36,   5.46,   5.59,
        5.75,   5.94,   6.18,   6.46,   6.80,   7.21,   7.68,   8.23,   8.83,   9.46,   10.10,
        10.75,  11.40,  12.08,  12.77,  13.48,  14.19,  14.88,  15.57,  16.28,  17.05,  17.95,
        19.07,  20.47,  22.24,  24.42,  27.06,  30.16,  33.73,  37.73,  42.13,  46.84,  51.80,
        56.89,  62.01,  67.04,  71.85,  76.30,  80.24,  83.54,  86.13,  87.99,  89.18,  89.81,
        21.70,  15.76,  11.80,  9.15,   7.35,   6.11,   5.25,   4.66,   4.29,   4.10,   4.09,
        4.23,   4.48,   4.79,   5.09,   5.32,   5.43,   5.38,   5.22,   5.00,   4.81,   4.68,
        4.64,   4.70,   4.88,   5.18,   5.61,   6.11,   6.60,   6.99,   7.22,   7.28,   7.17,
        6.95,   6.68,   6.42,   6.21,   6.08,   6.03,   6.06,   6.16,   6.33,   6.55,   6.84,
        7.20,   7.64,   8.15,   8.74,   9.42,   10.19,  11.05,  12.00,  13.02,  14.10,  15.24,
        16.45,  17.71,  19.03,  20.40,  21.78,  23.16,  24.54,  25.94,  27.41,  29.02,  30.84,
        32.91,  35.21,  37.67,  40.11,  42.35,  44.20,  45.56,  46.51,  47.27,  48.18,  49.54,
        51.60,  54.49,  58.35,  63.30,  69.53,  77.34,  87.24,  100.09, 117.27, 141.04, 174.88,
        1.00,   1.26,   1.62,   2.07,   2.60,   3.22,   3.93,   4.69,   5.41,   6.00,   6.39,
        6.56,   6.53,   6.36,   6.10,   5.80,   5.50,   5.24,   5.04,   4.92,   4.86,   4.87,
        4.91,   4.97,   5.05,   5.13,   5.18,   5.20,   5.20,   5.19,   5.18,   5.19,   5.24,
        5.33,   5.47,   5.66,   5.91,   6.20,   6.52,   6.86,   7.22,   7.59,   7.98,   8.39,
        8.84,   9.35,   9.92,   10.58,  11.35,  12.23,  13.26,  14.46,  15.84,  17.40,  19.15,
        21.06,  23.08,  25.15,  27.19,  29.11,  30.82,  32.29,  33.53,  34.63,  35.75,  37.09,
        38.82,  41.13,  44.13,  47.92,  52.54,  58.02,  64.30,  71.28,  78.75,  86.37,  93.82,
        100.79, 107.12, 112.79, 117.89, 122.67, 127.49, 132.81, 139.15, 147.00, 156.71, 168.49,
        2.88,   3.01,   3.10,   3.17,   3.24,   3.34,   3.46,   3.65,   3.90,   4.22,   4.57,
        4.92,   5.23,   5.46,   5.59,   5.64,   5.58,   5.43,   5.22,   4.98,   4.74,   4.54,
        4.38,   4.27,   4.21,   4.20,   4.25,   4.34,   4.48,   4.64,   4.83,   5.05,   5.29,
        5.56,   5.85,   6.16,   6.49,   6.82,   7.16,   7.51,   7.89,   8.30,   8.77,   9.30,
        9.93,   10.68,  11.56,  12.61,  13.86,  15.32,  17.06,  19.08,  21.42,  24.06,  26.97,
        30.04,  33.16,  36.13,  38.79,  40.98,  42.65,  43.84,  44.75,  45.65,  46.87,  48.72,
        51.42,  55.10,  59.76,  65.21,  71.13,  77.11,  82.74,  87.69,  91.79,  94.96,  97.21,
        98.60,  99.20,  99.16,  98.62,  97.77,  96.72,  95.54,  94.05,  91.91,  88.58,  83.60,
        3.15,   3.58,   4.04,   4.49,   4.89,   5.19,   5.34,   5.30,   5.05,   4.64,   4.16,
        3.70,   3.30,   2.99,   2.75,   2.58,   2.47,   2.43,   2.44,   2.49,   2.59,   2.71,
        2.87,   3.07,   3.29,   3.53,   3.78,   4.03,   4.27,   4.49,   4.70,   4.91,   5.13,
        5.38,   5.67,   6.00,   6.37,   6.79,   7.24,   7.73,   8.23,   8.76,   9.32,   9.93,
        10.61,  11.37,  12.26,  13.30,  14.53,  16.00,  17.77,  19.90,  22.49,  25.55,  29.09,
        33.00,  37.10,  41.11,  44.76,  47.76,  49.97,  51.39,  52.24,  52.89,  53.80,  55.41,
        58.07,  61.96,  67.06,  73.10,  79.53,  85.68,  90.92,  94.91,  97.72,  99.74,  101.44,
        103.19, 105.20, 107.46, 109.86, 112.22, 114.36, 116.15, 117.55, 118.68, 119.74, 121.08,
        5.61,   6.02,   6.34,   6.58,   6.75,   6.86,   6.93,   6.94,   6.87,   6.68,   6.35,
        5.87,   5.31,   4.73,   4.19,   3.73,   3.37,   3.13,   3.02,   3.04,   3.17,   3.38,
        3.66,   3.99,   4.36,   4.72,   5.05,   5.32,   5.53,   5.69,   5.84,   5.99,   6.16,
        6.37,   6.62,   6.91,   7.25,   7.62,   8.03,   8.49,   9.02,   9.62,   10.31,  11.10,
        12.02,  13.06,  14.26,  15.63,  17.22,  19.07,  21.25,  23.84,  26.94,  30.60,  34.83,
        39.52,  44.48,  49.40,  53.95,  57.78,  60.64,  62.46,  63.42,  63.92,  64.45,  65.56,
        67.67,  71.04,  75.73,  81.47,  87.68,  93.44,  97.74,  99.82,  99.49,  97.18,  93.77,
        90.15,  86.97,  84.59,  83.13,  82.58,  82.86,  83.87,  85.51,  87.68,  90.32,  93.33,
        6.45,   6.61,   6.58,   6.39,   6.09,   5.71,   5.26,   4.78,   4.29,   3.83,   3.43,
        3.12,   2.90,   2.76,   2.71,   2.73,   2.83,   3.02,   3.29,   3.63,   4.02,   4.41,
        4.79,   5.14,   5.43,   5.64,   5.77,   5.84,   5.90,   5.98,   6.10,   6.29,   6.54,
        6.85,   7.23,   7.67,   8.16,   8.68,   9.25,   9.88,   10.57,  11.35,  12.25,  13.28,
        14.48,  15.88,  17.51,  19.40,  21.60,  24.15,  27.09,  30.45,  34.22,  38.36,  42.77,
        47.29,  51.75,  55.92,  59.56,  62.41,  64.26,  65.06,  64.95,  64.30,  63.59,  63.34,
        63.97,  65.78,  68.85,  73.04,  77.81,  82.25,  85.05,  84.82,  80.54,  72.05,  60.26,
        46.90,  33.91,  22.79,  14.27,  8.36,   4.60,   2.38,   1.17,   1.00,   1.00,   1.00,
        9.45,   8.41,   7.58,   6.89,   6.30,   5.78,   5.32,   4.92,   4.58,   4.31,   4.10,
        3.95,   3.85,   3.79,   3.76,   3.76,   3.79,   3.87,   3.98,   4.13,   4.31,   4.51,
        4.71,   4.92,   5.12,   5.31,   5.49,   5.67,   5.88,   6.13,   6.44,   6.80,   7.23,
        7.72,   8.28,   8.89,   9.55,   10.26,  11.01,  11.82,  12.71,  13.72,  14.88,  16.24,
        17.84,  19.75,  22.01,  24.69,  27.89,  31.67,  36.14,  41.32,  47.13,  53.34,  59.48,
        64.99,  69.28,  71.93,  72.69,  71.61,  68.95,  65.17,  60.94,  56.95,  53.92,  52.37,
        52.66,  54.90,  59.08,  65.14,  73.03,  82.69,  94.02,  106.75, 120.34, 133.88, 146.15,
        155.69, 161.12, 161.48, 156.42, 146.38, 132.41, 115.95, 98.49,  81.34,  65.48,  51.52};

    // The fundamental's two stages (from C2): prompt and aftersound decay (dB/s) and the
    // aftersound's level (dB)
    Array<double, 88> h1Prompt = {
        140.54, 131.53, 122.68, 114.01, 105.54, 97.28, 89.27,  81.50,  74.00,  66.77,  59.82,
        53.18,  46.88,  41.00,  35.61,  30.84,  26.80, 23.61,  21.34,  20.00,  19.54,  19.81,
        20.66,  21.88,  23.28,  24.68,  25.96,  27.05, 27.92,  28.58,  29.07,  29.41,  29.65,
        29.81,  29.91,  29.96,  30.01,  30.06,  30.16, 30.32,  30.59,  30.98,  31.48,  32.06,
        32.68,  33.31,  33.91,  34.45,  34.90,  35.25, 35.48,  35.57,  35.52,  35.33,  35.03,
        34.65,  34.24,  33.84,  33.51,  33.30,  33.28, 33.51,  34.05,  34.99,  36.38,  38.26,
        40.63,  43.43,  46.59,  49.99,  53.54,  57.18, 60.88,  64.61,  68.36,  72.14,  75.95,
        79.78,  83.62,  87.48,  91.34,  95.19,  99.00, 102.75, 106.39, 109.91, 113.26, 116.40};

    Array<double, 88> h1After = {
        26.02, 24.35, 22.71, 21.11, 19.55, 18.03, 16.56, 15.14, 13.77, 12.44, 11.17, 9.95,  8.79,
        7.70,  6.70,  5.79,  5.02,  4.40,  3.94,  3.66,  3.56,  3.62,  3.82,  4.11,  4.44,  4.78,
        5.08,  5.32,  5.47,  5.54,  5.53,  5.46,  5.35,  5.19,  5.01,  4.81,  4.60,  4.39,  4.21,
        4.05,  3.95,  3.91,  3.93,  4.02,  4.17,  4.37,  4.61,  4.90,  5.22,  5.58,  5.97,  6.39,
        6.85,  7.34,  7.86,  8.41,  8.97,  9.55,  10.15, 10.76, 11.40, 12.09, 12.86, 13.78, 14.91,
        16.34, 18.15, 20.38, 23.02, 26.02, 29.30, 32.79, 36.41, 40.10, 43.83, 47.57, 51.27, 54.90,
        58.38, 61.65, 64.61, 67.17, 69.26, 70.83, 71.86, 72.34, 72.30, 71.73};

    Array<double, 88> h1Level = {
        -11.60, -10.95, -10.34, -9.78,  -9.27,  -8.82,  -8.43,  -8.11,  -7.87,  -7.69,  -7.60,
        -7.60,  -7.69,  -7.89,  -8.22,  -8.70,  -9.34,  -10.14, -11.08, -12.13, -13.22, -14.31,
        -15.32, -16.19, -16.89, -17.41, -17.75, -17.94, -18.02, -18.02, -17.96, -17.88, -17.79,
        -17.69, -17.60, -17.52, -17.45, -17.41, -17.38, -17.37, -17.39, -17.42, -17.45, -17.47,
        -17.48, -17.47, -17.43, -17.35, -17.23, -17.07, -16.85, -16.58, -16.24, -15.83, -15.35,
        -14.81, -14.24, -13.64, -13.04, -12.47, -11.96, -11.50, -11.13, -10.84, -10.63, -10.46,
        -10.32, -10.16, -9.97,  -9.72,  -9.43,  -9.10,  -8.75,  -8.41,  -8.08,  -7.78,  -7.52,
        -7.32,  -7.22,  -7.24,  -7.41,  -7.76,  -8.30,  -9.05,  -9.98,  -11.08, -12.32, -13.68};

    // The excitation slope, dB per octave of partial number
    Array<double, 88> slope = {
        -5.48,  -5.64,  -5.99,  -6.56,  -7.28,  -8.06,  -8.73,  -9.20,  -9.45,  -9.48,  -9.36,
        -9.15,  -8.98,  -8.94,  -8.99,  -9.05,  -9.16,  -9.27,  -9.36,  -9.46,  -9.59,  -9.72,
        -9.82,  -9.85,  -9.79,  -9.69,  -9.56,  -9.47,  -9.43,  -9.46,  -9.56,  -9.71,  -9.84,
        -9.88,  -9.72,  -9.64,  -9.55,  -9.45,  -9.28,  -9.17,  -9.12,  -9.11,  -9.09,  -9.47,
        -9.73,  -9.88,  -9.72,  -9.65,  -9.30,  -8.99,  -9.01,  -9.19,  -9.45,  -9.95,  -11.00,
        -11.66, -12.33, -13.28, -14.14, -14.98, -15.79, -16.58, -17.30, -17.98, -18.66, -19.39,
        -20.25, -21.28, -22.31, -23.41, -24.59, -25.90, -27.03, -28.00, -28.82, -29.51, -30.16,
        -30.76, -31.34, -31.90, -32.42, -32.87, -33.17, -33.37, -33.46, -33.47, -33.38, -33.26};

    // The body, dB on a 1/6-octave grid from 25 Hz
    Array<double, 56> body = {-74.20, -68.20, -62.20, -56.20, -50.20, -44.20, -38.20, -32.20,
                              -27.33, -22.56, -18.43, -14.76, -10.80, -6.80,  -3.62,  -1.82,
                              -1.24,  -1.07,  -0.52,  0.40,   0.93,   0.74,   -0.13,  -1.06,
                              -1.50,  -1.40,  -2.06,  -2.29,  -1.56,  -0.71,  -0.36,  0.59,
                              2.13,   3.30,   3.60,   3.09,   2.23,   1.39,   0.69,   0.17,
                              -0.35,  -1.28,  -2.55,  -4.03,  -5.57,  -6.91,  -8.61,  -10.64,
                              -12.34, -10.96, -7.13,  -10.13, -13.13, -16.13, -19.13, -22.13};

    // Partials 1-10's own level against the model, dB ([n - 1][key])
    Array<double, 880> lowPartials = {
        18.0, 18.0, 17.2, 14.9, 12.4, 9.8,   7.6,   5.6,   3.9,   2.5,  1.2,  0.3,  0.2,  0.7,
        1.6,  2.7,  3.6,  4.3,  4.6,  4.6,   4.3,   3.9,   3.4,   2.9,  2.4,  2.0,  1.7,  1.5,
        1.4,  1.3,  1.1,  0.8,  0.3,  -0.3,  -0.7,  -1.0,  -1.0,  -0.6, 0.2,  1.2,  2.2,  3.1,
        3.7,  3.7,  3.4,  3.1,  3.1,  3.4,   4.2,   5.4,   6.5,   7.3,  7.7,  7.4,  6.8,  6.0,
        5.2,  4.6,  4.2,  3.9,  3.7,  3.4,   3.0,   2.4,   1.8,   1.1,  0.6,  0.2,  -0.1, -0.1,
        0.0,  0.4,  0.8,  1.0,  1.2,  1.3,   1.4,   1.4,   1.4,   1.3,  1.3,  1.2,  1.1,  0.9,
        0.8,  0.5,  0.1,  -0.3, 0.9,  -0.3,  -1.7,  -2.6,  -3.1,  -3.1, -3.0, -2.9, -2.8, -2.6,
        -2.3, -1.9, -1.5, -1.2, -1.1, -1.2,  -1.6,  -2.1,  -2.6,  -3.0, -3.4, -3.6, -3.8, -3.8,
        -3.8, -3.6, -3.3, -2.9, -2.6, -2.3,  -2.0,  -1.6,  -1.1,  -0.6, -0.0, 0.4,  0.8,  1.0,
        1.3,  1.4,  1.5,  1.4,  1.2,  1.0,   0.8,   0.8,   0.8,   0.7,  0.4,  -0.2, -1.1, -2.2,
        -3.2, -3.9, -4.4, -4.7, -4.8, -4.8,  -4.6,  -4.4,  -4.1,  -3.5, -2.8, -2.0, -1.1, -0.3,
        0.3,  0.8,  1.0,  1.0,  0.8,  0.6,   0.1,   -0.7,  -1.6,  -2.4, -3.0, -3.3, -3.2, -2.8,
        -2.2, -1.6, -1.2, -0.9, -0.8, -0.3,  0.6,   1.8,   -2.8,  -2.6, -2.3, -1.8, -1.1, -0.2,
        0.5,  1.1,  1.6,  1.9,  2.1,  2.1,   1.9,   1.5,   1.0,   0.5,  0.1,  -0.1, -0.1, -0.1,
        -0.0, -0.1, -0.2, -0.3, -0.4, -0.5,  -0.6,  -0.7,  -0.8,  -1.0, -1.1, -1.1, -1.1, -1.3,
        -1.5, -2.0, -2.6, -3.3, -4.0, -4.5,  -5.0,  -5.3,  -5.4,  -5.3, -5.1, -4.7, -4.3, -4.0,
        -4.0, -4.2, -4.4, -4.7, -4.8, -4.6,  -4.3,  -4.1,  -4.0,  -4.0, -4.0, -4.2, -4.4, -4.6,
        -4.8, -5.0, -5.0, -4.8, -4.3, -3.7,  -3.3,  -2.9,  -2.4,  -1.7, -1.1, -0.4, 0.4,  1.1,
        1.6,  2.0,  2.3,  2.8,  3.6,  4.2,   4.7,   4.9,   5.0,   5.1,  5.1,  0.0,  -0.8, -0.9,
        -1.0, -1.3, -1.5, -1.8, -2.0, -2.0,  -1.9,  -1.7,  -1.4,  -1.1, -0.9, -0.9, -1.1, -1.5,
        -2.0, -2.7, -3.4, -4.1, -4.7, -5.3,  -5.8,  -6.1,  -6.3,  -6.2, -5.9, -5.5, -5.1, -4.7,
        -4.5, -4.3, -3.9, -3.5, -2.9, -2.5,  -2.2,  -2.3,  -2.6,  -3.2, -3.9, -4.5, -4.9, -5.0,
        -5.0, -4.9, -4.7, -4.6, -4.5, -4.5,  -4.3,  -4.0,  -3.6,  -2.8, -1.8, -0.8, 0.0,  0.8,
        1.5,  1.9,  2.1,  2.1,  1.9,  1.7,   1.5,   1.5,   1.6,   1.9,  2.1,  2.2,  2.3,  2.3,
        2.3,  2.4,  2.4,  2.4,  2.4,  0.0,   0.0,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        0.0,  0.0,  0.8,  1.0,  1.2,  1.3,   1.3,   1.2,   1.0,   0.7,  0.4,  0.1,  -0.5, -1.5,
        -2.9, -4.9, -6.9, -8.6, -9.9, -10.6, -10.8, -10.7, -10.2, -9.4, -8.2, -6.8, -5.5, -4.3,
        -3.4, -2.7, -2.3, -1.9, -1.8, -2.0,  -2.4,  -3.0,  -3.7,  -4.4, -4.9, -5.3, -5.6, -5.6,
        -5.5, -5.3, -5.0, -4.8, -4.6, -4.7,  -5.0,  -5.5,  -6.1,  -6.5, -6.7, -6.6, -6.1, -5.2,
        -4.0, -2.7, -1.6, -0.4, 0.6,  1.4,   1.9,   2.4,   2.7,   2.8,  2.9,  2.8,  2.7,  2.6,
        2.5,  2.5,  2.4,  2.4,  2.4,  0.0,   0.0,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        0.0,  0.0,  0.0,  0.0,  0.0,  0.0,   1.1,   1.7,   2.4,   3.2,  3.8,  4.2,  4.3,  4.0,
        3.5,  2.7,  1.7,  0.6,  -0.4, -1.2,  -1.6,  -1.6,  -1.3,  -0.8, -0.1, 0.7,  1.5,  2.2,
        2.7,  2.9,  2.9,  2.6,  2.1,  1.3,   0.4,   -0.7,  -1.9,  -3.1, -4.0, -4.7, -5.1, -5.3,
        -5.3, -5.2, -5.1, -4.8, -4.4, -3.8,  -3.1,  -2.2,  -1.5,  -1.1, -1.0, -1.5, -2.3, -3.2,
        -3.9, -4.1, -3.8, -2.9, -1.6, -0.4,  0.4,   0.9,   1.1,   1.1,  1.0,  1.0,  0.9,  0.9,
        0.9,  0.9,  0.9,  0.0,  0.0,  0.0,   0.0,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        0.0,  0.0,  0.0,  0.0,  0.0,  0.0,   0.0,   0.0,   0.0,   0.0,  0.7,  1.1,  1.6,  2.3,
        3.0,  3.8,  4.4,  5.0,  5.3,  5.5,   5.4,   4.9,   4.2,   3.3,  2.6,  2.2,  2.4,  3.0,
        4.0,  5.0,  5.9,  6.6,  7.0,  7.0,   6.6,   6.0,   5.2,   4.5,  3.9,  3.5,  3.4,  3.4,
        3.5,  3.7,  3.8,  3.8,  3.6,  3.2,   2.5,   1.8,   1.0,   0.2,  -0.3, -0.5, -0.4, -0.3,
        -0.1, 0.0,  0.1,  0.2,  0.4,  0.6,   0.9,   1.2,   1.5,   1.6,  1.5,  1.4,  1.3,  1.2,
        1.1,  1.1,  1.0,  1.0,  1.0,  0.0,   0.0,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        0.0,  0.0,  0.0,  0.0,  0.0,  0.0,   0.0,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        -0.2, -0.0, 0.2,  0.3,  0.3,  -0.1,  -0.8,  -1.8,  -3.0,  -4.1, -5.1, -5.7, -6.0, -5.8,
        -5.1, -4.2, -3.2, -2.2, -1.3, -0.5,  0.3,   1.2,   2.0,   2.6,  2.9,  2.9,  2.8,  2.6,
        2.6,  2.9,  3.5,  4.5,  5.5,  6.5,   7.3,   7.9,   8.2,   8.2,  8.1,  7.9,  7.8,  7.7,
        7.9,  8.2,  8.5,  8.6,  8.4,  7.8,   7.0,   6.0,   5.1,   4.3,  3.8,  3.9,  4.3,  4.6,
        4.7,  4.7,  4.7,  4.7,  4.7,  4.7,   4.7,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        0.0,  0.0,  0.0,  0.0,  0.0,  0.0,   0.0,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        0.0,  0.0,  0.0,  0.0,  -3.4, -3.2,  -2.6,  -1.7,  -0.4,  0.9,  2.1,  3.0,  3.6,  3.9,
        4.2,  4.6,  5.1,  5.7,  6.2,  6.5,   6.7,   6.8,   6.7,   6.7,  6.6,  6.7,  6.8,  6.8,
        6.7,  6.6,  6.5,  6.5,  6.7,  7.1,   7.8,   8.8,   9.9,   10.9, 11.6, 12.1, 12.2, 12.0,
        11.4, 10.6, 9.7,  8.8,  7.9,  7.3,   6.8,   6.2,   5.5,   4.8,  3.9,  3.1,  2.5,  2.2,
        2.1,  2.0,  2.0,  2.0,  2.0,  2.0,   2.0,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        0.0,  0.0,  0.0,  0.0,  0.0,  0.0,   0.0,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        0.0,  0.0,  0.0,  0.0,  0.0,  0.0,   0.0,   0.0,   1.5,   1.6,  1.6,  1.7,  1.7,  1.6,
        1.4,  1.2,  1.2,  1.3,  1.7,  2.1,   2.6,   3.0,   3.3,   3.6,  3.7,  3.7,  3.7,  3.7,
        3.7,  3.7,  3.7,  3.8,  3.9,  3.9,   4.0,   4.0,   4.0,   4.0,  4.0,  4.1,  4.2,  4.4,
        4.8,  5.1,  5.5,  5.6,  5.5,  5.2,   4.9,   4.7,   4.7,   5.1,  5.6,  6.1,  6.4,  6.5,
        6.4,  6.4,  6.7,  7.5,  8.5,  9.3,   9.9,   10.2,  10.4,  10.5, 10.5, 10.5, 0.0,  0.0,
        0.0,  0.0,  0.0,  0.0,  0.0,  0.0,   0.0,   0.0,   0.0,   0.0,  0.0,  0.0,  0.0,  0.0,
        0.0,  0.0,  0.0,  0.0,  0.0,  0.0,   0.0,   0.0,   0.0,   0.0,  0.0,  0.0};

    // The direct sound's level difference L/R, dB (first 4 ms, 3-12 kHz)
    Array<double, 88> directIld = {
        5.21,  5.02,  4.86,  4.71,  4.58,  4.47,  4.38,  4.30,  4.24,  4.19,  4.14,  4.09,  4.04,
        3.98,  3.90,  3.82,  3.71,  3.59,  3.46,  3.31,  3.14,  2.97,  2.78,  2.59,  2.40,  2.20,
        2.02,  1.83,  1.65,  1.48,  1.32,  1.16,  1.01,  0.85,  0.70,  0.54,  0.38,  0.23,  0.07,
        -0.09, -0.24, -0.39, -0.52, -0.65, -0.78, -0.89, -1.00, -1.10, -1.19, -1.28, -1.37, -1.46,
        -1.55, -1.64, -1.73, -1.83, -1.93, -2.04, -2.16, -2.28, -2.40, -2.52, -2.64, -2.76, -2.87,
        -2.98, -3.08, -3.17, -3.26, -3.34, -3.42, -3.49, -3.56, -3.62, -3.68, -3.73, -3.77, -3.81,
        -3.83, -3.85, -3.86, -3.86, -3.85, -3.82, -3.79, -3.75, -3.70, -3.64};

    // The sustain's (100-500 ms)
    Array<double, 88> sustainIld = {
        -0.02, 0.01,  0.05,  0.08,  0.12,  0.16, 0.20,  0.26,  0.32,  0.38,  0.46,  0.54,  0.63,
        0.72,  0.81,  0.90,  0.98,  1.06,  1.13, 1.20,  1.26,  1.32,  1.37,  1.42,  1.47,  1.51,
        1.54,  1.57,  1.59,  1.61,  1.61,  1.60, 1.57,  1.53,  1.47,  1.40,  1.32,  1.23,  1.12,
        1.02,  0.91,  0.80,  0.69,  0.59,  0.49, 0.40,  0.32,  0.24,  0.17,  0.12,  0.08,  0.06,
        0.07,  0.10,  0.15,  0.23,  0.34,  0.45, 0.56,  0.66,  0.74,  0.78,  0.80,  0.78,  0.73,
        0.65,  0.55,  0.44,  0.32,  0.21,  0.10, -0.00, -0.09, -0.16, -0.20, -0.23, -0.24, -0.23,
        -0.21, -0.17, -0.12, -0.06, -0.01, 0.05, 0.09,  0.11,  0.11,  0.08};

    // Each key's own scatter, dealt once from a fixed seed: the sustain's pan
    // (dB), the split between the two groups, the strings' balance, decay
    // and shimmer, and the wobble's rates.
    Array<double, 88> panScatter;
    Array<double, 88> groupSplit;
    Array<double, 88> weight1;
    Array<double, 88> weight2;
    Array<double, 88> weight3;
    Array<double, 88> stringDecay1;
    Array<double, 88> stringDecay2;
    Array<double, 88> stringDecay3;
    Array<double, 88> shimmer;
    bool dealt = false;

    // --- State --------------------------------------------------------------------------

    Array<Voice, kVoices> voice;
    Array<Random, kVoices> noise;
    Array<Biquad, kVoices> knockBand;

    Buffer<double> busL;  // the strings
    Buffer<double> busR;
    Buffer<double> knockBusL;  // the knocks, before the body
    Buffer<double> knockBusR;
    Buffer<double> wobGlobalAt;  // global wobble + flutter (cents per unit Wobble) per frame
    Buffer<int> undampedAt;      // undamped voices sounding at each frame of the block

    // The body: two high-passes, two low-passes and four formants, a side,
    // for the knock and the harp (the strings carry it in their partials).
    Array<Biquad, 16> bodyEq;

    // The harp: a comb a pitch class, A1..G#2, with a damping low-pass.
    Array<DelayLine, kHarp> harp;
    Array<OnePole, kHarp> harpTone;
    Array<double, kHarp> harpLength;
    Array<double, kHarp> harpGain;
    double harpOpen = 0.0;  // how open the dampers are, 0..1, smoothed
    double harpOpenK = 0.0;

    // The room: early reflections from one stereo ring, and eight feedback
    // lines through a Hadamard matrix, each with its own low shelf (longer
    // in the bass) and a gentle high cut.
    Buffer<double> earlyL;
    Buffer<double> earlyR;
    int earlyMask = 0;
    int earlyWrite = 0;
    Buffer<double> lineBuf;
    int lineStride = 0;
    int lineMask = 0;
    int lineWrite = 0;
    Array<Biquad, kLines> lineShelf;
    Array<OnePole, kLines> lineCut;
    Array<int, kLines> lineLength;
    Array<double, kLines> lineGain;
    Array<int, kTaps> tapL;
    Array<int, kTaps> tapR;
    Array<double, kTaps> tapGainL;
    Array<double, kTaps> tapGainR;
    Array<Biquad, 2> roomIn;   // the room's input, a gentle high-pass
    Array<Biquad, 2> lowTilt;  // the parlor's capsule tilt
    Array<Biquad, 2> highTilt;
    double feedIn = 0.0;  // the lines' input gain
    double wetGain = 0.0;
    double trim = 1.0;  // the parlor's level against the saloon's
    double wetNow = 0.0;
    double widthMode = 1.0;  // the parlor narrows the pair
    double sideNow = 1.0;
    double tiltOn = 0.0;  // the parlor's tilt, 0..1
    double tiltNow = 0.0;
    double smoothK = 0.0;  // a one-pole step for 20 ms

    // The global wobble: a slow drift and a flutter.
    double gwob = 0.0;
    double flutter = 0.0;

    double restL = 0.0;
    double restR = 0.0;
    double restFade = 0.99;
    double peak = 0.0;
    double roomEnergy = 0.0;
    int bodyQuiet = 1 << 20;
    int roomQuiet = 1 << 20;
    int harpQuiet = 1 << 20;  // frames the harp has been silent
    int phasors = 0;          // across the voices, at the last block
    int spaceNow = 0;
    bool unplayed = true;

    // --- Patches ------------------------------------------------------------------------

    void factoryPatches(Patches& p) {
        p.add("Saloon Upright");
        p.add("Small Parlor").set(space, "parlor");
        p.add("Barroom Ragtime").set(honkyTonk, 155).set(hammer, 78).set(tone, 2.5).set(knock, 130);
        p.add("Dusty Waltz")
            .set(wobble, 42)
            .set(tone, -2)
            .set(hammer, 30)
            .set(spaceDecay, 140)
            .set(sympathetic, 55);
        p.add("Ghostly Attic")
            .set(wobble, 70)
            .set(honkyTonk, 145)
            .set(age, 100)
            .set(spaceMix, 135)
            .set(spaceDecay, 175)
            .set(tone, -3);
        p.add("Mellow Felt")
            .set(hammer, 15)
            .set(tone, -3.5)
            .set(knock, 50)
            .set(honkyTonk, 55)
            .set(space, "parlor");
        p.add("Tack Piano")
            .set(hammer, 100)
            .set(tone, 4.5)
            .set(knock, 165)
            .set(honkyTonk, 140)
            .set(damper, 25);
        p.add("Tuned Parlor").set(age, 10).set(honkyTonk, 18).set(space, "parlor").set(hammer, 45);
        p.add("Dry Studio Upright")
            .set(space, "dry")
            .set(age, 40)
            .set(honkyTonk, 60)
            .set(width, 100);
        p.add("Mono Honky-Tonk")
            .set(space, "parlor")
            .set(width, 0)
            .set(honkyTonk, 135)
            .set(hammer, 70);
    }

    // --- Curves -------------------------------------------------------------------------

    // Straight from (m0, y0) to (m1, y1), held outside.
    double ramp(double m, double m0, double y0, double m1, double y1) const {
        if (m <= m0) return y0;
        if (m >= m1) return y1;
        return y0 + (y1 - y0) * (m - m0) / (m1 - m0);
    }

    // The body's response at f, dB (the 1/6-octave grid from 25 Hz).
    double bodyDb(double f) const {
        const double g = 6.0 * log2(max(f, 25.0) / 25.0);
        const int j = min(floorToInt(g), 54);
        const double t = min(g - j, 1.0);
        return body[j] + (body[j + 1] - body[j]) * t;
    }

    // A freshly tuned upright's mild stretch, cents (Age 0).
    double modernCents(double m) const {
        if (m <= 33.0) return ramp(m, 21.0, -14.0, 33.0, -6.0);
        if (m <= 57.0) return ramp(m, 33.0, -6.0, 57.0, -0.8);
        if (m <= 69.0) return ramp(m, 57.0, -0.8, 69.0, 0.0);
        if (m <= 93.0) return ramp(m, 69.0, 0.0, 93.0, 5.0);
        return ramp(m, 93.0, 5.0, 108.0, 14.0);
    }

    // Where the hammer strikes, as a fraction of the speaking length.
    double strikeAt(double m) const {
        if (m <= 45.0) return ramp(m, 21.0, 1.0 / 8.0, 45.0, 1.0 / 8.3);
        if (m <= 60.0) return ramp(m, 45.0, 1.0 / 8.3, 60.0, 1.0 / 8.8);
        if (m <= 84.0) return ramp(m, 60.0, 1.0 / 8.8, 84.0, 1.0 / 10.0);
        return ramp(m, 84.0, 1.0 / 10.0, 108.0, 1.0 / 12.0);
    }

    // The single-slope decay of partial n (at f) on key index i, dB/s: the
    // measured partials up to the eighth, then rising with frequency from
    // the eighth's (at f8).
    double singleRate(int i, int n, double f, double f8) const {
        if (n <= 8) return partialRate[(n - 1) * kKeys + i];
        const double at = lossA[i] + lossB[i] * pow(f / 1000.0, 1.4);
        const double at8 = lossA[i] + lossB[i] * pow(max(f8, 1.0) / 1000.0, 1.4);
        return partialRate[7 * kKeys + i] * max(at, 1.0) / max(at8, 1.0);
    }

    // The prompt decay against the single slope, and the aftersound's
    // share (dB), by register (partials past the fundamental, and the bass
    // fundamentals).
    double promptRatio(double m) const {
        if (m <= 60.0) return ramp(m, 40.0, 3.0, 60.0, 1.8);
        if (m <= 84.0) return ramp(m, 60.0, 1.8, 84.0, 1.35);
        return ramp(m, 84.0, 1.35, 108.0, 1.3);
    }
    double afterShare(double m) const {
        if (m <= 64.0) return ramp(m, 50.0, -7.0, 64.0, -4.5);
        if (m <= 77.0) return ramp(m, 64.0, -4.5, 77.0, -12.0);
        if (m <= 90.0) return ramp(m, 77.0, -12.0, 90.0, -8.0);
        return ramp(m, 90.0, -8.0, 108.0, -10.0);
    }

    // The knock's band centre by key, Hz.
    double knockHz(double m) const {
        if (m <= 57.0) return ramp(m, 21.0, 300.0, 57.0, 380.0);
        if (m <= 69.0) return ramp(m, 57.0, 380.0, 69.0, 445.0);
        if (m <= 81.0) return ramp(m, 69.0, 445.0, 81.0, 650.0);
        if (m <= 93.0) return ramp(m, 81.0, 650.0, 93.0, 1030.0);
        return ramp(m, 93.0, 1030.0, 105.0, 2500.0);
    }

    // The damper's rate, dB/s, for Damper d (0..1) on key m.
    double damperRate(double d, double m) const {
        double r = 0.0;
        if (d <= 0.5)
            r = exp(log(150.0) + (log(67.0) - log(150.0)) * d / 0.5);
        else
            r = exp(log(67.0) + (log(35.0) - log(67.0)) * (d - 0.5) / 0.5);
        return r * (m <= 60.0 ? ramp(m, 21.0, 0.75, 60.0, 1.0) : ramp(m, 60.0, 1.0, 90.0, 1.15));
    }

    // --- Hooks --------------------------------------------------------------------------

    void prepare() {
        const double fs = sampleRate();
        const int frames = maxBlockSize();
        busL.resize(frames);
        busR.resize(frames);
        knockBusL.resize(frames);
        knockBusR.resize(frames);
        wobGlobalAt.resize(frames);
        undampedAt.resize(frames);
        restL = 0.0;
        restR = 0.0;
        restFade = exp(-1.0 / (0.003 * fs));
        smoothK = 1.0 - exp(-1.0 / (0.02 * fs));
        harpOpenK = 1.0 - exp(-1.0 / (0.05 * fs));
        peak = 0.0;
        roomEnergy = 0.0;
        phasors = 0;
        gwob = 0.0;
        flutter = 0.0;
        unplayed = true;
        for (Voice& s : voice) {
            s.active = false;
            s.na = 0;
            s.nb = 0;
        }
        if (!dealt) {
            Random dice;
            dice.seed(1888);
            for (int k = 0; k < kKeys; ++k) {
                panScatter[k] = clamp(1.0 * dice.gaussian(), -2.0, 2.0);
                groupSplit[k] = 1.0 + 1.2 * dice.next();
                weight1[k] = 0.6 + 0.4 * dice.next();
                weight2[k] = 0.6 + 0.4 * dice.next();
                weight3[k] = 0.6 + 0.4 * dice.next();
                stringDecay1[k] = 1.0 + 0.25 * dice.bipolar();
                stringDecay2[k] = 1.0 + 0.25 * dice.bipolar();
                stringDecay3[k] = 1.0 + 0.25 * dice.bipolar();
                shimmer[k] = 0.3 + 0.7 * dice.next();
            }
            dealt = true;
        }
        // The body (RBJ biquads), as fitted to the measured cabinet.
        for (int c = 0; c < 2; ++c) {
            const int o = c * 8;
            bodyEq[o + 0].highpass(147.7, 1.35);
            bodyEq[o + 1].highpass(147.7, 1.35);
            bodyEq[o + 2].lowpass(min(2625.0, 0.45 * fs), 0.847);
            bodyEq[o + 3].lowpass(min(2625.0, 0.45 * fs), 0.847);
            bodyEq[o + 4].peak(101.0, 2.38, 7.8);
            bodyEq[o + 5].peak(300.2, 3.58, 4.6);
            bodyEq[o + 6].peak(639.0, 4.2, 4.0);
            bodyEq[o + 7].peak(1128.0, 2.2, 8.4);
        }
        for (Biquad& b : bodyEq) b.clear();
        // The harp: A1..G#2 at the measured tuning, about 1.8 s in the bass.
        for (int j = 0; j < kHarp; ++j) {
            const int k = 33 + j - kLowKey;
            const double hz = mtof(33.0 + j) * exp2((stretchCents[k] + driftCents[k]) / 1200.0);
            harpLength[j] = fs / hz;
            harpGain[j] = pow(10.0, -3.0 * harpLength[j] / (1.8 * fs));
            harp[j].prepare(ceilToInt(harpLength[j]) + 4);
            harp[j].clear();
            harpTone[j].setCutoff(min(3200.0, 0.4 * fs));
            harpTone[j].clear();
        }
        harpOpen = 0.0;
        // The room's delays, sized for the saloon (the parlor reads shorter).
        const int needEarly = ceilToInt(0.05 * fs) + 4;
        int eSize = 64;
        while (eSize < needEarly) eSize *= 2;
        earlyL.resize(eSize);
        earlyR.resize(eSize);
        for (int i = 0; i < eSize; ++i) {
            earlyL[i] = 0.0;
            earlyR[i] = 0.0;
        }
        earlyMask = eSize - 1;
        earlyWrite = 0;
        const int needLine = ceilToInt(0.05 * fs) + 4;
        int lSize = 64;
        while (lSize < needLine) lSize *= 2;
        lineStride = lSize;
        lineMask = lSize - 1;
        lineWrite = 0;
        lineBuf.resize(kLines * lineStride);
        for (int i = 0; i < kLines * lineStride; ++i) lineBuf[i] = 0.0;
        for (int j = 0; j < kLines; ++j) {
            lineShelf[j].clear();
            lineCut[j].clear();
        }
        for (int c = 0; c < 2; ++c) {
            roomIn[c].highpass(90.0, 0.6);
            roomIn[c].clear();
            lowTilt[c].clear();
            highTilt[c].clear();
        }
        for (Biquad& b : knockBand) b.clear();
        bodyQuiet = 1 << 20;
        roomQuiet = 1 << 20;
        harpQuiet = 1 << 20;
        spaceNow = space.index();
        setRoom();
        wetNow = wetGain;
        sideNow = widthMode;
        tiltNow = tiltOn;
    }

    void update() {
        setRoom();
        // After the last key is up: the slowest damper to -100 dB (or the
        // undamped treble's own decay), then the room's tail.
        const double slowest = max(100.0 / damperRate(damper, 21.0), 4.5);
        double tail = slowest + 0.5;
        if (space.index() != 2) tail += 3.0 * spaceDecay;
        setTail(ceilToInt(tail * sampleRate()));
    }

    // The room's settings for the space chosen: its reflections, its decay
    // and its level.
    void setRoom() {
        const double fs = sampleRate();
        const int mode = space.index();
        const bool parlor = mode == 1;
        spaceNow = mode;
        const double scale = parlor ? 0.6 : 1.0;
        // Early reflections, ms and dB against the direct sound: the pair is
        // coincident, so each arrives at both capsules at once, louder in
        // the one facing it.
        const Array<double, kTaps> erMs = {2.8,  5.3,  6.6,  7.6,  10.9, 13.4,
                                           16.5, 20.3, 24.6, 28.2, 34.6, 43.8};
        const Array<double, kTaps> erDb = {-4.2,  -6.6, -4.4, -8.2,  -8.7,  -8.0,
                                           -10.7, -9.7, -9.7, -14.7, -13.2, -12.2};
        const Array<double, kTaps> erPan = {0.6,  -3.5, 2.2,  3.5, -2.5, 3.0,
                                            -3.5, 2.0,  -3.0, 3.2, -2.0, 1.5};
        for (int j = 0; j < kTaps; ++j) {
            tapL[j] = max(1, roundToInt(erMs[j] * scale * 0.001 * fs));
            tapR[j] = tapL[j];
            const double g = dbToGain(erDb[j]) * (j % 2 == 0 ? 1.0 : -1.0);
            tapGainL[j] = g * dbToGain(0.5 * erPan[j]);
            tapGainR[j] = g * dbToGain(-0.5 * erPan[j]);
        }
        // The lines' decay: T60 1.0 s at 125 Hz, 0.65 s at 250 Hz, 0.38 s
        // through the middle, a little less at 8 kHz (the parlor's 0.6 times as
        // long), scaled by Space Decay.
        const double dscale = spaceDecay * (parlor ? 0.6 : 1.0);
        const double tLow = 1.3 * dscale;
        const double tMid = 0.38 * dscale;
        const Array<double, kLines> ms = {19.3, 23.1, 26.9, 29.7, 33.1, 37.3, 41.9, 46.7};
        for (int j = 0; j < kLines; ++j) {
            lineLength[j] = max(2, roundToInt(ms[j] * scale * 0.001 * fs));
            const double d = lineLength[j] / fs;
            const double midDb = -60.0 * d / tMid;
            const double lowDb = -60.0 * d / tLow;
            lineGain[j] = dbToGain(midDb);
            lineShelf[j].lowShelf(240.0, 0.6, lowDb - midDb);
            lineCut[j].setCutoff(min(10000.0, 0.4 * fs));
        }
        feedIn = 0.42;
        // The level: the measured direct-to-reverberant balance; the parlor
        // 4 dB drier. None in Dry.
        wetGain = mode == 2 ? 0.0 : (parlor ? 0.5 : 1.0);
        widthMode = parlor ? 0.25 : 1.0;
        // (the closer parlor, with less room around it, as loud as the saloon)
        trim = parlor ? 1.4 : 1.0;
        tiltOn = parlor ? 1.0 : 0.0;
        for (int c = 0; c < 2; ++c) {
            lowTilt[c].lowShelf(70.0, 0.7, 3.5);
            highTilt[c].highShelf(min(8000.0, 0.4 * fs), 0.7, 2.2);
        }
    }

    // --- Notes --------------------------------------------------------------------------

    void startVoice(int v) {
        Voice& s = voice[v];
        const double fs = sampleRate();
        const int key = voiceKey(v);
        const double m = key;
        const int idx = clamp(key - kLowKey, 0, kKeys - 1);
        // Struck again while it still sounds: the old vibration is damped
        // away quickly under the new strike.
        for (int u = 0; u < voiceCount(); ++u)
            if (u != v && voice[u].active && voice[u].key == key) voice[u].choked = true;
        s.active = true;
        s.released = false;
        s.choked = false;
        s.key = key;
        s.idx = idx;
        s.tick = 0;
        s.n = 0;
        s.damp = 1.0;
        s.mulD = 1.0;
        s.eps = 0.0;
        s.lastL = 0.0;
        s.lastR = 0.0;
        s.na = 0;
        s.nb = 0;
        const double vel = clamp(voiceVelocity(v) * 127.0, 1.0, 127.0);
        const double vRel = vel / kRefVelocity;
        const double ageNow = age;
        const double ht = honkyTonk;
        const double hard = hammer;

        // The pitch: the measured contour and drift at Age 100%, a fresh
        // tuning's mild stretch at 0%, and the bend now.
        const double cents =
            ageNow * (stretchCents[idx] + driftCents[idx]) + (1.0 - ageNow) * modernCents(m);
        s.bend0 = voiceHz(v, 0) / mtof(m);
        const double f1 = mtof(m) * exp2(cents / 1200.0) * s.bend0;
        const double bInh = inharm[idx] * 1.0e-4 * (0.8 + 0.2 * ageNow);
        const double ninth = 1.0 / sqrt(1.0 + bInh);

        // The spectrum: excitation slope, strike comb, body and the lowest
        // partials' own levels, then velocity, Hammer and Tone tilts.
        const double tilt = 4.0 * log2(vRel) + (hard - 0.5) * 6.0;
        const double x0 = strikeAt(m);
        const double nyq = min(0.45 * fs, 16000.0);
        Array<double, kMaxPartial> lv;  // dB, with the tilts
        Array<double, kMaxPartial> fq;  // Hz
        int count = 0;
        double energyRef = 0.0;
        double top = -400.0;
        for (int n = 1; n <= kMaxPartial; ++n) {
            const double nn = n;
            const double f = nn * f1 * sqrt(1.0 + bInh * nn * nn) * ninth;
            if (f >= nyq) break;
            const double sn = sin(pi * nn * x0);
            const double toneShape = 0.75 * tanh(0.9 * log2(f / 1000.0)) + 0.25;
            double ref = slope[idx] * log2(nn) + 10.0 * log10(sn * sn + 0.06) + bodyDb(f);
            if (n <= 10) ref += lowPartials[(n - 1) * kKeys + idx];
            ref += kToneBias * toneShape;
            energyRef += dbToGain(2.0 * ref);
            const double l = ref + tilt * log2(nn) + tone * toneShape;
            lv[n - 1] = l;
            fq[n - 1] = f;
            top = max(top, l);
            count = n;
        }
        // Every key equally loud at the measured strike (its energy at 1),
        // a little less at the ends.
        const double norm = -10.0 * log10(max(energyRef, 1e-30));
        const double keyDb = m <= 40.0   ? ramp(m, 21.0, -3.0, 40.0, -1.0)
                             : m <= 84.0 ? ramp(m, 40.0, -1.0, 60.0, 0.0)
                                         : ramp(m, 84.0, 0.0, 108.0, -2.0);
        // Quiet partials are left out; more of them when many voices sound.
        const double over = clamp((phasors - 0.7 * kBudget) / (0.5 * kBudget), 0.0, 1.0);
        const double floorDb = top - 72.0 + 24.0 * over;

        // The unison strings: their offsets (cents, centred on their
        // balance so the note keeps its pitch), balance and decay.
        const int strings = key <= 23 ? 1 : (key <= 47 ? 2 : 3);
        Array<double, 3> off = {string1[idx] * ht, string2[idx] * ht, string3[idx] * ht};
        Array<double, 3> wt = {weight1[idx], weight2[idx], weight3[idx]};
        Array<double, 3> sd = {stringDecay1[idx], stringDecay2[idx], stringDecay3[idx]};
        double wsum = 0.0;
        double centre = 0.0;
        for (int j = 0; j < strings; ++j) {
            wsum += wt[j];
            centre += wt[j] * off[j];
        }
        centre /= wsum;
        for (int j = 0; j < strings; ++j) off[j] -= centre;
        const bool merged = strings == 1 || ht < 1e-4;
        const double dt = 1.0 / fs;
        Random& dice = noise[v];
        dice.seed(7919 + key * 131);
        for (int n = 1; n <= count; ++n) {
            const double l = lv[n - 1];
            const double phase = twoPi * dice.next();
            if (l < floorDb) continue;
            const double a = dbToGain(l + norm);
            const double f = fq[n - 1];
            const double single = singleRate(idx, n, f, fq[7]);
            if (n > 12) {
                addPhasor(s, n, a, f, single, phase, dt);
                continue;
            }
            // Two stages: a prompt share at the partial's own frequency, and
            // the aftersound, which the strings share (beating) up to the
            // sixth partial and one slightly detuned phasor carries above.
            // The fundamental's (from C2) are its own measured ones.
            double rAfter = 0.8 * single;
            double rPrompt = promptRatio(m) * single;
            double share = dbToGain(afterShare(m));
            if (n == 1 && key >= 36) {
                rAfter = h1After[idx];
                rPrompt = h1Prompt[idx];
                share = dbToGain(h1Level[idx] + 2.5);
            }
            rPrompt = max(rPrompt, 1.3 * rAfter);
            addPhasor(s, n, a * (1.0 - share), f, rPrompt, phase, dt);
            if (n <= 6 && !merged) {
                for (int j = 0; j < strings; ++j)
                    addPhasor(s, n + j + 1, a * share * wt[j] / wsum, f * exp2(off[j] / 1200.0),
                              rAfter * sd[j], phase, dt);
            } else if (n <= 6) {
                addPhasor(s, n + 1, a * share, f, rAfter, phase, dt);
            } else {
                const double sh = (n % 2 == 0 ? 1.0 : -1.0) * shimmer[idx] * ht;
                addPhasor(s, n + 1, a * share, f * exp2(sh / 1200.0), rAfter, phase, dt);
            }
        }
        // The jangle (A#5..A#6): a buzzing contact locks partials 3..6 to
        // exact multiples of one string's fundamental, 10 dB under them and
        // slower to decay.
        if (key >= 82 && key <= 94 && ageNow > 0.0) {
            const double fString = f1 * exp2(off[0] / 1200.0);
            for (int h = 3; h <= 6 && h <= count; ++h) {
                const double l = lv[h - 1] - 10.0;
                const double f = h * fString;
                if (l < floorDb || f >= nyq) continue;
                const double rate = 0.8 * singleRate(idx, h, f, fq[7]) / 1.5;
                addPhasor(s, h, dbToGain(l + norm) * ageNow, f, rate, twoPi * dice.next(), dt);
            }
        }

        // The hammer's contact: a raised-cosine rise, 4 ms in the bass to
        // 0.8 ms in the treble, shorter for harder strikes and felts.
        const double contactMs = exp(ramp(m, 21.0, log(4.0), 108.0, log(0.8))) *
                                 pow(1.0 / vRel, 0.3) * (1.3 - 0.6 * hard);
        s.contactN = max(1, roundToInt(contactMs * 0.001 * fs));

        // The level: the measured strike's, then (v / 100)^1.6.
        s.expr = voiceVolume(v);
        s.gain = kOut * dbToGain(keyDb) * pow(vRel, 1.6);

        // The pan: the direct sound's (the hammer's place before the pair),
        // falling in about 15 ms toward the sustain's, which the two groups
        // scatter around.
        s.ildDirect = directIld[idx];
        const double center = sustainIld[idx] + panScatter[idx];
        // (the first group carries the fundamental's prompt: which side it
        // leans to alternates by key, so the keys centre on the measured)
        const double split = (key % 2 == 0 ? 1.0 : -1.0) * groupSplit[idx];
        s.ildA = center + split;
        s.ildB = center - split;
        s.ildMix = 1.0;
        s.ildFall = exp(-kTick / (0.015 * fs));
        const double gl = dbToGain(0.5 * s.ildDirect);
        const double gr = 1.0 / gl;
        s.gal = gl;
        s.gar = gr;
        s.gbl = gl;
        s.gbr = gr;
        s.dgal = 0.0;
        s.dgar = 0.0;
        s.dgbl = 0.0;
        s.dgbr = 0.0;
        {
            const double deg = m <= 60.0   ? ramp(m, 28.0, 45.0, 60.0, 70.0)
                               : m <= 86.0 ? ramp(m, 60.0, 70.0, 86.0, 40.0)
                                           : ramp(m, 86.0, 40.0, 104.0, 70.0);
            const double rot = (panScatter[idx] >= 0.0 ? 1.0 : -1.0) * deg * pi / 180.0;
            s.rotC = cos(rot);
            s.rotS = sin(rot);
        }
        s.knockL = gl;
        s.knockR = gr;

        // The knock: noise through a band at the key's centre, rising in
        // 1..5 ms and falling at about 300 dB/s (the room adds the rest), and
        // a low thump; falls faster than the string at soft velocities
        // ((v / 100)^2.2 vs (v / 100)^1.6) and softens its band so quiet
        // playing stays clean, while matching the measured strike at v = 100.
        const double knockDb = m <= 69.0   ? ramp(m, 21.0, -10.0, 69.0, 3.0)
                               : m <= 84.0 ? ramp(m, 69.0, 3.0, 76.0, -7.0)
                                           : ramp(m, 84.0, -6.0, 104.0, 4.0);
        const double knockVel = pow(vRel, 2.2);
        s.knockAmp = knock * kKnockScale * dbToGain(knockDb + (hard - 0.5) * 9.0) * knockVel * 0.25;
        s.knockMul = exp(-300.0 * kLn10Over20 * dt);
        s.knockRise = 0.0;
        s.knockRiseK = 1.0 - exp(-1.0 / (ramp(m, 40.0, 0.005, 96.0, 0.001) * fs));
        dice.seed(1009 + key * 131 + roundToInt(vel));
        const double kHz =
            min(knockHz(m) * (0.85 + 0.3 * hard) * clamp(0.65 + 0.35 * vRel, 0.5, 1.1), 0.4 * fs);
        knockBand[v].bandpass(kHz, 0.55);
        knockBand[v].clear();
        const double thumpHz = 118.0;
        const double thumpR = exp(-dt / 0.035);
        s.thumpRe = 0.0;
        s.thumpIm = 0.0;
        s.thumpC = thumpR * cos(twoPi * thumpHz * dt);
        s.thumpS = thumpR * sin(twoPi * thumpHz * dt);
        // (the thump's start, a quarter of the knock, is set as it rises)
        s.thumpRe = knock * kKnockScale * dbToGain(knockDb - 18.0) * knockVel * 0.25 *
                    (m <= 72.0 ? 1.0 : ramp(m, 72.0, 1.0, 96.0, 0.3));

        // The wobble's own rates (0.18..0.45 Hz) and phases.
        const double tickHz = fs / kTick;
        s.wob1 = twoPi * dice.next();
        s.wob2 = twoPi * dice.next();
        s.wobStep1 = twoPi * (0.18 + 0.12 * dice.next()) / tickHz;
        s.wobStep2 = twoPi * (0.31 + 0.14 * dice.next()) / tickHz;
        s.level = 1.0;
        const double cullOver = clamp((phasors - kBudget) / (0.25 * kBudget), 0.0, 1.0);
        s.cullThr = dbToGain(-100.0 + 30.0 * cullOver);
        phasors += s.na + s.nb;
    }

    // A phasor for a partial: amplitude a, frequency f, decay rate (dB/s),
    // starting phase; in group A or B by g's parity.
    void addPhasor(Voice& s, int g, double a, double f, double rate, double phase, double dt) {
        const bool toA = (g % 2 == 1 && s.na < kHalf) || s.nb >= kHalf;
        if (toA && s.na >= kHalf) return;
        const double th = twoPi * f * dt;
        const double r = exp(-rate * kLn10Over20 * dt);
        Ph p;
        p.re = a * cos(phase);
        p.im = a * sin(phase);
        p.cb = r * cos(th);
        p.sb = r * sin(th);
        p.c = p.cb;
        p.s = p.sb;
        p.th = th;
        if (toA) {
            s.pa[s.na] = p;
            s.na += 1;
        } else {
            s.pb[s.nb] = p;
            s.nb += 1;
        }
    }

    void releaseVoice(int v) {
        Voice& s = voice[v];
        if (!s.active) return;
        s.released = true;
    }

    // Stolen: it stops now, and what it was adding fades out in 3 ms.
    void stopVoice(int v) {
        Voice& s = voice[v];
        if (s.active) {
            restL += s.lastL;
            restR += s.lastR;
            phasors -= s.na + s.nb;
        }
        s.active = false;
        s.na = 0;
        s.nb = 0;
        s.level = 0.0;
    }

    // --- Audio --------------------------------------------------------------------------

    void process(Block& io) {
        const int frames = io.frames;
        if (unplayed && frames > 0) {
            unplayed = false;
            wetNow = wetGain * spaceMix.at(0);
            sideNow = widthMode * width.at(0);
            tiltNow = tiltOn;
        }
        const double fs = sampleRate();
        const double gstep = twoPi * 0.11 / fs;
        const double fstep = twoPi * 4.7 / fs;
        for (int i = 0; i < frames; ++i) {
            busL[i] = 0.0;
            busR[i] = 0.0;
            knockBusL[i] = 0.0;
            knockBusR[i] = 0.0;
            undampedAt[i] = 0;
            gwob += gstep;
            flutter += fstep;
            if (gwob > twoPi) gwob -= twoPi;
            if (flutter > twoPi) flutter -= twoPi;
            wobGlobalAt[i] = 1.6 * sin(gwob) + 0.6 * sin(flutter);
        }
        for (int v = 0; v < voiceCount(); ++v) {
            Voice& s = voice[v];
            if (!s.active) continue;
            if (!voicePlaying(v)) {
                phasors -= s.na + s.nb;
                s.na = 0;
                s.nb = 0;
                s.active = false;
                continue;
            }
            play(v, frames);
            if (!s.active) {
                voiceFinished(v);
                continue;
            }
        }
        mixDown(io, frames);
        show();
    }

    // One voice's block, added to the buses.
    void play(int v, int frames) {
        Voice& s = voice[v];
        Biquad& kb = knockBand[v];
        Random& dice = noise[v];
        const bool isUndamped = !s.released || s.key > kTopDamper;
        for (int i = 0; i < frames; ++i) {
            if (s.tick == 0 && !control(v, i)) {
                phasors -= s.na + s.nb;
                s.na = 0;
                s.nb = 0;
                s.active = false;
                s.level = 0.0;
                return;
            }
            if (isUndamped) undampedAt[i] += 1;
            s.tick = s.tick + 1 == kTick ? 0 : s.tick + 1;
            double sa = 0.0;
            double sb = 0.0;
            double sq = 0.0;
            int k = 0;
            const int na = s.na;
            for (Ph& p : s.pa) {
                if (k == na) break;
                ++k;
                const double re = p.re * p.c - p.im * p.s;
                p.im = p.re * p.s + p.im * p.c;
                p.re = re;
                sa += p.im;
            }
            k = 0;
            const int nb = s.nb;
            for (Ph& p : s.pb) {
                if (k == nb) break;
                ++k;
                const double re = p.re * p.c - p.im * p.s;
                p.im = p.re * p.s + p.im * p.c;
                p.re = re;
                sb += p.im;
                sq += p.re;
            }
            ++s.n;
            double w = 1.0;
            if (s.n < s.contactN) w = 0.5 - 0.5 * cos(pi * s.n / s.contactN);
            s.damp *= s.mulD;
            const double g = s.gain * s.expr * s.damp * w;
            s.gal += s.dgal;
            s.gar += s.dgar;
            s.gbl += s.dgbl;
            s.gbr += s.dgbr;
            const double l = g * (s.gal * sa + s.gbl * sb);
            const double r = g * (s.gar * sa + s.gbr * (s.rotC * sb + s.rotS * sq));
            busL[i] += l;
            busR[i] += r;
            double kn = 0.0;
            if (s.knockAmp != 0.0) {
                s.knockRise += (1.0 - s.knockRise) * s.knockRiseK;
                s.knockAmp *= s.knockMul;
                kn = s.knockAmp * s.knockRise * kb.process(dice.bipolar() * 1.7320508075688772);
                const double re = s.thumpRe * s.thumpC - s.thumpIm * s.thumpS;
                s.thumpIm = s.thumpRe * s.thumpS + s.thumpIm * s.thumpC;
                s.thumpRe = re;
                kn += s.thumpIm * s.knockRise;
                kn *= s.expr;
                knockBusL[i] += kn * s.knockL;
                knockBusR[i] += kn * s.knockR;
            }
            s.lastL = l + kn * s.knockL;
            s.lastR = r + kn * s.knockR;
        }
    }

    // Every kTick frames of a voice: the pitch's wander and bend, the
    // damper, the pan's next steps, and the partials too quiet to keep.
    // False once it has died away.
    bool control(int v, int i) {
        Voice& s = voice[v];
        const double fs = sampleRate();
        const double m = s.key;
        // The pitch now against the strike's: bend and wobble.
        double cents = 0.0;
        if (wobble > 0.0) {
            s.wob1 += s.wobStep1;
            s.wob2 += s.wobStep2;
            if (s.wob1 > twoPi) s.wob1 -= twoPi;
            if (s.wob2 > twoPi) s.wob2 -= twoPi;
            cents = wobble * (5.0 * sin(s.wob1) + 2.5 * sin(s.wob2) + wobGlobalAt[i]);
        }
        const double bend = voiceHz(v, i) / mtof(m) / s.bend0;
        const double eps = bend * exp2(cents / 1200.0) - 1.0;
        if (abs(eps - s.eps) > 1e-9) {
            s.eps = eps;
            retune(s.pa, s.na, eps);
            retune(s.pb, s.nb, eps);
        }
        // The damper: falling at its rate once the key is up (none above
        // F#6); a key struck again dies away in about half a second.
        double damping = 0.0;
        if (s.released && s.key <= kTopDamper) damping = damperRate(damper, m);
        if (s.choked) damping = max(damping, 250.0);
        // The parlor's shorter bass tails: below D2, fading out after 5 s.
        if (spaceNow == 1 && s.key < 38 && s.n > 5.0 * fs) damping = max(damping, 12.0);
        s.mulD = exp(-damping * kLn10Over20 / fs);
        s.expr = voiceVolume(v);
        // The pan's next steps.
        s.ildMix *= s.ildFall;
        const double ia = s.ildA + (s.ildDirect - s.ildA) * s.ildMix;
        const double ib = s.ildB + (s.ildDirect - s.ildB) * s.ildMix;
        const double al = dbToGain(0.5 * ia);
        const double bl = dbToGain(0.5 * ib);
        const double inv = 1.0 / kTick;
        s.dgal = (al - s.gal) * inv;
        s.dgar = (1.0 / al - s.gar) * inv;
        s.dgbl = (bl - s.gbl) * inv;
        s.dgbr = (1.0 / bl - s.gbr) * inv;
        // Quiet partials go: below the voice's cull threshold at the output.
        const double scale = s.gain * s.expr * s.damp;
        const double thr = s.cullThr / max(scale, 1e-30);
        const double thr2 = thr * thr;
        double energy = 0.0;
        energy += cull(s.pa, s.na, thr2);
        energy += cull(s.pb, s.nb, thr2);
        const int keepA = cullCount(s.pa, s.na, thr2);
        const int keepB = cullCount(s.pb, s.nb, thr2);
        phasors += (keepA + keepB) - (s.na + s.nb);
        s.na = keepA;
        s.nb = keepB;
        if (abs(s.knockAmp) < 1e-9 && s.knockRise > 0.5) {
            s.knockAmp = 0.0;
            s.thumpRe = 0.0;
            s.thumpIm = 0.0;
        }
        const double out = sqrt(energy) * scale;
        s.level = clamp((gainToDb(out) + 60.0) / 50.0, 0.0, 1.0);
        if (s.n > s.contactN && s.na + s.nb == 0 && s.knockAmp == 0.0) return false;
        if (s.n > s.contactN && out < 1e-5 && s.knockAmp == 0.0) return false;
        return true;
    }

    // The steps of the first `count` phasors for a pitch change eps: a small
    // change by series (wobble), a large one exactly (a bend).
    void retune(Array<Ph, kHalf>& ps, int count, double eps) {
        int k = 0;
        const bool exact = abs(eps) > 0.004;
        for (Ph& p : ps) {
            if (k == count) break;
            ++k;
            const double d = p.th * eps;
            double cd = 0.0;
            double sd = 0.0;
            if (exact) {
                cd = cos(d);
                sd = sin(d);
            } else {
                const double d2 = d * d;
                cd = 1.0 - 0.5 * d2 + d2 * d2 / 24.0;
                sd = d * (1.0 - d2 / 6.0 + d2 * d2 / 120.0);
            }
            p.c = p.cb * cd - p.sb * sd;
            p.s = p.sb * cd + p.cb * sd;
        }
    }

    // The energy of the phasors that stay.
    double cull(Array<Ph, kHalf>& ps, int count, double thr2) {
        double e = 0.0;
        int k = 0;
        for (Ph& p : ps) {
            if (k == count) break;
            ++k;
            const double a2 = p.re * p.re + p.im * p.im;
            if (a2 >= thr2) e += a2;
        }
        return e;
    }

    // Drops those below the threshold (the last takes each one's place):
    // how many stay.
    int cullCount(Array<Ph, kHalf>& ps, int count, double thr2) {
        int n = count;
        int j = 0;
        while (j < n) {
            const double a2 = ps[j].re * ps[j].re + ps[j].im * ps[j].im;
            if (a2 < thr2) {
                ps[j] = ps[n - 1];
                --n;
            } else {
                ++j;
            }
        }
        return n;
    }

    // The buses: the knock and the harp through the body, the room, the
    // width, the parlor's tilt and the volume.
    void mixDown(Block& io, int frames) {
        const double fs = sampleRate();
        const double dt = 1.0 / fs;
        const double feed = 0.004 * sympathetic;
        const bool roomOn = spaceNow != 2;
        const int harpHold = roundToInt(0.05 * fs);
        for (int i = 0; i < frames; ++i) {
            // The harp opens while two or more strings ring undamped.
            const double openTarget = undampedAt[i] >= 2 ? 1.0 : 0.0;
            restL *= restFade;
            restR *= restFade;
            if (abs(restL) + abs(restR) < 1e-12) {
                restL = 0.0;
                restR = 0.0;
            }
            double l = busL[i] + restL;
            double r = busR[i] + restR;
            // The harp: fed by the strings while it is open.
            harpOpen += (openTarget - harpOpen) * harpOpenK;
            const double drive = 0.5 * (l + r) * feed * harpOpen;
            double hl = 0.0;
            double hr = 0.0;
            if (drive != 0.0) harpQuiet = 0;
            if (harpQuiet < harpHold) {
                double sum = 0.0;
                for (int j = 0; j < kHarp; ++j) {
                    const double y = harp[j].read(harpLength[j]);
                    const double fb = harpTone[j].lowpass(y) * harpGain[j];
                    harp[j].push(drive + fb);
                    if (j % 2 == 0)
                        hl += y;
                    else
                        hr += y;
                    sum += abs(y);
                }
                if (sum > 1e-9 || drive != 0.0)
                    harpQuiet = 0;
                else
                    ++harpQuiet;
                if (harpQuiet == harpHold) clearHarp();
            }
            // The knock and the harp through the body.
            double kl = knockBusL[i] + 0.8 * hl + 0.2 * hr;
            double kr = knockBusR[i] + 0.8 * hr + 0.2 * hl;
            if (kl != 0.0 || kr != 0.0) bodyQuiet = 0;
            if (bodyQuiet < 9600) {
                ++bodyQuiet;
                for (int j = 0; j < 8; ++j) {
                    kl = bodyEq[j].process(kl);
                    kr = bodyEq[8 + j].process(kr);
                }
                const double bodyGain = 0.5957;  // -4.5 dB
                l += kl * bodyGain;
                r += kr * bodyGain;
            }
            // The room.
            wetNow += (wetGain * spaceMix.at(i) - wetNow) * smoothK;
            double wl = 0.0;
            double wr = 0.0;
            if (roomOn || roomQuiet < 9600 * 4) {
                if (l != 0.0 || r != 0.0) roomQuiet = 0;
                const double inL = roomOn ? roomIn[0].process(l) : 0.0;
                const double inR = roomOn ? roomIn[1].process(r) : 0.0;
                earlyWrite = (earlyWrite + 1) & earlyMask;
                earlyL[earlyWrite] = inL;
                earlyR[earlyWrite] = inR;
                double el = 0.0;
                double er = 0.0;
                for (int j = 0; j < kTaps; ++j) {
                    el += tapGainL[j] * earlyL[(earlyWrite - tapL[j]) & earlyMask];
                    er += tapGainR[j] * earlyR[(earlyWrite - tapR[j]) & earlyMask];
                }
                // The lines, through a Hadamard matrix (8 x 8, scaled).
                Array<double, kLines> o = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
                for (int j = 0; j < kLines; ++j) {
                    const double rd =
                        lineBuf[j * lineStride + ((lineWrite - (lineLength[j] - 1)) & lineMask)];
                    o[j] = lineCut[j].lowpass(lineShelf[j].process(rd)) * lineGain[j];
                }
                const double a0 = o[0] + o[1];
                const double a1 = o[0] - o[1];
                const double a2 = o[2] + o[3];
                const double a3 = o[2] - o[3];
                const double a4 = o[4] + o[5];
                const double a5 = o[4] - o[5];
                const double a6 = o[6] + o[7];
                const double a7 = o[6] - o[7];
                const double b0 = a0 + a2;
                const double b1 = a1 + a3;
                const double b2 = a0 - a2;
                const double b3 = a1 - a3;
                const double b4 = a4 + a6;
                const double b5 = a5 + a7;
                const double b6 = a4 - a6;
                const double b7 = a5 - a7;
                const double h = 0.35355339059327373;  // 1 / sqrt(8)
                const double xin = feedIn * (el + er);
                const double xd = feedIn * (el - er);
                lineWrite = (lineWrite + 1) & lineMask;
                lineBuf[0 * lineStride + lineWrite] = h * (b0 + b4) + xin;
                lineBuf[1 * lineStride + lineWrite] = h * (b1 + b5) + xd;
                lineBuf[2 * lineStride + lineWrite] = h * (b2 + b6) - xin;
                lineBuf[3 * lineStride + lineWrite] = h * (b3 + b7) + xd;
                lineBuf[4 * lineStride + lineWrite] = h * (b0 - b4) + xin;
                lineBuf[5 * lineStride + lineWrite] = h * (b1 - b5) - xd;
                lineBuf[6 * lineStride + lineWrite] = h * (b2 - b6) + xin;
                lineBuf[7 * lineStride + lineWrite] = h * (b3 - b7) - xd;
                // The tail at the coincident pair: two orthogonal sums of
                // the lines, blended to the measured correlation (~0.7).
                const double tl = o[0] - o[2] + o[4] + o[6] + o[1] - o[3] - o[5] + o[7];
                const double tr = o[1] + o[3] - o[5] + o[7] - o[0] - o[2] - o[4] + o[6];
                wl = el + 0.36 * tl;
                wr = er + 0.36 * tr;
                if (abs(wl) + abs(wr) > 1e-10)
                    roomQuiet = 0;
                else
                    ++roomQuiet;
            }
            roomEnergy += (wl * wl + wr * wr - roomEnergy) * 0.0005;
            l += wetNow * wl;
            r += wetNow * wr;
            // The pair's width (the parlor's narrower), then its tilt.
            sideNow += (widthMode * width.at(i) - sideNow) * smoothK;
            tiltNow += (tiltOn - tiltNow) * smoothK;
            const double mid = 0.5 * (l + r);
            const double side = 0.5 * (l - r) * sideNow;
            l = mid + side;
            r = mid - side;
            if (tiltNow > 1e-6) {
                const double tl = highTilt[0].process(lowTilt[0].process(l));
                const double tr = highTilt[1].process(lowTilt[1].process(r));
                l += (tl - l) * tiltNow;
                r += (tr - r) * tiltNow;
            } else {
                lowTilt[0].clear();
                lowTilt[1].clear();
                highTilt[0].clear();
                highTilt[1].clear();
            }
            const double vol = volume.at(i) <= -48.0 ? 0.0 : dbToGain(volume.at(i) + kOutTrimDb);
            l = safety(knee(l * trim) * vol);
            r = safety(knee(r * trim) * vol);
            if (io.channels == 1) {
                io[0][i] = 0.5 * (l + r);
            } else {
                io[0][i] = l;
                io[1][i] = r;
            }
            peak = max(max(abs(l), abs(r)), peak * (1.0 - 10.0 * dt));
        }
    }

    void clearHarp() {
        for (int j = 0; j < kHarp; ++j) {
            harp[j].clear();
            harpTone[j].clear();
        }
    }

    // The piano's own peaks, before Volume and the -7 dB output trim: nothing
    // changes up to -3 dBFS, and the rare pile-up of struck chords bends
    // smoothly towards 0 dBFS.
    double knee(double x) const {
        const double a = abs(x);
        if (a <= 0.7) return x;
        return sign(x) * (0.7 + 0.3 * tanh((a - 0.7) / 0.3));
    }

    // A ceiling for the rare pile-up: nothing changes up to +6 dBFS, and
    // beyond it the peaks bend smoothly towards +12 dBFS.
    double safety(double x) const {
        const double a = abs(x);
        if (a <= 2.0) return x;
        return sign(x) * (2.0 + 2.0 * tanh((a - 2.0) * 0.5));
    }

    // What an editor shows: each key's level, the output, the room.
    void show() {
        for (int k = 0; k < kKeys; ++k) activeKeys[k] = 0.0f;
        for (int v = 0; v < voiceCount(); ++v) {
            const Voice& s = voice[v];
            if (!s.active) continue;
            const int k = s.key - kLowKey;
            if (k >= 0 && k < kKeys)
                activeKeys[k] = max(activeKeys[k], static_cast<float>(s.level));
        }
        outLevel.set(gainToDb(peak));
        roomLevel.set(clamp((10.0 * log10(roomEnergy + 1e-20) + 70.0) / 50.0, 0.0, 1.0));
    }

    // --- The editor: the saloon upright itself ---------------------------------------------
    //
    // Crimson-and-gold damask wallpaper behind an old walnut upright: the
    // lid with its brass readout plaque and a lit candle, the three framed
    // front panels (Piano; Character under the LARCH nameplate; Space with
    // its three-way selector), the fallboard, the red felt, and all 88
    // aged-ivory keys, which play. Everything is drawn here; values show on
    // the lid's plaque while a control is under the pointer.

    static constexpr double kEdW = 1040.0;
    static constexpr double kEdH = 520.0;
    static constexpr double kLidTop = 58.0;      // the lid's top surface
    static constexpr double kCorniceTop = 76.0;  // its face, under the nose
    static constexpr double kCorniceBottom = 110.0;
    static constexpr double kFrontTop = 116.0;  // the upright's front board
    static constexpr double kPanelTop = 126.0;
    static constexpr double kPanelBottom = 320.0;
    static constexpr double kFallTop = 330.0;  // the fallboard
    static constexpr double kFeltTop = 360.0;
    static constexpr double kKeysTop = 368.0;
    static constexpr double kKeysBottom = 490.0;
    static constexpr double kSlipBottom = 512.0;
    static constexpr double kKeysLeft = 32.0;
    static constexpr double kKeysRight = 1008.0;
    static constexpr double kBlackLength = 78.0;
    static constexpr double kCaseLeft = 14.0;  // the cabinet's sides
    static constexpr double kCaseRight = 1026.0;
    static constexpr double kCandleX = 950.0;  // the candlestick's foot, on the lid
    static constexpr double kFlameY = 18.0;    // the flame's heart
    static constexpr double kSelTop = 173.0;   // the Space selector's pills
    static constexpr double kSelW = 72.0;
    static constexpr double kSelH = 22.0;
    static constexpr int kKnobs = 12;
    static constexpr int kGold = 0xe2c27e;  // gold-leaf lettering
    static constexpr int kGoldLit = 0xfff0c8;
    static constexpr int kAmber = 0xffae42;  // candlelight
    static constexpr int kCrimson = 0x961d14;

    // The knobs: 0 Hammer, 1 Tone, 2 Knock, 3 Damper, 4 Sympathetic,
    // 5 Honky-Tonk, 6 Age, 7 Wobble, 8 Space Mix, 9 Space Decay, 10 Width,
    // 11 Volume.
    Array<double, 12> knobX = {95.0,  195.0, 295.0, 125.0, 265.0, 520.0,
                               418.0, 622.0, 737.0, 809.0, 881.0, 953.0};
    Array<double, 12> knobY = {184.0, 184.0, 184.0, 264.0, 264.0, 256.0,
                               264.0, 264.0, 264.0, 264.0, 264.0, 264.0};
    Array<double, 12> knobR = {20.0, 20.0, 20.0, 20.0, 20.0, 27.0,
                               20.0, 20.0, 19.0, 19.0, 19.0, 19.0};

    // The three front panels: left edges and widths.
    Array<double, 3> panelX = {46.0, 360.0, 696.0};
    Array<double, 3> panelW = {298.0, 320.0, 298.0};

    // The Space selector's pills, left edges: Saloon, Parlor, Dry.
    Array<double, 3> pillX = {727.0, 809.0, 891.0};

    // The editor's own state.
    Array<double, 88> keyL;
    Array<double, 88> keyR;
    Array<bool, 88> keyBlack;
    bool keysLaid = false;
    int hotKnob = -1;
    int hotPill = -1;
    int hotKey = -1;
    int dragging = 0;  // 1 a knob, 2 the keys
    int dragKnob = -1;
    double knobPos = 0.0;
    int heldKey = -1;  // the key the mouse holds down (0..87)
    double heldVelocity = 0.0;
    int flicker = 0;  // the candle's sway, a step a repaint

    void editor(Editor& e) {
        e.size(kEdW, kEdH);
        layoutKeys();
    }

    // --- Parameters by knob ---------------------------------------------------------------

    double knobNorm(int k) const {
        if (k == 0) return hammer.normalized();
        if (k == 1) return tone.normalized();
        if (k == 2) return knock.normalized();
        if (k == 3) return damper.normalized();
        if (k == 4) return sympathetic.normalized();
        if (k == 5) return honkyTonk.normalized();
        if (k == 6) return age.normalized();
        if (k == 7) return wobble.normalized();
        if (k == 8) return spaceMix.normalized();
        if (k == 9) return spaceDecay.normalized();
        if (k == 10) return width.normalized();
        return volume.normalized();
    }

    // how: 1 a knob position (0..1), 2 the default.
    void knobOne(const Param& p, int how, double v) {
        if (how == 1)
            p.editNormalized(clamp(v, 0.0, 1.0));
        else
            p.reset();
    }
    void knobSet(int k, int how, double v) {
        if (k == 0) knobOne(hammer, how, v);
        if (k == 1) knobOne(tone, how, v);
        if (k == 2) knobOne(knock, how, v);
        if (k == 3) knobOne(damper, how, v);
        if (k == 4) knobOne(sympathetic, how, v);
        if (k == 5) knobOne(honkyTonk, how, v);
        if (k == 6) knobOne(age, how, v);
        if (k == 7) knobOne(wobble, how, v);
        if (k == 8) knobOne(spaceMix, how, v);
        if (k == 9) knobOne(spaceDecay, how, v);
        if (k == 10) knobOne(width, how, v);
        if (k == 11) knobOne(volume, how, v);
    }

    // Tone centres on 0 dB.
    bool knobBipolar(int k) const { return k == 1; }

    // As the parameters' own activeUnless says: no room, no room controls.
    bool knobActive(int k) const {
        if (k == 8 || k == 9) return space.index() != 2;
        return true;
    }

    void knobLabel(Canvas& g, int k, double x, double y) const {
        const Array<const char*, 12> names = {"HAMMER",      "TONE",       "KNOCK", "DAMPER",
                                              "SYMPATHETIC", "HONKY-TONK", "AGE",   "WOBBLE",
                                              "SPACE MIX",   "DECAY",      "WIDTH", "VOLUME"};
        g.fillText(names[k], x, y);
    }

    // The plaque's longer names.
    void knobTitle(Canvas& g, int k, double x, double y) const {
        if (k == 9) {
            g.fillText("SPACE DECAY", x, y);
            return;
        }
        knobLabel(g, k, x, y);
    }

    void knobValue(Canvas& g, int k, double x, double y) const {
        if (k == 0) g.fillText(hammer.text(), x, y);
        if (k == 1) g.fillText(tone.text(), x, y);
        if (k == 2) g.fillText(knock.text(), x, y);
        if (k == 3) g.fillText(damper.text(), x, y);
        if (k == 4) g.fillText(sympathetic.text(), x, y);
        if (k == 5) g.fillText(honkyTonk.text(), x, y);
        if (k == 6) g.fillText(age.text(), x, y);
        if (k == 7) g.fillText(wobble.text(), x, y);
        if (k == 8) g.fillText(spaceMix.text(), x, y);
        if (k == 9) g.fillText(spaceDecay.text(), x, y);
        if (k == 10) g.fillText(width.text(), x, y);
        if (k == 11) g.fillText(volume.text(), x, y);
    }

    // --- Geometry -------------------------------------------------------------------------

    // The 88 keys from A0: 52 white, 36 black, the black ones set a little
    // off their gaps as a piano's are.
    void layoutKeys() {
        if (keysLaid) return;
        const double ww = (kKeysRight - kKeysLeft) / 52.0;
        const double bw = ww * 0.58;
        int white = 0;
        for (int k = 0; k < kKeys; ++k) {
            const int pc = (kLowKey + k) % 12;
            const bool black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
            keyBlack[k] = black;
            if (black) {
                double off = 0.0;
                if (pc == 1) off = -0.1;
                if (pc == 3) off = 0.1;
                if (pc == 6) off = -0.13;
                if (pc == 10) off = 0.13;
                const double cx = kKeysLeft + (white + off) * ww;
                keyL[k] = cx - 0.5 * bw;
                keyR[k] = cx + 0.5 * bw;
            } else {
                keyL[k] = kKeysLeft + white * ww;
                keyR[k] = keyL[k] + ww;
                ++white;
            }
        }
        keysLaid = true;
    }

    int keyAt(double x, double y) const {
        if (y < kKeysTop || y >= kKeysBottom || x < kKeysLeft || x >= kKeysRight) return -1;
        if (y < kKeysTop + kBlackLength)
            for (int k = 0; k < kKeys; ++k)
                if (keyBlack[k] && x >= keyL[k] && x < keyR[k]) return k;
        for (int k = 0; k < kKeys; ++k)
            if (!keyBlack[k] && x >= keyL[k] && x < keyR[k]) return k;
        return -1;
    }

    // Soft near the felt, hard at the front of the key.
    double keyVelocity(int k, double y) const {
        const double length = keyBlack[k] ? kBlackLength : kKeysBottom - kKeysTop;
        return 0.25 + 0.75 * clamp((y - kKeysTop) / length, 0.0, 1.0);
    }

    int knobAt(double x, double y) const {
        for (int k = 0; k < kKnobs; ++k) {
            const double dx = x - knobX[k];
            const double dy = y - knobY[k];
            const double rr = knobR[k] + 5.0;
            if (dx * dx + dy * dy <= rr * rr) return k;
        }
        return -1;
    }

    int pillAt(double x, double y) const {
        if (y < kSelTop - 3.0 || y >= kSelTop + kSelH + 3.0) return -1;
        for (int j = 0; j < 3; ++j)
            if (x >= pillX[j] - 3.0 && x < pillX[j] + kSelW + 3.0) return j;
        return -1;
    }

    // --- Drawing helpers ------------------------------------------------------------------

    int mixColour(int a, int b, double t) const {
        const double u = clamp(t, 0.0, 1.0);
        const int rd = roundToInt(((a >> 16) & 255) * (1.0 - u) + ((b >> 16) & 255) * u);
        const int gr = roundToInt(((a >> 8) & 255) * (1.0 - u) + ((b >> 8) & 255) * u);
        const int bl = roundToInt((a & 255) * (1.0 - u) + (b & 255) * u);
        return (rd << 16) | (gr << 8) | bl;
    }

    // A fixed scatter, 0..1, for the textures.
    double grainAt(int i) const {
        const double v = sin(i * 12.9898 + 78.233) * 43758.5453;
        return v - floor(v);
    }

    // Walnut, its grain running across: a ground from lit to base, long
    // dark and pale streaks (each pass one path), a few wandering figure
    // lines, and pores.
    void wood(Canvas& g, double x, double y, double w, double h, int seed, int lit, int base) {
        g.save();
        g.clip(x, y, w, h);
        g.linearGradient(0, y, 0, y + h, lit, base);
        g.fillRect(x, y, w, h);
        for (int pass = 0; pass < 2; ++pass) {
            g.fillStyle(pass == 0 ? 0x150903 : 0xe0a868);
            g.globalAlpha(pass == 0 ? 0.2 : 0.07);
            g.beginPath();
            int row = 0;
            for (double yy = y + 0.5; yy < y + h; yy += 1.7) {
                ++row;
                if ((grainAt(seed + row) < 0.55) != (pass == 0)) continue;
                double xx = x - grainAt(seed + row + 91) * 60.0;
                int piece = 0;
                while (xx < x + w) {
                    const double len = 24.0 + 150.0 * grainAt(seed + row * 7 + piece);
                    const double wob = (grainAt(seed + row * 3 + piece + 911) - 0.5) * 0.9;
                    g.rect(xx, yy + wob, len, 0.45 + 0.6 * grainAt(seed + row + piece * 13));
                    xx += len + 6.0 + 30.0 * grainAt(seed + row * 5 + piece + 51);
                    ++piece;
                }
            }
            g.fill();
        }
        // Figure: long waves where the growth rings cross the board.
        const int lines = max(2, roundToInt(h / 11.0));
        g.strokeStyle(0x120702);
        g.lineWidth(0.7);
        g.globalAlpha(0.22);
        g.beginPath();
        for (int i = 0; i < lines; ++i) {
            const double y0 = y + h * (i + grainAt(seed + i + 4001)) / lines;
            const double amp = 1.0 + 3.5 * grainAt(seed + i + 4501);
            const double fq = 0.006 + 0.012 * grainAt(seed + i + 5003);
            const double ph = twoPi * grainAt(seed + i + 5501);
            g.moveTo(x, y0 + amp * sin(ph + fq * 0.0));
            for (double xx = x + 8.0; xx <= x + w + 8.0; xx += 8.0)
                g.lineTo(xx, y0 + amp * sin(ph + fq * (xx - x)) +
                                 0.8 * sin(ph * 3.0 + fq * 3.1 * (xx - x)));
        }
        g.stroke();
        // Pores.
        const int count = roundToInt(w * h / 90.0);
        g.fillStyle(0x0d0602);
        g.globalAlpha(0.3);
        g.beginPath();
        for (int i = 0; i < count; ++i)
            g.rect(x + grainAt(seed + i + 7001) * w, y + grainAt(seed + i + 9001) * h,
                   1.2 + 2.0 * grainAt(seed + i + 11001), 0.6);
        g.fill();
        g.globalAlpha(1.0);
        g.restore();
    }

    // The same with the grain running up and down.
    void woodUp(Canvas& g, double x, double y, double w, double h, int seed, int lit, int base) {
        g.save();
        g.translate(x + w, y);
        g.rotate(0.5 * pi);
        wood(g, 0, 0, h, w, seed, lit, base);
        g.restore();
    }

    // Years of hands and dust: pale scuffs and dark spots, most near the edges.
    void wear(Canvas& g, double x, double y, double w, double h, int seed, int count) {
        for (int pass = 0; pass < 2; ++pass) {
            g.fillStyle(pass == 0 ? 0xd8aa70 : 0x0a0402);
            g.globalAlpha(pass == 0 ? 0.07 : 0.16);
            g.beginPath();
            for (int i = 0; i < count; ++i) {
                const double u = grainAt(seed + i * 2 + pass * 977);
                const double v = grainAt(seed + i * 3 + pass * 1709);
                // Pushed towards the edges.
                const double ex =
                    u < 0.5 ? 0.5 * pow(2.0 * u, 2.2) : 1.0 - 0.5 * pow(2.0 - 2.0 * u, 2.2);
                const double ey =
                    v < 0.5 ? 0.5 * pow(2.0 * v, 1.6) : 1.0 - 0.5 * pow(2.0 - 2.0 * v, 1.6);
                const double rx = pass == 0 ? 2.0 + 7.0 * grainAt(seed + i + 31)
                                            : 0.6 + 1.1 * grainAt(seed + i + 37);
                g.ellipse(x + ex * w, y + ey * h, rx, rx * (0.35 + 0.4 * grainAt(seed + i + 41)));
            }
            g.fill();
        }
        g.globalAlpha(1.0);
    }

    // A molded frame, light falling from above left: four bevels, its
    // outer and inner edges.
    void bevel(Canvas& g, double x, double y, double w, double h, double t) {
        const Array<int, 4> tones = {0x7a5333, 0x5e3e23, 0x24150a, 0x341f10};
        for (int side = 0; side < 4; ++side) {
            g.fillStyle(tones[side]);
            g.beginPath();
            if (side == 0) {
                g.moveTo(x, y);
                g.lineTo(x + w, y);
                g.lineTo(x + w - t, y + t);
                g.lineTo(x + t, y + t);
            } else if (side == 1) {
                g.moveTo(x, y);
                g.lineTo(x + t, y + t);
                g.lineTo(x + t, y + h - t);
                g.lineTo(x, y + h);
            } else if (side == 2) {
                g.moveTo(x, y + h);
                g.lineTo(x + t, y + h - t);
                g.lineTo(x + w - t, y + h - t);
                g.lineTo(x + w, y + h);
            } else {
                g.moveTo(x + w, y);
                g.lineTo(x + w, y + h);
                g.lineTo(x + w - t, y + h - t);
                g.lineTo(x + w - t, y + t);
            }
            g.closePath();
            g.fill();
        }
        // The molding's rounded middle catching light, and its grain.
        g.strokeStyle(0xd9a46a);
        g.globalAlpha(0.18);
        g.lineWidth(1.0);
        g.strokeRect(x + t * 0.45, y + t * 0.45, w - t * 0.9, h - t * 0.9);
        g.strokeStyle(0x000000);
        g.globalAlpha(0.5);
        g.strokeRect(x + 0.5, y + 0.5, w - 1.0, h - 1.0);
        g.globalAlpha(0.65);
        g.strokeRect(x + t - 0.5, y + t - 0.5, w - 2.0 * t + 1.0, h - 2.0 * t + 1.0);
        g.strokeStyle(0xf0c08a);
        g.globalAlpha(0.22);
        g.beginPath();
        g.moveTo(x + 1.5, y + h - 1.5);
        g.lineTo(x + 1.5, y + 1.5);
        g.lineTo(x + w - 1.5, y + 1.5);
        g.stroke();
        g.globalAlpha(1.0);
    }

    // Soft light: stacked faint discs, so it fades out with no edge.
    void glow(Canvas& g, double x, double y, double radius, int colour, double strength,
              int steps) {
        g.fillStyle(colour);
        for (int i = 0; i < steps; ++i) {
            const double t = 1.0 - static_cast<double>(i) / steps;
            g.globalAlpha(clamp(strength, 0.0, 1.0) / steps * 2.2);
            g.beginPath();
            g.circle(x, y, radius * t * t + 1.0);
            g.fill();
        }
        g.globalAlpha(1.0);
    }

    // A fleur-de-lis on the current path, centred at x, y, s its half height
    // (its three petals, then its band and foot as separate pieces so no
    // piece of one path overlaps another).
    void fleurPetals(Canvas& g, double x, double y, double s) {
        g.moveTo(x, y - s);
        g.bezierCurveTo(x + 0.26 * s, y - 0.7 * s, x + 0.3 * s, y - 0.32 * s, x + 0.1 * s,
                        y + 0.04 * s);
        g.lineTo(x - 0.1 * s, y + 0.04 * s);
        g.bezierCurveTo(x - 0.3 * s, y - 0.32 * s, x - 0.26 * s, y - 0.7 * s, x, y - s);
        g.closePath();
        for (int side = 0; side < 2; ++side) {
            const double d = side == 0 ? 1.0 : -1.0;
            g.moveTo(x + d * 0.14 * s, y + 0.06 * s);
            g.bezierCurveTo(x + d * 0.3 * s, y - 0.28 * s, x + d * 0.58 * s, y - 0.56 * s,
                            x + d * 0.76 * s, y - 0.34 * s);
            g.bezierCurveTo(x + d * 0.9 * s, y - 0.16 * s, x + d * 0.74 * s, y + 0.02 * s,
                            x + d * 0.58 * s, y - 0.08 * s);
            g.bezierCurveTo(x + d * 0.64 * s, y - 0.22 * s, x + d * 0.5 * s, y - 0.28 * s,
                            x + d * 0.4 * s, y - 0.14 * s);
            g.bezierCurveTo(x + d * 0.32 * s, y - 0.02 * s, x + d * 0.24 * s, y + 0.06 * s,
                            x + d * 0.16 * s, y + 0.1 * s);
            g.closePath();
        }
    }
    void fleurBand(Canvas& g, double x, double y, double s) {
        g.roundRect(x - 0.36 * s, y + 0.1 * s, 0.72 * s, 0.13 * s, 0.05 * s);
    }
    void fleurFoot(Canvas& g, double x, double y, double s) {
        g.moveTo(x - 0.09 * s, y + 0.27 * s);
        g.lineTo(x + 0.09 * s, y + 0.27 * s);
        g.lineTo(x + 0.04 * s, y + 0.56 * s);
        g.lineTo(x, y + 0.68 * s);
        g.lineTo(x - 0.04 * s, y + 0.56 * s);
        g.closePath();
        for (int side = 0; side < 2; ++side) {
            const double d = side == 0 ? 1.0 : -1.0;
            g.moveTo(x + d * 0.12 * s, y + 0.27 * s);
            g.bezierCurveTo(x + d * 0.28 * s, y + 0.3 * s, x + d * 0.42 * s, y + 0.38 * s,
                            x + d * 0.36 * s, y + 0.54 * s);
            g.bezierCurveTo(x + d * 0.28 * s, y + 0.44 * s, x + d * 0.2 * s, y + 0.4 * s,
                            x + d * 0.12 * s, y + 0.42 * s);
            g.closePath();
        }
    }
    void fleur(Canvas& g, double x, double y, double s) {
        g.beginPath();
        fleurPetals(g, x, y, s);
        g.fill();
        g.beginPath();
        fleurBand(g, x, y, s);
        g.fill();
        g.beginPath();
        fleurFoot(g, x, y, s);
        g.fill();
    }

    // Carved into the wood: a dark cut, its lit lower lip, and the face.
    void carvedFleur(Canvas& g, double x, double y, double s) {
        g.fillStyle(0xe0a86a);
        g.globalAlpha(0.22);
        fleur(g, x + 0.6, y + 1.0, s);
        g.fillStyle(0x0a0402);
        g.globalAlpha(0.75);
        fleur(g, x - 0.4, y - 0.6, s);
        g.globalAlpha(1.0);
        g.linearGradient(x, y - s, x, y + s, 0x6e4a2c, 0x3e2615);
        fleur(g, x, y, s * 0.97);
        g.globalAlpha(1.0);
    }

    // A carved corner scroll in a panel's field: dir x and y point inwards.
    void cornerScroll(Canvas& g, double x, double y, double dx, double dy) {
        for (int pass = 0; pass < 2; ++pass) {
            const double o = pass == 0 ? 0.8 : 0.0;
            g.strokeStyle(pass == 0 ? 0xd9a066 : 0x080302);
            g.globalAlpha(pass == 0 ? 0.2 : 0.55);
            g.lineWidth(1.1);
            g.beginPath();
            g.moveTo(x + dx * 26.0 + o, y + dy * 1.0 + o);
            g.bezierCurveTo(x + dx * 12.0 + o, y + dy * 1.0 + o, x + dx * 1.0 + o, y + dy * 4.0 + o,
                            x + dx * 1.0 + o, y + dy * 16.0 + o);
            g.moveTo(x + dx * 1.0 + o, y + dy * 16.0 + o);
            g.bezierCurveTo(x + dx * 1.0 + o, y + dy * 20.0 + o, x + dx * 6.0 + o,
                            y + dy * 21.0 + o, x + dx * 7.0 + o, y + dy * 16.0 + o);
            g.moveTo(x + dx * 26.0 + o, y + dy * 1.0 + o);
            g.bezierCurveTo(x + dx * 30.0 + o, y + dy * 1.0 + o, x + dx * 31.0 + o,
                            y + dy * 6.0 + o, x + dx * 26.0 + o, y + dy * 7.0 + o);
            g.moveTo(x + dx * 6.0 + o, y + dy * 6.0 + o);
            g.bezierCurveTo(x + dx * 9.0 + o, y + dy * 7.5 + o, x + dx * 10.0 + o, y + dy * 9.0 + o,
                            x + dx * 9.0 + o, y + dy * 11.0 + o);
            g.stroke();
            g.beginPath();
            g.circle(x + dx * 6.0 + o, y + dy * 6.0 + o, 1.3);
            g.fillStyle(pass == 0 ? 0xd9a066 : 0x080302);
            g.fill();
        }
        g.globalAlpha(1.0);
    }

    // A small domed brass rivet.
    void rivet(Canvas& g, double x, double y, double r) {
        g.fillStyle(0x000000);
        g.globalAlpha(0.4);
        g.beginPath();
        g.circle(x + 0.4, y + 0.7, r + 0.5);
        g.fill();
        g.globalAlpha(1.0);
        g.radialGradient(x - r * 0.35, y - r * 0.4, 0.2, r * 1.5, 0xfff0bc, 0x6a4c1c);
        g.beginPath();
        g.circle(x, y, r);
        g.fill();
        g.strokeStyle(0x3a2a0e);
        g.lineWidth(0.5);
        g.stroke();
    }

    // Tarnished brass: a plate's gradient with darker patches of age.
    void brassPlate(Canvas& g, double x, double y, double w, double h, double radius, int seed) {
        g.fillStyle(0x000000);
        g.globalAlpha(0.45);
        g.beginPath();
        g.roundRect(x + 0.8, y + 1.6, w, h, radius);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(x, y, x + w * 0.35, y + h * 1.6, 0xf6dc96, 0x8a6424);
        g.beginPath();
        g.roundRect(x, y, w, h, radius);
        g.fill();
        g.save();
        g.clip(x, y, w, h);
        g.fillStyle(0x3a2c10);
        g.globalAlpha(0.13);
        g.beginPath();
        for (int i = 0; i < 26; ++i)
            g.ellipse(x + grainAt(seed + i) * w, y + grainAt(seed + i + 101) * h,
                      3.0 + 10.0 * grainAt(seed + i + 211), 1.5 + 4.0 * grainAt(seed + i + 307));
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.06);
        g.beginPath();
        const int strokes = roundToInt(h * 1.2);
        for (int i = 0; i < strokes; ++i) {
            const double len = w * (0.2 + 0.6 * grainAt(seed + i + 401));
            g.rect(x + grainAt(seed + i + 503) * (w - len), y + h * grainAt(seed + i + 601), len,
                   0.6);
        }
        g.fill();
        g.restore();
        g.globalAlpha(1.0);
        g.strokeStyle(0x4a3410);
        g.lineWidth(0.9);
        g.beginPath();
        g.roundRect(x, y, w, h, radius);
        g.stroke();
        g.strokeStyle(0xfff4cc);
        g.globalAlpha(0.5);
        g.lineWidth(0.8);
        g.beginPath();
        g.moveTo(x + radius, y + 1.0);
        g.lineTo(x + w - radius, y + 1.0);
        g.stroke();
        g.globalAlpha(1.0);
    }

    // Gold leaf on dark wood: a faint dark shadow under the letters.
    void goldText(Canvas& g, const char* text, double x, double y, int colour) {
        g.fillStyle(0x000000);
        g.globalAlpha(0.6);
        g.fillText(text, x + 0.5, y + 0.9);
        g.globalAlpha(1.0);
        g.fillStyle(colour);
        g.fillText(text, x, y);
    }

    // A thin gilt rule ending in a small diamond.
    void giltRule(Canvas& g, double x0, double x1, double y, double alpha) {
        g.fillStyle(kGold);
        g.globalAlpha(alpha);
        g.fillRect(min(x0, x1), y - 0.4, abs(x1 - x0), 0.8);
        g.beginPath();
        g.moveTo(x1, y - 2.4);
        g.lineTo(x1 + 2.4, y);
        g.lineTo(x1, y + 2.4);
        g.lineTo(x1 - 2.4, y);
        g.closePath();
        g.fill();
        g.globalAlpha(1.0);
    }

    // --- The wallpaper --------------------------------------------------------------------
    //
    // Damask: a lattice of ogee medallions, each with a fleur-de-lis, small
    // rosettes between them, in a gold gone ochre over saloon crimson.

    bool wallVisible(double x, double y) const {
        return y < kLidTop + 30.0 || x < kCaseLeft + 30.0 || x > kCaseRight - 30.0;
    }

    void medallion(Canvas& g, double x, double y) {
        // The ogee frame: pointed top and bottom, swelling sides, its tips
        // curling.
        g.moveTo(x, y - 27.0);
        g.bezierCurveTo(x + 4.0, y - 19.0, x + 18.0, y - 17.0, x + 18.0, y - 4.0);
        g.bezierCurveTo(x + 18.0, y + 8.0, x + 6.0, y + 14.0, x, y + 27.0);
        g.bezierCurveTo(x - 6.0, y + 14.0, x - 18.0, y + 8.0, x - 18.0, y - 4.0);
        g.bezierCurveTo(x - 18.0, y - 17.0, x - 4.0, y - 19.0, x, y - 27.0);
        g.closePath();
    }

    void drawWallpaper(Canvas& g) {
        g.linearGradient(0, 0, 0, kEdH, 0x7e160f, 0x9a2116);
        g.fillRect(0, 0, kEdW, kEdH);
        const double px = 52.0, py = 34.0;
        const int ochre = mixColour(0xe2a53c, kCrimson, 0.18);
        const int ochreDeep = mixColour(0xc98a2a, kCrimson, 0.3);
        // The medallions' frames (stroked) and their filled leaf borders.
        g.strokeStyle(ochre);
        g.lineWidth(2.2);
        g.beginPath();
        for (int row = 0; row < 18; ++row)
            for (int col = 0; col < 22; ++col) {
                const double x = col * px + ((row & 1) != 0 ? px * 0.5 : 0.0) - 6.0;
                const double y = row * py - 4.0;
                if (wallVisible(x, y)) medallion(g, x, y);
            }
        g.stroke();
        g.strokeStyle(ochreDeep);
        g.lineWidth(0.9);
        g.beginPath();
        for (int row = 0; row < 18; ++row)
            for (int col = 0; col < 22; ++col) {
                const double x = col * px + ((row & 1) != 0 ? px * 0.5 : 0.0) - 6.0;
                const double y = row * py - 4.0;
                if (!wallVisible(x, y)) continue;
                // An inner echo of the frame.
                g.moveTo(x, y - 21.0);
                g.bezierCurveTo(x + 3.0, y - 15.0, x + 13.0, y - 13.0, x + 13.0, y - 3.0);
                g.bezierCurveTo(x + 13.0, y + 6.0, x + 4.0, y + 11.0, x, y + 21.0);
                g.bezierCurveTo(x - 4.0, y + 11.0, x - 13.0, y + 6.0, x - 13.0, y - 3.0);
                g.bezierCurveTo(x - 13.0, y - 13.0, x - 3.0, y - 15.0, x, y - 21.0);
                g.closePath();
            }
        g.stroke();
        // The fleurs, one path a piece.
        g.fillStyle(ochre);
        for (int part = 0; part < 3; ++part) {
            g.beginPath();
            for (int row = 0; row < 18; ++row)
                for (int col = 0; col < 22; ++col) {
                    const double x = col * px + ((row & 1) != 0 ? px * 0.5 : 0.0) - 6.0;
                    const double y = row * py - 4.0;
                    if (!wallVisible(x, y)) continue;
                    if (part == 0) fleurPetals(g, x, y - 1.0, 11.0);
                    if (part == 1) fleurBand(g, x, y - 1.0, 11.0);
                    if (part == 2) fleurFoot(g, x, y - 1.0, 11.0);
                }
            g.fill();
        }
        // Rosettes where four medallions meet: a dot ringed by four.
        g.beginPath();
        for (int row = 0; row < 18; ++row)
            for (int col = 0; col < 22; ++col) {
                const double x = col * px + ((row & 1) != 0 ? 0.0 : px * 0.5) - 6.0;
                const double y = row * py - 4.0;
                if (!wallVisible(x, y)) continue;
                g.circle(x, y, 2.4);
                g.circle(x - 5.5, y, 1.2);
                g.circle(x + 5.5, y, 1.2);
                g.circle(x, y - 6.5, 1.2);
                g.circle(x, y + 6.5, 1.2);
            }
        g.fill();
        // Age: the gilt rubbed, a damp bloom, faded streaks.
        g.fillStyle(0x3a0603);
        g.globalAlpha(0.12);
        g.beginPath();
        for (int i = 0; i < 220; ++i) {
            const double x = grainAt(i + 30011) * kEdW;
            const double y = grainAt(i + 31013) * kEdH;
            if (!wallVisible(x, y)) continue;
            g.ellipse(x, y, 4.0 + 16.0 * grainAt(i + 32003), 3.0 + 9.0 * grainAt(i + 33013));
        }
        g.fill();
        g.fillStyle(0xffd59a);
        g.globalAlpha(0.025);
        g.beginPath();
        for (int i = 0; i < 40; ++i)
            g.rect(grainAt(i + 34019) * kEdW, 0, 2.0 + 10.0 * grainAt(i + 35023), kEdH);
        g.fill();
        // Light falling off towards the ceiling, and the piano's shadow on
        // the wall just above its lid and beside its sides.
        g.fillStyle(0x1a0201);
        for (int i = 0; i < 26; ++i) {
            g.globalAlpha(0.03);
            g.fillRect(0, 0, kEdW, 26.0 - i);
        }
        for (int i = 0; i < 10; ++i) {
            g.globalAlpha(0.05);
            g.fillRect(kCaseLeft - 2.0, kLidTop - 1.0 - i * 0.9, kCaseRight - kCaseLeft + 4.0,
                       2.0 + i * 0.9);
            g.fillRect(kCaseLeft - 1.0 - i * 1.2, kLidTop, 2.0 + i * 1.2, kEdH - kLidTop);
            g.fillRect(kCaseRight - 1.0, kLidTop, 2.0 + i * 1.2, kEdH - kLidTop);
        }
        g.globalAlpha(1.0);
        // The candle's halo on the wallpaper, breathing with the room.
        const double room = clamp(roomLevel.get(), 0.0, 1.0);
        glow(g, kCandleX, kFlameY + 4.0, 230.0 + 60.0 * room, 0xffa040, 0.32 + 0.3 * room, 28);
        glow(g, kCandleX, kFlameY + 2.0, 70.0 + 20.0 * room, 0xffd890, 0.25 + 0.2 * room, 16);
    }

    // --- The cabinet ----------------------------------------------------------------------

    void drawCabinet(Canvas& g) {
        // The front board, then the sides' posts running to the floor.
        wood(g, kCaseLeft, kCorniceTop, kCaseRight - kCaseLeft, kKeysBottom - kCorniceTop, 1201,
             0x5a3a22, 0x3e2615);
        wear(g, kCaseLeft, kFrontTop, kCaseRight - kCaseLeft, kFallTop - kFrontTop, 1301, 160);
        // The lid: its top seen a little from above, its rounded nose.
        wood(g, kCaseLeft - 8.0, kLidTop, kCaseRight - kCaseLeft + 16.0, 8.0, 1401, 0x7b5434,
             0x60402a);
        g.linearGradient(0, kLidTop + 8.0, 0, kCorniceTop, 0x6a4529, 0x2c1a0d);
        g.beginPath();
        g.roundRect(kCaseLeft - 8.0, kLidTop + 7.0, kCaseRight - kCaseLeft + 16.0,
                    kCorniceTop - kLidTop - 7.0, 3.0);
        g.fill();
        wood(g, kCaseLeft - 8.0, kLidTop + 8.0, kCaseRight - kCaseLeft + 16.0, 9.0, 1451, 0x6a4529,
             0x2c1a0d);
        g.fillStyle(0xffd9a0);
        g.globalAlpha(0.28);
        g.fillRect(kCaseLeft - 7.0, kLidTop + 8.6, kCaseRight - kCaseLeft + 14.0, 0.9);
        g.globalAlpha(0.1);
        g.fillRect(kCaseLeft - 7.0, kLidTop + 0.5, kCaseRight - kCaseLeft + 14.0, 1.0);
        g.fillStyle(0x000000);
        g.globalAlpha(0.6);
        g.fillRect(kCaseLeft - 8.0, kLidTop + 7.2, kCaseRight - kCaseLeft + 16.0, 0.8);
        // The nose's shadow on the cornice.
        for (int i = 0; i < 6; ++i) {
            g.globalAlpha(0.32 - 0.05 * i);
            g.fillRect(kCaseLeft, kCorniceTop + i, kCaseRight - kCaseLeft, 1.0);
        }
        // The cornice's bead molding under the face.
        g.globalAlpha(1.0);
        g.linearGradient(0, kCorniceBottom, 0, kFrontTop, 0x7a5434, 0x24150a);
        g.fillRect(kCaseLeft, kCorniceBottom, kCaseRight - kCaseLeft, kFrontTop - kCorniceBottom);
        g.fillStyle(0xffd9a0);
        g.globalAlpha(0.22);
        g.fillRect(kCaseLeft, kCorniceBottom + 1.0, kCaseRight - kCaseLeft, 0.8);
        g.fillStyle(0x000000);
        g.globalAlpha(0.55);
        g.fillRect(kCaseLeft, kCorniceBottom - 0.6, kCaseRight - kCaseLeft, 0.8);
        g.fillRect(kCaseLeft, kFrontTop - 0.6, kCaseRight - kCaseLeft, 1.2);
        g.globalAlpha(0.25);
        g.fillRect(kCaseLeft, kFrontTop + 0.6, kCaseRight - kCaseLeft, 2.0);
        g.globalAlpha(1.0);
        // Two routed grooves along the cornice, right of the plaque.
        for (int i = 0; i < 2; ++i) {
            const double gy = i == 0 ? kCorniceTop + 9.0 : kCorniceBottom - 8.0;
            g.fillStyle(0x000000);
            g.globalAlpha(0.5);
            g.fillRect(386.0, gy, kKeysRight - 4.0 - 386.0, 1.0);
            g.fillStyle(0xffd9a0);
            g.globalAlpha(0.14);
            g.fillRect(386.0, gy + 1.0, kKeysRight - 4.0 - 386.0, 0.8);
        }
        g.globalAlpha(1.0);
        // The sides' posts.
        for (int side = 0; side < 2; ++side) {
            const double x = side == 0 ? kCaseLeft : kKeysRight;
            const double w = side == 0 ? kKeysLeft - kCaseLeft : kCaseRight - kKeysRight;
            woodUp(g, x, kCorniceTop, w, kKeysBottom - kCorniceTop, 1501 + side * 97, 0x553620,
                   0x3a2414);
            g.fillStyle(side == 0 ? 0xffd9a0 : 0x000000);
            g.globalAlpha(side == 0 ? 0.16 : 0.35);
            g.fillRect(x + (side == 0 ? 0.5 : w - 1.5), kCorniceTop, 1.0,
                       kKeysBottom - kCorniceTop);
            g.fillStyle(side == 0 ? 0x000000 : 0xffd9a0);
            g.globalAlpha(side == 0 ? 0.45 : 0.1);
            g.fillRect(x + (side == 0 ? w - 1.0 : 0.0), kFrontTop, 1.0, kFallTop - kFrontTop);
            g.globalAlpha(1.0);
        }
        for (int j = 0; j < 3; ++j) drawPanel(g, j);
        drawFallboard(g);
    }

    // A recessed panel: the molded frame, the dark field, carved corners,
    // its gilt title between two rules.
    void drawPanel(Canvas& g, int j) {
        const double x = panelX[j], y = kPanelTop, w = panelW[j], h = kPanelBottom - kPanelTop;
        const double t = 9.0;
        g.fillStyle(0x000000);
        g.globalAlpha(0.3);
        g.fillRect(x - 1.0, y - 1.0, w + 2.0, h + 3.0);
        g.globalAlpha(1.0);
        bevel(g, x, y, w, h, t);
        const double fx = x + t, fy = y + t, fw = w - 2.0 * t, fh = h - 2.0 * t;
        wood(g, fx, fy, fw, fh, 2101 + j * 331, 0x3c2514, 0x2a180b);
        wear(g, fx, fy, fw, fh, 2201 + j * 53, 40);
        // The frame's shadow inside the field.
        g.fillStyle(0x000000);
        for (int i = 0; i < 6; ++i) {
            g.globalAlpha(0.3 - 0.05 * i);
            g.fillRect(fx, fy + i, fw, 1.0);
            g.fillRect(fx + i, fy, 1.0, fh);
        }
        g.globalAlpha(1.0);
        cornerScroll(g, fx + 5.0, fy + 5.0, 1.0, 1.0);
        cornerScroll(g, fx + fw - 5.0, fy + 5.0, -1.0, 1.0);
        cornerScroll(g, fx + 5.0, fy + fh - 5.0, 1.0, -1.0);
        cornerScroll(g, fx + fw - 5.0, fy + fh - 5.0, -1.0, -1.0);
        const Array<const char*, 3> titles = {"PIANO", "CHARACTER", "SPACE"};
        const double cx = x + w * 0.5, ty = y + 15.0;
        g.serifFont(12.5);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        goldText(g, titles[j], cx, ty, kGold);
        const double half = 0.5 * g.measureText(titles[j]);
        giltRule(g, cx - half - 10.0, cx - half - 52.0, ty + 0.5, 0.5);
        giltRule(g, cx + half + 10.0, cx + half + 52.0, ty + 0.5, 0.5);
        if (j == 0) carvedFleur(g, cx, 266.0, 17.0);
    }

    void drawFallboard(Canvas& g) {
        const double x = kKeysLeft, w = kKeysRight - kKeysLeft;
        g.fillStyle(0x000000);
        g.globalAlpha(0.45);
        g.fillRect(x, kFallTop - 2.0, w, 3.0);
        g.globalAlpha(1.0);
        wood(g, x, kFallTop, w, kFeltTop - kFallTop, 3101, 0x6e4829, 0x2e1b0d);
        // Its rounded front: lit above, falling into shade.
        g.fillStyle(0xffd9a0);
        g.globalAlpha(0.2);
        g.fillRect(x, kFallTop + 1.0, w, 1.0);
        g.globalAlpha(0.07);
        g.fillRect(x, kFallTop + 2.0, w, 6.0);
        g.fillStyle(0x000000);
        for (int i = 0; i < 6; ++i) {
            g.globalAlpha(0.06 + 0.06 * i);
            g.fillRect(x, kFeltTop - 6.0 + i, w, 1.0);
        }
        g.globalAlpha(1.0);
        wear(g, x, kFallTop, w, kFeltTop - kFallTop, 3201, 70);
        // The lock's brass escutcheon at its centre.
        const double ex = 0.5 * (kKeysLeft + kKeysRight), ey = 0.5 * (kFallTop + kFeltTop) - 1.0;
        g.fillStyle(0x000000);
        g.globalAlpha(0.45);
        g.beginPath();
        g.ellipse(ex + 0.6, ey + 1.4, 6.5, 9.5);
        g.fill();
        g.globalAlpha(1.0);
        g.radialGradient(ex - 2.0, ey - 4.0, 0.5, 11.0, 0xf6dc96, 0x7a5520);
        g.beginPath();
        g.moveTo(ex, ey - 10.0);
        g.bezierCurveTo(ex + 4.0, ey - 7.0, ex + 7.0, ey - 4.0, ex + 6.5, ey);
        g.bezierCurveTo(ex + 7.0, ey + 4.0, ex + 4.0, ey + 7.0, ex, ey + 10.0);
        g.bezierCurveTo(ex - 4.0, ey + 7.0, ex - 7.0, ey + 4.0, ex - 6.5, ey);
        g.bezierCurveTo(ex - 7.0, ey - 4.0, ex - 4.0, ey - 7.0, ex, ey - 10.0);
        g.closePath();
        g.fill();
        g.strokeStyle(0x3e2a0c);
        g.lineWidth(0.7);
        g.stroke();
        g.fillStyle(0x140a04);
        g.beginPath();
        g.circle(ex, ey - 1.8, 1.8);
        g.fill();
        g.beginPath();
        g.moveTo(ex - 1.0, ey - 1.0);
        g.lineTo(ex + 1.0, ey - 1.0);
        g.lineTo(ex + 1.6, ey + 4.2);
        g.lineTo(ex - 1.6, ey + 4.2);
        g.closePath();
        g.fill();
        rivet(g, ex, ey - 7.2, 0.9);
        rivet(g, ex, ey + 7.2, 0.9);
    }

    // --- The lid: the readout plaque and the candle ----------------------------------------

    void drawPlaque(Canvas& g) {
        const double x = 34.0, y = 81.0, w = 330.0, h = 25.0;
        brassPlate(g, x - 4.0, y - 3.5, w + 8.0, h + 7.0, 5.0, 4101);
        rivet(g, x - 0.5, y + h * 0.5, 1.3);
        rivet(g, x + w + 0.5, y + h * 0.5, 1.3);
        g.linearGradient(0, y, 0, y + h, 0x120904, 0x24140a);
        g.beginPath();
        g.roundRect(x + 4.0, y, w - 8.0, h, 3.0);
        g.fill();
        g.strokeStyle(0x000000);
        g.globalAlpha(0.8);
        g.lineWidth(1.0);
        g.stroke();
        g.globalAlpha(1.0);
        g.fillStyle(0x000000);
        for (int i = 0; i < 3; ++i) {
            g.globalAlpha(0.35 - 0.1 * i);
            g.fillRect(x + 4.0, y + i, w - 8.0, 1.0);
        }
        g.globalAlpha(1.0);
        g.textBaseline(TextBaseline::Middle);
        const double cy = y + h * 0.5 + 0.5;
        const double lx = x + 16.0, rx = x + w - 16.0;
        const int k = dragging == 1 ? dragKnob : hotKnob;
        const int key = dragging == 2 ? heldKey : hotKey;
        if (k >= 0) {
            g.fillStyle(0xc4a46a);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            knobTitle(g, k, lx, cy);
            g.fillStyle(knobActive(k) ? kGoldLit : 0x8a7652);
            g.monoFont(11.5);
            g.textAlign(TextAlign::Right);
            knobValue(g, k, rx, cy);
            return;
        }
        if (hotPill >= 0) {
            g.fillStyle(0xc4a46a);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            g.fillText("SPACE", lx, cy);
            // The room under the pointer: bright if chosen, dimmer if not yet.
            const Array<const char*, 3> rooms = {"Saloon", "Parlor", "Dry"};
            g.fillStyle(hotPill == space.index() ? kGoldLit : 0xb89a62);
            g.monoFont(11.5);
            g.textAlign(TextAlign::Right);
            g.fillText(rooms[hotPill], rx, cy);
            return;
        }
        if (key >= 0) {
            const Array<const char*, 12> names = {"C",  "C#", "D",  "D#", "E",  "F",
                                                  "F#", "G",  "G#", "A",  "A#", "B"};
            const int note = kLowKey + key;
            g.fillStyle(0xc4a46a);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            g.fillText("KEY", lx, cy);
            g.fillStyle(kGoldLit);
            g.monoFont(11.5);
            const double nx = lx + 30.0;
            g.fillText(names[note % 12], nx, cy);
            g.fillText(format("%d", idiv(note, 12) - 1), nx + g.measureText(names[note % 12]), cy);
            if (dragging == 2) {
                g.textAlign(TextAlign::Right);
                g.fillText(format("VEL %d", roundToInt(heldVelocity * 127.0)), rx, cy);
            }
            return;
        }
        // At rest: the name, and the output's level on a warm strip.
        g.fillStyle(0xd9bb7c);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Left);
        g.fillText("LARCH  ·  ANTIQUE UPRIGHT", lx, cy);
        const int segs = 16;
        const double mw = 104.0, mx = rx - mw, sw = mw / segs;
        const double level = clamp((outLevel.get() + 48.0) / 48.0, 0.0, 1.0);
        for (int i = 0; i < segs; ++i) {
            const double sx = mx + i * sw;
            const bool lit = level * segs > i + 0.05;
            const int hue = mixColour(0xb8661c, 0xffd27a, static_cast<double>(i) / (segs - 1));
            g.fillStyle(lit ? hue : 0x2e1c0e);
            g.beginPath();
            g.roundRect(sx + 0.6, cy - 3.5, sw - 1.6, 7.0, 1.2);
            g.fill();
            if (lit) {
                g.fillStyle(hue);
                g.globalAlpha(0.25);
                g.beginPath();
                g.roundRect(sx - 0.6, cy - 5.0, sw + 0.8, 10.0, 2.5);
                g.fill();
                g.globalAlpha(1.0);
            }
        }
    }

    void drawCandle(Canvas& g) {
        const double room = clamp(roomLevel.get(), 0.0, 1.0);
        const double x = kCandleX, foot = kLidTop + 4.0;
        // The candlelight pooled on the lid and the cornice.
        glow(g, x, foot, 150.0 + 40.0 * room, 0xffb050, 0.16 + 0.12 * room, 18);
        // The candlestick's shadow, thrown back onto the wall by the room's
        // other light, and onto the lid.
        g.fillStyle(0x000000);
        g.globalAlpha(0.35);
        g.beginPath();
        g.ellipse(x + 3.0, foot + 1.5, 19.0, 3.4);
        g.fill();
        g.globalAlpha(1.0);
        // The foot: a dished brass base.
        g.linearGradient(x - 17.0, 0, x + 17.0, 0, 0x6a4a18, 0xf4d88e);
        g.beginPath();
        g.ellipse(x, foot, 17.0, 4.2);
        g.fill();
        g.linearGradient(x - 17.0, 0, x + 17.0, 0, 0xe8c87a, 0x5a3e14);
        g.beginPath();
        g.ellipse(x, foot - 1.6, 14.5, 3.0);
        g.fill();
        g.strokeStyle(0x3a2808);
        g.lineWidth(0.6);
        g.stroke();
        // The turned stem: a knop and a taper up to the drip pan.
        const double pan = 40.0;
        g.linearGradient(x - 4.0, 0, x + 4.0, 0, 0x5e4214, 0xf8e0a0);
        g.beginPath();
        g.moveTo(x - 4.5, foot - 2.0);
        g.bezierCurveTo(x - 2.0, foot - 6.0, x - 2.2, foot - 9.0, x - 2.0, foot - 11.0);
        g.lineTo(x - 2.4, pan + 4.0);
        g.lineTo(x + 2.4, pan + 4.0);
        g.lineTo(x + 2.0, foot - 11.0);
        g.bezierCurveTo(x + 2.2, foot - 9.0, x + 2.0, foot - 6.0, x + 4.5, foot - 2.0);
        g.closePath();
        g.fill();
        g.linearGradient(x - 5.0, 0, x + 5.0, 0, 0x6e4e18, 0xffe7a8);
        g.beginPath();
        g.ellipse(x, foot - 12.0, 4.6, 2.6);
        g.fill();
        g.beginPath();
        g.ellipse(x, pan + 5.0, 3.8, 1.8);
        g.fill();
        // The drip pan.
        g.linearGradient(x - 11.0, 0, x + 11.0, 0, 0x6a4a18, 0xf4d88e);
        g.beginPath();
        g.ellipse(x, pan + 1.5, 11.0, 2.8);
        g.fill();
        g.strokeStyle(0x3a2808);
        g.lineWidth(0.5);
        g.stroke();
        // The wax: ivory, lit on the flame's side, a drip down its front.
        const double cw = 5.0, top = 23.0;
        g.linearGradient(x - cw, 0, x + cw, 0, 0xd9cdb0, 0xfff9ea);
        g.beginPath();
        g.roundRect(x - cw, top, 2.0 * cw, pan + 1.0 - top, 1.2);
        g.fill();
        g.fillStyle(0xfffdf5);
        g.globalAlpha(0.7);
        g.beginPath();
        g.ellipse(x, top + 0.8, cw - 0.4, 1.4);
        g.fill();
        g.beginPath();
        g.moveTo(x - 2.2, top + 1.0);
        g.bezierCurveTo(x - 2.6, top + 6.0, x - 3.2, top + 8.0, x - 2.4, top + 11.0);
        g.bezierCurveTo(x - 1.6, top + 12.0, x - 1.2, top + 9.0, x - 1.0, top + 1.0);
        g.closePath();
        g.fill();
        g.globalAlpha(1.0);
        // The flame: a blue root, a warm body, a white heart; it sways.
        const double sway = 0.9 * sin(flicker * 0.37) + 0.5 * sin(flicker * 1.13 + 1.0);
        const double tall = 13.0 * (1.0 + 0.06 * sin(flicker * 0.71) + 0.12 * room);
        g.strokeStyle(0x1a0e06);
        g.lineWidth(0.9);
        g.beginPath();
        g.moveTo(x, top + 0.5);
        g.lineTo(x + 0.3, top - 3.0);
        g.stroke();
        glow(g, x + sway * 0.3, kFlameY, 22.0, 0xffc060, 0.5 + 0.2 * room, 10);
        const double fb = top - 1.0;
        g.fillStyle(0xff9a2a);
        g.beginPath();
        g.moveTo(x + sway, fb - tall);
        g.bezierCurveTo(x + 3.0, fb - tall * 0.55, x + 4.6, fb - 3.0, x, fb + 0.5);
        g.bezierCurveTo(x - 4.6, fb - 3.0, x - 3.0, fb - tall * 0.55, x + sway, fb - tall);
        g.closePath();
        g.fill();
        g.fillStyle(0xffe08a);
        g.beginPath();
        g.moveTo(x + sway * 0.8, fb - tall * 0.82);
        g.bezierCurveTo(x + 2.2, fb - tall * 0.45, x + 3.2, fb - 2.5, x, fb - 0.5);
        g.bezierCurveTo(x - 3.2, fb - 2.5, x - 2.2, fb - tall * 0.45, x + sway * 0.8,
                        fb - tall * 0.82);
        g.closePath();
        g.fill();
        g.fillStyle(0xfffcf0);
        g.beginPath();
        g.ellipse(x + sway * 0.25, fb - tall * 0.28, 1.5, 3.2);
        g.fill();
        g.fillStyle(0x4a78d0);
        g.globalAlpha(0.6);
        g.beginPath();
        g.ellipse(x, fb - 0.8, 1.8, 1.4);
        g.fill();
        g.globalAlpha(1.0);
    }

    // --- The nameplate, the selector and a knob -----------------------------------------------

    void drawNameplate(Canvas& g) {
        const double w = 176.0, h = 40.0, x = 520.0 - 0.5 * w, y = 156.0;
        brassPlate(g, x, y, w, h, 4.0, 5101);
        // An engraved border.
        g.strokeStyle(0x3e2c0e);
        g.globalAlpha(0.7);
        g.lineWidth(0.8);
        g.beginPath();
        g.roundRect(x + 4.5, y + 4.5, w - 9.0, h - 9.0, 2.0);
        g.stroke();
        g.strokeStyle(0xfff0c0);
        g.globalAlpha(0.35);
        g.beginPath();
        g.roundRect(x + 5.3, y + 5.3, w - 9.0, h - 9.0, 2.0);
        g.stroke();
        g.globalAlpha(1.0);
        rivet(g, x + 9.5, y + 9.5, 1.8);
        rivet(g, x + w - 9.5, y + 9.5, 1.8);
        rivet(g, x + 9.5, y + h - 9.5, 1.8);
        rivet(g, x + w - 9.5, y + h - 9.5, 1.8);
        // The name, cut into the brass.
        const double cx = 520.0, cy = y + h * 0.5 + 0.5;
        g.serifFont(25);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        g.fillStyle(0xfff2c4);
        g.globalAlpha(0.55);
        g.fillText("LARCH", cx + 0.4, cy + 1.0);
        g.globalAlpha(1.0);
        g.fillStyle(0x2e1f08);
        g.fillText("LARCH", cx, cy);
        // Filigree rules either side of it.
        const double half = 0.5 * g.measureText("LARCH");
        for (int side = 0; side < 2; ++side) {
            const double d = side == 0 ? -1.0 : 1.0;
            const double x0 = cx + d * (half + 7.0), x1 = cx + d * (half + 46.0);
            g.strokeStyle(0x3a2a0c);
            g.globalAlpha(0.75);
            g.lineWidth(0.8);
            g.beginPath();
            g.moveTo(x0, cy);
            g.lineTo(x1, cy);
            g.moveTo(x0 + d * 4.0, cy - 3.0);
            g.bezierCurveTo(x0 + d * 12.0, cy - 6.0, x0 + d * 20.0, cy - 1.0, x0 + d * 30.0,
                            cy - 3.5);
            g.moveTo(x0 + d * 4.0, cy + 3.0);
            g.bezierCurveTo(x0 + d * 12.0, cy + 6.0, x0 + d * 20.0, cy + 1.0, x0 + d * 30.0,
                            cy + 3.5);
            g.stroke();
            g.fillStyle(0x3a2a0c);
            g.beginPath();
            g.moveTo(x1, cy - 2.2);
            g.lineTo(x1 + d * 2.6, cy);
            g.lineTo(x1, cy + 2.2);
            g.lineTo(x1 - d * 2.6, cy);
            g.closePath();
            g.fill();
            g.globalAlpha(1.0);
        }
    }

    void drawSelector(Canvas& g) {
        const int at = space.index();
        const Array<const char*, 3> names = {"SALOON", "PARLOR", "DRY"};
        const double y = kSelTop;
        // The brass rail the pills sit in.
        brassPlate(g, pillX[0] - 6.0, y - 5.0, pillX[2] + kSelW - pillX[0] + 12.0, kSelH + 10.0,
                   (kSelH + 10.0) * 0.5, 6101);
        for (int j = 0; j < 3; ++j) {
            const double x = pillX[j];
            const bool on = j == at;
            const bool hot = j == hotPill;
            if (on) {
                glow(g, x + kSelW * 0.5, y + kSelH * 0.5, 40.0, kAmber, 0.22, 16);
                g.linearGradient(0, y, 0, y + kSelH, 0xfff4d8, 0xe8b45e);
            } else {
                g.linearGradient(0, y, 0, y + kSelH, 0x1c1108, 0x2e1d10);
            }
            g.beginPath();
            g.roundRect(x, y, kSelW, kSelH, kSelH * 0.5);
            g.fill();
            g.strokeStyle(hot ? kAmber : (on ? 0x8a5a1c : 0x120904));
            g.lineWidth(hot ? 1.4 : 0.9);
            g.stroke();
            if (on) {
                g.fillStyle(0xffffff);
                g.globalAlpha(0.55);
                g.beginPath();
                g.roundRect(x + 6.0, y + 2.0, kSelW - 12.0, 5.0, 2.5);
                g.fill();
                g.globalAlpha(1.0);
            } else {
                g.fillStyle(0x000000);
                g.globalAlpha(0.5);
                g.fillRect(x + kSelH * 0.5, y + 1.0, kSelW - kSelH, 1.0);
                g.globalAlpha(1.0);
            }
            g.boldFont(8.5);
            g.textAlign(TextAlign::Center);
            g.textBaseline(TextBaseline::Middle);
            g.fillStyle(on ? 0x2a1606 : (hot ? kGoldLit : 0xc9ad74));
            g.fillText(names[j], x + kSelW * 0.5, y + kSelH * 0.5 + 0.5);
        }
    }

    // Gilt ticks from 7 to 5 o'clock, a fluted cast-brass bezel gone dull
    // with age, a dark oiled-bronze cap and its ivory pointer.
    void drawKnob(Canvas& g, int k) {
        const double x = knobX[k], y = knobY[k], r = knobR[k];
        const bool hot = k == hotKnob || (dragging == 1 && k == dragKnob);
        const double fade = knobActive(k) ? 1.0 : 0.36;
        const double start = 0.75 * pi, sweep = 1.5 * pi;
        const double v = clamp(knobNorm(k), 0.0, 1.0);
        // Ticks, and a faint gilt arc to the value.
        g.lineCap(LineCap::Round);
        for (int t = 0; t <= 10; ++t) {
            const double a = start + sweep * t / 10.0;
            const bool longTick = t == 0 || t == 10 || (t == 5 && knobBipolar(k));
            const double r0 = r + 4.0;
            const double r1 = r + (longTick ? 9.5 : 7.0);
            g.strokeStyle(kGold);
            g.globalAlpha((longTick ? 0.85 : 0.55) * fade);
            g.lineWidth(longTick ? 1.5 : 1.0);
            g.beginPath();
            g.moveTo(x + cos(a) * r0, y + sin(a) * r0);
            g.lineTo(x + cos(a) * r1, y + sin(a) * r1);
            g.stroke();
        }
        const double from = knobBipolar(k) ? start + 0.5 * sweep : start;
        const double to = start + sweep * v;
        if (abs(to - from) > 0.01) {
            g.strokeStyle(hot ? kAmber : 0xd9a650);
            g.globalAlpha((hot ? 0.9 : 0.55) * fade);
            g.lineWidth(1.6);
            g.beginPath();
            g.arc(x, y, r + 4.0, min(from, to), max(from, to));
            g.stroke();
        }
        // Its shadow on the panel.
        g.fillStyle(0x000000);
        g.globalAlpha(0.3 * fade);
        g.beginPath();
        g.circle(x + 1.8, y + 3.6, r + 1.8);
        g.fill();
        g.globalAlpha(0.4 * fade);
        g.beginPath();
        g.circle(x + 0.8, y + 1.6, r + 0.6);
        g.fill();
        // The bezel: flutes of cast brass, lit from above left.
        g.globalAlpha(fade);
        const int n = 36;
        for (int j = 0; j < n; ++j) {
            const double a0 = twoPi * j / n;
            const double a1 = twoPi * (j + 1) / n + 0.02;
            const double am = 0.5 * (a0 + a1);
            double lum = 0.5 + 0.26 * cos(2.0 * (am + 0.95)) - 0.24 * sin(am);
            if ((j & 1) != 0) lum -= 0.13;
            g.fillStyle(mixColour(0x4a3210, 0xf6dc94, lum));
            g.beginPath();
            g.moveTo(x, y);
            g.arc(x, y, r, a0, a1);
            g.closePath();
            g.fill();
        }
        // Tarnish in the flutes.
        g.fillStyle(0x2e2a12);
        g.globalAlpha(0.28 * fade);
        g.beginPath();
        for (int i = 0; i < 14; ++i) {
            const double a = twoPi * grainAt(k * 31 + i);
            const double rr = r * (0.7 + 0.25 * grainAt(k * 37 + i + 5));
            g.ellipse(x + cos(a) * rr, y + sin(a) * rr, 1.2 + 2.0 * grainAt(k * 41 + i), 0.9);
        }
        g.fill();
        // The rim.
        g.globalAlpha(fade);
        g.strokeStyle(0x2a1c08);
        g.lineWidth(0.9);
        g.beginPath();
        g.circle(x, y, r);
        g.stroke();
        g.strokeStyle(0xfff0c0);
        g.globalAlpha(0.55 * fade);
        g.lineWidth(1.0);
        g.beginPath();
        g.arc(x, y, r - 1.0, 1.05 * pi, 1.9 * pi);
        g.stroke();
        // The cap: its shadow, a brass collar, the bronze dome.
        const double rc = r * 0.64;
        g.fillStyle(0x000000);
        g.globalAlpha(0.5 * fade);
        g.beginPath();
        g.circle(x + 0.6, y + 1.5, rc + 1.4);
        g.fill();
        g.globalAlpha(fade);
        g.linearGradient(x - rc, y - rc, x + rc, y + rc, 0xe8c87c, 0x4e3610);
        g.beginPath();
        g.circle(x, y, rc + 0.8);
        g.fill();
        g.radialGradient(x - rc * 0.32, y - rc * 0.38, 0.5, rc * 1.15, 0x6e4c2a, 0x160c05);
        g.beginPath();
        g.circle(x, y, rc - 0.6);
        g.fill();
        g.fillStyle(0xffe6b0);
        g.globalAlpha(0.16 * fade);
        g.beginPath();
        g.ellipse(x - rc * 0.2, y - rc * 0.42, rc * 0.46, rc * 0.2);
        g.fill();
        // The pointer: ivory, edged dark across the brass.
        const double a = start + sweep * v;
        const double ca = cos(a), sa = sin(a);
        g.globalAlpha(fade);
        g.strokeStyle(0x0c0702);
        g.lineWidth(3.6);
        g.beginPath();
        g.moveTo(x + ca * rc * 0.3, y + sa * rc * 0.3);
        g.lineTo(x + ca * (r - 1.6), y + sa * (r - 1.6));
        g.stroke();
        g.strokeStyle(0xf6ead0);
        g.lineWidth(1.8);
        g.beginPath();
        g.moveTo(x + ca * rc * 0.3, y + sa * rc * 0.3);
        g.lineTo(x + ca * (r - 2.0), y + sa * (r - 2.0));
        g.stroke();
        if (hot) {
            g.strokeStyle(kAmber);
            g.globalAlpha(0.9);
            g.lineWidth(1.5);
            g.beginPath();
            g.circle(x, y, r + 1.8);
            g.stroke();
            glow(g, x, y, r + 16.0, kAmber, 0.12, 8);
        }
        // The name, in gold leaf.
        g.globalAlpha(fade);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        g.fillStyle(0x000000);
        g.globalAlpha(0.6 * fade);
        knobLabel(g, k, x + 0.5, y + r + 15.9);
        g.globalAlpha(fade);
        g.fillStyle(hot ? kGoldLit : kGold);
        knobLabel(g, k, x, y + r + 15.0);
        g.globalAlpha(1.0);
        g.lineCap(LineCap::Butt);
    }

    // --- The felt, the cheeks, the keys and the key slip -------------------------------------

    void drawFelt(Canvas& g) {
        const double y = kFeltTop, x = kKeysLeft, w = kKeysRight - kKeysLeft;
        g.linearGradient(0, y, 0, y + 4, 0x5e0c0c, 0xa3201c);
        g.fillRect(x, y, w, 4);
        g.linearGradient(0, y + 4, 0, y + 8, 0xa3201c, 0x4e0a0a);
        g.fillRect(x, y + 4, w, 4);
        const int count = 900;
        g.fillStyle(0xff8a70);
        g.globalAlpha(0.12);
        g.beginPath();
        for (int i = 0; i < count; ++i)
            g.rect(x + grainAt(i + 20011) * w, y + 0.5 + grainAt(i + 23011) * 7, 1.6, 0.6);
        g.fill();
        g.fillStyle(0x200202);
        g.globalAlpha(0.3);
        g.beginPath();
        for (int i = 0; i < count; ++i)
            g.rect(x + grainAt(i + 27011) * w, y + 0.5 + grainAt(i + 29011) * 7, 1.4, 0.6);
        g.fill();
        g.globalAlpha(1.0);
        // Candlelight on the felt above each sounding key.
        for (int k = 0; k < kKeys; ++k) {
            const double lv = keyLevel(k);
            if (lv <= 0.0) continue;
            g.fillStyle(kAmber);
            g.globalAlpha(0.15 + 0.35 * lv);
            g.fillRect(keyL[k] + 1.0, y + 1.0, keyR[k] - keyL[k] - 2.0, 6.0);
        }
        g.globalAlpha(1.0);
    }

    void drawCheeks(Canvas& g) {
        // The arms either side of the keys, standing a little proud.
        for (int side = 0; side < 2; ++side) {
            const double x0 = side == 0 ? kCaseLeft - 6.0 : kKeysRight;
            const double w =
                side == 0 ? kKeysLeft - kCaseLeft + 6.0 : kCaseRight - kKeysRight + 6.0;
            const double top = kFallTop + 12.0;
            g.fillStyle(0x000000);
            g.globalAlpha(0.45);
            g.beginPath();
            g.roundRect(x0 - 1.0, top - 1.0, w + 2.0, kEdH - top + 2.0, 5.0);
            g.fill();
            g.globalAlpha(1.0);
            g.save();
            g.beginPath();
            g.roundRect(x0, top, w, kEdH - top, 5.0);
            g.clip(x0, top, w, kEdH - top);
            woodUp(g, x0, top, w, kEdH - top, 7101 + side * 41, 0x684428, 0x3a2414);
            g.restore();
            // Its rounded top and the edge the light finds.
            g.linearGradient(0, top, 0, top + 10.0, 0x8a6040, 0x4a2e18);
            g.beginPath();
            g.roundRect(x0, top, w, 10.0, 5.0);
            g.fill();
            g.fillStyle(0xffd9a0);
            g.globalAlpha(0.3);
            g.fillRect(x0 + 3.0, top + 1.0, w - 6.0, 1.0);
            g.globalAlpha(side == 0 ? 0.12 : 0.05);
            g.fillRect(side == 0 ? x0 + 1.0 : x0 + w - 2.0, top + 4.0, 1.0, kEdH - top - 4.0);
            g.fillStyle(0x000000);
            g.globalAlpha(0.4);
            g.fillRect(side == 0 ? x0 + w - 1.2 : x0, top + 4.0, 1.2, kEdH - top - 4.0);
            g.globalAlpha(1.0);
            wear(g, x0, top, w, kEdH - top, 7201 + side * 13, 18);
        }
    }

    void drawKeySlip(Canvas& g) {
        const double x = kKeysLeft, w = kKeysRight - kKeysLeft;
        wood(g, x, kKeysBottom, w, kSlipBottom - kKeysBottom, 8101, 0x7a5232, 0x3a2414);
        g.fillStyle(0xffd9a0);
        g.globalAlpha(0.3);
        g.fillRect(x, kKeysBottom + 1.0, w, 1.0);
        g.fillStyle(0x000000);
        g.globalAlpha(0.6);
        g.fillRect(x, kKeysBottom, w, 1.0);
        g.globalAlpha(1.0);
        wear(g, x, kKeysBottom, w, kSlipBottom - kKeysBottom, 8201, 60);
        // Below it, the case falls away into shadow.
        g.linearGradient(0, kSlipBottom, 0, kEdH, 0x24150a, 0x0e0804);
        g.fillRect(kCaseLeft, kSlipBottom, kCaseRight - kCaseLeft, kEdH - kSlipBottom);
        g.fillStyle(0x000000);
        g.globalAlpha(0.5);
        g.fillRect(x, kSlipBottom, w, 1.5);
        g.globalAlpha(1.0);
    }

    void drawKeys(Canvas& g) {
        const double top = kKeysTop, bottom = kKeysBottom;
        g.fillStyle(0x2b2117);
        g.fillRect(kKeysLeft, top, kKeysRight - kKeysLeft, bottom - top);
        for (int k = 0; k < kKeys; ++k)
            if (!keyBlack[k]) drawWhiteKey(g, k);
        // The felt's shadow across the tops of the keys.
        g.fillStyle(0x1a0405);
        for (int i = 0; i < 8; ++i) {
            g.globalAlpha(0.32 * (1.0 - i / 8.0));
            g.fillRect(kKeysLeft, top + i, kKeysRight - kKeysLeft, 1);
        }
        // The black keys' cast shadows, then the keys.
        g.fillStyle(0x000000);
        for (int k = 0; k < kKeys; ++k) {
            if (!keyBlack[k]) continue;
            g.globalAlpha(0.18);
            g.fillRect(keyL[k] + 1.5, top, keyR[k] - keyL[k] + 3.5, kBlackLength + 5);
            g.globalAlpha(0.22);
            g.fillRect(keyL[k] + 1, top, keyR[k] - keyL[k] + 1.5, kBlackLength + 2);
        }
        g.globalAlpha(1.0);
        for (int k = 0; k < kKeys; ++k)
            if (keyBlack[k]) drawBlackKey(g, k);
        // The cheeks' shadows over the end keys.
        g.fillStyle(0x000000);
        for (int i = 0; i < 4; ++i) {
            g.globalAlpha(0.3 - 0.07 * i);
            g.fillRect(kKeysLeft + i, top, 1, bottom - top);
            g.fillRect(kKeysRight - 1 - i, top, 1, bottom - top);
        }
        g.globalAlpha(1.0);
    }

    double keyLevel(int k) const {
        double lv = activeKeys[k];
        if (k == heldKey) lv = 1.0;
        return lv > 0.01 ? clamp(lv, 0.0, 1.0) : 0.0;
    }

    void drawWhiteKey(Canvas& g, int k) {
        const double top = kKeysTop, bottom = kKeysBottom;
        const double x = keyL[k] + 0.6, w = keyR[k] - keyL[k] - 1.2;
        const double lv = keyLevel(k);
        const bool down = lv > 0.0;
        const double lipTop = down ? bottom - 6.0 : bottom - 10.0;
        // Each ivory yellowed its own way.
        const double age0 = grainAt(k * 7 + 3);
        const int ivory = mixColour(0xf0e2c0, 0xdcc596, 0.2 + 0.65 * age0);
        const int ivoryLow = mixColour(ivory, 0xc9b282, 0.45);
        g.linearGradient(0, top, 0, lipTop, down ? mixColour(ivory, 0xb89a6a, 0.12) : ivory,
                         down ? mixColour(ivoryLow, 0x9a7e52, 0.12) : ivoryLow);
        g.fillRect(x, top, w, lipTop - top);
        // The ivory's fine grain, and the seam between head and tail.
        g.fillStyle(0x8a6e40);
        g.globalAlpha(0.06);
        g.beginPath();
        for (int i = 0; i < 4; ++i)
            g.rect(x + 1.5 + (w - 3.0) * grainAt(k * 11 + i), top + 4.0, 0.6, lipTop - top - 8.0);
        g.fill();
        g.globalAlpha(0.18);
        g.fillRect(x, top + kBlackLength + 7.0, w, 0.7);
        g.globalAlpha(1.0);
        // The front lip, a little rounded.
        g.linearGradient(0, lipTop, 0, bottom, down ? ivoryLow : ivory, 0xa8936a);
        g.beginPath();
        g.roundRect(x, lipTop, w, bottom - lipTop - 0.5, 1.8);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(down ? 0.25 : 0.6);
        g.fillRect(x + 0.5, lipTop, w - 1, 0.8);
        g.globalAlpha(1.0);
        if (down) {
            g.fillStyle(0x000000);
            g.globalAlpha(0.2);
            g.fillRect(x, top, 1.2, lipTop - top);
            g.fillRect(x + w - 1.2, top, 1.2, lipTop - top);
            g.linearGradient(0, top, 0, bottom, 0xff9a2e, 0xffd27a);
            g.globalAlpha(0.14 + 0.32 * lv);
            g.fillRect(x, top, w, bottom - top - 0.5);
            g.globalAlpha(1.0);
        } else {
            g.fillStyle(0xffffff);
            g.globalAlpha(0.4);
            g.fillRect(x + 0.4, top, 0.8, lipTop - top);
            g.globalAlpha(1.0);
        }
        const int note = kLowKey + k;
        if (note % 12 == 0 && note >= 24 && note <= 96) {
            g.fillStyle(down ? 0x7a5a2a : 0x9c8458);
            g.font(7);
            g.textAlign(TextAlign::Center);
            g.textBaseline(TextBaseline::Middle);
            g.fillText(format("C%d", idiv(note, 12) - 1), x + w * 0.5, lipTop - 8.0);
        }
    }

    void drawBlackKey(Canvas& g, int k) {
        const double top = kKeysTop;
        const double x = keyL[k], w = keyR[k] - keyL[k];
        const double lv = keyLevel(k);
        const bool down = lv > 0.0;
        const double end = top + kBlackLength;
        const double faceEnd = down ? end - 3.5 : end - 8.0;
        g.fillStyle(0x0a0705);
        g.beginPath();
        g.roundRect(x, top - 2, w, kBlackLength + 2, 1.6);
        g.fill();
        // Matte ebony, worn paler where fingers land.
        g.linearGradient(0, top, 0, faceEnd, down ? 0x15100c : 0x1a140f,
                         down ? 0x2a211a : 0x3a2e24);
        g.beginPath();
        g.roundRect(x + 1.4, top, w - 2.8, faceEnd - top, 1.2);
        g.fill();
        g.fillStyle(0x8a7258);
        g.globalAlpha(0.08 + 0.06 * grainAt(k * 23));
        g.beginPath();
        g.ellipse(x + w * 0.5, faceEnd - 16.0, w * 0.26, 10.0);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, faceEnd, 0, end, 0x4a3c30, 0x0c0806);
        g.beginPath();
        g.roundRect(x + 0.8, faceEnd, w - 1.6, end - faceEnd - 0.6, 1.4);
        g.fill();
        g.fillStyle(0xffe8c8);
        g.globalAlpha(down ? 0.06 : 0.12);
        g.fillRect(x + 1.6, top + 4, 0.8, faceEnd - top - 6);
        g.globalAlpha(down ? 0.1 : 0.22);
        g.fillRect(x + 2, faceEnd - 1.2, w - 4, 0.8);
        if (down) {
            g.fillStyle(kAmber);
            g.globalAlpha(0.1 + 0.25 * lv);
            g.fillRect(x + 1.4, top, w - 2.8, faceEnd - top);
        }
        g.globalAlpha(1.0);
    }

    // The room's own dimness, a little more away from the candle.
    void drawVignette(Canvas& g) {
        g.fillStyle(0x000000);
        for (int i = 0; i < 14; ++i) {
            g.globalAlpha(0.022);
            g.fillRect(0, 0, 3.0 + i * 3.2, kEdH);
            g.globalAlpha(0.012);
            g.fillRect(kEdW - 2.0 - i * 2.0, 0, 2.0 + i * 2.0, kEdH);
            g.globalAlpha(0.02);
            g.fillRect(0, kEdH - 2.0 - i * 1.6, kEdW, 2.0 + i * 1.6);
        }
        g.globalAlpha(1.0);
    }

    void draw(Canvas& g) {
        layoutKeys();
        ++flicker;
        if (flicker > 100000) flicker = 0;
        drawWallpaper(g);
        drawCabinet(g);
        drawPlaque(g);
        drawCandle(g);
        drawNameplate(g);
        drawSelector(g);
        for (int k = 0; k < kKnobs; ++k) drawKnob(g, k);
        drawFelt(g);
        drawKeys(g);
        drawKeySlip(g);
        drawCheeks(g);
        drawVignette(g);
    }

    // --- The pointer ----------------------------------------------------------------------

    void pointer(const Pointer& p) {
        layoutKeys();
        const PointerAction act = p.action();
        const double fine = p.shift() ? 0.2 : 1.0;
        if (act == PointerAction::Leave) {
            hotKnob = -1;
            hotPill = -1;
            hotKey = -1;
            return;
        }
        if (act == PointerAction::Move) {
            hover(p);
            return;
        }
        if (act == PointerAction::Press) {
            pressed(p);
            return;
        }
        if (act == PointerAction::Drag) {
            if (dragging == 1) {
                knobPos = clamp(knobPos - p.dy() * fine / 200.0, 0.0, 1.0);
                knobSet(dragKnob, 1, knobPos);
            } else if (dragging == 2) {
                const int k = keyAt(p.x(), p.y());
                if (k != heldKey) {
                    if (heldKey >= 0) playNote(kLowKey + heldKey, 0.0, false);
                    heldKey = k;
                    if (k >= 0) {
                        heldVelocity = keyVelocity(k, p.y());
                        playNote(kLowKey + k, heldVelocity, true);
                    }
                }
            }
            return;
        }
        if (act == PointerAction::Release) {
            if (dragging == 2 && heldKey >= 0) playNote(kLowKey + heldKey, 0.0, false);
            dragging = 0;
            dragKnob = -1;
            heldKey = -1;
            hover(p);
            return;
        }
        if (act == PointerAction::Wheel) {
            const int k = knobAt(p.x(), p.y());
            if (k >= 0) knobSet(k, 1, knobNorm(k) + p.wheel() * 0.025 * fine);
        }
    }

    void hover(const Pointer& p) {
        const double x = p.x(), y = p.y();
        hotKnob = knobAt(x, y);
        hotPill = pillAt(x, y);
        hotKey = keyAt(x, y);
    }

    void pressed(const Pointer& p) {
        const double x = p.x(), y = p.y();
        hover(p);
        const int k = knobAt(x, y);
        if (k >= 0) {
            if (p.doubleClick()) {
                knobSet(k, 2, 0.0);
                return;
            }
            dragging = 1;
            dragKnob = k;
            knobPos = knobNorm(k);
            hotKnob = k;
            return;
        }
        const int j = pillAt(x, y);
        if (j >= 0) {
            space.edit(j);
            return;
        }
        const int key = keyAt(x, y);
        if (key >= 0) {
            heldKey = key;
            heldVelocity = keyVelocity(key, y);
            playNote(kLowKey + key, heldVelocity, true);
            dragging = 2;
        }
    }
};
