// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Spruce, a modern concert grand piano synthesized from physics, with no
// samples and no impulse responses. Each note is a bank of decaying
// partials at the stiff string's inharmonic frequencies. The lowest are
// played once per unison string, a cent or two apart, so the strings beat
// gently against each other, and a fast "prompt" share of each partial dies
// away before the long aftersound (the double decay of coupled unisons).
// The hammer's felt hardens with the strike: the harder it lands, the
// further up the spectrum its excitation reaches, as a power-law roll-off
// whose corner sweeps by more than four octaves from the softest touch to
// the hardest. Around the strings: the action's thump and the keys' release
// thud, the undamped top strings ringing under every note (the duplex
// shimmer), the open harp blooming under the pedal, the lid, a spaced
// stereo pair close over the strings, and a studio, a concert hall or a
// close room.
//
// The numbers below are fits to measurements of a modern concert grand
// recorded with a spaced stereo pair, at sixteen strike strengths: its
// tuning (a smooth Railsback stretch and about 1.8 cents of scatter per
// key), the inharmonicity, the unison strings' split, the level and the
// brightening of each strike strength by key, the attack spectrum of the
// hardest strike by key and partial, the two-stage decays, the direct and
// sustained level difference between the microphones, the treble's arrival
// at the right microphone first, the knock, the release noise, the
// sympathetic strings, and the room's reflections and decay.
//
// A voice, per sample: every partial is a complex phasor z <- z * r e^(jw),
// a rotation and a decay in one multiply, with no sine call per sample. Its
// imaginary part is the partial's sound at the left microphone. The
// phasors are split into two groups: the first reaches the right
// microphone in phase (most partials below 250 Hz, where the pair is
// correlated), the second a quarter-turn or so apart (most partials above,
// where a spaced pair hears the strings almost uncorrelated). The hammer's
// contact is a raised-cosine rise, the dampers two gains falling at their
// own rates, and the voice's pan moves from the direct sound's toward the
// sustain's in the first tens of milliseconds. Partials too quiet to hear
// are dropped as they fall.

constexpr int kVoices = 32;
constexpr int kTick = 32;        // frames between a voice's control updates
constexpr int kHalf = 56;        // phasors in each of a voice's two groups
constexpr int kLowKey = 21;      // A0
constexpr int kKeys = 88;        // A0..C8
constexpr int kAnchors = 30;     // the measured keys, A0 + 3 j
constexpr int kLayers = 16;      // the measured strike strengths
constexpr int kSpecN = 40;       // partials in the measured spectrum
constexpr int kMaxPartial = 80;  // partials a note may have
constexpr int kBudget = 1200;    // phasors across the voices before quiet ones are trimmed sooner
constexpr int kHarp = 12;        // the open harp's strings (C2..B2)
constexpr int kDuplex = 16;      // the undamped top strings' resonances
constexpr int kLines = 8;        // the room's feedback lines
constexpr int kTaps = 12;        // its early reflections, per side
constexpr int kUndamped = 89;    // F6: the lowest key without a damper
constexpr double kOut = 0.21;    // a key's hardest strike at the output (its partials' energy)
constexpr double kOutTrimDb = -6.0;  // output trim to match the other stock instruments
constexpr double kLn10Over20 = 0.11512925464970229;
constexpr double kChord = 0.708;  // the action's level, -3 dB, for chords as for single notes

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
    Array<Ph, kHalf> pa;  // in phase at the right microphone
    Array<Ph, kHalf> pb;  // turned at the right microphone
    int na = 0;
    int nb = 0;
    bool active = false;
    bool released = false;
    bool choked = false;
    bool hfDamped = false;  // the dampers' faster fall of the upper partials is applied
    int key = 60;
    int idx = 39;
    int tick = 0;
    int n = 0;           // samples since the strike
    int relN = 0;        // samples since the key came up
    int chokeN = 0;      // samples since it was struck again
    int rampN = 1;       // the hammer's contact, samples
    int delayL = 0;      // the left microphone's later arrival, samples
    double bend0 = 1.0;  // the pitch bend (and tuning expression) at the strike
    double eps = 0.0;    // the pitch change applied to the phasors' steps
    double gain = 0.0;   // its output level
    double expr = 1.0;   // the note's volume expression
    double d1 = 1.0;     // the damper's two shares: the fast fall and the residual
    double d2 = 0.0;
    double mul1 = 1.0;
    double mul2 = 1.0;
    double chokeG = 1.0;
    double chokeMul = 1.0;
    double drift1 = 0.0;  // the vintage drift's two phases and rates (radians a tick)
    double drift2 = 0.0;
    double driftStep1 = 0.0;
    double driftStep2 = 0.0;
    // Pan: the gains of the two groups, now and their steps a sample.
    double gal = 1.0;
    double gar = 1.0;
    double gbl = 1.0;
    double gbr = 1.0;
    double dgal = 0.0;
    double dgar = 0.0;
    double dgbl = 0.0;
    double dgbr = 0.0;
    double rotC = 0.0;  // the second group's turn at the right microphone
    double rotS = 1.0;
    double ildDirect = 0.0;  // dB, L over R
    double ildSustain = 0.0;
    double ildMix = 1.0;  // the direct sound's share, falling
    double ildFall = 0.99;
    // The action: a band of noise and a low thump through the body, and a
    // felt tick past it.
    double knockAmp = 0.0;
    double knockMul = 1.0;
    double knockRise = 0.0;
    double knockRiseK = 1.0;
    double thumpRe = 0.0;
    double thumpIm = 0.0;
    double thumpC = 1.0;
    double thumpS = 0.0;
    double tickAmp = 0.0;
    double tickMul = 1.0;
    double tickLast = 0.0;
    double panL = 1.0;  // the action's pan
    double panR = 1.0;
    // The key's release thud: two humps of low noise.
    double thudAmp = 0.0;
    double thudE1 = 0.0;
    double thudE2 = 0.0;
    double thudK1 = 1.0;
    double thudK2 = 1.0;
    int thudN = 0;
    int thudLen = 0;
    int thudGap = 0;
    double level = 0.0;     // its loudness against full scale, 0..1, for the editor
    double cullThr = 1e-5;  // output-level threshold for culling quiet partials
    int histPos = 0;        // where its own last output goes (for a stolen voice's tail)
};

struct Spruce : Instrument {
    static constexpr Info info = {
        .name = "Spruce",
        .id = "com.suppleaudio.spruce",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Modern concert grand piano: a synthesized concert grand with sixteen strike "
            "strengths of hammer-felt brightening, stretched tuning, stiff-string partials, "
            "beating unisons, duplex and sympathetic strings, lid, a spaced stereo pair, and a "
            "studio, concert hall or close room.",
        .features = {"synthesizer"},
        .voices = kVoices};

    // --- Piano --------------------------------------------------------------------------

    Param lid = percent("Lid", 100, 0, 100)
                    .in("Piano")
                    .help(
                        "The lid: 100% fully open as measured, 50% on the half stick, 0% closed "
                        "(darker, narrower and closer).");
    Param hammer = percent("Hammer", 50, 0, 100)
                       .in("Piano")
                       .help(
                           "The hammers' felt: 50% is the measured concert voicing, lower soft "
                           "and intimate, higher hard and bright.");
    Param dynamics = percent("Dynamics", 100, 0, 200)
                         .in("Piano")
                         .help(
                             "The range from the softest strike to the hardest: 100% as "
                             "measured, 150% an expressive concert range, 0% every strike as "
                             "loud.");
    Param tone = decibels("Tone", -6, 6, 0)
                     .in("Piano")
                     .help(
                         "A tilt around 800 Hz for each new note: positive lifts the upper "
                         "partials, negative darkens them.");
    Param damper = percent("Damper", 100, 40, 200)
                       .in("Piano")
                       .help(
                           "How long the felt dampers take to silence a released key: 100% as "
                           "measured, lower tighter, higher longer. Keys from F6 up have none.");
    Param action = percent("Action", 100, 0, 200)
                       .in("Piano")
                       .help(
                           "The action's sounds: the hammer and keybed's thump at the strike "
                           "and the key's thud as it comes up, 100% as measured.");

    // --- Strings ------------------------------------------------------------------------

    Param unison = percent("Unison", 100, 0, 250)
                       .in("Strings")
                       .help(
                           "How far each key's unison strings stray from each other: 0% one "
                           "pitch, 100% the measured concert tuning, more a lusher chorus.");
    Param sympathetic = percent("Sympathetic", 50, 0, 100)
                            .in("Strings")
                            .help(
                                "The open strings ringing along while several notes sound "
                                "undamped, as under the sustain pedal.");
    Param duplex = percent("Duplex", 50, 0, 100)
                       .in("Strings")
                       .help(
                           "The undamped top strings' shimmer under every note: 50% as "
                           "measured.");
    Param character = percent("Character", 100, 0, 300)
                          .in("Strings")
                          .help(
                              "Each key's own tuning scatter: 0% exact, 100% the measured "
                              "concert grand, up to 300% with a slow vintage drift above 150%.");
    Param stretch = percent("Stretch", 100, 0, 150)
                        .in("Strings")
                        .help(
                            "The tuning's stretch: 0% equal temperament, 100% the measured "
                            "concert stretch (flat bass, sharp treble).");

    // --- Space --------------------------------------------------------------------------

    Param space = choice("Space", {"Studio", "Concert Hall", "Close", "Dry"}, 0)
                      .keys({"studio", "hall", "close", "dry"})
                      .in("Space")
                      .help(
                          "Where the piano stands: the measured studio, a concert hall, a "
                          "close and drier room, or no room at all.");
    Param spaceMix = percent("Space Mix", 100, 0, 150)
                         .smoothed(20)
                         .activeUnless(space, {"dry"})
                         .in("Space")
                         .help("The room against the piano: 100% as measured.");
    Param spaceDecay = percent("Space Decay", 100, 50, 200)
                           .activeUnless(space, {"dry"})
                           .in("Space")
                           .help("How long the room rings, against its own decay.");
    Param width = percent("Width", 100, 0, 150)
                      .smoothed(20)
                      .in("Space")
                      .help(
                          "The stereo width of the spaced pair: 0% is mono, 100% the measured "
                          "pair.");
    Param volume = decibels("Volume", -48, 12, 0)
                       .smoothed(20)
                       .offAtMin()
                       .in("Space")
                       .help("The output level.");

    // --- What an editor shows ---------------------------------------------------------------

    SharedArray<float, 88> activeKeys;  // A0..C8: each key's level, 0..1
    Shared<double> outLevel;            // the output's peak, dB, falling back
    Shared<double> harpLevel;           // the sympathetic and duplex strings' energy, 0..1

    // --- The measured curves, at the anchors A0, C1, D#1 ... A7, C8 -----------------------------

    // The measured Railsback stretch, cents re 12-TET A440, at the anchors
    Array<double, 30> stretchAt = {-25.14, -20.34, -15.24, -11.10, -8.29, -6.48, -5.16, -4.14,
                                   -3.55,  -3.38,  -3.24,  -2.74,  -1.97, -1.27, -0.70, 0.06,
                                   1.16,   2.34,   3.31,   4.21,   5.45,  7.33,  9.79,  12.46,
                                   14.96,  17.47,  20.98,  27.14,  37.64, 53.65};
    // Each key's own tuning scatter, cents (measured where sampled, seeded elsewhere; 1.8 c rms)
    Array<double, 88> scatter = {
        1.27,  -0.80, -0.62, -3.37, 0.96,  -3.75, 0.88,  -2.05, 2.03,  0.52,  -0.81, 2.76,  2.12,
        -1.71, -0.02, -2.09, -0.86, 0.25,  -0.46, -0.28, 0.46,  0.27,  -0.35, 1.16,  1.75,  2.75,
        -1.99, -1.29, 1.84,  1.80,  0.32,  -1.00, 1.16,  -1.94, -2.81, 0.26,  1.56,  0.47,  -1.05,
        0.46,  -2.09, 2.22,  0.46,  3.30,  1.11,  -2.14, 2.35,  -2.50, 0.01,  -1.26, 1.88,  2.19,
        4.30,  -2.80, -0.26, -0.20, -0.13, -1.24, -0.72, 0.25,  0.86,  0.50,  -1.62, -0.26, -0.40,
        0.81,  -2.37, 0.63,  0.31,  3.62,  0.00,  5.00,  -0.95, -5.00, 4.51,  2.35,  -0.46, -0.15,
        -5.00, 1.05,  -0.64, -0.58, 4.58,  1.07,  0.55,  -1.51, -0.68, -4.75};
    // Inharmonicity B x 1e4 at the anchors
    Array<double, 30> inharmAt = {2.232,  1.616,  1.228,  1.005,   0.890,   0.819,  0.765,  0.753,
                                  0.828,  1.011,  1.299,  1.688,   2.202,   2.884,  3.788,  4.955,
                                  6.427,  8.337,  10.910, 14.340,  18.790,  24.540, 31.190, 36.020,
                                  37.720, 42.390, 60.850, 104.500, 160.500, 168.300};
    // Unison split between the strings, cents, at the anchors
    Array<double, 30> splitAt = {3.89, 3.55, 3.16, 2.89, 2.74, 2.64, 2.46, 2.19, 1.87, 1.57,
                                 1.34, 1.18, 1.08, 1.04, 1.05, 1.11, 1.24, 1.46, 1.71, 1.95,
                                 2.11, 2.17, 2.20, 2.30, 2.47, 2.73, 3.06, 3.51, 4.15, 5.05};
    // The low partials' level by layer re layer 16, dB ([anchor][layer 1..16])
    Array<double, 480> levelAt = {
        -20.4, -15.0, -12.0, -10.4, -8.8,  -8.4,  -7.1,  -6.4,  -6.0,  -5.7,  -4.4,  -3.7,  -3.0,
        -2.4,  -1.3,  0.0,   -13.7, -9.8,  -8.7,  -7.8,  -7.5,  -7.2,  -6.9,  -6.5,  -5.6,  -5.3,
        -4.7,  -3.6,  -2.6,  -1.9,  -1.0,  0.0,   -12.0, -11.7, -10.4, -9.8,  -8.0,  -7.7,  -7.4,
        -5.7,  -5.4,  -5.1,  -4.8,  -4.2,  -3.1,  -2.0,  -0.9,  0.0,   -19.3, -13.0, -10.2, -8.4,
        -6.7,  -6.4,  -5.8,  -5.3,  -5.0,  -4.7,  -4.4,  -3.8,  -3.0,  -2.2,  -1.4,  0.0,   -16.5,
        -11.2, -9.4,  -8.3,  -7.4,  -7.1,  -6.8,  -6.5,  -6.2,  -5.9,  -5.0,  -4.1,  -3.2,  -2.1,
        -0.9,  0.0,   -23.0, -16.1, -12.3, -10.9, -9.7,  -9.2,  -8.5,  -7.7,  -7.0,  -6.1,  -5.1,
        -4.3,  -3.3,  -2.2,  -0.9,  0.0,   -10.0, -7.6,  -7.3,  -6.7,  -6.4,  -6.1,  -5.8,  -5.5,
        -5.2,  -4.9,  -4.6,  -4.1,  -2.9,  -2.2,  -1.2,  0.0,   -19.7, -14.6, -11.8, -10.5, -9.8,
        -9.1,  -8.0,  -7.3,  -6.9,  -6.1,  -5.2,  -4.7,  -3.5,  -2.6,  -1.1,  0.0,   -16.9, -12.9,
        -11.3, -9.9,  -9.4,  -9.1,  -8.5,  -7.9,  -7.6,  -6.8,  -5.9,  -4.8,  -3.1,  -2.6,  -1.4,
        0.0,   -18.8, -14.5, -12.2, -10.5, -9.7,  -9.3,  -8.8,  -7.5,  -6.6,  -6.2,  -5.8,  -5.3,
        -4.1,  -3.0,  -1.2,  0.0,   -13.8, -10.9, -9.7,  -7.8,  -7.5,  -7.2,  -6.9,  -6.4,  -5.9,
        -5.6,  -5.3,  -4.6,  -3.3,  -2.6,  -1.3,  0.0,   -12.6, -10.9, -10.6, -9.8,  -9.5,  -8.3,
        -7.8,  -7.5,  -7.2,  -6.9,  -6.1,  -5.8,  -4.8,  -3.6,  -2.0,  0.0,   -22.0, -18.0, -15.5,
        -13.5, -12.3, -11.6, -11.0, -9.8,  -8.7,  -7.2,  -5.7,  -4.8,  -3.5,  -2.3,  -1.2,  0.0,
        -13.5, -11.1, -10.1, -8.6,  -7.7,  -7.1,  -6.5,  -6.0,  -5.5,  -4.0,  -2.4,  -2.0,  -1.3,
        -0.6,  -0.3,  0.0,   -16.6, -13.0, -10.7, -9.6,  -9.1,  -8.4,  -7.7,  -6.8,  -5.9,  -5.6,
        -5.2,  -4.7,  -3.9,  -2.5,  -1.6,  0.0,   -20.3, -17.0, -14.9, -13.4, -12.4, -11.0, -9.8,
        -9.1,  -8.3,  -7.6,  -6.8,  -6.0,  -4.8,  -3.3,  -2.2,  0.0,   -17.4, -15.2, -14.0, -11.5,
        -9.6,  -8.7,  -8.1,  -7.6,  -6.8,  -6.0,  -5.1,  -4.6,  -3.8,  -2.4,  -1.2,  0.0,   -21.4,
        -17.3, -14.1, -12.1, -10.8, -10.1, -9.5,  -9.0,  -8.2,  -7.3,  -6.3,  -5.2,  -3.8,  -2.4,
        -1.0,  0.0,   -15.2, -13.7, -13.3, -12.6, -12.3, -11.6, -11.0, -10.4, -9.5,  -8.5,  -7.5,
        -6.3,  -4.8,  -2.9,  -0.8,  0.0,   -20.1, -16.1, -13.3, -11.4, -10.6, -9.9,  -9.1,  -8.8,
        -8.1,  -7.0,  -5.9,  -5.0,  -3.8,  -2.5,  -0.8,  0.0,   -24.2, -19.5, -16.4, -13.1, -10.8,
        -9.4,  -7.8,  -7.5,  -6.6,  -5.8,  -5.0,  -4.1,  -3.0,  -2.2,  -1.2,  0.0,   -19.2, -16.0,
        -15.7, -15.4, -15.1, -14.8, -10.1, -8.2,  -5.6,  -3.9,  -3.6,  -3.3,  -3.0,  -2.6,  -1.0,
        0.0,   -27.4, -21.0, -16.8, -13.2, -10.0, -8.7,  -7.4,  -6.9,  -5.9,  -5.1,  -4.2,  -3.5,
        -2.7,  -1.5,  -0.3,  0.0,   -26.6, -19.8, -15.3, -13.7, -12.3, -11.2, -10.1, -9.1,  -8.0,
        -6.7,  -5.3,  -4.6,  -3.7,  -2.7,  -1.7,  0.0,   -22.6, -18.6, -17.2, -15.7, -14.5, -14.0,
        -13.2, -11.5, -10.0, -8.8,  -7.4,  -6.2,  -4.7,  -3.6,  -2.3,  0.0,   -26.0, -20.7, -18.8,
        -17.0, -15.8, -14.4, -12.2, -10.7, -9.7,  -8.1,  -6.4,  -4.7,  -2.7,  -1.9,  -0.8,  0.0,
        -34.1, -23.8, -21.3, -21.0, -20.7, -20.4, -16.9, -14.2, -12.1, -10.3, -8.6,  -7.4,  -6.6,
        -4.6,  -2.8,  0.0,   -24.0, -16.4, -16.1, -15.8, -15.5, -15.2, -12.3, -11.1, -10.1, -9.1,
        -8.1,  -5.8,  -5.5,  -3.0,  -2.5,  0.0,   -44.6, -29.2, -27.2, -19.8, -19.5, -19.2, -17.8,
        -15.3, -12.5, -10.7, -9.3,  -9.0,  -6.1,  -3.2,  -2.8,  0.0,   -44.6, -29.2, -27.2, -19.8,
        -19.5, -19.2, -17.8, -15.3, -12.5, -10.7, -9.3,  -9.0,  -6.1,  -3.2,  -2.8,  0.0};
    // The brightening corner f6 by layer 1..15, Hz ([anchor][layer]): D(f) = -6 dB (f / f6)^p re
    // layer 16
    Array<double, 450> f6At = {
        321,   462,   570,   665,   794,   913,   1054,  1254,  1403,  1520,  1814,  1992,  2509,
        2559,  6138,  330,   475,   567,   672,   783,   893,   1101,  1320,  1523,  1615,  1862,
        2095,  2547,  2799,  6709,  328,   500,   600,   740,   862,   992,   1252,  1496,  1735,
        1826,  2052,  2384,  2873,  3495,  7146,  331,   535,   662,   854,   1000,  1173,  1445,
        1707,  1964,  2061,  2314,  2732,  3330,  4306,  7660,  344,   576,   736,   991,   1157,
        1389,  1630,  1889,  2150,  2251,  2584,  3005,  3765,  4970,  8377,  364,   615,   803,
        1113,  1282,  1593,  1790,  2026,  2285,  2393,  2803,  3126,  4072,  5374,  9108,  380,
        642,   852,   1181,  1341,  1744,  1925,  2139,  2380,  2523,  2936,  3114,  4243,  5580,
        9488,  394,   662,   888,   1193,  1353,  1807,  2023,  2241,  2448,  2663,  3001,  3072,
        4362,  5742,  9668,  417,   686,   926,   1190,  1368,  1792,  2070,  2334,  2503,  2802,
        3078,  3139,  4539,  6030,  10055, 437,   703,   978,   1259,  1513,  1919,  2325,  2803,
        2988,  3467,  3914,  4174,  5986,  8069,  13374, 477,   725,   998,   1288,  1576,  1903,
        2317,  2987,  3079,  3609,  4259,  4769,  6719,  9046,  14915, 505,   740,   1000,  1330,
        1635,  1933,  2352,  3211,  3294,  3841,  4772,  5573,  7859,  10247, 16611, 526,   763,
        1017,  1401,  1706,  2011,  2471,  3396,  3484,  4210,  5391,  6447,  9186,  11549, 17776,
        558,   810,   1074,  1501,  1805,  2143,  2660,  3496,  3641,  4631,  5925,  7178,  10119,
        12902, 18351, 603,   879,   1165,  1604,  1928,  2324,  2864,  3553,  3871,  4968,  6256,
        7675,  10441, 14339, 18788, 652,   955,   1264,  1700,  2070,  2526,  3041,  3631,  4080,
        5206,  6537,  8121,  10650, 15924, 19994, 706,   1025,  1347,  1790,  2206,  2680,  3156,
        3713,  4221,  5360,  6887,  8623,  11042, 17446, 22571, 1255,  1647,  1995,  2509,  2822,
        3111,  3346,  3608,  3680,  3965,  4602,  5057,  6373,  10206, 13184, 1362,  1677,  1929,
        2442,  2690,  2970,  3248,  3518,  3588,  3830,  4520,  5009,  6216,  9909,  13481, 1487,
        1769,  1836,  2304,  2506,  2819,  3144,  3435,  3504,  3716,  4350,  4899,  6010,  9632,
        13681, 1725,  2077,  2156,  2242,  2528,  2850,  3160,  3462,  3636,  3781,  4329,  4958,
        6112,  10105, 13819, 2121,  2581,  2679,  2781,  3026,  3167,  3410,  3652,  4048,  4129,
        4593,  5295,  6744,  11856, 17224, 2651,  3157,  3277,  3402,  4151,  4234,  4319,  4405,
        4753,  4848,  5198,  5992,  8077,  15661, 23072, 3169,  3519,  3653,  3791,  5733,  5848,
        5965,  6084,  6206,  6330,  6456,  7310,  10477, 23800, 28790, 3255,  3386,  3515,  4189,
        7508,  7658,  7811,  7968,  8127,  8290,  8455,  9883,  14855, 40000, 40000, 3255,  3386,
        3515,  4189,  7508,  7658,  7811,  7968,  8127,  8290,  8455,  9883,  14855, 40000, 40000,
        3255,  3386,  3515,  4189,  7508,  7658,  7811,  7968,  8127,  8290,  8455,  9883,  14855,
        40000, 40000, 3255,  3386,  3515,  4189,  7508,  7658,  7811,  7968,  8127,  8290,  8455,
        9883,  14855, 40000, 40000, 3255,  3386,  3515,  4189,  7508,  7658,  7811,  7968,  8127,
        8290,  8455,  9883,  14855, 40000, 40000, 3255,  3386,  3515,  4189,  7508,  7658,  7811,
        7968,  8127,  8290,  8455,  9883,  14855, 40000, 40000};
    // The attack spectrum at layer 16, partials 1..40, dB re the strongest ([anchor][n - 1])
    Array<double, 1200> spectrumAt = {
        -16.9,  -25.5,  0.0,    -4.6,   -2.1,   -8.5,   -12.4,  -32.6,  -24.6,  -16.3,  -21.9,
        -16.7,  -8.4,   -14.7,  -17.2,  -38.0,  -43.3,  -25.0,  -16.4,  -7.6,   -6.7,   -10.9,
        -15.7,  -32.1,  -31.2,  -43.8,  -29.4,  -26.2,  -21.8,  -19.8,  -48.4,  -22.1,  -25.7,
        -36.5,  -36.2,  -30.8,  -37.5,  -23.0,  -25.0,  -24.5,  -9.9,   -20.7,  -4.1,   0.0,
        -9.9,   -8.0,   -24.8,  -28.1,  -32.3,  -17.9,  -12.7,  -16.6,  -15.0,  -14.8,  -16.4,
        -25.7,  -36.1,  -24.6,  -21.3,  -26.3,  -18.4,  -25.5,  -21.9,  -27.7,  -36.5,  -40.5,
        -37.1,  -27.9,  -23.5,  -19.5,  -34.7,  -25.8,  -30.6,  -32.0,  -40.6,  -37.3,  -35.8,
        -31.2,  -32.0,  -21.3,  -17.2,  -2.1,   0.0,    -3.7,   -6.5,   -13.4,  -15.7,  -26.9,
        -19.2,  -16.6,  -16.2,  -20.7,  -19.7,  -5.9,   -11.3,  -21.0,  -30.5,  -22.4,  -27.7,
        -31.6,  -31.6,  -22.7,  -26.5,  -24.1,  -25.0,  -34.8,  -38.1,  -12.8,  -28.2,  -19.5,
        -23.1,  -29.6,  -42.0,  -42.0,  -36.2,  -43.7,  -26.1,  -30.0,  -25.2,  -16.8,  -24.1,
        0.0,    -1.5,   -10.0,  -16.0,  -17.4,  -21.7,  -35.4,  -21.7,  -21.4,  -23.5,  -24.3,
        -17.4,  -17.1,  -20.4,  -36.3,  -38.3,  -23.9,  -28.0,  -40.3,  -26.4,  -20.0,  -30.8,
        -35.9,  -31.0,  -39.2,  -39.9,  -30.5,  -22.1,  -23.3,  -30.1,  -36.7,  -38.9,  -32.6,
        -32.0,  -27.0,  -27.8,  -33.0,  -37.4,  -46.0,  -15.6,  0.0,    -4.4,   -15.8,  -15.1,
        -29.7,  -12.8,  -31.8,  -23.7,  -21.7,  -16.8,  -23.2,  -17.1,  -21.8,  -20.2,  -27.3,
        -26.1,  -21.3,  -24.2,  -29.3,  -19.1,  -24.3,  -35.6,  -32.8,  -37.3,  -29.8,  -38.2,
        -29.9,  -17.1,  -24.2,  -28.0,  -29.9,  -44.5,  -33.0,  -29.7,  -27.3,  -19.1,  -29.4,
        -34.6,  -36.1,  -7.5,   0.0,    -11.7,  -13.9,  -14.3,  -19.9,  -18.9,  -33.9,  -26.1,
        -22.0,  -19.9,  -27.2,  -18.8,  -19.5,  -20.2,  -33.5,  -40.2,  -28.0,  -26.9,  -29.6,
        -21.0,  -27.9,  -27.5,  -26.7,  -40.2,  -38.1,  -38.3,  -31.0,  -24.8,  -24.7,  -25.1,
        -30.4,  -52.2,  -44.2,  -39.6,  -41.0,  -29.4,  -39.6,  -41.4,  -48.0,  0.0,    -0.7,
        -7.3,   -10.1,  -12.1,  -14.0,  -16.1,  -31.6,  -19.8,  -23.9,  -16.5,  -23.0,  -19.3,
        -19.0,  -22.0,  -24.2,  -33.7,  -33.8,  -25.4,  -22.0,  -20.9,  -28.5,  -24.2,  -33.5,
        -42.8,  -38.0,  -33.7,  -26.2,  -32.6,  -24.1,  -34.1,  -38.9,  -49.1,  -48.1,  -33.2,
        -50.6,  -38.1,  -36.8,  -43.9,  -49.7,  0.0,    -10.7,  -8.3,   -15.9,  -14.2,  -17.2,
        -15.3,  -33.2,  -25.6,  -26.2,  -18.2,  -24.4,  -23.2,  -20.3,  -34.2,  -28.1,  -32.9,
        -27.3,  -30.9,  -34.3,  -32.8,  -26.2,  -29.5,  -40.6,  -48.8,  -40.8,  -43.0,  -36.1,
        -35.3,  -40.5,  -49.4,  -38.7,  -44.9,  -51.5,  -54.2,  -45.8,  -44.6,  -45.0,  -52.1,
        -57.5,  0.0,    -2.7,   -4.7,   -13.0,  -17.5,  -14.5,  -18.7,  -30.1,  -24.0,  -15.7,
        -20.8,  -22.2,  -23.0,  -16.1,  -20.5,  -28.0,  -35.5,  -22.2,  -27.4,  -42.2,  -39.3,
        -36.2,  -22.5,  -32.1,  -51.4,  -53.8,  -43.0,  -40.4,  -41.2,  -42.4,  -34.3,  -40.3,
        -49.9,  -39.1,  -57.0,  -54.1,  -52.4,  -46.7,  -56.1,  -57.8,  0.0,    -7.8,   -14.9,
        -26.6,  -26.4,  -27.0,  -24.6,  -50.7,  -29.5,  -30.7,  -31.6,  -28.7,  -40.9,  -29.8,
        -23.5,  -32.1,  -44.7,  -37.8,  -38.1,  -38.5,  -49.0,  -39.4,  -31.7,  -38.6,  -50.1,
        -48.0,  -51.6,  -43.5,  -48.2,  -57.9,  -46.5,  -56.8,  -71.6,  -58.4,  -61.9,  -68.7,
        -62.2,  -69.2,  -53.1,  -59.2,  0.0,    -2.5,   -4.6,   -11.6,  -17.8,  -23.0,  -15.4,
        -32.2,  -18.5,  -26.3,  -22.7,  -19.3,  -31.6,  -27.4,  -19.5,  -30.1,  -36.2,  -37.0,
        -33.7,  -26.8,  -44.2,  -28.2,  -35.0,  -40.5,  -52.8,  -42.8,  -44.6,  -48.7,  -45.3,
        -48.4,  -56.3,  -52.6,  -77.8,  -56.6,  -54.7,  -52.1,  -54.1,  -50.5,  -57.3,  -65.1,
        -11.7,  0.0,    -9.0,   -9.3,   -12.9,  -17.2,  -9.2,   -32.4,  -15.3,  -24.1,  -26.9,
        -17.2,  -36.9,  -28.6,  -21.8,  -26.5,  -29.4,  -34.1,  -31.6,  -28.5,  -42.9,  -38.2,
        -48.6,  -40.2,  -59.2,  -48.1,  -42.3,  -41.4,  -48.7,  -45.3,  -49.2,  -41.0,  -58.1,
        -65.3,  -46.6,  -50.8,  -57.5,  -54.4,  -60.1,  -60.3,  -5.6,   0.0,    -23.0,  -10.0,
        -12.2,  -20.5,  -18.5,  -20.9,  -15.1,  -21.1,  -33.3,  -20.3,  -29.3,  -23.6,  -26.1,
        -26.2,  -48.4,  -53.2,  -51.1,  -38.9,  -48.5,  -41.5,  -43.9,  -45.2,  -60.0,  -47.1,
        -47.2,  -52.2,  -54.6,  -54.2,  -58.8,  -62.9,  -76.8,  -71.3,  -65.7,  -74.1,  -74.4,
        -76.3,  -75.8,  -74.9,  -3.1,   0.0,    -19.2,  -17.5,  -15.1,  -29.5,  -17.0,  -31.8,
        -29.7,  -23.9,  -36.0,  -26.4,  -21.8,  -41.9,  -36.9,  -43.4,  -56.8,  -58.5,  -51.1,
        -53.0,  -43.0,  -46.9,  -44.9,  -55.4,  -67.1,  -69.2,  -77.0,  -69.3,  -76.0,  -74.5,
        -70.5,  -75.9,  -82.2,  -97.6,  -82.8,  -90.9,  -83.6,  -83.5,  -93.9,  -90.0,  0.0,
        -1.8,   -13.5,  -15.1,  -20.8,  -22.4,  -13.6,  -27.9,  -33.7,  -22.9,  -30.9,  -31.0,
        -28.6,  -37.9,  -45.1,  -40.3,  -53.8,  -58.1,  -47.5,  -56.7,  -45.7,  -51.9,  -62.3,
        -58.3,  -67.6,  -80.1,  -80.1,  -74.9,  -78.4,  -75.9,  -80.3,  -86.6,  -85.2,  -94.5,
        -100.1, -96.6,  -97.3,  -94.9,  -110.9, -107.0, 0.0,    -5.5,   -17.2,  -20.4,  -28.2,
        -20.0,  -19.3,  -23.9,  -39.3,  -31.5,  -34.9,  -46.4,  -46.2,  -39.0,  -38.2,  -46.3,
        -49.1,  -68.6,  -56.4,  -60.0,  -64.5,  -63.3,  -64.8,  -63.8,  -69.8,  -81.3,  -84.6,
        -87.4,  -84.5,  -84.5,  -94.2,  -90.6,  -104.1, -99.5,  -118.5, -118.6, -113.5, -120.0,
        -120.0, -120.0, 0.0,    -14.6,  -18.9,  -29.0,  -24.2,  -22.6,  -27.3,  -24.2,  -33.8,
        -28.0,  -43.9,  -44.3,  -41.8,  -39.1,  -38.5,  -56.7,  -52.8,  -55.2,  -62.3,  -63.1,
        -60.3,  -71.1,  -63.1,  -73.0,  -79.2,  -79.5,  -103.5, -103.0, -102.2, -106.2, -107.5,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, 0.0,    -15.4,
        -8.1,   -18.4,  -12.7,  -10.6,  -28.5,  -23.1,  -35.9,  -34.2,  -38.7,  -45.5,  -33.3,
        -41.3,  -41.1,  -46.2,  -52.2,  -57.7,  -61.9,  -80.4,  -81.0,  -80.3,  -78.7,  -84.2,
        -92.0,  -97.4,  -104.5, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, 0.0,    -12.1,  -16.4,  -18.2,  -14.3,  -30.0,
        -36.9,  -28.0,  -40.4,  -41.0,  -42.2,  -54.2,  -51.8,  -52.0,  -58.2,  -59.4,  -60.8,
        -60.3,  -80.7,  -78.8,  -90.5,  -99.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, 0.0,    -28.6,  -24.7,  -31.2,  -35.4,  -32.5,  -35.9,  -46.0,  -43.3,  -60.4,
        -66.7,  -63.1,  -66.5,  -63.1,  -78.7,  -80.7,  -90.3,  -107.9, -116.5, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, 0.0,    -14.5,  -24.8,
        -27.0,  -26.7,  -28.1,  -43.2,  -43.3,  -46.3,  -61.4,  -68.0,  -62.9,  -75.6,  -77.3,
        -89.0,  -103.6, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, 0.0,    -5.5,   -30.6,  -25.1,  -33.6,  -34.7,  -43.1,
        -50.1,  -61.9,  -64.6,  -80.0,  -85.9,  -96.7,  -113.1, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        0.0,    -14.6,  -20.6,  -30.9,  -40.6,  -53.1,  -51.9,  -65.9,  -66.1,  -77.5,  -86.6,
        -103.3, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, 0.0,    -23.1,  -29.3,  -37.2,
        -50.3,  -54.0,  -62.8,  -72.4,  -79.3,  -94.8,  -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, 0.0,    -24.0,  -36.4,  -44.5,  -54.8,  -76.5,  -84.7,  -96.9,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, 0.0,
        -31.2,  -44.4,  -54.4,  -69.6,  -82.1,  -104.9, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, 0.0,    -23.1,  -37.2,  -52.2,  -67.4,
        -103.9, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, 0.0,    -11.4,  -29.9,  -49.3,  -70.5,  -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, 0.0,    -28.1,
        -56.7,  -86.3,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, 0.0,    -38.3,  -65.8,  -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
        -120.0};
    // The prompt decay, dB/s, over key (10 rows, A0..C8) x frequency (11 octaves from 27.5 Hz)
    Array<double, 110> promptGrid = {
        25.7,  25.7, 25.7,  25.7,  25.7,  30.9,  34.2,  38.8,  55.8,  87.2,  124.0, 5.9,   5.9,
        6.3,   8.1,  11.2,  13.6,  14.6,  17.6,  25.7,  48.3,  86.3,  16.8,  16.8,  16.8,  16.8,
        19.7,  22.6, 26.7,  37.4,  58.0,  129.6, 291.1, 17.7,  17.7,  17.7,  17.7,  18.1,  23.1,
        28.9,  43.6, 62.9,  107.8, 192.5, 15.6,  15.6,  15.6,  16.3,  22.1,  30.3,  41.3,  56.8,
        71.3,  98.9, 139.1, 28.0,  28.0,  28.0,  29.4,  31.1,  40.7,  70.6,  90.2,  97.5,  148.3,
        234.5, 21.3, 21.3,  21.3,  21.3,  21.3,  24.9,  40.2,  48.7,  55.1,  95.8,  171.9, 37.3,
        37.3,  37.3, 37.3,  37.3,  40.2,  46.1,  55.9,  82.3,  139.0, 213.4, 58.5,  58.5,  58.5,
        58.5,  58.5, 58.5,  58.7,  71.8,  109.8, 160.7, 210.7, 61.7,  61.7,  61.7,  61.7,  61.7,
        61.7,  62.2, 70.0,  91.4,  126.0, 167.6};
    // The aftersound's decay, dB/s, on the same grid
    Array<double, 110> afterGrid = {
        1.8,  1.8,  2.7,  3.7,  3.7,  4.2,  6.5,  9.5,  14.6, 24.1, 36.1, 2.8,  2.9,  3.7,
        3.7,  3.7,  4.2,  8.2,  11.4, 17.1, 25.7, 38.6, 2.1,  2.3,  2.5,  2.5,  2.5,  2.5,
        4.9,  5.9,  8.9,  13.4, 20.1, 2.0,  2.1,  2.1,  2.1,  2.1,  2.2,  4.0,  4.4,  6.6,
        9.8,  14.7, 2.7,  2.7,  2.7,  2.7,  2.9,  4.4,  6.4,  7.0,  10.4, 15.6, 23.5, 2.1,
        2.1,  2.1,  2.1,  2.5,  3.5,  5.7,  6.8,  10.2, 15.3, 23.0, 1.9,  1.9,  1.9,  1.9,
        2.0,  2.5,  3.9,  5.0,  7.6,  11.3, 17.0, 8.3,  8.3,  8.3,  8.3,  8.3,  8.8,  10.7,
        11.8, 17.6, 26.5, 39.7, 16.0, 16.0, 16.0, 16.0, 16.0, 16.0, 16.4, 16.4, 24.6, 36.9,
        55.4, 23.8, 23.8, 23.8, 23.8, 23.8, 23.8, 23.8, 23.8, 35.8, 53.7, 80.5};
    // The aftersound's share of the partial, dB, on the same grid
    Array<double, 110> shareGrid = {
        -1.0,  -1.0,  -1.0,  -1.0,  -1.0,  -1.0,  -1.0,  -4.8,  -8.5,  -9.3,  -9.3,  -1.0,  -1.0,
        -1.0,  -1.0,  -1.0,  -1.0,  -1.0,  -1.6,  -6.4,  -7.9,  -7.7,  -1.0,  -2.8,  -6.8,  -7.4,
        -6.1,  -4.5,  -2.7,  -4.9,  -8.8,  -9.2,  -8.3,  -15.2, -16.1, -17.4, -15.5, -11.0, -8.4,
        -7.5,  -8.7,  -10.9, -9.7,  -8.0,  -15.6, -15.6, -15.6, -14.0, -9.0,  -5.6,  -7.0,  -9.6,
        -10.5, -7.8,  -5.4,  -19.2, -19.2, -19.2, -18.9, -15.5, -11.3, -12.0, -16.8, -19.4, -16.5,
        -13.8, -19.2, -19.2, -19.2, -19.2, -18.1, -15.6, -14.8, -20.3, -26.4, -24.5, -21.5, -21.0,
        -21.0, -21.0, -21.0, -21.0, -20.7, -19.4, -23.9, -32.1, -31.9, -28.8, -21.3, -21.3, -21.3,
        -21.3, -21.3, -21.3, -20.3, -23.8, -32.4, -35.2, -33.9, -16.9, -16.9, -16.9, -16.9, -16.9,
        -16.9, -16.6, -19.0, -25.9, -31.0, -32.0};
    // The direct sound's level difference L/R (3-12 kHz, first 3 ms), dB
    Array<double, 30> directIldAt = {4.9,  5.2,  5.8,  6.6,  7.7,  8.8,  9.2,  8.6,  7.2,  5.6,
                                     4.5,  4.1,  4.2,  4.4,  4.1,  2.9,  1.0,  -0.8, -2.2, -3.7,
                                     -5.2, -6.6, -7.6, -8.1, -7.8, -6.2, -3.6, -1.4, -1.2, -3.7};
    // The sustain's level difference L/R (100-500 ms), dB
    Array<double, 30> sustainIldAt = {4.0,  3.9,  3.6,  3.3,  2.9,  2.6,  2.4,  2.4,  2.3,  1.7,
                                      0.8,  -0.3, -1.3, -2.1, -2.9, -4.2, -5.9, -7.5, -7.7, -6.2,
                                      -4.0, -1.8, -0.1, 1.5,  2.5,  2.4,  1.5,  0.7,  0.5,  1.0};

    // The strike strength each layer stands for, MIDI velocity
    Array<double, 16> layerVelocity = {13.5, 30.5, 35.5, 40.0, 45.0,  48.5,  53.5,  60.5,
                                       68.5, 76.5, 84.5, 92.5, 100.5, 108.5, 116.5, 124.0};

    // The undamped top strings' resonances (Hz) and their levels under a note (dB re its
    // strongest partial)
    Array<double, kDuplex> duplexHz = {1275.7, 1352.9, 1492.2, 1582.2, 1604.8, 1884.0,
                                       1916.9, 2064.1, 2242.0, 2377.0, 2718.2, 2851.1,
                                       3036.0, 3240.7, 3366.3, 3571.0};
    Array<double, kDuplex> duplexDb = {-48.5, -55.5, -33.6, -37.6, -51.2, -55.5, -59.7, -60.4,
                                       -52.6, -61.8, -59.9, -59.8, -66.4, -66.1, -64.5, -64.5};

    // Per anchor: the spectrum's level past the 40th partial (the mean of 37..40)
    Array<double, kAnchors> specTail;
    // Per key: the gain that brings the hardest strike's partials to unit energy (dB)
    Array<double, kKeys> keyNorm;
    // Each key's own scatter, dealt once from a fixed seed: the strings' balance, split
    // and decay, the sustain's pan, the second group's turn, the drift's rates.
    Array<double, kKeys> weight1;
    Array<double, kKeys> weight2;
    Array<double, kKeys> weight3;
    Array<double, kKeys> splitScale;
    Array<double, kKeys> stringDecay1;
    Array<double, kKeys> stringDecay2;
    Array<double, kKeys> stringDecay3;
    Array<double, kKeys> panScatter;
    Array<double, kKeys> turn;
    bool dealt = false;

    // --- State --------------------------------------------------------------------------

    Array<Voice, kVoices> voice;
    Array<Random, kVoices> noise;
    Array<Biquad, kVoices> knockBand;
    Array<Biquad, kVoices> thudBand;

    Buffer<double> busL;  // the strings (and the release thuds, the ticks)
    Buffer<double> busR;
    Buffer<double> knockBusL;  // the action's thump, before the body
    Buffer<double> knockBusR;
    Buffer<int> undampedAt;  // undamped voices sounding at each frame of the block

    // A stolen voice's last 3 ms, played out backwards and faded.
    Buffer<double> histL;
    Buffer<double> histR;
    int histSize = 1;
    int histMask = 0;
    int histLen = 1;
    Buffer<double> stealL;
    Buffer<double> stealR;
    int stealMask = 0;
    int stealPos = 0;

    // The body: two high-passes, two low-passes and five formants, a side, for
    // the action and the harp (the strings carry it in their partials).
    Array<Biquad, 18> bodyEq;

    // The open harp: a comb a string, C2..B2, with a damping low-pass, in
    // one ring (a power-of-2 stretch a string) read with linear steps.
    Buffer<double> harpBuf;
    int harpStride = 0;
    int harpMask = 0;
    int harpWrite = 0;
    Array<int, kHarp> harpWhole;
    Array<double, kHarp> harpFrac;
    Array<double, kHarp> harpLow;  // the low-pass's state
    double harpLowK = 0.0;
    Array<double, kHarp> harpGain;
    double harpOpen = 0.0;  // how open the dampers are, 0..1, smoothed
    double harpOpenK = 0.0;

    // The undamped top strings: a decaying complex resonator each, struck by
    // every note's hammer through the bridge.
    Array<double, kDuplex> dupRe;
    Array<double, kDuplex> dupIm;
    Array<double, kDuplex> dupC;
    Array<double, kDuplex> dupS;
    Array<double, kDuplex> dupL;
    Array<double, kDuplex> dupR;

    // The lid: a high shelf and a dip in the upper middle, a side.
    Array<Biquad, 2> lidShelf;
    Array<Biquad, 2> lidDip;
    double lidSide = 1.0;  // the narrower pair of a closed lid
    double lidEr = 1.0;    // its quieter reflections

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
    Array<Biquad, 2> roomIn;  // the room's input, a gentle high-pass
    double feedIn = 0.0;      // the lines' input gain
    double tailGain = 0.0;    // the late field against the reflections
    double wetGain = 0.0;
    double wetNow = 0.0;
    double sideNow = 1.0;
    double smoothK = 0.0;  // a one-pole step for 20 ms

    double peak = 0.0;
    double harpEnergy = 0.0;
    int bodyQuiet = 1 << 20;
    int roomQuiet = 1 << 20;
    int harpQuiet = 1 << 20;  // frames the harp has been silent
    int dupQuiet = 1 << 20;   // frames the top strings have been silent
    int phasors = 0;          // across the voices, at the last block
    int spaceNow = 0;
    bool unplayed = true;

    // --- Patches ------------------------------------------------------------------------

    void factoryPatches(Patches& p) {
        p.add("Concert Grand");
        p.add("Intimate Felt")
            .set(lid, 40)
            .set(hammer, 15)
            .set(dynamics, 80)
            .set(tone, -2)
            .set(damper, 120)
            .set(unison, 70)
            .set(sympathetic, 40)
            .set(duplex, 25)
            .set(action, 140)
            .set(space, "close")
            .set(spaceMix, 80)
            .set(width, 80);
        p.add("Recital Hall")
            .set(hammer, 55)
            .set(dynamics, 120)
            .set(sympathetic, 60)
            .set(duplex, 60)
            .set(action, 70)
            .set(space, "hall")
            .set(width, 110);
        p.add("Pop Bright")
            .set(hammer, 85)
            .set(dynamics, 90)
            .set(tone, 3)
            .set(damper, 80)
            .set(unison, 80)
            .set(sympathetic, 30)
            .set(duplex, 70)
            .set(character, 50)
            .set(stretch, 90)
            .set(action, 80)
            .set(space, "close")
            .set(spaceMix, 70);
        p.add("Cinematic Wide")
            .set(hammer, 40)
            .set(dynamics, 130)
            .set(tone, -1)
            .set(damper, 160)
            .set(unison, 130)
            .set(sympathetic, 90)
            .set(duplex, 80)
            .set(action, 60)
            .set(space, "hall")
            .set(spaceMix, 140)
            .set(width, 150);
        p.add("Warm Lounge")
            .set(lid, 50)
            .set(hammer, 30)
            .set(dynamics, 90)
            .set(tone, -3)
            .set(damper, 110)
            .set(unison, 120)
            .set(duplex, 40)
            .set(character, 150)
            .set(spaceMix, 90)
            .set(width, 90);
        p.add("Close Studio")
            .set(hammer, 60)
            .set(tone, 1)
            .set(sympathetic, 40)
            .set(action, 110)
            .set(space, "close");
        p.add("Solo Ballad")
            .set(lid, 80)
            .set(hammer, 35)
            .set(dynamics, 120)
            .set(tone, -1)
            .set(damper, 140)
            .set(unison, 110)
            .set(sympathetic, 80)
            .set(duplex, 60)
            .set(action, 80)
            .set(space, "hall")
            .set(spaceMix, 110)
            .set(width, 120);
        p.add("Vintage Detuned")
            .set(lid, 70)
            .set(hammer, 65)
            .set(damper, 90)
            .set(unison, 200)
            .set(sympathetic, 60)
            .set(duplex, 60)
            .set(character, 300)
            .set(stretch, 120)
            .set(action, 130);
        p.add("Dry Grand").set(sympathetic, 0).set(duplex, 0).set(space, "dry").set(spaceMix, 0);
    }

    // --- Curves -------------------------------------------------------------------------

    // Straight from (m0, y0) to (m1, y1), held outside.
    double ramp(double m, double m0, double y0, double m1, double y1) const {
        if (m <= m0) return y0;
        if (m >= m1) return y1;
        return y0 + (y1 - y0) * (m - m0) / (m1 - m0);
    }

    // An anchor table's value at key m, straight between the measured keys.
    double atKey(const Array<double, kAnchors>& t, double m) const {
        const double x = clamp((m - 21.0) / 3.0, 0.0, 29.0);
        const int i = min(floorToInt(x), 28);
        const double f = x - i;
        return t[i] + (t[i + 1] - t[i]) * f;
    }

    // The measured attack spectrum at layer 16 for partial n (1..), at anchor a.
    double specAt(int a, int n) const {
        if (n <= kSpecN) return spectrumAt[a * kSpecN + n - 1];
        return specTail[a] - 18.0 * log2(n / 40.0);
    }

    // The brightening exponent p: 1.5 up to B4, falling to 1.0 at C6.
    double brightP(double m) const { return ramp(m, 71.0, 1.5, 84.0, 1.0); }

    // The decay grid at key m and frequency f: rows every 9.67 keys from A0,
    // columns every octave from 27.5 Hz (bilinear, held at the edges).
    double grid(const Array<double, 110>& g, double m, double f) const {
        const double r = clamp((m - 21.0) / (87.0 / 9.0), 0.0, 8.999);
        const double c = clamp(log2(max(f, 1.0) / 27.5), 0.0, 9.999);
        const int i = floorToInt(r);
        const int j = floorToInt(c);
        const double u = r - i;
        const double w = c - j;
        const double top = g[i * 11 + j] + (g[i * 11 + j + 1] - g[i * 11 + j]) * w;
        const double bottom = g[i * 11 + 11 + j] + (g[i * 11 + 12 + j] - g[i * 11 + 11 + j]) * w;
        return top + (bottom - top) * u;
    }

    // The action's band, Hz, by key.
    double knockHz(double m) const {
        if (m <= 64.0) return 95.0;
        if (m <= 72.0) return ramp(m, 64.0, 95.0, 72.0, 300.0);
        if (m <= 84.0) return ramp(m, 72.0, 300.0, 84.0, 700.0);
        return ramp(m, 84.0, 700.0, 108.0, 1200.0);
    }

    // The action's level against the note's strongest partial, dB, by key.
    double knockDb(double m) const {
        if (m <= 60.0) return ramp(m, 21.0, -34.0, 60.0, -30.0);
        if (m <= 72.0) return ramp(m, 60.0, -30.0, 72.0, -26.0);
        if (m <= 81.0) return ramp(m, 72.0, -26.0, 81.0, -19.0);
        if (m <= 87.0) return ramp(m, 81.0, -19.0, 87.0, -9.0);
        if (m <= 102.0) return ramp(m, 87.0, -9.0, 102.0, -7.0);
        return ramp(m, 102.0, -7.0, 108.0, -10.0);
    }

    // The balance of the keys' loudness at the same strike, dB.
    double contourDb(double m) const {
        if (m <= 48.0) return ramp(m, 21.0, -1.0, 48.0, 0.0);
        if (m <= 84.0) return 0.0;
        return ramp(m, 84.0, 0.0, 108.0, -3.0);
    }

    // The dampers' fall at Damper x (0.4..2): dB/s, the fast share's.
    double damperRate(double x) const { return 45.0 / max(x, 0.1); }

    // --- Hooks --------------------------------------------------------------------------

    void prepare() {
        const double fs = sampleRate();
        const int frames = maxBlockSize();
        busL.resize(frames);
        busR.resize(frames);
        knockBusL.resize(frames);
        knockBusR.resize(frames);
        undampedAt.resize(frames);
        smoothK = 1.0 - exp(-1.0 / (0.02 * fs));
        harpOpenK = 1.0 - exp(-1.0 / (0.05 * fs));
        peak = 0.0;
        harpEnergy = 0.0;
        phasors = 0;
        unplayed = true;
        for (Voice& s : voice) {
            s.active = false;
            s.na = 0;
            s.nb = 0;
        }
        // The stolen voices' tails: 3 ms of each voice's output, kept.
        histLen = max(2, roundToInt(0.003 * fs));
        histSize = 2;
        while (histSize < histLen + 2) histSize *= 2;
        histMask = histSize - 1;
        histL.resize(kVoices * histSize);
        histR.resize(kVoices * histSize);
        for (int i = 0; i < kVoices * histSize; ++i) {
            histL[i] = 0.0;
            histR[i] = 0.0;
        }
        int sSize = 2;
        while (sSize < 2 * histSize) sSize *= 2;
        stealMask = sSize - 1;
        stealL.resize(sSize);
        stealR.resize(sSize);
        for (int i = 0; i < sSize; ++i) {
            stealL[i] = 0.0;
            stealR[i] = 0.0;
        }
        stealPos = 0;
        if (!dealt) {
            Random dice;
            dice.seed(1853);
            for (int k = 0; k < kKeys; ++k) {
                weight1[k] = 0.7 + 0.3 * dice.next();
                weight2[k] = 0.7 + 0.3 * dice.next();
                weight3[k] = 0.7 + 0.3 * dice.next();
                splitScale[k] = 1.0 + 0.25 * dice.bipolar();
                stringDecay1[k] = 1.0 + 0.25 * dice.bipolar();
                stringDecay2[k] = 1.0 + 0.25 * dice.bipolar();
                stringDecay3[k] = 1.0 + 0.25 * dice.bipolar();
                panScatter[k] = clamp(0.8 * dice.gaussian(), -1.6, 1.6);
                const double turnSide = dice.next() < 0.5 ? -1.0 : 1.0;
                turn[k] = turnSide * (70.0 + 40.0 * dice.next()) * pi / 180.0;
            }
            for (int a = 0; a < kAnchors; ++a) {
                double sum = 0.0;
                int got = 0;
                for (int n = 37; n <= 40; ++n) {
                    const double l = spectrumAt[a * kSpecN + n - 1];
                    if (l > -110.0) {
                        sum += l;
                        ++got;
                    }
                }
                specTail[a] = got > 0 ? sum / got : -120.0;
            }
            dealt = true;
        }
        // Each key's partials at its hardest strike, brought to unit energy.
        for (int k = 0; k < kKeys; ++k) {
            const double m = kLowKey + k;
            const double x = clamp((m - 21.0) / 3.0, 0.0, 29.0);
            const int a0 = min(floorToInt(x), 28);
            const double at = x - a0;
            const double f1 = mtof(m);
            const double bInh =
                1.0e-4 * exp(log(inharmAt[a0]) + (log(inharmAt[a0 + 1]) - log(inharmAt[a0])) * at);
            double e = 0.0;
            for (int n = 1; n <= kMaxPartial; ++n) {
                const double nn = n;
                const double f = nn * f1 * sqrt((1.0 + bInh * nn * nn) / (1.0 + bInh));
                if (f >= min(0.45 * fs, 18000.0)) break;
                const double l = specAt(a0, n) + (specAt(a0 + 1, n) - specAt(a0, n)) * at;
                e += dbToGain(2.0 * l);
            }
            keyNorm[k] = -10.0 * log10(max(e, 1e-12));
        }
        // The body (RBJ biquads), as fitted to the measured instrument.
        for (int c = 0; c < 2; ++c) {
            const int o = c * 9;
            bodyEq[o + 0].highpass(98.7, 0.63);
            bodyEq[o + 1].highpass(98.7, 0.63);
            bodyEq[o + 2].lowpass(min(2036.0, 0.45 * fs), 0.76);
            bodyEq[o + 3].lowpass(min(2036.0, 0.45 * fs), 0.76);
            bodyEq[o + 4].peak(118.9, 3.88, 8.8);
            bodyEq[o + 5].peak(373.8, 7.96, 7.4);
            bodyEq[o + 6].peak(599.0, 5.4, 10.0);
            bodyEq[o + 7].peak(1190.3, 1.04, 6.2);
            bodyEq[o + 8].peak(1661.3, 4.59, 3.6);
        }
        for (Biquad& b : bodyEq) b.clear();
        for (Biquad& b : knockBand) b.clear();
        for (Biquad& b : thudBand) b.clear();
        // The open harp: C2..B2 at the measured stretch (a little flatter, as
        // the open strings ring), about 8 s in the bass.
        int hSize = 1;
        while (hSize < ceilToInt(fs / mtof(36.0)) + 8) hSize *= 2;
        harpStride = hSize;
        harpMask = hSize - 1;
        harpBuf.resize(kHarp * harpStride);
        for (int j = 0; j < kHarp; ++j) {
            const double m = 36.0 + j;
            const double hz = mtof(m) * exp2((atKey(stretchAt, m) - 8.0) / 1200.0);
            const double length = fs / hz;
            harpWhole[j] = floorToInt(length);
            harpFrac[j] = length - harpWhole[j];
            harpGain[j] = pow(10.0, -3.0 * length / (8.0 * fs));
        }
        harpLowK = 1.0 - exp(-twoPi * min(2500.0, 0.4 * fs) / fs);
        clearHarp();
        harpOpen = 0.0;
        // The top strings: each a resonance decaying at 18..30 dB/s, the
        // higher left to the right microphone.
        for (int j = 0; j < kDuplex; ++j) {
            const double hz = min(duplexHz[j], 0.45 * fs);
            const double rate = ramp(hz, 1200.0, 18.0, 3600.0, 30.0);
            const double r = exp(-rate * kLn10Over20 / fs);
            dupC[j] = r * cos(twoPi * hz / fs);
            dupS[j] = r * sin(twoPi * hz / fs);
            dupRe[j] = 0.0;
            dupIm[j] = 0.0;
            dupL[j] = j % 2 == 0 ? 0.85 : 0.55;
            dupR[j] = 1.0;
        }
        // The room's delays, sized for the concert hall.
        const int needEarly = ceilToInt(0.14 * fs) + 4;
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
        const int needLine = ceilToInt(0.1 * fs) + 4;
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
            roomIn[c].highpass(80.0, 0.6);
            roomIn[c].clear();
            lidShelf[c].clear();
            lidDip[c].clear();
        }
        bodyQuiet = 1 << 20;
        roomQuiet = 1 << 20;
        harpQuiet = 1 << 20;
        dupQuiet = 1 << 20;
        spaceNow = space.index();
        setRoom();
        setLid();
        wetNow = wetGain;
        sideNow = lidSide;
    }

    void update() {
        setRoom();
        setLid();
        // After the last key is up: the dampers' residual (or the undamped
        // treble's own decay), then the room's tail.
        double tail = 4.0 + 2.0 * damper;
        if (space.index() != 3) tail += (space.index() == 1 ? 3.8 : 1.6) * spaceDecay;
        setTail(ceilToInt(tail * sampleRate()));
    }

    // The lid: Open as measured; on the half stick a gentle shelf above
    // 1.5 kHz and a narrower pair; closed darker, narrower and closer.
    void setLid() {
        const double fs = sampleRate();
        const double c = clamp(1.0 - lid, 0.0, 1.0);
        const double shelfDb = -8.0 * pow(c, 1.2);
        const double dipDb = -3.0 * c + c * c;
        for (int k = 0; k < 2; ++k) {
            lidShelf[k].highShelf(min(1500.0 - 300.0 * c, 0.4 * fs), 0.7, shelfDb);
            lidDip[k].peak(650.0, 0.8, dipDb);
        }
        lidSide = 1.0 - 0.4 * c;
        lidEr = dbToGain(-6.0 * c);
    }

    // The room's settings for the space chosen: its reflections, its decay
    // and its level.
    void setRoom() {
        const double fs = sampleRate();
        const int mode = space.index();
        spaceNow = mode;
        const bool hall = mode == 1;
        const bool close = mode == 2;
        // Early reflections, ms and dB against the direct sound: the lid and
        // the case every 2 ms or so, then the walls; the hall's three times as
        // far apart, the close room's quieter.
        const Array<double, kTaps> erMs = {3.3,  5.3,  7.8,  10.3, 12.5, 14.6,
                                           16.6, 19.0, 21.1, 25.4, 33.5, 38.0};
        const Array<double, kTaps> erDb = {-5.0, -6.0, -6.5, -7.0,  -7.5,  -8.0,
                                           -8.5, -9.0, -9.5, -10.5, -12.0, -13.0};
        const Array<double, kTaps> erPan = {2.5, -3.0, 3.5,  -2.0, 3.0,  -3.5,
                                            2.0, -2.5, -3.0, 3.2,  -2.0, 1.5};
        const double spread = hall ? 3.0 : 1.0;
        const double erLevel = close ? -17.0 : (hall ? -11.0 : -9.0);
        for (int j = 0; j < kTaps; ++j) {
            const double ms = erMs[j] * spread;
            tapL[j] = max(1, roundToInt(ms * 0.001 * fs));
            tapR[j] = max(1, roundToInt((ms + (j % 2 == 0 ? 0.31 : -0.27)) * 0.001 * fs));
            const double g = dbToGain(erDb[j] + erLevel) * (j % 3 == 1 ? -1.0 : 1.0);
            tapGainL[j] = g * dbToGain(0.5 * erPan[j]);
            tapGainR[j] = g * dbToGain(-0.5 * erPan[j]);
        }
        // The lines' decay: the studio's T60 0.8 s in the middle and 1.1 s
        // at 125 Hz; the hall's 2.2 s (2.8 s); the close room's 0.5 s (0.7 s);
        // scaled by Space Decay.
        double tMid = hall ? 2.2 : (close ? 0.5 : 0.8);
        double tLow = hall ? 2.8 : (close ? 0.7 : 1.1);
        tMid *= spaceDecay;
        tLow *= spaceDecay;
        const double lscale = hall ? 1.7 : (close ? 0.75 : 1.0);
        const Array<double, kLines> ms = {23.3, 27.1, 31.7, 35.9, 39.1, 43.7, 47.9, 53.3};
        for (int j = 0; j < kLines; ++j) {
            lineLength[j] = max(2, roundToInt(ms[j] * lscale * 0.001 * fs));
            const double d = lineLength[j] / fs;
            const double midDb = -60.0 * d / tMid;
            const double lowDb = -60.0 * d / tLow;
            lineGain[j] = dbToGain(midDb);
            lineShelf[j].lowShelf(200.0, 0.6, lowDb - midDb);
            lineCut[j].setCutoff(min(hall ? 6500.0 : 9000.0, 0.4 * fs));
        }
        feedIn = 0.35;
        tailGain = hall ? 0.42 : (close ? 0.2 : 0.3);
        // The level: the measured direct-to-reverberant balance; the hall
        // wetter, the close room 6 dB drier. None in Dry.
        wetGain = mode == 3 ? 0.0 : (hall ? 1.1 : (close ? 0.45 : 0.8));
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
            if (u != v && voice[u].active && voice[u].key == key && !voice[u].choked) {
                voice[u].choked = true;
                voice[u].chokeN = 0;
            }
        s.active = true;
        s.released = false;
        s.choked = false;
        s.hfDamped = false;
        s.key = key;
        s.idx = idx;
        s.tick = 0;
        s.n = 0;
        s.relN = 0;
        s.chokeN = 0;
        s.chokeG = 1.0;
        s.chokeMul = 1.0;
        s.eps = 0.0;
        s.na = 0;
        s.nb = 0;
        s.thudAmp = 0.0;
        s.thudN = 0;
        const double vel = clamp(voiceVelocity(v) * 127.0, 1.0, 127.0);

        // Where the strike falls among the measured layers.
        int j0 = 0;
        double t = 0.0;
        double soft = 1.0;  // below the softest layer: its corner and level, lower still
        if (vel <= layerVelocity[0]) {
            soft = vel / layerVelocity[0];
        } else if (vel >= layerVelocity[15]) {
            j0 = 14;
            t = 1.0;
        } else {
            while (j0 < 14 && vel >= layerVelocity[j0 + 1]) ++j0;
            t = (vel - layerVelocity[j0]) / (layerVelocity[j0 + 1] - layerVelocity[j0]);
        }
        const double ax = clamp((m - 21.0) / 3.0, 0.0, 29.0);
        const int a0 = min(floorToInt(ax), 28);
        const double at = ax - a0;

        // The pitch: the stretch and the key's own scatter, and the bend now.
        const double cents = atKey(stretchAt, m) * stretch + scatter[idx] * character;
        s.bend0 = voiceHz(v, 0) / mtof(m);
        const double f1 = mtof(m) * exp2(cents / 1200.0) * s.bend0;
        const double bInh =
            1.0e-4 * exp(log(inharmAt[a0]) + (log(inharmAt[a0 + 1]) - log(inharmAt[a0])) * at);

        // The strike's level against the hardest (the low partials'), scaled by Dynamics.
        double lvDb = 0.0;
        {
            const int j1 = j0 + 1;
            const double la =
                levelAt[a0 * kLayers + j0] * (1.0 - at) + levelAt[(a0 + 1) * kLayers + j0] * at;
            const double lb =
                levelAt[a0 * kLayers + j1] * (1.0 - at) + levelAt[(a0 + 1) * kLayers + j1] * at;
            lvDb = la + (lb - la) * t;
            if (soft < 1.0) lvDb += 26.0 * log10(soft);
        }
        lvDb *= dynamics;

        // The felt: the corner f6 of the layers either side (log Hz), the
        // hardest's virtual corner, and Hammer's shift of them all.
        const double p = brightP(m);
        const double lf6a =
            log(f6At[a0 * 15 + j0]) * (1.0 - at) + log(f6At[(a0 + 1) * 15 + j0]) * at + log(soft);
        const bool topLayer = j0 + 1 >= 15;
        const double lf6b = topLayer ? 0.0
                                     : log(f6At[a0 * 15 + j0 + 1]) * (1.0 - at) +
                                           log(f6At[(a0 + 1) * 15 + j0 + 1]) * at;
        const double lf16 =
            log(1.15) + log(f6At[a0 * 15 + 14]) * (1.0 - at) + log(f6At[(a0 + 1) * 15 + 14]) * at;
        const double h = (hammer - 0.5) * 2.0;
        const double octs = h < 0.0 ? 1.6 * h : 1.3 * h;
        const double hs = exp2(-octs * p);
        // The hammer's contact, 0.6 / f6 (0.4..4 ms): soft strikes bloom, hard ones snap.
        {
            const double lf6v = topLayer ? lf6a + (lf16 - lf6a) * t : lf6a + (lf6b - lf6a) * t;
            const double f6v = exp(lf6v) * exp2(octs);
            const double contact = clamp(0.6 / f6v, 0.0004, 0.004);
            s.rampN = max(1, roundToInt(contact * fs));
        }

        // The spectrum: the measured hardest strike, the felt's roll-off for
        // this one, and Tone's tilt.
        const double fmax = min(0.45 * fs, 18000.0);
        Array<double, kMaxPartial> lv;  // dB
        Array<double, kMaxPartial> fq;  // Hz
        int count = 0;
        double top = -400.0;
        for (int n = 1; n <= kMaxPartial; ++n) {
            const double nn = n;
            const double f = nn * f1 * sqrt((1.0 + bInh * nn * nn) / (1.0 + bInh));
            if (f >= fmax) break;
            const double e16 = specAt(a0, n) + (specAt(a0 + 1, n) - specAt(a0, n)) * at;
            fq[n - 1] = f;
            count = n;
            if (e16 < -110.0) {
                lv[n - 1] = -400.0;
                continue;
            }
            const double lf = log(f);
            const double da = -6.0 * exp(p * (lf - lf6a));
            const double db = topLayer ? 0.0 : -6.0 * exp(p * (lf - lf6b));
            const double d16 = -6.0 * exp(p * (lf - lf16));
            const double dm = da + (db - da) * t;
            const double dh = hs * (dm + d16) - d16;
            const double tilt = tone * tanh(0.7 * log2(f / 800.0));
            // Felt harder than the measured hammers' lifts the upper partials
            // past even the hardest strike: up to 3.5 dB an octave above 700 Hz.
            const double lift = h > 0.0 ? min(3.5 * h * max(log2(f / 700.0), 0.0), 12.0) : 0.0;
            const double l = e16 + max(dh, -90.0) + tilt + lift;
            lv[n - 1] = l;
            top = max(top, l);
        }
        // Quiet partials are left out; more of them when many voices sound.
        const double over = clamp((phasors - 0.7 * kBudget) / (0.5 * kBudget), 0.0, 1.0);
        const double floorDb = top - 60.0 + 20.0 * over;

        // The unison strings: their offsets (cents, centred on their balance
        // so the note keeps its pitch), balance and decay.
        const int strings = key <= 22 ? 1 : (key <= 37 ? 2 : 3);
        const double sp = atKey(splitAt, m) * 1.2 * splitScale[idx] * unison;
        Array<double, 3> off = {-0.5 * sp, 0.1 * sp, 0.5 * sp};
        if (strings == 2) {
            off[0] = -0.5 * sp;
            off[1] = 0.5 * sp;
        }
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
        const double dt = 1.0 / fs;
        Random& dice = noise[v];
        dice.seed(7919 + key * 131);
        for (int n = 1; n <= count; ++n) {
            const double l = lv[n - 1];
            const double phase = twoPi * dice.next();
            const double side = dice.next();
            if (l < floorDb) continue;
            const double a = dbToGain(l);
            const double f = fq[n - 1];
            // Below 250 Hz most partials reach the pair in phase, above it most apart.
            const bool toA = f < 250.0 ? side < 0.78 : (f < 4000.0 ? side < 0.12 : side < 0.3);
            const double rAfter = grid(afterGrid, m, f);
            const double rPrompt = grid(promptGrid, m, f);
            const double share = dbToGain(grid(shareGrid, m, f));
            if (n > 12) {
                // One phasor, at the rate that meets the two stages' level at 0.4 s.
                const double at4 =
                    (1.0 - share) * dbToGain(-0.4 * rPrompt) + share * dbToGain(-0.4 * rAfter);
                addPhasor(s, toA, a, f, -gainToDb(at4) / 0.4, phase, dt);
                continue;
            }
            // Two stages: a prompt share at the partial's own frequency, and
            // the aftersound, which the strings share (beating) up to the
            // fourth partial; above it, a pair: the prompt and one aftersound
            // a little off it, so the two beat while both sound.
            addPhasor(s, toA, a * (1.0 - share), f, rPrompt, phase, dt);
            if (n <= 4 && strings > 1 && sp > 1e-4) {
                for (int j = 0; j < strings; ++j)
                    addPhasor(s, toA, a * share * wt[j] / wsum, f * exp2(off[j] / 1200.0),
                              rAfter * sd[j], phase, dt);
            } else {
                const double sh = (n % 2 == 0 ? 0.35 : -0.35) * sp;
                addPhasor(s, toA, a * share, f * exp2(sh / 1200.0), rAfter, phase, dt);
            }
        }

        // The level: the key's hardest strike at unit energy, the strike's
        // own level, and the keys' balance.
        s.expr = voiceVolume(v);
        s.gain = kOut * dbToGain(keyNorm[idx] + lvDb + contourDb(m));
        s.d1 = 1.0 - dbToGain(-18.0);
        s.d2 = dbToGain(-18.0);
        s.mul1 = 1.0;
        s.mul2 = 1.0;

        // The pan: the direct sound's (the hammer's place under the pair),
        // falling in about 25 ms toward the sustain's.
        s.ildDirect = 2.0 * atKey(directIldAt, m);
        s.ildSustain = atKey(sustainIldAt, m) + panScatter[idx];
        s.ildMix = 1.0;
        s.ildFall = exp(-kTick / (0.025 * fs));
        const double gl = dbToGain(0.25 * s.ildDirect);
        const double gr = 1.0 / gl;
        s.gal = gl;
        s.gar = gr;
        s.gbl = gl;
        s.gbr = gr;
        s.dgal = 0.0;
        s.dgar = 0.0;
        s.dgbl = 0.0;
        s.dgbr = 0.0;
        s.rotC = cos(turn[idx]);
        s.rotS = sin(turn[idx]);
        s.panL = gl;
        s.panR = gr;
        // The treble reaches the right microphone first (0.7..1 ms from D#6).
        const double itd = m < 86.0 ? 0.0
                                    : (m < 87.0 ? ramp(m, 86.0, 0.0, 87.0, 0.71)
                                                : ramp(m, 87.0, 0.71, 108.0, 1.0));
        s.delayL = roundToInt(itd * 0.001 * fs * min(width.value(), 1.0));

        // The action: noise through a band at the key's centre and a low
        // thump, rising in 1..4 ms and falling at about 200 dB/s, under the
        // note's level; a felt tick in the first few milliseconds, which
        // grows faster than the note with the strike.
        const double topAmp = s.gain * dbToGain(top);
        const double act = action * kChord;
        const double velRel = vel / 127.0;
        s.knockAmp = act * topAmp * dbToGain(knockDb(m) + 4.0 * h) * 1.7;
        s.knockMul = exp(-200.0 * kLn10Over20 * dt);
        s.knockRise = 0.0;
        s.knockRiseK = 1.0 - exp(-1.0 / (ramp(m, 40.0, 0.004, 96.0, 0.001) * fs));
        const double kHz = min(knockHz(m) * (0.85 + 0.3 * hammer), 0.4 * fs);
        knockBand[v].bandpass(kHz, 0.7);
        knockBand[v].clear();
        const double thumpHz = 110.0;
        const double thumpR = exp(-dt / 0.03);
        s.thumpRe = 0.0;
        s.thumpIm = 0.0;
        s.thumpC = thumpR * cos(twoPi * thumpHz * dt);
        s.thumpS = thumpR * sin(twoPi * thumpHz * dt);
        s.thumpRe = act * topAmp * dbToGain(knockDb(m) - 6.0) *
                    (m <= 72.0 ? 1.0 : ramp(m, 72.0, 1.0, 96.0, 0.25));
        s.tickAmp = act * topAmp * dbToGain(-46.0 + 12.0 * log10(velRel) + 6.0 * h);
        s.tickMul = exp(-dt / 0.0015);
        s.tickLast = 0.0;
        dice.seed(1009 + key * 131 + roundToInt(vel));

        // The bridge strikes the undamped top strings.
        const double kick = topAmp * duplex * 2.0;
        if (kick > 0.0)
            for (int j = 0; j < kDuplex; ++j) {
                const double ph = twoPi * dice.next();
                const double g = kick * dbToGain(duplexDb[j]);
                dupRe[j] += g * cos(ph);
                dupIm[j] += g * sin(ph);
                dupQuiet = 0;
            }

        // The vintage drift's own rates (0.12..0.35 Hz) and phases.
        const double tickHz = fs / kTick;
        s.drift1 = twoPi * dice.next();
        s.drift2 = twoPi * dice.next();
        s.driftStep1 = twoPi * (0.12 + 0.1 * dice.next()) / tickHz;
        s.driftStep2 = twoPi * (0.23 + 0.12 * dice.next()) / tickHz;
        s.level = 1.0;
        s.histPos = 0;
        const double cullOver = clamp((phasors - kBudget) / (0.25 * kBudget), 0.0, 1.0);
        s.cullThr = dbToGain(-96.0 + 30.0 * cullOver);
        phasors += s.na + s.nb;
    }

    // A phasor for a partial: amplitude a, frequency f, decay rate (dB/s),
    // starting phase; in the first group (in phase at the pair) or the second.
    void addPhasor(Voice& s, bool toA, double a, double f, double rate, double phase, double dt) {
        bool inA = toA;
        if (inA && s.na >= kHalf) inA = false;
        if (!inA && s.nb >= kHalf) inA = true;
        if (inA && s.na >= kHalf) return;
        const double th = twoPi * f * dt;
        const double r = exp(-min(rate, 400.0) * kLn10Over20 * dt);
        Ph p;
        p.re = a * cos(phase);
        p.im = a * sin(phase);
        p.cb = r * cos(th);
        p.sb = r * sin(th);
        p.c = p.cb;
        p.s = p.sb;
        p.th = th;
        if (inA) {
            s.pa[s.na] = p;
            s.na += 1;
        } else {
            s.pb[s.nb] = p;
            s.nb += 1;
        }
    }

    // The key is up: the dampers fall (none from F6 up), and the key's
    // release thud plays: two humps of low noise over 250 ms.
    void releaseVoice(int v) {
        Voice& s = voice[v];
        if (!s.active) return;
        s.released = true;
        s.relN = 0;
        const double fs = sampleRate();
        const double vel = clamp(voiceVelocity(v) * 127.0, 1.0, 127.0);
        s.thudAmp = action * kChord * kOut * dbToGain(-38.0) * (0.5 + 0.5 * vel / 127.0);
        s.thudN = 0;
        s.thudLen = roundToInt(0.32 * fs);
        s.thudGap = roundToInt(0.07 * fs);
        s.thudK1 = exp(-1.0 / (0.022 * fs));
        s.thudK2 = exp(-1.0 / (0.045 * fs));
        s.thudE1 = 1.0;
        s.thudE2 = 1.0;
        thudBand[v].bandpass(105.0, 0.8);
        thudBand[v].clear();
    }

    // Stolen: it stops now, and what it added over its last 3 ms plays out
    // backwards, fading by a half cosine.
    void stopVoice(int v) {
        Voice& s = voice[v];
        if (s.active) {
            phasors -= s.na + s.nb;
            const int len = min(histLen, s.n);
            const int base = v * histSize;
            for (int j = 0; j < len; ++j) {
                const double w = 0.5 + 0.5 * cos(pi * (j + 1.0) / (len + 1.0));
                const int from = base + ((s.histPos - 1 - j) & histMask);
                const int to = (stealPos + j) & stealMask;
                stealL[to] += w * histL[from];
                stealR[to] += w * histR[from];
            }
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
            sideNow = lidSide * width.at(0);
        }
        for (int i = 0; i < frames; ++i) {
            busL[i] = 0.0;
            busR[i] = 0.0;
            knockBusL[i] = 0.0;
            knockBusR[i] = 0.0;
            undampedAt[i] = 0;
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
        Biquad& tb = thudBand[v];
        Random& dice = noise[v];
        const bool isUndamped = !s.released || s.key >= kUndamped;
        const int base = v * histSize;
        const double thudI1 = 1.0 / (0.022 * sampleRate());
        const double thudI2 = 1.0 / (0.045 * sampleRate());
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
            double wr = 1.0;
            if (s.n < s.rampN) wr = 0.5 - 0.5 * cos(pi * s.n / s.rampN);
            double wl = 1.0;
            const int nl = s.n - s.delayL;
            if (nl <= 0)
                wl = 0.0;
            else if (nl < s.rampN)
                wl = 0.5 - 0.5 * cos(pi * nl / s.rampN);
            s.d1 *= s.mul1;
            s.d2 *= s.mul2;
            s.chokeG *= s.chokeMul;
            if (s.released) ++s.relN;
            if (s.choked) ++s.chokeN;
            const double g = s.gain * s.expr * (s.d1 + s.d2) * s.chokeG;
            s.gal += s.dgal;
            s.gar += s.dgar;
            s.gbl += s.dgbl;
            s.gbr += s.dgbr;
            double l = g * wl * (s.gal * sa + s.gbl * sb);
            double r = g * wr * (s.gar * sa + s.gbr * (s.rotC * sb + s.rotS * sq));
            // The action: the band and the thump through the body, the tick past it.
            if (s.knockAmp != 0.0) {
                s.knockRise += (1.0 - s.knockRise) * s.knockRiseK;
                s.knockAmp *= s.knockMul;
                double kn =
                    s.knockAmp * s.knockRise * kb.process(dice.bipolar() * 1.7320508075688772);
                const double re = s.thumpRe * s.thumpC - s.thumpIm * s.thumpS;
                s.thumpIm = s.thumpRe * s.thumpS + s.thumpIm * s.thumpC;
                s.thumpRe = re;
                kn += s.thumpIm * s.knockRise;
                kn *= s.expr * s.chokeG;
                knockBusL[i] += kn * s.panL;
                knockBusR[i] += kn * s.panR;
                const double nz = dice.bipolar();
                const double tk = s.tickAmp * (nz - s.tickLast) * s.expr;
                s.tickLast = nz;
                s.tickAmp *= s.tickMul;
                l += tk * s.panL * wl;
                r += tk * s.panR * wr;
            }
            // The key's release thud.
            if (s.thudAmp != 0.0) {
                s.thudE1 *= s.thudK1;
                const double t1 = s.thudN * thudI1;
                double env = 0.45 * t1 * s.thudE1 * 2.718281828459045;
                if (s.thudN > s.thudGap) {
                    s.thudE2 *= s.thudK2;
                    const double t2 = (s.thudN - s.thudGap) * thudI2;
                    env += t2 * s.thudE2 * 2.718281828459045;
                }
                const double th =
                    s.thudAmp * env * tb.process(dice.bipolar() * 1.7320508075688772) * s.expr;
                l += th * s.panL;
                r += th * s.panR;
                ++s.thudN;
                if (s.thudN >= s.thudLen) s.thudAmp = 0.0;
            }
            busL[i] += l;
            busR[i] += r;
            histL[base + s.histPos] = l;
            histR[base + s.histPos] = r;
            s.histPos = (s.histPos + 1) & histMask;
        }
    }

    // Every kTick frames of a voice: the pitch's drift and bend, the
    // dampers, the pan's next steps, and the partials too quiet to keep.
    // False once it has died away.
    bool control(int v, int i) {
        Voice& s = voice[v];
        const double fs = sampleRate();
        const double m = s.key;
        // The pitch now against the strike's: bend and the vintage drift.
        double cents = 0.0;
        if (character > 1.5) {
            s.drift1 += s.driftStep1;
            s.drift2 += s.driftStep2;
            if (s.drift1 > twoPi) s.drift1 -= twoPi;
            if (s.drift2 > twoPi) s.drift2 -= twoPi;
            cents = (character - 1.5) / 1.5 * (1.0 * sin(s.drift1) + 0.5 * sin(s.drift2));
        }
        const double bend = voiceHz(v, i) / mtof(m) / s.bend0;
        const double eps = bend * exp2(cents / 1200.0) - 1.0;
        if (abs(eps - s.eps) > 1e-9) {
            s.eps = eps;
            retune(s.pa, s.na, eps);
            retune(s.pb, s.nb, eps);
        }
        // The dampers: once the key is up (none from F6 up), the fast share
        // falls at 45 dB/s and the residual at 11 dB/s (then faster), both
        // coming on over 4 ms; the upper partials fall faster still. A key
        // struck again dies away in a quarter of a second.
        double r1 = 0.0;
        double r2 = 0.0;
        if (s.released && s.key < kUndamped) {
            const double x = damper;
            const double on = clamp(s.relN / (0.004 * fs), 0.0, 1.0);
            r1 = on * damperRate(x);
            r2 = on * (s.relN < 1.2 * x * fs ? 11.0 : 30.0) / x;
            if (!s.hfDamped) {
                s.hfDamped = true;
                hfDamp(s.pa, s.na, x);
                hfDamp(s.pb, s.nb, x);
            }
        }
        s.mul1 = exp(-r1 * kLn10Over20 / fs);
        s.mul2 = exp(-r2 * kLn10Over20 / fs);
        if (s.choked) {
            const double on = clamp(s.chokeN / (0.003 * fs), 0.0, 1.0);
            s.chokeMul = exp(-250.0 * on * kLn10Over20 / fs);
        }
        s.expr = voiceVolume(v);
        // The pan's next steps.
        s.ildMix *= s.ildFall;
        const double ild = s.ildSustain + (s.ildDirect - s.ildSustain) * s.ildMix;
        const double al = dbToGain(0.25 * ild);
        const double inv = 1.0 / kTick;
        s.dgal = (al - s.gal) * inv;
        s.dgar = (1.0 / al - s.gar) * inv;
        s.dgbl = (al - s.gbl) * inv;
        s.dgbr = (1.0 / al - s.gbr) * inv;
        // Quiet partials go: below the voice's cull threshold at the output.
        const double scale = s.gain * s.expr * (s.d1 + s.d2) * s.chokeG;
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
            s.tickAmp = 0.0;
        }
        const double out = sqrt(energy) * scale;
        s.level = clamp((gainToDb(out) + 60.0) / 50.0, 0.0, 1.0);
        const bool busy = s.knockAmp != 0.0 || s.thudAmp != 0.0;
        if (s.n > s.rampN + s.delayL && s.na + s.nb == 0 && !busy) return false;
        if (s.n > s.rampN + s.delayL && out < 1e-5 && !busy) return false;
        if (s.choked && s.chokeG < 1e-5 && s.thudAmp == 0.0) return false;
        return true;
    }

    // The dampers on the upper partials: 8 dB/s more a kHz (at Damper 100%).
    void hfDamp(Array<Ph, kHalf>& ps, int count, double x) {
        const double fs = sampleRate();
        int k = 0;
        for (Ph& p : ps) {
            if (k == count) break;
            ++k;
            const double fk = p.th * fs / twoPi / 1000.0;
            const double g = exp(-8.0 * fk / x * kLn10Over20 / fs);
            p.cb *= g;
            p.sb *= g;
            p.c *= g;
            p.s *= g;
        }
    }

    // The steps of the first `count` phasors for a pitch change eps: a small
    // change by series (drift), a large one exactly (a bend).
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

    // The buses: the stolen voices' tails, the top strings and the harp, the
    // action and the harp through the body, the lid, the room, the width and
    // the volume.
    void mixDown(Block& io, int frames) {
        const double fs = sampleRate();
        const double dt = 1.0 / fs;
        const double feed = 0.0012 * sympathetic;
        const bool roomOn = spaceNow != 3;
        const int harpHold = roundToInt(0.05 * fs);
        const int dupHold = roundToInt(0.05 * fs);
        for (int i = 0; i < frames; ++i) {
            double l = busL[i] + stealL[stealPos];
            double r = busR[i] + stealR[stealPos];
            stealL[stealPos] = 0.0;
            stealR[stealPos] = 0.0;
            stealPos = (stealPos + 1) & stealMask;
            // The top strings, ringing on from each strike.
            double dl = 0.0;
            double dr = 0.0;
            if (dupQuiet < dupHold) {
                double sum = 0.0;
                for (int j = 0; j < kDuplex; ++j) {
                    const double re = dupRe[j] * dupC[j] - dupIm[j] * dupS[j];
                    dupIm[j] = dupRe[j] * dupS[j] + dupIm[j] * dupC[j];
                    dupRe[j] = re;
                    dl += dupL[j] * dupIm[j];
                    dr += dupR[j] * dupIm[j];
                    sum += abs(re) + abs(dupIm[j]);
                }
                if (sum > 1e-9) {
                    dupQuiet = 0;
                } else {
                    ++dupQuiet;
                    if (dupQuiet == dupHold)
                        for (int j = 0; j < kDuplex; ++j) {
                            dupRe[j] = 0.0;
                            dupIm[j] = 0.0;
                        }
                }
            }
            // The harp opens while two or more strings ring undamped, fed by
            // the strings.
            const double openTarget = undampedAt[i] >= 2 ? 1.0 : 0.0;
            harpOpen += (openTarget - harpOpen) * harpOpenK;
            const double drive = 0.5 * (l + r) * feed * harpOpen;
            double hl = 0.0;
            double hr = 0.0;
            if (drive != 0.0) harpQuiet = 0;
            if (harpQuiet < harpHold) {
                double sum = 0.0;
                const int w = harpWrite;
                harpWrite = (harpWrite + 1) & harpMask;
                for (int j = 0; j < kHarp; ++j) {
                    const int o = j * harpStride;
                    const double ya = harpBuf[o + ((w - harpWhole[j]) & harpMask)];
                    const double yb = harpBuf[o + ((w - harpWhole[j] - 1) & harpMask)];
                    const double y = ya + harpFrac[j] * (yb - ya);
                    harpLow[j] += harpLowK * (y - harpLow[j]);
                    harpBuf[o + harpWrite] = drive + harpLow[j] * harpGain[j];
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
                // Silent: the rings hold only dust, which waits (none of it
                // denormal) for the harp's next opening.
                if (harpQuiet == harpHold)
                    for (int j = 0; j < kHarp; ++j) harpLow[j] = 0.0;
            }
            harpEnergy += ((hl + dl) * (hl + dl) + (hr + dr) * (hr + dr) - harpEnergy) * 0.0005;
            l += dl;
            r += dr;
            // The action and the harp through the body.
            double kl = knockBusL[i] + 0.8 * hl + 0.3 * hr;
            double kr = knockBusR[i] + 0.8 * hr + 0.3 * hl;
            if (kl != 0.0 || kr != 0.0) bodyQuiet = 0;
            if (bodyQuiet < 9600) {
                ++bodyQuiet;
                for (int j = 0; j < 9; ++j) {
                    kl = bodyEq[j].process(kl);
                    kr = bodyEq[9 + j].process(kr);
                }
                const double bodyGain = 0.708;  // -3 dB
                l += kl * bodyGain;
                r += kr * bodyGain;
            }
            // The lid.
            l = lidDip[0].process(lidShelf[0].process(l));
            r = lidDip[1].process(lidShelf[1].process(r));
            // The room.
            wetNow += (wetGain * spaceMix.at(i) - wetNow) * smoothK;
            double wl = 0.0;
            double wr = 0.0;
            if (roomOn || roomQuiet < 9600 * 8) {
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
                const double hh = 0.35355339059327373;  // 1 / sqrt(8)
                const double xin = feedIn * (inL + inR + 0.5 * (el + er));
                const double xd = feedIn * (inL - inR + 0.5 * (el - er));
                lineWrite = (lineWrite + 1) & lineMask;
                lineBuf[0 * lineStride + lineWrite] = hh * (b0 + b4) + xin;
                lineBuf[1 * lineStride + lineWrite] = hh * (b1 + b5) + xd;
                lineBuf[2 * lineStride + lineWrite] = hh * (b2 + b6) - xin;
                lineBuf[3 * lineStride + lineWrite] = hh * (b3 + b7) + xd;
                lineBuf[4 * lineStride + lineWrite] = hh * (b0 - b4) + xin;
                lineBuf[5 * lineStride + lineWrite] = hh * (b1 - b5) - xd;
                lineBuf[6 * lineStride + lineWrite] = hh * (b2 - b6) + xin;
                lineBuf[7 * lineStride + lineWrite] = hh * (b3 - b7) - xd;
                // The late field at the spaced pair: two orthogonal sums of
                // the lines, nearly uncorrelated.
                const double tl = o[0] - o[2] + o[4] + o[6] + o[1] - o[3] - o[5] + o[7];
                const double tr = o[1] + o[3] - o[5] + o[7] - o[0] - o[2] - o[4] + o[6];
                wl = lidEr * el + tailGain * tl;
                wr = lidEr * er + tailGain * tr;
                if (abs(wl) + abs(wr) > 1e-10)
                    roomQuiet = 0;
                else
                    ++roomQuiet;
            }
            l += wetNow * wl;
            r += wetNow * wr;
            // The pair's width (a closed lid's narrower).
            sideNow += (lidSide * width.at(i) - sideNow) * smoothK;
            const double mid = 0.5 * (l + r);
            const double sd = 0.5 * (l - r) * sideNow;
            l = mid + sd;
            r = mid - sd;
            const double vol = volume.at(i) <= -48.0 ? 0.0 : dbToGain(volume.at(i) + kOutTrimDb);
            l = safety(knee(l) * vol);
            r = safety(knee(r) * vol);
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
        for (int i = 0; i < kHarp * harpStride; ++i) harpBuf[i] = 0.0;
        for (int j = 0; j < kHarp; ++j) harpLow[j] = 0.0;
        harpWrite = 0;
    }

    // The piano's own peaks, before Volume and the -6 dB output trim: nothing
    // changes up to -2.5 dBFS, and the rare pile-up of struck chords bends
    // smoothly towards 0 dBFS.
    double knee(double x) const {
        const double a = abs(x);
        if (a <= 0.75) return x;
        return sign(x) * (0.75 + 0.25 * tanh((a - 0.75) / 0.25));
    }

    // A ceiling for the rare pile-up: nothing changes up to +6 dBFS, and
    // beyond it the peaks bend smoothly towards +12 dBFS.
    double safety(double x) const {
        const double a = abs(x);
        if (a <= 2.0) return x;
        return sign(x) * (2.0 + 2.0 * tanh((a - 2.0) * 0.5));
    }

    // What an editor shows: each key's level, the output, the harp.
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
        harpLevel.set(clamp((10.0 * log10(harpEnergy + 1e-20) + 80.0) / 50.0, 0.0, 1.0));
    }

    // --- The editor: the open concert grand ------------------------------------------------
    //
    // An open concert grand seen from the bench, against pleated ivory studio
    // curtains. The raised lid stands on its stick over the champagne-gold
    // plate and its soundholes, the spruce soundboard, the copper bass
    // strings and silver treble strings, and the crimson hitch-pin felt; the
    // strings glow as the open strings ring, and the lid lowers and shades
    // the harp as Lid comes down. The music desk shows the name, the control
    // under the pointer and the output's level. Below them are the ebony deck
    // with the Piano, Strings and Space controls (Space with its four-way
    // selector), the fallboard, the crimson felt, and all 88 keys, which play.

    static constexpr double kEdW = 1100.0;
    static constexpr double kEdH = 560.0;
    static constexpr double kRimTop = 214.0;  // the near rim: the harp's view ends here
    static constexpr double kDeckTop = 224.0;
    static constexpr double kDeckBottom = 346.0;
    static constexpr double kDeckLeft = 24.0;
    static constexpr double kDeckRight = 1076.0;
    static constexpr double kFallTop = 350.0;  // the fallboard
    static constexpr double kFeltTop = 376.0;
    static constexpr double kKeysTop = 383.0;
    static constexpr double kKeysBottom = 517.0;
    static constexpr double kSlipBottom = 529.0;
    static constexpr double kFloorTop = 538.0;
    static constexpr double kKeysLeft = 40.0;
    static constexpr double kKeysRight = 1060.0;
    static constexpr double kBlackLength = 86.0;
    static constexpr double kCaseLeft = 18.0;  // the cheek blocks' outer edges
    static constexpr double kCaseRight = 1082.0;
    static constexpr double kDeskLeft = 360.0;  // the music desk
    static constexpr double kDeskRight = 740.0;
    static constexpr double kDeskTop = 146.0;
    static constexpr double kKnobY = 280.0;
    static constexpr double kKnobR = 18.0;
    static constexpr double kSelX = 750.0;  // the Space selector's pills
    static constexpr double kSelTop = 252.0;
    static constexpr double kSelW = 68.0;
    static constexpr double kSelH = 17.0;
    static constexpr double kSelStep = 21.0;
    static constexpr int kKnobs = 15;
    static constexpr int kChampagne = 0xd9bd82;  // brushed champagne gold
    static constexpr int kChampagneLit = 0xfff0c8;
    static constexpr int kGlowGold = 0xffd58a;  // the strings' and keys' light
    static constexpr int kIvoryText = 0xece3cf;

    // The knobs: 0 Lid, 1 Hammer, 2 Dynamics, 3 Tone, 4 Damper, 5 Action,
    // 6 Unison, 7 Sympathetic, 8 Duplex, 9 Character, 10 Stretch,
    // 11 Space Mix, 12 Space Decay, 13 Width, 14 Volume.
    Array<double, 15> knobX = {61.7,  125.0, 188.3, 251.7, 315.0, 378.3, 449.5, 512.5,
                               575.5, 638.5, 701.5, 852.0, 914.0, 976.0, 1038.0};

    // The deck's three sections: left edges and widths.
    Array<double, 3> sectionX = {30.0, 418.0, 741.0};
    Array<double, 3> sectionW = {380.0, 315.0, 329.0};

    // The editor's own state.
    Array<double, 88> keyL;
    Array<double, 88> keyR;
    Array<bool, 88> keyBlack;
    bool keysLaid = false;
    bool plateShadow = false;  // drawing the plate's shadow, not the plate
    int hotKnob = -1;
    int hotPill = -1;
    int hotKey = -1;
    int dragging = 0;  // 1 a knob, 2 the keys
    int dragKnob = -1;
    double knobPos = 0.0;
    int heldKey = -1;  // the key the mouse holds down (0..87)
    double heldVelocity = 0.0;

    void editor(Editor& e) {
        e.size(kEdW, kEdH);
        layoutKeys();
    }

    // --- Parameters by knob ---------------------------------------------------------------

    double knobNorm(int k) const {
        if (k == 0) return lid.normalized();
        if (k == 1) return hammer.normalized();
        if (k == 2) return dynamics.normalized();
        if (k == 3) return tone.normalized();
        if (k == 4) return damper.normalized();
        if (k == 5) return action.normalized();
        if (k == 6) return unison.normalized();
        if (k == 7) return sympathetic.normalized();
        if (k == 8) return duplex.normalized();
        if (k == 9) return character.normalized();
        if (k == 10) return stretch.normalized();
        if (k == 11) return spaceMix.normalized();
        if (k == 12) return spaceDecay.normalized();
        if (k == 13) return width.normalized();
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
        if (k == 0) knobOne(lid, how, v);
        if (k == 1) knobOne(hammer, how, v);
        if (k == 2) knobOne(dynamics, how, v);
        if (k == 3) knobOne(tone, how, v);
        if (k == 4) knobOne(damper, how, v);
        if (k == 5) knobOne(action, how, v);
        if (k == 6) knobOne(unison, how, v);
        if (k == 7) knobOne(sympathetic, how, v);
        if (k == 8) knobOne(duplex, how, v);
        if (k == 9) knobOne(character, how, v);
        if (k == 10) knobOne(stretch, how, v);
        if (k == 11) knobOne(spaceMix, how, v);
        if (k == 12) knobOne(spaceDecay, how, v);
        if (k == 13) knobOne(width, how, v);
        if (k == 14) knobOne(volume, how, v);
    }

    // Tone centres on 0 dB.
    bool knobBipolar(int k) const { return k == 3; }

    // As the parameters' own activeUnless says: no room, no room controls.
    bool knobActive(int k) const {
        if (k == 11 || k == 12) return space.index() != 3;
        return true;
    }

    void knobLabel(Canvas& g, int k, double x, double y) const {
        const Array<const char*, 15> names = {"LID",    "HAMMER",    "DYNAMICS", "TONE",
                                              "DAMPER", "ACTION",    "UNISON",   "SYMPATHETIC",
                                              "DUPLEX", "CHARACTER", "STRETCH",  "SPACE MIX",
                                              "DECAY",  "WIDTH",     "VOLUME"};
        g.fillText(names[k], x, y);
    }

    // The readout's longer names.
    void knobTitle(Canvas& g, int k, double x, double y) const {
        if (k == 12) {
            g.fillText("SPACE DECAY", x, y);
            return;
        }
        knobLabel(g, k, x, y);
    }

    void knobValue(Canvas& g, int k, double x, double y) const {
        if (k == 0) g.fillText(lid.text(), x, y);
        if (k == 1) g.fillText(hammer.text(), x, y);
        if (k == 2) g.fillText(dynamics.text(), x, y);
        if (k == 3) g.fillText(tone.text(), x, y);
        if (k == 4) g.fillText(damper.text(), x, y);
        if (k == 5) g.fillText(action.text(), x, y);
        if (k == 6) g.fillText(unison.text(), x, y);
        if (k == 7) g.fillText(sympathetic.text(), x, y);
        if (k == 8) g.fillText(duplex.text(), x, y);
        if (k == 9) g.fillText(character.text(), x, y);
        if (k == 10) g.fillText(stretch.text(), x, y);
        if (k == 11) g.fillText(spaceMix.text(), x, y);
        if (k == 12) g.fillText(spaceDecay.text(), x, y);
        if (k == 13) g.fillText(width.text(), x, y);
        if (k == 14) g.fillText(volume.text(), x, y);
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
            const double dy = y - kKnobY;
            const double rr = kKnobR + 6.0;
            if (dx * dx + dy * dy <= rr * rr) return k;
        }
        return -1;
    }

    int pillAt(double x, double y) const {
        if (x < kSelX - 2.0 || x >= kSelX + kSelW + 2.0) return -1;
        for (int j = 0; j < 4; ++j) {
            const double py = kSelTop + j * kSelStep;
            if (y >= py - 2.0 && y < py + kSelH + 2.0) return j;
        }
        return -1;
    }

    // The harp's opening, inside the rim: its far edge (straight along the
    // hinge, then the bent side falling to the near rim), and its sides.
    double harpTop(double x) const {
        if (x <= 868.0) return 104.0 + 4.0 * (x - 77.0) / 791.0;
        const double t = clamp((x - 868.0) / 182.0, 0.0, 1.0);
        return 108.0 + 106.0 * pow(t, 1.8);
    }
    double harpLeft(double y) const { return 46.0 + 31.0 * (kRimTop - y) / 110.0; }
    double harpRight(double y) const {
        if (y <= 108.0) return 868.0;
        return 868.0 + 182.0 * pow(clamp((y - 108.0) / 106.0, 0.0, 1.0), 1.0 / 1.8);
    }

    // The case's outer edge: the spine, the far rim and the bent side.
    double caseTop(double x) const {
        if (x <= 872.0) return 90.0 + 4.0 * (x - 60.0) / 812.0;
        const double t = clamp((x - 872.0) / 210.0, 0.0, 1.0);
        return 94.0 + 128.0 * pow(t, 1.8);
    }

    // How far the lid stands open, 0..1, and its rise above the hinge.
    double lidOpen() const { return clamp(lid.normalized(), 0.0, 1.0); }
    double lidRise() const { return 14.0 + 70.0 * lidOpen(); }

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

    // A thin brushed-gold rule.
    void hairline(Canvas& g, double x0, double x1, double y, double alpha) {
        g.fillStyle(kChampagne);
        g.globalAlpha(alpha);
        g.fillRect(min(x0, x1), y - 0.35, abs(x1 - x0), 0.7);
        g.globalAlpha(1.0);
    }

    // A small gold diamond.
    void diamond(Canvas& g, double x, double y, double s, double alpha) {
        g.fillStyle(kChampagne);
        g.globalAlpha(alpha);
        g.beginPath();
        g.moveTo(x, y - s);
        g.lineTo(x + s, y);
        g.lineTo(x, y + s);
        g.lineTo(x - s, y);
        g.closePath();
        g.fill();
        g.globalAlpha(1.0);
    }

    // Piano lacquer: deep black, a cool sheen falling down it, and the
    // studio light's reflection as a soft band.
    void lacquer(Canvas& g, double x, double y, double w, double h, double radius) {
        g.linearGradient(0, y, 0, y + h, 0x1d1d20, 0x060607);
        g.beginPath();
        g.roundRect(x, y, w, h, radius);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.32);
        g.fillRect(x + radius, y + 0.6, w - 2.0 * radius, 0.8);
        g.globalAlpha(0.05);
        g.fillRect(x + radius, y + 1.6, w - 2.0 * radius, max(1.0, h * 0.28));
        g.fillStyle(0x000000);
        g.globalAlpha(0.6);
        g.fillRect(x + radius, y + h - 1.0, w - 2.0 * radius, 1.0);
        g.globalAlpha(1.0);
    }

    // --- The studio: curtains and floor ---------------------------------------------------

    void drawCurtains(Canvas& g) {
        g.linearGradient(0, 0, 0, kFloorTop, 0xf3eadb, 0xd6c6aa);
        g.fillRect(0, 0, kEdW, kFloorTop);
        // The pleats: each a crease, its swell catching the light, the next crease.
        double x = -8.0;
        int i = 0;
        while (x < kEdW) {
            const double p = 22.0 + 20.0 * grainAt(i * 3 + 17);
            const double deep = 0.35 + 0.4 * grainAt(i * 5 + 29);
            g.globalAlpha(deep);
            g.linearGradient(x, 0, x + p * 0.45, 0, 0xb3a184, 0xfaf4e8);
            g.fillRect(x, 0, p * 0.45, kFloorTop);
            g.linearGradient(x + p * 0.45, 0, x + p, 0, 0xfaf4e8, 0xb3a184);
            g.fillRect(x + p * 0.45, 0, p * 0.55, kFloorTop);
            // The fine shine at the top of the swell.
            g.fillStyle(0xffffff);
            g.globalAlpha(0.1 + 0.1 * grainAt(i * 7 + 3));
            g.fillRect(x + p * 0.38, 0, 1.2, kFloorTop);
            x += p;
            ++i;
        }
        g.globalAlpha(1.0);
        // The fabric's sheen: faint creases across, low down where it gathers.
        g.fillStyle(0x8a7a60);
        g.globalAlpha(0.06);
        g.beginPath();
        for (int j = 0; j < 70; ++j) {
            const double cx = grainAt(j + 301) * kEdW;
            const double cy = 120.0 + grainAt(j + 401) * (kFloorTop - 130.0);
            g.ellipse(cx, cy, 6.0 + 16.0 * grainAt(j + 501), 0.7);
        }
        g.fill();
        g.globalAlpha(1.0);
        // The heading's gathered shadow, and the studio light from above.
        g.fillStyle(0x5a4a34);
        for (int j = 0; j < 10; ++j) {
            g.globalAlpha(0.05);
            g.fillRect(0, 0, kEdW, 1.0 + j * 1.6);
        }
        g.globalAlpha(1.0);
        glow(g, 470.0, 10.0, 560.0, 0xfff8ea, 0.3, 18);
        // Darker towards the corners.
        g.fillStyle(0x3a2e1e);
        for (int j = 0; j < 14; ++j) {
            g.globalAlpha(0.018);
            g.fillRect(0, 0, 4.0 + j * 5.0, kFloorTop);
            g.fillRect(kEdW - 4.0 - j * 5.0, 0, 4.0 + j * 5.0, kFloorTop);
        }
        g.globalAlpha(1.0);
    }

    void drawFloor(Canvas& g) {
        const double y = kFloorTop, h = kEdH - kFloorTop;
        g.linearGradient(0, y, 0, kEdH, 0xa8692f, 0x7a4519);
        g.fillRect(0, y, kEdW, h);
        // Boards running away from the bench, and their grain.
        g.strokeStyle(0x3a1e08);
        g.globalAlpha(0.4);
        g.lineWidth(0.8);
        g.beginPath();
        for (int j = -14; j <= 14; ++j) {
            const double x0 = 550.0 + j * 62.0;
            g.moveTo(x0, y);
            g.lineTo(550.0 + j * 62.0 * 1.12, kEdH);
        }
        g.stroke();
        g.fillStyle(0xe8a868);
        g.globalAlpha(0.12);
        g.beginPath();
        for (int j = 0; j < 140; ++j)
            g.rect(grainAt(j + 801) * kEdW, y + 2.0 + grainAt(j + 901) * (h - 3.0),
                   10.0 + 40.0 * grainAt(j + 1001), 0.6);
        g.fill();
        g.globalAlpha(1.0);
        // The piano's shadow pooled under it.
        g.fillStyle(0x000000);
        for (int j = 0; j < 8; ++j) {
            g.globalAlpha(0.09);
            g.fillRect(kCaseLeft - 10.0 + j * 2.0, y, kCaseRight - kCaseLeft + 20.0 - j * 4.0,
                       1.5 + j * 1.6);
        }
        g.globalAlpha(1.0);
    }

    // --- The lid and its stick ------------------------------------------------------------

    // The raised lid's outline: its front edge up from the hinge, the long
    // curve of its top, and the tail rounding back down to the hinge.
    void lidPath(Canvas& g, double dx, double dy) {
        const double rise = lidRise(), hy = 90.0;
        g.beginPath();
        g.moveTo(64.0 + dx, caseTop(64.0) + dy);
        g.lineTo(128.0 + dx, hy - 0.42 * rise + dy);
        g.bezierCurveTo(380.0 + dx, hy - 0.8 * rise + dy, 640.0 + dx, hy - 1.0 * rise + dy,
                        830.0 + dx, hy - rise + dy);
        g.bezierCurveTo(876.0 + dx, hy - rise + dy, 918.0 + dx, hy - 0.3 * rise + dy, 900.0 + dx,
                        caseTop(900.0) + dy);
        g.lineTo(64.0 + dx, caseTop(64.0) + dy);
        g.closePath();
    }

    void drawLidShadow(Canvas& g) {
        // Thrown back onto the curtains by the studio light.
        g.fillStyle(0x3a2c1a);
        for (int j = 0; j < 4; ++j) {
            g.globalAlpha(0.035 + 0.015 * lidOpen());
            lidPath(g, 6.0 + j * 4.0, -1.0 + j * 1.0);
            g.fill();
        }
        g.globalAlpha(1.0);
    }

    void drawStick(Canvas& g) {
        const double o = lidOpen();
        const double show = clamp((o - 0.08) / 0.25, 0.0, 1.0);
        if (show <= 0.0) return;
        const double rise = lidRise();
        const double x0 = 1004.0, y0 = 158.0;
        const double x1 = 846.0, y1 = 90.0 - 0.84 * rise;
        g.lineCap(LineCap::Round);
        g.globalAlpha(0.35 * show);
        g.strokeStyle(0x2a2014);
        g.lineWidth(5.0);
        g.beginPath();
        g.moveTo(x0 + 6.0, y0 + 2.0);
        g.lineTo(x1 + 12.0, y1 + 4.0);
        g.stroke();
        g.globalAlpha(show);
        g.strokeStyle(0x060607);
        g.lineWidth(4.6);
        g.beginPath();
        g.moveTo(x0, y0);
        g.lineTo(x1, y1);
        g.stroke();
        g.strokeStyle(0xb8b8bc);
        g.globalAlpha(0.55 * show);
        g.lineWidth(0.9);
        g.beginPath();
        g.moveTo(x0 - 1.2, y0 - 1.0);
        g.lineTo(x1 - 1.2, y1 - 1.0);
        g.stroke();
        // Its brass cup on the rim.
        g.globalAlpha(show);
        g.radialGradient(x0 - 1.0, y0 - 1.0, 0.3, 5.0, 0xfbe6b0, 0x7a5a22);
        g.beginPath();
        g.ellipse(x0, y0 + 1.0, 5.0, 2.6);
        g.fill();
        g.globalAlpha(1.0);
        g.lineCap(LineCap::Butt);
    }

    void drawLid(Canvas& g) {
        const double o = lidOpen(), rise = lidRise(), hy = 90.0;
        // The underside: black lacquer.
        g.linearGradient(0, hy - rise, 0, hy + 4.0, 0x202024, 0x050506);
        lidPath(g, 0.0, 0.0);
        g.fill();
        // The open harp mirrored in it: a warm glow down by the hinge, and
        // the strings as faint lines.
        g.linearGradient(0, hy - 0.5 * rise, 0, hy + 2.0, 0x000000, 0x4a3418);
        g.globalAlpha(0.2 + 0.2 * o);
        lidPath(g, 0.0, 0.0);
        g.fill();
        g.strokeStyle(0xe8c88a);
        g.globalAlpha(0.05 + 0.05 * o);
        g.lineWidth(0.6);
        g.beginPath();
        for (double x = 140.0; x < 860.0; x += 4.6) {
            const double base = caseTop(x) - 3.0;
            g.moveTo(x, base);
            g.lineTo(x + 0.08 * rise, base - 0.3 * rise * (1.0 - 0.35 * (x - 140.0) / 720.0));
        }
        g.stroke();
        harpShine(g, 0.4 + 0.6 * o);
        // The studio light along it: a long soft band and a fine streak.
        g.fillStyle(0xffffff);
        g.globalAlpha(0.05 + 0.04 * o);
        g.beginPath();
        g.moveTo(170.0, hy - 0.46 * rise);
        g.bezierCurveTo(400.0, hy - 0.74 * rise, 620.0, hy - 0.9 * rise, 800.0, hy - 0.9 * rise);
        g.lineTo(800.0, hy - 0.72 * rise);
        g.bezierCurveTo(620.0, hy - 0.72 * rise, 400.0, hy - 0.58 * rise, 170.0, hy - 0.34 * rise);
        g.closePath();
        g.fill();
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.22);
        g.lineWidth(1.0);
        g.beginPath();
        g.moveTo(150.0, hy - 0.44 * rise + 3.0);
        g.bezierCurveTo(390.0, hy - 0.79 * rise + 3.0, 640.0, hy - 0.98 * rise + 3.0, 826.0,
                        hy - 0.98 * rise + 3.0);
        g.stroke();
        // Its gold-lined top edge and the long brass hinge.
        g.strokeStyle(kChampagne);
        g.globalAlpha(0.9);
        g.lineWidth(1.4);
        g.beginPath();
        g.moveTo(128.0, hy - 0.42 * rise);
        g.bezierCurveTo(380.0, hy - 0.8 * rise, 640.0, hy - 1.0 * rise, 830.0, hy - rise);
        g.stroke();
        g.strokeStyle(0x0a0a0b);
        g.globalAlpha(1.0);
        g.lineWidth(1.6);
        g.beginPath();
        g.moveTo(64.0, caseTop(64.0));
        g.lineTo(128.0, hy - 0.42 * rise);
        g.stroke();
        g.strokeStyle(0xc9a862);
        g.globalAlpha(0.7);
        g.lineWidth(1.6);
        g.beginPath();
        g.moveTo(70.0, caseTop(70.0) - 1.2);
        g.lineTo(896.0, caseTop(896.0) - 1.2);
        g.stroke();
        g.fillStyle(0x3a2a0e);
        g.globalAlpha(0.6);
        g.beginPath();
        for (double x = 90.0; x < 890.0; x += 40.0) g.rect(x, caseTop(x) - 2.2, 1.0, 2.0);
        g.fill();
        g.globalAlpha(1.0);
    }

    // The harp's glow on the lid's underside as the open strings ring.
    void harpShine(Canvas& g, double strength) {
        const double hl = clamp(harpLevel.get(), 0.0, 1.0);
        if (hl <= 0.01) return;
        const double rise = lidRise();
        glow(g, 470.0, 90.0 - 0.2 * rise, 260.0, kGlowGold, 0.16 * hl * strength, 30);
    }

    // --- The case and the open harp -------------------------------------------------------

    void casePath(Canvas& g) {
        g.beginPath();
        g.moveTo(20.0, kDeckTop);
        g.lineTo(60.0, caseTop(60.0));
        for (double x = 66.0; x <= 1080.0; x += 6.0) g.lineTo(x, caseTop(x));
        g.lineTo(1080.0, kDeckTop);
        g.closePath();
    }

    void harpPath(Canvas& g) {
        g.beginPath();
        g.moveTo(46.0, kRimTop);
        g.lineTo(77.0, 104.0);
        for (double x = 83.0; x <= 1050.0; x += 5.0) g.lineTo(x, harpTop(x));
        g.lineTo(1050.0, kRimTop);
        g.closePath();
    }

    void drawCaseTop(Canvas& g) {
        // The rim's lacquer, lit along its top edge.
        g.linearGradient(0, 88.0, 0, kDeckTop, 0x1e1e21, 0x050506);
        casePath(g);
        g.fill();
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.45);
        g.lineWidth(1.0);
        g.beginPath();
        g.moveTo(60.0, caseTop(60.0) + 0.6);
        for (double x = 66.0; x <= 1080.0; x += 6.0) g.lineTo(x, caseTop(x) + 0.6);
        g.stroke();
        // The studio light caught on the bent side's curve.
        glow(g, 1000.0, 150.0, 70.0, 0xffffff, 0.08, 10);
        g.fillStyle(0xffffff);
        g.globalAlpha(0.1);
        g.beginPath();
        g.moveTo(24.0, kDeckTop - 4.0);
        g.lineTo(60.0, caseTop(60.0) + 4.0);
        g.lineTo(64.0, caseTop(64.0) + 4.0);
        g.lineTo(30.0, kDeckTop - 4.0);
        g.closePath();
        g.fill();
        g.globalAlpha(1.0);
    }

    void drawSoundboard(Canvas& g) {
        // Honey spruce under the strings, its fine straight grain.
        g.linearGradient(0, 104.0, 0, kRimTop, 0xcf9550, 0xa2672e);
        harpPath(g);
        g.fill();
        for (int pass = 0; pass < 2; ++pass) {
            g.fillStyle(pass == 0 ? 0x7a4a1c : 0xffe2a8);
            g.globalAlpha(pass == 0 ? 0.22 : 0.12);
            g.beginPath();
            int row = 0;
            for (double y = 105.5; y < kRimTop; y += 1.6) {
                ++row;
                if ((grainAt(row + 61) < 0.5) != (pass == 0)) continue;
                const double x0 = harpLeft(y) + 1.0, x1 = harpRight(y) - 1.0;
                double x = x0 + grainAt(row + 7) * 40.0;
                int piece = 0;
                while (x < x1) {
                    const double len = min(30.0 + 160.0 * grainAt(row * 5 + piece), x1 - x);
                    g.rect(x, y, len, 0.45 + 0.4 * grainAt(row * 3 + piece));
                    x += len + 4.0 + 24.0 * grainAt(row * 7 + piece + 11);
                    ++piece;
                }
            }
            g.fill();
        }
        g.globalAlpha(1.0);
    }

    // The long maple bridge the strings cross, curving with the case.
    void drawBridge(Canvas& g) {
        for (int pass = 0; pass < 2; ++pass) {
            g.strokeStyle(pass == 0 ? 0x3a1c06 : 0xc0844a);
            g.globalAlpha(pass == 0 ? 0.55 : 0.5);
            g.lineWidth(pass == 0 ? 3.6 : 1.0);
            g.beginPath();
            const double o = pass == 0 ? 0.0 : -1.0;
            g.moveTo(330.0, harpTop(330.0) + 34.0 + o);
            for (double x = 336.0; x <= 1030.0; x += 6.0) {
                const double y = harpTop(x) + 34.0 + o;
                if (y > 186.0) break;
                g.lineTo(x, y);
            }
            g.stroke();
        }
        g.globalAlpha(1.0);
    }

    // The plate's casting: a gradient of champagne gold and its dark edge.
    void plateFill(Canvas& g, double x0, double y0, double x1, double y1) {
        if (plateShadow) {
            g.fillStyle(0x2a1404);
            g.globalAlpha(0.45);
            g.fill();
            g.globalAlpha(1.0);
            return;
        }
        g.linearGradient(x0, y0, x1, y1, 0xf4d896, 0xa87a30);
        g.fill();
        g.strokeStyle(0x5a4214);
        g.globalAlpha(0.7);
        g.lineWidth(0.8);
        g.stroke();
        g.globalAlpha(1.0);
    }

    // A soundhole cut through the plate: its dark wall, the soundboard
    // through it, and the casting's lit lip.
    void soundhole(Canvas& g, double x, double y, double rx, double ry) {
        g.fillStyle(0x3a240c);
        g.beginPath();
        g.ellipse(x, y, rx, ry);
        g.fill();
        g.linearGradient(0, y - ry, 0, y + ry, 0x4a2a0e, 0x9a6430);
        g.beginPath();
        g.ellipse(x + 0.6, y + 1.6, rx - 2.4, ry - 2.6);
        g.fill();
        g.strokeStyle(0xfff0c4);
        g.globalAlpha(0.6);
        g.lineWidth(1.0);
        g.beginPath();
        g.arc(x, y, rx + 0.4, 0.15 * pi, 0.85 * pi);
        g.stroke();
        g.globalAlpha(1.0);
        g.strokeStyle(0x4a3410);
        g.lineWidth(0.8);
        g.beginPath();
        g.ellipse(x, y, rx, ry);
        g.stroke();
    }

    // The plate drawn once as its shadow on the board, once in gold.
    void drawPlate(Canvas& g) {
        plateShadow = true;
        g.save();
        g.translate(2.0, 3.0);
        drawCasting(g);
        g.restore();
        plateShadow = false;
        drawCasting(g);
    }

    void drawCasting(Canvas& g) {
        // The hitch-pin rail along the far edge.
        g.beginPath();
        g.moveTo(80.0, harpTop(80.0) + 1.5);
        for (double x = 85.0; x <= 1046.0; x += 5.0) g.lineTo(x, harpTop(x) + 1.5);
        for (double x = 1046.0; x >= 80.0; x -= 5.0) g.lineTo(x, min(harpTop(x) + 13.0, kRimTop));
        g.closePath();
        plateFill(g, 0.0, 104.0, 0.0, 130.0);
        // The braces, from the front bar back to the rail.
        const Array<double, 5> fx = {150.0, 312.0, 560.0, 700.0, 860.0};
        const Array<double, 5> bx = {226.0, 432.0, 596.0, 742.0, 900.0};
        for (int j = 0; j < 5; ++j) {
            const double w0 = j == 1 ? 12.0 : 9.0, w1 = j == 1 ? 9.0 : 6.5;
            g.beginPath();
            g.moveTo(fx[j] - 0.5 * w0, 196.0);
            g.lineTo(bx[j] - 0.5 * w1, harpTop(bx[j]) + 10.0);
            g.lineTo(bx[j] + 0.5 * w1, harpTop(bx[j]) + 10.0);
            g.lineTo(fx[j] + 0.5 * w0, 196.0);
            g.closePath();
            plateFill(g, fx[j] - 10.0, 100.0, fx[j] + 30.0, 200.0);
        }
        // The webs with their soundholes, under the bass and the treble.
        g.beginPath();
        g.moveTo(harpLeft(196.0), 196.0);
        g.lineTo(harpLeft(152.0), 152.0);
        g.bezierCurveTo(180.0, 146.0, 300.0, 146.0, 352.0, 156.0);
        g.lineTo(372.0, 196.0);
        g.closePath();
        plateFill(g, 60.0, 146.0, 160.0, 210.0);
        g.beginPath();
        g.moveTo(724.0, 196.0);
        g.lineTo(740.0, 156.0);
        g.bezierCurveTo(800.0, 146.0, 900.0, 145.0, harpRight(150.0) - 2.0, 150.0);
        for (double y = 152.0; y <= 196.0; y += 4.0) g.lineTo(harpRight(y) - 2.0, y);
        g.closePath();
        plateFill(g, 740.0, 146.0, 840.0, 210.0);
        if (plateShadow) return;
        soundhole(g, 148.0, 174.0, 15.0, 9.5);
        soundhole(g, 218.0, 172.0, 15.0, 9.5);
        soundhole(g, 288.0, 172.0, 15.0, 9.5);
        soundhole(g, 778.0, 173.0, 16.0, 10.0);
        soundhole(g, 834.0, 172.0, 16.0, 10.0);
        soundhole(g, 890.0, 172.0, 16.0, 10.0);
        soundhole(g, 944.0, 174.0, 15.0, 9.5);
        // The front bar over the tuning pins.
        g.beginPath();
        g.moveTo(harpLeft(194.0), 194.0);
        g.lineTo(harpRight(194.0), 194.0);
        g.lineTo(1050.0, kRimTop);
        g.lineTo(46.0, kRimTop);
        g.closePath();
        plateFill(g, 0.0, 194.0, 0.0, 230.0);
        if (plateShadow) return;
        g.fillStyle(0xfff4d0);
        g.globalAlpha(0.5);
        g.fillRect(harpLeft(194.0) + 2.0, 194.6, harpRight(194.0) - harpLeft(194.0) - 4.0, 0.8);
        g.globalAlpha(1.0);
        // The tuning pins, two staggered rows of steel.
        for (int pass = 0; pass < 2; ++pass) {
            g.fillStyle(pass == 0 ? 0x2a2a2c : 0xe8eaec);
            g.beginPath();
            for (double x = 62.0; x < 1038.0; x += 6.2) {
                const double y = (roundToInt(x / 6.2) & 1) != 0 ? 203.0 : 208.5;
                g.circle(x + (pass == 0 ? 0.5 : 0.0), y + (pass == 0 ? 0.7 : 0.0),
                         pass == 0 ? 1.7 : 1.3);
            }
            g.fill();
        }
    }

    // The strings: the treble's silver unisons and the copper-wound bass
    // crossing over them, from the tuning pins back to the hitch pins.
    void stringPaths(Canvas& g, int which) {
        g.beginPath();
        if (which == 0) {
            for (double x = 330.0; x < 1042.0; x += 6.2) {
                for (int s = 0; s < 3; ++s) {
                    const double sx = x + s * 1.25;
                    const double top = harpTop(sx) + 7.0;
                    if (top > 190.0) continue;
                    g.moveTo(sx, 206.0);
                    g.lineTo(sx, top);
                }
            }
        } else {
            for (double x = 72.0; x < 300.0; x += 7.6) {
                const double x1 = x + 78.0;
                g.moveTo(x, 206.0);
                g.lineTo(x1, harpTop(x1) + 7.0);
            }
        }
    }

    void drawStrings(Canvas& g) {
        // Their shadows on the plate and the board.
        g.strokeStyle(0x2a1a08);
        g.globalAlpha(0.25);
        g.lineWidth(0.9);
        g.save();
        g.translate(1.3, 0.8);
        stringPaths(g, 0);
        g.stroke();
        g.lineWidth(2.4);
        stringPaths(g, 1);
        g.stroke();
        g.restore();
        g.globalAlpha(1.0);
        g.strokeStyle(0xe2e6ea);
        g.globalAlpha(0.85);
        g.lineWidth(0.6);
        stringPaths(g, 0);
        g.stroke();
        g.globalAlpha(1.0);
        g.strokeStyle(0x8a4a1c);
        g.lineWidth(2.2);
        stringPaths(g, 1);
        g.stroke();
        g.strokeStyle(0xf0a868);
        g.globalAlpha(0.8);
        g.lineWidth(0.8);
        g.save();
        g.translate(-0.4, 0.0);
        stringPaths(g, 1);
        g.stroke();
        g.restore();
        g.globalAlpha(1.0);
    }

    // Crimson felt woven through the strings: along the hitch pins, and
    // across the front of the treble.
    void drawFelts(Canvas& g) {
        g.linearGradient(0, 110.0, 0, 130.0, 0xa81e26, 0x6a0c14);
        g.beginPath();
        g.moveTo(80.0, harpTop(80.0) + 14.0);
        for (double x = 85.0; x <= 1040.0; x += 5.0) g.lineTo(x, min(harpTop(x) + 14.0, kRimTop));
        for (double x = 1040.0; x >= 80.0; x -= 5.0) g.lineTo(x, min(harpTop(x) + 19.0, kRimTop));
        g.closePath();
        g.fill();
        g.fillStyle(0x2a0206);
        g.globalAlpha(0.45);
        g.beginPath();
        for (double x = 82.0; x < 1030.0; x += 3.4) {
            const double y = harpTop(x) + 14.5;
            if (y > 190.0) continue;
            g.rect(x, y, 0.9, 4.0);
        }
        g.fill();
        g.fillStyle(0xff9a8a);
        g.globalAlpha(0.18);
        g.beginPath();
        for (double x = 83.7; x < 1030.0; x += 6.8) {
            const double y = harpTop(x) + 14.6;
            if (y > 190.0) continue;
            g.rect(x, y, 1.6, 0.8);
        }
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, 196.0, 0, 201.0, 0xb02430, 0x6a0c14);
        g.fillRect(750.0, 196.5, harpRight(198.0) - 752.0, 4.0);
        g.fillStyle(0xf4ece0);
        g.globalAlpha(0.5);
        g.fillRect(750.0, 200.5, harpRight(200.0) - 752.0, 1.0);
        g.globalAlpha(1.0);
    }

    // The open strings ringing: a champagne shimmer over the harp.
    void drawShimmer(Canvas& g) {
        const double hl = clamp(harpLevel.get(), 0.0, 1.0);
        if (hl <= 0.01) return;
        glow(g, 230.0, 172.0, 160.0, kGlowGold, 0.42 * hl, 22);
        glow(g, 560.0, 140.0, 200.0, kGlowGold, 0.3 * hl, 22);
        glow(g, 880.0, 168.0, 170.0, kGlowGold, 0.42 * hl, 22);
        g.strokeStyle(0xfff2c8);
        g.globalAlpha(0.75 * hl);
        g.lineWidth(0.7);
        stringPaths(g, 0);
        g.stroke();
        g.strokeStyle(0xffd090);
        g.globalAlpha(0.45 * hl);
        g.lineWidth(1.2);
        stringPaths(g, 1);
        g.stroke();
        // Glints along the strings.
        g.fillStyle(0xfffbe8);
        g.beginPath();
        for (int j = 0; j < 46; ++j) {
            const double x = 90.0 + grainAt(j + 1201) * 940.0;
            const double top = harpTop(x) + 8.0;
            if (top > 188.0) continue;
            const double y = top + grainAt(j + 1301) * (204.0 - top);
            g.circle(x, y, 0.8 + 1.2 * grainAt(j + 1401));
        }
        g.globalAlpha(0.8 * hl);
        g.fill();
        g.globalAlpha(1.0);
    }

    void drawHarp(Canvas& g) {
        drawSoundboard(g);
        drawBridge(g);
        drawPlate(g);
        drawStrings(g);
        drawFelts(g);
        drawShimmer(g);
        // The lid's shade over the harp as it comes down.
        const double shade = 1.0 - lidOpen();
        if (shade > 0.0) {
            g.linearGradient(0, 104.0, 0, kRimTop, 0x050302, 0x1e140a);
            g.globalAlpha(0.18 + 0.42 * shade);
            harpPath(g);
            g.fill();
        } else {
            g.linearGradient(0, 104.0, 0, 150.0, 0x050302, 0x1e140a);
            g.globalAlpha(0.14);
            harpPath(g);
            g.fill();
        }
        g.globalAlpha(1.0);
        // The rim's inner wall, its wood lit along the far edge.
        g.strokeStyle(0x6a3e1a);
        g.lineWidth(5.0);
        g.lineJoin(LineJoin::Round);
        g.beginPath();
        g.moveTo(46.0, kRimTop);
        g.lineTo(77.0, 104.0);
        for (double x = 83.0; x <= 1050.0; x += 5.0) g.lineTo(x, harpTop(x));
        g.stroke();
        g.strokeStyle(0xd9a060);
        g.globalAlpha(0.45);
        g.lineWidth(1.0);
        g.beginPath();
        g.moveTo(48.5, kRimTop);
        g.lineTo(79.0, 106.4);
        for (double x = 83.0; x <= 1047.0; x += 5.0) g.lineTo(x, harpTop(x) + 2.4);
        g.stroke();
        g.globalAlpha(1.0);
        g.lineJoin(LineJoin::Miter);
    }

    // --- The music desk: the name, the readout and the level ------------------------------

    void deskPath(Canvas& g, double dx, double dy) {
        const double l = kDeskLeft + dx, r = kDeskRight + dx;
        g.beginPath();
        g.moveTo(l, kRimTop + dy);
        g.lineTo(l, kDeskTop + 8.0 + dy);
        g.bezierCurveTo(l + 90.0, kDeskTop - 6.0 + dy, r - 90.0, kDeskTop - 6.0 + dy, r,
                        kDeskTop + 8.0 + dy);
        g.lineTo(r, kRimTop + dy);
        g.closePath();
    }

    void drawDesk(Canvas& g) {
        // Its shadow on the harp.
        g.fillStyle(0x000000);
        g.globalAlpha(0.18);
        deskPath(g, 14.0, 4.0);
        g.fill();
        g.globalAlpha(0.3);
        deskPath(g, 6.0, 2.0);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, kDeskTop - 4.0, 0, kRimTop, 0x222226, 0x060607);
        deskPath(g, 0.0, 0.0);
        g.fill();
        // The studio light across its lacquer.
        g.fillStyle(0xffffff);
        g.globalAlpha(0.045);
        g.beginPath();
        g.moveTo(kDeskLeft + 40.0, kRimTop - 6.0);
        g.lineTo(kDeskLeft + 120.0, kDeskTop + 2.0);
        g.lineTo(kDeskLeft + 200.0, kDeskTop + 1.0);
        g.lineTo(kDeskLeft + 120.0, kRimTop - 6.0);
        g.closePath();
        g.fill();
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.4);
        g.lineWidth(1.0);
        g.beginPath();
        g.moveTo(kDeskLeft + 1.0, kDeskTop + 8.6);
        g.bezierCurveTo(kDeskLeft + 91.0, kDeskTop - 5.4, kDeskRight - 91.0, kDeskTop - 5.4,
                        kDeskRight - 1.0, kDeskTop + 8.6);
        g.stroke();
        // A fine champagne line inside its edge.
        g.strokeStyle(kChampagne);
        g.globalAlpha(0.55);
        g.lineWidth(0.8);
        g.beginPath();
        g.moveTo(kDeskLeft + 7.0, kRimTop - 12.0);
        g.lineTo(kDeskLeft + 7.0, kDeskTop + 14.0);
        g.bezierCurveTo(kDeskLeft + 94.0, kDeskTop + 1.0, kDeskRight - 94.0, kDeskTop + 1.0,
                        kDeskRight - 7.0, kDeskTop + 14.0);
        g.lineTo(kDeskRight - 7.0, kRimTop - 12.0);
        g.stroke();
        g.globalAlpha(1.0);
        // The ledge the music rests on.
        lacquer(g, kDeskLeft - 6.0, kRimTop - 9.0, kDeskRight - kDeskLeft + 12.0, 9.0, 2.0);
        drawReadout(g);
    }

    void drawReadout(Canvas& g) {
        const double cx = 0.5 * (kDeskLeft + kDeskRight);
        const double lx = kDeskLeft + 24.0, rx = kDeskRight - 24.0;
        g.textBaseline(TextBaseline::Middle);
        g.textAlign(TextAlign::Center);
        g.boldFont(8.0);
        g.fillStyle(kChampagne);
        g.fillText("SPRUCE   ·   CONCERT GRAND", cx, kDeskTop + 14.0);
        hairline(g, lx, rx, kDeskTop + 23.0, 0.3);
        diamond(g, cx, kDeskTop + 23.0, 2.2, 0.7);
        const double cy = kDeskTop + 38.0;
        const int k = dragging == 1 ? dragKnob : hotKnob;
        const int key = dragging == 2 ? heldKey : hotKey;
        if (k >= 0) {
            g.fillStyle(0xc9ad74);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            knobTitle(g, k, lx, cy);
            g.fillStyle(knobActive(k) ? kChampagneLit : 0x8a7a5c);
            g.monoFont(12.0);
            g.textAlign(TextAlign::Right);
            knobValue(g, k, rx, cy);
            if (!knobActive(k)) {
                g.fillStyle(0x8a7a5c);
                g.boldFont(7.0);
                g.textAlign(TextAlign::Center);
                g.fillText("NO ROOM", cx, cy);
            }
        } else if (hotPill >= 0) {
            g.fillStyle(0xc9ad74);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            g.fillText("SPACE", lx, cy);
            // The room under the pointer: bright if chosen, dimmer if not yet.
            const Array<const char*, 4> rooms = {"Studio", "Concert Hall", "Close", "Dry"};
            g.fillStyle(hotPill == space.index() ? kChampagneLit : 0xb89a62);
            g.monoFont(12.0);
            g.textAlign(TextAlign::Right);
            g.fillText(rooms[hotPill], rx, cy);
        } else if (key >= 0) {
            const Array<const char*, 12> names = {"C",  "C#", "D",  "D#", "E",  "F",
                                                  "F#", "G",  "G#", "A",  "A#", "B"};
            const int note = kLowKey + key;
            g.fillStyle(0xc9ad74);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            g.fillText("KEY", lx, cy);
            g.fillStyle(kChampagneLit);
            g.monoFont(12.0);
            const double nx = lx + 30.0;
            g.fillText(names[note % 12], nx, cy);
            g.fillText(format("%d", idiv(note, 12) - 1), nx + g.measureText(names[note % 12]), cy);
            if (dragging == 2) {
                g.textAlign(TextAlign::Right);
                g.fillText(format("VEL %d", roundToInt(heldVelocity * 127.0)), rx, cy);
            }
        } else {
            // At rest: the room and the lid, quietly.
            g.fillStyle(0x9a8660);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            g.fillText("ROOM", lx, cy);
            g.textAlign(TextAlign::Right);
            g.fillText("LID", rx - 44.0, cy);
            g.fillStyle(0xd8c49a);
            g.monoFont(11.0);
            g.textAlign(TextAlign::Left);
            g.fillText(space.text(), lx + 36.0, cy);
            g.textAlign(TextAlign::Right);
            g.fillText(lid.text(), rx, cy);
        }
        drawMeter(g, lx, rx, kDeskTop + 52.0);
    }

    // The output's peak: amber rising to champagne, -60 to 0 dBFS.
    void drawMeter(Canvas& g, double x0, double x1, double y) {
        const int segs = 32;
        const double sw = (x1 - x0) / segs;
        const double level = clamp((outLevel.get() + 60.0) / 60.0, 0.0, 1.0);
        g.fillStyle(0x000000);
        g.globalAlpha(0.6);
        g.beginPath();
        g.roundRect(x0 - 2.0, y - 4.0, x1 - x0 + 4.0, 8.0, 2.0);
        g.fill();
        g.globalAlpha(1.0);
        for (int i = 0; i < segs; ++i) {
            const double sx = x0 + i * sw;
            const bool lit = level * segs > i + 0.05;
            const double t = static_cast<double>(i) / (segs - 1);
            const int hue = i >= segs - 2 ? 0xffb35a : mixColour(0xa8681e, 0xffe2a0, t);
            g.fillStyle(lit ? hue : 0x262320);
            g.beginPath();
            g.roundRect(sx + 0.6, y - 2.2, sw - 1.6, 4.4, 1.0);
            g.fill();
            if (lit) {
                g.fillStyle(hue);
                g.globalAlpha(0.22);
                g.beginPath();
                g.roundRect(sx - 0.6, y - 4.0, sw + 0.8, 8.0, 2.0);
                g.fill();
                g.globalAlpha(1.0);
            }
        }
    }

    // --- The deck: sections, the selector and the knobs -----------------------------------

    void drawDeck(Canvas& g) {
        const double x = kDeckLeft, y = kDeckTop, w = kDeckRight - kDeckLeft;
        const double h = kDeckBottom - kDeckTop;
        // The case's front, around the deck and down to the floor.
        g.linearGradient(0, kRimTop, 0, kFloorTop, 0x141416, 0x050506);
        g.fillRect(kCaseLeft + 2.0, kRimTop + 4.0, kCaseRight - kCaseLeft - 4.0,
                   kFloorTop - kRimTop - 4.0);
        // The near rim's lacquered edge.
        lacquer(g, kCaseLeft + 2.0, kRimTop, kCaseRight - kCaseLeft - 4.0, 9.0, 2.0);
        // The deck: satin ebony, finely brushed, with a gold hairline frame.
        g.linearGradient(0, y, 0, y + h, 0x18181a, 0x0b0b0c);
        g.beginPath();
        g.roundRect(x, y, w, h, 4.0);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.025);
        g.beginPath();
        for (int i = 0; i < 160; ++i) {
            const double len = 40.0 + 260.0 * grainAt(i + 1501);
            g.rect(x + 4.0 + grainAt(i + 1601) * (w - len - 8.0),
                   y + 3.0 + grainAt(i + 1701) * (h - 6.0), len, 0.5);
        }
        g.fill();
        g.globalAlpha(0.18);
        g.fillRect(x + 4.0, y + 0.6, w - 8.0, 0.8);
        g.globalAlpha(1.0);
        g.strokeStyle(kChampagne);
        g.globalAlpha(0.5);
        g.lineWidth(0.8);
        g.beginPath();
        g.roundRect(x + 5.5, y + 5.5, w - 11.0, h - 11.0, 2.5);
        g.stroke();
        g.globalAlpha(1.0);
        // The dividers between the sections.
        for (int j = 1; j < 3; ++j) {
            const double dx = sectionX[j] - 4.0;
            g.fillStyle(kChampagne);
            g.globalAlpha(0.3);
            g.fillRect(dx - 0.35, y + 20.0, 0.7, h - 34.0);
            g.globalAlpha(1.0);
            diamond(g, dx, y + 18.0, 2.0, 0.6);
        }
        // The section titles between their rules.
        const Array<const char*, 3> titles = {"PIANO", "STRINGS", "SPACE"};
        g.boldFont(8.0);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        for (int j = 0; j < 3; ++j) {
            const double cx = sectionX[j] + 0.5 * sectionW[j];
            const double ty = y + 17.0;
            const double half = 0.5 * g.measureText(titles[j]) + 10.0;
            g.fillStyle(kChampagne);
            g.fillText(titles[j], cx, ty);
            hairline(g, sectionX[j] + 10.0, cx - half, ty, 0.4);
            hairline(g, cx + half, sectionX[j] + sectionW[j] - 10.0, ty, 0.4);
        }
    }

    void drawSelector(Canvas& g) {
        const int at = space.index();
        const Array<const char*, 4> names = {"STUDIO", "HALL", "CLOSE", "DRY"};
        // The recess the pills sit in.
        g.fillStyle(0x000000);
        g.globalAlpha(0.55);
        g.beginPath();
        g.roundRect(kSelX - 4.0, kSelTop - 4.0, kSelW + 8.0, 3.0 * kSelStep + kSelH + 8.0, 6.0);
        g.fill();
        g.globalAlpha(1.0);
        g.strokeStyle(kChampagne);
        g.globalAlpha(0.3);
        g.lineWidth(0.7);
        g.stroke();
        g.globalAlpha(1.0);
        for (int j = 0; j < 4; ++j) {
            const double x = kSelX, y = kSelTop + j * kSelStep;
            const bool on = j == at;
            const bool hot = j == hotPill;
            if (on) {
                glow(g, x + 0.5 * kSelW, y + 0.5 * kSelH, 34.0, kGlowGold, 0.16, 12);
                g.linearGradient(0, y, 0, y + kSelH, 0xfbe9bc, 0xc89e58);
            } else {
                g.linearGradient(0, y, 0, y + kSelH, 0x242427, 0x121214);
            }
            g.beginPath();
            g.roundRect(x, y, kSelW, kSelH, 0.5 * kSelH);
            g.fill();
            g.strokeStyle(hot ? kChampagneLit : (on ? 0x8a6a2c : 0x3a3428));
            g.lineWidth(hot ? 1.3 : 0.8);
            g.stroke();
            if (on) {
                g.fillStyle(0xffffff);
                g.globalAlpha(0.5);
                g.beginPath();
                g.roundRect(x + 7.0, y + 1.6, kSelW - 14.0, 4.0, 2.0);
                g.fill();
                g.globalAlpha(1.0);
            }
            g.boldFont(7.5);
            g.textAlign(TextAlign::Center);
            g.textBaseline(TextBaseline::Middle);
            g.fillStyle(on ? 0x1e1406 : (hot ? kChampagneLit : 0xc4ab78));
            g.fillText(names[j], x + 0.5 * kSelW, y + 0.5 * kSelH + 0.5);
        }
    }

    // A machined knob: a dark track with the value's champagne arc, a
    // knurled satin-black skirt, a brushed-gold collar, a black cap and its
    // gold pointer; the name below and the value under it.
    void drawKnob(Canvas& g, int k) {
        const double x = knobX[k], y = kKnobY, r = kKnobR;
        const bool hot = k == hotKnob || (dragging == 1 && k == dragKnob);
        const double fade = knobActive(k) ? 1.0 : 0.32;
        const double start = 0.75 * pi, sweep = 1.5 * pi;
        const double v = clamp(knobNorm(k), 0.0, 1.0);
        const double ra = r + 5.5;
        g.lineCap(LineCap::Round);
        g.globalAlpha(fade);
        g.strokeStyle(0x2c2a26);
        g.lineWidth(2.6);
        g.beginPath();
        g.arc(x, y, ra, start, start + sweep);
        g.stroke();
        const double from = knobBipolar(k) ? start + 0.5 * sweep : start;
        const double to = start + sweep * v;
        if (abs(to - from) > 0.01) {
            g.strokeStyle(hot ? kChampagneLit : kChampagne);
            g.lineWidth(2.6);
            g.beginPath();
            g.arc(x, y, ra, min(from, to), max(from, to));
            g.stroke();
        }
        if (knobBipolar(k)) {
            g.fillStyle(kChampagne);
            g.beginPath();
            g.circle(x, y - ra - 4.0, 1.2);
            g.fill();
        }
        // Its shadow on the deck.
        g.fillStyle(0x000000);
        g.globalAlpha(0.5 * fade);
        g.beginPath();
        g.circle(x + 1.0, y + 2.4, r + 1.0);
        g.fill();
        // The skirt, knurled.
        g.globalAlpha(fade);
        g.radialGradient(x - r * 0.3, y - r * 0.4, 1.0, r * 1.2, 0x3e3d3a, 0x0a0a0a);
        g.beginPath();
        g.circle(x, y, r);
        g.fill();
        for (int pass = 0; pass < 2; ++pass) {
            g.strokeStyle(pass == 0 ? 0xffffff : 0x000000);
            g.globalAlpha((pass == 0 ? 0.13 : 0.4) * fade);
            g.lineWidth(0.7);
            g.beginPath();
            for (int j = 0; j < 40; ++j) {
                const double a = twoPi * (j + (pass == 0 ? 0.0 : 0.5)) / 40.0;
                g.moveTo(x + cos(a) * (r - 3.2), y + sin(a) * (r - 3.2));
                g.lineTo(x + cos(a) * (r - 0.6), y + sin(a) * (r - 0.6));
            }
            g.stroke();
        }
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.3 * fade);
        g.lineWidth(0.9);
        g.beginPath();
        g.arc(x, y, r - 0.5, 1.1 * pi, 1.85 * pi);
        g.stroke();
        // The brushed-gold collar and the satin cap.
        const double rc = r * 0.66;
        g.globalAlpha(fade);
        g.linearGradient(x - rc, y - rc, x + rc, y + rc, 0xf6e2b0, 0x8a6a2e);
        g.beginPath();
        g.circle(x, y, rc + 1.4);
        g.fill();
        g.radialGradient(x - rc * 0.3, y - rc * 0.35, 0.5, rc * 1.2, 0x37363a, 0x0d0d0e);
        g.beginPath();
        g.circle(x, y, rc - 0.4);
        g.fill();
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.05 * fade);
        g.lineWidth(0.5);
        g.beginPath();
        g.circle(x, y, rc * 0.45);
        g.stroke();
        g.beginPath();
        g.circle(x, y, rc * 0.75);
        g.stroke();
        // The pointer, across cap and collar.
        const double a = start + sweep * v;
        const double ca = cos(a), sa = sin(a);
        g.globalAlpha(fade);
        g.strokeStyle(0x000000);
        g.lineWidth(3.2);
        g.beginPath();
        g.moveTo(x + ca * rc * 0.2, y + sa * rc * 0.2);
        g.lineTo(x + ca * (r - 1.5), y + sa * (r - 1.5));
        g.stroke();
        g.strokeStyle(hot ? kChampagneLit : 0xf0d494);
        g.lineWidth(1.7);
        g.beginPath();
        g.moveTo(x + ca * rc * 0.22, y + sa * rc * 0.22);
        g.lineTo(x + ca * (r - 2.0), y + sa * (r - 2.0));
        g.stroke();
        if (hot) {
            g.strokeStyle(kChampagneLit);
            g.globalAlpha(0.8 * fade);
            g.lineWidth(1.0);
            g.beginPath();
            g.circle(x, y, r + 1.6);
            g.stroke();
            glow(g, x, y, r + 16.0, kGlowGold, 0.1 * fade, 8);
        }
        // The name and the value.
        g.globalAlpha(fade);
        g.boldFont(7.5);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        g.fillStyle(hot ? kChampagneLit : kChampagne);
        knobLabel(g, k, x, y + r + 16.0);
        g.monoFont(9.0);
        g.fillStyle(hot ? kChampagneLit : kIvoryText);
        g.globalAlpha(fade * (hot ? 1.0 : 0.8));
        knobValue(g, k, x, y + r + 30.0);
        g.globalAlpha(1.0);
        g.lineCap(LineCap::Butt);
    }

    // --- The fallboard, the felt, the keys and the cheek blocks -----------------------------

    void drawFallboard(Canvas& g) {
        const double x = kKeysLeft - 4.0, w = kKeysRight - kKeysLeft + 8.0;
        lacquer(g, x, kFallTop, w, kFeltTop - kFallTop, 2.5);
        // The keys and the room mirrored dimly in its lacquer.
        g.fillStyle(0xffffff);
        g.globalAlpha(0.035);
        g.fillRect(x + 4.0, kFeltTop - 9.0, w - 8.0, 7.0);
        g.globalAlpha(1.0);
        // The name, inlaid in gold.
        const Array<const char*, 6> letters = {"S", "P", "R", "U", "C", "E"};
        g.serifFont(15.0);
        g.textAlign(TextAlign::Left);
        g.textBaseline(TextBaseline::Middle);
        const double gap = 5.0;
        double total = 0.0;
        for (int i = 0; i < 6; ++i) total += g.measureText(letters[i]);
        total += gap * 5.0;
        const double cy = 0.5 * (kFallTop + kFeltTop) + 0.5;
        double lx = 0.5 * (kKeysLeft + kKeysRight) - 0.5 * total;
        const double start = lx;
        for (int i = 0; i < 6; ++i) {
            g.fillStyle(0x000000);
            g.globalAlpha(0.8);
            g.fillText(letters[i], lx + 0.5, cy + 0.8);
            g.globalAlpha(1.0);
            g.fillStyle(0xe6c886);
            g.fillText(letters[i], lx, cy);
            lx += g.measureText(letters[i]) + gap;
        }
        hairline(g, start - 70.0, start - 14.0, cy, 0.45);
        hairline(g, lx - gap + 14.0, lx - gap + 70.0, cy, 0.45);
        diamond(g, start - 10.0, cy, 1.8, 0.7);
        diamond(g, lx - gap + 10.0, cy, 1.8, 0.7);
    }

    void drawFelt(Canvas& g) {
        const double y = kFeltTop, x = kKeysLeft, w = kKeysRight - kKeysLeft;
        const double h = kKeysTop - kFeltTop;
        g.linearGradient(0, y, 0, y + 0.5 * h, 0x5a0a12, 0xa61e28);
        g.fillRect(x, y, w, 0.5 * h);
        g.linearGradient(0, y + 0.5 * h, 0, y + h, 0xa61e28, 0x4a0810);
        g.fillRect(x, y + 0.5 * h, w, 0.5 * h);
        g.fillStyle(0xff8a80);
        g.globalAlpha(0.12);
        g.beginPath();
        for (int i = 0; i < 700; ++i)
            g.rect(x + grainAt(i + 20011) * w, y + 0.5 + grainAt(i + 23011) * (h - 1.0), 1.6, 0.6);
        g.fill();
        g.globalAlpha(1.0);
        // The keys' light on the felt above each sounding key.
        for (int k = 0; k < kKeys; ++k) {
            const double lv = keyLevel(k);
            if (lv <= 0.0) continue;
            g.fillStyle(kGlowGold);
            g.globalAlpha(0.15 + 0.4 * lv);
            g.fillRect(keyL[k] + 1.0, y + 1.0, keyR[k] - keyL[k] - 2.0, h - 2.0);
        }
        g.globalAlpha(1.0);
    }

    void drawCheeks(Canvas& g) {
        for (int side = 0; side < 2; ++side) {
            const double x0 = side == 0 ? kCaseLeft : kKeysRight;
            const double w = side == 0 ? kKeysLeft - kCaseLeft : kCaseRight - kKeysRight;
            const double top = kDeckBottom + 2.0;
            const double h = kFloorTop - top;
            g.fillStyle(0x000000);
            g.globalAlpha(0.5);
            g.beginPath();
            g.roundRect(x0 - 1.0, top - 1.0, w + 2.0, h + 2.0, 6.0);
            g.fill();
            g.globalAlpha(1.0);
            g.linearGradient(x0, 0, x0 + w, 0, side == 0 ? 0x26262a : 0x0a0a0b,
                             side == 0 ? 0x0a0a0b : 0x202024);
            g.beginPath();
            g.roundRect(x0, top, w, h, 6.0);
            g.fill();
            // The rounded top catching the light, and the long reflection.
            g.linearGradient(0, top, 0, top + 12.0, 0x3a3a3e, 0x0e0e10);
            g.beginPath();
            g.roundRect(x0, top, w, 12.0, 6.0);
            g.fill();
            g.fillStyle(0xffffff);
            g.globalAlpha(0.4);
            g.fillRect(x0 + 4.0, top + 1.0, w - 8.0, 0.9);
            g.globalAlpha(0.1);
            g.fillRect(side == 0 ? x0 + 4.0 : x0 + w - 7.0, top + 10.0, 2.0, h - 16.0);
            g.globalAlpha(1.0);
        }
    }

    void drawKeySlip(Canvas& g) {
        lacquer(g, kKeysLeft, kKeysBottom, kKeysRight - kKeysLeft, kSlipBottom - kKeysBottom, 1.0);
        g.fillStyle(0x000000);
        g.globalAlpha(0.7);
        g.fillRect(kKeysLeft, kKeysBottom, kKeysRight - kKeysLeft, 1.0);
        g.globalAlpha(1.0);
        // The case's underside, then the floor.
        g.linearGradient(0, kSlipBottom, 0, kFloorTop, 0x0e0e10, 0x040405);
        g.fillRect(kKeysLeft, kSlipBottom, kKeysRight - kKeysLeft, kFloorTop - kSlipBottom);
    }

    void drawKeys(Canvas& g) {
        const double top = kKeysTop, bottom = kKeysBottom;
        g.fillStyle(0x1a1a1c);
        g.fillRect(kKeysLeft, top, kKeysRight - kKeysLeft, bottom - top);
        for (int k = 0; k < kKeys; ++k)
            if (!keyBlack[k]) drawWhiteKey(g, k);
        // The felt's shadow across the tops of the keys.
        g.fillStyle(0x1a0405);
        for (int i = 0; i < 7; ++i) {
            g.globalAlpha(0.28 * (1.0 - i / 7.0));
            g.fillRect(kKeysLeft, top + i, kKeysRight - kKeysLeft, 1);
        }
        // The black keys' cast shadows, then the keys.
        g.fillStyle(0x000000);
        for (int k = 0; k < kKeys; ++k) {
            if (!keyBlack[k]) continue;
            g.globalAlpha(0.14);
            g.fillRect(keyL[k] + 1.5, top, keyR[k] - keyL[k] + 3.5, kBlackLength + 6);
            g.globalAlpha(0.2);
            g.fillRect(keyL[k] + 1, top, keyR[k] - keyL[k] + 1.5, kBlackLength + 2);
        }
        g.globalAlpha(1.0);
        for (int k = 0; k < kKeys; ++k)
            if (keyBlack[k]) drawBlackKey(g, k);
        // The cheek blocks' shadows over the end keys.
        g.fillStyle(0x000000);
        for (int i = 0; i < 4; ++i) {
            g.globalAlpha(0.28 - 0.06 * i);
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
        const int face = down ? 0xf0e8d8 : 0xfcfaf4;
        const int faceLow = down ? 0xdcd2bf : 0xebe5d8;
        g.linearGradient(0, top, 0, lipTop, face, faceLow);
        g.fillRect(x, top, w, lipTop - top);
        // The front lip, a little rounded.
        g.linearGradient(0, lipTop, 0, bottom, faceLow, 0xb4ac9c);
        g.beginPath();
        g.roundRect(x, lipTop, w, bottom - lipTop - 0.5, 1.8);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(down ? 0.3 : 0.75);
        g.fillRect(x + 0.5, lipTop, w - 1, 0.8);
        g.globalAlpha(1.0);
        if (down) {
            g.fillStyle(0x000000);
            g.globalAlpha(0.16);
            g.fillRect(x, top, 1.2, lipTop - top);
            g.fillRect(x + w - 1.2, top, 1.2, lipTop - top);
            g.linearGradient(0, top, 0, bottom, 0xf0b850, 0xffe2a0);
            g.globalAlpha(0.28 + 0.45 * lv);
            g.fillRect(x, top, w, bottom - top - 0.5);
            g.globalAlpha(1.0);
        } else {
            g.fillStyle(0xffffff);
            g.globalAlpha(0.6);
            g.fillRect(x + 0.4, top, 0.8, lipTop - top);
            g.fillStyle(0x9a9284);
            g.globalAlpha(0.18);
            g.fillRect(x + w - 0.8, top, 0.8, lipTop - top);
            g.globalAlpha(1.0);
        }
        const int note = kLowKey + k;
        if (note % 12 == 0 && note >= 24 && note <= 96) {
            g.fillStyle(down ? 0x7a5a2a : 0xa49c8c);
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
        const double faceEnd = down ? end - 4.0 : end - 8.5;
        g.fillStyle(0x050506);
        g.beginPath();
        g.roundRect(x, top - 2, w, kBlackLength + 2, 1.6);
        g.fill();
        // Satin ebony, its sides falling away, a sheen down its length.
        g.linearGradient(0, top, 0, faceEnd, down ? 0x141416 : 0x18181b,
                         down ? 0x26262a : 0x34343a);
        g.beginPath();
        g.roundRect(x + 1.4, top, w - 2.8, faceEnd - top, 1.2);
        g.fill();
        g.linearGradient(0, faceEnd, 0, end, 0x4a4a50, 0x08080a);
        g.beginPath();
        g.roundRect(x + 0.8, faceEnd, w - 1.6, end - faceEnd - 0.6, 1.4);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(down ? 0.08 : 0.16);
        g.fillRect(x + 2.0, top + 4, 1.0, faceEnd - top - 7);
        g.globalAlpha(down ? 0.12 : 0.28);
        g.fillRect(x + 2, faceEnd - 1.2, w - 4, 0.8);
        if (down) {
            g.fillStyle(kGlowGold);
            g.globalAlpha(0.14 + 0.32 * lv);
            g.fillRect(x + 1.4, top, w - 2.8, faceEnd - top);
        }
        g.globalAlpha(1.0);
    }

    void draw(Canvas& g) {
        layoutKeys();
        drawCurtains(g);
        drawFloor(g);
        drawLidShadow(g);
        drawCaseTop(g);
        drawHarp(g);
        drawStick(g);
        drawLid(g);
        drawDeck(g);
        drawDesk(g);
        drawSelector(g);
        for (int k = 0; k < kKnobs; ++k) drawKnob(g, k);
        drawFallboard(g);
        drawFelt(g);
        drawKeys(g);
        drawKeySlip(g);
        drawCheeks(g);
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
