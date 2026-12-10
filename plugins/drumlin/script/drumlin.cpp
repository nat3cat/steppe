// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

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

constexpr int kObjects = 18;    // the kit's pieces
constexpr int kModes = 96;      // a piece's true partials (a cymbal's: the ones ringing at once)
constexpr int kBands = 28;      // its bands of noise
constexpr int kParts = 3;       // band groups: low, mid and high
constexpr int kClickFrom = 25;  // the first of the bands a stick's click is in (11.6 kHz up)
constexpr int kLayers = 4;      // dynamic layers of an articulation
constexpr int kRecipes = 35;    // articulations
constexpr int kSteps = 9;       // the hi-hat's measured positions, closed to open
constexpr int kHits = 32;       // strokes delivering at once
constexpr int kArts = 35;       // remappable MIDI articulations and chokes
constexpr int kMaxTick = 64;    // frames between control updates at 192 kHz
constexpr int kDrums = 7;       // the pieces with heads: they drive each other
constexpr int kFamilies = 7;
constexpr int kLevels = 9;         // the level parameters
constexpr int kOuts = 7;           // the output groups
constexpr int kBuses = 9;          // the main output and Out 1 to Out 8
constexpr int kLines = 8;          // the room's feedback lines
constexpr int kTaps = 4;           // its early reflections
constexpr int kSheets = 10;        // the pieces with a sheet: the hi-hat to the accent bell
constexpr int kSheetModes = 1536;  // the most partials a sheet holds
constexpr int kSheetBuses = 4;     // the cymbals' output groups: hat, rides, crashes, perc
constexpr int kQClasses = 6;       // decay classes in a sheet's band
constexpr int kClasses = kBands * kQClasses;
constexpr int kKicks = 8;    // strokes waiting for a sheet's next frame
constexpr int kDraws = 3;    // the ways a sheet's partials are drawn: how many, how spread
constexpr int kBodies = 40;  // the cymbals' strokes as recorded: each has its own body
constexpr int kBody = 48;    // the most modes a body has
constexpr int kSources = 4;  // the recorded strokes one stroke lies between
constexpr int kProbes = 8;   // the places in a cymbal's pool a mode may take
constexpr int kSlots = 32;   // control ticks in a sheet's hop
constexpr int kKernel = 6;   // a partial's bins in the spectrum
constexpr int kSine = 4096;  // the sine table's steps a turn

constexpr double kFloor = 1e-8;  // an envelope below this is silence
constexpr double kQuiet = 3e-6;  // a band or a mode below this (-110 dB) is put to rest
// The cymbals' bands: 28 of a quarter octave from 140 Hz to 20 kHz.
constexpr double kSheetLow = 140.0;
constexpr double kSheetHigh = 20000.0;
// A 3-term minimum-sidelobe window, whose kernel places a partial.
constexpr double kMinA0 = 0.4243801;
constexpr double kMinA1 = 0.4973406;
constexpr double kMinA2 = 0.0782793;
// A stroke's level at Output 0 dB, set through the built plugin: a
// full-strength snare stroke peaks near -8.5 dBFS, a hard groove near -6
// and every piece struck at once under -2.
constexpr double kOutDb = -7.0;
constexpr int kSeed = 20261;

// The pieces.
constexpr int kKick = 0;
constexpr int kSnare1 = 1;
constexpr int kSnare2 = 2;
constexpr int kTomFloor = 3;
constexpr int kTomLow = 4;
constexpr int kTomMid = 5;
constexpr int kTomHigh = 6;
constexpr int kHat = 7;
constexpr int kRide1 = 8;
constexpr int kRide2 = 9;
constexpr int kCrash1 = 10;
constexpr int kCrash2 = 11;
constexpr int kCrash3 = 12;
constexpr int kChina1 = 13;
constexpr int kChina2 = 14;
constexpr int kSplash = 15;
constexpr int kBell = 16;
constexpr int kCowbell = 17;

// The articulations.
constexpr int rKickHard = 0;
constexpr int rKickRound = 1;
constexpr int rSnare1 = 2;
constexpr int rSnare1Off = 3;
constexpr int rSnare1Stick = 4;
constexpr int rSnare2 = 5;
constexpr int rSnare2Off = 6;
constexpr int rTomFloor = 7;
constexpr int rTomLow = 8;
constexpr int rTomMid = 9;
constexpr int rTomHigh = 10;
constexpr int rHat = 11;  // nine: the hi-hat's steps
constexpr int rHatChick = 20;
constexpr int rHatSplash = 21;
constexpr int rRide1 = 22;
constexpr int rRide1Bell = 23;
constexpr int rRide2 = 24;
constexpr int rRide2Bell = 25;
constexpr int rRide2Edge = 26;
constexpr int rCrash1 = 27;
constexpr int rCrash2 = 28;
constexpr int rCrash3 = 29;
constexpr int rChina1 = 30;
constexpr int rChina2 = 31;
constexpr int rSplash = 32;
constexpr int rBell = 33;
constexpr int rCowbell = 34;

// --- small pieces ------------------------------------------------------------------------

int hashOf(int a, int b, int c) {
    int h = a * 374761393 + b * 668265263 + c * 1274126177;
    h = (h ^ (h >> 13)) * 1274126177;
    h = h ^ (h >> 16);
    return h;
}

// A value from -1 to 1 for three whole numbers, the same everywhere.
double scatter(int a, int b, int c) { return (hashOf(a, b, c) & 0xFFFFFF) / 8388608.0 - 1.0; }

// ... and one spread like a bell curve, of standard deviation 1.
double deviate(int a, int b, int c) {
    return scatter(a, b, c) + scatter(a, b, c + 7919) + scatter(a, b, c + 104729);
}

// Fast deterministic unit-variance zero-mean Gaussian from an LCG state.
double nextGauss(int& seed) {
    double sum = 0.0;
    for (int i = 0; i < 6; ++i) {
        seed = seed * 1664525 + 1013904223;
        sum += ((seed >> 8) & 0xFFFFFF) * (1.0 / 16777216.0);
    }
    return (sum - 3.0) * 1.4142135623730951;
}

// A uniform value from 0 to 1 from an LCG state.
double nextUnit(int& seed) {
    seed = seed * 1664525 + 1013904223;
    return ((seed >> 8) & 0xFFFFFF) * (1.0 / 16777216.0);
}

// A constant-power pan (-100 left .. 100 right) as the two channels' gains,
// the centre leaving both as they are.
double panLeft(double pan) { return 1.41421356237 * cos((pan * 0.01 + 1.0) * 0.25 * pi); }
double panRight(double pan) { return 1.41421356237 * sin((pan * 0.01 + 1.0) * 0.25 * pi); }

// Where a frequency lies between dull (-1, 125 Hz) and bright (1, 8 kHz).
double tiltAt(double hz) { return clamp(log2(max(hz, 1.0) / 1000.0) / 3.0, -1.0, 1.0); }

// The level a velocity (1 .. 127) plays at, in dB under the hardest: `track`
// is the share that follows velocity squared, the rest a floor.
double levelLaw(double track, double vel) {
    const double v = vel / 127.0;
    return gainToDb(max(1.0 - track + track * v * v, 1e-6));
}

// Untouched below -1 dBFS, then bent smoothly toward full scale.
double safety(double x) {
    const double t = 0.891250938;
    const double a = abs(x);
    if (a <= t) return x;
    const double u = (a - t) / (1.0 - t);
    const double s = u > 4.97 ? 1.0 : u * (27.0 + u * u) / (27.0 + 9.0 * u * u);
    const double y = t + (1.0 - t) * s;
    return x < 0.0 ? -y : y;
}

// The cymbals' band a frequency is in (-1 outside 140 Hz to 20 kHz), and a
// band's centre.
int sheetBandOf(double hz) {
    if (hz < kSheetLow || hz >= kSheetHigh) return -1;
    return clamp(floorToInt(log(hz / kSheetLow) / log(kSheetHigh / kSheetLow) * kBands), 0,
                 kBands - 1);
}

double sheetBandHz(int b) {
    return kSheetLow * exp((b + 0.5) / kBands * log(kSheetHigh / kSheetLow));
}

// --- the kit's description -----------------------------------------------------------------

// One dynamic layer of an articulation: the stroke at one strength.
struct Layer {
    double vel = 100.0;               // the velocity it was measured at (1 .. 127)
    double level = 0.0;               // dB that bring its stroke to full scale
    double volume = 0.0;              // dB: its place in the kit's mix
    double contact = 1.0;             // ms the stick or beater stays on
    double bend = 0.0;                // semitones the pitch starts above its rest
    double bendMs = 40.0;             // ... and how fast it settles
    double damp = 0.0;                // the extra damping at the stroke, 1/s
    double dampMs = 50.0;             // ... and how fast it lets go
    double thump = -120.0;            // dB of the stroke's own push on the air
    double thumpMs = 4.0;             // ... and how long it lasts
    Array<double, kParts> bloomFast;  // ms each group's fast part takes to arrive
    Array<double, kParts> bloomSlow;  // ... and its slow part
    Array<double, kModes> mode;       // dB into each mode
    Array<double, kBands> fast;       // dB into each band's fast part
    Array<double, kBands> slow;       // ... and its slow part (a cymbal's: its sheet's partials)
    Array<double, kBands> turb;       // dB into a cymbal's turbulent continuum, each band
    Array<double, kBands> bloomMs;    // ms its sheet's reservoir takes to empty, each band
    Array<double, kBands> beta;       // the share of each band that goes into the reservoir
    // A cymbal's stroke is its recording's own: each band's decays, the two
    // channels' difference, its body's modes and which draw of its sheet.
    Array<double, kBands> fastMs;  // ms each band's fast attack takes to fall to 1/e
    Array<double, kBands> slowMs;  // ... its sheet's partials
    Array<double, kBands> turbMs;  // ... and its continuum
    Array<double, kBands> ild;     // dB right over left of each band, past the piece's place
    int body = -1;                 // its body (Kit::body), or none
    int draw = 0;                  // the draw of its piece's sheet it rings
    // How long the stroke rings decides how it sounds: a long one through
    // its sheet, a short one as noise in time (a closed hi-hat is over before
    // a frame of the sheet is), one in between as both. `sheetMix` is the
    // share of each band's partials and continuum that the sheet rings; the
    // rest is the band's noise under the same decays, and that noise is as
    // alike in the two channels as the recording's (`common`, each group).
    // Such a stroke may open with the stick's own click: its fast attack
    // above 11.6 kHz (`kClickFrom`) `click` times over at its first sample,
    // and back by the tick's end.
    double sheetMix = 1.0;
    double click = 0.0;
    Array<double, kParts> common;
};

// A cymbal's body as one recording has it: the clean modes that stand out
// of its wash, each with its own ring, rise and place between the channels.
struct Body {
    int modes = 0;
    Array<double, kBody> hz;      // each mode's frequency
    Array<double, kBody> ms;      // its ring, the time to fall to 1/e
    Array<double, kBody> riseMs;  // the time it takes to rise
    Array<double, kBody> level;   // dB into it, under its stroke's level
    Array<double, kBody> side;    // where it sits past the piece's place: radians from all
                                  // left (0) to all right (a quarter turn)
    Array<double, kBody> turn;    // radians its right channel runs ahead of its left
};

// An articulation: a way of striking one piece.
struct Recipe {
    int object = 0;
    int layers = 0;
    int wires = 0;         // 1: the stroke has the snare's wires on
    double track = 0.955;  // the share of its level that follows velocity
    Array<Layer, kLayers> layer;
};

// A piece.
struct Model {
    int modes = 0;
    int bands = 0;
    Array<double, kModes> hz;     // each mode's frequency
    Array<double, kModes> ms;     // its ring, the time to fall to 1/e
    Array<double, kModes> phase;  // its phase at the stroke, radians
    Array<double, kModes> wire;   // the damping a snare's wires add, 1/s
    Array<double, kModes> side;   // its sign and share in the right channel
    Array<double, kModes> glide;  // its share of the pitch bend
    Array<double, kModes> early;  // its share of the stroke's extra damping
    Array<double, kBands> bandHz;
    Array<double, kBands> bandQ;
    Array<double, kBands> fastMs;   // each band's fast decay
    Array<double, kBands> slowMs;   // ... and its slow one (a cymbal's: its sheet's partials)
    Array<int, kBands> part;        // the group it belongs to
    double hp = 0.0;                // Hz: the noise's high-pass (0: none)
    double lidHz = 0.0;             // Hz: where the noise's top settles after a stroke (0: no lid)
    double lidMs = 300.0;           // ... and how fast it closes to there
    double pan = 0.0;               // percent: where it stands
    Array<double, kParts> ildFast;  // dB left over right of each group's fast part, past the pan
    Array<double, kParts> ildSlow;  // ... and of its slow part
    Array<double, kParts> common;   // the share of noise both channels have, signed
    double offsetMs = 0.0;          // the left channel hears it this much sooner
    double offsetSpread = 0.0;      // ... give or take, stroke to stroke
    double shimmer = 0.0;           // dB the bands' levels wander
    double shimmerHz = 4.0;         // ... and how fast
    Array<double, kParts> choke;    // dB/s a hand on it damps each group
    double chokeMs = 80.0;          // the time the hand takes to bite
    double grab = -60.0;            // dB: the hand's own sound
    // The sheet: a cymbal's dense partials and its turbulent continuum,
    // drawn from a seed (sheetModes 0: the piece has none). Its strokes ring
    // one of up to three draws of it: fewer or more of its partials, their
    // levels spread less or more (a ride's bow is sparser than its edge).
    int sheetModes = 0;               // its partials: the most a draw has
    double sheetQSpread = 0.26;       // how far its decay classes stand from their band's ring
    int sheetSeed = 101;              // what draws its partials
    Array<int, kDraws> drawModes;     // each draw's partials (0: no such draw)
    Array<double, kDraws> drawSigma;  // dB: the spread of their levels
};

// Everything fitted.
struct Kit {
    Array<Model, kObjects> model;
    Array<Recipe, kRecipes> recipe;
    Array<Body, kBodies> body;  // the cymbals' bodies, each as one recording has it
    // The hi-hat's pedal: how each band's decays and its modes' ring change
    // from step to step. A stroke rings as its own recording does; these
    // say how that changes when the pedal moves under it.
    Array<double, kSteps * kBands> hatFast;  // the hi-hat's band decays at each step, ms
    Array<double, kSteps * kBands> hatSlow;  // ... its sheet's partials'
    Array<double, kSteps * kBands> hatTurb;  // ... and its continuum's
    Array<double, kSteps> hatModeMs;         // what its modes ring for at each step
    Array<double, kDrums * kDrums> symDb;    // dB of drum a's stroke that drum b's modes take
    Array<double, kDrums * 2> wireSymDb;     // ... and that each snare's wires take
    Array<double, kFamilies> humanLevel;     // dB: a stroke's deviations, by family
    Array<double, kFamilies> humanHit;       // dB: its hit's brightness
    Array<double, kFamilies> humanBody;      // dB: its body's brightness
    Array<double, kFamilies> humanBands;     // dB: each band
    Array<double, kFamilies> humanDecay;     // a fraction
    Array<double, kFamilies> humanPitch;     // cents
    Array<double, kFamilies> humanPlace;     // dB between the channels
    Array<double, kTaps> tapMs;              // the room's early reflections
    Array<double, kTaps> tapDb;
    double roomLow = 0.30;    // its decay to -60 dB at 125 Hz, s
    double roomHigh = 0.12;   // ... and at 8 kHz
    double roomWet = -14.0;   // dB: the late field's level
    double roomCut = 9000.0;  // Hz: what reaches the room is below this
    double roomFloor = 0.0;   // Hz: what its early reflections carry is above this (0: all)
};

// Remappable MIDI articulation indices (0..33 match the editor's stage
// articulations; 34 is the hi-hat light tip).
constexpr int aKickHard = 0;
constexpr int aKickRound = 1;
constexpr int aSnare1 = 2;
constexpr int aSnare1Ghost = 3;
constexpr int aSnare1Stick = 4;
constexpr int aSnare1Off = 5;
constexpr int aSnare2 = 6;
constexpr int aSnare2Ghost = 7;
constexpr int aSnare2Off = 8;
constexpr int aTomFloor = 9;
constexpr int aTomLow = 10;
constexpr int aTomMid = 11;
constexpr int aTomHigh = 12;
constexpr int aHatClosed = 13;
constexpr int aHatHalf = 14;
constexpr int aHatOpen = 15;
constexpr int aHatChick = 16;
constexpr int aHatSplash = 17;
constexpr int aRide1 = 18;
constexpr int aRide1Bell = 19;
constexpr int aRide2 = 20;
constexpr int aRide2Bell = 21;
constexpr int aRide2Edge = 22;
constexpr int aCrash1 = 23;
constexpr int aCrash2 = 24;
constexpr int aCrash3 = 25;
constexpr int aChina1 = 26;
constexpr int aChina2 = 27;
constexpr int aSplash = 28;
constexpr int aBell = 29;
constexpr int aCowbell = 30;
constexpr int aChokeRide = 31;
constexpr int aChokeCrash = 32;
constexpr int aChokeChina = 33;
constexpr int aHatTip = 34;

// The settings the audio code reads, in the units it uses.
struct Controls {
    double kickTune = 0.0;
    double kickDecay = 1.0;
    double kickBeater = 0.5;
    double kickPan = 0.0;
    double snareTune = 0.0;
    double snareDecay = 1.0;
    double snareWires = 1.0;
    double wireTension = 0.5;
    double snare2Tune = 0.0;
    double snare2Wires = 1.0;
    double snarePan = -3.0;
    double tomsTune = 0.0;
    double tomsSpread = 1.0;
    double tomsDecay = 1.0;
    double tomsBend = 1.0;
    double tomsWidth = 1.0;
    double hatTune = 0.0;
    double hatDecay = 1.0;
    double hatHalf = 0.45;
    double hatTight = 0.5;
    double hatPan = -23.0;
    double rideTune = 0.0;
    double rideDecay = 1.0;
    double rideBell = 0.0;
    double rideWash = 1.0;
    double ridePan = 0.0;
    double crashTune = 0.0;
    double crashDecay = 1.0;
    double crashBloom = 1.0;
    double crashWidth = 1.0;
    double percTune = 0.0;
    double percDecay = 1.0;
    double percPan = 10.0;
    double humanize = 1.0;
    double dynamics = 1.0;
    double stick = 0.5;
    double sympathetic = 1.0;
    // MIDI key (0..127, or -1 off) for each articulation aKickHard..aHatTip.
    Array<int, kArts> noteMap = {36, 35, 38, 25, 37, 27, 40, 28, 29, 41, 45, 47,
                                 50, 42, 26, 46, 44, 24, 51, 53, 59, 30, 31, 49,
                                 57, 32, 52, 33, 55, 34, 56, 21, 22, 23, 54};
};

// Which family a piece varies as (kick, snare, tom, hat, ride, crash, perc),
// which level it follows and which output group it is in.
int familyOf(int o) {
    if (o == kKick) return 0;
    if (o <= kSnare2) return 1;
    if (o <= kTomHigh) return 2;
    if (o == kHat) return 3;
    if (o <= kRide2) return 4;
    if (o <= kSplash) return 5;
    return 6;
}

int levelOf(int o) {
    if (o == kKick) return 0;
    if (o == kSnare1) return 1;
    if (o == kSnare2) return 2;
    if (o <= kTomHigh) return 3;
    if (o == kHat) return 4;
    if (o <= kRide2) return 5;
    if (o == kChina1 || o == kChina2) return 7;
    if (o <= kSplash) return 6;
    return 8;
}

int groupOf(int o) {
    if (o == kKick) return 0;
    if (o <= kSnare2) return 1;
    if (o <= kTomHigh) return 2;
    if (o == kHat) return 3;
    if (o <= kRide2) return 4;
    if (o <= kSplash) return 5;
    return 6;
}

// --- the kit's state -----------------------------------------------------------------------

// The two channels at one frame.
struct Frame {
    double l = 0.0;
    double r = 0.0;
};

// What the strokes put into a mode at one frame.
struct Drive {
    double re = 0.0;
    double im = 0.0;
};

// A piece as it rings.
struct Obj {
    bool ringing = false;
    bool held = false;     // a stroke is still delivering into it
    bool excited = false;  // the stroke buffers hold something
    bool dirty = true;     // the bands' decays need working out
    int strokes = 0;       // how many it has had: its variations' number
    double tune = 0.0;     // its pitch against the measured one (a ratio; 0: not set)
    double decay = 1.0;    // its ring against the measured one
    double panL = 1.0;
    double panR = 1.0;
    // The modes: state, step, the step at rest, the angle a sample, decay, gains.
    Array<double, kModes> zr;
    Array<double, kModes> zi;
    Array<double, kModes> rzr;  // counter-phasor for modes with riseMs > 0
    Array<double, kModes> rzi;
    Array<double, kModes> cr;
    Array<double, kModes> ci;
    Array<double, kModes> rcr;
    Array<double, kModes> rci;
    Array<double, kModes> br;
    Array<double, kModes> bi;
    Array<double, kModes> angle;
    Array<double, kModes> rate;
    Array<double, kModes> er;  // a stroke's direction, from the mode's phase
    Array<double, kModes> ei;
    Array<double, kModes> gl;
    Array<double, kModes> gr;
    Array<double, kModes>
        gq;  // the right channel's share of the mode's other half, when it is turned
    Array<int, kModes> modeOn;
    Array<int, kModes> modeLive;  // it rings above the rest level, or was just struck
    Array<int, kModes> riseLive;  // its blooming counter-phasor is still active
    // A cymbal's modes are a pool: each stroke rings the modes of its own
    // body, a mode it shares with what already rings adding to it.
    Array<double, kModes> voiceHz;  // each one's frequency at rest
    Array<int, kModes> voiceBin;    // ... and the pitch bin it answers to
    Array<double, kModes> rise;     // 1/s: how fast it rises
    Array<double, kModes> sl;       // the left channel's share of it
    Array<double, kModes> sc;       // the right channel's: in step ...
    Array<double, kModes> ss;       // ... and a quarter turn ahead
    double modeScale = 1.0;         // what the pedal and its tightness multiply their rates by
    Buffer<double> exRe;            // the strokes into each mode, this tick (mode * exStride + i)
    Buffer<double> exIm;
    int exStride = 0;
    Array<double, kMaxTick> push;  // the strokes' own push on the air, this tick
    Array<double, 2> symr;         // what other drums' strokes put into its lowest modes
    double bend = 0.0;             // semitones above rest, now
    double bendKeep = 0.0;         // what a tick keeps of it
    double pitchOff = 0.0;         // semitones off rest for this stroke (humanize)
    double decayOff = 1.0;         // mode ring scale for this stroke (humanize)
    double damp = 0.0;             // the stroke's extra damping, now
    double dampKeep = 0.0;
    double extra = 0.0;  // damping from a closed pedal or a hand, 1/s
    double wires = 0.0;  // how far the snare's wires are on, 0 .. 1
    double wiresTo = 0.0;
    double energy = 0.0;
    // The bands, two channels each: the fast and slow parts, the level now,
    // its step a sample and where it is going, the filter's state, the shimmer.
    Array<double, kBands * 2> fast;
    Array<double, kBands * 2> slow;
    Array<double, kBands * 2> env;
    Array<double, kBands * 2> envTo;
    Array<double, kBands * 2> slope;
    Array<double, kBands * 2> s1;
    Array<double, kBands * 2> s2;
    Array<double, kBands * 2> shim;
    Array<double, kBands * 2> shimTo;
    Array<double, kBands> b0;
    Array<double, kBands> a1;
    Array<double, kBands> a2;
    Array<double, kBands> norm;  // the level that makes a band's noise one in RMS
    Array<double, kBands> keepFast;
    Array<double, kBands> keepSlow;
    Array<int, kBands> bandOn;
    Array<int, kBands> live;
    int shimCount = 0;
    int shimTurn = 0;
    double shimDepth = 0.0;  // how far the levels wander, as a share
    int shimPeriod = 1;      // ticks between the wander's turns
    double shimChase = 0.0;  // how much of the way to its new place a tick goes
    // The noise's high-pass, and the noise.
    bool hpOn = false;
    bool hpRun = false;
    // The noise's lid: a four-pole low-pass that every stroke opens and
    // that closes after it, as a plate's highest partials die first.
    bool lidOn = false;
    bool lidRun = false;
    double lid = 0.0;         // how far it is open, 0 .. 1
    double lidKeep = 0.0;     // what a tick keeps of that
    double lidTop = 20000.0;  // Hz: where it is when wide open
    double lidSpan = 0.0;     // the logarithm of that over where it rests
    bool lidSettled = false;  // it is closed and `lc` is its filter at rest
    Array<double, 6> lc;      // b0, a1, a2 of its two sections
    Array<double, 8> ls;      // their states, left then right
    double hb = 1.0;
    double ha1 = 0.0;
    double ha2 = 0.0;
    Array<double, 4> hs;
    Array<int, kBands * 2> noise;    // each band's and channel's own noise
    double scale = 1.0;              // ... and its level
    Array<double, kParts> mixSame;   // a group's channels into themselves
    Array<double, kParts> mixCross;  // ... and into each other: their correlation
    // A hi-hat's pedal and a hand on a cymbal.
    double open = 0.0;
    double openTo = 0.0;
    double openMs = 15.0;  // ms the pedal takes from closed to open
    bool follow = false;   // the pedal follows Half Open
    double openRef = 0.0;  // where the pedal was for the rings it holds
    double choke = 0.0;
    double chokeTo = 0.0;
    double grabbed = 0.0;  // a hand's sound, waiting for the next tick
    double level = 0.0;    // its loudest lately, for the editor
};

// A stroke on its way into a piece.
struct Hit {
    bool active = false;
    int object = 0;
    int age = 0;   // ticks since it began
    int life = 0;  // ticks it lasts
    bool drum = false;
    double amp = 0.0;
    int wires = -1;  // 1 or 0: what it does to the snare's wires (-1: nothing)
    double bend = 0.0;
    double bendKeep = 0.0;
    double pitchOff = 0.0;
    double decayOff = 1.0;
    double damp = 0.0;
    double dampKeep = 0.0;
    // The contact: a raised cosine of pulseLength samples.
    int pulseLength = 0;
    int pulseAt = 0;
    double pc = 1.0;
    double ps = 0.0;
    double pcStep = 1.0;
    double psStep = 0.0;
    Array<double, kModes> mr;
    Array<double, kModes> mi;
    // The push: one cycle under a raised cosine, pushLength samples.
    double push = 0.0;
    int pushLength = 0;
    int pushAt = 0;
    double tc = 1.0;
    double ts = 0.0;
    double tcStep = 1.0;
    double tsStep = 0.0;
    // The bands: each channel's wait, each group's swell, the amounts. (A
    // cymbal's swells are its noise's: its fast attack's and its grain's,
    // and what is delivered is the share's square: its power.)
    Array<int, 2> wait;
    Array<int, kParts * 2> swell;         // ticks: [group * 2 + (0 fast, 1 slow)]
    Array<double, kParts * 4> delivered;  // the share given so far, by channel
    Array<double, kBands * 2> af;
    Array<double, kBands * 2> as;
    // A cymbal's sheet: what the stroke gives each band's partials and
    // continuum, the share that blooms and how slowly. Until the sheet's
    // first frames have risen, its noise carries the sheet: the bridge, from
    // `frame` samples after the stroke (when that frame sounds) to `frame`
    // plus a frame, each band's partials' and continuum's envelopes running
    // a tick at a time (the bloom's too), and each channel's gain.
    bool sheeted = false;
    bool bridged = false;  // its noise still carries the sheet
    int frame = 0;
    int seed = 0;         // its partials' phases
    double openAt = 0.0;  // where the hi-hat's pedal is for it
    double bell = 0.0;    // dB more into its body (a ride's Bell)
    int bodies = 0;       // the bodies it rings, and how much of each
    Array<int, kSources> body;
    Array<double, kSources> bodyGain;
    Array<double, kDraws> draw;    // how much of each draw of the sheet it rings
    Array<double, kBands> fastMs;  // each band's decays, this stroke: the fast attack's ...
    Array<double, kBands> slowMs;  // ... the partials' ...
    Array<double, kBands> turbMs;  // ... and the continuum's
    Array<double, kBands> rho;     // each band's right channel over its left, past the place
    double mix = 1.0;              // the share of each band's body its sheet rings; the rest
                                   // is its grain: noise in time
    double click = 0.0;            // its attack's first sample over the attack, times
    Array<double, kParts> common;  // how much of its noise the channels share, each group
    Array<double, kBands> gm;      // each band's grain: the partials' share of it ...
    Array<double, kBands> gt;      // ... and the continuum's
    Array<double, kBands> sm;
    Array<double, kBands> st;
    Array<double, kBands> sb;
    Array<double, kBands> sbl;  // ms its bloom takes
    Array<double, kBands> em;   // e^(-t / partials' ring)
    Array<double, kBands> et;   // ... the continuum's
    Array<double, kBands> eb;   // ... the bloom's
    Array<double, kBands> km;   // what a tick keeps of each
    Array<double, kBands> kt;
    Array<double, kBands> kb;
    Array<double, kBands> cm;  // a bloom's shape: ring / (ring - bloom)
    Array<double, kBands> ct;
    Array<double, kBands> bl;  // each channel's gain: the stage and the band's difference
    Array<double, kBands> br;
};

// The room: early reflections from a ring each side, then a feedback network.
struct Tap {
    int l = 1;  // frames back, each side
    int r = 1;
    double gainL = 0.0;
    double gainR = 0.0;
};

struct Line {
    int length = 2;
    double gain = 0.0;
    double cut = 0.0;    // its low-pass step
    double state = 0.0;  // ... and its state
    double out = 0.0;    // what it gives this frame
};

struct Room {
    Buffer<double> early;
    Buffer<double> lines;
    int earlyMask = 0;
    int earlyAt = 0;
    int lineMask = 0;
    int lineStride = 0;
    int lineAt = 0;
    bool on = false;
    int quiet = 0;
    Array<Tap, kTaps> tap;
    Array<Line, kLines> line;
    double inK = 1.0;  // the low-pass before the room
    double inL = 0.0;
    double inR = 0.0;
    double lowK = 0.0;  // the low-pass that finds what the early reflections leave out
    double lowL = 0.0;
    double lowR = 0.0;
    double wet = 0.0;
    double tail = 0.0;  // its decay, s
};

// A stroke waiting for its sheet's next frame: when it landed (as the time
// from it to the frame's centre), the seed of its partials' phases, and what
// it gives each band.
struct Kick {
    bool ready = false;  // it landed before this hop: the next frame takes it
    int seed = 0;
    double dt = 0.0;               // s from the stroke to the centre of the frame that takes it
    Array<double, kDraws> draw;    // how much of each draw it rings
    Array<double, kBands> slowMs;  // each band's partials' ring
    Array<double, kBands> turbMs;  // ... and its continuum's
    Array<double, kBands> rho;     // its right channel over its left
    Array<double, kBands> modal;
    Array<double, kBands> turb;
    Array<double, kBands> beta;
    Array<double, kBands> bloomMs;
};

// A cymbal's sheet: its partials, its continuum, the strokes waiting, and
// the noise that carries a stroke until its frames have risen.
struct Sheet {
    bool on = false;     // the piece has one
    bool live = false;   // it rings
    bool runs = false;   // it makes a frame this hop
    bool heard = false;  // its level is up this hop
    int count = 0;       // its partials
    int bus = 0;         // the bus its frames go to this hop
    int kicks = 0;       // strokes waiting
    int ready = 0;       // ... of which this hop's frame takes the first `ready`
    int rng = 0;         // the continuum's noise
    double tune = 0.0;   // the ratio its partials are placed for
    double power = 0.0;  // what it holds (partials and continuum), summed over this hop's halves
    double top = 0.0;    // its RMS amplitude lately, for the editor and the hand
    // Each band as its strokes left it: a stroke brings its own rings and
    // its own difference between the channels, and a band that still holds
    // older strokes takes the mean, each by what it brings.
    Array<double, kBands> slowMs;  // the partials' ring
    Array<double, kBands> turbMs;  // the continuum's
    Array<double, kBands> rho;     // the right channel over the left, past the piece's place
    Array<double, kBands> held;    // what each band holds a partial, for that mean
    Array<double, kBands> bandL;   // this hop's gain, each channel: level, place and difference
    Array<double, kBands> bandR;
    bool quietTurb = true;  // the continuum is silent this hop
    Array<Kick, kKicks> kick;
    // Each partial: its frequency at rest, band, decay class, its level in
    // each draw, each channel's own gain (the right one turned), its first
    // bin and six bins' kernel, its turn a hop (cycles), its phase (cycles)
    // and its state: the ringing part and the reservoir.
    Buffer<float> hz;
    Buffer<int> band;
    Buffer<int> cls;
    Buffer<float> w;  // kDraws to a partial
    Buffer<float> gl;
    Buffer<float> rr;
    Buffer<float> ri;
    Buffer<int> k0;
    Buffer<float> kap;
    Buffer<double> step;
    Buffer<double> phi;
    Buffer<double> sRe;
    Buffer<double> sIm;
    Buffer<double> yRe;
    Buffer<double> yIm;
    // The continuum: each bin's band, each band's bins, the bins' noise of
    // the last frame, each band's ringing part and reservoir.
    Buffer<int> binBand;
    int binsTo = 0;  // one past the highest bin with a band
    Array<double, kBands> binsIn;
    Array<double, kBands> modesIn;  // each band's partials
    Buffer<float> zLRe;
    Buffer<float> zLIm;
    Buffer<float> zRRe;
    Buffer<float> zRIm;
    Array<double, kBands> sTurb;
    Array<double, kBands> yTurb;
    Array<double, kBands> bloomMs;  // the bloom its last stroke set
    Array<double, kBands> bandPower;
    // This hop's decays: each class's keep and transfer from the reservoir,
    // each band's reservoir's keep, the continuum's, and the waiting strokes'
    // gains into each class.
    Array<double, kClasses> kS;
    Array<double, kClasses> kTr;
    Array<double, kBands> kY;
    Array<double, kBands> kSt;
    Array<double, kBands> kTrt;
    Array<double, kBands> kYt;
    Array<double, kKicks * kClasses> kickS;
    Array<double, kKicks * kBands> kickY;
    Array<double, kBands> turbL;  // this hop's continuum, each channel, a bin's level
    Array<double, kBands> turbR;
    // The noise: each band a pair of complex poles (a band-pass a quarter
    // octave wide, 12 dB an octave either side) on white noise, the same
    // noise at one in RMS whenever it sounds, times the band's level. The
    // level is each channel's fast attack and, in power, the sheet's own
    // while its frames rise (the bridge).
    Array<double, kBands * 2> fast;    // the fast attack's level, each channel
    Array<double, kBands> fastMs;      // its decay, its strokes' mean
    Array<double, kBands> keepFast;    // what a tick keeps of it
    Array<double, kBands * 2> bridge;  // the sheet carried by the noise, squared, this tick
    // The grain: the share of a stroke's partials and continuum that is not
    // the sheet's (Layer::sheetMix) rings here, as the band's noise, by the
    // sheet's own law a tick at a time: the partials' share and the
    // continuum's each with its ring, the reservoir a bloom empties from,
    // the pedal and the hand. Strokes add in power, and a band rings on as
    // its strokes do.
    Array<double, kBands> grainS;        // the partials' share: its level ...
    Array<double, kBands> grainY;        // ... and its reservoir
    Array<double, kBands> grainT;        // the continuum's share ...
    Array<double, kBands> grainU;        // ... and its reservoir
    Array<double, kBands> grainMs;       // the partials' share's ring, its strokes' mean
    Array<double, kBands> grainTurbMs;   // ... the continuum's
    Array<double, kBands> grainBloomMs;  // the bloom its last stroke set
    Array<double, kBands> grainRho;      // the right channel over the left, past the piece's place
    Array<double, kBands> grainL;        // each channel's gain: the place and that difference
    Array<double, kBands> grainR;
    Array<double, kBands> grainKS;   // what a tick keeps of the partials' share ...
    Array<double, kBands> grainKTr;  // ... takes from its reservoir ...
    Array<double, kBands> grainKT;   // (the continuum's share the same)
    Array<double, kBands> grainKTrT;
    Array<double, kBands> grainKY;  // ... and keeps of the reservoirs
    Array<int, kBands> grainy;      // the band holds some (and over 1: ticks of a swell to come)
    // How much of a band's noise the two channels share: its fast attack's
    // and its grain's, each its strokes' mean, and this tick's mix of each
    // channel's noise into itself and into the other.
    Array<double, kBands> sharedFast;
    Array<double, kBands> sharedGrain;
    Array<double, kBands> same;
    Array<double, kBands> cross;
    Array<double, kBands * 2> env;  // the level now, its step a sample and where it goes
    Array<double, kBands * 2> envTo;
    Array<double, kBands * 2> slope;
    Array<double, kBands * 8> state;  // the two poles' states, each channel (re, im, re, im)
    Array<int, kBands * 2> seed;
    Array<int, kBands> bandOn;
    Array<int, kBands> noisy;        // the band sounds
    Array<double, kBands * 4> pole;  // the two poles (re, im, re, im)
    Array<double, kBands> unit;      // what makes the band's noise one in RMS
    Array<double, kBands * 4> warm;  // the poles' states at rest: sizes, and the second's turn
};

// An output's spectrum and the ring its frames overlap in.
struct SheetBus {
    bool active = false;  // a sheet makes a frame for it this hop
    bool live = false;    // its ring holds something
    int quiet = 99;       // hops since it last took a frame
    int out = 0;          // the output it plays on
    Buffer<float> re;
    Buffer<float> im;
    Buffer<float> olaL;
    Buffer<float> olaR;
};

struct Engine {
    double fs = 48000.0;
    int tick = 16;           // frames between control updates
    int phase = 0;           // frames into the tick
    double dt = 0.0;         // a tick, s
    double noise = 1.0;      // the noise's level at this rate
    double levelKeep = 1.0;  // what a tick keeps of a piece's level as the editor shows it
    Array<Obj, kObjects> obj;
    Array<Hit, kHits> hit;
    Array<Layer, 3> scratch;
    Array<Frame, kMaxTick> out;                  // the piece just rendered
    Array<Array<Frame, kMaxTick>, kParts> part;  // its groups of bands, before they are mixed
    Array<double, kMaxTick> pulse;               // a stroke's contact, this tick
    Array<double, 2 * kBands> wireShape;  // what other drums' strokes put into each snare's wires
    // The sheets: frames of `size` frames a hop apart (32 ticks), each made
    // over the hop's ticks, slot by slot, and overlapped in each bus's ring.
    int size = 2048;
    int hop = 512;
    int lg = 11;         // log2 of the size
    int mask = 0;        // the rings' mask: twice the size, less one
    int slot = 0;        // the tick's slot in its hop
    int readAt = 0;      // where in the rings this tick plays from
    int writeAt = 0;     // ... and where the next frame goes
    double hopDt = 0.0;  // a hop, s
    Array<Sheet, kSheets> sheet;
    Array<SheetBus, kSheetBuses> bus;
    Buffer<float> sine;    // a turn's sines, kSine + 1 of them
    Buffer<float> window;  // the frames' Hann window, scaled so four overlap to one
    Buffer<float> rise;    // a stroke's frames as they rise, overlapped
    Buffer<int> bitRev;
    Buffer<float> twCos;  // the inverse FFT's turns
    Buffer<float> twSin;
    Array<double, kLevels> levels;  // each level's gain, as the sheets take it
    Array<int, kOuts> outs;         // each group's output
};

// Every amount silent and every share whole: the kit before its numbers.
void blankKit(Kit& k) {
    for (int o = 0; o < kObjects; ++o) {
        Model& m = k.model[o];
        m.modes = 0;
        m.bands = 0;
        m.side.fill(1.0);
        m.glide.fill(1.0);
        m.early.fill(1.0);
        m.bandQ.fill(4.0);
        m.fastMs.fill(20.0);
        m.slowMs.fill(200.0);
        m.ms.fill(100.0);
        m.sheetModes = 0;
        m.drawModes.fill(0);
        m.drawSigma.fill(3.8);
    }
    for (int i = 0; i < kRecipes; ++i) {
        Recipe& r = k.recipe[i];
        r.layers = 0;
        for (int n = 0; n < kLayers; ++n) {
            r.layer[n].mode.fill(-120.0);
            r.layer[n].fast.fill(-120.0);
            r.layer[n].slow.fill(-120.0);
            r.layer[n].turb.fill(-120.0);
            r.layer[n].bloomMs.fill(3.0);
            r.layer[n].beta.fill(0.0);
            r.layer[n].fastMs.fill(12.0);
            r.layer[n].slowMs.fill(200.0);
            r.layer[n].turbMs.fill(100.0);
            r.layer[n].ild.fill(0.0);
            r.layer[n].body = -1;
            r.layer[n].draw = 0;
            r.layer[n].sheetMix = 1.0;
            r.layer[n].click = 0.0;
            r.layer[n].common.fill(0.0);
        }
    }
    for (int i = 0; i < kBodies; ++i) k.body[i].modes = 0;
    k.hatFast.fill(20.0);
    k.hatSlow.fill(200.0);
    k.hatTurb.fill(100.0);
    k.hatModeMs.fill(1000.0);
    k.symDb.fill(-120.0);
    k.wireSymDb.fill(-120.0);
}

// The fitted block's words.
void setPiece(Model& m, int modes, int bands, double hp, double pan, double offsetMs,
              double offsetSpread, double shimmer, double shimmerHz, double chokeMs, double grab) {
    m.modes = modes;
    m.bands = bands;
    m.hp = hp;
    m.pan = pan;
    m.offsetMs = offsetMs;
    m.offsetSpread = offsetSpread;
    m.shimmer = shimmer;
    m.shimmerHz = shimmerHz;
    m.chokeMs = chokeMs;
    m.grab = grab;
}

void setLid(Model& m, double lidHz, double lidMs) {
    m.lidHz = lidHz;
    m.lidMs = lidMs;
}

void setPart(Model& m, int g, double ildFast, double ildSlow, double common, double choke) {
    m.ildFast[g] = ildFast;
    m.ildSlow[g] = ildSlow;
    m.common[g] = common;
    m.choke[g] = choke;
}

void setMode(Model& m, int j, double hz, double ms, double phase, double wire, double side,
             double glide, double early) {
    m.hz[j] = hz;
    m.ms[j] = ms;
    m.phase[j] = phase;
    m.wire[j] = wire;
    m.side[j] = side;
    m.glide[j] = glide;
    m.early[j] = early;
}

void setBand(Model& m, int b, int part, double hz, double q, double fastMs, double slowMs) {
    m.part[b] = part;
    m.bandHz[b] = hz;
    m.bandQ[b] = q;
    m.fastMs[b] = fastMs;
    m.slowMs[b] = slowMs;
}

// A cymbal's sheet: its partials, its decay classes' spread and its seed ...
void setSheet(Model& m, int modes, double qSpread, int seed) {
    m.sheetModes = modes;
    m.sheetQSpread = qSpread;
    m.sheetSeed = seed;
}

// ... and one of its draws: how many of its partials, their levels' spread.
void setDraw(Model& m, int d, int modes, double sigmaDb) {
    m.drawModes[d] = modes;
    m.drawSigma[d] = sigmaDb;
}

// A cymbal's stroke: its body and the draw of its sheet it rings.
void setStrike(Layer& l, int body, int draw) {
    l.body = body;
    l.draw = draw;
}

// A cymbal's stroke that is not all its sheet's: the share that is, its
// click, and how much of its noise the channels share in each group of
// bands.
void setGrain(Layer& l, double sheetMix, double click, double commonLow, double commonMid,
              double commonHigh) {
    l.sheetMix = sheetMix;
    l.click = click;
    l.common[0] = commonLow;
    l.common[1] = commonMid;
    l.common[2] = commonHigh;
}

void setRecipe(Recipe& r, int object, int layers, int wires, double track) {
    r.object = object;
    r.layers = layers;
    r.wires = wires;
    r.track = track;
}

void setLayer(Layer& l, double vel, double level, double volume, double contact, double bend,
              double bendMs, double damp, double dampMs) {
    l.vel = vel;
    l.level = level;
    l.volume = volume;
    l.contact = contact;
    l.bend = bend;
    l.bendMs = bendMs;
    l.damp = damp;
    l.dampMs = dampMs;
}

void setThump(Layer& l, double thump, double thumpMs) {
    l.thump = thump;
    l.thumpMs = thumpMs;
}

void setBloom(Layer& l, int g, double fast, double slow) {
    l.bloomFast[g] = fast;
    l.bloomSlow[g] = slow;
}
// --- fitted models begin -------------------------------------------------------------------
//
// The kit as measured, written by drumlin-fit (plugins/drumlin/fit): every
// number is a fitted constant or a smoothed curve's anchor.

void fittedPiece0(Kit& k) {
    Model& m = k.model[0];
    setPiece(m, 14, 12, 231.0, -6.4087, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 13757.0, 164.45);
    setPart(m, 0, -1.1221, -1.4547, 0.9223, 28.333);
    setPart(m, 1, 0.39983, -0.20737, 0.78567, 50.0);
    setPart(m, 2, -0.042402, 0.93705, 0.96245, 143.33);
    setMode(m, 0, 41.016, 119.36, -3.0915, 0.0, 1.0, 1.0805, 0.29814);
    setMode(m, 1, 76.172, 108.56, 0.31473, 0.0, 1.0, 0.45952, 0.50668);
    setMode(m, 2, 108.4, 72.43, -2.2771, 0.0, 1.0, 1.105, 0.90734);
    setMode(m, 3, 125.98, 80.603, 1.8428, 0.0, 1.0, 1.0671, 0.57901);
    setMode(m, 4, 158.2, 188.88, 1.3684, 0.0, 1.0, 0.99969, 2.1326);
    setMode(m, 5, 175.78, 106.76, 1.8329, 0.0, 1.0, 0.70248, 2.8774);
    setMode(m, 6, 202.15, 164.48, -0.85305, 0.0, 1.0, 0.9589, 0.28218);
    setMode(m, 7, 225.59, 181.23, -0.61037, 0.0, 1.0, 0.4115, 0.78079);
    setMode(m, 8, 251.95, 302.02, 2.3836, 0.0, 1.0, 0.21852, 1.7004);
    setMode(m, 9, 266.6, 136.11, -1.1818, 0.0, 1.0, 0.9188, 1.5572);
    setMode(m, 10, 287.11, 98.213, -1.033, 0.0, 1.0, 0.32328, 0.94696);
    setMode(m, 11, 313.48, 23.868, 2.8856, 0.0, 1.0, 0.5899, 1.5583);
    setMode(m, 12, 331.06, 42.898, -2.0788, 0.0, 1.0, 0.55358, 2.0654);
    setMode(m, 13, 375.0, 45.658, 0.76174, 0.0, 1.0, 0.36349, 2.433);
    setBand(m, 0, 1, 420.0, 3.2199, 6.7839, 35.681);
    setBand(m, 1, 1, 554.94, 3.2199, 2.1861, 3.3175);
    setBand(m, 2, 1, 733.24, 3.2199, 23.813, 41.471);
    setBand(m, 3, 1, 968.83, 3.2199, 29.232, 41.932);
    setBand(m, 4, 1, 1280.1, 3.2199, 13.308, 33.142);
    setBand(m, 5, 1, 1691.4, 3.2199, 12.162, 56.305);
    setBand(m, 6, 1, 2234.8, 3.2199, 7.7717, 48.371);
    setBand(m, 7, 1, 2952.9, 3.2199, 0.51329, 72.644);
    setBand(m, 8, 2, 3901.6, 3.2199, 11.025, 57.644);
    setBand(m, 9, 2, 5155.2, 3.2199, 8.6108, 63.517);
    setBand(m, 10, 2, 6811.5, 3.2199, 2.2095, 3.5475);
    setBand(m, 11, 2, 9000.0, 3.2199, 0.40197, 3.0004);
}

void fittedStroke0(Kit& k) {
    Recipe& r = k.recipe[0];
    setRecipe(r, 0, 3, 0, 0.92999);
    {
        Layer& l = r.layer[0];
        setLayer(l, 20.0, -2.4856, -7.0, 1.9978, 4.3736, 17.567, 31.327, 5.3398);
        setThump(l, -18.793, 3.29);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 2.5619, 120.47);
        setBloom(l, 2, 0.0, 57.3);
        l.mode = {-2.2569, -12.897, -34.036, -4.7236, -44.325, -35.166, -49.3,
                  -37.128, -53.26,  -57.217, -56.815, -22.6,   -34.103, -25.432};
        l.fast = {-108.0,  -110.09, -11.725, -12.882, -9.1373, -6.0915, -8.998,
                  -107.91, -19.477, -22.865, -108.35, -112.13, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-107.68, -107.97, -42.308, -35.712, -106.07, -33.661, -31.598,
                  -28.763, -31.156, -34.87,  -106.84, -107.09, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 60.0, -8.1069, -7.0, 3.6796, 6.0047, 29.986, 58.22, 6.2594);
        setThump(l, -3.279, 2.3866);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 2.3204, 102.39);
        setBloom(l, 2, 1.3732, 102.42);
        l.mode = {3.7426,  -6.9447, -27.909, 1.9141,  -64.573, -30.723, -34.93,
                  -30.091, -38.657, -56.905, -32.825, -31.038, -20.123, -28.746};
        l.fast = {-24.322, -105.69, -69.243, -24.695, -9.5103, 0.30082, 0.38176,
                  6.7597,  -4.069,  -22.208, -71.173, -99.124, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-33.121, -107.73, -79.203, -111.36, -31.018, -26.554, -21.709,
                  -25.099, -27.431, -27.516, -19.512, -109.48, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 104.0, -6.6453, -7.0, 4.2677, 6.0877, 74.219, 67.758, 4.4291);
        setThump(l, -2.0001, 3.1695);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 69.598);
        setBloom(l, 2, 0.0, 56.309);
        l.mode = {0.0096502, -15.716, -24.712, -8.7713, -70.864, -57.162, -44.492,
                  -26.76,    -48.23,  -46.658, -48.833, -27.129, -15.044, -37.976};
        l.fast = {-105.86, -105.44, -101.7,  -36.741, -1.9955, -4.1469, 0.86725,
                  -82.046, -11.775, -5.0929, -81.684, -96.549, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-50.488, -108.59, -108.14, -50.264, -27.335, -28.788, -30.982,
                  -32.175, -25.882, -30.814, -104.33, -111.38, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke1(Kit& k) {
    Recipe& r = k.recipe[1];
    setRecipe(r, 0, 3, 0, 0.92999);
    {
        Layer& l = r.layer[0];
        setLayer(l, 20.0, -2.6571, -7.0, 2.7293, 5.3406, 45.962, 36.339, 4.8702);
        setThump(l, -10.017, 2.4358);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 4.8859, 67.447);
        setBloom(l, 2, 1.6023, 61.471);
        l.mode = {1.1807,  -16.007, -17.732, -10.308, -32.055, -37.609, -33.542,
                  -21.105, -46.213, -79.988, -37.552, -7.9007, -13.551, -35.502};
        l.fast = {-108.84, -112.66, -40.559, -12.043, -9.2184, -9.2877, -12.865,
                  -107.6,  -22.375, -44.799, -107.12, -107.64, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-103.08, -105.13, -67.823, -36.752, -106.68, -26.664, -36.919,
                  -34.473, -34.706, -37.538, -39.092, -108.13, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 60.0, -5.72, -7.0, 3.3838, 5.3374, 71.176, 17.587, 14.689);
        setThump(l, -3.9437, 2.3987);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 2.4532, 3.3568);
        setBloom(l, 2, 3.4439, 117.68);
        l.mode = {2.6001,  -13.839, -23.374, -3.8055, -69.764, -26.363, -31.564,
                  -19.867, -43.67,  -75.646, -43.508, -24.238, -16.504, -34.288};
        l.fast = {-94.373, -109.47, -106.7,  -59.382, -105.69, -0.70762, -11.349,
                  -109.82, -12.595, -44.087, -74.113, -109.87, -120.0,   -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,   -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,   -120.0};
        l.slow = {-61.954, 5.918,   -92.394, -67.482, -34.966, -31.305, -23.886,
                  -44.587, -27.306, -38.017, -17.863, -29.627, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 104.0, -1.274, -7.0, 2.425, 5.5632, 76.214, 46.667, 12.302);
        setThump(l, -20.207, 2.6016);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 3.481, 142.77);
        setBloom(l, 2, 2.2017, 64.124);
        l.mode = {-4.0846, -16.049, -22.947, -13.594, -56.22,  -36.584, -34.08,
                  -33.243, -45.502, -45.716, -33.753, -9.6278, -10.187, -72.187};
        l.fast = {-106.91, -66.268, -3.0661, -14.032, -12.993, -9.4426, -15.95,
                  -72.033, -20.964, -16.388, -102.43, -107.86, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-108.01, -48.532, -24.335, -26.754, -106.29, -66.298, -37.721,
                  -38.429, -36.15,  -40.318, -21.216, -41.32,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece1(Kit& k) {
    Model& m = k.model[1];
    setPiece(m, 13, 20, 150.0, -9.0259, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 9124.8, 126.43);
    setPart(m, 0, 1.2966, -3.0482, 0.73233, 28.333);
    setPart(m, 1, -1.6982, 3.8414, 0.61083, 50.0);
    setPart(m, 2, -0.78833, 0.33278, 0.39708, 143.33);
    setMode(m, 0, 205.08, 58.0, 1.802, 16.087, 1.0, 0.50571, 0.0038431);
    setMode(m, 1, 237.31, 100.12, 1.7956, 47.204, 1.0, 0.61041, 1.9306);
    setMode(m, 2, 319.34, 114.58, -1.6308, 26.917, 1.0, 0.2739, 0.91387);
    setMode(m, 3, 410.16, 129.61, -0.95901, 13.916, 1.0, 0.58799, 2.1573);
    setMode(m, 4, 430.66, 78.781, 1.0394, 56.904, 1.0, 0.76631, 2.5849);
    setMode(m, 5, 480.47, 85.454, -1.9369, 33.303, 1.0, 0.42362, 1.7441);
    setMode(m, 6, 626.95, 85.99, 0.41744, 20.329, 1.0, 0.43073, 0.38336);
    setMode(m, 7, 785.16, 62.429, -2.3605, 26.749, 1.0, 0.28314, 2.7455);
    setMode(m, 8, 908.2, 1313.3, -3.0387, 21.43, 1.0, 0.75384, 1.1727);
    setMode(m, 9, 952.15, 145.57, -2.6166, 46.698, 1.0, 0.79192, 2.1007);
    setMode(m, 10, 1054.7, 40.598, -0.81257, 82.06, 1.0, 0.42384, 0.34758);
    setMode(m, 11, 1127.9, 125.26, 1.4567, 22.082, 1.0, 0.22564, 1.251);
    setMode(m, 12, 1265.6, 134.29, -0.44283, 48.562, 1.0, 0.93887, 1.8046);
    setBand(m, 0, 1, 350.0, 4.4661, 17.972, 69.669);
    setBand(m, 1, 1, 428.0, 4.4661, 5.6553, 40.234);
    setBand(m, 2, 1, 523.37, 4.4661, 14.785, 188.37);
    setBand(m, 3, 1, 640.0, 4.4661, 16.517, 136.39);
    setBand(m, 4, 1, 782.62, 4.4661, 14.379, 93.261);
    setBand(m, 5, 1, 957.03, 4.4661, 22.918, 882.9);
    setBand(m, 6, 1, 1170.3, 4.4661, 35.157, 118.69);
    setBand(m, 7, 1, 1431.1, 4.4661, 42.127, 95.971);
    setBand(m, 8, 1, 1750.0, 4.4661, 28.144, 76.753);
    setBand(m, 9, 1, 2140.0, 4.4661, 43.479, 128.38);
    setBand(m, 10, 1, 2616.8, 4.4661, 35.384, 80.133);
    setBand(m, 11, 2, 3200.0, 4.4661, 5.1377, 62.336);
    setBand(m, 12, 2, 3913.1, 4.4661, 47.92, 119.1);
    setBand(m, 13, 2, 4785.1, 4.4661, 0.43488, 62.713);
    setBand(m, 14, 2, 5851.5, 4.4661, 0.4, 41.354);
    setBand(m, 15, 2, 7155.4, 4.4661, 0.83159, 81.443);
    setBand(m, 16, 2, 8750.0, 4.4661, 2.0152, 36.307);
    setBand(m, 17, 2, 10700.0, 4.4661, 0.4, 46.285);
    setBand(m, 18, 2, 13084.0, 4.4661, 0.41763, 3.0903);
    setBand(m, 19, 2, 16000.0, 4.4661, 0.40041, 3.0009);
}

void fittedStroke2(Kit& k) {
    Recipe& r = k.recipe[2];
    setRecipe(r, 1, 4, 1, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 15.0, -7.1818, 0.0, 1.921, 3.0901, 6.9178, 11.413, 2.2675);
        setThump(l, -27.12, 2.5065);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 21.048);
        setBloom(l, 2, 2.1754, 74.464);
        l.mode = {5.9182,  -51.887, -17.303, -84.813, -28.974, -23.368, -50.721,
                  -15.188, -45.659, -19.289, -15.322, -20.79,  -31.571, -120.0};
        l.fast = {-114.01, -95.28,  8.4892,  8.755,   -7.4998, -3.1895, -19.161,
                  -4.8233, -104.09, -10.494, -101.42, -8.927,  -13.342, -92.307,
                  -78.424, -109.11, -83.646, -112.6,  -113.54, -107.24, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-1.0062, -1.5185, -16.163, -1.3573, -6.3054, -78.757, -18.337,
                  -3.057,  -9.7761, -12.163, -4.1817, -4.7872, -16.773, -4.2465,
                  -10.494, -17.511, -16.684, -30.265, -116.98, -110.46, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 44.0, -4.1319, 0.0, 0.49833, 3.1053, 6.3338, 97.483, 18.066);
        setThump(l, -42.867, 2.287);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 37.315);
        setBloom(l, 2, 0.0, 97.657);
        l.mode = {0.74335, -37.64,  -8.5796, -48.745, -60.932, -11.976, -22.62,
                  -18.127, -35.335, -32.409, -32.891, -47.136, -57.088, -120.0};
        l.fast = {8.8239,  -13.283, 11.374,  4.0839,  -2.6074, -2.7669, -10.025,
                  -5.0831, -13.836, -23.379, -20.112, -73.689, -21.074, -6.8323,
                  -21.732, -105.45, -115.7,  -115.17, -106.78, -111.91, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-10.07,  -5.5848, -16.269, -95.649, -19.576, -108.52, -24.899,
                  -35.951, -16.108, -23.592, -16.62,  -9.8704, -24.293, -8.5511,
                  -16.572, -21.904, -18.525, -29.049, -107.38, -106.61, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 80.0, -4.1728, 0.0, 0.4835, 4.6945, 4.3684, 10.017, 5.8025);
        setThump(l, -44.296, 2.3504);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 32.317);
        setBloom(l, 2, 5.4795, 58.113);
        l.mode = {-0.59004, -45.625, -12.292, -60.286, -49.849, -63.308, -40.629,
                  -30.432,  -49.392, -21.014, -41.145, -37.551, -53.417, -120.0};
        l.fast = {7.1854,  9.8588,  5.436,   8.5232,  -11.701, -8.1213, -3.9969,
                  -7.4954, -12.4,   -11.948, -17.489, -17.042, -12.658, -89.887,
                  -42.153, -92.222, -98.137, -107.9,  -105.63, -106.6,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-8.0848, -1.979,  -11.214, -27.956, -17.436, -102.73, -25.747,
                  -104.85, -15.845, -41.92,  -22.07,  -11.62,  -38.213, -9.1008,
                  -24.758, -31.713, -18.686, -28.803, -103.45, -109.74, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[3];
        setLayer(l, 114.0, -6.318, 0.0, 0.48931, 4.9197, 12.136, 76.74, 2.112);
        setThump(l, -33.291, 1.4101);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 62.73);
        l.mode = {-1.6382, -61.205, -32.493, -74.913, -65.358, -4.8209, -35.601,
                  -19.146, -17.208, -29.594, -45.467, -33.174, -39.633, -120.0};
        l.fast = {13.661,  13.907,  7.2823,  6.6429,  -109.27,  -4.297,  -0.23478,
                  -107.37, -92.837, -9.0551, -7.5035, -0.09906, -8.4595, 7.6659,
                  2.3223,  -97.384, -82.514, -119.35, -103.58,  -113.6,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,   -120.0,  -120.0};
        l.slow = {-3.256,  -103.7,  -5.155,  -35.366, 3.2326,  -33.483, -22.029,
                  -105.39, -94.501, -104.99, -110.53, -13.344, -56.414, -15.878,
                  -10.611, -99.832, -20.127, -40.652, -108.63, -112.1,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke3(Kit& k) {
    Recipe& r = k.recipe[3];
    setRecipe(r, 1, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 20.0, -15.576, -4.0, 1.7278, 3.8047, 7.2295, 85.035, 15.235);
        setThump(l, -15.548, 2.9382);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {13.102,  -31.661, -19.356, -62.783, -97.587, -34.883, -25.376,
                  -43.312, -54.961, -54.107, -39.529, -60.087, -67.822, -120.0};
        l.fast = {-19.259, -119.27, 16.651,  17.064,  -14.891, 12.6,    -5.0389,
                  -120.31, -110.07, -107.96, -111.0,  -111.82, -103.51, -2.1318,
                  -104.28, -107.89, -118.05, -109.02, -109.54, -107.85, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-21.499, -120.9,  -24.007, -23.28,  -18.942, -96.82,  -31.817,
                  -104.46, -117.08, -119.09, -112.64, -104.39, -108.4,  -107.25,
                  -104.77, -101.6,  -104.64, -107.47, -108.62, -112.29, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 84.0, -17.142, -4.0, 2.011, 5.4955, 8.3178, 74.957, 4.4759);
        setThump(l, -33.583, 1.4346);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {13.157,  -26.412, -18.98,  -77.768, -70.92,  -35.651, -48.421,
                  -36.712, -56.042, -44.486, -22.856, -61.636, -53.338, -120.0};
        l.fast = {5.9729,  -20.722, 19.846,  20.842,  -100.09, -2.1216, -5.4078,
                  -103.29, -103.3,  -114.09, -104.94, -73.885, -114.84, -87.356,
                  -94.552, -106.92, -102.19, -102.99, -108.08, -114.7,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-8.4874, -83.256, -16.068, -15.16,  -23.127, -106.68, -28.52,
                  -108.57, -107.54, -103.26, -117.3,  -108.73, -115.03, -111.68,
                  -111.83, -101.46, -113.34, -111.95, -106.76, -98.7,   -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke4(Kit& k) {
    Recipe& r = k.recipe[4];
    setRecipe(r, 1, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -5.8856, -11.0, 1.2559, 1.8893, 18.928, 43.289, 3.8623);
        setThump(l, -16.538, 5.1926);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-42.35,  -43.206, -39.282, -38.791, -46.981, -48.647, -64.829,
                  -67.593, -59.102, -49.227, -9.2197, -23.577, -55.339, -120.0};
        l.fast = {-5.4426, -85.728,  15.155,  9.3519,  -0.066619, 10.299,  0.42853,
                  -109.53, -0.70625, -83.598, -91.496, 0.98326,   -27.3,   -5.0222,
                  -20.473, -112.87,  -98.946, -110.11, -110.47,   -110.33, -120.0,
                  -120.0,  -120.0,   -120.0,  -120.0,  -120.0,    -120.0,  -120.0};
        l.slow = {-25.143, 4.6218,  -53.736, -32.537, -18.791, -108.85, -11.634,
                  -107.08, -15.909, -17.138, -14.4,   -17.88,  -11.748, -15.02,
                  -14.006, -15.179, -63.461, -65.322, -111.36, -111.47, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece2(Kit& k) {
    Model& m = k.model[2];
    setPiece(m, 13, 20, 150.0, -1.3714, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 5965.7, 154.61);
    setPart(m, 0, 0.10183, -2.641, 0.82522, 28.333);
    setPart(m, 1, -1.0395, -1.4255, 0.73191, 50.0);
    setPart(m, 2, 0.58769, -0.43155, 0.70721, 143.33);
    setMode(m, 0, 149.41, 62.0, 1.413, 16.689, 1.0, 0.84471, 0.28317);
    setMode(m, 1, 234.38, 281.47, -0.64683, 0.80784, 1.0, 0.4068, 0.14334);
    setMode(m, 2, 269.53, 55.563, -0.21961, 22.602, 1.0, 0.71148, 0.39695);
    setMode(m, 3, 325.19, 61.746, -1.5767, 35.156, 1.0, 0.4817, 1.6761);
    setMode(m, 4, 421.88, 979.76, -1.0081, 40.962, 1.0, 0.93271, 0.13261);
    setMode(m, 5, 465.82, 352.09, -2.3825, 12.766, 1.0, 0.44401, 2.4916);
    setMode(m, 6, 503.91, 981.62, -0.058948, 65.019, 1.0, 0.579, 0.33326);
    setMode(m, 7, 562.5, 170.31, -1.3417, 0.4978, 1.0, 0.27632, 1.0842);
    setMode(m, 8, 580.08, 257.68, 2.7361, 7.0222, 1.0, 0.26387, 2.2603);
    setMode(m, 9, 600.59, 108.63, -1.9703, 14.944, 1.0, 0.97754, 0.080103);
    setMode(m, 10, 682.62, 168.54, 2.4723, 19.865, 1.0, 1.0668, 2.1189);
    setMode(m, 11, 820.31, 62.479, -2.1634, 6.6938, 1.0, 0.82056, 1.3405);
    setMode(m, 12, 849.61, 39.153, 1.6602, 25.429, 1.0, 0.88808, 0.49865);
    setBand(m, 0, 1, 350.0, 4.4661, 25.188, 117.03);
    setBand(m, 1, 1, 428.0, 4.4661, 116.23, 442.03);
    setBand(m, 2, 1, 523.37, 4.4661, 127.09, 321.95);
    setBand(m, 3, 1, 640.0, 4.4661, 84.887, 252.75);
    setBand(m, 4, 1, 782.62, 4.4661, 53.38, 109.6);
    setBand(m, 5, 1, 957.03, 4.4661, 68.155, 101.07);
    setBand(m, 6, 1, 1170.3, 4.4661, 42.592, 61.03);
    setBand(m, 7, 1, 1431.1, 4.4661, 38.98, 64.928);
    setBand(m, 8, 1, 1750.0, 4.4661, 0.44993, 52.319);
    setBand(m, 9, 1, 2140.0, 4.4661, 27.013, 54.32);
    setBand(m, 10, 1, 2616.8, 4.4661, 20.881, 58.458);
    setBand(m, 11, 2, 3200.0, 4.4661, 4.0321, 50.97);
    setBand(m, 12, 2, 3913.1, 4.4661, 2.28, 56.883);
    setBand(m, 13, 2, 4785.1, 4.4661, 1.9261, 63.843);
    setBand(m, 14, 2, 5851.5, 4.4661, 0.83605, 55.465);
    setBand(m, 15, 2, 7155.4, 4.4661, 0.40426, 5.7686);
    setBand(m, 16, 2, 8750.0, 4.4661, 21.024, 71.48);
    setBand(m, 17, 2, 10700.0, 4.4661, 0.41577, 91.91);
    setBand(m, 18, 2, 13084.0, 4.4661, 2.1004, 3.0006);
    setBand(m, 19, 2, 16000.0, 4.4661, 0.40052, 80.885);
}

void fittedStroke5(Kit& k) {
    Recipe& r = k.recipe[5];
    setRecipe(r, 2, 4, 1, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 15.0, -3.3315, -2.0, 0.89079, 1.7008, 252.7, 10.571, 41.668);
        setThump(l, -43.679, 2.1633);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 1.247, 54.306);
        setBloom(l, 2, 77.144, 89.364);
        l.mode = {0.53576, -27.211, -20.895, -36.147, -42.848, -23.265, -32.015,
                  -30.886, -21.973, -32.184, -47.116, -29.376, -23.739, -120.0};
        l.fast = {11.139,  7.6015, 1.2478,  -2.0684, -6.8085, -8.1205, -14.204,
                  -9.1692, 2.8287, -8.6944, -18.239, 13.45,   10.986,  15.514,
                  22.998,  -18.06, -22.821, -107.35, -114.9,  -103.75, -120.0,
                  -120.0,  -120.0, -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-1.1921, -111.35, -114.97, -104.78, -11.386, -19.826, 0.86285,
                  -1.0247, -1.2078, -12.7,   -3.7734, -17.854, -6.4604, -13.37,
                  -11.841, -63.791, -32.961, -32.255, -113.97, -28.792, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 44.0, -7.9755, -2.0, 0.70858, 3.2285, 20.59, 18.419, 31.101);
        setThump(l, -42.761, 3.2707);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 64.025);
        l.mode = {5.9732,  -16.837, -10.509, -18.238, -15.562, -15.837, -48.548,
                  -60.323, -16.314, -27.759, -48.679, -8.3056, -27.256, -120.0};
        l.fast = {18.44,   1.3809,  -5.4353, 10.561,  -0.63372, -4.618,  -110.38,
                  -113.98, -111.87, -105.97, -111.13, -114.11,  -2.4475, -20.866,
                  -1.3236, -1.1878, -110.7,  -99.257, -115.67,  -108.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,   -120.0,  -120.0};
        l.slow = {9.8354,  -6.8707, -10.627, -107.48, -103.09, -108.75, 1.2177,
                  -3.7455, -15.003, -21.497, -13.96,  -3.9903, -4.1394, -4.4462,
                  -2.604,  -9.8076, -16.932, -27.74,  -109.31, -20.608, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 80.0, -4.5396, -2.0, 0.22272, 4.3528, 21.154, 50.25, 21.799);
        setThump(l, -10.797, 4.1654);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.61345, 46.859);
        setBloom(l, 2, 1.0997, 33.95);
        l.mode = {-2.0824, -23.756, -28.414, -33.675, -13.039, -24.458, -31.693,
                  -65.464, -14.596, -24.011, -55.118, -25.226, -29.926, -120.0};
        l.fast = {14.577,  -18.288, -4.8705, 6.395,   -2.869,  -39.213, -13.068,
                  -18.549, -105.54, -99.665, -11.868, -105.11, -2.5892, -7.5875,
                  -5.104,  -2.6914, -72.091, -111.22, -109.22, -103.59, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {0.099693, -16.675, -21.703, -107.97, -96.912, -55.253, -3.9181,
                  -28.107,  -10.27,  -30.828, -14.8,   -12.49,  -9.9095, -15.192,
                  -7.5098,  -10.669, -23.3,   -33.825, -105.05, -33.192, -120.0,
                  -120.0,   -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[3];
        setLayer(l, 114.0, -4.8808, -2.0, 0.12971, 0.64081, 399.86, 23.724, 0.55974);
        setThump(l, -8.9877, 3.3358);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 20.173);
        l.mode = {-13.278, -22.487, -44.632, -2.9019, -12.19,  -15.02,  -27.07,
                  -65.68,  -22.808, -28.703, -27.27,  -18.744, -26.138, -120.0};
        l.fast = {-104.88, -18.863, -15.583, -99.957, 3.1211,  -0.52111, 2.9473,
                  -4.4089, 8.6566,  -1.2803, -27.279, -2.4415, -0.56325, -11.664,
                  6.4849,  0.44794, -21.616, -103.74, -108.81, -117.57,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,   -120.0};
        l.slow = {-25.545, -15.932, -13.183, -106.2,  -29.27,  -27.201, -14.246,
                  -11.312, -115.58, -17.807, -29.96,  -9.9754, -8.8592, -13.699,
                  -8.968,  -5.715,  -17.433, -32.604, -106.84, -31.582, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke6(Kit& k) {
    Recipe& r = k.recipe[6];
    setRecipe(r, 2, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 20.0, -13.703, -2.0, 0.70093, 2.7067, 3.5274, 16.471, 1.6922);
        setThump(l, -25.888, 8.4767);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {15.748,  -14.627, -69.494, -69.533, -56.731, -50.677, -35.551,
                  -94.765, -46.105, -63.995, -67.616, -22.336, -17.234, -120.0};
        l.fast = {18.034,   -13.443, -36.898, -4.8677, -79.112, -17.415, -1.8831,
                  -9.1057,  7.2518,  -111.69, -99.803, 7.7341,  -8.4809, 8.6425,
                  -0.85992, 3.561,   -107.63, -111.24, -104.97, -99.335, -120.0,
                  -120.0,   -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-78.426, -16.101, -16.224, -33.118, -112.3,  -23.687, -21.7,
                  -115.97, -94.099, -114.61, -106.07, -100.55, -102.07, -103.91,
                  -110.14, -109.46, -109.95, -106.37, -102.81, -105.99, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 84.0, -14.236, -2.0, 0.43329, 2.2646, 26.668, 31.932, 2.0067);
        setThump(l, 5.9143, 1.3592);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {9.9288,  -18.919, -33.325, -69.983, -36.835, -13.296, -43.464,
                  -110.82, -52.956, -6.5541, -62.036, -10.142, -34.557, -120.0};
        l.fast = {18.202,  -27.187, -24.478, -16.24,  -54.117, -105.02, -106.38,
                  -11.99,  -111.61, -49.027, -77.164, 6.2565,  -12.042, 3.475,
                  0.87931, -9.9611, -111.09, -108.32, -112.13, -109.82, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-15.182, -34.927, -33.564, -31.818, -45.673, -19.793, -47.08,
                  -22.91,  -89.274, -103.49, -117.26, -94.461, -107.79, -111.82,
                  -104.08, -115.56, -106.31, -113.16, -107.89, -113.73, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece3(Kit& k) {
    Model& m = k.model[3];
    setPiece(m, 14, 14, 220.0, 46.118, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 2512.1, 15.621);
    setPart(m, 0, -1.7838, 1.0714, 0.94428, 28.333);
    setPart(m, 1, 2.6654, 1.8623, 0.32686, 50.0);
    setPart(m, 2, 2.8549, 6.1744, 0.63935, 143.33);
    setMode(m, 0, 64.453, 402.53, -0.69955, 0.0, 1.0, 1.0074, 0.65433);
    setMode(m, 1, 87.891, 728.0, -0.99557, 0.0, 1.0, 0.086689, 0.44269);
    setMode(m, 2, 120.12, 762.11, -2.5719, 0.0, 1.0, 1.0808, 0.54271);
    setMode(m, 3, 149.41, 345.91, 1.7524, 0.0, 1.0, 1.1092, 0.0077148);
    setMode(m, 4, 184.57, 349.38, 2.4589, 0.0, 1.0, 0.21235, 0.71831);
    setMode(m, 5, 225.59, 331.6, 0.29791, 0.0, 1.0, 0.5489, 2.3075);
    setMode(m, 6, 251.95, 322.91, 0.79958, 0.0, 1.0, 0.77789, 2.3075);
    setMode(m, 7, 301.76, 314.28, -1.0394, 0.0, 1.0, 0.24638, 0.83624);
    setMode(m, 8, 325.19, 248.16, 2.2521, 0.0, 1.0, 0.2474, 2.3938);
    setMode(m, 9, 386.72, 116.66, 1.4557, 0.0, 1.0, 0.01904, 0.7366);
    setMode(m, 10, 468.75, 141.42, 2.8635, 0.0, 1.0, 1.1372, 1.5992);
    setMode(m, 11, 483.4, 131.87, -1.0867, 0.0, 1.0, 0.56157, 0.96014);
    setMode(m, 12, 562.5, 47.233, -0.25023, 0.0, 1.0, 1.0142, 2.3152);
    setMode(m, 13, 588.87, 72.871, 1.3473, 0.0, 1.0, 0.20716, 1.7467);
    setBand(m, 0, 1, 400.0, 3.4302, 22.461, 445.64);
    setBand(m, 1, 1, 519.62, 3.4302, 19.217, 170.63);
    setBand(m, 2, 1, 675.01, 3.4302, 6.8105, 129.81);
    setBand(m, 3, 1, 876.87, 3.4302, 0.4, 93.306);
    setBand(m, 4, 1, 1139.1, 3.4302, 11.494, 79.029);
    setBand(m, 5, 1, 1479.7, 3.4302, 13.718, 56.714);
    setBand(m, 6, 1, 1922.2, 3.4302, 12.794, 25.737);
    setBand(m, 7, 1, 2497.1, 3.4302, 10.745, 16.148);
    setBand(m, 8, 2, 3243.8, 3.4302, 24.117, 4215.8);
    setBand(m, 9, 2, 4213.9, 3.4302, 3.0874, 4.4462);
    setBand(m, 10, 2, 5474.0, 3.4302, 2.0521, 3.1049);
    setBand(m, 11, 2, 7111.0, 3.4302, 24.533, 1554.2);
    setBand(m, 12, 2, 9237.5, 3.4302, 23.321, 6276.6);
    setBand(m, 13, 2, 12000.0, 3.4302, 15.244, 38.317);
}

void fittedStroke7(Kit& k) {
    Recipe& r = k.recipe[7];
    setRecipe(r, 3, 3, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 16.0, -7.5796, -3.0, 0.57671, 2.8768, 83.35, 105.09, 13.48);
        setThump(l, 2.3726, 3.524);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 2.6218, 21.603);
        setBloom(l, 2, 0.0, 77.409);
        l.mode = {4.4571,  -29.303, -21.452, -14.918, -17.029, -16.337, -30.309,
                  -43.514, -27.496, -37.546, -33.699, -57.595, 1.1748,  -17.5};
        l.fast = {-46.786, -78.184, -110.65, -114.54, -2.4265, -1.2308, -0.80388,
                  -112.32, -53.81,  -14.06,  -13.224, -106.13, -115.09, -113.1,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-60.768, -86.192, -34.636, -24.237, -8.6614, -30.688, -112.77,
                  -115.44, -79.793, -25.028, -110.3,  -110.7,  -102.9,  -94.398,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 55.0, -7.6726, -3.0, 0.69841, 5.0346, 80.84, 56.934, 10.609);
        setThump(l, -2.6732, 2.0657);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 49.576);
        l.mode = {-0.98787, -59.679, -26.755, -19.699, -20.17,  -18.749, -26.407,
                  -37.719,  -37.1,   -35.279, -29.069, -63.791, -13.529, -22.008};
        l.fast = {-32.816, -16.515, -99.699, -105.65, -18.568, 1.917,   -50.217,
                  -8.5935, -14.162, -4.6504, -4.2542, -27.804, -28.229, -28.646,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-59.376, -28.52,  -12.334, -109.88, -29.84,  -9.7746, -69.147,
                  -103.15, -48.606, -15.31,  -14.113, -43.656, -43.957, 9.4834,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 104.0, -6.0522, -3.0, 1.4933, 6.9346, 40.091, 66.564, 3.004);
        setThump(l, -36.6, 4.605);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 124.14);
        l.mode = {-4.1583, -57.017, -33.512, -20.625, -17.776, -25.514, -35.64,
                  -49.741, -33.544, -27.566, -22.116, -66.295, -37.985, -37.788};
        l.fast = {11.171, -105.58, 11.979,  -103.69, -105.6,  -3.5221, -114.76,
                  -102.7, -13.659, -4.5423, -84.135, -14.612, -20.472, -25.755,
                  -120.0, -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0, -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-114.26, -105.19, -2.3872, -109.99, -107.53, -21.72, -11.001,
                  -96.606, -67.088, -18.868, 14.5,    -43.759, -42.76, -43.646,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0, -120.0};
    }
}

void fittedPiece5(Kit& k) {
    Model& m = k.model[5];
    setPiece(m, 14, 14, 247.5, -25.157, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 2538.2, 23.159);
    setPart(m, 0, 1.951, -0.058063, 0.82366, 28.333);
    setPart(m, 1, -2.8624, -2.543, 0.38579, 50.0);
    setPart(m, 2, 1.5209, -2.5389, 0.79808, 143.33);
    setMode(m, 0, 134.77, 325.65, 0.26697, 0.0, 1.0, 0.016548, 0.15975);
    setMode(m, 1, 219.73, 870.78, 0.28704, 0.0, 1.0, 0.92642, 0.58553);
    setMode(m, 2, 272.46, 124.62, 0.45945, 0.0, 1.0, 0.31793, 0.7461);
    setMode(m, 3, 307.62, 512.19, 1.6965, 0.0, 1.0, 0.35221, 0.88497);
    setMode(m, 4, 328.12, 283.28, -2.7669, 0.0, 1.0, 0.51711, 2.2325);
    setMode(m, 5, 348.63, 266.4, -1.9623, 0.0, 1.0, 0.88958, 0.93292);
    setMode(m, 6, 386.72, 228.49, 2.3135, 0.0, 1.0, 0.23542, 2.2955);
    setMode(m, 7, 430.66, 195.91, 2.9073, 0.0, 1.0, 0.65129, 0.80413);
    setMode(m, 8, 483.4, 201.82, -0.080785, 0.0, 1.0, 0.89089, 0.47328);
    setMode(m, 9, 521.48, 135.15, 2.6071, 0.0, 1.0, 0.75285, 1.3082);
    setMode(m, 10, 539.06, 122.1, -1.1141, 0.0, 1.0, 0.5231, 2.052);
    setMode(m, 11, 580.08, 194.75, 0.98355, 0.0, 1.0, 0.48825, 1.0411);
    setMode(m, 12, 717.77, 123.83, -0.55707, 0.0, 1.0, 0.73295, 2.2323);
    setMode(m, 13, 884.77, 63.008, -0.99336, 0.0, 1.0, 0.32749, 1.2465);
    setBand(m, 0, 1, 450.0, 3.5539, 18.309, 267.82);
    setBand(m, 1, 1, 579.3, 3.5539, 0.4, 102.71);
    setBand(m, 2, 1, 745.75, 3.5539, 18.477, 177.32);
    setBand(m, 3, 1, 960.02, 3.5539, 9.7707, 33.824);
    setBand(m, 4, 1, 1235.9, 3.5539, 31.415, 44.91);
    setBand(m, 5, 1, 1591.0, 3.5539, 15.196, 31.257);
    setBand(m, 6, 1, 2048.1, 3.5539, 3.923, 5.6051);
    setBand(m, 7, 1, 2636.6, 3.5539, 8.8053, 12.579);
    setBand(m, 8, 2, 3394.2, 3.5539, 3.5731, 5.6416);
    setBand(m, 9, 2, 4369.4, 3.5539, 2.1084, 3.02);
    setBand(m, 10, 2, 5624.9, 3.5539, 0.40156, 3.0092);
    setBand(m, 11, 2, 7241.1, 3.5539, 0.40104, 3.0016);
    setBand(m, 12, 2, 9321.6, 3.5539, 0.40627, 6.447);
    setBand(m, 13, 2, 12000.0, 3.5539, 0.40097, 3.0003);
}

void fittedStroke9(Kit& k) {
    Recipe& r = k.recipe[9];
    setRecipe(r, 5, 3, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 16.0, -11.36, -3.0, 2.7994, 2.687, 68.33, 32.175, 1.8289);
        setThump(l, -21.39, 22.821);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 113.56);
        l.mode = {6.593,   -24.953, -18.517, -41.879, -22.369, -22.319, -22.084,
                  -13.189, -79.12,  -37.102, -96.702, -10.681, -19.471, 11.91};
        l.fast = {6.8291,  -110.4,  -93.902, -13.996, -100.94, 4.891,   -11.159,
                  -105.65, -8.6073, -111.1,  -104.97, -113.17, -105.49, -111.79,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-3.1309, 5.7623,  -21.99,  -8.0879, -107.11, -109.29, -102.05,
                  -110.64, -106.06, -114.57, -111.87, -114.57, -109.56, -111.97,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 55.0, -8.1442, -3.0, 1.5827, 0.7045, 73.37, 74.792, 3.2118);
        setThump(l, -27.432, 2.4719);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.32167, 45.487);
        setBloom(l, 2, 0.0, 24.473);
        l.mode = {2.1025,  -29.33, -21.016, -46.304, -36.767, -29.796, -35.137,
                  -14.843, -59.8,  -28.547, -52.014, -21.005, -10.936, -5.488};
        l.fast = {8.8924,  -109.07, -0.49173, -0.29687, -37.06, 7.2637,  -0.76467,
                  -17.548, -2.3803, -62.238,  -107.39,  -110.3, -109.51, -107.79,
                  -120.0,  -120.0,  -120.0,   -120.0,   -120.0, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,   -120.0,   -120.0, -120.0,  -120.0};
        l.slow = {-8.1702, -3.8376, -11.28,  -103.14, -13.033, -23.899, -100.91,
                  -106.31, -111.36, -108.02, -111.74, -109.7,  -114.76, -104.18,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 104.0, -10.033, -3.0, 1.0569, 1.6345, 32.622, 13.609, 4.134);
        setThump(l, -28.449, 4.6058);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 1.1974, 50.098);
        setBloom(l, 2, 0.0, 25.787);
        l.mode = {4.1482, -35.046, -20.702, -52.028, -49.547, -33.186, -32.232,
                  -11.48, -44.356, -35.644, -35.831, -28.793, -21.477, -19.396};
        l.fast = {16.967,  -103.23, -108.73, 13.958, -99.401, 1.3304,  12.383,
                  -2.1366, -4.0806, 0.94941, 2.8791, -56.355, -10.732, -109.02,
                  -120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0,  -120.0};
        l.slow = {-10.789, -1.5531, -5.1355, -98.403, -4.3048, -5.9795, -106.07,
                  -110.05, -112.58, -107.83, -105.73, -59.187, -22.126, -91.998,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece7(Kit& k) {
    Model& m = k.model[7];
    setPiece(m, 0, 28, 0.0, -4.6334, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 28.333);
    setPart(m, 1, 0.0, 0.0, 0.0, 50.0);
    setPart(m, 2, 0.0, 0.0, 0.0, 143.33);
    setBand(m, 0, 0, 152.97, 4.0, 11.904, 779.54);
    setBand(m, 1, 0, 182.63, 4.0, 11.706, 1884.8);
    setBand(m, 2, 0, 218.04, 4.0, 14.0, 412.65);
    setBand(m, 3, 0, 260.31, 4.0, 15.688, 1421.1);
    setBand(m, 4, 0, 310.78, 4.0, 20.312, 1041.3);
    setBand(m, 5, 0, 371.03, 4.0, 23.803, 2029.7);
    setBand(m, 6, 0, 442.97, 4.0, 12.0, 2265.8);
    setBand(m, 7, 0, 528.85, 4.0, 14.0, 1185.4);
    setBand(m, 8, 0, 631.39, 4.0, 15.841, 1505.7);
    setBand(m, 9, 1, 753.8, 4.0, 19.235, 1017.2);
    setBand(m, 10, 1, 899.95, 4.0, 15.843, 1541.6);
    setBand(m, 11, 1, 1074.4, 4.0, 14.0, 1427.2);
    setBand(m, 12, 1, 1282.7, 4.0, 12.0, 1266.3);
    setBand(m, 13, 1, 1531.4, 4.0, 14.757, 2789.6);
    setBand(m, 14, 1, 1828.4, 4.0, 12.0, 1604.4);
    setBand(m, 15, 1, 2182.8, 4.0, 33.153, 1405.0);
    setBand(m, 16, 1, 2606.0, 4.0, 20.361, 1652.0);
    setBand(m, 17, 1, 3111.3, 4.0, 14.0, 1120.4);
    setBand(m, 18, 1, 3714.5, 4.0, 13.315, 964.78);
    setBand(m, 19, 1, 4434.7, 4.0, 14.0, 969.43);
    setBand(m, 20, 2, 5294.5, 4.0, 12.0, 970.72);
    setBand(m, 21, 2, 6321.0, 4.0, 45.0, 842.52);
    setBand(m, 22, 2, 7546.5, 4.0, 18.756, 686.67);
    setBand(m, 23, 2, 9009.6, 4.0, 14.0, 709.91);
    setBand(m, 24, 2, 10756.0, 4.0, 14.0, 608.27);
    setBand(m, 25, 2, 12842.0, 4.0, 43.718, 569.26);
    setBand(m, 26, 2, 15332.0, 4.0, 14.002, 270.37);
    setBand(m, 27, 2, 18304.0, 4.0, 9.99, 203.62);
    setSheet(m, 1400, 0.26, 108);
    setDraw(m, 0, 1200, 3.8);
    setDraw(m, 1, 1400, 3.8);
    k.hatFast = {
        10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,
        10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,
        10.0,   10.0,   10.0,   10.0,   10.0,   9.99,   10.0,   10.0,   10.0,   10.0,   10.0,
        10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.264, 10.371, 10.627, 10.884,
        10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,
        9.99,   10.0,   10.0,   11.729, 11.946, 10.0,   10.0,   10.0,   10.954, 10.0,   10.0,
        10.627, 10.0,   10.264, 10.371, 10.627, 10.884, 10.0,   10.0,   10.0,   10.0,   10.0,
        10.0,   10.0,   10.0,   10.0,   10.0,   10.627, 9.99,   10.0,   10.954, 11.729, 11.946,
        10.0,   10.967, 10.0,   10.954, 10.0,   12.0,   10.627, 11.292, 10.264, 10.371, 10.627,
        10.884, 12.0,   12.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,   10.0,
        10.627, 9.99,   11.904, 10.954, 11.729, 12.0,   20.102, 10.967, 10.0,   10.954, 15.841,
        12.0,   10.627, 11.292, 10.264, 10.371, 10.954, 10.884, 20.361, 13.719, 10.0,   10.0,
        10.0,   10.0,   10.954, 10.0,   10.466, 12.0,   10.627, 9.99,   11.904, 11.292, 11.729,
        12.0,   20.102, 12.0,   10.0,   10.954, 15.841, 19.235, 15.843, 11.292, 10.264, 10.371,
        10.954, 11.292, 20.361, 13.719, 13.315, 10.954, 10.0,   10.0,   10.954, 10.0,   10.466,
        12.0,   10.627, 9.99,   11.904, 11.292, 11.729, 14.387, 20.102, 12.0,   12.0,   12.0,
        15.841, 19.235, 15.843, 12.0,   10.264, 10.954, 10.954, 11.292, 20.361, 13.719, 13.315,
        10.954, 12.0,   15.154, 18.756, 10.0,   10.466, 12.0,   10.627, 9.99,   11.904, 11.292,
        11.729, 14.387, 20.312, 12.0,   12.0,   12.0,   15.841, 19.235, 15.843, 12.0,   10.264,
        10.954, 10.954, 11.292, 20.361, 13.719, 13.315, 12.0,   12.0,   15.154, 18.756, 10.0,
        10.466, 43.718, 10.627, 9.99,   11.904, 11.706, 14.0,   15.688, 20.312, 23.803, 12.0,
        14.0,   15.841, 19.235, 15.843, 14.0,   12.0,   14.757, 12.0,   33.153, 20.361, 14.0,
        13.315, 14.0,   12.0,   45.0,   18.756, 14.0,   14.0,   43.718, 14.002, 9.99};
    k.hatSlow = {
        67.413, 111.17, 43.927, 99.176, 27.869, 95.756, 48.025, 55.28,  92.471, 33.483, 29.208,
        39.885, 44.016, 35.403, 31.959, 31.935, 40.435, 36.588, 52.187, 50.682, 35.953, 58.83,
        44.356, 42.936, 35.014, 29.079, 27.666, 33.452, 67.413, 111.17, 192.8,  99.176, 115.78,
        147.72, 56.81,  79.528, 92.471, 71.69,  63.749, 74.851, 53.958, 72.254, 77.535, 71.749,
        63.444, 85.795, 74.489, 95.728, 91.918, 86.769, 99.255, 88.682, 66.099, 68.926, 65.04,
        65.622, 82.274, 111.17, 192.8,  108.38, 157.57, 147.72, 90.041, 92.877, 92.471, 90.49,
        70.339, 93.135, 75.454, 135.75, 104.56, 294.18, 137.08, 152.4,  143.51, 152.11, 115.44,
        119.41, 99.4,   111.94, 98.495, 86.812, 93.56,  86.797, 214.25, 389.97, 341.15, 246.2,
        250.89, 173.11, 132.67, 162.7,  148.45, 155.82, 174.74, 121.8,  143.45, 156.63, 144.48,
        294.18, 172.19, 206.07, 175.11, 152.11, 172.98, 194.22, 158.38, 174.67, 175.89, 172.38,
        156.5,  138.77, 445.68, 389.97, 341.15, 246.2,  313.72, 276.1,  215.43, 245.42, 232.89,
        233.5,  283.95, 249.15, 283.87, 307.68, 279.34, 294.18, 266.26, 255.02, 269.06, 272.36,
        290.53, 279.46, 243.17, 309.3,  279.1,  287.23, 270.37, 203.62, 482.32, 389.97, 388.79,
        381.03, 776.92, 425.06, 329.05, 281.1,  361.91, 389.39, 381.49, 325.9,  362.39, 343.06,
        293.67, 294.18, 360.02, 350.83, 312.29, 325.02, 389.45, 330.21, 334.1,  309.3,  292.13,
        288.5,  270.37, 203.62, 779.54, 841.91, 412.65, 668.68, 776.92, 929.67, 593.47, 508.01,
        711.62, 1017.2, 742.79, 781.97, 481.13, 814.75, 1065.9, 740.59, 1223.8, 826.16, 887.79,
        825.02, 837.86, 842.52, 686.67, 709.91, 608.27, 569.26, 270.37, 203.62, 779.54, 869.63,
        412.65, 732.28, 1041.3, 1060.7, 1188.5, 1067.7, 1495.1, 1017.2, 1179.1, 1072.4, 926.09,
        1068.4, 1604.4, 914.48, 1652.0, 1120.4, 964.78, 969.43, 970.72, 842.52, 686.67, 709.91,
        608.27, 569.26, 270.37, 203.62, 779.54, 1884.8, 412.65, 1421.1, 1041.3, 2029.7, 2265.8,
        1185.4, 1505.7, 1017.2, 1541.6, 1427.2, 1266.3, 2789.6, 1604.4, 1405.0, 1652.0, 1120.4,
        964.78, 969.43, 970.72, 842.52, 686.67, 709.91, 608.27, 569.26, 270.37, 203.62};
    k.hatTurb = {
        20.579, 37.48,  14.105, 39.604, 11.559, 73.353, 18.921, 16.584, 47.914, 10.045, 25.602,
        35.098, 38.132, 29.748, 27.036, 27.243, 23.943, 27.95,  23.678, 32.789, 11.506, 36.139,
        33.301, 33.438, 26.694, 23.058, 21.766, 29.438, 23.859, 58.96,  81.596, 39.604, 48.827,
        90.973, 26.376, 65.088, 47.914, 62.883, 55.964, 60.493, 45.255, 49.469, 44.053, 63.139,
        23.943, 27.95,  25.424, 32.789, 57.717, 36.139, 49.275, 48.945, 58.167, 60.655, 57.235,
        57.747, 67.156, 61.591, 147.07, 83.665, 127.62, 90.973, 72.72,  75.224, 64.336, 70.896,
        55.964, 78.992, 51.433, 49.469, 44.053, 103.57, 41.123, 45.719, 43.054, 45.633, 57.717,
        36.139, 49.275, 48.945, 81.1,   76.394, 82.332, 76.381, 140.49, 293.77, 251.92, 174.16,
        167.38, 115.42, 90.411, 116.26, 64.336, 75.019, 145.45, 101.38, 51.433, 49.469, 49.868,
        103.57, 51.656, 64.756, 74.892, 45.633, 90.834, 66.129, 52.413, 62.857, 134.14, 141.56,
        131.13, 122.12, 324.6,  293.77, 251.92, 198.49, 269.16, 237.49, 179.51, 183.24, 203.81,
        187.28, 243.12, 209.38, 225.15, 172.3,  245.82, 231.56, 234.31, 224.42, 203.49, 239.67,
        231.8,  245.93, 213.99, 272.19, 242.38, 252.09, 209.39, 162.68, 328.2,  293.77, 251.92,
        213.38, 435.07, 374.06, 289.56, 183.24, 203.81, 342.66, 335.71, 271.53, 225.15, 192.11,
        258.43, 250.53, 303.02, 305.47, 203.49, 286.02, 231.8,  290.59, 294.01, 272.19, 252.4,
        252.09, 209.39, 162.68, 328.2,  293.77, 251.92, 374.46, 435.07, 520.62, 332.34, 284.48,
        398.51, 459.78, 553.36, 487.14, 238.99, 362.0,  319.76, 324.62, 493.26, 305.47, 388.04,
        535.78, 336.5,  397.28, 428.85, 358.76, 440.73, 419.24, 209.39, 162.68, 328.2,  362.92,
        251.92, 410.07, 546.49, 594.0,  665.57, 591.92, 788.22, 459.78, 553.36, 487.14, 447.85,
        486.03, 750.58, 710.6,  678.8,  563.55, 438.7,  535.78, 457.63, 515.67, 428.85, 358.76,
        440.73, 419.24, 209.39, 162.68, 328.2,  835.94, 251.92, 745.85, 546.49, 1043.8, 1112.8,
        591.92, 788.22, 459.78, 676.0,  650.92, 696.47, 1497.2, 750.58, 712.01, 678.8,  563.55,
        438.7,  535.78, 457.63, 515.67, 428.85, 358.76, 440.73, 419.24, 209.39, 162.68};
    k.hatModeMs = {56.606, 134.83, 135.63, 230.74, 230.74, 319.8, 987.34, 1062.4, 1244.6};
}

void fittedStroke11(Kit& k) {
    Recipe& r = k.recipe[11];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 33.0, 1.5439, -15.0, 0.17571, 0.0, 40.0, 0.0, 13.777);
        setBloom(l, 0, 0.0, 5.0);
        setBloom(l, 1, 5.0, 0.0);
        setBloom(l, 2, 0.0, 3.0);
        setStrike(l, 0, 0);
        setGrain(l, 0.0, 6.5946, 0.83475, 0.73306, 0.90132);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-120.0,  -120.0,  -44.084, -120.0,  -120.0,  -120.0,  -41.95,
                  -120.0,  -39.997, -38.138, -35.291, -48.128, -41.344, -40.436,
                  -45.971, -31.249, -30.001, -39.839, -46.726, -35.748, -41.575,
                  -30.893, -33.815, -34.814, -49.76,  -26.565, -21.684, -22.96};
        l.slow = {-52.17,  -64.719, -64.254, -68.977, -66.49,  -60.851, -57.511,
                  -67.615, -45.741, -71.779, -63.368, -68.423, -54.496, -61.721,
                  -52.359, -52.655, -53.933, -54.592, -55.535, -54.992, -56.31,
                  -48.87,  -36.407, -32.49,  -34.355, -37.379, -41.618, -31.847};
        l.turb = {-46.556, -65.591, -65.229, -44.58,  -50.498, -59.358, -52.185,
                  -42.652, -46.407, -45.179, -40.395, -50.182, -47.84,  -42.904,
                  -46.101, -48.532, -42.246, -44.321, -41.777, -42.586, -37.054,
                  -46.495, -31.723, -28.06,  -26.329, -31.861, -34.774, -28.13};
        l.bloomMs = {3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {19.0, 1.5, 19.0, 1.5,  1.5, 1.5,  1.5, 9.0,  2.5, 1.5,  4.0,  28.0, 28.0, 2.5,
                    28.0, 1.5, 6.0,  28.0, 1.5, 28.0, 6.0, 28.0, 6.0, 28.0, 28.0, 28.0, 19.0, 2.5};
        l.slowMs = {15.352, 187.34, 177.33, 145.25, 80.804, 98.06,  54.465, 81.412, 41.708, 103.85,
                    71.426, 109.57, 25.85,  81.672, 47.771, 43.73,  46.484, 71.429, 101.68, 85.097,
                    114.53, 78.318, 34.273, 44.315, 38.955, 16.798, 42.977, 26.05};
        l.turbMs = {12.0,   97.934, 99.305, 24.401, 21.332, 83.965, 42.673, 42.908, 13.298, 29.946,
                    23.62,  35.788, 20.075, 32.502, 34.928, 38.482, 38.321, 29.965, 32.103, 34.11,
                    35.274, 68.92,  29.174, 12.0,   20.419, 12.355, 35.717, 22.924};
        l.ild = {-2.8673, -2.8673, -2.8673, -2.8673, -2.8673, -2.8673, -2.8673,
                 -2.8673, -2.8673, 0.30637, -2.8673, -1.9747, 1.5756,  -1.8444,
                 -1.3199, -1.2299, -2.8673, -2.8673, -2.8673, -2.8673, -2.6992,
                 -2.8673, -2.8673, -2.8673, -2.8673, -2.3226, -2.8673, -1.9434};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, 0.85542, -15.0, 0.17571, 0.0, 40.0, 0.0, 69.312);
        setBloom(l, 0, 8.0, 8.0);
        setBloom(l, 1, 3.0, 8.0);
        setBloom(l, 2, 0.0, 12.0);
        setStrike(l, 1, 0);
        setGrain(l, 0.0, 2.2254, 0.9268, 0.82023, 0.88895);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-120.0,  -120.0,  -34.311, -30.774, -120.0,  -120.0,  -54.88,
                  -33.381, -36.058, -120.0,  -49.862, -44.372, -35.036, -33.753,
                  -31.392, -33.564, -28.985, -28.762, -34.664, -24.632, -31.666,
                  -29.928, -29.148, -25.814, -25.615, -19.538, -17.227, -21.249};
        l.slow = {-50.868, -52.773, -65.565, -59.584, -67.399, -60.574, -54.614,
                  -41.903, -66.325, -63.472, -45.195, -47.853, -40.701, -38.64,
                  -63.078, -42.185, -60.428, -67.999, -47.89,  -54.956, -48.206,
                  -42.364, -32.458, -29.277, -28.364, -26.363, -27.049, -24.754};
        l.turb = {-45.793, -48.074, -40.455, -56.305, -40.234, -40.535, -39.466,
                  -43.361, -49.549, -37.933, -38.17,  -41.866, -36.677, -36.623,
                  -59.841, -32.53,  -31.207, -62.792, -45.955, -30.393, -30.212,
                  -23.669, -25.736, -24.61,  -22.782, -20.556, -16.187, -21.979};
        l.bloomMs = {3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {1.5,  1.5,  1.5,  28.0, 9.0,  1.5,  1.5,  1.5,  19.0, 1.5,
                    28.0, 9.0,  6.0,  1.5,  28.0, 1.5,  1.5,  28.0, 13.0, 2.5,
                    28.0, 28.0, 28.0, 28.0, 28.0, 28.0, 28.0, 19.0};
        l.slowMs = {109.71, 139.7,  174.94, 223.17, 111.3,  172.25, 76.84,  49.752, 329.31, 107.14,
                    36.511, 39.885, 39.615, 35.403, 102.27, 35.767, 104.3,  142.19, 106.55, 166.08,
                    92.929, 95.063, 44.356, 41.508, 39.28,  33.465, 27.666, 26.761};
        l.turbMs = {32.912, 31.432, 42.132, 89.606, 34.622, 39.586, 22.705, 14.925, 98.792, 32.143,
                    32.003, 35.098, 34.318, 29.748, 86.514, 30.512, 31.077, 117.95, 48.342, 36.804,
                    29.74,  28.935, 33.301, 32.325, 29.947, 26.536, 21.766, 23.55};
        l.ild = {-2.8454, -2.8673, -2.2394, -2.0343,  -1.7942, -1.0389,  -0.94488,
                 -2.8673, -2.8673, -2.8673, -2.8673,  -2.3178, -0.20843, 1.2621,
                 -2.8673, -2.8673, -2.7842, -0.79664, -2.8673, -1.238,   -2.1899,
                 -1.4568, -1.7632, -2.5936, -2.8673,  -2.8673, -2.8673,  -2.8673};
    }
}

void fittedStroke12(Kit& k) {
    Recipe& r = k.recipe[12];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, 0.74168, -13.0, 0.17571, 0.0, 40.0, 0.0, 76.996);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 3.0, 8.0);
        setBloom(l, 2, 0.0, 3.0);
        setStrike(l, 2, 1);
        setGrain(l, 0.14367, 1.9655, 0.93797, 0.8796, 0.93103);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-33.797, -33.338, -25.784, -31.695, -120.0,  -42.721, -120.0,
                  -41.341, -40.563, -29.417, -25.692, -33.708, -31.825, -32.664,
                  -120.0,  -31.821, -39.523, -31.02,  -34.047, -28.241, -40.117,
                  -38.545, -120.0,  -120.0,  -120.0,  -120.0,  -18.264, -16.505};
        l.slow = {-56.171, -49.52,  -59.855, -46.586, -37.91,  -50.632, -53.435,
                  -47.894, -43.963, -47.097, -41.468, -42.972, -44.753, -39.002,
                  -37.865, -37.616, -34.988, -57.541, -50.981, -52.711, -33.214,
                  -30.4,   -27.602, -29.619, -27.352, -22.71,  -24.054, -30.648};
        l.turb = {-53.5,   -46.965, -39.081, -37.459, -37.527, -54.412, -42.597,
                  -44.385, -43.89,  -50.648, -41.11,  -45.669, -45.227, -50.547,
                  -51.713, -50.59,  -42.775, -35.342, -29.886, -31.441, -26.845,
                  -27.482, -40.403, -25.912, -22.931, -18.149, -19.231, -25.112};
        l.bloomMs = {3.0, 3.0, 3.0, 3.0, 3.0,   3.0, 3.0,   3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     3.0, 3.0, 3.0, 3.0, 19.53, 3.0, 19.53, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {13.0, 13.0, 1.5,  9.0, 28.0, 13.0, 1.5,  19.0, 28.0, 6.0, 6.0, 1.5, 6.0,  4.0,
                    19.0, 4.0,  13.0, 9.0, 28.0, 1.5,  28.0, 4.0,  1.5,  1.5, 1.5, 1.5, 13.0, 4.0};
        l.slowMs = {149.69, 86.647, 125.45, 62.085, 25.459, 96.16,  72.743, 70.709, 53.546, 67.72,
                    74.311, 58.866, 109.67, 65.343, 68.587, 61.145, 74.509, 211.03, 232.19, 242.9,
                    94.315, 93.716, 105.4,  100.46, 66.887, 60.898, 54.461, 55.903};
        l.turbMs = {67.608, 21.643, 55.224, 26.46,  12.0,   74.963, 57.196, 55.285, 46.172, 28.828,
                    65.393, 47.963, 61.416, 28.506, 20.999, 24.774, 22.353, 80.723, 38.525, 72.871,
                    23.337, 31.73,  37.654, 74.429, 56.984, 29.474, 47.926, 49.194};
        l.ild = {-2.4777, -2.725,   -2.5772, -2.5709,  -2.354,  -1.637,  -2.8673,
                 -2.8673, -2.8673,  -1.0322, -2.8673,  1.4552,  -1.0262, -2.2326,
                 -2.8673, -0.61515, -1.3715, -0.82296, -1.7332, -2.8673, -2.1542,
                 -2.8673, -2.176,   -1.5304, -2.8673,  -2.2917, -2.2977, -2.722};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, 1.0909, -13.0, 0.17571, 0.0, 40.0, 0.0, 51.552);
        setBloom(l, 0, 0.0, 40.0);
        setBloom(l, 1, 0.0, 3.0);
        setBloom(l, 2, 0.0, 3.0);
        setStrike(l, 3, 1);
        setGrain(l, 0.053197, 3.7784, 0.88106, 0.78909, 0.87651);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-120.0,  -120.0,  -59.804, -120.0,  -120.0,  -49.781, -44.171,
                  -47.472, -120.0,  -120.0,  -42.648, -35.557, -35.232, -34.155,
                  -28.698, -31.937, -120.0,  -120.0,  -35.206, -41.213, -62.653,
                  -51.015, -120.0,  -120.0,  -30.784, -33.815, -32.691, -30.716};
        l.slow = {-46.211, -42.941, -43.283, -35.525, -42.049, -53.638, -44.197,
                  -43.739, -44.601, -44.255, -46.575, -51.931, -39.625, -46.983,
                  -39.413, -38.302, -36.009, -30.147, -31.488, -29.752, -32.222,
                  -49.768, -31.692, -28.851, -26.012, -27.333, -22.942, -30.9};
        l.turb = {-55.006, -52.76,  -53.106, -45.083, -51.822, -43.241, -33.002,
                  -42.042, -39.253, -47.958, -43.91,  -42.095, -36.536, -33.843,
                  -31.58,  -36.223, -34.226, -45.558, -32.462, -31.203, -28.506,
                  -26.791, -26.872, -24.873, -21.956, -21.726, -17.585, -21.542};
        l.bloomMs = {3.0,   3.0, 3.0,   3.0, 3.0,   19.53, 19.53, 3.0, 19.53, 19.53,
                     19.53, 3.0, 19.53, 3.0, 3.0,   3.0,   3.0,   3.0, 19.53, 3.0,
                     3.0,   3.0, 3.0,   3.0, 19.53, 3.0,   3.0,   3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.0, 0.9, 0.9, 0.9, 0.0, 0.9, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0};
        l.fastMs = {1.5, 1.5, 19.0, 1.5,  1.5,  28.0, 28.0, 28.0, 9.0, 1.5, 6.0, 1.5, 13.0, 4.0,
                    4.0, 9.0, 1.5,  19.0, 13.0, 1.5,  19.0, 9.0,  1.5, 1.5, 1.5, 4.0, 1.5,  1.5};
        l.slowMs = {87.86,  64.816, 77.013, 46.0,   57.403, 108.17, 56.81,  71.548, 53.584, 64.397,
                    82.592, 93.563, 61.216, 65.192, 69.781, 64.574, 80.739, 67.997, 72.031, 79.924,
                    84.379, 186.03, 92.808, 93.86,  61.922, 71.768, 59.495, 59.06};
        l.turbMs = {31.641, 25.747, 31.508, 18.269, 24.209, 19.848, 12.0,   58.557, 18.153, 22.594,
                    72.681, 75.617, 51.343, 57.077, 55.683, 56.825, 12.0,   20.399, 24.585, 23.977,
                    72.988, 63.098, 69.906, 71.093, 54.491, 63.156, 52.355, 51.973};
        l.ild = {-2.7941, -2.5826, -2.0349, -1.8758, -1.7539, 1.4455,   -2.8673,
                 -2.8673, -2.8673, 1.4037,  -2.8673, 1.9881,  -0.20284, -2.7128,
                 -2.8673, -1.8868, -2.1065, -2.0877, -1.4436, -0.92107, -2.8673,
                 -2.8312, -2.8673, -2.5096, -2.4852, -2.6899, -2.4521,  -2.8673};
    }
}

void fittedStroke13(Kit& k) {
    Recipe& r = k.recipe[13];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, 1.0129, -13.0, 0.17571, 0.0, 40.0, 0.0, 102.86);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 5.0);
        setBloom(l, 2, 0.0, 3.0);
        setStrike(l, 4, 1);
        setGrain(l, 0.38762, 4.235, 0.89553, 0.78953, 0.87811);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-32.354, -30.623, -28.819, -29.234, -45.627, -41.856, -120.0,
                  -31.603, -35.196, -33.544, -120.0,  -42.914, -33.636, -33.515,
                  -120.0,  -51.958, -120.0,  -120.0,  -120.0,  -65.434, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -22.244, -16.33,  -27.113};
        l.slow = {-54.417, -46.282, -58.972, -53.081, -53.123, -48.585, -49.983,
                  -49.238, -47.653, -47.817, -39.67,  -44.76,  -42.474, -54.447,
                  -41.236, -43.559, -51.431, -45.35,  -49.567, -46.277, -34.119,
                  -32.424, -31.642, -27.926, -28.788, -28.399, -29.499, -32.466};
        l.turb = {-52.436, -53.424, -50.125, -50.728, -50.481, -55.361, -45.782,
                  -49.139, -47.946, -59.657, -31.957, -56.763, -42.773, -40.792,
                  -47.089, -48.084, -37.792, -33.657, -35.459, -31.772, -43.928,
                  -34.542, -29.415, -35.161, -27.714, -25.004, -23.169, -29.007};
        l.bloomMs = {3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {9.0, 4.0, 4.0, 6.0, 2.5, 19.0, 1.5, 2.5, 19.0, 6.0, 1.5, 1.5,  28.0, 1.5,
                    1.5, 4.0, 1.5, 6.0, 1.5, 1.5,  1.5, 1.5, 1.5,  1.5, 1.5, 13.0, 9.0,  19.0};
        l.slowMs = {80.149, 53.721, 129.52, 73.662, 75.038, 94.782, 76.286, 91.862, 64.357, 66.348,
                    57.413, 76.713, 80.844, 215.59, 91.107, 95.971, 303.24, 166.25, 218.99, 233.31,
                    114.47, 105.79, 101.04, 98.53,  86.306, 73.72,  67.377, 61.935};
        l.turbMs = {38.015, 25.552, 55.624, 56.712, 58.835, 75.481, 67.132, 80.839, 56.634, 37.155,
                    24.114, 42.959, 71.143, 65.596, 27.332, 21.593, 90.971, 66.067, 65.698, 69.993,
                    47.432, 23.804, 33.474, 30.39,  75.949, 64.873, 59.292, 54.503};
        l.ild = {-2.8673, -2.6868, -2.0843,  -0.93004, -0.2082, 1.935,   -0.5521,
                 -2.8673, -2.8673, -0.80088, -2.4913,  2.0027,  -2.8673, -1.1638,
                 -2.1759, 1.1966,  -1.9939,  -2.8673,  -2.477,  -2.8247, -2.4934,
                 -2.8673, -1.5555, -0.91196, -2.8673,  -2.8259, -2.5934, -2.4577};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, 1.0902, -13.0, 0.11081, 0.0, 40.0, 0.0, 50.401);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 5.0);
        setBloom(l, 2, 0.0, 3.0);
        setStrike(l, 5, 1);
        setGrain(l, 0.46495, 5.4697, 0.83876, 0.83678, 0.86707);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-60.945, -42.453, -64.004, -34.599, -57.011, -120.0,  -61.402,
                  -36.74,  -120.0,  -43.371, -38.082, -120.0,  -120.0,  -120.0,
                  -71.946, -120.0,  -120.0,  -37.041, -50.362, -120.0,  -39.435,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -18.704, -29.341};
        l.slow = {-47.435, -49.26,  -47.905, -54.964, -49.595, -38.945, -39.068,
                  -41.101, -39.464, -46.912, -37.703, -44.032, -34.007, -37.347,
                  -34.14,  -52.629, -31.582, -45.178, -31.108, -40.32,  -26.354,
                  -24.434, -27.436, -23.162, -25.705, -25.288, -23.517, -26.053};
        l.turb = {-44.455, -46.22,  -44.733, -51.849, -46.98,  -46.169, -37.194,
                  -36.685, -39.105, -47.202, -35.247, -40.83,  -33.189, -37.682,
                  -38.591, -37.225, -38.591, -30.036, -34.576, -24.634, -33.113,
                  -30.942, -35.102, -30.73,  -22.472, -18.216, -17.532, -21.914};
        l.bloomMs = {3.0,  42.0, 3.0,   19.53, 3.0, 19.53, 19.53, 19.53, 3.0, 3.0,
                     42.0, 3.0,  19.53, 3.0,   3.0, 3.0,   3.0,   3.0,   3.0, 3.0,
                     3.0,  3.0,  3.0,   3.0,   3.0, 3.0,   3.0,   3.0};
        l.beta = {0.0, 0.9, 0.0, 0.9, 0.0, 0.9, 0.9, 0.9, 0.0, 0.0, 0.9, 0.0, 0.9, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {1.5, 4.0, 1.5, 28.0, 1.5, 6.0, 1.5, 6.0, 1.5, 19.0, 19.0, 1.5, 19.0, 1.5,
                    4.0, 1.5, 1.5, 9.0,  6.0, 1.5, 2.5, 1.5, 1.5, 1.5,  1.5,  1.5, 2.5,  1.5};
        l.slowMs = {102.84, 133.37, 130.47, 173.41, 126.05, 90.538, 90.041, 104.02, 78.76,  101.35,
                    70.339, 104.31, 73.905, 95.436, 104.83, 242.41, 123.37, 298.47, 166.31, 312.09,
                    116.74, 119.41, 159.43, 139.7,  111.35, 87.395, 75.088, 69.437};
        l.turbMs = {83.945, 110.86, 102.95, 133.86, 102.1,  74.854, 54.54,  63.189, 64.378, 79.403,
                    55.829, 88.47,  60.208, 28.631, 31.45,  80.02,  37.01,  89.542, 49.894, 93.626,
                    42.372, 35.824, 52.088, 44.509, 91.683, 76.908, 66.077, 61.105};
        l.ild = {-2.8542, -2.8067, -2.5209,  -1.6963, -1.1892, 0.17394, -2.1518,
                 -2.1945, -2.8673, -0.28371, -2.8673, 0.17707, -2.8673, -2.4655,
                 -2.8673, 2.1178,  -1.6861,  -2.8673, -2.7481, -2.8673, -2.8673,
                 -2.7954, -1.7155, -1.9164,  -2.8673, -2.8673, -2.8608, -2.8673};
    }
}

void fittedStroke14(Kit& k) {
    Recipe& r = k.recipe[14];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, 0.90532, -13.0, 0.17571, 0.0, 40.0, 0.0, 25.427);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 3.0);
        setBloom(l, 2, 0.0, 3.0);
        setStrike(l, 6, 1);
        setGrain(l, 0.32488, 4.6764, 0.86488, 0.79339, 0.87037);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-31.621, -32.398, -29.634, -32.326, -40.582, -120.0,  -120.0,
                  -120.0,  -33.734, -34.047, -31.992, -44.215, -28.806, -35.379,
                  -47.077, -40.853, -120.0,  -46.49,  -120.0,  -50.957, -35.4,
                  -45.345, -120.0,  -120.0,  -37.294, -20.98,  -17.555, -23.426};
        l.slow = {-58.806, -54.531, -57.32,  -52.991, -120.0,  -55.731, -48.467,
                  -46.081, -44.953, -51.531, -42.422, -45.552, -46.909, -40.083,
                  -38.65,  -40.788, -38.397, -36.702, -33.991, -33.808, -33.614,
                  -32.294, -30.963, -27.249, -31.544, -28.462, -31.542, -34.637};
        l.turb = {-55.771, -120.0,  -54.103, -43.366, -120.0,  -52.158, -45.496,
                  -47.048, -43.023, -50.533, -50.632, -44.964, -46.353, -51.557,
                  -33.372, -46.973, -49.558, -25.261, -43.374, -36.177, -30.495,
                  -34.139, -32.081, -28.461, -27.352, -24.728, -25.313, -30.974};
        l.bloomMs = {3.0,   3.0, 3.0, 3.0,   3.0, 3.0, 19.53, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     19.53, 3.0, 3.0, 19.53, 3.0, 3.0, 19.53, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.9, 0.0, 0.0, 0.9, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {6.0,  4.0, 4.0, 6.0,  28.0, 1.5, 1.5,  1.5, 13.0, 6.0, 13.0, 9.0, 9.0,  1.5,
                    28.0, 4.0, 1.5, 19.0, 1.5,  1.5, 28.0, 6.0, 1.5,  1.5, 28.0, 6.0, 13.0, 13.0};
        l.slowMs = {147.83, 15.0,   148.05, 71.457, 59.908, 145.99, 107.0,  133.66, 98.911, 104.59,
                    107.93, 106.25, 153.34, 101.64, 114.34, 120.95, 153.93, 132.76, 136.53, 143.52,
                    122.49, 142.65, 124.56, 119.27, 125.78, 103.92, 103.37, 106.56};
        l.turbMs = {108.32, 12.0,   108.89, 50.827, 44.078, 110.65, 82.564, 102.93, 76.163, 48.195,
                    60.438, 32.725, 85.869, 30.493, 25.727, 44.41,  46.179, 21.906, 44.005, 43.055,
                    24.882, 25.798, 41.544, 22.206, 94.935, 87.562, 89.132, 93.77};
        l.ild = {-2.1352, -2.8673, -2.7553, -2.4985, -1.9548, -1.007,  -1.2479,
                 -1.0179, -2.8673, -2.3798, -2.8673, 1.2225,  1.204,   -2.8673,
                 -2.8673, -1.1193, -2.6395, -2.8673, -2.8673, -2.7638, -1.0099,
                 -2.8673, -1.757,  -2.6064, -2.7246, -2.8673, -2.5515, -2.6377};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, 1.3856, -13.0, 0.17571, 0.0, 40.0, 0.0, 69.843);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 8.0);
        setBloom(l, 2, 0.0, 5.0);
        setStrike(l, 7, 1);
        setGrain(l, 0.49781, 5.2481, 0.80239, 0.76009, 0.84266);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-120.0,  -120.0,  -49.926, -62.439, -120.0,  -43.443, -50.051,
                  -120.0,  -50.805, -39.299, -120.0,  -45.108, -120.0,  -120.0,
                  -36.003, -120.0,  -31.119, -45.699, -120.0,  -30.294, -38.929,
                  -28.493, -120.0,  -120.0,  -120.0,  -120.0,  -25.402, -20.816};
        l.slow = {-54.804, -59.326, -58.834, -41.508, -61.886, -40.363, -45.061,
                  -38.067, -35.712, -46.011, -40.54,  -42.442, -39.869, -32.719,
                  -30.078, -33.795, -30.565, -30.442, -30.139, -25.876, -25.467,
                  -25.437, -25.729, -22.619, -27.398, -24.11,  -26.93,  -30.324};
        l.turb = {-48.375, -53.853, -49.526, -46.58,  -43.384, -40.451, -33.267,
                  -43.487, -35.705, -53.112, -40.443, -38.683, -24.389, -41.039,
                  -27.638, -37.927, -28.846, -35.719, -32.017, -21.506, -36.847,
                  -30.631, -32.507, -30.059, -24.073, -20.561, -18.602, -23.456};
        l.bloomMs = {3.0, 82.95, 3.0,   3.0, 3.0,   19.53, 42.0,  3.0, 3.0, 3.0,
                     3.0, 42.0,  19.53, 3.0, 19.53, 3.0,   19.53, 3.0, 3.0, 19.53,
                     3.0, 3.0,   3.0,   3.0, 3.0,   3.0,   3.0,   3.0};
        l.beta = {0.0, 0.9, 0.0, 0.0, 0.0, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.0,
                  0.9, 0.0, 0.9, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {1.5,  1.5, 6.0, 1.5, 1.5, 1.5,  13.0, 9.0, 1.5, 13.0, 1.5, 9.0, 1.5,  1.5,
                    13.0, 1.5, 4.0, 4.0, 1.5, 28.0, 2.5,  2.5, 1.5, 1.5,  1.5, 1.5, 19.0, 9.0};
        l.slowMs = {214.26, 232.19, 295.47, 133.97, 225.8,  138.49, 148.59, 146.43, 118.76, 140.24,
                    139.79, 121.8,  219.32, 136.68, 116.06, 141.77, 154.97, 178.96, 198.98, 159.7,
                    155.59, 178.98, 200.05, 196.46, 196.91, 138.58, 131.82, 124.89};
        l.turbMs = {140.49, 151.38, 192.06, 87.079, 150.65, 92.336, 101.26, 104.63, 46.292, 50.638,
                    116.36, 101.38, 65.796, 41.005, 30.043, 50.134, 34.868, 56.235, 85.102, 35.933,
                    81.702, 60.942, 66.204, 70.697, 150.17, 113.81, 110.45, 109.9};
        l.ild = {-2.8673, -2.8673, -2.1615, -1.4471, -0.13515, -0.48489, -2.8673,
                 -2.8673, -2.8673, -2.7252, -2.8673, -1.0033,  -2.8673,  -2.8673,
                 -2.8673, -2.7353, -2.8673, -2.4168, -2.3095,  -2.8673,  -2.5768,
                 -1.8058, -2.7924, -1.4294, -2.8673, -2.8673,  -2.7571,  -2.508};
    }
}

void fittedStroke15(Kit& k) {
    Recipe& r = k.recipe[15];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, 0.6407, -13.0, 0.17571, 0.0, 40.0, 0.0, 12.908);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 3.0);
        setBloom(l, 2, 0.0, 3.0);
        setStrike(l, 8, 1);
        setGrain(l, 0.63463, 0.0, 0.86442, 0.79823, 0.85326);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-25.621, -29.106, -22.876, -27.767, -40.825, -120.0,  -120.0,
                  -120.0,  -33.63,  -36.935, -31.797, -57.931, -27.213, -40.772,
                  -41.926, -36.204, -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -35.354, -120.0,  -120.0,  -25.782, -28.955, -15.038, -21.153};
        l.slow = {-46.611, -59.564, -53.725, -60.05,  -102.74, -49.947, -41.88,
                  -45.274, -38.996, -49.497, -49.052, -43.598, -37.477, -41.753,
                  -37.768, -40.016, -38.635, -34.587, -30.231, -31.984, -29.026,
                  -28.405, -29.879, -24.506, -23.16,  -26.012, -34.313, -32.203};
        l.turb = {-43.021, -56.948, -51.288, -57.215, -100.06, -43.757, -40.359,
                  -43.646, -38.081, -54.555, -46.708, -38.165, -35.351, -44.311,
                  -40.668, -43.125, -40.475, -37.727, -25.767, -32.515, -33.977,
                  -28.486, -31.783, -25.802, -18.656, -22.323, -23.11,  -28.876};
        l.bloomMs = {3.0,   3.0, 3.0, 3.0, 3.0,  3.0, 3.0, 3.0,   3.0, 3.0, 3.0,   3.0, 3.0, 3.0,
                     19.53, 3.0, 3.0, 3.0, 42.0, 3.0, 3.0, 19.53, 3.0, 3.0, 19.53, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.9, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.9, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0};
        l.fastMs = {2.5, 4.0, 1.5, 4.0, 19.0, 1.5, 1.5, 1.5,  19.0, 6.0, 13.0, 1.5,  9.0, 1.5,
                    6.0, 9.0, 1.5, 1.5, 1.5,  1.5, 1.5, 28.0, 1.5,  1.5, 28.0, 28.0, 9.0, 19.0};
        l.slowMs = {25.0,   186.07, 136.5,  219.53, 228.23, 154.17, 121.06, 149.87, 114.65, 137.83,
                    222.98, 137.55, 125.92, 198.43, 143.99, 162.52, 241.77, 192.54, 148.9,  219.51,
                    163.53, 170.5,  190.38, 168.45, 126.63, 130.35, 135.72, 123.79};
        l.turbMs = {25.0,   144.81, 106.88, 170.43, 177.7,  121.22, 103.45, 124.71, 42.443, 49.153,
                    168.67, 30.95,  41.626, 59.529, 53.907, 48.757, 72.531, 57.761, 44.67,  65.854,
                    58.503, 52.384, 57.114, 50.535, 33.866, 107.5,  118.89, 108.93};
        l.ild = {-2.8673, -2.8297, -2.2046, -2.8673, -2.8673, -2.8673, -2.3252,
                 -2.8673, -2.8673, -2.8673, -2.8673, 0.79435, -2.8673, 0.43096,
                 -2.7261, -2.2308, -2.6713, -2.1763, -2.5462, -2.7603, -2.771,
                 -2.8673, -2.8673, -1.7717, -2.8673, -2.6831, -2.8673, -2.8673};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, 0.33553, -13.0, 0.17571, 0.0, 40.0, 0.0, 16.47);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 3.0);
        setBloom(l, 2, 0.0, 3.0);
        setStrike(l, 9, 1);
        setGrain(l, 0.72875, 3.1746, 0.86294, 0.7625, 0.84107);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-120.0,  -52.368, -47.253, -39.197, -60.528, -31.569, -56.872,
                  -28.665, -34.308, -37.664, -48.186, -41.825, -59.53,  -120.0,
                  -32.822, -43.809, -31.584, -29.785, -120.0,  -47.487, -48.542,
                  -120.0,  -28.833, -120.0,  -28.335, -20.744, -20.795, -30.006};
        l.slow = {-58.242, -66.392, -51.012, -47.785, -48.147, -42.704, -35.14,
                  -38.008, -38.314, -49.26,  -43.983, -41.847, -30.24,  -33.753,
                  -31.432, -43.729, -30.775, -27.523, -28.867, -28.145, -29.887,
                  -28.47,  -26.966, -25.779, -22.886, -22.567, -28.432, -29.557};
        l.turb = {-55.234, -64.922, -50.684, -47.395, -46.675, -38.228, -32.967,
                  -36.82,  -38.238, -43.795, -42.966, -39.256, -30.625, -36.58,
                  -34.773, -34.932, -32.449, -30.396, -29.476, -27.42,  -28.932,
                  -27.071, -25.275, -23.835, -20.436, -18.891, -20.277, -26.22};
        l.bloomMs = {19.53, 3.0,  3.0,   3.0, 3.0,   42.0,  19.53, 19.53, 19.53, 3.0,
                     3.0,   42.0, 19.53, 3.0, 19.53, 3.0,   19.53, 19.53, 3.0,   3.0,
                     3.0,   3.0,  19.53, 3.0, 19.53, 19.53, 3.0,   3.0};
        l.beta = {0.9, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.9, 0.9, 0.0, 0.0, 0.9, 0.9, 0.0,
                  0.9, 0.0, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.9, 0.9, 0.0, 0.0};
        l.fastMs = {1.5,  1.5,  6.0, 6.0,  1.5, 1.5, 28.0, 1.5, 28.0, 6.0, 28.0, 28.0, 28.0, 1.5,
                    28.0, 19.0, 6.0, 28.0, 1.5, 1.5, 4.0,  1.5, 28.0, 1.5, 28.0, 28.0, 28.0, 28.0};
        l.slowMs = {557.14, 733.68, 275.3,  158.29, 282.37, 276.1,  215.43, 245.42, 186.31, 251.89,
                    274.33, 249.15, 232.58, 263.79, 251.76, 322.51, 239.63, 229.55, 305.68, 272.84,
                    291.62, 281.43, 246.5,  320.47, 228.81, 202.39, 243.33, 228.06};
        l.turbMs = {405.78, 581.6,  236.16, 138.88, 242.26, 237.49, 179.51, 213.31, 163.96, 202.03,
                    234.88, 209.38, 204.67, 147.72, 221.55, 260.86, 210.87, 202.0,  269.0,  240.1,
                    247.3,  247.66, 216.92, 282.01, 198.7,  178.1,  214.1,  199.71};
        l.ild = {-2.8673,   -2.624,  -2.7071, -1.2535, 0.73265, -1.6736, -2.2623,
                 -0.018996, -2.8673, 2.7722,  -2.3657, -2.8673, -2.8673, -2.8673,
                 -2.8673,   0.46994, -2.658,  -1.0463, -2.8673, -2.8673, -2.4849,
                 -2.8673,   -2.8316, -2.8673, -2.8673, -2.4985, -2.5181, -2.2519};
    }
}

void fittedStroke16(Kit& k) {
    Recipe& r = k.recipe[16];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -0.89345, -13.0, 0.061145, 0.0, 40.0, 0.0, 32.153);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 10, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-32.866, -32.496, -30.352, -34.997, -33.015, -42.995, -120.0,
                  -120.0,  -34.467, -39.487, -120.0,  -47.076, -120.0,  -33.986,
                  -120.0,  -41.896, -120.0,  -120.0,  -120.0,  -120.0,  -41.174,
                  -120.0,  -120.0,  -28.171, -42.282, -23.132, -11.72,  -26.685};
        l.slow = {-58.409, -58.485, -60.859, -39.135, -63.663, -47.897, -42.675,
                  -40.442, -46.371, -59.94,  -46.726, -48.841, -37.196, -46.764,
                  -32.668, -49.239, -41.215, -37.297, -31.723, -35.482, -33.248,
                  -32.99,  -32.333, -32.474, -31.841, -30.462, -33.54,  -36.584};
        l.turb = {-56.846, -57.513, -60.799, -40.853, -64.007, -47.259, -44.474,
                  -41.253, -49.186, -62.337, -45.196, -46.884, -36.7,   -46.969,
                  -32.391, -49.183, -37.65,  -36.842, -32.758, -34.176, -32.07,
                  -32.348, -31.305, -30.798, -29.856, -27.559, -28.424, -33.316};
        l.bloomMs = {3.0,   3.0, 3.0, 3.0, 3.0, 3.0, 3.0,   3.0, 3.0, 3.0, 3.0, 42.0, 3.0, 3.0,
                     82.95, 3.0, 3.0, 3.0, 3.0, 3.0, 19.53, 3.0, 3.0, 3.0, 3.0, 3.0,  3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0,
                  0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0, 12.0, 5.4465, 12.0,   4.8137, 12.0,   10.0,   10.0, 12.0, 8.9866,
                    10.0, 12.0, 10.0,   7.2612, 10.0,   45.0,   10.0,   10.0, 10.0, 10.0,
                    12.0, 10.0, 10.0,   22.361, 12.0,   39.174, 9.8426, 12.0};
        l.slowMs = {297.55, 195.17, 194.95, 10.0,   658.29, 273.67, 251.25, 242.07, 293.63, 1479.0,
                    311.05, 248.44, 176.12, 457.82, 195.0,  378.55, 424.77, 348.78, 297.47, 448.13,
                    305.43, 275.73, 298.32, 335.53, 333.5,  277.57, 270.37, 203.62};
        l.turbMs = {140.87, 156.02, 160.87, 10.0,   362.74, 147.25, 140.7,  135.56, 164.43, 774.18,
                    143.37, 199.35, 98.628, 256.38, 109.2,  308.94, 174.88, 182.13, 166.58, 222.37,
                    148.16, 242.64, 252.93, 286.28, 293.48, 244.26, 228.57, 178.72};
        l.ild = {-2.8673, -2.8673, -2.6183, -2.3591, -1.5403, -1.5118, -1.4725,
                 -1.1509, -2.8673, -2.8673, -2.7364, -2.4517, -2.8673, -1.1209,
                 -2.8673, -1.7454, -2.8673, -1.7683, -2.8673, -1.8654, -2.8673,
                 -2.8673, -1.833,  -2.2236, -2.5353, -2.837,  -2.7734, -2.4412};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -0.82085, -13.0, 0.17571, 0.0, 40.0, 0.0, 16.887);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 11, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-51.427, -52.518, -120.0,  -46.29,  -43.029, -42.321, -120.0,
                  -120.0,  -120.0,  -47.202, -41.675, -120.0,  -120.0,  -120.0,
                  -38.89,  -38.84,  -39.622, -120.0,  -25.137, -29.869, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -29.917, -120.0,  -120.0};
        l.slow = {-56.906, -57.543, -56.123, -55.515, -52.938, -43.869, -37.855,
                  -38.464, -44.399, -55.547, -43.044, -46.893, -39.197, -39.155,
                  -37.033, -37.482, -35.904, -32.936, -24.388, -27.634, -29.77,
                  -27.406, -27.538, -25.958, -24.643, -25.7,   -27.62,  -29.952};
        l.turb = {-57.204, -57.099, -56.987, -55.155, -53.494, -44.41,  -38.472,
                  -38.208, -45.78,  -54.733, -42.483, -43.14,  -42.883, -41.937,
                  -37.144, -37.343, -32.483, -33.546, -26.534, -28.089, -28.536,
                  -27.225, -26.047, -24.195, -22.097, -22.053, -22.532, -26.282};
        l.bloomMs = {19.53, 19.53, 3.0, 3.0, 3.0,   19.53, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     19.53, 3.0,   3.0, 3.0, 19.53, 3.0,   3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.9, 0.9, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.9, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0, 12.0, 10.0, 12.0, 12.0, 12.0, 10.0, 10.0, 10.0,   45.0,
                    45.0, 10.0, 10.0, 10.0, 12.0, 12.0, 12.0, 10.0, 18.188, 12.0,
                    10.0, 10.0, 10.0, 10.0, 10.0, 12.0, 10.0, 10.0};
        l.slowMs = {482.32, 348.1,  388.79, 381.03, 841.51, 425.06, 329.05, 281.1,  361.91, 389.39,
                    381.49, 325.9,  362.39, 343.06, 293.67, 284.69, 360.02, 350.83, 312.29, 325.02,
                    389.45, 330.21, 334.1,  305.97, 292.13, 288.5,  270.37, 203.62};
        l.turbMs = {419.45, 298.01, 342.13, 213.38, 471.24, 374.06, 289.56, 157.42, 202.67, 342.66,
                    335.71, 271.53, 202.94, 192.11, 258.43, 250.53, 303.02, 308.73, 174.88, 286.02,
                    218.09, 290.59, 294.01, 269.25, 252.4,  251.43, 231.42, 177.68};
        l.ild = {-2.7458, -2.3578, -2.0786, -1.4167,  -0.47589, -0.35704, -2.8574,
                 -1.142,  -2.8673, 1.059,   -2.8673,  -2.8673,  -2.8673,  0.71579,
                 -2.8673, -2.8673, -2.8673, -0.51582, -2.8673,  -2.7219,  -1.7059,
                 -2.4309, -2.3942, -2.4463, -2.8673,  -2.8673,  -2.7308,  -2.7938};
    }
}

void fittedStroke17(Kit& k) {
    Recipe& r = k.recipe[17];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -1.452, -13.0, 0.17571, 0.0, 40.0, 0.0, 27.253);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 12, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-34.106, -31.159, -33.186, -34.298, -38.386, -52.055, -120.0,
                  -39.537, -37.759, -39.323, -44.65,  -120.0,  -120.0,  -30.773,
                  -120.0,  -36.673, -120.0,  -120.0,  -30.166, -28.896, -120.0,
                  -26.908, -23.323, -20.353, -23.24,  -18.607, -12.934, -120.0};
        l.slow = {-57.498, -59.985, -54.782, -55.571, -55.718, -48.55,  -37.165,
                  -45.501, -37.3,   -51.524, -43.817, -47.915, -32.73,  -40.525,
                  -39.766, -41.183, -37.266, -35.607, -28.985, -33.143, -33.265,
                  -32.261, -31.771, -31.096, -29.911, -29.546, -26.072, -26.908};
        l.turb = {-65.046, -65.971, -67.331, -69.503, -66.708, -60.516, -50.952,
                  -56.744, -45.328, -52.822, -45.442, -49.311, -34.493, -44.777,
                  -43.012, -40.214, -38.61,  -37.65,  -32.127, -33.201, -34.809,
                  -31.993, -30.93,  -30.817, -29.23,  -27.862, -21.943, -22.819};
        l.bloomMs = {3.0,   3.0, 3.0, 3.0, 3.0,  3.0,   3.0, 82.95, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     19.53, 3.0, 3.0, 3.0, 42.0, 19.53, 3.0, 3.0,   3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.9, 0.0, 0.0, 0.0, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0, 5.4423, 8.487,  10.864, 10.936, 12.0, 10.0, 27.379, 12.0, 10.331,
                    12.0, 10.0,   10.0,   12.0,   10.0,   12.0, 10.0, 10.0,   45.0, 12.0,
                    10.0, 31.855, 18.835, 16.237, 12.0,   45.0, 12.0, 10.0};
        l.slowMs = {414.64, 634.72, 283.37, 645.02, 715.02, 1119.8, 573.11, 765.38, 536.04, 755.9,
                    522.48, 985.97, 516.21, 636.01, 876.66, 707.82, 999.1,  779.24, 711.39, 753.29,
                    809.23, 787.29, 707.17, 755.84, 658.08, 539.87, 270.37, 203.62};
        l.turbMs = {232.2,  355.44, 158.69, 361.21, 400.41, 627.11, 320.94, 428.61, 300.18, 420.81,
                    292.59, 552.14, 277.31, 356.17, 471.4,  336.71, 540.43, 404.63, 354.52, 609.57,
                    453.17, 421.62, 571.35, 412.37, 579.11, 475.09, 236.18, 170.3};
        l.ild = {-2.8029,  -2.4437, -1.6672, -2.217,  -1.9077, 1.7275,  -0.68821,
                 -0.75413, -2.8673, 1.349,   -1.4505, -1.9318, -2.8673, -0.99103,
                 -2.8673,  -2.3483, -2.8673, -2.3553, -2.8673, -2.3644, -2.6237,
                 -2.8673,  -1.5901, -1.7745, -2.8673, -2.5198, -2.8572, -2.4177};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -2.6054, -13.0, 0.17571, 0.0, 40.0, 0.0, 93.68);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 13, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-43.367, -39.393, -37.23,  -37.109, -35.033, -28.707, -27.842,
                  -31.558, -45.502, -120.0,  -120.0,  -48.428, -120.0,  -38.3,
                  -120.0,  -39.626, -37.944, -120.0,  -30.298, -120.0,  -26.568,
                  -26.336, -27.58,  -120.0,  -120.0,  -26.574, -120.0,  -120.0};
        l.slow = {-57.462, -54.118, -52.799, -50.476, -51.324, -43.31,  -27.993,
                  -34.793, -39.613, -51.777, -41.58,  -46.435, -33.315, -40.521,
                  -37.929, -38.866, -34.452, -30.205, -26.787, -29.737, -28.983,
                  -30.468, -29.104, -28.371, -27.355, -27.996, -20.34,  -19.05};
        l.turb = {-52.105, -51.919, -66.083, -63.829, -58.641, -50.665, -35.922,
                  -42.76,  -47.37,  -51.242, -41.842, -45.353, -35.026, -40.124,
                  -35.145, -37.446, -32.07,  -29.529, -27.229, -28.086, -28.524,
                  -28.617, -27.49,  -28.219, -25.587, -24.9,   -14.987, -16.051};
        l.bloomMs = {3.0,  3.0,   3.0,   3.0, 3.0,   3.0,   42.0,  42.0, 19.53, 42.0,
                     3.0,  42.0,  42.0,  3.0, 19.53, 19.53, 19.53, 3.0,  42.0,  3.0,
                     42.0, 19.53, 19.53, 3.0, 3.0,   3.0,   3.0,   3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.9, 0.9, 0.0, 0.9, 0.9, 0.0,
                  0.9, 0.9, 0.9, 0.0, 0.9, 0.0, 0.9, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0, 12.0,   10.642, 17.249, 17.817, 12.0, 12.0, 12.0, 12.0, 10.0,
                    10.0, 12.0,   10.0,   12.0,   10.0,   12.0, 45.0, 10.0, 12.0, 10.0,
                    12.0, 22.964, 39.273, 10.0,   10.0,   12.0, 10.0, 10.0};
        l.slowMs = {832.19, 841.91, 414.1,  668.68, 717.28, 929.67, 593.47, 508.01, 711.62, 1029.4,
                    742.79, 781.97, 481.13, 814.75, 1065.9, 740.59, 1223.8, 826.16, 887.79, 825.02,
                    837.86, 853.39, 716.61, 803.79, 668.39, 626.63, 270.37, 203.62};
        l.turbMs = {260.07, 283.84, 231.89, 374.46, 401.68, 520.62, 332.34, 284.48, 398.51, 482.71,
                    619.66, 618.92, 238.99, 362.0,  319.76, 324.62, 493.26, 302.24, 388.04, 620.78,
                    336.5,  397.28, 571.23, 402.32, 544.48, 535.08, 220.33, 179.19};
        l.ild = {-2.5419, -2.4618, -1.352,  -0.70427, 0.96397, 1.3735,  -1.9014,
                 -1.0762, -2.8673, 1.2841,  -1.2697,  -2.0343, -2.8673, -2.3694,
                 -2.8673, -2.2329, -2.8673, -2.7003,  -2.8673, -2.8673, -2.8673,
                 -2.407,  -2.1809, -2.8673, -2.8673,  -2.8495, -2.8673, -2.8673};
    }
}

void fittedStroke18(Kit& k) {
    Recipe& r = k.recipe[18];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -0.74023, -13.0, 0.17571, 0.0, 40.0, 0.0, 12.267);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 14, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-38.537, -41.92,  -45.534, -57.013, -49.432, -58.406, -120.0,
                  -53.673, -34.451, -42.304, -45.457, -52.692, -28.79,  -30.214,
                  -120.0,  -36.287, -41.899, -120.0,  -120.0,  -32.182, -32.013,
                  -30.269, -26.608, -25.067, -26.094, -19.116, -12.264, -19.276};
        l.slow = {-67.104, -63.129, -57.117, -59.025, -57.011, -49.342, -37.9,
                  -39.035, -42.434, -54.15,  -53.533, -51.862, -37.15,  -45.054,
                  -45.528, -48.394, -41.777, -38.94,  -33.52,  -35.789, -37.055,
                  -36.004, -35.945, -33.068, -35.118, -34.942, -33.939, -32.094};
        l.turb = {-59.329, -60.605, -70.112, -72.736, -70.719, -63.633, -52.277,
                  -53.406, -56.75,  -54.091, -52.912, -51.668, -43.497, -47.839,
                  -44.048, -47.365, -40.29,  -44.306, -32.041, -34.321, -37.46,
                  -33.945, -34.563, -32.713, -33.583, -32.594, -29.055, -29.112};
        l.bloomMs = {3.0,   3.0, 3.0,  3.0, 3.0, 3.0, 19.53, 19.53, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     19.53, 3.0, 42.0, 3.0, 3.0, 3.0, 3.0,   3.0,   3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.9, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {8.6691, 15.263, 12.0, 12.0, 12.0, 12.0,   10.0,   12.0, 12.0, 45.0,
                    45.0,   12.0,   12.0, 12.0, 10.0, 8.5334, 12.0,   10.0, 10.0, 12.0,
                    31.592, 45.0,   45.0, 12.0, 12.0, 12.0,   10.063, 12.0};
        l.slowMs = {930.22, 772.25, 326.56, 593.11, 540.75, 931.08, 874.64, 868.11, 961.62, 736.79,
                    1204.0, 860.73, 728.09, 988.06, 915.85, 1131.1, 1173.0, 1127.5, 1093.5, 998.08,
                    1065.2, 981.53, 845.68, 830.12, 845.44, 701.85, 270.37, 203.62};
        l.turbMs = {279.07, 231.68, 182.87, 318.94, 302.82, 521.41, 489.8,  486.14, 538.51, 607.97,
                    574.12, 694.82, 407.73, 551.19, 338.64, 474.6,  893.37, 558.28, 355.85, 445.25,
                    491.32, 432.72, 689.42, 436.27, 701.3,  614.6,  228.8,  179.19};
        l.ild = {-2.8673, -2.8673, -2.6797, -2.8215, -1.5383, -0.46366, -1.3531,
                 -2.0765, -2.8673, -2.8673, -2.8673, -1.0321, -2.8673,  -0.54975,
                 -2.8673, -2.4983, -2.8673, -1.8041, -2.8673, -2.248,   -0.78081,
                 -2.8673, -2.287,  -1.9722, -2.8673, -1.9724, -2.2901,  -1.6181};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -1.7682, -13.0, 0.17571, 0.0, 40.0, 0.0, 63.136);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 15, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-47.418, -120.0,  -120.0,  -49.044, -38.289, -31.065, -31.743,
                  -28.316, -34.754, -40.099, -120.0,  -41.627, -120.0,  -120.0,
                  -120.0,  -120.0,  -40.07,  -120.0,  -24.702, -30.857, -30.091,
                  -120.0,  -28.507, -120.0,  -120.0,  -23.658, -120.0,  -120.0};
        l.slow = {-61.266, -54.545, -53.85,  -52.453, -56.433, -41.271, -30.72,
                  -32.212, -38.906, -47.61,  -43.75,  -43.076, -35.81,  -36.912,
                  -39.724, -41.107, -35.117, -33.687, -27.443, -30.742, -31.761,
                  -32.848, -30.738, -29.535, -30.607, -33.527, -22.324, -20.689};
        l.turb = {-61.225, -55.925, -67.265, -66.524, -70.888, -55.659, -45.185,
                  -46.606, -53.5,   -47.584, -42.211, -40.419, -38.707, -37.387,
                  -40.318, -40.437, -34.449, -33.774, -28.617, -30.802, -31.184,
                  -31.882, -30.618, -28.235, -29.453, -29.97,  -18.204, -17.519};
        l.bloomMs = {3.0, 3.0, 3.0,  3.0, 3.0,   3.0, 3.0,   3.0, 3.0,   3.0, 3.0, 42.0, 3.0, 3.0,
                     3.0, 3.0, 42.0, 3.0, 19.53, 3.0, 19.53, 3.0, 19.53, 3.0, 3.0, 3.0,  3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0,
                  0.0, 0.0, 0.9, 0.0, 0.9, 0.0, 0.9, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0, 10.0, 10.0, 12.0, 24.844, 12.0, 12.0, 12.0, 12.0, 21.728,
                    10.0, 12.0, 10.0, 10.0, 10.0,   10.0, 12.0, 10.0, 12.0, 12.0,
                    12.0, 10.0, 12.0, 10.0, 10.0,   45.0, 10.0, 10.0};
        l.slowMs = {936.49, 869.63, 446.39, 732.28, 1171.6, 1060.7, 1188.5, 1067.7, 1495.1, 1114.7,
                    1179.1, 1072.4, 926.09, 1068.4, 1952.6, 914.48, 1977.7, 1274.9, 1202.3, 1279.5,
                    1150.8, 1059.3, 977.9,  1012.3, 906.85, 920.71, 270.37, 203.62};
        l.turbMs = {384.65, 362.92, 249.98, 410.07, 656.09, 594.0,  665.57, 597.91, 837.26, 546.7,
                    494.15, 383.41, 447.85, 486.03, 800.0,  710.6,  823.69, 589.58, 518.44, 613.3,
                    540.31, 866.79, 543.36, 486.31, 769.91, 783.12, 234.71, 179.19};
        l.ild = {-2.8576, -2.5953, -2.4235, -2.8484, -1.3921, -1.6649, -1.1412,
                 -1.4769, -2.8673, 2.2039,  -2.8673, -2.8673, -2.8673, -1.6647,
                 -2.0905, -2.0631, -2.8673, -2.1442, -2.8673, -2.8673, -2.8673,
                 -2.5637, -1.3836, -2.4634, -2.8673, -2.8673, -2.7975, -2.1734};
    }
}

void fittedStroke19(Kit& k) {
    Recipe& r = k.recipe[19];
    setRecipe(r, 7, 3, 0, 0.95001);
    {
        Layer& l = r.layer[0];
        setLayer(l, 26.0, -0.32745, -5.0, 0.17571, 0.0, 40.0, 0.0, 11.001);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 16, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-50.534, -55.17,  -120.0,  -58.219, -52.74,  -46.129, -120.0,
                  -36.744, -31.812, -31.909, -41.943, -41.751, -29.678, -29.877,
                  -44.604, -35.781, -46.017, -36.177, -35.329, -26.804, -31.134,
                  -30.268, -30.465, -20.974, -24.94,  -15.923, -13.716, -21.298};
        l.slow = {-65.711, -66.45,  -65.227, -67.311, -64.16,  -55.217, -40.565,
                  -39.224, -33.701, -51.037, -57.492, -46.46,  -35.892, -41.675,
                  -45.885, -46.921, -37.488, -36.054, -33.437, -30.287, -35.107,
                  -32.846, -33.338, -31.406, -29.251, -28.288, -35.652, -43.809};
        l.turb = {-60.785, -66.595, -77.096, -81.096, -76.752, -69.046, -54.815,
                  -53.574, -47.962, -65.3,   -62.812, -46.971, -43.499, -47.691,
                  -50.89,  -49.628, -40.799, -42.636, -38.127, -34.279, -36.966,
                  -33.966, -32.499, -30.451, -29.184, -26.394, -31.26,  -37.644};
        l.bloomMs = {4.0,  4.0, 4.0, 4.0, 4.0, 4.0, 21.42, 44.1, 4.0, 4.0, 4.0, 21.42, 21.42, 4.0,
                     44.1, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,   4.0,  4.0, 4.0, 4.0, 4.0,   4.0,   4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.0, 0.0, 0.0, 0.9, 0.9, 0.0,
                  0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {45.0, 14.0, 12.0, 14.0,   31.04, 14.0,   12.0,   14.0,  14.0, 11.658,
                    14.0, 14.0, 45.0, 16.732, 14.0,  11.478, 13.668, 14.0,  14.0, 45.0,
                    45.0, 45.0, 45.0, 23.985, 45.0,  20.71,  14.068, 13.503};
        l.slowMs = {365.54, 1959.1, 282.17, 1012.9, 425.03, 1105.2, 1010.3, 992.84, 1191.3, 1193.7,
                    4000.0, 1064.7, 1012.7, 1217.7, 2313.9, 1746.1, 1414.7, 837.75, 767.28, 618.09,
                    736.96, 544.64, 476.73, 406.63, 358.06, 213.26, 270.37, 203.62};
        l.turbMs = {134.05, 767.3,  106.77, 484.14, 226.67, 513.56, 555.68, 546.06, 655.2,  656.52,
                    1652.1, 367.33, 457.15, 526.74, 892.68, 716.99, 703.25, 367.3,  367.98, 306.52,
                    293.22, 274.53, 208.15, 205.28, 195.49, 117.29, 148.02, 110.59};
        l.ild = {-2.8164, -2.7083, -1.4618, -0.85526, -0.92683, -2.4857, -1.9393,
                 -1.1541, -2.8673, -2.4034, 1.7281,   -2.8673,  -2.8673, -2.8673,
                 -2.8673, -2.8673, -2.8673, -1.5097,  -2.8673,  -2.8673, -2.8673,
                 -2.8673, -2.8673, -1.7068, -2.5772,  -2.8673,  -2.2065, -2.8673};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 70.0, -0.23615, -7.0, 0.17571, 0.0, 40.0, 0.0, 27.419);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 17, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-43.253, -45.792, -50.003, -51.464, -44.014, -38.015, -120.0,
                  -46.537, -34.489, -39.219, -45.205, -44.25,  -120.0,  -42.32,
                  -120.0,  -35.701, -120.0,  -31.561, -120.0,  -35.602, -120.0,
                  -29.946, -27.168, -24.553, -25.439, -18.729, -13.159, -14.519};
        l.slow = {-67.028, -64.723, -61.308, -62.839, -62.976, -50.034, -35.706,
                  -34.095, -41.684, -49.573, -51.084, -41.803, -39.053, -48.268,
                  -41.52,  -43.778, -36.969, -36.237, -32.263, -33.286, -36.121,
                  -34.47,  -31.489, -29.865, -30.704, -30.492, -35.099, -40.721};
        l.turb = {-65.522, -64.49,  -73.709, -77.161, -76.715, -64.564, -50.323,
                  -48.265, -56.066, -55.609, -55.275, -46.029, -44.7,   -52.468,
                  -47.471, -48.083, -38.562, -46.397, -37.718, -39.325, -38.28,
                  -34.949, -33.36,  -32.027, -30.154, -27.601, -28.981, -35.205};
        l.bloomMs = {4.0,   4.0,  4.0,   4.0, 4.0,   4.0, 21.42, 84.0,  21.42, 4.0,
                     21.42, 84.0, 21.42, 4.0, 21.42, 4.0, 4.0,   21.42, 4.0,   4.0,
                     4.0,   4.0,  4.0,   4.0, 4.0,   4.0, 4.0,   4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.9, 0.0, 0.9, 0.9, 0.9, 0.0,
                  0.9, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {11.527, 11.706, 14.0, 15.688, 16.607, 23.803, 12.0,   14.0,  15.396, 14.0,
                    14.0,   14.0,   12.0, 14.757, 12.0,   33.153, 12.0,   14.0,  12.0,   14.0,
                    12.0,   45.0,   14.0, 14.0,   14.0,   42.473, 14.002, 8.2584};
        l.slowMs = {607.85, 1884.8, 380.12, 1421.1, 925.45, 2029.7, 2265.8, 1185.4, 1505.7, 917.3,
                    1541.6, 1427.2, 1266.3, 2789.6, 1318.2, 1405.0, 1379.9, 984.69, 774.18, 734.47,
                    818.82, 661.53, 462.03, 439.69, 371.3,  319.74, 270.37, 203.62};
        l.turbMs = {276.5, 835.94, 198.62, 745.85, 455.2,  1043.8, 1112.8, 585.99, 742.05, 368.31,
                    676.0, 650.92, 696.47, 1497.2, 704.21, 712.01, 559.39, 538.67, 371.22, 403.96,
                    387.6, 306.78, 254.11, 236.0,  204.22, 175.86, 141.39, 111.99};
        l.ild = {-2.7816, -2.6379, -1.7287, -1.2262, -2.251,  -1.807,  -1.3899,
                 0.84458, -2.8673, 1.3719,  -2.8673, -2.8673, -2.8673, 2.7528,
                 -2.8673, -2.8673, -2.8673, -1.6892, -2.8673, -2.0377, -0.8507,
                 -2.8673, -2.8673, -2.8673, -2.8673, -2.7118, -2.1804, -2.1679};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 108.0, -0.8483, -12.0, 0.17571, 0.0, 40.0, 0.0, 24.661);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 18, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-120.0,  -120.0,  -120.0,  -52.475, -44.474, -120.0,  -120.0,
                  -120.0,  -33.108, -120.0,  -120.0,  -120.0,  -42.06,  -35.353,
                  -120.0,  -120.0,  -37.007, -32.182, -120.0,  -26.588, -120.0,
                  -33.982, -23.98,  -30.674, -26.968, -26.386, -120.0,  -120.0};
        l.slow = {-62.527, -57.897, -55.494, -53.838, -55.303, -44.901, -24.425,
                  -24.436, -33.319, -46.603, -43.669, -37.618, -38.879, -40.828,
                  -37.979, -39.271, -34.536, -30.843, -27.325, -27.221, -31.409,
                  -32.768, -30.256, -30.88,  -29.119, -32.058, -26.456, -28.366};
        l.turb = {-60.984, -57.422, -69.039, -66.657, -67.264, -59.262, -37.892,
                  -38.03,  -47.383, -60.763, -44.116, -37.733, -39.157, -38.645,
                  -39.156, -36.912, -34.355, -30.962, -27.256, -28.396, -30.026,
                  -31.339, -29.847, -28.308, -28.032, -28.048, -21.362, -23.353};
        l.bloomMs = {4.0, 4.0, 4.0,   4.0,   4.0, 4.0,   4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 21.42, 4.0,
                     4.0, 4.0, 21.42, 21.42, 4.0, 21.42, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,   4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0,
                  0.0, 0.0, 0.9, 0.9, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0, 12.0,   12.0,   14.0, 14.0, 12.0, 12.0, 12.0, 14.0, 12.0,
                    12.0, 12.0,   14.0,   14.0, 12.0, 12.0, 14.0, 14.0, 12.0, 14.0,
                    12.0, 9.3474, 15.393, 14.0, 14.0, 14.0, 12.0, 12.0};
        l.slowMs = {724.71, 1251.8, 640.96, 633.28, 468.61, 1606.7, 783.56, 772.17, 1075.6, 1061.8,
                    1042.9, 813.52, 4000.0, 1436.4, 2259.2, 1726.6, 1894.8, 1219.6, 1001.0, 937.46,
                    1043.7, 949.88, 726.18, 733.05, 619.86, 559.73, 270.37, 203.62};
        l.turbMs = {281.67, 538.2,  352.53, 289.69, 208.32, 815.27, 382.25, 395.18, 562.33, 583.99,
                    485.57, 398.06, 1381.8, 445.36, 995.91, 578.02, 790.94, 453.39, 421.41, 405.95,
                    474.48, 456.7,  393.08, 355.28, 340.92, 307.13, 148.7,  110.67};
        l.ild = {-2.3646, -2.1729, -1.7617, -0.0084909, 1.0006,  -2.8619, -2.4606,
                 -2.8673, -2.8673, -2.8673, -2.8673,    -2.8673, -2.8673, 0.090609,
                 -2.8673, -2.3157, -2.8673, -2.485,     -2.8673, -2.8673, -2.7672,
                 -2.6099, -1.7467, -2.8673, -2.8673,    -2.8673, -2.8339, -2.3182};
    }
}

void fittedStroke20(Kit& k) {
    Recipe& r = k.recipe[20];
    setRecipe(r, 7, 1, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 70.0, 1.2507, -19.0, 0.17571, 0.0, 40.0, 0.0, 46.405);
        setBloom(l, 0, 22.0, 0.0);
        setBloom(l, 1, 30.0, 0.0);
        setBloom(l, 2, 0.0, 30.0);
        setStrike(l, 19, 0);
        setGrain(l, 0.0, 0.0, 0.95, 0.81622, 0.89265);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-35.994, -21.954, -17.862, -26.973, -27.144, -120.0,  -63.035,
                  -32.21,  -34.632, -36.317, -26.442, -33.304, -29.433, -25.79,
                  -30.527, -31.527, -29.113, -26.97,  -23.583, -23.808, -52.268,
                  -52.89,  -42.327, -43.214, -41.406, -40.862, -44.853, -54.167};
        l.slow = {-54.319, -63.112, -53.975, -59.694, -45.109, -49.037, -41.286,
                  -56.061, -63.621, -46.127, -58.165, -61.924, -64.184, -49.723,
                  -51.955, -56.668, -55.235, -52.411, -51.311, -60.042, -25.465,
                  -41.546, -27.34,  -28.197, -24.644, -24.288, -25.047, -29.939};
        l.turb = {-30.303, -63.566, -53.696, -38.211, -45.229, -40.25,  -32.296,
                  -40.149, -48.875, -43.724, -52.791, -48.823, -46.965, -43.162,
                  -45.933, -51.347, -52.256, -44.635, -49.579, -54.31,  -30.153,
                  -23.658, -23.477, -21.82,  -20.549, -18.824, -16.447, -20.341};
        l.bloomMs = {3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {28.0, 19.0, 19.0, 28.0, 9.0,  1.5,  28.0, 28.0, 28.0, 28.0,
                    19.0, 28.0, 28.0, 19.0, 28.0, 28.0, 28.0, 28.0, 28.0, 28.0,
                    28.0, 28.0, 6.0,  6.0,  2.5,  2.5,  2.5,  2.5};
        l.slowMs = {98.164, 170.09, 119.65, 148.61, 73.497, 73.709, 51.261, 108.5,  129.84, 45.961,
                    86.743, 119.13, 119.31, 65.494, 70.39,  77.043, 80.975, 80.564, 90.945, 149.86,
                    37.227, 72.319, 38.106, 45.784, 38.824, 38.727, 45.288, 38.865};
        l.turbMs = {25.915, 149.67, 67.007, 33.289, 41.159, 41.277, 13.533, 41.993, 32.01,  38.24,
                    76.334, 41.935, 30.64,  50.891, 18.583, 64.808, 65.626, 33.274, 78.556, 114.81,
                    20.847, 33.635, 33.534, 35.058, 31.855, 34.08,  35.89,  33.257};
        l.ild = {-2.4178, -2.7437, -2.6299, -2.73,   -0.2188, 0.16256, -2.8673,
                 -2.8673, -2.8673, -2.8673, -2.8673, -2.0596, 2.0897,  0.75192,
                 -2.8673, -1.4938, -2.8673, -2.5836, -2.8673, -2.5099, -2.514,
                 -2.8673, -1.9355, -2.397,  -2.8673, -2.8673, -2.7609, -2.667};
    }
}

void fittedStroke21(Kit& k) {
    Recipe& r = k.recipe[21];
    setRecipe(r, 7, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 80.0, 0.04151, -20.0, 0.17571, 0.0, 40.0, 0.0, 30.824);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 20, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-31.722, -29.735, -32.085, -32.541, -38.802, -44.243, -45.485,
                  -40.141, -120.0,  -43.445, -41.35,  -48.125, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-45.734, -42.361, -39.402, -43.37,  -44.227, -57.12,  -40.984,
                  -40.471, -40.597, -51.68,  -52.148, -52.12,  -36.25,  -44.888,
                  -40.012, -41.664, -34.237, -34.862, -29.505, -30.617, -31.172,
                  -30.966, -28.535, -26.983, -25.465, -22.042, -21.19,  -22.157};
        l.turb = {-44.659, -46.004, -48.551, -56.188, -57.06,  -71.655, -54.456,
                  -54.543, -53.502, -58.17,  -54.294, -55.291, -44.307, -48.764,
                  -44.998, -43.176, -43.922, -37.885, -35.116, -32.318, -30.65,
                  -32.209, -27.846, -27.309, -24.363, -20.244, -17.613, -19.123};
        l.bloomMs = {3.0,   3.0,   3.0,   3.0,   3.0, 42.0, 19.53, 82.95, 3.0,   3.0,
                     19.53, 19.53, 19.53, 3.0,   3.0, 3.0,  3.0,   19.53, 19.53, 3.0,
                     19.53, 19.53, 19.53, 19.53, 3.0, 3.0,  3.0,   3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.9, 0.0, 0.0, 0.9, 0.9, 0.9, 0.0,
                  0.0, 0.0, 0.0, 0.9, 0.9, 0.0, 0.9, 0.9, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0, 7.2889, 10.896, 12.0, 14.509, 22.811, 12.0, 12.0, 10.0, 12.0,
                    12.0, 12.0,   10.0,   10.0, 10.0,   10.0,   10.0, 10.0, 10.0, 10.0,
                    10.0, 10.0,   10.0,   10.0, 10.0,   10.0,   10.0, 10.0};
        l.slowMs = {45.044, 34.76,  37.021, 43.401, 57.281, 960.41, 254.67, 608.97, 163.48, 688.49,
                    2146.7, 725.93, 645.3,  665.71, 771.85, 996.88, 906.25, 801.66, 679.01, 748.4,
                    623.23, 524.72, 390.7,  377.89, 258.1,  163.72, 87.311, 56.883};
        l.turbMs = {13.726, 17.879, 15.772, 24.305, 32.077, 537.83, 142.62, 341.02, 88.504, 229.42,
                    644.01, 217.78, 215.09, 199.71, 231.56, 299.06, 271.88, 240.5,  203.7,  224.52,
                    186.97, 157.41, 117.21, 113.37, 77.431, 67.701, 69.266, 50.057};
        l.ild = {-0.72588, -2.8673, -2.8673, -1.7455, 1.6491,  -1.6754, -1.624,
                 -2.5106,  -2.8673, 1.3247,  -1.8697, -2.8673, -2.8673, -1.8065,
                 -1.7539,  -1.3875, -1.5811, -1.6862, -2.8673, -2.8673, -1.9838,
                 -2.5281,  -2.551,  -2.449,  -1.9933, -2.8673, -2.5405, -2.5894};
    }
}

void fittedPiece8(Kit& k) {
    Model& m = k.model[8];
    setPiece(m, 0, 28, 0.0, -8.0, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 28.333);
    setPart(m, 1, 0.0, 0.0, 0.0, 50.0);
    setPart(m, 2, 0.0, 0.0, 0.0, 143.33);
    setBand(m, 0, 0, 152.97, 4.0, 7.2653, 819.39);
    setBand(m, 1, 0, 182.63, 4.0, 8.9572, 323.2);
    setBand(m, 2, 0, 218.04, 4.0, 17.428, 379.59);
    setBand(m, 3, 0, 260.31, 4.0, 3.0, 994.2);
    setBand(m, 4, 0, 310.78, 4.0, 9.1, 981.63);
    setBand(m, 5, 0, 371.03, 4.0, 12.0, 1615.7);
    setBand(m, 6, 0, 442.97, 4.0, 12.0, 1198.2);
    setBand(m, 7, 0, 528.85, 4.0, 28.0, 825.54);
    setBand(m, 8, 0, 631.39, 4.0, 28.0, 1848.0);
    setBand(m, 9, 1, 753.8, 4.0, 6.2143, 990.81);
    setBand(m, 10, 1, 899.95, 4.0, 5.9779, 982.67);
    setBand(m, 11, 1, 1074.4, 4.0, 3.0, 1461.4);
    setBand(m, 12, 1, 1282.7, 4.0, 13.484, 2028.1);
    setBand(m, 13, 1, 1531.4, 4.0, 6.6562, 2026.9);
    setBand(m, 14, 1, 1828.4, 4.0, 7.0276, 3607.4);
    setBand(m, 15, 1, 2182.8, 4.0, 7.7538, 2054.3);
    setBand(m, 16, 1, 2606.0, 4.0, 14.92, 1078.2);
    setBand(m, 17, 1, 3111.3, 4.0, 28.0, 745.5);
    setBand(m, 18, 1, 3714.5, 4.0, 19.371, 984.44);
    setBand(m, 19, 1, 4434.7, 4.0, 9.0616, 1005.1);
    setBand(m, 20, 2, 5294.5, 4.0, 17.07, 931.56);
    setBand(m, 21, 2, 6321.0, 4.0, 10.707, 851.35);
    setBand(m, 22, 2, 7546.5, 4.0, 28.0, 600.15);
    setBand(m, 23, 2, 9009.6, 4.0, 18.727, 396.38);
    setBand(m, 24, 2, 10756.0, 4.0, 12.0, 246.41);
    setBand(m, 25, 2, 12842.0, 4.0, 9.3014, 78.308);
    setBand(m, 26, 2, 15332.0, 4.0, 12.0, 25.817);
    setBand(m, 27, 2, 18304.0, 4.0, 9.2823, 55.791);
    setSheet(m, 1152, 0.26, 109);
    setDraw(m, 0, 1024, 5.5);
    setDraw(m, 1, 1152, 5.2);
    setDraw(m, 2, 1024, 5.8);
}

void fittedStroke22(Kit& k) {
    Recipe& r = k.recipe[22];
    setRecipe(r, 8, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 46.0, -0.55559, -12.0, 0.045, 0.0, 40.0, 0.0, 9.1731);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 21, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-46.479, -44.554, -42.218, -31.656, -31.517, -34.25,  -39.523,
                  -120.0,  -41.052, -39.939, -38.699, -34.551, -36.682, -37.309,
                  -42.393, -45.166, -35.767, -39.958, -29.83,  -35.417, -33.14,
                  -31.041, -28.166, -27.61,  -26.81,  -19.054, -120.0,  -31.388};
        l.slow = {-73.344, -68.636, -46.667, -46.965, -48.621, -47.993, -50.371,
                  -52.868, -45.211, -40.146, -44.388, -61.509, -52.384, -63.137,
                  -56.012, -52.308, -47.069, -50.647, -43.87,  -39.8,   -40.768,
                  -35.092, -31.638, -26.808, -26.13,  -27.057, -29.289, -43.074};
        l.turb = {-88.0,   -80.505, -57.533, -52.355, -54.149, -54.925, -58.592,
                  -61.021, -54.305, -52.015, -58.807, -75.708, -67.232, -77.882,
                  -61.235, -66.925, -61.525, -64.252, -57.447, -53.854, -54.246,
                  -48.48,  -44.601, -39.22,  -38.686, -39.613, -22.71,  -36.263};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0,   4.0, 4.0, 44.1, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 21.42, 4.0, 4.0, 4.0,  4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {6.7318, 12.746, 14.0,   4.0,   5.9189, 15.571, 14.0, 12.0,  38.815, 17.49,
                    14.0,   10.52,  14.0,   6.122, 14.0,   20.025, 21.1, 14.0,  16.09,  45.0,
                    18.951, 45.0,   30.914, 45.0,  45.0,   21.064, 12.0, 25.353};
        l.slowMs = {4000.0, 146.05, 32.954, 40.78,  54.691, 2788.7, 1777.2, 1148.7, 1225.4, 36.479,
                    1468.2, 1108.6, 4000.0, 2825.1, 1415.7, 2214.4, 1552.9, 667.08, 944.4,  819.33,
                    1144.6, 760.58, 635.45, 414.84, 210.3,  103.38, 28.492, 61.999};
        l.turbMs = {1633.0, 56.928, 12.044, 12.539, 21.555, 1054.2, 707.17, 490.61, 534.8,  18.196,
                    807.5,  609.75, 2200.0, 1553.8, 778.64, 1182.2, 854.07, 366.89, 433.15, 450.63,
                    453.52, 367.73, 300.49, 216.53, 115.67, 56.857, 15.671, 34.099};
        l.ild = {4.3445,  2.3982,  2.7065,  2.6889,   4.5944,    4.4854,  3.4489,
                 4.5944,  -1.3759, 2.1991,  -0.35623, 2.1228,    1.7548,  2.0083,
                 4.3298,  -2.4056, -1.3721, -0.17813, 3.3461,    -2.4056, -1.0202,
                 0.37492, 1.6626,  2.38,    1.5259,   -0.091068, 2.0193,  -0.038818};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 109.0, -0.24331, -12.0, 0.045, 0.0, 40.0, 0.0, 8.327);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 22, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-50.329, -49.203, -46.807, -43.822, -47.416, -120.0,  -120.0,
                  -49.383, -42.03,  -38.858, -39.491, -38.636, -43.411, -43.851,
                  -44.908, -49.166, -39.385, -48.503, -36.82,  -48.334, -37.081,
                  -29.607, -31.311, -29.323, -27.451, -22.998, -120.0,  -37.111};
        l.slow = {-77.392, -72.464, -69.004, -69.836, -63.282, -45.304, -50.42,
                  -54.805, -48.598, -60.414, -47.956, -66.155, -49.879, -58.464,
                  -60.178, -62.776, -45.974, -54.591, -47.01,  -43.927, -42.471,
                  -40.326, -33.242, -32.64,  -29.353, -30.328, -27.753, -33.575};
        l.turb = {-92.077, -84.456, -81.218, -83.776, -77.197, -57.475, -61.921,
                  -64.677, -57.609, -70.221, -62.318, -80.444, -64.35,  -73.081,
                  -65.304, -72.997, -60.024, -68.58,  -60.624, -57.86,  -56.241,
                  -53.794, -46.088, -45.226, -41.909, -35.062, -23.746, -30.268};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 21.42, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,   4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {6.2743, 13.552, 17.351, 12.27,  14.0,   12.0,   12.0,   14.0,  14.0,   26.785,
                    10.677, 11.029, 45.0,   13.1,   8.5522, 13.175, 35.241, 45.0,  35.653, 14.0,
                    32.854, 12.326, 45.0,   21.745, 44.87,  28.175, 12.0,   36.332};
        l.slowMs = {4000.0, 255.64, 397.24, 999.44, 855.23, 2177.5, 1134.4, 1363.7, 1053.0, 1169.5,
                    1355.7, 1231.4, 1591.0, 2075.8, 4000.0, 2792.3, 950.65, 898.57, 983.67, 855.1,
                    963.18, 894.06, 568.07, 396.29, 247.87, 95.931, 25.447, 28.988};
        l.turbMs = {1698.9, 115.07, 194.47, 512.43, 467.12, 1050.7, 532.05, 657.61, 498.51, 550.22,
                    745.64, 677.29, 875.05, 1141.7, 2200.0, 1535.8, 522.86, 494.21, 447.25, 470.31,
                    469.8,  406.79, 276.87, 217.96, 136.33, 52.762, 13.996, 15.944};
        l.ild = {-0.32936, 2.9266,   2.2526, 3.6792,   4.5944,  4.5944,  2.9446,
                 3.4009,   -0.3192,  2.2961, -0.25436, -2.4056, 1.2741,  2.5955,
                 1.4446,   -0.28983, 1.0203, 1.4165,   2.9845,  -2.4056, 0.40357,
                 0.07179,  -2.3337,  2.0666, 2.4529,   -1.1263, 1.1105,  -0.45413};
    }
}

void fittedStroke23(Kit& k) {
    Recipe& r = k.recipe[23];
    setRecipe(r, 8, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 96.0, -0.22441, -12.0, 0.045, 0.0, 40.0, 0.0, 7.8003);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 23, 2);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-49.426, -46.439, -55.446, -40.494, -120.0,  -35.851, -120.0,
                  -40.402, -22.123, -18.451, -26.706, -27.633, -25.566, -22.498,
                  -43.798, -26.24,  -30.964, -120.0,  -19.485, -19.843, -24.769,
                  -22.377, -22.518, -20.112, -19.92,  -27.125, -120.0,  -33.542};
        l.slow = {-77.526, -70.101, -61.998, -52.075, -24.746, -24.897, -23.711,
                  -39.399, -28.499, -37.734, -33.229, -43.913, -39.575, -37.097,
                  -36.067, -43.732, -42.976, -28.586, -29.931, -29.095, -30.346,
                  -32.25,  -30.315, -22.987, -27.299, -27.87,  -30.89,  -43.916};
        l.turb = {-90.344, -82.919, -74.993, -65.069, -37.564, -37.714, -36.705,
                  -52.394, -41.493, -50.551, -46.223, -56.907, -53.731, -50.091,
                  -50.578, -58.474, -50.687, -41.581, -42.748, -41.913, -43.484,
                  -36.316, -43.133, -35.805, -40.293, -30.858, -27.369, -37.741};
        l.bloomMs = {3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {6.5036, 7.4892, 12.0, 18.378, 10.0, 12.0,   10.0,   12.0,  12.0, 4.7954,
                    18.439, 14.161, 12.0, 8.2093, 12.0, 12.0,   32.079, 10.0,  45.0, 12.0,
                    12.0,   12.0,   45.0, 12.0,   12.0, 33.099, 10.0,   8.9469};
        l.slowMs = {385.81, 386.46, 149.72, 67.297, 22.688, 117.98, 217.82, 279.24, 245.54, 36.322,
                    157.39, 72.185, 798.18, 63.781, 1704.4, 2272.3, 627.71, 259.72, 628.27, 272.78,
                    419.84, 293.41, 309.83, 182.14, 153.32, 46.697, 24.081, 27.908};
        l.turbMs = {196.02, 167.07, 83.841, 37.686, 12.705, 60.809, 121.98, 156.37, 137.5,  20.341,
                    88.136, 40.424, 446.98, 35.718, 833.41, 1232.1, 200.86, 145.44, 213.34, 135.62,
                    225.62, 88.023, 124.02, 83.032, 85.858, 26.15,  21.191, 24.559};
        l.ild = {-0.45062, 0.22333, 4.5944,  3.3661,  4.5944,  4.5944,  4.5944,
                 4.5944,   -2.3823, 4.5944,  4.3712,  -1.9834, 4.5944,  4.5944,
                 4.5944,   1.0677,  -2.3184, -2.4056, 2.3015,  2.001,   2.5955,
                 0.96896,  4.5944,  0.2957,  4.5944,  -1.207,  -2.4056, 0.25551};
    }
}

void fittedPiece9(Kit& k) {
    Model& m = k.model[9];
    setPiece(m, 0, 28, 0.0, 32.789, 0.0, 0.0, 0.0, 3.0, 57.5, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 16.333);
    setPart(m, 1, 0.0, 0.0, 0.0, 39.667);
    setPart(m, 2, 0.0, 0.0, 0.0, 117.67);
    setBand(m, 0, 0, 152.97, 4.0, 3.2767, 1539.7);
    setBand(m, 1, 0, 182.63, 4.0, 3.0, 1073.4);
    setBand(m, 2, 0, 218.04, 4.0, 9.1, 643.63);
    setBand(m, 3, 0, 260.31, 4.0, 9.1, 1886.5);
    setBand(m, 4, 0, 310.78, 4.0, 9.1, 752.69);
    setBand(m, 5, 0, 371.03, 4.0, 14.0, 996.86);
    setBand(m, 6, 0, 442.97, 4.0, 14.0, 691.21);
    setBand(m, 7, 0, 528.85, 4.0, 11.708, 866.94);
    setBand(m, 8, 0, 631.39, 4.0, 12.0, 1570.3);
    setBand(m, 9, 1, 753.8, 4.0, 7.994, 1484.5);
    setBand(m, 10, 1, 899.95, 4.0, 7.628, 1372.7);
    setBand(m, 11, 1, 1074.4, 4.0, 3.0, 1520.9);
    setBand(m, 12, 1, 1282.7, 4.0, 12.0, 2305.2);
    setBand(m, 13, 1, 1531.4, 4.0, 28.0, 1433.9);
    setBand(m, 14, 1, 1828.4, 4.0, 28.0, 1465.8);
    setBand(m, 15, 1, 2182.8, 4.0, 12.0, 1060.9);
    setBand(m, 16, 1, 2606.0, 4.0, 24.568, 1559.5);
    setBand(m, 17, 1, 3111.3, 4.0, 28.0, 1259.6);
    setBand(m, 18, 1, 3714.5, 4.0, 28.0, 1000.5);
    setBand(m, 19, 1, 4434.7, 4.0, 23.527, 772.97);
    setBand(m, 20, 2, 5294.5, 4.0, 18.871, 756.32);
    setBand(m, 21, 2, 6321.0, 4.0, 28.0, 719.43);
    setBand(m, 22, 2, 7546.5, 4.0, 17.692, 640.74);
    setBand(m, 23, 2, 9009.6, 4.0, 12.502, 500.99);
    setBand(m, 24, 2, 10756.0, 4.0, 9.0697, 410.66);
    setBand(m, 25, 2, 12842.0, 4.0, 3.2861, 265.24);
    setBand(m, 26, 2, 15332.0, 4.0, 9.2825, 270.37);
    setBand(m, 27, 2, 18304.0, 4.0, 12.0, 112.61);
    setSheet(m, 1400, 0.26, 110);
    setDraw(m, 0, 1024, 5.2);
    setDraw(m, 1, 1024, 5.8);
    setDraw(m, 2, 1400, 3.8);
}

void fittedStroke24(Kit& k) {
    Recipe& r = k.recipe[24];
    setRecipe(r, 9, 3, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 16.0, -0.24842, -12.0, 0.10259, 0.0, 40.0, 0.0, 8.645);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 24, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-43.73,  -37.451, -35.195, -33.105, -34.786, -38.438, -43.136,
                  -36.589, -33.828, -31.322, -35.948, -35.699, -38.877, -44.573,
                  -45.774, -45.616, -35.27,  -34.216, -33.353, -34.058, -26.816,
                  -27.606, -27.778, -22.829, -29.617, -26.945, -30.194, -120.0};
        l.slow = {-60.791, -66.198, -56.233, -57.207, -45.897, -48.556, -52.61,
                  -44.397, -41.438, -47.687, -42.94,  -56.902, -42.638, -44.177,
                  -57.626, -46.548, -39.499, -45.909, -41.874, -41.297, -34.979,
                  -37.986, -33.891, -33.52,  -33.712, -31.984, -34.742, -38.543};
        l.turb = {-75.568, -80.016, -68.431, -71.861, -60.576, -62.523, -66.559,
                  -58.01,  -55.377, -62.247, -56.995, -70.934, -56.799, -58.611,
                  -64.074, -60.829, -53.103, -59.566, -50.993, -42.669, -47.88,
                  -41.108, -46.447, -46.076, -46.268, -34.855, -26.508, -30.31};
        l.bloomMs = {4.0, 4.0,   4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 21.42, 21.42,
                     4.0, 21.42, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,   4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9,
                  0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {14.0,   9.7136, 13.753, 18.848, 18.585, 14.0,   20.757, 14.0, 14.0, 13.964,
                    23.761, 11.766, 45.0,   45.0,   10.134, 45.0,   14.0,   14.0, 45.0, 45.0,
                    14.284, 45.0,   27.072, 15.784, 35.214, 24.025, 12.671, 12.0};
        l.slowMs = {4000.0, 846.73, 285.8,  2369.2, 3161.0, 1006.1, 1019.4, 913.43, 1553.3, 2754.1,
                    1135.8, 1504.6, 1730.6, 1862.7, 2292.0, 1091.4, 957.28, 691.32, 632.99, 473.46,
                    453.09, 470.04, 332.04, 301.67, 258.24, 100.27, 37.835, 32.813};
        l.turbMs = {2200.0, 447.96, 139.06, 1271.5, 1713.0, 520.03, 519.57, 431.91, 767.37, 1242.6,
                    575.93, 649.3,  679.1,  854.69, 973.74, 589.44, 440.22, 380.23, 251.62, 260.4,
                    249.2,  258.29, 182.62, 165.92, 142.03, 55.146, 20.809, 17.801};
        l.ild = {-4.2843, -5.7941, -4.108,  -5.3979, -6.2492, -1.1857, -1.1857,
                 -1.1857, -1.1857, -8.1857, -7.4153, -8.1857, -3.372,  -6.3104,
                 -5.2655, -1.1857, -1.1857, -8.1857, -5.2144, -1.1857, -6.6538,
                 -8.1857, -5.4688, -5.4116, -6.4683, -5.0837, -7.1737, -4.5742};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 56.0, -0.22163, -12.0, 0.10259, 0.0, 40.0, 0.0, 6.2444);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 25, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-49.644, -53.602, -45.527, -40.145, -120.0,  -48.995, -41.597,
                  -37.298, -120.0,  -39.462, -41.797, -32.991, -41.29,  -39.07,
                  -39.417, -44.378, -30.004, -33.4,   -31.443, -31.387, -29.826,
                  -29.578, -29.039, -24.378, -26.556, -26.159, -26.1,   -46.453};
        l.slow = {-71.02,  -74.273, -63.657, -55.453, -42.636, -44.985, -51.24,
                  -48.267, -43.37,  -49.331, -45.893, -59.683, -45.47,  -49.401,
                  -45.399, -50.443, -44.313, -37.683, -38.431, -39.276, -41.287,
                  -35.55,  -36.281, -34.015, -33.06,  -33.856, -34.438, -38.442};
        l.turb = {-85.777, -87.437, -76.213, -69.248, -57.272, -58.605, -64.947,
                  -61.775, -50.848, -52.392, -56.163, -66.027, -53.227, -58.613,
                  -53.719, -64.802, -57.698, -50.881, -51.639, -38.94,  -44.555,
                  -48.3,   -39.08,  -46.571, -42.214, -35.531, -27.79,  -31.54};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {6.8937, 23.907, 14.0,   14.0,   12.0,   14.0,   45.0,   15.799, 12.0, 21.185,
                    45.0,   7.4247, 40.783, 33.081, 14.0,   25.824, 13.347, 14.0,   45.0, 27.109,
                    21.271, 25.411, 24.284, 12.728, 15.687, 29.497, 9.3483, 34.196};
        l.slowMs = {4000.0, 621.24, 342.81, 764.25, 2161.0, 673.67, 723.92, 837.62, 1714.0, 1756.6,
                    1259.2, 2065.5, 1623.4, 2184.7, 1557.3, 1809.7, 646.4,  524.04, 529.57, 495.22,
                    473.67, 424.07, 363.79, 327.11, 288.7,  108.44, 35.731, 30.881};
        l.turbMs = {1890.9, 312.6,  188.55, 420.34, 1188.6, 370.52, 396.15, 399.92, 667.98, 552.0,
                    547.79, 882.55, 692.27, 905.98, 673.73, 862.84, 338.43, 288.22, 290.58, 272.37,
                    260.52, 233.24, 172.43, 179.91, 156.54, 59.643, 19.652, 16.984};
        l.ild = {-3.8275, -3.4833, -1.9557, -1.1857, -2.5464, -1.1857, -1.1857,
                 -1.4573, -1.4333, -8.1857, -6.7839, -8.1857, -1.9321, -4.1142,
                 -4.4161, -4.7836, -4.0625, -7.8591, -1.9068, -2.1422, -5.9494,
                 -8.1857, -3.6921, -6.544,  -6.0124, -6.2747, -4.0905, -5.4607};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 104.0, -0.1783, -12.0, 0.10259, 0.0, 40.0, 0.0, 8.7164);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 26, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-48.887, -59.675, -46.889, -40.495, -40.175, -120.0,  -44.894,
                  -38.375, -120.0,  -36.05,  -40.548, -32.841, -45.389, -38.745,
                  -45.243, -45.757, -31.413, -36.274, -32.324, -33.048, -26.847,
                  -25.469, -26.672, -25.719, -28.859, -28.785, -34.182, -34.038};
        l.slow = {-74.903, -75.366, -63.042, -51.463, -40.926, -41.685, -43.417,
                  -48.198, -42.097, -49.45,  -40.753, -54.236, -44.126, -45.149,
                  -43.388, -43.63,  -45.946, -42.863, -39.986, -42.924, -41.873,
                  -38.399, -40.075, -36.579, -37.516, -35.36,  -30.048, -35.645};
        l.turb = {-89.53,  -88.699, -76.127, -64.907, -55.587, -54.683, -56.825,
                  -62.147, -47.315, -54.445, -45.287, -58.373, -49.83,  -56.97,
                  -48.401, -57.963, -55.049, -49.253, -43.753, -42.204, -43.007,
                  -41.568, -40.194, -38.534, -38.032, -35.693, -25.321, -29.453};
        l.bloomMs = {4.0,  4.0,   4.0, 4.0, 21.42, 4.0, 4.0, 4.0, 4.0, 4.0, 151.2, 4.0, 4.0, 4.0,
                     84.0, 21.42, 4.0, 4.0, 4.0,   4.0, 4.0, 4.0, 4.0, 4.0, 4.0,   4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0,
                  0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {7.1342, 45.0,   14.0,   14.0,   14.0,   12.0,   14.0,   20.797, 12.0, 17.031,
                    14.0,   7.0041, 14.0,   14.0,   45.0,   32.702, 14.34,  20.825, 14.0, 29.898,
                    11.998, 12.927, 13.514, 15.547, 19.543, 40.696, 19.451, 11.269};
        l.slowMs = {4000.0, 950.55, 712.56, 930.67, 3010.9, 696.86, 825.33, 1372.0, 1344.1, 2222.2,
                    1195.1, 1666.9, 1726.8, 2296.6, 1805.8, 1119.8, 1179.8, 1290.9, 790.63, 685.18,
                    578.28, 400.71, 360.23, 323.12, 291.6,  116.74, 29.029, 28.529};
        l.turbMs = {1570.8, 399.57, 327.09, 410.93, 1337.8, 316.39, 384.5,  598.03, 529.59, 917.63,
                    553.53, 779.62, 652.89, 866.84, 766.05, 615.87, 572.76, 653.86, 376.35, 353.52,
                    314.74, 217.17, 189.51, 173.26, 144.21, 64.206, 15.966, 15.691};
        l.ild = {-3.5548, -5.5122, -1.1857, -1.1857, -1.1857, -1.1857, -1.1857,
                 -5.3587, -7.4524, -3.6623, -3.3093, -7.2739, -2.6909, -8.1857,
                 -1.407,  -1.9434, -4.8757, -6.099,  -8.1857, -5.4368, -7.9748,
                 -5.9428, -5.8462, -4.0081, -7.3845, -3.387,  -4.7488, -4.9232};
    }
}

void fittedStroke25(Kit& k) {
    Recipe& r = k.recipe[25];
    setRecipe(r, 9, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 96.0, -0.43071, -12.0, 0.10259, 0.0, 40.0, 0.0, 168.39);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 27, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-59.23,  -48.643, -36.861, -33.268, -26.13,  -24.897, -28.101,
                  -27.733, -24.823, -22.473, -23.916, -29.634, -29.823, -26.351,
                  -28.273, -26.13,  -30.368, -24.15,  -22.826, -25.285, -25.663,
                  -27.068, -25.601, -20.416, -23.601, -24.424, -24.275, -28.646};
        l.slow = {-77.051, -58.461, -57.06,  -34.319, -37.84,  -38.078, -41.479,
                  -44.026, -44.041, -47.979, -43.424, -54.865, -41.478, -37.874,
                  -41.148, -33.478, -39.016, -32.52,  -34.291, -33.172, -35.368,
                  -33.306, -34.632, -31.136, -32.035, -32.467, -42.165, -38.119};
        l.turb = {-91.733, -71.287, -70.055, -47.313, -51.994, -51.073, -54.881,
                  -57.773, -58.232, -62.652, -57.492, -69.259, -49.747, -51.683,
                  -55.132, -47.796, -43.99,  -38.715, -37.509, -33.173, -34.254,
                  -37.477, -36.379, -32.409, -33.61,  -32.718, -37.729, -34.935};
        l.bloomMs = {3.0, 3.0,  3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     3.0, 42.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {45.0,   45.0,   12.0,   12.0,   12.0,   22.76,  29.078, 11.527, 18.549, 7.1678,
                    5.9077, 13.829, 16.956, 6.4127, 13.211, 16.746, 12.0,   45.0,   15.456, 45.0,
                    12.0,   18.497, 24.016, 10.89,  18.395, 14.703, 12.244, 8.5703};
        l.slowMs = {1808.5, 57.116, 261.68, 134.03, 796.31, 210.98, 443.11, 556.14, 829.22, 1773.8,
                    729.9,  1464.9, 865.67, 971.07, 859.92, 693.42, 846.7,  601.77, 321.74, 330.74,
                    419.66, 276.54, 306.59, 232.23, 206.9,  114.99, 64.144, 33.149};
        l.turbMs = {1012.8, 31.985, 146.54, 75.055, 445.93, 118.15, 248.14, 311.44, 464.36, 993.33,
                    408.74, 705.3,  319.09, 420.76, 429.71, 387.25, 302.72, 283.28, 180.18, 179.13,
                    194.18, 154.86, 171.69, 129.05, 113.1,  64.396, 56.447, 29.171};
        l.ild = {-2.6573, -2.1442, -1.9379, -1.5536, -1.4765, -1.1857, -1.1857,
                 -6.9926, -8.1857, -8.1857, -5.3136, -8.1857, -6.4662, -4.1006,
                 -6.4873, -6.4144, -6.564,  -7.6321, -4.2008, -5.7021, -4.9555,
                 -8.0164, -3.2262, -3.6896, -4.8816, -5.0716, -4.5852, -4.0658};
    }
}

void fittedStroke26(Kit& k) {
    Recipe& r = k.recipe[26];
    setRecipe(r, 9, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -0.026882, -16.0, 0.10259, 0.0, 40.0, 0.0, 10.618);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 28, 2);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-42.665, -35.74,  -40.404, -120.0,  -120.0,  -28.54,  -120.0,
                  -31.784, -36.259, -29.944, -120.0,  -120.0,  -27.27,  -49.736,
                  -32.569, -37.45,  -33.128, -27.632, -27.917, -30.507, -32.69,
                  -34.526, -37.462, -37.81,  -120.0,  -30.339, -26.832, -31.032};
        l.slow = {-57.567, -57.193, -27.72,  -33.358, -32.239, -28.474, -26.435,
                  -34.38,  -29.336, -29.514, -30.053, -39.561, -31.502, -35.992,
                  -27.208, -29.516, -28.832, -22.924, -27.828, -33.106, -32.464,
                  -33.266, -36.508, -33.564, -33.394, -34.431, -40.787, -45.013};
        l.turb = {-65.961, -63.4,   -32.187, -39.01,  -36.696, -31.022, -28.099,
                  -35.6,   -29.106, -28.537, -30.432, -40.537, -32.745, -41.727,
                  -27.936, -32.499, -28.59,  -24.898, -29.359, -32.381, -32.212,
                  -35.798, -35.223, -32.663, -33.668, -32.912, -35.668, -41.923};
        l.bloomMs = {4.0,  4.0,   151.2, 4.0,  4.0,   44.1,  21.42, 84.0,  44.1, 151.2,
                     44.1, 4.0,   44.1,  84.0, 151.2, 151.2, 151.2, 151.2, 44.1, 4.0,
                     4.0,  21.42, 4.0,   4.0,  4.0,   4.0,   4.0,   4.0};
        l.beta = {0.0, 0.0, 0.9, 0.0, 0.0, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.0, 0.9, 0.9,
                  0.9, 0.9, 0.9, 0.9, 0.9, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {14.0,   7.1823, 14.0,   12.0, 12.0,   14.0, 12.0,   14.0, 14.0,   14.0,
                    12.0,   12.0,   8.2438, 14.0, 23.069, 14.0, 45.0,   45.0, 41.977, 24.148,
                    25.487, 14.0,   14.0,   14.0, 12.0,   14.0, 38.445, 29.04};
        l.slowMs = {1640.6, 1322.1, 791.58, 2488.7, 1204.1, 938.46, 870.31, 1355.7, 1597.5, 798.85,
                    1134.2, 1427.3, 1619.0, 4000.0, 1540.7, 1228.6, 1611.5, 1159.8, 1340.0, 1518.0,
                    1166.4, 918.33, 732.73, 535.65, 414.09, 280.51, 205.35, 114.44};
        l.turbMs = {705.7,  624.5,  349.25, 1100.7, 561.2,  400.36, 399.08, 583.79, 657.44, 344.24,
                    564.9,  694.79, 770.86, 1992.1, 534.37, 580.07, 566.14, 594.34, 649.82, 787.61,
                    631.64, 505.08, 380.26, 277.14, 227.75, 154.28, 112.94, 62.943};
        l.ild = {-3.9204, -4.1329, -3.3645, -2.3756, -1.1857, -1.1857, -1.1857,
                 -1.1857, -4.8972, -8.1857, -1.1857, -3.6396, -8.1857, -2.6852,
                 -1.1857, -7.1075, -3.7741, -7.858,  -5.7758, -7.3802, -6.9945,
                 -5.3426, -4.5105, -6.4963, -4.9362, -4.866,  -3.4144, -3.7563};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -0.5587, -16.0, 0.10259, 0.0, 40.0, 0.0, 29.984);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 29, 2);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0,  -120.0,
                  -34.147, -120.0,  -33.539, -120.0, -34.975, -120.0,  -47.539,
                  -120.0,  -120.0,  -120.0,  -120.0, -120.0,  -28.997, -31.14,
                  -39.295, -38.584, -32.693, -120.0, -30.184, -32.51,  -45.846};
        l.slow = {-53.806, -50.286, -35.093, -29.665, -26.16,  -32.424, -26.625,
                  -31.75,  -29.579, -37.246, -31.063, -37.798, -28.802, -32.997,
                  -31.945, -30.567, -23.537, -18.848, -18.769, -21.256, -21.57,
                  -24.817, -24.397, -22.822, -36.556, -38.764, -35.055, -42.055};
        l.turb = {-61.426, -56.418, -43.318, -38.319, -33.121, -35.122, -27.11,
                  -32.695, -30.599, -35.331, -28.187, -35.399, -27.728, -33.53,
                  -30.153, -30.609, -23.368, -20.905, -20.095, -20.549, -20.163,
                  -22.99,  -19.18,  -19.277, -31.305, -33.563, -29.433, -36.089};
        l.bloomMs = {4.0,   4.0,  21.42, 4.0,   4.0,  4.0,  4.0,   21.42, 4.0,  44.1,
                     21.42, 4.0,  21.42, 21.42, 84.0, 44.1, 151.2, 44.1,  84.0, 84.0,
                     151.2, 84.0, 151.2, 151.2, 4.0,  4.0,  4.0,   4.0};
        l.beta = {0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.9, 0.9, 0.0, 0.9, 0.9,
                  0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0, 12.0,  12.0, 12.0,   12.0, 12.0,   12.0, 14.0, 12.0, 14.0,
                    12.0, 42.93, 12.0, 14.0,   12.0, 12.0,   12.0, 12.0, 12.0, 14.0,
                    14.0, 14.0,  14.0, 14.888, 12.0, 17.366, 14.0, 14.0};
        l.slowMs = {287.49, 336.83, 1043.2, 856.79, 776.23, 1072.3, 513.9,  701.37, 1194.7, 1163.0,
                    1111.5, 870.15, 1371.3, 1516.8, 1671.4, 1865.5, 989.77, 964.12, 784.9,  830.41,
                    729.47, 744.4,  572.17, 520.76, 858.96, 760.21, 270.37, 203.62};
        l.turbMs = {158.12, 185.26, 573.76, 471.23, 426.93, 589.76, 282.64, 385.75, 657.1,  550.26,
                    429.45, 364.36, 604.01, 693.46, 631.3,  728.77, 429.54, 482.77, 431.69, 428.74,
                    397.5,  371.43, 243.87, 259.23, 367.89, 371.85, 131.61, 108.64};
        l.ild = {-1.5738, -1.1857, -3.8941, -3.4721, -2.8983, -5.4115, -6.3553,
                 -1.4786, -3.0796, -8.1857, -1.1857, -3.3554, -1.5152, -7.8547,
                 -1.1857, -4.2838, -4.3651, -7.8764, -2.4739, -5.1811, -6.4303,
                 -6.4046, -4.9773, -3.3473, -4.1851, -5.374,  -3.9723, -3.8786};
    }
}

void fittedPiece10(Kit& k) {
    Model& m = k.model[10];
    setPiece(m, 0, 28, 0.0, -19.674, 0.0, 0.0, 0.0, 3.0, 66.729, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 55.667);
    setPart(m, 1, 0.0, 0.0, 0.0, 59.333);
    setPart(m, 2, 0.0, 0.0, 0.0, 168.67);
    setBand(m, 0, 0, 152.97, 4.0, 3.3223, 697.07);
    setBand(m, 1, 0, 182.63, 4.0, 10.5, 645.41);
    setBand(m, 2, 0, 218.04, 4.0, 14.0, 545.78);
    setBand(m, 3, 0, 260.31, 4.0, 10.5, 1403.7);
    setBand(m, 4, 0, 310.78, 4.0, 3.0, 386.06);
    setBand(m, 5, 0, 371.03, 4.0, 12.0, 849.66);
    setBand(m, 6, 0, 442.97, 4.0, 12.0, 673.16);
    setBand(m, 7, 0, 528.85, 4.0, 28.0, 792.8);
    setBand(m, 8, 0, 631.39, 4.0, 28.0, 661.13);
    setBand(m, 9, 1, 753.8, 4.0, 28.0, 568.19);
    setBand(m, 10, 1, 899.95, 4.0, 12.0, 843.58);
    setBand(m, 11, 1, 1074.4, 4.0, 28.0, 717.79);
    setBand(m, 12, 1, 1282.7, 4.0, 28.0, 971.69);
    setBand(m, 13, 1, 1531.4, 4.0, 12.0, 763.24);
    setBand(m, 14, 1, 1828.4, 4.0, 12.0, 939.46);
    setBand(m, 15, 1, 2182.8, 4.0, 24.419, 1257.6);
    setBand(m, 16, 1, 2606.0, 4.0, 12.0, 964.55);
    setBand(m, 17, 1, 3111.3, 4.0, 12.0, 802.46);
    setBand(m, 18, 1, 3714.5, 4.0, 12.0, 735.47);
    setBand(m, 19, 1, 4434.7, 4.0, 12.0, 679.56);
    setBand(m, 20, 2, 5294.5, 4.0, 12.0, 681.0);
    setBand(m, 21, 2, 6321.0, 4.0, 10.344, 613.0);
    setBand(m, 22, 2, 7546.5, 4.0, 13.488, 643.06);
    setBand(m, 23, 2, 9009.6, 4.0, 28.0, 634.43);
    setBand(m, 24, 2, 10756.0, 4.0, 12.0, 422.67);
    setBand(m, 25, 2, 12842.0, 4.0, 8.0131, 499.13);
    setBand(m, 26, 2, 15332.0, 4.0, 3.0, 270.37);
    setBand(m, 27, 2, 18304.0, 4.0, 6.7561, 203.62);
    setSheet(m, 1400, 0.26, 111);
    setDraw(m, 0, 1400, 3.8);
    setDraw(m, 1, 1400, 3.6);
}

void fittedStroke27(Kit& k) {
    Recipe& r = k.recipe[27];
    setRecipe(r, 10, 2, 0, 0.95);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, 0.045228, -19.0, 0.17006, 0.0, 40.0, 0.0, 73.104);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 30, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-44.843, -45.334, -40.02,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -39.536, -57.465, -35.686, -45.449,
                  -38.099, -43.619, -32.734, -31.836, -35.465, -120.0,  -32.575,
                  -120.0,  -25.982, -28.528, -31.422, -120.0,  -28.51,  -28.91};
        l.slow = {-51.59,  -55.904, -58.131, -39.749, -42.964, -29.399, -24.11,
                  -27.495, -33.138, -37.737, -40.015, -45.686, -43.366, -46.594,
                  -30.511, -32.66,  -25.254, -26.402, -30.696, -28.709, -31.258,
                  -34.713, -32.405, -32.937, -31.522, -34.933, -35.717, -45.703};
        l.turb = {-63.459, -67.773, -70.0,   -53.61,  -55.806, -34.086, -25.8,
                  -28.855, -34.586, -36.411, -37.792, -43.113, -41.563, -46.044,
                  -33.801, -31.98,  -32.112, -33.934, -31.121, -27.985, -30.651,
                  -31.755, -31.743, -30.168, -30.882, -33.24,  -36.09,  -43.848};
        l.bloomMs = {4.0,  4.0,   4.0,   4.0, 4.0,  21.42, 21.42, 21.42, 4.0,   4.0,
                     44.1, 21.42, 44.1,  4.0, 84.0, 84.0,  84.0,  84.0,  151.2, 4.0,
                     44.1, 4.0,   21.42, 4.0, 4.0,  4.0,   4.0,   4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.9, 0.0, 0.0, 0.9, 0.9, 0.9, 0.0,
                  0.9, 0.9, 0.9, 0.9, 0.9, 0.0, 0.9, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {14.0, 23.301, 14.0,   12.0, 12.0, 12.0,   12.0,   12.0,  12.0,   12.0,
                    14.0, 14.0,   14.0,   14.0, 14.0, 34.749, 45.0,   45.0,  39.054, 12.0,
                    14.0, 12.0,   8.9162, 14.0, 14.0, 12.0,   15.515, 10.243};
        l.slowMs = {229.96, 302.49, 711.98, 1215.5, 619.57, 1059.9, 983.53, 663.12, 774.27, 737.11,
                    955.83, 753.95, 2127.2, 1128.1, 965.32, 1183.5, 1080.4, 906.26, 1017.0, 1098.5,
                    1005.7, 917.72, 952.82, 772.12, 436.47, 249.39, 181.3,  67.675};
        l.turbMs = {82.847, 117.56, 236.65, 543.93, 288.33, 498.4,  455.13, 341.31, 402.2,  391.72,
                    515.7,  300.74, 671.84, 477.4,  495.34, 534.36, 508.93, 481.86, 477.06, 550.04,
                    476.48, 417.03, 498.98, 364.95, 240.06, 137.16, 99.712, 37.221};
        l.ild = {-0.77195, 6.2281,  4.806,    -0.77195, -0.77195, -0.77195, -0.77195,
                 -0.17052, 0.46288, -0.77195, -0.3718,  4.0441,   0.18568,  5.0872,
                 -0.77195, 1.9432,  3.8217,   0.34719,  3.9884,   -0.47848, -0.77195,
                 1.4961,   1.0096,  -0.57438, -0.53043, 1.4499,   0.2832,   2.9475};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -0.42832, -12.0, 0.17006, 0.0, 40.0, 0.0, 116.08);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 31, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-52.586, -120.0,  -44.844, -37.857, -37.59,  -120.0, -120.0,
                  -120.0,  -34.403, -31.605, -120.0,  -38.899, -120.0, -120.0,
                  -120.0,  -39.443, -46.177, -120.0,  -120.0,  -120.0, -39.507,
                  -120.0,  -38.081, -31.25,  -33.829, -120.0,  -120.0, -39.316};
        l.slow = {-58.171, -54.621, -60.708, -46.857, -42.032, -30.822, -26.164,
                  -32.097, -36.862, -40.808, -43.693, -47.161, -41.418, -42.835,
                  -36.379, -35.896, -28.41,  -29.795, -28.301, -24.308, -25.796,
                  -26.798, -27.186, -27.511, -25.082, -35.577, -36.353, -44.958};
        l.turb = {-71.192, -66.49,  -72.577, -56.39,  -45.776, -33.568, -25.825,
                  -32.198, -36.507, -39.867, -38.265, -41.208, -36.745, -38.579,
                  -35.876, -34.677, -31.416, -30.295, -32.866, -22.139, -25.255,
                  -25.476, -23.709, -23.576, -22.662, -30.583, -29.529, -39.126};
        l.bloomMs = {21.42, 4.0,  4.0,  4.0,   4.0,   4.0,  4.0,  4.0,  4.0,   4.0,
                     4.0,   4.0,  4.0,  4.0,   4.0,   84.0, 44.1, 44.1, 21.42, 44.1,
                     84.0,  44.1, 84.0, 151.2, 151.2, 4.0,  4.0,  4.0};
        l.beta = {0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.0, 0.0, 0.0};
        l.fastMs = {14.0, 12.0, 14.0, 14.0, 14.0, 12.0, 12.0, 12.0, 14.0, 45.0,
                    12.0, 14.0, 12.0, 12.0, 12.0, 14.0, 14.0, 12.0, 12.0, 12.0,
                    14.0, 12.0, 14.0, 14.0, 45.0, 12.0, 12.0, 14.0};
        l.slowMs = {1041.7, 196.33, 494.61, 898.38, 321.91, 589.18, 673.81, 590.96, 618.01, 636.41,
                    943.16, 742.22, 666.34, 291.59, 1081.5, 858.33, 827.12, 819.17, 794.33, 717.45,
                    648.39, 602.64, 643.39, 564.57, 414.87, 412.48, 270.37, 203.62};
        l.turbMs = {338.98, 72.44,  148.38, 297.36, 146.16, 306.01, 320.3,  296.94, 294.35, 350.03,
                    464.87, 348.44, 304.97, 133.28, 524.24, 428.42, 396.94, 337.12, 436.88, 358.97,
                    356.62, 331.45, 326.38, 295.22, 228.18, 226.86, 115.36, 89.629};
        l.ild = {-0.77195, 0.68186,  2.643,    -0.77195, -0.77195, -0.77195,  -0.77195,
                 2.1613,   6.1573,   4.4138,   -0.10177, 6.075,    3.5357,    3.4278,
                 -0.77195, 1.2324,   2.3063,   -0.77195, 1.0159,   0.0085828, -0.54578,
                 -0.77195, -0.58688, -0.36434, -0.77195, 0.046097, 1.5159,    0.67154};
    }
}

void fittedPiece11(Kit& k) {
    Model& m = k.model[11];
    setPiece(m, 0, 28, 0.0, 2.0, 0.0, 0.0, 0.0, 3.0, 93.875, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 18.333);
    setPart(m, 1, 0.0, 0.0, 0.0, 47.0);
    setPart(m, 2, 0.0, 0.0, 0.0, 96.0);
    setBand(m, 0, 0, 152.97, 4.0, 3.5016, 1468.9);
    setBand(m, 1, 0, 182.63, 4.0, 3.0, 492.96);
    setBand(m, 2, 0, 218.04, 4.0, 9.1, 315.76);
    setBand(m, 3, 0, 260.31, 4.0, 14.0, 590.94);
    setBand(m, 4, 0, 310.78, 4.0, 12.0, 674.85);
    setBand(m, 5, 0, 371.03, 4.0, 12.0, 598.11);
    setBand(m, 6, 0, 442.97, 4.0, 12.0, 506.24);
    setBand(m, 7, 0, 528.85, 4.0, 28.0, 725.98);
    setBand(m, 8, 0, 631.39, 4.0, 12.0, 654.29);
    setBand(m, 9, 1, 753.8, 4.0, 8.8173, 1022.5);
    setBand(m, 10, 1, 899.95, 4.0, 12.0, 902.07);
    setBand(m, 11, 1, 1074.4, 4.0, 12.0, 1137.1);
    setBand(m, 12, 1, 1282.7, 4.0, 12.0, 804.81);
    setBand(m, 13, 1, 1531.4, 4.0, 12.0, 1045.7);
    setBand(m, 14, 1, 1828.4, 4.0, 12.0, 1007.8);
    setBand(m, 15, 1, 2182.8, 4.0, 28.0, 882.49);
    setBand(m, 16, 1, 2606.0, 4.0, 4.9779, 1197.4);
    setBand(m, 17, 1, 3111.3, 4.0, 9.9008, 798.12);
    setBand(m, 18, 1, 3714.5, 4.0, 15.307, 735.95);
    setBand(m, 19, 1, 4434.7, 4.0, 15.002, 788.91);
    setBand(m, 20, 2, 5294.5, 4.0, 16.001, 800.84);
    setBand(m, 21, 2, 6321.0, 4.0, 28.0, 638.72);
    setBand(m, 22, 2, 7546.5, 4.0, 10.335, 664.57);
    setBand(m, 23, 2, 9009.6, 4.0, 15.442, 556.49);
    setBand(m, 24, 2, 10756.0, 4.0, 8.1105, 703.63);
    setBand(m, 25, 2, 12842.0, 4.0, 10.784, 551.87);
    setBand(m, 26, 2, 15332.0, 4.0, 3.1162, 270.37);
    setBand(m, 27, 2, 18304.0, 4.0, 11.081, 203.62);
    setSheet(m, 1400, 0.26, 112);
    setDraw(m, 0, 1400, 3.8);
    setDraw(m, 1, 1400, 3.6);
}

void fittedStroke28(Kit& k) {
    Recipe& r = k.recipe[28];
    setRecipe(r, 11, 2, 0, 0.95);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -0.44907, -18.0, 0.35, 0.0, 40.0, 0.0, 16.722);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 32, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-40.061, -31.063, -25.762, -20.148, -21.672, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -38.761, -50.796, -38.827,
                  -37.585, -35.778, -47.069, -34.856, -32.695, -120.0,  -120.0,
                  -33.185, -120.0,  -120.0,  -120.0,  -120.0,  -29.776, -120.0};
        l.slow = {-55.528, -54.476, -41.403, -37.487, -25.913, -20.307, -26.711,
                  -29.137, -37.604, -34.445, -39.557, -30.593, -36.13,  -28.782,
                  -31.581, -33.067, -40.874, -22.705, -30.748, -32.16,  -32.032,
                  -35.286, -33.653, -32.201, -34.437, -37.758, -42.094, -44.954};
        l.turb = {-67.537, -59.514, -44.571, -40.874, -27.388, -22.471, -29.177,
                  -30.955, -41.145, -36.317, -37.309, -32.072, -44.81,  -34.234,
                  -36.419, -33.183, -41.986, -28.523, -32.795, -32.314, -34.478,
                  -34.336, -32.926, -30.856, -31.432, -37.637, -42.39,  -36.721};
        l.bloomMs = {4.0,  4.0,   4.0,  4.0,   4.0,  4.0,  4.0, 4.0,   21.42, 44.1,
                     84.0, 151.2, 84.0, 151.2, 84.0, 84.0, 4.0, 151.2, 84.0,  4.0,
                     4.0,  21.42, 4.0,  4.0,   4.0,  4.0,  4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9,
                  0.9, 0.9, 0.0, 0.9, 0.9, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {14.0, 11.381, 14.0, 14.0, 14.0, 12.0, 12.0,   12.0, 12.0, 12.0,
                    12.0, 14.0,   14.0, 14.0, 45.0, 14.0, 14.0,   14.0, 14.0, 12.0,
                    12.0, 45.0,   12.0, 12.0, 12.0, 12.0, 17.679, 12.0};
        l.slowMs = {4000.0, 501.52, 407.84, 1739.9, 769.17, 623.75, 730.88, 650.56, 1333.0, 1082.7,
                    1346.7, 912.15, 1100.5, 1003.1, 1592.0, 1554.1, 2902.4, 928.54, 1009.8, 1281.7,
                    816.69, 787.48, 648.06, 459.75, 307.3,  301.28, 130.95, 39.289};
        l.turbMs = {1577.7, 240.36, 205.06, 908.58, 409.31, 339.94, 401.98, 357.81, 733.17, 533.55,
                    586.51, 405.69, 605.29, 474.58, 723.9,  652.17, 1248.2, 348.77, 534.22, 509.83,
                    426.63, 322.4,  272.77, 197.66, 137.61, 165.7,  72.023, 21.609};
        l.ild = {3.2271,   3.2271,   1.8513,   3.2271,    2.5506,    -1.2301,  3.1156,
                 3.2271,   -0.03351, -3.7729,  -1.1888,   0.0072813, -0.26667, -0.24759,
                 -2.8687,  -2.9869,  -2.013,   -0.042475, 1.2327,    -1.4793,  -0.25308,
                 0.045268, -1.0809,  -0.37202, -3.7729,   -1.584,    -1.033,   -1.4652};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -0.22376, -17.0, 0.35, 0.0, 40.0, 0.0, 54.106);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 33, 1);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-52.863, -120.0,  -37.85,  -40.389, -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -35.93,  -120.0,  -36.71,  -120.0,  -120.0,
                  -51.36,  -38.331, -31.691, -120.0,  -44.623, -30.12,  -29.79,
                  -33.87,  -120.0,  -120.0,  -120.0,  -43.269, -25.419, -29.395};
        l.slow = {-52.45,  -42.468, -41.554, -37.395, -33.912, -28.957, -33.105,
                  -33.227, -35.836, -42.213, -45.183, -38.666, -39.961, -30.237,
                  -31.992, -27.97,  -35.424, -17.97,  -23.244, -24.815, -25.733,
                  -24.347, -31.689, -30.538, -32.285, -36.458, -37.851, -42.702};
        l.turb = {-56.346, -43.446, -40.538, -37.557, -33.305, -27.62,  -31.663,
                  -32.434, -35.801, -41.548, -40.541, -37.865, -41.406, -31.704,
                  -34.852, -28.787, -34.479, -20.511, -24.41,  -23.899, -23.261,
                  -23.63,  -28.737, -25.77,  -28.224, -32.06,  -35.859, -42.364};
        l.bloomMs = {21.42, 4.0,   4.0, 4.0,  4.0,   4.0,   4.0,  4.0,  4.0,  21.42,
                     21.42, 84.0,  4.0, 44.1, 21.42, 151.2, 44.1, 84.0, 44.1, 84.0,
                     151.2, 151.2, 4.0, 4.0,  4.0,   4.0,   4.0,  4.0};
        l.beta = {0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.9, 0.0, 0.9,
                  0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {14.0,  12.0, 14.0, 14.0, 12.0, 12.0, 12.0,   12.0,  12.0, 14.0,
                    12.0,  14.0, 12.0, 12.0, 14.0, 14.0, 14.416, 12.0,  14.0, 45.0,
                    39.37, 14.0, 12.0, 12.0, 12.0, 14.0, 21.888, 22.015};
        l.slowMs = {1319.7, 54.721, 284.28, 1055.5, 707.57, 674.12, 612.73, 801.2, 686.05, 1496.2,
                    1167.0, 731.09, 941.57, 903.99, 1106.5, 793.35, 1286.3, 744.2, 829.41, 883.8,
                    800.08, 592.54, 1106.1, 685.52, 578.97, 363.38, 254.6,  117.17};
        l.turbMs = {497.73, 26.671, 141.12, 553.82, 384.5,  347.45, 317.53, 433.3,  365.18, 743.18,
                    496.53, 340.25, 419.27, 390.93, 491.65, 347.55, 550.64, 313.29, 416.04, 354.22,
                    326.99, 294.13, 464.48, 318.25, 264.25, 178.7,  136.43, 64.441};
        l.ild = {3.2271,  3.2271,  3.2271,  2.1359,   1.3183,   -2.1369,  3.2271,
                 3.2271,  1.6172,  3.1555,  1.2659,   0.032383, -3.7729,  2.1323,
                 -2.5446, -3.5687, 0.84211, -0.13777, 0.71998,  -0.37022, 1.0909,
                 2.2452,  1.2741,  -0.4098, -1.5761,  -1.734,   0.68197,  -0.39038};
    }
}

void fittedPiece12(Kit& k) {
    Model& m = k.model[12];
    setPiece(m, 0, 28, 0.0, 42.507, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 28.333);
    setPart(m, 1, 0.0, 0.0, 0.0, 50.0);
    setPart(m, 2, 0.0, 0.0, 0.0, 143.33);
    setBand(m, 0, 0, 152.97, 4.0, 16.5, 923.76);
    setBand(m, 1, 0, 182.63, 4.0, 14.0, 278.28);
    setBand(m, 2, 0, 218.04, 4.0, 14.0, 501.97);
    setBand(m, 3, 0, 260.31, 4.0, 14.0, 1181.9);
    setBand(m, 4, 0, 310.78, 4.0, 14.0, 631.6);
    setBand(m, 5, 0, 371.03, 4.0, 14.0, 613.75);
    setBand(m, 6, 0, 442.97, 4.0, 14.0, 616.42);
    setBand(m, 7, 0, 528.85, 4.0, 22.834, 646.9);
    setBand(m, 8, 0, 631.39, 4.0, 6.704, 602.04);
    setBand(m, 9, 1, 753.8, 4.0, 28.0, 739.73);
    setBand(m, 10, 1, 899.95, 4.0, 28.0, 703.36);
    setBand(m, 11, 1, 1074.4, 4.0, 12.927, 802.29);
    setBand(m, 12, 1, 1282.7, 4.0, 10.252, 903.09);
    setBand(m, 13, 1, 1531.4, 4.0, 12.0, 699.43);
    setBand(m, 14, 1, 1828.4, 4.0, 22.181, 640.08);
    setBand(m, 15, 1, 2182.8, 4.0, 12.0, 648.11);
    setBand(m, 16, 1, 2606.0, 4.0, 12.0, 684.18);
    setBand(m, 17, 1, 3111.3, 4.0, 12.0, 557.67);
    setBand(m, 18, 1, 3714.5, 4.0, 12.0, 591.61);
    setBand(m, 19, 1, 4434.7, 4.0, 12.084, 477.93);
    setBand(m, 20, 2, 5294.5, 4.0, 12.0, 454.36);
    setBand(m, 21, 2, 6321.0, 4.0, 12.0, 394.29);
    setBand(m, 22, 2, 7546.5, 4.0, 12.0, 370.75);
    setBand(m, 23, 2, 9009.6, 4.0, 11.434, 371.49);
    setBand(m, 24, 2, 10756.0, 4.0, 8.0, 298.34);
    setBand(m, 25, 2, 12842.0, 4.0, 8.0, 328.16);
    setBand(m, 26, 2, 15332.0, 4.0, 8.419, 270.37);
    setBand(m, 27, 2, 18304.0, 4.0, 6.5274, 203.62);
    setSheet(m, 1400, 0.26, 113);
    setDraw(m, 0, 1400, 3.6);
}

void fittedStroke29(Kit& k) {
    Recipe& r = k.recipe[29];
    setRecipe(r, 12, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -0.65277, -17.0, 0.13435, 0.0, 40.0, 0.0, 24.105);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 34, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-52.247, -56.597, -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -35.227, -28.011, -32.423, -31.424,
                  -31.721, -35.322, -45.114, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-54.797, -58.346, -56.519, -44.317, -46.022, -38.262, -29.846,
                  -30.607, -36.882, -36.722, -37.94,  -37.852, -43.184, -30.723,
                  -38.587, -30.47,  -30.829, -25.271, -24.597, -20.879, -23.793,
                  -24.512, -26.097, -25.393, -26.892, -32.512, -29.17,  -28.302};
        l.turb = {-59.222, -58.86,  -54.483, -44.95,  -45.117, -36.801, -26.777,
                  -26.738, -31.984, -31.045, -31.524, -34.038, -40.574, -31.38,
                  -42.456, -31.466, -30.97,  -24.306, -21.278, -20.899, -20.818,
                  -20.565, -20.763, -19.592, -22.769, -25.471, -23.219, -21.56};
        l.bloomMs = {4.0,  4.0,   4.0,  4.0,   4.0,   21.42, 4.0,  4.0,  4.0,  4.0,
                     4.0,  21.42, 4.0,  21.42, 21.42, 44.1,  44.1, 44.1, 44.1, 44.1,
                     44.1, 44.1,  44.1, 44.1,  44.1,  44.1,  44.1, 44.1};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.9,
                  0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9};
        l.fastMs = {14.0, 14.0, 12.0, 12.0,   12.0, 12.0, 12.0, 12.0, 12.0, 12.0,
                    14.0, 14.0, 14.0, 13.675, 14.0, 14.0, 14.0, 12.0, 12.0, 12.0,
                    12.0, 12.0, 12.0, 12.0,   12.0, 12.0, 12.0, 12.0};
        l.slowMs = {725.24, 421.65, 436.98, 1119.0, 746.3,  691.9,  462.8,  642.78, 593.1,  826.57,
                    760.87, 838.36, 944.63, 775.16, 615.01, 662.29, 679.81, 612.15, 593.07, 495.24,
                    454.69, 401.86, 384.61, 372.38, 346.15, 379.18, 270.37, 203.62};
        l.turbMs = {380.19, 210.59, 194.5,  547.98, 362.43, 341.68, 240.49, 309.5,  274.2,  352.3,
                    310.88, 347.24, 431.57, 415.05, 324.37, 364.26, 349.99, 242.06, 221.57, 272.38,
                    242.38, 217.33, 186.52, 194.32, 190.38, 182.61, 146.97, 111.99};
        l.ild = {-2.7858, -2.7858, -3.0271, -2.7858, -2.7858, -4.2607, -2.7858,
                 -2.7858, -4.8308, -4.3593, -5.3001, -4.9229, -3.4489, -3.9018,
                 -7.8986, -5.3182, -5.426,  -5.658,  -5.8623, -6.0821, -6.4718,
                 -5.8786, -5.5855, -4.2394, -5.0222, -4.8237, -2.859,  -3.3169};
    }
}

void fittedPiece13(Kit& k) {
    Model& m = k.model[13];
    setPiece(m, 0, 28, 0.0, 12.703, 0.0, 0.0, 0.0, 3.0, 100.48, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 25.333);
    setPart(m, 1, 0.0, 0.0, 0.0, 50.333);
    setPart(m, 2, 0.0, 0.0, 0.0, 167.0);
    setBand(m, 0, 0, 152.97, 4.0, 6.9712, 199.46);
    setBand(m, 1, 0, 182.63, 4.0, 14.793, 741.08);
    setBand(m, 2, 0, 218.04, 4.0, 14.0, 498.34);
    setBand(m, 3, 0, 260.31, 4.0, 8.4119, 1866.1);
    setBand(m, 4, 0, 310.78, 4.0, 3.0, 1054.4);
    setBand(m, 5, 0, 371.03, 4.0, 11.15, 1043.3);
    setBand(m, 6, 0, 442.97, 4.0, 22.0, 738.33);
    setBand(m, 7, 0, 528.85, 4.0, 9.5268, 727.29);
    setBand(m, 8, 0, 631.39, 4.0, 28.0, 798.19);
    setBand(m, 9, 1, 753.8, 4.0, 14.637, 472.17);
    setBand(m, 10, 1, 899.95, 4.0, 28.0, 802.54);
    setBand(m, 11, 1, 1074.4, 4.0, 14.219, 678.39);
    setBand(m, 12, 1, 1282.7, 4.0, 12.063, 791.56);
    setBand(m, 13, 1, 1531.4, 4.0, 7.7415, 677.09);
    setBand(m, 14, 1, 1828.4, 4.0, 12.0, 665.79);
    setBand(m, 15, 1, 2182.8, 4.0, 13.492, 630.11);
    setBand(m, 16, 1, 2606.0, 4.0, 28.0, 604.54);
    setBand(m, 17, 1, 3111.3, 4.0, 12.0, 476.25);
    setBand(m, 18, 1, 3714.5, 4.0, 11.067, 469.71);
    setBand(m, 19, 1, 4434.7, 4.0, 12.0, 417.67);
    setBand(m, 20, 2, 5294.5, 4.0, 12.0, 335.44);
    setBand(m, 21, 2, 6321.0, 4.0, 16.67, 330.67);
    setBand(m, 22, 2, 7546.5, 4.0, 20.248, 342.47);
    setBand(m, 23, 2, 9009.6, 4.0, 28.0, 337.61);
    setBand(m, 24, 2, 10756.0, 4.0, 6.749, 297.69);
    setBand(m, 25, 2, 12842.0, 4.0, 8.5375, 253.21);
    setBand(m, 26, 2, 15332.0, 4.0, 7.674, 270.37);
    setBand(m, 27, 2, 18304.0, 4.0, 10.5, 203.62);
    setSheet(m, 1400, 0.26, 114);
    setDraw(m, 0, 1400, 3.5);
}

void fittedStroke30(Kit& k) {
    Recipe& r = k.recipe[30];
    setRecipe(r, 13, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -1.1435, -10.0, 0.23026, 0.0, 40.0, 0.0, 67.336);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 35, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-47.097, -42.775, -39.86,  -36.472, -34.412, -28.057, -26.593,
                  -25.099, -21.83,  -24.177, -28.345, -26.554, -27.731, -29.523,
                  -120.0,  -120.0,  -32.614, -120.0,  -29.067, -30.695, -32.681,
                  -30.55,  -120.0,  -120.0,  -33.789, -37.251, -34.149, -43.023};
        l.slow = {-55.907, -55.674, -53.548, -52.537, -66.698, -54.355, -48.452,
                  -36.806, -50.107, -42.666, -40.778, -38.818, -43.705, -41.267,
                  -34.28,  -35.184, -32.626, -32.76,  -31.54,  -29.228, -29.585,
                  -31.956, -30.891, -30.887, -36.898, -41.707, -44.903, -49.513};
        l.turb = {-59.248, -57.322, -53.668, -52.972, -67.981, -55.785, -48.314,
                  -35.541, -49.965, -45.896, -40.123, -35.872, -41.178, -37.902,
                  -32.264, -32.525, -29.996, -28.736, -27.579, -25.445, -26.245,
                  -26.279, -25.831, -25.786, -30.97,  -36.185, -39.765, -42.535};
        l.bloomMs = {3.0, 3.0, 3.0,   3.0, 3.0,   3.0,  3.0,   3.0,  3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     3.0, 3.0, 19.53, 3.0, 19.53, 42.0, 19.53, 42.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.9, 0.0, 0.9, 0.9, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0,   12.0, 12.0,   12.0, 12.0, 9.4092, 30.283, 17.648, 7.5294, 10.047,
                    25.913, 12.0, 19.716, 12.0, 10.0, 10.0,   12.0,   10.0,   12.0,   12.0,
                    12.0,   12.0, 10.0,   10.0, 12.0, 12.0,   12.0,   12.0};
        l.slowMs = {29.448, 487.96, 471.29, 1462.8, 1837.4, 960.99, 528.45, 99.484, 315.07, 385.79,
                    556.78, 367.35, 697.98, 592.37, 618.63, 603.8,  541.2,  500.23, 435.62, 367.54,
                    327.51, 326.42, 327.85, 321.33, 332.02, 301.15, 270.37, 189.88};
        l.turbMs = {10.0,   146.39, 141.39, 470.09, 668.44, 368.67, 203.93, 40.292, 162.47, 210.8,
                    257.74, 161.95, 510.68, 225.48, 263.7,  433.62, 400.55, 381.08, 341.16, 290.64,
                    280.48, 250.24, 254.42, 238.22, 237.23, 227.83, 206.55, 149.38};
        l.ild = {1.7552,  1.7552,  1.7552,  1.7552,   1.7552,  0.96279,  1.7552,
                 1.7552,  -1.8175, 1.7552,  1.7552,   -3.0213, -4.9218,  0.27532,
                 -5.2448, 1.6274,  -3.0372, -4.1781,  -3.3517, -0.57127, -3.0529,
                 -1.3305, -1.2624, 1.3001,  0.099739, -2.0166, 1.2756,   0.87547};
    }
}

void fittedPiece14(Kit& k) {
    Model& m = k.model[14];
    setPiece(m, 0, 28, 0.0, -15.371, 0.0, 0.0, 0.0, 3.0, 103.94, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 39.333);
    setPart(m, 1, 0.0, 0.0, 0.0, 48.667);
    setPart(m, 2, 0.0, 0.0, 0.0, 140.0);
    setBand(m, 0, 0, 152.97, 4.0, 22.0, 823.37);
    setBand(m, 1, 0, 182.63, 4.0, 3.0, 1109.2);
    setBand(m, 2, 0, 218.04, 4.0, 22.0, 2279.2);
    setBand(m, 3, 0, 260.31, 4.0, 18.96, 1129.2);
    setBand(m, 4, 0, 310.78, 4.0, 6.6411, 661.1);
    setBand(m, 5, 0, 371.03, 4.0, 6.5328, 959.51);
    setBand(m, 6, 0, 442.97, 4.0, 4.4391, 1079.3);
    setBand(m, 7, 0, 528.85, 4.0, 4.9159, 955.56);
    setBand(m, 8, 0, 631.39, 4.0, 10.751, 604.62);
    setBand(m, 9, 1, 753.8, 4.0, 28.0, 668.01);
    setBand(m, 10, 1, 899.95, 4.0, 28.0, 655.15);
    setBand(m, 11, 1, 1074.4, 4.0, 28.0, 573.26);
    setBand(m, 12, 1, 1282.7, 4.0, 28.0, 531.26);
    setBand(m, 13, 1, 1531.4, 4.0, 13.196, 458.07);
    setBand(m, 14, 1, 1828.4, 4.0, 12.0, 441.12);
    setBand(m, 15, 1, 2182.8, 4.0, 8.1407, 488.69);
    setBand(m, 16, 1, 2606.0, 4.0, 12.0, 524.93);
    setBand(m, 17, 1, 3111.3, 4.0, 12.0, 538.49);
    setBand(m, 18, 1, 3714.5, 4.0, 15.934, 447.91);
    setBand(m, 19, 1, 4434.7, 4.0, 17.352, 430.58);
    setBand(m, 20, 2, 5294.5, 4.0, 12.0, 500.23);
    setBand(m, 21, 2, 6321.0, 4.0, 25.219, 493.17);
    setBand(m, 22, 2, 7546.5, 4.0, 16.515, 464.78);
    setBand(m, 23, 2, 9009.6, 4.0, 28.0, 400.26);
    setBand(m, 24, 2, 10756.0, 4.0, 9.06, 432.9);
    setBand(m, 25, 2, 12842.0, 4.0, 8.3892, 345.41);
    setBand(m, 26, 2, 15332.0, 4.0, 9.0294, 270.37);
    setBand(m, 27, 2, 18304.0, 4.0, 6.2729, 203.62);
    setSheet(m, 1400, 0.26, 115);
    setDraw(m, 0, 1400, 3.5);
}

void fittedStroke31(Kit& k) {
    Recipe& r = k.recipe[31];
    setRecipe(r, 14, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -0.27899, -8.0, 0.15645, 0.0, 40.0, 0.0, 14.72);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 36, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-55.704, -50.005, -46.358, -41.278, -37.101, -34.082, -30.957,
                  -30.595, -30.254, -33.228, -32.381, -37.254, -38.564, -34.038,
                  -29.068, -120.0,  -120.0,  -120.0,  -120.0,  -36.933, -38.165,
                  -51.032, -120.0,  -27.597, -32.878, -28.135, -28.895, -33.738};
        l.slow = {-69.609, -69.328, -68.388, -67.266, -64.632, -61.807, -57.199,
                  -58.915, -53.151, -40.764, -44.265, -32.955, -34.846, -40.502,
                  -42.752, -40.326, -39.92,  -38.227, -36.425, -38.373, -37.989,
                  -41.008, -38.116, -36.407, -38.08,  -40.441, -43.285, -46.195};
        l.turb = {-72.246, -70.97,  -75.751, -73.714, -69.015, -65.003, -61.255,
                  -73.029, -66.669, -46.252, -45.81,  -37.195, -35.596, -40.199,
                  -40.475, -38.714, -38.339, -35.966, -33.368, -36.202, -33.614,
                  -37.045, -33.007, -33.397, -34.65,  -37.326, -38.162, -43.167};
        l.bloomMs = {3.0, 3.0, 3.0, 3.0, 3.0, 3.0,  3.0,  3.0, 3.0, 3.0, 3.0, 19.53, 3.0, 3.0,
                     3.0, 3.0, 3.0, 3.0, 3.0, 42.0, 42.0, 3.0, 3.0, 3.0, 3.0, 3.0,   3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0,   9.376, 9.6983, 7.7231, 5.2685, 9.0886, 8.2307, 7.1419, 9.11, 45.0,
                    45.0,   12.0,  12.0,   12.0,   12.556, 10.0,   10.0,   10.0,   10.0, 12.0,
                    26.807, 12.0,  10.0,   12.0,   12.0,   12.0,   12.0,   11.327};
        l.slowMs = {1143.3, 1423.2, 2721.5, 2126.2, 624.97, 482.79, 816.29, 1233.1, 475.55, 784.71,
                    602.16, 601.75, 396.7,  429.86, 531.13, 480.64, 476.01, 571.36, 444.24, 397.73,
                    467.17, 552.99, 495.66, 374.47, 349.13, 304.19, 270.37, 145.76};
        l.turbMs = {490.52, 542.34, 1366.5, 902.34, 300.9,  209.71, 370.32, 543.71, 266.31, 439.44,
                    292.96, 336.98, 209.28, 378.28, 399.31, 377.32, 367.75, 229.71, 185.28, 313.27,
                    187.19, 238.08, 190.04, 170.82, 262.14, 235.54, 95.297, 126.24};
        l.ild = {-0.52714, 3.8343,  5.6179,  5.6179,  2.2691,  -1.3821,  -1.3821,
                 -1.3821,  3.2189,  1.2555,  5.6179,  -1.3821, 3.3035,   -0.46316,
                 -1.3821,  4.7278,  1.9936,  -1.3821, 0.82371, -0.82175, -1.3821,
                 -1.3821,  0.14696, -0.4439, -1.3821, -1.3821, -1.2293,  -1.3821};
    }
}

void fittedPiece15(Kit& k) {
    Model& m = k.model[15];
    setPiece(m, 0, 28, 0.0, -47.655, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 28.333);
    setPart(m, 1, 0.0, 0.0, 0.0, 50.0);
    setPart(m, 2, 0.0, 0.0, 0.0, 143.33);
    setBand(m, 0, 0, 152.97, 4.0, 14.0, 776.44);
    setBand(m, 1, 0, 182.63, 4.0, 3.0, 570.35);
    setBand(m, 2, 0, 218.04, 4.0, 14.0, 220.28);
    setBand(m, 3, 0, 260.31, 4.0, 14.0, 756.57);
    setBand(m, 4, 0, 310.78, 4.0, 9.1, 799.14);
    setBand(m, 5, 0, 371.03, 4.0, 3.0, 293.92);
    setBand(m, 6, 0, 442.97, 4.0, 14.0, 704.37);
    setBand(m, 7, 0, 528.85, 4.0, 28.0, 480.73);
    setBand(m, 8, 0, 631.39, 4.0, 12.0, 497.47);
    setBand(m, 9, 1, 753.8, 4.0, 8.9278, 303.62);
    setBand(m, 10, 1, 899.95, 4.0, 3.858, 330.39);
    setBand(m, 11, 1, 1074.4, 4.0, 28.0, 350.26);
    setBand(m, 12, 1, 1282.7, 4.0, 28.0, 279.4);
    setBand(m, 13, 1, 1531.4, 4.0, 14.056, 265.55);
    setBand(m, 14, 1, 1828.4, 4.0, 22.835, 288.02);
    setBand(m, 15, 1, 2182.8, 4.0, 28.0, 298.85);
    setBand(m, 16, 1, 2606.0, 4.0, 28.0, 394.71);
    setBand(m, 17, 1, 3111.3, 4.0, 12.0, 358.14);
    setBand(m, 18, 1, 3714.5, 4.0, 12.0, 288.73);
    setBand(m, 19, 1, 4434.7, 4.0, 12.0, 285.89);
    setBand(m, 20, 2, 5294.5, 4.0, 12.0, 256.04);
    setBand(m, 21, 2, 6321.0, 4.0, 12.0, 298.17);
    setBand(m, 22, 2, 7546.5, 4.0, 12.0, 244.25);
    setBand(m, 23, 2, 9009.6, 4.0, 12.0, 183.28);
    setBand(m, 24, 2, 10756.0, 4.0, 8.0, 204.69);
    setBand(m, 25, 2, 12842.0, 4.0, 7.2541, 176.55);
    setBand(m, 26, 2, 15332.0, 4.0, 8.0, 156.16);
    setBand(m, 27, 2, 18304.0, 4.0, 8.0, 162.19);
    setSheet(m, 1200, 0.26, 116);
    setDraw(m, 0, 1200, 3.6);
}

void fittedStroke32(Kit& k) {
    Recipe& r = k.recipe[32];
    setRecipe(r, 15, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -0.74435, -27.0, 0.11025, 0.0, 40.0, 0.0, 66.595);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 37, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-120.0,  -49.037, -47.682, -58.706, -50.765, -41.006, -35.763,
                  -45.68,  -120.0,  -35.425, -26.28,  -120.0,  -19.432, -120.0,
                  -32.583, -120.0,  -34.251, -43.936, -32.636, -32.187, -30.412,
                  -120.0,  -120.0,  -18.565, -26.737, -33.349, -36.056, -43.807};
        l.slow = {-52.46,  -57.254, -61.047, -53.525, -53.896, -58.967, -42.808,
                  -51.682, -35.525, -31.417, -24.112, -17.324, -20.779, -32.542,
                  -30.586, -23.682, -30.551, -22.82,  -30.35,  -26.615, -28.762,
                  -29.812, -27.655, -30.683, -30.86,  -38.906, -41.987, -47.659};
        l.turb = {-55.112, -59.283, -63.324, -53.925, -55.455, -58.91,  -53.201,
                  -57.82,  -41.679, -36.0,   -27.288, -15.193, -20.225, -28.219,
                  -27.948, -23.165, -31.477, -22.261, -29.839, -27.327, -26.541,
                  -32.662, -27.559, -29.614, -30.686, -36.928, -42.075, -47.355};
        l.bloomMs = {4.0,  4.0, 4.0, 4.0,   4.0,   4.0,  4.0,   4.0,  21.42, 21.42,
                     4.0,  4.0, 4.0, 21.42, 21.42, 44.1, 21.42, 84.0, 21.42, 44.1,
                     44.1, 4.0, 4.0, 4.0,   4.0,   4.0,  4.0,   4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.0, 0.0, 0.0, 0.9,
                  0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0, 14.0, 14.0, 14.0,   14.0, 35.143, 10.118, 14.0, 12.0, 14.0,
                    14.0, 12.0, 14.0, 12.0,   14.0, 12.0,   14.0,   14.0, 14.0, 14.0,
                    14.0, 12.0, 12.0, 4.2546, 14.0, 32.659, 26.455, 45.0};
        l.slowMs = {4000.0, 870.07, 696.75, 215.5,  878.34, 438.97, 746.58, 543.06, 514.52, 154.43,
                    245.65, 293.28, 282.25, 340.36, 328.62, 305.07, 474.27, 351.21, 437.1,  347.04,
                    372.95, 354.99, 338.36, 352.47, 273.1,  230.84, 191.86, 167.25};
        l.turbMs = {1834.0, 422.94, 341.09, 95.739, 396.48, 191.69, 410.62, 298.68, 261.68, 78.957,
                    122.37, 140.55, 148.37, 158.18, 146.81, 132.89, 187.81, 129.62, 131.13, 130.39,
                    150.43, 181.22, 152.43, 181.17, 144.25, 126.96, 105.52, 91.985};
        l.ild = {3.7111, 3.7111, 3.7111, 3.7111, 3.7111, 9.1941, 3.7111, 3.7111, 3.9384, 3.7111,
                 3.7111, 3.8761, 3.7111, 3.7111, 4.7607, 3.7111, 3.7111, 8.4227, 6.1736, 5.5209,
                 4.6474, 3.7111, 4.5637, 3.7111, 3.7111, 4.7306, 5.6879, 5.0261};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -0.62037, -15.0, 0.11025, 0.0, 40.0, 0.0, 95.669);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 38, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-45.136, -47.93,  -120.0,  -120.0,  -45.983, -42.57,  -49.08,
                  -42.952, -120.0,  -27.648, -20.027, -21.913, -27.185, -20.484,
                  -24.094, -28.171, -120.0,  -42.067, -120.0,  -35.945, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-55.414, -58.422, -54.185, -35.284, -59.707, -59.905, -45.822,
                  -52.764, -39.529, -37.534, -35.507, -23.043, -27.352, -35.68,
                  -36.466, -35.247, -38.214, -28.951, -31.678, -29.327, -26.499,
                  -28.671, -23.604, -18.856, -21.45,  -26.228, -28.425, -35.855};
        l.turb = {-53.036, -55.42,  -50.897, -31.886, -56.263, -56.472, -49.861,
                  -58.084, -40.823, -36.928, -36.916, -20.262, -26.702, -29.447,
                  -29.742, -30.988, -33.72,  -25.807, -30.014, -32.793, -22.944,
                  -29.993, -21.24,  -16.662, -17.649, -21.194, -24.15,  -33.27};
        l.bloomMs = {21.42, 4.0,   4.0,   4.0,   4.0,   4.0,   4.0,   4.0,   4.0, 4.0,
                     4.0,   4.0,   4.0,   4.0,   4.0,   4.0,   4.0,   21.42, 4.0, 21.42,
                     21.42, 21.42, 21.42, 21.42, 21.42, 21.42, 21.42, 21.42};
        l.beta = {0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.9, 0.0, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9};
        l.fastMs = {14.0, 14.0,   12.0, 12.0,   14.0,   34.162, 39.391, 14.0, 12.0, 41.196,
                    14.0, 27.898, 14.0, 18.806, 24.878, 45.0,   12.0,   14.0, 12.0, 45.0,
                    12.0, 12.0,   12.0, 12.0,   12.0,   12.0,   12.0,   12.0};
        l.slowMs = {456.2,  324.37, 113.61, 27.741, 349.1,  488.15, 93.899, 158.49, 211.54, 188.35,
                    432.87, 267.59, 226.86, 234.33, 265.72, 337.57, 432.2,  303.94, 276.37, 239.77,
                    252.36, 301.48, 252.54, 213.82, 200.47, 175.1,  162.29, 180.91};
        l.turbMs = {180.61, 119.26, 38.196, 12.0,   114.77, 159.22, 47.138, 87.169, 94.404, 70.907,
                    161.69, 106.0,  114.9,  89.322, 84.919, 101.58, 129.66, 96.488, 94.483, 118.57,
                    77.965, 121.83, 80.852, 87.708, 66.749, 61.835, 51.833, 85.616};
        l.ild = {3.7111, 3.7111, 3.7111, 3.7111, 3.7111, 5.7024, 3.7111, 3.7111, 9.4542, 5.1905,
                 3.7111, 5.3343, 5.3451, 6.1175, 3.9504, 3.7111, 4.401,  7.9837, 5.155,  8.5986,
                 3.7784, 5.6839, 5.1008, 3.7111, 4.7862, 3.7111, 7.2413, 8.7364};
    }
}

void fittedPiece16(Kit& k) {
    Model& m = k.model[16];
    setPiece(m, 0, 28, 0.0, 42.264, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, 0.0, 0.0, 0.0, 28.333);
    setPart(m, 1, 0.0, 0.0, 0.0, 50.0);
    setPart(m, 2, 0.0, 0.0, 0.0, 143.33);
    setBand(m, 0, 0, 152.97, 4.0, 14.0, 15.0);
    setBand(m, 1, 0, 182.63, 4.0, 10.5, 15.0);
    setBand(m, 2, 0, 218.04, 4.0, 12.0, 15.0);
    setBand(m, 3, 0, 260.31, 4.0, 12.0, 15.0);
    setBand(m, 4, 0, 310.78, 4.0, 12.0, 34.384);
    setBand(m, 5, 0, 371.03, 4.0, 12.0, 600.0);
    setBand(m, 6, 0, 442.97, 4.0, 12.0, 15.0);
    setBand(m, 7, 0, 528.85, 4.0, 3.3696, 600.0);
    setBand(m, 8, 0, 631.39, 4.0, 6.5854, 1879.8);
    setBand(m, 9, 1, 753.8, 4.0, 11.179, 1301.2);
    setBand(m, 10, 1, 899.95, 4.0, 17.177, 843.65);
    setBand(m, 11, 1, 1074.4, 4.0, 17.006, 1032.8);
    setBand(m, 12, 1, 1282.7, 4.0, 6.9772, 1402.1);
    setBand(m, 13, 1, 1531.4, 4.0, 5.8454, 605.15);
    setBand(m, 14, 1, 1828.4, 4.0, 28.0, 523.57);
    setBand(m, 15, 1, 2182.8, 4.0, 28.0, 594.41);
    setBand(m, 16, 1, 2606.0, 4.0, 3.8396, 189.8);
    setBand(m, 17, 1, 3111.3, 4.0, 6.1318, 693.88);
    setBand(m, 18, 1, 3714.5, 4.0, 7.5878, 390.76);
    setBand(m, 19, 1, 4434.7, 4.0, 12.974, 421.23);
    setBand(m, 20, 2, 5294.5, 4.0, 20.149, 160.13);
    setBand(m, 21, 2, 6321.0, 4.0, 28.0, 224.99);
    setBand(m, 22, 2, 7546.5, 4.0, 28.0, 412.67);
    setBand(m, 23, 2, 9009.6, 4.0, 7.0419, 190.87);
    setBand(m, 24, 2, 10756.0, 4.0, 11.779, 124.48);
    setBand(m, 25, 2, 12842.0, 4.0, 12.0, 173.14);
    setBand(m, 26, 2, 15332.0, 4.0, 8.8253, 120.13);
    setBand(m, 27, 2, 18304.0, 4.0, 6.8848, 54.339);
    setSheet(m, 512, 0.26, 117);
    setDraw(m, 0, 512, 5.8);
}

void fittedStroke33(Kit& k) {
    Recipe& r = k.recipe[33];
    setRecipe(r, 16, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -0.18078, -15.0, 0.045, 0.0, 40.0, 0.0, 4.8653);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, 39, 0);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-61.902, -63.694, -49.4,   -47.667, -52.932, -49.687, -47.814,
                  -40.824, -33.645, -34.402, -27.396, -20.332, -22.016, -12.881,
                  -16.783, -26.727, -16.494, -21.893, -28.83,  -31.146, -25.105,
                  -30.1,   -25.046, -17.024, -25.723, -30.127, -32.876, -41.607};
        l.slow = {-59.519, -55.318, -66.342, -63.126, -59.389, -67.284, -54.111,
                  -71.843, -50.761, -58.704, -52.038, -41.415, -47.406, -30.512,
                  -21.194, -35.323, -34.638, -42.796, -42.613, -41.587, -31.142,
                  -37.669, -36.926, -33.995, -30.19,  -40.686, -43.544, -49.748};
        l.turb = {-64.158, -58.397, -66.706, -62.767, -62.861, -68.136, -66.929,
                  -86.686, -63.579, -72.84,  -66.758, -55.606, -61.96,  -43.33,
                  -34.012, -48.141, -44.151, -53.157, -52.46,  -54.405, -43.96,
                  -50.487, -40.968, -39.144, -39.324, -43.233, -49.092, -49.145};
        l.bloomMs = {3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0,
                     3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        l.fastMs = {12.0,   12.0,   4.2073, 3.9958, 12.0, 10.771, 12.0,   5.8676, 3.4718, 9.1147,
                    6.5484, 8.0283, 12.0,   5.6147, 12.0, 12.0,   12.0,   6.3106, 12.0,   14.939,
                    28.452, 12.0,   9.7884, 11.148, 45.0, 27.835, 28.098, 37.957};
        l.slowMs = {10.0,   10.0,   36.437, 21.375, 18.972, 222.42, 18.972, 2963.2, 41.189, 781.69,
                    1992.3, 959.1,  1504.9, 514.43, 530.19, 197.77, 264.64, 676.67, 469.68, 420.85,
                    413.02, 313.18, 210.22, 236.3,  109.79, 184.51, 175.33, 60.968};
        l.turbMs = {10.0,   10.0,   32.022, 18.81,  10.625, 124.56, 10.625, 1659.4, 23.066, 437.75,
                    1115.7, 502.56, 811.44, 214.65, 212.05, 68.847, 94.136, 223.19, 189.1,  153.78,
                    191.92, 131.77, 98.16,  111.9,  61.481, 103.32, 98.184, 53.652};
        l.ild = {-7.2403, -6.1223, -7.143,  -8.5162, -9.7436, -9.7436, -9.7436,
                 -2.7436, -4.2721, -5.0853, -7.918,  -2.7436, -4.5213, -2.7436,
                 -2.7436, -9.1992, -2.7436, -4.854,  -5.2967, -9.0736, -6.973,
                 -9.7436, -5.6022, -3.0136, -7.6217, -5.9135, -2.8268, -2.7436};
    }
}

void fittedPiece17(Kit& k) {
    Model& m = k.model[17];
    setPiece(m, 14, 14, 320.0, 33.139, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 18015.0, 352.36);
    setPart(m, 0, 5.2279, -1.9146, -0.17668, 28.333);
    setPart(m, 1, 0.87209, 8.5836, 0.74203, 50.0);
    setPart(m, 2, -13.269, -11.135, 0.96666, 143.33);
    setMode(m, 0, 161.13, 334.47, -1.6193, 0.0, 0.43257, 0.0, 0.3278);
    setMode(m, 1, 266.6, 577.87, 0.07001, 0.0, 1.8523, 0.0, 1.2459);
    setMode(m, 2, 287.11, 303.28, -0.033713, 0.0, 0.45949, 0.0, 1.7304);
    setMode(m, 3, 310.55, 291.94, 0.25334, 0.0, 1.8778, 0.0, 2.0411);
    setMode(m, 4, 436.52, 85.724, 1.0, 0.0, 1.7817, 0.0, 1.1274);
    setMode(m, 5, 457.03, 107.23, 2.5802, 0.0, 0.84166, 0.0, 0.6636);
    setMode(m, 6, 483.4, 159.21, -1.0679, 0.0, 1.5455, 0.0, 1.7521);
    setMode(m, 7, 512.7, 32.796, -0.90715, 0.0, 0.52776, 0.0, 0.45838);
    setMode(m, 8, 1028.3, 173.25, 0.58874, 0.0, 1.8992, 0.0, 0.36038);
    setMode(m, 9, 1347.7, 75.473, -1.5437, 0.0, 1.8809, 0.0, 0.57105);
    setMode(m, 10, 1719.7, 62.473, -1.1164, 0.0, 1.2374, 0.0, 1.7433);
    setMode(m, 11, 2572.3, 97.594, -2.03, 0.0, 0.23217, 0.0, 2.7585);
    setMode(m, 12, 3017.6, 190.87, -1.1408, 0.0, 0.23347, 0.0, 1.7112);
    setMode(m, 13, 3266.6, 29.813, -1.9812, 0.0, 0.60112, 0.0, 2.3393);
    setBand(m, 0, 1, 400.0, 3.2806, 12.006, 19.855);
    setBand(m, 1, 1, 525.82, 3.2806, 72.731, 103.9);
    setBand(m, 2, 1, 691.21, 3.2806, 3.2458, 9.5769);
    setBand(m, 3, 1, 908.62, 3.2806, 0.40008, 1304.5);
    setBand(m, 4, 1, 1194.4, 3.2806, 30.079, 268.76);
    setBand(m, 5, 1, 1570.1, 3.2806, 54.964, 82.211);
    setBand(m, 6, 1, 2064.0, 3.2806, 0.48372, 6.1123);
    setBand(m, 7, 1, 2713.2, 3.2806, 0.70044, 11.431);
    setBand(m, 8, 2, 3566.6, 3.2806, 7.9599, 19.156);
    setBand(m, 9, 2, 4688.5, 3.2806, 3.7784, 20.084);
    setBand(m, 10, 2, 6163.2, 3.2806, 4.4644, 15.124);
    setBand(m, 11, 2, 8101.8, 3.2806, 10.03, 14.337);
    setBand(m, 12, 2, 10650.0, 3.2806, 3.4472, 13.997);
    setBand(m, 13, 2, 14000.0, 3.2806, 3.8812, 6.748);
}

void fittedStroke34(Kit& k) {
    Recipe& r = k.recipe[34];
    setRecipe(r, 17, 3, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 20.0, -12.22, -6.0, 0.37031, 0.0, 40.0, 21.987, 52.75);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-39.351, -106.21, -70.728, -69.48,  -65.237, -44.911, -112.27,
                  0.28169, -27.611, -41.778, -45.202, -6.9756, -45.751, 4.1837};
        l.fast = {8.5278,  1.0742,  -89.493, -105.35, -13.363, -105.25, -90.154,
                  -91.143, -98.027, -105.26, -1.7312, -21.742, 3.6167,  -0.74035,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-110.51, -107.24, -87.215, -106.02, -32.139, -109.77, -94.421,
                  -91.155, -6.6696, -5.1767, -19.906, 2.0582,  2.9564,  -0.55106,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 60.0, -15.688, -6.0, 0.46042, 0.0, 40.0, 40.353, 2.8646);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-43.212, -78.093, -70.408, -63.208, -41.584, -22.261, -68.399,
                  11.58,   -15.301, -24.924, -2.6952, -25.731, -30.069, -17.297};
        l.fast = {-19.877, 9.1743, -96.769, -109.85, -114.09, -4.9392, -104.12,
                  -5.0797, 4.4296, -8.2562, 5.8386,  -65.756, -4.763,  -9.3703,
                  -120.0,  -120.0, -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0, -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {23.126, -7.2266, -104.0, -37.972, -19.266, -94.788, 10.984,
                  13.945, -13.054, 3.5026, -2.6793, 3.1711,  -10.067, -46.326,
                  -120.0, -120.0,  -120.0, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0, -120.0,  -120.0, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 104.0, -13.293, -6.0, 0.79067, 0.0, 40.0, 0.27986, 66.142);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-79.08, -77.52,  -86.123, -59.354, -23.333, -6.0263, -30.957,
                  10.756, -22.417, -36.96,  -4.4803, -15.783, -31.009, 5.5303};
        l.fast = {-117.97, -1.6345, -74.677, -100.22, -95.725, -95.291, -62.146,
                  14.748,  -2.2435, -4.638,  -5.5059, 3.5523,  -66.351, -6.1813,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {19.947,  -3.5202, -95.021, -111.66, -112.48, -94.32,  -81.75,
                  -97.745, -10.391, -114.47, -37.463, -17.679, -80.398, -97.086,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedBody0(Kit& k) {
    Body& b = k.body[0];
    b.modes = 30;
    b.hz = {360.05,  595.59,  197.39,  2290.6,  3423.8,  3815.4,  3917.1,  4933.8,
            4999.1,  5386.3,  5946.2,  5996.7,  7197.1,  7735.1,  7821.8,  8549.8,
            8699.7,  10117.0, 10168.0, 10248.0, 10472.0, 11110.0, 11781.0, 12256.0,
            12457.0, 12960.0, 13587.0, 14167.0, 14880.0, 15601.0};
    b.ms = {88.989, 92.524, 47.978, 21.443, 15.596, 32.747, 26.603, 34.71,  30.124, 25.48,
            40.503, 63.462, 37.724, 19.824, 22.465, 29.295, 35.794, 22.263, 23.042, 26.932,
            22.379, 25.813, 32.34,  20.019, 16.586, 27.36,  23.276, 16.821, 15.0,   18.175};
    b.riseMs = {1.5,    1.5,  9.1635, 6.0518, 30.0,   30.0, 30.0,   30.0,   30.0,   30.0,
                1.5,    1.5,  3.5303, 12.747, 3.5303, 30.0, 8.3088, 8.3088, 1.5,    3.5303,
                12.747, 30.0, 1.5,    19.555, 30.0,   30.0, 30.0,   19.555, 19.555, 8.3088};
    b.level = {-44.791, -49.84,  -36.647, -32.85,  -19.649, -32.032, -28.304, -28.196,
               -32.844, -33.99,  -37.574, -32.846, -33.728, -22.368, -28.706, -24.092,
               -29.4,   -23.642, -26.564, -32.804, -29.148, -29.948, -31.1,   -25.24,
               -14.147, -25.802, -22.396, -17.682, -15.222, -20.61};
    b.side = {0.65657, 0.42852, 0.66761, 0.73132, 0.61062, 0.56662, 0.52703, 0.66294,
              0.40566, 0.83206, 0.46073, 0.58764, 0.78053, 0.71175, 0.31877, 0.8167,
              0.74622, 0.68482, 0.49847, 0.39934, 0.37817, 0.59591, 0.70323, 0.37434,
              0.55334, 0.69915, 0.52652, 0.61486, 0.67119, 0.71161};
    b.turn = {0.18133,  -0.76716, -0.027987, -0.39852, 0.066597, -0.3192, 0.034941,   -0.013495,
              -0.63843, -0.37309, -0.069366, -0.40114, -0.99117, 0.14279, -0.10868,   0.78977,
              -0.33758, -0.22213, -0.46759,  0.71897,  0.30477,  0.27196, 0.00027838, 0.29238,
              -0.21182, 0.18817,  0.20934,   -0.18368, 0.18077,  0.057505};
}

void fittedBody1(Kit& k) {
    Body& b = k.body[1];
    b.modes = 16;
    b.hz = {261.03, 2702.2, 3396.9, 3815.4,  4238.1,  4937.8,  5289.3,  5946.2,
            8549.8, 8681.8, 9354.6, 10084.0, 10168.0, 10266.0, 12457.0, 13513.0};
    b.ms = {56.606, 26.736, 26.404, 24.133, 18.906, 29.037, 22.01, 27.718,
            32.477, 31.513, 23.26,  27.241, 25.805, 21.331, 16.77, 15.57};
    b.riseMs = {1.5,    8.039,  30.622, 30.622, 30.622, 30.622, 12.935, 30.622,
                30.622, 30.622, 30.622, 30.622, 5.4638, 30.622, 30.622, 30.622};
    b.level = {-38.208, -29.12,  -21.415, -12.737, -16.587, -17.637, -21.559, -19.754,
               -19.389, -17.707, -18.531, -16.538, -22.657, -14.932, -6.6559, -2.9313};
    b.side = {0.71928, 0.86035, 0.58568, 0.6742, 0.63755, 0.61877, 0.76748, 0.78283,
              0.81956, 0.91439, 1.0423,  0.5463, 0.63098, 0.89391, 0.58518, 0.61115};
    b.turn = {0.059284, -0.18406, 0.072166, -0.060148, 0.24573, -0.28261, -0.45952, -0.25175,
              0.56827,  0.86954,  0.20343,  -0.060439, 0.10276, 0.021939, -0.30294, 0.30032};
}

void fittedBody2(Kit& k) {
    Body& b = k.body[2];
    b.modes = 48;
    b.hz = {150.02,  255.36,  274.16,  312.8,   539.76,  649.93,  864.19,  955.83, 1197.5, 1246.4,
            1306.2,  1336.0,  1375.1,  1451.4,  1567.9,  1628.9,  1821.2,  1876.9, 1961.2, 2020.0,
            2163.7,  2251.6,  2301.9,  2349.6,  3455.0,  3842.2,  4333.4,  4937.8, 5956.5, 5996.7,
            6130.7,  8133.8,  8352.7,  8590.2,  8681.8,  9171.0,  9267.7,  9378.8, 9667.0, 10123.0,
            11781.0, 12457.0, 12883.0, 13019.0, 13513.0, 14222.0, 14806.0, 15601.0};
    b.ms = {971.24, 271.97, 250.0,  165.01, 157.16, 58.062, 167.92, 198.44, 74.643, 48.434,
            99.403, 99.156, 330.61, 106.32, 255.39, 180.89, 171.52, 143.05, 88.461, 172.65,
            126.49, 263.03, 172.22, 250.0,  40.894, 86.339, 57.154, 81.533, 65.909, 56.099,
            34.303, 41.392, 47.986, 36.45,  58.176, 61.661, 59.213, 42.942, 44.402, 50.145,
            55.0,   74.777, 43.779, 42.739, 45.258, 36.331, 32.731, 43.972};
    b.riseMs = {120.0,  85.5,   2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    2.0,
                85.5,   2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    2.0,
                2.0,    85.5,   2.0,    2.0,    34.219, 55.015, 55.015, 1.5,    7.0233, 19.657,
                19.657, 55.015, 55.015, 55.015, 32.885, 4.1982, 19.657, 55.015, 19.657, 1.5,
                11.75,  55.015, 32.885, 55.015, 1.5,    19.657, 55.015, 19.657};
    b.level = {-77.221, -70.757, -57.434, -61.183, -52.334, -43.115, -44.249, -57.426,
               -46.875, -38.796, -49.65,  -34.408, -48.559, -55.736, -53.643, -59.412,
               -61.017, -45.456, -43.46,  -63.792, -56.702, -72.108, -51.379, -56.288,
               -21.936, -29.633, -24.533, -28.446, -25.027, -20.16,  -20.564, -21.256,
               -23.975, -14.384, -26.707, -29.77,  -29.052, -15.496, -22.34,  -23.627,
               -27.549, -26.701, -24.223, -22.577, -27.439, -19.734, -14.689, -24.644};
    b.side = {0.70077, 0.68289, 0.7034,  1.1356,  0.0,     0.49341, 0.49341, 0.57326,
              0.94893, 0.62208, 0.51814, 0.65052, 0.49341, 0.49341, 0.49341, 1.5708,
              1.0503,  0.80662, 0.56879, 0.93548, 1.1018,  0.89967, 0.49727, 1.5708,
              0.71474, 0.56513, 0.73941, 0.70599, 0.83422, 0.59196, 0.5231,  0.70026,
              0.33882, 0.79947, 0.50283, 0.66119, 0.59044, 0.77272, 0.75553, 0.61928,
              0.72608, 0.61894, 0.49461, 0.45047, 0.55348, 0.69313, 0.69235, 0.64546};
    b.turn = {0.0018538, 0.17923,  0.1298,    -0.53906, -0.18733,  -1.1132,   -0.40635,  0.31636,
              -0.14549,  -1.2303,  -0.59075,  -0.74887, -0.90536,  0.1192,    -0.29415,  0.6698,
              2.9994,    0.15487,  -0.58953,  -0.20244, -1.4364,   -2.3638,   -2.8854,   -0.016031,
              0.022654,  0.097984, -0.33762,  -0.13347, 0.38142,   -0.098995, 0.21242,   -0.006969,
              -0.19116,  -0.36898, 0.5678,    0.19809,  -0.074342, -0.22581,  0.26361,   -0.40743,
              0.1625,    -0.21122, -0.022499, -0.20624, 0.10931,   -0.059008, -0.099443, 0.076164};
}

void fittedBody3(Kit& k) {
    Body& b = k.body[3];
    b.modes = 48;
    b.hz = {150.02,  184.81,  234.13,  261.03,  360.05,  562.21,  649.93,  864.19,
            1197.5,  1712.4,  2301.9,  1336.0,  2759.3,  3396.9,  3815.4,  3842.2,
            3927.1,  4300.5,  4316.4,  4951.7,  5834.6,  5982.4,  6298.8,  6368.6,
            6596.8,  7234.6,  7311.7,  7821.8,  7878.5,  8352.7,  8590.2,  8638.8,
            8699.7,  9171.0,  9291.0,  9823.1,  10140.0, 10472.0, 11049.0, 11692.0,
            11819.0, 12315.0, 12477.0, 13019.0, 13550.0, 14064.0, 14201.0, 14806.0};
    b.ms = {5000.0, 77.46,  140.88, 134.83, 122.11, 250.0,  40.0,   51.879, 235.3,  92.841,
            149.26, 46.69,  44.651, 55.299, 53.436, 35.347, 50.783, 56.082, 43.25,  57.83,
            42.544, 76.47,  47.527, 63.854, 49.353, 52.46,  48.522, 61.073, 47.157, 59.546,
            58.325, 53.757, 64.483, 48.046, 70.035, 42.165, 24.854, 58.938, 52.715, 46.043,
            46.309, 34.111, 50.694, 39.771, 36.072, 40.565, 38.781, 38.542};
    b.riseMs = {120.0,  2.0,    85.5,   2.0,    2.0,    85.5,   2.0,    2.0,    2.0,    2.0,
                2.0,    17.541, 41.961, 41.961, 41.961, 41.961, 41.961, 27.13,  41.961, 19.831,
                41.961, 41.961, 41.961, 4.4293, 41.961, 41.961, 41.961, 3.045,  13.633, 3.045,
                28.847, 3.045,  41.961, 13.633, 3.045,  13.633, 41.961, 13.633, 41.961, 41.961,
                41.961, 41.961, 41.961, 41.961, 9.3722, 28.847, 41.961, 41.961};
    b.level = {-92.775, -42.454, -53.279, -44.747, -43.256, -54.966, -36.359, -31.92,
               -67.28,  -41.642, -42.921, -25.092, -19.309, -24.813, -20.603, -15.642,
               -23.219, -26.709, -21.491, -24.766, -21.419, -22.768, -20.435, -30.802,
               -22.277, -22.891, -24.379, -29.3,   -22.518, -26.939, -24.757, -28.091,
               -23.684, -22.797, -31.028, -18.712, -5.6164, -26.732, -22.463, -16.737,
               -17.423, -15.98,  -18.1,   -15.555, -15.82,  -17.848, -12.24,  -13.975};
    b.side = {0.73449, 0.62226, 0.69866, 0.73808, 0.49341, 0.61966, 0.49341, 0.5092,
              1.5708,  0.65367, 1.003,   0.70397, 0.708,   0.67818, 0.67945, 0.46939,
              0.48082, 0.53473, 0.54368, 0.80018, 0.33814, 0.59972, 0.6459,  0.82326,
              0.77506, 0.76763, 0.71688, 0.5184,  0.73467, 0.27603, 0.64061, 0.78104,
              0.41713, 0.71069, 0.67824, 0.5824,  0.66957, 0.50402, 0.61894, 0.54263,
              0.64982, 0.74959, 0.55729, 0.4675,  0.60292, 0.64402, 0.65025, 0.73595};
    b.turn = {0.070771,  0.07052,   0.35824,   -0.15066, -0.53098,  0.10331,   -0.12474,  -0.5183,
              -0.085258, -0.049282, -0.13554,  -1.0178,  -0.069489, 0.025509,  -0.29928,  0.1809,
              0.63842,   0.83714,   0.7655,    -0.22888, -1.6699,   -0.31422,  -0.12758,  -0.29648,
              0.48552,   0.040995,  -0.50392,  0.43664,  -0.045517, -0.2931,   -0.091178, 0.17174,
              0.13764,   0.18644,   -0.10097,  0.34775,  -0.4001,   0.4565,    -0.54622,  -0.17684,
              -0.21716,  0.13259,   -0.094018, 0.083244, 0.018504,  -0.052923, -0.066807, -0.14983};
}

void fittedBody4(Kit& k) {
    Body& b = k.body[4];
    b.modes = 48;
    b.hz = {150.02, 249.85,  272.34,  312.8,   448.99,  472.98,  865.69,  1018.8, 1338.3, 1375.1,
            1528.6, 1563.4,  1628.9,  1676.2,  1780.0,  1876.9,  1950.0,  1982.2, 2020.0, 2061.4,
            2134.8, 2201.2,  2287.4,  2355.8,  3444.5,  3802.8,  3910.0,  4300.5, 4851.1, 4933.8,
            4962.6, 5946.2,  5996.7,  6130.7,  7197.1,  8346.4,  8549.8,  8590.2, 9267.7, 9348.1,
            9401.1, 10117.0, 11482.0, 11871.0, 12457.0, 12883.0, 13072.0, 13513.0};
    b.ms = {1072.9, 124.05, 153.7,  135.34, 139.79, 117.51, 145.26, 489.0,  147.88, 356.15,
            90.928, 471.41, 127.41, 54.155, 57.163, 430.81, 64.092, 66.225, 359.61, 50.5,
            142.98, 145.15, 143.62, 140.94, 39.318, 101.56, 87.832, 49.263, 84.709, 83.639,
            74.55,  56.879, 67.494, 58.22,  34.916, 65.744, 77.518, 62.396, 121.59, 82.402,
            62.434, 67.655, 37.855, 71.468, 75.239, 48.803, 46.015, 53.757};
    b.riseMs = {120.0,  2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    120.0,  2.0,    2.0,
                2.0,    2.0,    2.0,    2.0,    2.0,    85.5,   2.0,    2.0,    85.5,   2.0,
                2.0,    2.0,    2.0,    2.0,    90.214, 1.74,   90.214, 51.323, 90.214, 27.986,
                90.214, 27.986, 27.986, 90.214, 90.214, 90.214, 27.986, 27.986, 50.247, 50.247,
                27.986, 90.214, 90.214, 8.6816, 1.5,    90.214, 90.214, 90.214};
    b.level = {-80.895, -64.503, -58.296, -58.901, -50.328, -53.116, -46.628, -78.243,
               -44.473, -52.367, -47.202, -53.167, -53.183, -40.112, -47.275, -80.444,
               -48.604, -50.603, -73.103, -40.271, -50.925, -52.093, -44.816, -53.238,
               -15.418, -38.755, -34.239, -26.675, -31.434, -35.8,   -30.986, -28.496,
               -29.681, -27.806, -12.542, -28.623, -33.899, -27.873, -38.246, -35.758,
               -30.354, -26.159, -15.65,  -36.211, -38.218, -23.754, -19.383, -21.568};
    b.side = {0.78615, 1.5708,  0.74461, 0.50172, 0.90079, 0.0,     0.49341, 0.89925,
              0.67786, 0.49341, 0.78883, 0.49341, 1.5708,  0.49341, 0.58119, 1.5708,
              0.56562, 0.49341, 0.49341, 0.58549, 1.1356,  0.49341, 0.72751, 0.0,
              0.59735, 0.70891, 0.69615, 0.52128, 0.70506, 0.68697, 0.8067,  0.52955,
              0.53775, 0.60877, 0.41409, 0.49172, 0.82295, 0.50456, 0.52927, 1.2861,
              0.62917, 0.44814, 0.49803, 0.67944, 0.65842, 0.41907, 0.67087, 0.71211};
    b.turn = {-0.0077328, 0.37725,    0.030919,  -0.063321, 2.4455,   -1.0515,   -0.37928, -1.1958,
              -1.1617,    -1.1193,    0.81155,   1.3123,    0.12032,  0.0039842, 0.18331,  -0.20075,
              -0.52993,   0.29555,    0.38885,   -0.15933,  -0.92765, -2.9315,   0.031067, 2.4242,
              0.5073,     -0.47272,   -0.11293,  0.60457,   0.20104,  -0.28358,  -0.30203, -0.9673,
              -0.0049606, -0.0093004, -0.59001,  -0.72532,  0.51739,  -0.42676,  -0.14238, -1.568,
              0.8747,     -0.17869,   -0.089802, 0.50331,   -0.64496, 0.35514,   -0.12404, 0.33581};
}

void fittedBody5(Kit& k) {
    Body& b = k.body[5];
    b.modes = 48;
    b.hz = {150.02,  865.69,  1018.8,  1338.3,  1375.1,  1399.4,  1526.9,  1563.4, 1676.2,  1796.3,
            1876.9,  2057.4,  2111.6,  2163.7,  2287.4,  3214.6,  3293.0,  3455.0, 3815.4,  3842.2,
            3906.3,  4289.0,  4316.4,  4583.1,  4642.0,  4851.1,  4933.8,  4988.8, 5020.8,  7197.1,
            7508.8,  7826.8,  7908.3,  8590.2,  8699.7,  9267.7,  9667.0,  9975.4, 10123.0, 11482.0,
            11692.0, 11819.0, 12457.0, 13072.0, 13277.0, 13491.0, 14064.0, 15537.0};
    b.ms = {250.0,  361.69, 133.33, 135.63, 150.28, 134.68, 104.69, 573.25, 141.78, 130.95,
            124.17, 378.62, 126.88, 61.859, 206.36, 115.6,  63.413, 84.257, 115.33, 121.42,
            70.51,  70.153, 91.043, 83.335, 146.12, 115.15, 67.702, 72.958, 54.524, 67.351,
            83.288, 44.831, 65.352, 72.742, 77.491, 146.91, 46.883, 64.239, 75.368, 65.46,
            53.147, 63.972, 58.533, 55.681, 56.12,  63.324, 56.601, 47.361};
    b.riseMs = {2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    85.5,   2.0,    2.0,    2.0,
                2.0,    2.0,    2.0,    2.0,    2.0,    20.614, 101.37, 20.614, 2.465,  35.055,
                20.614, 101.37, 2.465,  59.612, 2.465,  1.5,    101.37, 101.37, 101.37, 101.37,
                101.37, 101.37, 101.37, 101.37, 101.37, 1.5,    101.37, 55.528, 9.1265, 101.37,
                55.528, 16.661, 101.37, 30.417, 101.37, 16.661, 16.661, 101.37};
    b.level = {-51.542, -47.267, -46.553, -32.009, -43.037, -51.445, -37.072, -45.141,
               -39.734, -43.318, -36.751, -45.483, -49.919, -30.888, -46.871, -33.822,
               -20.0,   -27.131, -38.376, -28.769, -20.957, -21.58,  -30.597, -29.367,
               -36.666, -32.778, -12.246, -23.291, -18.681, -19.893, -23.717, -12.282,
               -22.793, -18.015, -20.852, -36.97,  -11.996, -21.903, -26.088, -23.026,
               -16.919, -23.775, -19.37,  -22.431, -15.593, -25.611, -24.296, -16.019};
    b.side = {0.62162, 0.49341, 0.0,     0.56838, 0.68907, 1.5708,  0.89741, 0.9895,
              0.49341, 0.5352,  0.56597, 0.75605, 1.1356,  0.49341, 0.0,     0.4992,
              0.55358, 0.69681, 0.72103, 0.55549, 0.53722, 0.26735, 0.66298, 0.73021,
              0.57746, 0.60795, 0.65413, 0.61861, 0.0,     0.53471, 0.60618, 0.57051,
              0.64332, 0.53124, 0.7346,  0.46819, 0.83718, 0.53845, 0.4245,  0.51212,
              0.50645, 0.65449, 0.63199, 0.6205,  0.69735, 0.70505, 0.59438, 0.59696};
    b.turn = {-0.013713, 0.1379,   -0.53433,  -0.93501,  -1.2293,   2.9157,    0.69676,   0.29347,
              -0.41646,  -0.38485, 0.58501,   -0.27415,  0.63839,   -0.85254,  -0.015531, 0.17828,
              0.058018,  0.029768, -0.63023,  0.087274,  0.19886,   -0.094296, 0.34593,   -0.068386,
              -0.59347,  -0.19537, -0.042687, -0.20517,  -1.1381,   -0.46086,  -0.096369, 0.39946,
              0.12283,   -0.15831, 0.065558,  0.033189,  0.26941,   0.034855,  -0.17341,  -0.097968,
              -0.18578,  0.078746, -0.34902,  -0.076989, -0.077539, -0.50052,  -0.029179, -0.20221};
}

void fittedBody6(Kit& k) {
    Body& b = k.body[6];
    b.modes = 48;
    b.hz = {157.53,  184.81,  302.0,   367.4,   445.45,  872.92,  903.32,  1195.3,
            1336.0,  1391.2,  1451.4,  1571.4,  1855.9,  2140.6,  2287.4,  2373.0,
            3455.0,  3906.3,  4333.4,  4839.4,  5015.8,  5956.5,  6348.4,  7197.1,
            7698.4,  7908.3,  8155.4,  8346.4,  8549.8,  8605.3,  8699.7,  9171.0,
            9348.1,  9911.7,  9975.4,  10123.0, 10472.0, 11081.0, 11315.0, 11652.0,
            11871.0, 12024.0, 12457.0, 12885.0, 13072.0, 13491.0, 13892.0, 14201.0};
    b.ms = {325.56, 250.0,  171.02, 135.74, 161.72, 116.23, 122.94, 223.33, 132.73, 182.85,
            244.6,  130.67, 549.0,  181.05, 133.15, 190.17, 117.34, 104.06, 48.84,  82.135,
            84.23,  91.986, 90.09,  74.915, 54.549, 50.788, 93.115, 93.054, 85.535, 99.12,
            97.025, 60.266, 77.07,  82.013, 76.141, 102.71, 69.532, 83.164, 91.537, 76.244,
            66.763, 85.884, 69.439, 75.111, 103.04, 82.634, 53.003, 59.344};
    b.riseMs = {2.0,    85.5,   2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    2.0,
                2.0,    2.0,    2.0,    2.0,    2.0,    85.5,   1.9817, 47.755, 81.161, 47.755,
                45.892, 81.161, 45.892, 81.161, 81.161, 81.161, 81.161, 81.161, 81.161, 8.2969,
                81.161, 81.161, 14.673, 81.161, 81.161, 8.2969, 81.161, 1.5,    45.892, 81.161,
                8.2969, 81.161, 81.161, 45.892, 81.161, 45.892, 81.161, 45.892};
    b.level = {-61.268, -47.139, -47.949, -49.527, -45.226, -42.57,  -41.321, -63.633,
               -32.857, -54.065, -52.647, -46.154, -67.176, -53.16,  -45.377, -47.065,
               -35.318, -30.091, -19.818, -29.434, -28.056, -25.393, -31.184, -24.478,
               -22.431, -20.421, -29.114, -29.457, -28.804, -31.74,  -30.8,   -22.543,
               -29.971, -28.005, -26.857, -31.668, -26.362, -32.189, -31.197, -26.224,
               -28.096, -29.471, -26.87,  -31.103, -36.067, -32.338, -23.138, -24.779};
    b.side = {0.69094, 0.62199, 0.70438, 0.72021, 0.49341, 0.49341, 0.49341, 0.0,
              0.51207, 0.49341, 0.88764, 0.49341, 1.5708,  0.91593, 0.57031, 0.87966,
              0.63822, 0.53508, 0.7611,  0.6807,  0.34893, 0.91816, 0.69876, 0.70804,
              1.0069,  0.60594, 0.69718, 0.6724,  0.88669, 0.7027,  0.75303, 0.43494,
              0.65224, 0.36726, 0.6409,  0.4883,  0.60831, 0.57988, 0.45533, 0.52141,
              0.60821, 0.69196, 0.75108, 0.74083, 0.6643,  0.57936, 0.57834, 0.70071};
    b.turn = {-0.077915, 0.042216, -0.022574, -0.42675, -0.55637,  -0.22492,  0.39335,   -0.61546,
              -1.2068,   1.487,    0.0037982, 1.5539,   1.1994,    -0.067492, -0.77366,  -0.81414,
              0.24479,   0.028139, -0.58549,  0.080357, -0.27445,  -0.034502, 0.1749,    -0.49009,
              -0.40626,  -0.32302, -0.18237,  -0.56134, 0.37636,   -0.29431,  -0.66211,  -0.21561,
              0.015943,  0.32308,  -0.028209, -0.24261, 0.89215,   0.29227,   0.0021659, -0.16631,
              0.036378,  -0.15373, -0.16008,  0.35972,  -0.048495, -0.27148,  0.13495,   -0.044872};
}

void fittedBody7(Kit& k) {
    Body& b = k.body[7];
    b.modes = 48;
    b.hz = {178.23,  903.32,  1338.3,  1522.6,  1563.4,  1780.0,  1825.8,  1904.6,
            1957.9,  2057.4,  2134.8,  2169.0,  3214.6,  3396.9,  3444.5,  3831.0,
            3906.3,  4316.4,  4839.4,  4933.8,  5015.8,  5410.7,  5818.4,  5956.5,
            5996.7,  6368.6,  7211.0,  7716.6,  7908.3,  8346.4,  8699.7,  9267.7,
            9823.1,  10123.0, 11049.0, 11156.0, 11482.0, 11692.0, 11871.0, 12315.0,
            12477.0, 12960.0, 13113.0, 13550.0, 14118.0, 14201.0, 14517.0, 14806.0};
    b.ms = {182.45, 110.78, 69.241, 147.61, 492.2,  211.43, 403.28, 130.92, 256.03, 292.89,
            310.53, 273.58, 139.38, 101.38, 114.75, 102.36, 93.521, 95.878, 119.36, 130.39,
            123.61, 86.785, 89.221, 141.35, 118.04, 185.61, 100.39, 91.609, 77.877, 101.88,
            94.717, 111.36, 116.27, 117.55, 76.526, 121.06, 93.766, 100.83, 103.14, 76.819,
            78.431, 79.211, 83.796, 92.247, 70.11,  93.546, 79.985, 75.959};
    b.riseMs = {2.0,    85.5,   2.0,    2.0,    2.0,    2.0,    120.0,  85.5,   2.0,    2.0,
                85.5,   85.5,   71.318, 106.11, 106.11, 106.11, 47.933, 106.11, 21.652, 106.11,
                57.747, 106.11, 106.11, 106.11, 106.11, 106.11, 106.11, 57.747, 106.11, 106.11,
                106.11, 106.11, 57.747, 57.747, 106.11, 31.426, 106.11, 57.747, 106.11, 106.11,
                106.11, 106.11, 106.11, 106.11, 106.11, 106.11, 106.11, 106.11};
    b.level = {-42.475, -24.9,   -38.328, -43.376, -53.421, -37.402, -49.905, -26.751,
               -38.093, -45.562, -47.325, -38.435, -29.725, -24.376, -24.321, -20.273,
               -22.566, -18.706, -28.051, -22.049, -29.637, -21.422, -21.099, -23.394,
               -20.93,  -29.783, -21.514, -24.574, -18.682, -20.541, -21.035, -23.486,
               -22.723, -23.036, -18.309, -28.166, -23.447, -23.936, -23.217, -17.728,
               -18.088, -18.254, -19.291, -23.149, -16.864, -22.786, -20.681, -17.687};
    b.side = {0.64848, 0.516,   0.49341, 0.73989, 1.5708,  0.50131, 0.49341, 0.73886,
              0.8117,  0.49341, 0.94607, 0.49341, 0.44479, 0.56866, 0.4445,  0.61483,
              0.75048, 0.5868,  0.65183, 0.70729, 0.22293, 0.79703, 0.92187, 0.67984,
              0.55233, 0.2892,  0.89843, 0.65145, 0.60817, 0.47973, 0.77121, 0.56717,
              0.6472,  0.4475,  0.61378, 0.8407,  0.54898, 0.3618,  0.64694, 0.59718,
              0.61455, 0.4034,  0.67149, 0.52123, 0.45933, 0.68194, 0.7534,  0.70514};
    b.turn = {0.060852, 0.062815, -1.1277,   0.34012,  1.3488,   0.064963, 0.050243,  -0.17168,
              0.074062, -0.28981, 0.0069001, -0.45451, 0.017193, 0.15773,  0.39335,   -0.19925,
              -0.15352, 0.48266,  0.087161,  -0.12622, -0.34887, -0.52865, -1.5067,   -0.04698,
              0.05335,  0.19601,  0.63973,   -0.63435, 0.27997,  -0.28246, -0.021659, 0.094044,
              0.51175,  -0.26557, 0.060827,  0.16471,  -0.23156, 0.11196,  0.53129,   0.1144,
              -0.16752, -0.12713, -0.04437,  0.013666, -0.37713, -0.16096, 0.025728,  -0.011623};
}

void fittedBody8(Kit& k) {
    Body& b = k.body[8];
    b.modes = 48;
    b.hz = {146.91,  166.45,  272.34,  326.75,  345.42,  462.98,  616.79,  637.02, 874.4,  912.25,
            1175.8,  1338.3,  1375.1,  1409.3,  1528.6,  1561.3,  1654.4,  1792.8, 1940.6, 2061.4,
            2140.6,  2188.6,  2287.4,  2359.7,  3439.0,  3788.5,  3906.3,  4316.4, 4839.4, 5020.8,
            5956.5,  6458.1,  7171.3,  7508.8,  7793.6,  7878.5,  8155.4,  8605.3, 8699.7, 9267.7,
            10140.0, 11081.0, 11692.0, 11819.0, 12110.0, 12477.0, 12883.0, 13892.0};
    b.ms = {299.19, 327.2,  66.951, 115.42, 237.65, 149.19, 135.18, 112.46, 372.88, 352.91,
            523.92, 174.79, 64.242, 159.56, 363.09, 137.83, 326.2,  304.91, 168.85, 137.95,
            397.99, 341.63, 150.44, 128.79, 80.227, 130.67, 151.28, 105.26, 122.21, 108.2,
            188.94, 145.76, 105.5,  84.247, 91.522, 86.739, 103.51, 97.015, 125.28, 173.58,
            147.25, 96.468, 93.943, 76.607, 96.347, 84.424, 74.681, 75.211};
    b.riseMs = {2.0,    2.0,    2.0,    85.5,   2.0,    2.0,    2.0,    2.0,    2.0,    2.0,
                85.5,   2.0,    2.0,    2.0,    2.0,    2.0,    2.0,    85.5,   2.0,    2.0,
                2.0,    2.0,    2.0,    2.0,    68.273, 125.85, 3.2075, 68.273, 1.74,   125.85,
                125.85, 125.85, 125.85, 125.85, 125.85, 66.841, 18.854, 2.8243, 125.85, 66.841,
                125.85, 66.841, 125.85, 125.85, 35.499, 125.85, 125.85, 125.85};
    b.level = {-52.878, -59.73,  -36.562, -36.607, -53.882, -36.925, -38.118, -37.662,
               -56.69,  -50.576, -56.76,  -28.915, -31.48,  -45.076, -54.511, -39.74,
               -49.739, -48.355, -37.503, -42.719, -49.097, -53.084, -42.4,   -38.662,
               -25.35,  -30.396, -33.246, -27.708, -27.859, -26.721, -29.485, -31.874,
               -24.964, -22.76,  -24.111, -26.267, -31.944, -30.156, -30.249, -34.302,
               -29.992, -29.637, -27.2,   -22.193, -30.921, -23.231, -20.275, -22.665};
    b.side = {0.71681, 0.77582, 0.71462, 0.81837, 0.49341, 0.68849, 0.49341, 0.49341,
              0.0,     0.85845, 0.49341, 0.49341, 0.49341, 0.49341, 0.50393, 1.0692,
              0.0,     0.49341, 0.75135, 0.49341, 1.1356,  0.0,     0.96722, 0.93712,
              0.64233, 0.54991, 0.61533, 0.50491, 0.68534, 0.63422, 0.61473, 0.64427,
              0.64208, 0.62745, 0.48601, 0.93847, 0.62273, 0.9762,  0.83772, 0.52144,
              0.75386, 0.59509, 0.61251, 0.52416, 0.45628, 0.73066, 0.63455, 0.65525};
    b.turn = {-0.070878, 0.079687, 0.16604,  -0.23637,  -1.8485,   -0.94565,  -0.29985, -0.21948,
              -1.01,     -0.27133, -0.27553, -1.1209,   -0.6814,   0.21703,   1.6936,   0.85778,
              1.0477,    0.080326, 0.19397,  -0.47944,  -0.56114,  0.12535,   0.20473,  -2.5073,
              0.13843,   0.014702, -0.22945, 0.26121,   -0.042517, 0.031233,  -0.10465, -0.0086461,
              -0.15529,  -0.29559, -0.25958, 0.22303,   0.0053484, -0.15333,  0.16893,  0.27781,
              -0.091735, 0.29381,  -0.267,   0.0080113, -0.43591,  -0.096225, 0.50977,  -0.060306};
}

void fittedBody9(Kit& k) {
    Body& b = k.body[9];
    b.modes = 48;
    b.hz = {172.16,  281.51,  462.98,  621.38,  893.92,  926.36,  1338.3,  1384.9, 1554.2, 1678.2,
            1908.1,  1964.7,  2061.4,  2169.0,  3439.0,  3831.0,  3917.1,  4145.3, 4198.9, 4309.1,
            4596.0,  4663.3,  4839.4,  4951.7,  4999.1,  5956.5,  5996.7,  6263.1, 6596.8, 7171.3,
            7508.8,  7821.8,  7878.5,  8081.9,  8549.8,  8605.3,  9291.0,  9378.8, 9823.1, 10117.0,
            11156.0, 11652.0, 12457.0, 13072.0, 13301.0, 13626.0, 14201.0, 14806.0};
    b.ms = {310.37, 614.71, 293.22, 220.6,  430.91, 160.95, 381.47, 179.89, 160.82, 162.34,
            240.9,  153.46, 159.98, 234.97, 97.988, 168.8,  155.18, 158.87, 190.37, 179.8,
            176.82, 176.03, 190.73, 105.46, 196.92, 195.22, 197.87, 164.46, 100.43, 151.88,
            185.85, 146.96, 122.69, 157.88, 165.03, 167.92, 146.31, 161.33, 188.27, 119.83,
            157.4,  122.37, 124.26, 126.91, 117.96, 130.32, 127.94, 96.615};
    b.riseMs = {2.0,    2.0,    85.5,   2.0,    2.0,    120.0,  2.0,    2.0,    2.0,    85.5,
                85.5,   2.0,    2.0,    2.0,    139.43, 139.43, 139.43, 139.43, 139.43, 82.938,
                139.43, 139.43, 139.43, 139.43, 139.43, 139.43, 139.43, 139.43, 139.43, 139.43,
                139.43, 139.43, 139.43, 139.43, 139.43, 10.463, 19.99,  38.195, 139.43, 139.43,
                139.43, 139.43, 139.43, 72.977, 139.43, 72.977, 139.43, 139.43};
    b.level = {-45.303, -48.057, -33.724, -31.188, -39.839, -29.337, -37.532, -43.034,
               -30.627, -20.812, -33.504, -26.801, -38.647, -42.229, -14.468, -25.538,
               -23.422, -26.995, -28.341, -24.894, -26.93,  -29.239, -27.06,  -22.229,
               -28.479, -27.615, -31.084, -28.062, -19.362, -21.505, -28.562, -26.884,
               -16.796, -28.85,  -25.306, -33.09,  -30.594, -31.069, -30.173, -12.441,
               -28.058, -20.912, -24.96,  -27.751, -23.098, -26.91,  -23.96,  -20.131};
    b.side = {0.62132, 0.53455, 0.58674, 0.49341, 0.49341, 0.51446, 0.49341, 0.0,
              1.1356,  0.49341, 0.60312, 0.73482, 0.49341, 0.49341, 0.58621, 0.78623,
              0.46858, 0.67344, 0.6024,  0.54538, 0.8598,  0.85506, 0.63187, 0.61039,
              0.6671,  0.70303, 0.51644, 0.53413, 0.57116, 0.58781, 0.66399, 0.54647,
              0.90339, 0.99781, 0.80255, 0.60695, 0.42501, 0.79296, 0.76324, 0.48674,
              0.68337, 0.45986, 0.67697, 0.69515, 0.54594, 0.64793, 0.6985,  0.56318};
    b.turn = {0.059696, 0.70828,  0.2263,   0.015744,  0.66283,  0.25459,  -0.94653,  -1.5279,
              0.80347,  -0.39797, 0.042751, -0.25706,  0.79201,  -0.83491, 0.34491,   -0.27951,
              0.30482,  0.058239, -0.17437, 0.4912,    -0.20001, 0.26715,  0.19918,   0.16477,
              -0.77742, -0.1972,  0.1667,   0.94969,   -0.02156, -0.26769, -0.28036,  0.39088,
              0.38827,  0.3277,   0.49572,  0.28331,   0.49213,  0.062955, 0.46946,   -0.19074,
              0.32964,  -0.4582,  -0.21522, -0.033047, -0.21264, -0.2199,  -0.023912, -0.15164};
}

void fittedBody10(Kit& k) {
    Body& b = k.body[10];
    b.modes = 24;
    b.hz = {281.51, 335.04, 466.54, 504.53, 604.58, 637.02, 703.27, 726.48,
            872.92, 969.67, 1029.3, 1061.3, 1183.9, 1209.4, 1338.3, 1520.1,
            1561.3, 1678.2, 1783.4, 1869.7, 1957.9, 2142.8, 2287.4, 2346.2};
    b.ms = {461.53, 386.39, 110.23, 272.7,  348.21, 143.35, 250.0,  216.47,
            412.44, 324.44, 265.77, 288.86, 373.87, 141.62, 333.28, 289.33,
            256.52, 191.22, 161.82, 257.22, 264.26, 636.68, 303.45, 224.06};
    b.riseMs = {2.0, 2.0,  2.0, 2.0, 85.5, 2.0,  120.0, 85.5, 2.0,  2.0, 2.0, 85.5,
                2.0, 85.5, 2.0, 2.0, 2.0,  85.5, 85.5,  2.0,  85.5, 2.0, 2.0, 2.0};
    b.level = {-55.071, -49.473, -36.903, -41.533, -51.168, -33.666, -48.391, -45.712,
               -44.949, -47.631, -45.615, -47.734, -57.317, -46.186, -35.207, -49.048,
               -44.359, -28.696, -35.6,   -45.194, -40.182, -51.998, -42.651, -37.267};
    b.side = {0.79721, 0.69076, 0.49341, 0.89703, 0.49341, 0.49341, 1.1283,  0.84329,
              0.49341, 0.53385, 0.49341, 1.1356,  0.49341, 0.84407, 0.49341, 0.57154,
              1.5708,  0.49341, 0.61475, 0.49341, 1.0072,  1.5708,  1.068,   0.63663};
    b.turn = {0.17885,  -0.20303,   -0.65162, -0.79277, 0.0305,  -0.22102, -0.4366,  -0.38925,
              -0.71283, -0.0047685, -0.12836, -1.3327,  0.91667, -0.2186,  -0.87794, 0.36726,
              -0.01749, -0.04279,   0.20031,  0.39912,  0.24641, 0.34159,  0.81791,  -2.1451};
}

void fittedBody11(Kit& k) {
    Body& b = k.body[11];
    b.modes = 21;
    b.hz = {281.51, 464.1,  491.19, 604.58, 638.16, 726.48, 750.61, 1025.2, 1155.0, 1181.6, 1339.6,
            1384.9, 1526.9, 1549.8, 1681.6, 1758.8, 1867.9, 1905.0, 1957.9, 2040.4, 2169.0};
    b.ms = {258.88, 462.5, 398.71, 334.16, 460.81, 315.11, 373.37, 346.28, 310.31, 278.39, 306.79,
            175.72, 319.8, 462.97, 296.54, 294.72, 353.82, 276.63, 256.54, 393.72, 372.68};
    b.riseMs = {2.0, 2.0, 2.0,  2.0, 2.0,   2.0, 2.0, 2.0, 2.0, 2.0, 85.5,
                2.0, 2.0, 85.5, 2.0, 120.0, 2.0, 2.0, 2.0, 2.0, 2.0};
    b.level = {-43.49,  -36.835, -39.566, -40.026, -40.779, -48.533, -50.638,
               -49.091, -43.138, -47.725, -23.491, -29.883, -44.157, -39.016,
               -28.043, -38.94,  -40.026, -33.001, -31.631, -38.255, -43.472};
    b.side = {0.63008, 0.72809, 0.85485, 0.49341, 0.49341, 1.1356,  0.49341,
              0.55898, 0.89797, 0.0,     0.51603, 0.49341, 0.72817, 1.1356,
              0.49341, 0.74443, 0.49341, 0.65733, 0.77059, 0.50122, 0.49341};
    b.turn = {0.2352,    -0.28287, -0.063733, -0.66708, -0.30878, -0.39413, -0.29936,
              -0.057175, -0.75051, 2.8702,    -0.91478, -1.5125,  0.97451,  0.66434,
              0.09292,   0.065158, -0.72481,  0.30735,  0.10967,  0.15324,  -0.29789};
}

void fittedBody12(Kit& k) {
    Body& b = k.body[12];
    b.modes = 24;
    b.hz = {379.38, 399.6,  466.54, 499.81, 625.18, 865.69, 967.5,  1025.2,
            1060.5, 1338.3, 1369.5, 1510.4, 1539.2, 1568.3, 1678.2, 1783.4,
            1829.0, 1867.9, 1908.1, 1961.2, 2061.4, 2142.8, 2306.1, 2359.7};
    b.ms = {796.39, 759.86, 1280.9, 495.55, 442.46, 923.87, 1078.0, 1127.2,
            534.16, 294.92, 781.06, 615.23, 704.21, 642.63, 939.65, 611.96,
            713.96, 718.71, 630.68, 602.29, 891.15, 976.55, 713.65, 1342.3};
    b.riseMs = {2.0, 120.0, 120.0, 85.5, 2.0,  2.0, 2.0, 2.0, 2.0, 2.0,  2.0,  120.0,
                2.0, 2.0,   2.0,   85.5, 85.5, 2.0, 2.0, 2.0, 2.0, 85.5, 85.5, 2.0};
    b.level = {-39.4,   -36.501, -39.918, -29.976, -29.892, -43.293, -46.731, -42.353,
               -41.329, -24.021, -42.364, -43.168, -43.642, -44.297, -34.77,  -35.893,
               -44.616, -50.703, -42.005, -34.359, -46.731, -43.725, -42.257, -47.607};
    b.side = {0.62852, 0.972,   0.62216, 0.84926, 0.49341, 0.66565, 0.5863,  0.49341,
              1.0842,  0.49341, 0.0,     0.79094, 1.1356,  1.0474,  0.49341, 0.61102,
              0.56438, 0.49341, 1.0445,  0.80751, 0.8254,  0.75282, 0.89422, 0.49341};
    b.turn = {0.27912,  0.13371, -0.67802, -0.52502, -0.18816, -0.6278,  1.6484,    -0.40258,
              -0.98313, -1.6042, -0.75476, 1.0452,   0.091733, 2.3979,   -0.082721, 0.22618,
              0.35651,  0.22728, 0.48534,  -0.5678,  -1.5486,  -0.34047, -0.70205,  -1.89};
}

void fittedBody13(Kit& k) {
    Body& b = k.body[13];
    b.modes = 24;
    b.hz = {399.6,  499.81, 633.56, 726.48, 967.5,  1008.3, 1060.5, 1209.4,
            1330.2, 1382.5, 1510.4, 1539.2, 1568.3, 1621.5, 1678.2, 1783.4,
            1829.0, 1867.9, 1904.6, 1961.2, 2140.6, 2188.6, 2266.0, 2306.1};
    b.ms = {946.72, 1089.7, 534.98, 1224.1, 649.16, 770.91, 920.99, 1573.2,
            593.78, 1030.6, 750.31, 620.02, 1028.0, 672.86, 659.48, 1078.2,
            1047.8, 1558.9, 798.06, 1126.2, 1157.0, 2032.5, 680.0,  1759.2};
    b.riseMs = {2.0, 2.0, 2.0,   2.0, 2.0, 2.0,  2.0, 120.0, 2.0,  2.0, 85.5, 85.5,
                2.0, 2.0, 120.0, 2.0, 2.0, 85.5, 2.0, 2.0,   85.5, 2.0, 85.5, 120.0};
    b.level = {-37.328, -30.624, -27.577, -50.3,   -38.32,  -38.762, -42.428, -48.619,
               -26.893, -29.912, -40.971, -37.548, -40.084, -40.383, -33.105, -31.726,
               -47.652, -45.008, -35.804, -37.039, -39.377, -44.792, -42.8,   -46.525};
    b.side = {0.86478, 0.81595, 0.49341, 1.0327,  0.0,    0.49341, 0.89816, 0.75493,
              0.56518, 0.49341, 0.87105, 1.5708,  1.131,  0.49341, 0.49341, 0.53953,
              0.0,     0.49341, 0.701,   0.80687, 1.1003, 0.74496, 0.55162, 1.0726};
    b.turn = {-1.6076, -0.56465, -0.24513, 0.62642,  0.45263, -0.069054, -1.4404,   -0.17529,
              -1.6663, 0.74725,  0.90078,  -2.3338,  1.3076,  2.6804,    -0.38838,  0.12491,
              0.49623, 0.4039,   0.79981,  -0.79792, -1.2639, -0.28137,  -0.029444, -0.66828};
}

void fittedBody14(Kit& k) {
    Body& b = k.body[14];
    b.modes = 24;
    b.hz = {399.6,  451.35, 483.89, 604.58, 625.18, 701.12, 874.4,  1025.2,
            1060.5, 1150.6, 1336.0, 1369.5, 1510.4, 1567.9, 1621.5, 1678.2,
            1783.4, 1867.9, 1904.6, 1961.2, 2061.4, 2169.0, 2290.6, 2334.4};
    b.ms = {1334.1, 786.24, 1877.4, 1042.9, 1167.2, 1184.7, 694.02, 5000.0,
            1533.2, 2293.3, 660.27, 696.05, 985.91, 1343.7, 635.11, 1213.2,
            2196.3, 591.57, 1126.3, 1021.5, 1804.0, 1347.9, 2046.8, 1306.6};
    b.riseMs = {2.0, 2.0, 2.0, 2.0, 2.0, 2.0,   85.5, 2.0,  2.0, 85.5, 2.0, 2.0,
                2.0, 2.0, 2.0, 2.0, 2.0, 120.0, 2.0,  85.5, 2.0, 2.0,  2.0, 2.0};
    b.level = {-43.618, -27.025, -38.845, -46.798, -38.297, -50.923, -40.984, -49.815,
               -45.4,   -51.02,  -30.738, -28.595, -47.585, -47.627, -53.174, -45.185,
               -40.722, -44.144, -43.453, -41.563, -50.907, -53.339, -50.674, -48.358};
    b.side = {0.73547, 0.68354, 0.61814, 0.49341, 0.49341, 1.1356, 0.62142, 0.0,
              0.89703, 0.83078, 0.49341, 0.59172, 0.82112, 1.1356, 0.49341, 0.49341,
              0.52741, 0.49341, 0.71691, 0.83544, 0.80388, 0.0,    0.53505, 1.1144};
    b.turn = {0.28195,  -0.17872, -0.15358, -1.4119,  -0.078232, 0.75237,  -0.51836, -0.72928,
              -0.95316, -0.41532, -1.5403,  -0.55576, 0.60899,   -0.40706, -2.8456,  -0.74996,
              0.38447,  0.59193,  0.43833,  -0.862,   -0.241,    -0.89075, 1.4849,   0.74411};
}

void fittedBody15(Kit& k) {
    Body& b = k.body[15];
    b.modes = 24;
    b.hz = {374.15, 398.2,  445.45, 485.83, 529.13, 633.56, 1025.2, 1060.5,
            1080.1, 1232.1, 1336.0, 1382.5, 1526.9, 1549.8, 1621.5, 1681.6,
            1783.4, 1829.0, 1882.9, 1961.2, 2061.4, 2111.6, 2169.0, 2346.2};
    b.ms = {988.94, 914.4,  522.04, 2428.1, 704.79, 1300.9, 1311.0, 874.15,
            3841.1, 5000.0, 919.64, 546.03, 1175.2, 770.55, 825.89, 1106.5,
            556.38, 1674.7, 1609.2, 1190.6, 3216.1, 656.85, 1018.3, 5000.0};
    b.riseMs = {85.5,  120.0, 2.0,   120.0, 85.5,  2.0,  85.5, 120.0, 120.0, 2.0,   2.0,   2.0,
                120.0, 120.0, 120.0, 85.5,  120.0, 85.5, 2.0,  85.5,  2.0,   120.0, 120.0, 2.0};
    b.level = {-41.063, -35.104, -18.639, -31.57,  -30.543, -30.214, -33.842, -33.966,
               -49.893, -43.247, -29.295, -28.419, -41.25,  -31.264, -39.533, -40.585,
               -23.966, -45.086, -42.921, -35.636, -49.615, -35.731, -40.312, -42.047};
    b.side = {0.49341, 0.83491, 0.63891, 0.695,   0.70374, 0.49341, 0.49978, 0.94314,
              0.61967, 0.55213, 0.7846,  0.5348,  0.49341, 1.1356,  0.5539,  0.49341,
              0.51869, 0.58935, 0.49341, 0.78373, 0.49341, 0.69672, 0.49341, 0.88959};
    b.turn = {-0.266,   0.079573, -0.21294, -0.2603, -0.065542, -0.21017, -0.23556, -1.0253,
              -0.61297, -0.10782, -1.3283,  -1.6419, -0.30991,  0.91924,  2.9743,   -0.55101,
              0.32422,  0.53393,  0.14814,  -1.4181, 0.20721,   -0.35812, -0.12469, 2.6614};
}

void fittedBody16(Kit& k) {
    Body& b = k.body[16];
    b.modes = 24;
    b.hz = {398.2,  448.99, 492.47, 513.12, 531.25, 603.18, 625.18, 679.97,
            750.61, 869.81, 932.15, 1025.2, 1060.5, 1080.1, 1181.6, 1232.1,
            1336.0, 1357.4, 1382.5, 1526.9, 1568.3, 1667.5, 1701.7, 1783.4};
    b.ms = {1123.7, 1180.8, 701.59, 512.25, 5000.0, 3020.4, 1796.7, 1035.3,
            678.97, 2892.6, 1865.6, 1499.2, 708.05, 1327.2, 1294.4, 2153.7,
            1251.4, 763.22, 750.38, 1445.7, 4395.4, 1086.3, 5000.0, 1082.9};
    b.riseMs = {120.0, 85.5, 2.0,  85.5, 2.0,  2.0, 85.5, 2.0, 85.5, 85.5, 2.0, 2.0,
                85.5,  2.0,  85.5, 85.5, 85.5, 2.0, 2.0,  2.0, 2.0,  85.5, 2.0, 2.0};
    b.level = {-47.002, -30.535, -31.515, -30.207, -48.296, -39.29,  -27.941, -49.142,
               -47.421, -49.584, -49.374, -39.508, -39.811, -48.469, -54.553, -60.531,
               -44.109, -30.108, -33.985, -49.342, -48.944, -48.426, -51.953, -42.579};
    b.side = {0.82968, 0.68959, 0.70122, 0.56657, 0.54888, 0.49341, 0.49341, 1.1356,
              0.89419, 0.67548, 0.49341, 0.49341, 1.0263,  0.68855, 0.54566, 0.49341,
              0.83395, 0.49341, 0.80761, 0.61611, 1.1356,  0.89166, 0.94405, 0.62991};
    b.turn = {0.074103, -0.17564,  -0.029175, -1.063,   -0.65776, -1.1895,  -0.19048, 0.11413,
              -0.63322, -0.68891,  -0.46372,  0.075142, -1.2343,  -0.70174, -0.37766, -0.21462,
              -1.8948,  -0.078341, 0.32621,   -0.43212, -0.58225, -0.64529, 0.3733,   0.12984};
}

void fittedBody17(Kit& k) {
    Body& b = k.body[17];
    b.modes = 24;
    b.hz = {398.2,  448.99, 482.25, 513.12, 536.39, 603.18, 625.18, 679.97,
            701.12, 726.48, 750.61, 850.56, 1025.2, 1060.5, 1080.1, 1181.6,
            1336.0, 1369.5, 1391.2, 1510.4, 1539.2, 1567.9, 1667.5, 1783.4};
    b.ms = {5000.0, 5000.0, 1242.2, 700.66, 3577.3, 1356.3, 1033.9, 5000.0,
            1023.6, 1731.9, 576.33, 2481.0, 882.69, 852.48, 1995.4, 3029.1,
            726.31, 2029.2, 773.93, 5000.0, 1113.8, 1005.1, 1071.8, 1247.1};
    b.riseMs = {120.0, 2.0, 85.5, 2.0,  2.0, 120.0, 2.0, 2.0, 2.0, 120.0, 120.0, 85.5,
                85.5,  2.0, 2.0,  85.5, 2.0, 2.0,   2.0, 2.0, 2.0, 120.0, 120.0, 2.0};
    b.level = {-45.85,  -28.536, -34.294, -28.234, -40.723, -49.459, -35.109, -54.441,
               -42.578, -51.462, -45.161, -50.532, -36.605, -40.929, -50.745, -49.937,
               -33.932, -36.527, -34.703, -45.659, -41.701, -45.491, -45.072, -39.628};
    b.side = {0.80532, 0.61387, 0.57497, 0.75208, 0.56276, 0.49341, 0.49341, 1.1356,
              0.96323, 0.93257, 0.9995,  0.57825, 0.49341, 0.97427, 0.58684, 0.49341,
              0.49341, 1.5708,  0.58417, 0.82632, 1.1356,  1.0856,  0.54908, 0.49341};
    b.turn = {0.093516, -0.10619, -0.36453, -0.35939,  -0.41156, -1.3767,  -0.29486, 0.091181,
              -0.30496, -0.11487, -0.75148, 0.0071041, -0.37618, -1.2251,  -0.73331, -0.48504,
              -1.7167,  0.51176,  -1.7529,  0.95312,   -0.27036, -0.86796, -0.99361, 0.045693};
}

void fittedBody18(Kit& k) {
    Body& b = k.body[18];
    b.modes = 24;
    b.hz = {374.15, 398.2,  452.91, 499.81, 529.13, 603.18, 625.18, 658.67,
            699.91, 726.48, 876.19, 932.15, 1025.2, 1060.5, 1179.1, 1336.0,
            1377.7, 1399.4, 1436.3, 1526.9, 1567.9, 1667.5, 1701.7, 1783.4};
    b.ms = {650.02, 5000.0, 1247.0, 843.82, 5000.0, 3108.7, 839.23, 5000.0,
            1062.9, 1098.8, 1897.6, 1207.1, 648.8,  1627.3, 2242.7, 1265.3,
            1101.8, 2655.3, 594.71, 1431.5, 1473.5, 992.48, 2427.1, 826.1};
    b.riseMs = {2.0,  2.0,   2.0,   2.0,   85.5,  2.0,   2.0, 2.0, 2.0, 120.0, 2.0, 2.0,
                85.5, 120.0, 120.0, 120.0, 120.0, 120.0, 2.0, 2.0, 2.0, 120.0, 2.0, 85.5};
    b.level = {-39.959, -49.081, -20.144, -20.896, -41.163, -42.441, -25.659, -50.803,
               -42.939, -49.834, -41.705, -47.425, -25.173, -39.714, -48.695, -30.993,
               -31.162, -50.21,  -39.257, -38.222, -37.085, -32.445, -45.647, -26.598};
    b.side = {0.61595, 0.9607,  0.76455, 0.81263, 0.0,     0.49341, 0.49341, 0.49341,
              0.94572, 0.77054, 1.1135,  1.1356,  0.49341, 1.1217,  0.57612, 0.79564,
              0.70973, 0.53796, 1.0152,  0.49341, 1.1356,  0.69206, 0.49341, 0.50513};
    b.turn = {-0.43878,  0.083704, 0.025412, -0.33253,  -0.76933, -0.50802, -0.28962, 0.48077,
              -0.021026, 0.52478,  -1.9598,  1.0857,    0.043808, -0.8767,  -0.15042, -1.8417,
              -1.2837,   -1.725,   -0.29068, 0.0052657, -0.22341, -0.90773, 2.1811,   0.66169};
}

void fittedBody20(Kit& k) {
    Body& b = k.body[20];
    b.modes = 24;
    b.hz = {374.15, 485.83, 529.13, 603.18, 865.69, 977.97, 1029.3, 1080.1,
            1150.6, 1181.6, 1207.5, 1232.1, 1330.2, 1382.5, 1510.4, 1568.3,
            1607.5, 1701.7, 1758.8, 1799.1, 1829.0, 1867.9, 1908.1, 1961.2};
    b.ms = {366.03, 462.99, 1578.9, 1138.3, 786.83, 5000.0, 655.77, 3270.8,
            514.49, 334.65, 4885.3, 1040.1, 985.43, 566.85, 761.77, 1492.9,
            1742.3, 1890.2, 312.36, 553.43, 1138.3, 677.25, 2001.3, 1078.3};
    b.riseMs = {2.0, 120.0, 2.0, 85.5, 2.0,   2.0,   2.0,  2.0, 2.0, 2.0,  85.5, 2.0,
                2.0, 85.5,  2.0, 2.0,  120.0, 120.0, 85.5, 2.0, 2.0, 85.5, 85.5, 2.0};
    b.level = {-48.618, -32.525, -39.571, -47.844, -43.881, -68.397, -45.473, -57.026,
               -54.715, -48.574, -66.187, -53.128, -35.064, -37.421, -48.9,   -44.314,
               -62.571, -49.911, -39.011, -42.249, -49.89,  -47.187, -42.678, -37.737};
    b.side = {0.69895, 0.61048, 0.81505, 0.49341, 0.49341, 0.0,     0.49341, 0.71918,
              0.64636, 0.49341, 1.5708,  0.84675, 0.60512, 0.49341, 0.72383, 1.1356,
              1.094,   0.62293, 0.49341, 0.49341, 0.50096, 0.49341, 0.54411, 0.76903};
    b.turn = {0.17362,  -0.20465, -0.50529, -0.9023,   -0.38458, 0.8968,   -0.17189, 0.63413,
              -0.18993, 0.097637, -0.89363, -0.098418, -0.63526, -0.43707, 0.082089, 1.0324,
              -0.36663, 0.61454,  0.035423, 0.15215,   0.082909, 0.81835,  0.68445,  -0.041259};
}

void fittedBody21(Kit& k) {
    Body& b = k.body[21];
    b.modes = 48;
    b.hz = {149.94, 257.91, 321.65, 356.24, 390.89, 460.15, 479.18, 503.05, 554.81, 576.26,
            603.0,  633.65, 652.43, 726.24, 745.22, 820.54, 841.83, 876.48, 910.27, 945.4,
            997.57, 1105.3, 1236.9, 1302.6, 1343.4, 1376.5, 1444.3, 1537.7, 1570.2, 1686.9,
            1898.0, 2004.2, 2035.9, 2139.2, 2301.0, 2491.3, 2534.9, 2576.3, 2695.3, 2832.1,
            2969.8, 3227.4, 3320.3, 3390.8, 3491.1, 3628.0, 3720.6, 3798.4};
    b.ms = {5000.0, 1479.0, 1359.7, 1839.2, 2424.4, 1922.5, 2444.5, 2402.2, 1605.2, 3121.2,
            1086.7, 1295.2, 755.02, 5000.0, 4313.1, 517.83, 1777.0, 952.61, 643.0,  657.79,
            2287.2, 2247.5, 1604.9, 789.23, 1437.9, 1025.4, 3784.3, 5000.0, 1726.0, 1557.3,
            2874.4, 2577.3, 2041.7, 1946.6, 2173.6, 1728.1, 534.5,  916.88, 846.03, 1833.5,
            1796.1, 1801.9, 553.82, 506.64, 918.18, 930.83, 1537.9, 1249.1};
    b.riseMs = {120.0, 2.0, 120.0, 2.0, 85.5, 2.0, 85.5, 2.0, 2.0,   2.0, 85.5, 2.0,
                2.0,   2.0, 2.0,   2.0, 2.0,  2.0, 85.5, 2.0, 2.0,   2.0, 2.0,  2.0,
                120.0, 2.0, 2.0,   2.0, 85.5, 2.0, 2.0,  2.0, 120.0, 2.0, 2.0,  2.0,
                2.0,   2.0, 120.0, 2.0, 85.5, 2.0, 2.0,  2.0, 2.0,   2.0, 85.5, 2.0};
    b.level = {-65.034, -62.018, -60.089, -43.972, -40.917, -48.617, -44.608, -61.081,
               -51.309, -52.7,   -46.065, -40.48,  -41.748, -74.365, -69.996, -53.404,
               -37.94,  -44.774, -48.522, -48.12,  -59.637, -66.795, -43.811, -50.312,
               -51.459, -54.683, -57.676, -69.07,  -56.095, -50.267, -57.78,  -60.713,
               -61.921, -59.223, -45.532, -42.398, -44.739, -41.972, -44.878, -65.329,
               -55.088, -59.783, -45.673, -46.501, -40.664, -42.934, -52.559, -44.6};
    b.side = {0.79732, 1.1556,  0.78289, 0.6926,  0.96119, 0.87618, 1.1556,  0.53704,
              1.1124,  1.0999,  1.0998,  0.51591, 0.53873, 1.5708,  1.5708,  0.89511,
              0.51591, 0.56291, 0.89775, 0.51591, 0.64285, 0.0,     0.66788, 1.1556,
              1.0263,  1.1556,  0.85147, 1.1556,  0.61356, 1.0748,  1.1556,  0.71465,
              0.51591, 0.51591, 0.51591, 0.65953, 0.51591, 0.51591, 0.87398, 0.91862,
              1.1425,  1.144,   0.93128, 0.87935, 1.1211,  1.1556,  0.76481, 0.6691};
    b.turn = {0.19229,  0.41453,  1.8945,   1.5864,  2.1091,  -1.3796, 3.0192,   0.26275,
              3.0819,   1.1887,   -3.1187,  1.7519,  2.4675,  1.4356,  2.448,    -2.6508,
              0.22761,  -2.6042,  -2.1295,  2.9347,  2.3189,  0.2594,  1.3053,   -1.8999,
              -0.16428, -1.7971,  -0.15594, 1.0455,  -2.2398, -2.399,  2.7099,   1.8783,
              1.4577,   -1.0385,  0.32697,  -1.669,  2.9802,  -1.9727, -0.32543, -1.8297,
              -0.3568,  -0.65196, -2.1344,  -2.1346, -1.442,  3.0051,  0.6315,   0.95873};
}

void fittedBody22(Kit& k) {
    Body& b = k.body[22];
    b.modes = 48;
    b.hz = {321.65, 356.24, 390.89, 424.86, 460.15, 479.18, 501.07, 556.14, 576.26, 594.69,
            633.65, 652.43, 726.24, 745.22, 820.54, 841.83, 876.48, 910.27, 945.4,  997.57,
            1242.0, 1302.6, 1343.4, 1372.5, 1444.3, 1570.2, 1686.9, 1719.0, 1890.8, 1926.7,
            2004.2, 2139.2, 2280.3, 2315.3, 2491.3, 2534.9, 2588.5, 2695.3, 2832.1, 2938.9,
            2999.3, 3187.9, 3329.7, 3421.0, 3491.1, 3628.0, 3720.6, 3798.4};
    b.ms = {747.2,  1456.1, 1143.7, 556.29, 604.19, 1599.1, 646.73, 1372.9, 1729.7, 1480.7,
            1146.7, 1183.5, 2630.6, 2113.1, 995.01, 1461.6, 867.3,  804.9,  417.41, 2928.6,
            1607.8, 945.49, 1394.4, 735.78, 2018.9, 1091.1, 2001.8, 1564.7, 1070.9, 1276.8,
            1142.8, 1650.1, 872.59, 840.7,  3044.0, 842.02, 891.09, 1132.7, 2204.1, 1872.8,
            1056.3, 1168.7, 704.28, 1408.8, 1009.3, 931.29, 1700.3, 1258.5};
    b.riseMs = {2.0, 2.0,   85.5, 85.5, 2.0, 2.0,   2.0,   120.0, 2.0, 2.0, 2.0,   2.0,
                2.0, 2.0,   2.0,  2.0,  2.0, 2.0,   120.0, 2.0,   2.0, 2.0, 120.0, 2.0,
                2.0, 120.0, 2.0,  2.0,  2.0, 120.0, 120.0, 2.0,   2.0, 2.0, 120.0, 2.0,
                2.0, 2.0,   2.0,  2.0,  2.0, 2.0,   85.5,  120.0, 2.0, 2.0, 85.5,  2.0};
    b.level = {-56.409, -39.965, -39.972, -60.131, -46.35,  -56.349, -53.803, -60.825,
               -57.136, -55.769, -44.02,  -45.854, -68.252, -74.357, -56.577, -41.733,
               -49.026, -55.814, -40.65,  -63.597, -49.588, -48.26,  -51.961, -48.306,
               -54.438, -51.52,  -50.991, -58.385, -58.489, -56.617, -61.672, -59.741,
               -57.909, -56.278, -56.507, -43.229, -41.135, -51.739, -67.13,  -55.545,
               -54.157, -60.101, -49.316, -51.734, -48.491, -47.035, -49.271, -48.266};
    b.side = {0.82026, 0.80858, 1.0226,  0.51591, 0.81189, 0.62338, 1.1197,  0.80925,
              1.5708,  0.7315,  0.51591, 0.6518,  1.0026,  0.66477, 1.0444,  0.90296,
              1.0518,  1.0505,  1.0322,  1.0297,  0.92238, 0.96601, 0.99915, 1.1556,
              0.72776, 0.9155,  0.93381, 0.51591, 0.95163, 1.1556,  0.51591, 0.51591,
              0.74634, 0.0,     0.51591, 0.65675, 0.51591, 0.83011, 0.0,     0.51591,
              0.51591, 0.73446, 0.73104, 0.57891, 1.1556,  1.0417,  0.70291, 0.55925};
    b.turn = {1.8963,   1.8851,  2.3787,  1.3877,   2.7365,  -2.1187,  2.8614,  -2.1602,
              -0.52808, 2.5168,  1.782,   2.4196,   0.22249, -0.22609, 1.2772,  -1.6744,
              2.779,    -2.5295, 0.13421, 1.7563,   1.5591,  -2.0271,  0.29482, -2.7805,
              -0.51386, 2.8114,  -2.6147, -1.5547,  2.5161,  0.53802,  1.7669,  -0.64029,
              1.4941,   1.6465,  -1.9636, 3.0864,   2.1361,  0.20246,  -2.0615, 0.1272,
              -0.52313, -2.3503, -1.5311, -0.92345, -1.6969, 2.8665,   1.0399,  0.97836};
}

void fittedBody23(Kit& k) {
    Body& b = k.body[23];
    b.modes = 48;
    b.hz = {149.94, 356.24, 388.95, 424.86, 450.03, 470.13, 495.94, 556.14, 603.0,  633.65,
            652.43, 841.83, 882.78, 910.27, 932.85, 997.57, 1105.3, 1236.9, 1307.4, 1361.0,
            1444.3, 1570.2, 1686.9, 1719.0, 1858.8, 1894.5, 1926.7, 2024.2, 2139.2, 2301.0,
            2491.3, 2534.9, 2576.3, 2695.3, 2832.1, 2999.3, 3195.4, 3329.7, 3390.8, 3491.1,
            3628.0, 3696.0, 3798.4, 3942.7, 4028.4, 4250.4, 4343.5, 4449.0};
    b.ms = {5000.0, 348.31, 315.93, 876.03, 95.199, 249.41, 2367.3, 975.14, 1164.2, 229.05,
            250.0,  1598.2, 132.98, 1176.2, 241.9,  4834.8, 1078.5, 2070.0, 135.32, 296.35,
            2440.5, 1356.6, 2153.4, 969.5,  221.32, 1384.2, 506.4,  2196.2, 1258.1, 1230.5,
            1863.7, 485.67, 895.53, 1517.8, 1395.5, 1486.9, 1572.7, 279.21, 326.19, 929.52,
            1038.3, 91.481, 928.39, 353.05, 955.19, 335.34, 691.2,  1040.7};
    b.riseMs = {85.5, 2.0, 2.0, 2.0, 2.0, 2.0,   120.0, 120.0, 2.0,  2.0, 2.0, 2.0,
                2.0,  2.0, 2.0, 2.0, 2.0, 2.0,   2.0,   2.0,   85.5, 2.0, 2.0, 2.0,
                2.0,  2.0, 2.0, 2.0, 2.0, 120.0, 85.5,  2.0,   2.0,  2.0, 2.0, 2.0,
                2.0,  2.0, 2.0, 2.0, 2.0, 2.0,   2.0,   2.0,   2.0,  2.0, 2.0, 2.0};
    b.level = {-72.265, -32.625, -42.304, -42.184, -16.007, -20.207, -57.28,  -48.029,
               -43.808, -23.652, -27.883, -50.875, -25.909, -49.683, -36.884, -72.866,
               -59.4,   -40.838, -27.185, -32.861, -57.595, -59.06,  -28.282, -44.212,
               -34.317, -47.17,  -43.674, -39.241, -60.669, -53.988, -65.198, -43.944,
               -41.942, -54.392, -52.854, -51.285, -64.703, -31.324, -27.923, -48.537,
               -36.666, -15.519, -43.355, -32.526, -32.346, -29.292, -36.891, -45.684};
    b.side = {0.92575, 0.97767, 1.1556,  0.86357, 0.8574,  0.82684, 1.0178,  0.96718,
              1.5708,  0.51591, 0.51591, 0.55919, 0.51591, 0.0,     1.1556,  1.0681,
              0.74696, 0.83194, 1.0079,  1.1556,  1.0528,  0.96687, 1.1556,  0.751,
              0.51591, 0.87505, 1.1556,  1.0839,  0.525,   0.51591, 0.98154, 0.51591,
              1.0914,  0.74166, 1.0954,  0.51591, 0.51591, 0.66914, 0.81071, 1.1556,
              0.82532, 1.0726,  0.96261, 0.65764, 0.90334, 0.69455, 1.1556,  0.93113};
    b.turn = {0.13835,  2.8495,  -0.45406, 0.34161,  2.7497,   -3.1029,  -3.0238, -2.2528,
              2.42,     1.9806,  1.5722,   -1.4498,  2.059,    1.0573,   -3.044,  3.0485,
              1.219,    1.0567,  -1.6407,  2.6365,   0.79416,  -2.1225,  1.5015,  3.0751,
              0.013983, 2.8021,  1.2961,   -0.39714, -1.2185,  0.061581, -2.7538, 2.9139,
              -0.3187,  -2.8903, -0.9888,  -1.0453,  -0.76996, -0.86934, -2.9968, -1.1956,
              -0.71815, -1.6175, -1.6944,  0.92873,  -3.0828,  1.1164,   2.373,   2.1796};
}

void fittedBody24(Kit& k) {
    Body& b = k.body[24];
    b.modes = 48;
    b.hz = {150.22, 240.63, 302.37, 366.48, 386.37, 515.41, 576.0,  612.09, 641.04, 667.66,
            720.95, 760.95, 802.63, 827.59, 855.44, 877.54, 917.92, 968.35, 1135.8, 1196.4,
            1273.2, 1301.7, 1330.5, 1366.1, 1422.0, 1458.6, 1500.5, 1602.3, 1896.2, 2047.7,
            2158.9, 2311.6, 2364.3, 2506.9, 2580.2, 2622.9, 2680.2, 2722.0, 2905.0, 2986.8,
            3042.9, 3134.7, 3239.0, 3334.8, 3423.6, 3557.2, 3725.8, 3785.0};
    b.ms = {5000.0, 1932.5, 2884.7, 815.55, 676.69, 880.27, 1143.3, 5000.0, 3380.6, 3552.0,
            2587.3, 4116.5, 2255.8, 4834.1, 997.95, 800.1,  407.16, 1250.5, 2373.3, 1560.6,
            1149.7, 1448.7, 2341.0, 1382.3, 2028.4, 2245.3, 3275.3, 3676.3, 4443.2, 1888.8,
            1627.9, 1686.8, 1906.2, 1101.8, 810.96, 473.88, 1477.3, 1563.5, 1029.8, 1379.2,
            1219.9, 1008.7, 621.36, 741.64, 732.16, 813.73, 998.46, 1133.9};
    b.riseMs = {2.0,   2.0,   85.5, 2.0, 2.0,  2.0, 2.0, 2.0, 85.5, 2.0,  2.0, 2.0,
                120.0, 120.0, 2.0,  2.0, 2.0,  2.0, 2.0, 2.0, 85.5, 85.5, 2.0, 2.0,
                2.0,   120.0, 2.0,  2.0, 85.5, 2.0, 2.0, 2.0, 2.0,  2.0,  2.0, 2.0,
                2.0,   85.5,  85.5, 2.0, 2.0,  2.0, 2.0, 2.0, 2.0,  2.0,  2.0, 2.0};
    b.level = {-53.891, -48.369, -34.064, -40.68,  -37.647, -44.486, -40.308, -41.692,
               -39.305, -45.378, -53.438, -45.756, -38.01,  -50.299, -38.069, -40.918,
               -35.135, -51.352, -53.148, -49.48,  -35.504, -45.653, -39.247, -39.896,
               -36.75,  -38.665, -58.433, -55.291, -55.767, -50.413, -50.246, -43.755,
               -53.233, -37.53,  -44.408, -29.254, -53.58,  -52.143, -43.421, -53.478,
               -53.797, -52.35,  -47.513, -45.971, -40.207, -40.257, -41.431, -50.041};
    b.side = {0.58486, 0.42542, 0.60463, 0.86194, 0.82688, 0.86194, 0.73091, 0.71256,
              0.86194, 0.4529,  1.5708,  0.28367, 0.28367, 0.28367, 0.78134, 0.86194,
              0.28367, 0.86194, 0.28367, 0.28367, 0.28367, 0.86194, 0.86194, 0.40784,
              0.82038, 0.28367, 1.5708,  0.82051, 0.86194, 0.30761, 0.43348, 0.28772,
              0.86194, 0.71905, 0.86194, 0.0,     0.74801, 0.55045, 0.28367, 0.30335,
              0.41952, 0.28367, 0.7008,  0.60889, 0.28367, 0.86194, 0.28367, 0.86194};
    b.turn = {-0.023249, 1.5072,  0.7114,   1.9616,  1.6054,    2.0356,  2.8948,  -2.4251,
              1.9736,    -2.3215, -1.485,   -1.3208, -1.6241,   -2.7926, 1.6859,  1.2758,
              -2.784,    1.1782,  -0.10924, 1.6395,  0.93109,   -2.2122, -1.8605, 0.98546,
              -0.76874,  0.57043, -2.4758,  0.22014, -0.036486, -2.9839, 0.59163, -1.4057,
              0.29174,   -2.8861, 2.9526,   -2.7965, 0.14224,   -1.4887, -2.7016, 2.0724,
              -2.4741,   2.7394,  -1.32,    -1.3723, 0.49653,   1.2575,  0.94567, 3.0991};
}

void fittedBody25(Kit& k) {
    Body& b = k.body[25];
    b.modes = 48;
    b.hz = {312.54, 386.37, 459.52, 517.68, 541.43, 581.78, 616.23, 641.04, 667.66, 701.13,
            730.35, 760.95, 802.63, 827.59, 855.44, 917.92, 968.35, 1093.8, 1135.8, 1189.9,
            1214.4, 1273.0, 1301.7, 1349.2, 1373.0, 1422.0, 1472.9, 1580.2, 1786.6, 1834.5,
            1869.6, 1943.8, 2047.7, 2158.9, 2288.1, 2331.9, 2377.1, 2493.4, 2580.2, 2653.5,
            2751.3, 2905.0, 3221.5, 3423.6, 3498.0, 3579.8, 3636.2, 3755.7};
    b.ms = {1010.4, 618.11, 5000.0, 2039.9, 1771.9, 1385.1, 1127.2, 2448.0, 5000.0, 5000.0,
            2229.9, 2382.7, 1899.4, 4191.1, 2586.9, 334.83, 3377.0, 2740.8, 2458.1, 1784.9,
            1115.6, 1059.3, 1019.3, 840.67, 1137.4, 1431.0, 1073.7, 757.24, 5000.0, 5000.0,
            1196.1, 703.9,  5000.0, 1498.1, 1781.4, 1371.7, 1502.3, 1749.0, 855.12, 854.77,
            1034.4, 4767.8, 903.21, 695.46, 701.84, 543.21, 884.58, 883.07};
    b.riseMs = {120.0, 85.5, 2.0,   2.0, 85.5, 2.0,  85.5,  85.5,  2.0,  120.0, 2.0,   120.0,
                85.5,  2.0,  120.0, 2.0, 2.0,  2.0,  2.0,   2.0,   85.5, 2.0,   85.5,  2.0,
                2.0,   2.0,  2.0,   2.0, 2.0,  85.5, 120.0, 120.0, 2.0,  120.0, 2.0,   2.0,
                2.0,   85.5, 2.0,   2.0, 2.0,  2.0,  85.5,  2.0,   2.0,  2.0,   120.0, 2.0};
    b.level = {-33.264, -35.672, -56.986, -56.256, -48.038, -38.831, -39.347, -37.496,
               -47.319, -54.85,  -45.84,  -47.068, -41.497, -40.282, -42.882, -35.701,
               -55.391, -54.618, -52.486, -48.844, -50.434, -40.086, -48.419, -39.228,
               -48.261, -41.514, -41.368, -54.794, -60.202, -56.429, -42.884, -37.871,
               -53.876, -45.346, -52.638, -43.653, -50.337, -40.774, -43.153, -45.553,
               -53.389, -56.613, -39.728, -37.014, -36.961, -46.452, -44.477, -45.247};
    b.side = {0.86194, 0.79234, 0.86194, 0.86194, 0.86194, 0.57471, 0.65372, 0.86194,
              0.7383,  0.86194, 0.85996, 0.33059, 0.35612, 0.28367, 0.31639, 0.28367,
              0.50154, 0.4263,  0.28367, 0.28367, 0.33461, 0.28367, 0.47244, 0.86194,
              0.42588, 0.75719, 0.28367, 0.86194, 0.57018, 0.40793, 0.29881, 0.4259,
              0.4276,  0.42169, 1.5708,  0.32227, 0.41919, 0.62061, 0.71529, 0.63634,
              0.86194, 0.86194, 0.46454, 0.28367, 0.62999, 0.43454, 0.32213, 0.28367};
    b.turn = {2.3106,  1.6962,   2.5384,    1.9405,   2.2836,  2.8634,    3.1281,   1.4903,
              -1.6166, -0.1618,  1.1732,    -1.0293,  -1.6965, -2.9228,   2.5267,   2.9306,
              -2.9999, 0.82297,  -0.088888, 0.43132,  2.8386,  0.53656,   -1.5268,  1.1976,
              -2.6916, -0.35437, -1.0025,   -1.348,   0.45563, -0.70196,  1.7908,   -1.6334,
              3.0845,  0.74022,  1.1462,    0.03346,  0.29602, 2.0061,    -0.13302, 0.81662,
              -3.0731, 1.8847,   -0.098879, -0.37511, 2.6674,  -0.069975, 1.041,    0.93148};
}

void fittedBody26(Kit& k) {
    Body& b = k.body[26];
    b.modes = 48;
    b.hz = {271.53, 302.37, 330.19, 386.37, 407.1,  427.98, 455.5,  541.43, 576.0,  608.45,
            643.77, 672.43, 701.13, 730.35, 797.49, 837.68, 859.85, 907.38, 938.35, 977.18,
            1145.5, 1214.4, 1273.0, 1292.3, 1312.4, 1349.2, 1373.0, 1407.4, 1441.4, 1480.3,
            1580.2, 1786.6, 1825.1, 1896.2, 1954.2, 2047.7, 2311.6, 2493.4, 2574.5, 2622.9,
            2692.3, 2894.5, 3042.9, 3121.5, 3248.9, 3414.4, 3627.1, 3755.7};
    b.ms = {1229.7, 1900.4, 740.23, 1267.7, 294.05, 857.07, 2316.9, 1452.0, 974.95, 891.67,
            2431.9, 2771.4, 1734.2, 2287.1, 1679.0, 723.62, 987.87, 397.52, 1322.1, 5000.0,
            1246.2, 702.06, 1193.8, 508.34, 1061.4, 1070.3, 646.04, 2249.5, 2948.1, 5000.0,
            1781.0, 1205.5, 1297.1, 945.06, 1361.8, 1696.6, 696.94, 1214.2, 1705.9, 604.42,
            1094.9, 1118.1, 667.27, 1110.1, 546.78, 426.36, 531.32, 677.27};
    b.riseMs = {2.0,   2.0,  85.5, 2.0,   2.0,  2.0,   2.0,   85.5,  2.0,   2.0,   85.5,  120.0,
                120.0, 2.0,  85.5, 2.0,   85.5, 2.0,   2.0,   120.0, 2.0,   120.0, 2.0,   2.0,
                120.0, 2.0,  2.0,  120.0, 2.0,  120.0, 120.0, 85.5,  120.0, 120.0, 120.0, 120.0,
                2.0,   85.5, 2.0,  2.0,   85.5, 85.5,  2.0,   2.0,   2.0,   2.0,   2.0,   2.0};
    b.level = {-54.164, -33.02,  -34.751, -36.818, -36.628, -44.239, -53.821, -40.964,
               -44.809, -30.246, -37.265, -52.926, -47.536, -51.615, -38.561, -45.725,
               -44.266, -33.002, -50.334, -60.273, -48.399, -42.257, -40.544, -43.401,
               -35.637, -45.273, -36.44,  -38.048, -45.79,  -50.208, -53.726, -45.479,
               -38.831, -34.6,   -36.355, -43.075, -39.405, -36.977, -44.279, -46.896,
               -46.334, -45.232, -49.355, -48.709, -36.589, -23.731, -42.304, -45.674};
    b.side = {1.5708,  0.56734, 0.36735, 0.83221, 0.86194, 0.86194, 0.86194, 0.82085,
              1.5708,  0.28367, 0.41188, 0.65846, 0.62029, 0.86194, 0.29922, 0.42782,
              0.29522, 0.35371, 0.78754, 0.31575, 0.44806, 0.29215, 0.31476, 0.86194,
              0.542,   1.5708,  0.63081, 0.67549, 0.28367, 0.48149, 0.86194, 0.5679,
              0.32753, 0.42833, 0.31861, 0.28367, 0.42773, 0.28367, 0.86194, 0.28367,
              0.58197, 0.28367, 0.30509, 0.28367, 0.86194, 0.28367, 0.28367, 0.86194};
    b.turn = {1.3524,   0.30129, -1.6822,  1.4534,   2.5312,   0.43629, 2.3016,  2.4132,
              2.437,    -1.2833, 0.8534,   -1.0363,  0.8774,   0.75554, -1.6127, 2.0655,
              0.63428,  2.1563,  -1.9178,  0.9217,   1.8472,   -3.07,   1.5095,  -2.7087,
              0.076591, 0.99702, -0.96859, -0.76625, 0.097729, 0.27893, -1.6354, 0.61821,
              -2.8493,  2.032,   -0.33732, -2.3714,  -0.78011, 2.4949,  -2.5879, -0.8836,
              -0.5498,  2.6626,  -2.4483,  2.2877,   -0.5895,  0.25033, -1.5326, 1.4735};
}

void fittedBody27(Kit& k) {
    Body& b = k.body[27];
    b.modes = 48;
    b.hz = {314.48, 383.85, 407.1,  427.98, 541.43, 570.85, 608.45, 627.11, 802.63, 837.68,
            867.43, 907.38, 938.35, 1093.8, 1180.8, 1273.0, 1301.7, 1349.2, 1373.0, 1422.0,
            1480.3, 1589.9, 1747.3, 1825.1, 1894.0, 1943.8, 2047.7, 2158.9, 2279.0, 2438.3,
            2493.4, 2602.9, 2661.0, 2751.3, 2861.9, 2910.2, 3067.7, 3232.0, 3347.8, 3404.9,
            3470.4, 3567.6, 3815.4, 3893.6, 3966.6, 4036.2, 4222.4, 4418.1};
    b.ms = {1052.3, 623.09, 224.76, 394.82, 3562.6, 198.37, 741.09, 598.89, 1198.6, 800.94,
            572.58, 388.19, 1523.3, 5000.0, 1539.7, 1243.0, 585.05, 1167.4, 2834.2, 1438.1,
            1449.3, 1066.8, 1640.5, 1117.6, 800.36, 1532.1, 5000.0, 5000.0, 394.92, 799.0,
            1381.1, 1046.5, 570.22, 962.33, 431.16, 1250.6, 1078.1, 528.17, 618.5,  1695.2,
            389.48, 543.34, 2889.9, 1615.2, 369.96, 544.92, 661.05, 573.36};
    b.riseMs = {120.0, 2.0,   2.0,  2.0,   120.0, 2.0, 2.0,   2.0, 2.0,   120.0, 120.0, 2.0,
                2.0,   120.0, 2.0,  85.5,  2.0,   2.0, 120.0, 2.0, 120.0, 120.0, 85.5,  2.0,
                120.0, 2.0,   2.0,  120.0, 2.0,   2.0, 2.0,   2.0, 2.0,   2.0,   2.0,   85.5,
                2.0,   85.5,  85.5, 2.0,   2.0,   2.0, 85.5,  2.0, 2.0,   2.0,   2.0,   2.0};
    b.level = {-34.15,  -42.851, -27.568, -36.389, -53.362, -28.008, -38.459, -40.605,
               -35.56,  -52.921, -36.584, -33.861, -40.142, -52.875, -42.592, -43.689,
               -39.689, -40.954, -45.689, -31.74,  -42.409, -53.147, -55.089, -44.788,
               -40.755, -40.612, -52.456, -54.613, -21.985, -49.353, -43.689, -36.935,
               -31.894, -38.517, -29.042, -43.223, -47.909, -42.808, -30.379, -39.44,
               -35.81,  -40.526, -54.228, -50.582, -41.541, -39.456, -37.471, -41.505};
    b.side = {0.43894, 1.5708,  0.86194, 0.55956, 0.86194, 0.67927, 0.86194, 0.86194,
              0.28367, 0.28367, 0.56965, 0.29801, 0.0,     0.35146, 0.4735,  0.39065,
              0.5649,  0.86194, 0.58502, 0.86194, 0.28367, 0.86194, 0.86194, 0.86194,
              0.86194, 0.28367, 0.28367, 0.29952, 0.29052, 0.67837, 0.7705,  0.28367,
              0.45375, 0.55141, 0.28367, 0.28367, 0.86194, 1.5708,  0.28367, 0.28367,
              0.3478,  0.465,   0.86194, 0.86194, 0.86194, 0.8142,  0.56852, 0.85582};
    b.turn = {-1.4613, 1.3872,   2.0526,    1.9686,  2.2509,     2.6831,  -1.1224, -2.6154,
              -1.5471, 2.4304,   0.050679,  -2.4028, 1.6222,     0.78241, 1.0882,  0.95892,
              -2.526,  -0.10758, -0.079985, -1.848,  -0.51973,   -2.3592, -1.5426, 0.59798,
              0.75728, -0.3536,  2.007,     0.84932, -0.0031607, 1.7587,  0.49822, 1.9269,
              1.7975,  2.478,    -3.0788,   -1.8265, 2.8608,     0.24157, 2.8881,  -1.5148,
              0.51308, -0.55039, -2.6631,   2.5149,  -0.52778,   -1.2441, -2.2235, -1.5351};
}

void fittedBody28(Kit& k) {
    Body& b = k.body[28];
    b.modes = 32;
    b.hz = {238.2,  271.53, 310.67, 383.85, 417.3,  459.52, 571.8,  622.1,  797.49, 867.43, 919.59,
            977.18, 1093.8, 1135.8, 1203.3, 1268.5, 1292.3, 1312.4, 1340.9, 1373.0, 1407.4, 1493.9,
            1660.9, 1747.3, 1778.7, 1834.5, 1896.2, 1943.8, 2047.7, 2166.2, 2279.0, 2331.9};
    b.ms = {1252.1, 1061.6, 921.94, 706.77, 646.31, 962.71, 625.01, 742.32, 648.05, 964.21, 645.93,
            964.76, 2440.9, 1802.0, 1212.6, 1247.1, 910.74, 1063.5, 5000.0, 1843.5, 5000.0, 3850.3,
            1128.7, 5000.0, 490.58, 829.06, 1614.2, 1271.7, 4445.3, 1999.3, 672.18, 978.12};
    b.riseMs = {2.0,   120.0, 2.0,   85.5,  2.0,   2.0,   85.5,  120.0, 120.0, 2.0,  85.5,
                120.0, 2.0,   2.0,   85.5,  120.0, 85.5,  120.0, 120.0, 2.0,   85.5, 2.0,
                120.0, 2.0,   120.0, 120.0, 120.0, 120.0, 2.0,   2.0,   120.0, 120.0};
    b.level = {-21.666, -40.14,  -18.972, -18.847, -18.075, -28.412, -15.315, -16.593,
               -16.355, -26.999, -19.694, -31.239, -39.175, -40.233, -30.311, -25.495,
               -24.588, -29.141, -36.211, -26.662, -31.624, -37.993, -39.534, -45.009,
               -18.875, -25.849, -28.507, -30.063, -32.933, -36.677, -21.375, -28.861};
    b.side = {0.58528, 1.5708,  0.55934, 0.82392, 0.86194, 0.84711, 0.65654, 0.28367,
              0.28367, 0.45076, 0.49384, 0.28367, 0.4226,  0.41053, 0.38199, 0.30352,
              0.28367, 1.5708,  1.5708,  0.61431, 0.37564, 0.86194, 0.45918, 0.84575,
              0.46966, 0.58333, 0.74105, 0.57076, 0.36014, 0.28367, 0.43005, 0.28367};
    b.turn = {1.2918,  1.3485,   1.1119,  1.8226,  2.8624,  3.0848,  2.6987,  0.2838,
              -1.8663, -2.4158,  2.0902,  2.3085,  2.4172,  -1.1479, -2.7131, 1.3591,
              -2.359,  0.98293,  -3.1249, 1.9844,  0.21267, -1.1784, 2.5816,  -2.514,
              -1.2468, -0.56287, -1.0395, 0.54539, -2.8972, 1.556,   -1.4818, -0.81525};
}

void fittedBody29(Kit& k) {
    Body& b = k.body[29];
    b.modes = 29;
    b.hz = {150.22, 175.9,  236.94, 267.0,  288.41, 330.19, 408.87, 460.61, 570.85, 627.11,
            806.31, 921.4,  969.89, 1189.9, 1278.5, 1385.3, 1580.2, 1610.8, 1710.3, 1747.3,
            1778.7, 1834.5, 1894.0, 1943.8, 1985.8, 2056.7, 2186.4, 2279.0, 2331.9};
    b.ms = {714.15, 1597.0, 1063.2, 1180.0, 518.19, 562.32, 917.65, 1303.4, 810.59, 872.2,
            1584.8, 577.24, 1214.0, 787.83, 1089.0, 1707.1, 2334.5, 1844.8, 968.7,  1601.7,
            1200.5, 912.84, 729.0,  891.01, 1427.5, 1015.2, 940.49, 656.6,  1118.1};
    b.riseMs = {2.0,   85.5, 2.0,  2.0,  2.0, 2.0,   2.0,  85.5, 85.5,  2.0,
                2.0,   2.0,  85.5, 85.5, 2.0, 85.5,  85.5, 2.0,  120.0, 2.0,
                120.0, 2.0,  2.0,  2.0,  2.0, 120.0, 2.0,  2.0,  2.0};
    b.level = {-50.037, -57.694, -26.315, -35.179, -21.836, -28.512, -18.672, -31.675,
               -19.762, -26.371, -27.254, -21.648, -37.17,  -25.38,  -23.501, -32.185,
               -39.442, -37.674, -41.688, -35.886, -28.884, -25.396, -24.56,  -30.893,
               -34.756, -36.543, -33.023, -23.629, -39.641};
    b.side = {0.55611, 0.72603, 0.57559, 0.28367, 0.47311, 0.42397, 0.86194, 0.47449,
              0.66664, 0.59374, 0.46053, 0.56085, 0.54234, 0.28367, 0.28367, 0.60427,
              0.58551, 0.86194, 0.33507, 0.58175, 0.3652,  0.28367, 0.5914,  0.55905,
              0.40518, 0.28367, 0.28367, 0.52497, 0.86194};
    b.turn = {1.0306,  1.2828,  1.1538,  0.69932,  1.3799,  2.907,    0.37023,  2.7625,
              2.5925,  -2.2189, -2.8632, 2.9409,   0.95354, -0.25802, -0.35628, 1.4427,
              -2.7114, 1.1223,  2.7278,  -1.6571,  1.4849,  1.6325,   0.83613,  2.9257,
              1.6924,  -2.9613, 0.77005, -0.44289, -1.8353};
}

void fittedBody30(Kit& k) {
    Body& b = k.body[30];
    b.modes = 18;
    b.hz = {165.75, 196.53, 220.27, 273.77, 326.75, 380.07, 437.79, 569.33, 855.38,
            907.61, 1066.3, 1094.5, 1222.9, 1278.1, 1332.8, 1399.7, 1503.5, 1530.4};
    b.ms = {1427.6, 1917.1, 1408.7, 1274.6, 795.64, 427.82, 374.5,  5000.0, 848.28,
            1096.1, 1827.0, 782.56, 973.04, 787.23, 1441.5, 571.71, 806.8,  916.9};
    b.riseMs = {2.0,  120.0, 2.0, 2.0,   2.0,   2.0,   2.0,   2.0, 120.0,
                85.5, 2.0,   2.0, 120.0, 120.0, 120.0, 120.0, 2.0, 2.0};
    b.level = {-50.15,  -60.406, -58.397, -33.361, -41.222, -19.965, -13.124, -42.771, -36.078,
               -37.974, -51.25,  -37.347, -36.948, -31.83,  -38.445, -34.677, -43.518, -45.375};
    b.side = {0.60025, 0.60025, 0.60025, 0.60025, 1.2206, 0.60025, 0.60025, 0.60025, 0.95241,
              0.70595, 0.60025, 1.2206,  0.77372, 0.9667, 0.64662, 1.2206,  0.83867, 0.90412};
    b.turn = {-1.2677, -3.0534, -0.1208, -2.2401,  -2.3577, -0.11476, -0.95704, 0.19931, 2.406,
              2.0502,  -1.9858, 1.7892,  -0.46196, -1.1952, -2.1172,  2.6301,   0.74244, 1.8501};
}

void fittedBody31(Kit& k) {
    Body& b = k.body[31];
    b.modes = 10;
    b.hz = {165.75, 196.53, 218.38, 273.77, 320.31, 459.93, 1222.9, 1278.1, 1404.6, 1514.4};
    b.ms = {1267.9, 1793.1, 867.91, 738.8, 757.97, 955.22, 925.08, 1098.2, 897.08, 1263.6};
    b.riseMs = {2.0, 2.0, 120.0, 2.0, 2.0, 2.0, 120.0, 2.0, 2.0, 2.0};
    b.level = {-49.368, -70.186, -61.247, -40.128, -44.708,
               -28.219, -43.994, -36.584, -43.955, -43.606};
    b.side = {0.85524, 0.60025, 1.2206, 0.65716, 1.5708, 0.60025, 0.87764, 1.2206, 1.2206, 0.60025};
    b.turn = {-1.2852, 1.5147,   1.2546,   -2.2129, 3.0228,
              -1.5579, -0.73235, -0.68253, 2.1384,  0.10519};
}

void fittedBody32(Kit& k) {
    Body& b = k.body[32];
    b.modes = 24;
    b.hz = {252.84, 297.18, 342.55, 362.22, 391.45, 419.65, 516.09, 554.81,
            591.73, 622.55, 661.1,  703.08, 764.88, 787.13, 843.97, 1076.8,
            1142.9, 1170.7, 1216.8, 1308.1, 1422.4, 1451.9, 1473.7, 1574.6};
    b.ms = {2469.1, 656.02, 699.69, 918.53, 687.48, 981.08, 933.23, 1110.6,
            1231.4, 852.58, 635.75, 1804.3, 773.78, 1447.6, 650.44, 1096.7,
            1003.9, 715.89, 1558.1, 1403.1, 1388.0, 2043.8, 1049.1, 1044.8};
    b.riseMs = {2.0, 2.0, 2.0, 2.0,   2.0, 85.5, 85.5, 85.5,  120.0, 2.0, 2.0,  2.0,
                2.0, 2.0, 2.0, 120.0, 2.0, 2.0,  2.0,  120.0, 120.0, 2.0, 85.5, 120.0};
    b.level = {-32.295, -20.356, -14.537, -20.83,  -22.085, -22.825, -22.765, -28.962,
               -34.601, -33.919, -30.243, -40.174, -29.514, -27.85,  -30.911, -38.806,
               -31.165, -30.542, -35.22,  -39.807, -38.902, -34.728, -27.364, -39.692};
    b.side = {0.74589, 1.0945,  0.81982, 1.0545,  0.4512, 0.70909, 1.0945,  0.54314,
              0.4512,  0.0,     1.0945,  0.95157, 1.0945, 1.0213,  0.4512,  0.52002,
              0.4512,  0.79977, 1.0945,  1.076,   1.0945, 0.96335, 0.77157, 0.82415};
    b.turn = {-2.7798, -2.0468,  -1.9498, -1.5772, -1.7469, -0.34369, 0.39952, -2.6041,
              2.5787,  -0.28377, -2.5817, -2.4415, -3.0251, -2.9401,  2.9644,  1.2942,
              1.6372,  -1.0389,  1.7556,  -3.1365, 2.9434,  0.53071,  0.20995, -1.1165};
}

void fittedBody33(Kit& k) {
    Body& b = k.body[33];
    b.modes = 19;
    b.hz = {150.91, 200.24, 249.88, 315.07, 336.46, 396.66, 437.1,  509.65, 712.14, 790.74,
            846.18, 925.24, 956.22, 1076.8, 1159.8, 1223.4, 1303.5, 1473.7, 1574.6};
    b.ms = {1216.2, 852.56, 917.6,  934.61, 358.98, 325.19, 583.2,  631.75, 506.31, 569.97,
            633.32, 762.09, 990.27, 775.05, 791.78, 574.26, 1122.8, 1047.4, 855.83};
    b.riseMs = {2.0, 85.5, 2.0, 2.0, 85.5, 2.0,  2.0, 2.0, 120.0, 120.0,
                2.0, 2.0,  2.0, 2.0, 85.5, 85.5, 2.0, 2.0, 2.0};
    b.level = {-44.028, -51.763, -27.657, -34.324, -16.445, -17.019, -22.72,
               -26.778, -33.092, -30.66,  -34.675, -39.987, -40.089, -43.237,
               -23.986, -27.472, -39.85,  -29.095, -38.711};
    b.side = {1.0945,  1.0945, 0.62432, 1.0901,  0.87843, 0.74023, 1.0945, 1.0945,  0.8615, 0.50536,
              0.83938, 0.4512, 0.0,     0.63767, 0.86153, 1.0945,  1.0945, 0.96907, 0.4512};
    b.turn = {1.561,   -2.7137, 3.1302, 2.8088,   -2.2841, -0.71959, 0.27594,
              0.43134, -2.5507, 2.7235, -1.5712,  2.1362,  0.41177,  2.8358,
              -1.4003, 2.6683,  1.7218, -0.64895, 1.0346};
}

void fittedBody34(Kit& k) {
    Body& b = k.body[34];
    b.modes = 10;
    b.hz = {163.13, 212.18, 230.37, 259.92, 315.77, 494.83, 1122.1, 1309.7, 1377.6, 1537.8};
    b.ms = {825.48, 882.83, 855.72, 1208.4, 590.86, 497.95, 840.64, 697.72, 880.58, 751.73};
    b.riseMs = {2.0, 85.5, 2.0, 2.0, 85.5, 2.0, 2.0, 2.0, 2.0, 2.0};
    b.level = {-46.762, -58.69,  -51.529, -33.537, -33.447,
               -23.842, -25.871, -33.303, -28.828, -28.303};
    b.side = {0.77014, 0.23789, 0.0, 0.55814, 0.69544, 0.77014, 0.27125, 0.23789, 0.71977, 0.35138};
    b.turn = {0.9946, 0.17153, 1.4969, 0.72242, 2.3039, 2.6477, -1.5271, -1.118, 0.19238, 1.9138};
}

void fittedBody35(Kit& k) {
    Body& b = k.body[35];
    b.modes = 20;
    b.hz = {217.32, 246.79, 347.17, 554.8,  855.94, 895.69, 950.1,  968.55, 998.04, 1087.4,
            1112.2, 1141.4, 1174.8, 1197.0, 1303.8, 1339.2, 1385.3, 1431.1, 1458.2, 1598.9};
    b.ms = {554.66, 1060.8, 1154.4, 503.97, 750.21, 356.67, 702.41, 770.9, 855.4,  396.52,
            567.78, 717.16, 555.02, 780.59, 890.22, 474.13, 738.2,  786.1, 560.65, 783.08};
    b.riseMs = {2.0, 2.0, 2.0, 2.0,  2.0, 2.0, 85.5, 2.0, 2.0,  2.0,
                2.0, 2.0, 2.0, 85.5, 2.0, 2.0, 2.0,  2.0, 85.5, 2.0};
    b.level = {-51.076, -42.399, -50.393, -43.115, -40.162, -31.115, -40.556,
               -40.334, -39.047, -35.903, -45.418, -44.313, -43.311, -41.392,
               -44.065, -31.246, -49.114, -39.687, -41.399, -43.751};
    b.side = {1.0096, 0.63842, 1.0167,  1.0222,  1.0222,  0.89875, 0.70001, 0.70391, 0.0,    1.0222,
              1.0222, 1.0222,  0.77486, 0.94919, 0.38825, 0.47847, 1.5708,  1.0222,  1.0222, 1.015};
    b.turn = {2.6602,  2.9454,   -1.2009, 0.70693,   0.50634, 2.8748, 1.1029,
              0.78023, 0.062434, -1.541,  0.41751,   2.8064,  2.1435, -2.8521,
              -1.5217, -1.3988,  2.1495,  -0.037146, -1.5066, 1.9941};
}

void fittedBody36(Kit& k) {
    Body& b = k.body[36];
    b.modes = 20;
    b.hz = {241.42, 567.3,  622.01, 721.1,  743.06, 763.69, 790.99, 820.44, 856.32, 883.71,
            964.75, 996.81, 1073.5, 1104.1, 1180.5, 1256.8, 1329.9, 1420.5, 1483.6, 1533.1};
    b.ms = {1702.3, 1450.3, 1312.9, 1089.7, 664.87, 534.78, 370.73, 1204.1, 285.48, 465.12,
            942.18, 691.29, 533.53, 625.04, 519.81, 968.07, 287.75, 280.24, 358.79, 392.29};
    b.riseMs = {2.0,   2.0, 2.0, 2.0, 2.0, 120.0, 2.0, 120.0, 2.0, 2.0,
                120.0, 2.0, 2.0, 2.0, 2.0, 2.0,   2.0, 2.0,   2.0, 2.0};
    b.level = {-56.108, -53.042, -52.222, -44.114, -39.557, -40.431, -31.721,
               -55.398, -34.267, -50.155, -54.644, -42.665, -30.838, -28.277,
               -29.952, -38.547, -32.972, -37.186, -36.424, -47.207};
    b.side = {1.1974, 0.56794, 1.1974,  0.56794, 0.56794, 0.60388, 0.81865,
              1.1002, 1.1544,  0.76927, 0.56794, 0.56794, 0.83505, 1.1974,
              1.0808, 1.1974,  1.1974,  0.88111, 0.77866, 1.1974};
    b.turn = {0.52544, 0.70827,  -2.9677,  0.27254, 0.41363, 0.48456, -2.783,
              0.99185, -1.6112,  -0.83199, 0.93571, 1.4716,  -2.1094, 2.6218,
              -1.0658, -0.62056, 2.7563,   2.6682,  3.0945,  1.6951};
}

void fittedBody37(Kit& k) {
    Body& b = k.body[37];
    b.modes = 23;
    b.hz = {156.48, 211.6,  249.83, 273.52, 323.55, 388.27, 432.67, 463.73,
            540.19, 625.45, 652.7,  680.32, 733.22, 812.42, 879.44, 899.68,
            949.28, 1021.7, 1056.9, 1133.5, 1339.0, 1508.9, 1595.3};
    b.ms = {5000.0, 878.24, 1414.9, 800.4,  1637.7, 900.54, 836.79, 1248.7,
            590.44, 124.25, 391.35, 963.32, 357.3,  281.43, 390.23, 593.51,
            231.14, 231.51, 382.33, 247.2,  169.13, 314.72, 290.81};
    b.riseMs = {2.0, 2.0,  2.0, 2.0, 2.0, 120.0, 2.0, 85.5, 85.5, 2.0, 2.0, 2.0,
                2.0, 85.5, 2.0, 2.0, 2.0, 85.5,  2.0, 2.0,  2.0,  2.0, 2.0};
    b.level = {-45.881, -56.847, -56.804, -63.925, -45.66,  -55.8,  -34.264, -60.896,
               -52.589, -26.171, -25.521, -54.881, -32.674, -24.05, -22.162, -25.622,
               -27.302, -8.012,  -10.873, -13.333, -13.265, -26.85, -26.239};
    b.side = {0.85371, 0.96719, 0.85371, 0.85371, 1.3562,  0.85371, 0.85371, 0.85371,
              1.194,   0.96728, 1.1766,  1.5708,  0.85371, 0.9145,  0.89536, 0.93943,
              0.85371, 1.2341,  1.1913,  0.95378, 1.3543,  1.3562,  1.1486};
    b.turn = {2.6116,   2.5302,  -2.4008,  1.07,   -1.1698, -0.59829, 2.9883,  3.0612,
              -2.6894,  -2.5127, -2.9795,  1.9115, 1.5422,  2.5255,   1.0301,  1.1373,
              0.093004, 0.16406, -0.26428, 1.1628, -1.2482, 1.6075,   -0.91137};
}

void fittedBody38(Kit& k) {
    Body& b = k.body[38];
    b.modes = 19;
    b.hz = {170.26, 211.6,  321.53, 340.79, 385.97, 432.67, 464.74, 492.31, 547.36, 643.41,
            662.38, 682.07, 813.83, 882.76, 1021.7, 1053.0, 1277.1, 1419.1, 1508.9};
    b.ms = {4559.9, 755.24, 990.06, 534.95, 1148.1, 702.26, 857.82, 306.57, 228.93, 371.37,
            335.83, 223.67, 827.47, 616.17, 504.62, 341.34, 590.03, 384.48, 459.5};
    b.riseMs = {85.5, 85.5, 2.0, 2.0,  85.5, 2.0, 2.0, 2.0, 2.0, 2.0,
                2.0,  2.0,  2.0, 85.5, 85.5, 2.0, 2.0, 2.0, 2.0};
    b.level = {-62.84,  -63.479, -60.548, -50.354, -75.827, -54.635, -64.867,
               -62.092, -54.807, -39.693, -38.534, -39.511, -44.797, -41.58,
               -30.145, -21.498, -41.339, -36.572, -42.854};
    b.side = {0.85371, 0.86354, 1.3562, 1.1487,  0.85371, 0.85371, 1.5708, 0.0,     1.257, 1.1989,
              1.5708,  0.85371, 1.3562, 0.85371, 1.3562,  0.85371, 0.0,    0.85371, 1.3562};
    b.turn = {-3.0266,  1.0228,   2.6237,  -3.1115, -2.1041,  0.82976, -1.5411,
              -0.73314, 0.65981,  -2.0631, -2.8543, -0.53301, 1.7799,  0.75475,
              0.50835,  -0.32415, -2.4133, 0.21774, -2.0902};
}

void fittedBody39(Kit& k) {
    Body& b = k.body[39];
    b.modes = 48;
    b.hz = {347.13, 531.06, 694.2,  897.43, 1061.5, 1244.2, 1356.8, 1428.5, 1552.9, 1589.4,
            1703.9, 1795.5, 1887.7, 1923.3, 2036.0, 2200.5, 2253.7, 2419.7, 2487.1, 2590.8,
            2713.6, 2800.9, 2938.2, 2984.5, 3149.8, 3245.1, 3351.1, 3468.9, 3557.5, 3743.8,
            3831.8, 4087.9, 4308.5, 4432.3, 4618.8, 4914.4, 5151.8, 5446.8, 5665.6, 6050.0,
            6197.5, 6870.1, 7166.5, 7842.7, 8303.8, 9057.0, 9342.5, 9524.1};
    b.ms = {1935.8, 2496.3, 954.32, 1031.5, 1124.3, 709.65, 1426.4, 890.71, 377.52, 870.09,
            962.09, 724.86, 822.16, 308.59, 383.68, 370.7,  862.54, 458.05, 901.93, 541.96,
            798.84, 556.82, 871.76, 512.19, 1572.9, 785.85, 368.69, 555.55, 678.67, 433.62,
            416.0,  667.82, 729.86, 406.21, 551.05, 368.2,  313.81, 553.37, 414.95, 333.73,
            313.31, 297.1,  701.93, 232.09, 588.06, 542.59, 470.86, 448.59};
    b.riseMs = {85.5, 2.0,   85.5, 85.5, 2.0, 2.0, 2.0,  2.0, 2.0, 2.0,  2.0, 2.0,
                2.0,  2.0,   2.0,  2.0,  2.0, 2.0, 85.5, 2.0, 2.0, 85.5, 2.0, 2.0,
                2.0,  85.5,  2.0,  2.0,  2.0, 2.0, 2.0,  2.0, 2.0, 2.0,  2.0, 2.0,
                2.0,  120.0, 2.0,  2.0,  2.0, 2.0, 2.0,  2.0, 2.0, 2.0,  2.0, 85.5};
    b.level = {-60.939, -65.66,  -46.455, -44.348, -34.574, -50.536, -36.721, -41.659,
               -31.215, -23.237, -56.504, -14.187, -42.576, -40.643, -40.068, -46.387,
               -35.688, -46.445, -50.64,  -55.455, -31.259, -47.051, -38.675, -35.219,
               -58.007, -49.05,  -48.285, -56.934, -48.079, -52.463, -34.014, -40.252,
               -44.597, -42.737, -49.897, -42.937, -41.989, -40.453, -22.362, -30.613,
               -43.587, -36.155, -41.491, -30.152, -43.863, -42.78,  -36.229, -44.799};
    b.side = {0.28138, 0.41846, 0.64224, 0.52485, 0.77256, 0.44346, 0.48256, 0.38449,
              0.52998, 0.77256, 0.23901, 0.6341,  0.77256, 0.23901, 0.53384, 0.71536,
              0.25636, 0.61166, 0.71813, 0.71854, 0.67229, 0.32623, 0.43282, 0.59373,
              0.0,     0.23901, 0.23901, 0.62863, 0.25794, 0.77256, 0.41005, 0.34596,
              0.43103, 0.49215, 0.23901, 0.36647, 0.48744, 0.23901, 0.23901, 0.23901,
              0.23901, 0.77256, 0.47093, 0.53357, 0.23901, 0.23901, 0.58963, 0.3791};
    b.turn = {0.77934,  0.23226, 1.0108,   1.2988,  0.9612,  1.2972,   1.8123,  2.7146,
              1.8185,   1.7445,  3.0716,   1.8037,  -2.3095, -0.90368, 2.0855,  1.6802,
              -0.36728, 2.6776,  2.8252,   2.175,   2.8235,  -2.4787,  -2.6324, 2.6922,
              2.6954,   -2.0237, -1.0366,  -2.8068, 2.7905,  -2.9543,  3.1204,  -0.013337,
              -1.7762,  -2.4945, -0.71102, -2.1144, -2.4513, -1.6966,  3.0862,  -0.28096,
              1.6719,   0.43044, -2.5193,  1.2826,  -1.5425, -2.092,   -2.3132, -0.20245};
}

void fittedKit(Kit& k) {
    blankKit(k);
    fittedPiece0(k);
    fittedPiece1(k);
    fittedPiece2(k);
    fittedPiece3(k);
    fittedPiece5(k);
    fittedPiece7(k);
    fittedPiece8(k);
    fittedPiece9(k);
    fittedPiece10(k);
    fittedPiece11(k);
    fittedPiece12(k);
    fittedPiece13(k);
    fittedPiece14(k);
    fittedPiece15(k);
    fittedPiece16(k);
    fittedPiece17(k);
    fittedStroke0(k);
    fittedStroke1(k);
    fittedStroke2(k);
    fittedStroke3(k);
    fittedStroke4(k);
    fittedStroke5(k);
    fittedStroke6(k);
    fittedStroke7(k);
    fittedStroke9(k);
    fittedStroke11(k);
    fittedStroke12(k);
    fittedStroke13(k);
    fittedStroke14(k);
    fittedStroke15(k);
    fittedStroke16(k);
    fittedStroke17(k);
    fittedStroke18(k);
    fittedStroke19(k);
    fittedStroke20(k);
    fittedStroke21(k);
    fittedStroke22(k);
    fittedStroke23(k);
    fittedStroke24(k);
    fittedStroke25(k);
    fittedStroke26(k);
    fittedStroke27(k);
    fittedStroke28(k);
    fittedStroke29(k);
    fittedStroke30(k);
    fittedStroke31(k);
    fittedStroke32(k);
    fittedStroke33(k);
    fittedStroke34(k);
    fittedBody0(k);
    fittedBody1(k);
    fittedBody2(k);
    fittedBody3(k);
    fittedBody4(k);
    fittedBody5(k);
    fittedBody6(k);
    fittedBody7(k);
    fittedBody8(k);
    fittedBody9(k);
    fittedBody10(k);
    fittedBody11(k);
    fittedBody12(k);
    fittedBody13(k);
    fittedBody14(k);
    fittedBody15(k);
    fittedBody16(k);
    fittedBody17(k);
    fittedBody18(k);
    fittedBody20(k);
    fittedBody21(k);
    fittedBody22(k);
    fittedBody23(k);
    fittedBody24(k);
    fittedBody25(k);
    fittedBody26(k);
    fittedBody27(k);
    fittedBody28(k);
    fittedBody29(k);
    fittedBody30(k);
    fittedBody31(k);
    fittedBody32(k);
    fittedBody33(k);
    fittedBody34(k);
    fittedBody35(k);
    fittedBody36(k);
    fittedBody37(k);
    fittedBody38(k);
    fittedBody39(k);
    k.symDb = {-120.0, -120.0, -120.0,  -120.0, -120.0, -120.0, -120.0,  -120.0, -120.0, -120.0,
               -120.0, -120.0, -69.374, -120.0, -120.0, -120.0, -120.0,  -120.0, -120.0, -56.174,
               -120.0, -120.0, -120.0,  -120.0, -120.0, -120.0, -120.0,  -120.0, -120.0, -120.0,
               -120.0, -120.0, -120.0,  -120.0, -120.0, -120.0, -28.145, -120.0, -120.0, -120.0,
               -120.0, -120.0, -120.0,  -120.0, -120.0, -120.0, -120.0,  -120.0, -120.0};
    k.wireSymDb = {-30.0, -34.0, -120.0, -30.0, -28.0, -120.0, -27.0,
                   -31.0, -27.0, -31.0,  -26.0, -30.0, -26.0,  -30.0};
    k.tapMs = {3.75, 11.75, 16.25, 32.75};
    k.tapDb = {-5.057, -17.408, -21.219, -17.38};
    k.humanLevel = {1.03, 1.82, 1.48, 1.91, 2.48, 1.4, 1.6};
    k.humanHit = {0.62, 1.2, 1.34, 1.4, 1.36, 1.92, 1.53};
    k.humanBody = {0.71, 1.12, 0.58, 1.13, 1.58, 1.63, 2.07};
    k.humanBands = {0.78, 1.43, 1.04, 1.83, 2.31, 1.38, 1.47};
    k.humanDecay = {0.061, 0.094, 0.032, 0.074, 0.136, 0.075, 0.032};
    k.humanPitch = {4.78, 8.0, 1.11, 0.0, 0.0, 0.0, 0.0};
    k.humanPlace = {0.01, 0.14, 0.11, 0.18, 0.76, 1.0, 0.24};
    k.roomLow = 0.31123;
    k.roomHigh = 0.21189;
    k.roomWet = -15.328;
    k.roomCut = 3934.9;
    k.roomFloor = 500.0;
}

// --- fitted models end ---------------------------------------------------------------------

// Layer `to` as `a` and `b` mixed, t of the way from a to b.
void blendLayers(const Layer& a, const Layer& b, double t, Layer& to) {
    to.vel = lerp(a.vel, b.vel, t);
    to.level = lerp(a.level, b.level, t);
    to.volume = lerp(a.volume, b.volume, t);
    to.contact = lerp(a.contact, b.contact, t);
    to.bend = lerp(a.bend, b.bend, t);
    to.bendMs = lerp(a.bendMs, b.bendMs, t);
    to.damp = lerp(a.damp, b.damp, t);
    to.dampMs = lerp(a.dampMs, b.dampMs, t);
    to.thump = lerp(a.thump, b.thump, t);
    to.thumpMs = lerp(a.thumpMs, b.thumpMs, t);
    to.sheetMix = lerp(a.sheetMix, b.sheetMix, t);
    to.click = lerp(a.click, b.click, t);
    for (int g = 0; g < kParts; ++g) {
        to.bloomFast[g] = lerp(a.bloomFast[g], b.bloomFast[g], t);
        to.bloomSlow[g] = lerp(a.bloomSlow[g], b.bloomSlow[g], t);
        to.common[g] = lerp(a.common[g], b.common[g], t);
    }
    for (int j = 0; j < kModes; ++j) to.mode[j] = lerp(a.mode[j], b.mode[j], t);
    for (int j = 0; j < kBands; ++j) {
        to.fast[j] = lerp(a.fast[j], b.fast[j], t);
        to.slow[j] = lerp(a.slow[j], b.slow[j], t);
        to.turb[j] = lerp(a.turb[j], b.turb[j], t);
        to.bloomMs[j] = lerp(a.bloomMs[j], b.bloomMs[j], t);
        to.beta[j] = lerp(a.beta[j], b.beta[j], t);
        to.fastMs[j] = lerp(a.fastMs[j], b.fastMs[j], t);
        to.slowMs[j] = lerp(a.slowMs[j], b.slowMs[j], t);
        to.turbMs[j] = lerp(a.turbMs[j], b.turbMs[j], t);
        to.ild[j] = lerp(a.ild[j], b.ild[j], t);
    }
}

// The layers of recipe r either side of a velocity (the lower one's number;
// the upper is the next, or the same at the top) and how far between them it
// lies, by the velocity's logarithm; a velocity past the outer layers plays
// theirs.
double layerSpan(const Recipe& r, double vel, int& a) {
    a = 0;
    while (a + 2 < r.layers && vel >= r.layer[a + 1].vel) ++a;
    const int b = min(a + 1, max(r.layers - 1, 0));
    double t = 0.0;
    if (b > a && r.layer[b].vel > r.layer[a].vel)
        t = log(max(vel, 1.0) / r.layer[a].vel) / log(r.layer[b].vel / r.layer[a].vel);
    return clamp(t, 0.0, 1.0);
}

// Recipe r's stroke at a velocity: between the layers either side of it.
void layerAt(const Recipe& r, double vel, Layer& to) {
    int a = 0;
    const double t = layerSpan(r, vel, a);
    blendLayers(r.layer[a], r.layer[min(a + 1, max(r.layers - 1, 0))], t, to);
}

// One of the recorded strokes a cymbal's stroke lies between, and how much
// of it: its body, and its draw of the sheet.
void strokeSource(Hit& h, const Layer& l, double share) {
    if (share <= 0.0) return;
    h.draw[clamp(l.draw, 0, kDraws - 1)] += share;
    if (l.body < 0 || h.bodies >= kSources) return;
    h.body[h.bodies] = l.body;
    h.bodyGain[h.bodies] = share;
    h.bodies += 1;
}

// The low and high toms, which were not measured: the low one lies half way
// (in pitch) between the floor and mid toms in everything; the high one is
// the mid tom a fourth up, a little further left.
void deriveToms(Kit& k) {
    const Model& f = k.model[kTomFloor];
    const Model& m = k.model[kTomMid];
    Model& lo = k.model[kTomLow];
    Model& hi = k.model[kTomHigh];
    lo = f;
    hi = m;
    const double t = 0.5;
    const double up = 179.9 / 134.8;
    for (int j = 0; j < kModes; ++j) {
        lo.hz[j] = sqrt(max(f.hz[j] * m.hz[j], 0.0));
        lo.ms[j] = sqrt(max(f.ms[j] * m.ms[j], 0.0));
        lo.phase[j] = lerp(f.phase[j], m.phase[j], t);
        lo.wire[j] = lerp(f.wire[j], m.wire[j], t);
        lo.side[j] = lerp(f.side[j], m.side[j], t);
        lo.glide[j] = lerp(f.glide[j], m.glide[j], t);
        lo.early[j] = lerp(f.early[j], m.early[j], t);
        hi.hz[j] = m.hz[j] * up;
    }
    for (int j = 0; j < kBands; ++j) {
        lo.bandHz[j] = sqrt(max(f.bandHz[j] * m.bandHz[j], 0.0));
        lo.bandQ[j] = lerp(f.bandQ[j], m.bandQ[j], t);
        lo.fastMs[j] = sqrt(max(f.fastMs[j] * m.fastMs[j], 0.0));
        lo.slowMs[j] = sqrt(max(f.slowMs[j] * m.slowMs[j], 0.0));
    }
    lo.hp = lerp(f.hp, m.hp, t);
    lo.lidHz = sqrt(max(f.lidHz * m.lidHz, 0.0));
    lo.lidMs = sqrt(max(f.lidMs * m.lidMs, 0.0));
    lo.pan = lerp(f.pan, m.pan, t);
    hi.pan = m.pan - 8.0;
    for (int g = 0; g < kParts; ++g) {
        lo.ildFast[g] = lerp(f.ildFast[g], m.ildFast[g], t);
        lo.ildSlow[g] = lerp(f.ildSlow[g], m.ildSlow[g], t);
        lo.common[g] = lerp(f.common[g], m.common[g], t);
    }
    Recipe& rl = k.recipe[rTomLow];
    Recipe& rh = k.recipe[rTomHigh];
    rl = k.recipe[rTomFloor];
    rh = k.recipe[rTomMid];
    rl.object = kTomLow;
    rh.object = kTomHigh;
    for (int n = 0; n < kLayers; ++n)
        blendLayers(k.recipe[rTomFloor].layer[n], k.recipe[rTomMid].layer[n], t, rl.layer[n]);
}

// --- settings into a piece -----------------------------------------------------------------

// Semitones a piece is tuned by.
double tuneOf(const Kit& k, const Controls& c, int o) {
    if (o == kKick) return c.kickTune;
    if (o == kSnare1) return c.snareTune;
    if (o == kSnare2) return c.snareTune + c.snare2Tune;
    if (o <= kTomHigh) {
        // Spread: the four toms' pitches drawn apart or together about their centre.
        const double f0 = max(k.model[o].hz[0], 1.0);
        return c.tomsTune + 12.0 * log2(f0 / 108.6) * (c.tomsSpread - 1.0);
    }
    if (o == kHat) return c.hatTune;
    if (o <= kRide2) return c.rideTune;
    if (o <= kSplash) return c.crashTune;
    return c.percTune;
}

double decayOf(const Controls& c, int o) {
    if (o == kKick) return c.kickDecay;
    if (o <= kSnare2) return c.snareDecay;
    if (o <= kTomHigh) return c.tomsDecay;
    if (o == kHat) return c.hatDecay;
    if (o <= kRide2) return c.rideDecay;
    if (o <= kSplash) return c.crashDecay;
    return c.percDecay;
}

// Where a piece stands, percent: its measured place, moved by its group's
// Pan (whose default is the measured place) and drawn in or out by a Width.
double placeOf(const Kit& k, const Controls& c, int o) {
    double pan = k.model[o].pan;
    if (o == kKick) pan += c.kickPan;
    if (o == kSnare1 || o == kSnare2) pan += c.snarePan + 3.0;
    if (o >= kTomFloor && o <= kTomHigh) pan *= c.tomsWidth;
    if (o == kHat) pan += c.hatPan + 23.0;
    if (o == kRide1 || o == kRide2) pan += c.ridePan;
    if (o >= kCrash1 && o <= kSplash) pan *= c.crashWidth;
    if (o >= kBell) pan += c.percPan - 10.0;
    return clamp(pan, -100.0, 100.0);
}

// --- the sheet -----------------------------------------------------------------------------

// The sheet a piece may have (the hi-hat to the accent bell), or -1.
int sheetOf(int o) { return o >= kHat && o <= kBell ? o - kHat : -1; }

// The frames' size at a rate: 2048 to 96 kHz, 4096 to 192 kHz, 8192 above,
// so a hop is always 32 ticks of 16, 32 or 64 frames.
int sheetScale(double fs) { return fs >= 144000.0 ? 4 : (fs >= 72000.0 ? 2 : 1); }

// The sheets' tables and every piece's buffers for a rate (`all`: every
// sheet at its widest, as the fitter needs).
void sizeSheets(Engine& e, const Kit& k, double fs, bool all) {
    const int scale = sheetScale(fs);
    const int tick = 16 * scale;
    const int size = 2048 * scale;
    for (int o = 0; o < kObjects; ++o) {
        Obj& ob = e.obj[o];
        const int nm = all ? kModes : k.model[o].modes;
        ob.exStride = tick;
        if (nm > 0) {
            ob.exRe.resize(nm * tick);
            ob.exIm.resize(nm * tick);
        }
    }
    e.size = size;
    e.hop = size / 4;
    e.lg = 11 + (scale == 2 ? 1 : (scale == 4 ? 2 : 0));
    e.mask = 2 * size - 1;
    e.sine.resize(kSine + 1);
    for (int i = 0; i <= kSine; ++i) e.sine[i] = static_cast<float>(sin(twoPi * i / kSine));
    // The post-window, Hann scaled so that it and the kernel's window
    // overlap to one at four frames a frame; and a stroke's frames as they
    // rise, overlapped, from the first one's start.
    const double norm = 1.0 / (4.0 * (kMinA0 * 0.5 + kMinA1 * 0.25));
    e.window.resize(size);
    e.rise.resize(size);
    for (int n = 0; n < size; ++n) {
        const double th = twoPi * n / size;
        e.window[n] = static_cast<float>((0.5 - 0.5 * cos(th)) * norm);
    }
    for (int n = 0; n < size; ++n) {
        double r = 0.0;
        for (int h = 0; h * e.hop <= n; ++h) {
            const int at = n - h * e.hop;
            const double th = twoPi * at / size;
            r +=
                (0.5 - 0.5 * cos(th)) * norm * (kMinA0 - kMinA1 * cos(th) + kMinA2 * cos(2.0 * th));
        }
        e.rise[n] = static_cast<float>(clamp(r, 0.0, 1.0));
    }
    e.bitRev.resize(size);
    for (int i = 0; i < size; ++i) {
        int r = 0;
        for (int b = 0; b < e.lg; ++b) r = r * 2 + bit(i, b);
        e.bitRev[i] = r;
    }
    e.twCos.resize(size);
    e.twSin.resize(size);
    for (int i = 0; i < size; ++i) {
        e.twCos[i] = static_cast<float>(cos(twoPi * i / size));
        e.twSin[i] = static_cast<float>(sin(twoPi * i / size));
    }
    for (SheetBus& bus : e.bus) {
        bus.re.resize(size);
        bus.im.resize(size);
        bus.olaL.resize(2 * size);
        bus.olaR.resize(2 * size);
    }
    for (int p = 0; p < kSheets; ++p) {
        Sheet& sh = e.sheet[p];
        const int nm = all ? kSheetModes : min(k.model[kHat + p].sheetModes, kSheetModes);
        if (nm <= 0) continue;
        sh.hz.resize(nm);
        sh.band.resize(nm);
        sh.cls.resize(nm);
        sh.w.resize(nm * kDraws);
        sh.gl.resize(nm);
        sh.rr.resize(nm);
        sh.ri.resize(nm);
        sh.k0.resize(nm);
        sh.kap.resize(nm * kKernel);
        sh.step.resize(nm);
        sh.phi.resize(nm);
        sh.sRe.resize(nm);
        sh.sIm.resize(nm);
        sh.yRe.resize(nm);
        sh.yIm.resize(nm);
        sh.binBand.resize(size / 2);
        sh.zLRe.resize(size / 2);
        sh.zLIm.resize(size / 2);
        sh.zRRe.resize(size / 2);
        sh.zRIm.resize(size / 2);
    }
}

// A sheet silent: its partials, its continuum, its strokes.
void clearSheet(Sheet& sh) {
    sh.live = false;
    sh.runs = false;
    sh.kicks = 0;
    sh.ready = 0;
    sh.power = 0.0;
    sh.top = 0.0;
    sh.held.fill(0.0);
    sh.quietTurb = true;
    for (int i = 0; i < sh.sRe.size(); ++i) {
        sh.sRe[i] = 0.0;
        sh.sIm[i] = 0.0;
        sh.yRe[i] = 0.0;
        sh.yIm[i] = 0.0;
    }
    sh.sTurb.fill(0.0);
    sh.yTurb.fill(0.0);
    sh.bandPower.fill(0.0);
}

// ... and its noise.
void clearNoise(Sheet& sh) {
    sh.fast.fill(0.0);
    sh.bridge.fill(0.0);
    sh.grainS.fill(0.0);
    sh.grainY.fill(0.0);
    sh.grainT.fill(0.0);
    sh.grainU.fill(0.0);
    sh.grainy.fill(0);
    sh.sharedFast.fill(0.0);
    sh.sharedGrain.fill(0.0);
    sh.same.fill(1.0);
    sh.cross.fill(0.0);
    sh.env.fill(0.0);
    sh.envTo.fill(0.0);
    sh.slope.fill(0.0);
    sh.state.fill(0.0);
    sh.noisy.fill(0);
}

// A band's edges: 28 of them, evenly in pitch, from 140 Hz to 20 kHz.
double sheetEdge(int b) {
    return kSheetLow * exp(b / static_cast<double>(kBands) * log(kSheetHigh / kSheetLow));
}

// A sheet's partials, continuum and noise placed for a tuning: each
// partial's first bin, its kernel there (the minimum-sidelobe window's
// transform, alternating in sign to centre the frame) and its turn a hop;
// each bin's band; each band's noise. A partial at 0.46 of the rate or above
// is left out.
//
// A band's noise is white noise, complex, through two complex poles one
// after the other: a second-order Butterworth band-pass about the band's
// centre whose -3 dB points are the band's edges, the real part heard. Its
// power at rest is known exactly (v1 after the first pole, v2 after both),
// which is what makes it one in RMS; and a band that starts to sound starts
// from that power, at a phase of its own, so that a stroke's first
// milliseconds are never the trough a filter rising from nothing would give
// them.
void placeSheet(Engine& e, Sheet& sh, double ratio) {
    sh.tune = ratio;
    const int n = e.size;
    const int top = n / 2 - 2;  // the highest bin a partial may reach
    for (int i = 0; i < sh.count; ++i) {
        const double hz = sh.hz[i] * ratio;
        double at = hz * n / e.fs;
        if (hz <= 0.0 || hz >= 0.46 * e.fs) {
            sh.k0[i] = -1;
            continue;
        }
        if (at - floor(at) < 1e-7) at += 1e-7;
        const int k0 = floorToInt(at) - 2;
        if (k0 < 1 || k0 + kKernel - 1 > top) {
            sh.k0[i] = -1;
            continue;
        }
        sh.k0[i] = k0;
        const double d0 = k0 - at;
        const double s0 = sin(pi * d0) / pi;
        for (int j = 0; j < kKernel; ++j) {
            const double d = d0 + j;
            const double s = j % 2 == 0 ? s0 : -s0;  // sin(pi d) / pi
            const double v = s * (kMinA0 / d - 0.5 * kMinA1 * (1.0 / (d - 1.0) + 1.0 / (d + 1.0)) +
                                  0.5 * kMinA2 * (1.0 / (d - 2.0) + 1.0 / (d + 2.0)));
            sh.kap[i * kKernel + j] = static_cast<float>((k0 + j) % 2 == 0 ? v : -v);
        }
        const double cycles = hz * e.hop / e.fs;
        sh.step[i] = cycles - floor(cycles);
    }
    sh.binsIn.fill(0.0);
    sh.binsTo = 1;
    for (int kb = 0; kb < n / 2; ++kb) {
        const int b = kb == 0 ? -1 : sheetBandOf(kb * e.fs / n / ratio);
        sh.binBand[kb] = b;
        if (b >= 0) {
            sh.binsIn[b] += 1.0;
            sh.binsTo = kb + 1;
        }
    }
    for (int b = 0; b < kBands; ++b) {
        const double lo = sheetEdge(b) * ratio;
        const double hi = sheetEdge(b + 1) * ratio;
        sh.bandOn[b] = hi < 0.45 * e.fs ? 1 : 0;
        const double mid = 0.5 * (lo + hi);
        const double d = 0.5 * (hi - lo) * 0.70710678118654752;
        const double r = exp(-twoPi * d / e.fs);
        const double w1 = twoPi * (mid - d) / e.fs;
        const double w2 = twoPi * (mid + d) / e.fs;
        const double p1r = r * cos(w1);
        const double p1i = r * sin(w1);
        const double p2r = r * cos(w2);
        const double p2i = r * sin(w2);
        sh.pole[b * 4] = p1r;
        sh.pole[b * 4 + 1] = p1i;
        sh.pole[b * 4 + 2] = p2r;
        sh.pole[b * 4 + 3] = p2i;
        // The noise is two uniforms a sample, each of mean square a third
        // (as whole numbers of 2^23): v1 = (2 / 3) / (1 - r^2), and with
        // q = p1 p2*, v2 = v1 / (1 - r^2) Re((1 + q) / (1 - q)).
        const double qr = p1r * p2r + p1i * p2i;
        const double qi = p1i * p2r - p1r * p2i;
        const double den = (1.0 - qr) * (1.0 - qr) + qi * qi;
        const double gain = ((1.0 + qr) * (1.0 - qr) - qi * qi) / den;
        const double v1 = (2.0 / 3.0) / (1.0 - r * r);
        const double v2 = v1 / (1.0 - r * r) * gain;
        sh.unit[b] = sqrt(2.0 / v2) / 8388608.0;
        // At rest the second pole's state lies arg(1 - q*) behind the first's.
        const double turn = -atan2(qi, 1.0 - qr);
        sh.warm[b * 4] = sqrt(v1) * 8388608.0;
        sh.warm[b * 4 + 1] = sqrt(v2) * 8388608.0 * cos(turn);
        sh.warm[b * 4 + 2] = sqrt(v2) * 8388608.0 * sin(turn);
        sh.warm[b * 4 + 3] = 0.0;
    }
}

// A band's noise as it is at rest, at a phase of its own, each channel.
void warmBand(Sheet& sh, int b) {
    for (int ch = 0; ch < 2; ++ch) {
        int seed = sh.seed[b * 2 + ch];
        const double th = twoPi * nextUnit(seed);
        sh.seed[b * 2 + ch] = seed;
        const double c = cos(th);
        const double s = sin(th);
        const int at = b * 8 + ch * 4;
        sh.state[at] = sh.warm[b * 4] * c;
        sh.state[at + 1] = sh.warm[b * 4] * s;
        sh.state[at + 2] = sh.warm[b * 4 + 1] * c - sh.warm[b * 4 + 2] * s;
        sh.state[at + 3] = sh.warm[b * 4 + 1] * s + sh.warm[b * 4 + 2] * c;
    }
}

// A sheet drawn from its seed, as a plate's modes lie (Weyl's law): 16 in a
// hundred of its partials evenly in pitch from 160 Hz to 3.2 kHz, the rest
// evenly in frequency from 160 Hz to 19.2 kHz, each a little off its place
// (from 0.18 to 0.82 of the way to the next). Each has a decay class among
// six, a level from a log-normal spread kept within two deviations, its own
// difference between the channels (1.8 dB, within 4) and its own turn of the
// right channel against the left, anywhere in the circle, and a phase.
//
// A stroke rings one of the piece's draws, or lies between two: a draw is
// how many of the partials (thinned evenly, each run by itself) and how
// widely their levels spread, and in each draw every band's partials are
// brought to a mean square of two between them, so that a band's amount is
// its level whatever the draw.
void drawSheet(Engine& e, const Kit& k, int o) {
    const int p = sheetOf(o);
    Sheet& sh = e.sheet[p];
    const Model& m = k.model[o];
    sh.count = min(m.sheetModes, sh.hz.size());
    sh.on = sh.count > 0;
    if (!sh.on) return;
    int gen = hashOf(kSeed, m.sheetSeed, 991 + o);
    const int count = sh.count;
    const int logs = idiv(count * 16, 100);
    const int lins = count - logs;
    const double lo = 160.0;
    const double hi = 19200.0;
    const double mid = 3200.0;
    sh.modesIn.fill(0.0);
    Array<double, kBands * kDraws> sum;
    sum.fill(0.0);
    for (int i = 0; i < count; ++i) {
        const double u = 0.18 + 0.64 * nextUnit(gen);
        const bool even = i < lins;
        const int at = even ? i : i - lins;
        const int run = even ? lins : logs;
        const double hz =
            even ? lo + (at + u) / run * (hi - lo) : lo * pow(mid / lo, (at + u) / run);
        sh.hz[i] = static_cast<float>(hz);
        const int b = clamp(sheetBandOf(hz), 0, kBands - 1);
        sh.band[i] = b;
        sh.modesIn[b] += 1.0;
        sh.cls[i] = b * kQClasses + min(floorToInt(nextUnit(gen) * kQClasses), kQClasses - 1);
        const double z = clamp(nextGauss(gen), -2.0, 2.0);
        for (int d = 0; d < kDraws; ++d) {
            // The draw's own count of the run, taken evenly along it.
            const int want = min(m.drawModes[d], count);
            const int wantLogs = idiv(want * 16, 100);
            const int part = even ? want - wantLogs : wantLogs;
            const bool kept = idiv((at + 1) * part, run) > idiv(at * part, run);
            const double w = kept ? dbToGain(z * m.drawSigma[d]) : 0.0;
            sh.w[i * kDraws + d] = static_cast<float>(w);
            sum[b * kDraws + d] += w * w;
        }
        const double own = dbToGain(clamp(1.8 * nextGauss(gen), -4.0, 4.0));
        const double keepL = sqrt(2.0 / (1.0 + own * own));
        const double spin = (nextUnit(gen) * 2.0 - 1.0) * pi;
        sh.gl[i] = static_cast<float>(keepL);
        sh.rr[i] = static_cast<float>(keepL * own * cos(spin));
        sh.ri[i] = static_cast<float>(keepL * own * sin(spin));
        sh.phi[i] = nextUnit(gen);
    }
    for (int i = 0; i < count; ++i)
        for (int d = 0; d < kDraws; ++d) {
            const int at = i * kDraws + d;
            const double total = sum[sh.band[i] * kDraws + d];
            sh.w[at] =
                total > 0.0 ? static_cast<float>(1.41421356237 * sh.w[at] / sqrt(total)) : 0.0f;
        }
}

// A hi-hat table's value at a pedal's place, between its steps (in the
// logarithm).
double hatTable(const Array<double, kSteps * kBands>& t, int b, double open) {
    const double at = clamp(open, 0.0, 1.0) * (kSteps - 1);
    const int s = min(floorToInt(at), kSteps - 2);
    const double a = t[s * kBands + b];
    const double z = t[(s + 1) * kBands + b];
    return exp(lerp(log(max(a, 0.01)), log(max(z, 0.01)), at - s));
}

// ... and what its modes ring for there, ms.
double hatModeRing(const Kit& k, double open) {
    const double at = clamp(open, 0.0, 1.0) * (kSteps - 1);
    const int s = min(floorToInt(at), kSteps - 2);
    return exp(lerp(log(max(k.hatModeMs[s], 0.01)), log(max(k.hatModeMs[s + 1], 0.01)), at - s));
}

// The pedal's law. A stroke on the hi-hat rings as its own recording does;
// when the pedal moves under it, each band's ring is the recorded one times
// the table's value where the pedal is now over its value where the pedal
// was for what the band holds (Obj::openRef). 1 for every other piece.
double pedalLaw(const Array<double, kSteps * kBands>& t, int o, int b, double open, double ref) {
    if (o != kHat || open == ref) return 1.0;
    return hatTable(t, b, open) / hatTable(t, b, ref);
}

// What a closed hi-hat's tightness multiplies its decay rates by.
double tightOf(const Controls& c, int o, double open) {
    const double clamped = (1.0 - open) * (1.0 - open);
    return o == kHat ? exp2(2.0 * (c.hatTight - 0.5) * clamped) : 1.0;
}

// The hi-hat's pedal at a new place for a stroke there: what the sheet, its
// waiting strokes, its noise (the attack and the grain) and its modes hold
// was rung with the pedal elsewhere, and is now counted from here. Nothing
// changes how it rings.
void rebaseHat(Engine& e, const Kit& k, double to) {
    Obj& ob = e.obj[kHat];
    Sheet& sh = e.sheet[0];
    const double from = ob.openRef;
    if (to == from) return;
    for (int b = 0; b < kBands; ++b) {
        const double slow = hatTable(k.hatSlow, b, to) / hatTable(k.hatSlow, b, from);
        const double turb = hatTable(k.hatTurb, b, to) / hatTable(k.hatTurb, b, from);
        sh.slowMs[b] *= slow;
        sh.turbMs[b] *= turb;
        sh.grainMs[b] *= slow;
        sh.grainTurbMs[b] *= turb;
        sh.fastMs[b] *= hatTable(k.hatFast, b, to) / hatTable(k.hatFast, b, from);
        for (int q = 0; q < sh.kicks; ++q) {
            sh.kick[q].slowMs[b] *= slow;
            sh.kick[q].turbMs[b] *= turb;
        }
    }
    const double faster = hatModeRing(k, from) / hatModeRing(k, to);
    for (int j = 0; j < kModes; ++j)
        if (ob.modeLive[j] != 0) ob.rate[j] *= faster;
    ob.openRef = to;
    ob.dirty = true;
}

// A sheet's decays for this hop: each class's keep and its reservoir's
// transfer into it, each band's reservoir's keep, the continuum's, for what
// its strokes brought, the piece's Decay, its stroke's variation, its pedal
// and the hand on it. No keep is under -24 dB a hop, so a closing pedal
// chokes without a click.
void sheetDecays(Engine& e, const Kit& k, const Controls& c, int o, Sheet& sh) {
    const Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const double dt = e.hopDt;
    const double scale = max(ob.decay * ob.decayOff, 0.05);
    const double tight = tightOf(c, o, ob.open);
    const double most = 24.0 / 8.686 / dt;
    for (int b = 0; b < kBands; ++b) {
        const int g = clamp(m.part[b], 0, kParts - 1);
        const double hand = ob.choke * m.choke[g] / 8.686;
        const double ring = 0.001 * sh.slowMs[b] * pedalLaw(k.hatSlow, o, b, ob.open, ob.openRef);
        const double ringT = 0.001 * sh.turbMs[b] * pedalLaw(k.hatTurb, o, b, ob.open, ob.openRef);
        // A hand damps the reservoir too: a long bloom is a second slope.
        const double invB = min(1000.0 / max(sh.bloomMs[b], 0.1) + hand, most);
        const double kY = exp(-dt * invB);
        sh.kY[b] = kY;
        for (int q = 0; q < kQClasses; ++q) {
            const double spread = m.sheetQSpread * (2.0 * q / (kQClasses - 1) - 1.0);
            const double tau = clamp(ring * exp(spread), 0.015, 5.0) * scale;
            const double inv = min(tight / tau + hand, most);
            const double kS = exp(-dt * inv);
            const double diff = invB - inv;
            const int ci = b * kQClasses + q;
            sh.kS[ci] = kS;
            sh.kTr[ci] = abs(diff) > 1e-4 ? invB * (kS - kY) / diff : invB * dt * kS;
        }
        const double tauT = max(0.012, ringT) * scale;
        const double invT = min(tight / tauT + hand, most);
        const double kSt = exp(-dt * invT);
        const double diffT = invB - invT;
        sh.kSt[b] = kSt;
        sh.kYt[b] = kY;
        sh.kTrt[b] = abs(diffT) > 1e-4 ? invB * (kSt - kY) / diffT : invB * dt * kSt;
    }
}

// The waiting strokes this hop's frame takes: each one's gain into each
// class and reservoir, evolved from the stroke to the frame's centre by its
// own rings, and into the continuum at once. Then the band rings on as its
// strokes do: what it held and what this one brings, each by its power.
void sheetKicks(Engine& e, const Kit& k, const Controls& c, int o, Sheet& sh) {
    const Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const double scale = max(ob.decay * ob.decayOff, 0.05);
    const double tight = tightOf(c, o, ob.open);
    for (int q = 0; q < sh.ready; ++q) {
        const Kick& kk = sh.kick[q];
        const double dt = kk.dt;
        for (int b = 0; b < kBands; ++b) {
            const int g = clamp(m.part[b], 0, kParts - 1);
            const double hand = ob.choke * m.choke[g] / 8.686;
            const double beta = kk.beta[b];
            const double a = kk.modal[b];
            const double invB = 1000.0 / max(kk.bloomMs[b], 0.1) + hand;
            const double kY = exp(-dt * invB);
            sh.kickY[q * kBands + b] = a * beta * kY;
            const double ring =
                0.001 * kk.slowMs[b] * pedalLaw(k.hatSlow, o, b, ob.open, ob.openRef);
            for (int j = 0; j < kQClasses; ++j) {
                const double spread = m.sheetQSpread * (2.0 * j / (kQClasses - 1) - 1.0);
                const double tau = clamp(ring * exp(spread), 0.015, 5.0) * scale;
                const double inv = tight / tau + hand;
                const double kS = exp(-dt * inv);
                const double diff = invB - inv;
                const double kTr = abs(diff) > 1e-4 ? invB * (kS - kY) / diff : invB * dt * kS;
                sh.kickS[q * kClasses + b * kQClasses + j] = a * ((1.0 - beta) * kS + beta * kTr);
            }
            // The continuum adds in power: two strokes are 3 dB, not 6.
            const double at = kk.turb[b];
            if (at > 0.0) {
                const double ringT =
                    0.001 * kk.turbMs[b] * pedalLaw(k.hatTurb, o, b, ob.open, ob.openRef);
                const double tauT = max(0.012, ringT) * scale;
                const double invT = tight / tauT + hand;
                const double kSt = exp(-dt * invT);
                const double diffT = invB - invT;
                const double kTrt = abs(diffT) > 1e-4 ? invB * (kSt - kY) / diffT : invB * dt * kSt;
                const double sIn = at * ((1.0 - beta) * kSt + beta * kTrt);
                const double yIn = at * beta * kY;
                sh.sTurb[b] = sqrt(sh.sTurb[b] * sh.sTurb[b] + sIn * sIn);
                sh.yTurb[b] = sqrt(sh.yTurb[b] * sh.yTurb[b] + yIn * yIn);
            }
            // The reservoir's own keep follows the stroke's bloom from now on.
            if (beta > 0.0 || a > 0.0 || at > 0.0) sh.bloomMs[b] = kk.bloomMs[b];
            const double p = a * a + at * at;
            if (p > 0.0) {
                const double w = p / (sh.held[b] + p);
                sh.slowMs[b] = lerp(sh.slowMs[b], kk.slowMs[b], w);
                sh.turbMs[b] = lerp(sh.turbMs[b], kk.turbMs[b], w);
                sh.rho[b] = lerp(sh.rho[b], kk.rho[b], w);
                sh.held[b] += p;
            }
        }
    }
}

// Partials `from` to `to` of a sheet for this hop: each one's state a hop on
// (the reservoir emptying into it), the strokes waiting given to it with a
// phase of their own at its level in their draw, its phase a hop on, and it
// into its bus's spectrum as six bins of its kernel, the left channel real
// and the right imaginary.
void runSheetModes(Engine& e, Sheet& sh, SheetBus& bus, int from, int to) {
    const bool heard = sh.heard;
    const int n = e.size;
    const int kicks = sh.ready;
    double power = 0.0;
    for (int i = from; i < to; ++i) {
        const int c = sh.cls[i];
        const int b = sh.band[i];
        const double kS = sh.kS[c];
        const double kTr = sh.kTr[c];
        const double kY = sh.kY[b];
        double yr = sh.yRe[i];
        double yi = sh.yIm[i];
        double sr = kS * sh.sRe[i] + kTr * yr;
        double si = kS * sh.sIm[i] + kTr * yi;
        yr *= kY;
        yi *= kY;
        for (int q = 0; q < kicks; ++q) {
            const Kick& kk = sh.kick[q];
            double mine = 0.0;
            for (int d = 0; d < kDraws; ++d) mine += kk.draw[d] * sh.w[i * kDraws + d];
            if (mine == 0.0) continue;
            const int at = hashOf(kk.seed, i, 77) & (kSine - 1);
            const double ui = e.sine[at];
            const double ur = e.sine[(at + kSine / 4) & (kSine - 1)];
            const double gs = mine * sh.kickS[q * kClasses + c];
            const double gy = mine * sh.kickY[q * kBands + b];
            sr += gs * ur;
            si += gs * ui;
            yr += gy * ur;
            yi += gy * ui;
        }
        sh.sRe[i] = sr;
        sh.sIm[i] = si;
        sh.yRe[i] = yr;
        sh.yIm[i] = yi;
        const double held = sr * sr + si * si;
        power += held + yr * yr + yi * yi;
        sh.bandPower[b] += held;
        double ph = sh.phi[i] + sh.step[i];
        if (ph >= 1.0) ph -= 1.0;
        sh.phi[i] = ph;
        const int k0 = sh.k0[i];
        if (!heard || k0 < 0 || held < 1e-24) continue;
        // e^(j 2 pi phase), from the table.
        const double x = ph * kSine;
        const int w = min(floorToInt(x), kSine - 1);
        const double f = x - w;
        const double s0 = e.sine[w];
        const double sn = s0 + f * (e.sine[w + 1] - s0);
        const int wc = (w + kSine / 4) & (kSine - 1);
        const double c0 = e.sine[wc];
        const double cs = c0 + f * (e.sine[wc + 1] - c0);
        const double cr = sr * cs - si * sn;
        const double cim = sr * sn + si * cs;
        const double gl = sh.gl[i] * sh.bandL[b];
        const double lr = cr * gl;
        const double li = cim * gl;
        const double rr0 = sh.rr[i] * sh.bandR[b];
        const double ri0 = sh.ri[i] * sh.bandR[b];
        const double rr = cr * rr0 - cim * ri0;
        const double ri = cr * ri0 + cim * rr0;
        // Positive bins take (L + jR) / 2 and negative ones (L* + jR*) / 2.
        const double pr = lr - ri;
        const double pim = li + rr;
        const double nr = lr + ri;
        const double nim = rr - li;
        const int base = i * kKernel;
        for (int j = 0; j < kKernel; ++j) {
            const double kv = sh.kap[base + j];
            const int kb = k0 + j;
            bus.re[kb] += static_cast<float>(pr * kv);
            bus.im[kb] += static_cast<float>(pim * kv);
            bus.re[n - kb] += static_cast<float>(nr * kv);
            bus.im[n - kb] += static_cast<float>(nim * kv);
        }
    }
    sh.power += power;
}

// A sheet's continuum into its bus's spectrum for this hop: every bin from 1
// to half the size, less one, its band's level times its noise, which keeps
// a little (0.3) of the last frame's turned on by the hop (a quarter turn a
// bin) and is drawn afresh for the rest.
void runSheetTurb(Engine& e, Sheet& sh, SheetBus& bus) {
    if (sh.quietTurb) return;
    const int n = e.size;
    const double rho = 0.3;
    const double fresh = 0.95393920141694566 * 0.86602540378443865 / 8388608.0;  // sqrt(1 - rho^2)
    int seed = sh.rng;
    // Only the bins with a band: above 20 kHz at 96 and 192 kHz are most.
    for (int kb = 1; kb < sh.binsTo; ++kb) {
        const int b = sh.binBand[kb];
        if (b < 0) continue;
        const double al = sh.turbL[b];
        const double ar = sh.turbR[b];
        const int i = kb - 1;
        double zlr = sh.zLRe[i];
        double zli = sh.zLIm[i];
        double zrr = sh.zRRe[i];
        double zri = sh.zRIm[i];
        // Turned by j^k: a quarter turn a bin, as a hop is a quarter frame.
        const int quarter = kb & 3;
        if (quarter == 1) {
            const double t = zlr;
            zlr = -zli;
            zli = t;
            const double u = zrr;
            zrr = -zri;
            zri = u;
        } else if (quarter == 2) {
            zlr = -zlr;
            zli = -zli;
            zrr = -zrr;
            zri = -zri;
        } else if (quarter == 3) {
            const double t = zlr;
            zlr = zli;
            zli = -t;
            const double u = zrr;
            zrr = zri;
            zri = -u;
        }
        // Each part of the fresh noise is two uniforms summed (a triangle),
        // scaled so the complex noise has unit power.
        int s1 = seed * 1664525 + 1013904223;
        int s2 = s1 * 1664525 + 1013904223;
        int s3 = s2 * 1664525 + 1013904223;
        int s4 = s3 * 1664525 + 1013904223;
        int s5 = s4 * 1664525 + 1013904223;
        int s6 = s5 * 1664525 + 1013904223;
        int s7 = s6 * 1664525 + 1013904223;
        int s8 = s7 * 1664525 + 1013904223;
        seed = s8;
        zlr = rho * zlr + fresh * ((s1 >> 8) + (s2 >> 8));
        zli = rho * zli + fresh * ((s3 >> 8) + (s4 >> 8));
        zrr = rho * zrr + fresh * ((s5 >> 8) + (s6 >> 8));
        zri = rho * zri + fresh * ((s7 >> 8) + (s8 >> 8));
        sh.zLRe[i] = static_cast<float>(zlr);
        sh.zLIm[i] = static_cast<float>(zli);
        sh.zRRe[i] = static_cast<float>(zrr);
        sh.zRIm[i] = static_cast<float>(zri);
        const double tlr = al * zlr;
        const double tli = al * zli;
        const double trr = ar * zrr;
        const double tri = ar * zri;
        bus.re[kb] += static_cast<float>(tlr - tri);
        bus.im[kb] += static_cast<float>(tli + trr);
        bus.re[n - kb] += static_cast<float>(tlr + tri);
        bus.im[n - kb] += static_cast<float>(trr - tli);
    }
    sh.rng = seed;
}

// The start of a hop: each sheet's bus (the first of the cymbals' groups
// that shares its output), the strokes that landed in the last hop made
// ready for this hop's frame, and which sheets and buses make one.
void routeSheets(Engine& e) {
    for (int s = 0; s < kSheetBuses; ++s) {
        e.bus[s].active = false;
        e.bus[s].out = clamp(e.outs[3 + s], 0, kBuses - 1);
    }
    for (int p = 0; p < kSheets; ++p) {
        Sheet& sh = e.sheet[p];
        const int g = groupOf(kHat + p);
        int s = g - 3;
        for (int h = 3; h < g; ++h)
            if (e.outs[h] == e.outs[g]) {
                s = h - 3;
                break;
            }
        sh.bus = clamp(s, 0, kSheetBuses - 1);
        for (int q = 0; q < sh.kicks; ++q) sh.kick[q].ready = true;
        sh.ready = sh.kicks;
        sh.runs = sh.on && (sh.live || sh.ready > 0);
        if (sh.runs) e.bus[sh.bus].active = true;
    }
}

// A sheet's first slot of the hop: its decays, its continuum a hop on, the
// strokes that land in this frame, each band's place and level (the piece's
// place, the band's own difference between the channels as its strokes
// brought it, the two brought to the level's power between them), and the
// first half of its partials.
void sheetFirst(Engine& e, const Kit& k, const Controls& c, int o, Sheet& sh) {
    const Obj& ob = e.obj[o];
    sh.power = 0.0;
    sh.bandPower.fill(0.0);
    sheetDecays(e, k, c, o, sh);
    for (int b = 0; b < kBands; ++b) {
        const double y = sh.yTurb[b];
        sh.sTurb[b] = sh.kSt[b] * sh.sTurb[b] + sh.kTrt[b] * y;
        sh.yTurb[b] = sh.kYt[b] * y;
    }
    if (sh.ready > 0) sheetKicks(e, k, c, o, sh);
    const double level = e.levels[levelOf(o)];
    sh.heard = level > 0.0;
    for (int b = 0; b < kBands; ++b) {
        const double l = ob.panL;
        const double r = ob.panR * sh.rho[b];
        const double norm = 0.5 * level * 1.41421356237 / sqrt(max(l * l + r * r, 1e-12));
        sh.bandL[b] = norm * l;
        sh.bandR[b] = norm * r;
    }
    runSheetModes(e, sh, e.bus[sh.bus], 0, sh.count / 2);
}

// ... and its second: the rest of its partials, its continuum, and its rest
// once it holds nothing more.
void sheetSecond(Engine& e, Sheet& sh) {
    SheetBus& bus = e.bus[sh.bus];
    runSheetModes(e, sh, bus, sh.count / 2, sh.count);
    // A bin's level: the band's over the root of its bins, and over what the
    // window's overlap gives noise (3 norm^2 a bin).
    const double norm = 1.0 / (4.0 * (kMinA0 * 0.5 + kMinA1 * 0.25));
    const double perBin = 1.0 / (1.7320508075688772 * norm);
    double turb = 0.0;
    double heard = 0.0;
    for (int b = 0; b < kBands; ++b) {
        const double s = sh.sTurb[b];
        const double y = sh.yTurb[b];
        turb += s * s + y * y;
        const double a = s * perBin / sqrt(max(sh.binsIn[b], 1.0));
        sh.turbL[b] = 2.0 * a * sh.bandL[b];
        sh.turbR[b] = 2.0 * a * sh.bandR[b];
        heard = max(heard, s);
    }
    sh.quietTurb = heard < kQuiet * 1e-2 || !sh.heard;
    runSheetTurb(e, sh, bus);
    // The strokes it took are gone; any that landed since wait for the next.
    const int took = sh.ready;
    for (int q = took; q < sh.kicks; ++q) sh.kick[q - took] = sh.kick[q];
    sh.kicks -= took;
    sh.ready = 0;
    // What each band holds: its partials' mean square is two for a band's
    // amount of one.
    double held = 0.0;
    for (int b = 0; b < kBands; ++b) {
        const double s = sh.sTurb[b];
        sh.held[b] = 0.5 * sh.bandPower[b] + s * s;
        held += sh.held[b];
    }
    sh.top = sqrt(held);
    const double mean = 0.5 * sh.power / kBands + turb;
    if (mean > kQuiet * kQuiet * 1e-2 || sh.kicks > 0) {
        sh.live = true;
    } else {
        clearSheet(sh);
    }
}

// The inverse FFT's bit-reversed order, for frames `from` to `to`.
void sheetOrder(Engine& e, SheetBus& bus, int from, int to) {
    for (int i = from; i < to; ++i) {
        const int r = e.bitRev[i];
        if (r <= i) continue;
        const float tr = bus.re[i];
        const float ti = bus.im[i];
        bus.re[i] = bus.re[r];
        bus.im[i] = bus.im[r];
        bus.re[r] = tr;
        bus.im[r] = ti;
    }
}

// One pass of the inverse FFT (decimation in time, the turns positive):
// when the size is an odd power of two the first pass joins pairs, and each
// other joins two stages at once, four points a quarter of a block apart.
// The number of passes: 6 for 2048 and 4096 frames, 7 for 8192.
int sheetPasses(const Engine& e) { return (e.lg + 1) / 2; }

void sheetPass(Engine& e, SheetBus& bus, int pass) {
    const int n = e.size;
    const bool odd = e.lg % 2 == 1;
    if (odd && pass == 0) {
        for (int q = 0; q < n / 2; ++q) {
            const int i0 = 2 * q;
            const int i1 = i0 + 1;
            const float ar = bus.re[i0];
            const float ai = bus.im[i0];
            const float br = bus.re[i1];
            const float bi = bus.im[i1];
            bus.re[i0] = ar + br;
            bus.im[i0] = ai + bi;
            bus.re[i1] = ar - br;
            bus.im[i1] = ai - bi;
        }
        return;
    }
    const int lgL = (odd ? 1 : 0) + 2 * (odd ? pass - 1 : pass);
    if (lgL + 2 > e.lg) return;
    const int span = shl(1, lgL);
    const int stride = shr(n, lgL + 2);
    for (int q = 0; q < n / 4; ++q) {
        const int j = q & (span - 1);
        const int i0 = shl(shr(q, lgL), lgL + 2) + j;
        const int i1 = i0 + span;
        const int i2 = i1 + span;
        const int i3 = i2 + span;
        const int t1 = 2 * j * stride;
        const int t2 = j * stride;
        const float w1r = e.twCos[t1];
        const float w1i = e.twSin[t1];
        const float w2r = e.twCos[t2];
        const float w2i = e.twSin[t2];
        const float x0r = bus.re[i0];
        const float x0i = bus.im[i0];
        const float x1r = bus.re[i1];
        const float x1i = bus.im[i1];
        const float x2r = bus.re[i2];
        const float x2i = bus.im[i2];
        const float x3r = bus.re[i3];
        const float x3i = bus.im[i3];
        // The first stage: pairs `span` apart, turned by W(2 span)^j.
        const float ar = w1r * x1r - w1i * x1i;
        const float ai = w1r * x1i + w1i * x1r;
        const float br = w1r * x3r - w1i * x3i;
        const float bi = w1r * x3i + w1i * x3r;
        const float y0r = x0r + ar;
        const float y0i = x0i + ai;
        const float y1r = x0r - ar;
        const float y1i = x0i - ai;
        const float y2r = x2r + br;
        const float y2i = x2i + bi;
        const float y3r = x2r - br;
        const float y3i = x2i - bi;
        // The second: pairs twice as far apart, turned by W(4 span)^j and,
        // for the odd ones, a quarter turn more.
        const float cr = w2r * y2r - w2i * y2i;
        const float ci = w2r * y2i + w2i * y2r;
        const float dr = -(w2r * y3i + w2i * y3r);
        const float di = w2r * y3r - w2i * y3i;
        bus.re[i0] = y0r + cr;
        bus.im[i0] = y0i + ci;
        bus.re[i2] = y0r - cr;
        bus.im[i2] = y0i - ci;
        bus.re[i1] = y1r + dr;
        bus.im[i1] = y1i + di;
        bus.re[i3] = y1r - dr;
        bus.im[i3] = y1i - di;
    }
}

// Frames `from` to `to` of a bus's frame under the window into its ring,
// and its spectrum cleared for the next hop.
void sheetOverlap(Engine& e, SheetBus& bus, int from, int to) {
    for (int i = from; i < to; ++i) {
        const double w = e.window[i];
        const int at = (e.writeAt + i) & e.mask;
        bus.olaL[at] += static_cast<float>(bus.re[i] * w);
        bus.olaR[at] += static_cast<float>(bus.im[i] * w);
        bus.re[i] = 0.0f;
        bus.im[i] = 0.0f;
    }
}

// The sheets' slot of this tick: two for each sheet's partials and
// continuum, two for the bit-reversed order, seven for the FFT's passes,
// two for the window and the overlap, and the last to move on a hop.
void tickSheets(Engine& e, const Kit& k, const Controls& c) {
    const int slot = e.slot;
    if (slot == 0) routeSheets(e);
    if (slot < 2 * kSheets) {
        const int p = slot / 2;
        Sheet& sh = e.sheet[p];
        if (!sh.runs) return;
        if (slot % 2 == 0)
            sheetFirst(e, k, c, kHat + p, sh);
        else
            sheetSecond(e, sh);
        return;
    }
    const int n = e.size;
    for (SheetBus& bus : e.bus) {
        if (!bus.active) continue;
        if (slot == 20) sheetOrder(e, bus, 0, n / 2);
        if (slot == 21) sheetOrder(e, bus, n / 2, n);
        if (slot >= 22 && slot < 22 + sheetPasses(e)) sheetPass(e, bus, slot - 22);
        if (slot == 29) sheetOverlap(e, bus, 0, n / 2);
        if (slot == 30) sheetOverlap(e, bus, n / 2, n);
    }
    if (slot == kSlots - 1) {
        e.writeAt = (e.writeAt + e.hop) & e.mask;
        for (SheetBus& bus : e.bus) {
            bus.quiet = bus.active ? 0 : min(bus.quiet + 1, 99);
            bus.live = bus.quiet <= 5;
        }
    }
}

// n frames of a bus's ring from frame `at` of the tick, added to `to`: read
// only, so a tick cut in two plays the same.
void renderSheetBus(Engine& e, int s, Array<Frame, kMaxTick>& to, int at, int n) {
    SheetBus& bus = e.bus[s];
    if (!bus.live) return;
    int i = 0;
    for (Frame& f : to) {
        if (i >= n) break;
        const int r = (e.readAt + at + i) & e.mask;
        f.l += bus.olaL[r];
        f.r += bus.olaR[r];
        ++i;
    }
}

// --- settings into a piece, continued --------------------------------------------------------

// A piece's filters and gains for the settings: its modes' steps at rest and
// its bands' filters when its tuning moved (or `all`), its place always.
// Modes and bands above 0.45 of the rate are left out. A cymbal has its
// sheet (drawn once, placed for the tuning) and its pool of modes.
void configure(Engine& e, const Kit& k, const Controls& c, int o, bool all) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const double ratio = exp2(tuneOf(k, c, o) / 12.0);
    const bool metal = familyOf(o) >= 3;
    const int sp = sheetOf(o);
    if (all && sp >= 0) drawSheet(e, k, o);
    const bool sheeted = sp >= 0 && e.sheet[sp].on;
    const bool moved = all || ratio != ob.tune;
    ob.decay = decayOf(c, o);
    const double place = placeOf(k, c, o);
    ob.panL = panLeft(place);
    ob.panR = panRight(place);
    ob.dirty = true;
    if (sheeted) {
        Sheet& sh = e.sheet[sp];
        if (moved) {
            ob.tune = ratio;
            placeSheet(e, sh, ratio);
            for (int j = 0; j < kModes; ++j) {
                const double hz = ob.voiceHz[j] * ratio;
                ob.modeOn[j] = hz > 1.0 && hz < 0.45 * e.fs ? 1 : 0;
                const double w = twoPi * hz / e.fs;
                ob.angle[j] = w;
                ob.br[j] = cos(w);
                ob.bi[j] = sin(w);
            }
        }
        for (int j = 0; j < kModes; ++j) {
            ob.gl[j] = ob.panL * ob.sl[j];
            ob.gr[j] = ob.panR * ob.sc[j];
            ob.gq[j] = ob.panR * ob.ss[j];
        }
        return;
    }
    if (moved) {
        ob.tune = ratio;
        for (int j = 0; j < m.modes; ++j) {
            const double hz = m.hz[j] * ratio;
            ob.modeOn[j] = hz > 1.0 && hz < 0.45 * e.fs && m.ms[j] > 0.0 ? 1 : 0;
            const double w = twoPi * hz / e.fs;
            ob.angle[j] = w;
            ob.br[j] = cos(w);
            ob.bi[j] = sin(w);
            ob.rate[j] = 1000.0 / max(m.ms[j], 0.01);
            ob.er[j] = cos(m.phase[j]);
            ob.ei[j] = sin(m.phase[j]);
        }
        for (int b = 0; b < m.bands; ++b) {
            const double hz = m.bandHz[b] * (metal ? ratio : 1.0);
            ob.bandOn[b] = hz > 10.0 && hz < 0.45 * e.fs ? 1 : 0;
            const double w = twoPi * hz / e.fs;
            const double alpha = sin(w) / (2.0 * max(m.bandQ[b], 0.1));
            ob.b0[b] = alpha / (1.0 + alpha);
            ob.a1[b] = -2.0 * cos(w) / (1.0 + alpha);
            ob.a2[b] = (1.0 - alpha) / (1.0 + alpha);
            // The band passes b0 of white noise's power (it is half of one
            // less an allpass), and the noise's power is noise^2 / 3.
            ob.norm[b] = ob.bandOn[b] != 0 ? sqrt(3.0 / ob.b0[b]) / e.noise : 0.0;
        }
        const double hp = m.hp * (metal ? ratio : 1.0);
        ob.hpOn = hp > 10.0 && hp < 0.45 * e.fs;
        if (ob.hpOn) {
            const double w = twoPi * hp / e.fs;
            const double alpha = sin(w) / 1.41421356237;
            ob.hb = 0.5 * (1.0 + cos(w)) / (1.0 + alpha);
            ob.ha1 = -2.0 * cos(w) / (1.0 + alpha);
            ob.ha2 = (1.0 - alpha) / (1.0 + alpha);
        }
        ob.lidTop = min(20000.0, 0.45 * e.fs);
        ob.lidOn = m.lidHz > 10.0 && m.lidHz < ob.lidTop;
        ob.lidKeep = exp(-e.dt * 1000.0 / max(m.lidMs, 1.0));
        ob.lidSpan = ob.lidOn ? log(ob.lidTop / m.lidHz) : 0.0;
        ob.lidSettled = false;
        // The shimmer: its depth, and its turns a few times a second.
        ob.shimDepth = dbToGain(m.shimmer) - 1.0;
        ob.shimPeriod = max(1, roundToInt(1.0 / (max(m.shimmerHz, 0.1) * e.dt)));
        ob.shimChase = ob.shimDepth > 0.0 ? 1.0 - exp(-2.0 / ob.shimPeriod) : 0.0;
    }
    for (int j = 0; j < m.modes; ++j) {
        ob.gl[j] = ob.panL;
        ob.gr[j] = ob.panR * m.side[j];
        ob.gq[j] = 0.0;
    }
    // Two channels of independent noise mixed a little into each other
    // have the correlation sin(2 angle).
    ob.scale = e.noise / 8388608.0;
    for (int g = 0; g < kParts; ++g) {
        const double angle = 0.5 * asin(clamp(m.common[g], -1.0, 1.0));
        ob.mixSame[g] = cos(angle);
        ob.mixCross[g] = sin(angle);
    }
}

// The engine for a rate: every piece silent and set for the settings.
void prepareEngine(Engine& e, const Kit& k, const Controls& c, double fs) {
    e.fs = fs;
    e.tick = 16 * sheetScale(fs);
    e.phase = 0;
    e.dt = e.tick / fs;
    e.hopDt = e.hop / fs;
    // Uniform noise of one level a sample: a band's share of it falls as
    // the rate rises, so the noise rises with the rate's square root.
    e.noise = sqrt(fs / 48000.0);
    e.levelKeep = exp(-e.dt / 0.12);
    e.slot = 0;
    e.readAt = (2 * e.size - e.tick) & e.mask;
    e.writeAt = e.hop & e.mask;
    e.levels.fill(1.0);
    e.outs.fill(0);
    for (SheetBus& bus : e.bus) {
        bus.re.fill(0.0f);
        bus.im.fill(0.0f);
        bus.olaL.fill(0.0f);
        bus.olaR.fill(0.0f);
        bus.active = false;
        bus.live = false;
        bus.quiet = 99;
        bus.out = 0;
    }
    for (int o = 0; o < kObjects; ++o) {
        Obj& ob = e.obj[o];
        ob.ringing = false;
        ob.held = false;
        ob.excited = false;
        ob.push.fill(0.0);
        ob.strokes = 0;
        ob.zr.fill(0.0);
        ob.zi.fill(0.0);
        ob.rzr.fill(0.0);
        ob.rzi.fill(0.0);
        ob.modeLive.fill(0);
        ob.riseLive.fill(0);
        if (ob.exRe.size() > 0) {
            ob.exRe.fill(0.0);
            ob.exIm.fill(0.0);
        }
        ob.symr.fill(0.0);
        ob.bend = 0.0;
        ob.pitchOff = 0.0;
        ob.decayOff = 1.0;
        ob.damp = 0.0;
        ob.extra = 0.0;
        ob.wires = 0.0;
        ob.wiresTo = 0.0;
        ob.energy = 0.0;
        ob.fast.fill(0.0);
        ob.slow.fill(0.0);
        ob.env.fill(0.0);
        ob.envTo.fill(0.0);
        ob.slope.fill(0.0);
        ob.s1.fill(0.0);
        ob.s2.fill(0.0);
        ob.shim.fill(0.0);
        ob.shimTo.fill(0.0);
        ob.live.fill(0);
        ob.shimCount = 0;
        ob.shimTurn = 0;
        ob.hs.fill(0.0);
        ob.ls.fill(0.0);
        ob.lc.fill(0.0);
        ob.lid = 0.0;
        for (int i = 0; i < kBands * 2; ++i) ob.noise[i] = hashOf(kSeed, o, 11 + i);
        ob.open = 0.0;
        ob.openTo = 0.0;
        ob.openMs = 15.0;
        ob.follow = false;
        ob.openRef = 0.0;
        ob.modeScale = 1.0;
        ob.voiceHz.fill(0.0);
        ob.voiceBin.fill(-1);
        ob.rise.fill(0.0);
        ob.sl.fill(1.0);
        ob.sc.fill(1.0);
        ob.ss.fill(0.0);
        ob.choke = 0.0;
        ob.chokeTo = 0.0;
        ob.grabbed = 0.0;
        ob.level = 0.0;
        const int sp = sheetOf(o);
        if (sp >= 0) {
            Sheet& sh = e.sheet[sp];
            clearSheet(sh);
            sh.rng = hashOf(kSeed, o, 5011);
            sh.zLRe.fill(0.0f);
            sh.zLIm.fill(0.0f);
            sh.zRRe.fill(0.0f);
            sh.zRIm.fill(0.0f);
            sh.bloomMs.fill(3.0);
            sh.slowMs.fill(200.0);
            sh.turbMs.fill(100.0);
            sh.fastMs.fill(12.0);
            sh.keepFast.fill(0.0);
            sh.grainMs.fill(200.0);
            sh.grainTurbMs.fill(100.0);
            sh.grainBloomMs.fill(3.0);
            sh.grainRho.fill(1.0);
            sh.grainL.fill(0.0);
            sh.grainR.fill(0.0);
            sh.grainKS.fill(0.0);
            sh.grainKTr.fill(0.0);
            sh.grainKT.fill(0.0);
            sh.grainKTrT.fill(0.0);
            sh.grainKY.fill(0.0);
            sh.rho.fill(1.0);
            sh.bandL.fill(0.0);
            sh.bandR.fill(0.0);
            sh.heard = false;
            clearNoise(sh);
            for (int i = 0; i < kBands * 2; ++i) sh.seed[i] = hashOf(kSeed, o, 11 + i);
            sh.bus = 0;
        }
        configure(e, k, c, o, true);
    }
    for (int v = 0; v < kHits; ++v) e.hit[v].active = false;
    // What a drum's stroke puts into a snare's wires: the shape of its own
    // medium stroke's wire bed.
    for (int s = 0; s < 2; ++s) {
        const Recipe& r = k.recipe[s == 0 ? rSnare1 : rSnare2];
        const Model& m = k.model[kSnare1 + s];
        const Layer& l = r.layer[min(1, max(r.layers - 1, 0))];
        for (int b = 0; b < kBands; ++b)
            e.wireShape[s * kBands + b] =
                b < m.bands && l.slow[b] > -119.0 ? dbToGain(l.level + l.slow[b]) : 0.0;
    }
}

// --- strokes -------------------------------------------------------------------------------

// A hand on a cymbal: its bands damp at the choked rates, the harder the
// firmer the hand, and the hand makes its own small sound.
void grab(Engine& e, int o, double firm) {
    Obj& ob = e.obj[o];
    if (!ob.ringing) return;
    ob.chokeTo = clamp(0.5 + firm, 0.5, 1.5);
    ob.grabbed = firm;
}

// The hi-hat's pedal to a position, 0 closed to 1 open. Closing a ringing
// hi-hat ramps over 15 ms so it chokes without a click; opening (or moving
// while silent) applies at once so the stroke rings at its true openness
// from sample 0.
void pedal(Engine& e, double to, bool follow) {
    Obj& ob = e.obj[kHat];
    const double target = clamp(to, 0.0, 1.0);
    ob.openTo = target;
    ob.openMs = 15.0;
    if (target > ob.open || !ob.ringing) {
        ob.open = target;
        ob.dirty = true;
    }
    ob.follow = follow;
}

// A stroke: hit `slot` becomes articulation `recipe` (or, with hatAt from 0
// to 1, a stick on the hi-hat at that openness) played with the tone of
// velocity `tone` at the level of velocity `vel` (both 1 .. 127), trimmed by
// `trim` dB. `mixed` is false for the fitter: the layer exactly as fitted,
// at the level of its recordings.
bool stroke(Engine& e, const Kit& k, const Controls& c, int slot, int recipe, double hatAt,
            double tone, double vel, double trim, bool mixed) {
    Hit& h = e.hit[slot];
    h.active = false;
    // The stroke at this strength: the hi-hat's between the two measured
    // steps either side of where the pedal is. Its level in the mix is the
    // articulation's hardest layer's, and what Dynamics scales is how far
    // this layer and velocity lie under that.
    Layer& l = e.scratch[0];
    double track = 0.955;
    double place = 0.0;  // dB: the hardest layer's place in the mix
    int o = kHat;
    int wires = -1;
    if (hatAt >= 0.0) {
        const double at = clamp(hatAt, 0.0, 1.0) * (kSteps - 1);
        const int s = min(floorToInt(at), kSteps - 2);
        const Recipe& ra = k.recipe[rHat + s];
        const Recipe& rb = k.recipe[rHat + s + 1];
        if (ra.layers < 1 || rb.layers < 1) return false;
        layerAt(ra, tone, e.scratch[1]);
        layerAt(rb, tone, e.scratch[2]);
        blendLayers(e.scratch[1], e.scratch[2], at - s, l);
        track = lerp(ra.track, rb.track, at - s);
        place = lerp(ra.layer[ra.layers - 1].volume, rb.layer[rb.layers - 1].volume, at - s);
        // The recorded strokes it lies between: two strengths at each step.
        h.bodies = 0;
        h.draw.fill(0.0);
        int la = 0;
        const double ta = layerSpan(ra, tone, la);
        strokeSource(h, ra.layer[la], (1.0 - (at - s)) * (1.0 - ta));
        strokeSource(h, ra.layer[min(la + 1, ra.layers - 1)], (1.0 - (at - s)) * ta);
        int lb = 0;
        const double tb = layerSpan(rb, tone, lb);
        strokeSource(h, rb.layer[lb], (at - s) * (1.0 - tb));
        strokeSource(h, rb.layer[min(lb + 1, rb.layers - 1)], (at - s) * tb);
    } else {
        const Recipe& r = k.recipe[recipe];
        if (r.layers < 1) return false;
        layerAt(r, tone, l);
        track = r.track;
        place = r.layer[r.layers - 1].volume;
        o = r.object;
        if (o == kSnare1 || o == kSnare2) wires = r.wires;
        h.bodies = 0;
        h.draw.fill(0.0);
        int la = 0;
        const double ta = layerSpan(r, tone, la);
        strokeSource(h, r.layer[la], 1.0 - ta);
        strokeSource(h, r.layer[min(la + 1, r.layers - 1)], ta);
    }
    const Model& m = k.model[o];
    Obj& ob = e.obj[o];
    const int family = familyOf(o);
    const int n = ob.strokes;
    ob.strokes = n + 1;
    const double human = c.humanize;
    const bool drum = o < kDrums;

    // Its level: the layer's own, its place in the mix, the velocity's.
    const double lift = human * k.humanLevel[family] * deviate(kSeed + o, n, 1);
    const double db =
        l.level + place + c.dynamics * (l.volume - place + levelLaw(track, vel)) + trim + lift;
    const double amp = mixed ? dbToGain(db + kOutDb) : dbToGain(l.level);
    // How hard the stick or beater is: its contact time, and the hit's tilt.
    const double hard = (o == kKick ? c.kickBeater : c.stick) - 0.5;
    const double tiltHit = 12.0 * hard + human * k.humanHit[family] * deviate(kSeed + o, n, 2);
    const double tiltBody = human * k.humanBody[family] * deviate(kSeed + o, n, 3);
    const double decayScale =
        clamp(1.0 + human * k.humanDecay[family] * deviate(kSeed + o, n, 4), 0.5, 1.8);
    const double longer = 20.0 * log10(decayScale);
    const double lean = human * k.humanPlace[family] * deviate(kSeed + o, n, 5);

    h.object = o;
    h.age = 0;
    h.drum = drum;
    h.amp = amp;
    h.wires = wires;
    // The pitch: its bend and how fast a tick lets it go, plus steady per-hit scatter.
    const double bendScale = o >= kTomFloor && o <= kTomHigh ? c.tomsBend : 1.0;
    h.bend = l.bend * bendScale;
    h.bendKeep = exp(-e.dt * 1000.0 / max(l.bendMs, 1.0));
    h.pitchOff = human * k.humanPitch[family] * 0.01 * deviate(kSeed + o, n, 6);
    h.decayOff = decayScale;
    h.damp = l.damp;
    h.dampKeep = exp(-e.dt * 1000.0 / max(l.dampMs, 1.0));

    // The contact, into the modes.
    h.pulseLength = max(1, roundToInt(l.contact * exp2(-1.5 * hard) * 0.001 * e.fs));
    h.pulseAt = 0;
    const double turn = twoPi / h.pulseLength;
    h.pcStep = cos(turn);
    h.psStep = sin(turn);
    h.pc = cos(0.5 * turn);
    h.ps = sin(0.5 * turn);

    const int sp = sheetOf(o);
    const bool sheeted = sp >= 0 && e.sheet[sp].on;
    for (int j = 0; j < kModes; ++j) {
        if (sheeted || j >= m.modes || l.mode[j] <= -119.0) {
            h.mr[j] = 0.0;
            h.mi[j] = 0.0;
            continue;
        }
        const double g = amp * dbToGain(l.mode[j]);
        h.mr[j] = g * ob.er[j];
        h.mi[j] = g * ob.ei[j];
    }

    // The stroke's own push on the air: a harder beater's is shorter.
    h.push = l.thump > -119.0 ? amp * dbToGain(l.thump) : 0.0;
    h.pushLength = max(2, roundToInt(l.thumpMs * exp2(-1.5 * hard) * 0.001 * e.fs));
    h.pushAt = 0;
    const double cycle = twoPi / h.pushLength;
    h.tcStep = cos(cycle);
    h.tsStep = sin(cycle);
    h.tc = cos(0.5 * cycle);
    h.ts = sin(0.5 * cycle);

    // The bands: each channel's amounts, with the group's level difference.
    // A cymbal's bands are its sheet's: what its noise gives at once (a
    // band's level is its RMS, past its place and its band's difference
    // between the channels), and what its sheet's partials and continuum
    // take, how much of it blooms and how slowly (a bow stroke's follow
    // Wash, as a ride's wash is its sheet's).
    const bool snare = o == kSnare1 || o == kSnare2;
    const double wireGain = o == kSnare1 ? c.snareWires : c.snare2Wires;
    const double wash =
        recipe == rRide1 || recipe == rRide2 || recipe == rRide2Edge ? c.rideWash : 1.0;
    const double bloom = o >= kCrash1 && o <= kSplash ? c.crashBloom : 1.0;
    h.sheeted = sheeted;
    // What of its body the sheet rings, and what is noise in time (the
    // grain): the two share each band's power. A stroke that is all grain
    // never wakes its sheet.
    h.mix = sheeted ? clamp(l.sheetMix, 0.0, 1.0) : 1.0;
    const double toSheet = sqrt(h.mix);
    const double toGrain = sqrt(1.0 - h.mix);
    h.bridged = sheeted && h.mix > 0.0;
    h.click = sheeted ? max(l.click, 0.0) : 0.0;
    for (int g = 0; g < kParts; ++g) h.common[g] = clamp(l.common[g], 0.0, 0.98);
    h.seed = hashOf(kSeed + o, n, 4243);
    h.openAt = hatAt >= 0.0 ? clamp(hatAt, 0.0, 1.0) : ob.openTo;
    h.bell = o == kRide1 || o == kRide2 ? c.rideBell : 0.0;
    for (int b = 0; b < kBands; ++b) {
        h.fastMs[b] = max(l.fastMs[b], 0.5);
        h.slowMs[b] = max(l.slowMs[b], 1.0);
        h.turbMs[b] = max(l.turbMs[b], 1.0);
        h.rho[b] = 1.0;
        h.sm[b] = 0.0;
        h.st[b] = 0.0;
        h.gm[b] = 0.0;
        h.gt[b] = 0.0;
        h.sb[b] = 0.0;
        h.sbl[b] = 3.0;
        h.bl[b] = 0.0;
        h.br[b] = 0.0;
        if (b >= m.bands) {
            for (int ch = 0; ch < 2; ++ch) {
                h.af[b * 2 + ch] = 0.0;
                h.as[b * 2 + ch] = 0.0;
            }
            continue;
        }
        const int g = clamp(m.part[b], 0, kParts - 1);
        const double tilt = tiltAt(sheeted ? sheetBandHz(b) : m.bandHz[b]);
        const double own = human * k.humanBands[family] * deviate(kSeed + o, n, 16 + b);
        const double fdb = l.fast[b] + tiltHit * tilt + own;
        const double f = l.fast[b] > -119.0 ? amp * dbToGain(fdb) : 0.0;
        if (sheeted) {
            // The band's two channels: the piece's place, the band's own
            // difference as this stroke's recording has it (and the stroke's
            // lean), the two brought to a mean square of one.
            h.rho[b] = dbToGain(clamp(l.ild[b], -12.0, 12.0) - lean);
            const double pl = ob.panL;
            const double pr = ob.panR * h.rho[b];
            const double even = 1.41421356237 / sqrt(max(pl * pl + pr * pr, 1e-12));
            h.bl[b] = even * pl;
            h.br[b] = even * pr;
            h.af[b * 2] = f * h.bl[b];
            h.af[b * 2 + 1] = f * h.br[b];
            h.as[b * 2] = 0.0;
            h.as[b * 2 + 1] = 0.0;
            const double body = tiltBody * tilt + own + longer;
            const double modal = l.slow[b] > -119.0 ? amp * wash * dbToGain(l.slow[b] + body) : 0.0;
            const double turb = l.turb[b] > -119.0 ? amp * wash * dbToGain(l.turb[b] + body) : 0.0;
            h.sm[b] = modal * toSheet;
            h.st[b] = turb * toSheet;
            h.gm[b] = modal * toGrain;
            h.gt[b] = turb * toGrain;
            h.sb[b] = clamp(l.beta[b], 0.0, 0.95);
            h.sbl[b] = max(l.bloomMs[b] * bloom, 0.1);
            continue;
        }
        double buzz = wash;
        double tighter = 0.0;
        if (snare && wires == 1) {
            // The wires are the slow part of a wires-on stroke: their
            // level, and tighter ones brighter.
            buzz = wireGain;
            tighter = 8.0 * (c.wireTension - 0.5) * tilt;
        }
        const double sdb = l.slow[b] + tiltBody * tilt + own + longer + tighter;
        const double s = l.slow[b] > -119.0 ? amp * buzz * dbToGain(sdb) : 0.0;
        const double fl = dbToGain(0.5 * (m.ildFast[g] + lean));
        const double sl = dbToGain(0.5 * (m.ildSlow[g] + lean));
        h.af[b * 2] = f * ob.panL * fl;
        h.af[b * 2 + 1] = f * ob.panR / fl;
        h.as[b * 2] = s * ob.panL * sl;
        h.as[b * 2 + 1] = s * ob.panR / sl;
    }
    // The later channel waits: a piece's time offset, give or take from
    // stroke to stroke. (A cymbal's two channels are apart in its sheet's
    // own turns, and nothing of it waits.)
    const double offset =
        sheeted ? 0.0 : m.offsetMs + human * m.offsetSpread * scatter(kSeed + o, n, 7);
    const int wait = roundToInt(abs(offset) * 0.001 / e.dt);
    h.wait[0] = offset < 0.0 ? wait : 0;
    h.wait[1] = offset > 0.0 ? wait : 0;
    // Each group's swell.
    int longest = 0;
    for (int g = 0; g < kParts; ++g) {
        h.swell[g * 2] = roundToInt(l.bloomFast[g] * bloom * 0.001 / e.dt);
        h.swell[g * 2 + 1] = roundToInt(l.bloomSlow[g] * bloom * 0.001 / e.dt);
        longest = max(longest, max(h.swell[g * 2], h.swell[g * 2 + 1]));
    }
    h.delivered.fill(0.0);
    h.life = max(longest + wait, idiv(max(h.pulseLength, h.pushLength), e.tick) + 1) + 1;
    // A cymbal's stroke lasts until its sheet's first frames have risen.
    if (h.bridged) h.life = max(h.life, idiv(3 * e.hop + e.size, e.tick) + 2);
    h.active = true;
    return true;
}

// Resolves an incoming MIDI key (0..127) to its mapped articulation, or -1.
// Explicit noteMap entries take precedence; when unclaimed and the primary
// articulation is still at its GM default, keys 39 (GM clap), 43 (high floor
// tom) and 48 (hi-mid tom) act as GM compatibility aliases.
int artForKey(const Controls& c, int key) {
    if (key < 0 || key > 127) return -1;
    for (int a = 0; a < kArts; ++a)
        if (c.noteMap[a] == key) return a;
    if (key == 39 && c.noteMap[aSnare1Off] == 27) return aSnare1Off;
    if (key == 43 && c.noteMap[aTomFloor] == 41) return aTomFloor;
    if (key == 48 && c.noteMap[aTomMid] == 47) return aTomMid;
    return -1;
}

// A note: hit `slot` becomes its stroke. False when the key makes none (a
// choke, or a key the kit does not have).
bool strike(Engine& e, const Kit& k, const Controls& c, int slot, int key, double velocity) {
    e.hit[slot].active = false;
    const int art = artForKey(c, key);
    if (art < 0) return false;
    const double vel = clamp(velocity * 127.0, 1.0, 127.0);
    double tone = vel;  // the velocity its tone is played at
    double trim = 0.0;  // dB
    int recipe = -1;
    double hatAt = -1.0;  // a stick on the hi-hat at this openness
    switch (art) {
        case aChokeRide:
            grab(e, kRide1, velocity);
            grab(e, kRide2, velocity);
            return false;
        case aChokeCrash:
            grab(e, kCrash1, velocity);
            grab(e, kCrash2, velocity);
            grab(e, kCrash3, velocity);
            grab(e, kSplash, velocity);
            grab(e, kBell, velocity);
            return false;
        case aChokeChina:
            grab(e, kChina1, velocity);
            grab(e, kChina2, velocity);
            return false;
        case aHatSplash:
            recipe = rHatSplash;
            pedal(e, 1.0, false);
            break;
        case aSnare1Ghost:
            recipe = c.snareWires > 0.0 ? rSnare1 : rSnare1Off;
            tone = min(vel, k.recipe[recipe].layer[0].vel);
            break;
        case aHatHalf:
            pedal(e, c.hatHalf, true);
            hatAt = c.hatHalf;
            break;
        case aSnare1Off:
            recipe = rSnare1Off;
            break;
        case aSnare2Ghost:
            recipe = c.snare2Wires > 0.0 ? rSnare2 : rSnare2Off;
            tone = min(vel, k.recipe[recipe].layer[0].vel);
            break;
        case aSnare2Off:
            recipe = rSnare2Off;
            break;
        case aRide2Bell:
            recipe = rRide2Bell;
            break;
        case aRide2Edge:
            recipe = rRide2Edge;
            break;
        case aCrash3:
            recipe = rCrash3;
            break;
        case aChina2:
            recipe = rChina2;
            break;
        case aBell:
            recipe = rBell;
            break;
        case aKickRound:
            recipe = rKickRound;
            break;
        case aKickHard:
            recipe = rKickHard;
            break;
        case aSnare1Stick:
            recipe = rSnare1Stick;
            break;
        case aSnare1:
            recipe = c.snareWires > 0.0 ? rSnare1 : rSnare1Off;
            break;
        case aSnare2:
            recipe = c.snare2Wires > 0.0 ? rSnare2 : rSnare2Off;
            break;
        case aTomFloor:
            recipe = rTomFloor;
            break;
        case aHatClosed:
            pedal(e, 0.0, false);
            hatAt = 0.0;
            break;
        case aHatChick:
            recipe = rHatChick;
            pedal(e, 0.0, false);
            break;
        case aTomLow:
            recipe = rTomLow;
            break;
        case aHatOpen:
            pedal(e, 1.0, false);
            hatAt = 1.0;
            break;
        case aTomMid:
            recipe = rTomMid;
            break;
        case aCrash1:
            recipe = rCrash1;
            break;
        case aTomHigh:
            recipe = rTomHigh;
            break;
        case aRide1:
            recipe = rRide1;
            break;
        case aChina1:
            recipe = rChina1;
            break;
        case aRide1Bell:
            recipe = rRide1Bell;
            break;
        case aHatTip:
            // A light tip on the hi-hat wherever its pedal is.
            hatAt = e.obj[kHat].open;
            trim = -6.0;
            tone = max(vel * 0.7, 1.0);
            break;
        case aSplash:
            recipe = rSplash;
            break;
        case aCowbell:
            recipe = rCowbell;
            break;
        case aCrash2:
            recipe = rCrash2;
            break;
        case aRide2:
            recipe = rRide2;
            break;
        default:
            return false;
    }
    return stroke(e, k, c, slot, recipe, hatAt, tone, vel, trim, true);
}

// The share of a swell of `length` ticks given after t of them.
double swellAt(int t, int length) {
    if (t <= 0) return 0.0;
    if (t >= length) return 1.0;
    const double x = static_cast<double>(t) / length;
    return x - sin(twoPi * x) / twoPi;
}

// A cymbal's stroke at its start: it waits for its sheet's next frame, and
// until that frame and the three after it have risen, its noise carries what
// the sheet will: each band's partials and continuum as they ring, as the
// sheet's frames would play them were they there.
void kickSheet(Engine& e, const Kit& k, const Controls& c, Hit& h) {
    const int o = h.object;
    Sheet& sh = e.sheet[sheetOf(o)];
    const Obj& ob = e.obj[o];
    // The frame that takes it sounds from the hop after next.
    h.frame = 2 * e.hop - e.slot * e.tick;
    if (sh.kicks < kKicks) {
        Kick& kk = sh.kick[sh.kicks];
        sh.kicks += 1;
        kk.ready = false;
        kk.seed = h.seed;
        kk.dt = (h.frame + 0.5 * e.size) / e.fs;
        for (int d = 0; d < kDraws; ++d) kk.draw[d] = h.draw[d];
        for (int b = 0; b < kBands; ++b) {
            kk.slowMs[b] = h.slowMs[b];
            kk.turbMs[b] = h.turbMs[b];
            kk.rho[b] = h.rho[b];
            kk.modal[b] = h.sm[b];
            kk.turb[b] = h.st[b];
            kk.beta[b] = h.sb[b];
            kk.bloomMs[b] = h.sbl[b];
        }
    }
    const double scale = max(ob.decay * ob.decayOff, 0.05);
    const double open = ob.openTo;
    const double tight = tightOf(c, o, open);
    const double dt = e.dt;
    for (int b = 0; b < kBands; ++b) {
        const double ring = 0.001 * h.slowMs[b] * pedalLaw(k.hatSlow, o, b, open, ob.openRef);
        const double ringT = 0.001 * h.turbMs[b] * pedalLaw(k.hatTurb, o, b, open, ob.openRef);
        const double tm = clamp(ring, 0.015, 5.0) * scale / tight;
        const double tt = max(0.012, ringT) * scale / tight;
        double tb = 0.001 * h.sbl[b];
        if (abs(tm - tb) < 1e-4 * tm) tb = tm * 0.999;
        if (abs(tt - tb) < 1e-4 * tt) tb = tt * 0.999;
        h.km[b] = exp(-dt / tm);
        h.kt[b] = exp(-dt / tt);
        h.kb[b] = exp(-dt / tb);
        h.cm[b] = tm / (tm - tb);
        h.ct[b] = tt / (tt - tb);
        h.em[b] = 1.0;
        h.et[b] = 1.0;
        h.eb[b] = 1.0;
        // The bridge as the stroke lands: what of the band does not bloom.
        const double keep = 1.0 - h.sb[b];
        const double p = keep * keep * (h.sm[b] * h.sm[b] + h.st[b] * h.st[b]);
        sh.envTo[b * 2] = sqrt(sh.envTo[b * 2] * sh.envTo[b * 2] + p * h.bl[b] * h.bl[b]);
        sh.envTo[b * 2 + 1] =
            sqrt(sh.envTo[b * 2 + 1] * sh.envTo[b * 2 + 1] + p * h.br[b] * h.br[b]);
    }
}

// ... and each tick, its bridge: each band's level at the end of the tick,
// in power, by what the sheet's frames do not yet give.
void bridgeSheet(Engine& e, Hit& h) {
    Sheet& sh = e.sheet[sheetOf(h.object)];
    const int t = (h.age + 1) * e.tick - h.frame;
    if (t >= e.size) {
        h.bridged = false;
        return;
    }
    const double rise = t <= 0 ? 0.0 : e.rise[t];
    const double lack = max(0.0, 1.0 - rise * rise);
    for (int b = 0; b < kBands; ++b) {
        const double em = h.em[b] * h.km[b];
        const double et = h.et[b] * h.kt[b];
        const double eb = h.eb[b] * h.kb[b];
        h.em[b] = em;
        h.et[b] = et;
        h.eb[b] = eb;
        const double beta = h.sb[b];
        const double gm = (1.0 - beta) * em + beta * h.cm[b] * (em - eb);
        const double gt = (1.0 - beta) * et + beta * h.ct[b] * (et - eb);
        const double am = h.sm[b] * gm;
        const double at = h.st[b] * gt;
        const double p = lack * (am * am + at * at);
        sh.bridge[b * 2] += p * h.bl[b] * h.bl[b];
        sh.bridge[b * 2 + 1] += p * h.br[b] * h.br[b];
    }
}

// A cymbal's stroke into its body: every mode of the recorded strokes it
// lies between, struck at once (its rise is a counter-phasor that starts
// opposite and dies in the rise's time, so the mode is e^(-t / ring) less
// e^(-t / ring - t / rise)), at a phase of the stroke's own. The piece's
// modes are a pool: a mode goes to the place its pitch has in it (one of a
// few; a bin is a quarter of a percent wide), adding to what a stroke before
// left ringing there, or taking a free place, or the quietest.
void exciteBody(Engine& e, const Kit& k, Hit& h) {
    Obj& ob = e.obj[h.object];
    for (int s = 0; s < h.bodies; ++s) {
        const Body& body = k.body[clamp(h.body[s], 0, kBodies - 1)];
        const double amp = h.amp * h.bodyGain[s];
        for (int j = 0; j < body.modes; ++j) {
            const double hz = body.hz[j];
            if (hz <= 1.0 || hz * ob.tune >= 0.45 * e.fs || body.ms[j] <= 0.0) continue;
            const double a = amp * dbToGain(body.level[j] + h.bell);
            if (a <= kQuiet) continue;
            const int bin = floorToInt(log(hz) * 400.0);
            const int start = (hashOf(kSeed, h.object, bin) & 0xFFFFFF) % kModes;
            int v = -1;
            int free = -1;
            int quiet = start;
            double least = 1e30;
            for (int q = 0; q < kProbes; ++q) {
                const int i = (start + q) % kModes;
                if (ob.modeLive[i] == 0) {
                    if (free < 0) free = i;
                    continue;
                }
                if (ob.voiceBin[i] == bin) {
                    v = i;
                    break;
                }
                const double own = ob.zr[i] * ob.zr[i] + ob.zi[i] * ob.zi[i];
                if (own < least) {
                    least = own;
                    quiet = i;
                }
            }
            const double rate = 1000.0 / max(body.ms[j], 0.01);
            const double rise = 1000.0 / max(body.riseMs[j], 0.05);
            const double sl = cos(body.side[j]);
            const double sc = sin(body.side[j]) * cos(body.turn[j]);
            const double ss = sin(body.side[j]) * sin(body.turn[j]);
            if (v < 0) {
                v = free >= 0 ? free : quiet;
                ob.zr[v] = 0.0;
                ob.zi[v] = 0.0;
                ob.rzr[v] = 0.0;
                ob.rzi[v] = 0.0;
                ob.voiceBin[v] = bin;
                ob.voiceHz[v] = hz;
                ob.rate[v] = rate;
                ob.rise[v] = rise;
                ob.sl[v] = sl;
                ob.sc[v] = sc;
                ob.ss[v] = ss;
                const double w = twoPi * hz * ob.tune / e.fs;
                ob.angle[v] = w;
                ob.br[v] = cos(w);
                ob.bi[v] = sin(w);
                ob.modeOn[v] = 1;
            } else {
                // It rings on as its strokes do, each by its power.
                const double own = ob.zr[v] * ob.zr[v] + ob.zi[v] * ob.zi[v];
                const double t = a * a / (own + a * a);
                ob.rate[v] = lerp(ob.rate[v], rate, t);
                ob.rise[v] = lerp(ob.rise[v], rise, t);
                ob.sl[v] = lerp(ob.sl[v], sl, t);
                ob.sc[v] = lerp(ob.sc[v], sc, t);
                ob.ss[v] = lerp(ob.ss[v], ss, t);
            }
            ob.gl[v] = ob.panL * ob.sl[v];
            ob.gr[v] = ob.panR * ob.sc[v];
            ob.gq[v] = ob.panR * ob.ss[v];
            const int at = hashOf(h.seed, bin, 131) & (kSine - 1);
            const double ui = a * e.sine[at];
            const double ur = a * e.sine[(at + kSine / 4) & (kSine - 1)];
            ob.zr[v] += ur;
            ob.zi[v] += ui;
            ob.rzr[v] -= ur;
            ob.rzi[v] -= ui;
            ob.modeLive[v] = 1;
            ob.riseLive[v] = 1;
        }
    }
}

// The next share of a cymbal's stroke into its bands' noise: its fast attack
// and its grain, each group's through its swell (none: all at once, there
// from the stroke's first sample). What a swell delivers is power, so that
// strokes add as different sounds do: two of them are 3 dB more noise, not
// 6, or a ride played in eighths grows a sheen that no ride has. At the
// stroke's start each band takes on its ring and its share between the
// channels, as its strokes bring them: the mean, each by its power.
void deliverNoise(Engine& e, const Kit& k, Hit& h) {
    const Model& m = k.model[h.object];
    Sheet& sh = e.sheet[sheetOf(h.object)];
    const bool first = h.age == 0;
    const bool grainy = h.mix < 1.0;
    Array<double, kParts * 2> share;
    bool any = first;
    for (int q = 0; q < kParts * 2; ++q) {
        const double total = swellAt(h.age + 1, h.swell[q]);
        share[q] = total * total - h.delivered[q];
        h.delivered[q] = total * total;
        if (share[q] > 0.0) any = true;
    }
    if (!any) return;
    for (int b = 0; b < kBands; ++b) {
        if (sh.bandOn[b] == 0) continue;
        const int g = clamp(m.part[b], 0, kParts - 1);
        const int il = b * 2;
        const int ir = b * 2 + 1;
        const double mine = h.af[il] * h.af[il] + h.af[ir] * h.af[ir];
        const double fresh = share[g * 2];
        if (mine > 0.0 && (first || fresh > 0.0)) {
            if (first) {
                const double had = sh.fast[il] * sh.fast[il] + sh.fast[ir] * sh.fast[ir];
                const double w = mine / (had + mine);
                sh.fastMs[b] = lerp(sh.fastMs[b], h.fastMs[b], w);
                sh.sharedFast[b] = lerp(sh.sharedFast[b], h.common[g] * (1.0 - h.mix), w);
            }
            sh.fast[il] = sqrt(sh.fast[il] * sh.fast[il] + h.af[il] * h.af[il] * fresh);
            sh.fast[ir] = sqrt(sh.fast[ir] * sh.fast[ir] + h.af[ir] * h.af[ir] * fresh);
            if (first) {
                // It is there from the stroke's first sample.
                sh.envTo[il] = sqrt(sh.envTo[il] * sh.envTo[il] + h.af[il] * h.af[il] * fresh);
                sh.envTo[ir] = sqrt(sh.envTo[ir] * sh.envTo[ir] + h.af[ir] * h.af[ir] * fresh);
            }
        }
        if (first && h.click > 0.0 && mine > 0.0 && b >= kClickFrom) {
            // The click: over the attack at the stroke's first sample, and
            // nothing the band keeps, so the tick's ramp takes it away.
            const double over = h.click * h.click;
            sh.envTo[il] = sqrt(sh.envTo[il] * sh.envTo[il] + h.af[il] * h.af[il] * over);
            sh.envTo[ir] = sqrt(sh.envTo[ir] * sh.envTo[ir] + h.af[ir] * h.af[ir] * over);
        }
        if (!grainy) continue;
        const double whole = h.gm[b] * h.gm[b] + h.gt[b] * h.gt[b];
        if (whole <= 0.0) continue;
        if (first) {
            const double had = sh.grainS[b] * sh.grainS[b] + sh.grainY[b] * sh.grainY[b] +
                               sh.grainT[b] * sh.grainT[b] + sh.grainU[b] * sh.grainU[b];
            const double w = whole / (had + whole);
            sh.grainMs[b] = lerp(sh.grainMs[b], h.slowMs[b], w);
            sh.grainTurbMs[b] = lerp(sh.grainTurbMs[b], h.turbMs[b], w);
            sh.grainRho[b] = lerp(sh.grainRho[b], h.rho[b], w);
            sh.sharedGrain[b] = lerp(sh.sharedGrain[b], h.common[g], w);
            sh.grainBloomMs[b] = h.sbl[b];
            // Its swells may bring so little at first that the band lies
            // under what counts as rest: it is not at rest until they are
            // through, or the rest of the stroke would find no grain there.
            sh.grainy[b] = max(sh.grainy[b], 1 + max(h.swell[g * 2], h.swell[g * 2 + 1]));
        }
        const double given = share[g * 2 + 1];
        if (given <= 0.0) continue;
        const double beta = h.sb[b];
        const double keep = 1.0 - beta;
        const double pm = h.gm[b] * h.gm[b] * given;
        const double pt = h.gt[b] * h.gt[b] * given;
        sh.grainS[b] = sqrt(sh.grainS[b] * sh.grainS[b] + keep * keep * pm);
        sh.grainY[b] = sqrt(sh.grainY[b] * sh.grainY[b] + beta * beta * pm);
        sh.grainT[b] = sqrt(sh.grainT[b] * sh.grainT[b] + keep * keep * pt);
        sh.grainU[b] = sqrt(sh.grainU[b] * sh.grainU[b] + beta * beta * pt);
        if (first) {
            const double p = keep * keep * (pm + pt);
            sh.envTo[il] = sqrt(sh.envTo[il] * sh.envTo[il] + p * h.bl[b] * h.bl[b]);
            sh.envTo[ir] = sqrt(sh.envTo[ir] * sh.envTo[ir] + p * h.br[b] * h.br[b]);
        }
    }
}

// A cymbal's stroke: its noise (its fast attack and its grain, through their
// swells), and at its start its sheet's kick, unless it is all grain, and
// its body; then its bridge, a tick at a time, until its sheet's frames have
// risen.
void tickCymbalHit(Engine& e, const Kit& k, const Controls& c, Hit& h) {
    Obj& ob = e.obj[h.object];
    const bool first = h.age == 0;
    if (first) {
        ob.pitchOff = h.pitchOff;
        ob.decayOff = h.decayOff;
        ob.chokeTo = 0.0;  // a new stroke lifts the hand
        if (h.object == kHat) rebaseHat(e, k, h.openAt);
    }
    deliverNoise(e, k, h);
    if (first) {
        if (h.mix > 0.0) kickSheet(e, k, c, h);
        exciteBody(e, k, h);
        ob.dirty = true;
    }
    if (h.bridged) bridgeSheet(e, h);
    h.age += 1;
    if (h.age >= h.life) h.active = false;
}

// A stroke's next tick into its piece: the contact into the modes, the next
// share of each band's energy, and at its start what it does to the piece
// and to the other drums.
void tickHit(Engine& e, const Kit& k, const Controls& c, Hit& h) {
    Obj& ob = e.obj[h.object];
    const Model& m = k.model[h.object];
    ob.held = true;
    if (h.sheeted) {
        tickCymbalHit(e, k, c, h);
        return;
    }
    if (h.age == 0) {
        ob.bend = max(ob.bend, h.bend);
        ob.bendKeep = h.bendKeep;
        ob.pitchOff = h.pitchOff;
        ob.decayOff = h.decayOff;
        ob.damp = max(ob.damp, h.damp);
        ob.dampKeep = h.dampKeep;
        ob.lid = 1.0;
        if (h.wires >= 0) ob.wiresTo = h.wires;
        ob.chokeTo = 0.0;  // a new stroke lifts the hand
        if (h.drum && c.sympathetic > 0.0) {
            // The other drums answer: their lowest modes, and the snares' wires.
            for (int d = 0; d < kDrums; ++d) {
                if (d == h.object) continue;
                const double g = h.amp * c.sympathetic * dbToGain(k.symDb[h.object * kDrums + d]);
                if (g < kQuiet) continue;  // too little to wake it
                Obj& other = e.obj[d];
                other.symr[0] += g;
                other.symr[1] += 0.5 * g;
                other.held = true;
            }
            for (int s = 0; s < 2; ++s) {
                if (h.object == kSnare1 + s) continue;
                const double wire = s == 0 ? c.snareWires : c.snare2Wires;
                const double g =
                    h.amp * c.sympathetic * wire * dbToGain(k.wireSymDb[h.object * 2 + s]);
                if (g < kQuiet) continue;  // too little to wake it
                Obj& sn = e.obj[kSnare1 + s];
                for (int b = 0; b < kBands; ++b) {
                    const double a = g * e.wireShape[s * kBands + b];
                    sn.slow[b * 2] += a;
                    sn.slow[b * 2 + 1] += a;
                }
                sn.held = true;
            }
        }
    }
    // The contact.
    if (h.pulseAt < h.pulseLength) {
        const int n = min(e.tick, h.pulseLength - h.pulseAt);
        const double norm = 1.0 / h.pulseLength;
        int at = 0;
        for (double& p : e.pulse) {
            if (at >= n) break;
            p = (1.0 - h.pc) * norm;
            const double pc = h.pc * h.pcStep - h.ps * h.psStep;
            h.ps = h.ps * h.pcStep + h.pc * h.psStep;
            h.pc = pc;
            ++at;
        }
        for (int j = 0; j < m.modes; ++j) {
            const double gr = h.mr[j];
            const double gi = h.mi[j];
            if (gr == 0.0 && gi == 0.0) continue;
            const int base = j * ob.exStride;
            for (int i = 0; i < n; ++i) {
                const double p = e.pulse[i];
                ob.exRe[base + i] += gr * p;
                ob.exIm[base + i] += gi * p;
            }
        }
        h.pulseAt += n;
        ob.excited = true;
    }
    // The push.
    if (h.push != 0.0 && h.pushAt < h.pushLength) {
        const int n = min(e.tick, h.pushLength - h.pushAt);
        int at = 0;
        for (double& p : ob.push) {
            if (at >= n) break;
            p += h.push * (1.0 - h.tc) * h.ts;
            const double tc = h.tc * h.tcStep - h.ts * h.tsStep;
            h.ts = h.ts * h.tcStep + h.tc * h.tsStep;
            h.tc = tc;
            ++at;
        }
        h.pushAt += n;
        ob.excited = true;
    }
    // The bands' next share, each channel in its time.
    Array<double, kParts * 4> share;
    for (int ch = 0; ch < 2; ++ch) {
        const int t = h.age - h.wait[ch] + 1;
        for (int q = 0; q < kParts * 2; ++q) {
            const int i = ch * kParts * 2 + q;
            const double total = t <= 0 ? 0.0 : swellAt(t, h.swell[q]);
            share[i] = total - h.delivered[i];
            h.delivered[i] = total;
        }
    }
    for (int b = 0; b < m.bands; ++b) {
        const int g = clamp(m.part[b], 0, kParts - 1);
        for (int ch = 0; ch < 2; ++ch) {
            const int i = b * 2 + ch;
            ob.fast[i] += h.af[i] * share[ch * kParts * 2 + g * 2];
            ob.slow[i] += h.as[i] * share[ch * kParts * 2 + g * 2 + 1];
        }
    }
    h.age += 1;
    if (h.age >= h.life) h.active = false;
}

// What a tick keeps of each band's two parts, for the piece's settings and
// the hand on it.
void decays(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const bool snare = o == kSnare1 || o == kSnare2;
    // Looser wires ring longer: a snare's slow part is its wires'.
    const double wire = exp2(1.6 * (0.5 - c.wireTension));
    for (int b = 0; b < m.bands; ++b) {
        const int g = clamp(m.part[b], 0, kParts - 1);
        const double longer = snare ? wire * ob.decay : ob.decay;
        const double hand = ob.choke * m.choke[g] / 8.686;
        ob.keepFast[b] = exp(-e.dt * (1000.0 / max(m.fastMs[b] * ob.decay, 0.05) + hand));
        ob.keepSlow[b] = exp(-e.dt * (1000.0 / max(m.slowMs[b] * longer, 0.05) + hand));
    }
    // The modes under a hand.
    ob.extra = ob.choke * m.choke[0] / 8.686;
}

// ... and a cymbal's: what a tick keeps of each band's fast attack (as its
// strokes brought it, for the pedal's place and the hand) and of its grain,
// which rings by the sheet's own law (sheetDecays) a tick at a time, and
// what the pedal, its tightness and the hand do to its modes.
void cymbalDecays(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    Sheet& sh = e.sheet[sheetOf(o)];
    const double tight = tightOf(c, o, ob.open);
    const double scale = max(ob.decay * ob.decayOff, 0.05);
    const double dt = e.dt;
    for (int b = 0; b < kBands; ++b) {
        const int g = clamp(m.part[b], 0, kParts - 1);
        const double hand = ob.choke * m.choke[g] / 8.686;
        const double fast = sh.fastMs[b] * pedalLaw(k.hatFast, o, b, ob.open, ob.openRef);
        sh.keepFast[b] = exp(-e.dt * (1000.0 * tight / max(fast * ob.decay, 0.05) + hand));
        if (sh.grainy[b] == 0) continue;
        const double ring = 0.001 * sh.grainMs[b] * pedalLaw(k.hatSlow, o, b, ob.open, ob.openRef);
        const double ringT =
            0.001 * sh.grainTurbMs[b] * pedalLaw(k.hatTurb, o, b, ob.open, ob.openRef);
        const double inv = tight / (clamp(ring, 0.015, 5.0) * scale) + hand;
        const double invT = tight / (max(0.012, ringT) * scale) + hand;
        const double invB = 1000.0 / max(sh.grainBloomMs[b], 0.1) + hand;
        const double kS = exp(-dt * inv);
        const double kT = exp(-dt * invT);
        const double kY = exp(-dt * invB);
        const double diff = invB - inv;
        const double diffT = invB - invT;
        sh.grainKS[b] = kS;
        sh.grainKT[b] = kT;
        sh.grainKY[b] = kY;
        sh.grainKTr[b] = abs(diff) > 1e-4 ? invB * (kS - kY) / diff : invB * dt * kS;
        sh.grainKTrT[b] = abs(diffT) > 1e-4 ? invB * (kT - kY) / diffT : invB * dt * kT;
        // Its two channels: the piece's place and the band's own difference,
        // brought to a mean square of one.
        const double pl = ob.panL;
        const double pr = ob.panR * sh.grainRho[b];
        const double even = 1.41421356237 / sqrt(max(pl * pl + pr * pr, 1e-12));
        sh.grainL[b] = even * pl;
        sh.grainR[b] = even * pr;
    }
    ob.extra = ob.choke * m.choke[0] / 8.686;
    ob.modeScale = tight;
    if (o == kHat && ob.open != ob.openRef)
        ob.modeScale *= hatModeRing(k, ob.openRef) / hatModeRing(k, ob.open);
}

// A cymbal's control tick: its pedal and hand a tick on, each band's noise
// for the tick (its fast attack and, in power, its bridge and its grain) and
// how much of that noise its two channels share, its modes' steps, and its
// rest once nothing in it sounds.
void tickCymbal(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    Sheet& sh = e.sheet[sheetOf(o)];
    if (ob.open != ob.openTo) {
        const double step = e.dt / (0.001 * ob.openMs);
        ob.open =
            ob.open < ob.openTo ? min(ob.open + step, ob.openTo) : max(ob.open - step, ob.openTo);
        ob.dirty = true;
    }
    if (ob.choke != ob.chokeTo) {
        const double step = 1.5 * e.dt * 1000.0 / max(m.chokeMs, 1.0);
        ob.choke = ob.choke < ob.chokeTo ? min(ob.choke + step, ob.chokeTo) : ob.chokeTo;
        ob.dirty = true;
    }
    if (ob.dirty) {
        cymbalDecays(e, k, c, o);
        ob.dirty = false;
    }
    bool any = false;
    // The hand's own sound: a little of what the sheet's low bands hold.
    if (ob.grabbed > 0.0) {
        const double g = dbToGain(m.grab) * ob.grabbed * 0.1 * sh.top;
        for (int b = 0; b < kBands; ++b) {
            if (m.part[b] > 1 || sh.bandOn[b] == 0) continue;
            sh.fast[b * 2] += g;
            sh.fast[b * 2 + 1] += g;
        }
        ob.grabbed = 0.0;
    }
    for (int b = 0; b < kBands; ++b) {
        if (sh.bandOn[b] == 0) continue;
        bool sounding = false;
        // The grain a tick on: each share by its ring, and what its
        // reservoir gives it.
        const bool grainy = sh.grainy[b] != 0;
        double grain = 0.0;
        if (grainy) {
            const double y = sh.grainY[b];
            const double u = sh.grainU[b];
            const double gs = sh.grainKS[b] * sh.grainS[b] + sh.grainKTr[b] * y;
            const double gt = sh.grainKT[b] * sh.grainT[b] + sh.grainKTrT[b] * u;
            sh.grainS[b] = gs;
            sh.grainT[b] = gt;
            sh.grainY[b] = sh.grainKY[b] * y;
            sh.grainU[b] = sh.grainKY[b] * u;
            grain = gs * gs + gt * gt;
            if (y > kQuiet || u > kQuiet) sounding = true;
            if (sh.grainy[b] > 1) {
                sh.grainy[b] -= 1;
                sounding = true;
            }
        }
        double heard = 0.0;
        double alike = 0.0;
        for (int ch = 0; ch < 2; ++ch) {
            const int i = b * 2 + ch;
            const double f = sh.fast[i] * sh.keepFast[b];
            sh.fast[i] = f;
            // The bridge adds in power: it and the attack are different
            // sounds. So does the grain.
            double to = sqrt(f * f + sh.bridge[i]);
            if (grainy) {
                const double gain = ch == 0 ? sh.grainL[b] : sh.grainR[b];
                const double own = grain * gain * gain;
                to = sqrt(f * f + sh.bridge[i] + own);
                heard += to * to;
                alike += sh.sharedFast[b] * f * f + sh.sharedGrain[b] * own;
            } else if (sh.sharedFast[b] > 0.0) {
                heard += to * to;
                alike += sh.sharedFast[b] * f * f;
            }
            sh.bridge[i] = 0.0;
            sh.env[i] = sh.envTo[i];
            sh.envTo[i] = to;
            sh.slope[i] = (to - sh.env[i]) / e.tick;
            if (to > kQuiet || sh.env[i] > kQuiet) sounding = true;
        }
        // The band's noise is alike in the two channels by the share of it
        // that is (the bridge is the sheet's, and no more alike than the
        // sheet): each channel's own noise mixed into the other's by half
        // the angle whose sine that share is.
        if (alike > 0.0 && heard > 0.0) {
            const double share = min(alike / heard, 0.98);
            const double same = sqrt(0.5 * (1.0 + sqrt(1.0 - share * share)));
            sh.same[b] = same;
            sh.cross[b] = 0.5 * share / same;
        } else {
            sh.same[b] = 1.0;
            sh.cross[b] = 0.0;
        }
        if (sounding) {
            if (sh.noisy[b] == 0) warmBand(sh, b);
            sh.noisy[b] = 1;
            any = true;
        } else if (sh.noisy[b] != 0 || grainy) {
            // Gone quiet: it starts again from its rest.
            sh.noisy[b] = 0;
            sh.grainy[b] = 0;
            sh.grainS[b] = 0.0;
            sh.grainY[b] = 0.0;
            sh.grainT[b] = 0.0;
            sh.grainU[b] = 0.0;
            sh.sharedFast[b] = 0.0;
            sh.sharedGrain[b] = 0.0;
            for (int ch = 0; ch < 2; ++ch) {
                const int i = b * 2 + ch;
                sh.fast[i] = 0.0;
                sh.env[i] = 0.0;
                sh.envTo[i] = 0.0;
                sh.slope[i] = 0.0;
            }
        }
    }
    // The modes: each one's step for the tick, and its rest once it has
    // rung out.
    const double steady = ob.pitchOff == 0.0 ? 0.0 : exp2(ob.pitchOff / 12.0) - 1.0;
    const double faster = ob.modeScale / max(ob.decay * ob.decayOff, 0.05);
    double energy = 0.0;
    for (int j = 0; j < kModes; ++j) {
        if (ob.modeLive[j] == 0) continue;
        const double own = ob.zr[j] * ob.zr[j] + ob.zi[j] * ob.zi[j];
        const double rown = ob.rzr[j] * ob.rzr[j] + ob.rzi[j] * ob.rzi[j];
        if (own <= kQuiet * kQuiet || ob.modeOn[j] == 0) {
            ob.modeLive[j] = 0;
            ob.riseLive[j] = 0;
            ob.voiceBin[j] = -1;
            ob.zr[j] = 0.0;
            ob.zi[j] = 0.0;
            ob.rzr[j] = 0.0;
            ob.rzi[j] = 0.0;
            continue;
        }
        energy += own;
        const double x = min((ob.rate[j] * faster + ob.extra) / e.fs, 1.0);
        const double r = 1.0 - x + 0.5 * x * x;
        const double d = clamp(ob.angle[j] * steady, -0.3, 0.3);
        const double d2 = d * d;
        const double cd = 1.0 - 0.5 * d2 + d2 * d2 / 24.0;
        const double sd = d * (1.0 - d2 / 6.0 + d2 * d2 / 120.0);
        const double crBase = ob.br[j] * cd - ob.bi[j] * sd;
        const double ciBase = ob.bi[j] * cd + ob.br[j] * sd;
        ob.cr[j] = r * crBase;
        ob.ci[j] = r * ciBase;
        if (rown > 1e-4 * kQuiet * kQuiet) {
            const double rx = min(x + ob.rise[j] / e.fs, 1.0);
            const double rr = 1.0 - rx + 0.5 * rx * rx;
            ob.rcr[j] = rr * crBase;
            ob.rci[j] = rr * ciBase;
            ob.riseLive[j] = 1;
        } else {
            ob.riseLive[j] = 0;
            ob.rzr[j] = 0.0;
            ob.rzi[j] = 0.0;
        }
    }
    ob.energy = energy;
    if (energy > 0.0) any = true;
    // A cymbal rings while its sheet does or a stroke waits for it; the
    // editor sees the sheet's level too.
    if (sh.live || sh.kicks > 0) any = true;
    ob.ringing = any || ob.held;
    ob.level = max(ob.level * e.levelKeep, 1.41421356237 * sh.top);
}

// A piece's control tick: its hand and wires a tick on, each band's level
// for the tick, the modes' steps, and its rest once nothing in it sounds.
// A cymbal has its own.
void tickObject(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    if (!ob.ringing && !ob.held) {
        ob.level = 0.0;
        return;
    }
    const Model& m = k.model[o];
    const int sp = sheetOf(o);
    if (sp >= 0 && e.sheet[sp].on) {
        tickCymbal(e, k, c, o);
        return;
    }
    // A hand bites over its own time; the wires come on or off over 4 ms.
    if (ob.choke != ob.chokeTo) {
        const double step = 1.5 * e.dt * 1000.0 / max(m.chokeMs, 1.0);
        ob.choke = ob.choke < ob.chokeTo ? min(ob.choke + step, ob.chokeTo) : ob.chokeTo;
        ob.dirty = true;
    }
    if (ob.wires != ob.wiresTo) {
        const double step = e.dt / 0.004;
        ob.wires = ob.wires < ob.wiresTo ? min(ob.wires + step, ob.wiresTo)
                                         : max(ob.wires - step, ob.wiresTo);
    }
    if (ob.dirty) {
        decays(e, k, c, o);
        ob.dirty = false;
    }
    if (ob.lidOn) {
        // The lid's place this tick, between its rest and wide open, and
        // its two sections there (a fourth-order Butterworth).
        // Once it has closed, the filter stays as it is until a stroke.
        ob.lid *= ob.lidKeep;
        if (ob.lid < 1e-4) ob.lid = 0.0;
        if (ob.lid > 0.0 || !ob.lidSettled) {
            const double w = twoPi * m.lidHz * exp(ob.lid * ob.lidSpan) / e.fs;
            const double cw = cos(w);
            const double sw = sin(w);
            for (int q = 0; q < 2; ++q) {
                const double alpha = sw * (q == 0 ? 0.923879533 : 0.382683432);
                const double norm = 1.0 / (1.0 + alpha);
                ob.lc[q * 3] = 0.5 * (1.0 - cw) * norm;
                ob.lc[q * 3 + 1] = -2.0 * cw * norm;
                ob.lc[q * 3 + 2] = (1.0 - alpha) * norm;
            }
            ob.lidSettled = ob.lid == 0.0;
        }
    }
    bool any = false;
    // The hand's own sound: a little of what its low bands hold.
    if (ob.grabbed > 0.0) {
        const double g = dbToGain(m.grab) * ob.grabbed;
        for (int b = 0; b < m.bands; ++b) {
            if (m.part[b] > 1) continue;
            for (int ch = 0; ch < 2; ++ch) ob.fast[b * 2 + ch] += g * ob.slow[b * 2 + ch];
        }
        ob.grabbed = 0.0;
    }
    // The shimmer's next turn: each band's level wanders toward a new
    // random place a few times a second.
    const double depth = ob.shimDepth;
    const double chase = ob.shimChase;
    if (depth > 0.0) {
        ob.shimCount += 1;
        if (ob.shimCount >= ob.shimPeriod) {
            ob.shimCount = 0;
            ob.shimTurn += 1;
            for (int i = 0; i < m.bands * 2; ++i)
                ob.shimTo[i] = scatter(kSeed + 101 * (o + 1), ob.shimTurn, i);
        }
    }
    for (int b = 0; b < m.bands; ++b) {
        if (ob.bandOn[b] == 0) continue;
        bool sounding = false;
        bool slowAlive = false;
        for (int ch = 0; ch < 2; ++ch) {
            const int i = b * 2 + ch;
            const double f = ob.fast[i] * ob.keepFast[b];
            const double s = ob.slow[i] * ob.keepSlow[b];
            ob.fast[i] = f;
            ob.slow[i] = s;
            ob.shim[i] += (ob.shimTo[i] - ob.shim[i]) * chase;
            const double to = (f + s) * (1.0 + depth * ob.shim[i]);
            ob.env[i] = ob.envTo[i];
            ob.envTo[i] = to;
            ob.slope[i] = (to - ob.env[i]) / e.tick;
            if (to > kQuiet || ob.env[i] > kQuiet) sounding = true;
            if (s > kQuiet) slowAlive = true;
        }
        if (sounding) {
            ob.live[b] = 1;
            any = true;
        } else if (ob.live[b] != 0) {
            // Gone quiet: it starts again from nothing.
            ob.live[b] = 0;
            for (int ch = 0; ch < 2; ++ch) {
                const int i = b * 2 + ch;
                ob.fast[i] = 0.0;
                if (!slowAlive) ob.slow[i] = 0.0;
                ob.env[i] = 0.0;
                ob.envTo[i] = 0.0;
                ob.slope[i] = 0.0;
                ob.s1[i] = 0.0;
                ob.s2[i] = 0.0;
            }
        }
    }
    // The modes: what other drums put in, the bend and the damping letting
    // go, and each one's step for the tick.
    if (m.modes > 0) {
        for (int j = 0; j < 2; ++j) {
            ob.zr[j] += ob.symr[j] * ob.er[j];
            ob.zi[j] += ob.symr[j] * ob.ei[j];
            ob.symr[j] = 0.0;
        }
        ob.bend *= ob.bendKeep;
        ob.damp *= ob.dampKeep;
        if (abs(ob.bend) < 1e-5) ob.bend = 0.0;
        if (ob.damp < 1e-5) ob.damp = 0.0;
        const double sharp = ob.bend == 0.0 ? 0.0 : exp2(ob.bend / 12.0) - 1.0;
        const double steady = ob.pitchOff == 0.0 ? 0.0 : exp2(ob.pitchOff / 12.0) - 1.0;
        const double modeDecay = ob.decay * ob.decayOff;
        double energy = 0.0;
        for (int j = 0; j < m.modes; ++j) {
            if (ob.modeOn[j] == 0) continue;
            const double x =
                (ob.rate[j] / modeDecay + ob.damp * m.early[j] + ob.wires * m.wire[j] + ob.extra) /
                e.fs;
            const double r = max(1.0 - x + 0.5 * x * x, 0.0);
            const double d = clamp(ob.angle[j] * (sharp * m.glide[j] + steady), -0.3, 0.3);
            const double d2 = d * d;
            const double cd = 1.0 - 0.5 * d2 + d2 * d2 / 24.0;
            const double sd = d * (1.0 - d2 / 6.0 + d2 * d2 / 120.0);
            const double crBase = ob.br[j] * cd - ob.bi[j] * sd;
            const double ciBase = ob.bi[j] * cd + ob.br[j] * sd;
            ob.cr[j] = r * crBase;
            ob.ci[j] = r * ciBase;
            // A mode that has rung out rests until the next stroke.
            const double own = ob.zr[j] * ob.zr[j] + ob.zi[j] * ob.zi[j];
            if (own > kQuiet * kQuiet || ob.excited) {
                ob.modeLive[j] = 1;
                energy += own;
            } else if (ob.modeLive[j] != 0) {
                ob.modeLive[j] = 0;
                ob.zr[j] = 0.0;
                ob.zi[j] = 0.0;
            }
        }
        ob.energy = energy;
        if (energy > 0.0 || ob.excited) any = true;
    }
    ob.ringing = any || ob.held;
    ob.level *= e.levelKeep;
}

// The kit's control tick, when the tick's phase is 0: the sheets' rings a
// tick on, last tick's strokes cleared from the pieces, the sheets' slot of
// the hop, each stroke's next share delivered, each piece set for the tick.
void tickEngine(Engine& e, const Kit& k, const Controls& c) {
    for (SheetBus& bus : e.bus) {
        if (bus.olaL.size() == 0) continue;
        for (int i = 0; i < e.tick; ++i) {
            const int at = (e.readAt + i) & e.mask;
            bus.olaL[at] = 0.0f;
            bus.olaR[at] = 0.0f;
        }
    }
    e.readAt = (e.readAt + e.tick) & e.mask;
    for (int o = 0; o < kObjects; ++o) {
        Obj& ob = e.obj[o];
        ob.held = false;
        if (ob.excited) {
            const int modes = k.model[o].modes;
            const int stride = ob.exStride;
            for (int j = 0; j < modes; ++j) {
                const int base = j * stride;
                for (int i = 0; i < e.tick; ++i) {
                    ob.exRe[base + i] = 0.0;
                    ob.exIm[base + i] = 0.0;
                }
            }
            ob.push.fill(0.0);
            ob.excited = false;
        }
    }
    tickSheets(e, k, c);
    for (int v = 0; v < kHits; ++v)
        if (e.hit[v].active) tickHit(e, k, c, e.hit[v]);
    for (int o = 0; o < kObjects; ++o) tickObject(e, k, c, o);
    e.slot = e.slot + 1 >= kSlots ? 0 : e.slot + 1;
}

// --- a piece's sound -----------------------------------------------------------------------

// n frames of band b of a piece added to its group's frames: each channel
// its own noise times its level's ramp (which runs on in `env` from one call
// to the next, so a tick cut in two by a block's end plays the same
// samples), through the band's filter.
void runBand(Obj& ob, int b, Array<Frame, kMaxTick>& to, int n) {
    const double b0 = ob.b0[b] * ob.scale;
    const double a1 = ob.a1[b];
    const double a2 = ob.a2[b];
    const int il = b * 2;
    const int ir = b * 2 + 1;
    double levelL = ob.env[il];
    double levelR = ob.env[ir];
    const double stepL = ob.slope[il];
    const double stepR = ob.slope[ir];
    double l1 = ob.s1[il];
    double l2 = ob.s2[il];
    double r1 = ob.s1[ir];
    double r2 = ob.s2[ir];
    int seedL = ob.noise[il];
    int seedR = ob.noise[ir];
    int at = 0;
    for (Frame& f : to) {
        if (at >= n) break;
        seedL = seedL * 1664525 + 1013904223;
        seedR = seedR * 1664525 + 1013904223;
        levelL += stepL;
        levelR += stepR;
        const double xl = b0 * levelL * (seedL >> 8);
        const double xr = b0 * levelR * (seedR >> 8);
        const double yl = xl + l1;
        const double yr = xr + r1;
        l1 = l2 - a1 * yl;
        r1 = r2 - a1 * yr;
        l2 = -xl - a2 * yl;
        r2 = -xr - a2 * yr;
        f.l += yl;
        f.r += yr;
        ++at;
    }
    ob.env[il] = levelL;
    ob.env[ir] = levelR;
    ob.s1[il] = l1;
    ob.s2[il] = l2;
    ob.s1[ir] = r1;
    ob.s2[ir] = r2;
    ob.noise[il] = seedL;
    ob.noise[ir] = seedR;
}

// n frames of a piece's modes added to its frames, from frame `at` of the
// tick: each a turn and a decay, plus this tick's strokes; a rising mode
// with its counter-phasor, a turned one with its other half in the right
// channel.
void runModes(Engine& e, Obj& ob, int modes, int at, int n) {
    const int stride = ob.exStride;
    for (int j = 0; j < modes; ++j) {
        if (ob.modeOn[j] == 0 || ob.modeLive[j] == 0) continue;
        const double cr = ob.cr[j];
        const double ci = ob.ci[j];
        double zr = ob.zr[j];
        double zi = ob.zi[j];
        const int base = j * stride + at;
        int i = 0;
        const double gl = ob.gl[j];
        const double gr = ob.gr[j];
        const double gq = ob.gq[j];
        if (ob.riseLive[j] != 0) {
            const double rcr = ob.rcr[j];
            const double rci = ob.rci[j];
            double rzr = ob.rzr[j];
            double rzi = ob.rzi[j];
            if (ob.excited) {
                for (Frame& f : e.out) {
                    if (i >= n) break;
                    const double exr = ob.exRe[base + i];
                    const double exi = ob.exIm[base + i];
                    const double re = zr * cr - zi * ci + exr;
                    zi = zr * ci + zi * cr + exi;
                    zr = re;
                    const double rre = rzr * rcr - rzi * rci - exr;
                    rzi = rzr * rci + rzi * rcr - exi;
                    rzr = rre;
                    const double sr = zr + rzr;
                    const double si = zi + rzi;
                    f.l += gl * si;
                    f.r += gr * si + gq * sr;
                    ++i;
                }
            } else {
                for (Frame& f : e.out) {
                    if (i >= n) break;
                    const double re = zr * cr - zi * ci;
                    zi = zr * ci + zi * cr;
                    zr = re;
                    const double rre = rzr * rcr - rzi * rci;
                    rzi = rzr * rci + rzi * rcr;
                    rzr = rre;
                    const double sr = zr + rzr;
                    const double si = zi + rzi;
                    f.l += gl * si;
                    f.r += gr * si + gq * sr;
                    ++i;
                }
            }
            ob.rzr[j] = rzr;
            ob.rzi[j] = rzi;
        } else if (gq != 0.0) {
            // A turned mode: the right channel hears it further round.
            if (ob.excited) {
                for (Frame& f : e.out) {
                    if (i >= n) break;
                    const double re = zr * cr - zi * ci + ob.exRe[base + i];
                    zi = zr * ci + zi * cr + ob.exIm[base + i];
                    zr = re;
                    f.l += gl * zi;
                    f.r += gr * zi + gq * zr;
                    ++i;
                }
            } else {
                for (Frame& f : e.out) {
                    if (i >= n) break;
                    const double re = zr * cr - zi * ci;
                    zi = zr * ci + zi * cr;
                    zr = re;
                    f.l += gl * zi;
                    f.r += gr * zi + gq * zr;
                    ++i;
                }
            }
        } else if (ob.excited) {
            for (Frame& f : e.out) {
                if (i >= n) break;
                const double re = zr * cr - zi * ci + ob.exRe[base + i];
                zi = zr * ci + zi * cr + ob.exIm[base + i];
                zr = re;
                f.l += gl * zi;
                f.r += gr * zi;
                ++i;
            }
        } else {
            for (Frame& f : e.out) {
                if (i >= n) break;
                const double re = zr * cr - zi * ci;
                zi = zr * ci + zi * cr;
                zr = re;
                f.l += gl * zi;
                f.r += gr * zi;
                ++i;
            }
        }
        ob.zr[j] = zr;
        ob.zi[j] = zi;
    }
}

// n frames of band b of a cymbal's noise added to its frames: each channel
// its own white noise, complex, through the band's two poles, the real part
// times the band's level as it ramps (which runs on in `env` from one call
// to the next, so a tick cut in two by a block's end plays the same
// samples). The noise itself never changes with the level: the level is the
// sound's envelope exactly, and the band's filter is never in its way. A
// band whose channels share some of their noise (a short stroke's grain)
// has each channel's mixed into the other's first.
void runNoise(Sheet& sh, int b, Array<Frame, kMaxTick>& to, int n) {
    const double p1r = sh.pole[b * 4];
    const double p1i = sh.pole[b * 4 + 1];
    const double p2r = sh.pole[b * 4 + 2];
    const double p2i = sh.pole[b * 4 + 3];
    const double unit = sh.unit[b];
    const double same = sh.same[b];
    const double cross = sh.cross[b];
    const bool shared = cross != 0.0;
    const int il = b * 2;
    const int ir = b * 2 + 1;
    double levelL = sh.env[il];
    double levelR = sh.env[ir];
    const double stepL = sh.slope[il];
    const double stepR = sh.slope[ir];
    double l1r = sh.state[b * 8];
    double l1i = sh.state[b * 8 + 1];
    double l2r = sh.state[b * 8 + 2];
    double l2i = sh.state[b * 8 + 3];
    double r1r = sh.state[b * 8 + 4];
    double r1i = sh.state[b * 8 + 5];
    double r2r = sh.state[b * 8 + 6];
    double r2i = sh.state[b * 8 + 7];
    int seedL = sh.seed[il];
    int seedR = sh.seed[ir];
    int at = 0;
    for (Frame& f : to) {
        if (at >= n) break;
        seedL = seedL * 1664525 + 1013904223;
        const double xlr = seedL >> 8;
        seedL = seedL * 1664525 + 1013904223;
        const double xli = seedL >> 8;
        seedR = seedR * 1664525 + 1013904223;
        const double xrr = seedR >> 8;
        seedR = seedR * 1664525 + 1013904223;
        const double xri = seedR >> 8;
        const double a = p1r * l1r - p1i * l1i + xlr;
        l1i = p1r * l1i + p1i * l1r + xli;
        l1r = a;
        const double c = p2r * l2r - p2i * l2i + l1r;
        l2i = p2r * l2i + p2i * l2r + l1i;
        l2r = c;
        const double d = p1r * r1r - p1i * r1i + xrr;
        r1i = p1r * r1i + p1i * r1r + xri;
        r1r = d;
        const double g = p2r * r2r - p2i * r2i + r1r;
        r2i = p2r * r2i + p2i * r2r + r1i;
        r2r = g;
        levelL += stepL;
        levelR += stepR;
        if (shared) {
            f.l += (same * l2r + cross * r2r) * unit * levelL;
            f.r += (same * r2r + cross * l2r) * unit * levelR;
        } else {
            f.l += l2r * unit * levelL;
            f.r += r2r * unit * levelR;
        }
        ++at;
    }
    sh.env[il] = levelL;
    sh.env[ir] = levelR;
    sh.state[b * 8] = l1r;
    sh.state[b * 8 + 1] = l1i;
    sh.state[b * 8 + 2] = l2r;
    sh.state[b * 8 + 3] = l2i;
    sh.state[b * 8 + 4] = r1r;
    sh.state[b * 8 + 5] = r1i;
    sh.state[b * 8 + 6] = r2r;
    sh.state[b * 8 + 7] = r2i;
    sh.seed[il] = seedL;
    sh.seed[ir] = seedR;
}

// A piece's loudest lately, for the editor.
void topLevel(Engine& e, Obj& ob, int n) {
    double top = ob.level;
    int i = 0;
    for (Frame& f : e.out) {
        if (i >= n) break;
        const double a = f.l < 0.0 ? -f.l : f.l;
        const double b = f.r < 0.0 ? -f.r : f.r;
        if (a > top) top = a;
        if (b > top) top = b;
        ++i;
    }
    ob.level = top;
}

// n frames of a cymbal from frame `at` of the tick: its noise and its
// modes. (Its sheet's frames play from their bus.)
void renderCymbal(Engine& e, int o, int at, int n) {
    Obj& ob = e.obj[o];
    Sheet& sh = e.sheet[sheetOf(o)];
    int i = 0;
    for (Frame& f : e.out) {
        if (i >= n) break;
        f.l = 0.0;
        f.r = 0.0;
        ++i;
    }
    for (int b = 0; b < kBands; ++b)
        if (sh.noisy[b] != 0) runNoise(sh, b, e.out, n);
    if (ob.energy > 0.0) runModes(e, ob, kModes, at, n);
    topLevel(e, ob, n);
}

void renderObject(Engine& e, const Kit& k, int o, int at, int n) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const int sp = sheetOf(o);
    if (sp >= 0 && e.sheet[sp].on) {
        renderCymbal(e, o, at, n);
        return;
    }
    bool noisy = false;
    for (int b = 0; b < m.bands; ++b)
        if (ob.live[b] != 0) noisy = true;
    // Whether the noise's filters run is settled once a tick, and they are
    // put to rest only at its end, so that a tick cut in two plays the same.
    const bool last = at + n >= e.tick;
    if (at == 0) {
        ob.hpRun = ob.hpOn && (noisy || abs(ob.hs[0]) + abs(ob.hs[2]) > kFloor);
        ob.lidRun =
            ob.lidOn &&
            (noisy || abs(ob.ls[0]) + abs(ob.ls[2]) + abs(ob.ls[4]) + abs(ob.ls[6]) > kFloor);
    }
    // The bands, each channel of each into its group. Only the groups that
    // have a band sounding are cleared, and mixed below.
    bool low = false;
    bool mid = false;
    bool high = false;
    if (noisy) {
        for (int b = 0; b < m.bands; ++b) {
            if (ob.live[b] == 0) continue;
            const int g = clamp(m.part[b], 0, kParts - 1);
            auto& group = e.part[g];
            if (g == 0 ? !low : (g == 1 ? !mid : !high)) {
                int i = 0;
                for (Frame& f : group) {
                    if (i >= n) break;
                    f.l = 0.0;
                    f.r = 0.0;
                    ++i;
                }
                if (g == 0) low = true;
                if (g == 1) mid = true;
                if (g == 2) high = true;
            }
            runBand(ob, b, group, n);
        }
    }
    // Then, a frame at a time: each group's channels mixed into each other
    // for their correlation, the noise's high-pass (it runs while anything
    // is left in it), its lid, and the strokes' push as it is.
    {
        auto& group0 = e.part[0];
        auto& group1 = e.part[1];
        auto& group2 = e.part[2];
        const double same0 = ob.mixSame[0];
        const double same1 = ob.mixSame[1];
        const double same2 = ob.mixSame[2];
        const double cross0 = ob.mixCross[0];
        const double cross1 = ob.mixCross[1];
        const double cross2 = ob.mixCross[2];
        const bool hp = ob.hpRun;
        const double hb = ob.hb;
        const double ha1 = ob.ha1;
        const double ha2 = ob.ha2;
        double hl1 = ob.hs[0];
        double hl2 = ob.hs[1];
        double hr1 = ob.hs[2];
        double hr2 = ob.hs[3];
        const bool lid = ob.lidRun;
        const double pb = ob.lc[0];
        const double pa1 = ob.lc[1];
        const double pa2 = ob.lc[2];
        const double qb = ob.lc[3];
        const double qa1 = ob.lc[4];
        const double qa2 = ob.lc[5];
        double pl1 = ob.ls[0];
        double pl2 = ob.ls[1];
        double pr1 = ob.ls[2];
        double pr2 = ob.ls[3];
        double ql1 = ob.ls[4];
        double ql2 = ob.ls[5];
        double qr1 = ob.ls[6];
        double qr2 = ob.ls[7];
        const bool pushed = ob.excited;
        const double panL = ob.panL;
        const double panR = ob.panR;
        int i = 0;
        for (Frame& f : e.out) {
            if (i >= n) break;
            double l = 0.0;
            double r = 0.0;
            if (low) {
                const Frame& p = group0[i];
                l += same0 * p.l + cross0 * p.r;
                r += same0 * p.r + cross0 * p.l;
            }
            if (mid) {
                const Frame& p = group1[i];
                l += same1 * p.l + cross1 * p.r;
                r += same1 * p.r + cross1 * p.l;
            }
            if (high) {
                const Frame& p = group2[i];
                l += same2 * p.l + cross2 * p.r;
                r += same2 * p.r + cross2 * p.l;
            }
            if (hp) {
                const double xl = hb * l;
                const double yl = xl + hl1;
                hl1 = hl2 - 2.0 * xl - ha1 * yl;
                hl2 = xl - ha2 * yl;
                l = yl;
                const double xr = hb * r;
                const double yr = xr + hr1;
                hr1 = hr2 - 2.0 * xr - ha1 * yr;
                hr2 = xr - ha2 * yr;
                r = yr;
            }
            if (lid) {
                const double xl = pb * l;
                const double yl = xl + pl1;
                pl1 = pl2 + 2.0 * xl - pa1 * yl;
                pl2 = xl - pa2 * yl;
                const double xr = pb * r;
                const double yr = xr + pr1;
                pr1 = pr2 + 2.0 * xr - pa1 * yr;
                pr2 = xr - pa2 * yr;
                const double ul = qb * yl;
                const double vl = ul + ql1;
                ql1 = ql2 + 2.0 * ul - qa1 * vl;
                ql2 = ul - qa2 * vl;
                l = vl;
                const double ur = qb * yr;
                const double vr = ur + qr1;
                qr1 = qr2 + 2.0 * ur - qa1 * vr;
                qr2 = ur - qa2 * vr;
                r = vr;
            }
            if (pushed) {
                const double push = ob.push[at + i];
                l += panL * push;
                r += panR * push;
            }
            f.l = l;
            f.r = r;
            ++i;
        }
        if (hp) {
            if (last && !noisy && abs(hl1) + abs(hr1) < kFloor) {
                hl1 = 0.0;
                hl2 = 0.0;
                hr1 = 0.0;
                hr2 = 0.0;
            }
            ob.hs[0] = hl1;
            ob.hs[1] = hl2;
            ob.hs[2] = hr1;
            ob.hs[3] = hr2;
        }
        if (lid) {
            if (last && !noisy && abs(pl1) + abs(pr1) < kFloor) {
                pl1 = 0.0;
                pl2 = 0.0;
                pr1 = 0.0;
                pr2 = 0.0;
            }
            if (last && !noisy && abs(ql1) + abs(qr1) < kFloor) {
                ql1 = 0.0;
                ql2 = 0.0;
                qr1 = 0.0;
                qr2 = 0.0;
            }
            ob.ls[0] = pl1;
            ob.ls[1] = pl2;
            ob.ls[2] = pr1;
            ob.ls[3] = pr2;
            ob.ls[4] = ql1;
            ob.ls[5] = ql2;
            ob.ls[6] = qr1;
            ob.ls[7] = qr2;
        }
    }
    if (ob.energy > 0.0 || ob.excited) runModes(e, ob, m.modes, at, n);
    topLevel(e, ob, n);
}

// --- the room ------------------------------------------------------------------------------

// Its rings, for the longest space at this rate.
void sizeRoom(Room& r, double fs) {
    int early = 1024;
    while (early < 0.13 * fs) early *= 2;
    int line = 1024;
    while (line < 0.08 * fs) line *= 2;
    r.early.resize(2 * early);
    r.lines.resize(kLines * line);
    r.earlyMask = early - 1;
    r.lineMask = line - 1;
    r.lineStride = line;
}

// The room for a space (0 studio, 1 booth, 2 live room, 3 hall, 4 dry) and
// a decay scale: the studio is the measured room, the rest designed from it.
void setRoom(Room& r, const Kit& k, int space, double decay, double fs) {
    const bool booth = space == 1;
    const bool live = space == 2;
    const bool hall = space == 3;
    r.on = space != 4;
    const double reach = hall ? 3.2 : (live ? 1.9 : (booth ? 0.55 : 1.0));
    const double before = hall ? 18.0 : 0.0;
    const double trim = booth ? -3.0 : 0.0;
    for (int j = 0; j < kTaps; ++j) {
        Tap& t = r.tap[j];
        const double ms = before + k.tapMs[j] * reach;
        t.l = max(1, roundToInt(ms * 0.001 * fs));
        t.r = max(1, roundToInt((ms + (j % 2 == 0 ? 0.23 : -0.19)) * 0.001 * fs));
        const double g = dbToGain(k.tapDb[j] + trim);
        const double lean = j % 2 == 0 ? 0.75 : -0.75;
        t.gainL = g * dbToGain(lean);
        t.gainR = g * dbToGain(-lean);
    }
    double low = hall ? 2.2 : (live ? 0.9 : (booth ? 0.15 : k.roomLow));
    double high = hall ? 1.0 : (live ? 0.5 : (booth ? 0.08 : k.roomHigh));
    low *= decay;
    high *= decay;
    r.tail = low;
    const double size = hall ? 3.3 : (live ? 2.0 : (booth ? 0.7 : 1.0));
    const Array<double, kLines> ms = {7.3, 9.1, 11.3, 13.7, 15.1, 17.9, 19.7, 22.3};
    for (int j = 0; j < kLines; ++j) {
        Line& ln = r.line[j];
        ln.length = clamp(roundToInt(ms[j] * size * 0.001 * fs), 2, r.lineMask);
        const double d = ln.length / fs;
        ln.gain = dbToGain(-60.0 * d / low);
        // A one-pole low-pass that takes the 8 kHz decay down to `high`.
        const double drop = dbToGain(-60.0 * d * (1.0 / high - 1.0 / low));
        const double fc = min(8000.0 / sqrt(max(1.0 / (drop * drop) - 1.0, 1e-6)), 0.45 * fs);
        ln.cut = 1.0 - exp(-twoPi * fc / fs);
    }
    r.inK = 1.0 - exp(-twoPi * min(k.roomCut, 0.45 * fs) / fs);
    r.lowK = k.roomFloor > 0.0 ? 1.0 - exp(-twoPi * min(k.roomFloor, 0.45 * fs) / fs) : 0.0;
    r.wet = dbToGain(k.roomWet + (hall ? 4.0 : (live ? 3.0 : 0.0)));
}

void clearRoom(Room& r) {
    for (int i = 0; i < r.early.size(); ++i) r.early[i] = 0.0;
    for (int i = 0; i < r.lines.size(); ++i) r.lines[i] = 0.0;
    for (Line& ln : r.line) {
        ln.state = 0.0;
        ln.out = 0.0;
    }
    r.inL = 0.0;
    r.inR = 0.0;
    r.lowL = 0.0;
    r.lowR = 0.0;
    r.earlyAt = 0;
    r.lineAt = 0;
    r.quiet = 1 << 20;
}

// n frames through the room, in place: what goes in comes back as what the
// room adds to it. It rests once it has been silent for longer than its
// rings.
void runRoom(Room& r, Array<Frame, kMaxTick>& io, int n) {
    const int stride = r.earlyMask + 1;
    const double hh = 0.35355339059327373;  // 1 / sqrt(8)
    int i = 0;
    for (Frame& f : io) {
        if (i >= n) break;
        ++i;
        const double l = f.l;
        const double rt = f.r;
        f.l = 0.0;
        f.r = 0.0;
        if (!r.on) continue;
        if (l != 0.0 || rt != 0.0) r.quiet = 0;
        if (r.quiet > r.earlyMask + r.lineMask + 2) continue;
        r.inL += (l - r.inL) * r.inK;
        r.inR += (rt - r.inR) * r.inK;
        // The early reflections carry what is above the room's floor: the
        // low partials reach the pair as they left the piece.
        r.lowL += (r.inL - r.lowL) * r.lowK;
        r.lowR += (r.inR - r.lowR) * r.lowK;
        r.earlyAt = (r.earlyAt + 1) & r.earlyMask;
        r.early[r.earlyAt] = r.inL - r.lowL;
        r.early[stride + r.earlyAt] = r.inR - r.lowR;
        double el = 0.0;
        double er = 0.0;
        for (Tap& t : r.tap) {
            el += t.gainL * r.early[(r.earlyAt - t.l) & r.earlyMask];
            er += t.gainR * r.early[stride + ((r.earlyAt - t.r) & r.earlyMask)];
        }
        // The lines, each through its low-pass and decay, then a Hadamard matrix.
        int j = 0;
        for (Line& ln : r.line) {
            const double rd =
                r.lines[j * r.lineStride + ((r.lineAt - (ln.length - 1)) & r.lineMask)];
            ln.state += (rd - ln.state) * ln.cut;
            ln.out = ln.state * ln.gain;
            ++j;
        }
        const double o0 = r.line[0].out;
        const double o1 = r.line[1].out;
        const double o2 = r.line[2].out;
        const double o3 = r.line[3].out;
        const double o4 = r.line[4].out;
        const double o5 = r.line[5].out;
        const double o6 = r.line[6].out;
        const double o7 = r.line[7].out;
        const double a0 = o0 + o1;
        const double a1 = o0 - o1;
        const double a2 = o2 + o3;
        const double a3 = o2 - o3;
        const double a4 = o4 + o5;
        const double a5 = o4 - o5;
        const double a6 = o6 + o7;
        const double a7 = o6 - o7;
        const double c0 = a0 + a2;
        const double c1 = a1 + a3;
        const double c2 = a0 - a2;
        const double c3 = a1 - a3;
        const double c4 = a4 + a6;
        const double c5 = a5 + a7;
        const double c6 = a4 - a6;
        const double c7 = a5 - a7;
        const double xin = 0.35 * (r.inL + r.inR + 0.5 * (el + er));
        const double xd = 0.35 * (r.inL - r.inR + 0.5 * (el - er));
        r.lineAt = (r.lineAt + 1) & r.lineMask;
        r.lines[0 * r.lineStride + r.lineAt] = hh * (c0 + c4) + xin;
        r.lines[1 * r.lineStride + r.lineAt] = hh * (c1 + c5) + xd;
        r.lines[2 * r.lineStride + r.lineAt] = hh * (c2 + c6) - xin;
        r.lines[3 * r.lineStride + r.lineAt] = hh * (c3 + c7) + xd;
        r.lines[4 * r.lineStride + r.lineAt] = hh * (c0 - c4) + xin;
        r.lines[5 * r.lineStride + r.lineAt] = hh * (c1 - c5) - xd;
        r.lines[6 * r.lineStride + r.lineAt] = hh * (c2 - c6) + xin;
        r.lines[7 * r.lineStride + r.lineAt] = hh * (c3 - c7) - xd;
        // The late field at the pair: two orthogonal sums of the lines.
        const double tl = o0 - o2 + o4 + o6 + o1 - o3 - o5 + o7;
        const double tr = o1 + o3 - o5 + o7 - o0 - o2 - o4 + o6;
        const double outL = el + r.wet * tl;
        const double outR = er + r.wet * tr;
        f.l = outL;
        f.r = outR;
        if (abs(outL) + abs(outR) + abs(r.inL) + abs(r.inR) + abs(r.lowL) + abs(r.lowR) > 1e-10)
            r.quiet = 0;
        else
            r.quiet += 1;
    }
}

// --- the plugin ----------------------------------------------------------------------------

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
        clearRoom(room);
        spaceWas = space.index();
        decayWas = spaceDecay;
        setRoom(room, kit, spaceWas, decayWas, sampleRate());
        for (int j = 0; j < 4; ++j) tilt[j].clear();
        setTilt();
        levelWas.fill(1.0);
        levelTo.fill(1.0);
        punchFast = 0.0;
        punchSlow = 0.0;
        punchGain = 1.0;
        glueLevel = 0.0;
        const double fs = sampleRate();
        punchFastK = 1.0 - exp(-1.0 / (0.001 * fs));
        punchSlowK = 1.0 - exp(-1.0 / (0.060 * fs));
        punchGainK = 1.0 - exp(-1.0 / (0.003 * fs));
        glueAttackK = 1.0 - exp(-1.0 / (0.005 * fs));
        glueReleaseK = 1.0 - exp(-1.0 / (0.120 * fs));
        peakKeep = exp(-eng.dt / 0.3);
        peakL = 0.0;
        peakR = 0.0;
        unplayed = true;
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

    // --- The editor: the stave kit on its rug ----------------------------------------------
    //
    // The kit from the drummer's stool, under a warm studio lamp, on a woven
    // rug: green stave shells laced with cream rope between dark wooden
    // hoops, and hammered bronze on dark stands. The kick lies in the middle
    // with its pedal, the three rack toms over it, the floor tom to the
    // right, the two snares to the left with the hi-hat and its pedal
    // between them, and the cymbals around. Every piece plays where it is
    // clicked: nearer the middle of a zone is harder, and the zones are the
    // articulations (a snare's centre, its ghost ring and its rim; a ride's
    // bell, bow and edge; the hi-hat closed in the middle, half open, open at
    // its edge, and its pedal). Shift on a snare plays it with the wires
    // off, Shift on the hi-hat's pedal a foot splash; dragging that pedal
    // sets how far Half Open lifts it; Alt or Ctrl on a cymbal is a hand
    // that chokes its group. A click also turns the console's left side to
    // the piece's group. The pieces glow and ripple as they ring.
    //
    // The bar above shows the name, what is under the pointer (or the last
    // stroke) and the output's level. The console below has the chosen
    // group's controls on the left, and Kit, Space and Bus always on the
    // right. A knob turns by a vertical drag (Shift is fine), by the wheel,
    // and a double click puts it back.

    static constexpr double kEdW = 1200.0;
    static constexpr double kEdH = 720.0;
    static constexpr double kStageTop = 46.0;
    static constexpr double kStageBottom = 476.0;
    static constexpr double kInsLeft = 20.0;  // the group's controls
    static constexpr double kInsRight = 610.0;
    static constexpr double kTabTop = 486.0;
    static constexpr double kTabH = 23.0;
    static constexpr double kRowA = 556.0;  // the two compact rows' knobs
    static constexpr double kRowB = 648.0;
    static constexpr double kRowMid = 598.0;  // a single row's
    static constexpr double kPillX = 790.0;   // the Space selector
    static constexpr double kPillY = 545.0;
    static constexpr double kPillW = 44.0;
    static constexpr double kPillH = 22.0;
    static constexpr double kPillStep = 47.0;
    static constexpr double kKickLength = 86.0;  // the kick's shell, as seen
    static constexpr double kPedalX = 266.0;     // the hi-hat's pedal
    static constexpr double kPedalToe = 402.0;
    static constexpr double kPedalHeel = 458.0;
    static constexpr int kCtls = 61;
    static constexpr int kSpaceCtl = 54;
    static constexpr int kHalfOpenCtl = 25;
    static constexpr int kBrass = 0xd8b56a;
    static constexpr int kBrassLit = 0xffe9b0;
    static constexpr int kAmber = 0xffb44a;
    static constexpr int kEmerald = 0x58cf8e;
    static constexpr int kCream = 0xf1e7d0;
    static constexpr int kRope = 0xe9dec2;

    // The pieces, in the kit's order (kKick .. kCowbell): where the head's or
    // the plate's middle is, its radius across, how flat it looks from the
    // stool, how it leans, and a drum's shell as seen under its head.
    Array<double, 18> pieceX = {600.0, 408.0, 118.0, 842.0,  732.0, 600.0,  474.0, 262.0, 928.0,
                                822.0, 398.0, 252.0, 1082.0, 112.0, 1068.0, 530.0, 668.0, 664.0};
    Array<double, 18> pieceY = {370.0, 350.0, 368.0, 334.0, 204.0, 166.0, 202.0, 266.0, 232.0,
                                112.0, 108.0, 110.0, 300.0, 132.0, 120.0, 100.0, 98.0,  264.0};
    Array<double, 18> pieceR = {84.0, 54.0, 54.0, 58.0, 50.0, 46.0, 40.0, 52.0, 70.0,
                                70.0, 56.0, 62.0, 70.0, 62.0, 70.0, 30.0, 23.0, 18.0};
    Array<double, 18> pieceFlat = {0.74, 0.52, 0.52, 0.52, 0.66, 0.66, 0.66, 0.46, 0.47,
                                   0.45, 0.46, 0.45, 0.46, 0.45, 0.44, 0.48, 0.5,  1.0};
    Array<double, 18> pieceLean = {0.0,  0.0,   0.0,   0.0,  0.0,   0.0, 0.0, -0.04, 0.05,
                                   0.03, -0.05, -0.08, 0.08, -0.12, 0.1, 0.0, 0.0,   0.0};
    Array<double, 18> pieceDepth = {86.0, 30.0, 36.0, 82.0, 40.0, 36.0, 32.0, 0.0, 0.0,
                                    0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0, 0.0};
    // The console's group of each piece: Kick, Snare, Toms, Hi-Hat, Ride,
    // Crash, Perc.
    Array<int, 18> pieceGroup = {0, 1, 1, 2, 2, 2, 2, 3, 4, 4, 5, 5, 5, 5, 5, 5, 6, 6};
    // A cymbal's bell, as a share of its radius, and its bronze: 0 bright,
    // 1 dark, 2 a china's, 3 a thick bell's.
    Array<double, 18> pieceBell = {0.0,  0.0, 0.0, 0.0, 0.0,  0.0,  0.0,  0.22, 0.26,
                                   0.27, 0.2, 0.2, 0.2, 0.24, 0.23, 0.26, 0.5,  0.0};
    Array<int, 18> pieceBronze = {0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 2, 2, 0, 3, 0};
    // Where each cymbal's stand meets the floor (0: none, or it hangs from
    // the toms' mount).
    Array<double, 18> standX = {0.0,   0.0,   0.0,   0.0,    0.0,  0.0,    0.0, 0.0, 958.0,
                                792.0, 342.0, 198.0, 1112.0, 50.0, 1128.0, 0.0, 0.0, 0.0};
    Array<double, 18> standY = {0.0,   0.0,   0.0,   0.0,   0.0,   0.0,   0.0, 0.0, 372.0,
                                272.0, 270.0, 252.0, 424.0, 268.0, 256.0, 0.0, 0.0, 0.0};

    // Default MIDI keys for the 35 remappable articulations (aKickHard..aHatTip).
    Array<int, kArts> artDefault = {36, 35, 38, 25, 37, 27, 40, 28, 29, 41, 45, 47,
                                    50, 42, 26, 46, 44, 24, 51, 53, 59, 30, 31, 49,
                                    57, 32, 52, 33, 55, 34, 56, 21, 22, 23, 54};
    // Column-major display order on the MAP tab (4 columns x 9 rows; slot 35 is RESET GM).
    Array<int, kArts> mapOrder = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11,
                                  12, 13, 14, 15, 16, 17, 34, 18, 19, 20, 21, 22,
                                  23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33};

    // The console: each group's first control and how many it has, in the
    // parameters' order (0 Kick Tune .. 60 Output).
    Array<int, 7> groupFirst = {0, 6, 16, 23, 30, 37, 44};
    Array<int, 7> groupCount = {6, 10, 7, 7, 7, 7, 5};
    // Kit, Space and Bus (49 .. 60): their knobs' places.
    Array<double, 12> globalX = {664.0, 738.0, 664.0,  738.0,  986.0,  0.0,
                                 826.0, 906.0, 1072.0, 1144.0, 1072.0, 1144.0};
    Array<int, 12> globalRow = {0, 0, 1, 1, 1, 0, 1, 1, 0, 0, 1, 1};

    // The editor's own state.
    int selGroup = 0;  // 0..6 piece groups, 7 MIDI Map
    int hotCtl = -1;
    int hotPill = -1;
    int hotTab = -1;
    int hotMap = -1;  // 0..34 map cell (slot index), 35 RESET GM button
    int hotPiece = -1;
    int hotArt = -1;
    double hotVel = 0.0;
    double hotInner = 0.0;  // the zone under the pointer, as shares of the radius
    double hotOuter = 0.0;
    bool hotPedal = false;
    int dragging = 0;  // 1 knob, 2 piece, 3 hat pedal, 4 hand, 5 output, 6 map cell
    int dragCtl = -1;
    int dragMap = -1;
    bool dragMoved = false;
    double dragPos = 0.0;
    double dragSteps = 0.0;
    int heldKey = -1;
    int heldPiece = -1;
    int heldArt = -1;
    double heldVel = 0.0;
    int lastPiece = -1;  // the last stroke, for the readout
    int lastArt = -1;
    double lastVel = 0.0;
    int hitArt = -1;  // what pieceAt() found
    double hitVel = 0.0;
    double hitInner = 0.0;
    double hitOuter = 0.0;
    bool hitPedal = false;

    void editor(Editor& e) { e.size(kEdW, kEdH); }

    // --- What the audio code sent -----------------------------------------------------------

    double liveEnergy(int o) const { return energy[o]; }
    double liveHat() const { return hatOpen.get(); }
    double liveWires(int which) const { return which == 0 ? wires1.get() : wires2.get(); }
    double liveOut(int channel) const { return channel == 0 ? outLeft.get() : outRight.get(); }

    // How far up the hi-hat's pedal is drawn: where the last key left it
    // while the hi-hat rings, and at Half Open's height at rest, so the
    // setting shows on the kit.
    double pedalUp() const {
        const double rest = hatHalfOpen.normalized();
        if (dragging == 3) return rest;
        const double ringing = clamp(liveEnergy(kHat) * 6.0, 0.0, 1.0);
        return lerp(rest, clamp(liveHat(), 0.0, 1.0), ringing);
    }

    // --- Parameters by control --------------------------------------------------------------

    double ctlNorm(int k) const {
        if (k == 0) return kickTune.normalized();
        if (k == 1) return kickDecay.normalized();
        if (k == 2) return kickBeater.normalized();
        if (k == 3) return kickLevel.normalized();
        if (k == 4) return kickPan.normalized();
        if (k == 5) return kickOutput.normalized();
        if (k == 6) return snareTune.normalized();
        if (k == 7) return snareDecay.normalized();
        if (k == 8) return snareWires.normalized();
        if (k == 9) return snareWireTension.normalized();
        if (k == 10) return snareLevel.normalized();
        if (k == 11) return snare2Tune.normalized();
        if (k == 12) return snare2Wires.normalized();
        if (k == 13) return snare2Level.normalized();
        if (k == 14) return snarePan.normalized();
        if (k == 15) return snareOutput.normalized();
        if (k == 16) return tomsTune.normalized();
        if (k == 17) return tomsSpread.normalized();
        if (k == 18) return tomsDecay.normalized();
        if (k == 19) return tomsBend.normalized();
        if (k == 20) return tomsLevel.normalized();
        if (k == 21) return tomsWidth.normalized();
        if (k == 22) return tomsOutput.normalized();
        if (k == 23) return hatTune.normalized();
        if (k == 24) return hatDecay.normalized();
        if (k == 25) return hatHalfOpen.normalized();
        if (k == 26) return hatTightness.normalized();
        if (k == 27) return hatLevel.normalized();
        if (k == 28) return hatPan.normalized();
        if (k == 29) return hatOutput.normalized();
        if (k == 30) return rideTune.normalized();
        if (k == 31) return rideDecay.normalized();
        if (k == 32) return rideBell.normalized();
        if (k == 33) return rideWash.normalized();
        if (k == 34) return rideLevel.normalized();
        if (k == 35) return ridePan.normalized();
        if (k == 36) return rideOutput.normalized();
        if (k == 37) return crashTune.normalized();
        if (k == 38) return crashDecay.normalized();
        if (k == 39) return crashBloom.normalized();
        if (k == 40) return crashLevel.normalized();
        if (k == 41) return chinaLevel.normalized();
        if (k == 42) return crashWidth.normalized();
        if (k == 43) return crashOutput.normalized();
        if (k == 44) return percTune.normalized();
        if (k == 45) return percDecay.normalized();
        if (k == 46) return percLevel.normalized();
        if (k == 47) return percPan.normalized();
        if (k == 48) return percOutput.normalized();
        if (k == 49) return humanize.normalized();
        if (k == 50) return dynamics.normalized();
        if (k == 51) return stick.normalized();
        if (k == 52) return sympathetic.normalized();
        if (k == 53) return width.normalized();
        if (k == 54) return space.normalized();
        if (k == 55) return spaceMix.normalized();
        if (k == 56) return spaceDecay.normalized();
        if (k == 57) return tone.normalized();
        if (k == 58) return punch.normalized();
        if (k == 59) return glue.normalized();
        return output.normalized();
    }

    // how: 1 a knob position (0..1), 2 the default, 3 a value in its unit (a
    // choice's option).
    void ctlOne(const Param& p, int how, double v) {
        if (how == 1)
            p.editNormalized(clamp(v, 0.0, 1.0));
        else if (how == 2)
            p.reset();
        else
            p.edit(v);
    }
    void ctlSet(int k, int how, double v) {
        if (k == 0) ctlOne(kickTune, how, v);
        if (k == 1) ctlOne(kickDecay, how, v);
        if (k == 2) ctlOne(kickBeater, how, v);
        if (k == 3) ctlOne(kickLevel, how, v);
        if (k == 4) ctlOne(kickPan, how, v);
        if (k == 5) ctlOne(kickOutput, how, v);
        if (k == 6) ctlOne(snareTune, how, v);
        if (k == 7) ctlOne(snareDecay, how, v);
        if (k == 8) ctlOne(snareWires, how, v);
        if (k == 9) ctlOne(snareWireTension, how, v);
        if (k == 10) ctlOne(snareLevel, how, v);
        if (k == 11) ctlOne(snare2Tune, how, v);
        if (k == 12) ctlOne(snare2Wires, how, v);
        if (k == 13) ctlOne(snare2Level, how, v);
        if (k == 14) ctlOne(snarePan, how, v);
        if (k == 15) ctlOne(snareOutput, how, v);
        if (k == 16) ctlOne(tomsTune, how, v);
        if (k == 17) ctlOne(tomsSpread, how, v);
        if (k == 18) ctlOne(tomsDecay, how, v);
        if (k == 19) ctlOne(tomsBend, how, v);
        if (k == 20) ctlOne(tomsLevel, how, v);
        if (k == 21) ctlOne(tomsWidth, how, v);
        if (k == 22) ctlOne(tomsOutput, how, v);
        if (k == 23) ctlOne(hatTune, how, v);
        if (k == 24) ctlOne(hatDecay, how, v);
        if (k == 25) ctlOne(hatHalfOpen, how, v);
        if (k == 26) ctlOne(hatTightness, how, v);
        if (k == 27) ctlOne(hatLevel, how, v);
        if (k == 28) ctlOne(hatPan, how, v);
        if (k == 29) ctlOne(hatOutput, how, v);
        if (k == 30) ctlOne(rideTune, how, v);
        if (k == 31) ctlOne(rideDecay, how, v);
        if (k == 32) ctlOne(rideBell, how, v);
        if (k == 33) ctlOne(rideWash, how, v);
        if (k == 34) ctlOne(rideLevel, how, v);
        if (k == 35) ctlOne(ridePan, how, v);
        if (k == 36) ctlOne(rideOutput, how, v);
        if (k == 37) ctlOne(crashTune, how, v);
        if (k == 38) ctlOne(crashDecay, how, v);
        if (k == 39) ctlOne(crashBloom, how, v);
        if (k == 40) ctlOne(crashLevel, how, v);
        if (k == 41) ctlOne(chinaLevel, how, v);
        if (k == 42) ctlOne(crashWidth, how, v);
        if (k == 43) ctlOne(crashOutput, how, v);
        if (k == 44) ctlOne(percTune, how, v);
        if (k == 45) ctlOne(percDecay, how, v);
        if (k == 46) ctlOne(percLevel, how, v);
        if (k == 47) ctlOne(percPan, how, v);
        if (k == 48) ctlOne(percOutput, how, v);
        if (k == 49) ctlOne(humanize, how, v);
        if (k == 50) ctlOne(dynamics, how, v);
        if (k == 51) ctlOne(stick, how, v);
        if (k == 52) ctlOne(sympathetic, how, v);
        if (k == 53) ctlOne(width, how, v);
        if (k == 54) ctlOne(space, how, v);
        if (k == 55) ctlOne(spaceMix, how, v);
        if (k == 56) ctlOne(spaceDecay, how, v);
        if (k == 57) ctlOne(tone, how, v);
        if (k == 58) ctlOne(punch, how, v);
        if (k == 59) ctlOne(glue, how, v);
        if (k == 60) ctlOne(output, how, v);
    }

    // A control's value as hosts show it, or (named) its parameter's name.
    void ctlWrite(Canvas& g, const Param& p, bool named, double x, double y) const {
        g.fillText(named ? p.name() : p.text(), x, y);
    }
    void ctlText(Canvas& g, int k, bool named, double x, double y) const {
        if (k == 0) ctlWrite(g, kickTune, named, x, y);
        if (k == 1) ctlWrite(g, kickDecay, named, x, y);
        if (k == 2) ctlWrite(g, kickBeater, named, x, y);
        if (k == 3) ctlWrite(g, kickLevel, named, x, y);
        if (k == 4) ctlWrite(g, kickPan, named, x, y);
        if (k == 5) ctlWrite(g, kickOutput, named, x, y);
        if (k == 6) ctlWrite(g, snareTune, named, x, y);
        if (k == 7) ctlWrite(g, snareDecay, named, x, y);
        if (k == 8) ctlWrite(g, snareWires, named, x, y);
        if (k == 9) ctlWrite(g, snareWireTension, named, x, y);
        if (k == 10) ctlWrite(g, snareLevel, named, x, y);
        if (k == 11) ctlWrite(g, snare2Tune, named, x, y);
        if (k == 12) ctlWrite(g, snare2Wires, named, x, y);
        if (k == 13) ctlWrite(g, snare2Level, named, x, y);
        if (k == 14) ctlWrite(g, snarePan, named, x, y);
        if (k == 15) ctlWrite(g, snareOutput, named, x, y);
        if (k == 16) ctlWrite(g, tomsTune, named, x, y);
        if (k == 17) ctlWrite(g, tomsSpread, named, x, y);
        if (k == 18) ctlWrite(g, tomsDecay, named, x, y);
        if (k == 19) ctlWrite(g, tomsBend, named, x, y);
        if (k == 20) ctlWrite(g, tomsLevel, named, x, y);
        if (k == 21) ctlWrite(g, tomsWidth, named, x, y);
        if (k == 22) ctlWrite(g, tomsOutput, named, x, y);
        if (k == 23) ctlWrite(g, hatTune, named, x, y);
        if (k == 24) ctlWrite(g, hatDecay, named, x, y);
        if (k == 25) ctlWrite(g, hatHalfOpen, named, x, y);
        if (k == 26) ctlWrite(g, hatTightness, named, x, y);
        if (k == 27) ctlWrite(g, hatLevel, named, x, y);
        if (k == 28) ctlWrite(g, hatPan, named, x, y);
        if (k == 29) ctlWrite(g, hatOutput, named, x, y);
        if (k == 30) ctlWrite(g, rideTune, named, x, y);
        if (k == 31) ctlWrite(g, rideDecay, named, x, y);
        if (k == 32) ctlWrite(g, rideBell, named, x, y);
        if (k == 33) ctlWrite(g, rideWash, named, x, y);
        if (k == 34) ctlWrite(g, rideLevel, named, x, y);
        if (k == 35) ctlWrite(g, ridePan, named, x, y);
        if (k == 36) ctlWrite(g, rideOutput, named, x, y);
        if (k == 37) ctlWrite(g, crashTune, named, x, y);
        if (k == 38) ctlWrite(g, crashDecay, named, x, y);
        if (k == 39) ctlWrite(g, crashBloom, named, x, y);
        if (k == 40) ctlWrite(g, crashLevel, named, x, y);
        if (k == 41) ctlWrite(g, chinaLevel, named, x, y);
        if (k == 42) ctlWrite(g, crashWidth, named, x, y);
        if (k == 43) ctlWrite(g, crashOutput, named, x, y);
        if (k == 44) ctlWrite(g, percTune, named, x, y);
        if (k == 45) ctlWrite(g, percDecay, named, x, y);
        if (k == 46) ctlWrite(g, percLevel, named, x, y);
        if (k == 47) ctlWrite(g, percPan, named, x, y);
        if (k == 48) ctlWrite(g, percOutput, named, x, y);
        if (k == 49) ctlWrite(g, humanize, named, x, y);
        if (k == 50) ctlWrite(g, dynamics, named, x, y);
        if (k == 51) ctlWrite(g, stick, named, x, y);
        if (k == 52) ctlWrite(g, sympathetic, named, x, y);
        if (k == 53) ctlWrite(g, width, named, x, y);
        if (k == 54) ctlWrite(g, space, named, x, y);
        if (k == 55) ctlWrite(g, spaceMix, named, x, y);
        if (k == 56) ctlWrite(g, spaceDecay, named, x, y);
        if (k == 57) ctlWrite(g, tone, named, x, y);
        if (k == 58) ctlWrite(g, punch, named, x, y);
        if (k == 59) ctlWrite(g, glue, named, x, y);
        if (k == 60) ctlWrite(g, output, named, x, y);
    }

    void ctlLabel(Canvas& g, int k, double x, double y) const {
        const Array<const char*, 61> names = {
            "TUNE",          "DECAY",         "BEATER",    "LEVEL",   "PAN",         "OUTPUT",
            "TUNE",          "DECAY",         "WIRES",     "TENSION", "LEVEL",       "SNARE 2 TUNE",
            "SNARE 2 WIRES", "SNARE 2 LEVEL", "PAN",       "OUTPUT",  "TUNE",        "SPREAD",
            "DECAY",         "BEND",          "LEVEL",     "WIDTH",   "OUTPUT",      "TUNE",
            "DECAY",         "HALF OPEN",     "TIGHTNESS", "LEVEL",   "PAN",         "OUTPUT",
            "TUNE",          "DECAY",         "BELL",      "WASH",    "LEVEL",       "PAN",
            "OUTPUT",        "TUNE",          "DECAY",     "BLOOM",   "LEVEL",       "CHINAS",
            "WIDTH",         "OUTPUT",        "TUNE",      "DECAY",   "LEVEL",       "PAN",
            "OUTPUT",        "HUMANIZE",      "DYNAMICS",  "STICK",   "SYMPATHETIC", "WIDTH",
            "SPACE",         "MIX",           "DECAY",     "TONE",    "PUNCH",       "GLUE",
            "OUTPUT"};
        g.fillText(names[k], x, y);
    }

    // The outputs and Space choose; the rest are knobs.
    bool ctlChoice(int k) const {
        return k == 5 || k == 15 || k == 22 || k == 29 || k == 36 || k == 43 || k == 48 ||
               k == kSpaceCtl;
    }
    int ctlOptions(int k) const { return k == kSpaceCtl ? 5 : 9; }
    int ctlIndex(int k) const { return roundToInt(ctlNorm(k) * (ctlOptions(k) - 1)); }

    // The tunes, the pans, Ride Bell and Tone centre on 0.
    bool ctlBipolar(int k) const {
        return k == 0 || k == 4 || k == 6 || k == 11 || k == 14 || k == 16 || k == 23 || k == 28 ||
               k == 30 || k == 32 || k == 35 || k == 37 || k == 44 || k == 47 || k == 57;
    }

    // As the parameters' own activeAbove and activeUnless say: no wires, no
    // tension; no room, no room controls.
    bool ctlActive(int k) const {
        if (k == 9) return snareWires.value() > 0.0;
        if (k == 55 || k == 56) return space.index() != 4;
        return true;
    }

    // Current mapped MIDI key (-1..127) for articulation a (aKickHard..aHatTip).
    int mapKey(int a) const {
        if (a == 0) return clamp(roundToInt(mapKick.value()), -1, 127);
        if (a == 1) return clamp(roundToInt(mapKickRound.value()), -1, 127);
        if (a == 2) return clamp(roundToInt(mapSnare.value()), -1, 127);
        if (a == 3) return clamp(roundToInt(mapSnareGhost.value()), -1, 127);
        if (a == 4) return clamp(roundToInt(mapSnareStick.value()), -1, 127);
        if (a == 5) return clamp(roundToInt(mapSnareOff.value()), -1, 127);
        if (a == 6) return clamp(roundToInt(mapSnare2.value()), -1, 127);
        if (a == 7) return clamp(roundToInt(mapSnare2Ghost.value()), -1, 127);
        if (a == 8) return clamp(roundToInt(mapSnare2Off.value()), -1, 127);
        if (a == 9) return clamp(roundToInt(mapTomFloor.value()), -1, 127);
        if (a == 10) return clamp(roundToInt(mapTomLow.value()), -1, 127);
        if (a == 11) return clamp(roundToInt(mapTomMid.value()), -1, 127);
        if (a == 12) return clamp(roundToInt(mapTomHigh.value()), -1, 127);
        if (a == 13) return clamp(roundToInt(mapHatClosed.value()), -1, 127);
        if (a == 14) return clamp(roundToInt(mapHatHalf.value()), -1, 127);
        if (a == 15) return clamp(roundToInt(mapHatOpen.value()), -1, 127);
        if (a == 16) return clamp(roundToInt(mapHatChick.value()), -1, 127);
        if (a == 17) return clamp(roundToInt(mapHatSplash.value()), -1, 127);
        if (a == 18) return clamp(roundToInt(mapRide.value()), -1, 127);
        if (a == 19) return clamp(roundToInt(mapRideBell.value()), -1, 127);
        if (a == 20) return clamp(roundToInt(mapRide2.value()), -1, 127);
        if (a == 21) return clamp(roundToInt(mapRide2Bell.value()), -1, 127);
        if (a == 22) return clamp(roundToInt(mapRide2Edge.value()), -1, 127);
        if (a == 23) return clamp(roundToInt(mapCrash1.value()), -1, 127);
        if (a == 24) return clamp(roundToInt(mapCrash2.value()), -1, 127);
        if (a == 25) return clamp(roundToInt(mapCrash3.value()), -1, 127);
        if (a == 26) return clamp(roundToInt(mapChina1.value()), -1, 127);
        if (a == 27) return clamp(roundToInt(mapChina2.value()), -1, 127);
        if (a == 28) return clamp(roundToInt(mapSplash.value()), -1, 127);
        if (a == 29) return clamp(roundToInt(mapBell.value()), -1, 127);
        if (a == 30) return clamp(roundToInt(mapCowbell.value()), -1, 127);
        if (a == 31) return clamp(roundToInt(mapChokeRide.value()), -1, 127);
        if (a == 32) return clamp(roundToInt(mapChokeCrash.value()), -1, 127);
        if (a == 33) return clamp(roundToInt(mapChokeChina.value()), -1, 127);
        if (a == 34) return clamp(roundToInt(mapHatTip.value()), -1, 127);
        return -1;
    }

    // how: 2 reset to default, 3 set integer MIDI key (-1..127).
    void mapSet(int a, int how, int key) {
        const int v = clamp(key, -1, 127);
        if (a == 0) ctlOne(mapKick, how, v);
        if (a == 1) ctlOne(mapKickRound, how, v);
        if (a == 2) ctlOne(mapSnare, how, v);
        if (a == 3) ctlOne(mapSnareGhost, how, v);
        if (a == 4) ctlOne(mapSnareStick, how, v);
        if (a == 5) ctlOne(mapSnareOff, how, v);
        if (a == 6) ctlOne(mapSnare2, how, v);
        if (a == 7) ctlOne(mapSnare2Ghost, how, v);
        if (a == 8) ctlOne(mapSnare2Off, how, v);
        if (a == 9) ctlOne(mapTomFloor, how, v);
        if (a == 10) ctlOne(mapTomLow, how, v);
        if (a == 11) ctlOne(mapTomMid, how, v);
        if (a == 12) ctlOne(mapTomHigh, how, v);
        if (a == 13) ctlOne(mapHatClosed, how, v);
        if (a == 14) ctlOne(mapHatHalf, how, v);
        if (a == 15) ctlOne(mapHatOpen, how, v);
        if (a == 16) ctlOne(mapHatChick, how, v);
        if (a == 17) ctlOne(mapHatSplash, how, v);
        if (a == 18) ctlOne(mapRide, how, v);
        if (a == 19) ctlOne(mapRideBell, how, v);
        if (a == 20) ctlOne(mapRide2, how, v);
        if (a == 21) ctlOne(mapRide2Bell, how, v);
        if (a == 22) ctlOne(mapRide2Edge, how, v);
        if (a == 23) ctlOne(mapCrash1, how, v);
        if (a == 24) ctlOne(mapCrash2, how, v);
        if (a == 25) ctlOne(mapCrash3, how, v);
        if (a == 26) ctlOne(mapChina1, how, v);
        if (a == 27) ctlOne(mapChina2, how, v);
        if (a == 28) ctlOne(mapSplash, how, v);
        if (a == 29) ctlOne(mapBell, how, v);
        if (a == 30) ctlOne(mapCowbell, how, v);
        if (a == 31) ctlOne(mapChokeRide, how, v);
        if (a == 32) ctlOne(mapChokeCrash, how, v);
        if (a == 33) ctlOne(mapChokeChina, how, v);
        if (a == 34) ctlOne(mapHatTip, how, v);
    }

    bool mapDuplicate(int a) const {
        const int k = mapKey(a);
        if (k < 0) return false;
        for (int b = 0; b < kArts; ++b)
            if (b != a && mapKey(b) == k) return true;
        return false;
    }

    // Draws a MIDI key as "C2 36" (or "OFF" when < 0).
    void drawNoteLabel(Canvas& g, int key, double x, double y) const {
        if (key < 0) {
            g.fillText("OFF", x, y);
            return;
        }
        const int n = key % 12;
        const int oct = key / 12 - 1;
        if (n == 0) g.fillText(format("C%d %d", oct, key), x, y);
        if (n == 1) g.fillText(format("C#%d %d", oct, key), x, y);
        if (n == 2) g.fillText(format("D%d %d", oct, key), x, y);
        if (n == 3) g.fillText(format("D#%d %d", oct, key), x, y);
        if (n == 4) g.fillText(format("E%d %d", oct, key), x, y);
        if (n == 5) g.fillText(format("F%d %d", oct, key), x, y);
        if (n == 6) g.fillText(format("F#%d %d", oct, key), x, y);
        if (n == 7) g.fillText(format("G%d %d", oct, key), x, y);
        if (n == 8) g.fillText(format("G#%d %d", oct, key), x, y);
        if (n == 9) g.fillText(format("A%d %d", oct, key), x, y);
        if (n == 10) g.fillText(format("A#%d %d", oct, key), x, y);
        if (n == 11) g.fillText(format("B%d %d", oct, key), x, y);
    }

    void mapShortName(Canvas& g, int a, double x, double y) const {
        const Array<const char*, kArts> names = {
            "Kick",     "Kick Rnd", "Snare 1",   "S1 Ghost",  "S1 Stick",  "S1 Off",    "Snare 2",
            "S2 Ghost", "S2 Off",   "Floor Tom", "Low Tom",   "Mid Tom",   "High Tom",  "HH Closed",
            "HH Half",  "HH Open",  "HH Chick",  "HH Splash", "Ride 1",    "R1 Bell",   "Ride 2",
            "R2 Bell",  "R2 Edge",  "Crash 1",   "Crash 2",   "Crash 3",   "China 1",   "China 2",
            "Splash",   "Bell",     "Cowbell",   "Chk Ride",  "Chk Crash", "Chk China", "HH Tip"};
        g.fillText(names[a], x, y);
    }

    void mapFullName(Canvas& g, int a, double x, double y) const {
        const Array<const char*, kArts> names = {"Kick (Hard)",
                                                 "Kick (Round)",
                                                 "Snare 1",
                                                 "Snare 1 Ghost",
                                                 "Snare 1 Cross-Stick",
                                                 "Snare 1 Wires Off",
                                                 "Snare 2",
                                                 "Snare 2 Ghost",
                                                 "Snare 2 Wires Off",
                                                 "Floor Tom",
                                                 "Low Tom",
                                                 "Mid Tom",
                                                 "High Tom",
                                                 "Hi-Hat Closed",
                                                 "Hi-Hat Half Open",
                                                 "Hi-Hat Open",
                                                 "Hi-Hat Chick",
                                                 "Hi-Hat Foot Splash",
                                                 "Bright Ride",
                                                 "Bright Ride Bell",
                                                 "Dark Ride",
                                                 "Dark Ride Bell",
                                                 "Dark Ride Edge",
                                                 "Crash 1",
                                                 "Crash 2",
                                                 "Crash 3",
                                                 "China 1",
                                                 "China 2",
                                                 "Splash",
                                                 "Accent Bell",
                                                 "Cowbell",
                                                 "Choke Rides",
                                                 "Choke Crashes",
                                                 "Choke Chinas",
                                                 "Hi-Hat Tip"};
        g.fillText(names[a], x, y);
    }

    // On the console now: the chosen group's, and Kit, Space and Bus.
    bool ctlShown(int k) const {
        if (k >= 49) return true;
        if (selGroup >= 7) return false;
        return k >= groupFirst[selGroup] && k < groupFirst[selGroup] + groupCount[selGroup];
    }

    // --- The console's geometry -------------------------------------------------------------

    // The Snare group's ten controls stand in two compact rows of five; the
    // other groups' in one row.
    double ctlX(int k) const {
        if (k >= 49) return globalX[k - 49];
        const int j = k - groupFirst[selGroup];
        const double span = kInsRight - kInsLeft;
        if (selGroup == 1) return kInsLeft + span * ((j % 5) + 0.5) / 5.0;
        return kInsLeft + span * (j + 0.5) / groupCount[selGroup];
    }
    double ctlY(int k) const {
        if (k >= 49) return globalRow[k - 49] == 0 ? kRowA : kRowB;
        if (selGroup == 1) return k - groupFirst[1] < 5 ? kRowA : kRowB;
        return kRowMid;
    }
    double ctlRadius(int k) const { return k >= 49 || selGroup == 1 ? 14.0 : 21.0; }
    double tabX(int j) const { return kInsLeft + (kInsRight - kInsLeft) * j / 8.0; }

    // 4-column x 9-row grid for the MIDI Map tab (slots 0..34, plus 35 RESET GM).
    static constexpr double kMapTop = 516.0;
    static constexpr double kMapRowH = 21.8;
    double mapCellW() const { return (kInsRight - kInsLeft) / 4.0; }
    double mapCellX(int slot) const { return kInsLeft + (slot / 9) * mapCellW(); }
    double mapCellY(int slot) const { return kMapTop + (slot % 9) * kMapRowH; }

    int mapAt(double x, double y) const {
        if (selGroup != 7) return -1;
        if (x < kInsLeft || x >= kInsRight || y < kMapTop || y >= kMapTop + 9.0 * kMapRowH)
            return -1;
        const int col = clamp(floorToInt((x - kInsLeft) / mapCellW()), 0, 3);
        const int row = clamp(floorToInt((y - kMapTop) / kMapRowH), 0, 8);
        return col * 9 + row;
    }

    int ctlAt(double x, double y) const {
        for (int k = 0; k < kCtls; ++k) {
            if (!ctlShown(k) || k == kSpaceCtl) continue;
            const double dx = x - ctlX(k);
            const double dy = y - ctlY(k);
            if (ctlChoice(k)) {
                if (abs(dx) <= 38.0 && abs(dy) <= 14.0) return k;
            } else {
                const double rr = ctlRadius(k) + 7.0;
                if (dx * dx + dy * dy <= rr * rr) return k;
            }
        }
        return -1;
    }

    int pillAt(double x, double y) const {
        if (y < kPillY - 2.0 || y >= kPillY + kPillH + 2.0) return -1;
        for (int j = 0; j < 5; ++j) {
            const double px = kPillX + j * kPillStep;
            if (x >= px - 1.5 && x < px + kPillW + 1.5) return j;
        }
        return -1;
    }

    int tabAt(double x, double y) const {
        if (y < kTabTop - 2.0 || y >= kTabTop + kTabH + 3.0) return -1;
        if (x < kInsLeft || x >= kInsRight) return -1;
        return clamp(floorToInt((x - kInsLeft) * 8.0 / (kInsRight - kInsLeft)), 0, 7);
    }

    // --- The kit's geometry -----------------------------------------------------------------

    // How far from a piece's middle a point is, in its own plane: 1 at its
    // edge.
    double radiusIn(int o, double x, double y) const {
        const double dx = x - pieceX[o];
        const double dy = y - pieceY[o];
        const double c = cos(pieceLean[o]), s = sin(pieceLean[o]);
        const double u = dx * c + dy * s;
        const double v = (dy * c - dx * s) / pieceFlat[o];
        return sqrt(u * u + v * v) / pieceR[o];
    }

    // A zone from `inner` to `outer`: the articulation, and a stroke that is
    // hardest at its inner edge.
    void zone(int art, double rho, double inner, double outer) {
        hitArt = art;
        hitInner = inner;
        hitOuter = outer;
        hitVel = 1.0 - 0.75 * clamp((rho - inner) / (outer - inner), 0.0, 1.0);
    }

    bool chokes(int o) const { return o >= kRide1 && o <= kBell; }

    // A cymbal's zones.
    void cymbalZone(int o, double rho, bool hand) {
        if (hand && chokes(o)) {
            zone(31 + handSet(o), 0.0, 0.0, 1.0);
            hitVel = 1.0;
            return;
        }
        if (o == kHat) {
            if (rho < 0.42)
                zone(13, rho, 0.0, 0.42);
            else if (rho < 0.74)
                zone(14, rho, 0.42, 0.74);
            else
                zone(15, rho, 0.74, 1.0);
        } else if (o == kRide1) {
            if (rho < 0.3)
                zone(19, rho, 0.0, 0.3);
            else
                zone(18, rho, 0.3, 1.0);
        } else if (o == kRide2) {
            if (rho < 0.3)
                zone(21, rho, 0.0, 0.3);
            else if (rho < 0.8)
                zone(20, rho, 0.3, 0.8);
            else
                zone(22, rho, 0.8, 1.0);
        } else if (o <= kCrash3) {
            zone(23 + o - kCrash1, rho, 0.0, 1.0);
        } else if (o <= kChina2) {
            zone(26 + o - kChina1, rho, 0.0, 1.0);
        } else {
            zone(o == kSplash ? 28 : 29, rho, 0.0, 1.0);
        }
    }

    // A drum's: its head by zones, or its shell (no zone, a medium stroke).
    bool drumZone(int o, double x, double y, bool shifted) {
        const double rho = radiusIn(o, x, y);
        const double rx = pieceR[o];
        if (o == kKick) {
            const double ry = rx * pieceFlat[o];
            if (rho <= 1.08) {
                const bool soft = y < pieceY[o] - 0.3 * ry;
                zone(soft ? 1 : 0, rho, 0.0, 1.0);
                hitInner = soft ? -2.0 : -1.0;
                return true;
            }
            if (abs(x - pieceX[o]) <= rx * 0.95 && y < pieceY[o] &&
                y >= pieceY[o] - kKickLength - ry * 0.88) {
                zone(0, 0.4, 0.0, 1.0);
                hitInner = -3.0;
                return true;
            }
            return false;
        }
        if (rho <= 1.13) {
            if (o == kSnare1) {
                if (shifted)
                    zone(5, rho, 0.0, 1.0);
                else if (rho < 0.5)
                    zone(2, rho, 0.0, 0.5);
                else if (rho < 0.88)
                    zone(3, rho, 0.5, 0.88);
                else
                    zone(4, rho, 0.88, 1.13);
            } else if (o == kSnare2) {
                if (shifted)
                    zone(8, rho, 0.0, 1.0);
                else if (rho < 0.6)
                    zone(6, rho, 0.0, 0.6);
                else
                    zone(7, rho, 0.6, 1.0);
            } else {
                zone(9 + o - kTomFloor, rho, 0.0, 1.0);
            }
            return true;
        }
        const double ry = rx * pieceFlat[o];
        if (abs(x - pieceX[o]) <= rx && y > pieceY[o] && y <= pieceY[o] + pieceDepth[o] + ry) {
            zone(o == kSnare1 ? (shifted ? 5 : 2)
                              : (o == kSnare2 ? (shifted ? 8 : 6) : 9 + o - kTomFloor),
                 0.4, 0.0, 1.0);
            hitInner = -3.0;
            return true;
        }
        return false;
    }

    // The piece at a point (-1: none), the nearest first; hitArt and the
    // rest say what a click there plays.
    int pieceAt(double x, double y, bool shifted, bool hand) {
        hitArt = -1;
        hitVel = 0.0;
        hitInner = 0.0;
        hitOuter = 0.0;
        hitPedal = false;
        if (y < kStageTop || y >= kStageBottom) return -1;
        const Array<int, 10> cymbals = {kCrash3, kHat,    kRide1,  kChina1, kChina2,
                                        kRide2,  kCrash2, kCrash1, kSplash, kBell};
        for (int j = 0; j < 10; ++j) {
            const int o = cymbals[j];
            const double rho = radiusIn(o, x, y);
            if (rho <= 1.04) {
                cymbalZone(o, min(rho, 1.0), hand);
                return o;
            }
        }
        if (abs(x - kPedalX) <= 15.0 && y >= kPedalToe - 16.0 && y <= kPedalHeel + 6.0) {
            zone(shifted ? 17 : 16, 0.0, 0.0, 1.0);
            hitVel = 0.3 + 0.7 * clamp((kPedalHeel - y) / (kPedalHeel - kPedalToe), 0.0, 1.0);
            hitInner = -3.0;
            hitPedal = true;
            return kHat;
        }
        if (abs(x - pieceX[kCowbell]) <= 21.0 && abs(y - pieceY[kCowbell]) <= 14.0) {
            zone(30, abs(x - pieceX[kCowbell]) / 21.0, 0.0, 1.0);
            hitInner = -3.0;
            return kCowbell;
        }
        const Array<int, 7> drums = {kSnare1,  kSnare2, kTomFloor, kTomLow,
                                     kTomHigh, kTomMid, kKick};
        for (int j = 0; j < 7; ++j)
            if (drumZone(drums[j], x, y, shifted)) return drums[j];
        return -1;
    }

    // --- Drawing helpers --------------------------------------------------------------------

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

    // The same, flattened: light or shade lying on the floor.
    void pool(Canvas& g, double x, double y, double rx, double ry, int colour, double strength,
              int steps) {
        g.save();
        g.translate(x, y);
        g.scale(1.0, ry / rx);
        glow(g, 0.0, 0.0, rx, colour, strength, steps);
        g.restore();
    }

    // Half an ellipse as line segments: the half toward the viewer (or, with
    // a negative ry, away), from the left round to the right or back again.
    void halfRing(Canvas& g, double cx, double cy, double rx, double ry, bool leftToRight,
                  bool start) {
        const int n = 20;
        for (int i = 0; i <= n; ++i) {
            const double t = static_cast<double>(i) / n;
            const double a = pi * (leftToRight ? 1.0 - t : t);
            const double x = cx + rx * cos(a);
            const double y = cy + ry * sin(a);
            if (i == 0 && start)
                g.moveTo(x, y);
            else
                g.lineTo(x, y);
        }
    }

    // A band round the near half of a cylinder, between two heights.
    void bandPath(Canvas& g, double cx, double y0, double y1, double rx, double ry) {
        g.beginPath();
        halfRing(g, cx, y0, rx, ry, true, true);
        halfRing(g, cx, y1, rx, ry, false, false);
        g.closePath();
    }

    // A dark chrome tube with a lit line along it.
    void tube(Canvas& g, double x0, double y0, double x1, double y1, double w) {
        g.lineCap(LineCap::Round);
        g.strokeStyle(0x0a0a0b);
        g.globalAlpha(0.55);
        g.lineWidth(w + 1.6);
        g.beginPath();
        g.moveTo(x0 + 1.2, y0 + 1.6);
        g.lineTo(x1 + 1.2, y1 + 1.6);
        g.stroke();
        g.globalAlpha(1.0);
        g.strokeStyle(0x3b3d42);
        g.lineWidth(w);
        g.beginPath();
        g.moveTo(x0, y0);
        g.lineTo(x1, y1);
        g.stroke();
        g.strokeStyle(0xaeb2b8);
        g.globalAlpha(0.55);
        g.lineWidth(max(0.6, w * 0.28));
        g.beginPath();
        g.moveTo(x0 - w * 0.2, y0);
        g.lineTo(x1 - w * 0.2, y1);
        g.stroke();
        g.globalAlpha(1.0);
        g.lineCap(LineCap::Butt);
    }

    // A stand's three feet.
    void tripod(Canvas& g, double x, double y, double reach) {
        tube(g, x, y - reach * 0.5, x - reach, y + reach * 0.34, 2.2);
        tube(g, x, y - reach * 0.5, x + reach, y + reach * 0.3, 2.2);
        tube(g, x, y - reach * 0.5, x + reach * 0.16, y - reach * 0.86, 2.0);
        g.fillStyle(0x0c0c0d);
        g.beginPath();
        g.circle(x - reach, y + reach * 0.34, 2.4);
        g.circle(x + reach, y + reach * 0.3, 2.4);
        g.fill();
    }

    // --- The room: the floor, the rug and the lamp ------------------------------------------

    // The rug's weave runs u across and v from its far edge to its near
    // one, narrower far away.
    double rugDepth(double v) const { return v <= 0.0 ? v : pow(v, 1.15); }
    double rugX(double u, double v) const {
        return lerp(lerp(176.0, 1024.0, u), lerp(36.0, 1164.0, u), rugDepth(v));
    }
    double rugY(double v) const { return lerp(96.0, 470.0, rugDepth(v)); }
    void rugQuad(Canvas& g, double u0, double v0, double u1, double v1) {
        g.moveTo(rugX(u0, v0), rugY(v0));
        g.lineTo(rugX(u1, v0), rugY(v0));
        g.lineTo(rugX(u1, v1), rugY(v1));
        g.lineTo(rugX(u0, v1), rugY(v1));
        g.closePath();
    }
    void rugDiamond(Canvas& g, double u, double v, double du, double dv) {
        g.moveTo(rugX(u, v - dv), rugY(v - dv));
        g.lineTo(rugX(u + du, v), rugY(v));
        g.lineTo(rugX(u, v + dv), rugY(v + dv));
        g.lineTo(rugX(u - du, v), rugY(v));
        g.closePath();
    }

    void drawFloor(Canvas& g) {
        const double top = kStageTop, h = kStageBottom - kStageTop;
        // The far wall, lost in the dark, and the boards coming toward the
        // stool.
        g.linearGradient(0, top, 0, top + 70.0, 0x070606, 0x120d09);
        g.fillRect(0, top, kEdW, 70.0);
        const int rows = 13;
        for (int i = 0; i < rows; ++i) {
            const double y0 = top + 44.0 + (h - 44.0) * pow(static_cast<double>(i) / rows, 1.3);
            const double y1 = top + 44.0 + (h - 44.0) * pow(static_cast<double>(i + 1) / rows, 1.3);
            const double depth = static_cast<double>(i) / rows;
            const int wood = mixColour(0x341a0e, 0x6e3c1c, 0.25 + 0.6 * grainAt(i + 11));
            g.linearGradient(0, y0, 0, y1, mixColour(0x0d0705, wood, 0.35 + 0.65 * depth),
                             mixColour(0x0d0705, wood, 0.25 + 0.6 * depth));
            g.fillRect(0, y0, kEdW, y1 - y0 - 0.7);
            // The boards' ends.
            g.fillStyle(0x080504);
            g.globalAlpha(0.55);
            g.beginPath();
            for (int j = 0; j < 5; ++j)
                g.rect(grainAt(i * 7 + j + 31) * kEdW, y0, 0.9, y1 - y0 - 0.7);
            g.fill();
            g.globalAlpha(1.0);
        }
    }

    void drawRug(Canvas& g) {
        // Its shadow line on the boards, and the fringe at both ends.
        g.fillStyle(0x000000);
        g.globalAlpha(0.45);
        g.beginPath();
        rugQuad(g, -0.006, -0.02, 1.006, 1.012);
        g.fill();
        g.globalAlpha(1.0);
        g.strokeStyle(0xd9c8a0);
        g.lineWidth(0.9);
        g.globalAlpha(0.75);
        g.beginPath();
        for (int i = 0; i <= 150; ++i) {
            const double u = static_cast<double>(i) / 150.0;
            const double lean = (grainAt(i + 211) - 0.5) * 2.4;
            g.moveTo(rugX(u, 0.0), rugY(0.0));
            g.lineTo(rugX(u, 0.0) + lean * 0.5, rugY(0.0) - 3.2);
            g.moveTo(rugX(u, 1.0), rugY(1.0));
            g.lineTo(rugX(u, 1.0) + lean, rugY(1.0) + 5.0);
        }
        g.stroke();
        g.globalAlpha(1.0);
        // The selvedge, the borders and the field.
        g.fillStyle(0x2c0b10);
        g.beginPath();
        rugQuad(g, 0.0, 0.0, 1.0, 1.0);
        g.fill();
        g.fillStyle(0xb98a3e);
        g.beginPath();
        rugQuad(g, 0.008, 0.022, 0.992, 0.978);
        g.fill();
        g.fillStyle(0x4a1116);
        g.beginPath();
        rugQuad(g, 0.012, 0.034, 0.988, 0.966);
        g.fill();
        g.fillStyle(0xc79a4c);
        g.beginPath();
        rugQuad(g, 0.05, 0.152, 0.95, 0.848);
        g.fill();
        g.fillStyle(0x1b2230);
        g.beginPath();
        rugQuad(g, 0.0535, 0.163, 0.9465, 0.837);
        g.fill();
        g.fillStyle(0x7d1b20);
        g.beginPath();
        rugQuad(g, 0.0575, 0.176, 0.9425, 0.824);
        g.fill();
        // The main border: ochre lozenges with crimson hearts between cream
        // points, along all four sides.
        const double bu = 0.031, bv = 0.093;
        for (int pass = 0; pass < 3; ++pass) {
            g.fillStyle(pass == 0 ? 0xc48f40 : (pass == 1 ? 0x8a2a22 : 0xe2d2aa));
            g.beginPath();
            for (int i = 0; i < 44; ++i) {
                const double u = 0.07 + 0.86 * (i + 0.5) / 44.0;
                for (int side = 0; side < 2; ++side) {
                    const double v = side == 0 ? bv : 1.0 - bv;
                    if (pass == 0) rugDiamond(g, u, v, 0.0082, 0.04);
                    if (pass == 1) rugDiamond(g, u, v, 0.0036, 0.018);
                    if (pass == 2) rugDiamond(g, u + 0.43 / 44.0, v, 0.0018, 0.012);
                }
            }
            for (int i = 0; i < 9; ++i) {
                const double v = 0.2 + 0.6 * (i + 0.5) / 9.0;
                for (int side = 0; side < 2; ++side) {
                    const double u = side == 0 ? bu : 1.0 - bu;
                    if (pass == 0) rugDiamond(g, u, v, 0.0112, 0.029);
                    if (pass == 1) rugDiamond(g, u, v, 0.005, 0.013);
                    if (pass == 2) rugDiamond(g, u, v + 0.3 / 9.0, 0.0026, 0.007);
                }
            }
            g.fill();
        }
        // The corners' rosettes.
        for (int pass = 0; pass < 2; ++pass) {
            g.fillStyle(pass == 0 ? 0xe2d2aa : 0x1b2230);
            g.beginPath();
            for (int corner = 0; corner < 4; ++corner) {
                const double u = corner % 2 == 0 ? bu : 1.0 - bu;
                const double v = corner < 2 ? bv : 1.0 - bv;
                rugDiamond(g, u, v, pass == 0 ? 0.014 : 0.008, pass == 0 ? 0.046 : 0.026);
            }
            g.fill();
        }
        // The field: a lattice of terracotta and midnight lozenges with
        // ochre seeds, and the medallion under the kick.
        for (int pass = 0; pass < 3; ++pass) {
            g.fillStyle(pass == 0 ? 0xa5502c : (pass == 1 ? 0x232a3a : 0xd2a252));
            g.beginPath();
            for (int row = 0; row < 7; ++row) {
                const double v = 0.222 + 0.556 * row / 6.0;
                for (int col = 0; col < 25; ++col) {
                    const double u = 0.085 + 0.83 * (col + (row % 2 == 0 ? 0.0 : 0.5)) / 24.5;
                    const bool odd = (row + col) % 2 == 1;
                    if (pass == 0 && !odd) rugDiamond(g, u, v, 0.0105, 0.036);
                    if (pass == 1 && odd) rugDiamond(g, u, v, 0.0105, 0.036);
                    if (pass == 2) rugDiamond(g, u, v, 0.0032, 0.011);
                }
            }
            g.fill();
        }
        const Array<int, 6> medal = {0xc79a4c, 0x1b2230, 0x97402a, 0xc79a4c, 0x6a161b, 0xdcc892};
        const Array<double, 6> medalAt = {1.0, 0.965, 0.9, 0.56, 0.52, 0.16};
        for (int ring = 0; ring < 6; ++ring) {
            g.fillStyle(medal[ring]);
            g.beginPath();
            rugDiamond(g, 0.5, 0.52, 0.2 * medalAt[ring], 0.28 * medalAt[ring]);
            g.fill();
        }
        // The pile: fine weft lines, and wear where the feet go.
        g.fillStyle(0x000000);
        g.globalAlpha(0.1);
        g.beginPath();
        for (int i = 1; i < 60; ++i) {
            const double v = i / 60.0;
            g.rect(rugX(0.0, v), rugY(v), rugX(1.0, v) - rugX(0.0, v), 0.6);
        }
        g.fill();
        g.globalAlpha(1.0);
        pool(g, 420.0, 440.0, 150.0, 34.0, 0x1a0c08, 0.2, 8);
    }

    // The lamp's pool on the rug, and the dark at the room's edges.
    void drawLight(Canvas& g) {
        pool(g, 600.0, 300.0, 560.0, 250.0, 0xffb060, 0.26, 16);
        pool(g, 600.0, 330.0, 300.0, 130.0, 0xffd08a, 0.1, 10);
    }
    void drawVignette(Canvas& g) {
        const double top = kStageTop, h = kStageBottom - kStageTop;
        g.fillStyle(0x040302);
        // (Steps too faint to change a dark pixel's every channel would
        // tint it; these are few and strong enough not to.)
        g.globalAlpha(0.04);
        for (int i = 0; i < 20; ++i) {
            const double reach = 240.0 * pow(1.0 - i / 20.0, 1.5);
            g.fillRect(0, top, reach, h);
            g.fillRect(kEdW - reach, top, reach, h);
        }
        for (int i = 0; i < 12; ++i) {
            g.fillRect(0, top, kEdW, 56.0 * (1.0 - i / 12.0));
            g.fillRect(0, kStageBottom - 28.0 * (1.0 - i / 12.0), kEdW, 28.0 * (1.0 - i / 12.0));
        }
        g.globalAlpha(1.0);
    }

    // --- The drums ----------------------------------------------------------------------------

    // A shell's wood: 0 the green staves, 1 honey birch (the first snare,
    // with dark inlays in its seams), 2 dark birch (the second).
    int woodDark(int wood) const {
        return wood == 0 ? 0x061a0c : (wood == 1 ? 0x5a3210 : 0x1d0d07);
    }
    int woodMid(int wood) const { return wood == 0 ? 0x175c2f : (wood == 1 ? 0xc0823a : 0x4d2415); }
    int woodLit(int wood) const { return wood == 0 ? 0x4aa85c : (wood == 1 ? 0xf2c57c : 0x8a4a2c); }

    // One stave's colour at angle `a` round the shell (pi the left, 0 the
    // right), under a lamp up and to the left.
    int staveColour(int wood, double a, int seed) const {
        const double lit = pow(max(0.0, cos(a - 0.62 * pi)), 1.4);
        const double vary = (grainAt(seed) - 0.5) * 0.16;
        const double b = clamp(0.1 + 0.9 * lit + vary, 0.0, 1.0);
        return b < 0.5 ? mixColour(woodDark(wood), woodMid(wood), b * 2.0)
                       : mixColour(woodMid(wood), woodLit(wood), (b - 0.5) * 1.5);
    }

    // A hoop's dark wood, lit from above.
    void hoopFill(Canvas& g, double y0, double y1) {
        g.linearGradient(0, y0, 0, y1, 0x8a4326, 0x3a160c);
    }

    // The rope: crossed pairs between two hoops, each pair drawn in to a
    // knot at its waist. Points are given by a (the angle round the shell)
    // on the two hoops' rings.
    void lacing(Canvas& g, double cx, double topY, double topRx, double topRy, double bottomY,
                double bottomRx, double bottomRy, int pairs, double lit) {
        for (int pass = 0; pass < 3; ++pass) {
            if (pass == 2 && lit <= 0.01) break;
            const double off = pass == 0 ? 1.2 : 0.0;
            g.strokeStyle(pass == 0 ? 0x000000 : (pass == 1 ? kRope : kBrassLit));
            g.globalAlpha(pass == 0 ? 0.42 : (pass == 1 ? 0.95 : clamp(lit, 0.0, 1.0) * 0.8));
            g.lineWidth(pass == 0 ? 1.9 : (pass == 1 ? 1.15 : 2.0));
            g.lineJoin(LineJoin::Round);
            g.beginPath();
            for (int k = 0; k < pairs; ++k) {
                const double a0 = pi * (1.0 - (k + 0.08) / pairs);
                const double a1 = pi * (1.0 - (k + 0.92) / pairs);
                const double am = 0.5 * (a0 + a1);
                const double tx0 = cx + topRx * cos(a0), ty0 = topY + topRy * sin(a0);
                const double tx1 = cx + topRx * cos(a1), ty1 = topY + topRy * sin(a1);
                const double bx0 = cx + bottomRx * cos(a0), by0 = bottomY + bottomRy * sin(a0);
                const double bx1 = cx + bottomRx * cos(a1), by1 = bottomY + bottomRy * sin(a1);
                const double kx = cx + 0.5 * (topRx + bottomRx) * cos(am);
                const double ky = 0.5 * (topY + topRy * sin(am) + bottomY + bottomRy * sin(am));
                const double waist = 0.07 * (by0 + by1 - ty0 - ty1) * 0.5;
                g.moveTo(tx0 + off, ty0 + off);
                g.lineTo(kx + off, ky - waist + off);
                g.lineTo(tx1 + off, ty1 + off);
                g.moveTo(bx0 + off, by0 + off);
                g.lineTo(kx + off, ky + waist + off);
                g.lineTo(bx1 + off, by1 + off);
                g.moveTo(kx + off, ky - waist + off);
                g.lineTo(kx + off, ky + waist + off);
            }
            g.stroke();
        }
        g.globalAlpha(1.0);
        // The knots, and the rope's turns through the hoops.
        g.fillStyle(0xfff6de);
        g.beginPath();
        for (int k = 0; k < pairs; ++k) {
            const double a0 = pi * (1.0 - (k + 0.08) / pairs);
            const double a1 = pi * (1.0 - (k + 0.92) / pairs);
            const double am = 0.5 * (a0 + a1);
            const double kx = cx + 0.5 * (topRx + bottomRx) * cos(am);
            const double ky = 0.5 * (topY + topRy * sin(am) + bottomY + bottomRy * sin(am));
            g.circle(kx, ky, 1.7);
            g.circle(cx + topRx * cos(a0), topY + topRy * sin(a0), 1.1);
            g.circle(cx + topRx * cos(a1), topY + topRy * sin(a1), 1.1);
            g.circle(cx + bottomRx * cos(a0), bottomY + bottomRy * sin(a0), 1.1);
            g.circle(cx + bottomRx * cos(a1), bottomY + bottomRy * sin(a1), 1.1);
        }
        g.fill();
        g.lineJoin(LineJoin::Miter);
    }

    // A coated head in its hoop, in the head's own plane (the caller has
    // flattened the canvas): the hoop's top, the collar, the cream skin with
    // the sticks' wear, and its light while it rings.
    void headDisc(Canvas& g, int o, double r, double wear) {
        const double e = liveEnergy(o);
        g.linearGradient(0, -r - 4.0, 0, r + 4.0, 0x9a4e2c, 0x4a1e10);
        g.beginPath();
        g.circle(0, 0, r + 3.4);
        g.fill();
        g.strokeStyle(0xd58a58);
        g.globalAlpha(0.5);
        g.lineWidth(0.8);
        g.beginPath();
        g.arc(0, 0, r + 2.9, 1.02 * pi, 1.7 * pi);
        g.stroke();
        g.globalAlpha(1.0);
        g.fillStyle(0xb9ab8a);
        g.beginPath();
        g.circle(0, 0, r);
        g.fill();
        g.radialGradient(-0.3 * r, -0.36 * r, 0.1 * r, 1.25 * r, 0xfbf5e4, 0xd6c8a6);
        g.beginPath();
        g.circle(0, 0, r - 2.2);
        g.fill();
        // Where the sticks land.
        glow(g, 0.0, 0.0, wear * r, 0x6e5f48, 0.11, 7);
        g.strokeStyle(0x8f8061);
        g.globalAlpha(0.3);
        g.lineWidth(0.6);
        g.beginPath();
        g.circle(0, 0, r - 5.5);
        g.stroke();
        g.globalAlpha(1.0);
        if (e > 0.004) {
            g.fillStyle(kAmber);
            g.globalAlpha(0.34 * e);
            g.beginPath();
            g.circle(0, 0, r - 2.2);
            g.fill();
            // A ripple running out as the drum dies away.
            g.strokeStyle(0xfff0c4);
            g.lineWidth(1.3);
            for (int ring = 0; ring < 2; ++ring) {
                const double at = clamp(1.0 - e * (ring == 0 ? 0.9 : 0.55), 0.06, 1.0);
                g.globalAlpha(0.75 * e);
                g.beginPath();
                g.circle(0, 0, (r - 4.0) * at);
                g.stroke();
            }
            g.globalAlpha(1.0);
        }
    }

    // What marks a piece out, in its own plane: the zone under the pointer,
    // a rim for the piece under it, and a gold ring for the chosen group's.
    void marks(Canvas& g, int o, double r) {
        const bool held = dragging == 2 || dragging == 4;
        const bool hot = held ? heldPiece == o : (hotPiece == o && !hotPedal);
        if (pieceGroup[o] == selGroup) {
            g.strokeStyle(kAmber);
            g.globalAlpha(0.2);
            g.lineWidth(6.0);
            g.beginPath();
            g.circle(0, 0, r + 5.0);
            g.stroke();
            g.strokeStyle(kBrassLit);
            g.globalAlpha(0.85);
            g.lineWidth(1.1);
            g.beginPath();
            g.circle(0, 0, r + 5.0);
            g.stroke();
            g.globalAlpha(1.0);
        }
        if (!hot) return;
        if (!held && hotInner >= 0.0 && hotOuter > hotInner && hotOuter - hotInner < 0.99) {
            g.strokeStyle(0xffffff);
            g.globalAlpha(0.16);
            g.lineWidth((hotOuter - hotInner) * r);
            g.beginPath();
            g.circle(0, 0, 0.5 * (hotOuter + hotInner) * r);
            g.stroke();
            g.globalAlpha(0.5);
            g.lineWidth(0.7);
            g.beginPath();
            g.circle(0, 0, hotOuter * r);
            g.stroke();
            if (hotInner > 0.0) {
                g.beginPath();
                g.circle(0, 0, hotInner * r);
                g.stroke();
            }
        }
        if (!held && o == kKick && (hotInner == -1.0 || hotInner == -2.0)) {
            // The kick's two beaters: the upper part of the head, or the rest.
            const double cut = asin(0.3);
            g.fillStyle(0xffffff);
            g.globalAlpha(0.13);
            g.beginPath();
            if (hotInner == -2.0)
                g.arc(0, 0, r - 2.0, pi + cut, twoPi - cut);
            else
                g.arc(0, 0, r - 2.0, -cut, pi + cut);
            g.closePath();
            g.fill();
        }
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.9);
        g.lineWidth(1.3);
        g.beginPath();
        g.circle(0, 0, r + 1.6);
        g.stroke();
        g.globalAlpha(1.0);
    }

    // An upright drum: its shadow, the staves round the near side under the
    // lamp, the two hoops, the rope, and the head.
    void drawDrum(Canvas& g, int o, int wood, int staves, int pairs) {
        const double cx = pieceX[o], cy = pieceY[o];
        const double rx = pieceR[o], ry = rx * pieceFlat[o];
        const double h = pieceDepth[o];
        const double bx = rx * 0.955, by = ry * 0.955;
        const double e = liveEnergy(o);
        const double hoop = h > 50.0 ? 7.0 : 5.5;
        pool(g, cx + 12.0, cy + h + by * 0.7 + 4.0, rx * 1.3, ry * 1.0, 0x000000, 0.42, 9);
        // The staves.
        for (int i = 0; i < staves; ++i) {
            const double a0 = pi * (1.0 - static_cast<double>(i) / staves);
            const double a1 = pi * (1.0 - static_cast<double>(i + 1) / staves);
            const int colour = staveColour(wood, 0.5 * (a0 + a1), o * 31 + i);
            g.linearGradient(0, cy, 0, cy + h + by, mixColour(colour, woodLit(wood), 0.16),
                             mixColour(colour, woodDark(wood), 0.42));
            g.beginPath();
            g.moveTo(cx + rx * cos(a0), cy + ry * sin(a0));
            g.lineTo(cx + rx * cos(a1), cy + ry * sin(a1));
            g.lineTo(cx + bx * cos(a1), cy + h + by * sin(a1));
            g.lineTo(cx + bx * cos(a0), cy + h + by * sin(a0));
            g.closePath();
            g.fill();
        }
        // Their seams (the first snare's are dark inlays), and the grain.
        g.strokeStyle(wood == 1 ? 0x4a1c10 : 0x030a05);
        g.globalAlpha(wood == 1 ? 0.9 : 0.5);
        g.lineWidth(wood == 1 ? 2.0 : 0.7);
        g.beginPath();
        for (int i = 1; i < staves; ++i) {
            const double a = pi * (1.0 - static_cast<double>(i) / staves);
            g.moveTo(cx + rx * cos(a), cy + ry * sin(a));
            g.lineTo(cx + bx * cos(a), cy + h + by * sin(a));
        }
        g.stroke();
        g.strokeStyle(woodLit(wood));
        g.globalAlpha(0.16);
        g.lineWidth(0.6);
        g.beginPath();
        for (int i = 0; i < staves * 2; ++i) {
            const double a = pi * (1.0 - (i + 0.2 + 0.6 * grainAt(o * 53 + i)) / (staves * 2.0));
            const double t0 = 0.1 + 0.3 * grainAt(o * 59 + i);
            const double t1 = t0 + 0.25 + 0.3 * grainAt(o * 61 + i);
            g.moveTo(cx + lerp(rx, bx, t0) * cos(a), cy + h * t0 + lerp(ry, by, t0) * sin(a));
            g.lineTo(cx + lerp(rx, bx, t1) * cos(a), cy + h * t1 + lerp(ry, by, t1) * sin(a));
        }
        g.stroke();
        g.globalAlpha(1.0);
        // The bottom hoop, then the top one's face.
        hoopFill(g, cy + h - hoop, cy + h + by);
        bandPath(g, cx, cy + h - hoop, cy + h, bx + 1.6, by + 0.8);
        g.fill();
        hoopFill(g, cy, cy + ry + hoop);
        bandPath(g, cx, cy, cy + hoop, rx + 2.2, ry + 1.2);
        g.fill();
        g.strokeStyle(0xd58a58);
        g.globalAlpha(0.45);
        g.lineWidth(0.7);
        g.beginPath();
        halfRing(g, cx, cy + h - hoop + 0.6, bx + 1.4, by + 0.7, true, true);
        g.stroke();
        g.strokeStyle(0x000000);
        g.globalAlpha(0.5);
        g.lineWidth(1.0);
        g.beginPath();
        halfRing(g, cx, cy + hoop + 0.6, rx + 1.2, ry + 0.6, true, true);
        g.stroke();
        g.globalAlpha(1.0);
        lacing(g, cx, cy + hoop * 0.55, rx + 2.4, ry + 1.3, cy + h - hoop * 0.5, bx + 1.9, by + 1.0,
               pairs, e);
        // The head.
        g.save();
        g.translate(cx, cy);
        g.scale(1.0, pieceFlat[o]);
        headDisc(g, o, rx - 1.0, o == kSnare1 || o == kSnare2 ? 0.5 : 0.42);
        marks(g, o, rx + 2.4);
        g.restore();
    }

    // A snare's wires, seen under its bottom hoop: silver ends that shimmer
    // as the bed rattles, and the strainer's lever on the shell, up with
    // the wires on and dropped with them thrown off.
    void drawWires(Canvas& g, int o, double amount, double rattle) {
        const double cx = pieceX[o], cy = pieceY[o] + pieceDepth[o];
        const double bx = pieceR[o] * 0.955, by = bx * pieceFlat[o];
        const bool on = amount > 0.0;
        if (on) {
            if (rattle > 0.01) pool(g, cx, cy + by + 3.0, bx * 0.9, 9.0, 0xdfe9f4, 0.3 * rattle, 7);
            g.strokeStyle(mixColour(0x9aa3ad, 0xffffff, rattle));
            g.globalAlpha(0.8 + 0.2 * rattle);
            g.lineWidth(1.1);
            g.beginPath();
            for (int i = 0; i < 15; ++i) {
                const double a = pi * (0.5 + (i - 7.0) * 0.045);
                const double x = cx + bx * cos(a), y = cy + by * sin(a);
                g.moveTo(x, y + 1.0);
                g.lineTo(x, y + 5.4 + 2.2 * rattle * grainAt(i + 5));
            }
            g.stroke();
            g.globalAlpha(1.0);
        }
        // The strainer, on the right of the shell.
        const double a = 0.2 * pi;
        const double sx = pieceX[o] + pieceR[o] * 0.98 * cos(a);
        const double sy = pieceY[o] + pieceR[o] * pieceFlat[o] * sin(a) + pieceDepth[o] * 0.5;
        g.linearGradient(0, sy - 7.0, 0, sy + 7.0, 0xb9bcc2, 0x44464b);
        g.beginPath();
        g.roundRect(sx - 3.2, sy - 6.0, 6.4, 12.0, 1.5);
        g.fill();
        g.lineCap(LineCap::Round);
        g.strokeStyle(on ? 0xe6eaef : 0x7b7f86);
        g.lineWidth(2.0);
        g.beginPath();
        g.moveTo(sx, sy - 2.0);
        if (on)
            g.lineTo(sx + 1.5, sy - 11.0);
        else
            g.lineTo(sx + 8.5, sy + 4.0);
        g.stroke();
        g.lineCap(LineCap::Butt);
        g.fillStyle(on ? mixColour(0xcfd6de, 0xffffff, rattle) : 0x3a2a22);
        g.beginPath();
        g.circle(sx, sy + 3.2, 1.3);
        g.fill();
    }

    // Three chrome legs under a drum, to the floor.
    void drawLegs(Canvas& g, int o, double reach) {
        const double cx = pieceX[o];
        const double floorY = pieceY[o] + pieceDepth[o] + pieceR[o] * pieceFlat[o];
        const double from = pieceY[o] + pieceDepth[o] * 0.45;
        const double rx = pieceR[o];
        tube(g, cx - rx * 0.9, from + 4.0, cx - rx * 0.9 - reach, floorY + reach * 0.55, 2.4);
        tube(g, cx + rx * 0.9, from + 4.0, cx + rx * 0.9 + reach, floorY + reach * 0.55, 2.4);
        g.fillStyle(0x0b0b0c);
        g.beginPath();
        g.circle(cx - rx * 0.9 - reach, floorY + reach * 0.55, 2.8);
        g.circle(cx + rx * 0.9 + reach, floorY + reach * 0.55, 2.8);
        g.fill();
    }

    // The kick, lying toward the stool: the top of its shell running away,
    // roped between its two hoops, the head facing the drummer, and the
    // pedal with its beater.
    void drawKick(Canvas& g) {
        const int o = kKick;
        const double cx = pieceX[o], cy = pieceY[o];
        const double rx = pieceR[o], ry = rx * pieceFlat[o];
        const double fy = cy - kKickLength;
        const double fx = rx * 0.88, fry = ry * 0.88;
        const double e = liveEnergy(o);
        pool(g, cx + 10.0, cy + ry * 0.55, rx * 1.5, ry * 0.95, 0x000000, 0.5, 10);
        // The spurs.
        tube(g, cx - rx * 0.88, cy - kKickLength * 0.72, cx - rx * 1.2, cy - kKickLength * 0.3,
             2.6);
        tube(g, cx + rx * 0.88, cy - kKickLength * 0.72, cx + rx * 1.2, cy - kKickLength * 0.3,
             2.6);
        // The staves, from the far hoop to the near one over the top.
        const int staves = 18;
        for (int i = 0; i < staves; ++i) {
            const double a0 = pi * (1.0 - static_cast<double>(i) / staves);
            const double a1 = pi * (1.0 - static_cast<double>(i + 1) / staves);
            const int colour = staveColour(0, 0.5 * (a0 + a1), i + 3);
            g.linearGradient(0, fy - fry, 0, cy, mixColour(colour, woodDark(0), 0.3),
                             mixColour(colour, woodLit(0), 0.12));
            g.beginPath();
            g.moveTo(cx + fx * cos(a0), fy - fry * sin(a0));
            g.lineTo(cx + fx * cos(a1), fy - fry * sin(a1));
            g.lineTo(cx + rx * cos(a1), cy - ry * sin(a1));
            g.lineTo(cx + rx * cos(a0), cy - ry * sin(a0));
            g.closePath();
            g.fill();
        }
        g.strokeStyle(0x030a05);
        g.globalAlpha(0.5);
        g.lineWidth(0.7);
        g.beginPath();
        for (int i = 1; i < staves; ++i) {
            const double a = pi * (1.0 - static_cast<double>(i) / staves);
            g.moveTo(cx + fx * cos(a), fy - fry * sin(a));
            g.lineTo(cx + rx * cos(a), cy - ry * sin(a));
        }
        g.stroke();
        // The lamp along the top of the shell.
        g.strokeStyle(0xd8ffc0);
        g.globalAlpha(0.1);
        g.lineWidth(9.0);
        g.beginPath();
        g.moveTo(cx - fx * 0.36, fy - fry * 0.93);
        g.lineTo(cx - rx * 0.36, cy - ry * 0.93);
        g.stroke();
        g.globalAlpha(1.0);
        // The far hoop and the near one's edge, as bands over the top.
        for (int end = 0; end < 2; ++end) {
            const double y = end == 0 ? fy : cy;
            const double hx = end == 0 ? fx + 1.5 : rx + 3.0;
            const double hy = end == 0 ? fry + 1.0 : ry + 2.0;
            const double thick = end == 0 ? 6.0 : 8.0;
            hoopFill(g, y - hy - thick, y);
            g.beginPath();
            halfRing(g, cx, y - thick, hx, -hy, true, true);
            halfRing(g, cx, y, hx, -hy, false, false);
            g.closePath();
            g.fill();
            g.strokeStyle(0xd58a58);
            g.globalAlpha(0.5);
            g.lineWidth(0.8);
            g.beginPath();
            halfRing(g, cx, y - thick + 0.6, hx - 0.4, -hy, true, true);
            g.stroke();
            g.globalAlpha(1.0);
        }
        lacing(g, cx, fy - 1.0, fx + 2.2, -(fry + 1.6), cy - 8.0, rx + 3.4, -(ry + 2.6), 7, e);
        // The head, with the beater's mark.
        g.save();
        g.translate(cx, cy);
        g.scale(1.0, pieceFlat[o]);
        headDisc(g, o, rx - 1.0, 0.36);
        marks(g, o, rx + 2.4);
        g.restore();
        // The pedal: its plate on the rug, the board, the cam and the beater,
        // which lies back at rest and meets the head as the drum sounds.
        const double py = cy + ry;
        g.fillStyle(0x000000);
        g.globalAlpha(0.45);
        g.beginPath();
        g.roundRect(cx - 12.0, py + 2.0, 30.0, 37.0, 4.0);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(cx - 13.0, 0, cx + 13.0, 0, 0x7d8188, 0x2c2e32);
        g.beginPath();
        g.moveTo(cx - 8.0, py - 3.0);
        g.lineTo(cx + 8.0, py - 3.0);
        g.lineTo(cx + 12.5, py + 35.0);
        g.lineTo(cx - 12.5, py + 35.0);
        g.closePath();
        g.fill();
        g.strokeStyle(0x15161a);
        g.globalAlpha(0.6);
        g.lineWidth(1.0);
        g.beginPath();
        for (int i = 0; i < 7; ++i) {
            const double t = (i + 1.0) / 9.0;
            g.moveTo(cx - 6.0 - 4.0 * t, py + 35.0 * t);
            g.lineTo(cx + 6.0 + 4.0 * t, py + 35.0 * t);
        }
        g.stroke();
        g.globalAlpha(1.0);
        g.fillStyle(0x191a1d);
        g.beginPath();
        g.roundRect(cx - 13.5, py + 28.0, 27.0, 9.0, 2.5);
        g.fill();
        const double by = cy + 30.0 - 20.0 * clamp(e * 1.6, 0.0, 1.0);
        tube(g, cx, py - 2.0, cx, by + 6.0, 2.4);
        g.fillStyle(0x000000);
        g.globalAlpha(0.35);
        g.beginPath();
        g.ellipse(cx + 3.0, by + 4.0, 9.0, 8.0);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(cx - 8.0, 0, cx + 8.0, 0, 0xf4ecd8, 0x9c8f76);
        g.beginPath();
        g.roundRect(cx - 7.5, by - 8.0, 15.0, 15.0, 5.0);
        g.fill();
        g.strokeStyle(0x5b5140);
        g.globalAlpha(0.5);
        g.lineWidth(0.7);
        g.stroke();
        g.globalAlpha(1.0);
        g.linearGradient(0, py - 8.0, 0, py + 2.0, 0xb9bcc2, 0x3b3d42);
        g.beginPath();
        g.roundRect(cx - 9.0, py - 7.0, 18.0, 8.0, 2.0);
        g.fill();
    }

    // The toms' mount on the kick: a post and a bar, with the arms that the
    // splash and the accent bell hang from.
    void drawMount(Canvas& g) {
        tube(g, 600.0, 296.0, 600.0, 232.0, 4.0);
        tube(g, 498.0, 240.0, 708.0, 240.0, 3.4);
        tube(g, 540.0, 238.0, 530.0, 104.0, 2.2);
        tube(g, 660.0, 238.0, 668.0, 102.0, 2.2);
    }

    // The cowbell on its clamp, its mouth toward the stool.
    void drawCowbell(Canvas& g) {
        const int o = kCowbell;
        const double x = pieceX[o], y = pieceY[o];
        const double e = liveEnergy(o);
        const bool held = dragging == 2 || dragging == 4;
        const bool hot = held ? heldPiece == o : hotPiece == o;
        tube(g, x - 8.0, y - 4.0, x - 30.0, y - 12.0, 2.4);
        g.save();
        g.translate(x, y);
        g.rotate(0.2);
        g.fillStyle(0x000000);
        g.globalAlpha(0.4);
        g.beginPath();
        g.roundRect(-15.0, -7.0, 36.0, 22.0, 3.0);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, -11.0, 0, 12.0, 0xd9b869, 0x6a4a1c);
        g.beginPath();
        g.moveTo(-17.0, -6.5);
        g.lineTo(17.0, -10.5);
        g.lineTo(19.0, 11.0);
        g.lineTo(-17.0, 6.5);
        g.closePath();
        g.fill();
        g.strokeStyle(pieceGroup[o] == selGroup ? kBrassLit : 0x3a2608);
        g.globalAlpha(pieceGroup[o] == selGroup ? 0.9 : 0.6);
        g.lineWidth(pieceGroup[o] == selGroup ? 1.2 : 0.8);
        g.stroke();
        g.globalAlpha(1.0);
        // Its mouth, and the light along its upper edge.
        g.fillStyle(0x1c1206);
        g.beginPath();
        g.ellipse(18.0, 0.3, 3.4, 10.4);
        g.fill();
        g.strokeStyle(0xfff0c0);
        g.globalAlpha(0.6);
        g.lineWidth(0.9);
        g.beginPath();
        g.moveTo(-16.0, -5.6);
        g.lineTo(16.5, -9.5);
        g.stroke();
        if (e > 0.004) {
            g.fillStyle(kBrassLit);
            g.globalAlpha(0.5 * e);
            g.beginPath();
            g.moveTo(-17.0, -6.5);
            g.lineTo(17.0, -10.5);
            g.lineTo(19.0, 11.0);
            g.lineTo(-17.0, 6.5);
            g.closePath();
            g.fill();
        }
        if (hot) {
            g.strokeStyle(0xffffff);
            g.globalAlpha(0.9);
            g.lineWidth(1.3);
            g.beginPath();
            g.roundRect(-20.0, -13.5, 42.0, 27.5, 4.0);
            g.stroke();
        }
        g.globalAlpha(1.0);
        g.restore();
    }

    // --- The cymbals --------------------------------------------------------------------------

    int bronzeLit(int kind) const {
        return kind == 0 ? 0xf6dc92 : (kind == 1 ? 0xc7a25c : (kind == 2 ? 0xecc277 : 0xf3d684));
    }
    int bronzeDeep(int kind) const {
        return kind == 0 ? 0xa47628 : (kind == 1 ? 0x67481c : (kind == 2 ? 0x8e5a22 : 0xa9822f));
    }

    // The stands: a tube up from three feet and a boom to the plate's
    // middle. Drawn before the drums, which hide what stands behind them.
    void drawStands(Canvas& g) {
        for (int o = kRide1; o <= kChina2; ++o) {
            if (standX[o] <= 0.0) continue;
            const double bx = standX[o], by = standY[o];
            const double elbow = min(by - 46.0, pieceY[o] + 64.0);
            tripod(g, bx, by, 17.0);
            tube(g, bx, by - 8.0, bx, elbow, 3.6);
            tube(g, bx, elbow, pieceX[o], pieceY[o] + 2.0, 2.6);
            g.fillStyle(0x17181a);
            g.beginPath();
            g.circle(bx, elbow, 3.6);
            g.fill();
        }
        // The hi-hat's, from its pedal, and the snares' and the floor tom's.
        tripod(g, pieceX[kHat], kPedalToe - 2.0, 20.0);
        tube(g, pieceX[kHat], kPedalToe - 8.0, pieceX[kHat], pieceY[kHat] + 4.0, 3.8);
        drawLegs(g, kSnare1, 10.0);
        drawLegs(g, kSnare2, 10.0);
        drawLegs(g, kTomFloor, 6.0);
    }

    // One plate, in its own plane (the caller has leaned and flattened the
    // canvas): its edge, the bronze under the lamp, the lathe's grooves, the
    // hammer's marks, two cones of light, and the bell.
    void plate(Canvas& g, int o, double r, bool under) {
        const int kind = pieceBronze[o];
        const int lit = bronzeLit(kind), deep = bronzeDeep(kind);
        const double bell = pieceBell[o] * r;
        const double thick = 1.7 / pieceFlat[o];
        g.fillStyle(0x3a2710);
        g.beginPath();
        g.circle(0, thick, r);
        g.fill();
        g.radialGradient(-0.2 * r, -0.3 * r, 0.12 * r, 1.2 * r, mixColour(lit, deep, 0.25), deep);
        g.beginPath();
        g.circle(0, 0, r);
        g.fill();
        if (under) {
            g.strokeStyle(lit);
            g.globalAlpha(0.5);
            g.lineWidth(0.9);
            g.beginPath();
            g.arc(0, 0, r - 0.5, 0.05 * pi, 0.95 * pi);
            g.stroke();
            g.globalAlpha(1.0);
            return;
        }
        // The grooves: dark and light rings, unevenly spaced.
        const int rings = r > 40.0 ? 15 : 9;
        for (int pass = 0; pass < 2; ++pass) {
            g.strokeStyle(pass == 0 ? 0x2a1904 : 0xfff3c6);
            g.globalAlpha(pass == 0 ? (kind == 1 ? 0.3 : 0.2) : 0.17);
            g.lineWidth(pass == 0 ? 0.9 : 0.6);
            for (int j = 0; j < rings; ++j) {
                const double at = (j + 0.25 + 0.5 * grainAt(o * 17 + j) + pass * 0.4) / rings;
                g.beginPath();
                g.circle(0, 0, bell + (r - bell) * clamp(at, 0.02, 0.985));
                g.stroke();
            }
        }
        // The hammer's marks.
        const int dents = r > 40.0 ? (kind == 1 ? 70 : 44) : 16;
        for (int pass = 0; pass < 2; ++pass) {
            g.fillStyle(pass == 0 ? 0x2a1904 : 0xfff3c6);
            g.globalAlpha(pass == 0 ? 0.16 : 0.2);
            g.beginPath();
            for (int j = 0; j < dents; ++j) {
                const double at = bell + (r - bell) * (0.08 + 0.86 * grainAt(o * 29 + j));
                const double a = twoPi * grainAt(o * 37 + j * 3);
                const double size = 0.9 + 1.3 * grainAt(o * 41 + j);
                g.circle(at * cos(a) + (pass == 0 ? 0.0 : -0.5),
                         at * sin(a) + (pass == 0 ? 0.0 : -0.8), pass == 0 ? size : size * 0.55);
            }
            g.fill();
        }
        // The lamp's two cones across the plate, and the shade beside them.
        g.fillStyle(0x1e1203);
        g.globalAlpha(0.13);
        for (int side = 0; side < 2; ++side) {
            g.beginPath();
            g.moveTo(0, 0);
            g.arc(0, 0, r * 0.985, -0.62 + side * pi, 0.1 + side * pi);
            g.closePath();
            g.fill();
        }
        g.fillStyle(0xfff6d2);
        for (int side = 0; side < 2; ++side) {
            const double phi = -2.05 + side * pi;
            const double weight = side == 0 ? 1.0 : 0.62;
            g.globalAlpha(0.15 * weight);
            g.beginPath();
            g.moveTo(0, 0);
            g.arc(0, 0, r * 0.985, phi - 0.3, phi + 0.3);
            g.closePath();
            g.fill();
            g.globalAlpha(0.2 * weight);
            g.beginPath();
            g.moveTo(0, 0);
            g.arc(0, 0, r * 0.985, phi - 0.14, phi + 0.14);
            g.closePath();
            g.fill();
            g.globalAlpha(0.3 * weight);
            g.beginPath();
            g.moveTo(0, 0);
            g.arc(0, 0, r * 0.985, phi - 0.045, phi + 0.045);
            g.closePath();
            g.fill();
        }
        g.globalAlpha(1.0);
        if (kind == 2) {
            // A china's flange turns up: shaded where it rises, with a
            // bright fold and a lit far edge.
            g.strokeStyle(0x3a2208);
            g.globalAlpha(0.42);
            g.lineWidth(0.17 * r);
            g.beginPath();
            g.arc(0, 0, 0.9 * r, -0.08 * pi, 1.08 * pi);
            g.stroke();
            g.strokeStyle(0xfff3c6);
            g.globalAlpha(0.28);
            g.beginPath();
            g.arc(0, 0, 0.9 * r, 1.14 * pi, 1.86 * pi);
            g.stroke();
            g.globalAlpha(0.85);
            g.lineWidth(1.1);
            g.beginPath();
            g.circle(0, 0, 0.805 * r);
            g.stroke();
            g.globalAlpha(1.0);
        }
        // The edge's light.
        g.strokeStyle(lit);
        g.globalAlpha(0.75);
        g.lineWidth(1.0);
        g.beginPath();
        g.circle(0, 0, r - 0.5);
        g.stroke();
        g.strokeStyle(0xfffbe6);
        g.globalAlpha(0.8);
        g.lineWidth(1.2);
        g.beginPath();
        g.arc(0, 0, r - 0.6, 1.08 * pi, 1.5 * pi);
        g.stroke();
        g.globalAlpha(1.0);
        // The bell: its foot's shade, and the dome (a china's has a flat
        // top), raised toward the lamp.
        const double rise = bell * 0.3 / pieceFlat[o];
        g.fillStyle(0x1e1203);
        g.globalAlpha(0.4);
        g.beginPath();
        g.circle(0.06 * bell, 0.1 * bell, bell * 1.07);
        g.fill();
        g.globalAlpha(1.0);
        g.radialGradient(-0.32 * bell, -rise - 0.36 * bell, 0.08 * bell, 1.25 * bell,
                         mixColour(lit, 0xffffff, 0.35), deep);
        g.beginPath();
        g.circle(0, -rise * 0.5, bell);
        g.fill();
        if (kind == 2) {
            g.linearGradient(0, -rise - bell, 0, -rise + bell, mixColour(lit, 0xffffff, 0.3),
                             mixColour(lit, deep, 0.6));
            g.beginPath();
            g.circle(0, -rise, bell * 0.72);
            g.fill();
        }
        g.fillStyle(0xffffff);
        g.globalAlpha(0.5);
        g.beginPath();
        g.circle(-0.34 * bell, -rise * 0.5 - 0.4 * bell, bell * 0.2);
        g.fill();
        g.globalAlpha(1.0);
    }

    // The felt and the wing nut on a plate's middle.
    void wingNut(Canvas& g, double y) {
        g.fillStyle(0x0b0b0c);
        g.beginPath();
        g.ellipse(0, y, 4.6, 2.6);
        g.fill();
        g.lineCap(LineCap::Round);
        g.strokeStyle(0xc5c9cf);
        g.lineWidth(1.5);
        g.beginPath();
        g.moveTo(-4.2, y - 3.4);
        g.lineTo(4.2, y - 1.8);
        g.stroke();
        g.lineCap(LineCap::Butt);
        g.fillStyle(0xeef0f3);
        g.beginPath();
        g.circle(0, y - 2.6, 1.5);
        g.fill();
    }

    // A cymbal on its stand: it tips and shines as it rings, and a hand on
    // it darkens it.
    void drawCymbal(Canvas& g, int o) {
        const double e = clamp(liveEnergy(o), 0.0, 1.0);
        const double r = pieceR[o];
        const double way = o % 2 == 0 ? 1.0 : -1.0;
        const bool damped =
            dragging == 4 && heldPiece >= 0 && chokes(o) && handSet(o) == handSet(heldPiece);
        // Its shade on what lies below.
        pool(g, pieceX[o] + 14.0, pieceY[o] + 22.0, r * 0.95, r * pieceFlat[o] * 0.9, 0x000000,
             0.22, 7);
        g.save();
        g.translate(pieceX[o], pieceY[o]);
        g.rotate(pieceLean[o] + 0.035 * e * way);
        g.scale(1.0, pieceFlat[o] * (1.0 + 0.1 * e * way));
        plate(g, o, r, false);
        if (e > 0.004) {
            g.fillStyle(kBrassLit);
            g.globalAlpha(0.3 * e);
            g.beginPath();
            g.circle(0, 0, r);
            g.fill();
            g.strokeStyle(0xffffff);
            g.globalAlpha(0.5 * e);
            g.lineWidth(1.4);
            g.beginPath();
            g.circle(0, 0, r * clamp(1.0 - 0.6 * e, 0.3, 1.0));
            g.stroke();
            g.globalAlpha(1.0);
        }
        if (damped) {
            g.fillStyle(0x0a0603);
            g.globalAlpha(0.45);
            g.beginPath();
            g.circle(0, 0, r);
            g.fill();
            g.globalAlpha(1.0);
        }
        marks(g, o, r);
        g.restore();
        g.save();
        g.translate(pieceX[o], pieceY[o]);
        wingNut(g, -pieceBell[o] * r * 0.3 - 1.5);
        g.restore();
        if (damped && o == heldPiece) drawHand(g, pieceX[o], pieceY[o] + r * pieceFlat[o] * 0.86);
    }

    // The hand that chokes a cymbal: a palm on its near edge and four
    // fingers over it.
    void drawHand(Canvas& g, double x, double y) {
        g.lineCap(LineCap::Round);
        for (int pass = 0; pass < 2; ++pass) {
            g.strokeStyle(pass == 0 ? 0x000000 : 0xe9c9a4);
            g.fillStyle(pass == 0 ? 0x000000 : 0xe9c9a4);
            g.globalAlpha(pass == 0 ? 0.4 : 1.0);
            const double off = pass == 0 ? 1.6 : 0.0;
            g.lineWidth(4.2);
            g.beginPath();
            for (int f = 0; f < 4; ++f) {
                g.moveTo(x - 7.5 + f * 5.0 + off, y + 2.0 + off);
                g.lineTo(x - 9.5 + f * 5.6 + off, y - 11.0 - (f == 1 || f == 2 ? 3.0 : 0.0) + off);
            }
            g.moveTo(x + 9.0 + off, y + 5.0 + off);
            g.lineTo(x + 15.0 + off, y - 1.0 + off);
            g.stroke();
            g.beginPath();
            g.ellipse(x + off, y + 6.0 + off, 10.5, 7.0);
            g.fill();
        }
        g.globalAlpha(1.0);
        g.lineCap(LineCap::Butt);
    }

    // The hi-hat: the bottom plate, the top one above it by as much as the
    // pedal is up, and the rod and clutch through both.
    void drawHat(Canvas& g) {
        const int o = kHat;
        const double e = clamp(liveEnergy(o), 0.0, 1.0);
        const double r = pieceR[o];
        const double up = pedalUp();
        const double gap = 2.0 + 16.0 * up;
        pool(g, pieceX[o] + 12.0, pieceY[o] + 24.0, r * 0.95, r * pieceFlat[o] * 0.9, 0x000000,
             0.25, 7);
        g.save();
        g.translate(pieceX[o], pieceY[o] + 3.0);
        g.rotate(pieceLean[o]);
        g.scale(1.0, pieceFlat[o]);
        plate(g, o, r - 0.5, true);
        g.restore();
        // The dark between the plates.
        if (gap > 3.0) {
            g.save();
            g.translate(pieceX[o], pieceY[o] + 2.0 - gap * 0.4);
            g.rotate(pieceLean[o]);
            g.scale(1.0, pieceFlat[o]);
            g.fillStyle(0x070504);
            g.globalAlpha(0.55);
            g.beginPath();
            g.circle(0, 0, r - 2.0);
            g.fill();
            g.globalAlpha(1.0);
            g.restore();
        }
        g.save();
        g.translate(pieceX[o], pieceY[o] + 3.0 - gap);
        g.rotate(pieceLean[o] + 0.03 * e);
        g.scale(1.0, pieceFlat[o] * (1.0 + 0.07 * e));
        plate(g, o, r, false);
        if (e > 0.004) {
            g.fillStyle(kBrassLit);
            g.globalAlpha(0.3 * e);
            g.beginPath();
            g.circle(0, 0, r);
            g.fill();
            g.strokeStyle(0xffffff);
            g.globalAlpha(0.5 * e);
            g.lineWidth(1.4);
            g.beginPath();
            g.circle(0, 0, r * clamp(1.0 - 0.6 * e, 0.3, 1.0));
            g.stroke();
            g.globalAlpha(1.0);
        }
        marks(g, o, r);
        g.restore();
        // The rod and the clutch.
        const double top = pieceY[o] + 3.0 - gap - pieceBell[o] * r * 0.3;
        tube(g, pieceX[o], top, pieceX[o], top - 24.0, 2.0);
        g.linearGradient(pieceX[o] - 4.0, 0, pieceX[o] + 4.0, 0, 0xd0d4da, 0x4a4c51);
        g.beginPath();
        g.roundRect(pieceX[o] - 3.6, top - 7.0, 7.2, 7.0, 1.5);
        g.fill();
        g.fillStyle(0x0b0b0c);
        g.beginPath();
        g.ellipse(pieceX[o], top, 4.6, 2.4);
        g.fill();
    }

    // The hi-hat's pedal: hinged at the heel, its toe as high as the pedal
    // is up, over its shadow on the rug.
    void drawHatPedal(Canvas& g) {
        const double up = pedalUp();
        const double toe = kPedalToe - 15.0 * up;
        const double x = kPedalX;
        const bool hot = dragging == 3 || (dragging == 0 && hotPiece == kHat && hotPedal);
        // The link from the stand's foot, and the base plate.
        tube(g, pieceX[kHat], kPedalToe - 6.0, x, kPedalToe + 2.0, 2.6);
        g.fillStyle(0x000000);
        g.globalAlpha(0.5);
        g.beginPath();
        g.moveTo(x - 9.0, kPedalToe + 3.0);
        g.lineTo(x + 13.0, kPedalToe + 3.0);
        g.lineTo(x + 17.0, kPedalHeel + 5.0);
        g.lineTo(x - 12.0, kPedalHeel + 5.0);
        g.closePath();
        g.fill();
        g.globalAlpha(1.0);
        g.fillStyle(0x191a1d);
        g.beginPath();
        g.roundRect(x - 13.5, kPedalHeel - 9.0, 27.0, 13.0, 3.0);
        g.fill();
        // The board.
        g.linearGradient(x - 12.0, 0, x + 12.0, 0, 0x9da1a8, 0x34363b);
        g.beginPath();
        g.moveTo(x - 8.0, toe);
        g.lineTo(x + 8.0, toe);
        g.lineTo(x + 11.5, kPedalHeel - 7.0);
        g.lineTo(x - 11.5, kPedalHeel - 7.0);
        g.closePath();
        g.fill();
        if (hot || selGroup == 3) {
            g.strokeStyle(hot ? 0xffffff : kBrassLit);
            g.globalAlpha(hot ? 0.9 : 0.7);
            g.lineWidth(hot ? 1.3 : 1.0);
            g.stroke();
            g.globalAlpha(1.0);
        }
        g.strokeStyle(0x121316);
        g.globalAlpha(0.65);
        g.lineWidth(1.0);
        g.beginPath();
        for (int i = 0; i < 8; ++i) {
            const double t = (i + 1.0) / 10.0;
            const double y = lerp(toe, kPedalHeel - 7.0, t);
            g.moveTo(x - 6.0 - 3.0 * t, y);
            g.lineTo(x + 6.0 + 3.0 * t, y);
        }
        g.stroke();
        g.globalAlpha(1.0);
        // The toe's lit edge, and the chain up to the rod.
        g.fillStyle(0xe4e7eb);
        g.fillRect(x - 8.0, toe, 16.0, 1.6);
        g.strokeStyle(0xaeb2b8);
        g.globalAlpha(0.8);
        g.lineWidth(1.2);
        g.beginPath();
        g.moveTo(x - 1.0, toe);
        g.lineTo(pieceX[kHat], kPedalToe - 12.0 - 4.0 * up);
        g.stroke();
        g.globalAlpha(1.0);
    }

    // A pair of sticks left on the rug.
    void drawSticks(Canvas& g) {
        for (int k = 0; k < 2; ++k) {
            const double x0 = 968.0 + k * 9.0, y0 = 446.0 - k * 7.0;
            const double x1 = 1104.0 + k * 3.0, y1 = 414.0 - k * 4.0;
            g.lineCap(LineCap::Round);
            g.strokeStyle(0x000000);
            g.globalAlpha(0.4);
            g.lineWidth(4.4);
            g.beginPath();
            g.moveTo(x0 + 2.0, y0 + 3.0);
            g.lineTo(x1 + 2.0, y1 + 3.0);
            g.stroke();
            g.globalAlpha(1.0);
            g.strokeStyle(0xc9a56c);
            g.lineWidth(3.6);
            g.beginPath();
            g.moveTo(x0, y0);
            g.lineTo(x1, y1);
            g.stroke();
            g.strokeStyle(0xf3ddb0);
            g.globalAlpha(0.7);
            g.lineWidth(1.0);
            g.beginPath();
            g.moveTo(x0, y0 - 0.9);
            g.lineTo(x1, y1 - 0.9);
            g.stroke();
            g.globalAlpha(1.0);
            g.fillStyle(0xd9b87e);
            g.beginPath();
            g.ellipse(x1 + 2.0, y1 - 0.5, 3.4, 2.4);
            g.fill();
            g.lineCap(LineCap::Butt);
        }
    }

    // The whole kit, from the far side to the near.
    void drawKit(Canvas& g) {
        drawStands(g);
        drawKick(g);
        drawMount(g);
        drawDrum(g, kTomMid, 0, 13, 5);
        drawDrum(g, kTomHigh, 0, 12, 5);
        drawDrum(g, kTomLow, 0, 14, 5);
        drawCowbell(g);
        drawDrum(g, kTomFloor, 0, 16, 6);
        drawDrum(g, kSnare2, 2, 16, 7);
        drawWires(g, kSnare2, snare2Wires.value(), clamp(liveWires(1), 0.0, 1.0));
        drawDrum(g, kSnare1, 1, 16, 7);
        drawWires(g, kSnare1, snareWires.value(), clamp(liveWires(0), 0.0, 1.0));
        drawHatPedal(g);
        drawSticks(g);
        const Array<int, 9> order = {kBell,   kSplash, kCrash1, kCrash2, kRide2,
                                     kChina2, kChina1, kRide1,  kCrash3};
        for (int j = 0; j < 9; ++j) {
            if (order[j] == kRide1) drawHat(g);
            drawCymbal(g, order[j]);
        }
    }

    // --- The bar above: the name, the readout and the level ---------------------------------

    // Text from x on, and where it ends.
    double written(Canvas& g, const char* text, double x, double y) {
        g.fillText(text, x, y);
        return x + g.measureText(text);
    }
    double pieceTitle(Canvas& g, int o, double x, double y) {
        const Array<const char*, 18> names = {
            "KICK 18×18",   "SNARE 14×5",      "SNARE 14×6",  "FLOOR TOM 14×14",  "LOW TOM 13\"",
            "MID TOM 12\"", "HIGH TOM 10\"",   "HI-HAT 14\"", "BRIGHT RIDE 20\"", "DARK RIDE 20\"",
            "CRASH 18\"",   "CRASH 20\"",      "CRASH 16\"",  "CHINA 20\"",       "CHINA 18\"",
            "SPLASH 8\"",   "ACCENT BELL 6\"", "COWBELL"};
        return written(g, names[o], x, y);
    }
    double artTitle(Canvas& g, int art, double x, double y) {
        const Array<const char*, 34> names = {"HARD BEATER",
                                              "ROUND BEATER",
                                              "CENTRE",
                                              "GHOST",
                                              "CROSS-STICK",
                                              "WIRES OFF",
                                              "CENTRE",
                                              "GHOST",
                                              "WIRES OFF",
                                              "",
                                              "",
                                              "",
                                              "",
                                              "CLOSED",
                                              "HALF OPEN",
                                              "OPEN",
                                              "FOOT CHICK",
                                              "FOOT SPLASH",
                                              "BOW",
                                              "BELL",
                                              "BOW",
                                              "BELL",
                                              "EDGE CRASH",
                                              "",
                                              "",
                                              "",
                                              "",
                                              "",
                                              "",
                                              "",
                                              "",
                                              "CHOKE",
                                              "CHOKE",
                                              "CHOKE"};
        return written(g, names[art], x, y);
    }
    bool artNamed(int art) const {
        return art >= 0 && (art < 9 || (art > 12 && art < 23) || art > 30);
    }
    void groupTitle(Canvas& g, int j, double x, double y) const {
        const Array<const char*, 8> names = {"KICK", "SNARE", "TOMS", "HI-HAT",
                                             "RIDE", "CRASH", "PERC", "MAP"};
        g.fillText(names[j], x, y);
    }

    void drawHeader(Canvas& g) {
        // Dark walnut, with its grain and a brass line under it.
        g.linearGradient(0, 0, 0, kStageTop, 0x2a1d13, 0x130d08);
        g.fillRect(0, 0, kEdW, kStageTop);
        g.fillStyle(0x000000);
        g.globalAlpha(0.22);
        g.beginPath();
        for (int i = 0; i < 90; ++i) {
            const double len = 60.0 + 340.0 * grainAt(i + 901);
            g.rect(grainAt(i + 911) * (kEdW - len), 2.0 + grainAt(i + 921) * (kStageTop - 5.0), len,
                   0.6);
        }
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.08);
        g.fillRect(0, 0, kEdW, 1.0);
        g.fillStyle(0x000000);
        g.globalAlpha(0.7);
        g.fillRect(0, kStageTop - 2.0, kEdW, 2.0);
        g.fillStyle(kBrass);
        g.globalAlpha(0.6);
        g.fillRect(0, kStageTop - 2.6, kEdW, 0.8);
        g.globalAlpha(1.0);
        // The nameplate: engraved brass on two screws.
        const double px = 16.0, py = 8.0, pw = 156.0, ph = 30.0;
        g.fillStyle(0x000000);
        g.globalAlpha(0.5);
        g.beginPath();
        g.roundRect(px + 1.0, py + 2.0, pw, ph, 4.0);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, py, 0, py + ph, 0xf0d896, 0x9a7630);
        g.beginPath();
        g.roundRect(px, py, pw, ph, 4.0);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.1);
        g.beginPath();
        for (int i = 0; i < 40; ++i) {
            const double len = 20.0 + 70.0 * grainAt(i + 951);
            g.rect(px + 3.0 + grainAt(i + 961) * (pw - len - 6.0),
                   py + 2.0 + grainAt(i + 971) * (ph - 4.0), len, 0.5);
        }
        g.fill();
        g.globalAlpha(0.6);
        g.fillRect(px + 4.0, py + 0.7, pw - 8.0, 0.8);
        g.globalAlpha(1.0);
        g.strokeStyle(0x5a3f12);
        g.globalAlpha(0.55);
        g.lineWidth(0.7);
        g.beginPath();
        g.roundRect(px + 3.0, py + 3.0, pw - 6.0, ph - 6.0, 2.5);
        g.stroke();
        g.globalAlpha(1.0);
        for (int k = 0; k < 2; ++k) {
            const double sx = k == 0 ? px + 10.0 : px + pw - 10.0;
            g.radialGradient(sx - 0.8, py + ph * 0.5 - 0.8, 0.3, 3.2, 0xfff0c0, 0x6a4c18);
            g.beginPath();
            g.circle(sx, py + ph * 0.5, 2.3);
            g.fill();
            g.strokeStyle(0x3a2608);
            g.lineWidth(0.7);
            g.beginPath();
            g.moveTo(sx - 1.5, py + ph * 0.5 - 1.0);
            g.lineTo(sx + 1.5, py + ph * 0.5 + 1.0);
            g.stroke();
        }
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        g.serifFont(18.0);
        g.fillStyle(0xfff4cc);
        g.globalAlpha(0.7);
        g.fillText("DRUMLIN", px + pw * 0.5, py + ph * 0.5 + 1.4);
        g.globalAlpha(1.0);
        g.fillStyle(0x2c1d08);
        g.fillText("DRUMLIN", px + pw * 0.5, py + ph * 0.5 + 0.5);
        g.textAlign(TextAlign::Left);
        g.boldFont(8.5);
        g.fillStyle(kBrass);
        g.globalAlpha(0.8);
        g.fillText("ACOUSTIC STAVE KIT", px + pw + 14.0, py + ph * 0.5 + 0.5);
        g.globalAlpha(1.0);
        drawReadout(g);
        drawMeter(g);
    }

    void drawReadout(Canvas& g) {
        const double x0 = 372.0, x1 = 828.0, y0 = 8.0, h = 30.0;
        const double cy = y0 + h * 0.5 + 0.5;
        const double lx = x0 + 16.0, rx = x1 - 16.0;
        // A dark glass window in the walnut.
        g.linearGradient(0, y0, 0, y0 + h, 0x070605, 0x15110d);
        g.beginPath();
        g.roundRect(x0, y0, x1 - x0, h, 5.0);
        g.fill();
        g.strokeStyle(kBrass);
        g.globalAlpha(0.4);
        g.lineWidth(0.8);
        g.stroke();
        g.globalAlpha(1.0);
        g.textBaseline(TextBaseline::Middle);
        const int k =
            dragging == 1 || dragging == 5 ? dragCtl : (dragging == 3 ? kHalfOpenCtl : hotCtl);
        const int ms = dragging == 6 ? dragMap : (dragging == 0 ? hotMap : -1);
        const bool held = dragging == 2 || dragging == 4;
        const int o = held ? heldPiece : (dragging == 0 ? hotPiece : -1);
        if (ms >= 0) {
            g.fillStyle(kBrass);
            g.boldFont(9.5);
            g.textAlign(TextAlign::Left);
            if (ms == 35) {
                g.fillText("MIDI Map", lx, cy);
                g.fillStyle(kBrassLit);
                g.monoFont(11.5);
                g.textAlign(TextAlign::Right);
                g.fillText("CLICK TO RESET TO GM", rx, cy);
            } else {
                const int a = mapOrder[ms];
                const int mk = mapKey(a);
                mapFullName(g, a, lx, cy);
                if (mapDuplicate(a)) {
                    g.fillStyle(kAmber);
                    g.boldFont(7.5);
                    g.textAlign(TextAlign::Center);
                    g.fillText("SHARED NOTE", 0.5 * (x0 + x1) + 46.0, cy);
                }
                g.fillStyle(mk < 0 ? 0x8a7a5c : (mk != artDefault[a] ? kEmerald : kBrassLit));
                g.monoFont(12.5);
                g.textAlign(TextAlign::Right);
                drawNoteLabel(g, mk, rx, cy);
            }
        } else if (k >= 0) {
            g.fillStyle(kBrass);
            g.boldFont(9.5);
            g.textAlign(TextAlign::Left);
            ctlText(g, k, true, lx, cy);
            g.fillStyle(ctlActive(k) ? kBrassLit : 0x8a7a5c);
            g.monoFont(12.5);
            g.textAlign(TextAlign::Right);
            ctlText(g, k, false, rx, cy);
            if (!ctlActive(k)) {
                g.fillStyle(0x8a7a5c);
                g.boldFont(7.5);
                g.textAlign(TextAlign::Center);
                g.fillText(k == 9 ? "WIRES OFF" : "NO ROOM", 0.5 * (x0 + x1) + 40.0, cy);
            }
        } else if (hotPill >= 0 && dragging == 0) {
            const Array<const char*, 5> rooms = {"Studio", "Booth", "Live Room", "Hall", "Dry"};
            g.fillStyle(kBrass);
            g.boldFont(9.5);
            g.textAlign(TextAlign::Left);
            g.fillText("Space", lx, cy);
            g.fillStyle(hotPill == space.index() ? kBrassLit : 0xb89a62);
            g.monoFont(12.5);
            g.textAlign(TextAlign::Right);
            g.fillText(rooms[hotPill], rx, cy);
        } else if (hotTab >= 0 && dragging == 0) {
            g.fillStyle(kBrass);
            g.boldFont(9.5);
            g.textAlign(TextAlign::Left);
            g.fillText("Group", lx, cy);
            g.fillStyle(hotTab == selGroup ? kBrassLit : 0xb89a62);
            g.monoFont(12.5);
            g.textAlign(TextAlign::Right);
            groupTitle(g, hotTab, rx, cy);
        } else if (o >= 0 || lastPiece >= 0) {
            // A piece: the one held or under the pointer and what a click
            // there plays, or the last stroke.
            const bool live = o >= 0;
            const int piece = live ? o : lastPiece;
            const int art = held ? heldArt : (live ? hotArt : lastArt);
            const double vel = held ? heldVel : (live ? hotVel : lastVel);
            g.textAlign(TextAlign::Left);
            g.boldFont(10.0);
            g.fillStyle(live ? kBrassLit : 0xc7ad76);
            double x = pieceTitle(g, piece, lx, cy);
            if (artNamed(art)) {
                g.fillStyle(kBrass);
                g.globalAlpha(0.7);
                x = written(g, "   ·   ", x, cy);
                g.globalAlpha(1.0);
                g.fillStyle(art > 30 ? kAmber : (live ? kCream : 0xb9a988));
                artTitle(g, art, x, cy);
            }
            g.textAlign(TextAlign::Right);
            if (art >= 0 && art < kArts) {
                const int mk = mapKey(art);
                const double noteX = art <= 30 ? rx - 62.0 : rx;
                g.fillStyle(mk < 0 ? 0x8a7a5c : (mk != artDefault[art] ? kEmerald : 0xc9ad74));
                g.monoFont(10.5);
                drawNoteLabel(g, mk, noteX, cy);
            }
            if (art <= 30) {
                g.fillStyle(held ? kBrassLit : (live ? 0xcdb98c : 0x9a8660));
                g.monoFont(12.0);
                g.fillText(format("%d", roundToInt(clamp(vel, 0.0, 1.0) * 127.0)), rx, cy);
                g.fillStyle(0x9a8660);
                g.boldFont(7.5);
                g.fillText("VEL", rx - 30.0, cy + 0.5);
            }
        } else {
            // At rest: the kit as it stands.
            const double third = (rx - lx) / 3.0;
            const Array<const char*, 3> labels = {"ROOM", "WIDTH", "OUTPUT"};
            for (int j = 0; j < 3; ++j) {
                const double sx = lx + third * j + (j == 0 ? 0.0 : 18.0);
                g.fillStyle(0x9a8660);
                g.boldFont(7.5);
                g.textAlign(TextAlign::Left);
                const double vx = written(g, labels[j], sx, cy + 0.5) + 9.0;
                g.fillStyle(0xdcc898);
                g.monoFont(11.0);
                if (j == 0) g.fillText(space.text(), vx, cy);
                if (j == 1) g.fillText(width.text(), vx, cy);
                if (j == 2) g.fillText(output.text(), vx, cy);
            }
        }
        g.textAlign(TextAlign::Left);
    }

    // The main output's two peaks, -60 to +6 dBFS: green rising through
    // amber to red, over a scale.
    int meterColour(double db) const {
        if (db < -20.0) return mixColour(0x2a9457, 0x74cf6c, (db + 60.0) / 40.0);
        if (db < -6.0) return mixColour(0x74cf6c, 0xf6b93b, (db + 20.0) / 14.0);
        return mixColour(0xf6b93b, 0xea4630, (db + 6.0) / 7.0);
    }
    void drawMeter(Canvas& g) {
        const double x0 = 944.0, x1 = 1176.0;
        const int segs = 44;
        const double sw = (x1 - x0) / segs;
        g.fillStyle(0x000000);
        g.globalAlpha(0.55);
        g.beginPath();
        g.roundRect(x0 - 4.0, 5.5, x1 - x0 + 8.0, 22.5, 3.0);
        g.fill();
        g.globalAlpha(1.0);
        g.strokeStyle(kBrass);
        g.globalAlpha(0.35);
        g.lineWidth(0.7);
        g.stroke();
        g.globalAlpha(1.0);
        g.textBaseline(TextBaseline::Middle);
        g.textAlign(TextAlign::Right);
        g.boldFont(9.0);
        for (int c = 0; c < 2; ++c) {
            const double y = 8.5 + c * 9.5;
            const double level = clamp((liveOut(c) + 60.0) / 66.0, 0.0, 1.0);
            g.fillStyle(kBrass);
            g.fillText(c == 0 ? "L" : "R", x0 - 11.0, y + 4.0);
            for (int i = 0; i < segs; ++i) {
                const bool lit = level * segs > i + 0.05;
                const int hue = meterColour(-60.0 + 66.0 * (i + 0.5) / segs);
                g.fillStyle(lit ? hue : mixColour(0x1a1714, hue, 0.1));
                g.fillRect(x0 + i * sw + 0.5, y, sw - 1.0, 7.0);
            }
        }
        // The scale.
        const Array<double, 6> marksAt = {-48.0, -36.0, -24.0, -12.0, -6.0, 0.0};
        g.textAlign(TextAlign::Center);
        g.monoFont(8.5);
        for (int j = 0; j < 6; ++j) {
            const double x = x0 + (x1 - x0) * (marksAt[j] + 60.0) / 66.0;
            g.fillStyle(kBrass);
            g.globalAlpha(0.7);
            g.fillRect(x - 0.4, 28.5, 0.8, 3.0);
            g.globalAlpha(0.85);
            g.fillStyle(marksAt[j] >= 0.0 ? 0xf08a6a : 0xc9ad74);
            g.fillText(format("%d", marksAt[j]), x, 37.6);
        }
        g.globalAlpha(1.0);
        g.textAlign(TextAlign::Left);
    }

    // --- The console below: the group's controls, and Kit, Space and Bus ------------------

    // A thin brass rule.
    void hairline(Canvas& g, double x0, double x1, double y, double alpha) {
        g.fillStyle(kBrass);
        g.globalAlpha(alpha);
        g.fillRect(min(x0, x1), y - 0.35, abs(x1 - x0), 0.7);
        g.globalAlpha(1.0);
    }

    // How loud a group's pieces are now, for its tab's lamp.
    double groupEnergy(int j) const {
        double most = 0.0;
        for (int o = 0; o < kObjects; ++o)
            if (pieceGroup[o] == j) most = max(most, liveEnergy(o));
        return clamp(most, 0.0, 1.0);
    }

    void drawConsole(Canvas& g) {
        const double y = kStageBottom, h = kEdH - kStageBottom;
        // Charcoal slate, finely brushed, in a dark wooden lip.
        g.linearGradient(0, y, 0, y + h, 0x1f1b18, 0x0d0b0a);
        g.fillRect(0, y, kEdW, h);
        g.fillStyle(0xffffff);
        g.globalAlpha(0.022);
        g.beginPath();
        for (int i = 0; i < 180; ++i) {
            const double len = 60.0 + 320.0 * grainAt(i + 1501);
            g.rect(grainAt(i + 1601) * (kEdW - len), y + 6.0 + grainAt(i + 1701) * (h - 10.0), len,
                   0.5);
        }
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, y, 0, y + 5.0, 0x4a2c18, 0x1c100a);
        g.fillRect(0, y, kEdW, 5.0);
        g.fillStyle(0x000000);
        g.globalAlpha(0.6);
        g.fillRect(0, y - 3.0, kEdW, 3.0);
        g.globalAlpha(1.0);
        hairline(g, 0.0, kEdW, y + 0.4, 0.55);
        hairline(g, 0.0, kEdW, y + 5.2, 0.25);
        // The divide between the group and the kit's own controls, and
        // between Kit, Space and Bus.
        g.fillStyle(0x000000);
        g.globalAlpha(0.5);
        g.fillRect(617.2, y + 14.0, 1.2, h - 26.0);
        g.globalAlpha(1.0);
        g.fillStyle(kBrass);
        g.globalAlpha(0.3);
        g.fillRect(618.4, y + 14.0, 0.7, h - 26.0);
        g.fillRect(780.6, y + 40.0, 0.7, h - 58.0);
        g.fillRect(1030.6, y + 40.0, 0.7, h - 58.0);
        g.globalAlpha(1.0);
        // The three sections' titles between their rules.
        const Array<const char*, 3> titles = {"KIT", "SPACE", "BUS"};
        const Array<double, 3> left = {630.0, 790.0, 1040.0};
        const Array<double, 3> right = {772.0, 1022.0, 1180.0};
        g.boldFont(8.5);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        for (int j = 0; j < 3; ++j) {
            const double cx = 0.5 * (left[j] + right[j]);
            const double ty = kTabTop + kTabH * 0.5;
            const double half = 0.5 * g.measureText(titles[j]) + 9.0;
            g.fillStyle(kBrass);
            g.fillText(titles[j], cx, ty);
            hairline(g, left[j], cx - half, ty, 0.4);
            hairline(g, cx + half, right[j], ty, 0.4);
        }
        drawTabs(g);
        drawPills(g);
        if (selGroup == 7) drawMap(g);
        for (int k = 0; k < kCtls; ++k) {
            if (!ctlShown(k) || k == kSpaceCtl) continue;
            if (ctlChoice(k))
                drawOutput(g, k);
            else
                drawKnob(g, k);
        }
    }

    // The 4x9 MIDI Map grid: 35 remappable articulations plus RESET GM in the
    // bottom-right slot. Drag vertically or wheel to change a note; double-click
    // resets one entry; click auditions.
    void drawMap(Canvas& g) {
        const double cw = mapCellW() - 3.0;
        const double ch = kMapRowH - 2.4;
        g.textBaseline(TextBaseline::Middle);
        for (int slot = 0; slot < 36; ++slot) {
            const double x = mapCellX(slot) + 1.0;
            const double y = mapCellY(slot) + 1.0;
            const bool hot =
                (slot == hotMap && dragging == 0) || (dragging == 6 && slot == dragMap);
            if (slot == 35) {
                g.linearGradient(0, y, 0, y + ch, hot ? 0x453520 : 0x2a231c,
                                 hot ? 0x261d10 : 0x16120e);
                g.beginPath();
                g.roundRect(x, y, cw, ch, 3.0);
                g.fill();
                g.strokeStyle(hot ? kBrassLit : 0x5c4b2e);
                g.lineWidth(hot ? 1.0 : 0.75);
                g.stroke();
                g.boldFont(7.5);
                g.textAlign(TextAlign::Center);
                g.fillStyle(hot ? kBrassLit : kBrass);
                g.fillText("RESET GM", x + cw * 0.5, y + ch * 0.5 + 0.5);
                continue;
            }
            const int a = mapOrder[slot];
            const int mk = mapKey(a);
            const bool changed = mk != artDefault[a];
            const bool dup = mapDuplicate(a);
            const bool off = mk < 0;
            g.linearGradient(0, y, 0, y + ch, hot ? 0x342d26 : (changed ? 0x182b22 : 0x211d1a),
                             hot ? 0x1c1814 : (changed ? 0x0f1c16 : 0x13110f));
            g.beginPath();
            g.roundRect(x, y, cw, ch, 3.0);
            g.fill();
            g.strokeStyle(hot ? kBrassLit : (dup ? kAmber : (changed ? 0x3b7a5a : 0x393126)));
            g.lineWidth(hot || dup ? 1.0 : 0.7);
            g.stroke();
            g.boldFont(7.5);
            g.textAlign(TextAlign::Left);
            g.fillStyle(off ? 0x766c5e : (hot ? 0xffffff : kCream));
            mapShortName(g, a, x + 5.5, y + ch * 0.5 + 0.5);
            g.monoFont(8.0);
            g.textAlign(TextAlign::Right);
            g.fillStyle(off ? 0x766c5e : (dup ? kAmber : (changed ? 0x8ef0bc : kBrassLit)));
            drawNoteLabel(g, mk, x + cw - 5.0, y + ch * 0.5 + 0.5);
        }
        g.textAlign(TextAlign::Left);
    }

    // The seven piece groups' tabs plus the MIDI Map tab.
    void drawTabs(Canvas& g) {
        const double w = (kInsRight - kInsLeft) / 8.0 - 3.5;
        g.fillStyle(0x000000);
        g.globalAlpha(0.5);
        g.beginPath();
        g.roundRect(kInsLeft - 3.0, kTabTop - 3.0, kInsRight - kInsLeft + 2.0, kTabH + 6.0, 6.0);
        g.fill();
        g.globalAlpha(1.0);
        for (int j = 0; j < 8; ++j) {
            const double x = tabX(j) + 1.0, y = kTabTop;
            const bool on = j == selGroup;
            const bool hot = j == hotTab && dragging == 0;
            if (on)
                g.linearGradient(0, y, 0, y + kTabH, 0xf6e0a6, 0xb58a42);
            else
                g.linearGradient(0, y, 0, y + kTabH, hot ? 0x3a322a : 0x2a2420, 0x16130f);
            g.beginPath();
            g.roundRect(x, y, w, kTabH, 4.0);
            g.fill();
            g.strokeStyle(on ? 0x6a4c18 : (hot ? kBrassLit : 0x4a3f2c));
            g.lineWidth(hot && !on ? 1.1 : 0.8);
            g.stroke();
            if (on) {
                g.fillStyle(0xffffff);
                g.globalAlpha(0.45);
                g.fillRect(x + 5.0, y + 1.2, w - 10.0, 1.0);
                g.globalAlpha(1.0);
            }
            g.boldFont(8.5);
            g.textAlign(TextAlign::Center);
            g.textBaseline(TextBaseline::Middle);
            g.fillStyle(on ? 0x221606 : (hot ? kBrassLit : 0xc9ad74));
            groupTitle(g, j, x + w * 0.5 + (j < 7 ? 3.5 : 0.0), y + kTabH * 0.5 + 0.5);
            // The piece-activity lamp (groups 0..6 only).
            if (j < 7) {
                const double e = groupEnergy(j);
                g.fillStyle(on ? 0x3a2a0c : 0x0a0908);
                g.beginPath();
                g.circle(x + 8.0, y + kTabH * 0.5, 2.4);
                g.fill();
                g.fillStyle(mixColour(on ? 0x6a4c18 : 0x3a3020, on ? 0xfff6d8 : kAmber, e));
                g.beginPath();
                g.circle(x + 8.0, y + kTabH * 0.5, 1.7);
                g.fill();
                if (e > 0.02 && !on) glow(g, x + 8.0, y + kTabH * 0.5, 9.0, kAmber, 0.25 * e, 5);
            }
        }
    }

    // The Space selector: five rooms.
    void drawPills(Canvas& g) {
        const int at = space.index();
        const Array<const char*, 5> names = {"STUDIO", "BOOTH", "LIVE", "HALL", "DRY"};
        g.fillStyle(0x000000);
        g.globalAlpha(0.5);
        g.beginPath();
        g.roundRect(kPillX - 4.0, kPillY - 4.0, 4.0 * kPillStep + kPillW + 8.0, kPillH + 8.0, 7.0);
        g.fill();
        g.globalAlpha(1.0);
        for (int j = 0; j < 5; ++j) {
            const double x = kPillX + j * kPillStep, y = kPillY;
            const bool on = j == at;
            const bool hot = j == hotPill && dragging == 0;
            if (on)
                g.linearGradient(0, y, 0, y + kPillH, 0xf6e0a6, 0xb58a42);
            else
                g.linearGradient(0, y, 0, y + kPillH, hot ? 0x3a322a : 0x2a2420, 0x16130f);
            g.beginPath();
            g.roundRect(x, y, kPillW, kPillH, 5.0);
            g.fill();
            g.strokeStyle(on ? 0x6a4c18 : (hot ? kBrassLit : 0x4a3f2c));
            g.lineWidth(hot && !on ? 1.1 : 0.8);
            g.stroke();
            g.boldFont(7.5);
            g.textAlign(TextAlign::Center);
            g.textBaseline(TextBaseline::Middle);
            g.fillStyle(on ? 0x221606 : (hot ? kBrassLit : 0xc9ad74));
            g.fillText(names[j], x + kPillW * 0.5, y + kPillH * 0.5 + 0.5);
        }
        g.boldFont(7.5);
        g.fillStyle(kBrass);
        g.globalAlpha(0.75);
        g.fillText("ROOM", kPillX + 2.0 * kPillStep + kPillW * 0.5, kPillY + kPillH + 15.0);
        g.globalAlpha(1.0);
    }

    // A group's output: its name between two arrows that step it.
    void drawOutput(Canvas& g, int k) {
        const double x = ctlX(k), y = ctlY(k);
        const bool compact = ctlRadius(k) < 20.0;
        const double w = compact ? 66.0 : 72.0, h = 22.0;
        const bool hot = (k == hotCtl && dragging == 0) || (dragging == 5 && k == dragCtl);
        const int at = ctlIndex(k);
        g.fillStyle(0x000000);
        g.globalAlpha(0.5);
        g.beginPath();
        g.roundRect(x - w * 0.5 - 3.0, y - h * 0.5 - 3.0, w + 6.0, h + 6.0, 7.0);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, y - h * 0.5, 0, y + h * 0.5, at > 0 ? 0x23483a : 0x2a2420,
                         at > 0 ? 0x0f2219 : 0x16130f);
        g.beginPath();
        g.roundRect(x - w * 0.5, y - h * 0.5, w, h, 5.0);
        g.fill();
        g.strokeStyle(hot ? kBrassLit : (at > 0 ? 0x3f8a66 : 0x4a3f2c));
        g.lineWidth(hot ? 1.1 : 0.8);
        g.stroke();
        // The arrows: dim at the list's ends.
        for (int side = 0; side < 2; ++side) {
            const double ax = side == 0 ? x - w * 0.5 + 8.0 : x + w * 0.5 - 8.0;
            const double way = side == 0 ? -1.0 : 1.0;
            const bool more = side == 0 ? at > 0 : at < 8;
            g.fillStyle(hot ? kBrassLit : kBrass);
            g.globalAlpha(more ? 0.9 : 0.22);
            g.beginPath();
            g.moveTo(ax + way * 2.6, y);
            g.lineTo(ax - way * 2.0, y - 3.6);
            g.lineTo(ax - way * 2.0, y + 3.6);
            g.closePath();
            g.fill();
        }
        g.globalAlpha(1.0);
        g.boldFont(9.0);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        g.fillStyle(at > 0 ? 0xbff2d6 : (hot ? kBrassLit : kCream));
        ctlText(g, k, false, x, y + 0.5);
        g.boldFont(7.5);
        g.fillStyle(hot ? kBrassLit : kBrass);
        ctlLabel(g, k, x, y + ctlRadius(k) + (compact ? 13.0 : 17.0));
    }

    // A knob: a dark track with the value's arc (emerald for a group's,
    // amber for the kit's own), a knurled metal skirt, a warm dark cap in a
    // brass ring and its pointer; the name below and the value under it.
    void drawKnob(Canvas& g, int k) {
        const double x = ctlX(k), y = ctlY(k), r = ctlRadius(k);
        const bool compact = r < 20.0;
        const bool hot = (k == hotCtl && dragging == 0) || (dragging == 1 && k == dragCtl) ||
                         (dragging == 3 && k == kHalfOpenCtl);
        const double fade = ctlActive(k) ? 1.0 : 0.3;
        const double start = 0.75 * pi, sweep = 1.5 * pi;
        const double v = clamp(ctlNorm(k), 0.0, 1.0);
        const double ra = r + (compact ? 5.0 : 6.0);
        const int arc = k >= 49 ? kAmber : kEmerald;
        const int arcLit = k >= 49 ? 0xffd590 : 0x9af0c0;
        g.lineCap(LineCap::Round);
        g.globalAlpha(fade);
        g.strokeStyle(0x070605);
        g.lineWidth(compact ? 3.4 : 4.0);
        g.beginPath();
        g.arc(x, y, ra, start, start + sweep);
        g.stroke();
        g.strokeStyle(0x2e2924);
        g.lineWidth(compact ? 2.2 : 2.8);
        g.beginPath();
        g.arc(x, y, ra, start, start + sweep);
        g.stroke();
        const double from = ctlBipolar(k) ? start + 0.5 * sweep : start;
        const double to = start + sweep * v;
        if (abs(to - from) > 0.01) {
            g.strokeStyle(hot ? arcLit : arc);
            g.beginPath();
            g.arc(x, y, ra, min(from, to), max(from, to));
            g.stroke();
        }
        if (ctlBipolar(k)) {
            g.fillStyle(kBrass);
            g.beginPath();
            g.circle(x, y - ra - 4.5, 1.1);
            g.fill();
        }
        // Its shadow on the slate.
        g.fillStyle(0x000000);
        g.globalAlpha(0.55 * fade);
        g.beginPath();
        g.circle(x + 1.0, y + 2.6, r + 1.0);
        g.fill();
        // The skirt: brushed metal, knurled.
        g.globalAlpha(fade);
        g.radialGradient(x - r * 0.35, y - r * 0.45, 1.0, r * 1.3, 0x9a968e, 0x2a2826);
        g.beginPath();
        g.circle(x, y, r);
        g.fill();
        const int teeth = compact ? 32 : 44;
        for (int pass = 0; pass < 2; ++pass) {
            g.strokeStyle(pass == 0 ? 0xffffff : 0x000000);
            g.globalAlpha((pass == 0 ? 0.2 : 0.45) * fade);
            g.lineWidth(0.7);
            g.beginPath();
            for (int j = 0; j < teeth; ++j) {
                const double a = twoPi * (j + (pass == 0 ? 0.0 : 0.5)) / teeth;
                g.moveTo(x + cos(a) * (r - 3.4), y + sin(a) * (r - 3.4));
                g.lineTo(x + cos(a) * (r - 0.6), y + sin(a) * (r - 0.6));
            }
            g.stroke();
        }
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.4 * fade);
        g.lineWidth(0.9);
        g.beginPath();
        g.arc(x, y, r - 0.5, 1.08 * pi, 1.82 * pi);
        g.stroke();
        // The brass ring and the warm dark cap.
        const double rc = r * 0.68;
        g.globalAlpha(fade);
        g.linearGradient(x - rc, y - rc, x + rc, y + rc, 0xf2dca4, 0x86662a);
        g.beginPath();
        g.circle(x, y, rc + 1.2);
        g.fill();
        g.radialGradient(x - rc * 0.3, y - rc * 0.4, 0.5, rc * 1.25, 0x5a4332, 0x1a100a);
        g.beginPath();
        g.circle(x, y, rc - 0.2);
        g.fill();
        // The pointer, across cap and skirt.
        const double a = start + sweep * v;
        const double ca = cos(a), sa = sin(a);
        g.strokeStyle(0x000000);
        g.globalAlpha(0.8 * fade);
        g.lineWidth(compact ? 2.8 : 3.4);
        g.beginPath();
        g.moveTo(x + ca * rc * 0.25, y + sa * rc * 0.25);
        g.lineTo(x + ca * (r - 1.6), y + sa * (r - 1.6));
        g.stroke();
        g.strokeStyle(hot ? 0xffffff : kCream);
        g.globalAlpha(fade);
        g.lineWidth(compact ? 1.5 : 1.9);
        g.beginPath();
        g.moveTo(x + ca * rc * 0.28, y + sa * rc * 0.28);
        g.lineTo(x + ca * (r - 2.2), y + sa * (r - 2.2));
        g.stroke();
        if (hot) {
            g.strokeStyle(kBrassLit);
            g.globalAlpha(0.8 * fade);
            g.lineWidth(1.0);
            g.beginPath();
            g.circle(x, y, r + 1.6);
            g.stroke();
            glow(g, x, y, r + 16.0, arc, 0.1 * fade, 8);
        }
        // The name and the value.
        g.globalAlpha(fade);
        g.boldFont(7.5);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        g.fillStyle(hot ? kBrassLit : kBrass);
        ctlLabel(g, k, x, y + r + (compact ? 13.0 : 17.0));
        g.monoFont(compact ? 8.5 : 9.5);
        g.fillStyle(hot ? 0xffffff : kCream);
        g.globalAlpha(fade * (hot ? 1.0 : 0.82));
        ctlText(g, k, false, x, y + r + (compact ? 24.5 : 30.0));
        g.globalAlpha(1.0);
        g.lineCap(LineCap::Butt);
    }

    void draw(Canvas& g) {
        g.save();
        g.clip(0, kStageTop, kEdW, kStageBottom - kStageTop);
        drawFloor(g);
        drawRug(g);
        drawLight(g);
        drawKit(g);
        drawVignette(g);
        g.restore();
        drawConsole(g);
        drawHeader(g);
    }

    // --- The pointer --------------------------------------------------------------------------

    // Which set of cymbals a hand stops: 0 the rides, 1 the crashes with the
    // splash and the accent bell, 2 the chinas.
    int handSet(int o) const {
        if (pieceGroup[o] == 4) return 0;
        return o == kChina1 || o == kChina2 ? 2 : 1;
    }

    void pointer(const Pointer& p) {
        const PointerAction act = p.action();
        const double fine = p.shift() ? 0.2 : 1.0;
        if (act == PointerAction::Leave) {
            hotCtl = -1;
            hotPill = -1;
            hotTab = -1;
            hotMap = -1;
            hotPiece = -1;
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
                dragPos = clamp(dragPos - p.dy() * fine / 200.0, 0.0, 1.0);
                ctlSet(dragCtl, 1, dragPos);
            } else if (dragging == 3) {
                // The hi-hat's pedal: up opens it further.
                dragPos = clamp(dragPos - p.dy() * fine / 90.0, 0.0, 1.0);
                ctlSet(kHalfOpenCtl, 1, dragPos);
            } else if (dragging == 5) {
                // An output: a step for every 14 units dragged.
                dragSteps -= p.dy() / 14.0;
                const int steps = toInt(dragSteps);
                if (steps != 0) {
                    dragSteps -= steps;
                    ctlSet(dragCtl, 3, clamp(ctlIndex(dragCtl) + steps, 0, 8));
                }
            } else if (dragging == 6 && dragMap >= 0 && dragMap < 35) {
                // A MIDI map cell: drag up/down to change the assigned note.
                dragSteps -= p.dy() / (p.shift() ? 12.0 : 4.0);
                const int steps = toInt(dragSteps);
                if (steps != 0) {
                    dragSteps -= steps;
                    dragMoved = true;
                    const int a = mapOrder[dragMap];
                    mapSet(a, 3, mapKey(a) + steps);
                }
            } else if (dragging == 2) {
                // A stick drawn across the kit plays what it comes to.
                const int o = pieceAt(p.x(), p.y(), p.shift(), false);
                if (o >= 0 && !hitPedal && (o != heldPiece || hitArt != heldArt)) {
                    if (heldKey >= 0) playNote(heldKey, 0.0, false);
                    strikePiece(o);
                }
            }
            return;
        }
        if (act == PointerAction::Release) {
            if (dragging == 6 && !dragMoved && dragMap >= 0 && dragMap < 35) {
                const int k = mapKey(mapOrder[dragMap]);
                if (k >= 0) {
                    playNote(k, 0.85, true);
                    playNote(k, 0.0, false);
                }
            }
            if (heldKey >= 0) playNote(heldKey, 0.0, false);
            dragging = 0;
            dragCtl = -1;
            dragMap = -1;
            dragMoved = false;
            heldKey = -1;
            heldPiece = -1;
            hover(p);
            return;
        }
        if (act == PointerAction::Wheel) {
            const int ms = mapAt(p.x(), p.y());
            const int k = ctlAt(p.x(), p.y());
            const int notches =
                p.wheel() > 0.0 ? max(1, roundToInt(p.wheel())) : min(-1, roundToInt(p.wheel()));
            if (ms >= 0 && ms < 35) {
                const int a = mapOrder[ms];
                const int step = p.shift() ? 12 : 1;
                mapSet(a, 3, mapKey(a) + notches * step);
            } else if (k >= 0 && ctlChoice(k))
                ctlSet(k, 3, clamp(ctlIndex(k) + notches, 0, 8));
            else if (k >= 0)
                ctlSet(k, 1, ctlNorm(k) + p.wheel() * 0.025 * fine);
            else if (pillAt(p.x(), p.y()) >= 0)
                space.edit(clamp(space.index() - notches, 0, 4));
            else if (pieceAt(p.x(), p.y(), false, false) == kHat && hitPedal)
                ctlSet(kHalfOpenCtl, 1, ctlNorm(kHalfOpenCtl) + p.wheel() * 0.025 * fine);
        }
    }

    // The stroke pieceAt() just found, on piece o.
    void strikePiece(int o) {
        heldPiece = o;
        heldArt = hitArt;
        heldVel = hitVel;
        heldKey = mapKey(hitArt);
        lastPiece = o;
        lastArt = hitArt;
        lastVel = hitVel;
        if (selGroup < 7) selGroup = pieceGroup[o];
        if (heldKey >= 0) playNote(heldKey, heldVel, true);
    }

    void hover(const Pointer& p) {
        const double x = p.x(), y = p.y();
        hotCtl = ctlAt(x, y);
        hotPill = pillAt(x, y);
        hotTab = tabAt(x, y);
        hotMap = mapAt(x, y);
        hotPiece = pieceAt(x, y, p.shift(), p.alt() || p.ctrl());
        hotArt = hitArt;
        hotVel = hitVel;
        hotInner = hitInner;
        hotOuter = hitOuter;
        hotPedal = hitPedal;
    }

    void pressed(const Pointer& p) {
        const double x = p.x();
        hover(p);
        if (hotMap >= 0) {
            if (hotMap == 35) {
                for (int a = 0; a < kArts; ++a) mapSet(a, 2, 0);
                return;
            }
            if (p.doubleClick()) {
                mapSet(mapOrder[hotMap], 2, 0);
                return;
            }
            dragging = 6;
            dragMap = hotMap;
            dragMoved = false;
            dragSteps = 0.0;
            return;
        }
        const int k = hotCtl;
        if (k >= 0 && ctlChoice(k)) {
            // An output: its left half steps back, its right half on.
            if (p.doubleClick())
                ctlSet(k, 2, 0.0);
            else
                ctlSet(k, 3, clamp(ctlIndex(k) + (x < ctlX(k) ? -1 : 1), 0, 8));
            dragging = 5;
            dragCtl = k;
            dragSteps = 0.0;
            return;
        }
        if (k >= 0) {
            if (p.doubleClick()) {
                ctlSet(k, 2, 0.0);
                return;
            }
            dragging = 1;
            dragCtl = k;
            dragPos = ctlNorm(k);
            return;
        }
        if (hotPill >= 0) {
            space.edit(hotPill);
            return;
        }
        if (hotTab >= 0) {
            selGroup = hotTab;
            return;
        }
        if (hotPiece >= 0) {
            const bool pedalled = hitPedal;
            strikePiece(hotPiece);
            dragging = pedalled ? 3 : (heldArt > 30 ? 4 : 2);
            dragPos = ctlNorm(kHalfOpenCtl);
        }
    }
};
