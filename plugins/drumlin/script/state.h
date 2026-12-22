// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// What Drumlin's kit is doing: its pieces, strokes, sheets and room as they
// sound. Included after kit.h.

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
    int quiet = 1 << 20;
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
