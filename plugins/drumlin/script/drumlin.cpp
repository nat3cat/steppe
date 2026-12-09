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
constexpr int kModes = 64;    // a piece's true partials
constexpr int kBands = 22;    // its bands of noise
constexpr int kParts = 3;     // band groups: low, mid and high
constexpr int kLayers = 4;    // dynamic layers of an articulation
constexpr int kRecipes = 35;  // articulations
constexpr int kSteps = 9;     // the hi-hat's measured positions, closed to open
constexpr int kHits = 32;     // strokes delivering at once
constexpr int kMaxTick = 64;  // frames between control updates at 192 kHz
constexpr int kDrums = 7;     // the pieces with heads: they drive each other
constexpr int kFamilies = 7;
constexpr int kLevels = 9;   // the level parameters
constexpr int kOuts = 7;     // the output groups
constexpr int kBuses = 9;    // the main output and Out 1 to Out 8
constexpr int kLines = 8;    // the room's feedback lines
constexpr int kTaps = 4;     // its early reflections
constexpr int kPlates = 10;  // the pieces that may have a plate: the hi-hat to the accent bell
constexpr int kWays = 8;     // a plate's lines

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
    Array<int, kModes> modeLive;               // it rings above the rest level, or was just struck
    Array<Array<Drive, kMaxTick>, kModes> ex;  // the strokes into each mode, this tick
    Array<double, kMaxTick> push;              // the strokes' own push on the air, this tick
    Array<double, 2> symr;  // what other drums' strokes put into its lowest modes
    double bend = 0.0;      // semitones above rest, now
    double bendKeep = 0.0;  // what a tick keeps of it
    double pitchOff = 0.0;  // semitones off rest for this stroke (humanize)
    double decayOff = 1.0;  // mode ring scale for this stroke (humanize)
    double damp = 0.0;      // the stroke's extra damping, now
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
    Array<Plate, kPlates> plate;          // the cymbals' plates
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
    setPiece(m, 14, 18, 320.0, -4.6334, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 18733.0, 2662.6);
    setPart(m, 0, 2.3639, -3.7137, -0.42575, 28.333);
    setPart(m, 1, -4.6748, 1.9811, 0.91193, 50.0);
    setPart(m, 2, 5.9883, -5.8519, 0.81489, 143.33);
    setMode(m, 0, 155.27, 370.55, 0.0, 0.0, 0.28487, 0.0, 0.23968);
    setMode(m, 1, 178.71, 186.6, 0.0, 0.0, -0.39563, 0.0, 2.9708);
    setMode(m, 2, 222.66, 55.572, 0.0, 0.0, -0.089033, 0.0, 1.1721);
    setMode(m, 3, 281.25, 60.633, 0.0, 0.0, 1.4134, 0.0, 2.6671);
    setMode(m, 4, 357.42, 247.26, 0.0, 0.0, -1.4406, 0.0, 0.8754);
    setMode(m, 5, 386.72, 108.99, 0.0, 0.0, -0.9601, 0.0, 2.3968);
    setMode(m, 6, 427.73, 255.81, 0.0, 0.0, 1.4828, 0.0, 0.30679);
    setMode(m, 7, 451.17, 144.67, 0.0, 0.0, -0.99859, 0.0, 1.6669);
    setMode(m, 8, 465.82, 333.1, 0.0, 0.0, 1.7504, 0.0, 2.3468);
    setMode(m, 9, 498.05, 323.95, 0.0, 0.0, 0.34902, 0.0, 0.24382);
    setMode(m, 10, 521.48, 301.93, 0.0, 0.0, 1.2888, 0.0, 0.92587);
    setMode(m, 11, 568.36, 165.28, 0.0, 0.0, 0.68706, 0.0, 1.0612);
    setMode(m, 12, 624.02, 140.12, 0.0, 0.0, 1.5449, 0.0, 0.37178);
    setMode(m, 13, 632.81, 261.07, 0.0, 0.0, -0.38552, 0.0, 1.6212);
    setBand(m, 0, 1, 400.0, 4.0723, 50.0, 400.0);
    setBand(m, 1, 1, 498.71, 4.0723, 50.0, 400.0);
    setBand(m, 2, 1, 621.78, 4.0723, 50.0, 400.0);
    setBand(m, 3, 1, 775.22, 4.0723, 50.0, 400.0);
    setBand(m, 4, 1, 966.52, 4.0723, 50.0, 400.0);
    setBand(m, 5, 1, 1205.0, 4.0723, 50.0, 400.0);
    setBand(m, 6, 1, 1502.4, 4.0723, 50.0, 400.0);
    setBand(m, 7, 1, 1873.2, 4.0723, 50.0, 400.0);
    setBand(m, 8, 1, 2335.4, 4.0723, 50.0, 400.0);
    setBand(m, 9, 1, 2911.7, 4.0723, 50.0, 400.0);
    setBand(m, 10, 2, 3630.2, 4.0723, 50.0, 400.0);
    setBand(m, 11, 2, 4526.1, 4.0723, 50.0, 400.0);
    setBand(m, 12, 2, 5643.0, 4.0723, 50.0, 400.0);
    setBand(m, 13, 2, 7035.6, 4.0723, 50.0, 400.0);
    setBand(m, 14, 2, 8771.8, 4.0723, 50.0, 400.0);
    setBand(m, 15, 2, 10936.0, 4.0723, 50.0, 400.0);
    setBand(m, 16, 2, 13635.0, 4.0723, 50.0, 400.0);
    setBand(m, 17, 2, 17000.0, 4.0723, 50.0, 400.0);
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
}

void fittedStroke11(Kit& k) {
    Recipe& r = k.recipe[11];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 33.0, -6.2449, -15.0, 0.56417, 0.0, 40.0, 58.826, 22.225);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 1.0464, 208.27);
        l.mode = {-26.598, -31.795, -19.656, -41.208, -25.923, -97.318, -106.71,
                  -107.2,  -116.05, -112.93, -119.7,  -29.542, -121.19, -99.868};
        l.fast = {-108.55, -114.45, -15.136, -103.17, -10.1,   -112.98, -21.235, -104.76,
                  -115.66, -104.99, -11.727, -11.867, -8.3229, -7.1994, -7.8661, 1.5132,
                  4.8797,  -3.1549, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-6.64,   1.1195,  -18.552, -102.89, -106.96, -19.59,  -13.003, -19.108,
                  -10.251, -104.91, -35.6,   -32.507, -36.748, -106.65, -40.428, -27.595,
                  -59.688, -40.566, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -5.1913, -15.0, 2.7997, 0.0, 40.0, 58.346, 33.581);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 10.862);
        setBloom(l, 2, 3.4837, 40.531);
        l.mode = {-89.399, -12.254, -63.628, -12.748, -19.69,  -48.389, -115.24,
                  -83.9,   -107.67, -95.161, -108.53, -35.346, -117.95, -47.71};
        l.fast = {-111.24, -113.02, -103.96, -17.797, -30.625, -109.63, -34.105, -105.54,
                  -112.07, -29.192, -14.094, 2.4335,  -8.5001, -4.7359, 2.0773,  -3.4273,
                  8.2581,  4.3103,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-6.5761, -12.793, -8.8267, -102.23, -14.747, -10.624, -3.8317, -12.693,
                  -8.6032, -21.307, -28.985, -30.071, -24.61,  -112.65, -53.361, -7.52,
                  -31.432, 4.0601,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke12(Kit& k) {
    Recipe& r = k.recipe[12];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -2.3002, -13.0, 0.30174, 0.0, 40.0, 58.609, 65.52);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 1.9215, 91.155);
        setBloom(l, 2, 1.697, 84.87);
        l.mode = {-39.445, -26.434, -15.476, -19.275, -95.115, -19.406, -89.86,
                  -57.024, -78.18,  -62.033, -94.123, -45.961, -75.837, -14.078};
        l.fast = {-14.277, -16.191, -4.5436, -111.83, -4.6799, -14.44, -112.07, -13.967,
                  -14.129, -25.528, -7.1339, -8.1831, -23.966, -9.463, -9.3551, -19.424,
                  3.6802,  -11.179, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-12.838, -33.456, -23.174, -112.3,  -21.775, -33.543, -16.659, -73.188,
                  -108.04, -45.851, -30.503, -23.935, -17.355, -36.256, -16.555, -24.553,
                  -32.007, -21.201, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -3.3039, -13.0, 0.72266, 0.0, 40.0, 51.805, 41.142);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 21.515);
        setBloom(l, 2, 3.4574, 105.07);
        l.mode = {-24.748, -22.815, -15.845, -24.693, -33.066, -14.219, -109.28,
                  -44.408, -34.344, -58.5,   -86.909, -22.561, -47.698, -12.596};
        l.fast = {-110.18, -105.16, -106.07, -115.04, -14.731, -100.45, -6.3269, -9.6089,
                  -11.673, -21.115, -5.711,  -2.7627, -7.3774, -4.2227, -1.6551, -8.9891,
                  3.5674,  -1.6864, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-0.4178, -18.834, -9.8129, -112.29, -13.647, -19.566, -23.726, -13.236,
                  -41.908, -14.483, -15.709, -21.186, -17.492, -22.187, -12.913, -3.8255,
                  -7.1333, -5.5499, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke13(Kit& k) {
    Recipe& r = k.recipe[13];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -4.318, -13.0, 2.8721, 0.0, 40.0, 58.617, 49.294);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 1.0557, 94.78);
        l.mode = {-27.92,  -36.358, -11.566, -12.069, -52.73,  -25.414, -85.271,
                  -25.863, -37.17,  -69.004, -88.653, -41.421, -58.681, -27.538};
        l.fast = {-12.41,  -112.27, -13.352, -105.89, -18.438, -19.055, -112.78, -18.946,
                  -108.42, -21.328, -12.205, -20.535, -20.03,  -8.3529, -9.7128, -4.8631,
                  2.7259,  -7.2014, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-14.698, -8.9387, -23.345, -110.96, -23.064, -23.58,  -13.153, -106.57,
                  -22.632, -42.216, -29.089, -27.131, -44.288, -43.463, -14.444, -25.585,
                  -32.091, -31.026, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -7.0886, -13.0, 0.11081, 0.0, 40.0, 59.331, 19.745);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 3.7614, 28.905);
        setBloom(l, 2, 2.3917, 155.72);
        l.mode = {-21.758, -25.748, -37.131, -19.065, -76.744, -22.186, -70.692,
                  -32.985, -45.675, -40.427, -111.61, -46.83,  -49.189, -23.937};
        l.fast = {-114.27, -106.21,  3.2181,  -100.41, -12.023, -106.92, -13.184, -4.9918,
                  -13.926, -10.524,  -6.5961, 3.0296,  -5.645,  4.5816,  2.2754,  3.8134,
                  5.3313,  -0.61569, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {5.7092,  2.0054,  -11.679, -112.18, -11.776, -18.746, -6.2134, -18.558,
                  -37.682, -109.19, -23.188, -21.048, -47.958, -32.14,  -13.491, -3.5294,
                  -1.443,  1.0181,  -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke14(Kit& k) {
    Recipe& r = k.recipe[14];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -5.2745, -13.0, 0.733, 0.0, 40.0, 59.867, 71.425);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 12.015);
        setBloom(l, 2, 0.97349, 215.75);
        l.mode = {-24.56,  -28.305, -16.084, -19.948, -41.357, -16.066, -63.762,
                  -29.917, -48.544, -43.372, -86.297, -68.799, -26.16,  -10.678};
        l.fast = {-113.21, -23.781, -14.291, -111.73, -24.355, -22.013, -7.5059, -20.84,
                  -15.657, -30.901, -8.0074, -8.1323, -17.533, -5.216,  -5.1031, -1.0325,
                  2.5509,  -9.5791, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-4.9912, -18.819, -21.559, -108.01, -19.451, -27.354, -22.095, -18.127,
                  -98.019, -30.991, -27.178, -53.573, -27.381, -32.218, -19.299, -20.521,
                  -23.145, -21.18,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -5.97, -13.0, 5.4911, 0.0, 40.0, 15.283, 59.362);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 12.345, 111.25);
        setBloom(l, 2, 6.7705, 229.75);
        l.mode = {-16.023, -17.528, -19.499, -6.3828, -41.816, -8.125,  -40.772,
                  -28.441, -30.532, -46.207, -82.478, -68.6,   -32.684, -14.764};
        l.fast = {6.9549,  2.2202,  -2.1346, -95.6,  -18.465, -8.4699, -3.1446, -5.2634,
                  -17.544, -11.852, -1.2872, 4.4296, -6.7533, 0.4797,  -8.8515, -3.0544,
                  3.8142,  2.122,   -120.0,  -120.0, -120.0,  -120.0};
        l.slow = {2.1218,  -10.333, -15.776, -110.67, -5.2631, -22.398, -17.72,  -13.722,
                  -23.136, -27.57,  -27.505, -23.174, -22.774, -24.716, -10.754, -8.8587,
                  1.2503,  -9.8608, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke15(Kit& k) {
    Recipe& r = k.recipe[15];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -3.6204, -13.0, 0.2125, 0.0, 40.0, 59.3, 42.562);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 31.844, 101.74);
        setBloom(l, 2, 0.80197, 293.18);
        l.mode = {-32.785, -36.759, -40.202, -27.423, -42.205, -31.115, -41.69,
                  -28.68,  -17.688, -24.119, -90.429, -78.965, -26.987, -14.188};
        l.fast = {-21.719, -14.381, -22.017, -112.0,  -18.135, -14.778, -12.014, -17.821,
                  -28.603, -27.947, -4.7437, -4.7198, -21.446, -7.501,  -5.5834, -5.2944,
                  -2.4519, -6.365,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-9.7754, -11.865, -25.359, -108.83, -29.869, -62.135, -23.512, -111.53,
                  -27.425, -36.74,  -23.534, -23.594, -49.073, -33.767, -20.536, -26.935,
                  -108.96, -38.852, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -5.7167, -13.0, 1.6082, 0.0, 40.0, 51.786, 28.253);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 34.443);
        setBloom(l, 2, 1.6904, 346.96);
        l.mode = {-25.334, -23.06,  -23.305, -39.926, -39.817, -15.123, -50.035,
                  -14.144, -33.837, -48.674, -74.123, -80.082, -34.862, -21.094};
        l.fast = {4.9268,  -1.5207, -8.6405, -76.594, -22.346, -24.173, -11.981,  -6.0043,
                  -22.481, -30.118, 0.84194, 3.8316,  -11.272, -1.8045, -0.23375, -1.2646,
                  2.4393,  -2.7694, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {4.1898,  -7.6134, -6.0193, -101.78, -18.217, -16.309, -4.2851, -9.7478,
                  -26.703, -20.098, -24.162, -20.678, -22.512, -16.066, -1.3259, -8.7517,
                  -2.3108, -2.8731, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke16(Kit& k) {
    Recipe& r = k.recipe[16];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -8.4722, -13.0, 0.061145, 0.0, 40.0, 0.51166, 19.448);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 121.99);
        setBloom(l, 2, 0.0, 407.45);
        l.mode = {-30.085, -41.269, -32.542, -29.887, -42.553, -28.307, -34.593,
                  -26.836, -25.696, -20.544, -53.557, -52.292, -27.389, -13.929};
        l.fast = {2.0167,  -23.92,  -9.9413, -102.08, -17.24,  -3.9594, -6.4962, -12.751,
                  -18.144, -69.701, -1.9391, -1.7013, -22.572, -20.099, -7.5752, -1.5541,
                  2.8109,  -13.501, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-14.351, -28.957, -25.026, -107.16, -29.702, -31.415, -19.928, -18.316,
                  -28.49,  -29.009, -19.928, -22.143, -60.043, -16.76,  -17.888, -17.942,
                  -13.181, -20.035, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -6.5972, -13.0, 0.87215, 0.0, 40.0, 25.085, 11.156);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 1.2168);
        l.mode = {-26.847, -36.803, -28.787, -34.865, -43.17,  -17.616, -26.432,
                  -24.941, -42.649, -14.727, -51.094, -28.637, -34.511, -16.774};
        l.fast = {-6.949,  -6.3954, -9.454,  -97.085, -27.395, -112.16, -14.737, -17.578,
                  -114.25, -109.11, -116.21, -68.474, -114.62, -99.333, -107.98, -32.9,
                  -1.9187, -15.244, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-1.5582, -9.2569, -24.548, -102.45, -24.686, -13.457, -14.815, -0.89712,
                  -14.001, -105.46, 3.5921,  -11.723, -16.907, -1.4959, -7.5614, -2.5051,
                  -2.7699, -6.3848, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke17(Kit& k) {
    Recipe& r = k.recipe[17];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -9.5405, -13.0, 1.2166, 0.0, 40.0, 47.546, 14.534);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 115.11);
        setBloom(l, 2, 0.0, 615.7);
        l.mode = {-30.273, -34.262, -38.483, -25.587, -79.119, -23.326, -29.877,
                  -28.777, -36.376, -14.446, -78.075, -71.546, -33.714, -11.36};
        l.fast = {4.626,   -47.527, -11.308, -78.956, -8.5658, -10.915, -12.148, -12.171,
                  -6.9962, -36.392, -2.7432, 2.3267,  -16.267, -8.5196, -10.596, -15.549,
                  6.246,   -14.65,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-5.4956, -4.6659, -18.513, -97.91,  -19.004, -32.209, -8.2431, -19.739,
                  -19.227, -26.344, -18.792, -12.845, -20.475, -19.51,  -18.53,  -9.8085,
                  -23.308, -18.753, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -5.8598, -13.0, 1.8239, 0.0, 40.0, 31.296, 43.226);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 107.88);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-27.679, -27.496, -58.776, -77.193, -105.69, -27.594, -12.796,
                  -25.307, -24.5,   -10.283, -83.84,  -74.547, -18.884, -8.2213};
        l.fast = {7.1349,  -19.744, -2.3432, -90.365, -100.55, -13.758, -6.4781, -12.318,
                  -102.35, -114.39, -5.4212, -2.3242, -107.58, -6.2339, -18.096, -1.8464,
                  -6.2507, -4.28,   -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {1.6844,  0.8292,  -8.5497, -114.75, -21.409, -14.916, -5.6735, -0.61124,
                  -13.202, -23.016, -5.0251, -12.42,  -12.285, -14.207, -5.8907, -13.279,
                  -10.683, -17.286, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke18(Kit& k) {
    Recipe& r = k.recipe[18];
    setRecipe(r, 7, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 32.0, -5.724, -13.0, 0.47705, 0.0, 40.0, 56.603, 14.198);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 127.66);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-35.328, -32.037, -60.505, -75.381, -120.49, -32.921, -31.224,
                  -26.92,  -28.396, -16.795, -107.79, -116.55, -28.261, -17.677};
        l.fast = {-0.87472, -103.81, -8.1916, -102.4,  -113.53, -10.291, -11.116, -104.26,
                  -112.18,  -118.59, -14.402, -7.0029, -39.713, -30.152, -18.528, -2.9782,
                  -3.2902,  -16.195, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-7.3975, -1.6565, -7.9195, -108.57, -34.539, -9.6045, -8.1282, -12.651,
                  -12.284, -21.015, -13.242, -12.805, -23.745, -15.971, -22.861, -24.0,
                  -28.981, -109.01, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 96.0, -8.5725, -13.0, 0.36337, 0.0, 40.0, 19.042, 31.621);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-25.967, -25.724, -60.874, -102.97, -103.71, -23.853, -19.262,
                  -15.783, -29.574, -6.4502, -56.34,  -86.885, -36.621, -7.3625};
        l.fast = {10.37,   -113.25, -37.277, -96.764, -79.571, -106.1,  -14.488, -109.18,
                  -108.49, -20.896, -88.155, -8.8095, -114.56, -94.536, -116.42, -14.206,
                  3.7562,  -4.5129, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-4.5284, 8.4364,  -11.827, -106.51, -9.3271, -14.024, -7.7971, -5.5579,
                  -13.549, -27.78,  3.715,   -6.0595, -16.388, -7.9726, -5.1522, -10.133,
                  -17.611, -23.716, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke19(Kit& k) {
    Recipe& r = k.recipe[19];
    setRecipe(r, 7, 3, 0, 0.95001);
    {
        Layer& l = r.layer[0];
        setLayer(l, 26.0, -11.633, -5.0, 0.61135, 0.0, 40.0, 59.663, 10.837);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-84.836, -34.633, -100.37, -105.23, -114.98, -50.721, -108.86,
                  -21.774, -32.498, -19.13,  -44.545, -101.89, -21.081, -21.65};
        l.fast = {-7.5408, -110.73, -107.08, -103.89, -95.389, -16.54,  -15.881, -104.1,
                  -25.496, -107.78, -8.1928, 1.6273,  -23.79,  -15.322, -11.515, -1.6155,
                  1.2941,  -25.876, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-16.387, -7.701,  3.4261, -104.54, -110.68, -111.85, -18.797, -9.9872,
                  -17.044, -98.454, -15.06, -32.259, -23.92,  -36.347, -43.335, -41.855,
                  -106.02, -103.22, -120.0, -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 70.0, -11.566, -7.0, 0.52097, 0.0, 40.0, 37.01, 13.527);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-79.672, -28.776, -79.921, -112.63, -107.26, -52.922, -116.2,
                  -19.183, -32.316, -11.35,  -55.237, -122.2,  -41.378, -9.0501};
        l.fast = {-114.7,  -109.68, -66.789, -91.133, -104.77, -104.34, -10.666, -110.59,
                  -21.843, -113.26, -15.666, 3.2768,  -17.945, -18.29,  -11.048, -0.54837,
                  2.8781,  -13.491, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-4.0983, 6.8273,  -95.761, -110.37, -111.77, -109.11, -17.656, -28.33,
                  -8.3541, -107.29, -13.097, -21.067, -26.641, -27.445, -27.361, -38.017,
                  -41.046, -106.64, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[2];
        setLayer(l, 108.0, -9.4223, -12.0, 0.52285, 0.0, 40.0, 6.9338, 28.684);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 6.0989);
        l.mode = {-59.863, -24.675, -90.401, -91.83,  -98.75, -31.1,   -87.607,
                  -8.5819, -33.109, -2.8629, -36.626, -44.22, -28.688, -6.8133};
        l.fast = {13.706,  -109.74, -1.4754, -89.809, -65.693, -94.351, -5.7884, -18.435,
                  -105.13, -111.18, -9.2169, -1.2112, -19.388, -14.732, -1.9683, -4.9777,
                  3.4791,  -11.141, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-2.2312, 10.266,  -24.92, -98.534, -73.098, -110.9,  -14.816, -11.353,
                  -5.8193, -25.188, 2.1645, -13.437, -18.032, -12.263, -16.971, -20.819,
                  -24.709, -24.56,  -120.0, -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke20(Kit& k) {
    Recipe& r = k.recipe[20];
    setRecipe(r, 7, 1, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 50.0, 1.5831, -19.0, 1.8593, 0.0, 40.0, 16.555, 57.124);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 31.654);
        setBloom(l, 2, 30.539, 394.86);
        l.mode = {-42.184, -31.957, -24.991, -18.041, -41.826, -8.8891, -82.679,
                  -111.61, -100.91, -98.505, -115.34, -53.911, -71.876, -25.49};
        l.fast = {-20.377, -18.728, -14.832, -22.674, -19.723, -20.79,  -19.792, -23.479,
                  -20.917, -28.642, -9.913,  -9.8333, -18.384, -11.639, -9.463,  -1.7873,
                  2.1986,  1.727,   -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-9.1709, -6.5126, -29.429, -19.659, -35.751, -17.995, -16.641, -25.919,
                  -34.192, -32.425, -54.226, -44.685, -48.012, -101.95, -54.143, -36.297,
                  -110.84, -102.45, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke21(Kit& k) {
    Recipe& r = k.recipe[21];
    setRecipe(r, 7, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 114.0, -5.8575, -20.0, 0.49124, 0.0, 40.0, 18.021, 30.824);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-45.757, -26.452, -27.966, -46.851, -115.04, -19.335, -105.98,
                  -24.175, -19.375, -10.835, -28.457, -27.444, -24.466, -19.668};
        l.fast = {16.208,  -105.22, -8.1394, -94.169, -29.262, -112.7,  -9.4774, -6.8574,
                  -115.39, -115.08, -12.616, -5.4556, -6.6685, -2.7735, -7.6264, -7.0883,
                  -2.4172, -8.3671, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-15.066, -18.867, -16.321, -104.44, -30.686, -25.461, -15.306, -17.379,
                  -13.476, -8.6322, -19.606, -13.864, -24.611, -103.6,  -24.846, -109.85,
                  -115.26, -106.81, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece8(Kit& k) {
    Model& m = k.model[8];
    setPiece(m, 64, 18, 390.7, -10.127, -0.84, 0.0, 0.6, 3.0, 80.0, -40.0);
    setLid(m, 9178.3, 261.75);
    setPart(m, 0, -7.8616, -2.0647, 0.57363, 28.333);
    setPart(m, 1, -7.2592, -2.2794, -0.20565, 50.0);
    setPart(m, 2, -6.6364, -11.036, 0.96665, 143.33);
    setPlate(m, 6.2801, 0.017223, 5808.6, 1382.4, 813.9, 91.734, 0.41309, 6.8635);
    setPlateStage(m, -1.9544, 0.057876, 0.75951, 0.0072305, 1.0712);
    setPlateHeat(m, 185.28, 757.63, 12.702);
    setTip(m, 9704.2, 2.0654, 5.4229);
    setMode(m, 0, 356.31, 2160.2, 0.0, 0.0, 1.0411, 0.0, 0.0);
    setMode(m, 1, 375.81, 2357.6, 0.0, 0.0, 3.0, 0.0, 0.0);
    setMode(m, 2, 378.06, 3108.5, 0.0, 0.0, 2.455, 0.0, 0.0);
    setMode(m, 3, 633.15, 1103.0, 0.0, 0.0, 0.47024, 0.0, 0.0094927);
    setMode(m, 4, 839.0, 1293.7, 0.0, 0.0, 0.55733, 0.0, 0.0);
    setMode(m, 5, 841.59, 1494.3, 0.0, 0.0, 0.53788, 0.0, 0.0);
    setMode(m, 6, 1237.3, 1119.9, 0.0, 0.0, 0.91284, 0.0, 0.64083);
    setMode(m, 7, 1242.0, 1956.6, 0.0, 0.0, 2.0347, 0.0, 0.0);
    setMode(m, 8, 1343.4, 2245.2, 0.0, 0.0, 1.8885, 0.0, 0.0);
    setMode(m, 9, 1443.7, 1719.5, 0.0, 0.0, 0.9955, 0.0, 0.0);
    setMode(m, 10, 1686.9, 1815.7, 0.0, 0.0, 3.0, 0.0, 0.59564);
    setMode(m, 11, 1695.2, 1088.5, 0.0, 0.0, 1.1157, 0.0, 1.0427);
    setMode(m, 12, 2004.2, 1678.1, 0.0, 0.0, 0.76414, 0.0, 2.0774);
    setMode(m, 13, 2024.2, 2576.4, 0.0, 0.0, 1.3826, 0.0, 0.0);
    setMode(m, 14, 2035.9, 1141.5, 0.0, 0.0, 1.7561, 0.0, 0.75693);
    setMode(m, 15, 2491.5, 2091.9, 0.0, 0.0, 0.48877, 0.0, 0.0);
    setMode(m, 16, 2573.9, 1328.9, 0.0, 0.0, 1.4264, 0.0, 0.0);
    setMode(m, 17, 2576.3, 1217.1, 0.0, 0.0, 1.3972, 0.0, 0.0);
    setMode(m, 18, 2588.5, 989.65, 0.0, 0.0, 0.73423, 0.0, 0.0);
    setMode(m, 19, 3492.2, 1156.2, 0.0, 0.0, 3.0, 0.0, 0.0);
    setMode(m, 20, 3627.8, 597.56, 0.0, 0.0, 0.41113, 0.0, 0.0);
    setMode(m, 21, 3720.6, 1725.7, 0.0, 0.0, 0.93014, 0.0, 0.0);
    setMode(m, 22, 4048.3, 937.33, 0.0, 0.0, 0.80688, 0.0, 0.0);
    setMode(m, 23, 4250.4, 372.83, 0.0, 0.0, 1.0407, 0.0, 0.0);
    setMode(m, 24, 4334.7, 1756.1, 0.0, 0.0, 1.2499, 0.0, 0.0);
    setMode(m, 25, 4344.2, 1056.0, 0.0, 0.0, 2.0937, 0.0, 0.0);
    setMode(m, 26, 4855.1, 1169.7, 0.0, 0.0, 0.78598, 0.0, 0.0);
    setMode(m, 27, 4916.9, 704.34, 0.0, 0.0, 1.0293, 0.0, 0.0);
    setMode(m, 28, 5105.1, 894.29, 0.0, 0.0, 1.146, 0.0, 0.0);
    setMode(m, 29, 5153.6, 1044.1, 0.0, 0.0, 2.2912, 0.0, 0.0);
    setMode(m, 30, 5586.1, 619.65, 0.0, 0.0, 0.73302, 0.0, 0.0);
    setMode(m, 31, 5738.8, 574.22, 0.0, 0.0, 1.6194, 0.0, 0.0);
    setMode(m, 32, 5968.5, 1314.6, 0.0, 0.0, 0.39973, 0.0, 0.0);
    setMode(m, 33, 6312.0, 796.13, 0.0, 0.0, 1.2943, 0.0, 0.0);
    setMode(m, 34, 6610.5, 1169.5, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 35, 6680.2, 873.8, 0.0, 0.0, 0.62151, 0.0, 0.0);
    setMode(m, 36, 7423.3, 879.13, 0.0, 0.0, 0.93322, 0.0, 0.0);
    setMode(m, 37, 7558.1, 542.63, 0.0, 0.0, 0.72475, 0.0, 0.0);
    setMode(m, 38, 7672.4, 522.53, 0.0, 0.0, 0.4661, 0.0, 0.0);
    setMode(m, 39, 7822.4, 683.83, 0.0, 0.0, 0.61751, 0.0, 0.0);
    setMode(m, 40, 3420.6, 2087.0, 0.0, 0.0, 0.64625, 0.0, 0.0);
    setMode(m, 41, 3670.9, 1483.0, 0.0, 0.0, 0.3, 0.0, 0.0);
    setMode(m, 42, 3798.4, 1484.0, 0.0, 0.0, 0.89873, 0.0, 0.0);
    setMode(m, 43, 3942.7, 1480.0, 0.0, 0.0, 0.41275, 0.0, 0.0);
    setMode(m, 44, 4001.9, 759.0, 0.0, 0.0, 1.0976, 0.0, 0.0);
    setMode(m, 45, 4407.8, 332.0, 0.0, 0.0, 0.63805, 0.0, 0.0);
    setMode(m, 46, 4975.5, 623.0, 0.0, 0.0, 1.1334, 0.0, 0.0);
    setMode(m, 47, 5176.7, 635.0, 0.0, 0.0, 0.35148, 0.0, 0.0);
    setMode(m, 48, 5339.3, 565.0, 0.0, 0.0, 0.96959, 0.0, 0.0);
    setMode(m, 49, 5434.4, 682.0, 0.0, 0.0, 1.9052, 0.0, 0.0);
    setMode(m, 50, 931.83, 350.0, 0.0, 0.0, 3.0, 0.0, 0.54151);
    setMode(m, 51, 1857.3, 193.18, 0.0, 0.0, 0.40428, 0.0, 0.67447);
    setMode(m, 52, 6238.6, 855.0, 0.0, 0.0, 1.0584, 0.0, 0.0);
    setMode(m, 53, 1356.5, 334.01, 0.0, 0.0, 2.1565, 0.0, 0.20263);
    setMode(m, 54, 7590.3, 426.0, 0.0, 0.0, 2.8445, 0.0, 0.0);
    setMode(m, 55, 2534.7, 106.78, 0.0, 0.0, 0.42732, 0.0, 0.20251);
    setMode(m, 56, 879.2, 105.17, 0.0, 0.0, 0.36347, 0.0, 0.26785);
    setMode(m, 57, 1306.5, 140.57, 0.0, 0.0, 1.4548, 0.0, 1.4137);
    setMode(m, 58, 8422.1, 363.0, 0.0, 0.0, 0.77256, 0.0, 0.0);
    setMode(m, 59, 8583.1, 471.0, 0.0, 0.0, 0.6657, 0.0, 0.0);
    setMode(m, 60, 8677.0, 558.0, 0.0, 0.0, 1.0613, 0.0, 0.0);
    setMode(m, 61, 8817.5, 266.0, 0.0, 0.0, 0.99125, 0.0, 0.0);
    setMode(m, 62, 8981.1, 345.0, 0.0, 0.0, 0.96673, 0.0, 0.0);
    setMode(m, 63, 9115.6, 236.0, 0.0, 0.0, 1.6731, 0.0, 0.0);
    setTurn(m, 0, 1.8473);
    setTurn(m, 1, 1.7993);
    setTurn(m, 2, 1.6443);
    setTurn(m, 3, 2.0075);
    setTurn(m, 4, -1.3825);
    setTurn(m, 5, -1.3818);
    setTurn(m, 6, 1.1448);
    setTurn(m, 7, 1.1851);
    setTurn(m, 8, -0.17614);
    setTurn(m, 9, -1.0577);
    setTurn(m, 10, 2.2);
    setTurn(m, 11, 2.2);
    setTurn(m, 12, 1.9142);
    setTurn(m, 13, -0.23801);
    setTurn(m, 14, 2.009);
    setTurn(m, 15, -1.9009);
    setTurn(m, 16, -0.80456);
    setTurn(m, 17, -0.84416);
    setTurn(m, 18, 0.97011);
    setTurn(m, 19, -0.80563);
    setTurn(m, 20, -2.2);
    setTurn(m, 21, 0.67965);
    setTurn(m, 22, 1.7492);
    setTurn(m, 23, 1.0095);
    setTurn(m, 24, 2.0734);
    setTurn(m, 25, -1.8943);
    setTurn(m, 26, -1.9619);
    setTurn(m, 27, 1.0947);
    setTurn(m, 28, -0.069568);
    setTurn(m, 29, -2.102);
    setTurn(m, 30, -0.94757);
    setTurn(m, 31, -0.83563);
    setTurn(m, 32, -1.1629);
    setTurn(m, 33, -0.23737);
    setTurn(m, 34, 1.7823);
    setTurn(m, 35, 0.6408);
    setTurn(m, 36, 1.9535);
    setTurn(m, 37, 0.59412);
    setTurn(m, 38, -0.35465);
    setTurn(m, 39, 0.78084);
    setTurn(m, 40, -0.67641);
    setTurn(m, 41, 2.187);
    setTurn(m, 42, 1.4867);
    setTurn(m, 43, -1.3818);
    setTurn(m, 44, 2.2);
    setTurn(m, 45, -1.6794);
    setTurn(m, 46, 0.43238);
    setTurn(m, 47, 0.50419);
    setTurn(m, 48, 1.8088);
    setTurn(m, 49, -0.016722);
    setTurn(m, 50, -2.2);
    setTurn(m, 51, 0.19244);
    setTurn(m, 52, 1.1129);
    setTurn(m, 53, 2.2);
    setTurn(m, 54, -0.021454);
    setTurn(m, 55, -2.2);
    setTurn(m, 56, 2.2);
    setTurn(m, 57, -1.7926);
    setTurn(m, 58, 0.46417);
    setTurn(m, 59, -0.26718);
    setTurn(m, 60, 1.4946);
    setTurn(m, 61, -0.54233);
    setTurn(m, 62, -0.76996);
    setTurn(m, 63, -0.011459);
    setBand(m, 0, 1, 330.0, 3.8727, 19.104, 2173.7);
    setBand(m, 1, 1, 416.12, 3.8727, 21.159, 3187.7);
    setBand(m, 2, 1, 524.71, 3.8727, 18.204, 3525.6);
    setBand(m, 3, 1, 661.64, 3.8727, 16.092, 2083.4);
    setBand(m, 4, 1, 834.3, 3.8727, 6.1841, 1942.7);
    setBand(m, 5, 1, 1052.0, 3.8727, 2.2645, 1348.3);
    setBand(m, 6, 1, 1326.6, 3.8727, 14.72, 1354.3);
    setBand(m, 7, 1, 1672.7, 3.8727, 0.71711, 997.88);
    setBand(m, 8, 1, 2109.3, 3.8727, 5.0856, 1224.5);
    setBand(m, 9, 1, 2659.7, 3.8727, 29.66, 1549.3);
    setBand(m, 10, 2, 3353.8, 3.8727, 11.374, 660.91);
    setBand(m, 11, 2, 4229.0, 3.8727, 97.672, 1887.0);
    setBand(m, 12, 2, 5332.6, 3.8727, 80.413, 710.33);
    setBand(m, 13, 2, 6724.2, 3.8727, 50.362, 651.23);
    setBand(m, 14, 2, 8479.0, 3.8727, 56.591, 1141.7);
    setBand(m, 15, 2, 10692.0, 3.8727, 143.24, 1170.0);
    setBand(m, 16, 2, 13482.0, 3.8727, 31.524, 408.45);
    setBand(m, 17, 2, 17000.0, 3.8727, 3.1949, 2371.1);
}

void fittedStroke22(Kit& k) {
    Recipe& r = k.recipe[22];
    setRecipe(r, 8, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 46.0, -11.793, -12.0, 0.1097, 0.0, 40.0, 19.22, 9.1731);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 183.35);
        setBloom(l, 2, 0.0, 0.0);
        setStrike(l, -81.367, 0.25444, 18.207, 8.9138, 5.3805);
        setHard(l, -11.203, -46.401, 267.49, 4.1965);
        l.mode = {-39.629, -54.012, -33.342, -25.998, -29.454, -49.156, -34.46,  -46.087,
                  -51.294, -44.511, -49.033, -39.263, -80.707, -74.852, -58.973, -46.141,
                  -34.874, -42.412, -41.801, -44.1,   -24.121, -45.716, -66.191, -36.925,
                  -33.331, -41.393, -39.891, -34.521, -41.702, -40.796, -63.725, -61.799,
                  -91.121, -74.588, -29.925, -35.19,  -28.559, -29.805, -65.706, -39.957,
                  -53.517, -30.157, -42.578, -52.406, -41.138, -29.327, -42.647, -27.177,
                  -42.977, -46.569, -120.0,  -120.0,  -40.381, -120.0,  -27.729, -120.0,
                  -120.0,  -120.0,  -19.554, -36.061, -34.41,  -29.907, -15.306, -34.171};
        l.fast = {-14.646, -15.267, -15.039, -28.475, -31.856, 11.26,   -27.482, 7.3555,
                  -88.2,   -7.7959, -7.6726, -26.154, -17.851, -5.4901, -6.9407, -8.0188,
                  -2.6331, 8.2002,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -109.05, -19.27, -120.0, -120.0, -120.0, -120.0};
        l.ring = {-26.108, -2.4038, -15.509, -3.4589, -36.498, -112.86, -32.967, -102.08,
                  -12.384, -33.808, -41.427, -19.045, -32.948, -15.876, 6.0158,  12.132,
                  -120.0,  -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 109.0, -11.919, -12.0, 0.069706, 0.0, 40.0, 14.216, 8.327);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 220.5);
        setBloom(l, 2, 0.0, 365.13);
        setStrike(l, -25.972, 0.18067, 8.2569, 1.9088, 3.5813);
        setHard(l, -12.477, -53.473, 108.98, 4.9188);
        l.mode = {-28.469, -72.611, -35.233, -25.165, -48.52,  -26.148, -29.633, -43.721,
                  -51.869, -40.563, -47.872, -34.606, -41.829, -82.9,   -52.213, -37.519,
                  -37.812, -56.781, -59.649, -55.575, -25.409, -43.345, -46.251, -44.717,
                  -39.041, -39.111, -31.425, -35.858, -43.599, -54.82,  -42.127, -34.33,
                  -37.447, -41.089, -78.217, -34.29,  -31.35,  -23.989, -26.128, -38.034,
                  -45.644, -50.526, -42.487, -50.596, -42.229, -38.284, -48.946, -40.265,
                  -50.616, -55.203, -120.0,  -120.0,  -35.228, -120.0,  -29.994, -120.0,
                  -120.0,  -120.0,  -33.636, -37.481, -24.1,   -21.486, -31.096, -31.664};
        l.fast = {-22.627, -29.021, -1.5195, -8.1967, -11.214, -4.5856, -24.788, 9.3681,
                  -7.4316, -5.3361, -8.9225, -39.136, -17.906, -3.9372, -8.889,  -6.1445,
                  1.253,   8.7977,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -40.772, -24.134, -120.0, -120.0, -120.0, -120.0};
        l.ring = {-2.7074, -7.0525, -65.119, -4.242,  -33.429, -77.0,   -17.091, -107.15,
                  -2.9979, -89.212, -7.2671, -7.9264, -11.881, -7.4112, 7.7213,  11.839,
                  -20.3,   -6.3597, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedStroke23(Kit& k) {
    Recipe& r = k.recipe[23];
    setRecipe(r, 8, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -7.7762, -12.0, 0.1097, 0.0, 40.0, 16.691, 7.8003);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 233.41);
        setStrike(l, -56.317, 0.083078, 0.91987, 7.7402, 67.401);
        setHard(l, -16.511, -53.993, 36.135, 4.0117);
        l.mode = {-40.47,  -91.142, -50.728, -36.237, -54.413, -41.564, -38.865, -43.786,
                  -45.555, -42.644, -26.401, -23.241, -28.863, -40.109, -35.827, -48.998,
                  -52.541, -51.138, -42.513, -85.455, -18.688, -48.706, -41.611, -25.396,
                  -38.479, -36.076, -86.484, -32.914, -35.731, -41.799, -35.956, -35.475,
                  -68.595, -56.695, -113.55, -32.594, -34.336, -38.77,  -56.117, -58.543,
                  -59.33,  -31.821, -41.06,  -61.162, -38.145, -44.125, -51.583, -34.79,
                  -23.982, -50.419, -43.294, -23.319, -53.378, -29.341, -27.925, -40.599,
                  -15.342, -22.296, -25.05,  -33.134, -51.919, -28.831, -37.986, -29.227};
        l.fast = {-36.661, 15.317,  -42.121, 2.1987,  -40.057, -16.064, -3.2877, 7.2317,
                  -41.542, -22.956, 5.2099,  -5.8468, 0.38076, -3.11,   -38.644, -25.072,
                  -19.859, -31.363, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -120.0,  -120.0,  -120.0, -120.0, -120.0, -120.0, -120.0, -120.0,
                  -51.902, -29.767, -120.0, -120.0, -120.0, -120.0};
        l.ring = {-47.752, -63.976, -7.9277, -89.899, -49.04,  -98.202, -17.768, -37.018,
                  -14.71,  -33.638, -9.2649, -20.514, -13.154, -50.365, -7.3468, -6.8203,
                  -29.433, -120.0,  -120.0,  -120.0,  -120.0,  -120.0};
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
    setPiece(m, 14, 18, 264.0, -19.674, 0.0, 1.5, 0.6, 3.0, 66.729, -40.0);
    setLid(m, 10764.0, 331.94);
    setPart(m, 0, 11.386, -0.77042, 0.62999, 55.667);
    setPart(m, 1, 7.404, -3.3818, -0.49728, 59.333);
    setPart(m, 2, -1.4911, 0.19243, 0.43738, 168.67);
    setMode(m, 0, 164.06, 1483.6, 0.0, 0.0, 0.9547, 0.0, 0.11897);
    setMode(m, 1, 272.46, 1196.9, 0.0, 0.0, -0.75136, 0.0, 0.69737);
    setMode(m, 2, 392.58, 1274.6, 0.0, 0.0, 0.050625, 0.0, 0.9089);
    setMode(m, 3, 410.16, 936.78, 0.0, 0.0, -1.9302, 0.0, 2.386);
    setMode(m, 4, 448.24, 1096.8, 0.0, 0.0, 0.97284, 0.0, 0.27256);
    setMode(m, 5, 474.61, 737.74, 0.0, 0.0, -0.070708, 0.0, 2.4853);
    setMode(m, 6, 559.57, 1018.2, 0.0, 0.0, 0.29201, 0.0, 2.2598);
    setMode(m, 7, 580.08, 1218.3, 0.0, 0.0, -1.539, 0.0, 1.881);
    setMode(m, 8, 626.95, 675.6, 0.0, 0.0, 1.7398, 0.0, 0.092372);
    setMode(m, 9, 650.39, 814.67, 0.0, 0.0, 1.9561, 0.0, 2.0028);
    setMode(m, 10, 670.9, 604.0, 0.0, 0.0, 0.55109, 0.0, 1.4999);
    setMode(m, 11, 750.0, 993.79, 0.0, 0.0, 0.76224, 0.0, 1.2463);
    setMode(m, 12, 829.1, 803.45, 0.0, 0.0, -1.661, 0.0, 2.3584);
    setMode(m, 13, 858.4, 1253.3, 0.0, 0.0, -1.7912, 0.0, 2.6775);
    setBand(m, 0, 1, 330.0, 3.8727, 72.494, 4505.8);
    setBand(m, 1, 1, 416.12, 3.8727, 651.92, 2173.4);
    setBand(m, 2, 1, 524.71, 3.8727, 84.182, 1030.6);
    setBand(m, 3, 1, 661.64, 3.8727, 48.784, 1638.2);
    setBand(m, 4, 1, 834.3, 3.8727, 179.74, 904.98);
    setBand(m, 5, 1, 1052.0, 3.8727, 149.0, 459.53);
    setBand(m, 6, 1, 1326.6, 3.8727, 141.25, 1206.8);
    setBand(m, 7, 1, 1672.7, 3.8727, 377.81, 1344.0);
    setBand(m, 8, 1, 2109.3, 3.8727, 950.77, 1358.4);
    setBand(m, 9, 1, 2659.7, 3.8727, 837.88, 1197.0);
    setBand(m, 10, 2, 3353.8, 3.8727, 660.76, 952.02);
    setBand(m, 11, 2, 4229.0, 3.8727, 469.15, 791.73);
    setBand(m, 12, 2, 5332.6, 3.8727, 3.205, 655.29);
    setBand(m, 13, 2, 6724.2, 3.8727, 357.69, 510.98);
    setBand(m, 14, 2, 8479.0, 3.8727, 312.7, 846.15);
    setBand(m, 15, 2, 10692.0, 3.8727, 164.22, 377.45);
    setBand(m, 16, 2, 13482.0, 3.8727, 57.166, 82.031);
    setBand(m, 17, 2, 17000.0, 3.8727, 20.553, 29.666);
}

void fittedStroke27(Kit& k) {
    Recipe& r = k.recipe[27];
    setRecipe(r, 10, 2, 0, 0.95);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -4.7489, -19.0, 1.3293, 0.0, 40.0, 0.68224, 38.758);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 87.919);
        setBloom(l, 2, 0.0, 195.95);
        l.mode = {-46.861, -36.454, -21.345, -20.428, -47.219, -19.101, -52.613,
                  -42.469, -53.708, -25.341, -68.41,  -60.367, -69.725, -36.979};
        l.fast = {-4.9109, 10.524,  -103.81, -10.323,  -97.608, -89.851, -104.05, -28.681,
                  -106.15, -13.84,  -12.681, -0.95631, -10.999, -9.5418, -13.247, -8.1697,
                  -22.242, -22.185, -120.0,  -120.0,   -120.0,  -120.0};
        l.slow = {-28.903, 3.6684,  -4.9234, -46.488, -101.79, -109.61, -18.181, -12.274,
                  -11.556, -8.6553, -10.996, -18.792, -110.86, -42.858, -102.03, -104.4,
                  -118.93, -107.56, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -6.5637, -12.0, 0.33747, 0.0, 40.0, 1.7605, 116.08);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 2.9459, 597.64);
        setBloom(l, 2, 0.0, 222.94);
        l.mode = {-47.366, -53.64, -18.385, -25.718, -27.76,  -46.711, -63.562,
                  -45.202, -54.11, -31.921, -50.688, -64.982, -65.285, -70.412};
        l.fast = {-5.2207, 5.0583,  11.41,   5.2853,   -102.62, -99.37,  -8.9292, -18.971,
                  -103.12, -2.1322, -17.291, 0.022876, -109.72, -30.023, -7.1092, -20.036,
                  -13.289, -16.97,  -120.0,  -120.0,   -120.0,  -120.0};
        l.slow = {-32.253, -27.39,  -18.131, -23.444, -109.31,  -104.46, -19.52,  -26.644,
                  -21.709, -18.189, -14.889, -5.9929, -0.92995, -6.4194, -18.459, -15.912,
                  -103.89, -113.71, -120.0,  -120.0,  -120.0,   -120.0};
    }
}

void fittedPiece11(Kit& k) {
    Model& m = k.model[11];
    setPiece(m, 14, 18, 264.0, 31.013, -0.408, 1.5, 0.6, 3.0, 93.875, -40.0);
    setLid(m, 10955.0, 181.52);
    setPart(m, 0, -12.335, 1.5357, 0.37995, 18.333);
    setPart(m, 1, -4.3858, 12.923, 0.45588, 47.0);
    setPart(m, 2, 3.7582, 6.5608, -0.54972, 96.0);
    setMode(m, 0, 249.02, 2359.3, 0.0, 0.0, 1.2447, 0.0, 0.9749);
    setMode(m, 1, 298.83, 398.27, 0.0, 0.0, -1.6733, 0.0, 1.2207);
    setMode(m, 2, 342.77, 686.94, 0.0, 0.0, 0.69924, 0.0, 1.3887);
    setMode(m, 3, 360.35, 957.01, 0.0, 0.0, -1.0509, 0.0, 0.58521);
    setMode(m, 4, 392.58, 521.1, 0.0, 0.0, -1.7943, 0.0, 1.7294);
    setMode(m, 5, 416.02, 935.4, 0.0, 0.0, 0.47641, 0.0, 0.33672);
    setMode(m, 6, 439.45, 541.5, 0.0, 0.0, 0.33308, 0.0, 1.2342);
    setMode(m, 7, 477.54, 463.61, 0.0, 0.0, 0.0059402, 0.0, 0.65828);
    setMode(m, 8, 521.48, 793.96, 0.0, 0.0, -1.4574, 0.0, 2.3192);
    setMode(m, 9, 553.71, 1468.9, 0.0, 0.0, 0.37741, 0.0, 0.88813);
    setMode(m, 10, 571.29, 779.14, 0.0, 0.0, -0.91157, 0.0, 2.0223);
    setMode(m, 11, 714.84, 3363.0, 0.0, 0.0, -1.6328, 0.0, 1.0203);
    setMode(m, 12, 761.72, 1522.5, 0.0, 0.0, 0.97596, 0.0, 1.3493);
    setMode(m, 13, 834.96, 1098.4, 0.0, 0.0, -1.0768, 0.0, 1.822);
    setBand(m, 0, 1, 330.0, 3.8727, 594.35, 3401.5);
    setBand(m, 1, 1, 416.12, 3.8727, 353.85, 1878.0);
    setBand(m, 2, 1, 524.71, 3.8727, 37.511, 909.37);
    setBand(m, 3, 1, 661.64, 3.8727, 981.46, 1412.7);
    setBand(m, 4, 1, 834.3, 3.8727, 1546.8, 2209.8);
    setBand(m, 5, 1, 1052.0, 3.8727, 332.14, 1173.5);
    setBand(m, 6, 1, 1326.6, 3.8727, 498.52, 1806.1);
    setBand(m, 7, 1, 1672.7, 3.8727, 451.42, 1498.3);
    setBand(m, 8, 1, 2109.3, 3.8727, 753.16, 1089.7);
    setBand(m, 9, 1, 2659.7, 3.8727, 665.18, 976.6);
    setBand(m, 10, 2, 3353.8, 3.8727, 493.68, 1382.6);
    setBand(m, 11, 2, 4229.0, 3.8727, 557.51, 915.6);
    setBand(m, 12, 2, 5332.6, 3.8727, 64.014, 701.34);
    setBand(m, 13, 2, 6724.2, 3.8727, 43.655, 83.427);
    setBand(m, 14, 2, 8479.0, 3.8727, 460.35, 657.64);
    setBand(m, 15, 2, 10692.0, 3.8727, 89.769, 134.19);
    setBand(m, 16, 2, 13482.0, 3.8727, 57.533, 591.13);
    setBand(m, 17, 2, 17000.0, 3.8727, 19.403, 370.22);
}

void fittedStroke28(Kit& k) {
    Recipe& r = k.recipe[28];
    setRecipe(r, 11, 2, 0, 0.95);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -2.987, -18.0, 2.0117, 0.0, 40.0, 6.8837, 5.9888);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 1.5581, 213.55);
        setBloom(l, 2, 2.6564, 210.64);
        l.mode = {-66.029, -22.522, -40.616, -18.653, -29.678, -24.256, -22.924,
                  -29.151, -31.607, -28.822, -29.5,   -51.028, -50.379, -28.782};
        l.fast = {-4.551,  9.6108,  -52.46,  -77.904, -108.53, -15.549, -14.574, -17.569,
                  -115.49, -11.708, -99.673, -2.6795, 0.81079, -64.076, -13.841, -3.1832,
                  -15.061, -12.687, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-7.7205, -5.0843, -7.5531, -22.073, -31.247, -11.386, -10.539, -9.762,
                  -105.31, -8.9462, -10.665, -9.6916, -5.6706, -102.14, -99.908, -106.62,
                  -75.145, -48.715, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -3.8986, -17.0, 0.39121, 0.0, 40.0, 12.958, 116.72);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 3.7649, 47.76);
        setBloom(l, 2, 0.0, 216.62);
        l.mode = {-64.062, -16.473, -26.85, -21.06,  -31.114, -15.627, -34.116,
                  -34.101, -44.552, -52.86, -52.305, -59.868, -71.217, -27.472};
        l.fast = {3.3893,  8.3917,  1.5572,  -35.995, -108.79, -109.66, -15.523, -11.707,
                  -103.91, -10.516, -2.9109, 0.40527, -9.4656, -11.91,  -7.5862, -4.3883,
                  -13.32,  -3.4788, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-24.056, -13.654, -9.7768, -36.525, -37.189, -22.112, -13.759, -14.766,
                  -104.93, -11.131, -13.259, 2.1029,  3.7555,  -109.28, -9.227,  -108.59,
                  -30.586, -28.616, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece12(Kit& k) {
    Model& m = k.model[12];
    setPiece(m, 14, 18, 264.0, 42.507, -0.739, 0.846, 0.6, 3.0, 80.0, -40.0);
    setLid(m, 19171.0, 2410.1);
    setPart(m, 0, -4.6311, -6.0185, -0.44325, 28.333);
    setPart(m, 1, 1.3452, 8.1661, -0.11022, 50.0);
    setPart(m, 2, 5.839, 4.0032, 0.19881, 143.33);
    setMode(m, 0, 164.06, 804.06, 0.0, 0.0, 1.8148, 0.0, 0.68778);
    setMode(m, 1, 260.74, 1023.2, 0.0, 0.0, -1.8961, 0.0, 2.3917);
    setMode(m, 2, 336.91, 626.25, 0.0, 0.0, 1.687, 0.0, 0.86348);
    setMode(m, 3, 360.35, 637.26, 0.0, 0.0, -1.2803, 0.0, 1.1614);
    setMode(m, 4, 380.86, 877.02, 0.0, 0.0, 1.7422, 0.0, 1.635);
    setMode(m, 5, 395.51, 769.04, 0.0, 0.0, -0.74468, 0.0, 2.0672);
    setMode(m, 6, 410.16, 193.29, 0.0, 0.0, -0.14172, 0.0, 0.51319);
    setMode(m, 7, 430.66, 398.94, 0.0, 0.0, -0.23831, 0.0, 1.8956);
    setMode(m, 8, 459.96, 1573.8, 0.0, 0.0, 0.20615, 0.0, 0.93358);
    setMode(m, 9, 512.7, 594.3, 0.0, 0.0, -1.6203, 0.0, 1.0331);
    setMode(m, 10, 536.13, 934.17, 0.0, 0.0, -1.1154, 0.0, 1.0953);
    setMode(m, 11, 723.63, 898.51, 0.0, 0.0, -1.5152, 0.0, 0.66546);
    setMode(m, 12, 764.65, 585.15, 0.0, 0.0, 0.63984, 0.0, 1.7581);
    setMode(m, 13, 870.12, 431.01, 0.0, 0.0, 0.2969, 0.0, 0.79804);
    setBand(m, 0, 1, 330.0, 3.8727, 59.272, 1299.9);
    setBand(m, 1, 1, 416.12, 3.8727, 59.83, 489.31);
    setBand(m, 2, 1, 524.71, 3.8727, 95.305, 136.22);
    setBand(m, 3, 1, 661.64, 3.8727, 79.385, 113.47);
    setBand(m, 4, 1, 834.3, 3.8727, 42.975, 63.965);
    setBand(m, 5, 1, 1052.0, 3.8727, 59.623, 862.45);
    setBand(m, 6, 1, 1326.6, 3.8727, 103.95, 1626.7);
    setBand(m, 7, 1, 1672.7, 3.8727, 158.17, 696.45);
    setBand(m, 8, 1, 2109.3, 3.8727, 2.5975, 133.52);
    setBand(m, 9, 1, 2659.7, 3.8727, 216.74, 659.24);
    setBand(m, 10, 2, 3353.8, 3.8727, 165.84, 714.59);
    setBand(m, 11, 2, 4229.0, 3.8727, 184.69, 485.58);
    setBand(m, 12, 2, 5332.6, 3.8727, 188.44, 271.64);
    setBand(m, 13, 2, 6724.2, 3.8727, 11.604, 16.577);
    setBand(m, 14, 2, 8479.0, 3.8727, 201.16, 287.37);
    setBand(m, 15, 2, 10692.0, 3.8727, 166.33, 237.61);
    setBand(m, 16, 2, 13482.0, 3.8727, 152.36, 217.65);
    setBand(m, 17, 2, 17000.0, 3.8727, 127.22, 181.75);
}

void fittedStroke29(Kit& k) {
    Recipe& r = k.recipe[29];
    setRecipe(r, 12, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -2.3576, -17.0, 0.13435, 0.0, 40.0, 36.195, 13.631);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 30.568);
        setBloom(l, 2, 13.296, 115.37);
        l.mode = {-48.955, -43.156, -35.022, -39.633, -40.531, -28.472, -49.692,
                  -35.178, -39.935, -25.379, -42.404, -31.616, -49.607, -28.345};
        l.fast = {0.16536, -1.4816, 1.0233,  -7.9153,  2.755,   -6.8632, -1.645,  -11.581,
                  -8.941,  -13.776, -3.3336, -0.75062, -10.273, -37.67,  -10.579, -14.076,
                  -20.209, -18.572, -120.0,  -120.0,   -120.0,  -120.0};
        l.slow = {-16.905, -4.391,  -4.204,  -1.847, -5.1575,  -6.7552, -20.211, -10.14,
                  -18.99,  -6.2765, -7.7056, -4.993, -0.51777, 3.7654,  -5.7306, -16.341,
                  -17.414, -11.462, -120.0,  -120.0, -120.0,   -120.0};
    }
}

void fittedPiece13(Kit& k) {
    Model& m = k.model[13];
    setPiece(m, 14, 18, 264.0, 12.703, -1.775, 0.044, 0.6, 3.0, 100.48, -40.0);
    setLid(m, 4518.8, 2639.0);
    setPart(m, 0, -5.6445, -10.621, 0.83046, 25.333);
    setPart(m, 1, 1.2019, 6.2079, -0.080042, 50.333);
    setPart(m, 2, 0.77913, 3.54, -0.027511, 167.0);
    setMode(m, 0, 216.8, 452.01, 0.0, 0.0, 1.9075, 0.0, 1.1737);
    setMode(m, 1, 246.09, 1190.2, 0.0, 0.0, -1.547, 0.0, 0.39779);
    setMode(m, 2, 260.74, 1420.0, 0.0, 0.0, -1.7061, 0.0, 0.76057);
    setMode(m, 3, 345.7, 638.19, 0.0, 0.0, 1.9997, 0.0, 2.5776);
    setMode(m, 4, 416.02, 1357.3, 0.0, 0.0, -0.30913, 0.0, 1.3465);
    setMode(m, 5, 430.66, 1386.6, 0.0, 0.0, -1.3262, 0.0, 1.1438);
    setMode(m, 6, 459.96, 5339.6, 0.0, 0.0, 0.19097, 0.0, 1.6914);
    setMode(m, 7, 498.05, 643.45, 0.0, 0.0, -0.28661, 0.0, 2.1478);
    setMode(m, 8, 521.48, 412.94, 0.0, 0.0, 1.2224, 0.0, 0.56186);
    setMode(m, 9, 556.64, 783.3, 0.0, 0.0, -1.5689, 0.0, 2.6592);
    setMode(m, 10, 583.01, 1331.3, 0.0, 0.0, 0.24391, 0.0, 1.8566);
    setMode(m, 11, 785.16, 277.51, 0.0, 0.0, 1.9937, 0.0, 1.317);
    setMode(m, 12, 855.47, 1940.3, 0.0, 0.0, 1.8708, 0.0, 1.7248);
    setMode(m, 13, 887.7, 600.38, 0.0, 0.0, 0.87746, 0.0, 0.17784);
    setBand(m, 0, 1, 330.0, 3.8727, 1225.1, 8999.9);
    setBand(m, 1, 1, 416.12, 3.8727, 48.493, 2091.1);
    setBand(m, 2, 1, 524.71, 3.8727, 7.8617, 27.241);
    setBand(m, 3, 1, 661.64, 3.8727, 0.8264, 4009.6);
    setBand(m, 4, 1, 834.3, 3.8727, 15.537, 2294.7);
    setBand(m, 5, 1, 1052.0, 3.8727, 308.11, 1251.9);
    setBand(m, 6, 1, 1326.6, 3.8727, 87.945, 752.29);
    setBand(m, 7, 1, 1672.7, 3.8727, 275.78, 1417.5);
    setBand(m, 8, 1, 2109.3, 3.8727, 148.05, 882.68);
    setBand(m, 9, 1, 2659.7, 3.8727, 268.32, 617.2);
    setBand(m, 10, 2, 3353.8, 3.8727, 331.25, 546.99);
    setBand(m, 11, 2, 4229.0, 3.8727, 356.55, 509.37);
    setBand(m, 12, 2, 5332.6, 3.8727, 153.42, 219.18);
    setBand(m, 13, 2, 6724.2, 3.8727, 142.64, 203.77);
    setBand(m, 14, 2, 8479.0, 3.8727, 194.22, 277.46);
    setBand(m, 15, 2, 10692.0, 3.8727, 2.1008, 3.0011);
    setBand(m, 16, 2, 13482.0, 3.8727, 0.40017, 11.835);
    setBand(m, 17, 2, 17000.0, 3.8727, 0.40093, 7.4014);
}

void fittedStroke30(Kit& k) {
    Recipe& r = k.recipe[30];
    setRecipe(r, 13, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -1.8203, -10.0, 0.37085, 0.0, 40.0, 10.137, 44.724);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 208.23);
        setBloom(l, 2, 1.0073, 146.5);
        l.mode = {-46.798, -43.404, -51.716, -45.319, -55.908, -34.933, -64.741,
                  -72.284, -59.908, -55.913, -61.952, -39.177, -63.437, -29.565};
        l.fast = {-33.819, -3.0824, 10.506,  20.39,   -102.58, -15.558, 0.23626, -17.905,
                  -8.5161, 0.26901, -8.7665, -1.9998, -13.784, -10.442, -11.732, 4.3972,
                  3.2121,  -3.077,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-38.037, -32.595, -10.399, -38.533, -37.454, -18.25, -14.684, -34.14,
                  -18.174, -16.382, -99.231, -100.77, -9.1294, -8.6,   -10.661, 11.259,
                  -103.17, -106.38, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece14(Kit& k) {
    Model& m = k.model[14];
    setPiece(m, 14, 18, 264.0, -15.371, 0.278, 0.031, 0.6, 3.0, 103.94, -40.0);
    setLid(m, 9853.6, 2384.9);
    setPart(m, 0, 5.3158, -5.9863, 0.62245, 39.333);
    setPart(m, 1, -0.87839, 7.06, -0.2292, 48.667);
    setPart(m, 2, -0.49622, 3.2788, -0.079338, 140.0);
    setMode(m, 0, 216.8, 670.72, 0.0, 0.0, 1.899, 0.0, 0.66589);
    setMode(m, 1, 237.31, 3482.0, 0.0, 0.0, -1.976, 0.0, 2.0477);
    setMode(m, 2, 404.3, 1773.0, 0.0, 0.0, -0.54425, 0.0, 2.7167);
    setMode(m, 3, 436.52, 3479.3, 0.0, 0.0, 1.5093, 0.0, 0.34676);
    setMode(m, 4, 471.68, 2013.5, 0.0, 0.0, 1.6087, 0.0, 2.657);
    setMode(m, 5, 568.36, 4184.4, 0.0, 0.0, 1.6469, 0.0, 2.4282);
    setMode(m, 6, 621.09, 1690.1, 0.0, 0.0, 0.56025, 0.0, 1.186);
    setMode(m, 7, 644.53, 481.85, 0.0, 0.0, 1.4463, 0.0, 1.6491);
    setMode(m, 8, 679.69, 355.21, 0.0, 0.0, 1.837, 0.0, 1.5802);
    setMode(m, 9, 720.7, 1397.3, 0.0, 0.0, 1.0983, 0.0, 1.1686);
    setMode(m, 10, 761.72, 620.53, 0.0, 0.0, 1.9996, 0.0, 0.076408);
    setMode(m, 11, 826.17, 736.43, 0.0, 0.0, 1.9997, 0.0, 1.902);
    setMode(m, 12, 855.47, 927.14, 0.0, 0.0, -0.036146, 0.0, 1.6595);
    setMode(m, 13, 884.77, 838.33, 0.0, 0.0, -0.8288, 0.0, 1.4536);
    setBand(m, 0, 1, 330.0, 3.8727, 0.40001, 3696.2);
    setBand(m, 1, 1, 416.12, 3.8727, 0.41207, 1600.7);
    setBand(m, 2, 1, 524.71, 3.8727, 0.49362, 44.515);
    setBand(m, 3, 1, 661.64, 3.8727, 21.957, 2764.3);
    setBand(m, 4, 1, 834.3, 3.8727, 31.967, 2073.6);
    setBand(m, 5, 1, 1052.0, 3.8727, 152.84, 954.97);
    setBand(m, 6, 1, 1326.6, 3.8727, 218.92, 1173.9);
    setBand(m, 7, 1, 1672.7, 3.8727, 274.09, 530.97);
    setBand(m, 8, 1, 2109.3, 3.8727, 368.12, 525.99);
    setBand(m, 9, 1, 2659.7, 3.8727, 424.47, 624.44);
    setBand(m, 10, 2, 3353.8, 3.8727, 440.38, 641.99);
    setBand(m, 11, 2, 4229.0, 3.8727, 159.53, 227.91);
    setBand(m, 12, 2, 5332.6, 3.8727, 280.83, 401.18);
    setBand(m, 13, 2, 6724.2, 3.8727, 293.94, 419.92);
    setBand(m, 14, 2, 8479.0, 3.8727, 217.97, 311.38);
    setBand(m, 15, 2, 10692.0, 3.8727, 250.33, 357.61);
    setBand(m, 16, 2, 13482.0, 3.8727, 70.347, 154.33);
    setBand(m, 17, 2, 17000.0, 3.8727, 49.459, 70.706);
}

void fittedStroke31(Kit& k) {
    Recipe& r = k.recipe[31];
    setRecipe(r, 14, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 64.0, -1.7931, -8.0, 1.6937, 0.0, 40.0, 46.432, 14.72);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 151.72);
        setBloom(l, 2, 0.0, 157.14);
        l.mode = {-51.489, -57.32,  -64.237, -57.955, -75.874, -57.398, -61.482,
                  -53.0,   -71.258, -37.71,  -21.412, -17.084, -59.021, -66.677};
        l.fast = {20.634,  26.995,  20.826,  8.1527,  0.89909, -1.2757, -4.7028, -100.73,
                  -19.949, -20.184, -10.108, -13.176, -20.135, -102.63, -21.064, -18.466,
                  -15.681, -19.573, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-38.89,  -41.616, -105.79, -32.497, -26.674, -15.178, -21.183, -109.03,
                  -112.71, -44.552, -89.531, -15.063, -20.305, -20.673, -18.484, -28.724,
                  -28.784, -103.85, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece15(Kit& k) {
    Model& m = k.model[15];
    setPiece(m, 14, 18, 264.0, -47.655, 0.947, 0.043, 0.6, 3.0, 80.0, -40.0);
    setLid(m, 15250.0, 2009.1);
    setPart(m, 0, 9.4251, 23.451, 0.30473, 28.333);
    setPart(m, 1, -4.3723, 4.1812, 0.18705, 50.0);
    setPart(m, 2, -8.4167, -1.8776, 0.34281, 143.33);
    setMode(m, 0, 169.92, 1163.4, 0.0, 0.0, -0.33552, 0.0, 1.1717);
    setMode(m, 1, 281.25, 702.09, 0.0, 0.0, -0.81077, 0.0, 2.5585);
    setMode(m, 2, 322.27, 1074.0, 0.0, 0.0, 1.25, 0.0, 1.085);
    setMode(m, 3, 339.84, 3432.2, 0.0, 0.0, -1.9197, 0.0, 0.96964);
    setMode(m, 4, 386.72, 1556.3, 0.0, 0.0, 0.053285, 0.0, 0.68045);
    setMode(m, 5, 421.88, 916.63, 0.0, 0.0, -1.9851, 0.0, 1.1009);
    setMode(m, 6, 615.23, 310.52, 0.0, 0.0, -1.6008, 0.0, 2.1093);
    setMode(m, 7, 641.6, 292.71, 0.0, 0.0, -0.84182, 0.0, 0.57696);
    setMode(m, 8, 662.11, 1616.3, 0.0, 0.0, -0.34232, 0.0, 2.0642);
    setMode(m, 9, 685.55, 110.1, 0.0, 0.0, -0.75327, 0.0, 2.9344);
    setMode(m, 10, 732.42, 1189.7, 0.0, 0.0, -1.1224, 0.0, 0.37571);
    setMode(m, 11, 782.23, 123.62, 0.0, 0.0, -1.7017, 0.0, 0.23703);
    setMode(m, 12, 811.52, 427.16, 0.0, 0.0, 1.34, 0.0, 2.2061);
    setMode(m, 13, 873.05, 1408.7, 0.0, 0.0, -1.9835, 0.0, 0.94333);
    setBand(m, 0, 1, 330.0, 3.8727, 39.506, 1892.4);
    setBand(m, 1, 1, 416.12, 3.8727, 38.065, 535.81);
    setBand(m, 2, 1, 524.71, 3.8727, 10.362, 2104.4);
    setBand(m, 3, 1, 661.64, 3.8727, 50.132, 74.845);
    setBand(m, 4, 1, 834.3, 3.8727, 0.51746, 3.5103);
    setBand(m, 5, 1, 1052.0, 3.8727, 264.54, 1141.3);
    setBand(m, 6, 1, 1326.6, 3.8727, 35.018, 202.64);
    setBand(m, 7, 1, 1672.7, 3.8727, 27.833, 47.549);
    setBand(m, 8, 1, 2109.3, 3.8727, 186.62, 266.6);
    setBand(m, 9, 1, 2659.7, 3.8727, 0.41565, 641.4);
    setBand(m, 10, 2, 3353.8, 3.8727, 231.6, 391.94);
    setBand(m, 11, 2, 4229.0, 3.8727, 187.62, 304.35);
    setBand(m, 12, 2, 5332.6, 3.8727, 136.62, 277.81);
    setBand(m, 13, 2, 6724.2, 3.8727, 161.88, 232.01);
    setBand(m, 14, 2, 8479.0, 3.8727, 113.35, 274.18);
    setBand(m, 15, 2, 10692.0, 3.8727, 126.4, 180.57);
    setBand(m, 16, 2, 13482.0, 3.8727, 0.40175, 161.21);
    setBand(m, 17, 2, 17000.0, 3.8727, 0.4235, 112.66);
}

void fittedStroke32(Kit& k) {
    Recipe& r = k.recipe[32];
    setRecipe(r, 15, 2, 0, 0.955);
    {
        Layer& l = r.layer[0];
        setLayer(l, 30.0, -5.4439, -27.0, 2.58, 0.0, 40.0, 32.832, 27.391);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 4.648, 107.39);
        setBloom(l, 2, 0.0, 204.09);
        l.mode = {-36.086, -39.993, -44.314, -73.98,  -65.29,  -27.404, -80.008,
                  -14.223, -76.498, -112.72, -59.514, -106.77, -115.25, -38.614};
        l.fast = {-105.95, -101.4,  -93.807, -96.696, 19.017,  14.875,  5.5623,  -87.229,
                  -109.11, -107.74, -21.548, -98.013, -7.5869, -29.947, -12.527, -12.221,
                  -80.712, -13.871, -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-16.326, -23.317, -109.81, -93.211, -90.787, -17.658, -16.994, -92.846,
                  -5.6669, -18.826, -1.4955, -108.39, -15.223, -8.0964, -13.15,  -23.602,
                  -113.73, -108.14, -120.0,  -120.0,  -120.0,  -120.0};
    }
    {
        Layer& l = r.layer[1];
        setLayer(l, 94.0, -4.4895, -15.0, 2.4623, 0.0, 40.0, 31.006, 95.669);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 7.8589, 32.019);
        l.mode = {-38.261, -86.019, -65.582, -82.511, -67.621, -26.968, -110.83,
                  -30.632, -61.839, -65.275, -90.861, -118.29, -83.783, -28.025};
        l.fast = {-24.118, -18.605, -101.67, -14.361, -91.941, 5.5571,  -0.16168, -97.313,
                  -111.19, -105.43, -12.67,  -119.12, -23.573, -23.903, -9.7802,  -15.854,
                  3.5088,  1.3274,  -120.0,  -120.0,  -120.0,  -120.0};
        l.slow = {-108.74, -106.21, -106.73, -109.36, -15.513, -39.929, -1.6774, -91.011,
                  -12.113, -26.229, -10.562, -108.51, -20.17,  -4.7117, -4.8894, -0.58638,
                  -108.3,  -21.294, -120.0,  -120.0,  -120.0,  -120.0};
    }
}

void fittedPiece16(Kit& k) {
    Model& m = k.model[16];
    setPiece(m, 14, 14, 480.0, 42.264, 0.0, 0.0, 0.0, 3.0, 80.0, -40.0);
    setLid(m, 7982.8, 806.76);
    setPart(m, 0, -9.3853, 3.399, 0.37726, 28.333);
    setPart(m, 1, 15.996, 0.73926, -0.70265, 50.0);
    setPart(m, 2, -1.5006, -2.9107, 0.11776, 143.33);
    setMode(m, 0, 345.7, 5556.5, -0.57091, 0.0, -1.735, 0.0, 0.70151);
    setMode(m, 1, 530.27, 3576.6, 2.238, 0.0, 0.93943, 0.0, 1.5689);
    setMode(m, 2, 694.34, 1762.5, -1.1154, 0.0, -1.8044, 0.0, 1.5734);
    setMode(m, 3, 896.48, 3301.3, -1.4805, 0.0, -0.38554, 0.0, 0.19798);
    setMode(m, 4, 1060.5, 1979.2, 1.3461, 0.0, 0.90913, 0.0, 0.45738);
    setMode(m, 5, 1245.1, 617.19, 0.26357, 0.0, 1.0096, 0.0, 0.65088);
    setMode(m, 6, 1356.5, 3459.2, 2.5201, 0.0, 1.9884, 0.0, 0.46283);
    setMode(m, 7, 1429.7, 305.11, -2.331, 0.0, -0.28437, 0.0, 2.8557);
    setMode(m, 8, 1544.0, 346.24, 1.952, 0.0, -1.5893, 0.0, 1.1511);
    setMode(m, 9, 1590.8, 696.51, 2.8775, 0.0, 1.6722, 0.0, 1.6535);
    setMode(m, 10, 1798.8, 450.81, -0.55737, 0.0, 1.4488, 0.0, 0.6225);
    setMode(m, 11, 1886.7, 1348.7, 2.5713, 0.0, 0.77554, 0.0, 1.7825);
    setMode(m, 12, 1960.0, 520.22, -1.7119, 0.0, -0.67217, 0.0, 1.5351);
    setMode(m, 13, 7841.1, 265.78, 1.3069, 0.0, -0.084536, 0.0, 2.8383);
    setBand(m, 0, 1, 600.0, 3.5539, 0.40271, 2199.1);
    setBand(m, 1, 1, 772.4, 3.5539, 0.40223, 1885.6);
    setBand(m, 2, 1, 994.33, 3.5539, 1.1477, 293.59);
    setBand(m, 3, 1, 1280.0, 3.5539, 0.4, 7824.5);
    setBand(m, 4, 1, 1647.8, 3.5539, 58.524, 1480.3);
    setBand(m, 5, 1, 2121.3, 3.5539, 79.141, 573.47);
    setBand(m, 6, 1, 2730.8, 3.5539, 4.777, 10.819);
    setBand(m, 7, 2, 3515.4, 3.5539, 0.97758, 417.69);
    setBand(m, 8, 2, 4525.5, 3.5539, 0.45876, 414.8);
    setBand(m, 9, 2, 5825.9, 3.5539, 54.326, 379.68);
    setBand(m, 10, 2, 7499.8, 3.5539, 0.74802, 318.62);
    setBand(m, 11, 2, 9654.7, 3.5539, 12.978, 241.23);
    setBand(m, 12, 2, 12429.0, 3.5539, 29.393, 43.518);
    setBand(m, 13, 2, 16000.0, 3.5539, 9.3728, 14.502);
}

void fittedStroke33(Kit& k) {
    Recipe& r = k.recipe[33];
    setRecipe(r, 16, 1, 0, 0.93);
    {
        Layer& l = r.layer[0];
        setLayer(l, 94.0, -11.008, -15.0, 0.17444, 0.0, 40.0, 22.946, 4.8653);
        setBloom(l, 0, 0.0, 0.0);
        setBloom(l, 1, 0.0, 0.0);
        setBloom(l, 2, 0.0, 0.0);
        l.mode = {-56.354, -59.289, -50.139, -33.81,  -25.512, -66.403, -41.881,
                  -88.069, -42.485, -21.966, -8.9377, -49.075, -108.49, 13.379};
        l.fast = {14.001, 18.959,  22.806,  26.504,   6.5465,  -86.208, 11.849, -100.19,
                  2.0255, -6.3639, -95.023, -0.56218, -21.314, -22.996, -120.0, -120.0,
                  -120.0, -120.0,  -120.0,  -120.0,   -120.0,  -120.0};
        l.slow = {-29.475, -102.47, -13.613, -105.7, -8.0847, -98.829, -99.068, -108.18,
                  -75.369, -6.5785, -110.78, -12.7,  -110.18, -105.84, -120.0,  -120.0,
                  -120.0,  -120.0,  -120.0,  -120.0, -120.0,  -120.0};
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

// The plates' rings for a rate: each long enough for its longest line an
// octave down (`all`: for any plate, as the fitter needs).
void sizePlates(Engine& e, const Kit& k, double fs, bool all) {
    for (int p = 0; p < kPlates; ++p) {
        Plate& pl = e.plate[p];
        const double ms = all ? kPlateMost : min(k.model[kHat + p].plateMs, kPlateMost);
        pl.stride = 0;
        pl.mask = 0;
        if (ms <= 0.0) continue;
        int stride = 256;
        while (stride < 2.1 * wayLength(kWays - 1) * ms * 0.001 * fs + 16.0) stride *= 2;
        pl.ring.resize((2 * kWays + 1) * stride);
        pl.stride = stride;
        pl.mask = stride - 1;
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
        for (int j = 0; j < kModes; ++j)
            for (Drive& d : ob.ex[j]) {
                d.re = 0.0;
                d.im = 0.0;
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
        const double g = j < m.modes && l.mode[j] > -119.0 ? amp * dbToGain(l.mode[j] + bell) : 0.0;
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
            int i = 0;
            for (Drive& d : ob.ex[j]) {
                if (i >= n) break;
                const double p = e.pulse[i];
                d.re += gr * p;
                d.im += gi * p;
                ++i;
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
    for (int b = 0; b < m.bands; ++b) {
        if (ob.bandOn[b] == 0) continue;
        bool sounding = false;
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
                ob.slow[i] = 0.0;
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
    const int plate = plateOf(o);
    if (plate >= 0 && e.plate[plate].on && tickPlate(e, m, ob, e.plate[plate], o)) any = true;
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
            for (int j = 0; j < modes; ++j) {
                int i = 0;
                for (Drive& d : ob.ex[j]) {
                    if (i >= e.tick) break;
                    d.re = 0.0;
                    d.im = 0.0;
                    ++i;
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
        for (int j = 0; j < m.modes; ++j) {
            if (ob.modeOn[j] == 0 || ob.modeLive[j] == 0) continue;
            const double cr = ob.cr[j];
            const double ci = ob.ci[j];
            const double gl = ob.gl[j];
            const double gr = ob.gr[j];
            const double gq = ob.gq[j];
            double zr = ob.zr[j];
            double zi = ob.zi[j];
            int i = 0;
            if (gq != 0.0) {
                // A turned mode: the right channel hears it further round.
                if (ob.excited) {
                    auto& drive = ob.ex[j];
                    for (Frame& f : e.out) {
                        if (i >= n) break;
                        const Drive& d = drive[at + i];
                        const double re = zr * cr - zi * ci + d.re;
                        zi = zr * ci + zi * cr + d.im;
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
                auto& drive = ob.ex[j];
                for (Frame& f : e.out) {
                    if (i >= n) break;
                    const Drive& d = drive[at + i];
                    const double re = zr * cr - zi * ci + d.re;
                    zi = zr * ci + zi * cr + d.im;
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
    // Its plate.
    const int plate = plateOf(o);
    if (plate >= 0 && e.plate[plate].live) runPlate(e, ob, e.plate[plate], at, n);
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
