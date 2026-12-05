// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Rowan, an electric bass: a vintage dual-pickup neck-through bass (a long
// 33.25-inch scale, a single-coil pickup at the neck and one near the
// bridge) synthesized from physics, with no samples.
//
// Each note is a plucked string: two digital waveguide loops, one for each
// polarization of the string's motion, detuned a fraction of a hertz and
// softly coupled at the bridge, each with a loss filter fitted to the
// measured decay of every partial and a dispersion allpass cascade fitted to
// the string's stiffness. A pluck fills the loop with the string's shape at
// release, a triangle at the finger (or a wider, softer thumb) smoothed to
// the measured spectral tilt. Two pickup taps read the displacement where
// the pickups sit, 209 mm and 52 mm from the bridge, so their comb filters
// follow every fret. The bridge pickup sees its string through a magnetic
// nonlinearity, the snarl of a hard pluck; both are velocity sensors.
//
// The numbers below are fits to measurements of a sampled instrument of this
// kind (four strings, six finger velocities, three thumb velocities and
// palm mutes, both pickups recorded apart): inharmonicity per string and
// fret, loss per register, pluck points, the pickups' places and electrical
// response, the pitch glide of a hard pluck, the clank of the frets, the
// bridge pickup's growl and the levels of each velocity.
//
// Per voice at the strings' rate (the session's, or twice it with
// Oversampling at 2x), then the pickups' circuits (fitted EQ, passive tone
// controls, the bridge's bass-cut capacitor), the 3-way selector and
// volumes, mono or split stereo (neck left, bridge right), a tube preamp's
// drive, down to the session's rate when oversampled, the amp's three
// bands, a cabinet and the volume.
//
// A pluck costs little on the audio thread: the shape's partials go through
// one small inverse FFT, the dispersion comes from a table worked out in
// prepare() for every string and semitone, and the loop's filters warm up
// over a few milliseconds only.

constexpr int kVoices = 16;
constexpr int kTick = 16;                  // frames between a voice's control updates
constexpr double kSlideRate = 0.5;         // the loop's fastest change in length, samples a sample
constexpr double kDispersionSlew = 300.0;  // the dispersion's fastest slide down, semitones/s
constexpr int kStrings = 4;                // E A D G
constexpr int kSections = 6;    // the most dispersion allpass sections (biquads) in a loop
constexpr int kFit = 24;        // partials the dispersion is fitted at
constexpr int kPartials = 200;  // the most partials in a pluck's shape
constexpr int kFftMax = 512;    // the shape's inverse FFT: up to 4 points per partial
constexpr int kShapeStride = kFftMax + 4;  // a voice's copy of it
constexpr int kTableFrets = 100;           // dispersion table: semitones per string
constexpr double kTableLow = -27.0;        // its lowest fret (below the open string, for glides)
constexpr int kWarm = 64;     // the loop filters' warm-up beyond the dispersion's delay
constexpr int kAnchors = 17;  // loss-filter anchors, MIDI 21 to 85, every 4
constexpr double kScaleMm = 844.55;
constexpr double kNeckMm = 209.0;
constexpr double kBridgeMm = 52.0;
constexpr double kLowestHz = 20.0;  // the longest loop prepared for
constexpr double kRefRate = 96000.0;
constexpr double kHorizontal = 0.35;  // the pickups' sense of horizontal motion
constexpr double kCoupling = 0.0015;  // radians of polarization exchange each pass
constexpr double kOut = 0.56;         // overall level of the pickups
constexpr double kOutTrimDb = -6.0;   // output trim to match the other stock instruments
constexpr double kBridgeGain = 0.87;  // the bridge pickup against the neck
constexpr double kKnee = 0.02;        // bridge pickup: displacement where its gain steps up
constexpr double kKneeWidth = 0.006;  // how sharply
constexpr double kKneeGain = 0.2;     // its extra gain past the knee, at 100% Growl
constexpr double kBridgeGive = 0.31;  // bridge channel: where its positive peaks bend (Growl 100%)
constexpr double kClank = 0.35;       // fret clank against the pluck
constexpr double kClankLoop = 0.3;    // the share of it that rings on in the string

// The loop's gain changes by at most this share of a radian of the
// fundamental a sample: a faster change is a seam in the string's shape,
// which the pickups (velocity sensors) hear as a thump.
constexpr double kGainSlew = 0.5;
constexpr double kChokeSeconds = 0.003;  // a choke's damping comes on over this long
constexpr double kRestSeconds = 0.0015;  // a stolen or restarted voice's tail
constexpr double kTapHz = 196.0;         // below G3 a hammer-on's tap falls with the pitch

// A second-order allpass with its poles at radius r and angle theta, on
// both polarizations at once: one section of the dispersion. A normalized
// lattice: each of its two stages is a rotation, so it neither adds nor
// takes energy however fast its coefficients move in a slide. (A direct
// form's state is scaled by its coefficients; swept down a glide it pumps
// energy into the string.) a1 and a2 are its direct form's, for the phase.
// The sections of a voice share ap[0]'s coefficients.
struct AllpassPair {
    double a1 = 0.0;
    double a2 = 0.0;
    double k1 = 0.0;  // the stages' reflections and their cosines
    double c1 = 1.0;
    double k2 = 0.0;
    double c2 = 1.0;
    double v1 = 0.0;
    double v2 = 0.0;
    double h1 = 0.0;
    double h2 = 0.0;

    void set(double r, double theta) {
        a1 = -2.0 * r * cos(theta);
        a2 = r * r;
        k2 = a2;
        k1 = a1 / (1.0 + a2);
        c1 = sqrt(1.0 - k1 * k1);
        c2 = sqrt(1.0 - k2 * k2);
    }
    void clear() {
        v1 = 0.0;
        v2 = 0.0;
        h1 = 0.0;
        h2 = 0.0;
    }
};

// The phase of an allpass section (a1, a2) at w, from cos and sin of w and
// 2w. Its denominator's two factors each keep a positive real part, so the
// angle needs no unwrapping.
double sectionPhase(double a1, double a2, double c1, double s1, double c2, double s2, double w) {
    const double re = 1.0 + a1 * c1 + a2 * c2;
    const double im = -(a1 * s1 + a2 * s2);
    return -2.0 * w - 2.0 * atan2(im, re);
}

// A biquad whose coefficients the voice knows, so that its phase at the
// fundamental can be counted in the loop's length.
struct Section {
    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;
    double z1 = 0.0;
    double z2 = 0.0;

    double process(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void clear() {
        z1 = 0.0;
        z2 = 0.0;
    }
    // A high shelf (Q 0.7071) at hz on a loop running at rate.
    void highShelf(double hz, double gainDb, double rate) {
        const double A = exp2(gainDb / 40.0 * 3.321928094887362);
        const double w = twoPi * min(hz, 0.45 * rate) / rate;
        const double c = cos(w);
        const double sa = 2.0 * sqrt(A) * sin(w) / (2.0 * 0.7071067811865476);
        const double a0 = (A + 1.0) - (A - 1.0) * c + sa;
        b0 = A * ((A + 1.0) + (A - 1.0) * c + sa) / a0;
        b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * c) / a0;
        b2 = A * ((A + 1.0) + (A - 1.0) * c - sa) / a0;
        a1 = 2.0 * ((A - 1.0) - (A + 1.0) * c) / a0;
        a2 = ((A + 1.0) - (A - 1.0) * c - sa) / a0;
    }
    // A lowpass and a highpass (the cookbook's) at hz on a loop running at
    // rate, held below its Nyquist frequency.
    void lowpass(double hz, double q, double rate) {
        const double w = twoPi * min(hz, 0.45 * rate) / rate;
        const double c = cos(w);
        const double al = sin(w) / (2.0 * q);
        const double a0 = 1.0 + al;
        b0 = 0.5 * (1.0 - c) / a0;
        b1 = (1.0 - c) / a0;
        b2 = b0;
        a1 = -2.0 * c / a0;
        a2 = (1.0 - al) / a0;
    }
    void highpass(double hz, double q, double rate) {
        const double w = twoPi * min(hz, 0.45 * rate) / rate;
        const double c = cos(w);
        const double al = sin(w) / (2.0 * q);
        const double a0 = 1.0 + al;
        b0 = 0.5 * (1.0 + c) / a0;
        b1 = -(1.0 + c) / a0;
        b2 = b0;
        a1 = -2.0 * c / a0;
        a2 = (1.0 - al) / a0;
    }
    // Its gain and phase at w, from cos and sin of w and 2w.
    double magnitudeAt(double c1, double s1, double c2, double s2) const {
        const double nr = b0 + b1 * c1 + b2 * c2;
        const double ni = -(b1 * s1 + b2 * s2);
        const double dr = 1.0 + a1 * c1 + a2 * c2;
        const double di = -(a1 * s1 + a2 * s2);
        return sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
    }
    double phaseAt(double c1, double s1, double c2, double s2) const {
        const double nr = b0 + b1 * c1 + b2 * c2;
        const double ni = -(b1 * s1 + b2 * s2);
        const double dr = 1.0 + a1 * c1 + a2 * c2;
        const double di = -(a1 * s1 + a2 * s2);
        return atan2(ni, nr) - atan2(di, dr);
    }
    double magnitude(double w) const {
        const double nr = b0 + b1 * cos(w) + b2 * cos(2.0 * w);
        const double ni = -(b1 * sin(w) + b2 * sin(2.0 * w));
        const double dr = 1.0 + a1 * cos(w) + a2 * cos(2.0 * w);
        const double di = -(a1 * sin(w) + a2 * sin(2.0 * w));
        return sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
    }
    double phase(double w) const {
        const double nr = b0 + b1 * cos(w) + b2 * cos(2.0 * w);
        const double ni = -(b1 * sin(w) + b2 * sin(2.0 * w));
        const double dr = 1.0 + a1 * cos(w) + a2 * cos(2.0 * w);
        const double di = -(a1 * sin(w) + a2 * sin(2.0 * w));
        return atan2(ni, nr) - atan2(di, dr);
    }
};

// The phase of the one-pole lowpass y += c (x - y) at w.
double onePolePhase(double c, double w) {
    const double p = 1.0 - c;
    return -atan2(p * sin(w), 1.0 - p * cos(w));
}

double onePoleMagnitude(double c, double w) {
    const double p = 1.0 - c;
    return c / sqrt(1.0 - 2.0 * p * cos(w) + p * p);
}

// x up to lo, then bending smoothly towards hi.
double softLimit(double x, double lo, double hi) {
    if (x <= lo) return x;
    return lo + (hi - lo) * tanh((x - lo) / (hi - lo));
}

struct Voice {
    bool active = false;
    bool released = false;
    bool choked = false;
    int key = 40;
    int string = 0;
    int tick = 0;
    int n = 0;           // samples at the string's rate since the pluck
    int fadeN = 16;      // the onset's fade, samples
    double fadeK = 2.0;  // its cosine's recurrence
    double fadeC = 1.0;
    double fadeWas = 1.0;
    double fret = 0.0;     // the fretted position, follows the pitch
    double readV = 100.0;  // the loops' read delays, samples
    double readH = 100.0;
    double tapRef = 4.0;    // the pickups' common reference offset
    double neckHalf = 1.0;  // half the neck tap pair's spacing
    double bridgeHalf = 1.0;
    // Their steps each sample, ramping to the next control update: a delay
    // that jumped would click into the loop.
    double stepReadV = 0.0;
    double stepReadH = 0.0;
    double stepNeck = 0.0;
    double stepBridge = 0.0;
    bool jump = true;        // the first update sets them outright
    double periodV = 100.0;  // the loops' periods now, samples
    double periodH = 100.0;
    double detuneHz = 0.2;  // the horizontal polarization's detuning
    double rotC = 1.0;
    double rotS = 0.0;
    double lossG = 1.0;  // the loop's gain at the fundamental
    double stepLossG = 0.0;
    double dampC = 1.0;  // the damper's lowpass (1: open)
    double dampV = 0.0;
    double dampH = 0.0;
    int sections = 0;  // dispersion sections in use
    Array<AllpassPair, kSections> ap;
    Section shelf1V;
    Section shelf2V;
    Section shelf1H;
    Section shelf2H;
    Section clankHigh;  // the clank's band of noise
    Section clankLow;
    // What the loop's filters were last designed for, and what came of it:
    // a pitch that has moved less than 0.05% keeps them.
    double hzDesigned = 0.0;
    double hzFretDesigned = 0.0;
    double dispFret = 0.0;  // the fret the dispersion is for (behind a fast slide down)
    double dispDesigned = -1e9;
    double susDesigned = 0.0;
    double shelvesAt = 1.0;        // the shelves' gain at the fundamental
    double tauFixed = 0.0;         // the shelves' and the dispersion's delay there, samples
    double dispersionDelay = 0.0;  // the dispersion's alone
    double decayPass = 0.0;        // the measured decay, dB/s, Sustain applied
    double keyGain = 1.0;          // the level by key at the fretted pitch
    double amp = 1.0;              // the pluck's displacement (1 at the hardest finger pluck)
    double baseGain = 0.0;         // its level at the output, by velocity and style
    double bridgeTrim = 1.0;       // the bridge pickup's share: its magnet saturates on hard plucks
    double gainV = 0.0;            // with the level by key and the note's volume expression
    double stepGainV = 0.0;        // ramping to the next control update
    double vel = 0.5;
    double style = 0.0;
    double e0 = 1e-9;  // the loop's energy at the pluck
    double energy = 0.0;
    double energyK =
        0.001;  // its smoothing: over four periods, so its ripple cannot wobble the pitch
    double glideFast = 0.0;  // the pitch glide's two parts, cents
    double glideSlow = 0.0;
    double mulFast = 1.0;
    double mulSlow = 1.0;
    double clankAmp = 0.0;
    double clankStart = 0.0;  // the clank's level at the pluck
    double clankMul = 1.0;
    double clankRise = 0.0;
    double clankRiseK = 1.0;
    double touchAmp = 0.0;
    double touchMul = 1.0;
    double bumpAmp = 0.0;  // a hammer-on's tap (Legato)
    int bumpN = 0;
    int bumpLen = 1;
    double releaseDamp = 0.0;
    double chokeDamp = 0.0;      // the choke's damping coming on, 0 to 1
    double releaseRate = 300.0;  // dB/s once the fretting hand lets go
    int write = 0;               // where its rings were last written
    int shapeM = 16;             // its pluck's shape: points, periods and displacement
    double shapeNV = 100.0;
    double shapeNH = 100.0;
    double shapeAmp = 0.0;
    double shapeScaleV = 1.0;  // points a sample: M / period
    double shapeScaleH = 1.0;
    bool young = true;      // a read may reach back before the pluck: history() serves it
    double prevNeck = 0.0;  // the taps' last displacements
    double prevBridge = 0.0;
    double prevShaped = 0.0;
    double lastN = 0.0;  // what it last added to each bus
    double lastB = 0.0;
    int restW = 0;  // where those were last written into its history (histN, histB)
    double shown = 0.0;
};

struct Rowan : Instrument {
    static constexpr Info info = {
        .name = "Rowan",
        .id = "com.suppleaudio.rowan",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Electric bass: synthesized dual-pickup neck-through bass with coupled waveguide "
            "strings, finger-to-thumb pluck morph, fret clank, bridge magnetic growl, palm mute, "
            "split-pickup stereo, and bass amp.",
        .features = {"synthesizer"},
        .voices = kVoices};

    // --- Pickups ------------------------------------------------------------------------

    Param pickup =
        choice("Pickup", {"Neck", "Both", "Bridge"}, 1)
            .keys({"neck", "both", "bridge"})
            .in("Pickups")
            .help("The 3-way selector: the warm neck pickup, both, or the bright bridge pickup.");
    Param neckVol = percent("Neck Vol", 100, 0, 100)
                        .smoothed(15)
                        .in("Pickups")
                        .help("The neck pickup's volume control.");
    Param bridgeVol = percent("Bridge Vol", 100, 0, 100)
                          .smoothed(15)
                          .in("Pickups")
                          .help("The bridge pickup's volume control.");
    Param neckTone = percent("Neck Tone", 100, 0, 100)
                         .in("Pickups")
                         .help(
                             "The neck pickup's passive tone control: 100% is open, 0% a dark "
                             "roll-off near 600 Hz.");
    Param bridgeTone = percent("Bridge Tone", 100, 0, 100)
                           .in("Pickups")
                           .help(
                               "The bridge pickup's passive tone control: 100% is open, lower "
                               "rolls off its bright midrange resonance.");
    Param vintageCap =
        toggle("Vintage Cap", true)
            .in("Pickups")
            .help(
                "The bridge pickup's inline bass-cut capacitor (about 110 Hz), as measured; off "
                "gives the bridge pickup its full low end.");
    Param outputMode = choice("Output", {"Mono", "Split Stereo"}, 0)
                           .keys({"mono", "stereo"})
                           .in("Pickups")
                           .help(
                               "Mono sums the pickups; Split Stereo puts the neck pickup left "
                               "and the bridge pickup right, as the dual output jack does.");

    // --- Playing ------------------------------------------------------------------------

    Param style = percent("Pluck / Thumb", 0, 0, 100)
                      .in("Playing")
                      .help(
                          "From a finger pluck (0%) to a warm, round thumb pluck (100%), "
                          "continuously.");
    Param clank = percent("Clank", 100, 0, 200)
                      .in("Playing")
                      .help(
                          "The frets' clank and a hard pluck's bite: 100% is the measured "
                          "instrument, 0% clean, 200% aggressive.");
    Param growl = percent("Growl", 100, 0, 200)
                      .in("Playing")
                      .help(
                          "The bridge pickup's magnetic snarl on hard plucks: 100% is the "
                          "measured instrument, 0% linear, 200% a raw grind.");
    Param mute = percent("Mute", 0, 0, 100)
                     .in("Playing")
                     .help(
                         "A palm resting on the strings at the bridge: 0% rings open, 100% the "
                         "measured dead thump (gone in about 75 ms).");
    Param decay = percent("Sustain", 100, 40, 200)
                      .in("Playing")
                      .help("How long the strings ring, against the measured roundwounds at 100%.");
    Param playMode = choice("Play Mode", {"Poly", "Mono", "Legato"}, 0)
                         .keys({"poly", "mono", "legato"})
                         .in("Playing")
                         .help(
                             "Poly plays up to 16 notes, one string each where it can; Mono "
                             "plucks every note on one string; Legato slides between held "
                             "notes as hammer-ons and pull-offs.");
    Param glide = milliseconds("Glide", 0, 250, 25)
                      .activeWhen(playMode, {"mono", "legato"})
                      .in("Playing")
                      .help("The slide from note to note in Mono and Legato.");

    // --- Amp ----------------------------------------------------------------------------

    Param drive = percent("Drive", 0, 0, 100)
                      .smoothed(20)
                      .in("Amp")
                      .help(
                          "A tube bass preamp's saturation, level-matched: 0% is the clean "
                          "direct pickup sound, 30-50% a warm crunch, above 70% a heavy "
                          "distortion with upper-mid grit.");
    Param cabinet = choice("Cabinet", {"DI", "4x10", "1x15"}, 0)
                        .keys({"di", "cab_4x10", "cab_1x15"})
                        .in("Amp")
                        .help(
                            "DI is the pickups direct; 4x10 a tight, punchy cabinet; 1x15 a "
                            "deep, warm vintage one.");
    Param bass = decibels("Bass", -12, 12, 0).in("Amp").help("The amp's low shelf at 80 Hz.");
    Param mid = decibels("Mid", -12, 12, 0)
                    .in("Amp")
                    .help("The amp's midrange at 700 Hz: punch and growl up, or scooped.");
    Param treble =
        decibels("Treble", -12, 12, 0).in("Amp").help("The amp's high shelf at 2.5 kHz.");
    Param volume =
        decibels("Volume", -48, 12, 0).smoothed(20).offAtMin().in("Amp").help("The output level.");
    Param oversampling = choice("Oversampling", {"Off", "2x"}, 0)
                             .keys({"off", "x2"})
                             .in("Amp")
                             .restarts()
                             .help(
                                 "Runs the strings, pickups and preamp at twice the session's "
                                 "rate for less aliasing on bright drive.");

    // --- What the editor shows ----------------------------------------------------------

    SharedArray<float, 4> stringVib;  // E A D G: each string's vibration, 0..1
    SharedArray<int, 4> stringFret;   // the fret each string sounds (-1 when silent)
    Shared<double> neckLevel;         // the neck and bridge pickups' levels, dB
    Shared<double> bridgeLevel;

    // --- The measured curves -------------------------------------------------------------

    Array<double, 4> openKey = {28.0, 33.0, 38.0, 43.0};
    Array<double, 11> keyLevel = {13.3, 10.0, 5.6,   2.1,   -1.6, -4.5,
                                  -7.2, -9.3, -10.5, -11.8, -14.9};
    Array<double, 4> bOpen = {1.595e-4, 7.332e-5, 4.976e-5, 4.668e-5};
    // How strongly each string's pitch rises on a hard pluck (tension
    // modulation), the attack's and the tail's.
    Array<double, 4> glideFastString = {2.0, 1.4, 1.1, 1.0};
    Array<double, 4> glideSlowString = {1.3, 1.0, 0.9, 0.8};
    // Decay in dB/s of a partial at each frequency (band medians).
    Array<double, 10> decayHz = {40.0,  60.0,   90.0,   180.0,  350.0,
                                 700.0, 1400.0, 2800.0, 5000.0, 9000.0};
    Array<double, 10> decayDb = {3.2, 3.6, 4.6, 5.0, 6.0, 11.3, 18.3, 34.0, 44.0, 62.0};
    // The loop's loss filter per register: two high shelves (Hz, dB per pass).
    Array<double, 17> shelf1Hz = {134.5, 283.7, 306.6, 336.8,  482.2,  564.0,  572.2,  593.8, 647.1,
                                  613.1, 693.2, 778.6, 1005.3, 1424.6, 1742.3, 1878.1, 2020.9};
    Array<double, 17> shelf1Db = {-0.141,  -0.1946, -0.166,  -0.1387, -0.1442, -0.1253,
                                  -0.0988, -0.0803, -0.069,  -0.0496, -0.045,  -0.0407,
                                  -0.0367, -0.0406, -0.0365, -0.0283, -0.0221};
    Array<double, 17> shelf2Hz = {1537.4, 1955.8, 2061.1, 2129.3, 2448.6, 2633.0,
                                  2636.7, 2686.3, 2826.5, 2699.5, 2923.5, 3204.6,
                                  3743.9, 5237.0, 6232.5, 6576.9, 6834.4};
    Array<double, 17> shelf2Db = {-1.3021, -1.0607, -0.8617, -0.6794, -0.5212, -0.4065,
                                  -0.3211, -0.2543, -0.1999, -0.1597, -0.1238, -0.0971,
                                  -0.0733, -0.0554, -0.0429, -0.0349, -0.0278};
    // Each key's polarization detuning (-1..1), dealt once from a fixed seed.
    Array<double, 128> detuneHash;

    // --- State --------------------------------------------------------------------------

    Array<Voice, kVoices> voice;
    // Each voice's loops, ringSize apart: the vertical and the horizontal,
    // and what the pickups see of both (the vertical and kHorizontal of the
    // horizontal, written together, so a pickup reads one ring, not two).
    // Rings of their own rather than DelayLines: three reads and a write a
    // sample cost far less this way, above all in a debug build.
    Buffer<double> ringV;
    Buffer<double> ringH;
    Buffer<double> ringP;
    int ringSize = 4096;  // a power of two
    int ringMask = 4095;
    Array<Random, kVoices> noise;

    Buffer<double> busN;  // at the strings' rate: the neck and bridge pickups
    Buffer<double> busB;

    // The pickups' circuits, at the strings' rate.
    Biquad neckHp;
    Biquad neckPeak;
    Biquad neckLp;
    Biquad neckPresence;
    Biquad bridgeHp;
    Biquad bridgePeak;
    Biquad bridgeLp;
    Biquad bridgeLow;
    OnePole neckToneLp;
    OnePole bridgeToneLp;
    // The preamp, at the strings' rate, one per channel.
    Array<Biquad, 2> gritPeak;
    Array<OnePole, 2> driveTighten;
    Array<OnePole, 2> driveFizz;
    Array<Biquad, 2> driveLow;
    Array<Oversampler, 2> over;
    Array<int, 2> driven;  // 1 while the preamp's filters hold a driven signal
    // The amp and cabinet, at the session's rate.
    Array<Biquad, 2> ampBass;
    Array<Biquad, 2> ampMid;
    Array<Biquad, 2> ampTreble;
    Array<Biquad, 2> cab1;
    Array<Biquad, 2> cab2;
    Array<Biquad, 2> cab3;
    Array<Biquad, 2> cab4;
    Array<Biquad, 2> cab5;

    // The dispersion table, worked out in prepare() for the strings' rate:
    // for each string and semitone (kTableLow up), each number of sections'
    // best radius and angle, the number that fits best and the most that fit
    // inside the loop.
    Array<double, kStrings * kTableFrets * kSections> tableR;
    Array<double, kStrings * kTableFrets * kSections> tableT;
    Array<int, kStrings * kTableFrets> tableBest;
    Array<int, kStrings * kTableFrets> tableMost;
    double tableRate = 0.0;  // the rate it was worked out for
    // The fit's working values: the partials it is fitted at.
    Array<double, kFit> fitW;
    Array<double, kFit> fitTarget;
    Array<double, kFit> fitLoss;
    Array<double, kFit> fitC1;  // cos and sin of w and 2w at each
    Array<double, kFit> fitS1;
    Array<double, kFit> fitC2;
    Array<double, kFit> fitS2;
    int fitPoints = 0;
    double fitN = 100.0;
    double fitW1 = 0.01;      // the fundamental
    double fitBudget = 1.0;   // the delay the sections may take there, inside the loop
    Array<double, 4> fitAt1;  // cos and sin of w1 and 2 w1

    // The pluck's shape: its partials into one inverse FFT (vertical real,
    // horizontal imaginary), then read back as one period.
    Buffer<double> fftRe;
    Buffer<double> fftIm;
    Buffer<double> shapeV;  // each voice's shape, kShapeStride apart
    Buffer<double> shapeH;
    Buffer<double> twCos;  // e^(j 2 pi k / kFftMax)
    Buffer<double> twSin;
    Array<double, kPartials + 1> logK;  // ln k

    int osFactor = 1;        // 1 (Oversampling Off) or 2, fixed in prepare()
    double invOs = 1.0;      // a Biquad's design frequency at the strings' rate
    double rate2 = 96000.0;  // the strings' rate: osFactor times the session's
    // A voice stolen, or started over in Mono, while it sounds: what it
    // added to the buses over its last kRestSeconds, played back mirrored
    // about the moment it stopped and faded out, so that its sound goes on
    // smoothly that long instead of stopping dead. (Its last sample held
    // and faded instead could be a spike that the pickups' filters would
    // have taken out, and held it struck a low thump as loud as the clip.)
    Buffer<double> histN;  // each voice's last restSize samples, restSize apart
    Buffer<double> histB;
    Buffer<double> restN;  // the tails still to play, a ring read from restAt
    Buffer<double> restB;
    Buffer<double> restWin;  // the tail's fade, restLen samples
    int restSize = 4;        // a power of two over restLen
    int restMask = 3;
    int restLen = 1;
    int restAt = 0;
    int restLeft = 0;     // samples of tail still to play
    double chokeK = 1.0;  // the choke's coming on, per control update
    double neckPeakLevel = 0.0;
    double bridgePeakLevel = 0.0;
    double cabGain = 1.0;
    double volNowDb = 1e9;  // the Volume last turned into a gain
    double volNow = 1.0;
    int cabNow = -1;
    int quiet = 0;
    bool hashed = false;

    // --- Patches ------------------------------------------------------------------------

    void factoryPatches(Patches& p) {
        p.add("Classic Dual");
        p.add("Split Stereo").set(outputMode, "stereo");
        p.add("Warm Thumb").set(style, 100);
        p.add("Deep Neck Sub")
            .set(pickup, "neck")
            .set(style, 85)
            .set(neckTone, 45)
            .set(cabinet, "cab_1x15")
            .set(bass, 4.5);
        p.add("Palm Muted").set(mute, 80).set(style, 70).set(neckTone, 55).set(cabinet, "cab_1x15");
        p.add("Gnarly Clank")
            .set(clank, 155)
            .set(growl, 160)
            .set(drive, 28)
            .set(mid, 3)
            .set(treble, 2.5)
            .set(cabinet, "cab_4x10");
        p.add("Prog Lead")
            .set(pickup, "both")
            .set(vintageCap, true)
            .set(drive, 48)
            .set(growl, 150)
            .set(clank, 130)
            .set(mid, 4)
            .set(treble, 4)
            .set(cabinet, "cab_4x10");
        p.add("Overdrive Grind")
            .set(pickup, "bridge")
            .set(vintageCap, false)
            .set(drive, 85)
            .set(growl, 180)
            .set(clank, 140)
            .set(bass, 3)
            .set(mid, 5)
            .set(treble, 3)
            .set(cabinet, "cab_4x10");
        p.add("Psych Fuzz")
            .set(pickup, "both")
            .set(style, 40)
            .set(drive, 72)
            .set(mute, 25)
            .set(neckTone, 60)
            .set(mid, 3)
            .set(cabinet, "cab_1x15");
        p.add("Smooth Legato")
            .set(playMode, "legato")
            .set(glide, 45)
            .set(style, 55)
            .set(clank, 50)
            .set(growl, 60)
            .set(cabinet, "cab_1x15")
            .set(bass, 2);
    }

    // --- Curves -------------------------------------------------------------------------

    // A loss-filter curve at key m: linear between the anchors, held past the ends.
    double anchored(const Array<double, 17>& ys, double m) const {
        const double x = (m - 21.0) / 4.0;
        if (x <= 0.0) return ys[0];
        if (x >= 16.0) return ys[16];
        const int j = floorToInt(x);
        const double t = x - j;
        return ys[j] + (ys[j + 1] - ys[j]) * t;
    }

    // The measured decay of a partial at hz, dB/s.
    double decayAt(double hz) const {
        if (hz <= decayHz[0]) return decayDb[0];
        for (int j = 1; j < 10; ++j)
            if (hz <= decayHz[j]) {
                const double t = log(hz / decayHz[j - 1]) / log(decayHz[j] / decayHz[j - 1]);
                return decayDb[j - 1] + (decayDb[j] - decayDb[j - 1]) * t;
            }
        return decayDb[9];
    }

    // The pluck's displacement for a velocity: about 25 dB from the softest
    // to the hardest, as the measured layers' growl, clank and glide say.
    double displacement(double v) const { return pow(max(v, 0.02), 1.25); }

    // Its level at the output, dB against the hardest finger pluck: +9.3 dB
    // over the measured layers, most of it in the softest third; the thumb's
    // range is 60% of it and 1.5 dB lower.
    double levelDb(double v, double s) const {
        const double finger = -9.3 + 9.3 * (1.0 - exp(-6.5 * (v - 0.16))) / (1.0 - exp(-5.33));
        return 0.78 * lerp(1.0, 0.6, s) * finger - 1.5 * s;
    }

    // Its level by key (dB): the strings and pickups give a high note far
    // more output than a low one, the instrument as measured almost the
    // same from E1 to E3 and a little more above. Every 4 keys from E1;
    // past the measured frets the trend continues to key 100.
    double keyLevelDb(double key) const {
        const double x = (key - 28.0) / 4.0;
        if (x <= 0.0) return keyLevel[0];
        if (x >= 10.0) return keyLevel[10] - 0.77 * (min(key, 100.0) - 68.0);
        const int j = floorToInt(x);
        const double t = x - j;
        return keyLevel[j] + (keyLevel[j + 1] - keyLevel[j]) * t;
    }

    // --- Hooks --------------------------------------------------------------------------

    // A Biquad's or OnePole's design frequency for hz at the strings' rate:
    // they design against the session's rate, so it is scaled by 1 / osFactor,
    // and held below the strings' Nyquist frequency.
    double os(double hz) const { return min(hz, 0.45 * rate2) * invOs; }

    void prepare() {
        // Oversampling restarts the plugin: from here to the next prepare()
        // the strings' rate is fixed, whatever the parameter says.
        osFactor = oversampling.index() == 1 ? 2 : 1;
        invOs = 1.0 / osFactor;
        rate2 = osFactor * sampleRate();
        const int longest = ceilToInt(rate2 / kLowestHz) + 32;
        ringSize = 4;
        while (ringSize < longest + 4) ringSize *= 2;
        ringMask = ringSize - 1;
        ringV.resize(kVoices * ringSize);
        ringH.resize(kVoices * ringSize);
        ringP.resize(kVoices * ringSize);
        ringV.fill(0.0);
        ringH.fill(0.0);
        ringP.fill(0.0);
        for (int v = 0; v < kVoices; ++v) voice[v].active = false;
        const int frames = maxBlockSize();
        busN.resize(frames * osFactor);
        busB.resize(frames * osFactor);
        for (int c = 0; c < 2; ++c) {
            over[c].prepare(osFactor);
            over[c].clear();
        }
        // Oversampled, the voices are made at twice the rate and only come
        // down: the down filter's delay, a sample. Off, nothing is delayed.
        setLatency(osFactor == 2 ? 1 : 0);
        fftRe.resize(kFftMax);
        fftIm.resize(kFftMax);
        shapeV.resize(kVoices * kShapeStride);
        shapeH.resize(kVoices * kShapeStride);
        shapeV.fill(0.0);
        shapeH.fill(0.0);
        twCos.resize(kFftMax / 2);
        twSin.resize(kFftMax / 2);
        for (int k = 0; k < kFftMax / 2; ++k) {
            twCos[k] = cos(twoPi * k / kFftMax);
            twSin[k] = sin(twoPi * k / kFftMax);
        }
        logK[0] = 0.0;
        for (int k = 1; k <= kPartials; ++k) logK[k] = log(k);
        restLen = max(1, ceilToInt(kRestSeconds * rate2));
        restSize = 4;
        while (restSize < restLen + 1) restSize *= 2;
        restMask = restSize - 1;
        histN.resize(kVoices * restSize);
        histB.resize(kVoices * restSize);
        restN.resize(restSize);
        restB.resize(restSize);
        restWin.resize(restLen);
        histN.fill(0.0);
        histB.fill(0.0);
        restN.fill(0.0);
        restB.fill(0.0);
        for (int j = 0; j < restLen; ++j)
            restWin[j] = 0.5 + 0.5 * cos(pi * (j + 1) / (restLen + 1.0));
        restAt = 0;
        restLeft = 0;
        chokeK = 1.0 - exp(-kTick / (kChokeSeconds * sampleRate()));
        neckPeakLevel = 0.0;
        bridgePeakLevel = 0.0;
        quiet = 0;
        cabNow = -1;
        clearPost();
        if (!hashed) {
            Random dice;
            dice.seed(7919);
            for (int k = 0; k < 128; ++k) detuneHash[k] = dice.bipolar();
            hashed = true;
        }
        if (tableRate != rate2) {
            buildDispersion();
            tableRate = rate2;
        }
    }

    void update() {
        const int mode = playMode.index();
        setVoiceMode(mode == 0 ? VoiceMode::Poly : mode == 1 ? VoiceMode::Mono : VoiceMode::Legato);
        setGlide(mode == 0 ? 0.0 : glide.value());

        // The pickups' circuits at the strings' rate (os(): a Biquad is
        // designed against the session's rate). The tone controls move each
        // pickup's resonance down and damp it as they roll the top off.
        const double nt = neckTone;
        const double bt = bridgeTone;
        neckHp.highpass(os(132.3), 0.711);
        neckPeak.peak(os(888.4 * (0.75 + 0.25 * nt)), 0.432, 10.0 * (0.7 + 0.3 * nt));
        neckLp.lowpass(os(6706.8), 0.3);
        neckPresence.peak(os(2405.4), 1.2, 2.94 * nt);
        neckToneLp.setCutoff(os(600.0 * pow(30.0, nt)));
        if (vintageCap.on()) {
            bridgeHp.highpass(os(186.3), 0.915);
            bridgeLow.peak(os(129.5), 1.2, 6.99);
        } else {
            bridgeHp.highpass(os(62.0), 0.707);
            bridgeLow.peak(os(129.5), 1.2, 0.0);
        }
        bridgePeak.peak(os(1419.3 * (0.55 + 0.45 * bt)), 0.404, 25.0 * (0.55 + 0.45 * bt));
        bridgeLp.lowpass(os(3885.3 * (0.6 + 0.4 * bt)), 1.548 * (0.5 + 0.5 * bt));
        bridgeToneLp.setCutoff(os(600.0 * pow(30.0, bt)));

        // The preamp's grit: an upper-mid push before the clipping.
        const double d = drive;
        for (int c = 0; c < 2; ++c) {
            gritPeak[c].peak(os(1100.0), 0.8, 10.0 * d);
            driveTighten[c].setCutoff(os(70.0));
            driveFizz[c].setCutoff(os(18000.0 - 11000.0 * d));
            driveLow[c].lowpass(os(140.0), 0.707);
            ampBass[c].lowShelf(80.0, 0.707, bass);
            ampMid[c].peak(700.0, 0.9, mid);
            ampTreble[c].highShelf(2500.0, 0.707, treble);
        }
        const int cab = cabinet.index();
        if (cab != cabNow) {
            cabNow = cab;
            for (int c = 0; c < 2; ++c) {
                if (cab == 1) {
                    cab1[c].highpass(55.0, 0.8);
                    cab2[c].peak(120.0, 1.0, 3.5);
                    cab3[c].peak(450.0, 1.0, -2.5);
                    cab4[c].peak(2200.0, 1.2, 3.0);
                    cab5[c].lowpass(5500.0, 0.8);
                } else {
                    cab1[c].highpass(40.0, 0.7);
                    cab2[c].peak(100.0, 0.9, 4.0);
                    cab3[c].peak(700.0, 0.8, -1.5);
                    cab4[c].lowpass(4500.0, 0.6);
                    cab5[c].lowpass(2800.0, 0.75);
                }
                cab1[c].clear();
                cab2[c].clear();
                cab3[c].clear();
                cab4[c].clear();
                cab5[c].clear();
            }
            cabGain = cab == 1 ? dbToGain(0.5) : cab == 2 ? dbToGain(1.0) : 1.0;
        }
        // After the last key: the fretting hand's damping, then the circuits.
        setTail(ceilToInt(0.8 * sampleRate()));
    }

    // --- Notes --------------------------------------------------------------------------

    // The string a new note plays on: the lowest fret, unless that string
    // holds another key; then the next string down that reaches it.
    int chooseString(int v, int key) {
        int best = key < 33 ? 0 : key < 38 ? 1 : key < 43 ? 2 : 3;
        if (playMode.index() != 0) return best;
        for (int s = best; s >= 0; --s) {
            const int fret = key - roundToInt(openKey[s]);
            if (s != best && (fret < 0 || fret > 22)) continue;
            bool held = false;
            for (int u = 0; u < kVoices; ++u)
                if (u != v && voice[u].active && !voice[u].released && !voice[u].choked &&
                    voice[u].string == s && voice[u].key != key)
                    held = true;
            if (!held) return s;
        }
        return best;
    }

    void startVoice(int v, bool retrigger) {
        Voice& s = voice[v];
        const int key = voiceKey(v);
        if (!retrigger && s.active) {
            // Legato: the same string slides on to the new note, with a
            // hammer-on's light tap. The pickups hear the string's velocity,
            // which falls with the pitch while the tap's would not: below
            // G3 it falls with the pitch too, or on the low strings (whose
            // level by key is boosted) it would strike louder than the note.
            s.key = key;
            s.released = false;
            s.choked = false;
            s.releaseDamp = 0.0;
            s.chokeDamp = 0.0;
            s.bumpAmp = 0.12 * displacement(voiceVelocity(v)) * min(1.0, mtof(key) / kTapHz);
            s.bumpN = 0;
            s.bumpLen = max(2, roundToInt(0.0012 * rate2));
            return;
        }
        if (s.active) rest(v);
        const int str = chooseString(v, key);
        // Another note ringing on this string, or the same key: the new
        // fretting damps it.
        for (int u = 0; u < kVoices; ++u)
            if (u != v && voice[u].active &&
                (voice[u].key == key || (voice[u].string == str && voice[u].released)))
                voice[u].choked = true;
        s.active = true;
        s.released = false;
        s.choked = false;
        s.key = key;
        s.string = str;
        s.tick = 0;
        s.n = 0;
        s.vel = clamp(voiceVelocity(v), 0.0, 1.0);
        s.style = style;
        s.releaseDamp = 0.0;
        s.chokeDamp = 0.0;
        s.bumpAmp = 0.0;
        s.lastN = 0.0;
        s.lastB = 0.0;
        const double v01 = s.vel;
        const double st = s.style;
        const double hz = mtof(key);
        const double fs2 = rate2;
        s.fret = key - openKey[str];
        s.amp = displacement(v01);
        const double rho = lerp(0.35, 0.55, st);  // the horizontal share

        s.detuneHz = 0.2 + 0.1 * detuneHash[key & 127];
        s.rotC = cos(kCoupling);
        s.rotS = sin(kCoupling);
        // The level by velocity and style; control() adds the level by key
        // at the pitch the string sounds, so that a glide from a far note
        // stays level all the way.
        s.baseGain = kOut * dbToGain(levelDb(v01, st)) / s.amp;
        const double hard = clamp((v01 - 0.2) / 0.4, 0.0, 1.0);
        const double harder = clamp((v01 - 0.6) / 0.4, 0.0, 1.0);
        s.bridgeTrim =
            kBridgeGain * dbToGain(-4.0 * hard * hard * (3.0 - 2.0 * hard) - 3.0 * harder);

        // The pitch glide of a hard pluck (cents): a fast part gone in tens
        // of milliseconds and a slower tail, larger on the low strings and
        // longer for the thumb.
        const double over0 = max(0.0, (s.amp - 0.3) / 0.7);
        const double fastC = 98.0 * pow(over0, 0.7) * glideFastString[str] * lerp(1.0, 1.4, st);
        const double slowF = 10.0 * pow(s.amp, 1.6);
        const double slowT = 12.0 + 22.0 * pow(s.amp, 1.5);
        s.glideFast = fastC;
        s.glideSlow = lerp(slowF, slowT, st) * glideSlowString[str];
        const double tauF = 0.008;
        const double tauS = lerp(0.3, 0.9, st);
        // Per control update: kTick frames, kTick * osFactor samples.
        s.mulFast = exp(-kTick * osFactor / (tauF * fs2));
        s.mulSlow = exp(-kTick * osFactor / (tauS * fs2));

        // The frets' clank: band-passed noise, -45 dB against the note at
        // the softest pluck to -25 dB at the hardest, decaying at 41 to 72
        // dB/s, mostly absent for the thumb. White noise spreads thinner
        // over a wider band: scaled so that its band sounds alike at any rate.
        const double clankDb = -39.0 + (30.0 * log10(max(v01, 0.02)) + 20.0);
        s.clankAmp = kClank * s.amp * dbToGain(clankDb) * clank * (1.0 - 0.95 * st) *
                     (1.0 - 0.9 * mute) * sqrt(fs2 / kRefRate);
        s.clankStart = s.clankAmp;
        s.clankMul = exp(-1.7 * lerp(41.0, 72.0, v01) * 0.11512925464970229 / fs2);
        s.clankRise = 0.0;
        s.clankRiseK = 1.0 - exp(-1.0 / (0.004 * fs2));
        s.touchAmp = 0.0;
        Random& dice = noise[v];
        dice.seed(5003 + key * 131 + roundToInt(v01 * 127.0));
        s.clankHigh.highpass(1500.0, 0.707, fs2);
        s.clankHigh.clear();
        s.clankLow.lowpass(6000.0, 0.707, fs2);
        s.clankLow.clear();
        // A short string rings out faster once let go.
        s.releaseRate = 60.0 / clamp(0.3 - 0.14 * (key - 28.0) / 36.0, 0.12, 0.3);
        s.shown = 1.0;
        for (int j = 0; j < kSections; ++j) s.ap[j].clear();
        s.shelf1V.clear();
        s.shelf2V.clear();
        s.shelf1H.clear();
        s.shelf2H.clear();
        s.dampV = 0.0;
        s.dampH = 0.0;
        s.e0 = 1.0;
        s.energy = 1.0;
        s.energyK = 1.0 - exp(-hz / (4.0 * fs2));
        // The dispersion sections the note's own fret fits best; control()
        // drops any the loop cannot hold where a glide starts.
        s.sections = tableBest[str * kTableFrets + tableIndex(s.fret)];
        s.hzDesigned = 0.0;
        s.hzFretDesigned = 0.0;
        s.dispDesigned = -1e9;
        s.jump = true;
        control(v, 0);
        // Plucked towards the bridge pickup's pole pieces.
        prefill(v, v01, st, -s.amp, rho);
    }

    // Fill both loops with the string's shape at the moment it is let go,
    // one period of both travelling waves unfolded, written as its partials:
    // the plucked triangle's, 2 sin(k pi beta) / (k^2 pi^2 beta (1 - beta)),
    // tilted by k^-(p-1) so that the pickups' velocity falls as k^-p as
    // measured, lowpassed by the width of the finger or thumb. The
    // horizontal polarization, plucked a little further up, has less of its
    // fundamental and a softer top. The partials go into one inverse FFT of
    // at most kFftMax points (both polarizations at once), read back between
    // its points. Pushed oldest first, so that offset s in the line is the
    // shape s samples from the bridge end. Then the loop's filters run over
    // the same shape for a few milliseconds, as if the string had been held
    // there, so that their state continues it from the first sample.
    //
    // The shape is the string's where the note starts: a glide from another
    // note starts at that note's pitch, on a string fretted there.
    void prefill(int v, double v01, double st, double amp, double rho) {
        Voice& s = voice[v];
        // Each loop's shape repeats at that loop's period as it starts (the
        // pluck's pitch glide and the horizontal detuning included): a shape
        // a sample longer or shorter would leave a step where it wraps.
        const double NV = s.periodV;
        const double NH = s.periodH;
        const double hz = rate2 / NV;
        const double L = kScaleMm * exp2(-s.fret / 12.0);

        // The pluck: where, how wide and how hard. A finger plucks 115 mm
        // from the bridge softly and further up as it digs in; the thumb
        // lands about 160 mm up with a wide, soft contact.
        const double fingerMm = 115.0 + 35.0 * clamp((v01 - 0.16) / 0.2, 0.0, 1.0) -
                                15.0 * clamp((v01 - 0.6) / 0.4, 0.0, 1.0);
        const double contactMm = lerp(fingerMm, 160.0, st);
        const double beta = max(0.03, softLimit(contactMm / L, 0.3, 0.45));
        const double betaH = max(0.03, softLimit(contactMm * 1.12 / L, 0.3, 0.46));
        // The spectral tilt beyond an ideal pluck: k^-(p-1), finger
        // p = 2.4 - 0.8 v, thumb 3 - v, as a smoothing of the shape.
        const double p = lerp(2.25 - 0.8 * v01, 3.0 - v01, st);
        const int K = max(1, min(kPartials, floorToInt(min(8000.0, 0.45 * rate2) / hz)));
        // Four points a partial, or at most kFftMax: the curve between the
        // points then errs 64 dB under the pluck's velocity at worst.
        int M = 16;
        while (M < 4 * K && M < kFftMax) M *= 2;
        double sumSq = 0.0;
        for (int n = 0; n < M; ++n) {
            fftRe[n] = 0.0;
            fftIm[n] = 0.0;
        }
        const double widthMm = lerp(6.0, 18.0, st);
        const double normV = 2.0 / (pi * pi * beta * (1.0 - beta));
        const double normH = rho * 2.0 / (pi * pi * betaH * (1.0 - betaH));
        // sin(k pi beta), sin(k pi betaH) and sin(k x1) by their recurrence.
        const double xV = pi * beta;
        const double xH = pi * betaH;
        const double x1 = pi * widthMm / (2.0 * L);
        const double cV = 2.0 * cos(xV);
        const double cH = 2.0 * cos(xH);
        const double cW = 2.0 * cos(x1);
        double sV0 = 0.0;
        double sV1 = sin(xV);
        double sH0 = 0.0;
        double sH1 = sin(xH);
        double sW0 = 0.0;
        double sW1 = sin(x1);
        for (int k = 1; k <= K; ++k) {
            const double kk = k;
            const double tilt = exp((1.0 - p) * logK[k]);
            const double x = kk * x1;
            const double width = x < 1e-6 ? 1.0 : sW1 / x;
            const double taper =
                2 * k > K ? 0.5 + 0.5 * cos(pi * (k - K / 2.0) / (K - K / 2.0 + 1.0)) : 1.0;
            const double common = tilt * width * taper / (kk * kk);
            const double aV = normV * sV1 * common;
            const double aH = normH * sH1 * common * kk * kk / (sqrt(kk) * (kk * kk + 2.25));
            sumSq += aV * aV;
            // A sine at partial k: -j aV / 2 at k and +j aV / 2 at M - k;
            // the horizontal, times j, in the real parts.
            fftRe[k] += 0.5 * aH;
            fftIm[k] -= 0.5 * aV;
            fftRe[M - k] -= 0.5 * aH;
            fftIm[M - k] += 0.5 * aV;
            const double nV = cV * sV1 - sV0;
            sV0 = sV1;
            sV1 = nV;
            const double nH = cH * sH1 - sH0;
            sH0 = sH1;
            sH1 = nH;
            const double nW = cW * sW1 - sW0;
            sW0 = sW1;
            sW1 = nW;
        }
        inverseFft(M);
        // Into the voice's own copy, read until the loop has written over
        // it: point n at n + 1, with a point before and two after so that
        // the curve between them never wraps.
        const int base = v * kShapeStride;
        for (int j = 0; j < M + 3; ++j) {
            const int n = wrap(j + M - 1, M);
            shapeV[base + j] = fftRe[n];
            shapeH[base + j] = fftIm[n];
        }
        s.shapeM = M;
        s.shapeNV = NV;
        s.shapeNH = NH;
        s.shapeScaleV = M / NV;
        s.shapeScaleH = M / NH;
        s.shapeAmp = amp;
        // The loops start over: what they read from further back than they
        // have written since is this shape (history()), so a pluck writes
        // nothing up front, however long its string.
        s.young = true;
        // The energy at the pluck: the vertical shape's mean square, by
        // Parseval from its partials.
        s.e0 = max(1e-12, amp * amp * 0.5 * sumSq);
        s.energy = s.e0;
        // The filters' memory: the dispersion's sections ring on for about
        // their delay at low frequencies. Past 1.15 times it their response
        // to what came before the warm-up has fallen under 1%, and a step
        // that size in the loop would circulate as a click each period.
        // The shape is read stepping back through it, a sample at a time.
        const int warm = clamp(ceilToInt(1.15 * s.dispersionDelay) + kWarm * osFactor, 1, 4096);
        double wV = warmPhase(NV, s.shapeScaleV, s.readV + warm);
        double wH = warmPhase(NH, s.shapeScaleH, s.readH + warm);
        for (int j = warm; j >= 1; --j) {
            const double a = amp * curveAt(shapeV, base, M, wV);
            const double b = amp * curveAt(shapeH, base, M, wH);
            loopFilters(s, s.rotC * a + s.rotS * b, -s.rotS * a + s.rotC * b);
            wV -= s.shapeScaleV;
            if (wV < 0.0) wV += M;
            wH -= s.shapeScaleH;
            if (wH < 0.0) wH += M;
        }
        s.prevNeck = pickupAt(v, s.neckHalf, true);
        s.prevBridge = pickupAt(v, s.bridgeHalf, true);
        s.prevShaped = shapedBridge(s.prevBridge);
        s.fadeN = max(8, ceilToInt(s.tapRef));
        s.fadeK = 2.0 * cos(pi / s.fadeN);
        s.fadeC = 1.0;  // cos(pi n / fadeN) at n = 0, and at n = -1 before it
        s.fadeWas = cos(pi / s.fadeN);
    }

    // A pickup's displacement: both loops' (ringP) across the pair of taps
    // half apart about the reference.
    double pickupAt(int v, double half, bool young) {
        const Voice& s = voice[v];
        if (!young) {
            const int base = v * ringSize;
            return ringAt(ringP, base, s.write, s.tapRef - half) -
                   ringAt(ringP, base, s.write, s.tapRef + half);
        }
        return history(v, 2, s.tapRef - half) - history(v, 2, s.tapRef + half);
    }

    // A ring's sample d >= 0 samples back from `write` (0 the newest),
    // between samples a four-point Hermite curve; below 1 the newer
    // neighbour is the sample itself.
    double ringAt(const Buffer<double>& r, int base, int write, double d) const {
        const int w = toInt(max(d, 0.0));
        const double t = d - w;
        const int i = write - w;
        const double x0 = r[base + (i & ringMask)];
        const double x1 = r[base + ((i - 1) & ringMask)];
        const double x2 = r[base + ((i - 2) & ringMask)];
        const double xm1 = w < 1 ? x0 : r[base + ((i + 1) & ringMask)];
        const double c1 = 0.5 * (x1 - xm1);
        const double c2 = xm1 - 2.5 * x0 + 2.0 * x1 - 0.5 * x2;
        const double c3 = 0.5 * (x2 - xm1) + 1.5 * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }

    // A line's history d samples back (0 the newest): 0 the vertical loop,
    // 1 the horizontal, 2 the pickups' view. The ring's, or from before its
    // first sample since the pluck, the pluck's shape, which the ring would
    // have held. Between the two, the ring's Hermite curve through samples
    // from either.
    double history(int v, int line, double d) {
        const Voice& s = voice[v];
        const double rel = d - s.n;
        if (rel < -2.0)
            return ringAt(line == 0 ? ringV : line == 1 ? ringH : ringP, v * ringSize, s.write, d);
        if (rel >= 1.0) return plucked(v, line, rel);
        const int w = max(0, floorToInt(d));
        const double t = d - w;
        const double x0 = historyAt(v, line, w);
        const double x1 = historyAt(v, line, w + 1);
        const double x2 = historyAt(v, line, w + 2);
        const double xm1 = w >= 1 ? historyAt(v, line, w - 1) : x0;
        const double c1 = 0.5 * (x1 - xm1);
        const double c2 = xm1 - 2.5 * x0 + 2.0 * x1 - 0.5 * x2;
        const double c3 = 0.5 * (x2 - xm1) + 1.5 * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }

    // One sample of a line's history, `age` samples back.
    double historyAt(int v, int line, int age) {
        const Voice& s = voice[v];
        if (age >= s.n) return plucked(v, line, age - s.n);
        const Buffer<double>& r = line == 0 ? ringV : line == 1 ? ringH : ringP;
        return r[v * ringSize + ((s.write - age) & ringMask)];
    }

    // The pluck's shape in a line, o samples before its first sample since
    // the pluck.
    double plucked(int v, int line, double o) {
        const Voice& s = voice[v];
        const int base = v * kShapeStride;
        const double y =
            line == 1 ? 0.0 : shapeAt(shapeV, base, s.shapeM, s.shapeNV, s.shapeScaleV, o);
        if (line == 0) return s.shapeAmp * y;
        const double x = shapeAt(shapeH, base, s.shapeM, s.shapeNH, s.shapeScaleH, o);
        return s.shapeAmp * (line == 1 ? x : y + kHorizontal * x);
    }

    // An inverse FFT of M points (a power of two up to kFftMax) in place in
    // fftRe and fftIm, unscaled.
    void inverseFft(int M) {
        int j = 0;
        for (int i = 1; i < M; ++i) {
            int bit = M >> 1;
            while ((j & bit) != 0) {
                j ^= bit;
                bit >>= 1;
            }
            j ^= bit;
            if (i < j) {
                const double r = fftRe[i];
                fftRe[i] = fftRe[j];
                fftRe[j] = r;
                const double m = fftIm[i];
                fftIm[i] = fftIm[j];
                fftIm[j] = m;
            }
        }
        for (int len = 2; len <= M; len *= 2) {
            const int half = len / 2;
            const int stride = idiv(kFftMax, len);
            for (int k = 0; k < half; ++k) {
                const double wr = twCos[k * stride];
                const double wi = twSin[k * stride];
                for (int i = k; i < M; i += len) {
                    const int b = i + half;
                    const double br = fftRe[b];
                    const double bi = fftIm[b];
                    const double ar = fftRe[i];
                    const double ai = fftIm[i];
                    const double xr = br * wr - bi * wi;
                    const double xi = br * wi + bi * wr;
                    fftRe[b] = ar - xr;
                    fftIm[b] = ai - xi;
                    fftRe[i] = ar + xr;
                    fftIm[i] = ai + xi;
                }
            }
        }
    }

    // Where offset o falls among a shape's points: 0 to M.
    double warmPhase(double N, double scale, double o) const {
        double w = o;
        if (w >= N) w -= N * floor(w / N);
        return w * scale;
    }

    // The Catmull-Rom curve through a voice's M shape points (from base)
    // at w, 0 to M points.
    double curveAt(const Buffer<double>& g, int base, int M, double w) const {
        int i = toInt(w);
        if (i >= M) {
            i -= M;
            w -= M;
        }
        const double t = w - i;
        const int at = base + i;
        const double y0 = g[at];
        const double y1 = g[at + 1];
        const double y2 = g[at + 2];
        const double y3 = g[at + 3];
        return y1 +
               0.5 * t *
                   (y2 - y0 +
                    t * (2.0 * y0 - 5.0 * y1 + 4.0 * y2 - y3 + t * (3.0 * (y1 - y2) + y3 - y0)));
    }

    // A voice's periodic shape (period N samples, M points from base,
    // scale = M / N) at offset o >= 0 from the bridge end.
    double shapeAt(const Buffer<double>& g, int base, int M, double N, double scale,
                   double o) const {
        return curveAt(g, base, M, warmPhase(N, scale, o));
    }

    double loopOutV = 0.0;
    double loopOutH = 0.0;

    // One pass of both loops' filters: loss, damper, dispersion.
    void loopFilters(Voice& s, double a, double b) {
        const double g = s.lossG;
        // The shelves, written out (Section::process): this runs for every
        // sample of every voice.
        Section& p1 = s.shelf1V;
        const double sv = p1.b0 * a + p1.z1;
        p1.z1 = p1.b1 * a - p1.a1 * sv + p1.z2;
        p1.z2 = p1.b2 * a - p1.a2 * sv;
        Section& q1 = s.shelf1H;
        const double sh = q1.b0 * b + q1.z1;
        q1.z1 = q1.b1 * b - q1.a1 * sh + q1.z2;
        q1.z2 = q1.b2 * b - q1.a2 * sh;
        Section& p2 = s.shelf2V;
        double x = p2.b0 * sv + p2.z1;
        p2.z1 = p2.b1 * sv - p2.a1 * x + p2.z2;
        p2.z2 = p2.b2 * sv - p2.a2 * x;
        Section& q2 = s.shelf2H;
        double y = q2.b0 * sh + q2.z1;
        q2.z1 = q2.b1 * sh - q2.a1 * y + q2.z2;
        q2.z2 = q2.b2 * sh - q2.a2 * y;
        x *= g;
        y *= g;
        if (s.dampC < 1.0) {
            s.dampV += s.dampC * (x - s.dampV);
            s.dampH += s.dampC * (y - s.dampH);
            x = s.dampV;
            y = s.dampH;
        } else {
            s.dampV = x;
            s.dampH = y;
        }
        const double k1 = s.ap[0].k1;
        const double c1 = s.ap[0].c1;
        const double k2 = s.ap[0].k2;
        const double c2 = s.ap[0].c2;
        for (int j = 0; j < s.sections; ++j) {
            // v1, v2 (h1, h2): the stages' delayed backward waves.
            AllpassPair& q = s.ap[j];
            const double fv = c2 * x - k2 * q.v2;
            const double yv = k2 * x + c2 * q.v2;
            q.v2 = k1 * fv + c1 * q.v1;
            q.v1 = c1 * fv - k1 * q.v1;
            const double fh = c2 * y - k2 * q.h2;
            const double yh = k2 * y + c2 * q.h2;
            q.h2 = k1 * fh + c1 * q.h1;
            q.h1 = c1 * fh - k1 * q.h1;
            x = yv;
            y = yh;
        }
        loopOutV = x;
        loopOutH = y;
    }

    // The bridge pickup's magnetic gain: the string swings nearer the pole
    // piece on one side than the other, and past a point on that side the
    // flux it cuts rises steeply. A soft knee: linear, then a steeper slope
    // beyond kKnee, so the pickup's voltage (the flux's rate of change)
    // turns a corner each cycle a hard pluck crosses it, an exactly harmonic
    // series on the bridge alone. Growl scales the step.
    double shapedBridge(double y) const {
        const double g = growl * kKneeGain;
        if (g < 1e-6) return y;
        const double e = (y - kKnee) / kKneeWidth;
        const double soft = e > 30.0 ? e : log(1.0 + exp(e));
        return y + g * kKneeWidth * soft;
    }

    void releaseVoice(int v) {
        Voice& s = voice[v];
        if (!s.active || s.released) return;
        s.released = true;
        // The finger leaving the string: a click of the clank's noise,
        // 10 dB under the pluck's, gone in about a millisecond (none for
        // the thumb).
        s.touchAmp = 0.316 * s.clankStart * (1.0 - s.style);
        s.touchMul = exp(-1.0 / (0.0004 * rate2));
    }

    // Stolen: it stops now, and what it was adding fades out (rest()).
    void stopVoice(int v) {
        Voice& s = voice[v];
        if (s.active) rest(v);
        s.active = false;
        s.shown = 0.0;
    }

    // Voice v's last restLen samples on the buses (none from before its
    // pluck), mirrored about now and faded, into the tails to come.
    void rest(int v) {
        const Voice& s = voice[v];
        const int base = v * restSize;
        const int n = min(restLen, s.n);
        for (int j = 0; j < n; ++j) {
            const int from = base + ((s.restW - j) & restMask);
            const int to = (restAt + j) & restMask;
            restN[to] += restWin[j] * histN[from];
            restB[to] += restWin[j] * histB[from];
        }
        restLeft = max(restLeft, n);
    }

    // --- Audio --------------------------------------------------------------------------

    void process(Block& io) {
        const int frames = io.frames;
        for (int k = 0; k < frames * osFactor; ++k) {
            busN[k] = 0.0;
            busB[k] = 0.0;
        }
        for (int v = 0; v < kVoices; ++v) {
            Voice& s = voice[v];
            if (!s.active) continue;
            if (!voicePlaying(v)) {
                s.active = false;
                continue;
            }
            play(v, frames);
            if (!s.active) voiceFinished(v);
        }
        mixDown(io, frames);
        show();
    }

    // One voice's block, added to the pickup buses at the strings' rate.
    void play(int v, int frames) {
        Voice& s = voice[v];
        const int base = v * ringSize;
        Random& dice = noise[v];
        Section& ch = s.clankHigh;
        Section& cl = s.clankLow;
        const double rateScale = rate2 / kRefRate * 40.0;
        for (int i = 0; i < frames; ++i) {
            if (s.tick == 0) {
                if (!control(v, i)) {
                    s.active = false;
                    s.shown = 0.0;
                    return;
                }
            }
            s.tick = (s.tick + 1) % kTick;
            for (int k = 0; k < osFactor; ++k) {
                s.readV += s.stepReadV;
                s.lossG += s.stepLossG;
                s.gainV += s.stepGainV;
                s.readH += s.stepReadH;
                s.neckHalf += s.stepNeck;
                s.bridgeHalf += s.stepBridge;
                s.tapRef = s.neckHalf + 2.0;
                const bool young = s.young;
                const double a =
                    young ? history(v, 0, s.readV) : ringAt(ringV, base, s.write, s.readV);
                const double b =
                    young ? history(v, 1, s.readH) : ringAt(ringH, base, s.write, s.readH);
                loopFilters(s, s.rotC * a + s.rotS * b, -s.rotS * a + s.rotC * b);
                double inV = loopOutV;
                double inH = loopOutH;
                // The clank and the release's touch, into the string.
                double clankNow = 0.0;
                if (s.clankAmp != 0.0 || s.touchAmp != 0.0) {
                    s.clankAmp *= s.clankMul;
                    s.clankRise += (1.0 - s.clankRise) * s.clankRiseK;
                    s.touchAmp *= s.touchMul;
                    if (s.touchAmp < 1e-9) s.touchAmp = 0.0;
                    // Band-passed noise (Section::process, written out).
                    const double x = dice.bipolar();
                    const double hp = ch.b0 * x + ch.z1;
                    ch.z1 = ch.b1 * x - ch.a1 * hp + ch.z2;
                    ch.z2 = ch.b2 * x - ch.a2 * hp;
                    const double nz = cl.b0 * hp + cl.z1;
                    cl.z1 = cl.b1 * hp - cl.a1 * nz + cl.z2;
                    cl.z2 = cl.b2 * hp - cl.a2 * nz;
                    clankNow = s.clankAmp * s.clankRise * nz;
                    inV += kClankLoop * clankNow;
                    inH += 0.4 * kClankLoop * clankNow;
                    clankNow += s.touchAmp * nz;
                }
                if (s.bumpAmp != 0.0) {
                    const double w = 0.5 - 0.5 * cos(twoPi * s.bumpN / s.bumpLen);
                    inV += s.bumpAmp * w;
                    ++s.bumpN;
                    if (s.bumpN >= s.bumpLen) s.bumpAmp = 0.0;
                }
                s.write = (s.write + 1) & ringMask;
                ringV[base + s.write] = inV;
                ringH[base + s.write] = inH;
                ringP[base + s.write] = inV + kHorizontal * inH;
                s.energy += (inV * inV - s.energy) * s.energyK;

                // The pickups: displacement at each, the bridge's through
                // its magnet, then their velocity.
                // The clank's rattle reaches them directly as well.
                // Read after the push: one more sample written.
                ++s.n;
                double yn = 0.0;
                double yb = 0.0;
                if (young) {
                    yn = pickupAt(v, s.neckHalf, true) + clankNow;
                    yb = pickupAt(v, s.bridgeHalf, true) + clankNow;
                } else {
                    // The neck pair's near tap is 2 samples back, a sample
                    // of its own (tapRef - neckHalf).
                    yn = ringP[base + ((s.write - 2) & ringMask)] -
                         ringAt(ringP, base, s.write, s.tapRef + s.neckHalf) + clankNow;
                    yb = ringAt(ringP, base, s.write, s.tapRef - s.bridgeHalf) -
                         ringAt(ringP, base, s.write, s.tapRef + s.bridgeHalf) + clankNow;
                }
                const double shaped = shapedBridge(yb);
                double neck = (yn - s.prevNeck) * rateScale;
                double bridge = (shaped - s.prevShaped) * rateScale;
                s.prevNeck = yn;
                s.prevBridge = yb;
                s.prevShaped = shaped;
                if (s.n < s.fadeN) {
                    // 0.5 - 0.5 cos(pi n / fadeN), its cosine by recurrence.
                    const double c = s.fadeK * s.fadeC - s.fadeWas;
                    s.fadeWas = s.fadeC;
                    s.fadeC = c;
                    const double f = 0.5 - 0.5 * c;
                    neck *= f;
                    bridge *= f;
                }
                const int at = i * osFactor + k;
                s.lastN = neck * s.gainV;
                s.lastB = bridge * s.gainV * s.bridgeTrim;
                busN[at] += s.lastN;
                busB[at] += s.lastB;
                s.restW = (s.restW + 1) & restMask;
                histN[v * restSize + s.restW] = s.lastN;
                histB[v * restSize + s.restW] = s.lastB;
            }
        }
    }

    // Every kTick frames of a voice: its pitch, its string's geometry, the
    // loop's loss, damping, dispersion and length. False once it has died.
    bool control(int v, int i) {
        Voice& s = voice[v];
        const double fs2 = rate2;
        double hzFret = clamp(voiceHz(v, i), kLowestHz * 1.06, 0.12 * fs2);

        // The tension's glide, held back as the string is damped.
        const double gate = clamp(sqrt(max(s.energy, 0.0) / s.e0), 0.0, 1.0);
        const double cents = (s.glideFast + s.glideSlow) * gate - 30.0 * mute;
        s.glideFast *= s.mulFast;
        s.glideSlow *= s.mulSlow;
        if (s.glideFast < 1e-4) s.glideFast = 0.0;
        if (s.glideSlow < 1e-4) s.glideSlow = 0.0;
        double hz = hzFret * exp2(cents / 1200.0);
        double N = fs2 / hz;
        // The loop's length changes by at most kSlideRate samples a sample:
        // a slide faster than that (a wide glide in a few milliseconds) would
        // read the loop backwards, piling its energy up into a burst. The
        // string follows the fastest glides a little late instead.
        if (!s.jump) {
            const double most = kSlideRate * kTick * osFactor;
            const double held = clamp(N, s.periodV - most, s.periodV + most);
            if (held != N) {
                hzFret *= N / held;
                hz = fs2 / held;
                N = held;
            }
        }
        const double w0 = twoPi * hz / fs2;
        const double open = mtof(openKey[s.string]);
        s.fret = 12.0 * log2(hzFret / open);
        const double L = kScaleMm * exp2(-s.fret / 12.0);
        const double alphaN = softLimit(kNeckMm / L, 0.62, 0.78);
        const double alphaB = softLimit(kBridgeMm / L, 0.30, 0.45);
        // The dispersion follows a slide down at most kDispersionSlew
        // semitones a second: its sections' delay near their poles moves far
        // faster than the fundamental's, and swept as fast as a quick glide
        // they would pump the string's high partials. Behind, it is a
        // shorter string's, which always fits the loop; up, it keeps up.
        if (s.jump)
            s.dispFret = s.fret;
        else
            s.dispFret = max(s.fret, s.dispFret - kDispersionSlew * kTick * osFactor / fs2);

        // The damper: the palm mute, the fretting hand once the key is up,
        // or a new note on the string. Extra loss in dB/s and a lowpass.
        const double m = mute;
        double extraDb = 270.0 * m * sqrt(m);
        double dampHz = m > 0.0 ? 20000.0 * pow(0.02, m) : 1e9;
        if (s.released) {
            s.releaseDamp += (1.0 - s.releaseDamp) * 0.03;
            extraDb += s.releaseDamp * s.releaseRate;
            dampHz = min(dampHz, 20000.0 * pow(0.035, s.releaseDamp));
        }
        if (s.choked) {
            // Coming on over a few milliseconds: 500 dB/s at once is 12 dB a
            // pass at E1, a thump where it starts.
            s.chokeDamp += (1.0 - s.chokeDamp) * chokeK;
            extraDb += 500.0 * s.chokeDamp;
            dampHz = min(dampHz, 20000.0 * pow(0.075, s.chokeDamp));
        }
        s.dampC = dampHz >= 19000.0 ? 1.0 : 1.0 - exp(-twoPi * dampHz / fs2);

        // The loss filter for this register, Sustain scaling its loss, and
        // the dispersion for this fret, with what they do at the
        // fundamental: worked out again only once the pitch has moved 0.05%
        // (under a cent), or Sustain has.
        const double sus = decay;
        if (abs(hz - s.hzDesigned) > 5e-4 * hz || abs(hzFret - s.hzFretDesigned) > 5e-4 * hzFret ||
            abs(s.dispFret - s.dispDesigned) > 0.008 || sus != s.susDesigned)
            design(s, hz, hzFret, sus);
        double shelvesAt = s.shelvesAt;
        if (s.dampC < 1.0) shelvesAt *= onePoleMagnitude(s.dampC, w0);
        const double perPass = (s.decayPass + extraDb) / hz;
        // Never above 1: the shelves pass the low end whole.
        // Ramped like the lengths: a step in the loop's gain is a step in the
        // string's shape, which the pickups (velocity sensors) hear as a click.
        // Ramped over a tick is still a seam on a long string, so it moves by
        // at most kGainSlew radians of the fundamental a sample.
        double lossG = min(dbToGain(-perPass) / shelvesAt, 0.99999);
        if (!s.jump) {
            const double most = kGainSlew * twoPi * kTick * osFactor / N;
            lossG = clamp(lossG, s.lossG * max(0.0, 1.0 - most), s.lossG * (1.0 + most));
        }

        // The loop's length: the period less the filters' delay there.
        double tau = s.tauFixed;
        if (s.dampC < 1.0) tau -= onePolePhase(s.dampC, w0) / w0;
        s.periodV = N;
        s.periodH = fs2 / (hz + s.detuneHz);
        const double readV = max(1.0, N - 1.0 - tau);
        const double readH = max(1.0, s.periodH - 1.0 - tau);
        // The pickups: both read against one reference, so that their
        // signals line up as on the string.
        const double neckHalf = 0.5 * alphaN * N;
        const double bridgeHalf = 0.5 * alphaB * N;
        // The level: the velocity's, the key's where the string sounds now
        // (a glide or a slide keeps its level all the way) and the volume
        // expression; choked, fading as the choke comes on, as the new
        // fretting takes the string over.
        const double gainV = s.baseGain * s.keyGain * voiceVolume(v) * (1.0 - s.chokeDamp);
        if (s.jump) {
            s.readV = readV;
            s.readH = readH;
            s.neckHalf = neckHalf;
            s.bridgeHalf = bridgeHalf;
            s.stepReadV = 0.0;
            s.stepReadH = 0.0;
            s.stepNeck = 0.0;
            s.stepBridge = 0.0;
            s.lossG = lossG;
            s.stepLossG = 0.0;
            s.gainV = gainV;
            s.stepGainV = 0.0;
            s.jump = false;
        } else {
            const double per = 1.0 / (osFactor * kTick);
            s.stepReadV = (readV - s.readV) * per;
            s.stepReadH = (readH - s.readH) * per;
            s.stepNeck = (neckHalf - s.neckHalf) * per;
            s.stepBridge = (bridgeHalf - s.bridgeHalf) * per;
            s.stepLossG = (lossG - s.lossG) * per;
            s.stepGainV = (gainV - s.gainV) * per;
        }
        s.tapRef = s.neckHalf + 2.0;
        // Until every read this update makes (the loop's furthest back, the
        // neck pickup's far tap further on a short string) is of samples
        // written since the pluck, history() serves them. A glide down can
        // need it again.
        const double furthest = max(max(max(s.readV, readV), max(s.readH, readH)),
                                    2.0 * max(s.neckHalf, neckHalf) + 2.0);
        s.young = s.n <= furthest + 3.0;

        if (abs(s.clankAmp) < 1e-9) s.clankAmp = 0.0;
        if (s.touchAmp < 1e-9) s.touchAmp = 0.0;
        s.shown = clamp(sqrt(max(s.energy, 0.0)) * 2.0, 0.0, 1.0);
        // Done once it has fallen 100 dB, or into the noise floor.
        if (s.n > s.fadeN && (s.energy < s.e0 * 1e-10 || s.energy < 1e-16)) return false;
        // Or choked, once it has faded 80 dB.
        if (s.chokeDamp > 0.9999) return false;
        return true;
    }

    // The loop's filters for a pitch hz (fretted at hzFret) and Sustain sus:
    // the loss shelves for the register, the dispersion for the fret, and
    // their gain and delay at the fundamental. The dispersion and the level
    // by key follow the fretted pitch alone, not the pluck's tension glide.
    void design(Voice& s, double hz, double hzFret, double sus) {
        const double fs2 = rate2;
        const double w0 = twoPi * hz / fs2;
        const double key = 12.0 * log2(hzFret / 440.0) + 69.0;
        if (abs(hzFret - s.hzFretDesigned) > 5e-4 * hzFret) {
            s.keyGain = dbToGain(keyLevelDb(key));
            s.hzFretDesigned = hzFret;
        }
        if (abs(s.dispFret - s.dispDesigned) > 0.008) {
            // The dispersion: the sections' radius and angle that make
            // partial k ring at k f0 sqrt((1 + B k^2) / (1 + B)), from the
            // table. A slide to where the sections no longer fit drops some.
            const double x = clamp(s.dispFret - kTableLow, 0.0, kTableFrets - 1.0);
            const int j = min(floorToInt(x), kTableFrets - 2);
            const double t = x - j;
            const int at = s.string * kTableFrets + j;
            s.sections = clamp(s.sections, 0, min(tableMost[at], tableMost[at + 1]));
            if (s.sections > 0) {
                const int m = (at * kSections) + s.sections - 1;
                const double r = lerp(tableR[m], tableR[m + kSections], t);
                const double theta = lerp(tableT[m], tableT[m + kSections], t);
                s.ap[0].set(r, theta);
            }
            s.dispDesigned = s.dispFret;
        }
        // Past the measured frets the shelves stay above the fundamental,
        // so that it needs no gain the low end would also get.
        s.shelf1V.highShelf(max(anchored(shelf1Hz, key), 3.0 * hz), anchored(shelf1Db, key) / sus,
                            fs2);
        s.shelf2V.highShelf(max(anchored(shelf2Hz, key), 6.0 * hz), anchored(shelf2Db, key) / sus,
                            fs2);
        s.shelf1H.b0 = s.shelf1V.b0;
        s.shelf1H.b1 = s.shelf1V.b1;
        s.shelf1H.b2 = s.shelf1V.b2;
        s.shelf1H.a1 = s.shelf1V.a1;
        s.shelf1H.a2 = s.shelf1V.a2;
        s.shelf2H.b0 = s.shelf2V.b0;
        s.shelf2H.b1 = s.shelf2V.b1;
        s.shelf2H.b2 = s.shelf2V.b2;
        s.shelf2H.a1 = s.shelf2V.a1;
        s.shelf2H.a2 = s.shelf2V.a2;
        const double c1 = cos(w0);
        const double s1 = sin(w0);
        const double c2 = cos(2.0 * w0);
        const double s2 = sin(2.0 * w0);
        s.shelvesAt = s.shelf1V.magnitudeAt(c1, s1, c2, s2) * s.shelf2V.magnitudeAt(c1, s1, c2, s2);
        s.decayPass = decayAt(hz) / sus;
        double tau = -(s.shelf1V.phaseAt(c1, s1, c2, s2) + s.shelf2V.phaseAt(c1, s1, c2, s2)) / w0;
        s.dispersionDelay = 0.0;
        if (s.sections > 0)
            s.dispersionDelay =
                -s.sections * sectionPhase(s.ap[0].a1, s.ap[0].a2, c1, s1, c2, s2, w0) / w0;
        s.tauFixed = tau + s.dispersionDelay;
        s.hzDesigned = hz;
        s.susDesigned = sus;
    }

    // The table's nearest semitone to a fret.
    int tableIndex(double fret) const {
        return clamp(roundToInt(fret - kTableLow), 0, kTableFrets - 1);
    }

    // The dispersion table for the strings' rate: for each string and
    // semitone, each number of sections' radius and angle, least squares in
    // cents over the partials that carry the tone, up to the 30th or 5 kHz
    // (the loss filter's own dispersion counted, at Sustain 100%). Each
    // semitone starts from the one below; the lowest from a coarse search.
    void buildDispersion() {
        for (int str = 0; str < kStrings; ++str) {
            for (int m = 0; m < kSections; ++m) found[m] = 0;
            for (int j = 0; j < kTableFrets; ++j) {
                const double fret = kTableLow + j;
                const double hz =
                    clamp(mtof(openKey[str]) * exp2(fret / 12.0), kLowestHz * 1.06, 0.12 * rate2);
                const double B = softLimit(bOpen[str] * exp2(fret / 6.0), 8e-4, 1.6e-3);
                fitSetup(hz, B);
                const double wTop = fitW[fitPoints - 1];
                double best = sectionError(0, 0.0, 0.0);
                int bestM = 0;
                int most = 0;
                const int at = str * kTableFrets + j;
                for (int m = 1; m <= kSections; ++m) {
                    const int q = m - 1;
                    if (found[q] == 0)
                        coarse(m, wTop);
                    else {
                        searchLg = lgNow[q];
                        searchTh = thNow[q];
                    }
                    const double e = refine(m, wTop);
                    found[q] = e < 1e11 ? 1 : 0;
                    lgNow[q] = searchLg;
                    thNow[q] = searchTh;
                    tableR[at * kSections + q] = 1.0 - exp(searchLg);
                    tableT[at * kSections + q] = searchTh;
                    if (e < 1e11) most = m;
                    if (e < best) {
                        best = e;
                        bestM = m;
                    }
                }
                tableBest[at] = bestM;
                tableMost[at] = most;
            }
        }
    }

    // The partials a fit at hz (inharmonicity B) is made at.
    void fitSetup(double hz, double B) {
        const double fs2 = rate2;
        const int K = clamp(floorToInt(5000.0 / hz), 4, 30);
        const int points = min(K - 1, kFit);
        const double N = fs2 / hz;
        const double w1 = twoPi * hz / fs2;
        const double key = 12.0 * log2(hz / 440.0) + 69.0;
        Section s1;
        Section s2;
        s1.highShelf(max(anchored(shelf1Hz, key), 3.0 * hz), anchored(shelf1Db, key), fs2);
        s2.highShelf(max(anchored(shelf2Hz, key), 6.0 * hz), anchored(shelf2Db, key), fs2);
        const double loss1 = -(s1.phase(w1) + s2.phase(w1)) / w1;
        for (int j = 0; j < points; ++j) {
            const int k = 2 + roundToInt((K - 2.0) * j / max(1, points - 1));
            const double stretch = sqrt((1.0 + B * k * k) / (1.0 + B));
            const double wk = w1 * k * stretch;
            fitW[j] = wk;
            fitTarget[j] = N / stretch;  // the period partial k needs, in samples per cycle of k
            fitLoss[j] = loss1 + (s1.phase(wk) + s2.phase(wk)) / wk;
            fitC1[j] = cos(wk);
            fitS1[j] = sin(wk);
            fitC2[j] = cos(2.0 * wk);
            fitS2[j] = sin(2.0 * wk);
        }
        fitPoints = points;
        fitN = N;
        fitW1 = w1;
        fitBudget = N - 4.0 - loss1;
        fitAt1[0] = cos(w1);
        fitAt1[1] = sin(w1);
        fitAt1[2] = cos(2.0 * w1);
        fitAt1[3] = sin(2.0 * w1);
    }

    // The squared pitch error (cents^2) of m sections (r, theta), summed
    // over the partials; sections that would take more than the loop holds
    // are out.
    double sectionError(int m, double r, double theta) const {
        const double a1 = -2.0 * r * cos(theta);
        const double a2 = r * r;
        double d1 = 0.0;
        if (m > 0) {
            d1 = -sectionPhase(a1, a2, fitAt1[0], fitAt1[1], fitAt1[2], fitAt1[3], fitW1) / fitW1;
            const double over = m * d1 - fitBudget;
            if (over > 0.0) return 1e12 * (1.0 + over);
        }
        double e = 0.0;
        for (int j = 0; j < fitPoints; ++j) {
            double spread = 0.0;
            if (m > 0)
                spread =
                    d1 +
                    sectionPhase(a1, a2, fitC1[j], fitS1[j], fitC2[j], fitS2[j], fitW[j]) / fitW[j];
            const double period = fitN - m * spread - fitLoss[j];
            const double c = 1731.2340490667560 * log(fitTarget[j] / max(period, 1e-3));
            e += c * c;
        }
        return e;
    }

    double searchLg = -3.0;  // the search's ln(1 - r) and theta
    double searchTh = 0.0;
    Array<double, kSections> lgNow;  // each number's, carried up the string
    Array<double, kSections> thNow;
    Array<int, kSections> found;  // 1 once it has a fit that holds

    // A coarse search for m sections: 1 - r from 0.001 to 0.3, theta up to
    // the highest fitted partial.
    void coarse(int m, double wTop) {
        double best = 1e300;
        for (int a = 0; a < 12; ++a) {
            const double lg = -6.907755278982137 + 5.703782474656201 * a / 11.0;
            for (int b = 0; b < 10; ++b) {
                const double th = wTop * b / 9.0;
                const double e = sectionError(m, 1.0 - exp(lg), th);
                if (e < best) {
                    best = e;
                    searchLg = lg;
                    searchTh = th;
                }
            }
        }
    }

    // Then a pattern search from there: a step each way in ln(1 - r) and
    // theta, halved when none is better. Its error.
    double refine(int m, double wTop) {
        double e = sectionError(m, 1.0 - exp(searchLg), searchTh);
        double dl = 0.25;
        double dt = 0.08 * wTop;
        for (int it = 0; it < 40 && dl >= 0.004; ++it) {
            bool moved = false;
            for (int d = 0; d < 4 && !moved; ++d) {
                const double lg = min(searchLg + (d == 0 ? dl : d == 1 ? -dl : 0.0), -0.693);
                const double th = clamp(searchTh + (d == 2 ? dt : d == 3 ? -dt : 0.0), 0.0, 1.5);
                const double f = sectionError(m, 1.0 - exp(lg), th);
                if (f < e) {
                    e = f;
                    searchLg = lg;
                    searchTh = th;
                    moved = true;
                }
            }
            if (!moved) {
                dl *= 0.5;
                dt *= 0.5;
            }
        }
        return e;
    }

    // The buses at the strings' rate: the pickups' circuits, the selector
    // and volumes, mono or split, the preamp, then (oversampled) down to the
    // session's rate, the amp's bands, the cabinet and the volume.
    void mixDown(Block& io, int frames) {
        const double dt = 1.0 / rate2;
        const int f = osFactor;
        const int sel = pickup.index();
        const bool stereo = outputMode.index() == 1;
        const int cab = cabinet.index();
        const double bassOn = bass;
        const double midOn = mid;
        const double trebleOn = treble;
        const double growlNow = growl;
        for (int i = 0; i < frames; ++i) {
            bool any = restLeft > 0;
            for (int k = 0; k < f; ++k)
                if (busN[i * f + k] != 0.0 || busB[i * f + k] != 0.0) any = true;
            if (any)
                quiet = 0;
            else if (quiet < 4096)
                ++quiet;
            if (quiet == 4095) clearPost();
            double l = 0.0;
            double r = 0.0;
            if (quiet < 4096) {
                const double nv = neckVol.at(i);
                const double bv = bridgeVol.at(i);
                const double d = drive.at(i);
                if (f > 1) {
                    over[0].up(0.0);
                    over[1].up(0.0);
                }
                for (int k = 0; k < f; ++k) {
                    const int at = i * f + k;
                    double xn = busN[at];
                    double xb = busB[at];
                    if (restLeft > 0) {
                        xn += restN[restAt];
                        xb += restB[restAt];
                        restN[restAt] = 0.0;
                        restB[restAt] = 0.0;
                        restAt = (restAt + 1) & restMask;
                        --restLeft;
                    }
                    double n = neckToneLp.lowpass(
                        neckPresence.process(neckLp.process(neckPeak.process(neckHp.process(xn)))));
                    double b = bridgeToneLp.lowpass(bridgeLp.process(
                        bridgePeak.process(bridgeLow.process(bridgeHp.process(xb)))));
                    // The bridge channel gives way on its positive peaks
                    // (the magnet's other face), more with Growl.
                    if (b > 0.0 && growlNow > 0.0) {
                        const double bend = b * growlNow * (1.0 / kBridgeGive);
                        b /= cbrt(1.0 + bend * bend * bend);
                    }
                    n *= nv;
                    b *= bv;
                    if (sel == 2) n = 0.0;
                    if (sel == 0) b = 0.0;
                    neckPeakLevel = max(abs(n), neckPeakLevel * (1.0 - 5.0 * dt));
                    bridgePeakLevel = max(abs(b), bridgePeakLevel * (1.0 - 5.0 * dt));
                    double yl = 0.0;
                    double yr = 0.0;
                    if (stereo) {
                        yl = preamp(0, n, d);
                        yr = preamp(1, b, d);
                    } else {
                        const double single = sel == 1 ? 0.5 : 0.8;
                        yl = preamp(0, single * (n + b), d);
                    }
                    if (f > 1) {
                        over[0].set(k, yl);
                        over[1].set(k, yr);
                    } else {
                        l = yl;
                        r = stereo ? yr : yl;
                    }
                }
                if (f > 1) {
                    l = over[0].down();
                    r = stereo ? over[1].down() : l;
                    if (!stereo) over[1].down();
                }
            }
            // The amp's bands (left out at 0 dB) and the cabinet.
            l = amp(0, l, bassOn, midOn, trebleOn, cab);
            r = stereo ? amp(1, r, bassOn, midOn, trebleOn, cab) : l;
            const double volDb = volume.at(i);
            if (volDb != volNowDb) {
                volNowDb = volDb;
                volNow = volDb <= -48.0 ? 0.0 : dbToGain(volDb + kOutTrimDb);
            }
            const double vol = volNow;
            l = safety(l * vol);
            r = safety(r * vol);
            if (io.channels == 1) {
                io[0][i] = (l + r) * 0.5;
            } else {
                io[0][i] = l;
                io[1][i] = r;
            }
        }
    }

    // The tube preamp on one channel at the strings' rate: tightened, pushed
    // in the upper mids, clipped unevenly (a tube's bias), level-matched at
    // a played bass line's level, its fizz tamed, with the clean low end
    // blended back as the drive rises.
    double preamp(int c, double x, double d) {
        if (d <= 0.0) {
            if (driven[c] != 0) {
                driveTighten[c].clear();
                gritPeak[c].clear();
                driveFizz[c].clear();
                driveLow[c].clear();
                driven[c] = 0;
            }
            return x;
        }
        driven[c] = 1;
        const double low = driveLow[c].process(x);
        const double pre = gritPeak[c].process(driveTighten[c].highpass(x));
        const double k = 1.0 + 70.0 * d * d;
        const double bias = 0.3 * d;
        const double tb = tanh(bias);
        const double ref = 0.12;
        const double match = ref / tanh(k * ref) / (1.0 - tb * tb);
        const double sat = (tanh(k * pre + bias) - tb) * match;
        const double hot = driveFizz[c].lowpass(sat) + 0.6 * d * low;
        return x + min(1.0, 3.0 * d) * (hot - x);
    }

    double amp(int c, double x, double b, double m, double t, int cab) {
        double y = x;
        const double lo = ampBass[c].process(y);
        if (b != 0.0) y = lo;
        const double md = ampMid[c].process(y);
        if (m != 0.0) y = md;
        const double hi = ampTreble[c].process(y);
        if (t != 0.0) y = hi;
        if (cab != 0)
            y = cabGain * cab5[c].process(cab4[c].process(
                              cab3[c].process(cab2[c].process(cab1[c].process(y)))));
        return y;
    }

    void clearPost() {
        neckHp.clear();
        neckPeak.clear();
        neckLp.clear();
        neckPresence.clear();
        bridgeHp.clear();
        bridgePeak.clear();
        bridgeLp.clear();
        bridgeLow.clear();
        neckToneLp.clear();
        bridgeToneLp.clear();
        for (int c = 0; c < 2; ++c) {
            driven[c] = 0;
            gritPeak[c].clear();
            driveTighten[c].clear();
            driveFizz[c].clear();
            driveLow[c].clear();
            over[c].clear();
            ampBass[c].clear();
            ampMid[c].clear();
            ampTreble[c].clear();
            cab1[c].clear();
            cab2[c].clear();
            cab3[c].clear();
            cab4[c].clear();
            cab5[c].clear();
        }
    }

    // A ceiling for the rare pile-up: nothing changes up to +6 dBFS, and
    // beyond it the peaks bend smoothly towards +12 dBFS.
    double safety(double x) const {
        const double a = abs(x);
        if (a <= 2.0) return x;
        return sign(x) * (2.0 + 2.0 * tanh((a - 2.0) * 0.5));
    }

    // What the editor shows: each string's vibration and fret, the pickups.
    void show() {
        for (int k = 0; k < kStrings; ++k) {
            stringVib[k] = 0.0f;
            stringFret[k] = -1;
        }
        for (int v = 0; v < kVoices; ++v) {
            const Voice& s = voice[v];
            if (!s.active || s.shown < 0.01) continue;
            const int k = s.string;
            if (static_cast<float>(s.shown) >= stringVib[k]) {
                stringVib[k] = static_cast<float>(s.shown);
                stringFret[k] = clamp(roundToInt(s.fret), 0, 24);
            }
        }
        neckLevel.set(gainToDb(neckPeakLevel));
        bridgeLevel.set(gainToDb(bridgePeakLevel));
    }

    // --- The editor: the bass itself ------------------------------------------------------
    //
    // A dark studio backdrop with the bass laid across it, body on the left
    // and headstock on the right: the sunburst double-cutaway body in cream
    // binding, the chrome tailpiece and bridge, the wide bridge pickup, the
    // white pickguard with the neck pickup, the four pickup knobs and the
    // 3-way toggle, the vintage-cap and output plates on the lower bout, the
    // bound fretboard with sixteen frets and triangular pearl inlays, whose
    // strings play where they are clicked, and the headstock with its
    // nameplate. Below, the console: the playing controls and the bass amp.
    // The readout at the top left shows what is under the pointer.

    static constexpr double kEdW = 1000.0;
    static constexpr double kEdH = 480.0;
    static constexpr double kMid = 170.0;       // the strings' centre line
    static constexpr double kSaddle = 114.0;    // where the strings leave the saddles
    static constexpr double kNut = 848.0;       // the nut: fret 0
    static constexpr double kBoardEnd = 310.0;  // the fretboard's body end
    static constexpr double kBoardHalfBody = 33.0;
    static constexpr double kBoardHalfNut = 27.0;
    static constexpr double kSpreadBridge = 18.0;  // string spacing at the saddles
    static constexpr double kSpreadNut = 11.0;     // and at the nut
    static constexpr double kBridgePickup = 174.0;
    static constexpr int kFrets = 16;
    static constexpr int kKnobs = 15;
    static constexpr int kSteps = 14;             // points per curve of an outline
    static constexpr int kInkGuard = 0x2a2420;    // printing on the pickguard
    static constexpr int kInkConsole = 0xe6dcc6;  // on the console
    static constexpr int kAccent = 0xf0a23c;      // a warm amber

    // Outlines: a start point, then cubic curves (two controls and an end).
    // The body, clockwise from where the upper cutaway meets the neck.
    Array<double, 74> bodyPts = {
        404.0, 139.0,                               //
        432.0, 138.0, 468.0, 130.0, 484.0, 108.0,   // the upper cutaway to the horn's tip
        480.0, 92.0,  462.0, 76.0,  436.0, 76.0,    // the crest
        410.0, 76.0,  392.0, 92.0,  360.0, 92.0,    // the wave's trough
        318.0, 92.0,  290.0, 52.0,  204.0, 50.0,    // the upper bout
        120.0, 46.0,  40.0,  80.0,  26.0,  160.0,   // round the tail
        18.0,  210.0, 30.0,  270.0, 70.0,  308.0,   //
        110.0, 344.0, 190.0, 346.0, 250.0, 338.0,   // the lower bout
        320.0, 330.0, 380.0, 300.0, 420.0, 262.0,   //
        440.0, 244.0, 450.0, 232.0, 462.0, 220.0,   // the lower horn
        446.0, 212.0, 420.0, 206.0, 396.0, 202.0,   // the lower cutaway
        396.0, 180.0, 400.0, 160.0, 404.0, 139.0};  // under the fretboard
    // The pickguard, clockwise from its top left corner.
    Array<double, 74> guardPts = {
        213.0, 124.0,                              //
        240.0, 124.0, 280.0, 124.0, 300.0, 124.0,  // above the strings
        308.0, 124.0, 314.0, 130.0, 314.0, 140.0,  //
        314.0, 160.0, 314.0, 180.0, 314.0, 200.0,  // under the fretboard
        340.0, 200.0, 366.0, 200.0, 392.0, 200.0,  //
        412.0, 204.0, 432.0, 212.0, 444.0, 222.0,  // into the lower horn
        436.0, 234.0, 420.0, 248.0, 404.0, 262.0,  //
        370.0, 292.0, 320.0, 316.0, 262.0, 324.0,  // along the lower bout
        220.0, 330.0, 176.0, 330.0, 156.0, 318.0,  //
        144.0, 308.0, 144.0, 240.0, 152.0, 228.0,  //
        160.0, 218.0, 200.0, 216.0, 210.0, 214.0,  // under the bridge pickup
        211.0, 184.0, 212.0, 154.0, 213.0, 124.0,  //
        0.0,   0.0,   0.0,   0.0,   0.0,   0.0};
    // The headstock, clockwise from the nut's top.
    Array<double, 74> headPts = {852.0, 143.0,                              //
                                 866.0, 140.0, 876.0, 124.0, 896.0, 118.0,  //
                                 920.0, 112.0, 950.0, 104.0, 972.0, 100.0,  // the top edge
                                 986.0, 98.0,  992.0, 112.0, 982.0, 124.0,  // its curl
                                 974.0, 136.0, 972.0, 160.0, 978.0, 184.0,  //
                                 984.0, 204.0, 980.0, 226.0, 962.0, 236.0,  //
                                 930.0, 244.0, 900.0, 228.0, 884.0, 214.0,  // the lower edge
                                 870.0, 202.0, 862.0, 197.0, 852.0, 197.0,  //
                                 852.0, 180.0, 852.0, 160.0, 852.0, 143.0,  //
                                 0.0,   0.0,   0.0,   0.0,   0.0,   0.0,    //
                                 0.0,   0.0,   0.0,   0.0,   0.0,   0.0,    //
                                 0.0,   0.0,   0.0,   0.0,   0.0,   0.0};

    // The knobs: 0 Neck Vol, 1 Bridge Vol, 2 Neck Tone, 3 Bridge Tone (on
    // the pickguard), 4 Pluck / Thumb, 5 Clank, 6 Growl, 7 Mute, 8 Sustain,
    // 9 Glide, 10 Drive, 11 Bass, 12 Mid, 13 Treble, 14 Volume.
    Array<double, 15> knobX = {240.0, 184.0, 252.0, 196.0, 84.0,  176.0, 232.0, 288.0,
                               344.0, 478.0, 584.0, 748.0, 806.0, 864.0, 932.0};
    Array<double, 15> knobY = {246.0, 246.0, 292.0, 292.0, 412.0, 412.0, 412.0, 412.0,
                               412.0, 412.0, 412.0, 412.0, 412.0, 412.0, 412.0};
    Array<double, 15> knobR = {12.0, 12.0, 12.0, 12.0, 23.0, 15.0, 15.0, 15.0,
                               15.0, 15.0, 18.0, 16.0, 16.0, 16.0, 19.0};

    // The switches: 0 the pickup toggle, 1 Vintage Cap, 2 Output, 3 Play
    // Mode, 4 Cabinet, 5 Oversampling. The toggle, the two plates, the
    // console's three-row selectors and the amp's OS pair on its title rule.
    static constexpr double kToggleX = 356.0;
    static constexpr double kToggleY = 246.0;
    static constexpr double kCapX = 44.0;
    static constexpr double kCapY = 218.0;
    static constexpr double kCapW = 92.0;
    static constexpr double kOutX = 47.0;
    static constexpr double kOutY = 246.0;
    static constexpr double kOutW = 94.0;
    static constexpr double kPlateH = 20.0;
    static constexpr double kModeX = 382.0;
    static constexpr double kCabX = 650.0;
    static constexpr double kRowTop = 376.0;
    static constexpr double kRowW = 56.0;
    static constexpr double kRowH = 16.0;
    static constexpr double kRowStep = 19.0;
    static constexpr double kOsX = 900.0;  // the OS pair's left edge and top
    static constexpr double kOsY = 361.5;
    static constexpr double kOsW = 30.0;  // each of its two buttons
    static constexpr double kOsH = 13.0;

    // The editor's own state.
    Array<double, 600> polyX;  // the outlines as points: body, pickguard, headstock
    Array<double, 600> polyY;
    Array<int, 3> polyN;
    Array<double, 17> fretX;  // each fret's wire, 0 the nut
    bool laid = false;
    int hotKnob = -1;
    int hotSwitch = -1;
    int hotOption = -1;
    int hotString = -1;  // 0 E .. 3 G
    int hotFret = -1;
    int dragging = 0;  // 1 a knob, 2 the strings
    int dragKnob = -1;
    double knobPos = 0.0;
    int heldString = -1;
    int heldFret = -1;

    void editor(Editor& e) {
        e.size(1000, 480);
        buildShapes();
    }

    // --- Parameters by knob ---------------------------------------------------------------

    double knobNorm(int k) const {
        if (k == 0) return neckVol.normalized();
        if (k == 1) return bridgeVol.normalized();
        if (k == 2) return neckTone.normalized();
        if (k == 3) return bridgeTone.normalized();
        if (k == 4) return style.normalized();
        if (k == 5) return clank.normalized();
        if (k == 6) return growl.normalized();
        if (k == 7) return mute.normalized();
        if (k == 8) return decay.normalized();
        if (k == 9) return glide.normalized();
        if (k == 10) return drive.normalized();
        if (k == 11) return bass.normalized();
        if (k == 12) return mid.normalized();
        if (k == 13) return treble.normalized();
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
        if (k == 0) knobOne(neckVol, how, v);
        if (k == 1) knobOne(bridgeVol, how, v);
        if (k == 2) knobOne(neckTone, how, v);
        if (k == 3) knobOne(bridgeTone, how, v);
        if (k == 4) knobOne(style, how, v);
        if (k == 5) knobOne(clank, how, v);
        if (k == 6) knobOne(growl, how, v);
        if (k == 7) knobOne(mute, how, v);
        if (k == 8) knobOne(decay, how, v);
        if (k == 9) knobOne(glide, how, v);
        if (k == 10) knobOne(drive, how, v);
        if (k == 11) knobOne(bass, how, v);
        if (k == 12) knobOne(mid, how, v);
        if (k == 13) knobOne(treble, how, v);
        if (k == 14) knobOne(volume, how, v);
    }

    // Bass, Mid and Treble centre on 0 dB.
    bool knobBipolar(int k) const { return k == 11 || k == 12 || k == 13; }

    // As Glide's activeWhen says: Mono and Legato only.
    bool knobActive(int k) const { return k != 9 || playMode.index() != 0; }

    void knobLabel(Canvas& g, int k, double x, double y) const {
        const Array<const char*, 15> names = {
            "NECK VOL", "BRIDGE VOL", "NECK TONE", "BRIDGE TONE", "PLUCK / THUMB",
            "CLANK",    "GROWL",      "MUTE",      "SUSTAIN",     "GLIDE",
            "DRIVE",    "BASS",       "MID",       "TREBLE",      "VOLUME"};
        g.fillText(names[k], x, y);
    }

    void knobValue(Canvas& g, int k, double x, double y) const {
        if (k == 0) g.fillText(neckVol.text(), x, y);
        if (k == 1) g.fillText(bridgeVol.text(), x, y);
        if (k == 2) g.fillText(neckTone.text(), x, y);
        if (k == 3) g.fillText(bridgeTone.text(), x, y);
        if (k == 4) g.fillText(style.text(), x, y);
        if (k == 5) g.fillText(clank.text(), x, y);
        if (k == 6) g.fillText(growl.text(), x, y);
        if (k == 7) g.fillText(mute.text(), x, y);
        if (k == 8) g.fillText(decay.text(), x, y);
        if (k == 9) g.fillText(glide.text(), x, y);
        if (k == 10) g.fillText(drive.text(), x, y);
        if (k == 11) g.fillText(bass.text(), x, y);
        if (k == 12) g.fillText(mid.text(), x, y);
        if (k == 13) g.fillText(treble.text(), x, y);
        if (k == 14) g.fillText(volume.text(), x, y);
    }

    void switchTitle(Canvas& g, int s, double x, double y) const {
        const Array<const char*, 6> names = {"PICKUP",    "VINTAGE CAP", "OUTPUT",
                                             "PLAY MODE", "CABINET",     "OVERSAMPLING"};
        g.fillText(names[s], x, y);
    }

    void switchValue(Canvas& g, int s, double x, double y) const {
        if (s == 0) g.fillText(pickup.text(), x, y);
        if (s == 1) g.fillText(vintageCap.text(), x, y);
        if (s == 2) g.fillText(outputMode.text(), x, y);
        if (s == 3) g.fillText(playMode.text(), x, y);
        if (s == 4) g.fillText(cabinet.text(), x, y);
        if (s == 5) g.fillText(oversampling.text(), x, y);
    }

    // --- Geometry -------------------------------------------------------------------------

    void buildShapes() {
        if (laid) return;
        flatten(bodyPts, 11, 0);
        flatten(guardPts, 11, 1);
        flatten(headPts, 8, 2);
        // The frets, closer together up the neck (a gentler taper than a real
        // scale's, so the high frets stay easy to click).
        const double r = pow(2.0, -1.0 / 16.0);
        const double span = (kNut - 318.0) / (1.0 - pow(r, 16.0));
        for (int n = 0; n <= kFrets; ++n) fretX[n] = kNut - span * (1.0 - pow(r, n));
        laid = true;
    }

    void flatten(const Array<double, 74>& pts, int curves, int slot) {
        int n = 0;
        const int base = slot * 200;
        polyX[base] = pts[0];
        polyY[base] = pts[1];
        ++n;
        for (int c = 0; c < curves; ++c) {
            const int j = 2 + c * 6;
            const double x0 = pts[j - 2], y0 = pts[j - 1];
            for (int s = 1; s <= kSteps; ++s) {
                const double t = static_cast<double>(s) / kSteps, u = 1.0 - t;
                const double a = u * u * u, b = 3.0 * u * u * t, cc = 3.0 * u * t * t,
                             d = t * t * t;
                polyX[base + n] = a * x0 + b * pts[j] + cc * pts[j + 2] + d * pts[j + 4];
                polyY[base + n] = a * y0 + b * pts[j + 1] + cc * pts[j + 3] + d * pts[j + 5];
                ++n;
            }
        }
        polyN[slot] = n;
    }

    // An outline as a path, moved by (dx, dy).
    void outline(Canvas& g, int slot, double dx, double dy) const {
        const int base = slot * 200;
        g.beginPath();
        g.moveTo(polyX[base] + dx, polyY[base] + dy);
        for (int i = 1; i < polyN[slot]; ++i) g.lineTo(polyX[base + i] + dx, polyY[base + i] + dy);
        g.closePath();
    }

    double boardTop(double x) const {
        const double t = (x - kBoardEnd) / (kNut + 6.0 - kBoardEnd);
        return kMid - kBoardHalfBody + (kBoardHalfBody - kBoardHalfNut) * t;
    }
    double boardBottom(double x) const { return 2.0 * kMid - boardTop(x); }

    // String k (0 E .. 3 G, the G at the top) at x, from the saddles to the nut.
    double spreadAt(double x) const {
        const double t = clamp((x - kSaddle) / (kNut - kSaddle), 0.0, 1.0);
        return kSpreadBridge + (kSpreadNut - kSpreadBridge) * t;
    }
    double stringY(int k, double x) const { return kMid + (1.5 - k) * spreadAt(x); }
    double saddleX(int k) const { return kSaddle + 1.5 * (1 - k) + 2.0; }

    // The middle of fret n's space (the nut for 0).
    double fretMid(int n) const {
        if (n <= 0) return kNut + 3.0;
        const int f = min(n, kFrets);
        return 0.5 * (fretX[f] + fretX[f - 1]);
    }
    // Where a string fretted at n stops: the wire.
    double fretStop(int n) const {
        if (n <= 0) return kNut;
        return fretX[min(n, kFrets)];
    }

    // The string under the pointer: anywhere across the fretboard, close
    // to a string over the body and past the nut. -1 for none.
    int stringAt(double x, double y) const {
        if (x < 134.0 || x > 884.0) return -1;
        const double sp = spreadAt(x);
        if (x >= kBoardEnd && x <= kNut + 6.0) {
            if (y < boardTop(x) - 2.0 || y > boardBottom(x) + 2.0) return -1;
        } else if (abs(y - kMid) > 2.0 * sp) {
            return -1;
        }
        int best = 0;
        double closest = 1e9;
        for (int k = 0; k < kStrings; ++k) {
            const double d = abs(y - stringY(k, x));
            if (d < closest) {
                closest = d;
                best = k;
            }
        }
        if ((x < kBoardEnd || x > kNut + 6.0) && closest > 0.5 * sp + 1.5) return -1;
        return best;
    }

    // The fret played at x: 0 over the body and past the nut.
    int fretAt(double x) const {
        if (x < kBoardEnd || x >= kNut) return 0;
        for (int n = 1; n <= kFrets; ++n)
            if (x >= fretX[n]) return n;
        return kFrets;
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

    bool inside(double x, double y, double rx, double ry, double rw, double rh) const {
        return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
    }

    // The switch under the pointer (sets hotOption too), or -1.
    int switchAt(double x, double y) {
        hotOption = -1;
        if (inside(x, y, kToggleX - 46.0, kToggleY - 40.0, 92.0, 62.0)) {
            hotOption = x < kToggleX - 16.0 ? 2 : (x < kToggleX + 16.0 ? 1 : 0);
            return 0;
        }
        if (inside(x, y, kCapX, kCapY, kCapW, kPlateH)) return 1;
        if (inside(x, y, kOutX, kOutY, kOutW, kPlateH)) return 2;
        for (int j = 0; j < 3; ++j) {
            const double ry = kRowTop + j * kRowStep;
            if (inside(x, y, kModeX, ry, kRowW, kRowH)) {
                hotOption = j;
                return 3;
            }
            if (inside(x, y, kCabX, ry, kRowW, kRowH)) {
                hotOption = j;
                return 4;
            }
        }
        if (inside(x, y, kOsX, kOsY, 2.0 * kOsW, kOsH)) {
            hotOption = x < kOsX + kOsW ? 0 : 1;
            return 5;
        }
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

    // A small slotted chrome screw.
    void screw(Canvas& g, double x, double y, double r, int seed) {
        g.fillStyle(0x000000);
        g.globalAlpha(0.3);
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
        g.lineWidth(max(0.7, r * 0.28));
        g.lineCap(LineCap::Butt);
        g.beginPath();
        g.moveTo(x - cos(a) * r * 0.75, y - sin(a) * r * 0.75);
        g.lineTo(x + cos(a) * r * 0.75, y + sin(a) * r * 0.75);
        g.stroke();
    }

    // Polished chrome: the light from above, a bright reflection, the dark
    // horizon below it, a dark edge and a lit bevel.
    void chrome(Canvas& g, double x, double y, double w, double h, double r) {
        g.fillStyle(0x000000);
        g.globalAlpha(0.35);
        g.beginPath();
        g.roundRect(x + 1.2, y + 2.2, w, h, r);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, y, 0, y + h, 0xf2f4f6, 0x6f767e);
        g.beginPath();
        g.roundRect(x, y, w, h, r);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.55);
        g.beginPath();
        g.roundRect(x + 2.0, y + h * 0.14, w - 4.0, h * 0.16, min(r, h * 0.08));
        g.fill();
        g.fillStyle(0x2f343a);
        g.globalAlpha(0.32);
        g.beginPath();
        g.roundRect(x + 1.5, y + h * 0.56, w - 3.0, h * 0.1, min(r, h * 0.05));
        g.fill();
        g.globalAlpha(1.0);
        g.strokeStyle(0x3b4046);
        g.lineWidth(0.8);
        g.beginPath();
        g.roundRect(x, y, w, h, r);
        g.stroke();
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.6);
        g.lineWidth(0.7);
        g.beginPath();
        g.roundRect(x + 1.0, y + 1.0, w - 2.0, h - 2.0, max(0.5, r - 1.0));
        g.stroke();
        g.globalAlpha(1.0);
    }

    // A jewel lamp: dark ruby when off, warm amber when lit (0..1).
    void jewel(Canvas& g, double x, double y, double r, double lit) {
        if (lit > 0.0) {
            g.fillStyle(kAccent);
            for (int i = 0; i < 4; ++i) {
                g.globalAlpha(lit * (0.2 - 0.045 * i));
                g.beginPath();
                g.circle(x, y, r + 2.0 + 3.2 * i);
                g.fill();
            }
        }
        g.globalAlpha(1.0);
        g.radialGradient(x - r * 0.3, y - r * 0.35, 0.3, r * 1.6, 0xfbfcfd, 0x6a7078);
        g.beginPath();
        g.circle(x, y, r + 1.8);
        g.fill();
        g.radialGradient(x - r * 0.25, y - r * 0.3, 0.2, r * 1.2,
                         mixColour(0x7a1e14, 0xfff0c0, lit), mixColour(0x2a0604, 0xc4520e, lit));
        g.beginPath();
        g.circle(x, y, r);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.55);
        g.beginPath();
        g.ellipse(x - r * 0.3, y - r * 0.38, r * 0.34, r * 0.2);
        g.fill();
        g.globalAlpha(1.0);
    }

    // --- The backdrop and the readout -----------------------------------------------------

    void drawBackdrop(Canvas& g) {
        g.fillStyle(0x0e0c0d);
        g.fillRect(0, 0, kEdW, kEdH);
        g.radialGradient(470, 190, 40, 640, 0x231d1e, 0x0e0c0d);
        g.fillRect(0, 0, kEdW, kEdH);
        // A faint weave, so the dark has a surface.
        g.fillStyle(0xffffff);
        g.globalAlpha(0.012);
        g.beginPath();
        for (double yy = 1.0; yy < 346.0; yy += 3.0) g.rect(0, yy, kEdW, 0.7);
        g.fill();
        g.globalAlpha(1.0);
    }

    // What is under the pointer, or the bass at rest.
    void drawReadout(Canvas& g) {
        const double x = 18.0, y = 14.0, w = 272.0, h = 24.0;
        g.fillStyle(0xffffff);
        g.globalAlpha(0.06);
        g.beginPath();
        g.roundRect(x - 0.5, y - 0.5, w + 1, h + 2, 12.5);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, y, 0, y + h, 0x050405, 0x0d0b0c);
        g.beginPath();
        g.roundRect(x, y, w, h, 12);
        g.fill();
        g.strokeStyle(0x2c2627);
        g.lineWidth(1);
        g.stroke();
        g.textBaseline(TextBaseline::Middle);
        const double cy = y + h * 0.5 + 0.5;
        const int k = dragging == 1 ? dragKnob : hotKnob;
        if (k >= 0) {
            g.fillStyle(0x968c88);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            knobLabel(g, k, x + 14, cy);
            g.fillStyle(knobActive(k) ? 0xf2ece4 : 0x857c78);
            g.monoFont(11);
            g.textAlign(TextAlign::Right);
            knobValue(g, k, x + w - 14, cy);
            return;
        }
        if (hotSwitch >= 0) {
            g.fillStyle(0x968c88);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            switchTitle(g, hotSwitch, x + 14, cy);
            g.fillStyle(0xf2ece4);
            g.monoFont(11);
            g.textAlign(TextAlign::Right);
            switchValue(g, hotSwitch, x + w - 14, cy);
            return;
        }
        const int s = dragging == 2 ? heldString : hotString;
        const int f = dragging == 2 ? heldFret : hotFret;
        if (s >= 0 && f >= 0) {
            const Array<const char*, 4> strings = {"E", "A", "D", "G"};
            const Array<const char*, 12> names = {"C",  "C#", "D",  "D#", "E",  "F",
                                                  "F#", "G",  "G#", "A",  "A#", "B"};
            const int note = 28 + 5 * s + f;
            g.fillStyle(0x968c88);
            g.boldFont(8.5);
            g.textAlign(TextAlign::Left);
            g.fillText(strings[s], x + 14, cy);
            const double sx = x + 14 + g.measureText(strings[s]);
            if (f == 0)
                g.fillText(" STR  ·  OPEN", sx, cy);
            else
                g.fillText(format(" STR  ·  FRET %d", f), sx, cy);
            g.fillStyle(dragging == 2 ? 0xffd08a : 0xf2ece4);
            g.monoFont(11);
            g.textAlign(TextAlign::Right);
            const double ox = x + w - 14;
            const char* octave = format("%d", idiv(note, 12) - 1);
            g.fillText(octave, ox, cy);
            g.fillText(names[note % 12], ox - g.measureText(octave), cy);
            return;
        }
        // At rest: the name, and the two pickups' levels.
        g.fillStyle(0x7d7471);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Left);
        g.fillText("ROWAN  ·  DUAL-PICKUP BASS", x + 14, cy);
        const double mx = x + w - 84.0, mw = 66.0;
        g.boldFont(7);
        g.textAlign(TextAlign::Right);
        g.fillStyle(0x968c88);
        g.fillText("N", mx - 4, cy - 3.6);
        g.fillText("B", mx - 4, cy + 3.8);
        for (int b = 0; b < 2; ++b) {
            const double by = b == 0 ? cy - 5.2 : cy + 2.2;
            g.fillStyle(0x221d1e);
            g.beginPath();
            g.roundRect(mx, by, mw, 3.2, 1.6);
            g.fill();
            const double db = b == 0 ? neckLevel.get() : bridgeLevel.get();
            const double level = clamp((db + 48.0) / 48.0, 0.0, 1.0);
            if (level > 0.0) {
                if (b == 0)
                    g.linearGradient(mx, 0, mx + mw, 0, 0x7a4a1c, kAccent);
                else
                    g.linearGradient(mx, 0, mx + mw, 0, 0x5d646c, 0xe9edf1);
                g.beginPath();
                g.roundRect(mx, by, max(3.2, mw * level), 3.2, 1.6);
                g.fill();
            }
        }
    }

    // --- The body -------------------------------------------------------------------------

    void drawShadows(Canvas& g) {
        g.fillStyle(0x000000);
        for (int i = 0; i < 3; ++i) {
            const double dx = 1.5 + 2.5 * i, dy = 2.5 + 3.5 * i;
            g.globalAlpha(0.3 - 0.07 * i);
            outline(g, 0, dx, dy);
            g.fill();
            outline(g, 2, dx, dy);
            g.fill();
            g.beginPath();
            g.moveTo(kBoardEnd + dx, boardTop(kBoardEnd) + dy);
            g.lineTo(kNut + 6.0 + dx, boardTop(kNut + 6.0) + dy);
            g.lineTo(kNut + 6.0 + dx, boardBottom(kNut + 6.0) + dy);
            g.lineTo(kBoardEnd + dx, boardBottom(kBoardEnd) + dy);
            g.closePath();
            g.fill();
        }
        g.globalAlpha(1.0);
    }

    // A sunburst: copies of the outline, each smaller and lighter, from a
    // dark cherry edge to a honey centre, so the burst follows the shape.
    void sunburst(Canvas& g, int slot, double cx, double cy, int steps, double low) {
        g.fillStyle(0x4a070b);
        outline(g, slot, 0, 0);
        g.fill();
        for (int i = 1; i <= steps; ++i) {
            const double t = static_cast<double>(i) / steps;
            const double s = 1.0 - (1.0 - low) * t;
            int c = 0;
            if (t < 0.22)
                c = mixColour(0x4a070b, 0x8a1514, t / 0.22);
            else if (t < 0.45)
                c = mixColour(0x8a1514, 0xb8301b, (t - 0.22) / 0.23);
            else if (t < 0.65)
                c = mixColour(0xb8301b, 0xd06a31, (t - 0.45) / 0.2);
            else if (t < 0.83)
                c = mixColour(0xd06a31, 0xe2a35c, (t - 0.65) / 0.18);
            else
                c = mixColour(0xe2a35c, 0xedc27c, (t - 0.83) / 0.17);
            g.save();
            g.translate(cx, cy);
            g.scale(s, s);
            g.translate(-cx, -cy);
            g.fillStyle(c);
            g.globalAlpha(0.6);
            outline(g, slot, 0, 0);
            g.fill();
            g.restore();
        }
        g.globalAlpha(1.0);
    }

    // The maple's grain: fine horizontal strokes, kept inside the outline
    // by its crossings with each row.
    void grain(Canvas& g, int slot, double top, double bottom, int seed) {
        const int base = slot * 200;
        const int n = polyN[slot];
        for (int pass = 0; pass < 2; ++pass) {
            g.fillStyle(pass == 0 ? 0x2a0503 : 0xffe2b0);
            g.globalAlpha(pass == 0 ? 0.1 : 0.05);
            g.beginPath();
            int row = 0;
            for (double y = top; y < bottom; y += 2.3) {
                ++row;
                if ((grainAt(seed + row) < 0.5) != (pass == 0)) continue;
                const double yy = y + grainAt(seed + row + 333) * 1.4;
                Array<double, 12> xs;
                int m = 0;
                for (int i = 0; i < n - 1 && m < 12; ++i) {
                    const double y0 = polyY[base + i], y1 = polyY[base + i + 1];
                    if ((y0 <= yy && y1 > yy) || (y1 <= yy && y0 > yy)) {
                        const double t = (yy - y0) / (y1 - y0);
                        xs[m] = polyX[base + i] + t * (polyX[base + i + 1] - polyX[base + i]);
                        ++m;
                    }
                }
                for (int i = 1; i < m; ++i)
                    for (int j = i; j > 0 && xs[j - 1] > xs[j]; --j) {
                        const double sw = xs[j];
                        xs[j] = xs[j - 1];
                        xs[j - 1] = sw;
                    }
                for (int i = 0; i + 1 < m; i += 2) {
                    const double x0 = xs[i] + 3.0, x1 = xs[i + 1] - 3.0;
                    double x = x0 + grainAt(seed + row + 77) * 30.0;
                    int piece = 0;
                    while (x < x1) {
                        const double len = 30.0 + 120.0 * grainAt(seed + row * 7 + piece);
                        const double wob = (grainAt(seed + row * 3 + piece + 911) - 0.5) * 0.8;
                        g.rect(x, yy + wob, min(len, x1 - x), 0.55 + 0.5 * grainAt(row + piece));
                        x += len + 10.0 + 40.0 * grainAt(seed + row * 5 + piece + 51);
                        ++piece;
                    }
                }
            }
            g.fill();
        }
        g.globalAlpha(1.0);
    }

    void drawBody(Canvas& g) {
        sunburst(g, 0, 214.0, 196.0, 26, 0.5);
        grain(g, 0, 48.0, 346.0, 401);
        // The lacquer's gloss: a long soft reflection over the upper bout and
        // a sharper one along the lower.
        g.fillStyle(0xffffff);
        for (int i = 0; i < 3; ++i) {
            g.globalAlpha(0.045 + 0.02 * i);
            const double inset = 5.0 * i;
            g.beginPath();
            g.moveTo(58.0 + inset * 2.0, 128.0 - inset);
            g.bezierCurveTo(70.0 + inset, 80.0 + inset * 0.6, 150.0, 60.0 + inset, 236.0,
                            64.0 + inset);
            g.bezierCurveTo(290.0 - inset * 3.0, 68.0 + inset, 330.0 - inset * 4.0, 90.0,
                            372.0 - inset * 6.0, 84.0 + inset * 0.4);
            g.bezierCurveTo(300.0, 96.0, 200.0, 74.0 + inset, 124.0 + inset, 86.0 + inset);
            g.bezierCurveTo(92.0 + inset, 92.0 + inset, 72.0 + inset, 108.0, 58.0 + inset * 2.0,
                            128.0 - inset);
            g.closePath();
            g.fill();
        }
        g.strokeStyle(0xffffff);
        g.lineCap(LineCap::Round);
        g.globalAlpha(0.22);
        g.lineWidth(1.2);
        g.beginPath();
        g.moveTo(84.0, 312.0);
        g.bezierCurveTo(130.0, 334.0, 200.0, 336.0, 246.0, 330.0);
        g.stroke();
        g.globalAlpha(0.3);
        g.beginPath();
        g.moveTo(436.0, 84.0);
        g.bezierCurveTo(456.0, 84.0, 468.0, 94.0, 474.0, 104.0);
        g.stroke();
        g.globalAlpha(1.0);
        binding(g, 0);
    }

    // Cream binding round an outline, a dark line each side of it.
    void binding(Canvas& g, int slot) {
        g.lineJoin(LineJoin::Round);
        g.strokeStyle(0x1c0806);
        g.globalAlpha(0.8);
        g.lineWidth(5.2);
        outline(g, slot, 0, 0);
        g.stroke();
        g.globalAlpha(1.0);
        g.strokeStyle(0xf1eadb);
        g.lineWidth(3.2);
        outline(g, slot, 0, 0);
        g.stroke();
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.65);
        g.lineWidth(0.8);
        outline(g, slot, -0.3, -0.6);
        g.stroke();
        g.globalAlpha(1.0);
        g.lineJoin(LineJoin::Miter);
    }

    void drawGuard(Canvas& g) {
        // Its shadow on the lacquer, the white plastic, the bevel.
        g.fillStyle(0x000000);
        g.globalAlpha(0.35);
        outline(g, 1, 1.4, 2.4);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(150, 124, 400, 330, 0xfaf8f3, 0xe3ded2);
        outline(g, 1, 0, 0);
        g.fill();
        g.strokeStyle(0xb9b1a2);
        g.lineWidth(1.6);
        g.lineJoin(LineJoin::Round);
        outline(g, 1, 0, 0);
        g.stroke();
        g.strokeStyle(0xffffff);
        g.lineWidth(0.8);
        g.globalAlpha(0.9);
        outline(g, 1, 0.5, 0.7);
        g.stroke();
        g.globalAlpha(1.0);
        g.lineJoin(LineJoin::Miter);
        // A soft reflection across it.
        g.fillStyle(0xffffff);
        g.globalAlpha(0.35);
        g.beginPath();
        g.moveTo(160.0, 300.0);
        g.bezierCurveTo(220.0, 312.0, 300.0, 300.0, 380.0, 262.0);
        g.bezierCurveTo(330.0, 288.0, 230.0, 304.0, 160.0, 300.0);
        g.fill();
        g.globalAlpha(1.0);
        const Array<double, 16> sx = {218.0, 307.0, 218.0, 330.0, 430.0, 396.0, 318.0, 232.0,
                                      158.0, 152.0, 0.0,   0.0,   0.0,   0.0,   0.0,   0.0};
        const Array<double, 16> sy = {130.0, 130.0, 206.0, 208.0, 224.0, 262.0, 310.0, 320.0,
                                      312.0, 238.0, 0.0,   0.0,   0.0,   0.0,   0.0,   0.0};
        for (int i = 0; i < 10; ++i) screw(g, sx[i], sy[i], 2.3, 61 + i);
    }

    // --- The hardware on the body ---------------------------------------------------------

    void drawBridge(Canvas& g) {
        // The tailpiece: a tapered chrome cover over the string anchors, its
        // raised centre and engraved edge.
        g.fillStyle(0x000000);
        g.globalAlpha(0.35);
        tailpiece(g, 1.2, 2.4);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, kMid - 40.0, 0, kMid + 40.0, 0xf2f4f6, 0x6f767e);
        tailpiece(g, 0.0, 0.0);
        g.fill();
        g.strokeStyle(0x3b4046);
        g.lineWidth(0.8);
        g.stroke();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.5);
        g.fillRect(57.0, kMid - 24.0, 40.0, 7.0);
        g.fillStyle(0x2f343a);
        g.globalAlpha(0.28);
        g.fillRect(57.0, kMid + 6.0, 40.0, 6.0);
        g.globalAlpha(1.0);
        g.linearGradient(70.0, 0, 86.0, 0, 0xfdfdfe, 0x9aa1a8);
        g.beginPath();
        g.roundRect(72.0, kMid - 30.0, 14.0, 60.0, 5.0);
        g.fill();
        g.strokeStyle(0x5b6168);
        g.lineWidth(0.6);
        g.stroke();
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.6);
        g.lineWidth(0.7);
        tailpiece(g, 0.0, 0.0);
        g.stroke();
        g.globalAlpha(1.0);
        // The bridge plate, the saddles, the mute's screws.
        chrome(g, 100.0, kMid - 42.0, 30.0, 84.0, 4.0);
        for (int k = 0; k < kStrings; ++k) {
            const double y = stringY(k, kSaddle);
            const double x = saddleX(k);
            g.fillStyle(0x000000);
            g.globalAlpha(0.35);
            g.beginPath();
            g.roundRect(x - 6.0 + 0.8, y - 5.0 + 1.4, 11.0, 10.0, 2.0);
            g.fill();
            g.globalAlpha(1.0);
            g.linearGradient(x - 6.0, 0, x + 5.0, 0, 0xfdfdfe, 0x8a9198);
            g.beginPath();
            g.roundRect(x - 6.0, y - 5.0, 11.0, 10.0, 2.0);
            g.fill();
            g.strokeStyle(0x454b52);
            g.lineWidth(0.6);
            g.stroke();
            g.strokeStyle(0x2c3036);
            g.lineWidth(1.0);
            g.beginPath();
            g.moveTo(x - 4.0, y);
            g.lineTo(x + 3.0, y);
            g.stroke();
            // Its intonation screw back to the plate's edge.
            g.strokeStyle(0x5c636a);
            g.lineWidth(1.4);
            g.beginPath();
            g.moveTo(x + 5.0, y + 0.5);
            g.lineTo(128.0, y + 0.5);
            g.stroke();
        }
        screw(g, 115.0, kMid - 36.0, 2.4, 7);
        screw(g, 115.0, kMid + 36.0, 2.4, 8);
        screw(g, 76.0, kMid - 31.0, 2.2, 9);
        screw(g, 76.0, kMid + 31.0, 2.2, 10);
    }

    void tailpiece(Canvas& g, double dx, double dy) const {
        const double y = kMid + dy, x0 = 52.0 + dx, x1 = 99.0 + dx;
        g.beginPath();
        g.moveTo(x0 + 6.0, y - 30.0);
        g.lineTo(x1 - 6.0, y - 40.0);
        g.quadraticCurveTo(x1, y - 41.0, x1, y - 34.0);
        g.lineTo(x1, y + 34.0);
        g.quadraticCurveTo(x1, y + 41.0, x1 - 6.0, y + 40.0);
        g.lineTo(x0 + 6.0, y + 30.0);
        g.quadraticCurveTo(x0, y + 29.0, x0, y + 22.0);
        g.lineTo(x0, y - 22.0);
        g.quadraticCurveTo(x0, y - 29.0, x0 + 6.0, y - 30.0);
        g.closePath();
    }

    // A warm glow round an engaged pickup, livelier with its level.
    void pickupGlow(Canvas& g, double x, double y, double w, double h, double r, double db) {
        const double live = clamp((db + 42.0) / 42.0, 0.0, 1.0);
        g.strokeStyle(kAccent);
        for (int i = 0; i < 4; ++i) {
            g.globalAlpha((0.15 - 0.032 * i) * (0.7 + 0.6 * live));
            g.lineWidth(2.4);
            const double e = 1.5 + 2.4 * i;
            g.beginPath();
            g.roundRect(x - e, y - e, w + 2.0 * e, h + 2.0 * e, r + e);
            g.stroke();
        }
        g.globalAlpha(1.0);
    }

    void drawBridgePickup(Canvas& g) {
        const double x = 142.0, y = kMid - 40.0, w = 64.0, h = 80.0;
        if (pickup.index() != 0 && bridgeVol.value() > 0.0)
            pickupGlow(g, x, y, w, h, 10.0, bridgeLevel.get());
        chrome(g, x, y, w, h, 10.0);
        // The black surround, glossy.
        g.fillStyle(0x0b0b0c);
        g.beginPath();
        g.roundRect(x + 8.0, y + 9.0, w - 16.0, h - 18.0, 6.0);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.09);
        g.beginPath();
        g.roundRect(x + 9.0, y + 10.0, w - 18.0, (h - 18.0) * 0.42, 5.0);
        g.fill();
        g.globalAlpha(1.0);
        // The pickup's chrome cover and its pole pieces under the strings.
        chrome(g, kBridgePickup - 10.0, y + 13.0, 20.0, h - 26.0, 5.0);
        for (int k = 0; k < kStrings; ++k) {
            const double py = stringY(k, kBridgePickup);
            g.fillStyle(0x30353b);
            g.beginPath();
            g.circle(kBridgePickup, py, 3.4);
            g.fill();
            g.radialGradient(kBridgePickup - 1.0, py - 1.2, 0.2, 3.6, 0xffffff, 0x8b9299);
            g.beginPath();
            g.circle(kBridgePickup, py, 2.6);
            g.fill();
        }
        screw(g, x + 5.5, y + 5.5, 2.1, 21);
        screw(g, x + w - 5.5, y + 5.5, 2.1, 22);
        screw(g, x + 5.5, y + h - 5.5, 2.1, 23);
        screw(g, x + w - 5.5, y + h - 5.5, 2.1, 24);
    }

    void drawNeckPickup(Canvas& g) {
        const double x = 248.0, y = kMid - 36.0, w = 50.0, h = 72.0;
        if (pickup.index() != 2 && neckVol.value() > 0.0)
            pickupGlow(g, x, y, w, h, 9.0, neckLevel.get());
        chrome(g, x, y, w, h, 9.0);
        // The slotted cover: two banks of slots either side of a polished bar.
        g.linearGradient(0, y + 6.0, 0, y + h - 6.0, 0xdfe3e7, 0x8f969d);
        g.beginPath();
        g.roundRect(x + 6.0, y + 6.0, w - 12.0, h - 12.0, 5.0);
        g.fill();
        g.strokeStyle(0x50565d);
        g.lineWidth(0.7);
        g.stroke();
        for (int bank = 0; bank < 2; ++bank) {
            const double sy = bank == 0 ? y + 10.0 : y + h * 0.5 + 4.0;
            const double sh = h * 0.5 - 14.0;
            g.fillStyle(0x1d2024);
            g.beginPath();
            for (int i = 0; i < 5; ++i) g.roundRect(x + 11.0 + i * 6.4, sy, 3.0, sh, 1.5);
            g.fill();
            g.fillStyle(0xffffff);
            g.globalAlpha(0.55);
            g.beginPath();
            for (int i = 0; i < 5; ++i) g.rect(x + 14.2 + i * 6.4, sy + 1.0, 0.8, sh - 2.0);
            g.fill();
            g.globalAlpha(1.0);
        }
        g.fillStyle(0xffffff);
        g.globalAlpha(0.7);
        g.fillRect(x + 8.0, y + h * 0.5 - 1.5, w - 16.0, 1.2);
        g.globalAlpha(1.0);
    }

    // The 3-way toggle: a chrome bat pointing at its position, the names
    // round it (bridge left, neck right, as the pickups lie).
    void drawToggle(Canvas& g) {
        const double x = kToggleX, y = kToggleY;
        const int at = pickup.index();
        const Array<const char*, 3> names = {"NECK", "BOTH", "BRIDGE"};
        const Array<double, 3> lx = {x + 32.0, x, x - 32.0};
        const Array<double, 3> ly = {y - 26.0, y - 32.0, y - 26.0};
        g.boldFont(7.5);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        for (int j = 0; j < 3; ++j) {
            const bool on = j == at;
            const bool hot = hotSwitch == 0 && hotOption == j;
            g.fillStyle(on ? 0x1a1513 : (hot ? 0x5a4e46 : 0x8f857a));
            g.fillText(names[j], lx[j], ly[j]);
            if (on) {
                g.fillStyle(0xc4520e);
                g.beginPath();
                g.circle(lx[j], ly[j] + 7.5, 1.6);
                g.fill();
            }
        }
        g.fillStyle(0x8f857a);
        g.boldFont(7);
        g.fillText("PICKUP", x, y + 22.0);
        // The ring nut.
        g.fillStyle(0x000000);
        g.globalAlpha(0.3);
        g.beginPath();
        g.circle(x + 1.0, y + 2.0, 10.0);
        g.fill();
        g.globalAlpha(1.0);
        g.radialGradient(x - 3.0, y - 3.5, 0.5, 12.0, 0xffffff, 0x737a82);
        g.beginPath();
        g.circle(x, y, 9.0);
        g.fill();
        g.strokeStyle(0x4b5158);
        g.lineWidth(0.7);
        g.stroke();
        g.radialGradient(x + 1.0, y + 1.0, 0.5, 6.0, 0x9aa1a8, 0x3b4046);
        g.beginPath();
        g.circle(x, y, 4.6);
        g.fill();
        // The bat, tilted to its position, its shadow first.
        const double tilt = at == 0 ? 0.62 : (at == 2 ? -0.62 : 0.0);
        const double ux = sin(tilt), uy = -cos(tilt);
        const double len = 19.0;
        g.lineCap(LineCap::Round);
        g.strokeStyle(0x000000);
        g.globalAlpha(0.25);
        g.lineWidth(4.6);
        g.beginPath();
        g.moveTo(x + 2.0, y + 3.0);
        g.lineTo(x + ux * len * 0.8 + 6.0, y + uy * len * 0.8 + 8.0);
        g.stroke();
        g.globalAlpha(1.0);
        g.strokeStyle(0x5f666d);
        g.lineWidth(4.4);
        g.beginPath();
        g.moveTo(x, y);
        g.lineTo(x + ux * len, y + uy * len);
        g.stroke();
        g.strokeStyle(0xf3f5f7);
        g.lineWidth(1.6);
        g.beginPath();
        g.moveTo(x - uy * 0.9, y + ux * 0.9);
        g.lineTo(x + ux * len - uy * 0.9, y + uy * len + ux * 0.9);
        g.stroke();
        const double tx = x + ux * len, ty = y + uy * len;
        g.radialGradient(tx - 1.2, ty - 1.4, 0.3, 4.6, 0xffffff, 0x6b727a);
        g.beginPath();
        g.circle(tx, ty, 3.4);
        g.fill();
        g.strokeStyle(0x454b52);
        g.lineWidth(0.6);
        g.stroke();
        g.lineCap(LineCap::Butt);
    }

    // A small chrome plate with engraved lettering.
    void plate(Canvas& g, double x, double y, double w, double h, bool hot) {
        chrome(g, x, y, w, h, h * 0.5);
        if (hot) {
            g.strokeStyle(kAccent);
            g.globalAlpha(0.9);
            g.lineWidth(1.3);
            g.beginPath();
            g.roundRect(x - 1.5, y - 1.5, w + 3.0, h + 3.0, h * 0.5 + 1.5);
            g.stroke();
            g.globalAlpha(1.0);
        }
    }

    void drawPlates(Canvas& g) {
        // Vintage Cap: a jewel and its name.
        plate(g, kCapX, kCapY, kCapW, kPlateH, hotSwitch == 1);
        const double cy = kCapY + kPlateH * 0.5;
        jewel(g, kCapX + 10.5, cy, 4.0, vintageCap.on() ? 1.0 : 0.0);
        g.fillStyle(0x23272c);
        g.boldFont(7.5);
        g.textAlign(TextAlign::Left);
        g.textBaseline(TextBaseline::Middle);
        g.fillText("VINTAGE CAP", kCapX + 21.0, cy + 0.5);
        // Output: two jacks, the second lit in split stereo, and the mode.
        plate(g, kOutX, kOutY, kOutW, kPlateH, hotSwitch == 2);
        const double oy = kOutY + kPlateH * 0.5;
        const bool split = outputMode.index() == 1;
        for (int j = 0; j < 2; ++j) {
            const double jx = kOutX + 10.0 + 12.0 * j;
            const bool live = j == 0 || split;
            g.radialGradient(jx - 1.5, oy - 1.8, 0.3, 7.0, 0xffffff, 0x5c636a);
            g.beginPath();
            g.circle(jx, oy, 4.8);
            g.fill();
            g.fillStyle(0x08090a);
            g.beginPath();
            g.circle(jx, oy, 2.5);
            g.fill();
            if (live) {
                g.strokeStyle(kAccent);
                g.globalAlpha(0.85);
                g.lineWidth(1.0);
                g.beginPath();
                g.circle(jx, oy, 3.7);
                g.stroke();
                g.globalAlpha(1.0);
            }
        }
        g.fillStyle(0x23272c);
        g.boldFont(7.5);
        g.textAlign(TextAlign::Left);
        g.fillText(split ? "SPLIT STEREO" : "MONO", kOutX + 31.0, oy + 0.5);
    }

    // --- The neck and the headstock -------------------------------------------------------

    void drawBoard(Canvas& g) {
        const double x0 = kBoardEnd, x1 = kNut + 6.0;
        g.linearGradient(0, kMid - kBoardHalfBody, 0, kMid, 0x6a391d, 0x8d522c);
        g.beginPath();
        g.moveTo(x0, boardTop(x0));
        g.lineTo(x1, boardTop(x1));
        g.lineTo(x1, kMid + 0.5);
        g.lineTo(x0, kMid + 0.5);
        g.closePath();
        g.fill();
        g.linearGradient(0, kMid, 0, kMid + kBoardHalfBody, 0x8d522c, 0x64361b);
        g.beginPath();
        g.moveTo(x0, kMid);
        g.lineTo(x1, kMid);
        g.lineTo(x1, boardBottom(x1));
        g.lineTo(x0, boardBottom(x0));
        g.closePath();
        g.fill();
        // The rosewood's streaks along the neck.
        for (int pass = 0; pass < 2; ++pass) {
            g.fillStyle(pass == 0 ? 0x2a1206 : 0xe0a46c);
            g.globalAlpha(pass == 0 ? 0.2 : 0.07);
            g.beginPath();
            for (int i = 0; i < 70; ++i) {
                if ((grainAt(900 + i) < 0.55) != (pass == 0)) continue;
                const double f = 0.04 + 0.92 * grainAt(1300 + i);
                const double a = x0 + grainAt(1700 + i) * 300.0;
                const double b = min(x1, a + 120.0 + grainAt(2100 + i) * 420.0);
                const double ya = boardTop(a) + f * (boardBottom(a) - boardTop(a));
                const double yb = boardTop(b) + f * (boardBottom(b) - boardTop(b));
                const double th = 0.5 + 0.9 * grainAt(2500 + i);
                g.moveTo(a, ya);
                g.lineTo(b, yb);
                g.lineTo(b, yb + th);
                g.lineTo(a, ya + th);
                g.closePath();
            }
            g.fill();
        }
        g.globalAlpha(1.0);
        // The inlays, then the frets over them.
        inlays(g);
        frets(g);
        // The cream binding along both edges, and the body end's shadow.
        for (int side = 0; side < 2; ++side) {
            const double ya = side == 0 ? boardTop(x0) : boardBottom(x0);
            const double yb = side == 0 ? boardTop(x1) : boardBottom(x1);
            const double d = side == 0 ? 2.8 : -2.8;
            g.fillStyle(0xf1eadb);
            g.beginPath();
            g.moveTo(x0, ya);
            g.lineTo(x1, yb);
            g.lineTo(x1, yb + d);
            g.lineTo(x0, ya + d);
            g.closePath();
            g.fill();
            g.strokeStyle(side == 0 ? 0xffffff : 0x9a8f7c);
            g.globalAlpha(0.7);
            g.lineWidth(0.6);
            g.beginPath();
            g.moveTo(x0, ya + (side == 0 ? 0.3 : -0.3));
            g.lineTo(x1, yb + (side == 0 ? 0.3 : -0.3));
            g.stroke();
            g.globalAlpha(1.0);
        }
        g.fillStyle(0x000000);
        g.globalAlpha(0.35);
        g.fillRect(x0, boardTop(x0), 1.4, boardBottom(x0) - boardTop(x0));
        g.globalAlpha(1.0);
    }

    void frets(Canvas& g) {
        for (int pass = 0; pass < 3; ++pass) {
            const double off = pass == 0 ? 1.8 : (pass == 1 ? 0.0 : -0.5);
            g.strokeStyle(pass == 0 ? 0x000000 : (pass == 1 ? 0x8d949b : 0xf8fafb));
            g.globalAlpha(pass == 0 ? 0.4 : 1.0);
            g.lineWidth(pass == 0 ? 1.3 : (pass == 1 ? 2.6 : 0.9));
            g.beginPath();
            for (int n = 1; n <= kFrets; ++n) {
                const double x = fretX[n] + off;
                g.moveTo(x, boardTop(x) + 2.6);
                g.lineTo(x, boardBottom(x) - 2.6);
            }
            g.stroke();
        }
        g.globalAlpha(1.0);
    }

    // Crushed pearl, in sharkfin triangles at the 3rd, 5th, 7th, 9th, 12th
    // and 15th frets: a pale base, a sheen across, and faint coloured facets.
    void inlays(Canvas& g) {
        const Array<int, 6> at = {3, 5, 7, 9, 12, 15};
        for (int i = 0; i < 6; ++i) {
            const int n = at[i];
            const double xl = fretX[n] + 3.5, xr = fretX[n - 1] - 3.5;
            const double yt = boardTop(xl) + 6.5, yb = boardBottom(xl) - 6.5;
            g.fillStyle(0x000000);
            g.globalAlpha(0.3);
            g.beginPath();
            g.moveTo(xl + 0.6, yt + 0.8);
            g.lineTo(xl + 0.6, yb + 0.8);
            g.lineTo(xr + 0.6, yb + 0.8);
            g.closePath();
            g.fill();
            g.globalAlpha(1.0);
            g.linearGradient(xl, yt, xr, yb, 0xfdfbf4, 0xd9d2c0);
            g.beginPath();
            g.moveTo(xl, yt);
            g.lineTo(xl, yb);
            g.lineTo(xr, yb);
            g.closePath();
            g.fill();
        }
        // The facets: small triangles of pink, green and blue lustre.
        const Array<int, 3> tint = {0xf3c8cf, 0xc9ead8, 0xc3d6f0};
        for (int c = 0; c < 3; ++c) {
            g.fillStyle(tint[c]);
            g.globalAlpha(0.4);
            g.beginPath();
            for (int i = 0; i < 6; ++i) {
                const int n = at[i];
                const double xl = fretX[n] + 3.5, xr = fretX[n - 1] - 3.5;
                const double yt = boardTop(xl) + 6.5, yb = boardBottom(xl) - 6.5;
                for (int f = 0; f < 5; ++f) {
                    for (int v = 0; v < 3; ++v) {
                        // A point inside the triangle (xl, yt) (xl, yb) (xr, yb).
                        const int seed = 3000 + c * 400 + i * 40 + f * 6 + v * 2;
                        double u = grainAt(seed), w = grainAt(seed + 1);
                        if (u + w > 1.0) {
                            u = 1.0 - u;
                            w = 1.0 - w;
                        }
                        const double px = xl + w * (xr - xl);
                        const double py = yt + (u + w) * (yb - yt);
                        if (v == 0)
                            g.moveTo(px, py);
                        else
                            g.lineTo(px, py);
                    }
                    g.closePath();
                }
            }
            g.fill();
        }
        g.globalAlpha(1.0);
        // The sheen along the long edge, and a crisp outline.
        for (int i = 0; i < 6; ++i) {
            const int n = at[i];
            const double xl = fretX[n] + 3.5, xr = fretX[n - 1] - 3.5;
            const double yt = boardTop(xl) + 6.5, yb = boardBottom(xl) - 6.5;
            g.strokeStyle(0xffffff);
            g.globalAlpha(0.75);
            g.lineWidth(1.0);
            g.beginPath();
            g.moveTo(xl + 2.0, yt + 6.0);
            g.lineTo(xl + 0.62 * (xr - xl), yt + 0.86 * (yb - yt));
            g.stroke();
            g.strokeStyle(0x8f8470);
            g.globalAlpha(0.7);
            g.lineWidth(0.6);
            g.beginPath();
            g.moveTo(xl, yt);
            g.lineTo(xl, yb);
            g.lineTo(xr, yb);
            g.closePath();
            g.stroke();
        }
        g.globalAlpha(1.0);
    }

    // The tuners' keys stick out from behind the headstock.
    void tunerKey(Canvas& g, double x, double edge, double dir) {
        const double ky = edge + dir * 11.0;
        const double sa = edge - dir * 6.0;
        g.fillStyle(0x000000);
        g.globalAlpha(0.3);
        g.beginPath();
        g.circle(x + 1.5, ky + 2.5, 6.5);
        g.fill();
        g.globalAlpha(1.0);
        // The shaft, with its collar at the headstock's edge.
        g.linearGradient(x - 2.6, 0, x + 2.6, 0, 0xf2f4f6, 0x5f666e);
        g.fillRect(x - 2.4, min(sa, ky), 4.8, abs(ky - sa));
        g.strokeStyle(0x454b52);
        g.lineWidth(0.6);
        g.strokeRect(x - 2.4, min(sa, ky), 4.8, abs(ky - sa));
        g.linearGradient(x - 4.0, 0, x + 4.0, 0, 0xf6f8f9, 0x666d75);
        g.fillRect(x - 3.6, edge + dir * 1.0 - 1.6, 7.2, 3.2);
        g.radialGradient(x - 2.0, ky - 2.4, 0.5, 8.5, 0xffffff, 0x737a82);
        g.beginPath();
        g.circle(x - 2.9, ky - 2.9, 3.4);
        g.circle(x + 2.9, ky - 2.9, 3.4);
        g.circle(x - 2.9, ky + 2.9, 3.4);
        g.circle(x + 2.9, ky + 2.9, 3.4);
        g.circle(x, ky, 3.6);
        g.fill();
        g.strokeStyle(0x4b5158);
        g.lineWidth(0.6);
        g.beginPath();
        g.circle(x, ky, 1.6);
        g.stroke();
    }

    // Each string's post: D and G above, A and E below (G and E outermost).
    double postX(int k) const { return k == 1 || k == 2 ? 898.0 : 946.0; }
    double postY(int k) const {
        if (k == 0) return kMid + 33.0;
        if (k == 1) return kMid + 26.0;
        if (k == 2) return kMid - 26.0;
        return kMid - 33.0;
    }

    void drawHeadstock(Canvas& g) {
        tunerKey(g, 898.0, 118.0, -1.0);
        tunerKey(g, 946.0, 106.0, -1.0);
        tunerKey(g, 898.0, 224.5, 1.0);
        tunerKey(g, 946.0, 238.0, 1.0);
        sunburst(g, 2, 922.0, 168.0, 30, 0.45);
        grain(g, 2, 98.0, 242.0, 707);
        g.fillStyle(0xffffff);
        g.globalAlpha(0.12);
        g.beginPath();
        g.moveTo(880.0, 128.0);
        g.bezierCurveTo(910.0, 116.0, 950.0, 108.0, 974.0, 106.0);
        g.bezierCurveTo(950.0, 116.0, 910.0, 124.0, 880.0, 128.0);
        g.fill();
        g.globalAlpha(1.0);
        binding(g, 2);
        // The nameplate: a white bell-shaped truss-rod cover.
        const double x0 = 857.0, x1 = 919.0;
        g.fillStyle(0x000000);
        g.globalAlpha(0.4);
        nameplate(g, x0 + 1.0, x1 + 1.0, 1.8);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, kMid - 14.0, 0, kMid + 14.0, 0xffffff, 0xe2ddd2);
        nameplate(g, x0, x1, 0.0);
        g.fill();
        g.strokeStyle(0x6e675c);
        g.lineWidth(0.7);
        g.stroke();
        screw(g, x0 + 4.0, kMid, 1.6, 31);
        screw(g, x1 - 5.0, kMid, 1.6, 32);
        g.save();
        g.translate(888.0, kMid + 0.5);
        g.rotate(-0.05);
        g.serifItalicFont(15.5);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        g.fillStyle(0x141112);
        g.fillText("Rowan", 0, 0);
        g.fillText("Rowan", 0.45, 0);
        g.restore();
        // The posts.
        for (int k = 0; k < kStrings; ++k) {
            const double px = postX(k), py = postY(k);
            g.fillStyle(0x000000);
            g.globalAlpha(0.35);
            g.beginPath();
            g.circle(px + 1.0, py + 1.8, 7.6);
            g.fill();
            g.globalAlpha(1.0);
            g.radialGradient(px - 2.4, py - 2.8, 0.5, 10.0, 0xffffff, 0x6f767e);
            g.beginPath();
            g.circle(px, py, 7.0);
            g.fill();
            g.strokeStyle(0x484e55);
            g.lineWidth(0.7);
            g.stroke();
            g.radialGradient(px - 1.0, py - 1.2, 0.3, 5.0, 0xe9ecef, 0x575e65);
            g.beginPath();
            g.circle(px, py, 3.8);
            g.fill();
            g.strokeStyle(0x2c3035);
            g.lineWidth(0.8);
            g.beginPath();
            g.moveTo(px - 2.6, py);
            g.lineTo(px + 2.6, py);
            g.stroke();
        }
        // The nut: bone, slotted.
        g.linearGradient(kNut, 0, kNut + 6.0, 0, 0xfbf7ec, 0xd7cfbd);
        g.fillRect(kNut, boardTop(kNut) - 0.5, 6.0, boardBottom(kNut) - boardTop(kNut) + 1.0);
        g.strokeStyle(0x8e8471);
        g.lineWidth(0.6);
        g.strokeRect(kNut, boardTop(kNut) - 0.5, 6.0, boardBottom(kNut) - boardTop(kNut) + 1.0);
    }

    void nameplate(Canvas& g, double x0, double x1, double dy) {
        const double y = kMid + dy;
        g.beginPath();
        g.moveTo(x0, y - 8.5);
        g.lineTo(x1 - 14.0, y - 13.5);
        g.bezierCurveTo(x1 - 4.0, y - 13.5, x1, y - 7.0, x1, y);
        g.bezierCurveTo(x1, y + 7.0, x1 - 4.0, y + 13.5, x1 - 14.0, y + 13.5);
        g.lineTo(x0, y + 8.5);
        g.quadraticCurveTo(x0 - 3.0, y, x0, y - 8.5);
        g.closePath();
    }

    // --- The strings ----------------------------------------------------------------------

    double stringWidth(int k) const {
        const Array<double, 4> w = {3.2, 2.6, 2.0, 1.55};
        return w[k];
    }

    // One straight run of string k: shadow, steel, the winding, the shine.
    void stringRun(Canvas& g, int k, double xa, double ya, double xb, double yb, bool shadow) {
        const double w = stringWidth(k);
        g.lineCap(LineCap::Round);
        if (shadow) {
            g.strokeStyle(0x000000);
            g.globalAlpha(0.4);
            g.lineWidth(w + 0.6);
            g.beginPath();
            g.moveTo(xa + 1.2, ya + 2.6);
            g.lineTo(xb + 1.2, yb + 2.6);
            g.stroke();
        }
        g.globalAlpha(1.0);
        g.strokeStyle(0x6e737a);
        g.lineWidth(w);
        g.beginPath();
        g.moveTo(xa, ya);
        g.lineTo(xb, yb);
        g.stroke();
        // The roundwound winding: fine slanted ticks.
        const double len = sqrt((xb - xa) * (xb - xa) + (yb - ya) * (yb - ya));
        const double step = 1.2 + 0.45 * w;
        const int count = toInt(len / step);
        const double ux = (xb - xa) / max(len, 1.0), uy = (yb - ya) / max(len, 1.0);
        g.strokeStyle(0x2d3136);
        g.globalAlpha(0.55);
        g.lineWidth(0.55);
        g.lineCap(LineCap::Butt);
        g.beginPath();
        for (int i = 0; i < count; ++i) {
            const double cx = xa + ux * step * i, cy = ya + uy * step * i;
            g.moveTo(cx - uy * w * 0.45 - ux * w * 0.25, cy + ux * w * 0.45 - uy * w * 0.25);
            g.lineTo(cx + uy * w * 0.45 + ux * w * 0.25, cy - ux * w * 0.45 + uy * w * 0.25);
        }
        g.stroke();
        g.strokeStyle(0xf4f6f8);
        g.globalAlpha(0.85);
        g.lineWidth(max(0.6, w * 0.32));
        g.lineCap(LineCap::Round);
        g.beginPath();
        g.moveTo(xa + uy * w * 0.2, ya - ux * w * 0.2);
        g.lineTo(xb + uy * w * 0.2, yb - ux * w * 0.2);
        g.stroke();
        g.globalAlpha(1.0);
    }

    void drawStrings(Canvas& g) {
        for (int k = 0; k < kStrings; ++k) {
            const double yb = stringY(k, kSaddle), yn = stringY(k, kNut);
            const double sx = saddleX(k);
            // The ball end in the tailpiece.
            g.radialGradient(64.0, yb - 1.0, 0.3, 4.5, 0xe6c67a, 0x7a5a22);
            g.beginPath();
            g.circle(66.0, yb, 3.2);
            g.fill();
            stringRun(g, k, 68.0, yb, sx, yb, false);
            stringRun(g, k, sx, yb, kNut + 3.0, yn, true);
            // Past the nut to the post's closest side.
            const double px = postX(k), py = postY(k);
            const double side = py < kMid ? 3.4 : -3.4;
            stringRun(g, k, kNut + 3.0, yn, px - 1.0, py + side, true);
            // Its turns round the post.
            g.strokeStyle(0x9aa0a6);
            g.lineWidth(1.0);
            g.beginPath();
            g.circle(px, py, 4.4);
            g.stroke();
        }
    }

    // What sounds: each ringing string blurred along its sounding length, a
    // pearl dot where it is stopped; and the string the mouse holds.
    void drawLive(Canvas& g) {
        for (int k = 0; k < kStrings; ++k) {
            const double vib = stringVib[k];
            const int fret = stringFret[k];
            if (vib > 0.01 && fret >= 0) vibration(g, k, fret, vib);
        }
        const int s = dragging == 2 ? heldString : hotString;
        const int f = dragging == 2 ? heldFret : hotFret;
        if (s >= 0 && f >= 0) {
            const double xa = saddleX(s), xb = fretStop(f);
            g.lineCap(LineCap::Round);
            g.strokeStyle(kAccent);
            g.globalAlpha(dragging == 2 ? 0.55 : 0.28);
            g.lineWidth(stringWidth(s) + 3.0);
            g.beginPath();
            g.moveTo(xa, stringY(s, xa));
            g.lineTo(xb, stringY(s, xb));
            g.stroke();
            g.globalAlpha(1.0);
            if (dragging == 2)
                fretDot(g, s, f, 1.0);
            else
                fretRing(g, s, f);
        }
        for (int k = 0; k < kStrings; ++k) {
            const int fret = stringFret[k];
            if (stringVib[k] > 0.01 && fret >= 0 && !(dragging == 2 && k == heldString))
                fretDot(g, k, fret, clamp(0.5 + stringVib[k], 0.0, 1.0));
        }
        g.lineCap(LineCap::Butt);
    }

    void vibration(Canvas& g, int k, int fret, double vib) {
        const double xa = saddleX(k), xb = fretStop(fret);
        const double ya = stringY(k, xa), yb = stringY(k, xb);
        const double mx = 0.5 * (xa + xb), my = 0.5 * (ya + yb);
        const double v = clamp(vib, 0.0, 1.0);
        const double amp = 1.2 + 5.0 * v;
        g.fillStyle(0xdfe6ee);
        g.globalAlpha(0.16 + 0.3 * v);
        g.beginPath();
        g.moveTo(xa, ya);
        g.quadraticCurveTo(mx, my - 2.0 * amp, xb, yb);
        g.quadraticCurveTo(mx, my + 2.0 * amp, xa, ya);
        g.closePath();
        g.fill();
        // The string's two extremes, and a fainter pair inside them.
        g.strokeStyle(0xffffff);
        for (int pass = 0; pass < 2; ++pass) {
            const double e = pass == 0 ? 2.0 * amp : amp;
            g.globalAlpha(pass == 0 ? 0.45 + 0.45 * v : 0.2 + 0.3 * v);
            g.lineWidth(pass == 0 ? 1.0 : 0.7);
            g.beginPath();
            g.moveTo(xa, ya);
            g.quadraticCurveTo(mx, my - e, xb, yb);
            g.moveTo(xa, ya);
            g.quadraticCurveTo(mx, my + e, xb, yb);
            g.stroke();
        }
        g.globalAlpha(1.0);
    }

    void fretDot(Canvas& g, int k, int fret, double lit) {
        const double x = fretMid(fret), y = stringY(k, x);
        g.fillStyle(kAccent);
        for (int i = 0; i < 3; ++i) {
            g.globalAlpha(lit * (0.22 - 0.06 * i));
            g.beginPath();
            g.circle(x, y, 6.0 + 2.6 * i);
            g.fill();
        }
        g.globalAlpha(1.0);
        g.radialGradient(x - 1.4, y - 1.6, 0.3, 6.0, 0xfff6de, 0xe08a2a);
        g.beginPath();
        g.circle(x, y, 4.6);
        g.fill();
        g.strokeStyle(0x7a3c0c);
        g.lineWidth(0.7);
        g.stroke();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.8);
        g.beginPath();
        g.circle(x - 1.4, y - 1.6, 1.3);
        g.fill();
        g.globalAlpha(1.0);
    }

    void fretRing(Canvas& g, int k, int fret) {
        const double x = fretMid(fret), y = stringY(k, x);
        g.strokeStyle(0xffe2b0);
        g.globalAlpha(0.85);
        g.lineWidth(1.2);
        g.beginPath();
        g.circle(x, y, 5.0);
        g.stroke();
        g.globalAlpha(1.0);
    }

    // --- A knob ---------------------------------------------------------------------------
    //
    // Ticks from 7 to 5 o'clock, a flared silver skirt, a fluted black cap
    // with a silver top, and a white line running from the cap onto the skirt.

    void drawKnob(Canvas& g, int k) {
        const double x = knobX[k], y = knobY[k], r = knobR[k];
        const bool hot = k == hotKnob || (dragging == 1 && k == dragKnob);
        const bool onGuard = k < 4;
        const double fade = knobActive(k) ? 1.0 : 0.38;
        const double start = 0.75 * pi, sweep = 1.5 * pi;
        const int ink = onGuard ? kInkGuard : kInkConsole;
        // Ticks.
        g.strokeStyle(ink);
        g.lineCap(LineCap::Round);
        for (int t = 0; t <= 10; ++t) {
            const double a = start + sweep * t / 10.0;
            const bool longTick = t == 0 || t == 10 || (t == 5 && knobBipolar(k));
            const double r0 = r + 3.0;
            const double r1 = r + (longTick ? 8.0 : 5.5);
            g.globalAlpha(fade * (onGuard ? 0.75 : (longTick ? 0.8 : 0.5)));
            g.lineWidth(longTick ? 1.3 : 0.9);
            g.beginPath();
            g.moveTo(x + cos(a) * r0, y + sin(a) * r0);
            g.lineTo(x + cos(a) * r1, y + sin(a) * r1);
            g.stroke();
        }
        // Its shadow.
        g.fillStyle(0x000000);
        g.globalAlpha((onGuard ? 0.16 : 0.4) * fade);
        g.beginPath();
        g.circle(x + 1.6, y + 3.2, r + 2.0);
        g.fill();
        g.globalAlpha((onGuard ? 0.25 : 0.5) * fade);
        g.beginPath();
        g.circle(x + 0.8, y + 1.6, r + 0.8);
        g.fill();
        // The skirt: brushed silver, two bright lobes and the light from above.
        g.globalAlpha(fade);
        const int n = 28;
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
        g.strokeStyle(0x50565d);
        g.lineWidth(0.8);
        g.beginPath();
        g.circle(x, y, r);
        g.stroke();
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.7 * fade);
        g.lineWidth(0.9);
        g.beginPath();
        g.arc(x, y, r - 0.9, 1.05 * pi, 1.95 * pi);
        g.stroke();
        // The cap: its shadow, its flutes, its silver top.
        const double rc = r * 0.68;
        g.fillStyle(0x000000);
        g.globalAlpha(0.45 * fade);
        g.beginPath();
        g.circle(x + 0.6, y + 1.4, rc + 1.0);
        g.fill();
        g.globalAlpha(fade);
        g.fillStyle(0x111214);
        g.beginPath();
        for (int j = 0; j <= 64; ++j) {
            const double a = twoPi * j / 64.0;
            const double rr = rc - 0.8 * (0.5 + 0.5 * cos(16.0 * a));
            if (j == 0)
                g.moveTo(x + cos(a) * rr, y + sin(a) * rr);
            else
                g.lineTo(x + cos(a) * rr, y + sin(a) * rr);
        }
        g.closePath();
        g.fill();
        g.strokeStyle(0xffffff);
        g.lineWidth(0.6);
        g.beginPath();
        for (int j = 0; j < 16; ++j) {
            const double a = twoPi * (j + 0.5) / 16.0;
            if (sin(a - 0.4) > -0.2) continue;
            g.moveTo(x + cos(a) * rc * 0.82, y + sin(a) * rc * 0.82);
            g.lineTo(x + cos(a) * (rc - 0.6), y + sin(a) * (rc - 0.6));
        }
        g.globalAlpha(0.28 * fade);
        g.stroke();
        g.globalAlpha(fade);
        const double ri = rc * 0.55;
        g.radialGradient(x - ri * 0.4, y - ri * 0.5, 0.3, ri * 1.6, 0xffffff, 0x80878f);
        g.beginPath();
        g.circle(x, y, ri);
        g.fill();
        g.strokeStyle(0x2a2d31);
        g.lineWidth(0.6);
        g.stroke();
        // The pointer: white on the black, edged dark where it crosses the silver.
        const double a = start + sweep * clamp(knobNorm(k), 0.0, 1.0);
        const double ca = cos(a), sa = sin(a);
        g.lineCap(LineCap::Round);
        g.strokeStyle(0x08090a);
        g.lineWidth(max(2.6, r * 0.2));
        g.beginPath();
        g.moveTo(x + ca * rc * 0.9, y + sa * rc * 0.9);
        g.lineTo(x + ca * (r - 1.4), y + sa * (r - 1.4));
        g.stroke();
        g.strokeStyle(0xf6f6f2);
        g.lineWidth(max(1.3, r * 0.09));
        g.beginPath();
        g.moveTo(x + ca * (ri + 0.8), y + sa * (ri + 0.8));
        g.lineTo(x + ca * (r - 1.8), y + sa * (r - 1.8));
        g.stroke();
        if (hot) {
            g.strokeStyle(kAccent);
            g.globalAlpha(0.9);
            g.lineWidth(1.4);
            g.beginPath();
            g.circle(x, y, r + 1.8);
            g.stroke();
        }
        // The name.
        g.globalAlpha(fade);
        if (onGuard)
            g.fillStyle(hot ? 0x000000 : kInkGuard);
        else
            g.fillStyle(hot ? 0xffffff : kInkConsole);
        g.boldFont(onGuard ? 7.0 : 8.0);
        g.textAlign(TextAlign::Center);
        g.textBaseline(TextBaseline::Middle);
        knobLabel(g, k, x, y + r + (onGuard ? 11.5 : 17.0));
        g.globalAlpha(1.0);
        g.lineCap(LineCap::Butt);
    }

    // --- The console ----------------------------------------------------------------------

    // reserve: room kept clear of the title rule at its right end.
    void bay(Canvas& g, double x, double w, const char* title, double reserve) {
        const double y = 357.0, h = 104.0;
        g.fillStyle(0xffffff);
        g.globalAlpha(0.05);
        g.beginPath();
        g.roundRect(x - 0.5, y - 0.5, w + 1.0, h + 1.5, 7.0);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, y, 0, y + h, 0x1f1c1d, 0x141213);
        g.beginPath();
        g.roundRect(x, y, w, h, 6.0);
        g.fill();
        g.strokeStyle(0x000000);
        g.globalAlpha(0.7);
        g.lineWidth(1.0);
        g.stroke();
        // Brushed dark metal.
        g.fillStyle(0xffffff);
        g.globalAlpha(0.025);
        g.beginPath();
        const int count = roundToInt(h * 1.2);
        for (int i = 0; i < count; ++i) {
            const double len = w * (0.2 + 0.6 * grainAt(i + roundToInt(x)));
            g.rect(x + grainAt(i * 3 + 11) * (w - len), y + 2.0 + (h - 4.0) * grainAt(i * 7 + 5),
                   len, 0.6);
        }
        g.fill();
        g.globalAlpha(1.0);
        g.fillStyle(0xe2d6bc);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Left);
        g.textBaseline(TextBaseline::Middle);
        g.fillText(title, x + 14.0, y + 11.0);
        const double tx = x + 14.0 + g.measureText(title) + 8.0;
        g.fillStyle(0xe2d6bc);
        g.globalAlpha(0.2);
        g.fillRect(tx, y + 10.5, x + w - 14.0 - reserve - tx, 0.8);
        g.globalAlpha(1.0);
    }

    // A three-row selector on the console: the chosen row lit.
    void selector(Canvas& g, int s, double x, int at, const char* a, const char* b, const char* c,
                  const char* name) {
        for (int j = 0; j < 3; ++j) {
            const double y = kRowTop + j * kRowStep;
            const bool on = j == at;
            const bool hot = hotSwitch == s && hotOption == j;
            if (on) {
                g.fillStyle(kAccent);
                g.globalAlpha(0.18);
                g.beginPath();
                g.roundRect(x - 2.0, y - 2.0, kRowW + 4.0, kRowH + 4.0, 10.0);
                g.fill();
                g.globalAlpha(1.0);
                g.linearGradient(0, y, 0, y + kRowH, 0xf6eedb, 0xd6c9aa);
            } else {
                g.linearGradient(0, y, 0, y + kRowH, 0x2a2627, 0x1a1718);
            }
            g.beginPath();
            g.roundRect(x, y, kRowW, kRowH, 8.0);
            g.fill();
            g.strokeStyle(on ? 0x8a6a34 : (hot ? kAccent : 0x3a3435));
            g.lineWidth(hot ? 1.2 : 0.8);
            g.stroke();
            g.fillStyle(on ? 0x1c1612 : (hot ? 0xffffff : 0xc9bfa9));
            g.boldFont(7.5);
            g.textAlign(TextAlign::Center);
            g.textBaseline(TextBaseline::Middle);
            g.fillText(j == 0 ? a : (j == 1 ? b : c), x + kRowW * 0.5, y + kRowH * 0.5 + 0.5);
        }
        g.fillStyle(hotSwitch == s ? 0xffffff : kInkConsole);
        g.boldFont(8.0);
        g.fillText(name, x + kRowW * 0.5, 444.0);
    }

    // Oversampling: OS, then OFF and 2× as a pair of buttons on the amp's
    // title rule, the chosen one lit like the selectors' rows.
    void drawOsSwitch(Canvas& g) {
        const int at = oversampling.index();
        for (int j = 0; j < 2; ++j) {
            const double x = kOsX + j * kOsW;
            const bool on = j == at;
            const bool hot = hotSwitch == 5 && hotOption == j;
            if (on) {
                g.fillStyle(kAccent);
                g.globalAlpha(0.18);
                g.beginPath();
                g.roundRect(x - 1.5, kOsY - 1.5, kOsW + 3.0, kOsH + 3.0, 7.0);
                g.fill();
                g.globalAlpha(1.0);
                g.linearGradient(0, kOsY, 0, kOsY + kOsH, 0xf6eedb, 0xd6c9aa);
            } else {
                g.linearGradient(0, kOsY, 0, kOsY + kOsH, 0x2a2627, 0x1a1718);
            }
            g.beginPath();
            g.roundRect(x + 0.5, kOsY, kOsW - 1.0, kOsH, 6.0);
            g.fill();
            g.strokeStyle(on ? 0x8a6a34 : (hot ? kAccent : 0x3a3435));
            g.lineWidth(hot ? 1.2 : 0.8);
            g.stroke();
            g.fillStyle(on ? 0x1c1612 : (hot ? 0xffffff : 0xc9bfa9));
            g.boldFont(7.0);
            g.textAlign(TextAlign::Center);
            g.textBaseline(TextBaseline::Middle);
            g.fillText(j == 0 ? "OFF" : "2×", x + kOsW * 0.5, kOsY + kOsH * 0.5 + 0.5);
        }
        g.fillStyle(hotSwitch == 5 ? 0xffffff : 0xe2d6bc);
        g.boldFont(8.5);
        g.textAlign(TextAlign::Right);
        g.textBaseline(TextBaseline::Middle);
        g.fillText("OS", kOsX - 7.0, kOsY + kOsH * 0.5);
    }

    void drawConsole(Canvas& g) {
        // The strip: dark tolex with cream piping.
        g.fillStyle(0x000000);
        g.globalAlpha(0.5);
        g.beginPath();
        g.roundRect(17.0, 353.0, 968.0, 118.0, 11.0);
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(0, 350, 0, 468, 0x161314, 0x0c0a0b);
        g.beginPath();
        g.roundRect(16.0, 350.0, 968.0, 118.0, 10.0);
        g.fill();
        g.fillStyle(0xffffff);
        g.globalAlpha(0.03);
        g.beginPath();
        for (int i = 0; i < 1400; ++i)
            g.rect(16.0 + grainAt(i + 5000) * 966.0, 351.0 + grainAt(i + 9000) * 115.0, 1.2, 0.9);
        g.fill();
        g.globalAlpha(1.0);
        g.strokeStyle(0xe6dcc4);
        g.globalAlpha(0.42);
        g.lineWidth(1.0);
        g.beginPath();
        g.roundRect(19.5, 353.5, 961.0, 111.0, 8.0);
        g.stroke();
        g.globalAlpha(1.0);
        bay(g, 24.0, 490.0, "PLAYING", 0.0);
        bay(g, 534.0, 442.0, "BASS AMP", 976.0 - 14.0 - kOsX + 26.0);
        drawOsSwitch(g);
        // The pluck-to-thumb knob's ends.
        g.fillStyle(kInkConsole);
        g.globalAlpha(0.85);
        g.boldFont(7.5);
        g.textBaseline(TextBaseline::Middle);
        g.textAlign(TextAlign::Right);
        g.fillText("PLUCK", knobX[4] - 25.0, knobY[4] + 27.0);
        g.textAlign(TextAlign::Left);
        g.fillText("THUMB", knobX[4] + 25.0, knobY[4] + 27.0);
        g.globalAlpha(1.0);
        selector(g, 3, kModeX, playMode.index(), "POLY", "MONO", "LEGATO", "PLAY MODE");
        selector(g, 4, kCabX, cabinet.index(), "DI", "4×10", "1×15", "CABINET");
        // The preamp's tube, glowing with Drive.
        const double d = drive.value();
        jewel(g, 628.0, 386.0, 5.5, d > 0.0 ? 0.3 + 0.7 * d : 0.0);
        g.fillStyle(kInkConsole);
        g.globalAlpha(0.6);
        g.boldFont(6.5);
        g.textAlign(TextAlign::Center);
        g.fillText("TUBE", 628.0, 402.0);
        g.globalAlpha(1.0);
        for (int k = 4; k < kKnobs; ++k) drawKnob(g, k);
    }

    void draw(Canvas& g) {
        buildShapes();
        drawBackdrop(g);
        drawShadows(g);
        drawBody(g);
        drawGuard(g);
        drawBridgePickup(g);
        drawNeckPickup(g);
        drawBridge(g);
        drawPlates(g);
        drawHeadstock(g);
        drawBoard(g);
        drawStrings(g);
        drawToggle(g);
        for (int k = 0; k < 4; ++k) drawKnob(g, k);
        drawLive(g);
        drawReadout(g);
        drawConsole(g);
    }

    // --- The pointer ----------------------------------------------------------------------

    void pointer(const Pointer& p) {
        buildShapes();
        const PointerAction a = p.action();
        const double fine = p.shift() ? 0.2 : 1.0;
        if (a == PointerAction::Leave) {
            hotKnob = -1;
            hotSwitch = -1;
            hotOption = -1;
            hotString = -1;
            hotFret = -1;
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
                const int s = stringAt(p.x(), p.y());
                const int f = s >= 0 ? fretAt(p.x()) : -1;
                if (s != heldString || f != heldFret) {
                    if (heldString >= 0) playNote(28 + 5 * heldString + heldFret, 0.0, false);
                    heldString = s;
                    heldFret = f;
                    if (s >= 0) playNote(28 + 5 * s + f, 0.8, true);
                }
            }
            return;
        }
        if (a == PointerAction::Release) {
            if (dragging == 2 && heldString >= 0)
                playNote(28 + 5 * heldString + heldFret, 0.0, false);
            dragging = 0;
            dragKnob = -1;
            heldString = -1;
            heldFret = -1;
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
        hotSwitch = hotKnob >= 0 ? -1 : switchAt(x, y);
        if (hotSwitch < 0 && hotKnob < 0) {
            hotString = stringAt(x, y);
            hotFret = hotString >= 0 ? fretAt(x) : -1;
        } else {
            hotString = -1;
            hotFret = -1;
        }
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
            return;
        }
        const int s = switchAt(x, y);
        if (s == 0) pickup.edit(hotOption);
        if (s == 1) vintageCap.edit(vintageCap.on() ? 0.0 : 1.0);
        if (s == 2) outputMode.edit(outputMode.index() == 1 ? 0 : 1);
        if (s == 3) playMode.edit(hotOption);
        if (s == 4) cabinet.edit(hotOption);
        if (s == 5) oversampling.edit(hotOption);
        if (s >= 0) return;
        const int str = stringAt(x, y);
        if (str >= 0) {
            heldString = str;
            heldFret = fretAt(x);
            playNote(28 + 5 * str + heldFret, 0.8, true);
            dragging = 2;
        }
    }
};
