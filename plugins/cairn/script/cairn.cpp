// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A kit of coupled heads, rattling wire bundles and dispersive bronze plates.
// The measurements and the signal path are described in docs/specs/cairn.md.

#include <supple/script.h>

#include "motion.h"

#include "contact.h"
#include "head.h"
#include "spokes.h"

#include "bronze.h"
#include "drawing.h"
#include "room.h"
#include "stage.h"

// Note assignments are separate from the bodies. A drum can have several
// playing techniques, but it can vibrate only once at any given time.
int bodyOf(int art) {
    const Array<int, 41> kBody = {1,  2,  -1, -1, -1, 9,  1,  9, 1,  2, 2,  11, 11, 14,
                                  16, 18, 0,  0,  7,  1,  -2, 2, 3,  9, -2, 9,  4,  9,
                                  5,  -2, 12, 6,  10, 15, 10, 9, 17, 8, 13, -2, 11};
    return art < 19 || art > 59 ? -2 : kBody[art - 19];
}

struct Cairn : Instrument {
    static constexpr Info info = {
        .name = "Cairn",
        .id = "com.suppleaudio.cairn",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Acoustic drum kit with kick, snare wires, toms, hi-hat, rides, crash cymbals, "
            "cowbell and eight stereo mic feeds.",
        .features = {"com.suppleaudio:drum-kit", "drum-machine", "synthesizer", "stereo"},
        .channels = {2},
        .outputs = {"Kick", "Snare", "Toms", "Hat", "Rides", "Crashes", "Colour", "Room"},
        .voices = 32};

    Param output =
        decibels("Output", -72, 12, 0)
            .in("Main")
            .offAtMin()
            .smoothed(20)
            .help(
                "Main mix level before peak protection. The direct outputs have their own faders.");
    Param glue =
        percent("Glue", 12)
            .in("Main")
            .smoothed(20)
            .help(
                "Blend in a compressed parallel mix with a slow enough attack to keep the stick.");
    Param dynamics = percent("Dynamics", 65)
                         .in("Player")
                         .help(
                             "Level response to velocity. At zero even a quiet touch has full "
                             "weight but keeps its soft colour.");
    Param variation =
        percent("Variation", 73)
            .in("Player")
            .help("Spread the force, strike position, tuning and ring over successive strokes.");
    Param stick =
        percent("Stick", 50)
            .in("Player")
            .help(
                "Hardness of the tip on heads, hoops and metal. A hard tip brings out the impact.");
    Param overheads =
        percent("Overheads", 79)
            .in("Microphones")
            .smoothed(20)
            .help("Move from a close, central pickup to a spaced pair taking in the whole kit.");
    Param width =
        percent("Width", 100, -140, 140)
            .in("Microphones")
            .smoothed(20)
            .help(
                "Stereo spread from the drummer's seat. Turn left of zero for the audience view.");
    Param roomDecay = milliseconds("Room Decay", 190, 2600, 703)
                          .in("Room")
                          .help("Time for low frequencies in the room to fall by 60 dB.");
    Param roomAir = percent("Room Air", 51)
                        .in("Room")
                        .help("How much high frequency energy the walls keep at each reflection.");
    Param kickTune =
        semitones("Kick Tune", -7, 9, 0)
            .in("Kick")
            .help("Tension of the batter and resonant heads, heard from the next stroke.");
    Param kickRing =
        percent("Kick Ring", 100, 25, 210)
            .in("Kick")
            .help("Kick sustain. Turn down for the effect of a pillow against the head.");
    Param beater =
        percent("Beater", 52).in("Kick").help("From soft felt to a hard face, for both beaters.");
    Param snareTune =
        semitones("Snare Tune", -7, 9, 0)
            .in("Snare")
            .help("Tune the two snares and their hoops together, starting at the next stroke.");
    Param snareRing = percent("Snare Ring", 100, 25, 210)
                          .in("Snare")
                          .help("Ring of both snare heads and the length of the rattle.");
    Param wires =
        percent("Wires", 86)
            .in("Snare")
            .help("How firmly the wires bear on the bottom head. Zero throws the strainer off.");
    Param wireTension =
        percent("Wire Tension", 51)
            .in("Snare")
            .activeAbove(wires, 0)
            .help("Loose wires splash and chatter. Tight wires give a shorter, brighter snap.");
    Param rim = percent("Rim", 11).in("Snare").help(
        "Blend a stroke on the hoop into the impact of the tip.");
    Param sympathy =
        percent("Sympathy", 14)
            .in("Snare")
            .activeAbove(wires, 0)
            .help("Let the kick and toms set the snare wires moving on the snare channel.");
    Param tomTune = semitones("Tom Tune", -7, 9, 0)
                        .in("Toms")
                        .help("Raise or lower all four toms on the next strokes.");
    Param tomRing = percent("Tom Ring", 100, 21, 190)
                        .in("Toms")
                        .help("Shorten the toms with damping or let the lower head sing.");
    Param tomPosition =
        percent("Position", 33)
            .in("Toms")
            .help("Move the stick from the middle of the head out towards the rim.");
    Param pedal =
        percent("Pedal", 48)
            .in("Hat")
            .help("Opening of the pedal hat while it rings. Map a controller here for footwork.");
    Param hatTune = semitones("Hat Tune", -5, 6, 0)
                        .in("Hat")
                        .help("Shift the resonating modes of both plates on the next stroke.");
    Param hatRing = percent("Hat Ring", 100, 28, 175)
                        .in("Hat")
                        .help("How long the plates shimmer between strokes and pedal movements.");
    Param bronzeTune = semitones("Bronze Tune", -5, 5, 0)
                           .in("Bronze")
                           .help("Tune the cymbal modes and bells at the next stroke.");
    Param wash = percent("Wash", 100, 22, 177)
                     .in("Bronze")
                     .help("Sustain of the rides, crashes and effects cymbals.");
    Param sheen = decibels("Sheen", -15, 6, 0)
                      .in("Bronze")
                      .help("Level of the shimmering upper modes, including the hat.");
    Param motion =
        percent("Motion", 62)
            .in("Bronze")
            .help("How much the plates rock and bend, moving the modes and the metallic wash.");
    Param mainLeft = decibels("Main Left", -96, 6, -96)
                         .in("Meters")
                         .meter()
                         .help("Peak level of the left side of the main mix.");
    Param mainRight = decibels("Main Right", -96, 6, -96)
                          .in("Meters")
                          .meter()
                          .help("Peak level of the right side of the main mix.");
    Param reduction = decibels("Reduction", -36, 0, 0)
                          .in("Meters")
                          .meter()
                          .help("Gain reduction of the parallel blend before make-up gain.");

#include "channels.h"
#include "keys.h"
#include "patches.h"

    Array<int, 19> kChannel = {0, 1, 1, 2, 2, 2, 2, 1, 6, 3, 4, 4, 5, 5, 5, 6, 6, 5, 5};
    Array<double, 19> kSeat = {0,      -0.047, 0.035,  0.33,   0.15,  -0.089, -0.32,
                               -0.071, -0.031, -0.159, 0.017,  0.011, -0.22,  0.093,
                               0.121,  0.071,  -0.23,  -0.145, 0.183};
    Array<double, 19> kForce = {0.347, 0.52,  0.405, 0.33,  0.33,  0.32,  0.322, 0.173, 0.16, 0.25,
                                0.291, 0.235, 0.227, 0.249, 0.272, 0.248, 0.2,   0.191, 0.156};

    Array<Shell, 9> drum;
    Array<Wires, 2> strainer;
    Array<Plate, 10> metal;
    HatTip hatTip;
    Array<Pair, 8> mic;
    Studio room;
    Bus sum;
    Array<Random, 19> hand;
    Array<double, 19> pulse;
    SharedArray<float, 19> impact;
    SharedArray<float, 8> levels;
    Array<int, 32> touch;
    Array<int, 10> owner;
    Array<double, 32> pressure;
    bool first = true;
    int tailSeconds = 0;
    double release = 0.0;
    double switchRate = 0.0;

    void prepare() {
        const double rate = sampleRate();
        for (int i = 0; i < 32; ++i) touch[i] = -1;
        for (int i = 0; i < 10; ++i) owner[i] = -1;
        for (int i = 0; i < 19; ++i) hand[i].seed(49757 + 1373 * i);
        for (int i = 0; i < 9; ++i) drum[i].prepare(rate, i);
        for (int i = 0; i < 2; ++i) strainer[i].prepare(rate, i);
        for (int i = 0; i < 10; ++i) metal[i].prepare(rate, i);
        for (int i = 0; i < 8; ++i) mic[i].prepare(rate, i);
        hatTip.prepare(rate);
        room.prepare(rate);
        sum.prepare(rate);
        release = loss(143.0, rate);
        switchRate = 1.0 - loss(4.5, rate);
        reportTail();
    }

    void reportTail() {
        // Automation can shorten future strokes while an earlier one
        // is still moving. Include its remaining flight and the room.
        const double rate = sampleRate();
        double time = max(5.2, 6.0 * tomRing);
        time = max(time, 14.0 * max(hatRing.value(), wash.value()));
        for (const Shell& h : drum) time = max(time, h.left / rate);
        for (const Plate& p : metal) time = max(time, p.left / rate);
        const int seconds = ceilToInt(time + 0.05 + roomDecay * 0.0015);
        if (seconds != tailSeconds) {
            setTail(ceilToInt(seconds * rate));
            tailSeconds = seconds;
        }
    }

    void update() {
        reportTail();
        bool solo = false;
        for (int i = 0; i < 7; ++i) {
            if (channelMonitor(i).index() == 1) solo = true;
        }
        for (int i = 0; i < 8; ++i) {
            const int monitor = channelMonitor(i).index();
            const bool on = monitor != 2 && (i == 7 || !solo || monitor == 1);
            const bool listen = i == 7 || roomMonitor.index() != 1;
            mic[i].set(on, listen, channelOut(i).index(), first);
        }
        room.tune(roomDecay, roomAir, first);
        if (metal[0].follows) metal[0].pedal(pedal);
        if (wires <= 0.0) {
            for (Wires& bed : strainer) bed.lift();
        }
    }

    void stopGroup(int art, double force) {
        for (int i = 1; i < 10; ++i) {
            const int gesture = i <= 2 ? 21 : ((i == 6 || i == 7) ? 23 : 22);
            if (art == gesture) metal[i].catchEdge(force);
        }
    }

    void skin(Stroke& hit, int art, int piece) {
        const double contact = (art == 27 || art == 29) ? 0.0 : wires.value();
        const bool hoop = art == 19 || art == 20;
        const double v = hit.velocity;
        if (piece == 0) {
            hit.pitch = exp2(kickTune / 12.0);
            hit.length = kickRing;
            hit.hardness = beater;
        } else if (piece <= 2 || piece == 7) {
            hit.pitch = exp2(snareTune / 12.0);
            hit.length = snareRing;
            if (hoop) hit.level *= 0.81;
            if (piece == 1 || piece == 2) hit.level *= lerp(0.56, 1.07, contact);
            if (piece <= 2) {
                // Ghost strokes mostly excite the wires. At medium force
                // the head takes over before the bed starts to slap again.
                const double brush = exp(-square((v - 0.23) / 0.235));
                const double rebound = exp(-square((v - 0.69) / 0.18));
                const double buzz =
                    (piece == 1 ? 0.027 + 0.034 * brush + 0.007 * rebound : 0.056 + 0.051 * brush) *
                    contact;
                const double decay =
                    piece == 1 ? 41.0 + 7.9 * square(v) + 11.5 * brush : 52.0 + 4.2 * brush;
                const double duration = decay * (1.54 - wireTension);
                if (contact <= 0.0) strainer[piece - 1].lift();
                strainer[piece - 1].shake(hit.level * buzz, duration * sqrt(hit.length),
                                          wireTension, v);
            } else
                strainer[0].shake(0.033 * hit.level * contact, 52.0, wireTension, v);
        } else if (piece < 7) {
            hit.pitch = exp2(tomTune / 12.0);
            hit.length = tomRing;
            hit.place += 1.21 * (tomPosition - 0.33);
        } else {
            hit.pitch = exp2(bronzeTune / 12.0);
            hit.place *= 0.75;
        }
        if ((piece == 0 || (piece >= 3 && piece <= 6)) &&
            channelMonitor(kChannel[piece]).index() != 2) {
            const double resonance = hit.level * contact * sympathy * (piece == 0 ? 0.012 : 0.019);
            strainer[0].shake(resonance, 57.0, wireTension, v, piece == 0 ? 0.054 : 0.29);
        }
        drum[piece].strike(hit, art == 36, contact, hoop ? 0.97 : rim.value());
    }

    void startVoice(int v) {
        const int art = articulation(voiceKey(v));
        const int piece = bodyOf(art);
        touch[v] = -1;
        pressure[v] = 0.0;
        if (piece == -2) return;
        const double speed = voiceVelocity(v);
        if (speed <= 0.0) return;
        if (piece == -1) {
            stopGroup(art, speed);
            return;
        }
        Random& r = hand[piece];
        const double spread = variation;
        const double force = r.bipolar();
        Stroke hit;
        hit.scatter = spread;
        hit.place = 0.65 * spread * r.bipolar();
        const bool ghost = art == 25 || art == 28;
        hit.velocity = speed * (ghost ? 0.35 : 1.0);
        const double strength = pow(speed, 2.03 * dynamics) * (ghost ? 0.25 : 1.0);
        hit.level = kForce[piece] * strength * (1.0 + 0.085 * spread * force);
        hit.hardness = clamp(stick + 0.16 * hit.place, 0.0, 1.0);
        pulse[piece] = min(1.0, hit.velocity + 0.27 * pulse[piece]);
        if (piece < 9) {
            skin(hit, art, piece);
            return;
        }
        const int plate = piece - 9;
        if (art == 54) hit.level *= 0.83;
        const double closed = 1.012 + 0.195 * speed;
        if (art == 42) hit.level *= closed;
        if (art == 44) hit.level *= 2.37 + 0.49 * (1.0 - speed);
        if (art == 46 || art == 26) {
            const double open = art == 46 ? 1.0 : pedal.value();
            // Reach exactly the fixed open and closed strokes at the
            // controller stops, with no change of key or timbre.
            const double contact = speed * square(speed) * (1.0 - speed);
            const double loose = (0.773 - 0.284 * square(open)) * (1.0 + open * contact);
            // Lifting a fraction takes away most of the second plate's
            // weight before there is enough room for it to swing freely.
            const double weight = square(max(0.0, 1.0 - 3.97 * open));
            hit.level *= lerp(loose, closed, weight);
        }
        if (art == 24) hit.level *= 0.62;
        if (art == 31) hit.level *= 1.047;
        if (art == 53) hit.level *= 0.921;
        if (art == 30) hit.level *= 1.034;
        if (art == 59) hit.level *= 1.227;
        hit.pitch = exp2((plate == 0 ? hatTune.value() : bronzeTune.value()) / 12.0);
        hit.length = plate == 0 ? hatRing.value() : wash.value();
        if (plate == 0 && art != 24 && art != 44) {
            hatTip.strike(hit, sheen.gain(), art == 54);
            if (art == 54) return;
        }
        metal[plate].strike(hit, art, pedal, sheen.gain(), motion * 1.43);
        touch[v] = plate;
        owner[plate] = v;
    }

    // Keys release the player's hand. The plate keeps moving. Only pressure
    // on its newest held stroke can catch it, never an older overlapping note.
    void releaseVoice(int v) { touch[v] = -1; }

    void stopVoice(int v) {
        const int plate = touch[v];
        if (plate >= 0 && owner[plate] == v) metal[plate].catchEdge(1.0);
        touch[v] = -1;
    }

    void checkHands() {
        for (int v = 0; v < voiceCount(); ++v) {
            if (!voicePlaying(v)) continue;
            const int plate = touch[v];
            if (plate < 0 || owner[plate] != v || metal[plate].left <= 0) {
                voiceFinished(v);
                continue;
            }
            const double push = voicePressure(v);
            if (push > pressure[v] && push > 0.18) metal[plate].catchEdge(push);
            pressure[v] = push;
        }
    }

    void playHeads(Array<Stereo, 8>& tracks) {
        for (int i = 0; i < 9; ++i) {
            Shell& h = drum[i];
            if (h.left <= 0) continue;
            const double sound = h.step();
            tracks[kChannel[i]].spot(sound, h.side, kSeat[i]);
        }
        for (int i = 0; i < 2; ++i) {
            Wires& w = strainer[i];
            if (w.left <= 0) continue;
            const Shell& snare = drum[i + 1];
            const double wire =
                w.step(snare.mode[0].v - snare.front[0].v, snare.mode[1].v - snare.front[1].v);
            tracks[1].spot(wire, w.pickup, kSeat[i + 1]);
        }
    }

    void process(Block& io) {
        first = false;
        checkHands();
        for (int i = 0; i < io.frames; ++i) {
            Array<Stereo, 8> track;
            playHeads(track);
            hatTip.step(track[3], kSeat[9]);
            for (int p = 0; p < 10; ++p) {
                if (metal[p].left > 0) metal[p].step(track[kChannel[p + 9]], kSeat[p + 9]);
            }
            Stereo mix;
            const double stereo = width.at(i), space = overheads.at(i);
            for (int s = 0; s < 8; ++s) {
                Stereo& y = track[s];
                Pair& pair = mic[s];
                if (s == 7) {
                    room.space(y);
                    const double mid = (y.l + y.r) * 0.5;
                    const double side = (y.l - y.r) * 0.5 * stereo;
                    y.l = mid + side;
                    y.r = mid - side;
                } else
                    pair.capture(y, space, stereo);
                pair.place(y, channelLevel(s).at(i), channelPan(s).at(i), switchRate, sum.fall);
                if (s < 7) {
                    const double db = channelSend(s).at(i);
                    const double send = db <= -71.9999 ? 0.0 : dbToGain(db);
                    track[7].l += send * pair.source.l;
                    track[7].r += send * pair.source.r;
                }
                io.output(s, 0)[i] = y.l * pair.stem;
                io.output(s, 1)[i] = y.r * pair.stem;
                mix.l += y.l * pair.fold;
                mix.r += y.r * pair.fold;
            }
            sum.printMix(mix, glue.at(i), output.at(i));
            io[0][i] = mix.l;
            io[1][i] = mix.r;
        }
        const double fade = pow(release, io.frames);
        for (int i = 0; i < 19; ++i) {
            pulse[i] *= fade;
            impact[i] = static_cast<float>(pulse[i]);
        }
        for (int s = 0; s < 8; ++s) levels[s] = static_cast<float>(mic[s].peak);
        mainLeft.set(max(-96.0, gainToDb(sum.peakL)));
        mainRight.set(max(-96.0, gainToDb(sum.peakR)));
        reduction.set(max(-36.0, gainToDb(sum.reduction)));
    }
#include "editor.h"
};
