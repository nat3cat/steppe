// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/chamber.h"
#include "../../common/script/controller.h"
#include "../../common/script/hash.h"
#include "../../common/script/keyboard.h"
#include "../../common/script/note_name.h"

#include "gallery.h"
#include "pipes.h"

#include "chest.h"

#include "facade.h"

struct Grove : Instrument {
    static constexpr Info info = {
        .name = "Grove",
        .id = "com.suppleaudio.grove",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "A pipe organ with a divided windchest, seventeen drawstops, "
            "a pedalboard and three temperaments.",
        .features = {"com.suppleaudio:pipe-organ", "synthesizer", "stereo"},
        .channels = {2, 1},
        .voices = kNotes};

    Param route = choice("Division", {"Manual", "Split", "Channel 2", "Pedal"}, 0)
                      .keys({"manual", "split", "channel_2", "pedal"})
                      .in("Console")
                      .help(
                          "Send notes to the manual, divide by key or MIDI channel, or play pedals "
                          "only. Held notes stay where they began.");
    Param split = integer("Last Pedal Key", 24, 96, 47)
                      .in("Console")
                      .activeWhen(route, {"split"})
                      .help("The highest MIDI key that plays the pedal stops in Split mode.");
    Param swell = percent("Swell", 100)
                      .smoothed(30)
                      .modulated()
                      .in("Console")
                      .help("Open the shutters. Closing them softens upper frequencies first.");
    Param touch =
        percent("Touch", 12)
            .in("Console")
            .help("How strongly velocity sets level. Zero gives equal force to every key.");
    Param balance = decibels("Pedal Level", -24, 12, -1)
                        .smoothed(30)
                        .in("Console")
                        .activeUnless(route, {"manual"})
                        .help("Adjust the pedalboard relative to the manual.");
    Param gedackt =
        percent("Gedackt 8", 100)
            .in("Manual")
            .activeUnless(route, {"pedal"})
            .help("A stopped wooden flute at written pitch. Pull for a hollow, quiet voice.");
    Param celeste = percent("Celeste 8", 0)
                        .in("Manual")
                        .activeUnless(route, {"pedal"})
                        .help(
                            "A narrow rank tuned a few cents sharp. Pair it with Gedackt or "
                            "Principal for slow beats.");
    Param principal =
        percent("Principal 8", 0)
            .in("Manual")
            .activeUnless(route, {"pedal"})
            .help("A full open pipe at written pitch. The foundation of the principal chorus.");
    Param octave = percent("Octave 4", 0)
                       .in("Manual")
                       .activeUnless(route, {"pedal"})
                       .help("Open pipes an octave above the key.");
    Param nazard =
        percent("Nazard 2 2/3", 0)
            .in("Manual")
            .activeUnless(route, {"pedal"})
            .help("One octave and a pure fifth above the key. Mix with a flute for a nasal solo.");
    Param fifteenth = percent("Fifteenth 2", 0)
                          .in("Manual")
                          .activeUnless(route, {"pedal"})
                          .help("Two octaves up. Draw a bright top over the manual chorus.");
    Param mixture =
        percent("Mixture II", 0)
            .in("Manual")
            .activeUnless(route, {"pedal"})
            .help("A pair of small pipes at six and eight times the written frequency.");
    Param bassoon =
        percent("Bassoon 16", 0)
            .in("Manual")
            .activeUnless(route, {"pedal"})
            .help("A dark reed an octave below the key. Bring out the low half harmonics.");
    Param trumpet = percent("Trumpet 8", 0)
                        .in("Manual")
                        .activeUnless(route, {"pedal"})
                        .help("A beating tongue and flared resonator at written pitch.");
    Param subbass = percent("Subbass 16", 0)
                        .in("Pedal")
                        .activeUnless(route, {"manual"})
                        .help("A stopped pedal bass one octave below the key.");
    Param bourdon = percent("Bourdon 8", 100)
                        .in("Pedal")
                        .activeUnless(route, {"manual"})
                        .help("The lower flute of the quiet pedal pair, at written pitch.");
    Param flute = percent("Flute 4", 100)
                      .in("Pedal")
                      .activeUnless(route, {"manual"})
                      .help("The upper flute of the quiet pedal pair, one octave up.");
    Param diapason = percent("Diapason 8", 0)
                         .in("Pedal")
                         .activeUnless(route, {"manual"})
                         .help("An open pedal pipe at written pitch.");
    Param choral = percent("Choral IV", 0)
                       .in("Pedal")
                       .activeUnless(route, {"manual"})
                       .help(
                           "Pedal chorus with four ranks at the octave, double octave, fifth above "
                           "it and triple octave.");
    Param posaune = percent("Posaune 16", 0)
                        .in("Pedal")
                        .activeUnless(route, {"manual"})
                        .help("A broad brass pedal reed, an octave below.");
    Param clarion = percent("Pedal Reed 8", 0)
                        .in("Pedal")
                        .activeUnless(route, {"manual"})
                        .help("The pedalboard's brighter reed at written pitch.");

    Param bombarde =
        percent("Bombarde 32", 0)
            .in("Pedal")
            .activeUnless(route, {"manual"})
            .help("The longest reed. Its upper modes give pitch to the lowest pedal notes.");
    Param pitch = cents("Fine", -50, 50, 0)
                      .modulated()
                      .in("Tuning")
                      .help("Shift both divisions in cents relative to concert A.");
    Param accord = choice("Temperament", {"Equal", "Pure fifths", "Meantone"}, 0)
                       .in("Tuning")
                       .help(
                           "Twelve equal semitones, pure fifths, or quarter-comma meantone with "
                           "pure major thirds.");
    Param root = choice("Home",
                        {"C", "C sharp", "D", "E flat", "E", "F", "F sharp", "G", "A flat", "A",
                         "B flat", "B"},
                        0)
                     .activeUnless(accord, {"equal"})
                     .in("Tuning")
                     .help("Note that anchors the chain of fifths in the unequal temperaments.");
    Param scatter = percent("Spread", 82, 0, 200)
                        .in("Tuning")
                        .help(
                            "Scale the pitch differences and drift of the individual pipes. Zero "
                            "tunes the Celeste to unison.");
    Param speech =
        percent("Speech", 100, 25, 230)
            .in("Wind")
            .help("Scale each pipe's time to speak. The largest pipes still take longest.");
    Param bloom =
        percent("Wind", 62)
            .modulated()
            .smoothed(30)
            .in("Wind")
            .help("Let a chord lower the wind pressure and hear it recover when the keys lift.");
    Param chiff = percent("Chiff", 70, 0, 200)
                      .modulated()
                      .smoothed(15)
                      .in("Wind")
                      .help("Air turbulence at the mouth as each pipe starts and while it speaks.");
    Param action = percent("Mechanics", 40, 0, 160)
                       .smoothed(15)
                       .in("Wind")
                       .help("Attack, valve return and the distant blower.");
    Param trem = percent("Tremulant", 0)
                     .modulated()
                     .smoothed(15)
                     .in("Wind")
                     .help(
                         "Pulse the air supply for both divisions. Pressure moves pitch and level "
                         "together.");
    Param rate = frequency("Speed", 1.5, 9, 5.8)
                     .smoothed(20)
                     .activeAbove(trem, 0)
                     .in("Wind")
                     .help("Pulses of the tremulant per second.");
    Param width = percent("Width", 84, 0, 150)
                      .smoothed(20)
                      .in("Space")
                      .help(
                          "Spread pipes across the two sides of the chest. Zero brings the "
                          "microphones together.");
    Param distance = percent("Room", 68)
                         .smoothed(20)
                         .in("Space")
                         .help("Level of the reflections and the return from the gallery.");
    Param output = decibels("Output", -48, 12, -5)
                       .modulated()
                       .smoothed(20)
                       .help("Level leaving the instrument.");

    const Param& drawstop(int id) const {
        if (id == 0) return gedackt;
        if (id == 1) return celeste;
        if (id == 2) return principal;
        if (id == 3) return octave;
        if (id == 4) return nazard;
        if (id == 5) return fifteenth;
        if (id == 6) return mixture;
        if (id == 7) return bassoon;
        if (id == 8) return trumpet;
        if (id == 9) return subbass;
        if (id == 10) return bourdon;
        if (id == 11) return flute;
        if (id == 12) return diapason;
        if (id == 13) return choral;
        if (id == 14) return posaune;
        if (id == 15) return clarion;
        return bombarde;
    }

    void factoryPatches(Patches& p) {
        p.add("Third manual • Stopped flute");
        p.add("Third manual • Full chorus")
            .set(gedackt, 0)
            .set(principal, 100)
            .set(octave, 100)
            .set(nazard, 100)
            .set(fifteenth, 100)
            .set(mixture, 100)
            .set(trumpet, 100)
            .set(bassoon, 100);
        p.add("Pedal • Quiet pair").set(route, "pedal").set(balance, 0);
        p.add("Pedal • Full chorus")
            .set(route, "pedal")
            .set(balance, 0)
            .set(bourdon, 0)
            .set(flute, 0)
            .set(subbass, 100)
            .set(diapason, 100)
            .set(choral, 100)
            .set(posaune, 100)
            .set(clarion, 100)
            .set(bombarde, 100);
        p.add("Vespers • Deep reed")
            .set(route, "split")
            .set(split, 48)
            .set(bombarde, 89)
            .set(flute, 0)
            .set(bourdon, 51)
            .set(subbass, 70)
            .set(octave, 43)
            .set(distance, 78);
        p.add("Chorale • Left hand pedals")
            .set(route, "split")
            .set(split, 52)
            .set(gedackt, 48)
            .set(principal, 92)
            .set(octave, 65)
            .set(fifteenth, 36)
            .set(bourdon, 70)
            .set(flute, 41)
            .set(subbass, 88)
            .set(choral, 30)
            .set(distance, 80);
        p.add("Vox • Slowly beating")
            .set(celeste, 84)
            .set(trem, 16)
            .set(rate, 4.6)
            .set(distance, 65)
            .set(scatter, 126);
        p.add("Cornet • Singing fifth")
            .set(nazard, 88)
            .set(octave, 46)
            .set(fifteenth, 35)
            .set(trem, 34)
            .set(distance, 72)
            .set(chiff, 84);
        p.add("Tiento • Meantone")
            .set(accord, 2)
            .set(scatter, 21)
            .set(gedackt, 12)
            .set(principal, 86)
            .set(octave, 87)
            .set(fifteenth, 64)
            .set(mixture, 16)
            .set(distance, 34);
        p.add("Fanfare • Antiphonal")
            .set(route, "channel_2")
            .set(principal, 70)
            .set(octave, 90)
            .set(gedackt, 0)
            .set(trumpet, 100)
            .set(mixture, 80)
            .set(posaune, 89)
            .set(diapason, 72)
            .set(bourdon, 0)
            .set(flute, 0)
            .set(width, 135);
        p.add("Procession • Low reeds")
            .set(bassoon, 96)
            .set(trumpet, 35)
            .set(gedackt, 30)
            .set(bloom, 100)
            .set(action, 85)
            .set(speech, 126)
            .set(trem, 21)
            .set(rate, 3.2);
        p.add("Drift • High gallery")
            .set(gedackt, 56)
            .set(celeste, 94)
            .set(mixture, 75)
            .set(speech, 174)
            .set(distance, 92)
            .set(width, 122)
            .set(scatter, 163)
            .set(trem, 51)
            .set(rate, 1.85);
        p.add("Shutters • Open on the wheel")
            .set(gedackt, 36)
            .set(principal, 84)
            .set(octave, 60)
            .set(nazard, 38)
            .set(celeste, 47)
            .set(swell, 13)
            .set(rate, 4.35)
            .route("modwheel>swell", 87)
            .route("aftertouch>trem", 39);
        p.add("Doors • Practice room")
            .set(principal, 80)
            .set(gedackt, 30)
            .set(distance, 8)
            .set(bloom, 18)
            .set(speech, 63)
            .set(action, 95);
    }

    Array<Key, kNotes> keys;
    Array<double, kStops> stops;
    Array<int, kNotes> playing;
    SharedArray<int, kNotes> lights;
    SharedArray<float, kNotes> lift;
    Shared<double> manometer, outL, outR;
    Gallery room;
    Supply wind;
    Scale voicing;
    double demand = 0.0, motor = 0.0, tailL = 0.0, tailR = 0.0, drop = 0.0;
    double motorPole = 0.0, louver = 0.0, louverL = 0.0, louverR = 0.0;
    double peakL = 0.0, peakR = 0.0, releaseRate = 0.0;
    int seed = 0;
    Random air;

    Controller reservoir, breathing, shutterPedal, pulsation, tuning, trim;
    void prepare() {
        const double sr = sampleRate();
        reservoir.prepare(sr);
        breathing.prepare(sr);
        shutterPedal.prepare(sr);
        pulsation.prepare(sr);
        tuning.prepare(sr);
        trim.prepare(sr);
        wind.prepare(sr);
        room.prepare(sr);
        drop = exp(-1.0 / (.0016 * sr));
        motorPole = 1.0 - exp(-twoPi * 380.0 / sr);
        louver = 1.0 - exp(-twoPi * 730.0 / sr);
        releaseRate = exp(-1.0 / (.21 * sr));
        air.seed(8531);
        setTail(roundToInt(5.0 * sr));
        setSettling(-1);  // the wind is never the same again
    }
    void update() {
        for (int j = 0; j < kStops; ++j) stops[j] = drawstop(j).value();
    }
    void startVoice(int v) {
        const int mode = route.index();
        const int key = voiceKey(v);
        const bool feet =
            mode == 3 || (mode == 2 && voiceChannel(v) == 1) || (mode == 1 && key <= split.index());
        seed = (seed + 3191) & 65535;
        keys[v].start(key, feet, voiceVelocity(v), touch, sampleRate(), seed, voicing);
        lights[v] = key + (feet ? 128 : 0);
    }
    void releaseVoice(int v) { keys[v].lift(); }
    void stopVoice(int v) {
        tailL += keys[v].left;
        tailR += keys[v].right;
    }

    void process(Block& io) {
        const double sr = sampleRate();
        int count = 0;
        for (int j = 0; j < kNotes; ++j) {
            lift[j] = 0.0;
            if (voicePlaying(j)) {
                playing[count++] = j;
                keys[j].velocityGain = voiceVolume(j) * (1.0 + .25 * voicePressure(j));
                keys[j].placement = 2.0 * voicePan(j) - 1.0;
            }
        }
        const double pace = 1.0 / speech;
        for (int i = 0; i < io.frames; ++i) {
            const double windDepth = reservoir.move(bloom.routed(i));
            const double breathNoise = breathing.move(chiff.routed(i));
            const double fine = tuning.move(pitch.routed(i));
            wind.pump(demand, windDepth, rate.at(i), pulsation.move(trem.routed(i)));
            double l = tailL, r = tailR;
            tailL *= drop;
            tailR *= drop;
            demand = 0.0;
            const double head = wind.head + wind.trem;
            const double stretch = width.at(i);
            const double lower = dbToGain(balance.at(i));
            for (int j = 0; j < count; ++j) {
                const int v = playing[j];
                if (v < 0) continue;
                auto& note = keys[v];
                if (note.tick == 0) {
                    if (!note.held && note.peak < .000001) {
                        voiceFinished(v);
                        playing[j] = -1;
                        continue;
                    }
                    const double correction = fine + fifths(note.key, root.index(), accord.index());
                    const double hz = mtof(voicePitch(v, i) + .01 * correction);
                    const double bend = 92.0 * (head - 1.0) + 2.3 * wind.wander * windDepth;
                    note.tune(hz, bend, scatter, sr, stops);
                }
                note.tick = (note.tick + 1) & (kTick - 1);
                note.speak(stops, breathNoise, pace, action.at(i), stretch, lower);
                l += note.left;
                r += note.right;
                demand += note.load;
            }
            const double pressure = head * head;
            const double noise = air.bipolar();
            motor += motorPole * (noise - motor);
            const double blower = action.at(i) * wind.breeze * (motor * .084 + noise * .006);
            l = l * pressure + blower;
            r = r * pressure + blower;
            const double shutters = shutterPedal.move(swell.routed(i));
            louverL += louver * (l - louverL);
            louverR += louver * (r - louverR);
            room.listen(lerp(louverL, l, shutters * shutters),
                        lerp(louverR, r, shutters * shutters), distance.at(i), stretch);
            const double amp =
                .131 * (.21 + .79 * shutters) * dbToGain(trim.move(output.routed(i)));
            const double a = amp * room.left, b = amp * room.right;
            if (io.channels == 2) {
                io[0][i] = a;
                io[1][i] = b;
            } else
                io[0][i] = .5 * (a + b);
            peakL = max(peakL * releaseRate, abs(a));
            peakR = max(peakR * releaseRate, abs(b));
        }
        manometer.set(wind.head + wind.trem);
        outL.set(gainToDb(peakL));
        outR.set(gainToDb(peakR));
        for (int j = 0; j < count; ++j) {
            const int v = playing[j];
            if (v >= 0) lift[v] = static_cast<float>(keys[v].peak);
        }
    }
#include "console.h"
};
