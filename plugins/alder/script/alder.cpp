// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Alder, an electric piano: a 73-key stage tine piano synthesized from
// physics, with no samples. Each note is one decaying tine (plus its
// cantilever bell overtones and a low coupled mode) seen through a
// magnetic pickup, whose nonlinearity makes all of the tone: the bark of a
// hard bass strike, the h2-rich middle and the near-pure treble come from
// one displacement amplitude and one pole offset through one function.
//
// The numbers below are fits to measurements of a 1977 stage model (73
// keys, five velocity layers): decay rates per key, the displacement per
// velocity, the pickup's pole offset per key, the bell, low-mode and fixed
// harp resonances, the strike and the felt dampers, and the two stereo
// treatments that recording offers (a mid-side detuned double and a
// per-note autopan), reproduced exactly.
//
// A voice, per sample at the voice rate (the session's, or twice it with
// Oversampling at 2x):
//
//   y  = w(t) * d(t) * (A sin p1 + sum_b a_b sin p_b + a_s sin p_s)   displacement
//   y' = w(t) * d(t) * (A w1 cos p1 + ...)                             its velocity
//   e  = G * g(y - q) * y',   g(u) = -u / (1 + u^2)                     the pickup
//
// with w the hammer's contact, d the damper, A decaying at a rate that
// grows with A (hard strikes die faster at first), and G scaling each key
// to the same soft-strike fundamental. Fixed harp resonances and the strike
// noise are added after the pickup. The detuned double evaluates the same
// voice again with every frequency raised by a few cents into the side
// signal, high-passed at 798 Hz, so the sum of the two channels is the mono
// voice exactly. Then the stage preamp (two shelves and a drive, still at
// the voice rate), down to the session's rate when oversampled, a small
// room, and the volume.

constexpr int kVoices = 32;
constexpr int kTick = 16;       // frames between a voice's control updates
constexpr int kModes = 5;       // the tine, three bell modes, the low mode
constexpr int kLowKey = 28;     // E1, the first of the keys the editor shows
constexpr int kKeys = 73;       // E1 to E7
constexpr double kOut = 0.025;  // the soft strike's fundamental at the output
constexpr double kLn10Over20 = 0.11512925464970229;
constexpr double kSideGain = 0.704;  // the double's pass-band level (-3.05 dB)
constexpr double kSideHz = 798.0;
constexpr double kSideQ = 0.710;
constexpr double kLfoStart = -0.44156830862;  // -25.3 degrees: where the per-note sweep starts
constexpr double kSubIn = 0.2;   // the low mode's share seen by the pickup as displacement
constexpr double kBellIn = 0.3;  // the bell modes' share seen by the pickup (the rest is direct)
constexpr double kHammerScale = 0.25;  // overall hammer/mechanics level scaling (about -12 dB)

// A unit phasor turning by a fixed step: sine and cosine without a call
// per sample.
struct Phasor {
    double c = 1.0;
    double s = 0.0;
    double rc = 1.0;
    double rs = 0.0;

    void turn() {
        const double c2 = c * rc - s * rs;
        s = s * rc + c * rs;
        c = c2;
    }
    void setStep(double radians) {
        rc = cos(radians);
        rs = sin(radians);
    }
    // Back onto the unit circle (rounding drifts it by about 1e-16 a step).
    void tidy() {
        const double k = 1.5 - 0.5 * (c * c + s * s);
        c *= k;
        s *= k;
    }
    void start(double radians) {
        c = cos(radians);
        s = sin(radians);
    }
};

// One displacement component: its frequency as a ratio of the tine's, its
// amplitude (in pickup gaps) and per-sample decay, and its phasors for the
// voice and for the detuned double.
struct Mode {
    Phasor p;
    Phasor d;
    double ratio = 1.0;
    double amp = 0.0;
    double mul = 1.0;
    double nu = 1.0;       // its frequency over the key's nominal fundamental
    double stretch = 0.0;  // how much sharper it rings while the tine swings wide
    bool on = false;
};

// A damped sine after the pickup: the harp's thump and knock.
struct Ring {
    Phasor p;
    double amp = 0.0;
    double mul = 1.0;
    double hz = 0.0;
};

struct Voice {
    Array<Mode, kModes> mode;
    Ring thump;
    Ring knock;
    Phasor lfo;  // the per-note autopan's sweep
    bool active = false;
    bool released = false;
    bool choked = false;
    int key = 60;
    int tick = 0;
    int n = 0;            // samples (at the voice rate) since the strike
    int onsetN = 1;       // the hammer's contact, in those samples
    double q = 0.75;      // the pickup's pole offset, in gaps
    double gainG = 1.0;   // the pickup's per-key gain
    double aRef = 0.24;   // the softest strike's displacement
    double aL1 = 1.9;     // the hardest's
    double alpha0 = 3.0;  // the base decay, dB/s
    double kappa = 1.0;   // its growth with the swing
    double droop = 0.0;   // cents flat at the hardest strike's displacement
    double cents = 0.0;   // the key's tuning scatter
    double hzKey = 261.6;
    double damp = 1.0;
    double mulD = 1.0;
    double damper = 0.4;  // the felt's release, s
    double vel = 0.0;     // MIDI velocity, 1..127
    double level = 0.0;   // its output scale: the soft fundamental's level
    double gainV = 0.0;   // level with the note's volume expression
    double noiseAmp = 0.0;
    double noiseMul = 1.0;
    double noiseNorm = 1.0;
    double noiseRise = 0.0;
    double noiseRiseK = 1.0;
    double thudAmp = 0.0;
    double thudMul = 1.0;
    double thudRise = 0.0;
    double lastA = 0.0;  // what it last added to each bus, for a stolen voice's fade
    double lastB = 0.0;
    double lastS = 0.0;
    double shown = 0.0;  // its level, 0..1, for the editor's keys
};

struct Alder : Instrument {
    static constexpr Info info = {
        .name = "Alder",
        .id = "com.suppleaudio.alder",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Electric piano: synthesized vintage 73-key stage tine piano with nonlinear pickup "
            "bark, cantilever bell overtones, preamp EQ, mid-side stereo doubler, and stereo "
            "vibrato.",
        .features = {"synthesizer"},
        .voices = kVoices};

    // --- Voicing ------------------------------------------------------------------------

    Param bark = percent("Bark", 50, 0, 100)
                     .in("Voicing")
                     .help(
                         "How close the tines sit to their pickups: 50% is the measured stage "
                         "piano, lower rounder and sweeter, higher a deeper, growling bark.");
    Param bell = decibels("Bell", -18, 18, 0)
                     .in("Voicing")
                     .help(
                         "The level of the tines' inharmonic bell overtones, against their "
                         "measured voicing at 0 dB.");
    Param hammer = percent("Hammer", 100, 0, 200)
                       .in("Voicing")
                       .help(
                           "The strike's noise, the harp's thump and knock and the dampers' "
                           "thud on release, against the measured instrument at 100%.");
    Param decay = percent("Decay", 100, 30, 200)
                      .in("Voicing")
                      .help("How long the tines ring, against the measured sustain at 100%.");
    Param release = percent("Damper", 100, 40, 200)
                        .in("Voicing")
                        .help(
                            "How long the felt dampers take to silence a released key: 100% "
                            "is 0.5 s in the bass to 0.2 s in the treble.");
    Param age = percent("Age", 35, 0, 100)
                    .in("Voicing")
                    .help(
                        "Each key's own character: tuning, pickup, bell and decay scatter and "
                        "the bass's flat attack. 0% is uniform, 100% a road-worn instrument.");
    Param dynamics = percent("Dynamics", 25, 0, 100)
                         .in("Voicing")
                         .help(
                             "Extra loudness for harder playing on top of the pickup's own: "
                             "0% is the pickup alone, about 22 dB from soft to hard.");

    // --- Preamp -------------------------------------------------------------------------

    Param bass =
        decibels("Bass Boost", -12, 12, 0)
            .in("Preamp")
            .help("The stage preamp's low shelf at 160 Hz: warmth up, or a tighter low end.");
    Param treble =
        decibels("Treble", -12, 12, 0)
            .in("Preamp")
            .help("A high shelf at 2.2 kHz: bell brilliance up, or a darker, softer top.");
    Param drive = percent("Drive", 0, 0, 100)
                      .smoothed(30)
                      .in("Preamp")
                      .help(
                          "Preamp warmth and overdrive, level-matched for quiet playing: 0% is "
                          "the clean harp output.");
    Param volume = decibels("Volume", -48, 12, 0)
                       .smoothed(20)
                       .offAtMin()
                       .in("Preamp")
                       .help("The output level.");
    Param oversampling =
        choice("Oversampling", {"Off", "2x"}, 0)
            .keys({"off", "x2"})
            .in("Preamp")
            .restarts()
            .help(
                "Runs the tines, pickup and preamp at twice the session's rate for less aliasing "
                "on hard bark and drive.");

    // --- Stereo -------------------------------------------------------------------------

    Param stereoWidth = percent("Stereo Double", 50, 0, 150)
                            .smoothed(15)
                            .modulated()
                            .in("Stereo")
                            .help(
                                "A slightly detuned double of each note in the side signal: 0% "
                                "is mono, 100% the measured recording's width. It sums to mono "
                                "unchanged.");
    Param detune = cents("Double Detune", 0.5, 12.0, 3.0)
                       .activeAbove(stereoWidth, 0)
                       .in("Stereo")
                       .help("How far the double is detuned: 3 cents is the measured recording.");
    Param vibratoMode =
        choice("Vibrato", {"Off", "Per-Note", "Suitcase"}, 0)
            .keys({"off", "per_note", "suitcase"})
            .in("Stereo")
            .help(
                "Stereo vibrato, a pan from side to side: Per-Note restarts with each note, "
                "Suitcase is one sweep for every note, as a twin-speaker cabinet does.");
    Param vibratoRate = frequency("Vib Rate", 0.2, 10.0, 0.75)
                            .activeUnless(vibratoMode, {"off"})
                            .in("Stereo")
                            .help(
                                "The vibrato's rate: 0.75 Hz per note as measured; 3.5 to "
                                "5.5 Hz for a classic cabinet.");
    Param vibratoDepth = percent("Vib Depth", 98, 0, 100)
                             .smoothed(15)
                             .modulated()
                             .activeUnless(vibratoMode, {"off"})
                             .in("Stereo")
                             .help("How far the vibrato pans: 98% is the measured sweep.");
    Param room = percent("Space", 12, 0, 100)
                     .smoothed(20)
                     .in("Stereo")
                     .help("A small studio room around the piano: 0% is completely dry.");

    // --- What the editor shows ----------------------------------------------------------

    SharedArray<float, 73> activeKeys;  // E1..E7: each key's level, 0..1
    Shared<double> vibLamp;             // the vibrato's sweep, 0..1 (0 when off)
    Shared<double> outLevel;            // the output's peak, dB, falling back

    // --- The measured curves, per MIDI key (interpolated, held past the ends) -----------

    Array<double, 15> anchor = {29.0, 35.0, 40.0, 45.0, 50.0, 55.0, 59.0, 62.0,
                                65.0, 71.0, 76.0, 81.0, 86.0, 91.0, 96.0};
    // The pickup's pole offset |q| in gaps: large in the bass (cleaner per
    // displacement), small around D3 (the most h2).
    Array<double, 15> qCurve = {2.1,  1.8,  1.05, 0.8,  0.45, 1.6,  0.85, 0.7,
                                0.85, 0.55, 0.75, 0.75, 0.75, 0.75, 0.75};
    // The softest strike's displacement in gaps (about 6 dB less an octave).
    Array<double, 15> aCurve = {1.17, 1.05, 0.94,  0.45,  0.62,  0.60,  0.36, 0.28,
                                0.22, 0.15, 0.078, 0.080, 0.060, 0.045, 0.034};
    // The hardest strike's (velocity 122).
    Array<double, 15> aHardCurve = {9.53, 6.48, 8.08,  5.96, 3.34, 4.65, 2.61, 2.15,
                                    1.42, 1.08, 0.713, 0.64, 0.48, 0.36, 0.27};
    // How much faster the tine decays while it swings wide: the decay rate
    // is (1 + kappa) times the base at the hardest strike's displacement.
    Array<double, 15> kappaCurve = {0.2, 0.5, 0.8, 2.5, 2.0, 2.0, 2.0, 1.8,
                                    1.4, 2.2, 1.4, 1.4, 1.4, 1.4, 1.4};
    // The first bell mode: its ratio to the tine, its level against the
    // soft fundamental (dB) and its decay time (ms).
    Array<double, 15> bellRatio = {7.25, 7.4, 7.45, 7.25, 7.3,  7.28, 7.35, 7.35,
                                   7.38, 7.2, 7.35, 6.9,  6.52, 6.31, 6.1};
    Array<double, 15> bellDb = {-38.0, -54.0, -48.0, -52.0, -32.0, -44.0, -47.0, -36.0,
                                -44.0, -25.0, -35.0, -38.0, -30.0, -42.0, -50.0};
    // How fast the bell grows with the strike (its displacement goes as
    // A^n: twice the tine's dB in the low-mid, as fast above), and how much
    // sharper it rings at the hardest strike.
    Array<double, 15> bellGrowth = {1.0, 1.0, 1.0, 1.0, 2.0, 2.4, 2.0, 1.4,
                                    1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
    Array<double, 15> bellStretch = {0.0, 0.0, 0.0, 0.01, 0.035, 0.022, 0.004, 0.015,
                                     0.0, 0.0, 0.0, 0.0,  0.0,   0.0,   0.0};
    Array<double, 15> bellTau = {140.0, 120.0, 130.0, 100.0, 80.0, 190.0, 250.0, 180.0,
                                 300.0, 110.0, 60.0,  35.0,  18.0, 17.0,  10.0};
    // The low coupled mode below the fundamental: its ratio to the tine,
    // its soft level against the fundamental (dB) and its decay time (ms).
    Array<double, 15> subRatio = {0.70, 0.70, 0.71, 0.69, 0.62, 0.55, 0.52, 0.53,
                                  0.47, 0.42, 0.41, 0.41, 0.41, 0.41, 0.41};
    Array<double, 15> subDb = {-32.0, -32.0, -33.0, -34.0, -24.0, -24.0, -22.0, -22.0,
                               -21.0, -18.0, -22.0, -22.0, -24.0, -26.0, -28.0};
    Array<double, 15> subTau = {470.0, 470.0, 440.0, 200.0, 150.0, 160.0, 70.0, 80.0,
                                50.0,  35.0,  25.0,  8.0,   6.0,   5.0,   5.0};
    // The harp's fixed resonances: a thump near 90 Hz from D4 up, a knock
    // near 578 Hz from E5 up.
    Array<double, 15> thumpHz = {79.0, 79.0, 79.0, 79.0, 79.0, 79.0, 79.0, 79.3,
                                 82.4, 87.1, 91.2, 91.1, 95.1, 95.9, 94.3};
    Array<double, 15> thumpDb = {-36.0, -36.0, -36.0, -36.0, -36.0, -36.0, -36.0, -36.0,
                                 -40.0, -37.0, -38.0, -28.0, -31.0, -30.0, -24.0};
    Array<double, 15> thumpTau = {170.0, 170.0, 170.0, 170.0, 170.0, 170.0, 170.0, 168.0,
                                  200.0, 160.0, 200.0, 190.0, 150.0, 250.0, 150.0};
    Array<double, 15> knockDb = {-60.0, -60.0, -60.0, -60.0, -60.0, -60.0, -60.0, -60.0,
                                 -60.0, -60.0, -44.0, -30.0, -28.0, -27.0, -16.0};
    Array<double, 15> knockTau = {25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0,
                                  25.0, 25.0, 25.0, 35.0, 20.0, 14.0, 18.0};

    // Each key's own scatter (-1..1), dealt once from a fixed seed.
    Array<double, 128> tuneHash;
    Array<double, 128> qHash;
    Array<double, 128> bellHash;
    Array<double, 128> decayHash;
    Array<double, 128> qSign;

    // --- State --------------------------------------------------------------------------

    Array<Voice, kVoices> voice;
    Array<Random, kVoices> noise;
    Array<Biquad, kVoices> noiseFilter;
    Array<Biquad, kVoices> thudFilter;

    Buffer<double> busA;  // the voice rate: the voices panned left, right, and the double
    Buffer<double> busB;
    Buffer<double> busS;
    Buffer<double> widthAt;
    Buffer<double> caseAt;  // the cabinet sweep, per frame
    Buffer<double> depthAt;

    Biquad sideFilter;
    Array<Biquad, 2> lowShelf;
    Array<Biquad, 2> highShelf;
    Array<OnePole, 2> driveDc;
    Array<Oversampler, 2> over;

    // The room: a four-line feedback delay network after two diffusers a side.
    Array<DelayLine, 4> line;
    Array<DelayLine, 4> diffuser;
    Array<DelayLine, 2> preDelay;
    Array<OnePole, 4> lineTone;
    Array<Biquad, 2> roomCut;
    Array<double, 4> lineLength = {0.0, 0.0, 0.0, 0.0};
    Array<double, 4> lineGain = {0.0, 0.0, 0.0, 0.0};
    Array<double, 4> diffLength = {0.0, 0.0, 0.0, 0.0};
    double preDelayLength = 1.0;

    // The voice rate and its factor over the session's, both fixed by
    // prepare() (Oversampling restarts the plugin): nothing else reads the
    // parameter, so buffers, filters and latency agree until the restart.
    int osFactor = 1;
    double rate2 = 48000.0;
    double thudGain = 12.0;  // the thud's noise into its low-pass, for the voice rate
    double casePhase = 0.0;
    double restA = 0.0;
    double restB = 0.0;
    double restS = 0.0;
    double restFade = 0.99;
    double peak = 0.0;
    int quiet = 0;      // frames with nothing on the buses
    int roomQuiet = 0;  // frames with nothing coming out of the room
    int newest = -1;
    bool hashed = false;

    // --- Patches ------------------------------------------------------------------------

    void factoryPatches(Patches& p) {
        p.add("1977 Stage 73");
        p.add("Stage Mono").set(stereoWidth, 0).set(room, 0);
        p.add("Studio Double")
            .set(stereoWidth, 100)
            .set(detune, 3.0)
            .set(room, 15)
            .route("modwheel>stereo_width", 50);
        p.add("Per-Note Swirl")
            .set(vibratoMode, "per_note")
            .set(vibratoRate, 0.75)
            .set(vibratoDepth, 98)
            .set(stereoWidth, 0)
            .set(room, 18);
        p.add("Suitcase 73")
            .set(vibratoMode, "suitcase")
            .set(vibratoRate, 4.2)
            .set(vibratoDepth, 75)
            .set(bass, 3.5)
            .set(drive, 18)
            .set(room, 20);
        p.add("Dyno Bright")
            .set(bell, 8)
            .set(treble, 5)
            .set(bass, -2)
            .set(bark, 35)
            .set(stereoWidth, 110)
            .set(detune, 4.5)
            .set(room, 25);
        p.add("Neo-Soul Warm")
            .set(bark, 25)
            .set(bell, -6)
            .set(treble, -5)
            .set(bass, 3)
            .set(drive, 15)
            .set(hammer, 70)
            .set(vibratoMode, "suitcase")
            .set(vibratoRate, 2.6)
            .set(vibratoDepth, 40)
            .set(room, 28);
        p.add("Bark & Grit")
            .set(bark, 88)
            .set(drive, 55)
            .set(bass, 2)
            .set(treble, 2)
            .set(hammer, 135)
            .set(stereoWidth, 40)
            .set(room, 10);
        p.add("Road-Worn 77")
            .set(age, 90)
            .set(bark, 65)
            .set(drive, 28)
            .set(treble, -2)
            .set(vibratoMode, "suitcase")
            .set(vibratoRate, 3.4)
            .set(vibratoDepth, 50)
            .set(room, 22);
        p.add("Glass Bell")
            .set(bark, 15)
            .set(bell, 12)
            .set(decay, 175)
            .set(stereoWidth, 125)
            .set(detune, 5.5)
            .set(room, 55);
    }

    // --- Curves -------------------------------------------------------------------------

    // A measured curve at key m: linear between the anchors, held past the ends.
    double curve(const Array<double, 15>& ys, double m) const {
        if (m <= anchor[0]) return ys[0];
        for (int j = 1; j < 15; ++j)
            if (m <= anchor[j]) {
                const double t = (m - anchor[j - 1]) / (anchor[j] - anchor[j - 1]);
                return ys[j - 1] + (ys[j] - ys[j - 1]) * t;
            }
        return ys[14];
    }

    // Straight from (m0, y0) to (m1, y1), held outside.
    double ramp(double m, double m0, double y0, double m1, double y1) const {
        if (m <= m0) return y0;
        if (m >= m1) return y1;
        return y0 + (y1 - y0) * (m - m0) / (m1 - m0);
    }

    // The tine's base decay in dB/s: x1.38 an octave, steeply faster above D6
    // and a little faster again in the lowest octave.
    double baseDecay(double m) const {
        double a = 3.17 * exp2(0.0387 * (m - 60.0));
        if (m < 40.0) a += 0.06 * (40.0 - m);
        if (m > 86.0) a += 26.0 * ((m - 86.0) / 10.0) * ((m - 86.0) / 10.0);
        return a;
    }

    // The felt damper's release time by key, s.
    double damperTime(double m) const {
        if (m <= 51.0) return ramp(m, 38.0, 0.5, 51.0, 0.4);
        if (m <= 72.0) return ramp(m, 51.0, 0.4, 72.0, 0.3);
        return ramp(m, 72.0, 0.3, 88.0, 0.2);
    }

    // --- Hooks --------------------------------------------------------------------------

    void prepare() {
        osFactor = oversampling.index() == 1 ? 2 : 1;
        rate2 = osFactor * sampleRate();
        const double invOs = 1.0 / osFactor;
        for (int c = 0; c < 2; ++c) {
            over[c].prepare(osFactor);
            over[c].clear();
        }
        // Oversampled, the voices are made at twice the rate and only come
        // down, so the delay is the down filter's alone (as Marram's): a
        // sample. Off, nothing comes down and there is none.
        setLatency(osFactor == 2 ? 1 : 0);
        const int frames = maxBlockSize();
        busA.resize(frames * osFactor);
        busB.resize(frames * osFactor);
        busS.resize(frames * osFactor);
        // The thud's noise is not normalised to its filter's band as the
        // strike's is: its level was set at twice the rate, so at the
        // session's rate (the same band holding twice the noise power) it
        // comes down 3 dB.
        thudGain = 12.0 * sqrt(0.5 * osFactor);
        widthAt.resize(frames);
        caseAt.resize(frames);
        depthAt.resize(frames);
        // The double's high-pass, a second-order Butterworth at 798 Hz,
        // designed for the voice rate (a biquad's design depends on hz /
        // rate, and the filters are designed for the session's rate).
        sideFilter.highpass(kSideHz * invOs, kSideQ);
        sideFilter.clear();
        for (int c = 0; c < 2; ++c) {
            driveDc[c].setCutoff(8.0 * invOs);  // 8 Hz at the voice rate
            driveDc[c].clear();
            lowShelf[c].clear();
            highShelf[c].clear();
        }
        prepareRoom();
        restA = 0.0;
        restB = 0.0;
        restS = 0.0;
        restFade = exp(-1.0 / (0.003 * rate2));
        casePhase = 0.0;
        peak = 0.0;
        quiet = 0;
        roomQuiet = 0;
        newest = -1;
        for (Voice& s : voice) s.active = false;
        if (!hashed) {
            Random dice;
            dice.seed(7371);
            for (int k = 0; k < 128; ++k) {
                tuneHash[k] = dice.bipolar();
                qHash[k] = dice.bipolar();
                bellHash[k] = dice.bipolar();
                decayHash[k] = dice.bipolar();
                qSign[k] = dice.next() < 0.5 ? -1.0 : 1.0;
            }
            hashed = true;
        }
    }

    void prepareRoom() {
        const double fs = sampleRate();
        const Array<double, 4> ms = {31.3, 37.9, 43.1, 51.7};
        const Array<double, 4> diffMs = {4.77, 1.61, 5.37, 1.37};
        const double rt60 = 1.15;
        for (int j = 0; j < 4; ++j) {
            lineLength[j] = max(2.0, round(ms[j] * 0.001 * fs));
            lineGain[j] = pow(10.0, -3.0 * lineLength[j] / (rt60 * fs));
            line[j].prepare(toInt(lineLength[j]) + 4);
            line[j].clear();
            diffLength[j] = max(2.0, round(diffMs[j] * 0.001 * fs));
            diffuser[j].prepare(toInt(diffLength[j]) + 4);
            diffuser[j].clear();
            lineTone[j].setCutoff(min(4500.0, 0.4 * fs));
            lineTone[j].clear();
        }
        preDelayLength = max(1.0, round(0.009 * fs));
        for (int c = 0; c < 2; ++c) {
            preDelay[c].prepare(toInt(preDelayLength) + 4);
            preDelay[c].clear();
            roomCut[c].highpass(180.0, 0.6);
            roomCut[c].clear();
        }
    }

    void update() {
        // At the voice rate, as prepare() set it (never from the parameter).
        const double invOs = 1.0 / osFactor;
        for (int c = 0; c < 2; ++c) {
            lowShelf[c].lowShelf(160.0 * invOs, 0.707, bass);
            highShelf[c].highShelf(2200.0 * invOs, 0.707, treble);
        }
        // After the last key is up: the slowest damper to -96 dB, its thud,
        // and the room's tail when there is a room.
        double tail = 0.5 * release * 1.6 + 0.12;
        if (room > 0.0) tail += 2.0;
        setTail(ceilToInt(tail * sampleRate()));
    }

    // --- Notes --------------------------------------------------------------------------

    void startVoice(int v) {
        Voice& s = voice[v];
        const int key = voiceKey(v);
        const double m = key;
        // Another note still sounding on this key: its tine is struck again,
        // so the old motion is damped away quickly.
        for (int u = 0; u < voiceCount(); ++u)
            if (u != v && voice[u].active && voice[u].key == key) voice[u].choked = true;
        newest = v;
        s.active = true;
        s.released = false;
        s.choked = false;
        s.key = key;
        s.tick = 0;
        s.n = 0;
        s.damp = 1.0;
        s.mulD = 1.0;
        s.lastA = 0.0;
        s.lastB = 0.0;
        s.lastS = 0.0;
        s.vel = clamp(voiceVelocity(v) * 127.0, 1.0, 127.0);
        const double v01 = s.vel / 127.0;
        s.hzKey = mtof(m);
        const double ageNow = age;

        // The pickup: |q| from the measured curve, scattered per key by Age,
        // and moved by Bark, which also moves the tine nearer.
        const double b = bark;
        double qAbs = curve(qCurve, m) * exp2((0.5 - b) * 1.2) * exp2(ageNow * 0.7 * qHash[key]);
        qAbs = clamp(qAbs, 0.2, 3.5);
        s.q = qSign[key] * qAbs;
        // The softest strike's displacement, about 6 dB less an octave (the
        // same tine velocity on every key); harder strikes add 1.77 dB per 10
        // velocity.
        const double reach = exp2((b - 0.5) * 0.8);
        s.aRef = curve(aCurve, m) * reach;
        s.aL1 = curve(aHardCurve, m) * reach;
        // Between them, the same number of dB per velocity step (about 1.8
        // dB per 10 on most keys).
        const double a0 = s.aRef * pow(s.aL1 / s.aRef, (s.vel - 20.0) / 102.0);
        const double rel = a0 / s.aRef;  // the strike against the softest
        // The same soft fundamental on every key: the pickup's small-signal
        // gain q / (1 + q^2) undone, per unit of normalised velocity.
        s.gainG = (1.0 + s.q * s.q) / (s.q * s.aRef);
        s.alpha0 = baseDecay(m) * exp2(ageNow * 0.5 * decayHash[key]);
        s.kappa = curve(kappaCurve, m);
        s.droop = (m <= 50.0   ? 1.0
                   : m >= 55.0 ? 0.0
                               : (55.0 - m) / 5.0) *
                  4.0 * min(ageNow / 0.35, 2.5);
        s.cents = ageNow * 3.0 * tuneHash[key];
        s.damper = damperTime(m);

        // The tine.
        Mode& t = s.mode[0];
        t.ratio = 1.0;
        t.amp = a0;
        t.mul = 1.0;
        t.on = true;
        t.p.start(0.0);
        t.d.start(0.0);
        // The bell modes, fed into the pickup as displacement: a level
        // against the fundamental becomes A * 10^(L/20) / ratio.
        // The low-mid's grow fastest and ring up to 4% sharp at the hardest
        // strike.
        const double bellTrim = bell + ageNow * 14.0 * bellHash[key];
        const double fs2 = rate2;
        const double bellA = s.aRef * pow(rel, curve(bellGrowth, m));
        setMode(s.mode[1], curve(bellRatio, m), bellA, curve(bellDb, m) + bellTrim,
                curve(bellTau, m), fs2);
        setMode(s.mode[2], 20.5, bellA, ramp(m, 50.0, -45.0, 72.0, -60.0) + bellTrim,
                ramp(m, 40.0, 450.0, 72.0, 200.0), fs2);
        setMode(s.mode[3], 38.3, bellA, ramp(m, 40.0, -62.0, 72.0, -68.0) + bellTrim,
                ramp(m, 40.0, 100.0, 72.0, 50.0), fs2);
        const double stretch = curve(bellStretch, m);
        for (int j = 1; j <= 3; ++j) s.mode[j].stretch = stretch;
        t.stretch = 0.0;
        // The low mode grows faster than the tine around D3 and slower in
        // the deep bass. Most of it reaches the output directly; a share
        // moves the tine over the pickup and makes the growl's sidebands.
        const double expo =
            m <= 50.0 ? ramp(m, 40.0, 0.7, 50.0, 1.3) : ramp(m, 50.0, 1.3, 55.0, 1.0);
        const double subA = s.aRef * pow(rel, expo);
        setMode(s.mode[4], curve(subRatio, m), subA, curve(subDb, m), curve(subTau, m), fs2);

        // The hammer's contact, a raised cosine: 2 ms in the bass to 0.3 ms
        // in the top octave, shorter for harder strikes.
        double contactMs = m <= 59.0   ? ramp(m, 50.0, 2.0, 59.0, 1.4)
                           : m <= 65.0 ? ramp(m, 59.0, 1.4, 65.0, 0.8)
                           : m <= 71.0 ? ramp(m, 65.0, 0.8, 71.0, 0.35)
                                       : ramp(m, 71.0, 0.35, 81.0, 0.25);
        contactMs *= 1.25 - 0.5 * v01;
        s.onsetN = max(1, roundToInt(contactMs * 0.001 * rate2));

        // The harp's resonances, as levels against the note's fundamental.
        const double hit = hammer * kHammerScale;
        const double thumpOn = ramp(m, 57.0, 0.0, 62.0, 1.0);
        startRing(s.thump, curve(thumpHz, m),
                  thumpOn * hit * dbToGain(curve(thumpDb, m)) * rel * pow(rel, 0.35),
                  curve(thumpTau, m), fs2);
        const double knockOn = ramp(m, 72.0, 0.0, 76.0, 1.0);
        startRing(s.knock, m < 76.0 ? 545.0 : 578.0,
                  knockOn * hit * dbToGain(curve(knockDb, m)) * rel, curve(knockTau, m), fs2);

        // The strike's noise: band-passed (low-passed in the bass), its level
        // against the first 20 ms, rising in 3 ms (bass) to 0.4 ms and
        // decaying in 2.5 to 4.5 ms.
        const double tauN = 0.0045 - 0.002 * v01;
        const double noiseDb =
            m <= 50.0 ? ramp(m, 45.0, -20.0, 50.0, -17.5) : ramp(m, 55.0, -17.5, 59.0, -15.0);
        s.noiseAmp =
            hit * pow(rel, 0.75) * sqrt(dbToGain(noiseDb) * dbToGain(noiseDb) * 0.02 / tauN);
        s.noiseMul = exp(-1.0 / (tauN * rate2));
        s.noiseRise = 0.0;
        s.noiseRiseK = 1.0 - exp(-1.0 / (ramp(m, 50.0, 0.003, 71.0, 0.0004) * rate2));
        Random& dice = noise[v];
        dice.seed(1009 + key * 131 + roundToInt(s.vel));
        Biquad& nf = noiseFilter[v];
        const double invOs = 1.0 / osFactor;
        if (m <= 47.0) {
            const double hz = 400.0 * (0.5 + v01);
            nf.lowpass(hz * invOs, 0.707);
            s.noiseNorm = 1.0 / sqrt(pi * hz / rate2);
        } else {
            const double hz = clamp(1.6 * s.hzKey, 400.0, 2000.0) * (0.6 + 0.9 * v01);
            nf.bandpass(hz * invOs, 1.0);
            s.noiseNorm = 1.0 / sqrt(pi * hz / rate2);
        }
        nf.clear();
        s.thudAmp = 0.0;
        s.thudRise = 0.0;
        thudFilter[v].lowpass(220.0 * invOs, 0.707);
        thudFilter[v].clear();

        // Its level: the soft fundamental at kOut, with Dynamics' extra
        // tracking.
        s.level = kOut * dbToGain(dynamics * 40.0 * log10(s.vel / 127.0));
        s.gainV = s.level;
        s.lfo.start(kLfoStart);
        s.shown = 1.0;
    }

    void setMode(Mode& md, double ratio, double a0, double levelDb, double tauMs, double fs2) {
        md.ratio = ratio;
        md.amp = a0 * dbToGain(levelDb) / ratio;
        md.stretch = 0.0;
        md.mul = exp(-1.0 / (tauMs * 0.001 * fs2));
        md.on = true;
        md.p.start(0.0);
        md.d.start(0.0);
    }

    void startRing(Ring& r, double hz, double amp, double tauMs, double fs2) {
        r.hz = hz;
        r.amp = amp;
        r.mul = exp(-1.0 / (tauMs * 0.001 * fs2));
        r.p.start(0.0);
        r.p.setStep(twoPi * hz / fs2);
    }

    void releaseVoice(int v) {
        Voice& s = voice[v];
        if (!s.active || s.released) return;
        s.released = true;
        // The felt landing on a tine still moving: a soft, low thud.
        const double moving = s.damp * s.mode[0].amp / s.aRef;
        if (moving > 0.05) {
            s.thudAmp =
                0.01 * (hammer * kHammerScale) * min(1.0, moving) * (0.5 + 0.5 * s.vel / 127.0);
            s.thudRise = 0.0;
            s.thudMul = exp(-1.0 / (0.015 * rate2));
        }
    }

    // Stolen: it stops now, and what it was adding fades out in a few ms.
    void stopVoice(int v) {
        Voice& s = voice[v];
        if (s.active) {
            restA += s.lastA;
            restB += s.lastB;
            restS += s.lastS;
        }
        s.active = false;
        s.shown = 0.0;
    }

    // --- Audio --------------------------------------------------------------------------

    void process(Block& io) {
        const int frames = io.frames;
        const double fs = sampleRate();
        for (int k = 0; k < frames * osFactor; ++k) {
            busA[k] = 0.0;
            busB[k] = 0.0;
            busS[k] = 0.0;
        }
        const int mode = vibratoMode.index();
        const double caseStep = twoPi * vibratoRate / fs;
        for (int i = 0; i < frames; ++i) {
            widthAt[i] = stereoWidth.routed(i);
            depthAt[i] = vibratoDepth.routed(i);
            caseAt[i] = depthAt[i] * sin(casePhase);
            casePhase += caseStep;
            if (casePhase >= twoPi) casePhase -= twoPi;
        }
        for (int v = 0; v < voiceCount(); ++v) {
            Voice& s = voice[v];
            if (!s.active) continue;
            if (!voicePlaying(v)) {
                s.active = false;
                continue;
            }
            play(v, frames, mode);
            if (!s.active) voiceFinished(v);
        }
        mixDown(io, frames);
        show(mode);
    }

    // One voice's block, added to the buses at the voice rate.
    void play(int v, int frames, int mode) {
        Voice& s = voice[v];
        const double fs = sampleRate();
        const double nyquistGuard = 0.45 * fs;
        const double dt2 = 1.0 / rate2;
        Random& dice = noise[v];
        Biquad& nf = noiseFilter[v];
        Biquad& tf = thudFilter[v];
        double detuneRatio = exp2(detune / 1200.0);
        for (int i = 0; i < frames; ++i) {
            if (s.tick == 0) {
                if (!control(v, i, nyquistGuard, dt2)) {
                    s.active = false;
                    s.shown = 0.0;
                    return;
                }
                detuneRatio = exp2(detune / 1200.0);
            }
            s.tick = (s.tick + 1) % kTick;
            s.lfo.turn();
            double gl = 1.0;
            double gr = 1.0;
            if (mode == 1) {
                const double g = depthAt[i] * s.lfo.s;
                gl = 1.0 + g;
                gr = 1.0 - g;
            } else if (mode == 2) {
                gl = 1.0 + caseAt[i];
                gr = 1.0 - caseAt[i];
            }
            for (int k = 0; k < osFactor; ++k) {
                ++s.n;
                double w = 1.0;
                if (s.n < s.onsetN) w = 0.5 - 0.5 * cos(pi * s.n / s.onsetN);
                s.damp *= s.mulD;
                double y = 0.0;
                double yd = 0.0;
                double z = 0.0;
                double zd = 0.0;
                // The tine.
                Mode& tn = s.mode[0];
                tn.amp *= tn.mul;
                tn.p.turn();
                tn.d.turn();
                y += tn.amp * tn.p.s;
                yd += tn.amp * tn.nu * tn.p.c;
                z += tn.amp * tn.d.s;
                zd += tn.amp * tn.nu * tn.d.c;
                // The bell modes: a share through the pickup (their
                // sidebands with the tine), the rest straight out at the
                // pickup's small-signal gain, so a hard strike's bell stands
                // out of the compressed fundamental as the instrument's does.
                double direct = 0.0;
                double directD = 0.0;
                for (int j = 1; j < kModes - 1; ++j) {
                    Mode& md = s.mode[j];
                    if (!md.on) continue;
                    md.amp *= md.mul;
                    md.p.turn();
                    md.d.turn();
                    const double a = md.amp * kBellIn;
                    y += a * md.p.s;
                    yd += a * md.nu * md.p.c;
                    z += a * md.d.s;
                    zd += a * md.nu * md.d.c;
                    direct += md.amp * md.nu * md.p.c;
                    directD += md.amp * md.nu * md.d.c;
                }
                direct *= (1.0 - kBellIn);
                directD *= (1.0 - kBellIn);
                // The low mode: its share through the pickup, and all of it
                // straight out.
                Mode& lm = s.mode[kModes - 1];
                if (lm.on) {
                    lm.amp *= lm.mul;
                    lm.p.turn();
                    lm.d.turn();
                    const double a = lm.amp * kSubIn;
                    y += a * lm.p.s;
                    yd += a * lm.nu * lm.p.c;
                    z += a * lm.d.s;
                    zd += a * lm.nu * lm.d.c;
                    direct += lm.amp * lm.nu * lm.p.c;
                    directD += lm.amp * lm.nu * lm.d.c;
                }
                const double sc = w * s.damp;
                const double u = sc * y - s.q;
                const double e = s.gainG * (-u / (1.0 + u * u)) * sc * yd + sc * direct / s.aRef;
                const double ud = sc * z - s.q;
                const double ed =
                    (s.gainG * (-ud / (1.0 + ud * ud)) * sc * zd + sc * directD / s.aRef) *
                    detuneRatio;
                double x = 0.0;
                if (s.thump.amp != 0.0) {
                    s.thump.amp *= s.thump.mul;
                    s.thump.p.turn();
                    x += s.thump.amp * s.thump.p.s;
                }
                if (s.knock.amp != 0.0) {
                    s.knock.amp *= s.knock.mul;
                    s.knock.p.turn();
                    x += s.knock.amp * s.knock.p.s;
                }
                x *= sc;
                if (s.noiseAmp != 0.0) {
                    s.noiseAmp *= s.noiseMul;
                    s.noiseRise += (1.0 - s.noiseRise) * s.noiseRiseK;
                    x += s.noiseAmp * s.noiseRise *
                         nf.process(dice.bipolar() * 1.7320508075688772 * s.noiseNorm);
                }
                if (s.thudAmp != 0.0) {
                    s.thudRise = min(1.0, s.thudRise + dt2 / 0.004);
                    s.thudAmp *= s.thudMul;
                    x += s.thudAmp * s.thudRise *
                         tf.process(dice.bipolar() * 1.7320508075688772 * thudGain);
                }
                const double out = s.gainV * (e + x);
                const double outS = s.gainV * (ed + x);
                const int at = i * osFactor + k;
                s.lastA = out * gl;
                s.lastB = out * gr;
                s.lastS = outS;
                busA[at] += s.lastA;
                busB[at] += s.lastB;
                busS[at] += s.lastS;
            }
        }
    }

    // Every kTick frames of a voice: its pitch, decay rates and the modes'
    // steps from the settings and the pitch bend now. False once it has died
    // away.
    bool control(int v, int i, double nyquistGuard, double dt2) {
        Voice& s = voice[v];
        const double aNow = s.damp * s.mode[0].amp;
        const double r = aNow / s.aL1;
        const double droopCents = -s.droop * r * r;
        const double hz = voiceHz(v, i) * exp2((s.cents + droopCents) / 1200.0);
        const double ratioD = exp2(detune / 1200.0);
        for (int j = 0; j < kModes; ++j) {
            Mode& md = s.mode[j];
            if (!md.on) continue;
            const double f = hz * md.ratio * (1.0 + md.stretch * r * r);
            if (f >= nyquistGuard || (j > 0 && md.amp * md.ratio < 1e-9 * s.mode[0].amp)) {
                md.on = false;
                md.amp = 0.0;
                continue;
            }
            md.nu = f / s.hzKey;
            md.p.setStep(twoPi * f * dt2);
            md.d.setStep(twoPi * f * ratioD * dt2);
            md.p.tidy();
            md.d.tidy();
        }
        // The tine's decay: faster while it swings wide (up to 3.5x at the
        // hardest strike), slower or faster by Decay.
        const double alpha = s.alpha0 / decay * (1.0 + s.kappa * r * r);
        s.mode[0].mul = exp(-alpha * kLn10Over20 * dt2);
        // The dampers: 60 dB in the key's release time once it is up; a tine
        // struck again dies in about a quarter second.
        double damping = 0.0;
        if (s.released) damping = 60.0 / (s.damper * release);
        if (s.choked) damping = max(damping, 400.0);
        s.mulD = exp(-damping * kLn10Over20 * dt2);
        s.thump.p.tidy();
        s.knock.p.tidy();
        s.lfo.setStep(twoPi * vibratoRate / sampleRate());
        s.lfo.tidy();
        s.gainV = s.level * voiceVolume(v);
        // Its level against full scale; done below -100 dB once the strike
        // has passed.
        double est = s.damp * s.mode[0].amp / s.aRef;
        for (int j = 1; j < kModes; ++j) est += s.damp * s.mode[j].amp * s.mode[j].ratio / s.aRef;
        est += abs(s.thump.amp) + abs(s.knock.amp) + s.noiseAmp + s.thudAmp;
        // Spent transients stop costing anything (and never go denormal).
        if (s.noiseAmp < 1e-9) s.noiseAmp = 0.0;
        if (abs(s.thump.amp) < 1e-9) s.thump.amp = 0.0;
        if (abs(s.knock.amp) < 1e-9) s.knock.amp = 0.0;
        if (s.thudAmp < 1e-9) s.thudAmp = 0.0;
        s.shown = clamp(s.damp * s.mode[0].amp / s.aL1 * 2.0, 0.0, 1.0);
        if (s.n > s.onsetN && est * s.level < 1e-5) return false;
        return true;
    }

    // The buses at the voice rate: the double's high-pass, the preamp, then
    // down to the session's rate when oversampled, the room and the volume.
    void mixDown(Block& io, int frames) {
        const double dt = 1.0 / sampleRate();
        const int os = osFactor;
        for (int i = 0; i < frames; ++i) {
            bool any = restA != 0.0 || restB != 0.0 || restS != 0.0;
            for (int k = 0; k < os; ++k) {
                const int at = i * os + k;
                if (busA[at] != 0.0 || busB[at] != 0.0 || busS[at] != 0.0) any = true;
            }
            if (any)
                quiet = 0;
            else if (quiet < 4096)
                ++quiet;
            if (quiet == 4095) clearPreamp();
            double l = 0.0;
            double r = 0.0;
            if (quiet < 4096) {
                const double w = widthAt[i];
                const double d = drive.at(i);
                if (os == 2) {
                    over[0].up(0.0);
                    over[1].up(0.0);
                }
                for (int k = 0; k < os; ++k) {
                    const int at = i * os + k;
                    double a = busA[at] + restA;
                    double b = busB[at] + restB;
                    const double side = kSideGain * sideFilter.process(busS[at] + restS);
                    restA *= restFade;
                    restB *= restFade;
                    restS *= restFade;
                    if (abs(restA) + abs(restB) + abs(restS) < 1e-12) {
                        restA = 0.0;
                        restB = 0.0;
                        restS = 0.0;
                    }
                    a += w * side;
                    b -= w * side;
                    a = preamp(0, a, d);
                    b = preamp(1, b, d);
                    if (os == 2) {
                        over[0].set(k, a);
                        over[1].set(k, b);
                    } else {
                        l = a;
                        r = b;
                    }
                }
                if (os == 2) {
                    l = over[0].down();
                    r = over[1].down();
                }
            }
            // The room.
            const double amount = room.at(i);
            double wl = 0.0;
            double wr = 0.0;
            if (amount > 0.0 || roomQuiet < 8192) {
                roomTick(l, r);
                wl = roomL;
                wr = roomR;
                if (abs(wl) + abs(wr) > 1e-10 || l != 0.0 || r != 0.0)
                    roomQuiet = 0;
                else if (roomQuiet < 8192)
                    ++roomQuiet;
                if (roomQuiet == 8191) clearRoom();
            }
            const double wet = amount * 0.55;
            l += wet * wl;
            r += wet * wr;
            const double vol = volume.at(i) <= -48.0 ? 0.0 : dbToGain(volume.at(i));
            l = safety(l * vol);
            r = safety(r * vol);
            if (io.channels == 1) {
                io[0][i] = (l + r) * 0.5;
            } else {
                io[0][i] = l;
                io[1][i] = r;
            }
            peak = max(max(abs(l), abs(r)), peak * (1.0 - 10.0 * dt));
        }
    }

    // The stage preamp on one channel at the voice rate: the shelves (left
    // out at 0 dB), then the drive, level-matched for small signals.
    double preamp(int c, double x, double d) {
        double y = x;
        const double lo = lowShelf[c].process(y);
        if (bass != 0.0) y = lo;
        const double hi = highShelf[c].process(y);
        if (treble != 0.0) y = hi;
        if (d > 0.0) {
            const double k = 1.0 + 24.0 * d * d;
            const double bias = 0.3 * d;
            const double tb = tanh(bias);
            const double sat = (tanh(k * y + bias) - tb) / (k * (1.0 - tb * tb));
            const double clean = driveDc[c].highpass(sat);
            y += min(1.0, 4.0 * d) * (clean - y);
        } else {
            driveDc[c].clear();
        }
        return y;
    }

    void clearPreamp() {
        for (int c = 0; c < 2; ++c) {
            over[c].clear();
            lowShelf[c].clear();
            highShelf[c].clear();
            driveDc[c].clear();
        }
        sideFilter.clear();
    }

    double roomL = 0.0;
    double roomR = 0.0;

    // One frame of the room: a pre-delay, two allpass diffusers a side, then
    // four lines through a Hadamard matrix, each darkened a little per pass.
    void roomTick(double l, double r) {
        preDelay[0].push(roomCut[0].process(l));
        preDelay[1].push(roomCut[1].process(r));
        double xl = preDelay[0].read(preDelayLength);
        double xr = preDelay[1].read(preDelayLength);
        xl = allpass(0, xl);
        xl = allpass(1, xl);
        xr = allpass(2, xr);
        xr = allpass(3, xr);
        Array<double, 4> o = {0.0, 0.0, 0.0, 0.0};
        for (int j = 0; j < 4; ++j)
            o[j] = lineTone[j].lowpass(line[j].read(lineLength[j] - 1.0)) * lineGain[j];
        const double h0 = 0.5 * (o[0] + o[1] + o[2] + o[3]);
        const double h1 = 0.5 * (o[0] - o[1] + o[2] - o[3]);
        const double h2 = 0.5 * (o[0] + o[1] - o[2] - o[3]);
        const double h3 = 0.5 * (o[0] - o[1] - o[2] + o[3]);
        line[0].push(xl + h0);
        line[1].push(xr + h1);
        line[2].push(0.7 * xl + h2);
        line[3].push(-0.7 * xr + h3);
        roomL = o[0] + 0.6 * o[2];
        roomR = o[1] - 0.6 * o[3];
    }

    double allpass(int j, double x) {
        const double g = 0.62;
        const double late = diffuser[j].read(diffLength[j] - 1.0);
        const double wv = x + g * late;
        diffuser[j].push(wv);
        return late - g * wv;
    }

    void clearRoom() {
        for (int j = 0; j < 4; ++j) {
            line[j].clear();
            diffuser[j].clear();
            lineTone[j].clear();
        }
        for (int c = 0; c < 2; ++c) {
            preDelay[c].clear();
            roomCut[c].clear();
        }
        roomL = 0.0;
        roomR = 0.0;
    }

    // A ceiling for the rare pile-up: nothing changes up to +6 dBFS, and
    // beyond it the peaks bend smoothly towards +12 dBFS.
    double safety(double x) const {
        const double a = abs(x);
        if (a <= 2.0) return x;
        return sign(x) * (2.0 + 2.0 * tanh((a - 2.0) * 0.5));
    }

    // What the editor shows: each key's level, the vibrato's lamp, the output.
    void show(int mode) {
        for (int k = 0; k < kKeys; ++k) activeKeys[k] = 0.0f;
        for (int v = 0; v < voiceCount(); ++v) {
            const Voice& s = voice[v];
            if (!s.active) continue;
            const int k = s.key - kLowKey;
            if (k >= 0 && k < kKeys)
                activeKeys[k] = max(activeKeys[k], static_cast<float>(s.shown));
        }
        double lamp = 0.0;
        if (mode == 2) {
            lamp = 0.5 + 0.5 * sin(casePhase);
        } else if (mode == 1) {
            int pick = newest >= 0 && voice[newest].active ? newest : -1;
            if (pick < 0) {
                double best = 0.0;
                for (int v = 0; v < voiceCount(); ++v)
                    if (voice[v].active && voice[v].shown >= best) {
                        best = voice[v].shown;
                        pick = v;
                    }
            }
            if (pick >= 0) lamp = 0.5 + 0.5 * voice[pick].lfo.s;
        }
        vibLamp.set(lamp);
        outLevel.set(gainToDb(peak));
    }

    // --- The editor: the stage piano itself -----------------------------------------------
    //
    // A black tolex lid, the ribbed aluminium name rail with its three
    // zones of controls (the preamp plate, the emblem and the voicing, the
    // stereo and vibrato plate), the red felt, and the 73 keys, which play.
    // Everything is drawn here; values show in the lid's readout while a
    // control is under the pointer.

    static constexpr double kEdW = 980.0;
    static constexpr double kEdH = 450.0;
    static constexpr double kRailTop = 100.0;
    static constexpr double kRailBottom = 288.0;
    static constexpr double kKeysTop = 298.0;
    static constexpr double kKeysBottom = 424.0;
    static constexpr double kKeysLeft = 34.0;
    static constexpr double kKeysRight = 946.0;
    static constexpr double kBlackLength = 78.0;
    static constexpr int kKnobs = 16;
    static constexpr int kInk = 0x23262b;  // silkscreen on aluminium
    static constexpr int kInkFaint = 0x6c727a;
    static constexpr int kAccent = 0xe39a3c;  // a warm lamp amber

    // The knobs: 0 Volume, 1 Bass Boost, 2 Treble, 3 Drive, 4 Dynamics,
    // 5 Bark, 6 Bell, 7 Hammer, 8 Decay, 9 Damper, 10 Age, 11 Vib Rate,
    // 12 Vib Depth, 13 Space, 14 Stereo Double, 15 Double Detune.
    Array<double, 16> knobX = {270.0, 198.0, 78.0,  163.0, 248.0, 357.0, 410.0, 463.0,
                               517.0, 570.0, 623.0, 802.0, 866.0, 930.0, 834.0, 898.0};
    Array<double, 16> knobY = {158.0, 158.0, 230.0, 230.0, 230.0, 232.0, 232.0, 232.0,
                               232.0, 232.0, 232.0, 156.0, 156.0, 156.0, 228.0, 228.0};
    Array<double, 16> knobR = {22.0, 22.0, 17.0, 17.0, 17.0, 17.0, 17.0, 17.0,
                               17.0, 17.0, 17.0, 18.0, 18.0, 18.0, 18.0, 18.0};

    // The vibrato's three-position switch: its rows, and the lamp.
    static constexpr double kSwitchX = 697.0;
    static constexpr double kLampX = 722.0;
    static constexpr double kLampY = 146.0;
    Array<double, 3> switchY = {194.0, 218.0, 242.0};

    // The oversampling slide on the preamp plate: its centre, and the
    // lever's two stops (OFF left, 2x right).
    static constexpr double kOsX = 66.0;
    static constexpr double kOsY = 178.0;
    static constexpr double kOsTravel = 9.0;

    // The editor's own state.
    Array<double, 73> keyL;
    Array<double, 73> keyR;
    Array<bool, 73> keyBlack;
    bool keysLaid = false;
    int hotKnob = -1;
    int hotMode = -1;
    int hotKey = -1;
    bool hotLamp = false;
    bool hotOs = false;
    int dragging = 0;  // 1 a knob, 2 the keys
    int dragKnob = -1;
    double knobPos = 0.0;
    int heldKey = -1;  // the key the mouse holds down (0..72)
    double heldVelocity = 0.0;

    void editor(Editor& e) {
        e.size(980, 450);
        layoutKeys();
    }

    // --- Parameters by knob ---------------------------------------------------------------

    double knobNorm(int k) const {
        if (k == 0) return volume.normalized();
        if (k == 1) return bass.normalized();
        if (k == 2) return treble.normalized();
        if (k == 3) return drive.normalized();
        if (k == 4) return dynamics.normalized();
        if (k == 5) return bark.normalized();
        if (k == 6) return bell.normalized();
        if (k == 7) return hammer.normalized();
        if (k == 8) return decay.normalized();
        if (k == 9) return release.normalized();
        if (k == 10) return age.normalized();
        if (k == 11) return vibratoRate.normalized();
        if (k == 12) return vibratoDepth.normalized();
        if (k == 13) return room.normalized();
        if (k == 14) return stereoWidth.normalized();
        return detune.normalized();
    }

    // how: 1 a knob position (0..1), 2 the default.
    void knobOne(const Param& p, int how, double v) {
        if (how == 1)
            p.editNormalized(clamp(v, 0.0, 1.0));
        else
            p.reset();
    }
    void knobSet(int k, int how, double v) {
        if (k == 0) knobOne(volume, how, v);
        if (k == 1) knobOne(bass, how, v);
        if (k == 2) knobOne(treble, how, v);
        if (k == 3) knobOne(drive, how, v);
        if (k == 4) knobOne(dynamics, how, v);
        if (k == 5) knobOne(bark, how, v);
        if (k == 6) knobOne(bell, how, v);
        if (k == 7) knobOne(hammer, how, v);
        if (k == 8) knobOne(decay, how, v);
        if (k == 9) knobOne(release, how, v);
        if (k == 10) knobOne(age, how, v);
        if (k == 11) knobOne(vibratoRate, how, v);
        if (k == 12) knobOne(vibratoDepth, how, v);
        if (k == 13) knobOne(room, how, v);
        if (k == 14) knobOne(stereoWidth, how, v);
        if (k == 15) knobOne(detune, how, v);
    }

    // Bass Boost, Treble and Bell centre on 0 dB.
    bool knobBipolar(int k) const { return k == 1 || k == 2 || k == 6; }

    // As the parameters' own activeUnless / activeAbove say.
    bool knobActive(int k) const {
        if (k == 11 || k == 12) return vibratoMode.index() != 0;
        if (k == 15) return stereoWidth.value() > 0.0;
        return true;
    }

    void knobLabel(Canvas& g, int k, double x, double y) const {
        const Array<const char*, 16> names = {
            "VOLUME", "BASS BOOST", "TREBLE", "DRIVE",    "DYNAMICS",  "BARK",  "BELL",   "HAMMER",
            "DECAY",  "DAMPER",     "AGE",    "VIB RATE", "VIB DEPTH", "SPACE", "DOUBLE", "DETUNE"};
        g.fillText(names[k], x, y);
    }

    // The readout's longer names.
    void knobTitle(Canvas& g, int k, double x, double y) const {
        if (k == 14) {
            g.fillText("STEREO DOUBLE", x, y);
            return;
        }
        if (k == 15) {
            g.fillText("DOUBLE DETUNE", x, y);
            return;
        }
        knobLabel(g, k, x, y);
    }

    void knobValue(Canvas& g, int k, double x, double y) const {
        if (k == 0) g.fillText(volume.text(), x, y);
        if (k == 1) g.fillText(bass.text(), x, y);
        if (k == 2) g.fillText(treble.text(), x, y);
        if (k == 3) g.fillText(drive.text(), x, y);
        if (k == 4) g.fillText(dynamics.text(), x, y);
        if (k == 5) g.fillText(bark.text(), x, y);
        if (k == 6) g.fillText(bell.text(), x, y);
        if (k == 7) g.fillText(hammer.text(), x, y);
        if (k == 8) g.fillText(decay.text(), x, y);
        if (k == 9) g.fillText(release.text(), x, y);
        if (k == 10) g.fillText(age.text(), x, y);
        if (k == 11) g.fillText(vibratoRate.text(), x, y);
        if (k == 12) g.fillText(vibratoDepth.text(), x, y);
        if (k == 13) g.fillText(room.text(), x, y);
        if (k == 14) g.fillText(stereoWidth.text(), x, y);
        if (k == 15) g.fillText(detune.text(), x, y);
    }

    // --- Geometry -------------------------------------------------------------------------

    // The 73 keys from E1: 43 white, 30 black, the black ones set a little
    // off their gaps as a piano's are.
    void layoutKeys() {
        if (keysLaid) return;
        const double ww = (kKeysRight - kKeysLeft) / 43.0;
        const double bw = ww * 0.6;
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
            const double r = knobR[k] + 5.0;
            if (dx * dx + dy * dy <= r * r) return k;
        }
        return -1;
    }

    bool osAt(double x, double y) const {
        return x >= kOsX - 40.0 && x < kOsX + 34.0 && y >= kOsY - 11.0 && y < kOsY + 11.0;
    }

    int modeAt(double x, double y) const {
        if (x < kSwitchX - 10.0 || x > kSwitchX + 72.0) return -1;
        for (int j = 0; j < 3; ++j)
            if (y >= switchY[j] - 12.0 && y < switchY[j] + 12.0) return j;
        return -1;
    }

    // --- Drawing helpers ------------------------------------------------------------------

    int mixColour(int a, int b, double t) const {
        const double u = clamp(t, 0.0, 1.0);
        const int r = roundToInt(((a >> 16) & 255) * (1.0 - u) + ((b >> 16) & 255) * u);
        const int gr = roundToInt(((a >> 8) & 255) * (1.0 - u) + ((b >> 8) & 255) * u);
        const int bl = roundToInt((a & 255) * (1.0 - u) + (b & 255) * u);
        return (r << 16) | (gr << 8) | bl;
    }

    // A fixed scatter, 0..1, for the textures.
    double grainAt(int n) const {
        const double s = sin(n * 12.9898 + 78.233) * 43758.5453;
        return s - floor(s);
    }

    // Tolex: a faint weave and pebbling over a dark ground (each layer one
    // path, so one fill).
    void tolex(Canvas& g, double x, double y, double w, double h, int seed) {
        g.fillStyle(0xffffff);
        g.globalAlpha(0.018);
        g.beginPath();
        for (double yy = y + 1.0; yy < y + h; yy += 2.0) g.rect(x, yy, w, 0.6);
        g.fill();
        const int count = roundToInt(w * h / 60.0);
        g.globalAlpha(0.022);
        g.beginPath();
        for (int i = 0; i < count; ++i)
            g.rect(x + grainAt(seed + i) * w, y + grainAt(seed + i + 5003) * h, 1.3, 0.9);
        g.fill();
        g.fillStyle(0x000000);
        g.globalAlpha(0.3);
        g.beginPath();
        for (int i = 0; i < count; ++i)
            g.rect(x + grainAt(seed + i + 9001) * w, y + grainAt(seed + i + 13007) * h, 1.2, 1.0);
        g.fill();
        g.globalAlpha(1.0);
    }

    // Brushed aluminium: fine horizontal strokes of slightly different
    // light, the bright ones and the dull ones each one path.
    void brushed(Canvas& g, double x, double y, double w, double h, int seed) {
        const int count = roundToInt(h * 0.9);
        for (int pass = 0; pass < 2; ++pass) {
            g.fillStyle(pass == 0 ? 0xffffff : 0x5a6068);
            g.globalAlpha(pass == 0 ? 0.22 : 0.06);
            g.beginPath();
            for (int i = 0; i < count; ++i) {
                const bool bright = grainAt(seed + i + 1555) < 0.5;
                if (bright != (pass == 0)) continue;
                const double len = w * (0.25 + 0.6 * grainAt(seed + i + 777));
                g.rect(x + grainAt(seed + i) * (w - len),
                       y + 1.0 + (h - 2.0) * grainAt(seed + i + 3001), len, 0.7);
            }
            g.fill();
        }
        g.globalAlpha(1.0);
    }

    // A small slotted chrome screw.
    void screw(Canvas& g, double x, double y, double r, int seed) {
        g.fillStyle(0x000000);
        g.globalAlpha(0.25);
        g.beginPath();
        g.circle(x + 0.5, y + 0.8, r + 0.6);
        g.fill();
        g.globalAlpha(1.0);
        g.radialGradient(x - r * 0.35, y - r * 0.4, 0.2, r * 1.4, 0xfbfcfd, 0x7d838b);
        g.beginPath();
        g.circle(x, y, r);
        g.fill();
        g.strokeStyle(0x4d5359);
        g.lineWidth(0.6);
        g.stroke();
        const double a = grainAt(seed) * pi;
        g.strokeStyle(0x3a3f45);
        g.lineWidth(max(0.8, r * 0.28));
        g.lineCap(LineCap::Butt);
        g.beginPath();
        g.moveTo(x - cos(a) * r * 0.75, y - sin(a) * r * 0.75);
        g.lineTo(x + cos(a) * r * 0.75, y + sin(a) * r * 0.75);
        g.stroke();
    }

    // Chrome lettering: a cast shadow, a dark edge, the bright face and its
    // darker lower half (the horizon a polished letter reflects).
    void chromeText(Canvas& g, const char* text, double x, double y, double size, double shadow) {
        g.fillStyle(0x000000);
        g.globalAlpha(0.7);
        g.fillText(text, x + shadow * 0.6, y + shadow);
        g.globalAlpha(1.0);
        g.fillStyle(0x5d636b);
        g.fillText(text, x + 0.4, y + 0.7);
        g.fillStyle(0xf4f6f8);
        g.fillText(text, x, y);
        g.save();
        g.clip(x - 400.0, y + size * 0.06, 800.0, size);
        g.fillStyle(0xb4bac2);
        g.fillText(text, x, y);
        g.restore();
    }

    // --- The lid --------------------------------------------------------------------------

    void drawLid(Canvas& g) {
        g.fillStyle(0x0a0b0c);
        g.fillRect(0, 0, kEdW, kEdH);
        // The rounded top catching the light, then the lid's face.
        g.linearGradient(0, 0, 0, 24, 0x2b2d31, 0x16171a);
        g.beginPath();
        g.roundRect(0, 0, kEdW, 40, 12);
        g.fill();
        g.linearGradient(0, 24, 0, 96, 0x16171a, 0x0d0e10);
        g.fillRect(0, 24, kEdW, 72);
        tolex(g, 0, 2, kEdW, 94, 101);
        g.fillStyle(0xffffff);
        g.globalAlpha(0.16);
        g.fillRect(12, 1.5, kEdW - 24, 1);
        g.globalAlpha(0.06);
        g.fillRect(4, 4, kEdW - 8, 6);
        // The crease where the top turns down into the face.
        g.fillStyle(0x000000);
        g.globalAlpha(0.45);
        g.fillRect(0, 23, kEdW, 1.2);
        g.fillStyle(0xffffff);
        g.globalAlpha(0.05);
        g.fillRect(0, 24.5, kEdW, 1);
        // The tuck where the lid meets the rail.
        g.fillStyle(0x000000);
        for (int i = 0; i < 4; ++i) {
            g.globalAlpha(0.18 + 0.18 * i);
            g.fillRect(0, 96 + i, kEdW, 1);
        }
        g.globalAlpha(1.0);
        drawScript(g);
        drawReadout(g);
    }

    void drawScript(Canvas& g) {
        g.save();
        g.translate(852, 64);
        g.rotate(-0.07);
        g.serifItalicFont(30);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        chromeText(g, "Seventy Three", 0, 0, 30, 2.2);
        // A glint on the capital's upper curve.
        const double gx = -0.5 * g.measureText("Seventy Three") + 16.0, gy = -10.0;
        g.strokeStyle(0xffffff);
        g.lineCap(LineCap::Round);
        g.lineWidth(0.8);
        g.globalAlpha(0.7);
        g.beginPath();
        g.moveTo(gx - 5.0, gy);
        g.lineTo(gx + 5.0, gy);
        g.moveTo(gx, gy - 3.5);
        g.lineTo(gx, gy + 3.5);
        g.stroke();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.3);
        g.beginPath();
        g.circle(gx, gy, 2.2);
        g.fill();
        g.globalAlpha(1.0);
        g.lineCap(LineCap::Butt);
        g.restore();
    }

    // The lid's readout: what is under the pointer, or the piano at rest.
    void drawReadout(Canvas& g) {
        const double x = 24.0, y = 42.0, w = 236.0, h = 24.0;
        g.fillStyle(0xffffff);
        g.globalAlpha(0.06);
        g.beginPath();
        g.roundRect(x - 0.5, y - 0.5, w + 1, h + 2, 12.5);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, y, 0, y + h, 0x050506, 0x0c0d0f);
        g.beginPath();
        g.roundRect(x, y, w, h, 12);
        g.fill();
        g.strokeStyle(0x26292e);
        g.lineWidth(1);
        g.stroke();
        g.textBaseline(TextBaseline::Middle);
        const double cy = y + h * 0.5 + 0.5;
        const int k = dragging == 1 ? dragKnob : hotKnob;
        const int key = dragging == 2 ? heldKey : hotKey;
        if (k >= 0) {
            g.fillStyle(0x8e949c);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            knobTitle(g, k, x + 14, cy);
            g.fillStyle(knobActive(k) ? 0xeef0f2 : 0x80868e);
            g.monoFont(11);
            g.textAlign(TextAlign::Right);
            knobValue(g, k, x + w - 14, cy);
            return;
        }
        if (hotOs) {
            g.fillStyle(0x8e949c);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            g.fillText("OVERSAMPLING", x + 14, cy);
            g.fillStyle(0xeef0f2);
            g.monoFont(11);
            g.textAlign(TextAlign::Right);
            g.fillText(oversampling.text(), x + w - 14, cy);
            return;
        }
        if (hotMode >= 0 || hotLamp) {
            g.fillStyle(0x8e949c);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            g.fillText("VIBRATO", x + 14, cy);
            g.fillStyle(0xeef0f2);
            g.monoFont(11);
            g.textAlign(TextAlign::Right);
            g.fillText(vibratoMode.text(), x + w - 14, cy);
            return;
        }
        if (key >= 0) {
            const Array<const char*, 12> names = {"C",  "C#", "D",  "D#", "E",  "F",
                                                  "F#", "G",  "G#", "A",  "A#", "B"};
            const int note = kLowKey + key;
            g.fillStyle(0x8e949c);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            g.fillText("KEY", x + 14, cy);
            g.fillStyle(0xeef0f2);
            g.monoFont(11);
            const double nx = x + 44;
            g.fillText(names[note % 12], nx, cy);
            g.fillText(format("%d", idiv(note, 12) - 1), nx + g.measureText(names[note % 12]), cy);
            if (dragging == 2) {
                g.textAlign(TextAlign::Right);
                g.fillText(format("VEL %d", roundToInt(heldVelocity * 127.0)), x + w - 14, cy);
            }
            return;
        }
        // At rest: the model, and a quiet output meter.
        g.fillStyle(0x6b7078);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Left);
        g.fillText(format("STAGE 73  ·  %d VOICES", kVoices), x + 14, cy);
        const double mx = x + w - 70.0, mw = 56.0;
        g.fillStyle(0x1b1d21);
        g.beginPath();
        g.roundRect(mx, cy - 2.5, mw, 5, 2.5);
        g.fill();
        const double level = clamp((outLevel.get() + 48.0) / 48.0, 0.0, 1.0);
        if (level > 0.0) {
            g.linearGradient(mx, 0, mx + mw, 0, 0x7a4a1c, kAccent);
            g.beginPath();
            g.roundRect(mx, cy - 2.5, max(5.0, mw * level), 5, 2.5);
            g.fill();
        }
    }

    // --- The name rail --------------------------------------------------------------------

    void drawRail(Canvas& g) {
        const double top = kRailTop, bottom = kRailBottom;
        g.linearGradient(0, top, 0, top + 34, 0xd6dae0, 0xeef0f4);
        g.fillRect(0, top, kEdW, 34);
        g.linearGradient(0, top + 34, 0, bottom, 0xeef0f4, 0xc4c9d0);
        g.fillRect(0, top + 34, kEdW, bottom - top - 34);
        // The extrusion's ribs.
        g.fillStyle(0xffffff);
        g.globalAlpha(0.45);
        g.beginPath();
        for (double y = top + 2.0; y < bottom - 2.0; y += 3.0) g.rect(0, y, kEdW, 1);
        g.fill();
        g.fillStyle(0x4a5058);
        g.globalAlpha(0.09);
        g.beginPath();
        for (double y = top + 2.0; y < bottom - 2.0; y += 3.0) g.rect(0, y + 1.5, kEdW, 1);
        g.fill();
        // Its seams: under the lid and over the felt.
        g.fillStyle(0x000000);
        for (int i = 0; i < 5; ++i) {
            g.globalAlpha(0.42 - 0.08 * i);
            g.fillRect(0, top + i, kEdW, 1);
        }
        for (int i = 0; i < 4; ++i) {
            g.globalAlpha(0.12 + 0.14 * i);
            g.fillRect(0, bottom - 4 + i, kEdW, 1);
        }
        g.globalAlpha(1.0);
    }

    // A recessed brushed plate with a fine dark border and corner screws.
    void plate(Canvas& g, double x, double y, double w, double h, int seed) {
        g.fillStyle(0xffffff);
        g.globalAlpha(0.7);
        g.beginPath();
        g.roundRect(x - 0.5, y + 0.5, w + 1, h + 1, 6.5);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, y, 0, y + h, 0xe8ebee, 0xd0d4d9);
        g.beginPath();
        g.roundRect(x, y, w, h, 6);
        g.fill();
        brushed(g, x + 2, y + 2, w - 4, h - 4, seed);
        g.fillStyle(0x000000);
        g.globalAlpha(0.13);
        g.fillRect(x + 4, y + 1, w - 8, 1.5);
        g.globalAlpha(0.06);
        g.fillRect(x + 4, y + 2.5, w - 8, 1.5);
        g.globalAlpha(1.0);
        g.strokeStyle(0x3b3f45);
        g.lineWidth(1);
        g.beginPath();
        g.roundRect(x, y, w, h, 6);
        g.stroke();
        screw(g, x + 8, y + 8, 3.2, seed + 1);
        screw(g, x + w - 8, y + 8, 3.2, seed + 2);
        screw(g, x + 8, y + h - 8, 3.2, seed + 3);
        screw(g, x + w - 8, y + h - 8, 3.2, seed + 4);
    }

    void drawPreampPlate(Canvas& g) {
        plate(g, 18, 110, 290, 168, 300);
        // The lettering.
        g.fillStyle(kInk);
        g.textAlign(TextAlign::Left);
        g.textBaseline(TextBaseline::Middle);
        g.serifItalicFont(16);
        g.fillText("MARK I", 33, 140);
        g.boldFont(7.5);
        g.fillText("STAGE PIANO", 34, 158);
        g.fillStyle(kInkFaint);
        g.fillRect(34, 149, 58, 0.8);
        drawJack(g, 128, 156);
        g.fillStyle(kInk);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Center);
        g.fillText("OUTPUT", 128, 196);
        drawOsSwitch(g);
    }

    // The oversampling slide: OFF and 2x either side of a short chrome
    // slot, its lever ribbed across the travel, captioned as the jack is.
    void drawOsSwitch(Canvas& g) {
        const bool on = oversampling.index() == 1;
        const double x = kOsX, y = kOsY;
        const double left = x - 18.0, right = x + 18.0;
        g.linearGradient(left, y - 8, right, y + 8, 0xf6f7f8, 0x777d85);
        g.beginPath();
        g.roundRect(left, y - 8, right - left, 16, 5);
        g.fill();
        g.strokeStyle(0x4a4f56);
        g.lineWidth(0.7);
        g.stroke();
        g.linearGradient(left + 3, 0, right - 3, 0, 0x050506, 0x1d1f23);
        g.beginPath();
        g.roundRect(left + 3.5, y - 3.2, right - left - 7, 6.4, 3);
        g.fill();
        // The stops' names.
        g.textBaseline(TextBaseline::Middle);
        g.boldFont(8);
        g.fillStyle(!on ? kInk : (hotOs ? 0x40454c : 0x7b8189));
        g.textAlign(TextAlign::Right);
        g.fillText("OFF", left - 4, y + 0.5);
        g.fillStyle(on ? kInk : (hotOs ? 0x40454c : 0x7b8189));
        g.textAlign(TextAlign::Left);
        g.fillText("2×", right + 4, y + 0.5);
        g.fillStyle(kInk);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Center);
        g.fillText("OVERSAMPLE", x, 196);
        // The lever.
        const double lx = x + (on ? kOsTravel : -kOsTravel);
        g.fillStyle(0x000000);
        g.globalAlpha(0.35);
        g.beginPath();
        g.roundRect(lx - 6.5, y - 5.5, 14, 13, 3);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, y - 7, 0, y + 6, 0xfdfdfe, 0x7a8088);
        g.beginPath();
        g.roundRect(lx - 7, y - 7, 14, 13, 3);
        g.fill();
        g.strokeStyle(0x454a50);
        g.lineWidth(0.7);
        g.stroke();
        g.strokeStyle(0x5d636a);
        g.lineWidth(0.6);
        for (int j = 0; j < 3; ++j) {
            g.beginPath();
            g.moveTo(lx - 2.5 + j * 2.5, y - 4);
            g.lineTo(lx - 2.5 + j * 2.5, y + 3.5);
            g.stroke();
        }
        if (hotOs) {
            g.strokeStyle(kAccent);
            g.globalAlpha(0.7);
            g.lineWidth(1);
            g.beginPath();
            g.roundRect(left - 1.5, y - 9.5, right - left + 3, 19, 6);
            g.stroke();
            g.globalAlpha(1.0);
        }
    }

    // The quarter-inch output jack: hex nut, knurled collar, the hole.
    void drawJack(Canvas& g, double x, double y) {
        g.fillStyle(0x000000);
        g.globalAlpha(0.22);
        g.beginPath();
        g.circle(x + 1.2, y + 2.4, 14);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(x - 12, y - 12, x + 12, y + 12, 0xfafbfc, 0x7f858d);
        g.beginPath();
        for (int j = 0; j < 6; ++j) {
            const double a = pi / 6.0 + j * pi / 3.0;
            if (j == 0)
                g.moveTo(x + cos(a) * 13.0, y + sin(a) * 13.0);
            else
                g.lineTo(x + cos(a) * 13.0, y + sin(a) * 13.0);
        }
        g.closePath();
        g.fill();
        g.strokeStyle(0x50565d);
        g.lineWidth(0.8);
        g.stroke();
        // Facets: the nut's flats lit from above.
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.6);
        g.beginPath();
        g.moveTo(x + cos(pi * 7.0 / 6.0) * 12.0, y + sin(pi * 7.0 / 6.0) * 12.0);
        g.lineTo(x + cos(pi * 1.5) * 12.0, y + sin(pi * 1.5) * 12.0);
        g.lineTo(x + cos(pi * 11.0 / 6.0) * 12.0, y + sin(pi * 11.0 / 6.0) * 12.0);
        g.stroke();
        g.globalAlpha(1.0);
        // The collar.
        g.radialGradient(x - 3, y - 4, 0.5, 11, 0xf0f2f4, 0x6e747b);
        g.beginPath();
        g.circle(x, y, 8.6);
        g.fill();
        g.strokeStyle(0x3d4248);
        g.lineWidth(0.7);
        for (int j = 0; j < 28; ++j) {
            const double a = twoPi * j / 28.0;
            g.beginPath();
            g.moveTo(x + cos(a) * 6.6, y + sin(a) * 6.6);
            g.lineTo(x + cos(a) * 8.4, y + sin(a) * 8.4);
            g.stroke();
        }
        // The hole.
        g.radialGradient(x + 0.6, y + 1.0, 0.5, 4.8, 0x000000, 0x24272b);
        g.beginPath();
        g.circle(x, y, 4.6);
        g.fill();
        g.strokeStyle(0xc9cdd2);
        g.lineWidth(0.6);
        g.beginPath();
        g.arc(x, y, 4.9, 0.1 * pi, 0.9 * pi);
        g.stroke();
    }

    // The emblem: chrome on black enamel, a little keyboard beneath.
    void drawEmblem(Canvas& g) {
        const double cx = 490.0;
        const double x = cx - 84.0, y = 114.0, w = 168.0, h = 58.0;
        g.fillStyle(0x000000);
        g.globalAlpha(0.28);
        g.beginPath();
        g.roundRect(x + 1.5, y + 3, w, h, 9);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(x, y, x + w * 0.4, y + h * 1.6, 0xfdfdfe, 0x6f757d);
        g.beginPath();
        g.roundRect(x, y, w, h, 9);
        g.fill();
        g.linearGradient(x, y + h, x + w, y, 0x8a9098, 0xe9ecef);
        g.beginPath();
        g.roundRect(x + 2.2, y + 2.2, w - 4.4, h - 4.4, 7);
        g.fill();
        g.strokeStyle(0x454a51);
        g.lineWidth(0.8);
        g.beginPath();
        g.roundRect(x, y, w, h, 9);
        g.stroke();
        // The enamel.
        g.linearGradient(0, y + 4, 0, y + h - 4, 0x1e2024, 0x050506);
        g.beginPath();
        g.roundRect(x + 4.5, y + 4.5, w - 9, h - 9, 5.5);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.07);
        g.beginPath();
        g.roundRect(x + 6, y + 6, w - 12, 12, 4);
        g.fill();
        g.globalAlpha(1.0);
        // The word, with chrome rules either side, stopping short of it.
        g.serifFont(24);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        chromeText(g, "ALDER", cx, y + 23.5, 24, 1.5);
        const double gap = 0.5 * g.measureText("ALDER") + 7.0;
        g.linearGradient(x + 12, 0, cx - gap, 0, 0x2a2d31, 0xdfe3e7);
        g.fillRect(x + 12, y + 23, cx - gap - (x + 12), 1.4);
        g.linearGradient(cx + gap, 0, x + w - 12, 0, 0xdfe3e7, 0x2a2d31);
        g.fillRect(cx + gap, y + 23, x + w - 12 - (cx + gap), 1.4);
        // The little keyboard: two octaves.
        const double kx = cx - 49.0, ky = y + 39.5, kw = 98.0, kh = 9.5;
        const double ww = kw / 14.0;
        g.fillStyle(0xe9e4d6);
        g.fillRect(kx, ky, kw, kh);
        g.fillStyle(0x15161a);
        for (int j = 1; j < 14; ++j) g.fillRect(kx + j * ww - 0.3, ky, 0.6, kh);
        for (int j = 0; j < 14; ++j) {
            const int d = j % 7;
            if (d == 2 || d == 6) continue;
            g.fillRect(kx + (j + 1) * ww - ww * 0.3, ky, ww * 0.6, kh * 0.6);
        }
        g.strokeStyle(0xb8bec5);
        g.lineWidth(0.7);
        g.strokeRect(kx - 0.5, ky - 0.5, kw + 1, kh + 1);
    }

    void drawVoicing(Canvas& g) {
        const double y = 196.0;
        g.fillStyle(kInk);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        g.fillText("V O I C I N G", 490, y);
        g.fillStyle(kInk);
        g.globalAlpha(0.6);
        g.fillRect(334, y - 0.4, 108, 0.8);
        g.fillRect(538, y - 0.4, 108, 0.8);
        g.globalAlpha(1.0);
    }

    void drawStereoPlate(Canvas& g) {
        plate(g, 672, 110, 290, 168, 700);
        g.fillStyle(kInk);
        g.boldFont(8);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        g.fillText("S T E R E O   ·   V I B R A T O", 817, 121);
        drawLamp(g);
        g.fillStyle(kInk);
        g.boldFont(8.5);
        g.fillText("VIBRATO", kLampX, 174);
        drawSwitch(g);
    }

    // The pilot jewel: ruby glass in a chrome bezel, glowing with the sweep.
    void drawLamp(Canvas& g) {
        const double x = kLampX, y = kLampY;
        const bool on = vibratoMode.index() != 0;
        const double glow = on ? 0.45 + 0.55 * clamp(vibLamp.get(), 0.0, 1.0) : 0.0;
        // The halo on the plate.
        if (on) {
            g.fillStyle(0xff7a2a);
            for (int i = 0; i < 6; ++i) {
                g.globalAlpha(0.05 * glow);
                g.beginPath();
                g.circle(x, y, 12.0 + 3.0 * i);
                g.fill();
            }
            g.globalAlpha(1.0);
        }
        // The bezel.
        g.fillStyle(0x000000);
        g.globalAlpha(0.25);
        g.beginPath();
        g.circle(x + 1, y + 2.2, 14.5);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(x - 14, y - 14, x + 12, y + 14, 0xfcfdfd, 0x6c727a);
        g.beginPath();
        g.circle(x, y, 14);
        g.fill();
        g.linearGradient(x - 10, y - 10, x + 10, y + 10, 0x6f757c, 0xf1f3f5);
        g.beginPath();
        g.circle(x, y, 11.6);
        g.fill();
        g.strokeStyle(0x4a4f56);
        g.lineWidth(0.7);
        g.beginPath();
        g.circle(x, y, 14);
        g.stroke();
        // The glass.
        const int rim = mixColour(0x3a0507, 0xb01810, glow);
        const int core = mixColour(0x8c1a1c, 0xffd27a, glow);
        g.radialGradient(x - 1.2, y - 1.5, 0.5, 10.5, core, rim);
        g.beginPath();
        g.circle(x, y, 9.6);
        g.fill();
        // Its facets.
        g.strokeStyle(0xffffff);
        g.lineWidth(0.6);
        g.globalAlpha(0.18 + 0.12 * glow);
        g.beginPath();
        for (int j = 0; j < 8; ++j) {
            const double a = j * pi / 4.0 + pi / 8.0;
            if (j == 0)
                g.moveTo(x + cos(a) * 5.2, y + sin(a) * 5.2);
            else
                g.lineTo(x + cos(a) * 5.2, y + sin(a) * 5.2);
        }
        g.closePath();
        g.stroke();
        for (int j = 0; j < 8; ++j) {
            const double a = j * pi / 4.0 + pi / 8.0;
            g.beginPath();
            g.moveTo(x + cos(a) * 5.2, y + sin(a) * 5.2);
            g.lineTo(x + cos(a) * 9.4, y + sin(a) * 9.4);
            g.stroke();
        }
        g.fillStyle(0xffffff);
        g.globalAlpha(0.75);
        g.beginPath();
        g.ellipse(x - 3.4, y - 4.2, 2.6, 1.5);
        g.fill();
        g.globalAlpha(1.0);
    }

    // The three-position switch, OFF at the top, with its chrome lever.
    void drawSwitch(Canvas& g) {
        const int mode = vibratoMode.index();
        const double x = kSwitchX;
        const double top = switchY[0] - 11.0, bottom = switchY[2] + 11.0;
        g.linearGradient(x - 8, top, x + 8, bottom, 0xf6f7f8, 0x777d85);
        g.beginPath();
        g.roundRect(x - 8, top, 16, bottom - top, 5);
        g.fill();
        g.strokeStyle(0x4a4f56);
        g.lineWidth(0.7);
        g.stroke();
        g.linearGradient(0, top + 3, 0, bottom - 3, 0x050506, 0x1d1f23);
        g.beginPath();
        g.roundRect(x - 3.2, top + 3.5, 6.4, bottom - top - 7, 3);
        g.fill();
        // The detent ticks and the positions' names.
        g.textAlign(TextAlign::Left);
        g.textBaseline(TextBaseline::Middle);
        g.boldFont(8);
        const Array<const char*, 3> names = {"OFF", "PER-NOTE", "SUITCASE"};
        for (int j = 0; j < 3; ++j) {
            const double y = switchY[j];
            g.fillStyle(kInkFaint);
            g.fillRect(x + 10, y - 0.4, 4, 0.8);
            g.fillStyle(j == mode ? kInk : (j == hotMode ? 0x40454c : 0x7b8189));
            g.fillText(names[j], x + 18, y + 0.5);
        }
        // The lever.
        const double ly = switchY[clamp(mode, 0, 2)];
        g.fillStyle(0x000000);
        g.globalAlpha(0.35);
        g.beginPath();
        g.roundRect(x - 6.5, ly - 5.5, 14, 13, 3);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, ly - 7, 0, ly + 6, 0xfdfdfe, 0x7a8088);
        g.beginPath();
        g.roundRect(x - 7, ly - 7, 14, 13, 3);
        g.fill();
        g.strokeStyle(0x454a50);
        g.lineWidth(0.7);
        g.stroke();
        g.strokeStyle(0x5d636a);
        g.lineWidth(0.6);
        for (int j = 0; j < 3; ++j) {
            g.beginPath();
            g.moveTo(x - 4.5, ly - 3 + j * 2.5);
            g.lineTo(x + 4.5, ly - 3 + j * 2.5);
            g.stroke();
        }
        if (hotMode >= 0) {
            g.strokeStyle(kAccent);
            g.globalAlpha(0.7);
            g.lineWidth(1);
            g.beginPath();
            g.roundRect(x - 9.5, top - 1.5, 19, bottom - top + 3, 6);
            g.stroke();
            g.globalAlpha(1.0);
        }
    }

    // --- A knob ---------------------------------------------------------------------------
    //
    // Silkscreened ticks from 7 to 5 o'clock, a flared brushed-silver skirt
    // and a fluted black cap with its white line running onto the skirt.

    void drawKnob(Canvas& g, int k) {
        const double x = knobX[k], y = knobY[k], r = knobR[k];
        const bool hot = k == hotKnob || (dragging == 1 && k == dragKnob);
        const double fade = knobActive(k) ? 1.0 : 0.42;
        const double start = 0.75 * pi, sweep = 1.5 * pi;
        // Ticks.
        g.strokeStyle(kInk);
        g.lineCap(LineCap::Round);
        g.globalAlpha(fade);
        for (int t = 0; t <= 10; ++t) {
            const double a = start + sweep * t / 10.0;
            const bool longTick = t == 0 || t == 10 || (t == 5 && knobBipolar(k));
            const double r0 = r + 3.5;
            const double r1 = r + (longTick ? 9.0 : 6.5);
            g.lineWidth(longTick ? 1.4 : 1.0);
            g.beginPath();
            g.moveTo(x + cos(a) * r0, y + sin(a) * r0);
            g.lineTo(x + cos(a) * r1, y + sin(a) * r1);
            g.stroke();
        }
        // Its shadow on the rail.
        g.fillStyle(0x000000);
        g.globalAlpha(0.13 * fade);
        g.beginPath();
        g.circle(x + 1.6, y + 3.4, r + 2.2);
        g.fill();
        g.globalAlpha(0.22 * fade);
        g.beginPath();
        g.circle(x + 0.8, y + 1.8, r + 0.8);
        g.fill();
        // The skirt: a cone of brushed metal, two bright lobes and the light
        // from above.
        g.globalAlpha(fade);
        const int n = 32;
        for (int j = 0; j < n; ++j) {
            const double a0 = twoPi * j / n;
            const double a1 = twoPi * (j + 1) / n + 0.02;
            const double am = 0.5 * (a0 + a1);
            const double lum = 0.52 + 0.28 * cos(2.0 * (am + 0.95)) - 0.2 * sin(am);
            g.fillStyle(mixColour(0x7c838b, 0xfafbfc, lum));
            g.beginPath();
            g.moveTo(x, y);
            g.arc(x, y, r, a0, a1);
            g.closePath();
            g.fill();
        }
        // Lathe rings.
        g.strokeStyle(0x5e646b);
        g.lineWidth(0.5);
        g.globalAlpha(0.18 * fade);
        for (int j = 0; j < 3; ++j) {
            g.beginPath();
            g.circle(x, y, r * (0.72 + 0.09 * j));
            g.stroke();
        }
        // The rim.
        g.globalAlpha(fade);
        g.strokeStyle(0x50565d);
        g.lineWidth(0.8);
        g.beginPath();
        g.circle(x, y, r);
        g.stroke();
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.75 * fade);
        g.lineWidth(1);
        g.beginPath();
        g.arc(x, y, r - 1.0, 1.05 * pi, 1.95 * pi);
        g.stroke();
        // The cap: its shadow, its flutes, its face.
        const double rc = r * 0.6;
        g.fillStyle(0x000000);
        g.globalAlpha(0.4 * fade);
        g.beginPath();
        g.circle(x + 0.7, y + 1.6, rc + 1.2);
        g.fill();
        g.globalAlpha(fade);
        g.fillStyle(0x121316);
        g.beginPath();
        for (int j = 0; j <= 64; ++j) {
            const double a = twoPi * j / 64.0;
            const double rr = rc - 0.9 * (0.5 + 0.5 * cos(16.0 * a));
            if (j == 0)
                g.moveTo(x + cos(a) * rr, y + sin(a) * rr);
            else
                g.lineTo(x + cos(a) * rr, y + sin(a) * rr);
        }
        g.closePath();
        g.fill();
        g.strokeStyle(0xffffff);
        g.lineWidth(0.7);
        for (int j = 0; j < 16; ++j) {
            const double a = twoPi * (j + 0.5) / 16.0;
            const double lit = max(0.0, -sin(a - 0.4));
            g.globalAlpha((0.05 + 0.3 * lit) * fade);
            g.beginPath();
            g.moveTo(x + cos(a) * rc * 0.8, y + sin(a) * rc * 0.8);
            g.lineTo(x + cos(a) * (rc - 0.6), y + sin(a) * (rc - 0.6));
            g.stroke();
        }
        g.globalAlpha(fade);
        g.radialGradient(x - rc * 0.3, y - rc * 0.35, 0.5, rc * 1.1, 0x3b3e44, 0x0d0e10);
        g.beginPath();
        g.circle(x, y, rc * 0.76);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.14 * fade);
        g.beginPath();
        g.ellipse(x - rc * 0.18, y - rc * 0.4, rc * 0.42, rc * 0.2);
        g.fill();
        // The pointer: white, edged dark where it crosses the silver.
        const double a = start + sweep * clamp(knobNorm(k), 0.0, 1.0);
        const double ca = cos(a), sa = sin(a);
        g.globalAlpha(fade);
        g.lineCap(LineCap::Round);
        g.strokeStyle(0x08090a);
        g.lineWidth(3.6);
        g.beginPath();
        g.moveTo(x + ca * rc * 0.82, y + sa * rc * 0.82);
        g.lineTo(x + ca * (r - 1.6), y + sa * (r - 1.6));
        g.stroke();
        g.strokeStyle(0xf6f6f2);
        g.lineWidth(1.8);
        g.beginPath();
        g.moveTo(x + ca * rc * 0.25, y + sa * rc * 0.25);
        g.lineTo(x + ca * (r - 2.0), y + sa * (r - 2.0));
        g.stroke();
        if (hot) {
            g.strokeStyle(kAccent);
            g.globalAlpha(0.85);
            g.lineWidth(1.4);
            g.beginPath();
            g.circle(x, y, r + 1.6);
            g.stroke();
        }
        // The name.
        g.globalAlpha(fade);
        g.fillStyle(hot ? 0x000000 : kInk);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        knobLabel(g, k, x, y + r + 16.0);
        g.globalAlpha(1.0);
        g.lineCap(LineCap::Butt);
    }

    // --- The felt, the case and the keys ------------------------------------------------

    void drawFelt(Canvas& g) {
        const double y = kRailBottom;
        g.linearGradient(0, y, 0, y + 5, 0x7e1217, 0xb92026);
        g.fillRect(kKeysLeft, y, kKeysRight - kKeysLeft, 5);
        g.linearGradient(0, y + 5, 0, y + 10, 0xb92026, 0x680e12);
        g.fillRect(kKeysLeft, y + 5, kKeysRight - kKeysLeft, 5);
        // Its fibres.
        const int count = 700;
        const double span = kKeysRight - kKeysLeft;
        g.fillStyle(0xff8a80);
        g.globalAlpha(0.12);
        g.beginPath();
        for (int i = 0; i < count; ++i)
            g.rect(kKeysLeft + grainAt(i + 20011) * span, y + 1 + grainAt(i + 23011) * 8, 1.6, 0.6);
        g.fill();
        g.fillStyle(0x2a0204);
        g.globalAlpha(0.25);
        g.beginPath();
        for (int i = 0; i < count; ++i)
            g.rect(kKeysLeft + grainAt(i + 27011) * span, y + 1 + grainAt(i + 29011) * 8, 1.4, 0.6);
        g.fill();
        g.globalAlpha(1.0);
    }

    void drawCase(Canvas& g) {
        const double y = kRailBottom;
        g.linearGradient(0, y, 0, kEdH, 0x17181b, 0x0b0c0d);
        g.fillRect(0, y, kKeysLeft, kEdH - y);
        g.fillRect(kKeysRight, y, kEdW - kKeysRight, kEdH - y);
        g.linearGradient(0, kKeysBottom, 0, kEdH, 0x1a1b1e, 0x0a0b0c);
        g.fillRect(0, kKeysBottom, kEdW, kEdH - kKeysBottom);
        tolex(g, 0, y, kKeysLeft, kEdH - y, 4001);
        tolex(g, kKeysRight, y, kEdW - kKeysRight, kEdH - y, 5003);
        tolex(g, kKeysLeft, kKeysBottom, kKeysRight - kKeysLeft, kEdH - kKeysBottom, 6007);
        // The cheeks' inner edges and the key slip's lip.
        g.fillStyle(0xffffff);
        g.globalAlpha(0.1);
        g.fillRect(kKeysLeft - 2, y, 1, kKeysBottom - y);
        g.fillRect(kKeysRight + 1, y, 1, kKeysBottom - y);
        g.globalAlpha(0.14);
        g.fillRect(kKeysLeft, kKeysBottom + 1.5, kKeysRight - kKeysLeft, 1);
        g.globalAlpha(1.0);
    }

    void drawKeys(Canvas& g) {
        const double top = kKeysTop, bottom = kKeysBottom;
        g.fillStyle(0x2b2621);
        g.fillRect(kKeysLeft, top, kKeysRight - kKeysLeft, bottom - top);
        for (int k = 0; k < kKeys; ++k)
            if (!keyBlack[k]) drawWhiteKey(g, k);
        // The felt's shadow across the tops of the keys.
        g.fillStyle(0x1a0405);
        for (int i = 0; i < 8; ++i) {
            g.globalAlpha(0.3 * (1.0 - i / 8.0));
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
        for (int i = 0; i < 3; ++i) {
            g.globalAlpha(0.25 - 0.08 * i);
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
        if (down)
            g.linearGradient(0, top, 0, lipTop, 0xe9e3d3, 0xdad2bf);
        else
            g.linearGradient(0, top, 0, lipTop, 0xf6f2e8, 0xe5dfd0);
        g.fillRect(x, top, w, lipTop - top);
        // The front lip, a little rounded.
        g.linearGradient(0, lipTop, 0, bottom, down ? 0xd8d0bb : 0xf1ece0, 0xb9b09a);
        g.beginPath();
        g.roundRect(x, lipTop, w, bottom - lipTop - 0.5, 1.8);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(down ? 0.35 : 0.85);
        g.fillRect(x + 0.5, lipTop, w - 1, 0.8);
        g.globalAlpha(1.0);
        // A key pressed sits lower, in the shade of its neighbours.
        if (down) {
            g.fillStyle(0x000000);
            g.globalAlpha(0.18);
            g.fillRect(x, top, 1.2, lipTop - top);
            g.fillRect(x + w - 1.2, top, 1.2, lipTop - top);
            g.fillStyle(kAccent);
            g.globalAlpha(0.04 + 0.1 * lv);
            g.fillRect(x, top, w, bottom - top - 0.5);
            g.globalAlpha(1.0);
        } else {
            g.fillStyle(0xffffff);
            g.globalAlpha(0.5);
            g.fillRect(x + 0.4, top, 0.8, lipTop - top);
            g.globalAlpha(1.0);
        }
        // The octave's C.
        const int note = kLowKey + k;
        if (note % 12 == 0) {
            g.fillStyle(down ? 0x9a8f78 : 0xb3aa95);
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
        g.fillStyle(0x060607);
        g.beginPath();
        g.roundRect(x, top - 2, w, kBlackLength + 2, 1.6);
        g.fill();
        // The top face, lighter towards the player.
        g.linearGradient(0, top, 0, faceEnd, down ? 0x101114 : 0x141518,
                         down ? 0x24262b : 0x2c2e34);
        g.beginPath();
        g.roundRect(x + 1.4, top, w - 2.8, faceEnd - top, 1.2);
        g.fill();
        // The front bevel.
        g.linearGradient(0, faceEnd, 0, end, 0x3a3d44, 0x0a0a0c);
        g.beginPath();
        g.roundRect(x + 0.8, faceEnd, w - 1.6, end - faceEnd - 0.6, 1.4);
        g.fill();
        // Speculars: down the left edge, and along the face's end.
        g.fillStyle(0xffffff);
        g.globalAlpha(down ? 0.1 : 0.2);
        g.fillRect(x + 1.6, top + 4, 0.8, faceEnd - top - 6);
        g.globalAlpha(down ? 0.12 : 0.3);
        g.fillRect(x + 2, faceEnd - 1.2, w - 4, 0.8);
        if (down) {
            g.fillStyle(kAccent);
            g.globalAlpha(0.02 + 0.05 * lv);
            g.fillRect(x + 1.4, top, w - 2.8, faceEnd - top);
        }
        g.globalAlpha(1.0);
    }

    // Polished chrome guards on the case's lower corners.
    void drawCorners(Canvas& g) {
        for (int side = 0; side < 2; ++side) {
            const double x0 = side == 0 ? 0.0 : kEdW;
            const double dir = side == 0 ? 1.0 : -1.0;
            const double inner = x0 + dir * 30.0;
            const double y0 = 404.0;
            g.fillStyle(0x000000);
            g.globalAlpha(0.4);
            g.beginPath();
            g.moveTo(x0, y0 - 1);
            g.lineTo(inner - dir * 10.0, y0 - 1);
            g.quadraticCurveTo(inner + dir * 2.0, y0 - 1, inner + dir * 2.0, y0 + 11.0);
            g.lineTo(inner + dir * 2.0, kEdH);
            g.lineTo(x0, kEdH);
            g.closePath();
            g.fill();
            g.globalAlpha(1.0);
            g.linearGradient(x0, y0, inner, kEdH, side == 0 ? 0xfafbfc : 0xd5d9de,
                             side == 0 ? 0x6b7179 : 0x5f656c);
            g.beginPath();
            g.moveTo(x0, y0);
            g.lineTo(inner - dir * 10.0, y0);
            g.quadraticCurveTo(inner, y0, inner, y0 + 10.0);
            g.lineTo(inner, kEdH);
            g.lineTo(x0, kEdH);
            g.closePath();
            g.fill();
            g.strokeStyle(0x3d4248);
            g.lineWidth(0.8);
            g.stroke();
            // The polish: the bend's highlight, a bright band and the case's
            // dark reflection low down.
            g.strokeStyle(0xffffff);
            g.globalAlpha(0.8);
            g.lineWidth(1.2);
            g.beginPath();
            g.moveTo(x0 + dir * 1.0, y0 + 1.6);
            g.lineTo(inner - dir * 10.0, y0 + 1.6);
            g.quadraticCurveTo(inner - dir * 1.6, y0 + 1.6, inner - dir * 1.6, y0 + 10.0);
            g.lineTo(inner - dir * 1.6, y0 + 18.0);
            g.stroke();
            g.fillStyle(0xffffff);
            g.globalAlpha(0.35);
            g.beginPath();
            g.ellipse(x0 + dir * 12.0, y0 + 9.0, 9.0, 3.0);
            g.fill();
            g.fillStyle(0x15171a);
            g.globalAlpha(0.3);
            g.fillRect(side == 0 ? x0 : inner, 441.0, 30.0, 4.0);
            g.globalAlpha(1.0);
            screw(g, x0 + dir * 14.5, 428.0, 4.6, 911 + side);
        }
    }

    void draw(Canvas& g) {
        layoutKeys();
        drawLid(g);
        drawRail(g);
        drawPreampPlate(g);
        drawEmblem(g);
        drawVoicing(g);
        drawStereoPlate(g);
        for (int k = 0; k < kKnobs; ++k) drawKnob(g, k);
        drawCase(g);
        drawFelt(g);
        drawKeys(g);
        drawCorners(g);
    }

    // --- The pointer ----------------------------------------------------------------------

    void pointer(const Pointer& p) {
        layoutKeys();
        const PointerAction a = p.action();
        const double fine = p.shift() ? 0.2 : 1.0;
        if (a == PointerAction::Leave) {
            hotKnob = -1;
            hotMode = -1;
            hotKey = -1;
            hotLamp = false;
            hotOs = false;
            return;
        }
        if (a == PointerAction::Move) {
            hover(p);
            return;
        }
        if (a == PointerAction::Press) {
            pressed(p);
            return;
        }
        if (a == PointerAction::Drag) {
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
        if (a == PointerAction::Release) {
            if (dragging == 2 && heldKey >= 0) playNote(kLowKey + heldKey, 0.0, false);
            dragging = 0;
            dragKnob = -1;
            heldKey = -1;
            hover(p);
            return;
        }
        if (a == PointerAction::Wheel) {
            const int k = knobAt(p.x(), p.y());
            if (k >= 0) knobSet(k, 1, knobNorm(k) + p.wheel() * 0.025 * fine);
        }
    }

    void hover(const Pointer& p) {
        const double x = p.x(), y = p.y();
        hotKnob = knobAt(x, y);
        hotMode = modeAt(x, y);
        hotKey = keyAt(x, y);
        hotLamp = p.within(kLampX, kLampY, 15);
        hotOs = osAt(x, y);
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
        const int m = modeAt(x, y);
        if (m >= 0) {
            vibratoMode.edit(m);
            return;
        }
        if (osAt(x, y)) {
            oversampling.edit(oversampling.index() == 1 ? 0 : 1);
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
