// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/gain_cache.h"
#include "../../common/script/hash.h"
#include "../../common/script/keyboard.h"
#include "../../common/script/paint.h"
#include "../../common/script/ramp.h"
#include "action.h"
#include "cabinet.h"
#include "console.h"
#include "hardware.h"
#include "key.h"
#include "manual.h"

struct Firefly : Instrument {
    static constexpr Info info = {
        .name = "Firefly",
        .id = "com.suppleaudio.firefly",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Three vintage electric pianos with tremolo. Choose struck reed, plucked reed or "
            "electric grand.",
        .features = {"com.suppleaudio:electric-piano", "synthesizer", "stereo"},
        .channels = {2, 1},
        .voices = kPoly,
    };

    Param mechanism =
        choice("Mechanism", {"Struck Reed", "Plucked Reed", "Electric Grand"}, 0)
            .keys({"hammer", "pluck", "grand"})
            .in("Keyboard")
            .help("Choose a struck reed, pad and coil, or strings on a pressure bridge.");
    Param touch =
        percent("Touch", 50)
            .in("Keyboard")
            .help("Turn up for a heavier action that takes a firmer stroke to play loudly.");
    Param pickup = percent("Pickup", 50)
                       .in("Keyboard")
                       .help("Bring out the growl of a reed or the hammer attack at the bridge.");
    Param wear =
        percent("Wear", 28)
            .in("Keyboard")
            .help("Vary tuning, pickup alignment, string unisons and loss from key to key.");
    Param ring = percent("Ring", 100, 35, 220)
                     .in("Keyboard")
                     .help("Scale the free decay of each new note before the damper touches it.");
    Param release =
        milliseconds("Release", 38, 650, 130)
            .in("Keyboard")
            .help("Set how quickly the pad or felt stops a note after key or pedal lift.");
    Param action =
        percent("Action", 33)
            .in("Keyboard")
            .help("Blend in the sound of the mechanism moving and settling back onto the note.");
    Param pedal = toggle("Pedal", false)
                      .in("Keyboard")
                      .help("Hold the dampers clear in addition to the MIDI sustain pedal.");
    Param drive =
        decibels("Drive", 0, 27, 0)
            .smoothed(20)
            .in("Amplifier")
            .help("Push the biased input transistor into compression and asymmetric breakup.");
    Param tone =
        decibels("Tone", -12, 12, 0)
            .smoothed(20)
            .in("Amplifier")
            .help("Tilt the sound around 710 Hz before the input stage, from round to bright.");
    Param tremolo = percent("Tremolo", 0)
                        .smoothed(20)
                        .in("Amplifier")
                        .help("Set the depth of the light-controlled gain swing.");
    Param rate = frequency("Speed", 0.4, 12, 5.3)
                     .smoothed(20)
                     .in("Amplifier")
                     .activeAbove(tremolo, 0)
                     .help("Set the speed of the tremolo lamp.");
    Param width = percent("Width", 24)
                      .smoothed(20)
                      .in("Amplifier")
                      .help("Spread the keys and turn tremolo from a pulse to a stereo sweep.");
    Param volume = decibels("Volume", -48, 9, 0)
                       .smoothed(20)
                       .in("Amplifier")
                       .help("Set the level after the preamp and tremolo.");
    Param peak = decibels("Output Peak", -90, 12, -90)
                     .meter()
                     .in("Amplifier")
                     .help("Read the higher output peak of the two channels.");

    void factoryPatches(Patches& p) {
        p.add("Charged Reed").set(mechanism, "hammer");
        p.add("Velvet Pickup").set(mechanism, "pluck");
        p.add("Touring Grand").set(mechanism, "grand");
        p.add("Front Row")
            .set(pickup, 76)
            .set(touch, 37)
            .set(drive, 12)
            .set(tone, 2.5)
            .set(release, 95)
            .set(volume, -3);
        p.add("Slow Burn")
            .set(drive, 8)
            .set(pickup, 41)
            .set(ring, 124)
            .set(tremolo, 55)
            .set(rate, 3.4)
            .set(width, 8)
            .set(tone, -2);
        p.add("Felt and Foil")
            .set(pickup, 25)
            .set(wear, 64)
            .set(action, 62)
            .set(tone, -3)
            .set(drive, 4)
            .set(tremolo, 27)
            .set(rate, 5.8)
            .set(width, 45);
        p.add("Night Ferry")
            .set(mechanism, "pluck")
            .set(pickup, 29)
            .set(action, 17)
            .set(ring, 166)
            .set(release, 320)
            .set(width, 83)
            .set(tremolo, 46)
            .set(rate, 2.6);
        p.add("Under the Thumb")
            .set(mechanism, "pluck")
            .set(touch, 32)
            .set(action, 53)
            .set(ring, 54)
            .set(release, 68)
            .set(pickup, 73)
            .set(tone, 4.5)
            .set(drive, 7)
            .set(volume, -2);
        p.add("Corner Booth")
            .set(mechanism, "pluck")
            .set(wear, 72)
            .set(drive, 16)
            .set(tremolo, 18)
            .set(rate, 6.1)
            .set(tone, -1.5)
            .set(volume, -3);
        p.add("Chrome Hammers")
            .set(mechanism, "grand")
            .set(touch, 40)
            .set(pickup, 79)
            .set(width, 66)
            .set(tone, 3)
            .set(action, 44)
            .set(volume, -2);
        p.add("Silk Wires")
            .set(mechanism, "grand")
            .set(pickup, 26)
            .set(ring, 145)
            .set(action, 18)
            .set(release, 240)
            .set(wear, 18)
            .set(tone, -2.5);
        p.add("The Ballroom")
            .set(mechanism, "grand")
            .set(wear, 85)
            .set(action, 65)
            .set(pickup, 60)
            .set(drive, 9)
            .set(width, 47)
            .set(tremolo, 31)
            .set(rate, 4.2);
    }

    Array<Key, kPoly> notes;
    Array<Rail, 3> rails;
    Amplifier left;
    Amplifier right;
    GainCache levelGain;
    GainCache bodyGain;
    GainCache edgeGain;
    GainCache inputGain;
    GainCache compensation;
    Random strokes;
    double dt = 0.0;
    int cursor = 0;
    double decay = 0.0;
    double slew = 0.0;
    double relaxation = 0.0;
    double lampRate = 0.0;
    double envelope = 0.0;
    double phase = 0.0;
    double photoL = 0.0;
    double photoR = 0.0;
    Shared<double> lightL;
    Shared<double> lightR;
    SharedArray<int, kPoly> sounding;
    SharedArray<double, kPoly> motion;

    void prepare() {
        dt = 1.0 / sampleRate();
        strokes.seed(8479);
        for (int k = 0; k < 3; ++k) rails[k].prepare(k, maxBlockSize());
        left.prepare();
        right.prepare();
        decay = exp(-dt / 0.31);
        slew = 1.0 - exp(-dt / 0.0022);
        relaxation = exp(-16.0 * dt / 0.57);
        lampRate = 1.0 - exp(-dt / 0.006);
    }

    void update() {
        setTail(pedal.on() ? -1 : ceilToInt(sampleRate() * (0.42 + 0.0035 * release)));
        for (int v = 0; v < kPoly; ++v) {
            if (!voicePlaying(v)) continue;
            Key& key = notes[v];
            if (!key.keyUp || key.replace) continue;
            if (pedal.on())
                key.damperGoal = 1.0;
            else
                key.close(action, release, dt);
        }
    }

    void startVoice(int v) {
        const int key = voiceKey(v);
        const int channel = voiceChannel(v);
        const int kind = mechanism.index();
        // Repeating a key under the pedal excites one existing mechanism.
        for (int j = 0; j < kPoly; ++j) {
            if (j == v || !voicePlaying(j)) continue;
            Key& old = notes[j];
            if (old.number != key || old.channel != channel || old.kind != kind || old.replace)
                continue;
            old.replace = true;
            old.close(0.0, release, dt);
        }
        const double speed = pow(clamp(voiceVelocity(v), 0.001, 1.0), exp2((touch - 0.5) * 1.55));
        const double stroke = strokes.bipolar();
        notes[v].start(kind, key, channel, speed, pickup, ring, wear, stroke, action, dt);
    }

    void releaseVoice(int v) {
        Key& key = notes[v];
        key.keyUp = true;
        if (!pedal.on()) key.close(action, release, dt);
    }

    void stopVoice(int v) {
        Key& key = notes[v];
        key.history.leave(rails[key.kind], key.pan, cursor, sampleRate());
        sounding[v] = 0;
        motion[v] = 0.0;
    }

    void play(int v, int frames) {
        Key& key = notes[v];
        Rail& load = rails[key.kind];
        const double gain = voiceVolume(v) * (1.0 + 0.33 * voicePressure(v));
        const double position = 2.0 * voicePan(v) - 1.0;
        const double vibrato = voiceVibrato(v);
        for (int i = 0; i < frames; ++i) {
            if ((key.tick & 15) == 0) {
                if (key.tick == 0 && key.quiet()) {
                    voiceFinished(v);
                    sounding[v] = 0;
                    motion[v] = 0.0;
                    return;
                }
                const double bend = voicePitch(v, i) - key.number;
                const double wave =
                    vibrato > 0.0 ? 0.35 * vibrato * sin(twoPi * 5.1 * key.age * dt) : 0.0;
                key.track(bend + wave, gain, position, width.at(i), relaxation);
            }
            const double sound = key.sample(slew);
            load.add(i, sound, key.pan);
        }
        sounding[v] = key.number + 1;
        motion[v] = min(1.0, key.residual * key.speed * key.gate);
    }

    double lamp(double angle) const {
        const double bulb = 0.5 + 0.5 * sin(angle);
        return bulb * (0.78 + 0.22 * bulb);
    }

    void process(Block& io) {
        for (int v = 0; v < kPoly; ++v)
            if (voicePlaying(v)) play(v, io.frames);

        if (io.slept > 0.0) {
            // The lamps went on; the photocells follow them within a tenth of
            // a second.
            const int last = toInt(min(io.slept, 0.1 * sampleRate()));
            const double spread = 0.5 * pi * width;
            phase = fmod(phase + rate * dt * (io.slept - last), 1.0);
            for (int i = 0; i < last; ++i) {
                phase += rate * dt;
                if (phase >= 1.0) phase -= 1.0;
                photoL += lampRate * (lamp(twoPi * phase - spread) - photoL);
                photoR += lampRate * (lamp(twoPi * phase + spread) - photoR);
            }
        }
        for (int i = 0; i < io.frames; ++i) {
            double l = 0.0;
            double r = 0.0;
            for (int k = 0; k < 3; ++k) rails[k].read(k, i, cursor, l, r);
            cursor = (cursor + 1) & 255;
            const double body = bodyGain.get(-0.36 * tone.at(i));
            const double edge = edgeGain.get(0.74 * tone.at(i));
            const double input = inputGain.get(drive.at(i));
            // Keep 3 dB of room for the stronger half of a hard, biased chord.
            const double makeup = 0.738 * compensation.get(-0.61 * drive.at(i));
            const double a = left.process(l, body, edge, input, makeup);
            const double b = right.process(r, body, edge, input, makeup);

            phase += rate.at(i) * dt;
            if (phase >= 1.0) phase -= 1.0;
            const double spread = 0.5 * pi * width.at(i);
            photoL += lampRate * (lamp(twoPi * phase - spread) - photoL);
            photoR += lampRate * (lamp(twoPi * phase + spread) - photoR);
            const double amount = tremolo.at(i);
            const double out = levelGain.get(volume.at(i)) * (1.0 + 0.39 * amount);
            const double aOut = out * a * (1.0 - amount * photoL);
            const double bOut = out * b * (1.0 - amount * photoR);
            io[0][i] = io.channels > 1 ? aOut : 0.5 * (aOut + bOut);
            if (io.channels > 1) io[1][i] = bOut;
            const double top = io.channels > 1 ? max(abs(aOut), abs(bOut)) : abs(io[0][i]);
            envelope = max(envelope * decay, top);
        }
        peak.set(max(-90.0, gainToDb(envelope)));
        lightL.set(tremolo * photoL);
        lightR.set(tremolo * photoR);
    }

    PianoKeys piano;
    int hot = -1;
    int down = -1;
    int overKey = -1;
    int playingKey = -1;
    bool draggingKeys = false;
    double travel = 0.0;

    void editor(Editor& e) {
        e.size(kSizeX, kSizeY);
        piano.lay(kFirst, kKeys, 30, 970, 0.62);
        piano.top = 351;
        piano.bottom = 483;
        piano.blackLength = 77;
    }

    const Param& control(int id) const {
        if (id == 0) return touch;
        if (id == 1) return pickup;
        if (id == 2) return wear;
        if (id == 3) return ring;
        if (id == 4) return release;
        if (id == 5) return action;
        if (id == 6) return drive;
        if (id == 7) return tone;
        if (id == 8) return tremolo;
        if (id == 9) return rate;
        if (id == 10) return width;
        return volume;
    }

    void draw(Canvas& g) {
        chassis(g);
        badge(g, clamp((peak + 43.0) / 36.0, 0.0, 1.0));
        panelMeter(g, peak);
        switchBank(g, mechanism, pedal, hot);
        for (int j = 0; j < 3; ++j) {
            const double x = j == 0 ? 334.0 : j == 1 ? 537.0 : 741.0;
            g.setStroke(0x11110d, 1.0);
            g.strokeLine(x, 198, x, 314);
            g.setStroke(0x535244, 0.8);
            g.strokeLine(x + 1, 198, x + 1, 314);
        }
        for (int j = 0; j < 12; ++j)
            knob(g, j, control(j), down == j || (down < 0 && hot == j), j != 9 || tremolo > 0);
        jewel(g, 641.0, 243, lightL.get());
        jewel(g, 641.0, 263, lightR.get());
        Array<double, kKeys> lit = {};
        for (int v = 0; v < kPoly; ++v) {
            const int j = sounding[v] - kFirst - 1;
            if (j >= 0 && j < kKeys) lit[j] = max(lit[j], motion[v]);
        }
        if (playingKey >= 0) lit[playingKey] = 1.0;
        manual(g, piano, lit, overKey);
        caseEnd(g, 0.0, 7);
        caseEnd(g, 970.0, 21);
    }

    int where(const Pointer& p) const {
        if (p.over(51, 212, 210, 91)) return 12 + toInt((p.x() - 51) / 70.0);
        if (p.over(274, 211, 55, 108)) return 15;
        for (int j = 0; j < 12; ++j) {
            const double w = j < 6 ? 40.0 : 47.0;
            const double h = j < 6 ? 60.0 : 65.0;
            if (p.over(dialX(j) - w, dialY(j) - h, 2 * w, 2 * h)) return j;
        }
        return -1;
    }

    void keyTo(int j, double y) {
        if (j == playingKey) return;
        if (playingKey >= 0) playNote(playingKey + kFirst, 0.0, false);
        playingKey = j;
        if (j >= 0) playNote(kFirst + j, piano.velocity(j, y), true);
    }

    void pointer(const Pointer& p) {
        const auto event = p.action();
        if (event == PointerAction::Leave) {
            hot = -1;
            overKey = -1;
            return;
        }
        hot = where(p);
        overKey = piano.at(p.x(), p.y());
        if (event == PointerAction::Press) {
            down = hot;
            draggingKeys = overKey >= 0;
            if (draggingKeys)
                keyTo(overKey, p.y());
            else if (down == 15)
                pedal.edit(pedal.on() ? 0 : 1);
            else if (down >= 12)
                mechanism.edit(down - 12);
            else if (down >= 0) {
                const Param& param = control(down);
                if (p.doubleClick()) param.reset();
                travel = param.normalized();
            }
        } else if (event == PointerAction::Drag) {
            if (draggingKeys)
                keyTo(overKey, p.y());
            else if (down >= 0 && down < 12) {
                travel = clamp(travel - p.dy() * (p.shift() ? 0.001 : 0.0065), 0.0, 1.0);
                control(down).editNormalized(travel);
            }
        } else if (event == PointerAction::Release) {
            if (draggingKeys) keyTo(-1, 0);
            draggingKeys = false;
            down = -1;
        } else if (event == PointerAction::Wheel && hot >= 0) {
            if (hot == 15)
                pedal.edit(p.wheel() > 0 ? 1 : 0);
            else if (hot >= 12)
                mechanism.edit(mechanism.index() + (p.wheel() > 0 ? 1 : -1));
            else {
                const Param& param = control(hot);
                param.editNormalized(param.normalized() + p.wheel() * (p.shift() ? 0.0025 : 0.025));
            }
        }
    }
};
