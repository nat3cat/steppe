// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../../common/script/note_name.h"
#include "../../../common/script/palette_earth.h"

// Pollard: Steppe's drum sampler.
//
// A pollard is a tree cut back at head height, which grows a crown of new
// stems from the cut, as a coppice grows them from its stool. Pollard plays
// sixteen pads, one sound each -- a file of the user's, or one of its
// factory hits -- on the keys from First Key (36, C2: the General MIDI kick)
// up. Each pad uses the sampler shared with Coppice to play its region of
// the file, forward or reversed, one-shot or gated, through an envelope, a
// state-variable filter and its level and pan, to the main output or one of
// eight more. Pads in a choke group cut each other off; a pad's Vary makes
// each hit a little different in pitch, level and start, drawn from the hit's
// number so a render is the same every time.
//
// Files arrive resampled to the session's rate and are measured as they
// load (the runtime's peak() and rms()). As in Coppice, every voice runs
// oversampled (2x at Normal, 4x at High) and each output is brought down
// once; a voice's settings are worked out every 16 samples of its life, so a
// render is the same at any block size.

constexpr int kVoices = 32;
constexpr int kPads = 16;
constexpr int kBuses = 9;                 // the main output and Out 1 to Out 8
constexpr int kColumns = 512;             // a pad's waveform
constexpr int kPane = 256;                // points in a pad's close-up
constexpr double kPaneMs = 2.5;           // each side of its start
constexpr double kFull = 10000;           // Decay at its top: no fade
constexpr double kChokeMs = 10;           // a choked voice's fade
constexpr double kHeadroom = 0.50118723;  // -6 dB, room for hits together
constexpr int kOneShot = 0;
constexpr int kGated = 1;

#include <supple/sampler.h>

#include "../../../common/script/synth.h"

// A pad's settings as numbers, read from its parameters once they change.
struct Pad {
    double level = 0.0;  // dB
    double pan = 0.0;    // -1 .. 1
    double tune = 0.0;   // semitones
    double start = 0.0;  // 0 .. 1 of the file
    double end = 1.0;
    bool reverse = false;
    int play = kOneShot;
    double attack = 0.0;  // ms
    double decay = kFull;
    double release = 100.0;
    int filter = 0;  // 0 off, then the state-variable filter's mode + 1
    double cutoff = 20000.0;
    double resonance = 0.0;
    double velocity = 0.7;  // 0 .. 1
    double vary = 0.0;
    int choke = 0;   // 0 none, 1 .. 8
    int output = 0;  // 0 main, 1 .. 8
};

// The editor's codes: a pad's fields 0-16 (in the order Pad declares
// them), for the selected pad; every pad's 100-102.
constexpr int cLevel = 0;
constexpr int cPan = 1;
constexpr int cTune = 2;
constexpr int cStart = 3;
constexpr int cEnd = 4;
constexpr int cReverse = 5;
constexpr int cPlay = 6;
constexpr int cAttack = 7;
constexpr int cDecay = 8;
constexpr int cRelease = 9;
constexpr int cFilter = 10;
constexpr int cCutoff = 11;
constexpr int cResonance = 12;
constexpr int cVelocity = 13;
constexpr int cVary = 14;
constexpr int cChoke = 15;
constexpr int cOutput = 16;
constexpr int cFirstKey = 100;
constexpr int cOversampling = 101;
constexpr int cOut = 102;

// One pad's parameters.
struct PadParams {
    Param level = decibels("Level", -60, 12, 0)
                      .defaults({0, -6, -2, -3, -4, -3, -6, -3, -8, -3, -6, -3, -3, -8, -3, -9})
                      .help("The pad's level.");
    Param pan = percent("Pan", 0, -100, 100).help("Where it sits, left to right.");
    Param tune =
        semitones("Tune", -24, 24, 0)
            .defaults({0, 0, 0, 0, 3, -5, 0, -3, -2, -1, 0, 1, 3, 0, 5, 0})
            .help("Its pitch in semitones (and hundredths): the sample played faster or slower.");
    Param start =
        percent("Start", 0).help("Where in the file it starts; played backwards, where it ends.");
    Param end =
        percent("End", 100).help("Where it ends: the region between the two is what plays.");
    Param reverse =
        toggle("Reverse", false).help("Play the region backwards, from its end to its start.");
    Param play = choice("Play", {"One-Shot", "Gated"}, 0)
                     .keys({"one_shot", "gated"})
                     .help(
                         "One-Shot plays the region whatever the key does; Gated fades it "
                         "through Release once the key is up.");
    Param attack =
        milliseconds("Attack", 0, 500, 0).help("How long it takes to rise at the start.");
    Param decay = milliseconds("Decay", 5, kFull, kFull)
                      .defaults({kFull, kFull, kFull, kFull, kFull, kFull, kFull, kFull, 40, kFull,
                                 kFull, kFull, kFull, kFull, kFull, kFull})
                      .help(
                          "How long it takes to fade to silence; at its top, Full, it does not "
                          "fade and the region plays to its end.");
    Param release = milliseconds("Release", 1, 5000, 100)
                        .activeWhen(play, {"gated"})
                        .help("How long a gated pad fades once its key is up.");
    Param filter = choice("Filter", {"Off", "Low Pass", "Band Pass", "High Pass"}, 0)
                       .keys({"off", "lowpass", "bandpass", "highpass"})
                       .help("A state-variable filter on the pad: low, band or high pass.");
    Param cutoff = frequency("Cutoff", 20, 20000, 20000)
                       .activeUnless(filter, {"off"})
                       .help(
                           "The filter's frequency; 20 kHz by default, which leaves a low pass "
                           "open, so set it with a band or high pass (choosing one in the editor "
                           "moves an unmoved cutoff to 1 kHz or 20 Hz).");
    Param resonance = percent("Resonance", 0)
                          .activeUnless(filter, {"off"})
                          .help("The filter's peak at its cutoff.");
    Param velocity = percent("Velocity", 70)
                         .help(
                             "How much quieter a soft hit is than a hard one: at 100 %, 40 dB "
                             "across the range.");
    Param vary = percent("Vary", 0).help(
        "Each hit a little different: at 100 %, up to 25 cents of pitch, 2.5 dB "
        "of level and 1 ms further into the sound.");
    Param choke = choice("Choke", {"Off", "1", "2", "3", "4", "5", "6", "7", "8"}, 0)
                      .defaults({0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0})
                      .keys({"off", "group1", "group2", "group3", "group4", "group5", "group6",
                             "group7", "group8"})
                      .help(
                          "Pads in a group cut each other off, and themselves: the closed hat "
                          "stops the open one.");
    Param output =
        choice("Output",
               {"Main", "Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"}, 0)
            .keys({"main", "out1", "out2", "out3", "out4", "out5", "out6", "out7", "out8"})
            .help(
                "The main output, or one of the extra ones (Out 1 to Out 8), which takes the pad "
                "out of the main mix.");
};

struct Pollard : Instrument {
    static constexpr Info info = {
        .name = "Pollard",
        .id = "com.suppleaudio.pollard",
        .vendor = "Supple Audio",
        .description =
            "Drum sampler: sixteen pads on the keys from C2, each a sample played one-shot or "
            "gated through an envelope and a filter, with choke groups, a little variation per "
            "hit and eight extra outputs.",
        .features = {"drum-machine", "sampler"},
        .outputs = {"Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"},
        .voices = kVoices};

    // --- The pads ---------------------------------------------------------------------------
    //
    // Pad N's file is the member padN: a group holds only parameters.

    // Pad 1: GM's kick (key 36 from C2).
    AudioFile pad1 = audioFile("Pad 1")
                         .withKey("pad1")
                         .withDefault("factory:analog-kick.flac")
                         .help("Pad 1's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 2: GM's side stick (key 37 from C2).
    AudioFile pad2 = audioFile("Pad 2")
                         .withKey("pad2")
                         .withDefault("factory:analog-rim.flac")
                         .help("Pad 2's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 3: GM's snare (key 38 from C2).
    AudioFile pad3 = audioFile("Pad 3")
                         .withKey("pad3")
                         .withDefault("factory:analog-snare.flac")
                         .help("Pad 3's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 4: GM's clap (key 39 from C2).
    AudioFile pad4 = audioFile("Pad 4")
                         .withKey("pad4")
                         .withDefault("factory:analog-clap.flac")
                         .help("Pad 4's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 5: GM's snare 2 (key 40 from C2).
    AudioFile pad5 = audioFile("Pad 5")
                         .withKey("pad5")
                         .withDefault("factory:analog-snare.flac")
                         .help("Pad 5's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 6: GM's low floor tom (key 41 from C2).
    AudioFile pad6 = audioFile("Pad 6")
                         .withKey("pad6")
                         .withDefault("factory:analog-tom.flac")
                         .help("Pad 6's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 7: GM's closed hat (key 42 from C2).
    AudioFile pad7 = audioFile("Pad 7")
                         .withKey("pad7")
                         .withDefault("factory:analog-hat.flac")
                         .help("Pad 7's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 8: GM's high floor tom (key 43 from C2).
    AudioFile pad8 = audioFile("Pad 8")
                         .withKey("pad8")
                         .withDefault("factory:analog-tom.flac")
                         .help("Pad 8's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 9: GM's pedal hat (key 44 from C2).
    AudioFile pad9 = audioFile("Pad 9")
                         .withKey("pad9")
                         .withDefault("factory:analog-hat.flac")
                         .help("Pad 9's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 10: GM's low tom (key 45 from C2).
    AudioFile pad10 =
        audioFile("Pad 10")
            .withKey("pad10")
            .withDefault("factory:analog-tom.flac")
            .help("Pad 10's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 11: GM's open hat (key 46 from C2).
    AudioFile pad11 =
        audioFile("Pad 11")
            .withKey("pad11")
            .withDefault("factory:analog-open-hat.flac")
            .help("Pad 11's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 12: GM's low-mid tom (key 47 from C2).
    AudioFile pad12 =
        audioFile("Pad 12")
            .withKey("pad12")
            .withDefault("factory:analog-tom.flac")
            .help("Pad 12's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 13: GM's high-mid tom (key 48 from C2).
    AudioFile pad13 =
        audioFile("Pad 13")
            .withKey("pad13")
            .withDefault("factory:analog-tom.flac")
            .help("Pad 13's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 14: GM's crash (key 49 from C2).
    AudioFile pad14 =
        audioFile("Pad 14")
            .withKey("pad14")
            .withDefault("factory:analog-cymbal.flac")
            .help("Pad 14's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 15: GM's high tom (key 50 from C2).
    AudioFile pad15 =
        audioFile("Pad 15")
            .withKey("pad15")
            .withDefault("factory:analog-tom.flac")
            .help("Pad 15's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");
    // Pad 16: GM's ride (key 51 from C2).
    AudioFile pad16 =
        audioFile("Pad 16")
            .withKey("pad16")
            .withDefault("factory:fm-ride.flac")
            .help("Pad 16's sound: a WAV, AIFF or FLAC of your own, or a factory hit.");

    Group<PadParams, kPads> pads = group("Pad");

    // --- Every pad's ------------------------------------------------------------------------

    Param firstKey =
        integer("First Key", 0, 112, 36)
            .withKey("pads.key")
            .in("Pads")
            .help("The key of pad 1; pad N is N - 1 keys above it (36, C2: GM's map).");
    Param oversampling =
        choice("Oversampling", {"1x", "2x", "4x"}, 1)
            .keys({"x1", "x2", "x4"})
            .withKey("voice.oversampling")
            .in("Pads")
            .restarts()
            .help("Oversampling, which keeps a pad tuned far up free of aliasing.");
    Param output = decibels("Output", -36, 12, 0)
                       .smoothed(20)
                       .in("Pads")
                       .help(
                           "The level of every output. A gentle limit above -1 dBFS keeps hits "
                           "from clipping.");

    // --- What the editor shows, sent by the audio code ---------------------------------------

    Shared<double> outLeft;  // the main output's peak, dB, falling back
    Shared<double> outRight;
    Shared<int> soundingNow;            // voices playing
    SharedArray<int, 16> framesShown;   // each pad's file's length, 0 for none
    SharedArray<float, 8192> overview;  // each pad's peaks over kColumns columns
    SharedArray<float, 4096> pane;      // each pad's close-up of its start
    SharedArray<double, 32> heads;      // each sounding voice's file frame; -1 none
    SharedArray<int, 32> headPad;       // and its pad
    SharedArray<float, 16> glow;        // each pad's loudest voice now, 0 .. 1
    Shared<int> newestPad;              // the pad last hit, -1 none

    // --- State ------------------------------------------------------------------------------

    Array<Voice, kVoices> voice;
    Array<int, kVoices> padOf;     // the pad each voice plays, -1 none
    Array<int, kVoices> busOf;     // where it goes
    Array<bool, kVoices> choked;   // cut off by a pad of its group: fading over kChokeMs
    Array<double, kVoices> nudge;  // its hit's variation: semitones
    Array<double, kVoices> lift;   // and dB
    Array<Pad, kPads> pad;
    Array<int, kPads> hits;    // each pad's hits since prepare(): its variation's seed
    Array<int, kPads> frames;  // each pad's file as measured
    Array<int, kPads> channels;
    Array<double, kPads> mark;       // its fingerprint
    Array<double, kPads> paneStart;  // where its close-up was drawn from, and which way
    Array<int, kPads> paneWay;
    int factor = 2;
    double rate = 96000.0;  // the voices' (oversampled) rate
    int stride = 0;         // a bus's room in the mix
    Buffer<double> mixL;
    Buffer<double> mixR;
    Array<Oversampler, 18> over;  // two a bus
    Array<int, kBuses> quiet;
    Array<double, kBuses> restL;  // what stolen voices were playing, fading out
    Array<double, kBuses> restR;
    double restFade = 0.99;
    double peakL = 0.0;
    double peakR = 0.0;
    double peakFall = 1.0;  // a sample's, 62.5 dB a second
    int newest = -1;
    int tail = 0, still = 0;  // as last reported, and since a voice sounded, in samples

    // --- Hooks ------------------------------------------------------------------------------

    void prepare() {
        factor = oversampling.index() == 0 ? 1 : oversampling.index() == 1 ? 2 : 4;
        rate = sampleRate() * factor;
        for (int c = 0; c < 18; ++c) {
            over[c].prepare(factor);
        }
        // The voices are made at the oversampled rate and only come down, so the
        // delay is the down filters' alone, not latency()'s way up and down: 1.4
        // samples at 2x and 1.8 at 4x (the suite's Oversampler test measures it).
        setLatency(factor == 1 ? 0 : factor == 2 ? 1 : 2);
        stride = maxBlockSize() * 4;
        mixL.resize(stride * kBuses);
        mixR.resize(stride * kBuses);
        padOf.fill(-1);
        quiet.fill(4096);
        restFade = exp(-1.0 / (0.003 * rate));
        peakFall = pow(0.99985, 48000.0 / sampleRate());
        reportTail(false);
        // The files arrive at the start of a block: measured and drawn then.
        mark.fill(-1.0);
        paneStart.fill(-1.0);
        readPads();
    }

    void update() {
        setVoiceMode(VoiceMode::Poly);
        readPads();
    }

    // Every pad's settings into pad[].
    void readPads() {
        for (int p = 0; p < kPads; ++p) {
            const PadParams& from = pads[p];
            Pad& d = pad[p];
            d.level = from.level.value();
            d.pan = from.pan.value();
            d.tune = from.tune.value();
            d.start = from.start.value();
            d.end = from.end.value();
            d.reverse = from.reverse.on();
            d.play = from.play.index();
            d.attack = from.attack.value();
            d.decay = from.decay.value();
            d.release = from.release.value();
            d.filter = from.filter.index();
            d.cutoff = from.cutoff.value();
            d.resonance = from.resonance.value();
            d.velocity = from.velocity.value();
            d.vary = from.vary.value();
            d.choke = from.choke.index();
            d.output = from.output.index();
        }
    }

    // --- The files --------------------------------------------------------------------------

    // Enough of a file to tell one from another: its length, channels, and
    // its level over the whole and over its first half.
    double fingerprint(const AudioFile& f) {
        if (!f.loaded()) return 0.0;
        const int n = f.frames();
        double m = n * 3.0 + f.channels();
        for (int c = 0; c < min(f.channels(), 2); ++c)
            m += f.rms(c, 0, n) * 1e3 * (c + 1) + f.rms(c, 0, n / 2) * 7e3;
        return m;
    }

    // Pad p's overview column k starts at this frame. (An int product would
    // overflow in a file of a minute and a half.)
    int columnStart(int p, int k) const {
        return toInt(static_cast<double>(frames[p]) * k / kColumns);
    }

    // Pad p's file, measured and drawn when it is new; its close-up when its
    // start moves.
    void measure(int p, const AudioFile& f) {
        const double m = fingerprint(f);
        if (m != mark[p]) {
            mark[p] = m;
            frames[p] = f.loaded() ? f.frames() : 0;
            channels[p] = f.loaded() ? min(f.channels(), 2) : 0;
            for (int k = 0; k < kColumns; ++k) {
                const int a = columnStart(p, k);
                const int b = max(a + 1, columnStart(p, k + 1));
                overview[p * kColumns + k] = frames[p] > 0 ? peakOf(f, a, b) : 0.0;
            }
            framesShown[p] = frames[p];
            paneStart[p] = -1.0;
            // What its voices were playing is gone: they fade out.
            for (int v = 0; v < voiceCount(); ++v)
                if (voice[v].sounding && padOf[v] == p) {
                    restL[busOf[v]] += voice[v].lastL;
                    restR[busOf[v]] += voice[v].lastR;
                    voice[v].done = true;
                }
        }
        const int way = pad[p].reverse ? -1 : 1;
        const double at = pad[p].reverse ? max(pad[p].start, pad[p].end) * frames[p]
                                         : min(pad[p].start, pad[p].end) * frames[p];
        if (at == paneStart[p] && way == paneWay[p]) return;
        paneStart[p] = at;
        paneWay[p] = way;
        const double reach = kPaneMs * 0.001 * sampleRate();
        for (int j = 0; j < kPane; ++j) {
            const double x = at + way * (2.0 * j / (kPane - 1) - 1.0) * reach;
            pane[p * kPane + j] = frames[p] > 0 && x >= 0.0 && x < frames[p] ? f.read(0, x) : 0.0;
        }
    }

    // Voice s of pad p rendered (the engine's render()) from its pad's file.
    void renderPad(Voice& s, int p, int from, int run, double endFade, int base) {
        const int type = pad[p].filter > 0 ? kSvf : kOff;
        const int mode = max(pad[p].filter - 1, 0);
        switch (p) {
            case 0:
                render(s, pad1, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 1:
                render(s, pad2, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 2:
                render(s, pad3, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 3:
                render(s, pad4, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 4:
                render(s, pad5, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 5:
                render(s, pad6, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 6:
                render(s, pad7, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 7:
                render(s, pad8, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 8:
                render(s, pad9, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 9:
                render(s, pad10, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 10:
                render(s, pad11, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 11:
                render(s, pad12, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 12:
                render(s, pad13, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 13:
                render(s, pad14, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 14:
                render(s, pad15, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
            case 15:
                render(s, pad16, from, run, factor, endFade, type, false, mode, mixL, mixR, base);
                return;
        }
    }

    // --- Notes ------------------------------------------------------------------------------

    double ms(double t) { return t * 0.001 * sampleRate(); }

    void startVoice(int v) {
        // A note may come before the block's process(), with a new file.
        places();
        Voice& s = voice[v];
        const int p = voiceKey(v) - firstKey.index();
        if (p < 0 || p >= kPads || frames[p] == 0) {
            padOf[v] = -1;
            s.sounding = true;
            s.done = true;
            return;
        }
        const Pad& d = pad[p];
        // Its group's voices, this pad's own too, fade out.
        if (d.choke > 0)
            for (int u = 0; u < voiceCount(); ++u)
                if (u != v && voice[u].sounding && padOf[u] >= 0 &&
                    pad[padOf[u]].choke == d.choke) {
                    choked[u] = true;
                    voice[u].amp.release();
                }
        newest = v;
        padOf[v] = p;
        busOf[v] = d.output;
        choked[v] = false;
        s.velocity = voiceVelocity(v);
        if (!s.sounding) {
            for (int c = 0; c < 2; ++c) s.filter[c].clear();
            s.amp.kill();
            s.ampL = 0.0;
            s.ampR = 0.0;
            s.ampLStep = 0.0;
            s.ampRStep = 0.0;
        }
        s.ending = false;
        s.fresh = true;
        s.tickLeft = 0;
        s.amp.gate();
        // This hit's variation: three values from its number.
        const int n = hits[p];
        hits[p] = n + 1;
        nudge[v] = d.vary * 0.25 * scatter(n * 3, p + 1);
        lift[v] = d.vary * 2.5 * scatter(n * 3 + 1, p + 1);
        const int later =
            toInt(d.vary * 0.5 * (scatter(n * 3 + 2, p + 1) + 1.0) * 0.001 * sampleRate());
        // The region, and the hit's start within it.
        const int a = toInt(min(d.start, d.end) * frames[p]);
        const int b = toInt(max(d.start, d.end) * frames[p]);
        s.span.a = clampInt(a, 0, max(frames[p] - 1, 0));
        s.span.b = clampInt(max(b, s.span.a + 1), 0, frames[p]);
        s.span.reversed = d.reverse;
        s.span.loop = kLoopOff;
        if (d.reverse)
            s.span.b = max(s.span.b - later, s.span.a + 1);
        else
            s.span.a = min(s.span.a + later, s.span.b - 1);
        s.q = 0.0;
        s.dir = 1.0;
        s.looping = false;
        s.gated = d.play == kGated;
        s.narrow = channels[p] < 2;
        s.slice = -1;
        s.sounding = true;
        s.done = false;
    }

    void releaseVoice(int v) {
        if (voice[v].gated) voice[v].amp.release();
    }

    // Stolen: it stops now, and what it was playing fades out over a few
    // milliseconds instead of stepping to silence.
    void stopVoice(int v) {
        Voice& s = voice[v];
        if (s.sounding) {
            restL[busOf[v]] += s.lastL;
            restR[busOf[v]] += s.lastR;
        }
        silence(s);
        padOf[v] = -1;
    }

    void silence(Voice& s) {
        s.sounding = false;
        s.done = false;
        s.amp.kill();
        s.mod.kill();
        s.ampL = 0.0;
        s.ampR = 0.0;
        s.ampLStep = 0.0;
        s.ampRStep = 0.0;
        s.lastL = 0.0;
        s.lastR = 0.0;
        s.tickLeft = 0;
        s.span.a = 0;
        s.span.b = 0;
        for (int c = 0; c < 2; ++c) s.filter[c].clear();
    }

    // --- Control: every kTick frames of a voice -------------------------------------------

    void control(int v, int i) {
        Voice& s = voice[v];
        const Pad& d = pad[padOf[v]];
        const double steps = kTick * factor;
        const bool snapNow = s.fresh;
        s.fresh = false;
        const bool full = d.decay >= kFull;
        const double release = choked[v] ? kChokeMs : d.release;
        const double ampEnv = s.amp.advance(kTick, ms(d.attack), full ? 0.0 : ms(d.decay),
                                            full ? 1.0 : 0.0, ms(release));
        if (s.ending && s.amp.stage == 0 && !snapNow) {
            s.done = true;
            return;
        }
        // The speed: the pad's tune and the hit's nudge, with the bend.
        const double semis = d.tune + nudge[v] + voicePitch(v, i) - voiceKey(v);
        const double target = clamp(exp2(semis / 12.0), 1.0 / 256.0, 32.0) / factor;
        if (snapNow) {
            s.step = target;
            s.stepStep = 0.0;
        } else {
            s.stepStep = (target - s.step) / steps;
        }
        if (d.filter > 0) {
            const double hz = clamp(d.cutoff, 10.0, min(22000.0, 0.45 * rate));
            const double g = tan(pi * hz / rate);
            const double r = clamp(d.resonance, 0.0, 1.0);
            const double k = max(0.005, 2.0 * (1.0 - r) * (1.0 - r));
            if (snapNow) {
                s.g = g;
                s.gStep = 0.0;
                s.k = k;
                s.kStep = 0.0;
            } else {
                s.gStep = (g - s.g) / steps;
                s.kStep = (k - s.k) / steps;
            }
            s.drive = 1.0;
        }
        // Amp: the envelope, velocity, the pad's level and the hit's lift,
        // the note's own volume and pan.
        const double velDb = -(1.0 - s.velocity) * 40.0 * d.velocity;
        const double level = ampEnv * dbToGain(velDb + d.level + lift[v]) * voiceVolume(v);
        const double p = clamp(d.pan + (voicePan(v) - 0.5) * 2.0, -1.0, 1.0);
        if (s.ampPanAt != p) {
            const double a = (p + 1.0) * 0.25 * pi;
            s.ampCos = cos(a);
            s.ampSin = sin(a);
            s.ampPanAt = p;
        }
        const double l = level * s.ampCos * sqrt(2.0);
        const double rr = level * s.ampSin * sqrt(2.0);
        if (snapNow) {
            s.ampL = 0.0;
            s.ampR = 0.0;
        }
        s.ampLStep = (l - s.ampL) / steps;
        s.ampRStep = (rr - s.ampR) / steps;
        s.ending = level == 0.0;
    }

    // --- Playing ------------------------------------------------------------------------------

    void play(int v, int count) {
        Voice& s = voice[v];
        const int p = padOf[v];
        const double endFade = 0.001 * sampleRate();  // a region's last millisecond fades
        int i = 0;
        while (i < count) {
            if (s.tickLeft == 0) {
                control(v, i);
                s.tickLeft = kTick;
                if (s.done) return;
            }
            const int run = min(s.tickLeft, count - i);
            renderPad(s, p, i, run, endFade, busOf[v] * stride);
            s.tickLeft -= run;
            i += run;
            if (s.done) return;
        }
    }

    // Every pad's file, at a block's start.
    void places() {
        measure(0, pad1);
        measure(1, pad2);
        measure(2, pad3);
        measure(3, pad4);
        measure(4, pad5);
        measure(5, pad6);
        measure(6, pad7);
        measure(7, pad8);
        measure(8, pad9);
        measure(9, pad10);
        measure(10, pad11);
        measure(11, pad12);
        measure(12, pad13);
        measure(13, pad14);
        measure(14, pad15);
        measure(15, pad16);
    }

    void process(Block& io) {
        places();
        const int n = io.frames * factor;
        for (int b = 0; b < kBuses; ++b)
            for (int k = 0; k < n; ++k) {
                mixL[b * stride + k] = 0.0;
                mixR[b * stride + k] = 0.0;
            }
        for (int v = 0; v < voiceCount(); ++v) {
            Voice& s = voice[v];
            if (!s.sounding || !voicePlaying(v)) continue;
            if (!s.done) play(v, io.frames);
            if (s.done) {
                silence(s);
                padOf[v] = -1;
                voiceFinished(v);
            }
        }
        for (int b = 0; b < kBuses; ++b) bring(io, b, n);
        bool sounding = false;
        for (int v = 0; v < voiceCount(); ++v)
            if (voice[v].sounding && voicePlaying(v)) sounding = true;
        // The downsamplers and a stolen voice's fade are over 50 ms later.
        still = sounding ? 0 : min(still + io.frames, 1 << 30);
        reportTail(still < 0.05 * sampleRate());
        show();
    }

    // Bus b's mix (and what stolen voices left it) brought down to the
    // session's rate, through the output level and the limit, to its output.
    void bring(Block& io, int b, int n) {
        const int base = b * stride;
        for (int k = 0; k < n; ++k) {
            if (restL[b] == 0.0 && restR[b] == 0.0) break;
            mixL[base + k] += restL[b];
            mixR[base + k] += restR[b];
            restL[b] *= restFade;
            restR[b] *= restFade;
            if (abs(restL[b]) + abs(restR[b]) < 1e-9) {
                restL[b] = 0.0;
                restR[b] = 0.0;
            }
        }
        const Channel left = b == 0 ? io[0] : io.output(b - 1, 0);
        const Channel right = b == 0 ? io[io.channels - 1] : io.output(b - 1, io.channels - 1);
        for (int i = 0; i < io.frames; ++i) {
            // Long silent: nothing to bring down, and the downsampler has
            // long since rung out.
            bool any = false;
            for (int k = 0; k < factor; ++k)
                if (mixL[base + i * factor + k] != 0.0 || mixR[base + i * factor + k] != 0.0)
                    any = true;
            if (any)
                quiet[b] = 0;
            else if (quiet[b] < 4096)
                ++quiet[b];
            if (quiet[b] == 4095) {
                over[2 * b].clear();
                over[2 * b + 1].clear();
            }
            if (quiet[b] >= 4096) {
                if (b == 0) {
                    peakL *= peakFall;
                    peakR *= peakFall;
                }
                continue;
            }
            over[2 * b].up(0.0);
            over[2 * b + 1].up(0.0);
            for (int k = 0; k < factor; ++k) {
                over[2 * b].set(k, mixL[base + i * factor + k]);
                over[2 * b + 1].set(k, mixR[base + i * factor + k]);
            }
            const double l = over[2 * b].down();
            const double r = over[2 * b + 1].down();
            const double g = kHeadroom * dbToGain(output.at(i));
            if (io.channels == 1) {
                left[i] = ceiling((l + r) * 0.5 * g);
            } else {
                left[i] = ceiling(l * g);
                right[i] = ceiling(r * g);
            }
            if (b == 0) {
                peakL = max(abs(left[i]), peakL * peakFall);
                peakR = max(abs(right[i]), peakR * peakFall);
            }
        }
    }

    // How long the output goes on once the keys are up: the longest gated
    // release, or what is left of a hit that plays on; and 50 ms for a
    // stolen voice's fade and the downsampler. Raised whenever a voice needs
    // more, lowered only with no voice sounding.
    void reportTail(bool sounding) {
        double longest = kChokeMs;
        for (int v = 0; v < voiceCount(); ++v) {
            const Voice& s = voice[v];
            if (!s.sounding || !voicePlaying(v) || padOf[v] < 0) continue;
            longest = max(longest, pad[padOf[v]].release);
            if (s.step > 0.0)
                longest = max(longest,
                              (s.span.length() - s.q) / (s.step * factor) / sampleRate() * 1000.0);
        }
        const int want = ceilToInt((min(longest, 600000.0) + 50.0) * 0.001 * sampleRate());
        if (want > tail || (!sounding && want != tail)) {
            tail = want;
            setTail(tail);
        }
    }

    // What the editor shows: the level, the voices, where each plays and how
    // loud each pad is now.
    void show() {
        outLeft.set(gainToDb(peakL));
        outRight.set(gainToDb(peakR));
        for (int p = 0; p < kPads; ++p) glow[p] = 0.0;
        int count = 0;
        for (int v = 0; v < kVoices; ++v) {
            const Voice& s = voice[v];
            const bool on =
                v < voiceCount() && s.sounding && voicePlaying(v) && !s.done && padOf[v] >= 0;
            if (on) {
                ++count;
                glow[padOf[v]] = max(glow[padOf[v]], min(1.0, abs(s.ampL) + abs(s.ampR)));
            }
            heads[v] = on ? s.span.frame(s.q) : -1.0;
            headPad[v] = on ? padOf[v] : -1;
        }
        soundingNow.set(count);
        newestPad.set(newest >= 0 && padOf[newest] >= 0 ? padOf[newest] : -1);
    }

    void noteNames(NoteNames& names) {
        for (int p = 0; p < kPads; ++p) names.add(firstKey.index() + p, format("Pad %d", p + 1));
    }

    // --- The editor ---------------------------------------------------------------------------
    //
    // A header with the level; the sixteen pads, four by four with pad 1 at
    // the bottom left as on hardware, each with its file's slot (click to
    // choose, drop a file on it, or its menu's factory hits), its waveform,
    // its tags and a light while it sounds; pressing a pad plays it, harder
    // the higher up, and selects it. Beside them the selected pad: its
    // waveform with the region's flags and where each voice plays, a
    // close-up of where it starts, and its settings. Every dial drags up and
    // down (Shift finely), turns with the wheel and goes back to its default
    // on a double click; a button sets its choice; the flags drag.

    static constexpr double kW = 1240;
    static constexpr double kH = 776;
    static constexpr double padsX = 16;  // the panels
    static constexpr double padsY = 76;
    static constexpr double padsW = 560;
    static constexpr double padsH = 610;
    static constexpr double selX = 588;
    static constexpr double selY = 76;
    static constexpr double selW = 636;
    static constexpr double selH = 610;
    static constexpr double barY = 698;  // every pad's
    static constexpr double barH = 62;
    static constexpr double gridX = padsX + 18;  // the pads
    static constexpr double gridY = padsY + 46;
    static constexpr double cellW = 126;
    static constexpr double cellH = 134;
    static constexpr double cellGap = 6;
    static constexpr double slotH = 24;        // a pad's file, at its foot
    static constexpr double wavX = selX + 16;  // the selected pad's waveform
    static constexpr double wavY = selY + 82;
    static constexpr double wavW = selW - 32;
    static constexpr double wavH = 150;
    static constexpr double flagH = 16;
    static constexpr double paneX = selX + selW - 16 - 196;  // its close-up
    static constexpr double paneY = selY + 374;
    static constexpr double paneW = 196;
    static constexpr double paneH = 84;

    // The palette: the theme's, and the wood's.
    static constexpr int kWillow = 0xC9A46A;  // the sound: pollarded willow
    static constexpr int kShoot = 0xA9BC72;   // the pads' crowns of new stems
    static constexpr int kBark = 0x8C7553;
    static constexpr int kSand = 0xDDBA80;      // the filter
    static constexpr int kSeaGlass = 0x8FB3AC;  // choke and outputs

    int selected = 0;
    double hoverX = -1.0, hoverY = -1.0;
    int dragging = 0;  // 1 a dial, 2 a flag, 3 a pad played
    int dragDial = -1;
    double dialPos = 0.0;
    int handle = -1;  // the flag dragged: cStart or cEnd
    int playedKey = -1;
    double pressX = 0.0, pressA = 0.0;
    int hotDial = -1;
    int hotButton = -1;
    int hotHandle = -1;
    int hotPad = -1;
    Controls controls;

    void editor(Editor& e) {
        e.size(kW, kH);
        e.file(pad1, cellX(0) + 2, cellY(0) + cellH - slotH, cellW - 4, slotH);
        e.file(pad2, cellX(1) + 2, cellY(1) + cellH - slotH, cellW - 4, slotH);
        e.file(pad3, cellX(2) + 2, cellY(2) + cellH - slotH, cellW - 4, slotH);
        e.file(pad4, cellX(3) + 2, cellY(3) + cellH - slotH, cellW - 4, slotH);
        e.file(pad5, cellX(4) + 2, cellY(4) + cellH - slotH, cellW - 4, slotH);
        e.file(pad6, cellX(5) + 2, cellY(5) + cellH - slotH, cellW - 4, slotH);
        e.file(pad7, cellX(6) + 2, cellY(6) + cellH - slotH, cellW - 4, slotH);
        e.file(pad8, cellX(7) + 2, cellY(7) + cellH - slotH, cellW - 4, slotH);
        e.file(pad9, cellX(8) + 2, cellY(8) + cellH - slotH, cellW - 4, slotH);
        e.file(pad10, cellX(9) + 2, cellY(9) + cellH - slotH, cellW - 4, slotH);
        e.file(pad11, cellX(10) + 2, cellY(10) + cellH - slotH, cellW - 4, slotH);
        e.file(pad12, cellX(11) + 2, cellY(11) + cellH - slotH, cellW - 4, slotH);
        e.file(pad13, cellX(12) + 2, cellY(12) + cellH - slotH, cellW - 4, slotH);
        e.file(pad14, cellX(13) + 2, cellY(13) + cellH - slotH, cellW - 4, slotH);
        e.file(pad15, cellX(14) + 2, cellY(14) + cellH - slotH, cellW - 4, slotH);
        e.file(pad16, cellX(15) + 2, cellY(15) + cellH - slotH, cellW - 4, slotH);
    }

    // --- parameters by code -------------------------------------------------------------------

    const Param& padParam(int p, int what) const {
        if (what == cLevel) return pads[p].level;
        if (what == cPan) return pads[p].pan;
        if (what == cTune) return pads[p].tune;
        if (what == cStart) return pads[p].start;
        if (what == cEnd) return pads[p].end;
        if (what == cReverse) return pads[p].reverse;
        if (what == cPlay) return pads[p].play;
        if (what == cAttack) return pads[p].attack;
        if (what == cDecay) return pads[p].decay;
        if (what == cRelease) return pads[p].release;
        if (what == cFilter) return pads[p].filter;
        if (what == cCutoff) return pads[p].cutoff;
        if (what == cResonance) return pads[p].resonance;
        if (what == cVelocity) return pads[p].velocity;
        if (what == cVary) return pads[p].vary;
        if (what == cChoke) return pads[p].choke;
        return pads[p].output;
    }

    const Param& editorParam(int code) const {
        if (code == cFirstKey) return firstKey;
        if (code == cOversampling) return oversampling;
        if (code == cOut) return output;
        return padParam(selected, code);
    }

    bool bipolar(int code) const { return code == cPan || code == cTune; }

    void fillParam(Canvas& g, int code, double x, double y) {
        if (code == cFirstKey) {
            fillNote(g, firstKey.index(), x, y);
            return;
        }
        const auto& param = editorParam(code);
        g.fillText(code == cDecay && param.value() >= kFull ? "FULL" : param.text(), x, y);
    }

    void fillDialName(Canvas& g, int code, double x, double y) const {
        if (code == cLevel) g.fillText("LEVEL", x, y);
        if (code == cPan) g.fillText("PAN", x, y);
        if (code == cTune) g.fillText("TUNE", x, y);
        if (code == cAttack) g.fillText("ATTACK", x, y);
        if (code == cDecay) g.fillText("DECAY", x, y);
        if (code == cRelease) g.fillText("RELEASE", x, y);
        if (code == cCutoff) g.fillText("CUTOFF", x, y);
        if (code == cResonance) g.fillText("RESO", x, y);
        if (code == cVelocity) g.fillText("VELOCITY", x, y);
        if (code == cVary) g.fillText("VARY", x, y);
        if (code == cFirstKey) g.fillText("FIRST KEY", x, y);
        if (code == cOut) g.fillText("OUTPUT", x, y);
    }

    void fillButton(Canvas& g, int code, int value, double x, double y) const {
        if (code == cPlay) g.fillText(value == kOneShot ? "ONE-SHOT" : "GATED", x, y);
        if (code == cReverse) g.fillText("REVERSE", x, y);
        if (code == cFilter) {
            if (value == 0) g.fillText("OFF", x, y);
            if (value == 1) g.fillText("LP", x, y);
            if (value == 2) g.fillText("BP", x, y);
            if (value == 3) g.fillText("HP", x, y);
        }
        if (code == cChoke) {
            if (value == 0)
                g.fillText("OFF", x, y);
            else
                g.fillText(format("%d", value), x, y);
        }
        if (code == cOutput) {
            if (value == 0)
                g.fillText("MAIN", x, y);
            else
                g.fillText(format("%d", value), x, y);
        }
        if (code == cOversampling) {
            g.fillText(value == 0 ? "1x" : value == 1 ? "2x" : "4x", x, y);
        }
    }

    // --- what the editor shows, laid out -----------------------------------------------------

    // The rows of the selected pad's panel, and every pad's bar.
    static constexpr double soundY = selY + 302;
    static constexpr double envY = selY + 404;
    static constexpr double filterY = selY + 488;
    static constexpr double routeY = selY + 566;

    void place() {
        controls.clear();
        const double r = 17;
        controls.dial(cLevel, selX + 44, soundY, r, kWillow);
        controls.dial(cPan, selX + 108, soundY, r, kWillow);
        controls.dial(cTune, selX + 172, soundY, r, kWillow);
        controls.dial(cVelocity, selX + 236, soundY, r, kWillow);
        controls.dial(cVary, selX + 300, soundY, r, kWillow);
        controls.row(cPlay, 0, 2, selX + 340, soundY - 24, 160, 22, kWillow);
        controls.button(cReverse, 0, selX + 340, soundY + 4, 160, 22, bToggle, kWillow);
        const bool gated = editorParam(cPlay).index() == kGated;
        controls.dial(cAttack, selX + 44, envY, r, kWillow);
        controls.dial(cDecay, selX + 108, envY, r, kWillow);
        controls.dial(cRelease, selX + 172, envY, r, kWillow, gated);
        const bool on = editorParam(cFilter).index() != 0;
        controls.row(cFilter, 0, 4, selX + 24, filterY - 11, 190, 22, kSand);
        controls.dial(cCutoff, selX + 262, filterY, r, kSand, on);
        controls.dial(cResonance, selX + 326, filterY, r, kSand, on);
        controls.row(cChoke, 0, 9, selX + 92, routeY - 30, 300, 20, kSeaGlass);
        controls.row(cOutput, 0, 9, selX + 92, routeY + 2, 300, 20, kSeaGlass);
        controls.dial(cFirstKey, padsX + 52, barY + barH * 0.5 + 4, 15, kLinen);
        controls.row(cOversampling, 0, 3, padsX + 150, barY + barH * 0.5 - 8, 210, 22, kLinen);
        controls.dial(cOut, padsX + 430, barY + barH * 0.5 + 4, 15, kLinen);
    }

    // Pad p's cell: four across, pad 1 at the bottom left.
    double cellX(int p) const { return gridX + imod(p, 4) * (cellW + cellGap); }
    double cellY(int p) const { return gridY + (3 - idiv(p, 4)) * (cellH + cellGap); }
    // The pad whose playing face (above its file's slot) is at (x, y), or -1.
    int padAt(double x, double y) const {
        for (int p = 0; p < kPads; ++p)
            if (x >= cellX(p) && x < cellX(p) + cellW && y >= cellY(p) &&
                y < cellY(p) + cellH - slotH - 4)
                return p;
        return -1;
    }

    // --- drawing --------------------------------------------------------------------------------

    // A knob, its name over it and its value under it.
    void drawDial(Canvas& g, int k) {
        const Dial& d = controls.dials[k];
        const bool hot = k == hotDial || (dragging == 1 && k == dragDial);
        if (!d.live) g.globalAlpha(0.35);
        dialFace(g, d, editorParam(d.code).normalized(), bipolar(d.code) ? 0.5 : 0.0, hot);
        g.fillStyle(Theme::textFaint);
        g.boldFont(8);
        g.align(TextAlign::Center, TextBaseline::Middle);
        fillDialName(g, d.code, d.x, d.y - d.r - 9);
        g.fillStyle(hot ? Theme::text : Theme::textMuted);
        g.monoFont(9.5);
        fillParam(g, d.code, d.x, d.y + d.r + 9);
        g.globalAlpha(1.0);
    }

    bool buttonLit(int k) const {
        if (controls.buttons[k].style == bToggle)
            return editorParam(controls.buttons[k].code).value() > 0.5;
        return editorParam(controls.buttons[k].code).index() == controls.buttons[k].value;
    }

    void drawButton(Canvas& g, int k) {
        const Button& b = controls.buttons[k];
        buttonFace(g, b, buttonLit(k), k == hotButton);
        fillButton(g, b.code, b.value, b.x + b.w * 0.5, b.y + b.h * 0.5 + 0.5);
    }

    // --- the mark and the header --------------------------------------------------------------

    // A pollard: a short trunk with a knuckled head, and the crown of stems
    // that grows from it; a stem lights for each pad sounding.
    void drawMark(Canvas& g, double x, double y) {
        g.linearGradient(0, y + 2, 0, y + 24, kBark, 0x5E4B36);
        g.beginPath();
        g.moveTo(x - 6, y + 24);
        g.lineTo(x - 5, y + 6);
        g.quadraticCurveTo(x - 10, y + 4, x - 8, y);
        g.quadraticCurveTo(x, y - 3, x + 8, y);
        g.quadraticCurveTo(x + 10, y + 4, x + 5, y + 6);
        g.lineTo(x + 6, y + 24);
        g.closePath();
        g.fill();
        g.lineCap(LineCap::Round);
        for (int k = 0; k < kPads; ++k) {
            const double base = x - 7 + k * 0.93;
            const double lean = (k - 7.5) * 1.5;
            const double tall = 14 + 4 * sin(k * 2.3);
            g.setStroke(glow[k] > 0.001 ? kLinen : (imod(k, 2) == 0 ? kShoot : 0x8A9A57), 1.1);
            g.beginPath();
            g.moveTo(base, y + 1);
            g.quadraticCurveTo(base + lean * 0.2, y + 1 - tall * 0.6, base + lean, y + 1 - tall);
            g.stroke();
        }
    }

    void drawHeader(Canvas& g) {
        drawMark(g, 34, 34);
        g.fillStyle(Theme::text);
        g.serifFont(25);
        g.align(TextAlign::Left, TextBaseline::Alphabetic);
        g.fillText("Pollard", 60, 41);
        const double x = 68 + g.measureText("Pollard");
        g.fillStyle(Theme::textMuted);
        g.serifItalicFont(13);
        g.fillText("sixteen pads from ", x, 41);
        fillNote(g, firstKey.index(), x + g.measureText("sixteen pads from "), 41);
        drawVoices(g, 1032, soundingNow.get(), kVoices);
        g.label("MAIN", 1080, 30, TextAlign::Right);
        g.stereoMeter(1088, 25, 120, outLeft.get(), outRight.get(), kInk, kMeterLow, kMeterHigh);
    }

    // --- the pads -----------------------------------------------------------------------------

    // Pad p's peaks over [x, x + w), mirrored about y, the region lit.
    void drawPeaks(Canvas& g, int p, double x, double y, double w, double half, int colour,
                   bool lit) {
        const int columns = floorToInt(w);
        const double start = padParam(p, cStart).value(), end = padParam(p, cEnd).value();
        const double a = min(start, end), b = max(start, end);
        for (int pass = 0; pass < 2; ++pass) {
            g.save();
            if (pass == 1) g.clip(x + a * w, y - half - 1, max((b - a) * w, 1.0), 2 * half + 2);
            g.fillStyle(colour);
            g.globalAlpha(pass == 0 ? 0.22 : (lit ? 0.95 : 0.8));
            g.beginPath();
            for (int px = 0; px <= columns; ++px) {
                const int k = min(kColumns - 1, idiv(px * kColumns, columns + 1));
                const double top = y - min(1.0, overview[p * kColumns + k]) * half;
                if (px == 0)
                    g.moveTo(x + px, top);
                else
                    g.lineTo(x + px, top);
            }
            for (int px = columns; px >= 0; --px) {
                const int k = min(kColumns - 1, idiv(px * kColumns, columns + 1));
                g.lineTo(x + px, y + min(1.0, overview[p * kColumns + k]) * half + 0.5);
            }
            g.closePath();
            g.fill();
            g.restore();
        }
        g.globalAlpha(1.0);
    }

    void drawPad(Canvas& g, int p) {
        const double x = cellX(p), y = cellY(p);
        const double faceH = cellH - slotH - 4;
        const bool sel = p == selected;
        const bool hot = p == hotPad || (dragging == 3 && playedKey - firstKey.index() == p);
        const double lit = glow[p];
        g.linearGradient(0, y, 0, y + faceH, hot ? kRaisedHot : Theme::raised, kInk);
        g.fillRoundRect(x, y, cellW, faceH, 7);
        if (lit > 0.001) {
            g.fillStyle(kShoot);
            g.globalAlpha(0.10 + 0.30 * lit);
            g.fillRoundRect(x, y, cellW, faceH, 7);
            g.globalAlpha(1.0);
        }
        g.setStroke(sel ? kWillow : Theme::line, sel ? 1.6 : 1.0);
        g.strokeRoundRect(x + 0.5, y + 0.5, cellW - 1, faceH - 1, 7);
        // Its number and key; its group and output.
        g.fillStyle(sel ? kWillow : Theme::text);
        g.boldFont(10);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillText(format("%d", p + 1), x + 8, y + 12);
        g.fillStyle(Theme::textFaint);
        g.monoFont(8.5);
        fillNote(g, firstKey.index() + p, x + 26, y + 12);
        // Its tune, which tells apart pads that share a file (a kit's toms).
        const double tune = padParam(p, cTune).value();
        if (tune != 0) g.fillText(format("%+g st", tune), x + 8, y + 24);
        g.textAlign(TextAlign::Right);
        g.boldFont(8);
        const int choke = padParam(p, cChoke).index(), out = padParam(p, cOutput).index();
        g.fillStyle(kSeaGlass);
        if (out > 0) g.fillText(format("OUT %d", out), x + cellW - 8, y + 12);
        if (choke > 0) g.fillText(format("CHOKE %d", choke), x + cellW - 8, y + 24);
        if (padParam(p, cReverse).value() > 0.5) {
            g.fillStyle(kWillow);
            g.fillText("REV", x + cellW - 8, y + faceH - 10);
        }
        if (framesShown[p] == 0) {
            g.aside("no sound", x + cellW * 0.5, y + faceH * 0.5 + 6, TextAlign::Center, 10.5);
            return;
        }
        drawPeaks(g, p, x + 8, y + faceH * 0.5 + 8, cellW - 16, faceH * 0.5 - 22,
                  lit > 0.001 ? kLinen : kWillow, lit > 0.001);
    }

    void drawPadsPanel(Canvas& g) {
        g.shadedPanel(padsX, padsY, padsW, padsH, kGroundBottom);
        g.heading("Pads", padsX + 18, padsY + 25, 15);
        g.aside("press to play, higher is harder; drop a file on a pad's name", padsX + padsW - 18,
                padsY + 25, TextAlign::Right, 10.5);
        for (int p = 0; p < kPads; ++p) drawPad(g, p);
    }

    // --- the selected pad ---------------------------------------------------------------------

    static constexpr double inX = wavX + 8;
    static constexpr double inW = wavW - 16;
    double xOfShare(double p) const { return inX + inW * clamp(p, 0.0, 1.0); }

    void drawWave(Canvas& g) {
        g.shadedWell(wavX, wavY, wavW, wavH, kGraphTop, kGraphBottom);
        const int n = framesShown[selected];
        if (n == 0) {
            g.aside(
                "no file: drop one on the pad's name, click it to choose, or pick a factory hit",
                wavX + wavW * 0.5, wavY + wavH * 0.5, TextAlign::Center, 10.5);
            return;
        }
        const double mid = wavY + flagH + (wavH - flagH - 10) * 0.5;
        drawPeaks(g, selected, inX, mid, inW, (wavH - flagH - 14) * 0.5, kWillow, false);
        // Where each of its voices plays.
        g.setStroke(kLinen, 1);
        g.globalAlpha(0.8);
        for (int v = 0; v < kVoices; ++v) {
            if (heads[v] < 0.0 || headPad[v] != selected) continue;
            const double x = inX + inW * clamp(heads[v] / n, 0.0, 1.0);
            g.strokeLine(x + 0.5, wavY + flagH + 2, x + 0.5, wavY + wavH - 6);
        }
        g.globalAlpha(1.0);
        // The start and end flags.
        for (int k = 0; k < 2; ++k) {
            const int code = k == 0 ? cStart : cEnd;
            const double x = xOfShare(editorParam(code).value());
            const bool hot = hotHandle == code || (dragging == 2 && handle == code);
            g.setStroke(hot ? kLinen : kWillow, hot ? 1.6 : 1.1);
            g.strokeLine(x + 0.5, wavY + 3, x + 0.5, wavY + wavH - 6);
            const double d = k == 0 ? 1.0 : -1.0;
            g.fillStyle(hot ? kLinen : kWillow);
            g.beginPath();
            g.moveTo(x + 0.5, wavY + 3);
            g.lineTo(x + 0.5 + 10 * d, wavY + 8);
            g.lineTo(x + 0.5, wavY + 13);
            g.closePath();
            g.fill();
            g.fillStyle(kInk);
            g.boldFont(7);
            g.align(TextAlign::Center, TextBaseline::Middle);
            g.fillText(k == 0 ? "S" : "E", x + 0.5 + 3.5 * d, wavY + 8.5);
        }
    }

    // Where the selected pad starts, 2.5 ms each way: reversed, the region's end.
    void drawPane(Canvas& g) {
        const bool back = editorParam(cReverse).value() > 0.5;
        g.label(back ? "START, FROM THE END" : "START", paneX + 2, paneY - 8, TextAlign::Left);
        g.aside("2.5 ms each way", paneX + paneW - 2, paneY - 8, TextAlign::Right, 10.5);
        g.shadedWell(paneX, paneY, paneW, paneH, kGraphTop, kGraphBottom);
        const double mid = paneY + paneH * 0.5;
        g.setStroke(Theme::line, 1);
        g.beginPath();
        g.moveTo(paneX + 4, mid);
        g.lineTo(paneX + paneW - 4, mid);
        g.moveTo(paneX + paneW * 0.5, paneY + 4);
        g.lineTo(paneX + paneW * 0.5, paneY + paneH - 4);
        g.stroke();
        if (framesShown[selected] == 0) return;
        const int from = selected * kPane;
        double most = 0.05;
        for (int j = 0; j < kPane; ++j) most = max(most, abs(pane[from + j]));
        g.setStroke(kWillow, 1.4);
        g.lineJoin(LineJoin::Round);
        g.beginPath();
        for (int j = 0; j < kPane; ++j) {
            const double px = paneX + 6 + (paneW - 12) * j / (kPane - 1.0);
            const double py = mid - pane[from + j] / most * (paneH * 0.5 - 8);
            if (j == 0)
                g.moveTo(px, py);
            else
                g.lineTo(px, py);
        }
        g.stroke();
    }

    // The envelope as it plays: up over the attack, down over the decay,
    // and for a gated pad the release after a held key.
    void drawShape(Canvas& g, double x, double y, double w, double h) {
        g.shadedWell(x, y, w, h, kGraphTop, kGraphBottom);
        const double a = editorParam(cAttack).value(), d = editorParam(cDecay).value(),
                     rel = editorParam(cRelease).value();
        const bool full = d >= kFull;
        const bool gated = editorParam(cPlay).index() == kGated;
        const double span = a + (full ? 400.0 : min(d, 2000.0)) + (gated ? min(rel, 1000.0) : 0.0);
        const double top = y + 8, bottom = y + h - 8;
        const double sx = (w - 16) / max(span, 1.0);
        g.setStroke(kWillow, 1.6);
        g.lineJoin(LineJoin::Round);
        g.beginPath();
        g.moveTo(x + 8, bottom);
        g.lineTo(x + 8 + a * sx, top);
        const double held = full ? 400.0 : min(d, 2000.0);
        const double hold = gated && !full ? held * 0.4 : held;
        for (int k = 1; k <= 24; ++k) {
            const double t = hold * k / 24.0;
            const double level = full ? 1.0 : 1.0 - fall(t / max(d, 1.0), 0.5);
            g.lineTo(x + 8 + (a + t) * sx, bottom - (bottom - top) * level);
        }
        if (gated) {
            const double from = full ? 1.0 : 1.0 - fall(hold / max(d, 1.0), 0.5);
            const double r = min(rel, 1000.0);
            for (int k = 1; k <= 16; ++k) {
                const double t = r * k / 16.0;
                const double level = from * (1.0 - fall(t / max(r, 1.0), 0.5));
                g.lineTo(x + 8 + (a + hold + t) * sx, bottom - (bottom - top) * level);
            }
        }
        g.stroke();
        if (full) g.aside("to its end", x + w - 10, top + 6, TextAlign::Right, 10.5);
    }

    void drawSelectedPanel(Canvas& g) {
        g.shadedPanel(selX, selY, selW, selH, kGroundBottom);
        g.fillStyle(Theme::text);
        g.serifFont(15);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillText(format("Pad %d", selected + 1), selX + 18, selY + 25);
        g.fillStyle(Theme::textMuted);
        g.monoFont(11);
        fillNote(g, firstKey.index() + selected, selX + 82, selY + 25);
        g.aside("drag the flags for the region it plays", selX + selW - 18, selY + 25,
                TextAlign::Right, 10.5);
        drawWave(g);
        drawPane(g);
        g.label("SOUND", selX + 18, soundY - 40, TextAlign::Left);
        g.label("ENVELOPE", selX + 18, envY - 40, TextAlign::Left);
        drawShape(g, selX + 214, envY - 30, 168, 62);
        g.label("FILTER", selX + 18, filterY - 32, TextAlign::Left);
        g.label("CHOKE", selX + 18, routeY - 20, TextAlign::Left);
        g.label("OUTPUT", selX + 18, routeY + 12, TextAlign::Left);
        if (editorParam(cOutput).index() > 0)
            g.aside("out of the main mix", selX + 404, routeY + 12, TextAlign::Left, 10.5);
        if (editorParam(cChoke).index() > 0)
            g.aside("cuts its group, itself too", selX + 404, routeY - 20, TextAlign::Left, 10.5);
    }

    void drawBar(Canvas& g) {
        g.shadedPanel(padsX, barY, kW - 32, barH, kGroundBottom);
        g.label("OVERSAMPLING", padsX + 255, barY + 12, TextAlign::Center);
        g.aside("settings for every pad; a pad's own are above", kW - 34, barY + barH * 0.5,
                TextAlign::Right, 10.5);
    }

    void draw(Canvas& g) {
        place();
        g.linearGradient(0, 0, 0, kH, Theme::ground, kGroundBottom);
        g.fillRect(0, 0, kW, kH);
        drawHeader(g);
        drawPadsPanel(g);
        drawSelectedPanel(g);
        drawBar(g);
        for (int k = 0; k < controls.buttonCount; ++k) drawButton(g, k);
        for (int k = 0; k < controls.dialCount; ++k) drawDial(g, k);
    }

    // --- the pointer --------------------------------------------------------------------------

    // The flag at (x, y): cStart or cEnd, or -1.
    int waveHandle(double x, double y) const {
        if (framesShown[selected] == 0 || x < wavX || x >= wavX + wavW || y < wavY ||
            y >= wavY + wavH)
            return -1;
        const double xs = xOfShare(editorParam(cStart).value()),
                     xe = xOfShare(editorParam(cEnd).value());
        const double reach = y < wavY + flagH ? 10.0 : 6.0;
        const double ds = abs(x - xs), de = abs(x - xe);
        if (ds <= reach && ds <= de) return cStart;
        if (de <= reach) return cEnd;
        return -1;
    }

    void pointer(const Pointer& p) {
        place();
        const PointerAction a = p.action();
        const double fine = p.shift() ? 0.2 : 1.0;
        if (a == PointerAction::Leave) {
            hoverX = -1.0;
            hoverY = -1.0;
            hotDial = -1;
            hotButton = -1;
            hotHandle = -1;
            hotPad = -1;
            return;
        }
        hoverX = p.x();
        hoverY = p.y();
        if (a == PointerAction::Move) {
            hotDial = controls.dialAt(p.x(), p.y(), 4);
            hotButton = controls.buttonAt(p.x(), p.y());
            hotHandle = waveHandle(p.x(), p.y());
            hotPad = padAt(p.x(), p.y());
            return;
        }
        if (a == PointerAction::Press) {
            pressed(p);
            return;
        }
        if (a == PointerAction::Drag) {
            if (dragging == 1) {
                dialPos = clamp(dialPos - p.dy() * fine / 200.0, 0.0, 1.0);
                editorParam(controls.dials[dragDial].code).editNormalized(dialPos);
            } else if (dragging == 2) {
                editorParam(handle).edit(clamp(pressA + (p.x() - pressX) * fine / inW, 0.0, 1.0));
            }
            return;
        }
        if (a == PointerAction::Release) {
            if (dragging == 3) playNote(playedKey, 0.0, false);
            dragging = 0;
            playedKey = -1;
            hotDial = controls.dialAt(p.x(), p.y(), 4);
            hotHandle = waveHandle(p.x(), p.y());
            hotPad = padAt(p.x(), p.y());
            return;
        }
        if (a == PointerAction::Wheel) {
            const double notches = p.wheel();
            const int k = controls.dialAt(p.x(), p.y(), 4);
            if (k >= 0) {
                const auto& param = editorParam(controls.dials[k].code);
                param.editNormalized(clamp(param.normalized() + notches * 0.02 * fine, 0.0, 1.0));
                return;
            }
            const int h = waveHandle(p.x(), p.y());
            if (h >= 0) {
                const auto& param = editorParam(h);
                param.edit(clamp(param.value() + notches * 0.001 * fine, 0.0, 1.0));
            }
        }
    }

    void pressed(const Pointer& p) {
        const double x = p.x(), y = p.y();
        const int k = controls.dialAt(x, y, 4);
        if (k >= 0) {
            if (p.doubleClick()) {
                editorParam(controls.dials[k].code).reset();
                return;
            }
            dragging = 1;
            dragDial = k;
            dialPos = editorParam(controls.dials[k].code).normalized();
            return;
        }
        const int b = controls.buttonAt(x, y);
        if (b >= 0) {
            press(b);
            return;
        }
        const int h = waveHandle(x, y);
        if (h >= 0) {
            if (p.doubleClick()) {
                editorParam(h).reset();
                return;
            }
            dragging = 2;
            handle = h;
            pressX = x;
            pressA = editorParam(h).value();
            return;
        }
        const int pad = padAt(x, y);
        if (pad >= 0) {
            selected = pad;
            const double faceH = cellH - slotH - 4;
            const double up = 1.0 - clamp((y - cellY(pad)) / faceH, 0.0, 1.0);
            playedKey = firstKey.index() + pad;
            playNote(playedKey, 0.35 + 0.65 * up, true);
            dragging = 3;
        }
    }

    // A button: its choice, or its toggle flipped. A filter type chosen here
    // takes the cutoff where that type is open, if it was where the last was.
    void press(int b) {
        const int code = controls.buttons[b].code, value = controls.buttons[b].value;
        if (controls.buttons[b].style == bToggle) {
            const auto& param = editorParam(code);
            param.edit(param.value() > 0.5 ? 0.0 : 1.0);
            return;
        }
        if (code == cFilter) {
            const double was = editorParam(cCutoff).value();
            const int type = editorParam(cFilter).index();
            if (was == openAt(type) && value != type) editorParam(cCutoff).edit(openAt(value));
        }
        editorParam(code).edit(value);
    }
    double openAt(int type) const { return type == 3 ? 20.0 : type == 2 ? 1000.0 : 20000.0; }

    // --- Factory kits ---------------------------------------------------------------------
    //
    // Each sets the pads that differ from the default kit (Analog Kit).

    void factoryPatches(Patches& p) {
        p.add("Analog Kit");
        p.add("Boom Kit")
            .file(pad1, "factory:analog-boom.flac")
            .set(pads[2].tune, -2)
            .set(pads[3].level, -2)
            .set(pads[6].decay, 35)
            .set(pads[5].tune, -9)
            .set(pads[7].tune, -7)
            .set(pads[9].tune, -5)
            .set(pads[11].tune, -3)
            .set(pads[12].tune, -1)
            .set(pads[14].tune, 1)
            .set(pads[5].decay, 300)
            .set(pads[7].decay, 300)
            .set(pads[9].decay, 300)
            .set(pads[11].decay, 300)
            .set(pads[12].decay, 300)
            .set(pads[14].decay, 300);
        p.add("Dusty Kit")
            .set(pads[0].filter, "lowpass")
            .set(pads[1].filter, "lowpass")
            .set(pads[2].filter, "lowpass")
            .set(pads[3].filter, "lowpass")
            .set(pads[4].filter, "lowpass")
            .set(pads[5].filter, "lowpass")
            .set(pads[6].filter, "lowpass")
            .set(pads[7].filter, "lowpass")
            .set(pads[8].filter, "lowpass")
            .set(pads[9].filter, "lowpass")
            .set(pads[10].filter, "lowpass")
            .set(pads[11].filter, "lowpass")
            .set(pads[12].filter, "lowpass")
            .set(pads[13].filter, "lowpass")
            .set(pads[14].filter, "lowpass")
            .set(pads[15].filter, "lowpass")
            .set(pads[0].cutoff, 4500)
            .set(pads[1].cutoff, 4500)
            .set(pads[2].cutoff, 4500)
            .set(pads[3].cutoff, 4500)
            .set(pads[4].cutoff, 4500)
            .set(pads[5].cutoff, 4500)
            .set(pads[6].cutoff, 7000)
            .set(pads[7].cutoff, 4500)
            .set(pads[8].cutoff, 7000)
            .set(pads[9].cutoff, 4500)
            .set(pads[10].cutoff, 7000)
            .set(pads[11].cutoff, 4500)
            .set(pads[12].cutoff, 4500)
            .set(pads[13].cutoff, 7000)
            .set(pads[14].cutoff, 4500)
            .set(pads[15].cutoff, 7000)
            .set(pads[0].resonance, 15)
            .set(pads[1].resonance, 15)
            .set(pads[2].resonance, 15)
            .set(pads[3].resonance, 15)
            .set(pads[4].resonance, 15)
            .set(pads[5].resonance, 15)
            .set(pads[6].resonance, 15)
            .set(pads[7].resonance, 15)
            .set(pads[8].resonance, 15)
            .set(pads[9].resonance, 15)
            .set(pads[10].resonance, 15)
            .set(pads[11].resonance, 15)
            .set(pads[12].resonance, 15)
            .set(pads[13].resonance, 15)
            .set(pads[14].resonance, 15)
            .set(pads[15].resonance, 15)
            .set(pads[0].vary, 35)
            .set(pads[1].vary, 35)
            .set(pads[2].vary, 35)
            .set(pads[3].vary, 35)
            .set(pads[4].vary, 35)
            .set(pads[5].vary, 35)
            .set(pads[6].vary, 35)
            .set(pads[7].vary, 35)
            .set(pads[8].vary, 35)
            .set(pads[9].vary, 35)
            .set(pads[10].vary, 35)
            .set(pads[11].vary, 35)
            .set(pads[12].vary, 35)
            .set(pads[13].vary, 35)
            .set(pads[14].vary, 35)
            .set(pads[15].vary, 35)
            .set(pads[0].tune, -2)
            .set(pads[2].tune, -1);
        p.add("FM Kit")
            .file(pad1, "factory:fm-kick.flac")
            .file(pad2, "factory:fm-zap.flac")
            .file(pad3, "factory:fm-snare.flac")
            .file(pad5, "factory:fm-snare.flac")
            .file(pad6, "factory:fm-tom.flac")
            .file(pad7, "factory:fm-hat.flac")
            .file(pad8, "factory:fm-tom.flac")
            .file(pad9, "factory:fm-hat.flac")
            .file(pad10, "factory:fm-tom.flac")
            .file(pad11, "factory:fm-open-hat.flac")
            .file(pad12, "factory:fm-tom.flac")
            .file(pad13, "factory:fm-tom.flac")
            .file(pad15, "factory:fm-tom.flac")
            .set(pads[1].level, -6);
        p.add("Hand Percussion")
            .file(pad1, "factory:hand-conga.flac")
            .file(pad2, "factory:hand-conga.flac")
            .file(pad3, "factory:hand-conga.flac")
            .file(pad4, "factory:hand-bongo.flac")
            .file(pad5, "factory:hand-bongo.flac")
            .file(pad6, "factory:hand-clave.flac")
            .file(pad7, "factory:analog-shaker.flac")
            .file(pad8, "factory:hand-woodblock.flac")
            .file(pad9, "factory:hand-cabasa.flac")
            .file(pad10, "factory:hand-woodblock.flac")
            .file(pad11, "factory:hand-tambourine.flac")
            .file(pad12, "factory:analog-cowbell.flac")
            .file(pad13, "factory:hand-conga.flac")
            .file(pad14, "factory:hand-bongo.flac")
            .file(pad15, "factory:hand-clave.flac")
            .file(pad16, "factory:analog-cowbell.flac")
            .set(pads[0].tune, -5)
            .set(pads[1].tune, 0)
            .set(pads[2].tune, 4)
            .set(pads[3].tune, -3)
            .set(pads[4].tune, 2)
            .set(pads[5].tune, 0)
            .set(pads[7].tune, -5)
            .set(pads[9].tune, 2)
            .set(pads[11].tune, 0)
            .set(pads[12].tune, 7)
            .set(pads[13].tune, 7)
            .set(pads[14].tune, -5)
            .set(pads[15].tune, -5)
            .set(pads[0].level, -2)
            .set(pads[1].level, -2)
            .set(pads[2].level, -2)
            .set(pads[4].level, -1)
            .set(pads[5].level, -4)
            .set(pads[6].level, -6)
            .set(pads[8].level, -6)
            .set(pads[10].level, -6)
            .set(pads[11].level, -6)
            .set(pads[15].level, -8)
            .set(pads[12].decay, 120)
            .set(pads[8].decay, kFull)
            .set(pads[6].choke, "off")
            .set(pads[8].choke, "off")
            .set(pads[10].choke, "off")
            .set(pads[6].vary, 40)
            .set(pads[8].vary, 40)
            .set(pads[10].vary, 30)
            .set(pads[0].pan, -20)
            .set(pads[1].pan, -10)
            .set(pads[2].pan, 0)
            .set(pads[3].pan, 20)
            .set(pads[4].pan, 30)
            .set(pads[5].pan, -30)
            .set(pads[7].pan, 25)
            .set(pads[9].pan, -25)
            .set(pads[11].pan, 15);
        p.add("Reverse Kit")
            .set(pads[4].reverse, true)
            .set(pads[10].reverse, true)
            .set(pads[13].reverse, true)
            .set(pads[13].play, "gated")
            .set(pads[13].release, 200);
        p.add("Multi-Out Kit")
            .set(pads[0].output, "out1")
            .set(pads[2].output, "out2")
            .set(pads[4].output, "out2")
            .set(pads[6].output, "out3")
            .set(pads[8].output, "out3")
            .set(pads[10].output, "out3")
            .set(pads[5].output, "out4")
            .set(pads[7].output, "out4")
            .set(pads[9].output, "out4")
            .set(pads[11].output, "out4")
            .set(pads[12].output, "out4")
            .set(pads[14].output, "out4")
            .set(pads[13].output, "out5")
            .set(pads[15].output, "out5")
            .set(pads[1].output, "out6")
            .set(pads[3].output, "out6");
    }
};
