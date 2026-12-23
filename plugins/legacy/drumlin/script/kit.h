// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// What Drumlin's kit is made of: its pieces, how each is struck, and the
// functions the fitted data fills it with. Included in the script's namespace.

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

// The words kit_data.h is written in.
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
