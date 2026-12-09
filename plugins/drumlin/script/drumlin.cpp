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
// whose length is the band's bloom. The noise passes a high-pass under its
// lowest band, where the modes are, and a lid over its top: a four-pole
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
// attack in the same bands. The sheet is passive by construction: every
// decay is a keep below one.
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

constexpr int kObjects = 18;  // the kit's pieces
constexpr int kModes = 64;    // a piece's true partials
constexpr int kBands = 28;    // its bands of noise
constexpr int kParts = 3;     // band groups: low, mid and high
constexpr int kLayers = 4;    // dynamic layers of an articulation
constexpr int kRecipes = 35;  // articulations
constexpr int kSteps = 9;     // the hi-hat's measured positions, closed to open
constexpr int kHits = 32;     // strokes delivering at once
constexpr int kMaxTick = 64;  // frames between control updates at 192 kHz
constexpr int kDrums = 7;     // the pieces with heads: they drive each other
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
    double tip = -120.0;              // dB of the stick's tip on the bronze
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
    Array<double, kModes> turn;   // radians its right channel runs ahead of its left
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
    // drawn from a seed (sheetModes 0: the piece has none).
    int sheetModes = 0;             // its partials
    double sheetSigmaDb = 3.8;      // dB: the spread of their levels
    double sheetQSpread = 0.26;     // how far its decay classes stand from their band's ring
    int sheetSeed = 101;            // what draws its partials
    Array<double, kBands> turbMs;   // each band's continuum decay
    Array<double, kBands> bandIld;  // dB left over right of each band of the sheet and its noise
    // The stick's tip: a few milliseconds of noise through one wide band
    // (tipHz 0: the piece has none).
    double tipHz = 0.0;
    double tipQ = 0.8;
    double tipMs = 1.5;  // its decay, to 1/e
};

// Everything fitted.
struct Kit {
    Array<Model, kObjects> model;
    Array<Recipe, kRecipes> recipe;
    Array<double, kSteps * kBands> hatFast;  // the hi-hat's band decays at each step, ms
    Array<double, kSteps * kBands> hatSlow;  // ... its sheet's partials'
    Array<double, kSteps * kBands> hatTurb;  // ... and its continuum's
    Array<double, kSteps> hatModeMs;         // the longest its modes ring at each step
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
    Array<double, kModes> cr;
    Array<double, kModes> ci;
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
    Buffer<double> exRe;          // the strokes into each mode, this tick (mode * exStride + i)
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
    Array<double, kBands * 2> bridge;  // a cymbal's sheet carried by its noise, squared, this tick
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
    bool follow = false;  // the pedal follows Half Open
    double choke = 0.0;
    double chokeTo = 0.0;
    double grabbed = 0.0;  // a hand's sound, waiting for the next tick
    double level = 0.0;    // its loudest lately, for the editor
    // The stick's tip, each channel: its level, the level's ramp, the
    // band's state and noise.
    bool tipOn = false;
    bool tipLive = false;
    double tipKeep = 0.0;
    double tipB0 = 0.0;
    double tipA1 = 0.0;
    double tipA2 = 0.0;
    Array<double, 2> tip;
    Array<double, 2> tipEnv;
    Array<double, 2> tipTo;
    Array<double, 2> tipSlope;
    Array<double, 4> tipState;
    Array<int, 2> tipNoise;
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
    // The bands: each channel's wait, each group's swell, the amounts.
    Array<int, 2> wait;
    Array<int, kParts * 2> swell;         // ticks: [group * 2 + (0 fast, 1 slow)]
    Array<double, kParts * 4> delivered;  // the share given so far, by channel
    Array<double, kBands * 2> af;
    Array<double, kBands * 2> as;
    Array<double, 2> tip;  // the stick's tip, each channel
    // A cymbal's sheet: what the stroke gives each band's partials and
    // continuum, the share that blooms and how slowly. Until the sheet's
    // first frames have risen, its noise carries the sheet: the bridge, from
    // `frame` samples after the stroke (when that frame sounds) to `frame`
    // plus a frame, each band's partials' and continuum's envelopes running
    // a tick at a time (the bloom's too), and each channel's gain.
    bool sheeted = false;
    int frame = 0;
    int seed = 0;  // its partials' phases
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
    Array<double, kBands> bl;  // each channel's gain, the noise's level and the stage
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
    double dt = 0.0;  // s from the stroke to the centre of the frame that takes it
    Array<double, kBands> modal;
    Array<double, kBands> turb;
    Array<double, kBands> beta;
    Array<double, kBands> bloomMs;
};

// A cymbal's sheet: its partials, its continuum, the strokes waiting.
struct Sheet {
    bool on = false;      // the piece has one
    bool live = false;    // it rings
    bool runs = false;    // it makes a frame this hop
    int count = 0;        // its partials
    int bus = 0;          // the bus its frames go to this hop
    int kicks = 0;        // strokes waiting
    int ready = 0;        // ... of which this hop's frame takes the first `ready`
    int rng = 0;          // the continuum's noise
    double tune = 0.0;    // the ratio its partials are placed for
    double offset = 1e9;  // s: the right channel's lag its partials are turned for
    double power = 0.0;   // what it holds (partials and continuum), summed over this hop's halves
    double top = 0.0;     // its RMS amplitude lately, for the editor and the hand
    double gainL = 0.0;   // this hop's place and level, each channel (halved for the partials)
    double gainR = 0.0;
    bool quietTurb = true;  // the continuum is silent this hop
    Array<Kick, kKicks> kick;
    // Each partial: its frequency at rest, band, decay class, each channel's
    // gain, the right channel's turn at rest and then with its time offset,
    // its first bin and six bins' kernel, its turn a hop (cycles), its phase
    // (cycles) and its state: the ringing part and the reservoir.
    Buffer<float> hz;
    Buffer<int> band;
    Buffer<int> cls;
    Buffer<float> gl;
    Buffer<float> gr;
    Buffer<float> spin;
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
    Array<double, kBands> ildL;  // each band's two channels
    Array<double, kBands> ildR;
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
        m.turn.fill(0.0);
        m.bandQ.fill(4.0);
        m.fastMs.fill(20.0);
        m.slowMs.fill(200.0);
        m.turbMs.fill(100.0);
        m.bandIld.fill(0.0);
        m.ms.fill(100.0);
        m.sheetModes = 0;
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
        }
    }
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

// A partial heard by two microphones apart reaches them at different points
// of its turn: `turn` is how far the right channel is ahead, in radians.
void setTurn(Model& m, int j, double turn) { m.turn[j] = turn; }

void setBand(Model& m, int b, int part, double hz, double q, double fastMs, double slowMs) {
    m.part[b] = part;
    m.bandHz[b] = hz;
    m.bandQ[b] = q;
    m.fastMs[b] = fastMs;
    m.slowMs[b] = slowMs;
}

// A cymbal's sheet: its partials, their levels' spread, its decay classes'
// spread and its seed.
void setSheet(Model& m, int modes, double sigmaDb, double qSpread, int seed) {
    m.sheetModes = modes;
    m.sheetSigmaDb = sigmaDb;
    m.sheetQSpread = qSpread;
    m.sheetSeed = seed;
}

// ... and a band's continuum decay and its two channels' difference.
void setSheetBand(Model& m, int b, double turbMs, double ild) {
    m.turbMs[b] = turbMs;
    m.bandIld[b] = ild;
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

void setTip(Model& m, double hz, double q, double ms) {
    m.tipHz = hz;
    m.tipQ = q;
    m.tipMs = ms;
}

void setTipLevel(Layer& l, double tip) { l.tip = tip; }
// --- fitted models begin ---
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
    setPiece(m, 24, 28, 0.0, -4.6334, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, 2.3639, -3.7137, -0.42575, 28.333);
    setPart(m, 1, -4.6748, 1.9811, 0.91193, 50.0);
    setPart(m, 2, 5.9883, -5.8519, 0.81489, 143.33);
    setTip(m, 14492.0, 0.75329, 3.8026);
    setMode(m, 0, 373.84, 1004.7, 0.0, 0.0, 1.0709, 0.0, 0.0);
    setMode(m, 1, 398.11, 3092.1, 0.0, 0.0, 1.0722, 0.0, 0.0);
    setMode(m, 2, 445.99, 886.9, 0.0, 0.0, 0.85267, 0.0, 0.0);
    setMode(m, 3, 625.03, 829.32, 0.0, 0.0, 0.53778, 0.0, 0.0);
    setMode(m, 4, 639.43, 766.59, 0.0, 0.0, 0.53778, 0.0, 0.0);
    setMode(m, 5, 1009.2, 1429.0, 0.0, 0.0, 0.53778, 0.0, 0.0);
    setMode(m, 6, 1025.1, 911.69, 0.0, 0.0, 0.53778, 0.0, 0.0);
    setMode(m, 7, 1060.6, 1208.1, 0.0, 0.0, 0.82769, 0.0, 0.0);
    setMode(m, 8, 1080.2, 1697.8, 0.0, 0.0, 0.57508, 0.0, 0.0);
    setMode(m, 9, 1336.9, 1348.7, 0.0, 0.0, 0.67076, 0.0, 0.0);
    setMode(m, 10, 1369.3, 828.03, 0.0, 0.0, 0.53778, 0.0, 0.0);
    setMode(m, 11, 1509.7, 906.94, 0.0, 0.0, 1.0015, 0.0, 0.0);
    setMode(m, 12, 1549.7, 1285.1, 0.0, 0.0, 2.1511, 0.0, 0.0);
    setMode(m, 13, 1668.4, 1235.9, 0.0, 0.0, 0.70072, 0.0, 0.0);
    setMode(m, 14, 1701.3, 1771.5, 0.0, 0.0, 1.0326, 0.0, 0.0);
    setMode(m, 15, 1783.5, 1029.1, 0.0, 0.0, 0.56179, 0.0, 0.0);
    setMode(m, 16, 1866.9, 1000.3, 0.0, 0.0, 0.53778, 0.0, 0.0);
    setMode(m, 17, 1910.2, 1400.0, 0.0, 0.0, 0.87009, 0.0, 0.0);
    setMode(m, 18, 1961.5, 1420.7, 0.0, 0.0, 0.62887, 0.0, 0.0);
    setMode(m, 19, 2140.7, 2131.7, 0.0, 0.0, 0.71021, 0.0, 0.0);
    setMode(m, 20, 2188.8, 1399.1, 0.0, 0.0, 0.53778, 0.0, 0.0);
    setMode(m, 21, 2266.3, 1673.9, 0.0, 0.0, 1.0975, 0.0, 0.0);
    setMode(m, 22, 2307.8, 912.27, 0.0, 0.0, 0.62125, 0.0, 0.0);
    setMode(m, 23, 2343.1, 890.66, 0.0, 0.0, 0.53778, 0.0, 0.0);
    setTurn(m, 0, -0.18711);
    setTurn(m, 1, 0.057822);
    setTurn(m, 2, -0.13053);
    setTurn(m, 3, -0.35128);
    setTurn(m, 4, -0.57182);
    setTurn(m, 5, 0.66363);
    setTurn(m, 6, -0.42216);
    setTurn(m, 7, 0.52142);
    setTurn(m, 8, -0.35664);
    setTurn(m, 9, -1.7923);
    setTurn(m, 10, -0.75091);
    setTurn(m, 11, 0.77526);
    setTurn(m, 12, 0.55644);
    setTurn(m, 13, -1.0296);
    setTurn(m, 14, -0.35996);
    setTurn(m, 15, 0.29224);
    setTurn(m, 16, 0.29024);
    setTurn(m, 17, 0.084517);
    setTurn(m, 18, -0.79127);
    setTurn(m, 19, -0.32432);
    setTurn(m, 20, -0.49191);
    setTurn(m, 21, -0.045853);
    setTurn(m, 22, -0.41118);
    setTurn(m, 23, -0.44759);
    setBand(m, 0, 0, 152.97, 5.5, 14.953, 2200.0);
    setBand(m, 1, 0, 182.63, 5.5, 16.8, 652.62);
    setBand(m, 2, 0, 218.04, 5.5, 17.006, 616.4);
    setBand(m, 3, 0, 260.31, 5.5, 15.717, 422.71);
    setBand(m, 4, 0, 310.78, 5.5, 15.78, 573.36);
    setBand(m, 5, 0, 371.03, 5.5, 15.911, 1269.6);
    setBand(m, 6, 0, 442.97, 5.5, 13.746, 2200.0);
    setBand(m, 7, 0, 528.85, 5.5, 12.571, 804.58);
    setBand(m, 8, 0, 631.39, 5.5, 12.836, 1309.4);
    setBand(m, 9, 1, 753.8, 5.5, 12.411, 1104.4);
    setBand(m, 10, 1, 899.95, 5.5, 12.058, 1947.3);
    setBand(m, 11, 1, 1074.4, 5.5, 12.175, 1576.0);
    setBand(m, 12, 1, 1282.7, 5.5, 12.253, 2200.0);
    setBand(m, 13, 1, 1531.4, 5.5, 12.308, 2023.1);
    setBand(m, 14, 1, 1828.4, 5.5, 12.384, 2200.0);
    setBand(m, 15, 1, 2182.8, 5.5, 12.81, 2112.4);
    setBand(m, 16, 1, 2606.0, 5.5, 13.461, 2200.0);
    setBand(m, 17, 1, 3111.3, 5.5, 13.203, 1315.6);
    setBand(m, 18, 1, 3714.5, 5.5, 12.348, 1134.8);
    setBand(m, 19, 1, 4434.7, 5.5, 12.465, 1603.0);
    setBand(m, 20, 2, 5294.5, 5.5, 14.778, 2200.0);
    setBand(m, 21, 2, 6321.0, 5.5, 16.237, 1214.0);
    setBand(m, 22, 2, 7546.5, 5.5, 13.696, 746.94);
    setBand(m, 23, 2, 9009.6, 5.5, 12.0, 830.26);
    setBand(m, 24, 2, 10756.0, 5.5, 12.661, 719.54);
    setBand(m, 25, 2, 12842.0, 5.5, 13.884, 604.08);
    setBand(m, 26, 2, 15332.0, 5.5, 18.32, 834.63);
    setBand(m, 27, 2, 18304.0, 5.5, 29.982, 551.9);
    setSheet(m, 1400, 3.8, 0.26, 108);
    setSheetBand(m, 0, 2200.0, 2.9996);
    setSheetBand(m, 1, 341.02, 2.5561);
    setSheetBand(m, 2, 420.78, 1.7136);
    setSheetBand(m, 3, 266.92, -0.2987);
    setSheetBand(m, 4, 307.66, -0.8488);
    setSheetBand(m, 5, 478.35, 2.5841);
    setSheetBand(m, 6, 1641.8, 1.9205);
    setSheetBand(m, 7, 439.25, 2.355);
    setSheetBand(m, 8, 677.27, 3.5);
    setSheetBand(m, 9, 493.13, 1.784);
    setSheetBand(m, 10, 949.82, 3.5);
    setSheetBand(m, 11, 939.24, 2.1516);
    setSheetBand(m, 12, 2200.0, 3.5);
    setSheetBand(m, 13, 800.93, 1.5713);
    setSheetBand(m, 14, 2200.0, 3.5);
    setSheetBand(m, 15, 1566.8, 1.1189);
    setSheetBand(m, 16, 796.41, 3.5);
    setSheetBand(m, 17, 570.25, 2.4587);
    setSheetBand(m, 18, 500.21, 3.5);
    setSheetBand(m, 19, 550.68, 3.5);
    setSheetBand(m, 20, 588.67, 2.759);
    setSheetBand(m, 21, 482.6, 3.0718);
    setSheetBand(m, 22, 389.07, 2.1305);
    setSheetBand(m, 23, 414.9, 3.2848);
    setSheetBand(m, 24, 393.77, 3.4191);
    setSheetBand(m, 25, 320.17, 3.1164);
    setSheetBand(m, 26, 258.94, 2.9462);
    setSheetBand(m, 27, 174.62, 2.8143);
    k.hatFast = {
        12.0,   11.887, 11.775, 11.887, 12.0,   12.0,   12.0,   12.0,   12.0,   12.0,   12.0,
        12.0,   12.0,   12.0,   12.0,   12.0,   12.0,   12.0,   12.0,   12.0,   12.0,   12.0,
        12.0,   12.0,   12.0,   12.0,   12.0,   12.0,   12.0,   11.887, 11.775, 11.887, 12.0,
        12.0,   12.0,   12.0,   12.0,   12.0,   12.058, 12.175, 12.175, 12.058, 12.0,   12.0,
        12.348, 12.706, 12.348, 12.465, 13.2,   12.955, 12.233, 12.0,   12.0,   12.0,   12.0,
        12.0,   12.0,   11.887, 11.927, 12.196, 12.155, 12.0,   12.0,   12.0,   12.0,   12.0,
        12.058, 12.175, 12.175, 12.058, 12.0,   12.469, 13.332, 13.203, 12.348, 12.465, 13.2,
        12.955, 12.233, 12.0,   12.661, 13.359, 12.661, 12.0,   12.471, 14.171, 15.101, 13.461,
        12.155, 12.0,   12.0,   12.411, 12.836, 12.411, 12.058, 12.175, 12.253, 12.214, 12.077,
        12.469, 13.332, 13.203, 12.348, 12.465, 13.457, 13.464, 12.471, 12.0,   12.661, 13.619,
        14.462, 16.242, 12.471, 14.171, 15.101, 13.461, 12.155, 12.0,   12.0,   12.411, 12.836,
        12.411, 12.058, 12.175, 12.253, 12.308, 12.265, 12.565, 13.332, 13.203, 12.348, 12.465,
        14.778, 16.237, 13.696, 12.0,   12.661, 13.619, 14.462, 16.242, 14.953, 16.8,   17.006,
        15.125, 13.09,  12.127, 12.0,   12.411, 12.836, 12.411, 12.058, 12.175, 12.253, 12.308,
        12.384, 12.81,  13.461, 13.203, 12.348, 12.465, 14.778, 16.237, 13.696, 12.0,   12.661,
        13.884, 15.031, 16.558, 14.953, 16.8,   17.006, 15.717, 15.78,  15.911, 13.746, 12.571,
        12.836, 12.411, 12.058, 12.175, 12.253, 12.308, 12.384, 12.81,  13.461, 13.203, 12.348,
        12.465, 14.778, 16.237, 13.696, 12.0,   12.661, 13.884, 18.32,  29.982, 14.953, 16.8,
        17.006, 15.717, 15.78,  15.911, 13.746, 12.571, 12.836, 12.411, 12.058, 12.175, 12.253,
        12.308, 12.384, 12.81,  13.461, 13.203, 12.348, 12.465, 14.778, 16.237, 13.696, 12.0,
        12.661, 13.884, 18.32,  29.982, 14.953, 16.8,   17.006, 15.717, 15.78,  15.911, 13.746,
        12.571, 12.836, 12.411, 12.058, 12.175, 12.253, 12.308, 12.384, 12.81,  13.461, 13.203,
        12.348, 12.465, 14.778, 16.237, 13.696, 12.0,   12.661, 13.884, 18.32,  29.982};
    k.hatSlow = {
        79.813, 65.41,  67.42,  60.744, 50.555, 49.289, 71.249, 95.0,   95.0,   95.0,   47.139,
        63.583, 77.78,  74.65,  51.24,  94.31,  68.206, 59.71,  62.054, 92.754, 91.638, 77.632,
        75.62,  95.0,   65.861, 58.082, 52.103, 48.956, 155.28, 78.042, 166.7,  155.74, 87.21,
        260.0,  183.42, 260.0,  225.76, 254.17, 106.97, 87.966, 78.155, 134.43, 86.109, 94.31,
        69.883, 72.383, 81.143, 92.754, 91.638, 77.632, 82.534, 108.6,  83.043, 74.48,  77.534,
        107.79, 155.28, 118.29, 376.11, 155.74, 144.43, 401.34, 183.42, 337.68, 225.76, 254.17,
        120.28, 241.27, 78.391, 134.43, 86.322, 110.49, 134.96, 129.07, 133.4,  126.84, 130.6,
        108.41, 206.58, 108.6,  89.516, 94.83,  130.13, 148.84, 182.28, 414.4,  578.02, 155.74,
        251.16, 401.34, 183.42, 337.68, 225.76, 318.81, 130.38, 301.2,  96.729, 134.43, 113.36,
        110.49, 144.37, 138.73, 137.02, 141.77, 130.6,  145.05, 206.58, 139.2,  120.17, 120.61,
        130.13, 148.84, 373.39, 414.4,  578.02, 395.02, 321.58, 401.34, 183.42, 337.68, 287.61,
        600.24, 364.35, 301.2,  235.05, 221.41, 206.77, 272.81, 222.58, 228.38, 208.44, 220.53,
        243.45, 244.26, 227.07, 240.92, 266.89, 277.2,  346.99, 353.25, 439.39, 537.41, 578.02,
        395.02, 573.36, 453.71, 228.16, 337.68, 544.26, 600.24, 656.04, 639.63, 430.62, 561.38,
        504.56, 735.7,  414.09, 508.08, 484.07, 484.79, 470.72, 532.0,  411.61, 555.77, 488.9,
        503.46, 432.72, 534.51, 439.39, 537.41, 616.4,  395.02, 573.36, 1269.6, 302.12, 686.05,
        1300.0, 1104.4, 1300.0, 1300.0, 1300.0, 1300.0, 1300.0, 1300.0, 1201.9, 799.8,  717.92,
        771.56, 873.15, 910.39, 746.94, 803.79, 648.65, 604.08, 767.98, 549.18, 639.35, 652.62,
        616.4,  422.71, 573.36, 1269.6, 505.96, 761.77, 1309.4, 1104.4, 1650.0, 1576.0, 1650.0,
        1650.0, 1650.0, 1650.0, 1336.6, 1235.5, 989.74, 1118.9, 1650.0, 1214.0, 746.94, 830.26,
        719.54, 604.08, 834.63, 551.9,  2200.0, 652.62, 616.4,  422.71, 573.36, 1269.6, 2200.0,
        804.58, 1309.4, 1104.4, 1947.3, 1576.0, 2200.0, 2023.1, 2200.0, 2112.4, 2200.0, 1315.6,
        1134.8, 1603.0, 2200.0, 1214.0, 746.94, 830.26, 719.54, 604.08, 834.63, 551.9};
    k.hatTurb = {
        41.761, 34.822, 35.023, 30.38,  25.439, 24.87,  37.347, 95.0,   95.0,   95.0,   21.686,
        27.71,  32.846, 32.256, 22.182, 44.224, 23.752, 23.481, 26.236, 36.101, 36.06,  30.838,
        32.317, 46.815, 34.765, 31.945, 28.656, 26.926, 70.017, 37.654, 73.943, 65.34,  36.45,
        117.28, 82.717, 169.66, 105.92, 123.91, 52.391, 40.21,  32.846, 51.758, 29.722, 44.224,
        23.752, 23.481, 26.236, 36.101, 36.06,  30.838, 32.317, 46.815, 36.779, 39.185, 42.644,
        59.287, 70.017, 52.027, 166.83, 65.34,  59.351, 177.27, 82.717, 169.66, 105.92, 123.91,
        56.353, 107.63, 32.846, 51.758, 29.722, 44.224, 42.345, 39.991, 41.761, 36.815, 41.306,
        32.883, 85.198, 46.815, 39.584, 49.891, 74.998, 86.243, 78.717, 194.07, 261.99, 65.34,
        110.41, 177.27, 82.717, 169.66, 105.92, 143.42, 58.805, 128.15, 35.563, 51.758, 41.308,
        44.224, 45.389, 52.874, 58.508, 59.17,  59.865, 64.44,  85.198, 58.389, 61.672, 68.2,
        74.998, 86.243, 193.44, 194.07, 317.76, 246.47, 156.22, 177.27, 82.717, 169.66, 125.37,
        289.84, 128.56, 128.15, 97.019, 96.846, 90.747, 110.08, 117.46, 124.6,  115.74, 117.54,
        122.15, 121.15, 118.17, 126.21, 139.12, 148.29, 159.7,  146.28, 259.82, 288.54, 317.76,
        246.47, 307.66, 197.08, 124.69, 169.66, 212.2,  289.84, 271.84, 222.75, 175.37, 196.49,
        191.67, 234.53, 210.39, 250.65, 245.12, 239.3,  243.21, 262.3,  221.37, 256.57, 249.45,
        244.3,  189.34, 171.99, 259.82, 288.54, 319.56, 246.47, 307.66, 478.35, 212.84, 381.28,
        677.27, 490.09, 949.82, 939.24, 755.84, 800.93, 1023.6, 1090.9, 469.66, 409.34, 385.15,
        394.18, 430.91, 440.3,  389.07, 409.56, 371.83, 320.17, 251.48, 173.49, 317.39, 341.02,
        420.78, 266.92, 307.66, 478.35, 293.54, 407.63, 677.27, 493.13, 949.82, 939.24, 1156.1,
        800.93, 1650.0, 1566.8, 580.64, 527.77, 469.86, 479.42, 561.91, 482.6,  389.07, 414.9,
        393.77, 320.17, 258.94, 173.76, 2200.0, 341.02, 420.78, 266.92, 307.66, 478.35, 1641.8,
        439.25, 677.27, 493.13, 949.82, 939.24, 2200.0, 800.93, 2200.0, 1566.8, 796.41, 570.25,
        500.21, 550.68, 588.67, 482.6,  389.07, 414.9,  393.77, 320.17, 258.94, 174.62};
    k.hatModeMs = {52.777, 80.053, 93.416, 107.67, 191.91, 310.67, 707.14, 792.54, 20000.0};
}

void fittedStroke11(Kit& k) {
    Recipe& r = k.recipe[11];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 33.0, -6.3803, -15.0, 0.17571, 0.0, 40.0, 58.267, 13.777);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-63.138, -77.696, -75.393, -73.661, -73.325, -77.976, -78.804, -81.062,
                  -87.661, -75.459, -75.515, -75.531, -85.14,  -76.607, -85.223, -74.71,
                  -79.862, -82.874, -76.864, -69.468, -71.198, -74.521, -57.297, -64.953};
        l.fast = {-37.25,  -32.762, -26.666, -27.088, -92.536, -36.495, -47.607,
                  -120.0,  -35.114, -93.335, -22.235, -120.0,  -29.866, -41.179,
                  -83.288, -26.681, -23.506, -44.834, -58.739, -27.837, -120.0,
                  -20.989, -17.298, -31.775, -18.791, -11.602, -7.3913, -16.301};
        l.slow = {-76.009, -39.509, -46.691, -50.191, -78.946, -32.089, -49.044,
                  -50.575, -51.855, -65.114, -51.299, -61.423, -51.018, -50.295,
                  -45.528, -50.871, -43.574, -41.518, -36.431, -42.026, -36.283,
                  -32.616, -35.448, -36.432, -32.912, -31.142, -30.279, -35.6};
        l.turb = {-75.441, -38.942, -46.211, -49.73,  -78.479, -30.915, -46.327,
                  -47.442, -47.186, -61.047, -43.97,  -54.094, -43.689, -43.086,
                  -38.199, -44.223, -36.245, -35.528, -32.18,  -34.697, -33.885,
                  -26.978, -27.75,  -28.337, -25.462, -22.909, -22.045, -27.366};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -1.6852, -15.0, 0.17571, 0.0, 40.0, 72.267, 69.312);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-70.832, -76.545, -76.068, -73.654, -70.539, -87.385, -79.73,  -86.879,
                  -88.582, -77.255, -81.862, -78.059, -86.551, -83.05,  -79.65,  -78.573,
                  -80.527, -88.624, -85.743, -85.205, -82.97,  -84.844, -80.488, -85.9};
        l.fast = {-108.42, -41.366, -33.051, -31.828, -46.82,  -34.821, -40.468,
                  -120.0,  -120.0,  -120.0,  -65.205, -50.689, -40.335, -120.0,
                  -30.302, -120.0,  -98.446, -105.03, -29.831, -120.0,  -120.0,
                  -120.0,  -32.565, -120.0,  -120.0,  -120.0,  -22.912, -120.0};
        l.slow = {-49.069, -40.816, -46.103, -39.124, -45.104, -38.289, -43.716,
                  -52.267, -49.355, -57.602, -40.181, -51.99,  -44.884, -45.053,
                  -39.533, -47.705, -39.472, -36.438, -31.32,  -37.022, -32.558,
                  -29.886, -30.655, -32.677, -29.107, -25.476, -22.578, -27.524};
        l.turb = {-46.562, -39.136, -44.447, -36.608, -42.43,  -35.354, -41.574,
                  -49.639, -46.19,  -55.541, -32.852, -44.661, -37.555, -38.25,
                  -32.204, -40.376, -32.143, -29.109, -27.301, -30.965, -31.194,
                  -24.222, -22.422, -24.443, -20.873, -17.243, -14.344, -19.291};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedStroke12(Kit& k) {
    Recipe& r = k.recipe[12];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -4.9411, -13.0, 0.17571, 0.0, 40.0, 63.52, 76.996);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-69.497, -64.403, -64.157, -69.14,  -68.68,  -73.592, -70.651, -70.437,
                  -76.151, -49.447, -59.361, -66.472, -73.767, -56.497, -62.139, -60.879,
                  -73.546, -68.679, -66.977, -60.407, -64.861, -73.434, -61.931, -61.989};
        l.fast = {-29.517, -18.08,  -20.727, -22.747, -48.157, -120.0,  -120.0,
                  -115.48, -104.07, -86.305, -20.508, -111.05, -120.0,  -120.0,
                  -120.0,  -29.274, -25.971, -93.223, -93.898, -120.0,  -120.0,
                  -98.473, -120.0,  -120.0,  -120.0,  -120.0,  -11.265, -15.936};
        l.slow = {-81.558, -47.897, -41.879, -67.071, -46.933, -50.186, -43.248,
                  -53.367, -47.205, -57.748, -41.401, -49.007, -32.875, -43.187,
                  -38.111, -38.27,  -32.658, -31.992, -26.414, -28.263, -28.99,
                  -26.898, -23.638, -25.683, -23.022, -21.177, -21.696, -31.16};
        l.turb = {-76.101, -42.292, -36.391, -60.425, -40.187, -44.35,  -37.234,
                  -46.823, -42.48,  -52.936, -37.1,   -43.514, -27.866, -38.703,
                  -30.894, -34.046, -26.901, -25.076, -20.961, -20.934, -24.268,
                  -20.657, -15.866, -18.776, -15.261, -13.495, -14.15,  -24.821};
        l.bloomMs = {4.0,    4.0,    4.0, 4.0,    4.0,    27.815, 20.133, 4.0,    4.0,    4.0,
                     4.0,    4.0,    4.0, 4.0,    14.573, 4.0,    20.133, 27.815, 14.573, 4.0,
                     27.815, 27.815, 4.0, 20.133, 4.0,    4.0,    4.0,    4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.9, 0.3, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.9, 0.0, 0.9, 0.7, 0.9, 0.0, 0.9, 0.9, 0.0, 0.5, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -3.4324, -13.0, 0.17571, 0.0, 40.0, 69.946, 51.552);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-62.514, -60.471, -55.601, -60.867, -60.962, -71.477, -58.255, -62.908,
                  -72.657, -51.206, -61.789, -59.487, -62.754, -53.494, -59.055, -59.137,
                  -59.744, -62.848, -53.158, -62.906, -68.2,   -62.605, -54.448, -51.913};
        l.fast = {-106.49, -37.219, -109.06, -105.62, -57.512, -120.0,  -102.18,
                  -120.0,  -120.0,  -120.0,  -27.86,  -40.587, -33.597, -120.0,
                  -23.376, -32.22,  -30.881, -28.272, -63.842, -29.389, -25.178,
                  -21.346, -34.902, -120.0,  -20.96,  -15.409, -18.174, -120.0};
        l.slow = {-45.012, -35.261, -44.434, -42.717, -39.479, -45.695, -38.634,
                  -49.29,  -43.749, -55.496, -39.233, -43.969, -36.615, -39.925,
                  -31.813, -36.169, -29.573, -28.349, -24.218, -26.849, -23.563,
                  -23.706, -22.967, -23.21,  -21.273, -18.89,  -17.4,   -25.433};
        l.turb = {-39.694, -31.807, -40.384, -36.03,  -33.242, -40.039, -32.054,
                  -43.628, -38.666, -49.185, -34.215, -37.309, -29.286, -32.596,
                  -24.484, -30.017, -22.244, -21.019, -18.989, -19.837, -19.103,
                  -16.987, -15.1,   -15.51,  -14.394, -12.292, -10.367, -17.886};
        l.bloomMs = {27.815, 38.428, 38.428, 38.428, 27.815, 27.815, 5.5262, 38.428, 4.0,    38.428,
                     7.6348, 4.0,    20.133, 4.0,    4.0,    4.0,    38.428, 38.428, 38.428, 27.815,
                     38.428, 38.428, 38.428, 38.428, 27.815, 27.815, 27.815, 4.0};
        l.beta = {0.5, 0.7, 0.5, 0.3, 0.7, 0.9, 0.9, 0.5, 0.0, 0.3, 0.7, 0.0, 0.9, 0.0,
                  0.0, 0.0, 0.9, 0.7, 0.7, 0.9, 0.9, 0.9, 0.7, 0.7, 0.9, 0.9, 0.5, 0.0};
    }
}

void fittedStroke13(Kit& k) {
    Recipe& r = k.recipe[13];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -8.6662, -13.0, 0.17571, 0.0, 40.0, 51.593, 102.86);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-67.58,  -59.32,  -52.572, -57.684, -59.064, -78.234, -65.21,  -63.459,
                  -61.761, -41.628, -51.713, -57.347, -63.75,  -49.482, -53.958, -55.553,
                  -55.683, -51.568, -54.816, -59.037, -54.446, -62.009, -50.628, -51.184};
        l.fast = {-20.851, -14.757, -16.816, -17.74,  -57.604, -120.0,  -120.0,
                  -107.76, -29.004, -85.991, -17.361, -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -28.279, -120.0,  -23.448, -61.179, -98.757,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -4.8352, -17.697};
        l.slow = {-65.15,  -48.902, -51.978, -52.973, -44.617, -51.729, -38.38,
                  -46.365, -43.109, -53.727, -38.155, -48.292, -25.754, -37.997,
                  -31.938, -36.011, -32.337, -28.745, -25.888, -25.608, -25.566,
                  -21.472, -26.365, -22.067, -20.511, -18.948, -23.536, -29.882};
        l.turb = {-57.913, -41.69,  -45.355, -45.644, -37.288, -44.4,   -32.138,
                  -41.498, -40.021, -51.808, -36.388, -44.553, -23.404, -33.554,
                  -25.852, -30.436, -27.551, -25.436, -21.309, -21.413, -21.544,
                  -15.239, -19.83,  -15.463, -12.931, -11.266, -15.989, -23.347};
        l.bloomMs = {4.0,    4.0, 4.0, 4.0,    4.0,    4.0, 38.428, 4.0,    4.0,    4.0,
                     4.0,    4.0, 4.0, 4.0,    27.815, 4.0, 27.815, 10.548, 14.573, 20.133,
                     27.815, 4.0, 4.0, 38.428, 38.428, 4.0, 4.0,    4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.7, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.9, 0.0, 0.7, 0.5, 0.9, 0.9, 0.9, 0.0, 0.0, 0.5, 0.5, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -6.9342, -13.0, 0.11081, 0.0, 40.0, 71.337, 50.401);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-46.518, -46.154, -42.773, -48.418, -49.123, -60.278, -49.894, -51.011,
                  -59.705, -38.146, -44.954, -47.24,  -52.928, -44.866, -56.36,  -48.391,
                  -45.695, -43.12,  -40.731, -42.359, -46.811, -57.472, -46.13,  -46.379};
        l.fast = {-39.05,  -38.107, -96.553, -25.145, -54.654, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -25.021, -120.0,  -30.839, -34.964,
                  -25.149, -120.0,  -120.0,  -20.108, -81.183, -120.0,  -26.492,
                  -120.0,  -120.0,  -120.0,  -14.478, -10.665, -120.0,  -50.987};
        l.slow = {-38.301, -35.5,   -49.946, -39.057, -36.871, -43.693, -31.987,
                  -40.56,  -34.463, -47.133, -31.589, -44.005, -29.916, -34.03,
                  -26.082, -30.805, -27.362, -25.687, -19.46,  -19.287, -18.756,
                  -18.996, -21.851, -18.196, -16.066, -15.428, -17.363, -24.051};
        l.turb = {-33.019, -30.218, -44.203, -32.583, -31.645, -37.821, -25.777,
                  -37.053, -31.809, -43.856, -30.076, -40.503, -22.946, -27.133,
                  -19.714, -26.193, -21.004, -19.806, -14.896, -11.958, -14.681,
                  -10.949, -13.989, -11.067, -9.7222, -8.534,  -9.8159, -16.645};
        l.bloomMs = {14.573, 53.091, 53.091, 53.091, 53.091, 38.428, 38.428, 38.428, 10.548, 4.0,
                     53.091, 38.428, 38.428, 38.428, 38.428, 4.0,    38.428, 20.133, 27.815, 38.428,
                     38.428, 53.091, 4.0,    53.091, 38.428, 38.428, 4.0,    4.0};
        l.beta = {0.5, 0.9, 0.9, 0.7, 0.9, 0.9, 0.9, 0.7, 0.7, 0.0, 0.5, 0.7, 0.9, 0.7,
                  0.9, 0.0, 0.7, 0.9, 0.9, 0.5, 0.9, 0.7, 0.0, 0.7, 0.9, 0.7, 0.0, 0.0};
    }
}

void fittedStroke14(Kit& k) {
    Recipe& r = k.recipe[14];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -8.1007, -13.0, 0.17571, 0.0, 40.0, 39.131, 25.427);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-48.269, -58.992, -45.968, -48.747, -50.396, -55.824, -53.346, -59.892,
                  -63.124, -38.815, -40.159, -50.045, -59.809, -45.656, -43.634, -55.241,
                  -51.39,  -48.281, -55.219, -54.446, -49.828, -53.681, -47.859, -45.451};
        l.fast = {-21.358, -15.695, -17.898, -19.26,  -26.254, -120.0,  -120.0,
                  -120.0,  -31.498, -91.612, -19.125, -120.0,  -42.403, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -14.889, -6.2227, -12.104};
        l.slow = {-60.897, -59.76,  -55.888, -47.257, -50.902, -45.878, -36.088,
                  -46.67,  -36.51,  -56.063, -34.623, -46.954, -28.853, -36.683,
                  -32.325, -33.272, -30.629, -27.389, -24.378, -24.676, -22.596,
                  -25.498, -25.548, -20.816, -21.494, -20.234, -21.608, -27.985};
        l.turb = {-55.959, -54.336, -49.857, -41.155, -44.523, -39.626, -29.787,
                  -39.873, -32.001, -53.194, -33.126, -44.113, -25.176, -30.99,
                  -27.484, -27.767, -24.291, -24.49,  -19.832, -19.316, -19.409,
                  -18.977, -18.205, -13.826, -14.15,  -12.5,   -13.915, -21.368};
        l.bloomMs = {4.0,    4.0,    4.0, 4.0,    4.0,    4.0, 38.428, 4.0,    4.0,    4.0,
                     4.0,    4.0,    4.0, 38.428, 38.428, 4.0, 53.091, 27.815, 73.348, 53.091,
                     53.091, 73.348, 4.0, 4.0,    38.428, 4.0, 4.0,    4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.7, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.5,
                  0.9, 0.0, 0.7, 0.7, 0.3, 0.3, 0.3, 0.5, 0.0, 0.0, 0.3, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -5.9129, -13.0, 0.17571, 0.0, 40.0, 7.2995, 69.843);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-48.887, -44.493, -39.433, -42.668, -42.495, -53.813, -47.904, -46.573,
                  -49.714, -32.911, -38.109, -47.078, -60.262, -37.513, -36.963, -45.901,
                  -54.565, -46.442, -47.751, -47.486, -48.736, -52.428, -44.066, -34.819};
        l.fast = {-38.905, -99.067, -109.01, -29.384, -78.16,  -120.0,  -120.0,
                  -106.04, -89.834, -100.83, -27.114, -118.62, -120.0,  -28.825,
                  -25.657, -120.0,  -33.873, -22.387, -84.276, -120.0,  -25.436,
                  -18.009, -17.559, -17.144, -67.017, -16.697, -11.706, -17.367};
        l.slow = {-46.875, -44.376, -45.604, -40.921, -39.584, -42.507, -30.821,
                  -40.873, -33.556, -48.736, -33.196, -43.215, -21.661, -34.277,
                  -26.875, -31.429, -27.831, -24.799, -20.562, -20.787, -20.254,
                  -21.207, -20.642, -18.907, -17.867, -17.757, -19.615, -26.168};
        l.turb = {-40.48,  -38.334, -39.077, -34.437, -33.61,  -35.193, -23.492,
                  -33.689, -29.037, -44.826, -30.714, -39.297, -16.663, -29.101,
                  -21.551, -26.249, -21.525, -20.219, -16.186, -14.633, -16.578,
                  -16.588, -15.644, -12.759, -10.944, -10.614, -12.433, -18.947};
        l.bloomMs = {73.348, 73.348, 73.348, 73.348, 53.091, 38.428, 38.428, 53.091, 20.133, 4.0,
                     53.091, 38.428, 38.428, 38.428, 38.428, 38.428, 53.091, 73.348, 73.348, 73.348,
                     73.348, 73.348, 53.091, 53.091, 73.348, 73.348, 73.348, 4.0};
        l.beta = {0.7, 0.9, 0.7, 0.7, 0.9, 0.9, 0.9, 0.9, 0.5, 0.0, 0.7, 0.9, 0.9, 0.9,
                  0.9, 0.7, 0.9, 0.7, 0.5, 0.5, 0.9, 0.7, 0.9, 0.9, 0.7, 0.5, 0.5, 0.0};
    }
}

void fittedStroke15(Kit& k) {
    Recipe& r = k.recipe[15];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -0.27825, -13.0, 0.17571, 0.0, 40.0, 74.685, 12.908);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-56.443, -55.374, -48.501, -48.659, -52.155, -69.387, -69.816, -54.99,
                  -57.008, -42.901, -41.529, -54.318, -57.879, -48.423, -48.503, -45.645,
                  -57.701, -52.771, -54.721, -55.222, -58.471, -62.698, -49.961, -45.871};
        l.fast = {-27.615, -23.037, -24.964, -25.69,  -47.609, -115.13, -39.023,
                  -120.0,  -51.63,  -100.96, -24.815, -115.86, -28.073, -120.0,
                  -120.0,  -46.793, -41.145, -120.0,  -101.0,  -27.54,  -36.731,
                  -90.118, -24.353, -22.785, -25.325, -18.334, -13.016, -21.938};
        l.slow = {-79.85,  -66.275, -68.989, -60.19,  -54.713, -59.825, -36.488,
                  -49.274, -44.016, -61.91,  -49.88,  -54.826, -37.53,  -45.893,
                  -41.332, -45.137, -41.777, -37.391, -33.559, -33.953, -36.55,
                  -36.14,  -34.217, -35.376, -36.189, -37.918, -40.997, -39.347};
        l.turb = {-75.226, -61.482, -64.654, -55.7,   -49.009, -54.028, -32.793,
                  -44.92,  -39.726, -57.325, -45.353, -48.398, -35.536, -41.386,
                  -36.754, -40.403, -35.601, -35.29,  -31.098, -30.165, -33.85,
                  -31.138, -27.808, -28.614, -30.225, -30.702, -33.359, -32.514};
        l.bloomMs = {4.0,    4.0,    4.0, 4.0, 4.0,    4.0, 20.133, 4.0,    4.0,    4.0,
                     4.0,    4.0,    4.0, 4.0, 27.815, 4.0, 73.348, 14.573, 14.573, 53.091,
                     27.815, 53.091, 4.0, 4.0, 7.6348, 4.0, 4.0,    4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.7, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.7, 0.0, 0.5, 0.3, 0.9, 0.3, 0.3, 0.5, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -9.841, -13.0, 0.17571, 0.0, 40.0, 54.859, 16.47);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-38.403, -37.116, -28.163, -32.239, -32.982, -40.909, -42.787, -38.679,
                  -42.102, -24.774, -25.865, -41.717, -39.755, -29.222, -29.363, -29.267,
                  -41.56,  -33.683, -32.166, -36.126, -34.591, -39.478, -35.988, -30.631};
        l.fast = {-120.0,  -41.447, -120.0,  -69.109, -120.0,  -120.0,  -120.0,
                  -103.82, -120.0,  -120.0,  -21.621, -120.0,  -120.0,  -55.822,
                  -17.122, -120.0,  -120.0,  -86.886, -70.423, -24.8,   -120.0,
                  -14.377, -15.969, -24.091, -12.244, -14.373, -8.9045, -12.81};
        l.slow = {-40.933, -43.044, -43.541, -44.166, -38.129, -32.379, -18.507,
                  -32.432, -30.11,  -46.744, -33.435, -39.23,  -22.152, -27.307,
                  -21.758, -29.811, -23.656, -21.061, -13.936, -15.973, -16.994,
                  -17.801, -16.2,   -15.856, -16.483, -17.272, -19.589, -25.083};
        l.turb = {-37.305, -39.965, -39.957, -40.476, -33.569, -27.715, -14.67,
                  -29.101, -26.624, -41.205, -28.221, -33.448, -20.784, -25.444,
                  -18.615, -24.821, -18.21,  -17.664, -12.375, -12.928, -13.322,
                  -13.317, -11.076, -10.413, -9.9217, -9.917,  -11.951, -17.895};
        l.bloomMs = {140.0,  140.0,  4.0,    4.0,    4.0,    73.348, 14.573, 73.348, 4.0,    4.0,
                     101.33, 38.428, 14.573, 73.348, 53.091, 53.091, 101.33, 101.33, 101.33, 101.33,
                     101.33, 101.33, 101.33, 101.33, 101.33, 140.0,  4.0,    4.0};
        l.beta = {0.5, 0.5, 0.0, 0.0, 0.0, 0.3, 0.5, 0.7, 0.0, 0.0, 0.5, 0.7, 0.9, 0.5,
                  0.9, 0.5, 0.7, 0.5, 0.3, 0.7, 0.5, 0.7, 0.7, 0.7, 0.5, 0.3, 0.0, 0.0};
    }
}

void fittedStroke16(Kit& k) {
    Recipe& r = k.recipe[16];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -10.966, -13.0, 0.061145, 0.0, 40.0, 13.34, 32.153);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-43.545, -41.217, -30.679, -32.98,  -34.2,   -45.245, -40.335, -42.723,
                  -42.962, -27.994, -35.763, -46.537, -44.769, -34.241, -30.783, -32.492,
                  -39.812, -36.644, -33.705, -44.079, -48.034, -44.368, -36.766, -31.603};
        l.fast = {-18.504, -12.048, -13.828, -15.446, -23.058, -101.15, -120.0,
                  -120.0,  -24.954, -87.132, -17.164, -106.06, -25.759, -28.81,
                  -120.0,  -97.808, -26.79,  -18.273, -21.387, -120.0,  -120.0,
                  -16.502, -13.256, -20.792, -14.756, -5.6619, -2.9673, -18.974};
        l.slow = {-66.072, -76.796, -70.756, -56.652, -43.166, -38.081, -25.119,
                  -34.369, -33.515, -52.314, -40.308, -47.396, -31.242, -37.56,
                  -31.232, -38.9,   -31.039, -29.223, -23.732, -25.26,  -25.667,
                  -26.388, -23.416, -25.365, -24.053, -24.823, -25.57,  -31.259};
        l.turb = {-65.667, -75.849, -70.33,  -56.886, -42.06,  -35.866, -24.71,
                  -33.57,  -32.611, -49.368, -36.794, -42.086, -29.531, -36.447,
                  -28.558, -35.425, -26.297, -27.955, -23.621, -21.956, -23.525,
                  -22.558, -19.257, -20.145, -18.807, -18.253, -17.92,  -24.09};
        l.bloomMs = {4.0, 4.0, 4.0,    4.0, 4.0, 4.0,    4.0,    4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 101.33, 4.0, 4.0, 20.133, 38.428, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.3, 0.0, 0.0, 0.3, 0.3, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -6.3862, -13.0, 0.17571, 0.0, 40.0, 16.404, 16.887);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-40.33,  -36.996, -28.812, -30.49,  -32.741, -40.61,  -42.131, -38.972,
                  -43.755, -25.348, -28.575, -43.553, -43.133, -31.211, -28.629, -37.14,
                  -40.821, -40.751, -35.583, -39.33,  -44.992, -42.224, -40.388, -30.535};
        l.fast = {-120.0,  -33.428, -66.184, -96.253, -111.9,  -120.0,  -91.167,
                  -120.0,  -120.0,  -120.0,  -24.385, -120.0,  -120.0,  -76.425,
                  -22.9,   -120.0,  -31.463, -28.52,  -24.947, -120.0,  -120.0,
                  -26.353, -21.524, -120.0,  -17.12,  -13.529, -11.879, -16.175};
        l.slow = {-46.838, -47.754, -49.027, -45.641, -47.09,  -33.977, -19.781,
                  -31.785, -33.67,  -46.119, -39.319, -44.609, -27.231, -35.282,
                  -29.743, -36.876, -28.51,  -28.217, -21.672, -23.01,  -23.847,
                  -24.509, -21.882, -23.137, -21.639, -22.952, -22.844, -28.919};
        l.turb = {-46.95,  -48.119, -50.099, -46.026, -47.118, -32.981, -19.052,
                  -31.048, -32.656, -42.407, -33.614, -38.67,  -27.599, -33.124,
                  -27.14,  -32.483, -23.281, -25.206, -20.338, -19.117, -21.152,
                  -20.924, -16.961, -18.33,  -16.182, -15.828, -15.695, -22.474};
        l.bloomMs = {4.0,   4.0,   4.0,   4.0,   4.0,    4.0,   4.0,   140.0, 4.0, 140.0,
                     140.0, 4.0,   4.0,   4.0,   27.815, 4.0,   140.0, 140.0, 4.0, 140.0,
                     140.0, 140.0, 140.0, 140.0, 140.0,  140.0, 140.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.0, 0.3, 0.3, 0.0, 0.0, 0.0,
                  0.3, 0.0, 0.5, 0.3, 0.0, 0.3, 0.3, 0.3, 0.5, 0.3, 0.3, 0.3, 0.5, 0.0};
    }
}

void fittedStroke17(Kit& k) {
    Recipe& r = k.recipe[17];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -5.6786, -13.0, 0.17571, 0.0, 40.0, 53.23, 27.253);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-45.534, -40.433, -32.503, -31.598, -33.949, -44.736, -43.535, -41.183,
                  -41.846, -29.968, -35.754, -38.956, -48.738, -39.145, -35.249, -36.02,
                  -47.713, -41.757, -38.013, -44.611, -44.854, -46.682, -41.344, -34.968};
        l.fast = {-31.987, -23.069, -25.057, -23.669, -31.051, -120.0,  -71.972,
                  -120.0,  -32.759, -108.14, -24.212, -120.0,  -22.034, -26.544,
                  -120.0,  -35.629, -35.269, -27.983, -23.955, -79.609, -100.32,
                  -18.441, -18.987, -18.499, -18.545, -11.068, -8.3923, -15.851};
        l.slow = {-57.04,  -52.344, -59.974, -59.358, -58.693, -38.34,  -27.548,
                  -38.539, -39.549, -51.509, -46.359, -51.191, -36.038, -43.834,
                  -38.486, -45.014, -35.618, -32.303, -26.382, -29.799, -31.428,
                  -31.393, -29.513, -29.239, -27.82,  -29.045, -32.353, -39.166};
        l.turb = {-59.456, -54.303, -73.167, -72.761, -65.415, -43.325, -34.164,
                  -42.552, -42.981, -50.281, -45.131, -49.074, -39.898, -45.842,
                  -39.312, -42.806, -35.134, -35.801, -27.83,  -28.774, -30.687,
                  -29.922, -26.93,  -26.92,  -25.119, -24.359, -25.153, -32.59};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -3.1554, -13.0, 0.17571, 0.0, 40.0, 58.502, 93.68);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-45.15,  -38.945, -27.743, -27.912, -30.134, -42.418, -38.039, -36.776,
                  -43.031, -24.049, -26.578, -39.858, -42.503, -33.387, -38.737, -27.802,
                  -36.797, -36.962, -32.924, -43.417, -43.8,   -42.731, -39.717, -32.195};
        l.fast = {-114.21, -31.725, -28.909, -94.861, -90.461, -49.296, -16.935,
                  -120.0,  -120.0,  -120.0,  -103.37, -120.0,  -120.0,  -66.867,
                  -120.0,  -120.0,  -120.0,  -34.671, -78.618, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -84.921, -21.411, -15.873, -21.025};
        l.slow = {-50.304, -49.995, -54.06,  -46.256, -52.198, -40.667, -18.531,
                  -29.826, -36.334, -47.096, -42.909, -48.645, -40.646, -40.576,
                  -36.482, -43.756, -32.136, -28.603, -22.908, -26.506, -27.19,
                  -29.354, -27.742, -27.436, -26.31,  -27.502, -30.543, -32.751};
        l.turb = {-48.755, -51.352, -67.254, -59.659, -65.63,  -51.517, -26.706,
                  -35.53,  -41.594, -45.839, -40.478, -45.348, -45.449, -40.872,
                  -34.531, -39.74,  -29.031, -30.209, -24.191, -23.915, -26.677,
                  -27.147, -24.014, -24.695, -22.86,  -22.111, -22.875, -26.054};
        l.bloomMs = {4.0, 4.0, 4.0,   4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 38.428, 4.0, 4.0,
                     4.0, 4.0, 140.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,    4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.0, 0.0,
                  0.0, 0.0, 0.3, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedStroke18(Kit& k) {
    Recipe& r = k.recipe[18];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -5.304, -13.0, 0.17571, 0.0, 40.0, 89.667, 12.267);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-50.868, -44.397, -27.522, -31.277, -33.849, -42.229, -40.891, -40.725,
                  -47.751, -28.285, -23.253, -42.528, -42.465, -41.481, -42.916, -35.157,
                  -44.341, -44.412, -35.356, -44.404, -45.875, -50.812, -45.833, -36.398};
        l.fast = {-64.854, -29.9,   -64.081, -113.19, -120.0,  -22.427, -35.561,
                  -120.0,  -24.744, -98.3,   -29.646, -119.98, -98.887, -25.123,
                  -120.0,  -102.78, -120.0,  -27.73,  -107.34, -21.145, -81.219,
                  -19.76,  -17.714, -16.032, -24.236, -12.631, -8.8312, -15.304};
        l.slow = {-60.589, -59.536, -53.435, -55.14,  -52.057, -64.695, -25.239,
                  -33.859, -35.249, -51.272, -48.134, -48.167, -37.616, -41.75,
                  -42.885, -45.001, -35.675, -35.39,  -28.718, -32.314, -34.909,
                  -33.868, -31.23,  -30.104, -30.48,  -31.118, -35.807, -46.968};
        l.turb = {-56.618, -59.515, -66.628, -68.542, -65.489, -78.137, -35.188,
                  -40.614, -41.952, -49.983, -46.225, -45.844, -42.61,  -43.954,
                  -41.849, -43.403, -34.798, -36.092, -30.092, -29.799, -32.169,
                  -31.02,  -28.526, -28.244, -27.276, -25.974, -28.139, -40.318};
        l.bloomMs = {4.0, 4.0,   4.0, 4.0, 4.0,    140.0, 140.0,  4.0, 4.0, 4.0,
                     4.0, 140.0, 4.0, 4.0, 10.548, 4.0,   38.428, 4.0, 4.0, 4.0,
                     4.0, 4.0,   4.0, 4.0, 4.0,    4.0,   4.0,    4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.5, 0.0, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0,
                  0.9, 0.0, 0.7, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -6.515, -13.0, 0.17571, 0.0, 40.0, 25.559, 63.136);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-38.762, -37.065, -17.076, -24.442, -24.832, -32.182, -31.303, -32.483,
                  -41.046, -22.239, -27.143, -33.745, -33.203, -31.53,  -40.933, -27.01,
                  -39.014, -32.637, -29.373, -38.197, -36.821, -43.638, -35.491, -30.567};
        l.fast = {-111.67, -42.614, -109.92, -109.34, -120.0,  -120.0,  -13.972,
                  -79.542, -120.0,  -120.0,  -93.758, -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -83.006, -18.923, -120.0,  -120.0,
                  -26.767, -25.796, -76.94,  -19.059, -14.495, -12.777, -18.901};
        l.slow = {-53.103, -49.077, -48.529, -47.016, -51.567, -41.727, -16.399,
                  -23.265, -28.404, -44.164, -42.507, -39.957, -36.896, -35.748,
                  -34.02,  -40.424, -27.99,  -28.431, -22.452, -25.594, -28.072,
                  -27.603, -25.187, -25.2,   -24.772, -26.043, -30.143, -36.077};
        l.turb = {-53.071, -50.397, -61.722, -60.419, -64.999, -54.971, -29.757,
                  -30.981, -35.181, -45.257, -39.414, -36.979, -38.901, -35.79,
                  -33.458, -37.357, -25.968, -27.665, -22.407, -22.651, -25.459,
                  -23.743, -22.0,   -21.942, -21.144, -20.233, -22.475, -29.075};
        l.bloomMs = {4.0,    4.0,   4.0, 4.0, 4.0,   4.0,   4.0, 4.0, 4.0,    4.0,
                     4.0,    140.0, 4.0, 4.0, 140.0, 4.0,   4.0, 4.0, 27.815, 4.0,
                     7.6348, 4.0,   4.0, 4.0, 4.0,   140.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0,
                  0.3, 0.0, 0.0, 0.0, 0.3, 0.0, 0.3, 0.0, 0.0, 0.0, 0.0, 0.3, 0.0, 0.0};
    }
}

void fittedStroke19(Kit& k) {
    Recipe& r = k.recipe[19];
    setRecipe(r, 7, 3, 0, 0.95001);
    {
        Layer& l = r.layer[0];
        setLayer(l, 26.0, -15.482, -5.0, 0.17571, 0.0, 40.0, 44.058, 11.001);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-43.328, -43.838, -20.997, -15.672, -17.572, -31.887, -29.317, -28.899,
                  -34.132, -20.746, -17.432, -26.928, -36.92,  -30.693, -40.321, -26.138,
                  -43.011, -35.29,  -29.147, -39.661, -38.731, -36.398, -29.787, -28.654};
        l.fast = {-95.135, -33.224, -103.2,  -108.3,  -118.49, -120.0,  -120.0,
                  -120.0,  -120.0,  -83.839, -22.386, -120.0,  -93.553, -17.693,
                  -120.0,  -95.527, -18.748, -27.183, -12.524, -10.999, -90.916,
                  -9.3149, -8.6135, -5.3128, -5.4942, -2.5881, 0.86253, -6.6377};
        l.slow = {-58.545, -48.199, -50.072, -49.633, -56.145, -72.988, -20.575,
                  -21.994, -22.981, -38.61,  -34.13,  -47.068, -33.123, -34.388,
                  -35.222, -35.859, -26.878, -25.005, -21.904, -22.46,  -25.274,
                  -23.867, -23.037, -22.862, -22.91,  -25.495, -31.803, -39.502};
        l.turb = {-55.057, -48.229, -63.623, -63.07,  -69.513, -86.376, -34.178,
                  -35.834, -37.025, -52.479, -37.873, -49.65,  -42.82,  -39.858,
                  -38.759, -36.297, -27.922, -29.377, -24.668, -24.481, -27.337,
                  -23.726, -23.153, -22.703, -22.814, -23.461, -25.282, -31.893};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 140.0, 140.0, 4.0, 4.0, 4.0, 140.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0,   4.0,   4.0, 4.0, 4.0, 4.0,   4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.3, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 70.0, -16.88, -7.0, 0.17571, 0.0, 40.0, 18.009, 27.419);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-34.144, -37.709, -12.589, -19.804, -22.283, -28.24,  -25.559, -31.63,
                  -36.588, -21.061, -15.393, -30.16,  -30.677, -27.908, -37.038, -20.055,
                  -34.244, -34.15,  -28.407, -37.178, -35.328, -44.579, -28.083, -24.704};
        l.fast = {-59.031, -22.738, -75.552, -98.307, -108.6,   -120.0,  -120.0,
                  -87.324, -81.424, -91.495, -22.522, -111.37,  -92.881, -17.157,
                  -120.0,  -22.195, -20.081, -27.292, -12.074,  -11.271, -113.83,
                  -12.506, -7.904,  -8.4672, -5.4822, -0.86908, 3.3678,  -3.2685};
        l.slow = {-46.048, -42.888, -42.784, -42.797, -47.954, -39.606, -14.206,
                  -16.33,  -23.643, -35.461, -36.641, -34.061, -43.78,  -32.152,
                  -39.092, -37.101, -25.803, -24.145, -20.32,  -22.8,   -25.538,
                  -23.89,  -21.261, -20.513, -21.607, -23.629, -28.089, -39.377};
        l.turb = {-46.607, -43.527, -56.335, -56.234, -61.322, -52.995, -28.091,
                  -30.169, -37.686, -38.628, -36.825, -33.957, -47.58,  -34.114,
                  -40.992, -37.696, -25.823, -26.022, -22.08,  -21.873, -23.32,
                  -22.133, -19.689, -19.811, -19.797, -18.832, -20.441, -32.278};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 140.0, 140.0, 4.0, 4.0, 4.0, 4.0, 101.33, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0,   4.0,   4.0, 4.0, 4.0, 4.0, 4.0,    4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.7, 0.0, 0.0, 0.0, 0.0, 0.3, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 108.0, -13.476, -12.0, 0.17571, 0.0, 40.0, 1.1192, 24.661);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-29.458, -32.406, -5.9442, -16.934, -17.722, -23.955, -20.982, -28.566,
                  -31.13,  -17.318, -15.871, -28.926, -28.3,   -24.293, -30.806, -19.0,
                  -30.322, -24.432, -23.109, -28.57,  -29.89,  -34.002, -31.403, -21.886};
        l.fast = {-110.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -3.3613,
                  -63.363, -120.0,  -120.0,  -102.15, -120.0,  -120.0,  -81.031,
                  -120.0,  -120.0,  -120.0,  -78.273, -78.192, -100.61, -120.0,
                  -18.445, -17.885, -65.099, -17.832, -10.738, -6.2773, -12.484};
        l.slow = {-42.855, -40.449, -42.529, -40.619, -38.196, -29.486, -32.878,
                  -12.601, -22.889, -34.802, -35.821, -41.303, -50.502, -29.387,
                  -35.554, -37.045, -23.378, -20.891, -17.397, -19.126, -21.896,
                  -21.723, -19.254, -19.73,  -20.298, -21.573, -24.861, -30.667};
        l.turb = {-45.627, -44.745, -56.08,  -54.056, -51.564, -42.678, -46.312,
                  -25.821, -36.932, -40.348, -32.112, -38.42,  -50.016, -27.978,
                  -35.969, -35.455, -22.453, -21.096, -17.049, -17.321, -18.858,
                  -18.318, -16.149, -16.656, -16.414, -15.221, -17.213, -23.442};
        l.bloomMs = {4.0,    4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 140.0, 4.0, 4.0,
                     5.5262, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,   4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.0, 0.0,
                  0.7, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedStroke20(Kit& k) {
    Recipe& r = k.recipe[20];
    setRecipe(r, 7, 1, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 70.0, 4.5841, -19.0, 0.17571, 0.0, 40.0, 24.285, 46.405);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-74.533, -79.431, -78.577, -80.71,  -81.764, -90.094, -90.691, -84.892,
                  -83.934, -67.389, -64.436, -71.704, -72.13,  -73.508, -73.686, -70.518,
                  -71.937, -74.669, -68.877, -76.147, -76.356, -78.387, -64.851, -74.89};
        l.fast = {-40.07,  -24.835, -24.839, -29.655, -40.566, -120.0,  -33.631,
                  -120.0,  -120.0,  -109.41, -35.434, -107.74, -120.0,  -109.66,
                  -108.39, -52.572, -100.84, -103.2,  -98.895, -102.07, -101.01,
                  -99.183, -95.051, -95.984, -92.228, -88.325, -88.053, -94.402};
        l.slow = {-58.947, -50.494, -50.806, -48.574, -46.852, -45.691, -49.04,
                  -59.483, -62.157, -64.062, -46.147, -55.47,  -51.406, -52.161,
                  -47.148, -56.23,  -48.255, -43.893, -39.758, -46.233, -42.33,
                  -39.743, -38.062, -40.611, -37.053, -33.599, -31.562, -36.002};
        l.turb = {-51.699, -43.752, -43.991, -41.328, -39.523, -38.362, -42.89,
                  -55.345, -55.01,  -57.208, -39.444, -48.141, -44.077, -44.831,
                  -39.818, -48.901, -40.926, -36.564, -33.881, -38.904, -38.854,
                  -33.063, -30.255, -33.17,  -29.0,   -25.804, -23.328, -27.769};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedStroke21(Kit& k) {
    Recipe& r = k.recipe[21];
    setRecipe(r, 7, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 80.0, -5.842, -20.0, 0.17571, 0.0, 40.0, 18.021, 30.824);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-39.577, -47.314, -26.539, -36.18,  -35.841, -46.278, -41.35,  -41.348,
                  -44.145, -31.657, -29.978, -46.047, -42.243, -36.426, -37.888, -27.597,
                  -45.138, -36.088, -37.94,  -35.154, -42.741, -52.776, -41.723, -38.851};
        l.fast = {-26.55,  -13.568, -14.644, -15.875, -22.715, -89.647, -101.24,
                  -120.0,  -111.67, -87.655, -24.026, -120.0,  -31.12,  -45.554,
                  -120.0,  -96.323, -92.731, -89.06,  -88.598, -91.293, -88.821,
                  -87.529, -27.359, -83.224, -21.475, -17.072, -15.052, -21.687};
        l.slow = {-99.449, -90.212, -91.393, -89.697, -64.114, -36.8,   -37.723,
                  -27.32,  -36.528, -44.695, -44.172, -51.384, -44.842, -44.036,
                  -45.719, -47.027, -32.732, -33.086, -26.734, -27.222, -29.906,
                  -30.874, -28.606, -27.763, -30.608, -33.131, -39.921, -35.579};
        l.turb = {-100.17, -94.133, -105.33, -103.13, -77.483, -49.992, -51.158,
                  -40.8,   -50.572, -54.952, -46.789, -53.456, -49.733, -46.557,
                  -50.433, -50.242, -36.656, -32.974, -30.387, -29.988, -30.728,
                  -30.872, -28.858, -28.769, -29.899, -30.154, -33.823, -28.827};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedPiece8(Kit& k) {
    Model& m = k.model[8];
    setPiece(m, 46, 28, 0.0, -8.0, 0.12, 0.1, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, 0.0, 0.5, 0.25, 28.333);
    setPart(m, 1, -1.5, -1.5, 0.15, 50.0);
    setPart(m, 2, -1.5, -1.0, 0.1, 143.33);
    setTip(m, 13259.0, 0.56869, 4.2826);
    setMode(m, 0, 257.91, 1524.6, 0.0, 0.0, 1.1084, 0.0, 0.0);
    setMode(m, 1, 321.54, 1154.8, 0.0, 0.0, 1.0823, 0.0, 0.0);
    setMode(m, 2, 356.26, 147.13, 0.0, 0.0, 1.5864, 0.0, 0.0);
    setMode(m, 3, 375.96, 49.505, 0.0, 0.0, 1.4911, 0.0, 0.0);
    setMode(m, 4, 390.97, 265.33, 0.0, 0.0, 1.2499, 0.0, 0.0);
    setMode(m, 5, 464.85, 153.16, 0.0, 0.0, 1.5038, 0.0, 0.0);
    setMode(m, 6, 478.96, 55.635, 0.0, 0.0, 1.5155, 0.0, 0.0);
    setMode(m, 7, 502.77, 1492.3, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setMode(m, 8, 576.31, 49.325, 0.0, 0.0, 1.6778, 0.0, 0.0);
    setMode(m, 9, 602.95, 323.98, 0.0, 0.0, 1.1172, 0.0, 0.0);
    setMode(m, 10, 633.39, 226.27, 0.0, 0.0, 0.56714, 0.0, 0.0);
    setMode(m, 11, 652.24, 250.0, 0.0, 0.0, 0.56714, 0.0, 0.0);
    setMode(m, 12, 666.89, 823.98, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setMode(m, 13, 841.8, 1350.6, 0.0, 0.0, 0.56714, 0.0, 0.0);
    setMode(m, 14, 876.31, 108.51, 0.0, 0.0, 0.71392, 0.0, 0.0);
    setMode(m, 15, 909.63, 810.62, 0.0, 0.0, 0.56714, 0.0, 0.0);
    setMode(m, 16, 1237.0, 1062.7, 0.0, 0.0, 0.95897, 0.0, 0.0);
    setMode(m, 17, 1304.3, 136.36, 0.0, 0.0, 1.6533, 0.0, 0.0);
    setMode(m, 18, 1343.3, 1131.0, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setMode(m, 19, 1444.0, 1859.5, 0.0, 0.0, 0.95462, 0.0, 0.0);
    setMode(m, 20, 1568.9, 3534.1, 0.0, 0.0, 1.0859, 0.0, 0.0);
    setMode(m, 21, 1686.9, 1423.8, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setMode(m, 22, 1858.8, 196.18, 0.0, 0.0, 0.56714, 0.0, 0.0);
    setMode(m, 23, 1894.5, 1938.0, 0.0, 0.0, 1.1496, 0.0, 0.0);
    setMode(m, 24, 1911.6, 345.43, 0.0, 0.0, 1.4046, 0.0, 0.0);
    setMode(m, 25, 2004.2, 1526.3, 0.0, 0.0, 2.2515, 0.0, 0.0);
    setMode(m, 26, 2035.9, 1655.6, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setMode(m, 27, 2573.9, 895.22, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setMode(m, 28, 2695.2, 1024.9, 0.0, 0.0, 0.56714, 0.0, 0.0);
    setMode(m, 29, 2832.1, 1008.2, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setMode(m, 30, 2999.2, 1445.6, 0.0, 0.0, 0.56714, 0.0, 0.0);
    setMode(m, 31, 3305.3, 217.63, 0.0, 0.0, 0.66039, 0.0, 0.0);
    setMode(m, 32, 3366.9, 296.26, 0.0, 0.0, 1.0856, 0.0, 0.0);
    setMode(m, 33, 3491.1, 1098.3, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setMode(m, 34, 3627.9, 992.79, 0.0, 0.0, 0.7461, 0.0, 0.0);
    setMode(m, 35, 3670.6, 250.0, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setMode(m, 36, 3798.5, 792.5, 0.0, 0.0, 0.9537, 0.0, 0.0);
    setMode(m, 37, 4028.4, 729.59, 0.0, 0.0, 0.73485, 0.0, 0.0);
    setMode(m, 38, 4250.4, 297.06, 0.0, 0.0, 1.6878, 0.0, 0.0);
    setMode(m, 39, 4334.7, 1145.8, 0.0, 0.0, 1.3764, 0.0, 0.0);
    setMode(m, 40, 4407.6, 326.6, 0.0, 0.0, 0.67162, 0.0, 0.0);
    setMode(m, 41, 4449.2, 1022.7, 0.0, 0.0, 0.73391, 0.0, 0.0);
    setMode(m, 42, 4916.9, 1079.4, 0.0, 0.0, 2.1773, 0.0, 0.0);
    setMode(m, 43, 5176.7, 152.78, 0.0, 0.0, 0.58197, 0.0, 0.0);
    setMode(m, 44, 5339.4, 504.01, 0.0, 0.0, 1.4026, 0.0, 0.0);
    setMode(m, 45, 5433.7, 795.89, 0.0, 0.0, 2.2686, 0.0, 0.0);
    setTurn(m, 0, 1.322);
    setTurn(m, 1, 1.8347);
    setTurn(m, 2, 2.7077);
    setTurn(m, 3, 2.7052);
    setTurn(m, 4, -0.32297);
    setTurn(m, 5, 3.0291);
    setTurn(m, 6, -2.8975);
    setTurn(m, 7, 0.11175);
    setTurn(m, 8, -3.103);
    setTurn(m, 9, -2.0483);
    setTurn(m, 10, 1.9733);
    setTurn(m, 11, 2.3556);
    setTurn(m, 12, 2.2848);
    setTurn(m, 13, -1.4969);
    setTurn(m, 14, 2.0897);
    setTurn(m, 15, 2.7801);
    setTurn(m, 16, 1.3113);
    setTurn(m, 17, -1.8242);
    setTurn(m, 18, -0.75294);
    setTurn(m, 19, -0.27163);
    setTurn(m, 20, -2.0201);
    setTurn(m, 21, 2.3841);
    setTurn(m, 22, -0.0374);
    setTurn(m, 23, 2.8971);
    setTurn(m, 24, 2.3371);
    setTurn(m, 25, 1.739);
    setTurn(m, 26, 1.2641);
    setTurn(m, 27, -0.6695);
    setTurn(m, 28, -0.20865);
    setTurn(m, 29, 0.86349);
    setTurn(m, 30, -1.4035);
    setTurn(m, 31, -2.5244);
    setTurn(m, 32, -1.1863);
    setTurn(m, 33, -0.91168);
    setTurn(m, 34, -1.1263);
    setTurn(m, 35, 1.5926);
    setTurn(m, 36, -1.0787);
    setTurn(m, 37, 1.9636);
    setTurn(m, 38, 1.0054);
    setTurn(m, 39, 1.0264);
    setTurn(m, 40, -2.6162);
    setTurn(m, 41, 2.2342);
    setTurn(m, 42, 0.14877);
    setTurn(m, 43, 0.08264);
    setTurn(m, 44, 1.1932);
    setTurn(m, 45, 0.94476);
    setBand(m, 0, 0, 152.97, 5.5, 4.5409, 4000.0);
    setBand(m, 1, 0, 182.63, 5.5, 11.203, 80.364);
    setBand(m, 2, 0, 218.04, 5.5, 15.215, 391.09);
    setBand(m, 3, 0, 260.31, 5.5, 10.923, 1981.9);
    setBand(m, 4, 0, 310.78, 5.5, 14.0, 419.61);
    setBand(m, 5, 0, 371.03, 5.5, 12.0, 2144.4);
    setBand(m, 6, 0, 442.97, 5.5, 14.0, 1620.9);
    setBand(m, 7, 0, 528.85, 5.5, 45.0, 1876.0);
    setBand(m, 8, 0, 631.39, 5.5, 11.326, 2607.9);
    setBand(m, 9, 1, 753.8, 5.5, 10.825, 5000.0);
    setBand(m, 10, 1, 899.95, 5.5, 5.984, 710.44);
    setBand(m, 11, 1, 1074.4, 5.5, 10.874, 5000.0);
    setBand(m, 12, 1, 1282.7, 5.5, 12.988, 844.76);
    setBand(m, 13, 1, 1531.4, 5.5, 14.0, 1270.6);
    setBand(m, 14, 1, 1828.4, 5.5, 14.0, 5000.0);
    setBand(m, 15, 1, 2182.8, 5.5, 6.0851, 2950.8);
    setBand(m, 16, 1, 2606.0, 5.5, 25.174, 738.66);
    setBand(m, 17, 1, 3111.3, 5.5, 14.0, 479.61);
    setBand(m, 18, 1, 3714.5, 5.5, 28.177, 1349.2);
    setBand(m, 19, 1, 4434.7, 5.5, 13.568, 906.14);
    setBand(m, 20, 2, 5294.5, 5.5, 17.999, 712.1);
    setBand(m, 21, 2, 6321.0, 5.5, 15.799, 856.56);
    setBand(m, 22, 2, 7546.5, 5.5, 32.167, 558.06);
    setBand(m, 23, 2, 9009.6, 5.5, 10.983, 329.74);
    setBand(m, 24, 2, 10756.0, 5.5, 29.071, 220.34);
    setBand(m, 25, 2, 12842.0, 5.5, 23.939, 77.155);
    setBand(m, 26, 2, 15332.0, 5.5, 27.341, 26.829);
    setBand(m, 27, 2, 18304.0, 5.5, 12.846, 34.092);
    setSheet(m, 1152, 5.4, 0.26, 109);
    setSheetBand(m, 0, 1644.2, -2.3889);
    setSheetBand(m, 1, 34.933, -2.7245);
    setSheetBand(m, 2, 198.57, -2.154);
    setSheetBand(m, 3, 845.8, -3.0156);
    setSheetBand(m, 4, 295.5, -3.5);
    setSheetBand(m, 5, 2144.4, -3.5);
    setSheetBand(m, 6, 779.49, -3.0582);
    setSheetBand(m, 7, 932.25, -3.1328);
    setSheetBand(m, 8, 1304.0, 0.86744);
    setSheetBand(m, 9, 4937.3, 1.6541);
    setSheetBand(m, 10, 463.01, 0.71934);
    setSheetBand(m, 11, 5000.0, 3.0405);
    setSheetBand(m, 12, 647.67, -3.5);
    setSheetBand(m, 13, 792.05, -0.82402);
    setSheetBand(m, 14, 5000.0, -2.4433);
    setSheetBand(m, 15, 1559.1, 3.5);
    setSheetBand(m, 16, 465.46, 3.5);
    setSheetBand(m, 17, 309.58, -1.0015);
    setSheetBand(m, 18, 653.42, -1.9017);
    setSheetBand(m, 19, 521.81, 1.1415);
    setSheetBand(m, 20, 436.17, -1.0281);
    setSheetBand(m, 21, 473.76, 0.39108);
    setSheetBand(m, 22, 291.7, 0.53333);
    setSheetBand(m, 23, 186.87, -1.6068);
    setSheetBand(m, 24, 121.04, -0.34304);
    setSheetBand(m, 25, 42.435, 1.3539);
    setSheetBand(m, 26, 14.756, -0.95195);
    setSheetBand(m, 27, 18.751, -0.90196);
}

void fittedStroke22(Kit& k) {
    Recipe& r = k.recipe[22];
    setRecipe(r, 8, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 46.0, -9.0921, -12.0, 0.045, 0.0, 40.0, 19.22, 9.1731);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-54.108, -56.758, -38.576, -33.921, -36.073, -32.767, -31.752, -43.19,
                  -49.547, -36.813, -32.275, -37.862, -45.346, -32.881, -38.785, -41.46,
                  -40.182, -42.781, -48.381, -48.058, -51.866, -50.611, -50.006, -55.482,
                  -56.596, -61.605, -61.822, -42.55,  -39.826, -51.159, -52.171, -43.197,
                  -55.126, -43.857, -35.734, -44.203, -40.823, -34.559, -49.705, -48.071,
                  -35.718, -46.059, -43.506, -29.863, -42.854, -46.264};
        l.fast = {-77.988, -105.78, -101.08, -30.717, -21.05,  -27.859, -117.43,
                  -104.76, -27.728, -21.763, -76.791, -29.511, -26.49,  -31.035,
                  -106.29, -100.46, -25.803, -106.1,  -24.365, -100.96, -23.059,
                  -35.719, -17.235, -16.42,  -11.595, -12.384, -17.637, -21.871};
        l.slow = {-61.561, -92.584, -60.786, -56.587, -97.412, -33.204, -39.819,
                  -49.321, -33.06,  -68.592, -35.177, -90.852, -40.824, -59.656,
                  -55.409, -46.189, -38.961, -42.779, -41.566, -38.378, -32.648,
                  -29.259, -23.581, -19.4,   -20.63,  -22.159, -42.103, -39.359};
        l.turb = {-76.222, -104.49, -73.621, -70.859, -111.29, -41.901, -47.175,
                  -56.831, -40.75,  -73.985, -42.153, -105.26, -55.483, -71.895,
                  -59.359, -60.917, -53.091, -56.483, -55.703, -52.486, -46.664,
                  -43.208, -36.688, -31.917, -33.186, -34.714, -33.869, -31.126};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 109.0, -10.147, -12.0, 0.045, 0.0, 40.0, 14.216, 8.327);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-60.413, -45.903, -28.278, -28.162, -26.624, -27.955, -30.583, -51.986,
                  -40.515, -42.977, -31.269, -30.487, -38.793, -30.249, -39.208, -40.174,
                  -32.074, -36.468, -47.136, -43.627, -48.15,  -48.216, -55.323, -42.952,
                  -45.089, -55.979, -61.858, -39.559, -40.381, -58.142, -43.995, -38.765,
                  -42.721, -39.17,  -31.91,  -43.068, -40.94,  -42.789, -45.258, -50.884,
                  -39.84,  -42.484, -41.602, -37.258, -40.237, -44.611};
        l.fast = {-106.61, -106.84, -105.46, -83.392, -113.14, -120.0,  -103.22,
                  -91.442, -21.415, -17.882, -23.938, -19.899, -33.015, -28.726,
                  -103.85, -97.298, -22.853, -110.03, -23.848, -75.639, -16.459,
                  -87.669, -15.561, -12.082, -12.972, -9.8302, -13.772, -17.687};
        l.slow = {-67.713, -77.514, -56.613, -74.747, -80.309, -29.704, -36.785,
                  -52.142, -36.005, -60.831, -33.729, -85.811, -35.653, -56.344,
                  -48.664, -47.857, -35.395, -33.247, -39.524, -35.374, -30.513,
                  -29.108, -23.23,  -18.918, -18.477, -21.014, -46.296, -33.143};
        l.turb = {-82.374, -89.419, -68.931, -86.089, -94.188, -35.887, -42.695,
                  -57.689, -41.65,  -67.338, -47.91,  -100.22, -50.311, -66.229,
                  -50.577, -52.389, -49.525, -46.951, -53.661, -49.482, -44.53,
                  -43.057, -36.337, -31.435, -31.033, -24.74,  -42.031, -31.828};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedStroke23(Kit& k) {
    Recipe& r = k.recipe[23];
    setRecipe(r, 8, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 96.0, -6.1385, -12.0, 0.045, 0.0, 40.0, 16.691, 7.8003);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-94.921, -91.132, -24.331, -20.32,  -33.809, -12.994, -11.35,  -101.08,
                  -52.418, -28.637, -18.722, -23.119, -49.986, -48.871, -22.52,  -35.219,
                  -38.703, -27.454, -48.46,  -61.901, -61.758, -30.089, -29.575, -50.748,
                  -40.486, -44.03,  -44.349, -42.54,  -45.716, -49.058, -45.231, -22.364,
                  -24.744, -58.405, -36.706, -29.783, -38.659, -25.504, -27.507, -42.936,
                  -37.18,  -42.835, -51.245, -17.741, -35.74,  -46.055};
        l.fast = {-120.0,  -120.0,  -120.0,  -120.0,  -99.445, -17.436, -89.641,
                  -100.76, -12.827, -72.468, -19.226, -18.002, -24.76,  -23.501,
                  -101.1,  -18.235, -88.637, -99.634, -9.2714, -81.328, -13.175,
                  -16.678, -14.861, -8.8834, -14.246, -18.102, -22.223, -25.951};
        l.slow = {-72.04,  -101.84, -102.73, -109.94, -94.366, -45.676, -39.134,
                  -96.531, -47.999, -76.806, -47.397, -70.241, -41.25,  -61.21,
                  -40.77,  -45.005, -47.306, -38.276, -35.59,  -42.769, -35.247,
                  -36.698, -32.146, -26.531, -31.282, -37.486, -59.691, -61.924};
        l.turb = {-86.701, -105.98, -115.05, -124.21, -108.55, -60.265, -53.421,
                  -110.97, -62.629, -90.893, -61.579, -84.652, -55.909, -75.873,
                  -55.476, -59.734, -61.436, -51.98,  -49.727, -56.877, -49.263,
                  -44.442, -42.635, -38.44,  -36.347, -40.442, -61.96,  -64.193};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedPiece9(Kit& k) {
    Model& m = k.model[9];
    setPiece(m, 48, 28, 0.0, 32.789, -0.776, 0.0, 0.0, 3.0, 57.5, -40.0);
    setPart(m, 0, -7.2366, -7.695, 0.40716, 16.333);
    setPart(m, 1, 1.6573, 1.0146, 0.451, 39.667);
    setPart(m, 2, 6.4282, 6.6907, 0.14116, 117.67);
    setTip(m, 9086.3, 2.3315, 1.5566);
    setMode(m, 0, 238.19, 1397.5, 0.0, 0.0, 0.67829, 0.0, 0.0);
    setMode(m, 1, 302.52, 1281.6, 0.0, 0.0, 0.70329, 0.0, 0.0);
    setMode(m, 2, 386.59, 660.03, 0.0, 0.0, 1.0862, 0.0, 0.0);
    setMode(m, 3, 459.33, 1098.1, 0.0, 0.0, 1.1661, 0.0, 0.0);
    setMode(m, 4, 641.04, 555.75, 0.0, 0.0, 0.82064, 0.0, 0.0);
    setMode(m, 5, 667.63, 866.09, 0.0, 0.0, 1.1661, 0.0, 0.0);
    setMode(m, 6, 701.12, 2696.3, 0.0, 0.0, 0.52279, 0.0, 0.0);
    setMode(m, 7, 720.86, 718.25, 0.0, 0.0, 0.67547, 0.0, 0.0);
    setMode(m, 8, 760.91, 926.83, 0.0, 0.0, 0.57, 0.0, 0.0);
    setMode(m, 9, 802.79, 703.23, 0.0, 0.0, 0.29153, 0.0, 0.0);
    setMode(m, 10, 827.6, 501.15, 0.0, 0.0, 0.29153, 0.0, 0.0);
    setMode(m, 11, 907.4, 738.04, 0.0, 0.0, 0.64374, 0.0, 0.0);
    setMode(m, 12, 968.43, 5000.0, 0.0, 0.0, 0.29525, 0.0, 0.0);
    setMode(m, 13, 1093.7, 1579.8, 0.0, 0.0, 0.3352, 0.0, 0.0);
    setMode(m, 14, 1135.8, 840.07, 0.0, 0.0, 0.29153, 0.0, 0.0);
    setMode(m, 15, 1180.8, 677.43, 0.0, 0.0, 0.29153, 0.0, 0.0);
    setMode(m, 16, 1273.1, 971.71, 0.0, 0.0, 0.29153, 0.0, 0.0);
    setMode(m, 17, 1385.0, 1599.1, 0.0, 0.0, 0.54052, 0.0, 0.0);
    setMode(m, 18, 1422.1, 1120.8, 0.0, 0.0, 1.1661, 0.0, 0.0);
    setMode(m, 19, 1458.6, 1132.1, 0.0, 0.0, 0.29153, 0.0, 0.0);
    setMode(m, 20, 1480.2, 1506.0, 0.0, 0.0, 0.59874, 0.0, 0.0);
    setMode(m, 21, 1580.9, 1120.5, 0.0, 0.0, 0.4044, 0.0, 0.0);
    setMode(m, 22, 1746.9, 1667.7, 0.0, 0.0, 0.42317, 0.0, 0.0);
    setMode(m, 23, 1787.0, 1908.7, 0.0, 0.0, 1.1661, 0.0, 0.0);
    setMode(m, 24, 1825.1, 1004.4, 0.0, 0.0, 0.45138, 0.0, 0.0);
    setMode(m, 25, 1892.5, 1072.0, 0.0, 0.0, 1.1661, 0.0, 0.0);
    setMode(m, 26, 1918.7, 1636.4, 0.0, 0.0, 0.85638, 0.0, 0.0);
    setMode(m, 27, 1943.6, 1290.4, 0.0, 0.0, 0.58595, 0.0, 0.0);
    setMode(m, 28, 1969.3, 921.31, 0.0, 0.0, 0.29153, 0.0, 0.0);
    setMode(m, 29, 2158.8, 896.54, 0.0, 0.0, 0.59704, 0.0, 0.0);
    setMode(m, 30, 2278.9, 387.66, 0.0, 0.0, 0.49526, 0.0, 0.0);
    setMode(m, 31, 2491.3, 1739.2, 0.0, 0.0, 0.98089, 0.0, 0.0);
    setMode(m, 32, 2603.0, 886.11, 0.0, 0.0, 1.0711, 0.0, 0.0);
    setMode(m, 33, 2661.0, 836.19, 0.0, 0.0, 0.55956, 0.0, 0.0);
    setMode(m, 34, 2751.3, 1093.7, 0.0, 0.0, 0.29153, 0.0, 0.0);
    setMode(m, 35, 2852.6, 1407.7, 0.0, 0.0, 0.43311, 0.0, 0.0);
    setMode(m, 36, 2900.8, 1008.5, 0.0, 0.0, 0.30309, 0.0, 0.0);
    setMode(m, 37, 3067.7, 1168.0, 0.0, 0.0, 0.43384, 0.0, 0.0);
    setMode(m, 38, 3232.0, 780.64, 0.0, 0.0, 0.30308, 0.0, 0.0);
    setMode(m, 39, 3261.8, 710.99, 0.0, 0.0, 0.29423, 0.0, 0.0);
    setMode(m, 40, 3334.8, 657.85, 0.0, 0.0, 0.9611, 0.0, 0.0);
    setMode(m, 41, 3405.2, 847.85, 0.0, 0.0, 0.29153, 0.0, 0.0);
    setMode(m, 42, 3470.4, 668.42, 0.0, 0.0, 1.1661, 0.0, 0.0);
    setMode(m, 43, 3826.4, 1044.9, 0.0, 0.0, 1.0875, 0.0, 0.0);
    setMode(m, 44, 4012.2, 874.98, 0.0, 0.0, 0.70374, 0.0, 0.0);
    setMode(m, 45, 4222.3, 881.56, 0.0, 0.0, 0.60772, 0.0, 0.0);
    setMode(m, 46, 4536.8, 610.53, 0.0, 0.0, 0.41806, 0.0, 0.0);
    setMode(m, 47, 4848.9, 744.28, 0.0, 0.0, 1.1661, 0.0, 0.0);
    setTurn(m, 0, 1.331);
    setTurn(m, 1, 0.75345);
    setTurn(m, 2, 1.7088);
    setTurn(m, 3, -2.8676);
    setTurn(m, 4, 0.84915);
    setTurn(m, 5, 0.28429);
    setTurn(m, 6, -0.077722);
    setTurn(m, 7, 0.74347);
    setTurn(m, 8, -1.6413);
    setTurn(m, 9, -0.29148);
    setTurn(m, 10, 0.89986);
    setTurn(m, 11, 1.6923);
    setTurn(m, 12, 2.8235);
    setTurn(m, 13, 2.2727);
    setTurn(m, 14, -0.05974);
    setTurn(m, 15, -0.032602);
    setTurn(m, 16, 1.7247);
    setTurn(m, 17, -0.84829);
    setTurn(m, 18, -0.2306);
    setTurn(m, 19, -0.092476);
    setTurn(m, 20, 0.12294);
    setTurn(m, 21, -0.1237);
    setTurn(m, 22, 1.7623);
    setTurn(m, 23, -1.4085);
    setTurn(m, 24, 0.23627);
    setTurn(m, 25, 0.66274);
    setTurn(m, 26, -2.8437);
    setTurn(m, 27, 0.51282);
    setTurn(m, 28, 0.95126);
    setTurn(m, 29, 0.94281);
    setTurn(m, 30, -1.0021);
    setTurn(m, 31, -1.2263);
    setTurn(m, 32, 1.057);
    setTurn(m, 33, -0.63591);
    setTurn(m, 34, -0.059475);
    setTurn(m, 35, -0.36359);
    setTurn(m, 36, 0.37879);
    setTurn(m, 37, 2.1864);
    setTurn(m, 38, -1.4181);
    setTurn(m, 39, -0.24002);
    setTurn(m, 40, -2.1594);
    setTurn(m, 41, -0.51881);
    setTurn(m, 42, 1.8616);
    setTurn(m, 43, -0.27702);
    setTurn(m, 44, -1.533);
    setTurn(m, 45, 0.32811);
    setTurn(m, 46, -0.89354);
    setTurn(m, 47, -0.073879);
    setBand(m, 0, 0, 152.97, 5.5, 14.0, 4000.0);
    setBand(m, 1, 0, 182.63, 5.5, 6.1604, 1596.1);
    setBand(m, 2, 0, 218.04, 5.5, 14.0, 697.35);
    setBand(m, 3, 0, 260.31, 5.5, 14.0, 5000.0);
    setBand(m, 4, 0, 310.78, 5.5, 12.0, 1976.0);
    setBand(m, 5, 0, 371.03, 5.5, 14.0, 1191.1);
    setBand(m, 6, 0, 442.97, 5.5, 12.0, 510.07);
    setBand(m, 7, 0, 528.85, 5.5, 12.0, 728.4);
    setBand(m, 8, 0, 631.39, 5.5, 12.0, 1295.8);
    setBand(m, 9, 1, 753.8, 5.5, 14.0, 5000.0);
    setBand(m, 10, 1, 899.95, 5.5, 12.0, 2178.1);
    setBand(m, 11, 1, 1074.4, 5.5, 12.0, 5000.0);
    setBand(m, 12, 1, 1282.7, 5.5, 12.0, 5000.0);
    setBand(m, 13, 1, 1531.4, 5.5, 12.0, 5000.0);
    setBand(m, 14, 1, 1828.4, 5.5, 45.0, 3119.2);
    setBand(m, 15, 1, 2182.8, 5.5, 12.0, 5000.0);
    setBand(m, 16, 1, 2606.0, 5.5, 12.0, 508.01);
    setBand(m, 17, 1, 3111.3, 5.5, 14.0, 5000.0);
    setBand(m, 18, 1, 3714.5, 5.5, 12.0, 279.37);
    setBand(m, 19, 1, 4434.7, 5.5, 12.0, 502.04);
    setBand(m, 20, 2, 5294.5, 5.5, 14.0, 461.71);
    setBand(m, 21, 2, 6321.0, 5.5, 14.0, 406.03);
    setBand(m, 22, 2, 7546.5, 5.5, 18.816, 421.35);
    setBand(m, 23, 2, 9009.6, 5.5, 16.391, 353.35);
    setBand(m, 24, 2, 10756.0, 5.5, 14.0, 300.72);
    setBand(m, 25, 2, 12842.0, 5.5, 14.0, 174.01);
    setBand(m, 26, 2, 15332.0, 5.5, 45.0, 270.37);
    setBand(m, 27, 2, 18304.0, 5.5, 14.0, 178.84);
    setSheet(m, 1400, 5.0, 0.26, 110);
    setSheetBand(m, 0, 2083.7, 3.5);
    setSheetBand(m, 1, 669.45, 3.5);
    setSheetBand(m, 2, 308.4, 3.422);
    setSheetBand(m, 3, 1980.4, 1.6467);
    setSheetBand(m, 4, 520.4, 3.2056);
    setSheetBand(m, 5, 505.21, -1.8139);
    setSheetBand(m, 6, 296.22, -2.1622);
    setSheetBand(m, 7, 400.28, 1.1461);
    setSheetBand(m, 8, 619.79, 3.5);
    setSheetBand(m, 9, 5000.0, 3.5);
    setSheetBand(m, 10, 604.95, 0.70066);
    setSheetBand(m, 11, 1312.1, 3.4039);
    setSheetBand(m, 12, 5000.0, 3.5);
    setSheetBand(m, 13, 4771.7, 3.5);
    setSheetBand(m, 14, 834.86, 3.0127);
    setSheetBand(m, 15, 5000.0, 3.5);
    setSheetBand(m, 16, 353.31, 3.5);
    setSheetBand(m, 17, 1298.3, 3.5);
    setSheetBand(m, 18, 233.7, 3.5);
    setSheetBand(m, 19, 330.04, 3.5);
    setSheetBand(m, 20, 294.9, 3.5);
    setSheetBand(m, 21, 246.54, 3.5);
    setSheetBand(m, 22, 245.85, 3.5);
    setSheetBand(m, 23, 223.01, 3.5);
    setSheetBand(m, 24, 192.25, 3.5);
    setSheetBand(m, 25, 111.92, 3.5);
    setSheetBand(m, 26, 145.7, 3.5);
    setSheetBand(m, 27, 98.364, 3.2002);
}

void fittedStroke24(Kit& k) {
    Recipe& r = k.recipe[24];
    setRecipe(r, 9, 3, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 16.0, -4.8497, -12.0, 0.10259, 0.0, 40.0, 74.953, 8.645);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-51.539, -36.988, -35.892, -58.783, -33.293, -43.443, -49.377, -46.809,
                  -43.411, -33.057, -43.414, -33.44,  -45.714, -59.895, -51.585, -53.086,
                  -30.615, -40.967, -37.542, -35.467, -40.043, -50.756, -60.27,  -61.317,
                  -61.249, -56.254, -57.807, -55.814, -56.242, -48.993, -35.218, -36.649,
                  -35.35,  -40.013, -52.242, -48.576, -42.939, -58.682, -42.406, -44.132,
                  -45.616, -30.014, -48.076, -57.607, -52.37,  -44.116, -42.87,  -38.716};
        l.fast = {-103.13, -95.397, -29.911, -25.154, -22.393, -89.276, -98.67,
                  -111.09, -19.737, -22.098, -29.53,  -106.05, -34.858, -105.73,
                  -114.98, -106.7,  -27.858, -104.95, -22.602, -59.3,   -21.895,
                  -92.634, -16.167, -11.272, -16.987, -15.994, -19.41,  -24.475};
        l.slow = {-55.314, -102.23, -56.657, -55.894, -52.432, -42.125, -46.022,
                  -43.133, -32.603, -63.616, -36.767, -68.541, -47.918, -42.509,
                  -60.212, -49.491, -57.316, -52.198, -45.16,  -42.723, -34.56,
                  -34.922, -33.43,  -32.903, -32.615, -34.841, -93.694, -88.646};
        l.turb = {-70.051, -115.12, -69.554, -70.105, -65.315, -52.145, -59.397,
                  -54.37,  -43.495, -74.237, -50.412, -82.882, -62.312, -57.2,
                  -65.678, -63.711, -71.364, -66.365, -54.617, -44.416, -48.166,
                  -36.9,   -46.466, -43.212, -43.145, -37.526, -86.085, -81.614};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 56.0, -6.6729, -12.0, 0.10259, 0.0, 40.0, 74.986, 6.2444);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-60.211, -30.009, -33.81,  -52.088, -34.482, -43.493, -49.553, -44.925,
                  -44.484, -28.796, -35.5,   -34.341, -44.516, -49.478, -51.641, -45.687,
                  -32.164, -40.921, -36.219, -39.988, -39.868, -45.759, -57.385, -67.857,
                  -49.528, -52.609, -60.898, -42.096, -57.417, -43.639, -37.729, -38.373,
                  -38.721, -35.944, -43.947, -50.47,  -50.643, -52.173, -34.668, -31.256,
                  -56.156, -28.898, -34.563, -55.097, -51.166, -38.77,  -34.692, -36.788};
        l.fast = {-43.824, -86.379, -30.01,  -29.883, -29.416, -36.302, -34.559,
                  -81.813, -21.953, -17.993, -24.954, -101.93, -92.919, -31.71,
                  -90.505, -89.454, -19.741, -99.272, -16.057, -76.759, -20.096,
                  -91.155, -15.618, -12.275, -13.705, -13.005, -19.406, -21.525};
        l.slow = {-64.2,   -100.84, -62.815, -63.171, -65.905, -39.782, -39.466,
                  -44.545, -33.456, -63.834, -37.242, -64.087, -42.639, -41.318,
                  -45.658, -43.807, -53.058, -50.617, -57.275, -42.008, -39.137,
                  -31.104, -32.651, -29.59,  -29.465, -32.918, -91.427, -95.752};
        l.turb = {-79.017, -114.88, -75.712, -77.383, -76.574, -46.676, -52.842,
                  -52.097, -37.784, -65.946, -43.513, -67.876, -51.853, -54.028,
                  -52.65,  -58.027, -67.107, -62.122, -69.779, -41.341, -42.934,
                  -35.09,  -36.553, -33.48,  -32.513, -35.086, -83.817, -88.205};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 140.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0,   4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.7, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 104.0, -6.3102, -12.0, 0.10259, 0.0, 40.0, 33.174, 8.7164);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-54.385, -28.197, -31.369, -47.177, -32.101, -50.702, -38.722, -41.287,
                  -47.518, -30.826, -31.399, -32.438, -42.026, -43.814, -43.907, -43.643,
                  -26.462, -40.381, -38.596, -40.74,  -47.863, -45.533, -50.287, -50.066,
                  -43.012, -43.588, -52.088, -40.653, -45.109, -43.751, -30.743, -36.759,
                  -36.836, -39.04,  -37.223, -43.737, -42.84,  -50.054, -32.208, -31.824,
                  -52.557, -23.027, -41.702, -55.464, -48.512, -41.457, -30.351, -38.839};
        l.fast = {-89.684, -105.98, -30.467, -36.479, -25.174, -91.318, -31.491,
                  -78.901, -23.381, -20.147, -24.624, -61.66,  -99.283, -27.972,
                  -112.61, -106.41, -20.032, -102.91, -25.696, -31.112, -19.881,
                  -92.156, -17.639, -13.097, -15.085, -12.65,  -17.096, -18.718};
        l.slow = {-68.679, -110.5,  -74.155, -53.402, -48.917, -33.67,  -31.985,
                  -39.439, -32.19,  -53.687, -38.048, -56.846, -48.166, -41.108,
                  -37.153, -43.209, -43.15,  -42.609, -36.282, -39.179, -36.702,
                  -31.979, -33.015, -31.57,  -30.839, -31.592, -90.288, -95.192};
        l.turb = {-83.496, -124.55, -87.052, -67.614, -62.61,  -47.381, -42.427,
                  -45.973, -36.48,  -55.94,  -40.667, -61.055, -53.861, -49.872,
                  -42.215, -57.513, -52.132, -46.257, -39.988, -37.787, -35.841,
                  -33.8,   -34.165, -31.547, -31.547, -33.399, -83.918, -88.074};
        l.bloomMs = {4.0,   4.0,   4.0, 4.0, 140.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     140.0, 140.0, 4.0, 4.0, 4.0,   4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.9, 0.3, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedStroke25(Kit& k) {
    Recipe& r = k.recipe[25];
    setRecipe(r, 9, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 96.0, -1.9454, -12.0, 0.10259, 0.0, 40.0, 13.717, 168.39);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-70.677, -35.915, -33.626, -51.895, -43.138, -51.205, -68.993, -62.877,
                  -71.77,  -41.781, -35.635, -28.61,  -47.229, -58.712, -68.217, -41.709,
                  -38.529, -34.191, -28.899, -62.687, -45.861, -55.684, -51.691, -56.993,
                  -39.412, -42.642, -39.618, -37.7,   -45.175, -48.506, -20.836, -42.55,
                  -38.831, -31.388, -34.063, -31.73,  -39.499, -43.475, -41.626, -23.217,
                  -32.164, -36.524, -37.631, -46.588, -30.668, -35.213, -29.314, -33.999};
        l.fast = {-120.0,  -120.0,  -109.63, -33.624, -13.005, -41.053, -57.92,
                  -83.909, -12.463, -74.409, -29.724, -98.115, -57.814, -98.724,
                  -23.691, -20.756, -100.43, -18.606, -83.832, -16.494, -22.977,
                  -26.488, -26.0,   -16.857, -20.203, -17.98,  -23.303, -26.174};
        l.slow = {-76.115, -121.35, -87.69,  -54.685, -44.04,  -49.12,  -33.458,
                  -43.209, -39.412, -74.165, -45.898, -63.686, -52.216, -37.558,
                  -48.418, -40.722, -48.551, -43.903, -43.951, -40.837, -39.03,
                  -34.17,  -35.097, -33.195, -34.25,  -35.425, -90.333, -88.603};
        l.turb = {-90.932, -123.39, -101.14, -68.897, -57.415, -62.83,  -46.834,
                  -56.937, -53.485, -88.191, -59.543, -71.241, -60.165, -46.876,
                  -53.922, -54.942, -53.33,  -48.47,  -48.597, -45.072, -43.037,
                  -37.729, -38.534, -36.68,  -37.465, -38.381, -93.226, -91.56};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedStroke26(Kit& k) {
    Recipe& r = k.recipe[26];
    setRecipe(r, 9, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -7.6909, -16.0, 0.10259, 0.0, 40.0, 17.986, 10.618);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-15.966, -14.423, -13.013, -18.786, -20.604, -38.475, -29.647, -32.867,
                  -43.114, -13.642, -20.719, -20.472, -24.596, -26.134, -33.072, -23.59,
                  -13.578, -20.251, -34.634, -30.324, -27.716, -31.183, -35.128, -27.656,
                  -28.144, -29.674, -25.334, -25.401, -31.016, -34.597, -18.999, -31.14,
                  -26.746, -25.023, -25.162, -21.468, -27.224, -21.912, -18.923, -19.924,
                  -26.886, -15.155, -26.423, -33.203, -28.27,  -26.295, -22.017, -28.289};
        l.fast = {-105.75, -98.494, -98.87,  -95.882, -120.0,  -62.743, -35.855,
                  -76.864, -14.384, -97.032, -120.0,  -120.0,  -120.0,  -120.0,
                  -27.427, -120.0,  -120.0,  -15.227, -120.0,  -69.243, -29.368,
                  -120.0,  -72.458, -21.457, -86.803, -18.564, -17.954, -20.845};
        l.slow = {-42.157, -89.141, -19.046, -25.856, -31.233, -15.773, -9.006,
                  -21.595, -17.559, -32.772, -21.04,  -36.658, -25.737, -31.926,
                  -22.188, -24.455, -22.024, -18.208, -20.764, -19.931, -18.913,
                  -23.737, -23.66,  -21.188, -21.957, -19.845, -35.563, -46.243};
        l.turb = {-56.974, -92.856, -22.404, -30.648, -35.061, -18.131, -9.8461,
                  -21.902, -16.543, -31.342, -20.638, -37.547, -25.827, -33.836,
                  -23.488, -28.606, -22.432, -18.506, -21.438, -16.648, -16.7,
                  -22.288, -21.268, -19.528, -21.119, -18.275, -29.707, -40.458};
        l.bloomMs = {4.0,   4.0,    140.0,  4.0,   140.0, 4.0,   4.0,   4.0,   140.0, 27.815,
                     140.0, 4.0,    101.33, 140.0, 140.0, 140.0, 140.0, 140.0, 140.0, 140.0,
                     140.0, 20.133, 4.0,    4.0,   4.0,   4.0,   4.0,   4.0};
        l.beta = {0.0, 0.0, 0.7, 0.0, 0.3, 0.0, 0.0, 0.5, 0.3, 0.9, 0.5, 0.0, 0.3, 0.7,
                  0.9, 0.9, 0.9, 0.9, 0.3, 0.5, 0.3, 0.3, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -6.1483, -16.0, 0.10259, 0.0, 40.0, 0.24632, 29.984);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-20.897, -18.577, -20.683, -26.902, -17.268, -28.38,  -30.523, -29.15,
                  -26.571, -20.676, -24.603, -20.122, -27.647, -33.479, -32.41,  -24.615,
                  -14.231, -24.863, -27.016, -29.85,  -27.893, -30.48,  -31.169, -25.911,
                  -22.297, -26.182, -26.041, -25.881, -26.752, -29.91,  -17.343, -28.585,
                  -28.71,  -17.734, -24.012, -21.792, -20.668, -25.403, -16.398, -15.556,
                  -26.946, -18.005, -20.109, -33.542, -20.484, -24.716, -16.548, -26.728};
        l.fast = {-120.0,  -117.03, -120.0,  -105.67, -120.0,  -77.103, -17.305,
                  -69.194, -120.0,  -70.106, -23.326, -19.472, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -24.19,
                  -103.9,  -18.875, -21.41,  -66.362, -17.781, -18.528, -21.721};
        l.slow = {-45.145, -86.346, -32.424, -30.353, -50.445, -26.967, -15.489,
                  -28.373, -24.42,  -40.199, -26.991, -39.33,  -39.476, -34.838,
                  -32.961, -25.564, -24.893, -19.699, -18.222, -15.195, -15.847,
                  -20.717, -23.737, -28.36,  -31.137, -28.907, -37.553, -46.751};
        l.turb = {-46.504, -86.915, -32.424, -32.135, -51.274, -25.425, -13.264,
                  -25.991, -21.708, -36.607, -23.819, -37.712, -37.099, -32.885,
                  -30.767, -24.999, -23.298, -17.906, -17.026, -12.082, -9.8523,
                  -16.643, -18.301, -21.412, -24.187, -21.615, -31.23,  -39.375};
        l.bloomMs = {4.0,   4.0,   4.0,   4.0,    4.0, 4.0,   4.0,    4.0,    4.0,    140.0,
                     4.0,   4.0,   4.0,   5.5262, 4.0, 140.0, 10.548, 53.091, 7.6348, 140.0,
                     140.0, 140.0, 140.0, 4.0,    4.0, 4.0,   4.0,    4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.0, 0.0, 0.0, 0.7,
                  0.0, 0.5, 0.9, 0.9, 0.9, 0.7, 0.9, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedPiece10(Kit& k) {
    Model& m = k.model[10];
    setPiece(m, 5, 28, 0.0, -19.674, 0.0, 1.5, 0.0, 3.0, 66.729, -40.0);
    setPart(m, 0, 11.386, -0.77042, 0.62999, 55.667);
    setPart(m, 1, 7.404, -3.3818, -0.49728, 59.333);
    setPart(m, 2, -1.4911, 0.19243, 0.43738, 168.67);
    setTip(m, 6954.6, 1.2321, 1.0308);
    setMode(m, 0, 150.04, 59.955, 0.0, 0.0, 0.86957, 0.0, 0.0);
    setMode(m, 1, 165.54, 1877.5, 0.0, 0.0, 0.73854, 0.0, 0.0);
    setMode(m, 2, 196.43, 2425.6, 0.0, 0.0, 0.6845, 0.0, 0.0);
    setMode(m, 3, 273.59, 1238.0, 0.0, 0.0, 0.6845, 0.0, 0.0);
    setMode(m, 4, 452.49, 972.53, 0.0, 0.0, 0.6845, 0.0, 0.0);
    setTurn(m, 0, -1.3253);
    setTurn(m, 1, -0.96109);
    setTurn(m, 2, 0.72987);
    setTurn(m, 3, -2.2502);
    setTurn(m, 4, 1.385);
    setBand(m, 0, 0, 152.97, 5.5, 14.0, 294.31);
    setBand(m, 1, 0, 182.63, 5.5, 14.0, 168.05);
    setBand(m, 2, 0, 218.04, 5.5, 14.0, 538.56);
    setBand(m, 3, 0, 260.31, 5.5, 27.159, 429.1);
    setBand(m, 4, 0, 310.78, 5.5, 12.0, 657.04);
    setBand(m, 5, 0, 371.03, 5.5, 12.0, 650.6);
    setBand(m, 6, 0, 442.97, 5.5, 12.0, 223.25);
    setBand(m, 7, 0, 528.85, 5.5, 12.0, 592.6);
    setBand(m, 8, 0, 631.39, 5.5, 12.0, 1054.7);
    setBand(m, 9, 1, 753.8, 5.5, 12.0, 668.58);
    setBand(m, 10, 1, 899.95, 5.5, 12.0, 1022.3);
    setBand(m, 11, 1, 1074.4, 5.5, 12.0, 763.07);
    setBand(m, 12, 1, 1282.7, 5.5, 12.0, 1098.9);
    setBand(m, 13, 1, 1531.4, 5.5, 12.0, 571.39);
    setBand(m, 14, 1, 1828.4, 5.5, 12.0, 917.46);
    setBand(m, 15, 1, 2182.8, 5.5, 12.0, 2122.9);
    setBand(m, 16, 1, 2606.0, 5.5, 12.0, 1060.2);
    setBand(m, 17, 1, 3111.3, 5.5, 14.0, 925.87);
    setBand(m, 18, 1, 3714.5, 5.5, 12.0, 807.31);
    setBand(m, 19, 1, 4434.7, 5.5, 12.0, 721.89);
    setBand(m, 20, 2, 5294.5, 5.5, 12.0, 831.33);
    setBand(m, 21, 2, 6321.0, 5.5, 12.0, 838.02);
    setBand(m, 22, 2, 7546.5, 5.5, 14.0, 819.78);
    setBand(m, 23, 2, 9009.6, 5.5, 14.0, 659.73);
    setBand(m, 24, 2, 10756.0, 5.5, 45.0, 592.93);
    setBand(m, 25, 2, 12842.0, 5.5, 12.0, 911.95);
    setBand(m, 26, 2, 15332.0, 5.5, 12.0, 620.28);
    setBand(m, 27, 2, 18304.0, 5.5, 11.907, 426.84);
    setSheet(m, 1400, 3.6, 0.26, 111);
    setSheetBand(m, 0, 161.66, 0.16087);
    setSheetBand(m, 1, 60.204, -2.7638);
    setSheetBand(m, 2, 200.56, -0.73439);
    setSheetBand(m, 3, 280.08, 2.9604);
    setSheetBand(m, 4, 181.67, 3.5);
    setSheetBand(m, 5, 377.88, 3.5);
    setSheetBand(m, 6, 133.59, 3.5);
    setSheetBand(m, 7, 350.98, 0.85976);
    setSheetBand(m, 8, 395.08, -3.5);
    setSheetBand(m, 9, 366.52, -3.5);
    setSheetBand(m, 10, 483.19, 2.1636);
    setSheetBand(m, 11, 327.04, -3.4636);
    setSheetBand(m, 12, 427.65, -2.1295);
    setSheetBand(m, 13, 307.53, -3.5);
    setSheetBand(m, 14, 452.86, 2.8584);
    setSheetBand(m, 15, 773.27, -1.8958);
    setSheetBand(m, 16, 468.04, -1.7616);
    setSheetBand(m, 17, 440.33, 1.0361);
    setSheetBand(m, 18, 426.15, -2.0134);
    setSheetBand(m, 19, 383.61, -0.0061409);
    setSheetBand(m, 20, 409.21, -0.45772);
    setSheetBand(m, 21, 396.52, 1.5291);
    setSheetBand(m, 22, 378.04, -0.026064);
    setSheetBand(m, 23, 352.62, 0.18456);
    setSheetBand(m, 24, 282.16, 2.0871);
    setSheetBand(m, 25, 365.22, -1.0494);
    setSheetBand(m, 26, 165.9, -1.7273);
    setSheetBand(m, 27, 116.14, -2.5318);
}

void fittedStroke27(Kit& k) {
    Recipe& r = k.recipe[27];
    setRecipe(r, 10, 2, 0, 0.95);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -8.2879, -19.0, 0.17006, 0.0, 40.0, 9.1693, 73.104);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-44.974, -43.174, -52.88, -25.887, -10.181, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0, -120.0,  -120.0,  -120.0, -120.0};
        l.fast = {-108.03, -25.839, -20.25,  -84.214, -14.118, -9.6336, -9.0666,
                  -4.6417, -46.6,   -83.784, -89.034, -120.0,  -85.576, -107.37,
                  -120.0,  -102.64, -25.304, -17.801, -95.751, -62.529, -120.0,
                  -120.0,  -120.0,  -16.95,  -21.095, -24.184, -18.086, -23.36};
        l.slow = {-44.005, -43.345, -72.119, -36.757, -51.905, -17.511, -8.588,
                  -21.736, -26.823, -32.955, -29.793, -36.347, -29.479, -32.699,
                  -23.88,  -28.131, -18.801, -20.445, -30.972, -20.868, -24.963,
                  -27.266, -24.354, -26.043, -27.23,  -38.858, -38.712, -50.043};
        l.turb = {-55.874, -55.214, -83.988, -50.346, -53.898, -18.594, -8.1663,
                  -22.356, -27.33,  -29.479, -26.065, -33.813, -28.256, -32.746,
                  -26.943, -26.876, -22.271, -24.377, -29.119, -17.628, -22.084,
                  -24.243, -23.397, -22.44,  -24.131, -36.13,  -37.517, -46.259};
        l.bloomMs = {4.0,   4.0,   4.0, 4.0,   4.0,   4.0,   140.0, 4.0,   4.0, 4.0,
                     140.0, 140.0, 4.0, 140.0, 140.0, 140.0, 140.0, 140.0, 4.0, 140.0,
                     4.0,   140.0, 4.0, 4.0,   4.0,   4.0,   4.0,   4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0, 0.7, 0.3, 0.0, 0.5,
                  0.5, 0.9, 0.5, 0.7, 0.0, 0.5, 0.0, 0.3, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -8.0981, -12.0, 0.17006, 0.0, 40.0, 1.7605, 116.08);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-40.133, -43.939, -63.139, -33.884, -16.408, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0, -120.0};
        l.fast = {-113.29,  -99.478, -70.372, -103.05, -84.49,  -8.4282, -17.492,
                  -0.48013, -7.3409, -18.171, -87.446, -91.175, -88.906, -120.0,
                  -120.0,   -120.0,  -87.22,  -85.701, -120.0,  -120.0,  -120.0,
                  -120.0,   -86.446, -19.892, -23.001, -120.0,  -24.33,  -26.109};
        l.slow = {-51.895, -47.826, -54.625, -43.064, -51.842, -26.443, -17.714,
                  -28.759, -32.203, -38.18,  -37.417, -42.156, -35.853, -37.937,
                  -28.949, -33.577, -22.266, -22.066, -21.783, -17.41,  -21.558,
                  -24.12,  -23.255, -23.194, -22.403, -35.741, -38.059, -45.692};
        l.turb = {-63.764, -59.696, -66.494, -55.398, -47.405, -23.473, -13.232,
                  -25.993, -29.256, -34.584, -31.989, -35.93,  -30.781, -34.482,
                  -27.36,  -31.006, -23.016, -25.862, -22.037, -14.126, -17.198,
                  -18.946, -17.177, -16.84,  -17.98,  -28.739, -29.981, -38.287};
        l.bloomMs = {4.0,   4.0,   4.0,   4.0,    4.0,   4.0,    4.0, 4.0,    4.0, 4.0,
                     4.0,   4.0,   4.0,   4.0,    4.0,   20.133, 4.0, 53.091, 4.0, 101.33,
                     140.0, 140.0, 140.0, 101.33, 140.0, 4.0,    4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.7, 0.0, 0.9, 0.0, 0.3, 0.5, 0.7, 0.9, 0.9, 0.9, 0.0, 0.0, 0.0};
    }
}

void fittedPiece11(Kit& k) {
    Model& m = k.model[11];
    setPiece(m, 9, 28, 0.0, 2.0, -0.15, 0.25, 0.0, 3.0, 93.875, -40.0);
    setPart(m, 0, 1.5, 1.5, 0.25, 18.333);
    setPart(m, 1, 0.0, -0.5, 0.15, 47.0);
    setPart(m, 2, -0.5, -0.5, 0.05, 96.0);
    setTip(m, 5946.3, 1.0666, 5.543);
    setMode(m, 0, 150.82, 1098.6, 0.0, 0.0, 1.9381, 0.0, 0.0);
    setMode(m, 1, 179.94, 815.13, 0.0, 0.0, 1.553, 0.0, 0.0);
    setMode(m, 2, 202.06, 1031.4, 0.0, 0.0, 1.9381, 0.0, 0.0);
    setMode(m, 3, 252.36, 1916.2, 0.0, 0.0, 0.48453, 0.0, 0.0);
    setMode(m, 4, 342.85, 654.52, 0.0, 0.0, 1.3088, 0.0, 0.0);
    setMode(m, 5, 391.41, 595.42, 0.0, 0.0, 0.67751, 0.0, 0.0);
    setMode(m, 6, 782.19, 1128.2, 0.0, 0.0, 0.9402, 0.0, 0.0);
    setMode(m, 7, 844.15, 823.22, 0.0, 0.0, 0.64976, 0.0, 0.0);
    setMode(m, 8, 916.93, 832.28, 0.0, 0.0, 0.79502, 0.0, 0.0);
    setTurn(m, 0, 1.5959);
    setTurn(m, 1, -0.70923);
    setTurn(m, 2, -1.6966);
    setTurn(m, 3, -2.9742);
    setTurn(m, 4, -2.0057);
    setTurn(m, 5, -1.133);
    setTurn(m, 6, 1.4426);
    setTurn(m, 7, -1.3964);
    setTurn(m, 8, -1.4582);
    setBand(m, 0, 0, 152.97, 5.5, 12.0, 455.05);
    setBand(m, 1, 0, 182.63, 5.5, 14.0, 199.31);
    setBand(m, 2, 0, 218.04, 5.5, 14.0, 791.09);
    setBand(m, 3, 0, 260.31, 5.5, 12.0, 278.06);
    setBand(m, 4, 0, 310.78, 5.5, 12.0, 846.62);
    setBand(m, 5, 0, 371.03, 5.5, 12.0, 223.87);
    setBand(m, 6, 0, 442.97, 5.5, 12.0, 507.69);
    setBand(m, 7, 0, 528.85, 5.5, 12.0, 1394.6);
    setBand(m, 8, 0, 631.39, 5.5, 12.0, 415.06);
    setBand(m, 9, 1, 753.8, 5.5, 12.0, 606.96);
    setBand(m, 10, 1, 899.95, 5.5, 12.0, 416.14);
    setBand(m, 11, 1, 1074.4, 5.5, 12.0, 2101.1);
    setBand(m, 12, 1, 1282.7, 5.5, 12.0, 1153.6);
    setBand(m, 13, 1, 1531.4, 5.5, 12.0, 749.96);
    setBand(m, 14, 1, 1828.4, 5.5, 12.0, 910.84);
    setBand(m, 15, 1, 2182.8, 5.5, 12.0, 886.67);
    setBand(m, 16, 1, 2606.0, 5.5, 14.0, 1173.2);
    setBand(m, 17, 1, 3111.3, 5.5, 12.0, 813.06);
    setBand(m, 18, 1, 3714.5, 5.5, 12.0, 770.39);
    setBand(m, 19, 1, 4434.7, 5.5, 12.0, 2057.9);
    setBand(m, 20, 2, 5294.5, 5.5, 14.0, 1106.4);
    setBand(m, 21, 2, 6321.0, 5.5, 45.0, 768.97);
    setBand(m, 22, 2, 7546.5, 5.5, 12.0, 2377.4);
    setBand(m, 23, 2, 9009.6, 5.5, 12.0, 713.99);
    setBand(m, 24, 2, 10756.0, 5.5, 12.0, 1128.3);
    setBand(m, 25, 2, 12842.0, 5.5, 12.0, 717.01);
    setBand(m, 26, 2, 15332.0, 5.5, 14.0, 508.73);
    setBand(m, 27, 2, 18304.0, 5.5, 45.0, 203.62);
    setSheet(m, 1400, 3.6, 0.26, 112);
    setSheetBand(m, 0, 338.38, -3.5);
    setSheetBand(m, 1, 109.62, -3.5);
    setSheetBand(m, 2, 267.87, -3.5);
    setSheetBand(m, 3, 211.8, -3.5);
    setSheetBand(m, 4, 416.43, -3.3987);
    setSheetBand(m, 5, 167.78, 1.9235);
    setSheetBand(m, 6, 271.21, -3.5);
    setSheetBand(m, 7, 520.04, -3.5);
    setSheetBand(m, 8, 273.53, -1.4575);
    setSheetBand(m, 9, 344.04, 0.20363);
    setSheetBand(m, 10, 254.19, -1.7455);
    setSheetBand(m, 11, 588.6, -1.7222);
    setSheetBand(m, 12, 392.12, -2.8055);
    setSheetBand(m, 13, 392.84, -1.3059);
    setSheetBand(m, 14, 442.98, 2.5867);
    setSheetBand(m, 15, 391.76, 1.4687);
    setSheetBand(m, 16, 514.36, 0.2823);
    setSheetBand(m, 17, 382.97, 0.3561);
    setSheetBand(m, 18, 402.06, -0.28736);
    setSheetBand(m, 19, 457.59, 0.5754);
    setSheetBand(m, 20, 390.25, 0.064837);
    setSheetBand(m, 21, 367.26, -1.5809);
    setSheetBand(m, 22, 463.77, -0.050206);
    setSheetBand(m, 23, 293.42, -0.49742);
    setSheetBand(m, 24, 382.64, 1.0289);
    setSheetBand(m, 25, 284.45, 1.7205);
    setSheetBand(m, 26, 165.33, 0.87058);
    setSheetBand(m, 27, 107.98, 1.8841);
}

void fittedStroke28(Kit& k) {
    Recipe& r = k.recipe[28];
    setRecipe(r, 11, 2, 0, 0.95);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -2.9068, -18.0, 0.35, 0.0, 40.0, 45.506, 16.722);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-50.878, -59.366, -62.093, -28.874, -17.286, -24.508, -29.73,
                  -36.133, -32.483, -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.fast = {-115.59, -107.66, -93.999, -44.566, -5.2761, -83.397, -10.653,
                  -82.675, -120.0,  -120.0,  -112.46, -120.0,  -120.0,  -96.215,
                  -120.0,  -108.4,  -97.052, -24.405, -59.501, -29.355, -29.154,
                  -120.0,  -29.393, -22.597, -29.158, -33.34,  -24.544, -33.924};
        l.slow = {-44.386, -68.47,  -48.172, -46.384, -26.522, -16.635, -21.719,
                  -32.953, -26.089, -36.771, -37.146, -31.963, -33.708, -23.878,
                  -27.662, -27.659, -41.577, -20.019, -26.331, -27.555, -30.227,
                  -31.316, -32.875, -31.444, -39.409, -42.098, -48.133, -96.777};
        l.turb = {-50.764, -71.465, -49.494, -46.371, -26.311, -16.475, -21.961,
                  -33.589, -27.794, -38.345, -32.893, -32.625, -38.43,  -27.817,
                  -31.476, -27.999, -39.672, -24.764, -26.158, -28.029, -28.915,
                  -29.528, -29.925, -28.545, -35.377, -39.386, -45.312, -92.866};
        l.bloomMs = {4.0,   4.0,   4.0,   4.0,   4.0,   4.0,   140.0, 4.0,   140.0, 140.0,
                     140.0, 4.0,   140.0, 140.0, 140.0, 140.0, 4.0,   140.0, 140.0, 140.0,
                     140.0, 140.0, 140.0, 4.0,   4.0,   4.0,   4.0,   4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.0, 0.3, 0.7, 0.9, 0.0, 0.3, 0.5,
                  0.7, 0.9, 0.0, 0.9, 0.9, 0.7, 0.5, 0.3, 0.3, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -5.1422, -17.0, 0.35, 0.0, 40.0, 10.253, 54.106);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-44.684, -58.589, -61.369, -31.029, -19.702, -21.53, -30.141,
                  -31.683, -36.105, -120.0,  -120.0,  -120.0,  -120.0, -120.0};
        l.fast = {-120.0,  -112.64, -114.22, -78.915, -11.032, -6.5133, -5.6823,
                  -69.166, -88.112, -91.357, -91.965, -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -109.57, -19.146, -91.928, -120.0,  -35.292,
                  -100.86, -87.627, -20.388, -25.856, -39.984, -21.115, -28.381};
        l.slow = {-38.112, -97.126, -50.785, -52.698, -29.63,  -19.133, -23.054,
                  -34.881, -27.243, -43.037, -40.861, -34.845, -35.17,  -24.313,
                  -26.818, -26.234, -32.978, -16.264, -19.659, -23.32,  -22.897,
                  -21.494, -26.557, -23.999, -31.838, -37.186, -38.907, -69.144};
        l.turb = {-43.663, -97.378, -46.614, -49.011, -25.179, -14.574, -18.325,
                  -30.774, -26.124, -41.275, -34.898, -32.097, -34.122, -25.936,
                  -28.754, -24.747, -30.682, -17.66,  -18.624, -20.754, -18.516,
                  -19.458, -21.206, -17.665, -24.954, -29.828, -33.42,  -65.65};
        l.bloomMs = {4.0,   4.0,    4.0,   4.0,   4.0,   4.0,    4.0,    4.0,    4.0,    4.0,
                     4.0,   4.0,    4.0,   4.0,   4.0,   73.348, 20.133, 73.348, 73.348, 140.0,
                     140.0, 101.33, 140.0, 140.0, 140.0, 4.0,    4.0,    4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.7, 0.5, 0.9, 0.7, 0.3, 0.9, 0.9, 0.3, 0.7, 0.3, 0.0, 0.0, 0.0};
    }
}

void fittedPiece12(Kit& k) {
    Model& m = k.model[12];
    setPiece(m, 6, 28, 0.0, 42.507, -0.739, 0.846, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, -4.6311, -6.0185, -0.44325, 28.333);
    setPart(m, 1, 1.3452, 8.1661, -0.11022, 50.0);
    setPart(m, 2, 5.839, 4.0032, 0.19881, 143.33);
    setTip(m, 5878.4, 0.36464, 5.424);
    setMode(m, 0, 163.39, 789.54, 0.0, 0.0, 0.96993, 0.0, 0.0);
    setMode(m, 1, 212.6, 466.64, 0.0, 0.0, 0.26257, 0.0, 0.0);
    setMode(m, 2, 231.68, 664.39, 0.0, 0.0, 0.77445, 0.0, 0.0);
    setMode(m, 3, 260.37, 1055.5, 0.0, 0.0, 0.95574, 0.0, 0.0);
    setMode(m, 4, 494.27, 545.03, 0.0, 0.0, 0.96993, 0.0, 0.0);
    setMode(m, 5, 869.9, 642.53, 0.0, 0.0, 0.61451, 0.0, 0.0);
    setTurn(m, 0, 1.0322);
    setTurn(m, 1, -0.65794);
    setTurn(m, 2, 1.6429);
    setTurn(m, 3, 0.32344);
    setTurn(m, 4, 1.5831);
    setTurn(m, 5, 0.92511);
    setBand(m, 0, 0, 152.97, 5.5, 14.0, 454.37);
    setBand(m, 1, 0, 182.63, 5.5, 14.0, 278.99);
    setBand(m, 2, 0, 218.04, 5.5, 14.0, 543.41);
    setBand(m, 3, 0, 260.31, 5.5, 14.0, 1294.7);
    setBand(m, 4, 0, 310.78, 5.5, 12.0, 533.4);
    setBand(m, 5, 0, 371.03, 5.5, 12.0, 545.19);
    setBand(m, 6, 0, 442.97, 5.5, 12.0, 681.5);
    setBand(m, 7, 0, 528.85, 5.5, 14.0, 381.57);
    setBand(m, 8, 0, 631.39, 5.5, 45.0, 701.68);
    setBand(m, 9, 1, 753.8, 5.5, 12.0, 902.27);
    setBand(m, 10, 1, 899.95, 5.5, 14.0, 400.82);
    setBand(m, 11, 1, 1074.4, 5.5, 12.0, 692.83);
    setBand(m, 12, 1, 1282.7, 5.5, 14.0, 748.68);
    setBand(m, 13, 1, 1531.4, 5.5, 12.0, 564.23);
    setBand(m, 14, 1, 1828.4, 5.5, 14.0, 538.06);
    setBand(m, 15, 1, 2182.8, 5.5, 12.0, 504.95);
    setBand(m, 16, 1, 2606.0, 5.5, 12.0, 932.56);
    setBand(m, 17, 1, 3111.3, 5.5, 12.0, 408.05);
    setBand(m, 18, 1, 3714.5, 5.5, 12.0, 528.78);
    setBand(m, 19, 1, 4434.7, 5.5, 12.0, 481.08);
    setBand(m, 20, 2, 5294.5, 5.5, 12.0, 511.04);
    setBand(m, 21, 2, 6321.0, 5.5, 12.0, 431.3);
    setBand(m, 22, 2, 7546.5, 5.5, 12.0, 443.4);
    setBand(m, 23, 2, 9009.6, 5.5, 12.0, 418.55);
    setBand(m, 24, 2, 10756.0, 5.5, 12.0, 337.67);
    setBand(m, 25, 2, 12842.0, 5.5, 12.0, 315.35);
    setBand(m, 26, 2, 15332.0, 5.5, 12.0, 269.14);
    setBand(m, 27, 2, 18304.0, 5.5, 12.0, 206.68);
    setSheet(m, 1400, 3.6, 0.26, 113);
    setSheetBand(m, 0, 300.45, -1.3217);
    setSheetBand(m, 1, 153.45, 2.4714);
    setSheetBand(m, 2, 274.8, 3.4151);
    setSheetBand(m, 3, 595.08, 3.5);
    setSheetBand(m, 4, 289.76, 3.5);
    setSheetBand(m, 5, 277.18, 3.5);
    setSheetBand(m, 6, 328.23, 1.6322);
    setSheetBand(m, 7, 249.66, 2.599);
    setSheetBand(m, 8, 343.71, 2.8463);
    setSheetBand(m, 9, 396.3, 3.3761);
    setSheetBand(m, 10, 233.51, 3.5);
    setSheetBand(m, 11, 335.28, 3.5);
    setSheetBand(m, 12, 398.96, 3.5);
    setSheetBand(m, 13, 327.9, 3.5);
    setSheetBand(m, 14, 316.87, 3.5);
    setSheetBand(m, 15, 311.13, 3.5);
    setSheetBand(m, 16, 379.85, 3.5);
    setSheetBand(m, 17, 236.81, 3.5);
    setSheetBand(m, 18, 259.86, 3.5);
    setSheetBand(m, 19, 272.8, 3.5);
    setSheetBand(m, 20, 255.94, 3.5);
    setSheetBand(m, 21, 232.1, 3.5);
    setSheetBand(m, 22, 232.17, 3.5);
    setSheetBand(m, 23, 221.15, 3.1087);
    setSheetBand(m, 24, 179.41, 3.5);
    setSheetBand(m, 25, 166.11, 3.5);
    setSheetBand(m, 26, 138.12, 3.3672);
    setSheetBand(m, 27, 107.5, 2.997);
}

void fittedStroke29(Kit& k) {
    Recipe& r = k.recipe[29];
    setRecipe(r, 12, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -7.6448, -17.0, 0.13435, 0.0, 40.0, 22.745, 24.105);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-44.793, -51.864, -50.689, -35.465, -19.247, -25.818, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.fast = {-108.08, -118.58, -91.708, -23.162, -20.36,  -28.665, -75.308,
                  -6.2518, -11.176, -120.0,  -15.275, -12.52,  -47.441, -71.935,
                  -101.96, -84.34,  -120.0,  -90.047, -94.666, -77.601, -83.008,
                  -95.063, -120.0,  -87.121, -120.0,  -120.0,  -120.0,  -92.087};
        l.slow = {-47.442, -58.497, -54.531, -51.135, -31.777, -31.668, -27.569,
                  -32.231, -33.333, -33.371, -38.122, -28.251, -31.275, -21.626,
                  -32.72,  -22.336, -26.536, -16.066, -18.343, -14.968, -19.768,
                  -18.835, -21.738, -20.572, -21.039, -23.944, -23.608, -23.751};
        l.turb = {-50.519, -58.919, -50.334, -49.398, -28.246, -27.754, -23.89,
                  -27.443, -28.43,  -27.773, -31.846, -22.532, -28.798, -20.517,
                  -37.929, -21.413, -24.791, -15.518, -14.101, -11.239, -13.445,
                  -13.122, -14.855, -13.691, -13.954, -16.772, -16.024, -16.399};
        l.bloomMs = {4.0,    4.0, 4.0,    4.0,  4.0,   4.0,   4.0,   4.0,   4.0,    4.0,
                     4.0,    4.0, 4.0,    4.0,  4.0,   4.0,   4.0,   4.0,   14.573, 10.548,
                     27.815, 4.0, 38.428, 44.1, 140.0, 140.0, 140.0, 101.33};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.9, 0.9, 0.5, 0.0, 0.9, 0.9, 0.5, 0.5, 0.5, 0.9};
    }
}

void fittedPiece13(Kit& k) {
    Model& m = k.model[13];
    setPiece(m, 12, 28, 0.0, 12.703, -1.775, 0.044, 0.0, 3.0, 100.48, -40.0);
    setPart(m, 0, -5.6445, -10.621, 0.83046, 25.333);
    setPart(m, 1, 1.2019, 6.2079, -0.080042, 50.333);
    setPart(m, 2, 0.77913, 3.54, -0.027511, 167.0);
    setTip(m, 10565.0, 2.3445, 0.42165);
    setMode(m, 0, 190.47, 1021.2, 0.0, 0.0, 1.636, 0.0, 0.0);
    setMode(m, 1, 217.21, 510.24, 0.0, 0.0, 0.55293, 0.0, 0.0);
    setMode(m, 2, 246.76, 956.53, 0.0, 0.0, 1.0661, 0.0, 0.0);
    setMode(m, 3, 261.3, 1019.1, 0.0, 0.0, 1.1983, 0.0, 0.0);
    setMode(m, 4, 347.1, 892.78, 0.0, 0.0, 1.1741, 0.0, 0.0);
    setMode(m, 5, 415.68, 857.83, 0.0, 0.0, 1.636, 0.0, 0.0);
    setMode(m, 6, 460.74, 1797.0, 0.0, 0.0, 1.5473, 0.0, 0.0);
    setMode(m, 7, 497.32, 758.57, 0.0, 0.0, 1.636, 0.0, 0.0);
    setMode(m, 8, 554.79, 367.25, 0.0, 0.0, 1.636, 0.0, 0.0);
    setMode(m, 9, 582.93, 630.59, 0.0, 0.0, 1.636, 0.0, 0.0);
    setMode(m, 10, 855.71, 901.46, 0.0, 0.0, 1.636, 0.0, 0.0);
    setMode(m, 11, 895.71, 528.86, 0.0, 0.0, 0.6961, 0.0, 0.0);
    setTurn(m, 0, -0.92394);
    setTurn(m, 1, 1.8452);
    setTurn(m, 2, 2.461);
    setTurn(m, 3, 2.4786);
    setTurn(m, 4, -1.2845);
    setTurn(m, 5, -0.52093);
    setTurn(m, 6, 0.087686);
    setTurn(m, 7, 0.091242);
    setTurn(m, 8, 0.93671);
    setTurn(m, 9, -0.23391);
    setTurn(m, 10, 0.19404);
    setTurn(m, 11, 1.297);
    setBand(m, 0, 0, 152.97, 5.5, 18.671, 230.84);
    setBand(m, 1, 0, 182.63, 5.5, 14.0, 176.99);
    setBand(m, 2, 0, 218.04, 5.5, 14.0, 583.37);
    setBand(m, 3, 0, 260.31, 5.5, 9.3036, 5000.0);
    setBand(m, 4, 0, 310.78, 5.5, 6.9637, 414.58);
    setBand(m, 5, 0, 371.03, 5.5, 7.5489, 476.9);
    setBand(m, 6, 0, 442.97, 5.5, 11.139, 110.28);
    setBand(m, 7, 0, 528.85, 5.5, 14.831, 272.97);
    setBand(m, 8, 0, 631.39, 5.5, 6.5939, 63.074);
    setBand(m, 9, 1, 753.8, 5.5, 9.3872, 414.9);
    setBand(m, 10, 1, 899.95, 5.5, 25.909, 496.64);
    setBand(m, 11, 1, 1074.4, 5.5, 31.94, 563.41);
    setBand(m, 12, 1, 1282.7, 5.5, 16.839, 634.35);
    setBand(m, 13, 1, 1531.4, 5.5, 45.0, 493.09);
    setBand(m, 14, 1, 1828.4, 5.5, 12.0, 518.63);
    setBand(m, 15, 1, 2182.8, 5.5, 12.0, 466.36);
    setBand(m, 16, 1, 2606.0, 5.5, 12.0, 544.93);
    setBand(m, 17, 1, 3111.3, 5.5, 12.0, 390.44);
    setBand(m, 18, 1, 3714.5, 5.5, 12.0, 443.14);
    setBand(m, 19, 1, 4434.7, 5.5, 12.0, 400.12);
    setBand(m, 20, 2, 5294.5, 5.5, 12.0, 336.3);
    setBand(m, 21, 2, 6321.0, 5.5, 14.0, 314.83);
    setBand(m, 22, 2, 7546.5, 5.5, 14.0, 351.74);
    setBand(m, 23, 2, 9009.6, 5.5, 12.0, 406.68);
    setBand(m, 24, 2, 10756.0, 5.5, 14.0, 426.06);
    setBand(m, 25, 2, 12842.0, 5.5, 14.0, 322.64);
    setBand(m, 26, 2, 15332.0, 5.5, 14.0, 316.26);
    setBand(m, 27, 2, 18304.0, 5.5, 12.0, 236.71);
    setSheet(m, 1400, 3.6, 0.26, 114);
    setSheetBand(m, 0, 155.09, -3.5);
    setSheetBand(m, 1, 125.84, -3.5);
    setSheetBand(m, 2, 360.06, -3.5);
    setSheetBand(m, 3, 4184.2, -1.7645);
    setSheetBand(m, 4, 304.24, -3.5);
    setSheetBand(m, 5, 402.24, -0.55314);
    setSheetBand(m, 6, 74.705, -3.5);
    setSheetBand(m, 7, 222.57, -3.5);
    setSheetBand(m, 8, 49.874, -0.59514);
    setSheetBand(m, 9, 332.6, -3.5);
    setSheetBand(m, 10, 396.75, -2.6698);
    setSheetBand(m, 11, 409.41, 3.3959);
    setSheetBand(m, 12, 494.82, 2.4247);
    setSheetBand(m, 13, 391.51, 1.0822);
    setSheetBand(m, 14, 395.23, 3.5);
    setSheetBand(m, 15, 375.49, 0.15118);
    setSheetBand(m, 16, 424.99, 2.456);
    setSheetBand(m, 17, 340.43, 3.5);
    setSheetBand(m, 18, 354.54, 2.8248);
    setSheetBand(m, 19, 322.07, 0.30925);
    setSheetBand(m, 20, 278.04, 2.8319);
    setSheetBand(m, 21, 254.78, 1.1467);
    setSheetBand(m, 22, 275.45, 0.69338);
    setSheetBand(m, 23, 302.69, -1.1599);
    setSheetBand(m, 24, 290.83, -0.22743);
    setSheetBand(m, 25, 240.18, 1.1648);
    setSheetBand(m, 26, 231.16, -1.3042);
    setSheetBand(m, 27, 178.66, 0.46374);
}

void fittedStroke30(Kit& k) {
    Recipe& r = k.recipe[30];
    setRecipe(r, 13, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -1.9591, -10.0, 0.23026, 0.0, 40.0, 41.899, 67.336);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-54.522, -48.988, -45.901, -47.772, -48.828, -53.006, -55.632,
                  -53.806, -44.626, -52.277, -44.707, -29.42,  -120.0,  -120.0};
        l.fast = {-87.628, -83.258, -41.586, -51.537, -21.052, -14.78,  -14.626,
                  -25.044, -13.136, -91.554, -25.432, -35.061, -16.543, -102.99,
                  -120.0,  -20.944, -31.172, -120.0,  -67.318, -120.0,  -94.433,
                  -92.868, -25.533, -120.0,  -100.63, -108.6,  -37.417, -41.132};
        l.slow = {-114.18, -56.057, -51.29,  -61.427, -90.025, -59.003, -42.905,
                  -52.381, -42.093, -46.914, -38.639, -45.131, -44.947, -41.818,
                  -35.026, -38.61,  -38.267, -34.453, -35.532, -33.853, -35.316,
                  -36.814, -38.078, -38.352, -44.02,  -47.151, -51.412, -56.263};
        l.turb = {-112.35, -52.495, -47.057, -58.611, -86.031, -56.166, -38.402,
                  -47.342, -37.633, -46.326, -31.442, -33.712, -33.799, -34.749,
                  -28.891, -27.372, -27.03,  -23.388, -24.24,  -22.527, -20.844,
                  -22.348, -23.577, -23.523, -28.891, -32.055, -36.259, -41.228};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0,    4.0,    4.0,  4.0,  4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 10.548, 73.348, 44.1, 44.1, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.3, 0.9, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedPiece14(Kit& k) {
    Model& m = k.model[14];
    setPiece(m, 12, 28, 0.0, -15.371, 0.278, 0.031, 0.0, 3.0, 103.94, -40.0);
    setPart(m, 0, 5.3158, -5.9863, 0.62245, 39.333);
    setPart(m, 1, -0.87839, 7.06, -0.2292, 48.667);
    setPart(m, 2, -0.49622, 3.2788, -0.079338, 140.0);
    setTip(m, 8930.7, 2.3805, 0.96635);
    setMode(m, 0, 217.96, 3854.5, 0.0, 0.0, 1.0415, 0.0, 0.0);
    setMode(m, 1, 236.33, 1434.8, 0.0, 0.0, 1.2551, 0.0, 0.0);
    setMode(m, 2, 472.5, 1214.4, 0.0, 0.0, 0.83406, 0.0, 0.0);
    setMode(m, 3, 568.35, 1980.3, 0.0, 0.0, 0.63806, 0.0, 0.0);
    setMode(m, 4, 618.31, 927.14, 0.0, 0.0, 0.63806, 0.0, 0.0);
    setMode(m, 5, 721.61, 1105.0, 0.0, 0.0, 0.63806, 0.0, 0.0);
    setMode(m, 6, 747.03, 683.75, 0.0, 0.0, 0.63806, 0.0, 0.0);
    setMode(m, 7, 761.85, 356.96, 0.0, 0.0, 0.63806, 0.0, 0.0);
    setMode(m, 8, 786.13, 344.07, 0.0, 0.0, 0.63806, 0.0, 0.0);
    setMode(m, 9, 825.37, 714.79, 0.0, 0.0, 2.5522, 0.0, 0.0);
    setMode(m, 10, 855.61, 633.56, 0.0, 0.0, 2.4207, 0.0, 0.0);
    setMode(m, 11, 883.53, 331.41, 0.0, 0.0, 2.5522, 0.0, 0.0);
    setTurn(m, 0, -0.98188);
    setTurn(m, 1, -2.0902);
    setTurn(m, 2, 1.306);
    setTurn(m, 3, 0.51408);
    setTurn(m, 4, 0.034555);
    setTurn(m, 5, 0.49914);
    setTurn(m, 6, 0.40404);
    setTurn(m, 7, 0.35366);
    setTurn(m, 8, -1.924);
    setTurn(m, 9, 0.071826);
    setTurn(m, 10, 0.31189);
    setTurn(m, 11, -1.5294);
    setBand(m, 0, 0, 152.97, 5.5, 17.728, 826.79);
    setBand(m, 1, 0, 182.63, 5.5, 10.534, 1143.3);
    setBand(m, 2, 0, 218.04, 5.5, 11.284, 2238.1);
    setBand(m, 3, 0, 260.31, 5.5, 10.449, 1195.3);
    setBand(m, 4, 0, 310.78, 5.5, 6.4119, 549.11);
    setBand(m, 5, 0, 371.03, 5.5, 8.0982, 4448.8);
    setBand(m, 6, 0, 442.97, 5.5, 8.9098, 5000.0);
    setBand(m, 7, 0, 528.85, 5.5, 4.9647, 151.95);
    setBand(m, 8, 0, 631.39, 5.5, 7.7832, 122.17);
    setBand(m, 9, 1, 753.8, 5.5, 24.947, 350.85);
    setBand(m, 10, 1, 899.95, 5.5, 13.471, 317.28);
    setBand(m, 11, 1, 1074.4, 5.5, 14.0, 344.02);
    setBand(m, 12, 1, 1282.7, 5.5, 14.0, 324.42);
    setBand(m, 13, 1, 1531.4, 5.5, 45.0, 353.62);
    setBand(m, 14, 1, 1828.4, 5.5, 12.0, 329.02);
    setBand(m, 15, 1, 2182.8, 5.5, 12.0, 433.37);
    setBand(m, 16, 1, 2606.0, 5.5, 12.0, 550.56);
    setBand(m, 17, 1, 3111.3, 5.5, 12.0, 434.29);
    setBand(m, 18, 1, 3714.5, 5.5, 12.0, 420.02);
    setBand(m, 19, 1, 4434.7, 5.5, 14.0, 397.9);
    setBand(m, 20, 2, 5294.5, 5.5, 12.0, 524.48);
    setBand(m, 21, 2, 6321.0, 5.5, 14.0, 595.68);
    setBand(m, 22, 2, 7546.5, 5.5, 14.0, 525.31);
    setBand(m, 23, 2, 9009.6, 5.5, 14.0, 478.6);
    setBand(m, 24, 2, 10756.0, 5.5, 14.0, 489.75);
    setBand(m, 25, 2, 12842.0, 5.5, 14.0, 381.68);
    setBand(m, 26, 2, 15332.0, 5.5, 14.0, 341.39);
    setBand(m, 27, 2, 18304.0, 5.5, 18.029, 203.62);
    setSheet(m, 1400, 3.6, 0.26, 115);
    setSheetBand(m, 0, 636.12, 3.5);
    setSheetBand(m, 1, 797.21, 1.157);
    setSheetBand(m, 2, 1577.0, -3.5);
    setSheetBand(m, 3, 776.92, -1.2349);
    setSheetBand(m, 4, 356.92, -0.23336);
    setSheetBand(m, 5, 1157.8, -3.1206);
    setSheetBand(m, 6, 5000.0, -0.72661);
    setSheetBand(m, 7, 122.24, -1.6666);
    setSheetBand(m, 8, 97.27, -0.57849);
    setSheetBand(m, 9, 312.95, 3.5);
    setSheetBand(m, 10, 263.44, -0.50384);
    setSheetBand(m, 11, 315.59, 3.1004);
    setSheetBand(m, 12, 299.56, -1.9359);
    setSheetBand(m, 13, 303.34, -0.57385);
    setSheetBand(m, 14, 283.8, 3.4824);
    setSheetBand(m, 15, 349.1, 1.3476);
    setSheetBand(m, 16, 401.86, -0.19564);
    setSheetBand(m, 17, 325.5, 1.5585);
    setSheetBand(m, 18, 329.9, -0.2581);
    setSheetBand(m, 19, 316.98, -0.44108);
    setSheetBand(m, 20, 352.66, -0.11233);
    setSheetBand(m, 21, 418.4, 0.38796);
    setSheetBand(m, 22, 358.68, 1.5364);
    setSheetBand(m, 23, 333.22, 0.8186);
    setSheetBand(m, 24, 333.67, 3.0237);
    setSheetBand(m, 25, 274.97, 3.3904);
    setSheetBand(m, 26, 215.02, 1.5795);
    setSheetBand(m, 27, 160.5, -0.62273);
}

void fittedStroke31(Kit& k) {
    Recipe& r = k.recipe[31];
    setRecipe(r, 14, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -1.7006, -8.0, 0.15645, 0.0, 40.0, 46.432, 14.72);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-60.293, -60.659, -53.533, -55.608, -48.438, -44.463, -35.277,
                  -32.319, -32.926, -52.632, -44.237, -49.39,  -120.0,  -120.0};
        l.fast = {-64.979, -89.062, -40.356, -35.644, -26.684, -31.739, -20.799,
                  -16.518, -18.154, -27.244, -14.211, -24.987, -66.121, -32.616,
                  -120.0,  -63.061, -120.0,  -120.0,  -120.0,  -88.491, -120.0,
                  -110.59, -92.544, -24.834, -24.687, -86.847, -35.15,  -35.647};
        l.slow = {-57.754, -107.66, -58.78,  -64.967, -64.271, -67.214, -67.374,
                  -68.704, -62.695, -40.467, -48.131, -28.265, -29.544, -44.253,
                  -37.172, -41.694, -42.187, -40.321, -40.575, -42.752, -45.407,
                  -49.724, -46.899, -45.856, -48.476, -50.582, -53.435, -57.909};
        l.turb = {-59.83,  -109.1,  -60.454, -64.137, -61.143, -65.278, -64.601,
                  -71.544, -65.244, -42.62,  -45.624, -27.246, -27.798, -33.076,
                  -30.973, -33.981, -34.886, -28.839, -30.971, -31.425, -30.475,
                  -35.057, -32.022, -30.945, -33.513, -35.543, -37.84,  -42.911};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0,    4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 14.573, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.7, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
}

void fittedPiece15(Kit& k) {
    Model& m = k.model[15];
    setPiece(m, 10, 28, 0.0, -47.655, 0.947, 0.043, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, 9.4251, 23.451, 0.30473, 28.333);
    setPart(m, 1, -4.3723, 4.1812, 0.18705, 50.0);
    setPart(m, 2, -8.4167, -1.8776, 0.34281, 143.33);
    setTip(m, 9170.5, 2.4421, 2.906);
    setMode(m, 0, 156.19, 40.0, 0.0, 0.0, 1.1469, 0.0, 0.0);
    setMode(m, 1, 312.8, 43.429, 0.0, 0.0, 1.1469, 0.0, 0.0);
    setMode(m, 2, 340.64, 539.35, 0.0, 0.0, 2.6265, 0.0, 0.0);
    setMode(m, 3, 432.56, 731.17, 0.0, 0.0, 1.1469, 0.0, 0.0);
    setMode(m, 4, 540.08, 126.99, 0.0, 0.0, 4.5876, 0.0, 0.0);
    setMode(m, 5, 636.53, 179.15, 0.0, 0.0, 1.3469, 0.0, 0.0);
    setMode(m, 6, 652.96, 355.62, 0.0, 0.0, 1.8535, 0.0, 0.0);
    setMode(m, 7, 733.65, 619.68, 0.0, 0.0, 1.1469, 0.0, 0.0);
    setMode(m, 8, 810.1, 297.98, 0.0, 0.0, 1.3597, 0.0, 0.0);
    setMode(m, 9, 882.76, 427.55, 0.0, 0.0, 1.6734, 0.0, 0.0);
    setTurn(m, 0, 0.41663);
    setTurn(m, 1, -0.25728);
    setTurn(m, 2, 0.051545);
    setTurn(m, 3, 2.9736);
    setTurn(m, 4, -1.4165);
    setTurn(m, 5, -2.911);
    setTurn(m, 6, -1.847);
    setTurn(m, 7, 2.0398);
    setTurn(m, 8, 2.5763);
    setTurn(m, 9, 1.2332);
    setBand(m, 0, 0, 152.97, 5.5, 12.0, 4000.0);
    setBand(m, 1, 0, 182.63, 5.5, 14.0, 1106.6);
    setBand(m, 2, 0, 218.04, 5.5, 12.0, 233.73);
    setBand(m, 3, 0, 260.31, 5.5, 14.0, 762.27);
    setBand(m, 4, 0, 310.78, 5.5, 12.0, 741.27);
    setBand(m, 5, 0, 371.03, 5.5, 12.0, 301.28);
    setBand(m, 6, 0, 442.97, 5.5, 14.0, 258.91);
    setBand(m, 7, 0, 528.85, 5.5, 14.0, 439.59);
    setBand(m, 8, 0, 631.39, 5.5, 12.0, 301.82);
    setBand(m, 9, 1, 753.8, 5.5, 14.0, 150.67);
    setBand(m, 10, 1, 899.95, 5.5, 12.0, 418.5);
    setBand(m, 11, 1, 1074.4, 5.5, 12.0, 253.65);
    setBand(m, 12, 1, 1282.7, 5.5, 12.0, 274.68);
    setBand(m, 13, 1, 1531.4, 5.5, 12.0, 296.35);
    setBand(m, 14, 1, 1828.4, 5.5, 12.0, 304.22);
    setBand(m, 15, 1, 2182.8, 5.5, 12.0, 343.19);
    setBand(m, 16, 1, 2606.0, 5.5, 12.0, 439.35);
    setBand(m, 17, 1, 3111.3, 5.5, 12.0, 313.53);
    setBand(m, 18, 1, 3714.5, 5.5, 12.0, 248.0);
    setBand(m, 19, 1, 4434.7, 5.5, 12.0, 230.87);
    setBand(m, 20, 2, 5294.5, 5.5, 12.0, 243.68);
    setBand(m, 21, 2, 6321.0, 5.5, 12.0, 268.66);
    setBand(m, 22, 2, 7546.5, 5.5, 12.0, 235.26);
    setBand(m, 23, 2, 9009.6, 5.5, 12.0, 178.15);
    setBand(m, 24, 2, 10756.0, 5.5, 12.0, 201.59);
    setBand(m, 25, 2, 12842.0, 5.5, 12.0, 159.69);
    setBand(m, 26, 2, 15332.0, 5.5, 12.0, 140.63);
    setBand(m, 27, 2, 18304.0, 5.5, 12.0, 155.84);
    setSheet(m, 1200, 3.6, 0.26, 116);
    setSheetBand(m, 0, 1641.9, 3.5);
    setSheetBand(m, 1, 455.69, 3.5);
    setSheetBand(m, 2, 95.601, 3.5);
    setSheetBand(m, 3, 377.93, 3.5);
    setSheetBand(m, 4, 364.73, -3.5);
    setSheetBand(m, 5, 106.75, -1.5538);
    setSheetBand(m, 6, 198.36, 2.1909);
    setSheetBand(m, 7, 241.77, -0.1909);
    setSheetBand(m, 8, 190.87, -3.5);
    setSheetBand(m, 9, 88.032, 1.9638);
    setSheetBand(m, 10, 174.01, 0.19192);
    setSheetBand(m, 11, 120.23, -3.5);
    setSheetBand(m, 12, 142.97, -3.5);
    setSheetBand(m, 13, 117.14, -3.5);
    setSheetBand(m, 14, 100.88, -3.5);
    setSheetBand(m, 15, 141.36, -0.20277);
    setSheetBand(m, 16, 146.0, -2.8181);
    setSheetBand(m, 17, 125.44, -3.5);
    setSheetBand(m, 18, 82.776, -3.5);
    setSheetBand(m, 19, 92.848, -3.5);
    setSheetBand(m, 20, 75.873, -3.5);
    setSheetBand(m, 21, 118.83, -3.5);
    setSheetBand(m, 22, 75.199, -3.5);
    setSheetBand(m, 23, 63.218, -2.979);
    setSheetBand(m, 24, 73.222, -3.5);
    setSheetBand(m, 25, 71.228, -2.792);
    setSheetBand(m, 26, 47.828, -3.5);
    setSheetBand(m, 27, 64.043, -3.5);
}

void fittedStroke32(Kit& k) {
    Recipe& r = k.recipe[32];
    setRecipe(r, 15, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -6.287, -27.0, 0.11025, 0.0, 40.0, 26.572, 66.595);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-39.937, -34.825, -55.076, -30.687, -53.979, -25.239, -29.799,
                  -39.062, -27.965, -22.66,  -120.0,  -120.0,  -120.0,  -120.0};
        l.fast = {-120.0,  -35.294, -115.01, -117.78, -120.0,  -105.66, -22.342,
                  -102.16, -120.0,  -99.722, -73.111, -8.6656, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -23.822,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-46.306, -51.246, -52.117, -56.258, -45.725, -90.26,  -27.3,
                  -69.669, -24.015, -40.701, -20.897, -7.4999, -15.926, -25.481,
                  -26.248, -21.677, -24.759, -16.302, -20.127, -16.712, -17.523,
                  -24.712, -22.637, -19.05,  -23.777, -31.523, -33.857, -41.887};
        l.turb = {-45.61,  -49.623, -51.359, -57.788, -46.924, -90.257, -36.359,
                  -73.692, -25.59,  -42.512, -23.271, -4.8262, -14.949, -18.499,
                  -20.353, -19.887, -23.441, -14.481, -19.472, -16.993, -13.304,
                  -24.133, -19.562, -15.211, -20.546, -26.862, -30.706, -38.166};
        l.bloomMs = {140.0, 4.0,   4.0, 4.0,   4.0,   4.0,   4.0,    4.0,    4.0,   4.0,
                     4.0,   140.0, 4.0, 140.0, 140.0, 140.0, 101.33, 73.348, 140.0, 101.33,
                     140.0, 4.0,   4.0, 4.0,   4.0,   4.0,   4.0,    4.0};
        l.beta = {0.3, 0.0, 0.0, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.5, 0.0, 0.3,
                  0.3, 0.3, 0.3, 0.7, 0.5, 0.3, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -6.5204, -15.0, 0.11025, 0.0, 40.0, 31.006, 95.669);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-22.803, -38.782, -55.197, -49.43, -50.418, -35.22, -41.29,
                  -41.722, -41.63,  -35.051, -120.0, -120.0,  -120.0, -120.0};
        l.fast = {-120.0,  -120.0,  -120.0,  -103.46, -120.0,  -120.0,  -27.268,
                  -118.85, -49.233, -83.011, -71.923, -11.686, -16.264, -17.77,
                  -15.321, -20.815, -120.0,  -88.278, -120.0,  -120.0,  -85.606,
                  -120.0,  -120.0,  -96.735, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-41.088, -58.741, -53.845, -64.287, -64.756, -63.434, -43.396,
                  -83.709, -36.939, -43.534, -31.25,  -16.16,  -24.004, -31.564,
                  -33.094, -31.72,  -31.765, -23.846, -25.347, -23.351, -21.614,
                  -22.649, -16.965, -12.159, -14.164, -18.947, -21.362, -28.171};
        l.turb = {-39.008, -55.739, -50.202, -61.724, -61.709, -59.132, -45.853,
                  -85.412, -34.924, -43.585, -32.021, -13.173, -22.902, -24.449,
                  -25.765, -26.819, -28.2,   -17.437, -24.223, -20.717, -14.354,
                  -22.68,  -13.059, -6.3141, -9.5418, -13.812, -14.815, -22.426};
        l.bloomMs = {4.0,    4.0,    4.0,    4.0,    4.0,    4.0,    4.0,    4.0,    4.0,    4.0,
                     4.0,    140.0,  4.0,    4.0,    4.0,    140.0,  4.0,    27.815, 10.548, 14.573,
                     73.348, 20.133, 73.348, 73.348, 38.428, 38.428, 53.091, 53.091};
        l.beta = {0.0, 0.0, 0.5, 0.0, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.0, 0.0,
                  0.9, 0.3, 0.9, 0.3, 0.7, 0.7, 0.3, 0.7, 0.3, 0.7, 0.3, 0.7, 0.7, 0.5};
    }
}

void fittedPiece16(Kit& k) {
    Model& m = k.model[16];
    setPiece(m, 47, 28, 0.0, 42.264, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setPart(m, 0, -9.3853, 3.399, 0.37726, 28.333);
    setPart(m, 1, 15.996, 0.73926, -0.70265, 50.0);
    setPart(m, 2, -1.5006, -2.9107, 0.11776, 143.33);
    setTip(m, 10022.0, 2.4812, 5.1103);
    setMode(m, 0, 531.15, 2340.6, 0.0, 0.0, 0.74057, 0.0, 0.0);
    setMode(m, 1, 694.21, 5000.0, 0.0, 0.0, 0.71636, 0.0, 0.0);
    setMode(m, 2, 897.49, 1091.1, 0.0, 0.0, 0.59252, 0.0, 0.0);
    setMode(m, 3, 1061.5, 1023.7, 0.0, 0.0, 0.97116, 0.0, 0.0);
    setMode(m, 4, 1244.4, 650.38, 0.0, 0.0, 0.46739, 0.0, 0.0);
    setMode(m, 5, 1356.7, 1315.9, 0.0, 0.0, 0.48017, 0.0, 0.0);
    setMode(m, 6, 1428.8, 660.04, 0.0, 0.0, 0.4851, 0.0, 0.0);
    setMode(m, 7, 1552.8, 278.71, 0.0, 0.0, 0.40033, 0.0, 0.0);
    setMode(m, 8, 1589.5, 651.82, 0.0, 0.0, 0.83936, 0.0, 0.0);
    setMode(m, 9, 1795.7, 408.25, 0.0, 0.0, 0.76669, 0.0, 0.0);
    setMode(m, 10, 1887.7, 522.5, 0.0, 0.0, 0.40698, 0.0, 0.0);
    setMode(m, 11, 1908.3, 242.93, 0.0, 0.0, 0.30478, 0.0, 0.0);
    setMode(m, 12, 2036.1, 331.69, 0.0, 0.0, 0.69068, 0.0, 0.0);
    setMode(m, 13, 2200.2, 371.48, 0.0, 0.0, 0.83769, 0.0, 0.0);
    setMode(m, 14, 2253.9, 715.17, 0.0, 0.0, 0.42013, 0.0, 0.0);
    setMode(m, 15, 2419.7, 492.11, 0.0, 0.0, 0.97465, 0.0, 0.0);
    setMode(m, 16, 2454.3, 532.91, 0.0, 0.0, 0.51164, 0.0, 0.0);
    setMode(m, 17, 2486.9, 1791.8, 0.0, 0.0, 0.5914, 0.0, 0.0);
    setMode(m, 18, 2676.3, 373.14, 0.0, 0.0, 0.84279, 0.0, 0.0);
    setMode(m, 19, 2713.7, 683.25, 0.0, 0.0, 0.71949, 0.0, 0.0);
    setMode(m, 20, 2938.3, 748.15, 0.0, 0.0, 0.68425, 0.0, 0.0);
    setMode(m, 21, 2985.8, 294.49, 0.0, 0.0, 0.67861, 0.0, 0.0);
    setMode(m, 22, 3245.2, 1001.1, 0.0, 0.0, 0.37772, 0.0, 0.0);
    setMode(m, 23, 3557.4, 551.35, 0.0, 0.0, 0.37047, 0.0, 0.0);
    setMode(m, 24, 3743.6, 353.8, 0.0, 0.0, 0.97465, 0.0, 0.0);
    setMode(m, 25, 3777.9, 430.74, 0.0, 0.0, 0.97465, 0.0, 0.0);
    setMode(m, 26, 3832.3, 328.03, 0.0, 0.0, 0.63922, 0.0, 0.0);
    setMode(m, 27, 4087.8, 450.13, 0.0, 0.0, 0.27644, 0.0, 0.0);
    setMode(m, 28, 4125.0, 289.72, 0.0, 0.0, 0.24366, 0.0, 0.0);
    setMode(m, 29, 4308.6, 426.71, 0.0, 0.0, 0.52384, 0.0, 0.0);
    setMode(m, 30, 4432.2, 303.34, 0.0, 0.0, 0.87729, 0.0, 0.0);
    setMode(m, 31, 4916.5, 396.2, 0.0, 0.0, 0.3545, 0.0, 0.0);
    setMode(m, 32, 5380.9, 228.23, 0.0, 0.0, 0.32769, 0.0, 0.0);
    setMode(m, 33, 5446.8, 440.76, 0.0, 0.0, 0.24366, 0.0, 0.0);
    setMode(m, 34, 5482.2, 193.87, 0.0, 0.0, 0.24366, 0.0, 0.0);
    setMode(m, 35, 5665.7, 353.8, 0.0, 0.0, 0.24366, 0.0, 0.0);
    setMode(m, 36, 5708.4, 265.57, 0.0, 0.0, 0.24685, 0.0, 0.0);
    setMode(m, 37, 6050.0, 374.2, 0.0, 0.0, 0.24366, 0.0, 0.0);
    setMode(m, 38, 6120.5, 975.99, 0.0, 0.0, 0.24366, 0.0, 0.0);
    setMode(m, 39, 6870.0, 315.38, 0.0, 0.0, 0.5635, 0.0, 0.0);
    setMode(m, 40, 7166.8, 587.89, 0.0, 0.0, 0.35584, 0.0, 0.0);
    setMode(m, 41, 7840.7, 280.62, 0.0, 0.0, 0.60546, 0.0, 0.0);
    setMode(m, 42, 8303.8, 607.78, 0.0, 0.0, 0.24366, 0.0, 0.0);
    setMode(m, 43, 8950.9, 192.2, 0.0, 0.0, 0.24366, 0.0, 0.0);
    setMode(m, 44, 9270.7, 508.33, 0.0, 0.0, 0.97465, 0.0, 0.0);
    setMode(m, 45, 9342.6, 456.96, 0.0, 0.0, 0.97465, 0.0, 0.0);
    setMode(m, 46, 9598.9, 445.59, 0.0, 0.0, 0.25119, 0.0, 0.0);
    setTurn(m, 0, 0.55669);
    setTurn(m, 1, 0.95999);
    setTurn(m, 2, 1.3254);
    setTurn(m, 3, 1.1715);
    setTurn(m, 4, 1.533);
    setTurn(m, 5, 1.7491);
    setTurn(m, 6, 2.3215);
    setTurn(m, 7, 1.7227);
    setTurn(m, 8, 2.1294);
    setTurn(m, 9, 1.6777);
    setTurn(m, 10, -2.1639);
    setTurn(m, 11, 1.1986);
    setTurn(m, 12, 1.6685);
    setTurn(m, 13, 1.1463);
    setTurn(m, 14, 1.6152);
    setTurn(m, 15, -1.805);
    setTurn(m, 16, -2.2808);
    setTurn(m, 17, 2.7631);
    setTurn(m, 18, 2.6463);
    setTurn(m, 19, 2.5894);
    setTurn(m, 20, 2.7393);
    setTurn(m, 21, 2.5297);
    setTurn(m, 22, -2.1982);
    setTurn(m, 23, 2.5199);
    setTurn(m, 24, -2.7594);
    setTurn(m, 25, 0.95245);
    setTurn(m, 26, 2.7711);
    setTurn(m, 27, -0.32212);
    setTurn(m, 28, -0.13516);
    setTurn(m, 29, -0.90079);
    setTurn(m, 30, -2.5476);
    setTurn(m, 31, -2.1566);
    setTurn(m, 32, 1.8495);
    setTurn(m, 33, -0.36003);
    setTurn(m, 34, -1.1194);
    setTurn(m, 35, 0.11347);
    setTurn(m, 36, -0.43439);
    setTurn(m, 37, -0.96554);
    setTurn(m, 38, -0.18603);
    setTurn(m, 39, -0.41947);
    setTurn(m, 40, -1.0049);
    setTurn(m, 41, 0.37381);
    setTurn(m, 42, 0.59448);
    setTurn(m, 43, -0.63553);
    setTurn(m, 44, 0.14319);
    setTurn(m, 45, -0.42221);
    setTurn(m, 46, -0.33923);
    setBand(m, 0, 0, 152.97, 5.5, 14.0, 15.0);
    setBand(m, 1, 0, 182.63, 5.5, 12.0, 15.0);
    setBand(m, 2, 0, 218.04, 5.5, 4.0, 27.095);
    setBand(m, 3, 0, 260.31, 5.5, 4.08, 29.635);
    setBand(m, 4, 0, 310.78, 5.5, 7.4609, 75.838);
    setBand(m, 5, 0, 371.03, 5.5, 12.687, 1854.8);
    setBand(m, 6, 0, 442.97, 5.5, 14.0, 15.684);
    setBand(m, 7, 0, 528.85, 5.5, 14.0, 174.5);
    setBand(m, 8, 0, 631.39, 5.5, 14.0, 19.537);
    setBand(m, 9, 1, 753.8, 5.5, 8.0614, 5000.0);
    setBand(m, 10, 1, 899.95, 5.5, 7.2001, 924.09);
    setBand(m, 11, 1, 1074.4, 5.5, 10.332, 1103.2);
    setBand(m, 12, 1, 1282.7, 5.5, 6.284, 1244.7);
    setBand(m, 13, 1, 1531.4, 5.5, 14.0, 532.14);
    setBand(m, 14, 1, 1828.4, 5.5, 14.0, 353.73);
    setBand(m, 15, 1, 2182.8, 5.5, 14.0, 528.54);
    setBand(m, 16, 1, 2606.0, 5.5, 14.0, 162.94);
    setBand(m, 17, 1, 3111.3, 5.5, 14.0, 757.94);
    setBand(m, 18, 1, 3714.5, 5.5, 14.0, 380.0);
    setBand(m, 19, 1, 4434.7, 5.5, 14.845, 337.73);
    setBand(m, 20, 2, 5294.5, 5.5, 45.0, 268.24);
    setBand(m, 21, 2, 6321.0, 5.5, 14.0, 237.34);
    setBand(m, 22, 2, 7546.5, 5.5, 15.75, 390.01);
    setBand(m, 23, 2, 9009.6, 5.5, 8.1018, 198.24);
    setBand(m, 24, 2, 10756.0, 5.5, 45.0, 159.89);
    setBand(m, 25, 2, 12842.0, 5.5, 45.0, 180.37);
    setBand(m, 26, 2, 15332.0, 5.5, 16.112, 121.29);
    setBand(m, 27, 2, 18304.0, 5.5, 31.789, 53.538);
    setSheet(m, 512, 5.8, 0.26, 117);
    setSheetBand(m, 0, 12.0, 3.5);
    setSheetBand(m, 1, 12.0, 3.5);
    setSheetBand(m, 2, 14.902, 3.5);
    setSheetBand(m, 3, 16.299, 3.5);
    setSheetBand(m, 4, 41.711, 3.5);
    setSheetBand(m, 5, 1020.2, 3.5);
    setSheetBand(m, 6, 12.0, 3.5);
    setSheetBand(m, 7, 95.978, 3.5);
    setSheetBand(m, 8, 12.0, 3.4292);
    setSheetBand(m, 9, 3266.5, 3.5);
    setSheetBand(m, 10, 515.27, 3.5);
    setSheetBand(m, 11, 521.07, -0.76397);
    setSheetBand(m, 12, 717.65, 3.5);
    setSheetBand(m, 13, 211.77, 3.5);
    setSheetBand(m, 14, 201.35, 2.7431);
    setSheetBand(m, 15, 188.95, 3.5);
    setSheetBand(m, 16, 53.017, -0.12029);
    setSheetBand(m, 17, 243.11, 3.5);
    setSheetBand(m, 18, 164.63, 2.8258);
    setSheetBand(m, 19, 180.75, 3.5);
    setSheetBand(m, 20, 145.26, 3.5);
    setSheetBand(m, 21, 102.48, 3.5);
    setSheetBand(m, 22, 150.44, 3.5);
    setSheetBand(m, 23, 95.401, 3.3782);
    setSheetBand(m, 24, 87.942, 3.5);
    setSheetBand(m, 25, 99.204, 3.5);
    setSheetBand(m, 26, 66.71, 2.4836);
    setSheetBand(m, 27, 29.446, 1.3831);
}

void fittedStroke33(Kit& k) {
    Recipe& r = k.recipe[33];
    setRecipe(r, 16, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -9.8696, -15.0, 0.045, 0.0, 40.0, 22.946, 4.8653);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-64.17,  -45.827, -35.392, -29.441, -40.589, -29.715, -29.54,  -13.813,
                  -14.51,  -2.7942, -32.737, -24.911, -33.269, -40.962, -23.584, -45.78,
                  -37.24,  -45.263, -30.704, -26.174, -30.546, -26.722, -43.972, -36.067,
                  -42.254, -39.348, -21.209, -20.501, -15.856, -29.482, -30.392, -25.428,
                  -18.878, -28.318, -19.701, -9.9385, -11.215, -23.101, -38.39,  -27.475,
                  -30.736, -18.006, -34.571, -19.043, -33.068, -30.955, -35.573};
        l.fast = {-120.0,  -120.0,  -114.46, -110.18, -112.26, -111.56, -38.739,
                  -103.48, -23.632, -93.654, -88.053, -15.127, -31.76,  -71.525,
                  1.1857,  -88.383, -6.5962, -75.382, -90.781, -93.828, -28.878,
                  -91.253, -86.847, -4.4382, -13.158, -21.854, -20.174, -104.12};
        l.slow = {-54.861, -49.158, -52.37,  -55.009, -58.899, -63.712, -41.704,
                  -71.678, -39.803, -69.075, -46.697, -45.349, -43.282, -26.134,
                  -15.062, -39.951, -27.822, -42.294, -29.636, -31.397, -20.587,
                  -27.672, -35.976, -29.208, -28.887, -34.031, -34.043, -57.834};
        l.turb = {-57.173, -51.47,  -54.639, -57.278, -63.493, -68.672, -53.573,
                  -84.234, -51.672, -83.36,  -60.749, -59.214, -57.661, -38.003,
                  -27.557, -51.82,  -32.377, -46.24,  -41.505, -43.564, -32.779,
                  -33.323, -38.245, -31.827, -35.418, -36.987, -37.253, -60.41};
        l.bloomMs = {4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0,
                     4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0};
        l.beta = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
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
// --- fitted models end ---------------------------------------------------------------------
// --- fitted models end ---------------------------------------------------------------------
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
    for (int g = 0; g < kParts; ++g) {
        to.bloomFast[g] = lerp(a.bloomFast[g], b.bloomFast[g], t);
        to.bloomSlow[g] = lerp(a.bloomSlow[g], b.bloomSlow[g], t);
    }
    for (int j = 0; j < kModes; ++j) to.mode[j] = lerp(a.mode[j], b.mode[j], t);
    for (int j = 0; j < kBands; ++j) {
        to.fast[j] = lerp(a.fast[j], b.fast[j], t);
        to.slow[j] = lerp(a.slow[j], b.slow[j], t);
        to.turb[j] = lerp(a.turb[j], b.turb[j], t);
        to.bloomMs[j] = lerp(a.bloomMs[j], b.bloomMs[j], t);
        to.beta[j] = lerp(a.beta[j], b.beta[j], t);
    }
    to.tip = lerp(a.tip, b.tip, t);
}

// Recipe r's stroke at a velocity: between the layers either side of it, by
// the velocity's logarithm; a velocity past the outer layers plays theirs.
void layerAt(const Recipe& r, double vel, Layer& to) {
    int a = 0;
    while (a + 2 < r.layers && vel >= r.layer[a + 1].vel) ++a;
    const int b = min(a + 1, max(r.layers - 1, 0));
    double t = 0.0;
    if (b > a && r.layer[b].vel > r.layer[a].vel)
        t = log(max(vel, 1.0) / r.layer[a].vel) / log(r.layer[b].vel / r.layer[a].vel);
    blendLayers(r.layer[a], r.layer[b], clamp(t, 0.0, 1.0), to);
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

// The time the right channel hears a cymbal after the left, s: its measured
// offset, drawn in by Crash Width on the crashes.
double offsetOf(const Kit& k, const Controls& c, int o) {
    double ms = k.model[o].offsetMs;
    if (o >= kCrash1 && o <= kSplash) ms *= c.crashWidth;
    return ms * 0.001;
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
        sh.gl.resize(nm);
        sh.gr.resize(nm);
        sh.spin.resize(nm);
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

// A sheet's right channel turned by its partials' own turns and the time
// the right channel hears it later: e^(j (spin - 2 pi f offset)).
void turnSheet(Sheet& sh, double offset) {
    sh.offset = offset;
    for (int i = 0; i < sh.count; ++i) {
        const double th = sh.spin[i] - twoPi * sh.hz[i] * sh.tune * offset;
        sh.rr[i] = static_cast<float>(sh.gr[i] * cos(th));
        sh.ri[i] = static_cast<float>(sh.gr[i] * sin(th));
    }
}

// A sheet's partials and continuum placed for a tuning: each partial's
// first bin, its kernel there (the minimum-sidelobe window's transform,
// alternating in sign to centre the frame) and its turn a hop; each bin's
// band. A partial at 0.46 of the rate or above is left out.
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
}

// A sheet drawn from its seed: its partials' frequencies (a sixth of them
// log-spaced from 160 Hz to 3.2 kHz, the rest evenly to 19.2 kHz, each a
// little off its place, in order), bands, decay classes, levels (log-normal,
// within two deviations, each band's summing to its measured level), each
// channel's gain (the band's difference and a partial's own) and the right
// channel's own turn, and their phases.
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
    // Two rising runs merged: the next of each, drawn as it is taken.
    int li = 0;
    int gi = 0;
    double nextLin = lins > 0 ? lo + (nextUnit(gen) * 0.64 + 0.18) / lins * (hi - lo) : 1e30;
    double nextLog = logs > 0 ? lo * pow(3200.0 / lo, (nextUnit(gen) * 0.64 + 0.18) / logs) : 1e30;
    for (int i = 0; i < count; ++i) {
        if (nextLin <= nextLog) {
            sh.hz[i] = static_cast<float>(nextLin);
            ++li;
            nextLin = li < lins ? lo + (li + nextUnit(gen) * 0.64 + 0.18) / lins * (hi - lo) : 1e30;
        } else {
            sh.hz[i] = static_cast<float>(nextLog);
            ++gi;
            nextLog =
                gi < logs ? lo * pow(3200.0 / lo, (gi + nextUnit(gen) * 0.64 + 0.18) / logs) : 1e30;
        }
    }
    Array<double, kBands> sum;
    sh.modesIn.fill(0.0);
    for (int i = 0; i < count; ++i) {
        const int b = clamp(sheetBandOf(sh.hz[i]), 0, kBands - 1);
        sh.band[i] = b;
        sh.modesIn[b] += 1.0;
        sh.cls[i] = b * kQClasses + min(floorToInt(nextUnit(gen) * kQClasses), kQClasses - 1);
        const double z = clamp(nextGauss(gen), -2.0, 2.0);
        const double w = dbToGain(z * m.sheetSigmaDb);
        sh.gl[i] = static_cast<float>(w);
        sum[b] += w * w;
    }
    for (int b = 0; b < kBands; ++b) {
        // The band's two channels: R over L is 10^(-ild / 20), and their
        // mean square is one.
        const double ild = dbToGain(-clamp(m.bandIld[b], -3.5, 3.5));
        sh.ildL[b] = sqrt(2.0 / (1.0 + ild * ild));
        sh.ildR[b] = sh.ildL[b] * ild;
    }
    for (int i = 0; i < count; ++i) {
        const int b = sh.band[i];
        const double w = 1.41421356237 * sh.gl[i] / sqrt(max(sum[b], 1e-24));
        const double own = dbToGain(clamp(1.8 * nextGauss(gen), -4.0, 4.0));
        const double keep = sqrt(2.0 / (1.0 + own * own));
        sh.gl[i] = static_cast<float>(w * sh.ildL[b] * keep);
        sh.gr[i] = static_cast<float>(w * sh.ildR[b] * keep * own);
        sh.spin[i] = static_cast<float>((nextUnit(gen) * 2.0 - 1.0) * pi);
        sh.phi[i] = nextUnit(gen);
    }
}

// What a sheet's band rings for, s, before Decay: the partials' and the
// continuum's (the hi-hat's at its pedal's place).
double hatTable(const Array<double, kSteps * kBands>& t, int b, double open) {
    const double at = clamp(open, 0.0, 1.0) * (kSteps - 1);
    const int s = min(floorToInt(at), kSteps - 2);
    const double a = t[s * kBands + b];
    const double z = t[(s + 1) * kBands + b];
    return exp(lerp(log(max(a, 0.01)), log(max(z, 0.01)), at - s));
}

double sheetRing(const Kit& k, int o, int b, double open, bool turb) {
    if (o == kHat) return 0.001 * hatTable(turb ? k.hatTurb : k.hatSlow, b, open);
    return 0.001 * (turb ? k.model[o].turbMs[b] : k.model[o].slowMs[b]);
}

// What a closed hi-hat's tightness multiplies its decay rates by.
double tightOf(const Controls& c, int o, double open) {
    const double clamped = (1.0 - open) * (1.0 - open);
    return o == kHat ? exp2(2.0 * (c.hatTight - 0.5) * clamped) : 1.0;
}

// A sheet's decays for this hop: each class's keep and its reservoir's
// transfer into it, each band's reservoir's keep, the continuum's, for the
// piece's Decay, its stroke's variation, its pedal and the hand on it. No
// keep is under -24 dB a hop, so a closing pedal chokes without a click.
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
        const double ring = sheetRing(k, o, b, ob.open, false);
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
        const double tauT = max(0.012, sheetRing(k, o, b, ob.open, true)) * scale;
        const double invT = min(tight / tauT + hand, most);
        const double kSt = exp(-dt * invT);
        const double diffT = invB - invT;
        sh.kSt[b] = kSt;
        sh.kYt[b] = kY;
        sh.kTrt[b] = abs(diffT) > 1e-4 ? invB * (kSt - kY) / diffT : invB * dt * kSt;
    }
}

// The waiting strokes this hop's frame takes: each one's gain into each
// class and reservoir, evolved from the stroke to the frame's centre, and
// into the continuum at once.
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
            const double ring = sheetRing(k, o, b, ob.open, false);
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
                const double tauT = max(0.012, sheetRing(k, o, b, ob.open, true)) * scale;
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
        }
    }
}

// Partials `from` to `to` of a sheet for this hop: each one's state a hop on
// (the reservoir emptying into it), the strokes waiting given to it with a
// phase of their own, its phase a hop on, and it into its bus's spectrum as
// six bins of its kernel, the left channel real and the right imaginary.
void runSheetModes(Engine& e, Sheet& sh, SheetBus& bus, int from, int to) {
    const bool heard = sh.gainL != 0.0 || sh.gainR != 0.0;
    const int n = e.size;
    const double gainL = sh.gainL;
    const double gainR = sh.gainR;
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
            const int at = hashOf(sh.kick[q].seed, i, 77) & (kSine - 1);
            const double ui = e.sine[at];
            const double ur = e.sine[(at + kSine / 4) & (kSine - 1)];
            const double gs = sh.kickS[q * kClasses + c];
            const double gy = sh.kickY[q * kBands + b];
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
        if (!heard || k0 < 0) continue;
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
        const double gl = sh.gl[i] * gainL;
        const double lr = cr * gl;
        const double li = cim * gl;
        const double rr0 = sh.rr[i] * gainR;
        const double ri0 = sh.ri[i] * gainR;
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
// strokes that land in this frame, its place and level, and the first half
// of its partials.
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
    sh.gainL = level > 0.0 ? 0.5 * ob.panL * level : 0.0;
    sh.gainR = level > 0.0 ? 0.5 * ob.panR * level : 0.0;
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
        sh.turbL[b] = 2.0 * a * sh.ildL[b] * sh.gainL;
        sh.turbR[b] = 2.0 * a * sh.ildR[b] * sh.gainR;
        heard = max(heard, s);
    }
    sh.quietTurb = heard < kQuiet * 1e-2 || (sh.gainL == 0.0 && sh.gainR == 0.0);
    runSheetTurb(e, sh, bus);
    // The strokes it took are gone; any that landed since wait for the next.
    const int took = sh.ready;
    for (int q = took; q < sh.kicks; ++q) sh.kick[q - took] = sh.kick[q];
    sh.kicks -= took;
    sh.ready = 0;
    double held = 0.0;
    for (int b = 0; b < kBands; ++b) {
        const double s = sh.sTurb[b];
        held += sh.bandPower[b] / max(sh.modesIn[b], 1.0) + s * s;
    }
    sh.top = sqrt(held);
    const double mean = sh.power / max(sh.count, 1) + turb;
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
// Modes and bands above 0.45 of the rate are left out.
void configure(Engine& e, const Kit& k, const Controls& c, int o, bool all) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const double ratio = exp2(tuneOf(k, c, o) / 12.0);
    const bool metal = familyOf(o) >= 3;
    const int sp = sheetOf(o);
    if (all || ratio != ob.tune) {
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
        // The sheet: drawn once, placed for the tuning.
        if (sp >= 0) {
            Sheet& sh = e.sheet[sp];
            if (all) drawSheet(e, k, o);
            if (sh.on) {
                placeSheet(e, sh, ratio);
                sh.offset = 1e9;
            }
        }
        // The stick's tip: one wide band, and its few milliseconds.
        const double tipHz = m.tipHz * ratio;
        ob.tipOn = tipHz > 10.0 && tipHz < 0.45 * e.fs;
        if (ob.tipOn) {
            const double w = twoPi * tipHz / e.fs;
            const double alpha = sin(w) / (2.0 * max(m.tipQ, 0.1));
            ob.tipB0 = alpha / (1.0 + alpha);
            ob.tipA1 = -2.0 * cos(w) / (1.0 + alpha);
            ob.tipA2 = (1.0 - alpha) / (1.0 + alpha);
            ob.tipKeep = exp(-e.dt * 1000.0 / max(m.tipMs, 0.05));
        }
    }
    if (sp >= 0 && e.sheet[sp].on) {
        // The right channel hears the sheet's partials later by the piece's offset.
        Sheet& sh = e.sheet[sp];
        const double offset = offsetOf(k, c, o);
        if (offset != sh.offset) turnSheet(sh, offset);
    }
    ob.decay = decayOf(c, o);
    const double place = placeOf(k, c, o);
    ob.panL = panLeft(place);
    ob.panR = panRight(place);
    for (int j = 0; j < m.modes; ++j) {
        ob.gl[j] = ob.panL;
        ob.gr[j] = ob.panR * m.side[j];
        ob.gq[j] = 0.0;
        if (m.turn[j] != 0.0) {
            ob.gq[j] = ob.gr[j] * sin(m.turn[j]);
            ob.gr[j] *= cos(m.turn[j]);
        }
    }
    // Two channels of independent noise mixed a little into each other
    // have the correlation sin(2 angle).
    ob.scale = e.noise / 8388608.0;
    for (int g = 0; g < kParts; ++g) {
        const double angle = 0.5 * asin(clamp(m.common[g], -1.0, 1.0));
        ob.mixSame[g] = cos(angle);
        ob.mixCross[g] = sin(angle);
    }
    ob.dirty = true;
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
        ob.modeLive.fill(0);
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
        ob.bridge.fill(0.0);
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
        ob.follow = false;
        ob.choke = 0.0;
        ob.chokeTo = 0.0;
        ob.grabbed = 0.0;
        ob.level = 0.0;
        ob.tipLive = false;
        ob.tip.fill(0.0);
        ob.tipEnv.fill(0.0);
        ob.tipTo.fill(0.0);
        ob.tipSlope.fill(0.0);
        ob.tipState.fill(0.0);
        for (int ch = 0; ch < 2; ++ch) ob.tipNoise[ch] = hashOf(kSeed, o, 301 + ch);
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
            sh.offset = 1e9;
            sh.gainL = 0.0;
            sh.gainR = 0.0;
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

// The hi-hat's pedal to a position, 0 closed to 1 open.
void pedal(Engine& e, double to, bool follow) {
    Obj& ob = e.obj[kHat];
    ob.openTo = clamp(to, 0.0, 1.0);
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
    } else {
        const Recipe& r = k.recipe[recipe];
        if (r.layers < 1) return false;
        layerAt(r, tone, l);
        track = r.track;
        place = r.layer[r.layers - 1].volume;
        o = r.object;
        if (o == kSnare1 || o == kSnare2) wires = r.wires;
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

    const double bell = o == kRide1 || o == kRide2 ? c.rideBell : 0.0;
    for (int j = 0; j < kModes; ++j) {
        if (j >= m.modes || l.mode[j] <= -119.0) {
            h.mr[j] = 0.0;
            h.mi[j] = 0.0;
            continue;
        }
        const double g = amp * dbToGain(l.mode[j] + bell);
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
    const int sp = sheetOf(o);
    const bool sheeted = sp >= 0 && e.sheet[sp].on;
    h.sheeted = sheeted;
    h.seed = hashOf(kSeed + o, n, 4243);
    for (int b = 0; b < kBands; ++b) {
        h.sm[b] = 0.0;
        h.st[b] = 0.0;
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
        const double tilt = tiltAt(m.bandHz[b]);
        const double own = human * k.humanBands[family] * deviate(kSeed + o, n, 16 + b);
        const double fdb = l.fast[b] + tiltHit * tilt + own;
        const double f = l.fast[b] > -119.0 ? amp * dbToGain(fdb) : 0.0;
        if (sheeted) {
            const Sheet& sh = e.sheet[sp];
            const double fl = dbToGain(0.5 * lean);
            h.bl[b] = ob.norm[b] * ob.panL * sh.ildL[b] * fl;
            h.br[b] = ob.norm[b] * ob.panR * sh.ildR[b] / fl;
            h.af[b * 2] = f * h.bl[b];
            h.af[b * 2 + 1] = f * h.br[b];
            h.as[b * 2] = 0.0;
            h.as[b * 2 + 1] = 0.0;
            const double body = tiltBody * tilt + own + longer;
            h.sm[b] = l.slow[b] > -119.0 ? amp * wash * dbToGain(l.slow[b] + body) : 0.0;
            h.st[b] = l.turb[b] > -119.0 ? amp * wash * dbToGain(l.turb[b] + body) : 0.0;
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
    // The stick's tip, which a harder stick brightens as it does the hit.
    h.tip.fill(0.0);
    if (ob.tipOn && l.tip > -119.0) {
        const double t = amp * dbToGain(l.tip + tiltHit * tiltAt(m.tipHz));
        const double tl = dbToGain(0.5 * (m.ildFast[kParts - 1] + lean));
        h.tip[0] = t * ob.panL * tl;
        h.tip[1] = t * ob.panR / tl;
    }
    // The later channel waits: the cymbals' time offset, drawn in by the
    // widths; the crashes swing, so theirs varies from stroke to stroke.
    double offset = m.offsetMs + human * m.offsetSpread * scatter(kSeed + o, n, 7);
    if (o >= kCrash1 && o <= kSplash) offset *= c.crashWidth;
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
    if (sheeted) h.life = max(h.life, idiv(3 * e.hop + e.size, e.tick) + 2);
    h.active = true;
    return true;
}

// A note: hit `slot` becomes its stroke. False when the key makes none (a
// choke, or a key the kit does not have).
bool strike(Engine& e, const Kit& k, const Controls& c, int slot, int key, double velocity) {
    e.hit[slot].active = false;
    const double vel = clamp(velocity * 127.0, 1.0, 127.0);
    double tone = vel;  // the velocity its tone is played at
    double trim = 0.0;  // dB
    int recipe = -1;
    double hatAt = -1.0;  // a stick on the hi-hat at this openness
    switch (key) {
        case 21:
            grab(e, kRide1, velocity);
            grab(e, kRide2, velocity);
            return false;
        case 22:
            grab(e, kCrash1, velocity);
            grab(e, kCrash2, velocity);
            grab(e, kCrash3, velocity);
            grab(e, kSplash, velocity);
            grab(e, kBell, velocity);
            return false;
        case 23:
            grab(e, kChina1, velocity);
            grab(e, kChina2, velocity);
            return false;
        case 24:
            recipe = rHatSplash;
            pedal(e, 1.0, false);
            break;
        case 25:
            recipe = c.snareWires > 0.0 ? rSnare1 : rSnare1Off;
            tone = min(vel, k.recipe[recipe].layer[0].vel);
            break;
        case 26:
            pedal(e, c.hatHalf, true);
            hatAt = c.hatHalf;
            break;
        case 27:
        case 39:
            recipe = rSnare1Off;
            break;
        case 28:
            recipe = c.snare2Wires > 0.0 ? rSnare2 : rSnare2Off;
            tone = min(vel, k.recipe[recipe].layer[0].vel);
            break;
        case 29:
            recipe = rSnare2Off;
            break;
        case 30:
            recipe = rRide2Bell;
            break;
        case 31:
            recipe = rRide2Edge;
            break;
        case 32:
            recipe = rCrash3;
            break;
        case 33:
            recipe = rChina2;
            break;
        case 34:
            recipe = rBell;
            break;
        case 35:
            recipe = rKickRound;
            break;
        case 36:
            recipe = rKickHard;
            break;
        case 37:
            recipe = rSnare1Stick;
            break;
        case 38:
            recipe = c.snareWires > 0.0 ? rSnare1 : rSnare1Off;
            break;
        case 40:
            recipe = c.snare2Wires > 0.0 ? rSnare2 : rSnare2Off;
            break;
        case 41:
        case 43:
            recipe = rTomFloor;
            break;
        case 42:
            pedal(e, 0.0, false);
            hatAt = 0.0;
            break;
        case 44:
            recipe = rHatChick;
            pedal(e, 0.0, false);
            break;
        case 45:
            recipe = rTomLow;
            break;
        case 46:
            pedal(e, 1.0, false);
            hatAt = 1.0;
            break;
        case 47:
        case 48:
            recipe = rTomMid;
            break;
        case 49:
            recipe = rCrash1;
            break;
        case 50:
            recipe = rTomHigh;
            break;
        case 51:
            recipe = rRide1;
            break;
        case 52:
            recipe = rChina1;
            break;
        case 53:
            recipe = rRide1Bell;
            break;
        case 54:
            // A light tip on the hi-hat wherever its pedal is.
            hatAt = e.obj[kHat].open;
            trim = -6.0;
            tone = max(vel * 0.7, 1.0);
            break;
        case 55:
            recipe = rSplash;
            break;
        case 56:
            recipe = rCowbell;
            break;
        case 57:
            recipe = rCrash2;
            break;
        case 59:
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
        for (int b = 0; b < kBands; ++b) {
            kk.modal[b] = h.sm[b];
            kk.turb[b] = h.st[b];
            kk.beta[b] = h.sb[b];
            kk.bloomMs[b] = h.sbl[b];
        }
    }
    const double scale = max(ob.decay * ob.decayOff, 0.05);
    const double tight = tightOf(c, o, ob.open);
    const double dt = e.dt;
    for (int b = 0; b < kBands; ++b) {
        const double tm = clamp(sheetRing(k, o, b, ob.open, false), 0.015, 5.0) * scale / tight;
        const double tt = max(0.012, sheetRing(k, o, b, ob.open, true)) * scale / tight;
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
    }
}

// ... and each tick, its bridge: each band's level at the end of the tick,
// in power, by what the sheet's frames do not yet give.
void bridgeSheet(Engine& e, Hit& h, int bands) {
    Obj& ob = e.obj[h.object];
    const int t = (h.age + 1) * e.tick - h.frame;
    if (t >= e.size) {
        h.sheeted = false;
        return;
    }
    const double rise = t <= 0 ? 0.0 : e.rise[t];
    const double lack = max(0.0, 1.0 - rise * rise);
    for (int b = 0; b < bands; ++b) {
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
        ob.bridge[b * 2] += p * h.bl[b] * h.bl[b];
        ob.bridge[b * 2 + 1] += p * h.br[b] * h.br[b];
    }
}

// A stroke's next tick into its piece: the contact into the modes, the next
// share of each band's energy, and at its start what it does to the piece
// and to the other drums.
void tickHit(Engine& e, const Kit& k, const Controls& c, Hit& h) {
    Obj& ob = e.obj[h.object];
    const Model& m = k.model[h.object];
    ob.held = true;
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
        if (h.sheeted) {
            // Strokes on a cymbal add as different sounds do, in power: two
            // of them are 3 dB more noise, not 6. What this one brings to a
            // band that still sounds is the rest of the way to the root of
            // the two squares (to a band at rest, all of it); or a ride
            // played in eighths grows a sheen that no ride has.
            for (int i = 0; i < m.bands * 2; ++i)
                h.af[i] = sqrt(ob.fast[i] * ob.fast[i] + h.af[i] * h.af[i]) - ob.fast[i];
            kickSheet(e, k, c, h);
        }
        if (ob.tipOn) {
            ob.tip[0] += h.tip[0];
            ob.tip[1] += h.tip[1];
        }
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
    if (h.sheeted) bridgeSheet(e, h, m.bands);
    h.age += 1;
    if (h.age >= h.life) h.active = false;
}

// The hi-hat's band decay at its pedal's position, between the measured
// steps (in the logarithm), ms.
double hatDecay(const Kit& k, int b, double open, bool slow) {
    const double at = clamp(open, 0.0, 1.0) * (kSteps - 1);
    const int s = min(floorToInt(at), kSteps - 2);
    const double a = slow ? k.hatSlow[s * kBands + b] : k.hatFast[s * kBands + b];
    const double z = slow ? k.hatSlow[(s + 1) * kBands + b] : k.hatFast[(s + 1) * kBands + b];
    return exp(lerp(log(max(a, 0.01)), log(max(z, 0.01)), at - s));
}

// What a tick keeps of each band's two parts, for the piece's settings, its
// pedal and the hand on it.
void decays(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const bool snare = o == kSnare1 || o == kSnare2;
    // A closed hi-hat held tighter dies faster; a looser one rings on.
    const double tight = tightOf(c, o, ob.open);
    // Looser wires ring longer: a snare's slow part is its wires'.
    const double wire = exp2(1.6 * (0.5 - c.wireTension));
    for (int b = 0; b < m.bands; ++b) {
        const int g = clamp(m.part[b], 0, kParts - 1);
        double fast = m.fastMs[b];
        double slow = m.slowMs[b];
        if (o == kHat) {
            fast = hatDecay(k, b, ob.open, false);
            slow = hatDecay(k, b, ob.open, true);
        }
        const double longer = snare ? wire * ob.decay : ob.decay;
        const double hand = ob.choke * m.choke[g] / 8.686;
        ob.keepFast[b] = exp(-e.dt * (1000.0 * tight / max(fast * ob.decay, 0.05) + hand));
        ob.keepSlow[b] = exp(-e.dt * (1000.0 * tight / max(slow * longer, 0.05) + hand));
    }
    // The modes under a closed pedal or a hand.
    ob.extra = ob.choke * m.choke[0] / 8.686;
    if (o == kHat) {
        const double at = clamp(ob.open, 0.0, 1.0) * (kSteps - 1);
        const int s = min(floorToInt(at), kSteps - 2);
        const double ring =
            exp(lerp(log(max(k.hatModeMs[s], 0.01)), log(max(k.hatModeMs[s + 1], 0.01)), at - s));
        ob.extra += 1000.0 * tight / ring;
    }
}

// A piece's control tick: its pedal, hand and wires a tick on, each band's
// level for the tick (a cymbal's: its noise and its bridge), the tip, the
// modes' steps, and its rest once nothing in it sounds.
void tickObject(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    if (!ob.ringing && !ob.held) {
        ob.level = 0.0;
        return;
    }
    const Model& m = k.model[o];
    const int sp = sheetOf(o);
    const bool sheeted = sp >= 0 && e.sheet[sp].on;
    // The pedal closes or opens over 15 ms; a hand bites over its own time;
    // the wires come on or off over 4 ms.
    if (ob.open != ob.openTo) {
        const double step = e.dt / 0.015;
        ob.open =
            ob.open < ob.openTo ? min(ob.open + step, ob.openTo) : max(ob.open - step, ob.openTo);
        ob.dirty = true;
    }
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
    // The hand's own sound: a little of what the cymbal's low bands (or its
    // sheet) hold.
    if (ob.grabbed > 0.0) {
        const double g = dbToGain(m.grab) * ob.grabbed;
        const double held = sheeted ? 0.1 * e.sheet[sp].top : 0.0;
        for (int b = 0; b < m.bands; ++b) {
            if (m.part[b] > 1) continue;
            for (int ch = 0; ch < 2; ++ch)
                ob.fast[b * 2 + ch] += g * (ob.slow[b * 2 + ch] + held * ob.norm[b]);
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
            double sum = f + s;
            if (sheeted) {
                // The bridge adds in power: it and the noise are different sounds.
                sum = sqrt(f * f + ob.bridge[i]);
                ob.bridge[i] = 0.0;
            }
            const double to = sum * (1.0 + depth * ob.shim[i]);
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
    // The stick's tip: its level for the tick.
    if (ob.tipOn) {
        bool sounding = false;
        for (int ch = 0; ch < 2; ++ch) {
            const double to = ob.tip[ch] * ob.tipKeep;
            ob.tip[ch] = to;
            ob.tipEnv[ch] = ob.tipTo[ch];
            ob.tipTo[ch] = to;
            ob.tipSlope[ch] = (to - ob.tipEnv[ch]) / e.tick;
            if (to > kQuiet || ob.tipEnv[ch] > kQuiet) sounding = true;
        }
        if (sounding) {
            ob.tipLive = true;
            any = true;
        } else if (ob.tipLive) {
            ob.tipLive = false;
            ob.tip.fill(0.0);
            ob.tipEnv.fill(0.0);
            ob.tipTo.fill(0.0);
            ob.tipSlope.fill(0.0);
            ob.tipState.fill(0.0);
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
            ob.cr[j] = r * (ob.br[j] * cd - ob.bi[j] * sd);
            ob.ci[j] = r * (ob.bi[j] * cd + ob.br[j] * sd);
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
    // A cymbal rings while its sheet does or a stroke waits for it; the
    // editor sees the sheet's level too.
    double level = ob.level * e.levelKeep;
    if (sheeted) {
        const Sheet& sh = e.sheet[sp];
        if (sh.live || sh.kicks > 0) any = true;
        level = max(level, 1.41421356237 * sh.top);
    }
    ob.ringing = any || ob.held;
    ob.level = level;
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

// n frames of the stick's tip added to a piece's frames: each channel its
// own noise at its level's ramp through the tip's band, the two mixed as the
// piece's top bands are. It is the stroke where it lands, heard before the
// plate has carried it anywhere: nothing of the piece's filters is in its way.
void runTip(Obj& ob, Array<Frame, kMaxTick>& to, int n) {
    const double b0 = ob.tipB0 * ob.scale;
    const double a1 = ob.tipA1;
    const double a2 = ob.tipA2;
    const double same = ob.mixSame[kParts - 1];
    const double cross = ob.mixCross[kParts - 1];
    double levelL = ob.tipEnv[0];
    double levelR = ob.tipEnv[1];
    const double stepL = ob.tipSlope[0];
    const double stepR = ob.tipSlope[1];
    double l1 = ob.tipState[0];
    double l2 = ob.tipState[1];
    double r1 = ob.tipState[2];
    double r2 = ob.tipState[3];
    int seedL = ob.tipNoise[0];
    int seedR = ob.tipNoise[1];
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
        f.l += same * yl + cross * yr;
        f.r += same * yr + cross * yl;
        ++at;
    }
    ob.tipEnv[0] = levelL;
    ob.tipEnv[1] = levelR;
    ob.tipState[0] = l1;
    ob.tipState[1] = l2;
    ob.tipState[2] = r1;
    ob.tipState[3] = r2;
    ob.tipNoise[0] = seedL;
    ob.tipNoise[1] = seedR;
}

void renderObject(Engine& e, const Kit& k, int o, int at, int n) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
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
    // The modes: each a turn and a decay, plus this tick's strokes.
    if (ob.energy > 0.0 || ob.excited) {
        const int stride = ob.exStride;
        for (int j = 0; j < m.modes; ++j) {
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
            if (gq != 0.0) {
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
    if (ob.tipLive) runTip(ob, e.out, n);
    // Its loudest lately, for the editor.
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
            "and a cowbell on General MIDI's drum keys, in a room, with eight extra outputs.",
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
    Array<double, kObjects * kBands> bloomMost;  // each band's slowest stroke bloom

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
        bloomMost.fill(0.0);
        for (int i = 0; i < kRecipes; ++i) {
            const Recipe& r = kit.recipe[i];
            for (int n = 0; n < r.layers; ++n)
                for (int b = 0; b < kBands; ++b) {
                    const int at = r.object * kBands + b;
                    bloomMost[at] = max(bloomMost[at], r.layer[n].bloomMs[b]);
                }
        }
        double longest = 0.0;
        for (int o = 0; o < kObjects; ++o) {
            const Model& m = kit.model[o];
            const double scale = decayOf(ctl, o);
            for (int j = 0; j < m.modes; ++j) longest = max(longest, m.ms[j] * scale);
            for (int b = 0; b < m.bands; ++b) {
                double ms = o == kHat ? kit.hatSlow[(kSteps - 1) * kBands + b] : m.slowMs[b];
                if (m.sheetModes > 0) {
                    // A sheet's slowest partials ring a little longer than
                    // its band, and its continuum rings on its own.
                    const double turb =
                        o == kHat ? kit.hatTurb[(kSteps - 1) * kBands + b] : m.turbMs[b];
                    ms = max(1.3 * ms, turb);
                    // A bloom slower than the ring is its tail's second
                    // slope, and Decay does not scale it.
                    longest = max(longest, bloomMost[o * kBands + b]);
                }
                longest = max(longest, ms * scale);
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
        if (voiceKey(v) == 26) ctl.hatHalf = hatHalfOpen.routed(0);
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

    // The articulations a click plays, and their keys: 0 the kick's hard
    // beater, 1 its round one, 2 the snare's centre, 3 its ghost ring, 4 a
    // cross-stick, 5 wires off, 6 the second snare, 7 its ghost, 8 its wires
    // off, 9 .. 12 the toms from the floor up, 13 the hi-hat closed, 14 half
    // open, 15 open, 16 the foot's chick, 17 its splash, 18 the bright
    // ride's bow, 19 its bell, 20 the dark ride's bow, 21 its bell, 22 its
    // edge, 23 .. 25 the crashes, 26 and 27 the chinas, 28 the splash, 29
    // the accent bell, 30 the cowbell, 31 .. 33 a hand on the rides, the
    // crashes and the chinas.
    Array<int, 34> artKey = {36, 35, 38, 25, 37, 39, 40, 28, 29, 41, 45, 47, 50, 42, 26, 46, 44,
                             24, 51, 53, 59, 30, 31, 49, 57, 32, 52, 33, 55, 34, 56, 21, 22, 23};

    // The console: each group's first control and how many it has, in the
    // parameters' order (0 Kick Tune .. 60 Output).
    Array<int, 7> groupFirst = {0, 6, 16, 23, 30, 37, 44};
    Array<int, 7> groupCount = {6, 10, 7, 7, 7, 7, 5};
    // Kit, Space and Bus (49 .. 60): their knobs' places.
    Array<double, 12> globalX = {664.0, 738.0, 664.0,  738.0,  986.0,  0.0,
                                 826.0, 906.0, 1072.0, 1144.0, 1072.0, 1144.0};
    Array<int, 12> globalRow = {0, 0, 1, 1, 1, 0, 1, 1, 0, 0, 1, 1};

    // The editor's own state.
    int selGroup = 0;
    int hotCtl = -1;
    int hotPill = -1;
    int hotTab = -1;
    int hotPiece = -1;
    int hotArt = -1;
    double hotVel = 0.0;
    double hotInner = 0.0;  // the zone under the pointer, as shares of the radius
    double hotOuter = 0.0;
    bool hotPedal = false;
    int dragging = 0;  // 1 a knob, 2 a piece held, 3 the hi-hat's pedal, 4 a hand, 5 an output
    int dragCtl = -1;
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

    // On the console now: the chosen group's, and Kit, Space and Bus.
    bool ctlShown(int k) const {
        if (k >= 49) return true;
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
    double tabX(int j) const { return kInsLeft + (kInsRight - kInsLeft) * j / 7.0; }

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
        return clamp(floorToInt((x - kInsLeft) * 7.0 / (kInsRight - kInsLeft)), 0, 6);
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
        const Array<const char*, 7> names = {"KICK", "SNARE", "TOMS", "HI-HAT",
                                             "RIDE", "CRASH", "PERC"};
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
        const bool held = dragging == 2 || dragging == 4;
        const int o = held ? heldPiece : (dragging == 0 ? hotPiece : -1);
        if (k >= 0) {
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
        for (int k = 0; k < kCtls; ++k) {
            if (!ctlShown(k) || k == kSpaceCtl) continue;
            if (ctlChoice(k))
                drawOutput(g, k);
            else
                drawKnob(g, k);
        }
    }

    // The seven groups' tabs: the chosen one in lit brass, each with a lamp
    // that follows its pieces.
    void drawTabs(Canvas& g) {
        const double w = (kInsRight - kInsLeft) / 7.0 - 4.0;
        g.fillStyle(0x000000);
        g.globalAlpha(0.5);
        g.beginPath();
        g.roundRect(kInsLeft - 3.0, kTabTop - 3.0, kInsRight - kInsLeft + 2.0, kTabH + 6.0, 6.0);
        g.fill();
        g.globalAlpha(1.0);
        for (int j = 0; j < 7; ++j) {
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
            g.boldFont(9.0);
            g.textAlign(TextAlign::Center);
            g.textBaseline(TextBaseline::Middle);
            g.fillStyle(on ? 0x221606 : (hot ? kBrassLit : 0xc9ad74));
            groupTitle(g, j, x + w * 0.5 + 3.0, y + kTabH * 0.5 + 0.5);
            // The lamp.
            const double e = groupEnergy(j);
            g.fillStyle(on ? 0x3a2a0c : 0x0a0908);
            g.beginPath();
            g.circle(x + 9.0, y + kTabH * 0.5, 2.6);
            g.fill();
            g.fillStyle(mixColour(on ? 0x6a4c18 : 0x3a3020, on ? 0xfff6d8 : kAmber, e));
            g.beginPath();
            g.circle(x + 9.0, y + kTabH * 0.5, 1.8);
            g.fill();
            if (e > 0.02 && !on) glow(g, x + 9.0, y + kTabH * 0.5, 9.0, kAmber, 0.25 * e, 5);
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
            } else if (dragging == 2) {
                // A stick drawn across the kit plays what it comes to.
                const int o = pieceAt(p.x(), p.y(), p.shift(), false);
                if (o >= 0 && !hitPedal && (o != heldPiece || hitArt != heldArt)) {
                    playNote(heldKey, 0.0, false);
                    strikePiece(o);
                }
            }
            return;
        }
        if (act == PointerAction::Release) {
            if (heldKey >= 0) playNote(heldKey, 0.0, false);
            dragging = 0;
            dragCtl = -1;
            heldKey = -1;
            heldPiece = -1;
            hover(p);
            return;
        }
        if (act == PointerAction::Wheel) {
            const int k = ctlAt(p.x(), p.y());
            const int notches =
                p.wheel() > 0.0 ? max(1, roundToInt(p.wheel())) : min(-1, roundToInt(p.wheel()));
            if (k >= 0 && ctlChoice(k))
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
        heldKey = artKey[hitArt];
        lastPiece = o;
        lastArt = hitArt;
        lastVel = hitVel;
        selGroup = pieceGroup[o];
        playNote(heldKey, heldVel, true);
    }

    void hover(const Pointer& p) {
        const double x = p.x(), y = p.y();
        hotCtl = ctlAt(x, y);
        hotPill = pillAt(x, y);
        hotTab = tabAt(x, y);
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
