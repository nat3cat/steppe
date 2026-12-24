// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/chamber.h"
#include "../../common/script/controller.h"
#include "resonance.h"

#include "paper.h"

#include "strings.h"

struct Dew : Instrument {
    static constexpr Info info = {.name = "Dew",
                                  .id = "com.suppleaudio.dew",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "A concert harp with two vibrating directions per string, a "
                                      "resonant bridge and seven working pedals.",
                                  .features = {"com.suppleaudio:harp", "synthesizer", "stereo"},
                                  .voices = kVoices};

    Param position =
        percent("Position", 34, 6, 50)
            .polyModulated()
            .in("Hand")
            .help("Where the finger leaves the string, from the board to the midpoint.");
    Param color = decibels("Tone", -8, 8, 0)
                      .polyModulated()
                      .in("Hand")
                      .help("Change the brightness of the next pluck in dB per octave.");
    Param nail = percent("Contact", 100, 0, 250)
                     .polyModulated()
                     .in("Hand")
                     .help("Strength of the noise as the finger rolls off the string.");
    Param harmonic =
        toggle("Harmonics", false)
            .in("Hand")
            .help("Touch the string at its midpoint. Only even modes sound, an octave up.");
    Param duration = percent("Ring", 100, 35, 200)
                         .polyModulated()
                         .in("Strings")
                         .help("Scale both the quick decay and the long ring of each new note.");
    Param damping =
        choice("Release", {"Let ring", "Finger", "Palm"}, 0)
            .in("Strings")
            .help("After key-up, let the string ring out, touch it or stop it with the palm.");
    Param intonation =
        percent("Intonation", 0)
            .in("Strings")
            .help("Move from concert pitch to the tuning of the measured instrument.");
    Param body = percent("Wood", 50)
                     .modulated()
                     .smoothed(20)
                     .in("Soundboard")
                     .help("Add the common air and board resonances to the string sound.");
    Param sympathy =
        percent("Sympathy", 28)
            .modulated()
            .smoothed(20)
            .in("Soundboard")
            .help("How much the open strings pick up from one another across the bridge.");
    Param width =
        percent("Width", 72, 0, 150)
            .smoothed(20)
            .in("Soundboard")
            .help(
                "Spread bass to the left and treble to the right. Zero is the centre microphone.");
    Param distance =
        percent("Distance", 56)
            .smoothed(20)
            .in("Soundboard")
            .help("Level of the nearby surfaces and their diffuse return at the microphones.");
    Param output = decibels("Output", -48, 12, -7)
                       .modulated()
                       .smoothed(20)
                       .help("Level after the soundboard and sympathetic strings.");
    Param pedals = toggle("Pedals", false)
                       .in("Pedals")
                       .help(
                           "White keys follow the seven pedals, including ringing notes. Black "
                           "keys keep their pitch.");
    Param d = choice("D", {"Flat", "Natural", "Sharp"}, 1)
                  .activeWhen(pedals)
                  .in("Pedals")
                  .help("Left foot, outside. Move all D strings by a semitone.");
    Param c = choice("C", {"Flat", "Natural", "Sharp"}, 1)
                  .activeWhen(pedals)
                  .in("Pedals")
                  .help("Left foot, middle. Move all C strings by a semitone.");
    Param b = choice("B", {"Flat", "Natural", "Sharp"}, 1)
                  .activeWhen(pedals)
                  .in("Pedals")
                  .help("Left foot, inside. Move all B strings by a semitone.");
    Param e = choice("E", {"Flat", "Natural", "Sharp"}, 1)
                  .activeWhen(pedals)
                  .in("Pedals")
                  .help("Right foot, inside. Move all E strings by a semitone.");
    Param f = choice("F", {"Flat", "Natural", "Sharp"}, 1)
                  .activeWhen(pedals)
                  .in("Pedals")
                  .help("Right foot, second. Move all F strings by a semitone.");
    Param g = choice("G", {"Flat", "Natural", "Sharp"}, 1)
                  .activeWhen(pedals)
                  .in("Pedals")
                  .help("Right foot, third. Move all G strings by a semitone.");
    Param a = choice("A", {"Flat", "Natural", "Sharp"}, 1)
                  .activeWhen(pedals)
                  .in("Pedals")
                  .help("Right foot, outside. Move all A strings by a semitone.");

    void factoryPatches(Patches& p) {
        p.add("Concert • Centre stage");
        p.add("Pavane • Felt fingertips")
            .set(color, -2.6)
            .set(nail, 36)
            .set(width, 53)
            .set(body, 78)
            .set(sympathy, 51)
            .set(duration, 135);
        p.add("Gouttes • Harmonics")
            .set(harmonic, true)
            .set(sympathy, 68)
            .set(color, -2)
            .set(position, 23)
            .set(nail, 46)
            .set(width, 115);
        p.add("Wire • Close pluck")
            .set(position, 13)
            .set(color, 2.25)
            .set(nail, 166)
            .set(damping, "finger")
            .set(body, 32)
            .set(sympathy, 11);
        p.add("Chalk • Près de la table")
            .set(position, 7)
            .set(color, 3.5)
            .set(damping, "palm")
            .set(duration, 54)
            .set(nail, 140)
            .set(sympathy, 22);
        p.add("Whole tone • Six pitches")
            .set(pedals, true)
            .set(f, "sharp")
            .set(g, "sharp")
            .set(a, "sharp")
            .set(b, "sharp")
            .set(sympathy, 62);
        p.add("Tide • Resonance on the wheel")
            .set(body, 16)
            .set(sympathy, 5)
            .set(position, 28)
            .set(distance, 23)
            .set(width, 114)
            .set(duration, 142)
            .route("modwheel>body", 80)
            .route("modwheel>sympathy", 95)
            .route("modwheel>output", -2.8);
        p.add("D minor • Under glass")
            .set(pedals, true)
            .set(b, "flat")
            .set(width, 126)
            .set(sympathy, 76)
            .set(position, 44)
            .set(duration, 140);
    }

    const Param& lever(int i) const {
        if (i == 0) return d;
        if (i == 1) return c;
        if (i == 2) return b;
        if (i == 3) return e;
        if (i == 4) return f;
        if (i == 5) return g;
        return a;
    }
    int offset(int midi) const {
        const int i = pedalOf(midi);
        return i < 0 || !pedals.on() ? 0 : lever(i).index() - 1;
    }

    Scale scale;
    Resonance board;
    Chamber room;
    Array<String, kVoices> voice;
    Array<double, kVoices> bend;
    SharedArray<int, kVoices> liveKeys;
    SharedArray<float, kVoices> levels;
    double fastMute = 0.0, contactFade = 0.0, low = 0.0, high = 0.0, travel = 0.0;
    int seed = 0;
    double fade = 0.0, tailL = 0.0, tailR = 0.0;
    double gritFade = 0.0, scrapeC = 0.0, scrapeR2 = 0.0;

    Controller wood, coupling, trim;
    void prepare() {
        const double sr = sampleRate();
        wood.prepare(sr);
        coupling.prepare(sr);
        trim.prepare(sr);
        board.prepare(sr);
        room.prepare(sr, 1.14, 1.12);
        fastMute = exp(-1.0 / (0.006 * sr));
        contactFade = exp(-1.0 / (0.0054 * sr));
        gritFade = exp(-1.0 / (0.013 * sr));
        const double r = exp(-twoPi * 380.0 / sr);
        scrapeC = 2.0 * r * cos(twoPi * min(2800.0 / sr, .4));
        scrapeR2 = r * r;
        low = 1.0 - exp(-twoPi * 1180 / sr);
        high = 1.0 - exp(-twoPi * 7210 / sr);
        travel = 1.0 - exp(-kStep / (0.008 * sr));
        fade = exp(-1.0 / (.00073 * sr));
        setTail(roundToInt(8.0 * sr));
    }

    void update() {
        for (int j = 0; j < kOpen; ++j) {
            const int midi = whiteKey(j + 22);
            const double hz = mtof(midi + offset(midi));
            board.strings[j].tune(hz, 0.30 / (1.0 + hz * .0004), 1.25 + .0022 * hz, sampleRate());
        }
    }

    void startVoice(int v) {
        const int midi = voiceKey(v);
        for (int j = 0; j < kVoices; ++j)
            if (j != v && voicePlaying(j) && voice[j].key == midi) voice[j].damp(fastMute);
        scale.at(midi);
        bend[v] = offset(midi);
        seed = (seed + 3301) & 65535;
        voice[v].strike(scale, midi, mtof(midi + bend[v]), sampleRate(), voiceVelocity(v),
                        position.forVoice(v), nail.forVoice(v), color.forVoice(v),
                        duration.forVoice(v), intonation, harmonic.on(), seed + 61 * midi);
        board.knock(mtof(midi + bend[v]), 1.72 * voice[v].force * dbToGain(scale.read(7)), seed);
        liveKeys[v] = midi;
    }
    void releaseVoice(int v) {
        // A released finger first leaves the natural decay alone, then
        // the remaining energy falls as a Gaussian. A held bass note
        // still has both of its full measured decay times.
        if (damping.index() == 0) {
            const double sr = sampleRate();
            voice[v].relax = exp(-1.53 / (sr * sr));
        } else {
            const double seconds = damping.index() == 1 ? .087 : .012;
            voice[v].damp(exp(-1.0 / (sampleRate() * seconds)));
        }
    }
    void stopVoice(int v) {
        // Keep the radiated pressure continuous when the allocator steals a string.
        tailL += voice[v].left;
        tailR += voice[v].right;
    }

    void process(Block& io) {
        const double sr = sampleRate();
        for (int v = 0; v < kVoices; ++v) {
            levels[v] = 0.0;
            if (!voicePlaying(v)) continue;
            auto& str = voice[v];
            const double target = offset(str.key);
            const double touch = exp(-voicePressure(v) * 24.0 / sr);
            const double level = voiceVolume(v);
            const double pan = 2.0 * voicePan(v) - 1.0;
            for (int i = 0; i < io.frames; ++i) {
                if (str.tick == 0) {
                    bend[v] = lerp(bend[v], target, travel);
                    if (abs(target - bend[v]) < .0001) bend[v] = target;
                    str.retune(voicePitch(v, i) + bend[v], sr);
                    if (!str.ringing()) {
                        voiceFinished(v);
                        str.target = 0.0;
                        break;
                    }
                }
                str.tick = (str.tick + 1) & (kStep - 1);
                const double x =
                    str.play(contactFade, gritFade, scrapeC, scrapeR2, low, high, touch) * level;
                const double placement = clamp(pan + str.separation * width.at(i), -1.0, 1.0);
                str.left = x * (1.0 - placement);
                str.right = x * (1.0 + placement);
                io[0][i] += str.left;
                io[1][i] += str.right;
            }
            levels[v] = static_cast<float>(str.target);
        }
        for (int i = 0; i < io.frames; ++i) {
            board.play(io[0][i] + tailL, io[1][i] + tailR, wood.move(body.routed(i)),
                       coupling.move(sympathy.routed(i)), width.at(i));
            tailL *= fade;
            tailR *= fade;
            const double gain = dbToGain(trim.move(output.routed(i)));
            room.listen(board.left, board.right, distance.at(i), width.at(i));
            io[0][i] = room.left * gain;
            io[1][i] = room.right * gain;
        }
    }
#include "window.h"
};
