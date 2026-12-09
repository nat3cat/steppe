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
// drumhead's and shell's, a ride's low plate modes, a bell's. Each is a
// complex phasor z <- z r e^(jw) + stroke, a rotation and a decay in one
// multiply. A drum's pitch falls after the stroke and its ring is damped
// harder at first, the more so the harder it was struck. Its bands are
// everything that is noise: the stick's or beater's contact, a snare's
// wires, and the hundreds of dense modes of a cymbal, which measured are
// noise with an envelope of its own in each band. A band is noise through a
// two-pole filter, its level the sum of a fast and a slow decaying part
// that strokes add to, each channel with its own noise. A stroke delivers a
// band's energy through a raised-cosine swell whose length is the band's
// bloom: none for a ride's ping, a few hundred milliseconds for the top of
// a crash. The noise passes a high-pass under its lowest band, where the
// modes are, and a lid over its top: a four-pole low-pass that each stroke
// throws open and that closes after it, as a plate's highest partials are
// the first to die. A drum's stroke also pushes the air itself: one short
// cycle, the thud before any mode has turned once.
//
// A ride is a third thing as well: its plate. A ride's bow, measured, is a
// ping and then partials, hundreds of them, each standing apart from its
// neighbours and a harmonic of nothing; noise through a band has no
// partials at all, and sounds like noise. The plate is eight delay lines a
// few milliseconds long that feed each other through a matrix that loses
// nothing (and sends no line back into itself, which would be heard as a
// comb of that line's length), so what a stroke puts in comes round as a
// partial every dozen hertz, where the lines' lengths put them. Each line has an allpass for
// the fraction of its length, an allpass that holds its low partials back
// (a plate's bending waves travel the faster the higher they are), a nested
// allpass that scatters what passes, and its losses: a gain, a shelf, a
// low-pass of one pole and one of two, from the ring measured below 700 Hz,
// above it, at 8 kHz and at 12 kHz. Every one of them only loses, at every
// frequency, so the plate cannot run away; Decay and a hand's choke are more
// loss. A stroke puts in its contact and a few milliseconds of each band's
// noise, to the lines in a pattern that is where it landed; the two
// channels are two sums of the lines with nothing in common. The ride's
// strongest partials are still modes, at their measured frequencies, the
// two of a doublet as two modes that beat, each heard by the right channel
// a measured part of its turn ahead of the left: two microphones apart are
// at two points of a partial's cycle, and a ride with every partial in step
// is mono.
//
// Bronze struck hard is not that simple: its partials feed each other. A
// stroke heats its plate by as much as its layer measured (an edge crash
// far more than a ping on the bow), and the heat goes as the ring does.
// While it lasts, pairs of lines are turned into each other by angles that
// follow the product of two other lines' sound over the lines' power, so
// energy moves between partials at the rates they beat at, whatever the
// level: the wash stops standing still. And the plate goes on taking the
// bands' noise at a level that swells over the layer's time and falls with
// the heat (the simmer): the low partials driving the dense high ones, the
// bloom that arrives after a crash and not with it. Every turn is
// (1 - t^2, 2t) / (1 + t^2), a rotation for any t, so the heat moves energy
// and makes none; the plate is as passive struck hard as struck softly. The
// stick's tip, last, is a few milliseconds of noise through one wide band,
// straight to the output: the wood on the bronze, heard before the plate
// has carried it anywhere.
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
constexpr int kModes = 144;   // a piece's true partials
constexpr int kBands = 22;    // its bands of noise
constexpr int kParts = 3;     // band groups: low, mid and high
constexpr int kLayers = 4;    // dynamic layers of an articulation
constexpr int kRecipes = 35;  // articulations
constexpr int kSteps = 9;     // the hi-hat's measured positions, closed to open
constexpr int kHits = 32;     // strokes delivering at once
constexpr int kMaxTick = 64;  // frames between control updates at 192 kHz
constexpr int kDrums = 7;     // the pieces with heads: they drive each other
constexpr int kFamilies = 7;
constexpr int kLevels = 9;        // the level parameters
constexpr int kOuts = 7;          // the output groups
constexpr int kBuses = 9;         // the main output and Out 1 to Out 8
constexpr int kLines = 8;         // the room's feedback lines
constexpr int kTaps = 4;          // its early reflections
constexpr int kPlates = 10;       // the pieces that may have a plate/cloud: hi-hat to accent bell
constexpr int kWays = 8;          // a plate's lines
constexpr int kCloudLines = 280;  // maximum live sparse partials in a cymbal's wash cloud

constexpr double kFloor = 1e-8;     // an envelope below this is silence
constexpr double kQuiet = 3e-6;     // a band or a mode below this (-110 dB) is put to rest
constexpr double kPlateMost = 6.0;  // ms: the longest a plate's mean line may be
constexpr double kNest = 0.55;      // what a plate's nested allpasses feed round
constexpr double kHeatMost = 8.0;   // the most a plate's strokes can heat it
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
    Array<double, kBands> slow;       // ... and its slow part
    double strike = -120.0;           // dB of the contact itself into the piece's plate
    double place = 0.5;               // where on the plate it lands, 0 at the bell .. 1 at the edge
    Array<double, kParts> bloomRing;  // ms each group's drive of the plate takes to arrive
    Array<double, kBands> ring;       // dB of each band's noise that drives the plate
    double heat = -120.0;     // dB: how far the stroke drives the plate past where it is linear
    double simmer = -120.0;   // dB of its drive that the heated plate goes on taking
    double simmerMs = 100.0;  // ... and how long that takes to arrive
    double tip = -120.0;      // dB of the stick's tip on the bronze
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
    Array<double, kModes> beat;   // beating doublet partner ratio (0: static single partial)
    double modeLiveDb = -120.0;   // dB: subtle live OU breath on struck partials (<= -119: off)
    double modeVaryDb = 0.0;      // dB: per-stroke per-partial level scatter under Humanize
    Array<double, kBands> bandHz;
    Array<double, kBands> bandQ;
    Array<double, kBands> fastMs;   // each band's fast decay
    Array<double, kBands> slowMs;   // ... and its slow one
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
    // The plate: a cymbal's dense partials, a network of short lines with
    // the dispersion of bending waves (plateMs 0: the piece has none).
    double plateMs = 0.0;          // the mean time along one of its lines
    double plateStiff = 0.03;      // how much longer its lowest partials take along a line
    double plateLowMs = 3000.0;    // the ring of its partials below 700 Hz, to 1/e
    double plateMidMs = 1800.0;    // ... of those above
    double plateHighMs = 600.0;    // ... and at 8 kHz
    double plateAirMs = 150.0;     // ... and at 12 kHz
    double plateUneven = 0.0;      // how unevenly its lines lose, 0 .. 0.9: a ring of two speeds
    double plateDriveMs = 3.0;     // how long a stroke's noise drives it
    double plateIldLow = 0.0;      // dB left over right below 3 kHz, past the pan
    double plateIldHigh = 0.0;     // ... and above
    double plateCommon = 0.0;      // what its two channels share, signed
    double plateWander = 0.0;      // radians the coupling of its lines wanders: its shimmer
    double plateWanderHz = 3.0;    // ... and how fast
    double plateHeatMs = 600.0;    // how long a hard stroke's heat lasts in it, to 1/e
    double plateHeatHz = 1500.0;   // how far apart the partials are that its heat couples
    double plateSimmerTilt = 0.0;  // dB the simmer's top stands over its drive's, at 8 kHz
    // The stick's tip: a few milliseconds of noise through one wide band
    // (tipHz 0: the piece has none).
    double tipHz = 0.0;
    double tipQ = 0.8;
    double tipMs = 1.5;  // its decay, to 1/e
    // The live-line cloud: sparse, stochastically nudged quadrature partials driven by
    // each band's slow envelope (cloudShare 0: off).
    double cloudShare = 0.0;      // share of band slow power routed to live lines (0 .. 1)
    double cloudMinHz = 350.0;    // lowest band center routed to cloud
    double cloudMaxHz = 14500.0;  // highest band center routed to cloud
    double cloudDensLow = 26.0;   // live lines per kHz at 1 kHz
    double cloudDensHigh = 18.0;  // live lines per kHz at 10 kHz
    double cloudBwHz = 1.5;       // partial linewidth in Hz (tau = 1 / (pi * bw))
    double cloudGainDb = 8.0;     // log-normal partial level spread, dB
    double cloudPanDb = 6.0;      // zero-mean per-partial stereo ILD scatter, dB
    double cloudCoh = 0.0;        // coherent stroke-kick share on cloud lines (0 .. 1)
};

// Everything fitted.
struct Kit {
    Array<Model, kObjects> model;
    Array<Recipe, kRecipes> recipe;
    Array<double, kSteps * kBands> hatFast;  // the hi-hat's band decays at each step, ms
    Array<double, kSteps * kBands> hatSlow;
    Array<double, kSteps> hatModeMs;       // the longest its plate modes ring at each step
    Array<double, kSteps> hatPlateMs;      // the hi-hat plate's ring at each step, ms
    Array<double, kDrums * kDrums> symDb;  // dB of drum a's stroke that drum b's modes take
    Array<double, kDrums * 2> wireSymDb;   // ... and that each snare's wires take
    Array<double, kFamilies> humanLevel;   // dB: a stroke's deviations, by family
    Array<double, kFamilies> humanHit;     // dB: its hit's brightness
    Array<double, kFamilies> humanBody;    // dB: its body's brightness
    Array<double, kFamilies> humanBands;   // dB: each band
    Array<double, kFamilies> humanDecay;   // a fraction
    Array<double, kFamilies> humanPitch;   // cents
    Array<double, kFamilies> humanPlace;   // dB between the channels
    Array<double, kTaps> tapMs;            // the room's early reflections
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
    bool modeLiveOn = false;  // struck partials use tick-rate beating / live OU modulation
    int modeRng = 0;
    double modeLiveRho = 0.99;
    double modeLiveSig = 0.0;
    double modeLiveAmt = 0.0;
    Buffer<double> beatAng;
    Buffer<double> beatStep;
    Buffer<double> liveR;
    Buffer<double> liveI;
    Buffer<double> mEnvL;
    Buffer<double> mEnvRc;
    Buffer<double> mEnvRs;
    Buffer<double> mSlpL;
    Buffer<double> mSlpRc;
    Buffer<double> mSlpRs;
    Array<double, kMaxTick> push;  // the strokes' own push on the air, this tick
    Array<double, 2> symr;         // what other drums' strokes put into its lowest modes
    double bend = 0.0;             // semitones above rest, now
    double bendKeep = 0.0;         // what a tick keeps of it
    double pitchOff = 0.0;         // semitones off rest for this stroke (humanize)
    double decayOff = 1.0;         // mode ring scale for this stroke (humanize)
    double damp = 0.0;             // the stroke's extra damping, now
    double dampKeep = 0.0;
    double extra = 0.0;       // damping from a closed pedal or a hand, 1/s
    double extraPlate = 0.0;  // hi-hat pedal damping on its plate, 1/s
    double wires = 0.0;       // how far the snare's wires are on, 0 .. 1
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
    // The plate: the contact into it, where it lands, each band's drive
    // and each group's swell.
    double strike = 0.0;
    double place = 0.5;
    Array<int, kParts> swellRing;
    Array<double, kParts> givenRing;
    Array<double, kBands> ar;
    double heat = 0.0;         // what it adds to the plate's heat
    int swellSimmer = 0;       // ticks its simmer takes to arrive
    double givenSimmer = 0.0;  // ... and its share so far
    Array<double, kBands> am;  // each band's simmer
    Array<double, 2> tip;      // the stick's tip, each channel
};

// One line of a plate: a ring, the allpass that makes up the fraction of its
// length, the allpass that holds its low partials back (a plate's bending
// waves travel the faster the higher they are), a nested allpass that
// scatters what passes, and its losses.
struct Way {
    int length = 2;     // whole frames along it
    int inner = 1;      // ... and along its nested allpass
    double part = 0.0;  // the fraction's allpass, and its state
    double partIn = 0.0;
    double partOut = 0.0;
    double stiff = 0.0;  // the dispersion's allpass, and its state
    double stiffIn = 0.0;
    double stiffOut = 0.0;
    double tilt = 1.0;  // its top's loss: a low-pass's step, and its state
    double tiltLow = 0.0;
    double air = 1.0;  // its air's loss: a steeper low-pass, and its state
    double airA1 = 0.0;
    double airA2 = 0.0;
    double air1 = 0.0;
    double air2 = 0.0;
    double shelf = 1.0;    // what it keeps above the shelf
    double low = 0.0;      // ... whose low-pass this is
    double keep = 0.0;     // what it keeps of everything
    double seconds = 0.0;  // the time round it
    double uneven = 0.0;   // its share of the uneven loss, -1 .. 1
    double weight = 0.0;   // how much of a stroke it takes
    double out = 0.0;      // what it gives this frame
};

// A cymbal's plate: eight lines a few milliseconds long that feed each
// other through a matrix that loses nothing, so what a stroke puts in rings
// as hundreds of partials that are not harmonics of anything. Strictly
// passive: every line only loses, at every frequency.
struct Plate {
    Buffer<double> ring;  // the lines, their nested allpasses, the later channel's wait
    int stride = 0;
    int mask = 0;
    int at = 0;
    bool on = false;    // the piece has a plate
    bool live = false;  // it rings
    bool dirty = true;  // its losses need working out
    int quiet = 0;      // ticks it has been under the rest level
    int rest = 1;       // ... and how many put it to rest
    double top = 0.0;   // its lines' level, lately
    Array<Way, kWays> way;
    double shelfStep = 0.0;  // the shelf's low-pass
    // The drive: each band's noise into it, at a level of its own.
    Array<double, kBands> drive;
    Array<double, kBands> simmer;  // ... and what the heated plate goes on taking
    Array<double, kBands> env;
    Array<double, kBands> envTo;
    Array<double, kBands> slope;
    Array<double, kBands> s1;
    Array<double, kBands> s2;
    Array<int, kBands> noise;
    Array<int, kBands> driven;
    double keepDrive = 0.0;
    bool driving = false;
    Array<double, 2> hs;            // the drive's high-pass
    bool hpRun = false;             // ... and whether it runs this tick
    Array<double, kMaxTick> pulse;  // the strokes' contact into it, this tick
    bool pulsed = false;
    // Its two channels: what they share, each one's level below and above
    // 3 kHz, and the later one's wait.
    double same = 1.0;
    double cross = 0.0;
    double lowL = 1.0;
    double lowR = 1.0;
    double highL = 1.0;
    double highR = 1.0;
    double splitStep = 0.0;
    double splitL = 0.0;
    double splitR = 0.0;
    int wait = 0;
    bool leftLate = false;
    // The wander: four pairs of lines turned into each other by an angle
    // that drifts, which moves energy between partials and loses none.
    bool wanders = false;
    double wanderDepth = 0.0;
    double wanderChase = 0.0;
    int wanderPeriod = 1;
    int wanderCount = 0;
    int wanderTurn = 0;
    Array<double, 4> turn;
    Array<double, 4> turnTo;
    Array<double, 4> turnCos;
    Array<double, 4> turnSin;
    // The heat: struck hard, a cymbal's partials feed each other. Its low
    // partials go on driving its dense ones for as long as they are large
    // (the simmer: the drive's noise, at a level that swells and then goes
    // with the heat), and what is in the plate spreads from partial to
    // partial: four more pairs of lines are turned into each other, each
    // by an angle that follows the product of two lines' sound (how far
    // apart their partials beat), as deep as the strokes have heated the
    // plate. A turn loses nothing and adds nothing, whatever its angle.
    double heat = 0.0;       // how far its strokes have driven it
    double heatKeep = 1.0;   // what a tick keeps of that
    bool heated = false;     // it turns this tick
    double heatStep = 0.0;   // the low-pass of the products
    Array<double, 4> swing;  // the products, low-passed: each pair's turn before its depth
    double power = 0.0;      // the lines' mean square lately
    double perPower = 0.0;   // ... and one over it
    double sum = 0.0;        // the squares of this tick's frames so far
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

// A cymbal's live-line cloud: sparse, heavy-tailed, zero-mean-stereo quadrature
// oscillators driven once per control tick by the piece's slow band envelopes.
struct Cloud {
    bool on = false;
    bool live = false;
    bool halfRate = false;
    int count = 0;
    int rng = 0;
    int halfPhase = 0;
    double fsCloud = 48000.0;
    double noiseKeep = 1.0;
    double prevL = 0.0;
    double prevR = 0.0;
    double curL = 0.0;
    double curR = 0.0;
    double top = 0.0;
    Array<int, kBands> bandIn;
    Array<double, kBands> bandRms;
    Array<double, kBands> bandPrevP;
    Array<double, kBands> bandKick;
    Array<double, kBands> bandScale;
    Array<double, kBands> bandPanL;
    Array<double, kBands> bandPanR;
    Buffer<int> lineBand;
    Buffer<double> lineHz;
    Buffer<double> lineE;
    Buffer<double> lineGain;
    Buffer<double> lineGL;
    Buffer<double> lineGRc;
    Buffer<double> lineGRs;
    Buffer<double> lineX1;
    Buffer<double> lineX2;
    Buffer<double> lineCohPh;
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
    Array<Frame, kMaxTick> halfBuf;              // scratch for half-rate cloud rendering
    Array<Array<Frame, kMaxTick>, kParts> part;  // its groups of bands, before they are mixed
    Array<double, kMaxTick> pulse;               // a stroke's contact, this tick
    Array<double, 2 * kBands> wireShape;  // what other drums' strokes put into each snare's wires
    Array<Plate, kPlates> plate;          // the cymbals' plates
    Array<Cloud, kPlates> cloud;          // the cymbals' live-line clouds
    Array<double, kMaxTick> drive;        // what goes into the plate just rendered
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
        m.ms.fill(100.0);
        m.beat.fill(0.0);
    }
    for (int i = 0; i < kRecipes; ++i) {
        Recipe& r = k.recipe[i];
        r.layers = 0;
        for (int n = 0; n < kLayers; ++n) {
            r.layer[n].mode.fill(-120.0);
            r.layer[n].fast.fill(-120.0);
            r.layer[n].slow.fill(-120.0);
            r.layer[n].ring.fill(-120.0);
        }
    }
    k.hatFast.fill(20.0);
    k.hatSlow.fill(200.0);
    k.hatModeMs.fill(1000.0);
    k.hatPlateMs.fill(1000.0);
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

void setBeat(Model& m, int j, double beat) { m.beat[j] = beat; }

void setModeLive(Model& m, double liveDb, double varyDb) {
    m.modeLiveDb = liveDb;
    m.modeVaryDb = varyDb;
}

void setCloud(Model& m, double share, double minHz, double maxHz, double densLow, double densHigh,
              double bwHz, double gainDb, double panDb, double coh) {
    m.cloudShare = share;
    m.cloudMinHz = minHz;
    m.cloudMaxHz = maxHz;
    m.cloudDensLow = densLow;
    m.cloudDensHigh = densHigh;
    m.cloudBwHz = bwHz;
    m.cloudGainDb = gainDb;
    m.cloudPanDb = panDb;
    m.cloudCoh = coh;
}

void setBand(Model& m, int b, int part, double hz, double q, double fastMs, double slowMs) {
    m.part[b] = part;
    m.bandHz[b] = hz;
    m.bandQ[b] = q;
    m.fastMs[b] = fastMs;
    m.slowMs[b] = slowMs;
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

void setPlate(Model& m, double ms, double stiff, double lowMs, double midMs, double highMs,
              double airMs, double uneven, double driveMs) {
    m.plateMs = ms;
    m.plateStiff = stiff;
    m.plateLowMs = lowMs;
    m.plateMidMs = midMs;
    m.plateHighMs = highMs;
    m.plateAirMs = airMs;
    m.plateUneven = uneven;
    m.plateDriveMs = driveMs;
}

void setPlateStage(Model& m, double ildLow, double ildHigh, double common, double wander,
                   double wanderHz) {
    m.plateIldLow = ildLow;
    m.plateIldHigh = ildHigh;
    m.plateCommon = common;
    m.plateWander = wander;
    m.plateWanderHz = wanderHz;
}

void setPlateHeat(Model& m, double ms, double hz, double tilt) {
    m.plateHeatMs = ms;
    m.plateHeatHz = hz;
    m.plateSimmerTilt = tilt;
}

void setTip(Model& m, double hz, double q, double ms) {
    m.tipHz = hz;
    m.tipQ = q;
    m.tipMs = ms;
}

void setHard(Layer& l, double heat, double simmer, double simmerMs, double tip) {
    l.heat = heat;
    l.simmer = simmer;
    l.simmerMs = simmerMs;
    l.tip = tip;
}

void setStrike(Layer& l, double strike, double place, double bloom0, double bloom1, double bloom2) {
    l.strike = strike;
    l.place = place;
    l.bloomRing[0] = bloom0;
    l.bloomRing[1] = bloom1;
    l.bloomRing[2] = bloom2;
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
        l.fast = {-108.0,  -110.09, -11.725, -12.882, -9.1373, -6.0915, -8.998, -107.91,
                  -19.477, -22.865, -108.35, -112.13, -120.0,  -120.0,  -120.0, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-107.68, -107.97, -42.308, -35.712, -106.07, -33.661, -31.598, -28.763,
                  -31.156, -34.87,  -106.84, -107.09, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {-24.322, -105.69, -69.243, -24.695, -9.5103, 0.30082, 0.38176, 6.7597,
                  -4.069,  -22.208, -71.173, -99.124, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-33.121, -107.73, -79.203, -111.36, -31.018, -26.554, -21.709, -25.099,
                  -27.431, -27.516, -19.512, -109.48, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {-105.86, -105.44, -101.7,  -36.741, -1.9955, -4.1469, 0.86725, -82.046,
                  -11.775, -5.0929, -81.684, -96.549, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-50.488, -108.59, -108.14, -50.264, -27.335, -28.788, -30.982, -32.175,
                  -25.882, -30.814, -104.33, -111.38, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {-108.84, -112.66, -40.559, -12.043, -9.2184, -9.2877, -12.865, -107.6,
                  -22.375, -44.799, -107.12, -107.64, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-103.08, -105.13, -67.823, -36.752, -106.68, -26.664, -36.919, -34.473,
                  -34.706, -37.538, -39.092, -108.13, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {-94.373, -109.47, -106.7,  -59.382, -105.69, -0.70762, -11.349, -109.82,
                  -12.595, -44.087, -74.113, -109.87, -120.0,  -120.0,   -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-61.954, 5.918,   -92.394, -67.482, -34.966, -31.305, -23.886, -44.587,
                  -27.306, -38.017, -17.863, -29.627, -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {-106.91, -66.268, -3.0661, -14.032, -12.993, -9.4426, -15.95, -72.033,
                  -20.964, -16.388, -102.43, -107.86, -120.0,  -120.0,  -120.0, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-108.01, -48.532, -24.335, -26.754, -106.29, -66.298, -37.721, -38.429,
                  -36.15,  -40.318, -21.216, -41.32,  -120.0,  -120.0,  -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {-114.01, -95.28,  8.4892,  8.755,   -7.4998, -3.1895, -19.161, -4.8233,
                  -104.09, -10.494, -101.42, -8.927,  -13.342, -92.307, -78.424, -109.11,
                  -83.646, -112.6,  -113.54, -107.24, -120.0,  -120.0};
        l.slow = {-1.0062, -1.5185, -16.163, -1.3573, -6.3054, -78.757, -18.337, -3.057,
                  -9.7761, -12.163, -4.1817, -4.7872, -16.773, -4.2465, -10.494, -17.511,
                  -16.684, -30.265, -116.98, -110.46, -120.0,  -120.0};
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
        l.fast = {8.8239,  -13.283, 11.374,  4.0839,  -2.6074, -2.7669, -10.025, -5.0831,
                  -13.836, -23.379, -20.112, -73.689, -21.074, -6.8323, -21.732, -105.45,
                  -115.7,  -115.17, -106.78, -111.91, -120.0,  -120.0};
        l.slow = {-10.07,  -5.5848, -16.269, -95.649, -19.576, -108.52, -24.899, -35.951,
                  -16.108, -23.592, -16.62,  -9.8704, -24.293, -8.5511, -16.572, -21.904,
                  -18.525, -29.049, -107.38, -106.61, -120.0,  -120.0};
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
        l.fast = {7.1854,  9.8588,  5.436,   8.5232,  -11.701, -8.1213, -3.9969, -7.4954,
                  -12.4,   -11.948, -17.489, -17.042, -12.658, -89.887, -42.153, -92.222,
                  -98.137, -107.9,  -105.63, -106.6,  -120.0,  -120.0};
        l.slow = {-8.0848, -1.979,  -11.214, -27.956, -17.436, -102.73, -25.747, -104.85,
                  -15.845, -41.92,  -22.07,  -11.62,  -38.213, -9.1008, -24.758, -31.713,
                  -18.686, -28.803, -103.45, -109.74, -120.0,  -120.0};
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
        l.fast = {13.661,  13.907,  7.2823,  6.6429,   -109.27, -4.297, -0.23478, -107.37,
                  -92.837, -9.0551, -7.5035, -0.09906, -8.4595, 7.6659, 2.3223,   -97.384,
                  -82.514, -119.35, -103.58, -113.6,   -120.0,  -120.0};
        l.slow = {-3.256,  -103.7,  -5.155,  -35.366, 3.2326,  -33.483, -22.029, -105.39,
                  -94.501, -104.99, -110.53, -13.344, -56.414, -15.878, -10.611, -99.832,
                  -20.127, -40.652, -108.63, -112.1,  -120.0,  -120.0};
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
        l.fast = {-19.259, -119.27, 16.651,  17.064,  -14.891, 12.6,    -5.0389, -120.31,
                  -110.07, -107.96, -111.0,  -111.82, -103.51, -2.1318, -104.28, -107.89,
                  -118.05, -109.02, -109.54, -107.85, -120.0,  -120.0};
        l.slow = {-21.499, -120.9,  -24.007, -23.28,  -18.942, -96.82,  -31.817, -104.46,
                  -117.08, -119.09, -112.64, -104.39, -108.4,  -107.25, -104.77, -101.6,
                  -104.64, -107.47, -108.62, -112.29, -120.0,  -120.0};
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
        l.fast = {5.9729,  -20.722, 19.846,  20.842,  -100.09, -2.1216, -5.4078, -103.29,
                  -103.3,  -114.09, -104.94, -73.885, -114.84, -87.356, -94.552, -106.92,
                  -102.19, -102.99, -108.08, -114.7,  -120.0,  -120.0};
        l.slow = {-8.4874, -83.256, -16.068, -15.16,  -23.127, -106.68, -28.52,  -108.57,
                  -107.54, -103.26, -117.3,  -108.73, -115.03, -111.68, -111.83, -101.46,
                  -113.34, -111.95, -106.76, -98.7,   -120.0,  -120.0};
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
        l.fast = {-5.4426,  -85.728, 15.155,  9.3519,  -0.066619, 10.299,  0.42853, -109.53,
                  -0.70625, -83.598, -91.496, 0.98326, -27.3,     -5.0222, -20.473, -112.87,
                  -98.946,  -110.11, -110.47, -110.33, -120.0,    -120.0};
        l.slow = {-25.143, 4.6218,  -53.736, -32.537, -18.791, -108.85, -11.634, -107.08,
                  -15.909, -17.138, -14.4,   -17.88,  -11.748, -15.02,  -14.006, -15.179,
                  -63.461, -65.322, -111.36, -111.47, -120.0,  -120.0};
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
        l.fast = {11.139,  7.6015,  1.2478,  -2.0684, -6.8085, -8.1205, -14.204, -9.1692,
                  2.8287,  -8.6944, -18.239, 13.45,   10.986,  15.514,  22.998,  -18.06,
                  -22.821, -107.35, -114.9,  -103.75, -120.0,  -120.0};
        l.slow = {-1.1921, -111.35, -114.97, -104.78, -11.386, -19.826, 0.86285, -1.0247,
                  -1.2078, -12.7,   -3.7734, -17.854, -6.4604, -13.37,  -11.841, -63.791,
                  -32.961, -32.255, -113.97, -28.792, -120.0,  -120.0};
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
        l.fast = {18.44,   1.3809,  -5.4353, 10.561,  -0.63372, -4.618,  -110.38, -113.98,
                  -111.87, -105.97, -111.13, -114.11, -2.4475,  -20.866, -1.3236, -1.1878,
                  -110.7,  -99.257, -115.67, -108.0,  -120.0,   -120.0};
        l.slow = {9.8354,  -6.8707, -10.627, -107.48, -103.09, -108.75, 1.2177, -3.7455,
                  -15.003, -21.497, -13.96,  -3.9903, -4.1394, -4.4462, -2.604, -9.8076,
                  -16.932, -27.74,  -109.31, -20.608, -120.0,  -120.0};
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
        l.fast = {14.577,  -18.288, -4.8705, 6.395,   -2.869,  -39.213, -13.068, -18.549,
                  -105.54, -99.665, -11.868, -105.11, -2.5892, -7.5875, -5.104,  -2.6914,
                  -72.091, -111.22, -109.22, -103.59, -120.0,  -120.0};
        l.slow = {0.099693, -16.675, -21.703, -107.97, -96.912, -55.253, -3.9181, -28.107,
                  -10.27,   -30.828, -14.8,   -12.49,  -9.9095, -15.192, -7.5098, -10.669,
                  -23.3,    -33.825, -105.05, -33.192, -120.0,  -120.0};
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
        l.fast = {-104.88, -18.863, -15.583, -99.957, 3.1211,   -0.52111, 2.9473, -4.4089,
                  8.6566,  -1.2803, -27.279, -2.4415, -0.56325, -11.664,  6.4849, 0.44794,
                  -21.616, -103.74, -108.81, -117.57, -120.0,   -120.0};
        l.slow = {-25.545, -15.932, -13.183, -106.2,  -29.27,  -27.201, -14.246, -11.312,
                  -115.58, -17.807, -29.96,  -9.9754, -8.8592, -13.699, -8.968,  -5.715,
                  -17.433, -32.604, -106.84, -31.582, -120.0,  -120.0};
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
        l.fast = {18.034,  -13.443, -36.898, -4.8677, -79.112, -17.415, -1.8831,  -9.1057,
                  7.2518,  -111.69, -99.803, 7.7341,  -8.4809, 8.6425,  -0.85992, 3.561,
                  -107.63, -111.24, -104.97, -99.335, -120.0,  -120.0};
        l.slow = {-78.426, -16.101, -16.224, -33.118, -112.3,  -23.687, -21.7,   -115.97,
                  -94.099, -114.61, -106.07, -100.55, -102.07, -103.91, -110.14, -109.46,
                  -109.95, -106.37, -102.81, -105.99, -120.0,  -120.0};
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
        l.fast = {18.202,  -27.187, -24.478, -16.24,  -54.117, -105.02, -106.38, -11.99,
                  -111.61, -49.027, -77.164, 6.2565,  -12.042, 3.475,   0.87931, -9.9611,
                  -111.09, -108.32, -112.13, -109.82, -120.0,  -120.0};
        l.slow = {-15.182, -34.927, -33.564, -31.818, -45.673, -19.793, -47.08,  -22.91,
                  -89.274, -103.49, -117.26, -94.461, -107.79, -111.82, -104.08, -115.56,
                  -106.31, -113.16, -107.89, -113.73, -120.0,  -120.0};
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
        l.fast = {-46.786, -78.184, -110.65, -114.54, -2.4265, -1.2308, -0.80388, -112.32,
                  -53.81,  -14.06,  -13.224, -106.13, -115.09, -113.1,  -120.0,   -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-60.768, -86.192, -34.636, -24.237, -8.6614, -30.688, -112.77, -115.44,
                  -79.793, -25.028, -110.3,  -110.7,  -102.9,  -94.398, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {-32.816, -16.515, -99.699, -105.65, -18.568, 1.917,   -50.217, -8.5935,
                  -14.162, -4.6504, -4.2542, -27.804, -28.229, -28.646, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-59.376, -28.52, -12.334, -109.88, -29.84,  -9.7746, -69.147, -103.15,
                  -48.606, -15.31, -14.113, -43.656, -43.957, 9.4834,  -120.0,  -120.0,
                  -120.0,  -120.0, -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {11.171,  -105.58, 11.979,  -103.69, -105.6,  -3.5221, -114.76, -102.7,
                  -13.659, -4.5423, -84.135, -14.612, -20.472, -25.755, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-114.26, -105.19, -2.3872, -109.99, -107.53, -21.72,  -11.001, -96.606,
                  -67.088, -18.868, 14.5,    -43.759, -42.76,  -43.646, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {6.8291,  -110.4, -93.902, -13.996, -100.94, 4.891,   -11.159, -105.65,
                  -8.6073, -111.1, -104.97, -113.17, -105.49, -111.79, -120.0,  -120.0,
                  -120.0,  -120.0, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-3.1309, 5.7623,  -21.99,  -8.0879, -107.11, -109.29, -102.05, -110.64,
                  -106.06, -114.57, -111.87, -114.57, -109.56, -111.97, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {8.8924,  -109.07, -0.49173, -0.29687, -37.06,  7.2637,  -0.76467, -17.548,
                  -2.3803, -62.238, -107.39,  -110.3,   -109.51, -107.79, -120.0,   -120.0,
                  -120.0,  -120.0,  -120.0,   -120.0,   -120.0,  -120.0};
        l.slow = {-8.1702, -3.8376, -11.28,  -103.14, -13.033, -23.899, -100.91, -106.31,
                  -111.36, -108.02, -111.74, -109.7,  -114.76, -104.18, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {16.967,  -103.23, -108.73, 13.958,  -99.401, 1.3304,  12.383, -2.1366,
                  -4.0806, 0.94941, 2.8791,  -56.355, -10.732, -109.02, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-10.789, -1.5531, -5.1355, -98.403, -4.3048, -5.9795, -106.07, -110.05,
                  -112.58, -107.83, -105.73, -59.187, -22.126, -91.998, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece7(Kit& k) {
    Model& m = k.model[7];
    setPiece(m, 24, 18, 320.0, -4.6334, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 18733.0, 2662.6);
    setPart(m, 0, 2.3639, -3.7137, -0.42575, 28.333);
    setPart(m, 1, -4.6748, 1.9811, 0.91193, 50.0);
    setPart(m, 2, 5.9883, -5.8519, 0.81489, 143.33);
    setPlate(m, 5.6837, 0.02643, 1579.1, 1763.8, 1656.1, 193.35, 0.83951, 4.4442);
    setPlateStage(m, 1.4436, -3.2366, 0.10036, 0.42024, 2.9425);
    setPlateHeat(m, 155.7, 72.597, 3.3663);
    setTip(m, 14492.0, 0.75329, 3.8026);
    setMode(m, 0, 448.29, 896.26, 0.0, 0.0, 0.75465, 0.0, 0.0);
    setMode(m, 1, 464.83, 721.53, 0.0, 0.0, 0.69972, 0.0, 0.0);
    setMode(m, 2, 477.58, 450.0, 0.0, 0.0, 0.73165, 0.0, 0.0);
    setMode(m, 3, 484.67, 924.9, 0.0, 0.0, 0.70265, 0.0, 0.0);
    setMode(m, 4, 493.77, 786.74, 0.0, 0.0, 0.92695, 0.0, 0.0);
    setMode(m, 5, 499.19, 1080.5, 0.0, 0.0, 1.0256, 0.0, 0.0);
    setMode(m, 6, 512.9, 893.34, 0.0, 0.0, 0.762, 0.0, 0.0);
    setMode(m, 7, 625.05, 990.21, 0.0, 0.0, 0.32422, 0.0, 0.0);
    setMode(m, 8, 633.2, 1117.5, 0.0, 0.0, 0.31906, 0.0, 0.0);
    setMode(m, 9, 1025.1, 691.69, 0.0, 0.0, 0.4513, 0.0, 0.0);
    setMode(m, 10, 1336.3, 661.93, 0.0, 0.0, 0.65182, 0.0, 0.0);
    setMode(m, 11, 1369.4, 675.32, 0.0, 0.0, 0.44504, 0.0, 0.0);
    setMode(m, 12, 1783.1, 718.78, 0.0, 0.0, 0.46419, 0.0, 0.0);
    setMode(m, 13, 1799.2, 1170.9, 0.0, 0.0, 0.69779, 0.0, 0.0);
    setMode(m, 14, 2459.1, 1224.7, 0.0, 0.0, 0.76507, 0.0, 0.0);
    setMode(m, 15, 2946.9, 300.0, 0.0, 0.0, 0.98679, 0.0, 0.0);
    setMode(m, 16, 3216.7, 450.0, 0.0, 0.0, 0.47137, 0.0, 0.0);
    setMode(m, 17, 3439.4, 266.59, 0.0, 0.0, 0.513, 0.0, 0.0);
    setMode(m, 18, 3512.8, 295.91, 0.0, 0.0, 0.57894, 0.0, 0.0);
    setMode(m, 19, 3852.1, 517.81, 0.0, 0.0, 0.59877, 0.0, 0.0);
    setMode(m, 20, 3909.2, 1220.7, 0.0, 0.0, 0.54314, 0.0, 0.0);
    setMode(m, 21, 4198.4, 450.0, 0.0, 0.0, 0.65967, 0.0, 0.0);
    setMode(m, 22, 4567.1, 450.0, 0.0, 0.0, 0.81177, 0.0, 0.0);
    setMode(m, 23, 4837.6, 327.19, 0.0, 0.0, 0.6142, 0.0, 0.0);
    setTurn(m, 0, -0.12908);
    setTurn(m, 1, -0.29347);
    setTurn(m, 2, -0.24732);
    setTurn(m, 3, -0.25437);
    setTurn(m, 4, -0.1104);
    setTurn(m, 5, -0.38464);
    setTurn(m, 6, -0.89358);
    setTurn(m, 7, -0.17009);
    setTurn(m, 8, -0.33649);
    setTurn(m, 9, -0.31099);
    setTurn(m, 10, -1.5635);
    setTurn(m, 11, -0.56473);
    setTurn(m, 12, 0.34548);
    setTurn(m, 13, -0.066772);
    setTurn(m, 14, -0.88329);
    setTurn(m, 15, -0.49438);
    setTurn(m, 16, -0.39124);
    setTurn(m, 17, 0.49859);
    setTurn(m, 18, -0.20332);
    setTurn(m, 19, 0.067534);
    setTurn(m, 20, 0.024388);
    setTurn(m, 21, -0.067327);
    setTurn(m, 22, 0.35669);
    setTurn(m, 23, 0.1026);
    setBand(m, 0, 1, 400.0, 4.0723, 14.144, 400.0);
    setBand(m, 1, 1, 498.71, 4.0723, 16.001, 400.0);
    setBand(m, 2, 1, 621.78, 4.0723, 13.095, 400.0);
    setBand(m, 3, 1, 775.22, 4.0723, 4.4567, 400.0);
    setBand(m, 4, 1, 966.52, 4.0723, 8.8285, 400.0);
    setBand(m, 5, 1, 1205.0, 4.0723, 10.119, 400.0);
    setBand(m, 6, 1, 1502.4, 4.0723, 8.5297, 400.0);
    setBand(m, 7, 1, 1873.2, 4.0723, 51.198, 400.0);
    setBand(m, 8, 1, 2335.4, 4.0723, 40.838, 400.0);
    setBand(m, 9, 1, 2911.7, 4.0723, 58.87, 400.0);
    setBand(m, 10, 2, 3630.2, 4.0723, 51.922, 400.0);
    setBand(m, 11, 2, 4526.1, 4.0723, 40.344, 400.0);
    setBand(m, 12, 2, 5643.0, 4.0723, 73.207, 400.0);
    setBand(m, 13, 2, 7035.6, 4.0723, 49.556, 400.0);
    setBand(m, 14, 2, 8771.8, 4.0723, 32.471, 400.0);
    setBand(m, 15, 2, 10936.0, 4.0723, 44.959, 400.0);
    setBand(m, 16, 2, 13635.0, 4.0723, 61.622, 400.0);
    setBand(m, 17, 2, 17000.0, 4.0723, 43.163, 400.0);
    k.hatFast = {
        10.55,  6.4961, 10.55,  19.063, 24.003, 22.941, 22.941, 22.941, 22.941, 22.941, 31.647,
        31.647, 32.96,  35.534, 35.534, 20.028, 23.371, 15.371, 20.0,   20.0,   20.0,   20.0,
        30.085, 32.749, 31.411, 31.901, 31.901, 49.377, 56.675, 49.377, 56.675, 51.492, 56.675,
        51.492, 58.828, 51.492, 48.198, 37.725, 42.641, 37.725, 20.0,   20.0,   20.0,   20.0,
        30.085, 32.749, 31.411, 31.901, 31.901, 58.371, 80.873, 80.873, 93.553, 96.008, 105.27,
        98.233, 98.233, 93.455, 70.66,  57.019, 50.761, 45.191, 20.0,   20.0,   20.0,   20.0,
        30.085, 32.749, 44.695, 39.812, 72.7,   92.883, 93.501, 92.883, 93.553, 96.008, 105.27,
        103.79, 103.79, 102.36, 95.711, 79.052, 72.661, 66.787, 20.0,   20.0,   20.0,   20.0,
        30.085, 32.749, 44.695, 39.812, 112.02, 128.25, 132.77, 136.39, 149.6,  132.77, 133.3,
        133.3,  124.51, 121.42, 121.42, 105.37, 113.11, 94.326, 20.0,   20.0,   20.0,   20.0,
        30.085, 32.749, 44.695, 39.812, 119.56, 139.65, 156.94, 159.67, 265.25, 265.25, 251.53,
        254.0,  268.19, 255.52, 240.71, 153.22, 121.64, 94.326, 20.0,   20.0,   20.0,   20.0,
        30.085, 32.749, 44.695, 39.812, 119.56, 139.65, 156.94, 159.67, 268.2,  315.18, 251.53,
        254.0,  288.75, 276.64, 240.71, 153.22, 121.64, 94.326, 20.0,   20.0,   20.0,   20.0,
        30.085, 32.749, 44.695, 39.812, 119.56, 139.65, 156.94, 159.67, 268.2,  315.18, 251.53,
        254.0,  288.75, 276.64, 240.71, 153.22, 121.64, 94.326, 20.0,   20.0,   20.0,   20.0,
        30.085, 32.749, 44.695, 39.812, 134.31, 179.92, 403.68, 179.92, 268.2,  399.34, 251.53,
        254.0,  288.75, 276.64, 240.71, 188.02, 121.64, 94.326, 20.0,   20.0,   20.0,   20.0};
    k.hatSlow = {
        57.814, 17.245, 57.814, 34.29,  36.004, 34.412, 34.412, 34.412, 34.412, 34.412, 98.027,
        93.436, 130.84, 106.16, 102.71, 30.042, 57.959, 23.056, 200.0,  200.0,  200.0,  200.0,
        71.805, 69.447, 71.805, 74.066, 74.066, 74.066, 85.013, 74.066, 85.013, 77.237, 98.027,
        93.436, 130.84, 106.16, 102.71, 64.52,  63.962, 56.588, 200.0,  200.0,  200.0,  200.0,
        115.62, 95.579, 110.11, 115.92, 115.92, 115.92, 124.98, 121.31, 282.26, 289.32, 339.24,
        337.14, 315.43, 260.4,  126.67, 85.528, 76.142, 67.786, 200.0,  200.0,  200.0,  200.0,
        144.73, 135.21, 144.73, 132.63, 132.63, 139.32, 140.25, 139.32, 282.26, 289.32, 339.24,
        337.14, 315.43, 260.4,  148.27, 118.58, 108.99, 100.18, 200.0,  200.0,  200.0,  200.0,
        223.49, 192.28, 223.49, 223.49, 230.79, 230.79, 230.79, 230.79, 282.26, 289.32, 339.24,
        337.14, 315.43, 260.4,  182.12, 173.45, 169.66, 158.05, 200.0,  200.0,  200.0,  200.0,
        778.18, 748.4,  768.54, 504.71, 504.71, 407.87, 504.71, 504.71, 424.85, 423.97, 424.4,
        423.97, 423.97, 399.24, 383.29, 372.6,  349.32, 327.49, 200.0,  200.0,  200.0,  200.0,
        778.18, 748.4,  768.54, 732.87, 779.81, 1015.6, 1015.6, 976.49, 906.13, 959.99, 959.99,
        959.99, 914.3,  914.3,  897.6,  864.17, 770.65, 665.34, 200.0,  200.0,  200.0,  200.0,
        1171.8, 1064.8, 1112.8, 1112.8, 1112.8, 1111.2, 1112.8, 1154.0, 1111.2, 1111.2, 1077.5,
        1059.9, 965.85, 916.03, 907.2,  912.79, 770.65, 665.34, 200.0,  200.0,  200.0,  200.0,
        2338.2, 2224.5, 2338.2, 2567.9, 2567.9, 2952.5, 2952.5, 2521.0, 1528.3, 1134.2, 1077.5,
        1059.9, 965.85, 916.03, 907.2,  912.79, 770.65, 665.34, 200.0,  200.0,  200.0,  200.0};
    k.hatModeMs = {46.052, 71.805, 112.87, 139.97, 223.49, 770.95, 770.95, 1112.8, 2338.2};
    k.hatPlateMs = {29.532, 60.784, 107.19, 160.74, 229.18, 350.57, 643.58, 1052.4, 1429.8};
}

void fittedStroke11(Kit& k) {
    Recipe& r = k.recipe[11];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 33.0, -6.3803, -15.0, 0.17571, 0.0, 40.0, 58.267, 13.777);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 1.0464, 124.03);
        setStrike(l, -78.221, 0.50682, 6.5578, 4.4333, 8.8453);
        setHard(l, -7.5731, -50.511, 235.15, -3.9053);
        l.mode = {-37.993, -34.171, -34.11,  -56.276, -49.892, -57.059, -72.449, -46.675,
                  -48.936, -42.241, -37.446, -57.296, -60.501, -49.77,  -27.802, -48.789,
                  -61.528, -55.823, -58.182, -16.113, -39.375, -29.577, -41.44,  -43.185};
        l.fast = {-21.839, -63.887, -8.6179, -29.05,  -35.131, -36.476, -16.526, -35.253,
                  -31.306, -49.048, -12.379, -23.409, -23.781, -43.127, -9.2102, 0.33654,
                  4.9865,  -22.038, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0,  -8.0552, -44.748,
                  -12.631, -31.478, -36.052, -28.42, -45.402, -59.097, -32.767, -43.189,
                  -33.096, -31.775, -120.0,  -120.0, -120.0,  -120.0};
        l.ring = {-21.143, 20.864,  -3.0763, -8.6493, -4.0373, 1.7594, -10.144, -31.097,
                  -15.823, -36.455, -32.483, -28.998, -30.419, -38.37, -32.749, 9.3031,
                  4.8645,  -22.867, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -1.6852, -15.0, 0.17571, 0.0, 40.0, 72.267, 69.312);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 10.862);
        setBloom(l, 2, 3.4837, 65.135);
        setStrike(l, 3.2378, 0.53985, 0.71769, 59.835, 7.4489);
        setHard(l, -26.357, -53.778, 24.308, -2.7647);
        l.mode = {-50.449, -47.385, -37.66,  -38.309, -41.14,  -31.877, -44.246, -54.099,
                  -42.88,  -31.482, -34.437, -69.218, -63.615, -39.957, -48.987, -40.621,
                  -59.698, -27.039, -68.551, -33.47,  -24.677, -56.228, -51.67,  -34.563};
        l.fast = {-42.143, -35.212, -47.271, -27.25,  -37.761, -27.841, -19.46, -35.523,
                  -59.574, -58.946, -15.09,  -7.6089, -21.047, -8.7196, -11.74, -26.237,
                  7.0381,  -1.2652, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0,  -7.7626, -25.057,
                  -10.947, -24.2,   -60.525, -32.89, -29.704, -31.593, -46.938, -16.331,
                  -28.546, -14.445, -120.0,  -120.0, -120.0,  -120.0};
        l.ring = {21.405,  11.725,  -4.5628, 3.6657,  -4.8234, -31.876, -30.902, -1.3222,
                  -18.684, -9.9132, -47.441, -15.083, -32.337, -9.3937, -37.835, -3.523,
                  -31.183, 21.536,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke12(Kit& k) {
    Recipe& r = k.recipe[12];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -4.9411, -13.0, 0.17571, 0.0, 40.0, 63.52, 76.996);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 1.9215, 91.155);
        setBloom(l, 2, 1.697, 68.942);
        setStrike(l, -57.196, 0.57659, 3.9078, 12.023, 5.0676);
        setHard(l, -35.658, -33.268, 48.183, -1.0848);
        l.mode = {-34.937, -39.465, -20.456, -31.056, -53.876, -34.715, -54.64,  -35.509,
                  -23.139, -32.74,  -49.645, -42.539, -44.985, -45.519, -33.681, -44.973,
                  -50.046, -32.172, -32.234, -29.653, -52.145, -33.237, -42.894, -38.327};
        l.fast = {-30.68,  -50.002, 7.0215, -30.219, -18.666, -17.456, -53.44,  -35.888,
                  -30.156, -20.283, -21.24, -15.302, -26.195, -12.456, -13.279, -36.065,
                  0.64555, -8.2508, -120.0, -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -22.588, -45.382,
                  -33.016, -63.186, -50.793, -43.473, -14.451, -28.319, -42.514, -18.794,
                  -62.975, -31.106, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-11.886, -20.79,  -3.069,  -17.979, -22.1,  -31.906, -21.126, -9.8939,
                  -22.924, -16.423, -1.5047, 13.617,  5.2757, -60.3,   -24.122, -4.0002,
                  4.6872,  29.617,  -120.0,  -120.0,  -120.0, -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -3.4324, -13.0, 0.17571, 0.0, 40.0, 69.946, 51.552);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 21.515);
        setBloom(l, 2, 3.4574, 107.32);
        setStrike(l, -53.013, 0.87553, 0.79794, 13.153, 66.522);
        setHard(l, -28.024, -54.121, 77.578, -2.3939);
        l.mode = {-44.094, -23.749, -29.769, -34.98,  -40.566, -47.82,  -39.711, -38.653,
                  -28.259, -57.692, -43.069, -41.934, -24.197, -27.071, -46.958, -28.652,
                  -46.441, -27.484, -22.923, -33.024, -22.172, -28.498, -37.848, -56.824};
        l.fast = {-54.523, 4.9272,  -43.841, -54.912, -36.196, -20.599, -19.419, -16.488,
                  -18.806, -35.653, -25.936, -48.033, -1.9732, -30.132, -35.991, -8.1375,
                  3.2798,  4.1027,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -17.486, -3.4468,
                  -60.966, -55.948, -23.938, -49.667, -29.674, -18.147, -44.211, -5.3474,
                  -4.9933, -19.876, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {4.2762,  -23.776, -14.261, -27.043, 3.1973, -15.46,  -8.7417, -13.976,
                  -60.044, -14.328, -23.662, -29.444, 7.7082, -30.164, 11.863,  28.363,
                  -50.602, -8.6061, -120.0,  -120.0,  -120.0, -120.0};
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
        setBloom(l, 2, 1.0557, 88.12);
        setStrike(l, -89.786, 0.40672, 13.183, 6.0775, 87.218);
        setHard(l, -13.525, -37.154, 34.064, 2.4938);
        l.mode = {-37.976, -26.109, -35.77,  -38.052, -46.248, -49.093, -56.147, -65.601,
                  -83.592, -78.357, -28.364, -20.412, -37.273, -39.344, -58.759, -58.982,
                  -57.436, -66.595, -45.201, -14.152, -23.92,  -31.29,  -31.119, -31.495};
        l.fast = {10.727,  -34.877, -27.418, -36.96,  -28.446, -17.571, -6.853, -13.903,
                  -40.297, -50.616, -13.451, -58.254, -36.323, -5.5535, -9.432, -0.58308,
                  2.5545,  -32.25,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -46.296, -39.017,
                  -15.689, -49.946, -49.141, -49.031, -35.028, -31.186, -5.978,  -61.871,
                  -53.277, -34.623, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-45.358, -4.0884, -8.5466, -17.97,  -26.612, -43.845, -38.482, -34.548,
                  -40.282, 10.048,  10.681,  -14.112, -62.687, -33.111, -57.516, -31.364,
                  -31.601, 22.136,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -6.9342, -13.0, 0.11081, 0.0, 40.0, 71.337, 50.401);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 3.7614, 28.905);
        setBloom(l, 2, 2.3917, 98.083);
        setStrike(l, -23.937, 0.57549, 1.9763, 2.1277, 0.78143);
        setHard(l, -26.467, -26.042, 51.497, 5.3953);
        l.mode = {-20.418, -33.612, -45.569, -35.362, -59.684, -48.241, -39.457, -52.88,
                  -54.037, -30.579, -37.868, -32.746, -19.35,  -44.384, -72.002, -46.683,
                  -43.014, -52.345, -21.128, -15.723, -31.798, -31.231, -21.465, -28.566};
        l.fast = {-41.367, -51.162, 4.1386,  -28.338, -40.854, -41.143, -11.794, -43.923,
                  -14.189, -21.72,  0.55897, -2.7851, -6.0737, 2.5522,  -18.789, -9.4416,
                  10.087,  9.1493,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -29.663, -6.8257,
                  -57.936, -36.398, -48.916, -29.984, -34.993, -40.301, -18.521, -15.823,
                  -7.4866, -9.9141, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {26.651,  14.709,   2.3659,  -0.9599, -18.122, 5.0303,  -15.417, -10.567,
                  -35.402, -0.80034, -15.096, 15.482,  -58.674, -7.4838, 25.022,  -14.287,
                  -21.089, 15.151,   -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke14(Kit& k) {
    Recipe& r = k.recipe[14];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -8.1007, -13.0, 0.17571, 0.0, 40.0, 39.131, 25.427);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 12.015);
        setBloom(l, 2, 0.97349, 70.523);
        setStrike(l, -37.228, 0.87347, 1.4184, 2.9135, 2.6239);
        setHard(l, -14.559, -38.14, 29.924, -6.4965);
        l.mode = {-35.158, -29.517, -66.646, -27.056, -65.346, -47.34,  -40.953, -63.482,
                  -31.495, -50.402, -25.228, -28.824, -50.135, -36.76,  -30.255, -59.91,
                  -47.692, -37.144, -47.522, -37.415, -73.834, -27.391, -39.192, -48.32};
        l.fast = {-45.594, -54.933, 7.1994,  -37.938, -10.075, -29.913, -25.994, -27.2,
                  -12.924, -41.749, -46.179, -22.094, -62.954, 0.34843, 5.6357,  -22.699,
                  -3.2738, 2.7418,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -10.583, -34.279,
                  -51.077, -51.924, -25.268, -46.184, -37.841, -28.168, -45.206, -17.926,
                  -37.416, -10.609, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-10.797, -5.9375, 8.1468,  -62.299, -2.7068, 4.0272,  -24.109,    -15.12,
                  -40.98,  9.1403,  -50.111, -34.609, 12.653,  -45.478, -0.0098441, -12.173,
                  8.9931,  -20.995, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -5.9129, -13.0, 0.17571, 0.0, 40.0, 7.2995, 69.843);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 12.345, 111.25);
        setBloom(l, 2, 6.7705, 109.02);
        setStrike(l, -83.798, 0.30354, 9.5475, 27.654, 1.4314);
        setHard(l, -7.5846, -37.697, 24.009, -0.60053);
        l.mode = {-37.268, -26.282, -24.793, -30.07,  -50.2,   -47.854, -53.297, -36.324,
                  -50.761, -37.597, -27.88,  -58.195, -23.815, -49.753, -37.319, -28.351,
                  -42.316, -28.304, -60.042, -21.007, -14.853, -39.24,  -36.694, -57.075};
        l.fast = {-2.0748, -17.574, -6.1833, -27.556, -57.763, -0.18449, -59.684, -19.414,
                  -8.1547, -10.402, -23.032, -10.011, 4.6315,  5.3759,   -3.9053, -4.1974,
                  -7.2024, 5.8353,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0, -120.0,  -120.0, -120.0,  -120.0,  -4.9661, -12.471,
                  -17.53,  -21.86, -39.032, -18.83, -42.942, -33.379, -11.636, -38.132,
                  -8.1449, -26.88, -120.0,  -120.0, -120.0,  -120.0};
        l.ring = {23.901,  17.962,  -13.437, 9.6355,  -40.751, -25.924, -3.4338, -25.685,
                  -5.6724, -16.785, -12.794, -51.331, -3.8736, -26.179, 11.134,  -21.298,
                  26.571,  1.6977,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke15(Kit& k) {
    Recipe& r = k.recipe[15];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -0.27825, -13.0, 0.17571, 0.0, 40.0, 74.685, 12.908);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 31.844, 101.74);
        setBloom(l, 2, 0.80197, 99.485);
        setStrike(l, -27.408, 0.30232, 1.3125, 0.94924, 1.1264);
        setHard(l, -14.753, -56.139, 31.534, -3.5652);
        l.mode = {-62.532, -27.124, -58.68,  -42.541, -54.075, -44.536, -57.492, -43.89,
                  -59.871, -45.394, -61.302, -26.887, -43.559, -47.574, -58.543, -67.86,
                  -38.768, -46.716, -52.182, -18.87,  -44.032, -37.18,  -80.26,  -25.978};
        l.fast = {-2.3405, -5.6631, -40.003, -41.707, -17.502, -51.534, -49.634, -43.345,
                  -30.444, -22.956, -32.227, -36.089, -43.446, -21.057, -11.484, -17.095,
                  -6.9403, -10.181, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -21.015, -49.327,
                  -25.442, -30.537, -25.132, -33.497, -55.553, -24.142, -8.4546, -39.302,
                  -49.204, -30.842, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {6.3595,  -34.534, -0.91629, -19.379, -16.118, -28.977, -46.674, -24.236,
                  -20.262, -15.528, 2.3822,   -42.25,  -16.943, -23.995, -8.8273, -63.052,
                  -34.97,  -21.818, -120.0,   -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -9.841, -13.0, 0.17571, 0.0, 40.0, 54.859, 16.47);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 34.443);
        setBloom(l, 2, 1.6904, 87.347);
        setStrike(l, -61.514, 0.35092, 82.623, 2.6253, 27.89);
        setHard(l, -11.195, -60.27, 82.735, -13.622);
        l.mode = {-18.378, -37.4,   -54.835, -26.383, -35.795, -34.256, -35.298, -41.034,
                  -13.782, -37.313, -17.75,  -21.238, -16.394, -43.795, -34.899, -49.914,
                  -28.795, -38.826, -22.033, -18.5,   -21.972, -7.534,  -38.987, -2.335};
        l.fast = {-4.3568, 7.204,   -11.516, -48.244, -34.669,  -32.122, -40.022, 5.8349,
                  -18.074, -53.94,  1.5714,  -6.2916, -0.87661, 3.3978,  -25.807, 13.779,
                  8.7475,  -10.551, -120.0,  -120.0,  -120.0,   -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0,  -22.228, -25.931,
                  -15.656, -16.42,  -7.1312, -48.02, -16.615, -19.805, -30.641, -36.69,
                  -28.339, -22.133, -120.0,  -120.0, -120.0,  -120.0};
        l.ring = {28.454, 12.88,   -2.3007, -1.3584, -7.2945, -8.4715, -4.0348, -19.603,
                  1.0767, 2.8397,  -41.267, -15.598, -38.789, 22.499,  -5.9276, 4.9043,
                  1.8508, -20.381, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke16(Kit& k) {
    Recipe& r = k.recipe[16];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -10.966, -13.0, 0.061145, 0.0, 40.0, 13.34, 32.153);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 121.99);
        setBloom(l, 2, 0.0, 60.012);
        setStrike(l, -8.2373, 0.3098, 2.7412, 0.92976, 9.7584);
        setHard(l, -32.421, -36.547, 53.725, 8.7831);
        l.mode = {-45.833, -32.361, -16.875, -61.774, -50.72,  -52.11,  -51.791, -44.915,
                  -48.773, -54.534, -32.42,  -32.942, -48.048, -38.214, -50.872, -36.107,
                  -47.411, -38.458, -20.051, -26.164, -26.957, -27.704, -46.83,  -29.453};
        l.fast = {1.354,   -14.483, -13.295, -40.101, -15.08,  -4.0693, -1.0352, -21.419,
                  -14.652, -53.351, -20.485, -3.1515, -7.2187, 1.7922,  -3.6344, -5.5343,
                  -7.8376, -27.221, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -16.061, -10.646,
                  -19.63,  -61.689, -35.789, -26.725, -54.836, -23.399, -35.973, -19.972,
                  -9.7237, -14.637, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {26.555, -26.588, -15.073, -32.973, -22.847, 5.3145, -34.143, -32.345,
                  -8.929, 10.417,  12.564,  -43.64,  -41.7,   1.1576, -9.9704, 1.5891,
                  24.839, -18.372, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -6.3862, -13.0, 0.17571, 0.0, 40.0, 16.404, 16.887);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 17.791);
        setStrike(l, -20.03, 0.37623, 37.375, 18.623, 0.77475);
        setHard(l, -29.385, -57.089, 49.242, -3.3778);
        l.mode = {-31.831, -22.34,  -38.541, -41.67,  -36.02,  -69.507, -38.701, -38.19,
                  -47.625, -40.709, -32.787, -17.914, -28.988, -58.547, -43.516, -23.983,
                  -30.385, -17.816, -36.609, -28.584, -39.34,  -29.005, -47.906, -41.504};
        l.fast = {-5.7099, -49.578, -33.328, -45.582, -49.153, -26.273, -21.161, -13.291,
                  -23.511, -62.167, -9.3738, -45.859, -7.9937, -35.026, -46.983, -52.957,
                  -1.9026, -6.1117, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -6.4211, -13.006,
                  -33.37,  -49.212, -10.171, -8.2742, -17.876, -16.367, -27.783, -11.009,
                  -6.5076, -28.966, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-4.7587, 23.539, 27.085, -22.467, -43.661, -8.6814, -6.266, -28.416,
                  -20.252, -43.8,  13.946, -38.699, -11.531, -1.1535, 23.909, 15.948,
                  4.5088,  24.97,  -120.0, -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke17(Kit& k) {
    Recipe& r = k.recipe[17];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -5.6786, -13.0, 0.17571, 0.0, 40.0, 53.23, 27.253);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 115.11);
        setBloom(l, 2, 0.0, 89.13);
        setStrike(l, -25.924, 0.64789, 2.0843, 1.7771, 1.3523);
        setHard(l, -28.547, -73.625, 26.922, 7.3024);
        l.mode = {-35.74,  -25.995, -52.06,  -40.335, -28.512, -32.711, -38.57,  -25.601,
                  -33.166, -67.169, -42.629, -29.175, -62.587, -35.084, -33.45,  -31.829,
                  -51.383, -66.759, -45.716, -49.459, -72.577, -81.624, -59.573, -63.514};
        l.fast = {12.671,  -33.789, -32.48,  -61.53,  -29.27,  -22.102, -25.406, -49.435,
                  -2.0775, -24.652, -17.708, -21.312, -33.186, -10.472, -35.715, -28.022,
                  -7.8414, -39.906, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0, -120.0,  -120.0,  -120.0,  -16.893, -19.614,
                  -33.203, -35.422, -30.32, -22.866, -45.042, -23.427, -44.878, -26.608,
                  -16.666, -21.63,  -120.0, -120.0,  -120.0,  -120.0};
        l.ring = {1.5882,  -16.631, -43.147, -20.3,  -24.742, 6.0707,  -29.932, -6.0205,
                  0.07661, -48.685, 9.6711,  7.2436, -37.4,   -26.664, 1.4051,  7.5325,
                  -10.039, 26.471,  -120.0,  -120.0, -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -3.1554, -13.0, 0.17571, 0.0, 40.0, 58.502, 93.68);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 107.88);
        setBloom(l, 2, 0.0, 12.982);
        setStrike(l, -29.754, 0.34971, 1.6781, 16.591, 1.8858);
        setHard(l, -29.137, -73.243, 20.819, -4.579);
        l.mode = {-38.971, -18.772, -65.037, -59.614, -43.454, -71.734, -62.388, -66.253,
                  -81.567, -61.352, -28.849, -54.582, -33.109, -41.997, -68.878, -50.951,
                  -61.175, -68.768, -57.802, -24.049, -50.053, -67.166, -25.112, -42.037};
        l.fast = {-4.5558, -6.0698, -25.149, -25.984, -57.666, -28.033, -35.233, -22.151,
                  -39.668, -21.792, -47.695, -5.8788, -54.486, -35.431, -6.0507, -13.183,
                  -31.025, -6.262,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0, -3.4679, -22.224,
                  -12.416, -7.513,  -22.282, -16.07, -14.284, -12.33, -9.3576, -9.5191,
                  -33.941, -24.564, -120.0,  -120.0, -120.0,  -120.0};
        l.ring = {-21.622, 18.001,  25.507, -43.578, 10.386, 11.366,  -16.004, 3.5164,
                  -38.395, -33.793, -13.27, 10.477,  10.982, -7.1275, 13.966,  -5.9461,
                  2.044,   -7.5569, -120.0, -120.0,  -120.0, -120.0};
    }
}

void fittedStroke18(Kit& k) {
    Recipe& r = k.recipe[18];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -5.304, -13.0, 0.17571, 0.0, 40.0, 89.667, 12.267);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 127.66);
        setBloom(l, 2, 0.0, 12.267);
        setStrike(l, -35.568, 0.063442, 128.35, 10.395, 1.129);
        setHard(l, -16.286, -57.599, 24.187, 5.3322);
        l.mode = {-38.944, -37.066, -56.99,  -24.083, -55.669, -55.853, -61.907, -18.606,
                  -47.108, -36.439, -80.057, -24.51,  -55.446, -32.001, -32.738, -66.287,
                  -42.525, -20.877, -49.542, -55.974, -45.027, -47.738, -25.625, -75.449};
        l.fast = {5.7905,  -47.551, -47.391, -37.244, -17.072, -26.816, -37.352, -14.324,
                  -49.698, -47.134, -50.302, -46.146, -34.736, -17.76,  -2.8819, -12.791,
                  -6.4101, -52.566, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -4.0493, -35.018,
                  -36.305, -29.85,  -29.911, -15.891, -40.978, -7.3984, -52.137, -29.092,
                  -52.485, -41.666, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-22.659, 14.15,   17.187,  -27.451, -21.998, 2.1147,  -21.753, -31.636,
                  -21.185, -22.879, -34.434, -9.3159, -23.394, -47.221, -24.647, -7.5887,
                  -60.193, -36.659, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -6.515, -13.0, 0.17571, 0.0, 40.0, 25.559, 63.136);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 21.607);
        setStrike(l, -30.071, 0.24236, 3.4617, 1.2492, 4.6816);
        setHard(l, -23.651, -56.432, 26.992, 3.7779);
        l.mode = {-19.545, -34.302, -65.969, -36.053, -56.57,  -19.126, -58.151, -41.59,
                  -38.595, -41.068, -34.711, -64.248, -36.888, -78.288, -41.736, -21.947,
                  -59.971, -20.481, -23.511, -45.37,  -41.56,  -9.2919, -54.372, -66.615};
        l.fast = {-7.4918, -35.342, -14.078, -48.66,  -46.231, -23.314, -15.216, -51.33,
                  -51.013, -40.666, -32.823, -24.009, -62.09,  -36.826, -39.554, -15.409,
                  1.4615,  -43.791, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0, -20.441, -12.244,
                  -14.46,  -45.159, -10.125, -16.138, -29.597, -20.66, -7.1661, -15.523,
                  -12.464, -23.025, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {18.441,  24.536,  11.317, -19.813, 2.2325,  19.063, -8.5369, -20.198,
                  -19.795, -19.894, 17.046, 13.668,  -38.531, 6.6529, -14.212, -13.268,
                  -16.915, 14.597,  -120.0, -120.0,  -120.0,  -120.0};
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
        setBloom(l, 2, 0.0, 13.275);
        setStrike(l, -46.431, 0.58695, 2.1583, 16.213, 16.952);
        setHard(l, -32.165, -52.159, 92.699, 14.757);
        l.mode = {-16.227, -33.481, -43.899, -38.073, -50.939, -32.049, -17.723, -8.1179,
                  -31.708, -23.834, -21.065, -24.615, -40.592, -47.381, -24.402, -16.507,
                  -68.853, -30.378, -41.175, -19.674, -10.706, -17.001, -43.096, -30.766};
        l.fast = {-16.927, -41.837, -50.099, -35.249, -49.608, -47.289, -7.3785, -28.416,
                  -35.658, -39.84,  1.7816,  -42.972, -49.405, 6.8257,  -7.2321, -16.739,
                  11.266,  -31.609, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0, -120.0,  -24.707, -30.934,
                  -31.372, -54.385, -55.939, -17.668, -50.3,  -39.849, -45.659, -43.351,
                  -49.68,  -24.074, -120.0,  -120.0,  -120.0, -120.0};
        l.ring = {-21.266, -3.7177, 21.908,  -9.0777, -50.478, -33.792, 10.989,  -5.1903,
                  13.911,  -19.963, -31.831, -6.4295, 2.3054,  -8.6104, -36.167, 1.3617,
                  -20.827, -42.04,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 70.0, -16.88, -7.0, 0.17571, 0.0, 40.0, 18.009, 27.419);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 28.409);
        setStrike(l, -15.163, 0.33154, 22.453, 0.61273, 0.67272);
        setHard(l, -19.485, -43.48, 34.022, 13.206);
        l.mode = {-2.7228, -47.174, -43.952, -39.351, -38.554, -19.392, -17.636, -28.453,
                  -9.7595, -38.582, -15.58,  -21.892, -45.681, -41.927, -13.404, -22.824,
                  -22.749, -41.191, -34.104, -23.671, -19.165, -25.465, -38.749, -28.726};
        l.fast = {11.646,  -17.095, -29.321, -58.609, -27.196, -18.769, -1.7098, -44.6,
                  -29.374, -45.196, -10.213, -21.916, -22.484, -5.968,  0.65112, 3.1078,
                  18.215,  -16.534, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0, -15.253, -33.571,
                  -18.068, -52.049, -33.684, -33.171, -21.056, -14.09, -45.271, -47.372,
                  -52.44,  -48.506, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {29.379,  24.81,   -4.1804, -9.354, -50.42,  -16.912, -5.5575, -30.519,
                  -49.485, -31.824, 9.1637,  1.0076, 0.43856, -43.265, -32.256, -23.52,
                  0.88906, -20.277, -120.0,  -120.0, -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 108.0, -13.476, -12.0, 0.17571, 0.0, 40.0, 1.1192, 24.661);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 38.912);
        setStrike(l, -62.552, 0.48242, 4.0127, 3.2826, 66.152);
        setHard(l, -24.93, -62.87, 30.425, -19.689);
        l.mode = {-1.1556, -14.25,  -24.094, -37.369, -54.602, -16.877, -14.524, -13.929,
                  -43.407, -34.58,  -25.823, -35.111, -45.798, -31.12,  -33.479, -31.65,
                  -42.872, -56.326, -33.896, -3.6429, -9.1215, -22.017, -15.367, -12.846};
        l.fast = {8.6212,  -33.495, -9.1006, -49.567, -38.007, -49.523, -12.096, -14.311,
                  -64.398, -40.02,  10.572,  -10.389, -1.2044, -3.6458, -23.051, -2.323,
                  13.257,  -5.9192, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -11.617, -20.857,
                  -17.819, -29.254, -31.643, -45.939, -49.639, -34.449, -30.731, -3.6571,
                  -39.599, -23.451, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {17.206,  11.704,  -23.868, -39.981, -37.137, 17.082,  14.937,  -27.186,
                  8.219,   -55.858, 23.207,  -18.454, 14.762,  -12.862, -3.1443, -29.364,
                  -56.835, 1.6173,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke20(Kit& k) {
    Recipe& r = k.recipe[20];
    setRecipe(r, 7, 1, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 50.0, 4.5841, -19.0, 0.17571, 0.0, 40.0, 24.285, 46.405);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 31.654);
        setBloom(l, 2, 30.539, 55.338);
        setStrike(l, -52.492, 0.2092, 2.6992, 3.2491, 37.752);
        setHard(l, 0.30411, -16.48, 134.17, -8.9037);
        l.mode = {-48.357, -43.834, -33.659, -45.307, -50.727, -46.68,  -62.923, -55.344,
                  -75.614, -60.705, -44.957, -52.516, -52.078, -76.849, -52.418, -39.666,
                  -39.926, -55.014, -78.567, -45.363, -38.668, -59.835, -28.459, -25.421};
        l.fast = {-30.2,   -11.267, -7.0896, -17.141, -24.209, -21.421, -41.199, -13.894,
                  -19.348, -37.799, -24.668, -28.583, -47.157, -35.508, -38.938, -0.78203,
                  -16.929, -4.2402, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0,  -11.518, -36.416,
                  -48.915, -29.031, -39.379, -61.21, -37.345, -48.724, -58.178, -48.295,
                  -49.478, -39.479, -120.0,  -120.0, -120.0,  -120.0};
        l.ring = {14.959,  -5.1182, -53.057, 6.0959,  -5.7855, -35.158, -41.297, -28.603,
                  -20.661, 4.9031,  -20.212, -34.496, -52.717, -21.06,  -22.835, -24.03,
                  -9.301,  -40.68,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke21(Kit& k) {
    Recipe& r = k.recipe[21];
    setRecipe(r, 7, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 114.0, -5.842, -20.0, 0.17571, 0.0, 40.0, 18.021, 30.824);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 13.577);
        setStrike(l, -58.697, 0.40617, 3.8419, 2.7363, 3.1229);
        setHard(l, -36.427, -35.343, 57.346, -10.151);
        l.mode = {-28.794, -27.107, -27.362, -20.252, -23.972, -26.157, -29.655, -41.577,
                  -43.696, -31.438, -25.098, -24.082, -29.4,   -38.129, -31.388, -25.118,
                  -29.414, -24.109, -25.546, -14.47,  -27.268, -21.066, -28.867, -30.187};
        l.fast = {6.0677,  -27.128, -0.33694, -22.336, -31.136, -9.7531, -18.554, -24.491,
                  -18.851, -56.64,  -24.114,  -5.9153, -7.9209, -1.7905, -17.513, -16.029,
                  -1.0091, -12.315, -120.0,   -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -37.235, -43.126,
                  -25.925, -26.333, -28.194, -27.334, -44.713, -40.849, -32.609, -39.793,
                  -43.395, -47.438, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {10.374,  -23.05,  5.2569,  -19.902, -16.205, -35.089, -9.9547, -16.378,
                  1.0684,  0.96501, -11.332, 5.9732,  -41.19,  -21.317, -12.663, -27.982,
                  -8.5486, -38.31,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece8(Kit& k) {
    Model& m = k.model[8];
    setPiece(m, 144, 18, 250.0, -8.0, 0.12, 0.1, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 17589.0, 488.91);
    setPart(m, 0, 0.0, 0.5, 0.25, 28.333);
    setPart(m, 1, -1.5, -1.5, 0.15, 50.0);
    setPart(m, 2, -1.5, -1.0, 0.1, 143.33);
    setTip(m, 13259.0, 0.56869, 4.2826);
    setModeLive(m, -10.613, 3.0);
    setCloud(m, 0.85, 400.0, 14000.0, 14.0, 10.0, 2.9726, 8.0, 5.5, 0.0);
    setMode(m, 0, 321.53, 1867.9, 0.0, 0.0, 0.90139, 0.0, 0.0);
    setMode(m, 1, 356.21, 1872.2, 0.0, 0.0, 0.87859, 0.0, 0.0);
    setMode(m, 2, 366.97, 3174.5, 0.0, 0.0, 1.6017, 0.0, 0.0);
    setMode(m, 3, 376.0, 3024.3, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 4, 391.02, 4800.0, 0.0, 0.0, 1.2482, 0.0, 0.0);
    setMode(m, 5, 415.25, 912.32, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 6, 425.42, 2099.1, 0.0, 0.0, 1.1064, 0.0, 0.0);
    setMode(m, 7, 458.64, 260.11, 0.0, 0.0, 1.2189, 0.0, 0.0);
    setMode(m, 8, 470.2, 300.96, 0.0, 0.0, 1.1979, 0.0, 0.0);
    setMode(m, 9, 479.0, 1968.4, 0.0, 0.0, 2.0159, 0.0, 0.0);
    setMode(m, 10, 485.48, 3364.8, 0.0, 0.0, 1.5904, 0.0, 0.0);
    setMode(m, 11, 496.01, 2946.2, 0.0, 0.0, 1.8598, 0.0, 0.0);
    setMode(m, 12, 502.72, 2946.2, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 13, 557.27, 1324.3, 0.0, 0.0, 1.5444, 0.0, 0.0);
    setMode(m, 14, 576.34, 4172.2, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 15, 587.58, 4800.0, 0.0, 0.0, 1.329, 0.0, 0.0);
    setMode(m, 16, 593.91, 1048.0, 0.0, 0.0, 0.99551, 0.0, 0.0);
    setMode(m, 17, 602.91, 1414.6, 0.0, 0.0, 0.49321, 0.0, 0.0);
    setMode(m, 18, 633.48, 787.13, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 19, 642.54, 1625.8, 0.0, 0.0, 1.9098, 0.0, 0.0);
    setMode(m, 20, 652.4, 1985.1, 0.0, 0.0, 1.0173, 0.0, 0.0);
    setMode(m, 21, 666.96, 2759.1, 0.0, 0.0, 1.5767, 0.0, 0.0);
    setMode(m, 22, 841.75, 1181.0, 0.0, 0.0, 0.49712, 0.0, 0.0);
    setMode(m, 23, 876.24, 808.6, 0.0, 0.0, 0.76765, 0.0, 0.0);
    setMode(m, 24, 882.27, 796.9, 0.0, 0.0, 0.4821, 0.0, 0.0);
    setMode(m, 25, 909.67, 883.45, 0.0, 0.0, 0.71472, 0.0, 0.0);
    setMode(m, 26, 944.84, 1320.8, 0.0, 0.0, 0.72329, 0.0, 0.0);
    setMode(m, 27, 997.35, 2358.2, 0.0, 0.0, 0.61461, 0.0, 0.0);
    setMode(m, 28, 1231.0, 2703.1, 0.0, 0.0, 0.8037, 0.0, 0.0);
    setMode(m, 29, 1237.0, 1874.1, 0.0, 0.0, 0.80883, 0.0, 0.0);
    setMode(m, 30, 1304.4, 1220.1, 0.0, 0.0, 0.95386, 0.0, 0.0);
    setMode(m, 31, 1343.3, 1629.5, 0.0, 0.0, 1.49, 0.0, 0.0);
    setMode(m, 32, 1444.2, 1928.4, 0.0, 0.0, 0.87331, 0.0, 0.0);
    setMode(m, 33, 1568.9, 2499.4, 0.0, 0.0, 0.84959, 0.0, 0.0);
    setMode(m, 34, 1686.9, 1821.8, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 35, 1695.4, 1821.8, 0.0, 0.0, 1.0022, 0.0, 0.0);
    setMode(m, 36, 1719.6, 2117.0, 0.0, 0.0, 0.95653, 0.0, 0.0);
    setMode(m, 37, 1898.2, 1431.8, 0.0, 0.0, 1.3058, 0.0, 0.0);
    setMode(m, 38, 1926.3, 1140.8, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 39, 2004.4, 1964.9, 0.0, 0.0, 0.58703, 0.0, 0.0);
    setMode(m, 40, 2024.2, 2346.8, 0.0, 0.0, 1.192, 0.0, 0.0);
    setMode(m, 41, 2035.9, 2338.7, 0.0, 0.0, 1.5158, 0.0, 0.0);
    setMode(m, 42, 2139.1, 2062.2, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 43, 2280.3, 2154.1, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 44, 2301.2, 2030.9, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 45, 2491.4, 1815.7, 0.0, 0.0, 0.48504, 0.0, 0.0);
    setMode(m, 46, 2497.8, 1815.7, 0.0, 0.0, 0.77963, 0.0, 0.0);
    setMode(m, 47, 2534.9, 1387.8, 0.0, 0.0, 0.52465, 0.0, 0.0);
    setMode(m, 48, 2576.2, 937.12, 0.0, 0.0, 1.0874, 0.0, 0.0);
    setMode(m, 49, 2588.5, 896.47, 0.0, 0.0, 0.58325, 0.0, 0.0);
    setMode(m, 50, 2609.8, 604.62, 0.0, 0.0, 0.99431, 0.0, 0.0);
    setMode(m, 51, 2695.4, 1540.2, 0.0, 0.0, 0.96357, 0.0, 0.0);
    setMode(m, 52, 2705.8, 1749.6, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 53, 2938.7, 1839.9, 0.0, 0.0, 0.74663, 0.0, 0.0);
    setMode(m, 54, 2969.8, 1784.4, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 55, 2999.2, 1650.5, 0.0, 0.0, 0.51218, 0.0, 0.0);
    setMode(m, 56, 3185.9, 1597.1, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 57, 3330.3, 913.28, 0.0, 0.0, 0.6451, 0.0, 0.0);
    setMode(m, 58, 3344.0, 608.4, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 59, 3366.9, 521.98, 0.0, 0.0, 0.91818, 0.0, 0.0);
    setMode(m, 60, 3390.6, 932.3, 0.0, 0.0, 0.86848, 0.0, 0.0);
    setMode(m, 61, 3420.6, 1596.9, 0.0, 0.0, 0.55059, 0.0, 0.0);
    setMode(m, 62, 3446.9, 1844.1, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 63, 3492.7, 1108.7, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 64, 3502.5, 1446.4, 0.0, 0.0, 0.94019, 0.0, 0.0);
    setMode(m, 65, 3627.8, 904.07, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 66, 3670.7, 1491.0, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 67, 3677.4, 1497.3, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 68, 3720.6, 1535.8, 0.0, 0.0, 0.82583, 0.0, 0.0);
    setMode(m, 69, 3771.8, 1502.2, 0.0, 0.0, 0.7349, 0.0, 0.0);
    setMode(m, 70, 3781.4, 1504.4, 0.0, 0.0, 1.163, 0.0, 0.0);
    setMode(m, 71, 3798.4, 1548.5, 0.0, 0.0, 0.92834, 0.0, 0.0);
    setMode(m, 72, 3799.5, 1434.6, 0.0, 0.0, 0.96287, 0.0, 0.0);
    setMode(m, 73, 3942.7, 1484.0, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 74, 4028.4, 1057.5, 0.0, 0.0, 0.78893, 0.0, 0.0);
    setMode(m, 75, 4791.4, 1279.4, 0.0, 0.0, 0.79626, 0.0, 0.0);
    setMode(m, 76, 4855.2, 1448.3, 0.0, 0.0, 0.63794, 0.0, 0.0);
    setMode(m, 77, 4916.9, 1136.0, 0.0, 0.0, 1.1177, 0.0, 0.0);
    setMode(m, 78, 4975.4, 1148.1, 0.0, 0.0, 0.59963, 0.0, 0.0);
    setMode(m, 79, 5105.1, 1304.2, 0.0, 0.0, 0.98191, 0.0, 0.0);
    setMode(m, 80, 5153.5, 1204.2, 0.0, 0.0, 1.9058, 0.0, 0.0);
    setMode(m, 81, 5176.7, 732.01, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 82, 5194.1, 1354.2, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 83, 5739.2, 783.09, 0.0, 0.0, 1.2374, 0.0, 0.0);
    setMode(m, 84, 5946.8, 988.04, 0.0, 0.0, 0.90784, 0.0, 0.0);
    setMode(m, 85, 5968.6, 890.38, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 86, 6048.6, 1246.1, 0.0, 0.0, 0.83244, 0.0, 0.0);
    setMode(m, 87, 6177.0, 937.25, 0.0, 0.0, 0.82095, 0.0, 0.0);
    setMode(m, 88, 6234.5, 915.72, 0.0, 0.0, 0.5456, 0.0, 0.0);
    setMode(m, 89, 6247.4, 854.17, 0.0, 0.0, 1.3186, 0.0, 0.0);
    setMode(m, 90, 6290.3, 804.6, 0.0, 0.0, 0.77821, 0.0, 0.0);
    setMode(m, 91, 6397.5, 1079.8, 0.0, 0.0, 1.0438, 0.0, 0.0);
    setMode(m, 92, 6448.0, 885.21, 0.0, 0.0, 0.58297, 0.0, 0.0);
    setMode(m, 93, 6594.6, 669.96, 0.0, 0.0, 0.74066, 0.0, 0.0);
    setMode(m, 94, 6601.4, 830.25, 0.0, 0.0, 0.5249, 0.0, 0.0);
    setMode(m, 95, 6610.6, 840.01, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 96, 6662.2, 784.47, 0.0, 0.0, 0.94981, 0.0, 0.0);
    setMode(m, 97, 6680.2, 1167.4, 0.0, 0.0, 0.53718, 0.0, 0.0);
    setMode(m, 98, 6748.6, 860.07, 0.0, 0.0, 0.81793, 0.0, 0.0);
    setMode(m, 99, 7316.3, 538.95, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 100, 7403.1, 841.4, 0.0, 0.0, 0.7168, 0.0, 0.0);
    setMode(m, 101, 7423.3, 763.09, 0.0, 0.0, 0.55183, 0.0, 0.0);
    setMode(m, 102, 7429.8, 794.92, 0.0, 0.0, 0.50993, 0.0, 0.0);
    setMode(m, 103, 7447.9, 814.81, 0.0, 0.0, 0.71696, 0.0, 0.0);
    setMode(m, 104, 7558.1, 679.08, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 105, 7590.7, 426.32, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 106, 7677.4, 578.1, 0.0, 0.0, 2.0727, 0.0, 0.0);
    setMode(m, 107, 7713.8, 1351.9, 0.0, 0.0, 0.91053, 0.0, 0.0);
    setMode(m, 108, 7782.1, 739.04, 0.0, 0.0, 0.78834, 0.0, 0.0);
    setMode(m, 109, 7822.4, 525.53, 0.0, 0.0, 0.61346, 0.0, 0.0);
    setMode(m, 110, 7840.4, 703.02, 0.0, 0.0, 0.62101, 0.0, 0.0);
    setMode(m, 111, 7888.3, 533.98, 0.0, 0.0, 0.62444, 0.0, 0.0);
    setMode(m, 112, 8050.9, 485.29, 0.0, 0.0, 0.60037, 0.0, 0.0);
    setMode(m, 113, 8088.8, 659.99, 0.0, 0.0, 1.0444, 0.0, 0.0);
    setMode(m, 114, 8096.1, 664.52, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 115, 8165.8, 558.55, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 116, 8178.5, 577.74, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 117, 8216.3, 568.51, 0.0, 0.0, 1.3857, 0.0, 0.0);
    setMode(m, 118, 8228.8, 595.99, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 119, 8239.6, 652.35, 0.0, 0.0, 1.4154, 0.0, 0.0);
    setMode(m, 120, 8261.7, 684.97, 0.0, 0.0, 1.7946, 0.0, 0.0);
    setMode(m, 121, 8391.2, 539.62, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 122, 8456.3, 519.43, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 123, 8510.9, 603.05, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 124, 8582.6, 504.47, 0.0, 0.0, 0.61016, 0.0, 0.0);
    setMode(m, 125, 8630.3, 401.34, 0.0, 0.0, 0.86086, 0.0, 0.0);
    setMode(m, 126, 8676.8, 555.8, 0.0, 0.0, 0.83028, 0.0, 0.0);
    setMode(m, 127, 8980.8, 392.39, 0.0, 0.0, 1.2167, 0.0, 0.0);
    setMode(m, 128, 9014.0, 381.82, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 129, 9056.4, 1553.5, 0.0, 0.0, 1.7448, 0.0, 0.0);
    setMode(m, 130, 9112.2, 347.27, 0.0, 0.0, 2.1, 0.0, 0.0);
    setMode(m, 131, 9118.7, 368.83, 0.0, 0.0, 0.89787, 0.0, 0.0);
    setMode(m, 132, 9233.0, 471.55, 0.0, 0.0, 1.7851, 0.0, 0.0);
    setMode(m, 133, 9383.6, 577.91, 0.0, 0.0, 1.6393, 0.0, 0.0);
    setMode(m, 134, 9447.0, 327.87, 0.0, 0.0, 0.59871, 0.0, 0.0);
    setMode(m, 135, 9453.1, 364.52, 0.0, 0.0, 0.59044, 0.0, 0.0);
    setMode(m, 136, 9470.9, 359.19, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 137, 9505.2, 242.89, 0.0, 0.0, 0.91078, 0.0, 0.0);
    setMode(m, 138, 9569.6, 293.62, 0.0, 0.0, 0.48, 0.0, 0.0);
    setMode(m, 139, 9711.4, 268.78, 0.0, 0.0, 0.49194, 0.0, 0.0);
    setMode(m, 140, 9805.6, 351.11, 0.0, 0.0, 1.8314, 0.0, 0.0);
    setMode(m, 141, 9832.0, 240.2, 0.0, 0.0, 1.975, 0.0, 0.0);
    setMode(m, 142, 9862.1, 327.15, 0.0, 0.0, 0.68717, 0.0, 0.0);
    setMode(m, 143, 9914.8, 372.15, 0.0, 0.0, 0.54067, 0.0, 0.0);
    setTurn(m, 0, 1.8476);
    setTurn(m, 1, 1.9028);
    setTurn(m, 2, 2.2);
    setTurn(m, 3, 1.8416);
    setTurn(m, 4, 2.1862);
    setTurn(m, 5, 1.2278);
    setTurn(m, 6, 1.322);
    setTurn(m, 7, 2.2);
    setTurn(m, 8, -2.2);
    setTurn(m, 9, 2.2);
    setTurn(m, 10, -2.2);
    setTurn(m, 11, -2.2);
    setTurn(m, 12, -2.2);
    setTurn(m, 13, -2.2);
    setTurn(m, 14, -1.8232);
    setTurn(m, 15, 2.2);
    setTurn(m, 16, -2.2);
    setTurn(m, 17, -2.2);
    setTurn(m, 18, 2.017);
    setTurn(m, 19, 1.4159);
    setTurn(m, 20, 1.7981);
    setTurn(m, 21, 1.2457);
    setTurn(m, 22, -1.3194);
    setTurn(m, 23, 1.6646);
    setTurn(m, 24, 2.2);
    setTurn(m, 25, -2.0027);
    setTurn(m, 26, 0.090565);
    setTurn(m, 27, -2.2);
    setTurn(m, 28, 1.0027);
    setTurn(m, 29, 1.1918);
    setTurn(m, 30, -1.4461);
    setTurn(m, 31, -0.10982);
    setTurn(m, 32, -0.33908);
    setTurn(m, 33, -1.8312);
    setTurn(m, 34, 2.2);
    setTurn(m, 35, 2.2);
    setTurn(m, 36, -1.8437);
    setTurn(m, 37, 2.2);
    setTurn(m, 38, 1.3954);
    setTurn(m, 39, 1.9561);
    setTurn(m, 40, -0.23506);
    setTurn(m, 41, 2.0064);
    setTurn(m, 42, -0.72645);
    setTurn(m, 43, 0.38076);
    setTurn(m, 44, 0.15413);
    setTurn(m, 45, -1.7843);
    setTurn(m, 46, 2.2);
    setTurn(m, 47, 2.2);
    setTurn(m, 48, -0.97223);
    setTurn(m, 49, 1.1232);
    setTurn(m, 50, 2.2);
    setTurn(m, 51, -0.68624);
    setTurn(m, 52, 2.0729);
    setTurn(m, 53, 0.067031);
    setTurn(m, 54, -0.87463);
    setTurn(m, 55, -1.1591);
    setTurn(m, 56, 2.2);
    setTurn(m, 57, -0.6981);
    setTurn(m, 58, -0.10325);
    setTurn(m, 59, -1.3033);
    setTurn(m, 60, -2.2);
    setTurn(m, 61, -0.64452);
    setTurn(m, 62, -2.0988);
    setTurn(m, 63, -1.6452);
    setTurn(m, 64, -0.68011);
    setTurn(m, 65, -2.2);
    setTurn(m, 66, 2.1142);
    setTurn(m, 67, 2.2);
    setTurn(m, 68, 0.71125);
    setTurn(m, 69, 2.2);
    setTurn(m, 70, -1.4605);
    setTurn(m, 71, 1.9727);
    setTurn(m, 72, 2.2);
    setTurn(m, 73, -1.4495);
    setTurn(m, 74, 2.2);
    setTurn(m, 75, 2.2);
    setTurn(m, 76, -2.2);
    setTurn(m, 77, 1.0424);
    setTurn(m, 78, 0.52386);
    setTurn(m, 79, 0.0040974);
    setTurn(m, 80, -2.2);
    setTurn(m, 81, 0.48539);
    setTurn(m, 82, 2.2);
    setTurn(m, 83, -0.85106);
    setTurn(m, 84, -0.64248);
    setTurn(m, 85, -1.3104);
    setTurn(m, 86, 1.2428);
    setTurn(m, 87, 2.2);
    setTurn(m, 88, 2.2);
    setTurn(m, 89, -1.9548);
    setTurn(m, 90, 2.2);
    setTurn(m, 91, -0.25886);
    setTurn(m, 92, -1.6486);
    setTurn(m, 93, 0.067897);
    setTurn(m, 94, 1.451);
    setTurn(m, 95, 1.7591);
    setTurn(m, 96, -1.8995);
    setTurn(m, 97, 0.53621);
    setTurn(m, 98, -1.9712);
    setTurn(m, 99, -2.1796);
    setTurn(m, 100, -0.68361);
    setTurn(m, 101, 1.8704);
    setTurn(m, 102, -0.35925);
    setTurn(m, 103, 2.2);
    setTurn(m, 104, 0.51145);
    setTurn(m, 105, 0.1659);
    setTurn(m, 106, 2.2);
    setTurn(m, 107, -2.1893);
    setTurn(m, 108, 2.2);
    setTurn(m, 109, 0.91024);
    setTurn(m, 110, -2.2);
    setTurn(m, 111, 0.81514);
    setTurn(m, 112, -1.5051);
    setTurn(m, 113, -1.8855);
    setTurn(m, 114, 2.2);
    setTurn(m, 115, 2.2);
    setTurn(m, 116, 1.6327);
    setTurn(m, 117, 0.59982);
    setTurn(m, 118, 2.2);
    setTurn(m, 119, -1.3916);
    setTurn(m, 120, -2.2);
    setTurn(m, 121, -2.2);
    setTurn(m, 122, 0.65043);
    setTurn(m, 123, -1.9891);
    setTurn(m, 124, 0.35828);
    setTurn(m, 125, -0.96232);
    setTurn(m, 126, 1.3823);
    setTurn(m, 127, -0.48766);
    setTurn(m, 128, -2.2);
    setTurn(m, 129, -2.2);
    setTurn(m, 130, -1.5357);
    setTurn(m, 131, 1.6197);
    setTurn(m, 132, -0.8694);
    setTurn(m, 133, -0.89618);
    setTurn(m, 134, -2.2);
    setTurn(m, 135, 1.4708);
    setTurn(m, 136, -2.2);
    setTurn(m, 137, 1.5541);
    setTurn(m, 138, 2.2);
    setTurn(m, 139, 0.64048);
    setTurn(m, 140, -0.496);
    setTurn(m, 141, -2.1242);
    setTurn(m, 142, -0.69181);
    setTurn(m, 143, -0.090436);
    setBeat(m, 0, 0.20621);
    setBeat(m, 1, 0.05811);
    setBeat(m, 2, 0.11287);
    setBeat(m, 3, 0.024347);
    setBeat(m, 4, 0.21908);
    setBeat(m, 5, 0.12475);
    setBeat(m, 6, 0.2719);
    setBeat(m, 7, 0.24986);
    setBeat(m, 8, 0.18442);
    setBeat(m, 9, 0.14887);
    setBeat(m, 10, 0.24686);
    setBeat(m, 11, 0.12865);
    setBeat(m, 12, 0.12865);
    setBeat(m, 13, 0.085988);
    setBeat(m, 14, 0.0078879);
    setBeat(m, 15, 0.18578);
    setBeat(m, 16, 0.18672);
    setBeat(m, 17, 0.16318);
    setBeat(m, 18, 0.38);
    setBeat(m, 19, 0.15751);
    setBeat(m, 20, 0.33931);
    setBeat(m, 21, 0.071611);
    setBeat(m, 22, 0.069959);
    setBeat(m, 23, 0.29453);
    setBeat(m, 24, 0.31897);
    setBeat(m, 25, 0.19248);
    setBeat(m, 26, 0.3102);
    setBeat(m, 27, 0.27318);
    setBeat(m, 28, 0.20411);
    setBeat(m, 29, 0.30695);
    setBeat(m, 30, 0.36018);
    setBeat(m, 31, 0.16715);
    setBeat(m, 32, 0.16635);
    setBeat(m, 33, 0.12073);
    setBeat(m, 36, 0.15303);
    setBeat(m, 37, 0.25017);
    setBeat(m, 38, 0.29912);
    setBeat(m, 39, 0.12104);
    setBeat(m, 41, 0.034978);
    setBeat(m, 42, 0.13357);
    setBeat(m, 44, 0.083969);
    setBeat(m, 45, 0.11951);
    setBeat(m, 46, 0.11951);
    setBeat(m, 47, 0.1521);
    setBeat(m, 48, 0.17404);
    setBeat(m, 49, 0.078545);
    setBeat(m, 50, 0.31289);
    setBeat(m, 51, 0.17364);
    setBeat(m, 52, 0.027339);
    setBeat(m, 53, 0.066709);
    setBeat(m, 54, 0.1484);
    setBeat(m, 56, 0.13712);
    setBeat(m, 57, 0.3288);
    setBeat(m, 58, 0.38);
    setBeat(m, 59, 0.38);
    setBeat(m, 60, 0.38);
    setBeat(m, 62, 0.080068);
    setBeat(m, 63, 0.15884);
    setBeat(m, 64, 0.089826);
    setBeat(m, 65, 0.15465);
    setBeat(m, 66, 0.023137);
    setBeat(m, 67, 0.029687);
    setBeat(m, 69, 0.092258);
    setBeat(m, 70, 0.082736);
    setBeat(m, 71, 0.067568);
    setBeat(m, 72, 0.11368);
    setBeat(m, 73, 0.0037629);
    setBeat(m, 74, 0.076736);
    setBeat(m, 75, 0.08616);
    setBeat(m, 76, 0.20884);
    setBeat(m, 77, 0.030329);
    setBeat(m, 78, 0.13083);
    setBeat(m, 79, 0.0055664);
    setBeat(m, 80, 0.19858);
    setBeat(m, 81, 0.14408);
    setBeat(m, 83, 0.088938);
    setBeat(m, 84, 0.14653);
    setBeat(m, 85, 0.034495);
    setBeat(m, 86, 0.025058);
    setBeat(m, 87, 0.090785);
    setBeat(m, 88, 0.028322);
    setBeat(m, 89, 0.18149);
    setBeat(m, 90, 0.0071833);
    setBeat(m, 92, 0.02076);
    setBeat(m, 93, 0.21107);
    setBeat(m, 94, 0.0082275);
    setBeat(m, 95, 0.0074049);
    setBeat(m, 96, 0.065806);
    setBeat(m, 97, 0.0040395);
    setBeat(m, 98, 0.034643);
    setBeat(m, 99, 0.070561);
    setBeat(m, 100, 0.27432);
    setBeat(m, 101, 0.12051);
    setBeat(m, 102, 0.063968);
    setBeat(m, 103, 0.21158);
    setBeat(m, 104, 0.016118);
    setBeat(m, 105, 0.17039);
    setBeat(m, 106, 0.098651);
    setBeat(m, 107, 0.2639);
    setBeat(m, 108, 0.38);
    setBeat(m, 109, 0.081781);
    setBeat(m, 110, 0.0061429);
    setBeat(m, 112, 0.10352);
    setBeat(m, 113, 0.068547);
    setBeat(m, 114, 0.057199);
    setBeat(m, 115, 0.16199);
    setBeat(m, 116, 0.098963);
    setBeat(m, 117, 0.080944);
    setBeat(m, 118, 0.090037);
    setBeat(m, 119, 0.1217);
    setBeat(m, 120, 0.0029229);
    setBeat(m, 122, 0.059028);
    setBeat(m, 123, 0.026317);
    setBeat(m, 124, 0.1912);
    setBeat(m, 125, 0.28535);
    setBeat(m, 126, 0.067877);
    setBeat(m, 127, 0.26963);
    setBeat(m, 128, 0.31471);
    setBeat(m, 129, 0.38);
    setBeat(m, 130, 0.28353);
    setBeat(m, 131, 0.1307);
    setBeat(m, 133, 0.36747);
    setBeat(m, 134, 0.038771);
    setBeat(m, 135, 0.11963);
    setBeat(m, 136, 0.058412);
    setBeat(m, 137, 0.039348);
    setBeat(m, 138, 0.071551);
    setBeat(m, 140, 0.059774);
    setBeat(m, 141, 0.12147);
    setBeat(m, 142, 0.38);
    setBeat(m, 143, 0.038918);
    setBand(m, 0, 0, 330.0, 3.8727, 10.519, 900.0);
    setBand(m, 1, 0, 415.77, 3.8727, 4.4541, 900.0);
    setBand(m, 2, 0, 523.84, 3.8727, 13.126, 900.0);
    setBand(m, 3, 0, 660.0, 3.8727, 16.762, 900.0);
    setBand(m, 4, 0, 831.55, 3.8727, 3.7382, 900.0);
    setBand(m, 5, 1, 1047.7, 3.8727, 13.911, 900.0);
    setBand(m, 6, 1, 1320.0, 3.8727, 18.748, 900.0);
    setBand(m, 7, 1, 1663.1, 3.8727, 12.04, 650.0);
    setBand(m, 8, 1, 2095.4, 3.8727, 13.618, 650.0);
    setBand(m, 9, 2, 2640.0, 3.8727, 4.2689, 650.0);
    setBand(m, 10, 2, 3326.2, 3.8727, 39.542, 650.0);
    setBand(m, 11, 2, 4190.7, 3.8727, 8.3452, 650.0);
    setBand(m, 12, 2, 5280.0, 3.8727, 16.47, 650.0);
    setBand(m, 13, 2, 6652.4, 3.8727, 8.8812, 340.0);
    setBand(m, 14, 2, 8381.5, 3.8727, 20.395, 340.0);
    setBand(m, 15, 2, 10560.0, 3.8727, 43.367, 340.0);
    setBand(m, 16, 2, 13305.0, 3.8727, 4.8661, 340.0);
    setBand(m, 17, 2, 16763.0, 3.8727, 30.592, 340.0);
}

void fittedStroke22(Kit& k) {
    Recipe& r = k.recipe[22];
    setRecipe(r, 8, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 46.0, -9.0921, -12.0, 0.045, 0.0, 40.0, 19.22, 9.1731);
        setBloom(l, 0, 1.0, 20.0);
        setBloom(l, 1, 1.0, 59.889);
        setBloom(l, 2, 1.0, 78.403);
        setHard(l, -120.0, -120.0, 267.49, 4.4341);
        l.mode = {-58.812, -38.028, -57.79,  -36.584, -34.459, -54.001, -53.04,  -29.065, -27.173,
                  -39.773, -53.433, -52.85,  -47.581, -49.218, -54.788, -56.734, -41.302, -39.573,
                  -27.73,  -43.649, -38.619, -47.102, -31.773, -49.54,  -64.905, -41.237, -43.015,
                  -54.933, -45.65,  -36.4,   -56.546, -48.569, -44.314, -53.71,  -54.919, -36.672,
                  -53.725, -51.22,  -60.256, -51.118, -66.784, -58.357, -53.883, -59.424, -38.481,
                  -36.146, -47.17,  -40.905, -39.132, -35.302, -51.021, -39.875, -41.058, -55.797,
                  -60.773, -55.159, -58.301, -50.856, -56.918, -53.916, -50.098, -49.93,  -48.088,
                  -44.018, -48.046, -31.861, -39.509, -49.619, -44.019, -43.563, -46.02,  -43.612,
                  -44.194, -42.747, -75.396, -48.037, -40.18,  -41.745, -42.256, -41.692, -38.282,
                  -31.744, -37.035, -44.427, -42.935, -43.589, -47.471, -36.385, -34.799, -39.469,
                  -35.188, -43.46,  -38.718, -35.514, -37.962, -30.405, -37.926, -41.735, -41.234,
                  -42.652, -39.911, -39.988, -36.291, -36.931, -30.53,  -39.153, -34.833, -42.433,
                  -39.284, -25.322, -28.124, -32.762, -33.349, -33.39,  -31.832, -32.604, -30.978,
                  -35.856, -36.372, -40.118, -36.844, -24.729, -37.278, -40.561, -37.596, -31.98,
                  -35.944, -37.26,  -34.69,  -51.273, -36.161, -31.73,  -35.115, -28.472, -27.465,
                  -31.272, -25.189, -25.28,  -28.721, -23.423, -30.843, -31.399, -28.641, -31.12};
        l.fast = {-64.958, 4.0496,  -50.877, -24.327, -42.128, -35.528, -11.598, -2.4879,
                  -37.515, -22.795, -46.506, -8.4641, -22.368, -12.736, -48.861, -5.9926,
                  -41.606, -1.4393, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -38.405, -37.573, -19.568, -23.232, -29.454, -44.974, -44.127,
                  -49.847, -23.835, -27.213, -20.979, -10.43,  -40.983, -14.793, -7.4729,
                  -55.707, -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 109.0, -10.147, -12.0, 0.045, 0.0, 40.0, 14.216, 8.327);
        setBloom(l, 0, 1.0, 20.0);
        setBloom(l, 1, 1.0, 39.92);
        setBloom(l, 2, 1.0, 24.036);
        setHard(l, -120.0, -120.0, 108.98, 7.8581);
        l.mode = {-46.756, -29.017, -47.886, -49.461, -27.257, -63.093, -44.552, -29.045, -30.783,
                  -52.928, -48.938, -53.666, -55.782, -53.472, -54.734, -52.151, -47.407, -47.637,
                  -26.644, -42.845, -34.176, -50.915, -30.945, -40.927, -39.866, -41.323, -39.407,
                  -50.742, -51.167, -31.805, -40.361, -47.297, -40.964, -50.171, -47.607, -40.877,
                  -47.04,  -44.161, -43.389, -43.295, -70.366, -59.375, -48.016, -60.673, -38.767,
                  -37.862, -49.796, -35.12,  -42.29,  -33.207, -45.988, -42.255, -45.83,  -47.7,
                  -58.81,  -51.588, -50.375, -36.288, -43.516, -45.026, -43.916, -45.345, -45.39,
                  -40.128, -47.55,  -30.002, -40.06,  -56.29,  -44.55,  -50.041, -50.173, -46.243,
                  -46.021, -42.298, -64.265, -48.184, -36.235, -42.657, -40.282, -43.671, -41.089,
                  -38.858, -43.88,  -36.38,  -39.337, -30.595, -38.138, -32.449, -40.204, -47.208,
                  -48.55,  -47.058, -38.53,  -54.435, -45.102, -43.42,  -40.392, -48.09,  -48.691,
                  -42.688, -36.859, -30.662, -39.54,  -42.564, -33.1,   -33.819, -48.3,   -61.126,
                  -38.004, -26.288, -36.623, -35.024, -44.071, -38.305, -41.043, -40.659, -39.008,
                  -38.302, -38.444, -41.254, -41.112, -40.282, -59.485, -45.04,  -33.218, -26.386,
                  -28.188, -31.509, -28.185, -44.15,  -36.413, -25.965, -59.303, -39.73,  -33.759,
                  -27.531, -29.773, -32.594, -33.789, -30.254, -42.607, -34.025, -33.583, -29.243};
        l.fast = {4.2519,  -21.431, -10.809, -29.246, -34.029, -23.652, -5.593,  -3.9478,
                  -7.4746, -46.885, -17.491, -3.8224, -48.143, -43.197, -46.504, 4.2477,
                  0.38267, -44.007, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -17.708, -28.631, -46.827, -42.464, -52.539, -30.754, -49.472,
                  -28.638, -30.069, -24.802, -27.055, -19.902, -30.841, -6.7314, -8.9763,
                  -38.519, -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke23(Kit& k) {
    Recipe& r = k.recipe[23];
    setRecipe(r, 8, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -6.1385, -12.0, 0.045, 0.0, 40.0, 16.691, 7.8003);
        setBloom(l, 0, 1.0, 20.0);
        setBloom(l, 1, 1.0, 96.129);
        setBloom(l, 2, 1.0, 20.05);
        setHard(l, -120.0, -120.0, 36.135, -9.3721);
        l.mode = {-85.0,   -45.513, -69.564, -79.744, -46.187, -78.454, -56.421, -31.168, -17.91,
                  -62.122, -76.935, -62.107, -81.269, -54.41,  -77.06,  -72.027, -66.894, -52.058,
                  -27.923, -66.874, -60.927, -69.1,   -47.838, -75.504, -50.623, -42.531, -61.39,
                  -65.84,  -62.956, -37.192, -60.704, -53.322, -50.017, -68.351, -31.667, -27.971,
                  -55.77,  -48.768, -53.495, -34.188, -43.625, -40.437, -56.152, -83.654, -52.812,
                  -55.653, -77.428, -48.916, -46.806, -46.451, -59.351, -46.983, -59.909, -66.854,
                  -78.706, -53.146, -76.715, -39.485, -45.217, -31.198, -40.715, -59.027, -76.758,
                  -56.801, -81.409, -27.386, -48.099, -59.676, -69.914, -69.33,  -66.341, -50.923,
                  -50.994, -53.598, -32.804, -68.847, -73.299, -48.867, -61.081, -53.019, -51.86,
                  -39.356, -67.178, -37.878, -47.409, -60.117, -65.123, -47.318, -59.023, -53.988,
                  -63.056, -62.415, -57.482, -60.827, -72.508, -62.934, -60.104, -79.009, -51.063,
                  -49.437, -56.532, -64.794, -58.386, -55.49,  -56.658, -38.792, -63.247, -73.555,
                  -63.901, -47.179, -55.251, -44.556, -54.24,  -71.217, -62.366, -68.592, -52.869,
                  -60.315, -59.8,   -76.16,  -65.265, -33.553, -46.238, -51.971, -45.679, -47.474,
                  -49.869, -48.819, -52.483, -72.947, -44.166, -47.008, -60.064, -49.468, -44.993,
                  -53.448, -47.971, -37.944, -54.649, -38.506, -61.558, -53.706, -52.252, -50.178};
        l.fast = {-56.355, -35.146, -47.162, -32.328, -43.952, -57.406, -65.575,  8.4007,
                  -30.01,  -34.15,  6.5795,  -7.0382, -23.826, -23.597, -0.93346, -1.0888,
                  -32.345, -28.941, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0,  -120.0,  -30.557,
                  -19.025, -25.514, -22.298, -19.31, -24.367, -15.605, -17.942, -24.946,
                  -53.521, -120.0,  -120.0,  -120.0, -120.0,  -120.0};
    }
}

void fittedPiece9(Kit& k) {
    Model& m = k.model[9];
    setPiece(m, 64, 18, 276.18, 32.789, -0.776, 0.0, 0.6, 3.0, 57.5, -40.0);
    setLid(m, 5605.3, 2054.8);
    setPart(m, 0, -7.2366, -7.695, 0.40716, 16.333);
    setPart(m, 1, 1.6573, 1.0146, 0.451, 39.667);
    setPart(m, 2, 6.4282, 6.6907, 0.14116, 117.67);
    setPlate(m, 5.8139, 0.024338, 1808.7, 2065.8, 457.58, 101.06, 0.088637, 1.1315);
    setPlateStage(m, -9.1725, 15.234, 0.19918, 0.38164, 6.7281);
    setPlateHeat(m, 199.01, 956.14, 2.539);
    setTip(m, 9086.3, 2.3315, 1.5566);
    setMode(m, 0, 238.55, 1008.1, 0.0, 0.0, 0.68378, 0.0, 0.0);
    setMode(m, 1, 302.44, 2090.9, 0.0, 0.0, 0.36976, 0.0, 0.0);
    setMode(m, 2, 307.2, 4886.6, 0.0, 0.0, 0.76103, 0.0, 0.0);
    setMode(m, 3, 312.35, 1380.4, 0.0, 0.0, 0.83415, 0.0, 0.0);
    setMode(m, 4, 314.46, 877.07, 0.0, 0.0, 0.64241, 0.0, 0.45527);
    setMode(m, 5, 383.13, 1050.8, 0.0, 0.0, 1.1349, 0.0, 0.0);
    setMode(m, 6, 387.39, 773.68, 0.0, 0.0, 1.0038, 0.0, 0.0);
    setMode(m, 7, 388.68, 1135.5, 0.0, 0.0, 0.96505, 0.0, 0.0);
    setMode(m, 8, 608.04, 860.09, 0.0, 0.0, 1.0587, 0.0, 0.0);
    setMode(m, 9, 619.86, 1654.0, 0.0, 0.0, 0.31451, 0.0, 0.0);
    setMode(m, 10, 640.82, 2330.7, 0.0, 0.0, 0.9236, 0.0, 0.0);
    setMode(m, 11, 643.78, 3344.7, 0.0, 0.0, 0.65259, 0.0, 0.0);
    setMode(m, 12, 667.67, 2670.7, 0.0, 0.0, 0.54118, 0.0, 0.0);
    setMode(m, 13, 760.99, 2684.7, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 14, 796.14, 931.33, 0.0, 0.0, 0.3, 0.0, 1.2118);
    setMode(m, 15, 802.78, 3240.5, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 16, 1180.7, 2312.0, 0.0, 0.0, 0.40827, 0.0, 0.0);
    setMode(m, 17, 1273.2, 2055.2, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 18, 1330.5, 2706.5, 0.0, 0.0, 0.83459, 0.0, 0.0);
    setMode(m, 19, 1349.1, 1119.2, 0.0, 0.0, 0.86732, 0.0, 0.0);
    setMode(m, 20, 1355.8, 1560.7, 0.0, 0.0, 0.60973, 0.0, 0.42168);
    setMode(m, 21, 1366.1, 926.03, 0.0, 0.0, 0.31323, 0.0, 0.0);
    setMode(m, 22, 1372.5, 2009.4, 0.0, 0.0, 0.44464, 0.0, 0.0);
    setMode(m, 23, 1384.9, 1701.9, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 24, 1408.2, 2167.0, 0.0, 0.0, 0.84996, 0.0, 0.0);
    setMode(m, 25, 1421.9, 1779.5, 0.0, 0.0, 0.63799, 0.0, 0.62503);
    setMode(m, 26, 1458.5, 2150.0, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 27, 1480.2, 1844.4, 0.0, 0.0, 0.377, 0.0, 0.0);
    setMode(m, 28, 1944.0, 2127.3, 0.0, 0.0, 0.61037, 0.0, 0.0);
    setMode(m, 29, 2158.7, 1115.1, 0.0, 0.0, 0.38127, 0.0, 0.0);
    setMode(m, 30, 2291.1, 573.99, 0.0, 0.0, 1.3846, 0.0, 0.28532);
    setMode(m, 31, 2491.3, 904.31, 0.0, 0.0, 0.82616, 0.0, 0.25221);
    setMode(m, 32, 2602.8, 865.25, 0.0, 0.0, 1.0047, 0.0, 0.20408);
    setMode(m, 33, 2758.2, 1523.8, 0.0, 0.0, 0.47168, 0.0, 0.0);
    setMode(m, 34, 3143.3, 839.29, 0.0, 0.0, 0.34814, 0.0, 0.0);
    setMode(m, 35, 3391.2, 1044.8, 0.0, 0.0, 0.3, 0.0, 0.59831);
    setMode(m, 36, 3421.3, 1129.7, 0.0, 0.0, 0.39283, 0.0, 0.0);
    setMode(m, 37, 3966.7, 1418.2, 0.0, 0.0, 0.62665, 0.0, 0.0);
    setMode(m, 38, 4031.9, 553.01, 0.0, 0.0, 0.58009, 0.0, 0.0);
    setMode(m, 39, 5026.8, 860.35, 0.0, 0.0, 0.48019, 0.0, 0.0);
    setMode(m, 40, 3405.8, 1046.5, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 41, 3454.1, 483.5, 0.0, 0.0, 0.45354, 0.0, 0.0);
    setMode(m, 42, 3568.2, 650.5, 0.0, 0.0, 0.66797, 0.0, 0.0);
    setMode(m, 43, 3756.0, 806.5, 0.0, 0.0, 0.40344, 0.0, 0.0);
    setMode(m, 44, 3950.1, 488.0, 0.0, 0.0, 0.32388, 0.0, 0.0);
    setMode(m, 45, 4643.5, 797.0, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 46, 4849.3, 321.5, 0.0, 0.0, 0.6291, 0.0, 0.0);
    setMode(m, 47, 4955.7, 308.0, 0.0, 0.0, 0.31822, 0.0, 0.0);
    setMode(m, 48, 4979.7, 385.5, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 49, 5033.3, 551.5, 0.0, 0.0, 0.45239, 0.0, 0.0);
    setMode(m, 50, 5518.1, 566.5, 0.0, 0.0, 0.3054, 0.0, 0.0);
    setMode(m, 51, 6043.4, 543.5, 0.0, 0.0, 0.37934, 0.0, 0.0);
    setMode(m, 52, 6170.8, 443.5, 0.0, 0.0, 0.74845, 0.0, 0.0);
    setMode(m, 53, 2275.9, 146.22, 0.0, 0.0, 0.96685, 0.0, 0.50068);
    setMode(m, 54, 568.78, 270.63, 0.0, 0.0, 1.3899, 0.0, 0.0);
    setMode(m, 55, 919.43, 350.0, 0.0, 0.0, 0.3, 0.0, 0.22011);
    setMode(m, 56, 7646.3, 498.5, 0.0, 0.0, 0.52221, 0.0, 0.0);
    setMode(m, 57, 7824.5, 405.5, 0.0, 0.0, 0.73197, 0.0, 0.0);
    setMode(m, 58, 407.07, 236.7, 0.0, 0.0, 3.0, 0.0, 0.6445);
    setMode(m, 59, 8379.7, 254.5, 0.0, 0.0, 0.33759, 0.0, 0.0);
    setMode(m, 60, 8806.7, 420.0, 0.0, 0.0, 0.87041, 0.0, 0.0);
    setMode(m, 61, 287.13, 51.584, 0.0, 0.0, 1.2319, 0.0, 0.55293);
    setMode(m, 62, 9321.4, 310.0, 0.0, 0.0, 1.0057, 0.0, 0.0);
    setMode(m, 63, 9747.6, 357.5, 0.0, 0.0, 0.41722, 0.0, 0.0);
    setTurn(m, 0, 1.326);
    setTurn(m, 1, 1.1122);
    setTurn(m, 2, 1.5429);
    setTurn(m, 3, 2.1018);
    setTurn(m, 4, -0.22875);
    setTurn(m, 5, 1.692);
    setTurn(m, 6, 1.7192);
    setTurn(m, 7, 1.7011);
    setTurn(m, 8, -1.4501);
    setTurn(m, 9, 0.43469);
    setTurn(m, 10, 1.8736);
    setTurn(m, 11, 1.9152);
    setTurn(m, 12, -1.195);
    setTurn(m, 13, -1.1289);
    setTurn(m, 14, -1.7806);
    setTurn(m, 15, -1.7601);
    setTurn(m, 16, -2.2);
    setTurn(m, 17, 1.5848);
    setTurn(m, 18, -1.3584);
    setTurn(m, 19, 1.4722);
    setTurn(m, 20, 2.2);
    setTurn(m, 21, -2.2);
    setTurn(m, 22, 0.95986);
    setTurn(m, 23, -1.2442);
    setTurn(m, 24, -0.44979);
    setTurn(m, 25, -0.95085);
    setTurn(m, 26, 0.020263);
    setTurn(m, 27, -0.58219);
    setTurn(m, 28, 0.43981);
    setTurn(m, 29, 1.1603);
    setTurn(m, 30, -0.85933);
    setTurn(m, 31, -2.2);
    setTurn(m, 32, 0.64386);
    setTurn(m, 33, 0.21412);
    setTurn(m, 34, 0.45739);
    setTurn(m, 35, -1.4786);
    setTurn(m, 36, 0.45449);
    setTurn(m, 37, -0.2178);
    setTurn(m, 38, -0.72619);
    setTurn(m, 39, -0.94697);
    setTurn(m, 40, 1.4716);
    setTurn(m, 41, -2.2);
    setTurn(m, 42, -2.2);
    setTurn(m, 43, 0.97344);
    setTurn(m, 44, -0.36924);
    setTurn(m, 45, 2.2);
    setTurn(m, 46, -1.211);
    setTurn(m, 47, -0.9046);
    setTurn(m, 48, 0.39604);
    setTurn(m, 49, -2.0024);
    setTurn(m, 50, -0.32673);
    setTurn(m, 51, -0.70541);
    setTurn(m, 52, -0.84179);
    setTurn(m, 53, -0.3676);
    setTurn(m, 54, 2.2);
    setTurn(m, 55, 2.2);
    setTurn(m, 56, 2.2);
    setTurn(m, 57, 1.2213);
    setTurn(m, 58, 2.1897);
    setTurn(m, 59, 0.32403);
    setTurn(m, 60, 0.25496);
    setTurn(m, 61, 0.83226);
    setTurn(m, 62, -2.0377);
    setTurn(m, 63, 2.2);
    setBand(m, 0, 1, 330.0, 3.8727, 11.015, 3766.6);
    setBand(m, 1, 1, 416.12, 3.8727, 15.497, 1497.1);
    setBand(m, 2, 1, 524.71, 3.8727, 6.1874, 3528.0);
    setBand(m, 3, 1, 661.64, 3.8727, 9.0702, 1697.5);
    setBand(m, 4, 1, 834.3, 3.8727, 14.506, 1036.4);
    setBand(m, 5, 1, 1052.0, 3.8727, 4.1648, 3297.0);
    setBand(m, 6, 1, 1326.6, 3.8727, 12.131, 2239.3);
    setBand(m, 7, 1, 1672.7, 3.8727, 49.761, 2309.4);
    setBand(m, 8, 1, 2109.3, 3.8727, 45.101, 1291.0);
    setBand(m, 9, 1, 2659.7, 3.8727, 15.034, 1763.8);
    setBand(m, 10, 2, 3353.8, 3.8727, 73.129, 719.23);
    setBand(m, 11, 2, 4229.0, 3.8727, 17.223, 410.38);
    setBand(m, 12, 2, 5332.6, 3.8727, 242.87, 730.63);
    setBand(m, 13, 2, 6724.2, 3.8727, 101.46, 748.6);
    setBand(m, 14, 2, 8479.0, 3.8727, 272.51, 624.67);
    setBand(m, 15, 2, 10692.0, 3.8727, 66.38, 473.02);
    setBand(m, 16, 2, 13482.0, 3.8727, 35.613, 1164.0);
    setBand(m, 17, 2, 17000.0, 3.8727, 16.509, 1617.7);
}

void fittedStroke24(Kit& k) {
    Recipe& r = k.recipe[24];
    setRecipe(r, 9, 3, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 16.0, -4.8497, -12.0, 0.10259, 0.0, 40.0, 74.953, 8.645);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 82.703);
        setStrike(l, -65.399, 0.13167, 15.081, 2.2091, 0.85157);
        setHard(l, -14.106, -52.81, 20.185, 9.1025);
        l.mode = {-34.324, -38.79,  -39.056, -46.691, -54.977, -47.313, -34.107, -45.078,
                  -60.235, -43.644, -35.435, -27.875, -41.998, -44.725, -40.348, -35.402,
                  -37.611, -41.965, -58.177, -33.747, -57.201, -35.885, -40.991, -38.18,
                  -34.841, -41.757, -42.792, -46.769, -95.495, -64.539, -46.495, -31.443,
                  -77.502, -80.832, -120.0,  -37.648, -88.547, -112.19, -123.53, -74.613,
                  -62.862, -41.823, -44.689, -34.56,  -56.02,  -47.579, -40.926, -52.059,
                  -24.952, -30.838, -64.754, -45.922, -34.788, -120.0,  -120.0,  -120.0,
                  -31.009, -45.47,  -120.0,  -41.302, -61.052, -120.0,  -43.489, -25.089};
        l.fast = {-13.53,  -28.912, -21.743, -11.869, -25.996, -96.811, -41.52,  -31.201,
                  -37.591, -19.583, -41.091, -5.9559, -24.314, -29.536, -11.974, -17.428,
                  -9.0307, -12.008, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -26.627, -29.045, -120.0, -120.0, -120.0, -120.0};
        l.ring = {-31.33,  -22.976, -84.643, -32.366, 3.4545, -55.235, -6.18,  -102.54,
                  -83.347, 6.5883,  -40.411, -92.941, -31.38, -46.445, 3.2142, 3.4031,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0, -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 56.0, -6.6729, -12.0, 0.10259, 0.0, 40.0, 74.986, 6.2444);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 264.75);
        setStrike(l, -17.447, 0.46299, 22.064, 2.659, 1.7022);
        setHard(l, -24.266, -30.46, 288.23, 12.492);
        l.mode = {-46.182, -46.169, -34.932, -48.862, -60.675, -35.765, -40.422, -42.092,
                  -45.076, -50.225, -30.118, -46.083, -39.881, -43.239, -27.206, -37.299,
                  -37.212, -42.073, -55.722, -37.691, -42.364, -37.639, -38.997, -44.466,
                  -38.7,   -29.239, -39.377, -57.031, -52.664, -46.024, -43.617, -31.457,
                  -75.846, -82.949, -120.0,  -66.251, -79.38,  -114.17, -100.25, -75.316,
                  -42.473, -24.231, -29.11,  -44.02,  -40.312, -36.075, -32.092, -50.193,
                  -46.561, -29.567, -36.189, -43.454, -27.844, -120.0,  -120.0,  -120.0,
                  -31.731, -47.871, -120.0,  -24.031, -46.194, -120.0,  -43.083, -37.15};
        l.fast = {-30.538, -27.239, -6.9465, -38.715,  -9.4356, -6.0794, -18.414, -19.381,
                  -32.941, -9.746,  -7.0565, 0.066877, -24.993, -34.326, -9.0071, -14.926,
                  -25.749, -1.9331, -120.0,  -120.0,   -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -43.181, -43.349, -120.0, -120.0, -120.0, -120.0};
        l.ring = {-49.616, 3.0534, -121.35, -21.025, -13.095, 0.74499, -6.1945, -99.764,
                  -3.0523, 3.1503, -7.3665, -112.59, -80.598, -8.7108, -14.159, 8.5973,
                  -21.095, -120.0, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 104.0, -6.3102, -12.0, 0.10259, 0.0, 40.0, 33.174, 8.7164);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 79.426);
        setStrike(l, 7.0257, 0.7897, 5.55, 1.0959, 3.3646);
        setHard(l, -34.372, -67.0, 140.72, 10.248);
        l.mode = {-46.535, -47.963, -33.233, -43.844, -47.411, -55.727, -41.696, -23.874,
                  -37.741, -54.117, -38.363, -29.144, -43.771, -40.778, -28.797, -41.967,
                  -44.544, -41.822, -50.002, -39.438, -47.422, -38.124, -29.322, -56.954,
                  -32.132, -38.563, -114.29, -72.919, -83.823, -90.269, -39.156, -33.44,
                  -63.983, -87.321, -93.322, -60.287, -29.175, -120.0,  -88.022, -91.977,
                  -30.96,  -39.086, -30.902, -32.883, -43.848, -27.51,  -38.663, -23.552,
                  -28.172, -49.679, -51.621, -44.001, -45.825, -120.0,  -120.0,  -120.0,
                  -31.981, -43.903, -120.0,  -22.303, -51.04,  -120.0,  -47.88,  -19.906};
        l.fast = {-33.727, -16.011,   -38.094, -10.796, -6.6815, -8.1179, -31.658, -28.062,
                  -28.112, -29.484,   -13.611, -3.5125, -9.3999, -20.525, -16.811, -17.359,
                  -2.8602, -0.094574, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -41.314, -51.256, -120.0, -120.0, -120.0, -120.0};
        l.ring = {-30.062, 5.9881,  -84.783, -17.814, 9.4055,  -9.6494, -1.9163, -102.17,
                  -6.1331, -28.996, -1.7556, -80.806, -61.285, -11.083, -1.3828, 6.3839,
                  -26.263, -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke25(Kit& k) {
    Recipe& r = k.recipe[25];
    setRecipe(r, 9, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -1.9454, -12.0, 0.10259, 0.0, 40.0, 13.717, 168.39);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 401.1);
        setStrike(l, -59.087, 0.43171, 11.694, 8.268, 0.71475);
        setHard(l, -36.708, -58.547, 173.97, -5.3216);
        l.mode = {-43.985, -42.185, -47.279, -37.814, -37.144, -43.009, -49.191, -53.951,
                  -39.129, -58.328, -69.197, -72.278, -49.015, -97.351, -30.199, -38.126,
                  -34.066, -44.757, -51.299, -44.102, -34.742, -36.8,   -36.938, -45.266,
                  -37.568, -23.279, -70.098, -43.195, -51.808, -53.789, -22.656, -27.484,
                  -27.428, -43.377, -62.555, -29.191, -37.707, -47.649, -44.928, -44.134,
                  -37.118, -41.868, -33.244, -54.615, -32.807, -30.359, -42.818, -31.614,
                  -48.653, -48.137, -46.887, -51.768, -39.249, -59.465, -47.318, -19.579,
                  -40.226, -35.261, -26.575, -27.112, -44.859, -31.618, -42.08,  -25.712};
        l.fast = {-37.18,  -51.049, -28.671, -11.031, -58.4,   -10.325, -10.383, -28.128,
                  -11.106, -29.033, -9.9021, -2.802,  -13.495, -11.681, -14.189, -10.188,
                  -11.479, -14.196, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -41.123, -40.02, -120.0, -120.0, -120.0, -120.0};
        l.ring = {-16.684, -14.228, -115.18, -53.664, 9.8453,  -65.445, -11.634, -103.56,
                  6.7801,  2.8705,  -1.3698, -43.13,  -11.747, 5.0743,  -28.402, 4.7774,
                  -14.399, -39.068, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke26(Kit& k) {
    Recipe& r = k.recipe[26];
    setRecipe(r, 9, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -7.6909, -16.0, 0.10259, 0.0, 40.0, 17.986, 10.618);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 152.41);
        setBloom(l, 2, 0.0, 371.77);
        setStrike(l, -59.167, 0.8178, 19.145, 1.4844, 35.5);
        setHard(l, -1.7021, -28.027, 250.42, -11.823);
        l.mode = {-7.716,  -30.585, -33.191, -14.843, -35.161, -26.908, -9.6224, -33.116,
                  -25.078, -20.006, -26.049, -54.213, -23.38,  -101.72, -10.471, -43.544,
                  -30.982, -24.283, -36.797, -30.74,  -90.062, -47.655, -21.031, -28.193,
                  -27.327, -26.713, -81.691, -28.769, -31.162, -44.864, -26.853, -25.073,
                  -43.613, -35.206, -69.92,  -21.444, -22.599, -50.817, -62.203, -68.714,
                  -18.232, -18.717, -40.645, -35.16,  -15.518, -6.4048, -27.287, -14.317,
                  -39.891, -38.591, -32.774, -23.226, -24.886, -120.0,  -120.0,  -120.0,
                  -43.512, -32.909, -120.0,  -31.553, -26.063, -120.0,  -18.65,  -21.943};
        l.fast = {-25.619, -14.259, 1.9216,  -11.182, -29.553, -82.509, -13.43,   -20.536,
                  -9.7701, -5.9429, -10.031, -20.854, -16.98,  -9.296,  -0.51764, -14.911,
                  -1.5825, -88.933, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-32.0, -32.0, -32.0, -32.0, -22.0, -22.0, -22.0, -22.0,  -22.0,  -22.0,  -22.0,
                  -22.0, -22.0, -22.0, -22.0, -22.0, -22.0, -22.0, -120.0, -120.0, -120.0, -120.0};
        l.ring = {15.092,  13.296,  -73.184,  -2.6104, 30.559,  -55.863, -0.26859, 17.809,
                  -46.513, 25.917,  -0.98024, -11.283, -6.2207, 15.373,  15.299,   2.8893,
                  -12.866, -26.166, -120.0,   -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -6.1483, -16.0, 0.10259, 0.0, 40.0, 0.24632, 29.984);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 10.401, 42.111);
        setBloom(l, 2, 0.0, 197.02);
        setStrike(l, -26.319, 0.64889, 74.352, 9.3759, 49.886);
        setHard(l, -34.041, -42.203, 51.615, 5.3343);
        l.mode = {-14.463, -36.378, -68.45,  -38.097, -23.057, -35.001, -22.955, -14.348,
                  -25.581, -33.467, -30.024, -44.133, -42.5,   -88.847, -15.731, -49.45,
                  -31.216, -36.57,  -42.477, -19.767, -74.947, -42.574, -30.214, -27.661,
                  -45.117, -34.845, -71.148, -54.002, -32.99,  -66.095, -29.695, -20.408,
                  -35.33,  -26.991, -37.442, -41.18,  -32.307, -39.075, -23.257, -30.516,
                  -36.887, -13.975, -28.178, -28.75,  -25.149, -17.625, -23.486, -27.53,
                  -27.177, -39.738, -26.007, -24.666, -26.004, -120.0,  -120.0,  -120.0,
                  -26.609, -27.421, -120.0,  -19.819, -33.812, -120.0,  -19.228, -21.752};
        l.fast = {-10.034, -11.254, -75.038, -14.019, -17.583, -4.9569, -17.686, -41.723,
                  -9.886,  -19.767, -22.015, -54.775, -14.361, -22.835, -9.1159, -19.322,
                  0.53449, -13.767, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-50.962, -3.0172, -31.495, -14.473, -2.113,  -29.412, -14.215, -25.591,
                  -23.067, -42.727, -35.751, -13.617, -1.6677, -50.024, -10.066, -58.515,
                  -14.342, -34.718, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-0.8674, 15.12,  -64.37, 1.2297,  7.9762, -120.0, 8.1862, 29.246,
                  -20.352, 13.439, 35.77,  -12.429, 22.841, 10.853, 12.679, 7.3157,
                  12.452,  -5.905, -120.0, -120.0,  -120.0, -120.0};
    }
}

void fittedPiece10(Kit& k) {
    Model& m = k.model[10];
    setPiece(m, 28, 18, 264.0, -19.674, 0.0, 1.5, 0.6, 3.0, 66.729, -40.0);
    setLid(m, 10764.0, 331.94);
    setPart(m, 0, 11.386, -0.77042, 0.62999, 55.667);
    setPart(m, 1, 7.404, -3.3818, -0.49728, 59.333);
    setPart(m, 2, -1.4911, 0.19243, 0.43738, 168.67);
    setPlate(m, 5.8534, 0.1374, 508.66, 635.34, 337.6, 58.389, 0.16529, 19.449);
    setPlateStage(m, -1.9781, 4.0093, 0.41935, 0.058945, 0.79971);
    setPlateHeat(m, 853.94, 1003.0, 1.2723);
    setTip(m, 6954.6, 1.2321, 1.0308);
    setMode(m, 0, 166.74, 450.0, 0.0, 0.0, 0.64687, 0.0, 0.0);
    setMode(m, 1, 273.63, 1440.3, 0.0, 0.0, 0.49464, 0.0, 0.0);
    setMode(m, 2, 370.54, 362.07, 0.0, 0.0, 0.33303, 0.0, 0.0);
    setMode(m, 3, 381.19, 818.2, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 4, 389.21, 587.78, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 5, 411.72, 571.46, 0.0, 0.0, 0.38404, 0.0, 0.0);
    setMode(m, 6, 436.79, 756.69, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 7, 452.12, 1095.1, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 8, 475.51, 738.59, 0.0, 0.0, 0.40184, 0.0, 0.0);
    setMode(m, 9, 524.9, 184.8, 0.0, 0.0, 0.66276, 0.0, 0.0);
    setMode(m, 10, 1262.7, 1317.0, 0.0, 0.0, 0.84639, 0.0, 0.0);
    setMode(m, 11, 1276.9, 609.45, 0.0, 0.0, 1.1708, 0.0, 0.0);
    setMode(m, 12, 1333.1, 642.21, 0.0, 0.0, 0.41925, 0.0, 0.0);
    setMode(m, 13, 1725.6, 592.57, 0.0, 0.0, 0.43644, 0.0, 0.0);
    setMode(m, 14, 1830.1, 1059.7, 0.0, 0.0, 0.31545, 0.0, 0.0);
    setMode(m, 15, 1887.6, 1166.3, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 16, 2149.0, 1797.3, 0.0, 0.0, 0.78544, 0.0, 0.0);
    setMode(m, 17, 2202.1, 1754.8, 0.0, 0.0, 2.5014, 0.0, 0.0);
    setMode(m, 18, 2484.3, 998.78, 0.0, 0.0, 0.86707, 0.0, 0.0);
    setMode(m, 19, 2549.1, 825.62, 0.0, 0.0, 1.573, 0.0, 0.0);
    setMode(m, 20, 3298.8, 704.9, 0.0, 0.0, 1.2427, 0.0, 0.0);
    setMode(m, 21, 3328.3, 985.22, 0.0, 0.0, 0.71653, 0.0, 0.0);
    setMode(m, 22, 3957.9, 300.0, 0.0, 0.0, 1.1866, 0.0, 0.0);
    setMode(m, 23, 4201.0, 450.0, 0.0, 0.0, 0.47387, 0.0, 0.0);
    setMode(m, 24, 4378.6, 661.15, 0.0, 0.0, 0.59665, 0.0, 0.0);
    setMode(m, 25, 4443.0, 571.81, 0.0, 0.0, 1.1189, 0.0, 0.0);
    setMode(m, 26, 4655.6, 129.55, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 27, 4998.1, 450.0, 0.0, 0.0, 0.71476, 0.0, 0.0);
    setTurn(m, 0, -1.338);
    setTurn(m, 1, -2.2);
    setTurn(m, 2, 1.3369);
    setTurn(m, 3, 0.5323);
    setTurn(m, 4, -1.3868);
    setTurn(m, 5, 2.2);
    setTurn(m, 6, 0.9434);
    setTurn(m, 7, -1.7134);
    setTurn(m, 8, 2.2);
    setTurn(m, 9, 2.2);
    setTurn(m, 10, -1.2201);
    setTurn(m, 11, -1.1522);
    setTurn(m, 12, -2.2);
    setTurn(m, 13, 0.092799);
    setTurn(m, 14, 0.90657);
    setTurn(m, 15, -0.43886);
    setTurn(m, 16, 2.2);
    setTurn(m, 17, -1.0219);
    setTurn(m, 18, 0.9308);
    setTurn(m, 19, -1.5652);
    setTurn(m, 20, -1.4531);
    setTurn(m, 21, 0.39406);
    setTurn(m, 22, 0.85296);
    setTurn(m, 23, 0.57475);
    setTurn(m, 24, 0.086314);
    setTurn(m, 25, -0.29097);
    setTurn(m, 26, 0.15609);
    setTurn(m, 27, 0.8859);
    setBand(m, 0, 1, 330.0, 3.8727, 21.086, 4505.8);
    setBand(m, 1, 1, 416.12, 3.8727, 19.722, 2173.4);
    setBand(m, 2, 1, 524.71, 3.8727, 20.356, 1030.6);
    setBand(m, 3, 1, 661.64, 3.8727, 11.189, 1638.2);
    setBand(m, 4, 1, 834.3, 3.8727, 19.644, 904.98);
    setBand(m, 5, 1, 1052.0, 3.8727, 6.2519, 459.53);
    setBand(m, 6, 1, 1326.6, 3.8727, 13.937, 1206.8);
    setBand(m, 7, 1, 1672.7, 3.8727, 10.131, 1344.0);
    setBand(m, 8, 1, 2109.3, 3.8727, 50.904, 1358.4);
    setBand(m, 9, 1, 2659.7, 3.8727, 37.801, 1197.0);
    setBand(m, 10, 2, 3353.8, 3.8727, 66.559, 952.02);
    setBand(m, 11, 2, 4229.0, 3.8727, 52.568, 791.73);
    setBand(m, 12, 2, 5332.6, 3.8727, 2.9272, 655.29);
    setBand(m, 13, 2, 6724.2, 3.8727, 42.542, 510.98);
    setBand(m, 14, 2, 8479.0, 3.8727, 48.958, 846.15);
    setBand(m, 15, 2, 10692.0, 3.8727, 27.582, 377.45);
    setBand(m, 16, 2, 13482.0, 3.8727, 30.306, 82.031);
    setBand(m, 17, 2, 17000.0, 3.8727, 23.861, 29.666);
}

void fittedStroke27(Kit& k) {
    Recipe& r = k.recipe[27];
    setRecipe(r, 10, 2, 0, 0.95);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -8.2879, -19.0, 0.17006, 0.0, 40.0, 9.1693, 73.104);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 87.919);
        setBloom(l, 2, 0.0, 41.739);
        setStrike(l, -54.025, 0.6321, 36.672, 3.8573, 1.2265);
        setHard(l, -2.0213, -8.3815, 51.837, -31.198);
        l.mode = {-39.645, -89.811, -48.849, -20.964, -24.545, -10.361, -25.404,
                  -16.116, -33.852, -30.215, -23.118, -41.432, -40.128, -28.887,
                  -63.023, -42.405, -72.597, -45.027, -42.364, -31.04,  -21.834,
                  -14.863, -65.209, -40.677, -9.7239, -80.4,   -26.141, -40.135};
        l.fast = {-4.7865, -37.866, -48.116, -20.537, -27.915, -43.946, -40.712, -32.935,
                  -55.271, -51.503, -3.7042, -33.406, -11.448, -4.4694, 8.4009,  -8.2463,
                  -3.5571, -18.109, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -61.91,  -26.55,
                  -25.669, -14.825, -14.868, -52.081, -26.077, -24.064, -39.321, -30.516,
                  -58.195, -24.05,  -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-20.716, -15.414,   8.1232, -5.0982, -9.1999, -8.9141, 0.88819, -49.794,
                  -2.1159, -0.065925, -18.94, -12.573, -28.889, -57.021, -26.773, -43.424,
                  -41.589, -26.741,   -120.0, -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -8.0981, -12.0, 0.17006, 0.0, 40.0, 1.7605, 116.08);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 2.9459, 597.64);
        setBloom(l, 2, 0.0, 59.923);
        setStrike(l, -17.38, 0.79731, 0.66855, 1.0296, 142.14);
        setHard(l, -0.47376, -24.769, 15.064, -32.314);
        l.mode = {-36.926, -36.168, -24.758, -29.873, -25.106, -19.785, -22.632,
                  -23.708, -18.341, -18.152, -40.168, -32.382, -35.08,  -25.331,
                  -35.277, -33.765, -33.463, -48.765, -25.139, -22.096, -22.719,
                  -21.039, -18.415, -20.625, -15.608, -22.586, -10.511, -21.076};
        l.fast = {5.0606,  18.628,  -2.3527, -4.5225, -16.732, -34.225, -32.075, -0.13163,
                  -31.881, -29.339, -21.164, -32.5,   -35.705, -15.899, -16.365, -1.935,
                  -32.506, -12.262, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -22.624, -55.331,
                  -53.697, -23.69,  -50.177, -44.815, -23.048, -54.589, -34.889, -16.247,
                  -55.914, -51.702, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-10.517, 7.517,   -0.78652, -54.277, -33.806, -57.671, -32.001, -2.2133,
                  -51.038, -38.637, -20.208,  15.319,  11.97,   -44.961, -2.2985, -28.656,
                  -2.6469, -35.519, -120.0,   -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece11(Kit& k) {
    Model& m = k.model[11];
    setPiece(m, 0, 18, 240.0, 2.0, -0.15, 0.25, 0.0, 3.0, 93.875, -40.0);
    setLid(m, 10306.0, 157.91);
    setPart(m, 0, 1.5, 1.5, 0.25, 18.333);
    setPart(m, 1, 0.0, -0.5, 0.15, 47.0);
    setPart(m, 2, -0.5, -0.5, 0.05, 96.0);
    setTip(m, 5946.3, 1.0666, 5.543);
    setCloud(m, 0.79193, 350.0, 14800.0, 26.0, 18.0, 2.5854, 8.0, 6.0, 0.13359);
    setBand(m, 0, 0, 330.0, 3.8727, 55.0, 818.38);
    setBand(m, 1, 0, 415.77, 3.8727, 55.0, 808.39);
    setBand(m, 2, 0, 523.84, 3.8727, 55.0, 819.85);
    setBand(m, 3, 0, 660.0, 3.8727, 55.0, 555.24);
    setBand(m, 4, 0, 831.55, 3.8727, 54.618, 480.85);
    setBand(m, 5, 1, 1047.7, 3.8727, 55.0, 1338.7);
    setBand(m, 6, 1, 1320.0, 3.8727, 55.0, 1368.5);
    setBand(m, 7, 1, 1663.1, 3.8727, 55.0, 1378.9);
    setBand(m, 8, 1, 2095.4, 3.8727, 55.0, 164.26);
    setBand(m, 9, 2, 2640.0, 3.8727, 37.373, 939.51);
    setBand(m, 10, 2, 3326.2, 3.8727, 55.0, 440.85);
    setBand(m, 11, 2, 4190.7, 3.8727, 44.763, 719.64);
    setBand(m, 12, 2, 5280.0, 3.8727, 34.691, 495.24);
    setBand(m, 13, 2, 6652.4, 3.8727, 55.0, 607.19);
    setBand(m, 14, 2, 8381.5, 3.8727, 45.007, 397.8);
    setBand(m, 15, 2, 10560.0, 3.8727, 55.0, 220.98);
    setBand(m, 16, 2, 13305.0, 3.8727, 55.0, 322.67);
    setBand(m, 17, 2, 16763.0, 3.8727, 15.374, 1390.0);
}

void fittedStroke28(Kit& k) {
    Recipe& r = k.recipe[28];
    setRecipe(r, 11, 2, 0, 0.95);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -2.9068, -18.0, 0.35, 0.0, 40.0, 45.506, 16.722);
        setBloom(l, 0, 2.0, 90.426);
        setBloom(l, 1, 2.0, 59.677);
        setBloom(l, 2, 30.0, 131.08);
        setHard(l, -120.0, -120.0, 121.7, -3.8507);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {14.383,  -5.6036, -5.7169, -50.052, -25.055, -31.726,  -15.354,   -11.613,
                  -32.166, -13.412, -60.378, -21.249, -2.8938, -0.71857, -0.087767, -37.824,
                  -30.742, -26.855, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {11.242,  -2.2757, -6.9426, 2.4476,  -23.966, -24.82,  -7.2392, -1.6335,
                  -8.6995, -1.9435, 0.55188, -4.7208, -6.8507, -11.111, -11.891, -42.216,
                  -46.835, -47.245, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -5.1422, -17.0, 0.35, 0.0, 40.0, 10.253, 54.106);
        setBloom(l, 0, 4.0, 82.362);
        setBloom(l, 1, 30.0, 94.96);
        setBloom(l, 2, 0.0, 231.07);
        setHard(l, -120.0, -120.0, 16.446, -21.678);
        l.mode = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.fast = {-28.747, 7.5696,  2.6769,  -4.4706, -66.055, -8.3376, -4.2185, -7.8912,
                  4.551,   -34.93,  0.33329, -12.89,  -26.64,  -23.803, -8.1215, -10.985,
                  -5.4654, -23.442, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {0.47372, 14.24,   1.6328, -1.2952, -14.606, -57.908, -10.208, 0.16127,
                  3.0805,  -1.772,  8.674,  6.5272,  9.0971,  -26.263, -31.071, -29.706,
                  -33.629, -11.622, -120.0, -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece12(Kit& k) {
    Model& m = k.model[12];
    setPiece(m, 28, 18, 264.0, 42.507, -0.739, 0.846, 0.6, 3.0, 80.0, -40.0);
    setLid(m, 19171.0, 2410.1);
    setPart(m, 0, -4.6311, -6.0185, -0.44325, 28.333);
    setPart(m, 1, 1.3452, 8.1661, -0.11022, 50.0);
    setPart(m, 2, 5.839, 4.0032, 0.19881, 143.33);
    setPlate(m, 5.979, 0.21066, 1963.7, 610.57, 238.92, 286.73, 0.52924, 19.98);
    setPlateStage(m, 7.3053, 1.9263, -0.44006, 0.44878, 1.1172);
    setPlateHeat(m, 797.87, 685.81, 10.128);
    setTip(m, 5878.4, 0.36464, 5.424);
    setMode(m, 0, 260.03, 810.5, 0.0, 0.0, 1.5785, 0.0, 0.14642);
    setMode(m, 1, 486.51, 359.25, 0.0, 0.0, 2.1338, 0.0, 0.72465);
    setMode(m, 2, 493.8, 489.2, 0.0, 0.0, 1.9537, 0.0, 0.27771);
    setMode(m, 3, 499.18, 549.32, 0.0, 0.0, 2.4872, 0.0, 1.663);
    setMode(m, 4, 1035.2, 587.72, 0.0, 0.0, 1.1561, 0.0, 1.6776);
    setMode(m, 5, 1133.5, 525.69, 0.0, 0.0, 1.4921, 0.0, 0.82176);
    setMode(m, 6, 1393.6, 2200.0, 0.0, 0.0, 1.3254, 0.0, 1.014);
    setMode(m, 7, 1537.5, 331.83, 0.0, 0.0, 0.95776, 0.0, 0.90678);
    setMode(m, 8, 1615.5, 581.04, 0.0, 0.0, 0.70393, 0.0, 0.9453);
    setMode(m, 9, 2150.7, 450.0, 0.0, 0.0, 3.0, 0.0, 1.3637);
    setMode(m, 10, 2242.5, 375.21, 0.0, 0.0, 0.98131, 0.0, 0.64434);
    setMode(m, 11, 2269.4, 465.66, 0.0, 0.0, 0.42205, 0.0, 1.3119);
    setMode(m, 12, 2294.0, 267.55, 0.0, 0.0, 1.788, 0.0, 0.0);
    setMode(m, 13, 2680.6, 274.92, 0.0, 0.0, 0.57359, 0.0, 0.0);
    setMode(m, 14, 2721.7, 450.0, 0.0, 0.0, 1.5772, 0.0, 0.0);
    setMode(m, 15, 2949.0, 413.32, 0.0, 0.0, 0.34492, 0.0, 0.0);
    setMode(m, 16, 2979.6, 1236.1, 0.0, 0.0, 0.94788, 0.0, 0.0);
    setMode(m, 17, 3004.8, 893.5, 0.0, 0.0, 1.3445, 0.0, 0.0);
    setMode(m, 18, 3466.3, 161.92, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 19, 3554.0, 145.94, 0.0, 0.0, 0.93965, 0.0, 0.0);
    setMode(m, 20, 3627.3, 137.74, 0.0, 0.0, 1.8687, 0.0, 0.0);
    setMode(m, 21, 3771.7, 357.03, 0.0, 0.0, 1.2195, 0.0, 0.0);
    setMode(m, 22, 3808.1, 267.99, 0.0, 0.0, 3.0, 0.0, 0.0);
    setMode(m, 23, 4271.2, 279.78, 0.0, 0.0, 1.1335, 0.0, 0.0);
    setMode(m, 24, 4550.9, 529.78, 0.0, 0.0, 1.069, 0.0, 0.0);
    setMode(m, 25, 4592.5, 379.55, 0.0, 0.0, 1.6768, 0.0, 0.0);
    setMode(m, 26, 4659.2, 352.46, 0.0, 0.0, 0.67266, 0.0, 0.0);
    setMode(m, 27, 4912.0, 297.15, 0.0, 0.0, 0.50219, 0.0, 0.0);
    setTurn(m, 0, 0.72532);
    setTurn(m, 1, 2.2);
    setTurn(m, 2, 2.2);
    setTurn(m, 3, 2.2);
    setTurn(m, 4, -1.0402);
    setTurn(m, 5, -0.29415);
    setTurn(m, 6, 0.58998);
    setTurn(m, 7, 1.5963);
    setTurn(m, 8, -0.84556);
    setTurn(m, 9, -1.0572);
    setTurn(m, 10, 1.5903);
    setTurn(m, 11, 2.2);
    setTurn(m, 12, 0.26839);
    setTurn(m, 13, 1.2371);
    setTurn(m, 14, 0.5778);
    setTurn(m, 15, -1.3672);
    setTurn(m, 16, 0.21054);
    setTurn(m, 17, 0.60025);
    setTurn(m, 18, -1.6327);
    setTurn(m, 19, -0.70318);
    setTurn(m, 20, -0.19129);
    setTurn(m, 21, -0.74855);
    setTurn(m, 22, -2.1527);
    setTurn(m, 23, -1.6315);
    setTurn(m, 24, 0.52401);
    setTurn(m, 25, -0.91156);
    setTurn(m, 26, 1.095);
    setTurn(m, 27, 0.54189);
    setBand(m, 0, 1, 330.0, 3.8727, 21.906, 1299.9);
    setBand(m, 1, 1, 416.12, 3.8727, 2.0278, 489.31);
    setBand(m, 2, 1, 524.71, 3.8727, 6.4494, 136.22);
    setBand(m, 3, 1, 661.64, 3.8727, 6.0705, 113.47);
    setBand(m, 4, 1, 834.3, 3.8727, 6.7141, 63.965);
    setBand(m, 5, 1, 1052.0, 3.8727, 11.394, 862.45);
    setBand(m, 6, 1, 1326.6, 3.8727, 14.742, 1626.7);
    setBand(m, 7, 1, 1672.7, 3.8727, 7.9215, 696.45);
    setBand(m, 8, 1, 2109.3, 3.8727, 3.7009, 133.52);
    setBand(m, 9, 1, 2659.7, 3.8727, 33.142, 659.24);
    setBand(m, 10, 2, 3353.8, 3.8727, 53.278, 714.59);
    setBand(m, 11, 2, 4229.0, 3.8727, 80.399, 485.58);
    setBand(m, 12, 2, 5332.6, 3.8727, 65.94, 271.64);
    setBand(m, 13, 2, 6724.2, 3.8727, 12.831, 16.577);
    setBand(m, 14, 2, 8479.0, 3.8727, 74.098, 287.37);
    setBand(m, 15, 2, 10692.0, 3.8727, 34.778, 237.61);
    setBand(m, 16, 2, 13482.0, 3.8727, 40.33, 217.65);
    setBand(m, 17, 2, 17000.0, 3.8727, 25.109, 181.75);
}

void fittedStroke29(Kit& k) {
    Recipe& r = k.recipe[29];
    setRecipe(r, 12, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -7.6448, -17.0, 0.13435, 0.0, 40.0, 22.745, 24.105);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 30.568);
        setBloom(l, 2, 13.296, 135.54);
        setStrike(l, -87.964, 0.74244, 1.4308, 66.467, 36.407);
        setHard(l, 1.8859, -71.203, 31.251, -8.7971);
        l.mode = {-46.221, -58.616, -26.658, -55.019, -51.708, -27.572, -33.95,
                  -63.1,   -71.996, -65.515, -23.659, -56.448, -62.276, -68.819,
                  -87.904, -49.229, -52.709, -30.703, -71.031, -26.561, -39.221,
                  -27.05,  -77.765, -45.889, -56.768, -68.457, -23.479, -23.341};
        l.fast = {19.954,  -6.3722, 3.6743,  -18.561, 10.745,  14.109,  -29.005, -26.019,
                  -3.8208, -24.355, -48.672, 8.3417,  -28.566, -28.958, -17.753, -10.555,
                  -23.754, -2.9006, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -26.318, -21.647,
                  -7.577,  -26.352, -37.802, -11.383, -20.709, -8.7238, -12.382, -33.32,
                  -26.393, -22.509, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-20.512, -7.7814, 7.0087, 5.4869, -27.553, -28.949, -46.904, -12.546,
                  -22.949, -22.572, 2.2828, 9.8458, 17.058,  14.535,  -7.0792, 0.74588,
                  -8.1566, -17.724, -120.0, -120.0, -120.0,  -120.0};
    }
}

void fittedPiece13(Kit& k) {
    Model& m = k.model[13];
    setPiece(m, 29, 18, 264.0, 12.703, -1.775, 0.044, 0.6, 3.0, 100.48, -40.0);
    setLid(m, 4518.8, 2639.0);
    setPart(m, 0, -5.6445, -10.621, 0.83046, 25.333);
    setPart(m, 1, 1.2019, 6.2079, -0.080042, 50.333);
    setPart(m, 2, 0.77913, 3.54, -0.027511, 167.0);
    setPlate(m, 5.8793, 0.01836, 2027.5, 880.09, 193.89, 184.78, 0.40888, 10.83);
    setPlateStage(m, -0.27222, 2.4334, 0.10906, 0.34378, 5.9982);
    setPlateHeat(m, 908.5, 254.11, -5.7767);
    setTip(m, 10565.0, 2.3445, 0.42165);
    setMode(m, 0, 199.03, 394.45, 0.0, 0.0, 2.6858, 0.0, 0.43742);
    setMode(m, 1, 217.11, 357.21, 0.0, 0.0, 3.0, 0.0, 0.9114);
    setMode(m, 2, 261.08, 1453.1, 0.0, 0.0, 3.0, 0.0, 0.1231);
    setMode(m, 3, 556.46, 107.85, 0.0, 0.0, 2.0783, 0.0, 2.1641);
    setMode(m, 4, 788.63, 153.1, 0.0, 0.0, 1.9404, 0.0, 1.7764);
    setMode(m, 5, 858.03, 217.68, 0.0, 0.0, 2.4886, 0.0, 0.025415);
    setMode(m, 6, 905.57, 536.42, 0.0, 0.0, 1.8178, 0.0, 1.0505);
    setMode(m, 7, 913.31, 478.78, 0.0, 0.0, 1.2366, 0.0, 1.6079);
    setMode(m, 8, 936.53, 776.92, 0.0, 0.0, 1.6048, 0.0, 0.37257);
    setMode(m, 9, 968.28, 330.14, 0.0, 0.0, 0.32788, 0.0, 1.0928);
    setMode(m, 10, 1012.2, 559.01, 0.0, 0.0, 0.48224, 0.0, 0.90456);
    setMode(m, 11, 1026.4, 565.32, 0.0, 0.0, 0.73572, 0.0, 0.8637);
    setMode(m, 12, 1199.2, 2117.9, 0.0, 0.0, 1.878, 0.0, 0.0);
    setMode(m, 13, 1338.9, 462.07, 0.0, 0.0, 1.1543, 0.0, 0.0);
    setMode(m, 14, 1409.3, 365.67, 0.0, 0.0, 1.118, 0.0, 0.0);
    setMode(m, 15, 1432.8, 112.56, 0.0, 0.0, 2.0606, 0.0, 0.0);
    setMode(m, 16, 1453.5, 145.56, 0.0, 0.0, 1.2266, 0.0, 0.0);
    setMode(m, 17, 1619.6, 529.85, 0.0, 0.0, 2.1839, 0.0, 0.0);
    setMode(m, 18, 1710.2, 472.33, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 19, 1864.1, 551.16, 0.0, 0.0, 0.54593, 0.0, 0.0);
    setMode(m, 20, 1882.1, 1221.9, 0.0, 0.0, 0.77151, 0.0, 0.0);
    setMode(m, 21, 2096.5, 472.52, 0.0, 0.0, 0.39772, 0.0, 0.0);
    setMode(m, 22, 2295.9, 447.88, 0.0, 0.0, 0.77411, 0.0, 0.0);
    setMode(m, 23, 2387.6, 366.19, 0.0, 0.0, 2.0517, 0.0, 0.0);
    setMode(m, 24, 2510.0, 335.54, 0.0, 0.0, 0.48706, 0.0, 0.0);
    setMode(m, 25, 2633.7, 295.12, 0.0, 0.0, 0.64536, 0.0, 0.0);
    setMode(m, 26, 2968.5, 287.81, 0.0, 0.0, 0.62266, 0.0, 0.0);
    setMode(m, 27, 3424.8, 351.09, 0.0, 0.0, 0.7135, 0.0, 0.0);
    setMode(m, 28, 3691.5, 137.48, 0.0, 0.0, 1.1338, 0.0, 0.0);
    setTurn(m, 0, 2.1563);
    setTurn(m, 1, 2.2);
    setTurn(m, 2, -2.2);
    setTurn(m, 3, 1.0315);
    setTurn(m, 4, -1.8556);
    setTurn(m, 5, 0.42651);
    setTurn(m, 6, 1.9115);
    setTurn(m, 7, 2.2);
    setTurn(m, 8, -1.594);
    setTurn(m, 9, 0.35867);
    setTurn(m, 10, 0.46375);
    setTurn(m, 11, 0.32154);
    setTurn(m, 12, 1.7781);
    setTurn(m, 13, -0.9909);
    setTurn(m, 14, -0.61497);
    setTurn(m, 15, -1.6369);
    setTurn(m, 16, -0.20959);
    setTurn(m, 17, 0.33536);
    setTurn(m, 18, 0.51266);
    setTurn(m, 19, 1.2696);
    setTurn(m, 20, 0.45251);
    setTurn(m, 21, -0.96602);
    setTurn(m, 22, -1.04);
    setTurn(m, 23, -0.7294);
    setTurn(m, 24, -1.447);
    setTurn(m, 25, 0.39881);
    setTurn(m, 26, -0.54128);
    setTurn(m, 27, 0.76564);
    setTurn(m, 28, -0.059426);
    setBand(m, 0, 1, 330.0, 3.8727, 15.445, 8999.9);
    setBand(m, 1, 1, 416.12, 3.8727, 18.281, 2091.1);
    setBand(m, 2, 1, 524.71, 3.8727, 18.407, 27.241);
    setBand(m, 3, 1, 661.64, 3.8727, 9.3491, 4009.6);
    setBand(m, 4, 1, 834.3, 3.8727, 5.1697, 2294.7);
    setBand(m, 5, 1, 1052.0, 3.8727, 3.7002, 1251.9);
    setBand(m, 6, 1, 1326.6, 3.8727, 7.4879, 752.29);
    setBand(m, 7, 1, 1672.7, 3.8727, 12.068, 1417.5);
    setBand(m, 8, 1, 2109.3, 3.8727, 42.34, 882.68);
    setBand(m, 9, 1, 2659.7, 3.8727, 80.724, 617.2);
    setBand(m, 10, 2, 3353.8, 3.8727, 80.855, 546.99);
    setBand(m, 11, 2, 4229.0, 3.8727, 26.928, 509.37);
    setBand(m, 12, 2, 5332.6, 3.8727, 65.521, 219.18);
    setBand(m, 13, 2, 6724.2, 3.8727, 25.752, 203.77);
    setBand(m, 14, 2, 8479.0, 3.8727, 25.199, 277.46);
    setBand(m, 15, 2, 10692.0, 3.8727, 3.2949, 3.0011);
    setBand(m, 16, 2, 13482.0, 3.8727, 0.43312, 11.835);
    setBand(m, 17, 2, 17000.0, 3.8727, 0.22585, 7.4014);
}

void fittedStroke30(Kit& k) {
    Recipe& r = k.recipe[30];
    setRecipe(r, 13, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -1.9591, -10.0, 0.23026, 0.0, 40.0, 41.899, 67.336);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 208.23);
        setBloom(l, 2, 1.0073, 186.14);
        setStrike(l, 7.9562, 0.55291, 15.355, 27.636, 18.593);
        setHard(l, -3.7284, -70.46, 20.736, 7.0943);
        l.mode = {-57.522, -44.879, -66.038, -37.558, -54.28,  -42.189, -23.107, -32.201,
                  -29.974, -30.258, -67.181, -43.161, -73.505, -25.476, -70.51,  -37.377,
                  -40.241, -43.889, -31.218, -33.955, -53.975, -32.199, -27.042, -44.692,
                  -17.411, -40.184, -20.819, -51.475, -52.915};
        l.fast = {-36.059, 9.7279,  -32.921, -13.879, 1.4872, -8.856,  4.8351,  -49.066,
                  -19.317, -5.7381, -1.0076, -29.337, -38.33, 0.32157, -8.2983, -17.513,
                  -17.282, 6.1025,  -120.0,  -120.0,  -120.0, -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -45.203, -42.335,
                  -40.535, -9.042,  -43.523, -36.967, -8.1087, -17.721, -6.5868, -29.879,
                  -43.038, -46.274, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-57.012, -26.135, -22.873, -44.996, -35.075, -19.984, -30.208, -24.96,
                  -11.627, -32.188, -2.0941, 4.44,    0.59894, 3.5814,  -4.2129, -24.987,
                  -49.626, -17.41,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece14(Kit& k) {
    Model& m = k.model[14];
    setPiece(m, 28, 18, 264.0, -15.371, 0.278, 0.031, 0.6, 3.0, 103.94, -40.0);
    setLid(m, 9853.6, 2384.9);
    setPart(m, 0, 5.3158, -5.9863, 0.62245, 39.333);
    setPart(m, 1, -0.87839, 7.06, -0.2292, 48.667);
    setPart(m, 2, -0.49622, 3.2788, -0.079338, 140.0);
    setPlate(m, 5.7933, 0.0063615, 2053.0, 833.0, 141.95, 183.5, 0.20366, 9.718);
    setPlateStage(m, 4.9685, 0.69285, -0.30021, 0.13622, 2.1882);
    setPlateHeat(m, 347.82, 77.634, 13.713);
    setTip(m, 8930.7, 2.3805, 0.96635);
    setMode(m, 0, 231.07, 450.0, 0.0, 0.0, 0.9092, 0.0, 0.0);
    setMode(m, 1, 721.46, 823.25, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 2, 747.22, 1023.6, 0.0, 0.0, 0.30521, 0.0, 0.0);
    setMode(m, 3, 762.92, 601.05, 0.0, 0.0, 0.3371, 0.0, 0.0);
    setMode(m, 4, 772.15, 520.26, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 5, 785.48, 512.63, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 6, 825.11, 638.39, 0.0, 0.0, 0.55425, 0.0, 0.0);
    setMode(m, 7, 1067.5, 441.29, 0.0, 0.0, 0.80028, 0.0, 0.0);
    setMode(m, 8, 1104.6, 945.17, 0.0, 0.0, 0.38856, 0.0, 0.0);
    setMode(m, 9, 1156.9, 561.27, 0.0, 0.0, 1.1692, 0.0, 0.0);
    setMode(m, 10, 1180.9, 378.44, 0.0, 0.0, 0.75146, 0.0, 0.0);
    setMode(m, 11, 1196.5, 294.71, 0.0, 0.0, 1.0411, 0.0, 0.0);
    setMode(m, 12, 1256.9, 671.5, 0.0, 0.0, 0.79055, 0.0, 0.0);
    setMode(m, 13, 1314.4, 383.15, 0.0, 0.0, 1.2711, 0.0, 0.0);
    setMode(m, 14, 1702.0, 394.35, 0.0, 0.0, 2.0451, 0.0, 0.0);
    setMode(m, 15, 1740.0, 258.51, 0.0, 0.0, 0.65755, 0.0, 0.0);
    setMode(m, 16, 1872.0, 347.77, 0.0, 0.0, 0.70162, 0.0, 0.0);
    setMode(m, 17, 1895.3, 87.365, 0.0, 0.0, 0.30648, 0.0, 0.0);
    setMode(m, 18, 2015.4, 350.19, 0.0, 0.0, 0.68238, 0.0, 0.0);
    setMode(m, 19, 2241.7, 409.5, 0.0, 0.0, 0.35112, 0.0, 0.0);
    setMode(m, 20, 2308.3, 360.14, 0.0, 0.0, 0.37331, 0.0, 0.0);
    setMode(m, 21, 2868.2, 126.28, 0.0, 0.0, 0.41561, 0.0, 0.0);
    setMode(m, 22, 3067.2, 234.56, 0.0, 0.0, 0.37639, 0.0, 0.0);
    setMode(m, 23, 3296.1, 166.11, 0.0, 0.0, 0.96405, 0.0, 0.0);
    setMode(m, 24, 3413.5, 193.97, 0.0, 0.0, 0.42199, 0.0, 0.0);
    setMode(m, 25, 3492.6, 259.96, 0.0, 0.0, 0.76256, 0.0, 0.0);
    setMode(m, 26, 4965.7, 205.84, 0.0, 0.0, 0.52383, 0.0, 0.0);
    setMode(m, 27, 5433.0, 414.76, 0.0, 0.0, 0.3, 0.0, 0.0);
    setTurn(m, 0, -1.4179);
    setTurn(m, 1, 0.22563);
    setTurn(m, 2, 0.76246);
    setTurn(m, 3, 0.29983);
    setTurn(m, 4, -2.2);
    setTurn(m, 5, 2.2);
    setTurn(m, 6, 0.091953);
    setTurn(m, 7, -1.9292);
    setTurn(m, 8, -0.5881);
    setTurn(m, 9, 0.31959);
    setTurn(m, 10, 0.37023);
    setTurn(m, 11, -0.77507);
    setTurn(m, 12, 0.91327);
    setTurn(m, 13, -1.0385);
    setTurn(m, 14, 1.2858);
    setTurn(m, 15, 0.34011);
    setTurn(m, 16, -1.4495);
    setTurn(m, 17, -0.54475);
    setTurn(m, 18, 0.70215);
    setTurn(m, 19, 1.0841);
    setTurn(m, 20, -1.8284);
    setTurn(m, 21, 0.86977);
    setTurn(m, 22, -2.2);
    setTurn(m, 23, 0.63894);
    setTurn(m, 24, 1.0493);
    setTurn(m, 25, 0.35858);
    setTurn(m, 26, -1.4797);
    setTurn(m, 27, 2.2);
    setBand(m, 0, 1, 330.0, 3.8727, 2.0133, 3696.2);
    setBand(m, 1, 1, 416.12, 3.8727, 7.7177, 1600.7);
    setBand(m, 2, 1, 524.71, 3.8727, 11.117, 44.515);
    setBand(m, 3, 1, 661.64, 3.8727, 2.0225, 2764.3);
    setBand(m, 4, 1, 834.3, 3.8727, 13.128, 2073.6);
    setBand(m, 5, 1, 1052.0, 3.8727, 17.717, 954.97);
    setBand(m, 6, 1, 1326.6, 3.8727, 8.4321, 1173.9);
    setBand(m, 7, 1, 1672.7, 3.8727, 12.478, 530.97);
    setBand(m, 8, 1, 2109.3, 3.8727, 26.647, 525.99);
    setBand(m, 9, 1, 2659.7, 3.8727, 50.612, 624.44);
    setBand(m, 10, 2, 3353.8, 3.8727, 57.917, 641.99);
    setBand(m, 11, 2, 4229.0, 3.8727, 52.051, 227.91);
    setBand(m, 12, 2, 5332.6, 3.8727, 38.89, 401.18);
    setBand(m, 13, 2, 6724.2, 3.8727, 53.449, 419.92);
    setBand(m, 14, 2, 8479.0, 3.8727, 37.245, 311.38);
    setBand(m, 15, 2, 10692.0, 3.8727, 80.136, 357.61);
    setBand(m, 16, 2, 13482.0, 3.8727, 46.827, 154.33);
    setBand(m, 17, 2, 17000.0, 3.8727, 46.215, 70.706);
}

void fittedStroke31(Kit& k) {
    Recipe& r = k.recipe[31];
    setRecipe(r, 14, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -1.7006, -8.0, 0.15645, 0.0, 40.0, 46.432, 14.72);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 151.72);
        setBloom(l, 2, 0.0, 30.983);
        setStrike(l, -3.5529, 0.94842, 1.4795, 85.515, 87.016);
        setHard(l, -3.9227, -48.697, 62.146, 4.9537);
        l.mode = {-42.035, -34.986, -39.366, -37.374, -39.493, -39.833, -41.487,
                  -37.498, -39.747, -27.745, -21.52,  -28.825, -41.105, -39.51,
                  -38.534, -28.62,  -34.54,  -29.211, -36.472, -23.979, -27.465,
                  -27.397, -21.116, -29.353, -29.644, -33.136, -30.443, -23.008};
        l.fast = {15.533,  -25.491, -0.336, 13.096,  10.748,  -20.189, -38.5,   -38.404,
                  -31.748, -48.081, -39.94, -53.765, -38.889, -28.19,  -36.856, -12.678,
                  -43.835, -19.193, -120.0, -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -31.139, -62.651,
                  -19.566, -35.195, -21.899, -37.277, -13.429, -36.008, -15.556, -42.741,
                  -58.367, -26.439, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-51.579, -51.226, -53.232, -11.842, -40.411, -11.43,  -57.625, -3.9845,
                  -51.804, -16.179, 0.92078, -6.5487, -50.428, -15.884, -20.93,  -60.076,
                  -21.835, -17.546, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece15(Kit& k) {
    Model& m = k.model[15];
    setPiece(m, 22, 18, 264.0, -47.655, 0.947, 0.043, 0.6, 3.0, 80.0, -40.0);
    setLid(m, 15250.0, 2009.1);
    setPart(m, 0, 9.4251, 23.451, 0.30473, 28.333);
    setPart(m, 1, -4.3723, 4.1812, 0.18705, 50.0);
    setPart(m, 2, -8.4167, -1.8776, 0.34281, 143.33);
    setPlate(m, 5.7205, 0.012623, 355.88, 311.86, 647.3, 163.45, 0.11567, 16.569);
    setPlateStage(m, 5.0542, -6.497, -0.13186, 0.44057, 1.8103);
    setPlateHeat(m, 1491.4, 602.3, -2.6631);
    setTip(m, 9170.5, 2.4421, 2.906);
    setMode(m, 0, 432.02, 905.3, 0.0, 0.0, 0.31522, 0.0, 0.0);
    setMode(m, 1, 635.82, 263.12, 0.0, 0.0, 0.56711, 0.0, 0.0);
    setMode(m, 2, 948.1, 345.0, 0.0, 0.0, 0.37808, 0.0, 0.0);
    setMode(m, 3, 1021.4, 257.8, 0.0, 0.0, 0.94817, 0.0, 0.0);
    setMode(m, 4, 1046.2, 219.91, 0.0, 0.0, 1.003, 0.0, 0.0);
    setMode(m, 5, 1057.5, 318.03, 0.0, 0.0, 0.82584, 0.0, 0.0);
    setMode(m, 6, 1085.6, 291.91, 0.0, 0.0, 0.55377, 0.0, 0.0);
    setMode(m, 7, 1123.9, 275.26, 0.0, 0.0, 0.84597, 0.0, 0.0);
    setMode(m, 8, 1134.0, 283.08, 0.0, 0.0, 0.89416, 0.0, 0.0);
    setMode(m, 9, 1144.0, 215.47, 0.0, 0.0, 0.70976, 0.0, 0.0);
    setMode(m, 10, 1180.4, 207.15, 0.0, 0.0, 1.8603, 0.0, 0.0);
    setMode(m, 11, 1211.7, 239.65, 0.0, 0.0, 1.8816, 0.0, 0.0);
    setMode(m, 12, 2080.3, 450.0, 0.0, 0.0, 0.32203, 0.0, 0.0);
    setMode(m, 13, 2149.1, 440.9, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 14, 2452.2, 129.35, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 15, 2609.4, 262.67, 0.0, 0.0, 0.78616, 0.0, 0.0);
    setMode(m, 16, 3124.0, 244.81, 0.0, 0.0, 0.69315, 0.0, 0.0);
    setMode(m, 17, 3987.7, 300.0, 0.0, 0.0, 1.8917, 0.0, 0.0);
    setMode(m, 18, 4538.3, 188.84, 0.0, 0.0, 2.1519, 0.0, 0.0);
    setMode(m, 19, 4606.4, 262.94, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 20, 6146.2, 260.76, 0.0, 0.0, 0.95502, 0.0, 0.0);
    setMode(m, 21, 7709.6, 322.28, 0.0, 0.0, 0.39118, 0.0, 0.0);
    setTurn(m, 0, 2.2);
    setTurn(m, 1, -2.2);
    setTurn(m, 2, 0.71261);
    setTurn(m, 3, -0.0088729);
    setTurn(m, 4, -0.22247);
    setTurn(m, 5, -0.16173);
    setTurn(m, 6, 0.65722);
    setTurn(m, 7, 1.0752);
    setTurn(m, 8, 0.67112);
    setTurn(m, 9, 0.028181);
    setTurn(m, 10, -0.22088);
    setTurn(m, 11, -0.91818);
    setTurn(m, 12, 1.8464);
    setTurn(m, 13, 2.2);
    setTurn(m, 14, 1.5443);
    setTurn(m, 15, 0.31038);
    setTurn(m, 16, -0.038076);
    setTurn(m, 17, 1.4173);
    setTurn(m, 18, -0.82575);
    setTurn(m, 19, 0.90076);
    setTurn(m, 20, 0.84769);
    setTurn(m, 21, 1.445);
    setBand(m, 0, 1, 330.0, 3.8727, 10.181, 1892.4);
    setBand(m, 1, 1, 416.12, 3.8727, 18.187, 535.81);
    setBand(m, 2, 1, 524.71, 3.8727, 10.502, 2104.4);
    setBand(m, 3, 1, 661.64, 3.8727, 10.502, 74.845);
    setBand(m, 4, 1, 834.3, 3.8727, 3.79, 3.5103);
    setBand(m, 5, 1, 1052.0, 3.8727, 18.242, 1141.3);
    setBand(m, 6, 1, 1326.6, 3.8727, 2.0737, 202.64);
    setBand(m, 7, 1, 1672.7, 3.8727, 14.275, 47.549);
    setBand(m, 8, 1, 2109.3, 3.8727, 34.4, 266.6);
    setBand(m, 9, 1, 2659.7, 3.8727, 0.36415, 641.4);
    setBand(m, 10, 2, 3353.8, 3.8727, 75.341, 391.94);
    setBand(m, 11, 2, 4229.0, 3.8727, 41.633, 304.35);
    setBand(m, 12, 2, 5332.6, 3.8727, 77.724, 277.81);
    setBand(m, 13, 2, 6724.2, 3.8727, 34.393, 232.01);
    setBand(m, 14, 2, 8479.0, 3.8727, 46.509, 274.18);
    setBand(m, 15, 2, 10692.0, 3.8727, 53.95, 180.57);
    setBand(m, 16, 2, 13482.0, 3.8727, 0.45162, 161.21);
    setBand(m, 17, 2, 17000.0, 3.8727, 0.45227, 112.66);
}

void fittedStroke32(Kit& k) {
    Recipe& r = k.recipe[32];
    setRecipe(r, 15, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -6.287, -27.0, 0.11025, 0.0, 40.0, 26.572, 66.595);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 4.648, 107.39);
        setBloom(l, 2, 0.0, 82.957);
        setStrike(l, -32.619, 0.98267, 2.6913, 0.88672, 12.568);
        setHard(l, -4.3647, -48.019, 107.93, 5.1492);
        l.mode = {-74.752, -24.349, -16.13,  -16.508, -10.168, -26.259, -27.621, -29.76,
                  -37.994, -12.661, -17.501, -35.891, -49.801, -75.806, -41.39,  -36.915,
                  -59.196, -57.897, -67.828, -21.45,  -37.187, -26.59};
        l.fast = {-32.069, -43.874, -16.048, -25.496, 6.7389,  19.658,  5.198,   -43.809,
                  -25.503, -47.168, -50.025, -39.71,  -54.735, -56.257, -12.922, -8.5881,
                  -38.165, -3.2585, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -7.6525, -28.425,
                  -24.73,  -11.368, -29.802, -35.328, -15.872, -4.9286, -48.535, -34.423,
                  -58.287, -36.66,  -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {0.60106, -6.6248, -37.956, -32.811, 19.728, -31.741, -13.172, -20.227,
                  12.787,  -14.363, -25.236, 7.9081,  1.2828, -3.9728, -15.597, -45.89,
                  -37.174, -42.828, -120.0,  -120.0,  -120.0, -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -6.5204, -15.0, 0.11025, 0.0, 40.0, 31.006, 95.669);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 7.8589, 28.491);
        setStrike(l, -39.463, 0.74494, 4.5066, 14.612, 6.8312);
        setHard(l, -3.9126, -65.321, 23.463, 1.7692);
        l.mode = {-52.971, -43.436, -31.154, -22.656, -21.715, -24.865, -24.67,  -26.646,
                  -24.689, -22.264, -20.996, -27.952, -44.814, -37.133, -23.038, -33.817,
                  -26.602, -40.464, -31.452, -28.191, -30.741, -24.968};
        l.fast = {-28.355, -2.6351, -45.956, -38.628, -22.248, 18.433,  6.8196,  -56.468,
                  -8.539,  -54.402, -10.795, -119.12, -6.0473, -10.095, -37.539, -16.425,
                  -21.648, -62.183, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -6.0333, -41.435,
                  -25.204, -34.931, -11.801, -54.139, -7.3595, -18.209, -11.04,  -7.0571,
                  -34.572, -7.5436, -120.0,  -120.0,  -120.0,  -120.0};
        l.ring = {-22.552, -17.45,  -50.052, -10.758, -5.5703, -13.259, -23.932, -23.784,
                  -8.0029, -4.908,  -37.489, -23.685, -19.391, -2.6716, -1.0154, 10.045,
                  7.8989,  -49.937, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece16(Kit& k) {
    Model& m = k.model[16];
    setPiece(m, 36, 14, 480.0, 42.264, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 7982.8, 806.76);
    setPart(m, 0, -9.3853, 3.399, 0.37726, 28.333);
    setPart(m, 1, 15.996, 0.73926, -0.70265, 50.0);
    setPart(m, 2, -1.5006, -2.9107, 0.11776, 143.33);
    setPlate(m, 4.3309, 0.010546, 206.29, 1435.2, 171.72, 562.72, 0.84476, 3.6537);
    setPlateStage(m, 0.12916, -3.8795, 0.29231, 0.44996, 7.0937);
    setPlateHeat(m, 1558.6, 1473.8, -5.8921);
    setTip(m, 10022.0, 2.4812, 5.1103);
    setMode(m, 0, 694.37, 996.7, 0.0, 0.0, 1.6192, 0.0, 0.0);
    setMode(m, 1, 898.2, 1132.3, 0.0, 0.0, 1.1966, 0.0, 0.0);
    setMode(m, 2, 1061.2, 1754.1, 0.0, 0.0, 2.1244, 0.0, 0.0);
    setMode(m, 3, 1243.5, 643.35, 0.0, 0.0, 0.91601, 0.0, 0.0);
    setMode(m, 4, 1357.3, 1925.3, 0.0, 0.0, 1.0427, 0.0, 0.0);
    setMode(m, 5, 1444.7, 72.809, 0.0, 0.0, 1.6119, 0.0, 0.0);
    setMode(m, 6, 1552.6, 349.74, 0.0, 0.0, 0.94183, 0.0, 0.0);
    setMode(m, 7, 1590.3, 541.75, 0.0, 0.0, 1.4933, 0.0, 0.0);
    setMode(m, 8, 1774.2, 812.79, 0.0, 0.0, 0.37101, 0.0, 0.0);
    setMode(m, 9, 1797.8, 538.66, 0.0, 0.0, 1.7121, 0.0, 0.0);
    setMode(m, 10, 1888.3, 3315.2, 0.0, 0.0, 2.1478, 0.0, 0.0);
    setMode(m, 11, 2030.9, 135.53, 0.0, 0.0, 1.4728, 0.0, 0.0);
    setMode(m, 12, 2196.9, 341.48, 0.0, 0.0, 2.2126, 0.0, 0.0);
    setMode(m, 13, 2255.4, 1417.5, 0.0, 0.0, 0.67649, 0.0, 0.0);
    setMode(m, 14, 2648.4, 149.76, 0.0, 0.0, 1.6706, 0.0, 0.0);
    setMode(m, 15, 2675.2, 334.78, 0.0, 0.0, 1.6468, 0.0, 0.0);
    setMode(m, 16, 2714.8, 854.38, 0.0, 0.0, 1.6496, 0.0, 0.0);
    setMode(m, 17, 2935.6, 300.0, 0.0, 0.0, 0.98997, 0.0, 0.0);
    setMode(m, 18, 2988.5, 249.65, 0.0, 0.0, 1.5696, 0.0, 0.0);
    setMode(m, 19, 3360.3, 158.77, 0.0, 0.0, 0.36055, 0.0, 0.0);
    setMode(m, 20, 3404.4, 217.68, 0.0, 0.0, 0.90362, 0.0, 0.0);
    setMode(m, 21, 3465.6, 269.37, 0.0, 0.0, 0.98626, 0.0, 0.0);
    setMode(m, 22, 3833.8, 430.03, 0.0, 0.0, 2.4179, 0.0, 0.0);
    setMode(m, 23, 4087.9, 945.68, 0.0, 0.0, 0.37038, 0.0, 0.0);
    setMode(m, 24, 4125.1, 327.85, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 25, 4309.1, 208.55, 0.0, 0.0, 1.4589, 0.0, 0.0);
    setMode(m, 26, 4458.0, 450.0, 0.0, 0.0, 0.55967, 0.0, 0.0);
    setMode(m, 27, 4658.3, 300.97, 0.0, 0.0, 0.64179, 0.0, 0.0);
    setMode(m, 28, 4916.2, 268.88, 0.0, 0.0, 0.82041, 0.0, 0.0);
    setMode(m, 29, 5381.0, 280.71, 0.0, 0.0, 0.58357, 0.0, 0.0);
    setMode(m, 30, 5445.8, 708.26, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 31, 5666.2, 443.49, 0.0, 0.0, 0.57813, 0.0, 0.0);
    setMode(m, 32, 6049.8, 304.48, 0.0, 0.0, 0.60829, 0.0, 0.0);
    setMode(m, 33, 7841.4, 294.87, 0.0, 0.0, 1.61, 0.0, 0.0);
    setMode(m, 34, 8950.8, 189.89, 0.0, 0.0, 0.8204, 0.0, 0.0);
    setMode(m, 35, 9342.7, 366.17, 0.0, 0.0, 3.0, 0.0, 0.0);
    setTurn(m, 0, 1.0017);
    setTurn(m, 1, 1.2936);
    setTurn(m, 2, 1.1207);
    setTurn(m, 3, 1.4062);
    setTurn(m, 4, 1.6532);
    setTurn(m, 5, 1.5307);
    setTurn(m, 6, 1.6981);
    setTurn(m, 7, 2.2);
    setTurn(m, 8, -1.8812);
    setTurn(m, 9, 1.782);
    setTurn(m, 10, 1.6448);
    setTurn(m, 11, 1.8213);
    setTurn(m, 12, 1.8728);
    setTurn(m, 13, 2.2);
    setTurn(m, 14, 2.2);
    setTurn(m, 15, 2.2);
    setTurn(m, 16, 2.2);
    setTurn(m, 17, -2.2);
    setTurn(m, 18, 2.2);
    setTurn(m, 19, 0.77615);
    setTurn(m, 20, 1.4315);
    setTurn(m, 21, -1.9492);
    setTurn(m, 22, 2.2);
    setTurn(m, 23, -1.5319);
    setTurn(m, 24, 1.7646);
    setTurn(m, 25, -0.40408);
    setTurn(m, 26, 2.2);
    setTurn(m, 27, -1.2677);
    setTurn(m, 28, -2.2);
    setTurn(m, 29, 0.95345);
    setTurn(m, 30, -1.5742);
    setTurn(m, 31, -1.3881);
    setTurn(m, 32, -0.56426);
    setTurn(m, 33, 0.018507);
    setTurn(m, 34, 0.065219);
    setTurn(m, 35, 2.2);
    setBand(m, 0, 1, 600.0, 3.5539, 5.0003, 2199.1);
    setBand(m, 1, 1, 772.4, 3.5539, 15.199, 1885.6);
    setBand(m, 2, 1, 994.33, 3.5539, 21.273, 293.59);
    setBand(m, 3, 1, 1280.0, 3.5539, 17.158, 7824.5);
    setBand(m, 4, 1, 1647.8, 3.5539, 9.8938, 1480.3);
    setBand(m, 5, 1, 2121.3, 3.5539, 39.351, 573.47);
    setBand(m, 6, 1, 2730.8, 3.5539, 8.4812, 10.819);
    setBand(m, 7, 2, 3515.4, 3.5539, 0.55083, 417.69);
    setBand(m, 8, 2, 4525.5, 3.5539, 0.79195, 414.8);
    setBand(m, 9, 2, 5825.9, 3.5539, 73.755, 379.68);
    setBand(m, 10, 2, 7499.8, 3.5539, 0.74152, 318.62);
    setBand(m, 11, 2, 9654.7, 3.5539, 10.373, 241.23);
    setBand(m, 12, 2, 12429.0, 3.5539, 21.672, 43.518);
    setBand(m, 13, 2, 16000.0, 3.5539, 6.8277, 14.502);
}

void fittedStroke33(Kit& k) {
    Recipe& r = k.recipe[33];
    setRecipe(r, 16, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -9.8696, -15.0, 0.09098, 0.0, 40.0, 22.946, 4.8653);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 16.779);
        setStrike(l, -55.046, 0.20188, 18.313, 14.497, 3.0362);
        setHard(l, -26.445, -46.367, 82.298, 3.3706);
        l.mode = {-39.907, -31.38,  -37.795, -42.478, -33.068, -28.405, -21.327, -18.934, -30.038,
                  -11.604, -43.866, -35.488, -40.001, -34.831, -37.512, -34.49,  -32.304, -29.737,
                  -34.293, -31.625, -36.475, -40.848, -35.341, -28.477, -15.645, -34.534, -34.623,
                  -43.531, -26.173, -23.106, -27.156, -15.214, -23.333, -23.268, -21.005, -34.337};
        l.fast = {-25.227, -30.772, -61.601, -50.738, 18.162, -60.201, 4.3098, -41.607,
                  2.4496,  -20.86,  -47.255, -22.989, 1.0443, -36.877, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0, -120.0};
        l.slow = {-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0};
        l.ring = {-22.442, -32.579, -17.308, -20.886, -21.473, 8.9895,  -39.646, -40.165,
                  -56.891, 11.053,  4.0636,  -51.081, -17.576, -43.053, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        l.fast = {8.5278,  1.0742,  -89.493, -105.35, -13.363, -105.25,  -90.154, -91.143,
                  -98.027, -105.26, -1.7312, -21.742, 3.6167,  -0.74035, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-110.51, -107.24, -87.215, -106.02, -32.139, -109.77,  -94.421, -91.155,
                  -6.6696, -5.1767, -19.906, 2.0582,  2.9564,  -0.55106, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 60.0, -15.688, -6.0, 0.46042, 0.0, 40.0, 40.353, 2.8646);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-43.212, -78.093, -70.408, -63.208, -41.584, -22.261, -68.399,
                  11.58,   -15.301, -24.924, -2.6952, -25.731, -30.069, -17.297};
        l.fast = {-19.877, 9.1743,  -96.769, -109.85, -114.09, -4.9392, -104.12, -5.0797,
                  4.4296,  -8.2562, 5.8386,  -65.756, -4.763,  -9.3703, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {23.126,  -7.2266, -104.0,  -37.972, -19.266, -94.788, 10.984, 13.945,
                  -13.054, 3.5026,  -2.6793, 3.1711,  -10.067, -46.326, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 104.0, -13.293, -6.0, 0.79067, 0.0, 40.0, 0.27986, 66.142);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-79.08, -77.52,  -86.123, -59.354, -23.333, -6.0263, -30.957,
                  10.756, -22.417, -36.96,  -4.4803, -15.783, -31.009, 5.5303};
        l.fast = {-117.97, -1.6345, -74.677, -100.22, -95.725, -95.291, -62.146, 14.748,
                  -2.2435, -4.638,  -5.5059, 3.5523,  -66.351, -6.1813, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {19.947,  -3.5202, -95.021, -111.66, -112.48, -94.32,  -81.75, -97.745,
                  -10.391, -114.47, -37.463, -17.679, -80.398, -97.086, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
        to.ring[j] = lerp(a.ring[j], b.ring[j], t);
    }
    to.strike = lerp(a.strike, b.strike, t);
    to.place = lerp(a.place, b.place, t);
    for (int g = 0; g < kParts; ++g) to.bloomRing[g] = lerp(a.bloomRing[g], b.bloomRing[g], t);
    to.heat = lerp(a.heat, b.heat, t);
    to.simmer = lerp(a.simmer, b.simmer, t);
    to.simmerMs = lerp(a.simmerMs, b.simmerMs, t);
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

// --- the plate -----------------------------------------------------------------------------

// The plate a piece may have (the hi-hat to the accent bell), or -1.
int plateOf(int o) { return o >= kHat && o <= kBell ? o - kHat : -1; }

// A plate's lines against its mean line: each one's own length, and its
// nested allpass's. No two are in a simple ratio, so no line's comb shows.
double wayLength(int i) {
    const Array<double, kWays> r = {0.1931, 0.3307, 0.5113, 0.7193, 0.9719, 1.2743, 1.7089, 2.2905};
    return r[i];
}

double wayInner(int i) {
    const Array<double, kWays> r = {0.1373, 0.9293, 0.2141, 0.7841, 0.3049, 0.6313, 0.3989, 0.5147};
    return r[i];
}

// The plates' rings, live-line clouds, and per-object mode buffers for a rate
// (`all`: allocate every piece at its widest, as the fitter needs).
void sizePlates(Engine& e, const Kit& k, double fs, bool all) {
    const int tick = 16 * clamp(roundToInt(fs / 48000.0), 1, 4);
    for (int o = 0; o < kObjects; ++o) {
        Obj& ob = e.obj[o];
        const Model& m = k.model[o];
        const int nm = all ? kModes : m.modes;
        ob.exStride = tick;
        if (nm > 0) {
            ob.exRe.resize(nm * tick);
            ob.exIm.resize(nm * tick);
        }
        bool needLive = all || m.modeLiveDb > -119.0;
        if (!needLive) {
            for (int j = 0; j < m.modes; ++j)
                if (m.beat[j] > 0.0) {
                    needLive = true;
                    break;
                }
        }
        if (needLive && nm > 0) {
            ob.beatAng.resize(nm);
            ob.beatStep.resize(nm);
            ob.liveR.resize(nm);
            ob.liveI.resize(nm);
            ob.mEnvL.resize(nm);
            ob.mEnvRc.resize(nm);
            ob.mEnvRs.resize(nm);
            ob.mSlpL.resize(nm);
            ob.mSlpRc.resize(nm);
            ob.mSlpRs.resize(nm);
        }
    }
    for (int p = 0; p < kPlates; ++p) {
        Plate& pl = e.plate[p];
        const double ms = all ? kPlateMost : min(k.model[kHat + p].plateMs, kPlateMost);
        pl.stride = 0;
        pl.mask = 0;
        if (ms > 0.0) {
            int stride = 256;
            while (stride < 2.1 * wayLength(kWays - 1) * ms * 0.001 * fs + 16.0) stride *= 2;
            pl.ring.resize((2 * kWays + 1) * stride);
            pl.stride = stride;
            pl.mask = stride - 1;
        }
        Cloud& cl = e.cloud[p];
        if (all || k.model[kHat + p].cloudShare > 0.0) {
            cl.lineBand.resize(kCloudLines);
            cl.lineHz.resize(kCloudLines);
            cl.lineE.resize(kCloudLines);
            cl.lineGain.resize(kCloudLines);
            cl.lineGL.resize(kCloudLines);
            cl.lineGRc.resize(kCloudLines);
            cl.lineGRs.resize(kCloudLines);
            cl.lineX1.resize(kCloudLines);
            cl.lineX2.resize(kCloudLines);
            cl.lineCohPh.resize(kCloudLines);
        }
    }
}

void clearCloud(Cloud& cl) {
    cl.live = false;
    cl.halfPhase = 0;
    cl.prevL = 0.0;
    cl.prevR = 0.0;
    cl.curL = 0.0;
    cl.curR = 0.0;
    cl.top = 0.0;
    cl.bandPrevP.fill(0.0);
    cl.bandKick.fill(0.0);
    cl.bandScale.fill(0.0);
    cl.bandPanL.fill(1.0);
    cl.bandPanR.fill(1.0);
    if (cl.lineX1.size() >= kCloudLines) {
        cl.lineX1.fill(0.0);
        cl.lineX2.fill(0.0);
    }
}

// Build or retune a cymbal's procedural live-line cloud deterministically.
void shapeCloud(Engine& e, const Kit& k, int o, double ratio, bool rebuild) {
    const int p = plateOf(o);
    if (p < 0) return;
    Cloud& cl = e.cloud[p];
    const Model& m = k.model[o];
    const Obj& ob = e.obj[o];
    cl.on = m.cloudShare > 0.0 && cl.lineHz.size() >= kCloudLines;
    if (!cl.on) {
        cl.count = 0;
        cl.live = false;
        cl.noiseKeep = 1.0;
        cl.bandIn.fill(0);
        return;
    }
    cl.halfRate = e.fs >= 88000.0;
    cl.fsCloud = cl.halfRate ? 0.5 * e.fs : e.fs;
    cl.noiseKeep = sqrt(max(1.0 - clamp(m.cloudShare, 0.0, 1.0), 0.0));
    for (int b = 0; b < m.bands; ++b)
        cl.bandRms[b] = ob.bandOn[b] != 0 ? sqrt(max(ob.b0[b], 0.0) / 3.0) * e.noise : 0.0;
    if (!rebuild && cl.count > 0) {
        for (int i = 0; i < cl.count; ++i) {
            const double hz = min(cl.lineHz[i] * ratio, 0.36 * cl.fsCloud);
            cl.lineE[i] = 2.0 * sin(pi * hz / cl.fsCloud);
        }
        return;
    }
    cl.bandIn.fill(0);
    cl.count = 0;
    int gen = hashOf(kSeed, o, 4099);
    const double log1k = log(1000.0);
    const double logSpan = log(10000.0) - log1k;
    for (int b = 0; b < m.bands; ++b) {
        const double fc = m.bandHz[b];
        if (fc < m.cloudMinHz || fc > m.cloudMaxHz || ob.bandOn[b] == 0) continue;
        const double lo = fc * 0.89089871814;  // 2^(-1/6)
        const double hi = min(fc * 1.12246204831, 0.34 * cl.fsCloud / max(ratio, 0.5));
        if (hi <= lo) continue;
        const double tLog = clamp((log(fc) - log1k) / logSpan, 0.0, 1.0);
        const double dens = m.cloudDensLow + tLog * (m.cloudDensHigh - m.cloudDensLow);
        int cnt = max(2, roundToInt(dens * (hi - lo) / 1000.0));
        if (cl.count + cnt > kCloudLines) cnt = max(0, kCloudLines - cl.count);
        if (cnt == 0) continue;
        cl.bandIn[b] = 1;
        const int start = cl.count;
        double g2sum = 0.0;
        double ildMean = 0.0;
        for (int j = 0; j < cnt; ++j) {
            const double g = dbToGain(nextGauss(gen) * m.cloudGainDb);
            cl.lineGain[start + j] = g;
            g2sum += g * g;
            const double ild = clamp(nextGauss(gen) * m.cloudPanDb, -14.0, 14.0);
            cl.lineGL[start + j] = ild;  // temp store
            ildMean += ild;
        }
        ildMean /= cnt;
        const double invG = 1.0 / sqrt(max(g2sum, 1e-30));
        for (int j = 0; j < cnt; ++j) {
            const int idx = start + j;
            gen = gen * 1664525 + 1013904223;
            const double u = ((gen >> 8) & 0xFFFFFF) * (1.0 / 16777216.0);
            const double hz = lo + (j + 0.15 + 0.70 * u) * (hi - lo) / cnt;
            cl.lineBand[idx] = b;
            cl.lineHz[idx] = hz;
            cl.lineE[idx] = 2.0 * sin(pi * min(hz * ratio, 0.36 * cl.fsCloud) / cl.fsCloud);
            cl.lineGain[idx] *= invG;
            // Zero-mean per-band stereo scatter (no systematic L/R bias!)
            const double d = cl.lineGL[idx] - ildMean;
            const double gR = dbToGain(0.5 * d);
            const double gL = 1.0 / gR;
            const double nrm = sqrt(2.0 / (gL * gL + gR * gR));
            gen = gen * 1664525 + 1013904223;
            const double ph = ((gen >> 8) & 0xFFFFFF) * (twoPi / 16777216.0);
            cl.lineGL[idx] = gL * nrm;
            cl.lineGRc[idx] = gR * nrm * cos(ph);
            cl.lineGRs[idx] = gR * nrm * sin(ph);
            gen = gen * 1664525 + 1013904223;
            cl.lineCohPh[idx] = ((gen >> 8) & 0xFFFFFF) * (twoPi / 16777216.0);
        }
        cl.count += cnt;
    }
}

// A plate silent: its rings (as far as its lines reach) and every state.
void clearPlate(Plate& pl) {
    int most = 2;
    for (Way& w : pl.way) {
        most = max(most, max(w.length, w.inner) + 2);
        w.partIn = 0.0;
        w.partOut = 0.0;
        w.stiffIn = 0.0;
        w.stiffOut = 0.0;
        w.tiltLow = 0.0;
        w.air1 = 0.0;
        w.air2 = 0.0;
        w.low = 0.0;
        w.out = 0.0;
    }
    most = max(most, pl.wait + 2);
    if (pl.stride > 0) {
        const int reach = min(most, pl.stride);
        for (int j = 0; j < 2 * kWays + 1; ++j)
            for (int i = 0; i < reach; ++i) pl.ring[j * pl.stride + ((pl.at - i) & pl.mask)] = 0.0;
    }
    pl.drive.fill(0.0);
    pl.simmer.fill(0.0);
    pl.env.fill(0.0);
    pl.envTo.fill(0.0);
    pl.slope.fill(0.0);
    pl.s1.fill(0.0);
    pl.s2.fill(0.0);
    pl.driven.fill(0);
    pl.driving = false;
    pl.hs.fill(0.0);
    pl.hpRun = false;
    pl.splitL = 0.0;
    pl.splitR = 0.0;
    pl.top = 0.0;
    pl.quiet = 0;
    pl.live = false;
    pl.heat = 0.0;
    pl.heated = false;
    pl.swing.fill(0.0);
    pl.power = 0.0;
    pl.perPower = 0.0;
    pl.sum = 0.0;
}

// A plate's lines for its piece's tuning: every length in frames, the
// fraction of a frame each needs as an allpass, and the dispersion.
void shapePlate(Engine& e, const Kit& k, int o, double ratio) {
    const int p = plateOf(o);
    if (p < 0) return;
    Plate& pl = e.plate[p];
    const Model& m = k.model[o];
    pl.on = m.plateMs > 0.0 && pl.stride > 0;
    if (!pl.on) return;
    const double mean = min(m.plateMs, kPlateMost) * 0.001 * e.fs / ratio;  // frames
    int longest = 2;
    int i = 0;
    for (Way& w : pl.way) {
        // The nested allpass takes whole frames; the line makes up the rest.
        const double inner = wayInner(i) * mean;
        w.inner = clamp(roundToInt(inner), 1, pl.mask - 2);
        const double whole = max(wayLength(i) * mean + inner - w.inner, 2.0);
        w.length = clamp(floorToInt(whole - 0.5), 1, pl.mask - 2);
        const double d = clamp(whole - w.length, 0.5, 1.5);
        w.part = (1.0 - d) / (1.0 + d);
        // The lowest partials take `late` frames longer along the line than
        // the highest: a first-order allpass, the same in Hz at every rate.
        const double late = max(m.plateStiff * wayLength(i) * mean, 0.25);
        w.stiff = (1.0 - late) / (1.0 + late);
        w.seconds = (wayLength(i) + wayInner(i)) * mean / e.fs;
        w.uneven = i % 2 == 0 ? 1.0 : -1.0;
        longest = max(longest, w.length + w.inner);
        ++i;
    }
    pl.rest = idiv(2 * longest, e.tick) + 4;
    pl.shelfStep = 1.0 - exp(-twoPi * min(700.0 * ratio, 0.4 * e.fs) / e.fs);
    pl.splitStep = 1.0 - exp(-twoPi * min(3000.0 * ratio, 0.4 * e.fs) / e.fs);
    pl.keepDrive = exp(-e.dt * 1000.0 / max(m.plateDriveMs, 0.1));
    pl.wait = clamp(roundToInt(abs(m.offsetMs) * 0.001 * e.fs), 0, pl.mask - 2);
    pl.leftLate = m.offsetMs < 0.0;
    pl.wanderDepth = max(m.plateWander, 0.0);
    pl.wanders = pl.wanderDepth > 0.0;
    pl.wanderPeriod = max(1, roundToInt(1.0 / (max(m.plateWanderHz, 0.1) * e.dt)));
    pl.wanderChase = pl.wanders ? 1.0 - exp(-2.0 / pl.wanderPeriod) : 0.0;
    pl.heatStep = 1.0 - exp(-twoPi * clamp(m.plateHeatHz * ratio, 20.0, 0.25 * e.fs) / e.fs);
    pl.dirty = true;
}

// What each of a plate's lines keeps a pass, for its piece's Decay, the
// stroke's own variation and the hand on it: the ring of the low partials
// sets a gain, the ring above 700 Hz a shelf, the ring at 8 kHz a low-pass
// of one pole and the ring at 12 kHz one of two, as a cymbal's top dies far
// faster than its middle. Each only loses, at every frequency, and each is
// worked out for the rate, so the ring is the same at every rate.
void losePlate(Engine& e, const Model& m, const Obj& ob, Plate& pl) {
    const double scale = 1000.0 / max(ob.decay * ob.decayOff, 0.05);
    const double hand = ob.choke * m.choke[1] / 8.686 + ob.extraPlate;
    const double low = scale / max(m.plateLowMs, 1.0);
    const double mid = max(scale / max(m.plateMidMs, 1.0), low);
    const double high = max(scale / max(m.plateHighMs, 1.0), mid);
    const double air = max(scale / max(m.plateAirMs, 1.0), high);
    const double s8 = sin(pi * min(8000.0 * ob.tune, 0.4 * e.fs) / e.fs);
    const double w12 = pi * min(12000.0 * ob.tune, 0.42 * e.fs) / e.fs;
    const double s12 = sin(w12);
    const double uneven = clamp(m.plateUneven, 0.0, 0.9);
    for (Way& w : pl.way) {
        const double u = (1.0 + uneven * w.uneven) * w.seconds;
        w.keep = exp(-w.seconds * hand - u * low);
        w.shelf = exp(-u * (mid - low));
        // One pole whose gain at 8 kHz is the loss there: 1 / (1 + 4 (1 - a) s^2 / a^2).
        const double q = exp(2.0 * u * (high - mid)) - 1.0;
        w.tilt = q > 1e-9 ? 2.0 * s8 * s8 * (sqrt(1.0 + q / (s8 * s8)) - 1.0) / q : 1.0;
        // Two poles (Butterworth) for what the air's loss at 12 kHz still lacks.
        const double had = 0.5 * log(1.0 + 4.0 * (1.0 - w.tilt) * s12 * s12 / (w.tilt * w.tilt));
        const double lack = exp(2.0 * max(u * (air - mid) - had, 0.0)) - 1.0;
        const double k = lack > 1e-9 ? min(tan(w12) / sqrt(sqrt(lack)), 20.0) : 20.0;
        const double norm = 1.0 / (1.0 + 1.41421356237 * k + k * k);
        w.air = k * k * norm;
        w.airA1 = 2.0 * (k * k - 1.0) * norm;
        w.airA2 = (1.0 - 1.41421356237 * k + k * k) * norm;
    }
    // The heat is the partials' energy past a point, and goes as it goes.
    pl.heatKeep = exp(-e.dt * (scale / max(m.plateHeatMs, 1.0) + 2.0 * hand));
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
        shapePlate(e, k, o, ratio);
        shapeCloud(e, k, o, ratio, all);
        // Live struck modes: tick-rate beating doublets + subtle OU breath.
        bool liveModes = m.modeLiveDb > -119.0;
        if (!liveModes) {
            for (int j = 0; j < m.modes; ++j)
                if (m.beat[j] > 0.0) {
                    liveModes = true;
                    break;
                }
        }
        ob.modeLiveOn = liveModes && ob.beatAng.size() >= m.modes && m.modes > 0;
        if (ob.modeLiveOn) {
            ob.modeLiveRho = exp(-pi * 2.5 * e.dt);
            ob.modeLiveSig = sqrt(0.5 * (1.0 - ob.modeLiveRho * ob.modeLiveRho));
            ob.modeLiveAmt = m.modeLiveDb > -119.0 ? dbToGain(m.modeLiveDb) : 0.0;
            if (all) {
                for (int j = 0; j < m.modes; ++j) {
                    const double s1 = scatter(kSeed, o, 700 + j);
                    const double s2 = scatter(kSeed, o, 1700 + j);
                    const double df =
                        (s1 < 0.0 ? -1.0 : 1.0) * pow(10.0, -0.3 + 0.8 * (0.5 * s2 + 0.5));
                    ob.beatStep[j] = twoPi * df * e.dt;
                }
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
    const int plate = plateOf(o);
    if (plate >= 0 && e.plate[plate].on) {
        // The plate's losses follow Decay, and its two channels the stage.
        Plate& pl = e.plate[plate];
        if (decayOf(c, o) != ob.decay) pl.dirty = true;
        const double angle = 0.5 * asin(clamp(m.plateCommon, -1.0, 1.0));
        pl.same = cos(angle);
        pl.cross = sin(angle);
        pl.lowL = dbToGain(0.5 * m.plateIldLow);
        pl.lowR = 1.0 / pl.lowL;
        pl.highL = dbToGain(0.5 * m.plateIldHigh);
        pl.highR = 1.0 / pl.highL;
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
    e.tick = 16 * clamp(roundToInt(fs / 48000.0), 1, 4);
    e.phase = 0;
    e.dt = e.tick / fs;
    // Uniform noise of one level a sample: a band's share of it falls as
    // the rate rises, so the noise rises with the rate's square root.
    e.noise = sqrt(fs / 48000.0);
    e.levelKeep = exp(-e.dt / 0.12);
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
        ob.modeRng = hashOf(kSeed, o, 6011);
        if (ob.beatAng.size() > 0) {
            for (int j = 0; j < ob.beatAng.size(); ++j) {
                ob.beatAng[j] = (0.5 * scatter(kSeed, o, 2700 + j) + 0.5) * twoPi;
                ob.liveR[j] = 0.0;
                ob.liveI[j] = 0.0;
                ob.mEnvL[j] = 0.0;
                ob.mEnvRc[j] = 0.0;
                ob.mEnvRs[j] = 0.0;
                ob.mSlpL[j] = 0.0;
                ob.mSlpRc[j] = 0.0;
                ob.mSlpRs[j] = 0.0;
            }
        }
        ob.symr.fill(0.0);
        ob.bend = 0.0;
        ob.pitchOff = 0.0;
        ob.decayOff = 1.0;
        ob.damp = 0.0;
        ob.extra = 0.0;
        ob.extraPlate = 0.0;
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
        const int plate = plateOf(o);
        if (plate >= 0) {
            Plate& pl = e.plate[plate];
            pl.ring.fill(0.0);
            pl.at = 0;
            clearPlate(pl);
            pl.pulse.fill(0.0);
            pl.pulsed = false;
            pl.wanderCount = 0;
            pl.wanderTurn = 0;
            pl.turn.fill(0.0);
            pl.turnTo.fill(0.0);
            pl.turnCos.fill(1.0);
            pl.turnSin.fill(0.0);
            for (int b = 0; b < kBands; ++b) pl.noise[b] = hashOf(kSeed, o, 211 + b);
            Cloud& cl = e.cloud[plate];
            clearCloud(cl);
            cl.rng = hashOf(kSeed, o, 5011);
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
        const double vary = m.modeVaryDb > 0.0 && human > 0.0
                                ? human * m.modeVaryDb * deviate(kSeed + o, n, 900 + j)
                                : 0.0;
        const double bNorm = m.beat[j] > 0.0 ? 1.0 / sqrt(1.0 + m.beat[j] * m.beat[j]) : 1.0;
        const double g = amp * bNorm * dbToGain(l.mode[j] + bell + vary);
        if (ob.modeLiveOn) {
            const double ph = m.phase[j] + (0.5 * scatter(kSeed + o, n, 3100 + j) + 0.5) * twoPi;
            h.mr[j] = g * cos(ph);
            h.mi[j] = g * sin(ph);
        } else {
            h.mr[j] = g * ob.er[j];
            h.mi[j] = g * ob.ei[j];
        }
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
    const bool snare = o == kSnare1 || o == kSnare2;
    const double wireGain = o == kSnare1 ? c.snareWires : c.snare2Wires;
    const double wash = recipe == rRide1 || recipe == rRide2 ? c.rideWash : 1.0;
    for (int b = 0; b < kBands; ++b) {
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
        double buzz = wash;
        double tighter = 0.0;
        if (snare && wires == 1) {
            // The wires are the slow part of a wires-on stroke: their
            // level, and tighter ones brighter.
            buzz = wireGain;
            tighter = 8.0 * (c.wireTension - 0.5) * tilt;
        }
        const double fdb = l.fast[b] + tiltHit * tilt + own;
        const double sdb = l.slow[b] + tiltBody * tilt + own + longer + tighter;
        const double f = l.fast[b] > -119.0 ? amp * dbToGain(fdb) : 0.0;
        const double s = l.slow[b] > -119.0 ? amp * buzz * dbToGain(sdb) : 0.0;
        const double fl = dbToGain(0.5 * (m.ildFast[g] + lean));
        const double sl = dbToGain(0.5 * (m.ildSlow[g] + lean));
        h.af[b * 2] = f * ob.panL * fl;
        h.af[b * 2 + 1] = f * ob.panR / fl;
        h.as[b * 2] = s * ob.panL * sl;
        h.as[b * 2 + 1] = s * ob.panR / sl;
    }
    // The plate: the contact itself into it, and each band's drive (a bow
    // stroke's follows Wash, as its wash is the plate's).
    const int plate = plateOf(o);
    const bool plated = plate >= 0 && e.plate[plate].on;
    h.strike = plated && l.strike > -119.0 ? amp * dbToGain(l.strike) : 0.0;
    h.place = l.place;
    if (plated) {
        for (int b = 0; b < kBands; ++b) {
            double a = 0.0;
            if (b < m.bands && l.ring[b] > -119.0) {
                const double own = human * k.humanBands[family] * deviate(kSeed + o, n, 16 + b);
                a = amp * wash * dbToGain(l.ring[b] + tiltBody * tiltAt(m.bandHz[b]) + own);
            }
            h.ar[b] = a;
        }
    }
    // How far it heats the plate (a stroke that is harder by a decibel
    // heats it by two: the heat is the partials' energy), and the stick's
    // tip, which a harder stick brightens as it does the hit.
    const double bloom = o >= kCrash1 && o <= kSplash ? c.crashBloom : 1.0;
    h.heat = plated && l.heat > -119.0 ? dbToGain(l.heat + 2.0 * lift) : 0.0;
    const bool simmers = plated && l.simmer > -119.0;
    for (int b = 0; b < kBands; ++b)
        h.am[b] = simmers && b < m.bands
                      ? h.ar[b] * dbToGain(l.simmer + m.plateSimmerTilt * tiltAt(m.bandHz[b]))
                      : 0.0;
    h.swellSimmer = simmers ? roundToInt(l.simmerMs * bloom * 0.001 / e.dt) : 0;
    h.givenSimmer = 0.0;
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
        h.swellRing[g] = plated ? roundToInt(l.bloomRing[g] * bloom * 0.001 / e.dt) : 0;
        longest = max(longest, h.swellRing[g]);
    }
    h.givenRing.fill(0.0);
    h.delivered.fill(0.0);
    longest = max(longest, h.swellSimmer - wait);
    h.life = max(longest + wait, idiv(max(h.pulseLength, h.pushLength), e.tick) + 1) + 1;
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
        const int woken = plateOf(h.object);
        if (woken >= 0 && e.plate[woken].on) {
            // The plate wakes, its losses follow this stroke's variation, and
            // its lines take the stroke by where it lands: a pattern across
            // them that differs from the bell to the edge.
            Plate& pl = e.plate[woken];
            pl.live = true;
            pl.quiet = 0;
            pl.dirty = true;
            double sum = 0.0;
            int i = 0;
            for (Way& w : pl.way) {
                w.weight = cos(0.3 + 2.9 * h.place * i);
                sum += w.weight * w.weight;
                ++i;
            }
            const double norm = 1.0 / sqrt(max(sum, 1e-9));
            for (Way& w : pl.way) w.weight *= norm;
            pl.heat = min(pl.heat + h.heat, kHeatMost);
            // Strokes on a cymbal add as different sounds do, in power: two
            // of them are 3 dB more noise, not 6. What this one brings to a
            // band that still sounds is the rest of the way to the root of
            // the two squares (to a band at rest, all of it), and so with
            // the simmer; or a ride played in eighths grows a sheen that no
            // ride has.
            for (int i = 0; i < m.bands * 2; ++i) {
                h.af[i] = sqrt(ob.fast[i] * ob.fast[i] + h.af[i] * h.af[i]) - ob.fast[i];
                h.as[i] = sqrt(ob.slow[i] * ob.slow[i] + h.as[i] * h.as[i]) - ob.slow[i];
            }
            for (int b = 0; b < m.bands; ++b)
                h.am[b] = sqrt(pl.simmer[b] * pl.simmer[b] + h.am[b] * h.am[b]) - pl.simmer[b];
        } else if (woken >= 0 && e.cloud[woken].on) {
            // Cloud cymbals also stack strokes in power (+3 dB instead of +6 dB).
            Cloud& cl = e.cloud[woken];
            for (int i = 0; i < m.bands * 2; ++i) {
                h.af[i] = sqrt(ob.fast[i] * ob.fast[i] + h.af[i] * h.af[i]) - ob.fast[i];
                h.as[i] = sqrt(ob.slow[i] * ob.slow[i] + h.as[i] * h.as[i]) - ob.slow[i];
            }
            if (m.cloudCoh > 0.0 && cl.count > 0) {
                const double cAmp = sqrt(m.cloudCoh * m.cloudShare) * 0.35;
                for (int i = 0; i < cl.count; ++i) {
                    const int b = cl.lineBand[i];
                    const double sL = h.as[b * 2];
                    const double sR = h.as[b * 2 + 1];
                    const double sM = sqrt(0.5 * (sL * sL + sR * sR));
                    const double a = sM * cl.bandRms[b] * cl.lineGain[i] * cAmp;
                    if (a > kQuiet) {
                        const double ph =
                            cl.lineCohPh[i] + 0.4 * scatter(kSeed + h.object, ob.strokes, i);
                        cl.lineX1[i] += a * cos(ph);
                        cl.lineX2[i] += a * sin(ph);
                        cl.live = true;
                    }
                }
            }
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
        if (h.strike != 0.0) {
            Plate& pl = e.plate[plateOf(h.object)];
            int i = 0;
            for (double& x : pl.pulse) {
                if (i >= n) break;
                x += h.strike * e.pulse[i];
                ++i;
            }
            pl.pulsed = true;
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
    // The plate's drive, each group's next share.
    const int plate = plateOf(h.object);
    if (plate >= 0 && e.plate[plate].on) {
        Plate& pl = e.plate[plate];
        Array<double, kParts> given;
        for (int g = 0; g < kParts; ++g) {
            const double total = swellAt(h.age + 1, h.swellRing[g]);
            given[g] = total - h.givenRing[g];
            h.givenRing[g] = total;
        }
        for (int b = 0; b < m.bands; ++b)
            if (h.ar[b] != 0.0) pl.drive[b] += h.ar[b] * given[clamp(m.part[b], 0, kParts - 1)];
        const double total = swellAt(h.age + 1, h.swellSimmer);
        const double more = total - h.givenSimmer;
        h.givenSimmer = total;
        if (more != 0.0)
            for (int b = 0; b < m.bands; ++b) pl.simmer[b] += h.am[b] * more;
    }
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
    const double clamped = (1.0 - ob.open) * (1.0 - ob.open);
    const double tight = o == kHat ? exp2(2.0 * (c.hatTight - 0.5) * clamped) : 1.0;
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
    // The modes under a closed pedal or a hand, and the hi-hat's plate under its pedal.
    ob.extra = ob.choke * m.choke[0] / 8.686;
    ob.extraPlate = 0.0;
    if (o == kHat) {
        const double at = clamp(ob.open, 0.0, 1.0) * (kSteps - 1);
        const int s = min(floorToInt(at), kSteps - 2);
        const double ring =
            exp(lerp(log(max(k.hatModeMs[s], 0.01)), log(max(k.hatModeMs[s + 1], 0.01)), at - s));
        ob.extra += 1000.0 * tight / ring;
        const double pRing =
            exp(lerp(log(max(k.hatPlateMs[s], 0.01)), log(max(k.hatPlateMs[s + 1], 0.01)), at - s));
        const double pOpen = max(k.hatPlateMs[kSteps - 1], 0.01);
        ob.extraPlate = max(1000.0 * tight / pRing - 1000.0 / pOpen, 0.0);
    }
}

// A plate's control tick: each band's drive for the next tick, its losses
// when they moved, the wander's next step, and its rest once every line has
// been under the rest level for longer than the lines are. True while it
// rings.
bool tickPlate(Engine& e, const Model& m, const Obj& ob, Plate& pl, int o) {
    bool driving = false;
    for (int b = 0; b < m.bands; ++b) {
        if (ob.bandOn[b] == 0) continue;
        pl.drive[b] *= pl.keepDrive;
        pl.simmer[b] *= pl.heatKeep;
        const double d = pl.drive[b] + pl.simmer[b];
        pl.env[b] = pl.envTo[b];
        pl.envTo[b] = d;
        pl.slope[b] = (d - pl.env[b]) / e.tick;
        if (d > kQuiet || pl.env[b] > kQuiet) {
            pl.driven[b] = 1;
            driving = true;
        } else if (pl.driven[b] != 0) {
            pl.driven[b] = 0;
            pl.drive[b] = 0.0;
            pl.simmer[b] = 0.0;
            pl.env[b] = 0.0;
            pl.envTo[b] = 0.0;
            pl.slope[b] = 0.0;
            pl.s1[b] = 0.0;
            pl.s2[b] = 0.0;
        }
    }
    pl.driving = driving;
    if (driving || pl.pulsed) {
        pl.live = true;
        pl.quiet = 0;
    }
    if (!pl.live) return false;
    if (pl.dirty) {
        losePlate(e, m, ob, pl);
        pl.dirty = false;
    }
    if (pl.wanders) {
        pl.wanderCount += 1;
        if (pl.wanderCount >= pl.wanderPeriod) {
            pl.wanderCount = 0;
            pl.wanderTurn += 1;
            for (int q = 0; q < 4; ++q)
                pl.turnTo[q] = pl.wanderDepth * scatter(kSeed + 307 * (o + 1), pl.wanderTurn, q);
        }
        for (int q = 0; q < 4; ++q) {
            // A turn by the angle, exactly: (1 - t^2, 2t) / (1 + t^2) for its half's tangent.
            pl.turn[q] += (pl.turnTo[q] - pl.turn[q]) * pl.wanderChase;
            const double t = 0.5 * pl.turn[q];
            const double norm = 1.0 / (1.0 + t * t);
            pl.turnCos[q] = (1.0 - t * t) * norm;
            pl.turnSin[q] = 2.0 * t * norm;
        }
    }
    // The heat's next step, and the lines' level it is measured against:
    // the last tick's, rising at once and falling slowly.
    const double power = pl.sum / (16.0 * e.tick);
    pl.sum = 0.0;
    if (pl.heat > 0.0) {
        pl.heat *= pl.heatKeep;
        if (pl.heat < 1e-4) pl.heat = 0.0;
    }
    if (pl.heat > 0.0) {
        pl.power = max(power, pl.power + (power - pl.power) * 0.25);
        pl.perPower = 1.0 / (pl.power + 1e-24);
        pl.heated = true;
    } else if (pl.heated) {
        pl.heated = false;
        pl.swing.fill(0.0);
        pl.power = 0.0;
        pl.perPower = 0.0;
    }
    if (pl.top > kQuiet || driving || pl.pulsed) {
        pl.quiet = 0;
    } else {
        pl.quiet += 1;
        if (pl.quiet > pl.rest) {
            clearPlate(pl);
            return false;
        }
    }
    pl.top = 0.0;
    return true;
}

// A live-line cloud's control tick: exact OU power tracking against ob.slow[b],
// following Decay, Hand Choke, and Hi-Hat Pedal seamlessly.
bool tickCloud(Engine& e, const Model& m, const Obj& ob, Cloud& cl) {
    if (!cl.on || cl.count <= 0) return false;
    const double chokeRate = ob.choke * m.choke[kParts - 1] / 8.686;
    const double rho = exp(-e.dt * (pi * max(m.cloudBwHz, 0.1) / max(ob.decay * ob.decayOff, 0.05) +
                                    ob.extraPlate + chokeRate));
    const double rho2 = rho * rho;
    bool hasTarget = false;
    for (int b = 0; b < m.bands; ++b) {
        if (cl.bandIn[b] == 0) {
            cl.bandKick[b] = 0.0;
            cl.bandScale[b] = 0.0;
            continue;
        }
        const double sL = ob.slow[b * 2];
        const double sR = ob.slow[b * 2 + 1];
        const double pMean = 0.5 * (sL * sL + sR * sR);
        const double rms = cl.bandRms[b];
        const double targetP = m.cloudShare * pMean * rms * rms;
        const double predP = rho2 * cl.bandPrevP[b];
        if (targetP > 1e-18) hasTarget = true;
        if (pMean > 1e-18) {
            const double invM = 1.0 / sqrt(pMean);
            cl.bandPanL[b] = clamp(sL * invM, 0.25, 2.5);
            cl.bandPanR[b] = clamp(sR * invM, 0.25, 2.5);
        }
        if (targetP > predP) {
            cl.bandKick[b] = sqrt(2.0 * (targetP - predP));
            cl.bandScale[b] = rho;
        } else if (predP > 1e-24) {
            cl.bandKick[b] = 0.0;
            cl.bandScale[b] = rho * sqrt(targetP / predP);
        } else {
            cl.bandKick[b] = 0.0;
            cl.bandScale[b] = 0.0;
        }
        cl.bandPrevP[b] = targetP;
    }
    if (!cl.live && !hasTarget) return false;
    double top = 0.0;
    for (int i = 0; i < cl.count; ++i) {
        const int b = cl.lineBand[i];
        const double sc = cl.bandScale[b];
        double x1 = cl.lineX1[i] * sc;
        double x2 = cl.lineX2[i] * sc;
        const double k = cl.bandKick[b] * cl.lineGain[i];
        if (k > 1e-12) x2 += k * nextGauss(cl.rng);
        cl.lineX1[i] = x1;
        cl.lineX2[i] = x2;
        const double a = abs(x1) + abs(x2);
        if (a > top) top = a;
    }
    cl.top = top;
    if (hasTarget || top > kQuiet) {
        cl.live = true;
        return true;
    }
    clearCloud(cl);
    return false;
}

// A piece's control tick: its pedal and hand, each band's level for the
// next tick, each mode's step.
void tickObject(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    if (!ob.ringing && !ob.held) {
        ob.level = 0.0;
        return;
    }
    const Model& m = k.model[o];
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
        if (plateOf(o) >= 0) e.plate[plateOf(o)].dirty = true;
    }
    if (ob.wires != ob.wiresTo) {
        const double step = e.dt / 0.004;
        ob.wires = ob.wires < ob.wiresTo ? min(ob.wires + step, ob.wiresTo)
                                         : max(ob.wires - step, ob.wiresTo);
    }
    if (ob.dirty) {
        decays(e, k, c, o);
        ob.dirty = false;
        if (plateOf(o) >= 0 && e.plate[plateOf(o)].on) e.plate[plateOf(o)].dirty = true;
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
    // The hand's own sound: a little of what the cymbal's low bands (or plate) hold.
    if (ob.grabbed > 0.0) {
        const double g = dbToGain(m.grab) * ob.grabbed;
        const int gp = plateOf(o);
        const double pt = gp >= 0 && e.plate[gp].live ? 0.1 * e.plate[gp].top : 0.0;
        for (int b = 0; b < m.bands; ++b) {
            if (m.part[b] > 1) continue;
            for (int ch = 0; ch < 2; ++ch) ob.fast[b * 2 + ch] += g * (ob.slow[b * 2 + ch] + pt);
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
    const int cIdx = plateOf(o);
    const bool clOn = cIdx >= 0 && e.cloud[cIdx].on;
    for (int b = 0; b < m.bands; ++b) {
        if (ob.bandOn[b] == 0) continue;
        const bool inCloud = clOn && e.cloud[cIdx].bandIn[b] != 0;
        const double nKeep = inCloud ? e.cloud[cIdx].noiseKeep : 1.0;
        bool sounding = false;
        bool slowAlive = false;
        for (int ch = 0; ch < 2; ++ch) {
            const int i = b * 2 + ch;
            const double f = ob.fast[i] * ob.keepFast[b];
            const double s = ob.slow[i] * ob.keepSlow[b];
            ob.fast[i] = f;
            ob.slow[i] = s;
            ob.shim[i] += (ob.shimTo[i] - ob.shim[i]) * chase;
            const double to = (f + s * nKeep) * (1.0 + depth * ob.shim[i]);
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
        } else if (!slowAlive && inCloud) {
            ob.slow[b * 2] = 0.0;
            ob.slow[b * 2 + 1] = 0.0;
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
                if (ob.modeLiveOn) {
                    double ang = ob.beatAng[j] + ob.beatStep[j];
                    if (ang > twoPi) ang -= twoPi;
                    if (ang < 0.0) ang += twoPi;
                    ob.beatAng[j] = ang;
                    double mr = 1.0 + m.beat[j] * cos(ang);
                    double mi = m.beat[j] * sin(ang);
                    if (ob.modeLiveAmt > 0.0) {
                        const double gr = nextGauss(ob.modeRng);
                        const double gi = nextGauss(ob.modeRng);
                        const double lr = ob.modeLiveRho * ob.liveR[j] + ob.modeLiveSig * gr;
                        const double li = ob.modeLiveRho * ob.liveI[j] + ob.modeLiveSig * gi;
                        ob.liveR[j] = lr;
                        ob.liveI[j] = li;
                        mr += ob.modeLiveAmt * lr;
                        mi += ob.modeLiveAmt * li;
                    }
                    const double toL = ob.gl[j] * mr;
                    const double toRc = ob.gr[j] * mr - ob.gq[j] * mi;
                    const double toRs = ob.gr[j] * mi + ob.gq[j] * mr;
                    ob.mSlpL[j] = (toL - ob.mEnvL[j]) / e.tick;
                    ob.mSlpRc[j] = (toRc - ob.mEnvRc[j]) / e.tick;
                    ob.mSlpRs[j] = (toRs - ob.mEnvRs[j]) / e.tick;
                }
            } else if (ob.modeLive[j] != 0) {
                ob.modeLive[j] = 0;
                ob.zr[j] = 0.0;
                ob.zi[j] = 0.0;
                if (ob.modeLiveOn) {
                    ob.mEnvL[j] = 0.0;
                    ob.mEnvRc[j] = 0.0;
                    ob.mEnvRs[j] = 0.0;
                    ob.mSlpL[j] = 0.0;
                    ob.mSlpRc[j] = 0.0;
                    ob.mSlpRs[j] = 0.0;
                }
            }
        }
        ob.energy = energy;
        if (energy > 0.0 || ob.excited) any = true;
    }
    const int plate = plateOf(o);
    if (plate >= 0 && e.plate[plate].on && tickPlate(e, m, ob, e.plate[plate], o)) any = true;
    if (plate >= 0 && e.cloud[plate].on && tickCloud(e, m, ob, e.cloud[plate])) any = true;
    ob.ringing = any || ob.held;
    ob.level *= e.levelKeep;
}

// The kit's control tick, when the tick's phase is 0: last tick's strokes
// cleared from the pieces, each stroke's next share delivered, each piece
// set for the tick.
void tickEngine(Engine& e, const Kit& k, const Controls& c) {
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
    for (Plate& pl : e.plate)
        if (pl.pulsed) {
            pl.pulse.fill(0.0);
            pl.pulsed = false;
        }
    for (int v = 0; v < kHits; ++v)
        if (e.hit[v].active) tickHit(e, k, c, e.hit[v]);
    for (int o = 0; o < kObjects; ++o) tickObject(e, k, c, o);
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

// n frames of band b's noise at its drive level, through the band's filter,
// added to what goes into the plate: one channel, as the plate makes its own two.
void runDrive(const Obj& ob, Plate& pl, int b, Array<double, kMaxTick>& to, int n) {
    const double b0 = ob.b0[b] * ob.scale;
    const double a1 = ob.a1[b];
    const double a2 = ob.a2[b];
    double level = pl.env[b];
    const double step = pl.slope[b];
    double z1 = pl.s1[b];
    double z2 = pl.s2[b];
    int seed = pl.noise[b];
    int at = 0;
    for (double& f : to) {
        if (at >= n) break;
        seed = seed * 1664525 + 1013904223;
        level += step;
        const double x = b0 * level * (seed >> 8);
        const double y = x + z1;
        z1 = z2 - a1 * y;
        z2 = -x - a2 * y;
        f += y;
        ++at;
    }
    pl.env[b] = level;
    pl.s1[b] = z1;
    pl.s2[b] = z2;
    pl.noise[b] = seed;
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

// n frames of a piece's plate from frame `at` of the tick, added to e.out.
// What goes in is the strokes' contact and the bands' drive, past the
// noise's high-pass. Each line gives what it took in its length ago, past
// its allpasses and its losses; the eight are mixed by a matrix that sends
// each into every other and none into itself (and turned a little into
// each other in pairs: by the wander, and by the heat as far as the lines'
// own sound says), all of which loses nothing and adds nothing, and go back
// in with the input. The two channels are two sums of the lines that have
// nothing in common.
void runPlate(Engine& e, const Obj& ob, Plate& pl, int at, int n) {
    auto& feed = e.drive;
    {
        int i = 0;
        for (double& x : feed) {
            if (i >= n) break;
            x = pl.pulsed ? pl.pulse[at + i] : 0.0;
            ++i;
        }
    }
    if (pl.driving)
        for (int b = 0; b < kBands; ++b)
            if (pl.driven[b] != 0) runDrive(ob, pl, b, feed, n);
    // Whether the high-pass runs is settled once a tick, and it is put to
    // rest only at the tick's end, so that a tick cut in two plays the same.
    const bool fed = pl.driving || pl.pulsed;
    if (at == 0) pl.hpRun = ob.hpOn && (fed || abs(pl.hs[0]) + abs(pl.hs[1]) > kFloor);
    const bool hp = pl.hpRun;
    const double hb = ob.hb;
    const double ha1 = ob.ha1;
    const double ha2 = ob.ha2;
    double h1 = pl.hs[0];
    double h2 = pl.hs[1];
    const int stride = pl.stride;
    const int mask = pl.mask;
    const double hh = 0.35355339059327373;  // 1 / sqrt(8)
    const double hc = 0.37796447300922720;  // 1 / sqrt(7)
    const double shelfStep = pl.shelfStep;
    const bool wanders = pl.wanders;
    const bool heated = pl.heated;
    const double heat = pl.heat;
    const double heatStep = pl.heatStep;
    const double perPower = pl.perPower;
    double sw0 = pl.swing[0];
    double sw1 = pl.swing[1];
    double sw2 = pl.swing[2];
    double sw3 = pl.swing[3];
    double sum = pl.sum;
    const double w0 = pl.way[0].weight;
    const double w1 = pl.way[1].weight;
    const double w2 = pl.way[2].weight;
    const double w3 = pl.way[3].weight;
    const double w4 = pl.way[4].weight;
    const double w5 = pl.way[5].weight;
    const double w6 = pl.way[6].weight;
    const double w7 = pl.way[7].weight;
    const double same = pl.same;
    const double cross = pl.cross;
    const double lowL = pl.lowL * ob.panL * hh;
    const double lowR = pl.lowR * ob.panR * hh;
    const double highL = pl.highL * ob.panL * hh;
    const double highR = pl.highR * ob.panR * hh;
    const double splitStep = pl.splitStep;
    double splitL = pl.splitL;
    double splitR = pl.splitR;
    const int late = 2 * kWays * stride;
    const int wait = pl.wait;
    const bool leftLate = pl.leftLate;
    int pos = pl.at;
    int i = 0;
    for (Frame& f : e.out) {
        if (i >= n) break;
        double x = feed[i];
        if (hp) {
            const double u = hb * x;
            const double y = u + h1;
            h1 = h2 - 2.0 * u - ha1 * y;
            h2 = u - ha2 * y;
            x = y;
        }
        pos = (pos + 1) & mask;
        int j = 0;
        for (Way& w : pl.way) {
            const double rd = pl.ring[j * stride + ((pos - w.length) & mask)];
            const double a = w.part * (rd - w.partOut) + w.partIn;
            w.partIn = rd;
            w.partOut = a;
            const double b = w.stiff * (a - w.stiffOut) + w.stiffIn;
            w.stiffIn = a;
            w.stiffOut = b;
            const int nest = (kWays + j) * stride;
            const double held = pl.ring[nest + ((pos - w.inner) & mask)];
            const double v = b - kNest * held;
            pl.ring[nest + pos] = v;
            const double c = kNest * v + held;
            w.tiltLow += (c - w.tiltLow) * w.tilt;
            const double t = w.air * w.tiltLow;
            const double d = t + w.air1;
            w.air1 = 2.0 * t - w.airA1 * d + w.air2;
            w.air2 = t - w.airA2 * d;
            w.low += (d - w.low) * shelfStep;
            w.out = w.keep * (w.low + w.shelf * (d - w.low));
            ++j;
        }
        const double o0 = pl.way[0].out;
        const double o1 = pl.way[1].out;
        const double o2 = pl.way[2].out;
        const double o3 = pl.way[3].out;
        const double o4 = pl.way[4].out;
        const double o5 = pl.way[5].out;
        const double o6 = pl.way[6].out;
        const double o7 = pl.way[7].out;
        // The matrix: each line into every other and none into itself, so
        // that no line's own length shows as a comb (a conference matrix,
        // whose rows are at right angles: it loses nothing).
        const double all = o1 + o2 + o3 + o4 + o5 + o6 + o7;
        const double less = o0 + all;
        double m0 = hc * all;
        double m1 = hc * (o1 - less + 2.0 * (o2 + o3 + o5));
        double m2 = hc * (o2 - less + 2.0 * (o3 + o4 + o6));
        double m3 = hc * (o3 - less + 2.0 * (o4 + o5 + o7));
        double m4 = hc * (o4 - less + 2.0 * (o5 + o6 + o1));
        double m5 = hc * (o5 - less + 2.0 * (o6 + o7 + o2));
        double m6 = hc * (o6 - less + 2.0 * (o7 + o1 + o3));
        double m7 = hc * (o7 - less + 2.0 * (o1 + o2 + o4));
        if (wanders) {
            const double p0 = pl.turnCos[0] * m0 - pl.turnSin[0] * m5;
            m5 = pl.turnSin[0] * m0 + pl.turnCos[0] * m5;
            m0 = p0;
            const double p1 = pl.turnCos[1] * m1 - pl.turnSin[1] * m6;
            m6 = pl.turnSin[1] * m1 + pl.turnCos[1] * m6;
            m1 = p1;
            const double p2 = pl.turnCos[2] * m2 - pl.turnSin[2] * m7;
            m7 = pl.turnSin[2] * m2 + pl.turnCos[2] * m7;
            m2 = p2;
            const double p3 = pl.turnCos[3] * m3 - pl.turnSin[3] * m4;
            m4 = pl.turnSin[3] * m3 + pl.turnCos[3] * m4;
            m3 = p3;
        }
        if (heated) {
            // Each pair's turn: (1 - t^2, 2t) / (1 + t^2) is a turn for any t.
            sw0 += (o2 * o5 * perPower - sw0) * heatStep;
            sw1 += (o4 * o7 * perPower - sw1) * heatStep;
            sw2 += (o6 * o1 * perPower - sw2) * heatStep;
            sw3 += (o0 * o3 * perPower - sw3) * heatStep;
            const double t0 = heat * sw0;
            const double n0 = 1.0 / (1.0 + t0 * t0);
            const double q0 = (1.0 - t0 * t0) * n0 * m0 - 2.0 * t0 * n0 * m1;
            m1 = 2.0 * t0 * n0 * m0 + (1.0 - t0 * t0) * n0 * m1;
            m0 = q0;
            const double t1 = heat * sw1;
            const double n1 = 1.0 / (1.0 + t1 * t1);
            const double q1 = (1.0 - t1 * t1) * n1 * m2 - 2.0 * t1 * n1 * m3;
            m3 = 2.0 * t1 * n1 * m2 + (1.0 - t1 * t1) * n1 * m3;
            m2 = q1;
            const double t2 = heat * sw2;
            const double n2 = 1.0 / (1.0 + t2 * t2);
            const double q2 = (1.0 - t2 * t2) * n2 * m4 - 2.0 * t2 * n2 * m5;
            m5 = 2.0 * t2 * n2 * m4 + (1.0 - t2 * t2) * n2 * m5;
            m4 = q2;
            const double t3 = heat * sw3;
            const double n3 = 1.0 / (1.0 + t3 * t3);
            const double q3 = (1.0 - t3 * t3) * n3 * m6 - 2.0 * t3 * n3 * m7;
            m7 = 2.0 * t3 * n3 * m6 + (1.0 - t3 * t3) * n3 * m7;
            m6 = q3;
        }
        pl.ring[pos] = m0 + w0 * x;
        pl.ring[stride + pos] = m1 + w1 * x;
        pl.ring[2 * stride + pos] = m2 + w2 * x;
        pl.ring[3 * stride + pos] = m3 + w3 * x;
        pl.ring[4 * stride + pos] = m4 + w4 * x;
        pl.ring[5 * stride + pos] = m5 + w5 * x;
        pl.ring[6 * stride + pos] = m6 + w6 * x;
        pl.ring[7 * stride + pos] = m7 + w7 * x;
        // The pair: two sums of the lines with nothing in common, mixed
        // a little for what the channels share, each with its own level
        // below and above 3 kHz, and the later one waiting.
        const double tl = o0 + o1 - o2 - o3 + o4 + o5 - o6 - o7;
        const double tr = o0 - o1 - o2 + o3 + o4 - o5 - o6 + o7;
        sum += tl * tl + tr * tr;
        double l = same * tl + cross * tr;
        double r = same * tr + cross * tl;
        splitL += (l - splitL) * splitStep;
        splitR += (r - splitR) * splitStep;
        l = lowL * splitL + highL * (l - splitL);
        r = lowR * splitR + highR * (r - splitR);
        if (wait > 0) {
            if (leftLate) {
                pl.ring[late + pos] = l;
                l = pl.ring[late + ((pos - wait) & mask)];
            } else {
                pl.ring[late + pos] = r;
                r = pl.ring[late + ((pos - wait) & mask)];
            }
        }
        f.l += l;
        f.r += r;
        ++i;
    }
    pl.at = pos;
    if (hp) {
        if (at + n >= e.tick && !fed && abs(h1) + abs(h2) < kFloor) {
            h1 = 0.0;
            h2 = 0.0;
        }
        pl.hs[0] = h1;
        pl.hs[1] = h2;
    }
    pl.splitL = splitL;
    pl.splitR = splitR;
    pl.swing[0] = sw0;
    pl.swing[1] = sw1;
    pl.swing[2] = sw2;
    pl.swing[3] = sw3;
    pl.sum = sum;
    // Its lines' level, for its rest.
    double top = pl.top;
    for (Way& w : pl.way) top = max(top, abs(w.out));
    pl.top = max(top, abs(splitL) + abs(splitR));
}

// n frames of a cymbal's live-line cloud added to e.out. Runs at half rate
// from 88.2 kHz up (with exact halfPhase tracking for bit-exact block cuts).
void runCloud(Engine& e, Cloud& cl, int n) {
    if (!cl.live || cl.count <= 0) return;
    if (!cl.halfRate) {
        for (int idx = 0; idx < cl.count; ++idx) {
            double x1 = cl.lineX1[idx];
            double x2 = cl.lineX2[idx];
            if (abs(x1) + abs(x2) < 1e-9) continue;
            const int b = cl.lineBand[idx];
            const double ev = cl.lineE[idx];
            const double gL = cl.lineGL[idx] * cl.bandPanL[b];
            const double gRc = cl.lineGRc[idx] * cl.bandPanR[b];
            const double gRs = cl.lineGRs[idx] * cl.bandPanR[b];
            int i = 0;
            for (Frame& f : e.out) {
                if (i >= n) break;
                x1 -= ev * x2;
                x2 += ev * x1;
                f.l += gL * x1;
                f.r += gRc * x1 + gRs * x2;
                ++i;
            }
            cl.lineX1[idx] = x1;
            cl.lineX2[idx] = x2;
        }
        return;
    }
    // Half rate (fs >= 88.2 kHz): step oscillators only on even cloud frames.
    const int steps = cl.halfPhase == 0 ? (n + 1) / 2 : n / 2;
    if (steps > 0) {
        int k = 0;
        for (Frame& h : e.halfBuf) {
            if (k >= steps) break;
            h.l = 0.0;
            h.r = 0.0;
            ++k;
        }
        for (int idx = 0; idx < cl.count; ++idx) {
            double x1 = cl.lineX1[idx];
            double x2 = cl.lineX2[idx];
            if (abs(x1) + abs(x2) < 1e-9) continue;
            const int b = cl.lineBand[idx];
            const double ev = cl.lineE[idx];
            const double gL = cl.lineGL[idx] * cl.bandPanL[b];
            const double gRc = cl.lineGRc[idx] * cl.bandPanR[b];
            const double gRs = cl.lineGRs[idx] * cl.bandPanR[b];
            int s = 0;
            for (Frame& h : e.halfBuf) {
                if (s >= steps) break;
                x1 -= ev * x2;
                x2 += ev * x1;
                h.l += gL * x1;
                h.r += gRc * x1 + gRs * x2;
                ++s;
            }
            cl.lineX1[idx] = x1;
            cl.lineX2[idx] = x2;
        }
    }
    double prevL = cl.prevL;
    double prevR = cl.prevR;
    double curL = cl.curL;
    double curR = cl.curR;
    int hp = cl.halfPhase;
    int stepAt = 0;
    int i = 0;
    for (Frame& f : e.out) {
        if (i >= n) break;
        if (hp == 0) {
            prevL = curL;
            prevR = curR;
            curL = e.halfBuf[stepAt].l;
            curR = e.halfBuf[stepAt].r;
            ++stepAt;
            f.l += 0.5 * (prevL + curL);
            f.r += 0.5 * (prevR + curR);
            hp = 1;
        } else {
            f.l += curL;
            f.r += curR;
            hp = 0;
        }
        ++i;
    }
    cl.prevL = prevL;
    cl.prevR = prevR;
    cl.curL = curL;
    cl.curR = curR;
    cl.halfPhase = hp;
}

// n frames of piece o from frame `at` of the tick, into e.out. The loops
// over frames walk their arrays rather than index them: an index is checked,
// which an unoptimized build pays for at every sample.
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
            if (ob.modeLiveOn) {
                double eL = ob.mEnvL[j];
                double eRc = ob.mEnvRc[j];
                double eRs = ob.mEnvRs[j];
                const double sL = ob.mSlpL[j];
                const double sRc = ob.mSlpRc[j];
                const double sRs = ob.mSlpRs[j];
                if (ob.excited) {
                    for (Frame& f : e.out) {
                        if (i >= n) break;
                        const double re = zr * cr - zi * ci + ob.exRe[base + i];
                        zi = zr * ci + zi * cr + ob.exIm[base + i];
                        zr = re;
                        eL += sL;
                        eRc += sRc;
                        eRs += sRs;
                        f.l += eL * zi;
                        f.r += eRc * zi + eRs * zr;
                        ++i;
                    }
                } else {
                    for (Frame& f : e.out) {
                        if (i >= n) break;
                        const double re = zr * cr - zi * ci;
                        zi = zr * ci + zi * cr;
                        zr = re;
                        eL += sL;
                        eRc += sRc;
                        eRs += sRs;
                        f.l += eL * zi;
                        f.r += eRc * zi + eRs * zr;
                        ++i;
                    }
                }
                ob.mEnvL[j] = eL;
                ob.mEnvRc[j] = eRc;
                ob.mEnvRs[j] = eRs;
            } else {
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
            }
            ob.zr[j] = zr;
            ob.zi[j] = zi;
        }
    }
    // Its plate or live-line cloud.
    const int plate = plateOf(o);
    if (plate >= 0 && e.plate[plate].live) runPlate(e, ob, e.plate[plate], at, n);
    if (plate >= 0 && e.cloud[plate].live) runCloud(e, e.cloud[plate], n);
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
        sizePlates(eng, kit, sampleRate(), false);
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
            const double scale = decayOf(ctl, o);
            for (int j = 0; j < m.modes; ++j) longest = max(longest, m.ms[j] * scale);
            if (m.plateMs > 0.0) longest = max(longest, m.plateLowMs * scale);
            for (int b = 0; b < m.bands; ++b) {
                const double ms = o == kHat ? kit.hatSlow[(kSteps - 1) * kBands + b] : m.slowMs[b];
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
