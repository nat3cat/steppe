// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/note_name.h"
#include "../../common/script/paint.h"
#include "../../common/script/room.h"
#include "mechanics.h"
#include "section.h"
#include "tuned.h"

constexpr int kPolyphony = 24;

int shiftFor(int desk, bool written) {
    if (written && desk == 1) return 12;
    if (written && desk == 2) return 24;
    return 0;
}

int lowNote(int desk) {
    if (desk == 0) return 36;
    if (desk == 1) return 67;
    if (desk == 2) return 79;
    if (desk == 3) return 60;
    return 36;
}

int highNote(int desk) {
    if (desk == 0) return 96;
    if (desk == 1 || desk == 2) return 108;
    if (desk == 3) return 77;
    return 60;
}

void namePitch(NoteNames& names, int index, int key, bool rolled) {
    const int k = key % 12;
    const int octave = key / 12 - 1;
    if (k == 0) names.add(index, rolled ? format("C%d roll", octave) : format("C%d", octave));
    if (k == 1) names.add(index, rolled ? format("C#%d roll", octave) : format("C#%d", octave));
    if (k == 2) names.add(index, rolled ? format("D%d roll", octave) : format("D%d", octave));
    if (k == 3) names.add(index, rolled ? format("D#%d roll", octave) : format("D#%d", octave));
    if (k == 4) names.add(index, rolled ? format("E%d roll", octave) : format("E%d", octave));
    if (k == 5) names.add(index, rolled ? format("F%d roll", octave) : format("F%d", octave));
    if (k == 6) names.add(index, rolled ? format("F#%d roll", octave) : format("F#%d", octave));
    if (k == 7) names.add(index, rolled ? format("G%d roll", octave) : format("G%d", octave));
    if (k == 8) names.add(index, rolled ? format("G#%d roll", octave) : format("G#%d", octave));
    if (k == 9) names.add(index, rolled ? format("A%d roll", octave) : format("A%d", octave));
    if (k == 10) names.add(index, rolled ? format("A#%d roll", octave) : format("A#%d", octave));
    if (k == 11) names.add(index, rolled ? format("B%d roll", octave) : format("B%d", octave));
}

#include "stage.h"

#include "pads.h"
#include "panel.h"

struct Hall {
    RoomDelays paths;
    Array<double, 8> reflectance, dark, damped;
    double pole = 0.0, left = 0.0, right = 0.0;

    void prepare(double sr) {
        paths.prepare(0.043 * sr, 0.077 * sr);
        for (int i = 0; i < 12; ++i) {
            const double start = 0.0018 + i * (0.00136 + 0.00017 * i);
            paths.tapL[i] = roundToInt(sr * (start + 0.00053 * cos(2.3 * i)));
            paths.tapR[i] = roundToInt(sr * (start + 0.00071 * sin(4.5 * i)));
            const double a = 0.25 / (1.0 + 0.16 * i);
            paths.gainL[i] = (i % 3 == 0 || i == 4) ? -a : a;
            paths.gainR[i] = (i % 4 == 1 || i == 6) ? a : -a;
        }
        const Array<double, 8> times = {0.02813, 0.03367, 0.03771, 0.04129,
                                        0.04793, 0.05517, 0.06601, 0.07469};
        for (int j = 0; j < 8; ++j) {
            paths.length[j] = roundToInt(sr * times[j]);
            reflectance[j] = exp(-kLogThousand * times[j] / 1.55);
        }
        pole = exp(-twoPi * 3900.0 / sr);
    }

    void next(double l, double r) {
        paths.reflect(0.78 * l + 0.22 * r, 0.78 * r + 0.22 * l);
        for (int j = 0; j < 8; ++j) {
            const double wave = paths.line(j);
            dark[j] = wave + pole * (dark[j] - wave);
            damped[j] = reflectance[j] * lerp(wave, dark[j], 0.49);
        }
        paths.feed(damped, 0.12 * (l + r), 0.19 * (l - r));
        left = paths.el + 0.69 * paths.tl;
        right = paths.er + 0.69 * paths.tr;
    }
};

struct Player {
    Body body;
    Random gesture;
    int key = 0, pitch = 0, desk = 0, piece = 0;
    int clock = 0, strokes = 0, until = 0, rebound = 0, bounces = 0;
    double fade = 1.0, pressure = 0.0, balance = 0.0, volume = 1.0, touch = 0.0;
    double grip = 1.0, arm = 0.0;
    bool roll = false, swell = false, lifted = false, choke = false;
    // A steal plays the last instant backwards under a short fade.
    Array<double, 512> pastL, pastR;
    int index = 0, history = 0;

    bool resonating() const {
        // A quiet plate can still be clearing its paths when a fresh
        // clash is played. Listen across a zero crossing on either mic.
        if (history == 0 || (roll && !lifted)) return true;
        for (int i = 1; i <= min(96, history); ++i) {
            const int j = (index - i) & 511;
            if (abs(pastL[j]) + abs(pastR[j]) > 0.00017) return true;
        }
        return false;
    }
};

struct Flint : Instrument {
    static constexpr Info info = {
        .name = "Flint",
        .id = "com.suppleaudio.flint",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Concert percussion with marimba, xylophone, glockenspiel, tubular bells, timpani, "
            "drums and cymbals.",
        .features = {"com.suppleaudio:percussion", "synthesizer", "stereo"},
        .voices = kPolyphony};

    Param instrument =
        choice("Instrument",
               {"Marimba", "Xylophone", "Glockenspiel", "Tubular Bells", "Timpani", "Section"}, 0)
            .in("Desk")
            .help(
                "Choose tuned percussion or the concert section with a different sound on each "
                "named key.");
    Param notation = choice("Pitch", {"Written", "Concert"}, 0)
                         .in("Desk")
                         .activeWhen(instrument, {"Xylophone", "Glockenspiel"})
                         .help(
                             "Written notes sound an octave higher on xylophone and two octaves "
                             "higher on glockenspiel.");
    Param stroke =
        choice("Stroke", {"Single", "Roll", "Swell"}, 0)
            .in("Playing")
            .help(
                "Play one stroke, alternate while held or roll from soft to the played strength.");
    Param rollRate = frequency("Roll Rate", 4.0, 24.0, 12.6)
                         .in("Playing")
                         .polyModulated()
                         .help(
                             "Nominal strokes per second for rolls, also setting the speed of a "
                             "bell tree sweep.");
    Param rise = milliseconds("Rise", 120.0, 10000.0, 1800.0)
                     .in("Playing")
                     .activeWhen(stroke, {"Swell"})
                     .help("Time from the first soft stroke to the loudest part of a swell.");
    Param strength =
        percent("Strength", 100.0, 0.0, 125.0)
            .in("Playing")
            .polyModulated()
            .help(
                "Scale the velocity of each strike, including rolls, with pressure adding force.");
    Param variation = percent("Variation", 38.0)
                          .in("Playing")
                          .help(
                              "Vary force, aim and timing between hands. Strong timpani rolls also "
                              "speed up a little.");
    Param hardness =
        percent("Hardness", 50.0)
            .in("Contact")
            .polyModulated()
            .help("A hard tip leaves sooner and excites high modes more, as does note brightness.");
    Param position =
        percent("Position", 28.0)
            .in("Contact")
            .polyModulated()
            .help("Move the point of impact from the centre towards the rim or along the bar.");
    Param ring = percent("Ring", 100.0, 20.0, 200.0)
                     .in("Resonance")
                     .polyModulated()
                     .help("Scale the natural decay of the struck material from the next impact.");
    Param damping =
        percent("Damping", 10.0)
            .in("Resonance")
            .help("Add hand damping when releasing a key or lifting the sustain pedal.");
    Param tuning = cents("Tuning", -100.0, 100.0, 0.0)
                       .in("Resonance")
                       .smoothed(12)
                       .help("Fine pitch of the ringing body, including notes already sounding.");
    Param hall =
        percent("Hall", 26.0)
            .in("Stage")
            .smoothed(20)
            .help("Bring up the early reflections and the reverberation of a small concert hall.");
    Param width =
        percent("Width", 100.0, 0.0, 150.0)
            .in("Stage")
            .smoothed(20)
            .help("Spread the desks and reflections across the stage, down to mono at zero.");
    Param volume = decibels("Volume", -48.0, 6.0, -8.5)
                       .in("Stage")
                       .smoothed(20)
                       .help("Output level for the pair of microphones.");
    Param peakL =
        decibels("Left Peak", -110, 6, -110).meter().in("Output").help("Left output peak in dBFS.");
    Param peakR = decibels("Right Peak", -110, 6, -110)
                      .meter()
                      .in("Output")
                      .help("Right output peak in dBFS.");

    Array<Player, kPolyphony> players;
    Hall room;
    GainCache output;
    int sequence = 0, tailIndex = 0, tailLength = 0;
    Array<double, 512> tailL, tailR;
    double peakLoss = 0.0, fadeLoss = 0.0, touchLoss = 0.0, shape = 0.0;
    int catchAt = 0;
    double catchLoss = 0.0;
    double left = 0.0, right = 0.0, handLoss = 1.0, armSpeed = 1.0;
    double bias = 0.0, centreBias = 0.0, sideBias = 0.0;
    double overload = 1.0, attenuation = 1.0, recovery = 0.0, response = 0.0;

    SharedArray<int, kPolyphony> keys;
    SharedArray<double, kPolyphony> lights;

#include "patches.h"

    void prepare() {
        const double sr = sampleRate();
        for (Player& p : players) p.body.prepare(sr);
        room.prepare(sr);
        peakLoss = exp(-1.0 / (0.32 * sr));
        fadeLoss = lossPerSample(0.043, sr);
        catchAt = roundToInt(0.354 * sr);
        catchLoss = lossPerSample(0.368, sr);
        touchLoss = exp(-1.0 / (0.101 * sr));
        shape = 1.0 - exp(-1.0 / (0.004 * sr));
        bias = 1.0 - exp(-twoPi * 11.0 / sr);
        recovery = exp(-1.0 / (0.059 * sr));
        response = 1.0 - exp(-1.0 / (0.0015 * sr));
        tailLength = min(512, roundToInt(0.0027 * sr));
        setTail(roundToInt(sr * 52.0));
    }

    void update() {
        handLoss = exp(-kLogThousand * square(damping) / (sampleRate() * 0.071));
        armSpeed = 1.0 - exp(-(1.0 + 380.0 * damping * damping * damping) / sampleRate());
    }

    void noteNames(NoteNames& names) {
        const int desk = instrument.index();
        if (desk == 5) {
            Array<const char*, kPieces> labels;
            sectionNames(labels, true);
            for (int i = 0; i < kPieces; ++i) names.add(sectionKey(i), labels[i]);
        } else {
            const int transpose = shiftFor(desk, notation.index() == 0);
            for (int k = lowNote(desk); k <= highNote(desk); ++k) {
                namePitch(names, k - transpose, k, stroke.index() != 0);
                if (desk == 4) namePitch(names, k + 36, k, true);
            }
        }
    }

    void startVoice(int v) {
        Player& p = players[v];
        p.desk = instrument.index();
        p.key = voiceKey(v);
        p.piece = p.desk == 5 ? sectionPiece(p.key) : 0;
        const bool timpRoll = p.desk == 4 && p.key >= 72 && p.key <= 96;
        p.pitch = p.key + shiftFor(p.desk, notation.index() == 0) - (timpRoll ? 36 : 0);
        p.swell = stroke.index() == 2;
        p.roll = stroke.index() != 0 || timpRoll || (p.desk == 5 && rollKey(p.key));
        p.lifted = false;
        p.choke = false;
        p.fade = 1.0;
        p.pressure = 0.0;
        p.clock = 0;
        p.strokes = 0;
        p.until = 0;
        p.rebound = 0;
        p.bounces = 0;
        p.index = 0;
        p.history = 0;
        p.touch = 0.0;

        Body& b = p.body;
        p.arm = 0.0;
        // The same light touch takes less energy from a suspended
        // metal body than from a bar pressed against its cord.
        const bool longMetal = p.desk == 5 && (p.piece == 46 || p.piece == 51 || p.piece == 59);
        p.grip = p.desk == 3 || longMetal ? 0.045 : (p.desk == 2 ? 0.21 : 1.0);
        b.fundamental = mtof(p.pitch);
        if (p.desk == 0)
            p.grip = lerp(0.15, 1.0, square(clamp((b.fundamental - 150.0) / 110.0, 0.0, 1.0)));
        if (p.desk == 4) p.grip = 0.32;
        if (p.desk == 5 && p.piece == 36) p.grip = 0.14;
        b.first = true;
        b.rolling = p.roll;
        b.pan = p.desk == 5 ? seat(p.piece)
                            : clamp((p.pitch - 0.5 * (lowNote(p.desk) + highNote(p.desk))) *
                                        (p.desk == 0 ? 0.017 : 0.025),
                                    -0.57, 0.57);
        b.count = 0;
        b.colours = 0;
        b.bend = 0.0;
        b.plate.remaining = 0;
        b.cutoff = 1.0;
        b.transferred = kModes;
        b.delayed = 0.0;
        b.wires = false;
        b.collisions = false;
        b.sweep = false;
        b.bounce = 0.0;
        sequence = (sequence + 1) & 524287;
        // Notation and dedicated roll keys are two ways of reaching
        // the same object, with the same radiation and contact.
        const int object = p.desk == 5 ? p.piece : p.pitch;
        const int seed =
            7919 + 421 * object + 2003 * p.desk + (variation > 0.0 ? sequence * 2473 : 0);
        p.gesture.seed(seed);
        b.noise.seed(seed + 179);
        b.diffuseNoise.seed(seed + 4219);
        b.radiation.seed(22433 * (object + 5) + 3571 * p.desk);

        if (p.desk == 5) {
            for (int i = 0; i < kPolyphony; ++i) {
                Player& old = players[i];
                if (i == v || old.desk != 5 || !chokes(p.piece, old.piece) || !voicePlaying(i))
                    continue;
                // Catch a sounding cymbal without striking another one.
                // Played alone, the same key gives a short, caught clash.
                if (p.piece == 50 && !old.choke && old.resonating()) p.choke = true;
                old.choke = true;
            }
        }
    }

    void releaseVoice(int v) { players[v].lifted = true; }

    void stopVoice(int v) {
        Player& p = players[v];
        const int count = min(tailLength, p.history);
        for (int i = 0; i < count; ++i) {
            const int readAt = (p.index - 1 - i) & 511;
            const int writeAt = (tailIndex + i) & 511;
            const double fade = square(1.0 - (i + 1.0) / count);
            tailL[writeAt] += p.pastL[readAt] * fade;
            tailR[writeAt] += p.pastR[readAt] * fade;
        }
        lights[v] = 0.0;
    }

    void strike(int v, Player& p, bool bounce) {
        Body& b = p.body;
        const double spread = variation.value();
        const double hand = (p.strokes - (bounce ? 1 : 0)) % 2 == 0 ? 1.0 : -1.0;
        const bool rolling = p.roll;
        if (rolling && !bounce) {
            const double forceChange = p.gesture.bipolar();
            p.arm = 0.75 * p.arm + 0.25 * forceChange;
        }
        const double weight = voiceVelocity(v) * strength.forVoice(v) + voicePressure(v) * 0.28;
        // Near the head, a small change in the height of the returning
        // beater is a larger fraction of the stroke.
        const double light = max(0.0, 1.0 - weight);
        const double wrist = rolling ? (p.desk == 4 ? 0.216 + 0.43 * light : 0.29) : 0.078;
        const double accent = p.gesture.bipolar() * wrist;
        const bool press = p.desk == 5 && (p.piece == 38 || p.piece == 40) && rolling;
        const bool wires = press && p.piece == 38;
        const double drift =
            p.desk == 4 ? 0.37 + 3.82 * square(light) : (press && !wires ? 1.44 : 0.81);
        const double jitter = spread * (accent + drift * p.arm);
        const double lean = p.gesture.bipolar() * (rolling ? 0.137 : 0.043) * spread;
        const double start = p.clock / (b.rate * 0.001 * rise.value());
        const double motion = p.swell ? 0.24 + 0.76 * min(1.0, start) : 1.0;
        const bool drumRoll = (rolling && p.desk == 4) || press;
        const double follow = drumRoll && p.strokes > 0 && !p.swell ? 1.0 - 0.24 * spread : 1.0;
        const double vHit =
            weight * motion * follow * (1.0 + jitter + (hand - 1.0) * spread * 0.05);
        b.strength = clamp(vHit * (bounce ? 0.18 + 0.185 * p.bounces : 1.0), 0.0, 1.0);
        b.position =
            clamp(position.forVoice(v) + lean + (p.roll ? 0.121 : 0.016) * spread * hand, 0.0, 1.0);
        b.hardness = clamp(hardness.forVoice(v) + 0.28 * voiceBrightness(v) + lean, 0.0, 1.0);
        b.stick = hand;
        b.scatter = spread;
        b.ring = ring.forVoice(v);
        const double speed = rollRate.forVoice(v);
        b.tempo = speed;
        const double density = p.desk == 5 && (p.piece == 46 || p.piece == 51) ? 0.31 : 0.63;
        const double rollScale = p.roll ? min(0.90, density * sqrt(12.6 / speed)) : 1.0;
        // On a press roll the second stick still carries the accent. A
        // soft timpani roll starts with the mallets already near the head.
        double accentScale = 1.0;
        if (!p.swell && drumRoll) {
            if (press)
                accentScale += spread * (wires ? 3.1 : 0.61) * exp(-p.clock / (0.10 * b.rate));
            else if (p.strokes == 0)
                accentScale += spread * 1.5 * clamp(2.4 * (weight - 0.49), 0.0, 1.0);
        }
        b.impact = pow(b.strength, p.desk == 4 ? 2.07 : 1.58) * rollScale * accentScale;
        if (p.choke) b.impact *= 0.052;
        b.count = 0;
        b.colours = 0;
        if (p.desk <= 1) woodenBar(b, p.desk == 1);
        if (p.desk == 2) steelBar(b);
        if (p.desk == 3) chime(b);
        if (p.desk == 4) kettle(b);
        if (p.desk == 5) section(b, p.piece);
        b.first = false;
        p.touch = b.strength;
        if (bounce) {
            --p.bounces;
            const double bouncePeriod = (0.114 + 0.052 * p.bounces) * max(0.63, 1.0 + jitter);
            p.rebound = p.bounces > 0 ? roundToInt(b.rate * bouncePeriod / max(12.0, speed)) : 0;
        } else {
            p.strokes = 1 + (p.strokes & 1);
            const double sway = drumRoll ? 0.381 : 0.282;
            const double wobble = p.gesture.bipolar() * spread * sway;
            const double period = p.desk == 5 && p.piece == 83 ? 26.2 + wobble : 1.0 + wobble;
            // With a harder rebound the timpanist's hands turn over faster.
            const double push =
                p.desk == 4 ? clamp(0.67 * spread * (weight * motion - 0.54), -0.12, 0.12) : 0.0;
            p.until = roundToInt(b.rate * period / (speed * (1.0 + push)));
            if (press) {
                p.bounces = 3;
                const double reboundTime = 0.32 + spread * 0.16 * p.gesture.bipolar();
                p.rebound = roundToInt(b.rate * reboundTime / max(12.0, speed));
            }
        }
    }

    void renderVoice(int v, Block& io) {
        Player& p = players[v];
        Body& b = p.body;
        if (p.piece < 0) {
            voiceFinished(v);
            lights[v] = 0.0;
            return;
        }
        const double targetVolume = voiceVolume(v);
        const double grip = lerp(p.grip, 1.0, min(1.0, square(damping / 0.54)));
        const double targetPan = clamp(b.pan + 2.0 * voicePan(v) - 1.0, -1.0, 1.0);
        if (p.clock == 0) {
            p.volume = targetVolume;
            p.balance = targetPan;
        }
        for (int i = 0; i < io.frames; ++i) {
            const bool holding = !p.lifted && !p.choke && p.roll;
            const bool bounce = holding && p.rebound == 1;
            const bool fresh = p.clock == 0 || (holding && p.until == 0) || bounce;
            if (fresh) strike(v, p, bounce);
            if (fresh || (p.clock & 31) == 0) {
                if (!fresh && !holding && (p.clock & 127) == 0 && b.prune(p.fade)) {
                    voiceFinished(v);
                    p.touch = 0.0;
                    break;
                }
                const double offset = voicePitch(v, i) - p.key + 0.01 * tuning.at(i);
                const double pitch = exp2(offset / 12.0) * (1.0 + b.bend);
                if (fresh || pitch != b.scale) b.retune(pitch);
                b.bend = abs(b.bend) > 0.000001 ? b.bend * b.bendLoss : 0.0;
            }
            if (p.until > 0) --p.until;
            if (p.rebound > 0) --p.rebound;
            if (p.piece == 50 && !holding && p.clock >= catchAt) p.choke = true;
            if (p.lifted || p.choke) {
                p.pressure += armSpeed * (1.0 - p.pressure);
                const double grasp = p.piece == 50 ? catchLoss : fadeLoss;
                p.fade *= p.choke ? grasp : lerp(1.0, handLoss, grip * p.pressure);
                if (p.fade < 0.000002) {
                    voiceFinished(v);
                    p.touch = 0.0;
                    break;
                }
            }
            const double mid = b.next();
            p.balance += shape * (targetPan - p.balance);
            p.volume += shape * (targetVolume - p.volume);
            const double level = p.fade * p.volume;
            const double l = (mid - b.side) * level * (1.0 - p.balance);
            const double r = (mid + b.side) * level * (1.0 + p.balance);
            io[0][i] += l;
            io[1][i] += r;
            p.pastL[p.index] = l;
            p.pastR[p.index] = r;
            p.index = (p.index + 1) & 511;
            if (p.history < 512) ++p.history;
            p.touch *= touchLoss;
            ++p.clock;
            // Beyond the longest swell only the low bits time the control ticks.
            if (p.clock == 16777216) p.clock = 8388608;
        }
        keys[v] = p.desk * 512 + (p.roll ? 256 : 0) + (p.desk == 5 ? p.key : p.pitch);
        lights[v] = p.touch;
    }

    double limit(double x) {
        const double over = abs(x) - 0.82;
        if (over <= 0.0) return x;
        return sign(x) * (0.82 + over / (1.0 + over / 0.18));
    }

    void process(Block& io) {
        for (int v = 0; v < kPolyphony; ++v)
            if (voicePlaying(v)) renderVoice(v, io);
        for (int i = 0; i < io.frames; ++i) {
            const double l = io[0][i] + tailL[tailIndex];
            const double r = io[1][i] + tailR[tailIndex];
            tailL[tailIndex] = 0.0;
            tailR[tailIndex] = 0.0;
            tailIndex = (tailIndex + 1) & 511;
            room.next(l, r);
            const double wet = hall.at(i) * (1.79 - 0.68 * hall.at(i));
            const double dry = 1.0 - 0.33 * wet;
            // Repeated strokes in one direction can displace a loose head
            // from equilibrium. The microphones reject steady pressure.
            const double mid = (dry * (l + r) + wet * (room.left + room.right)) * 0.5 - centreBias;
            const double spread = (dry * (l - r) + wet * (room.left - room.right)) * 0.5 - sideBias;
            centreBias += bias * mid;
            sideBias += bias * spread;
            const double side = spread * width.at(i);
            const double gain = output.get(volume.at(i)) * (1.0 - 0.5 * bias);
            // If a roll takes the sum above full scale, pull the microphones
            // down together. The first transients meet a curved ceiling.
            const double rawL = (mid + side) * gain;
            const double rawR = (mid - side) * gain;
            overload = max(1.0, max(overload * recovery, max(abs(rawL), abs(rawR))));
            attenuation += response * (overload - attenuation);
            if (attenuation < 1.0000001) attenuation = 1.0;
            const double scale = 1.0 / attenuation;
            const double a = limit(rawL * scale);
            const double b = limit(rawR * scale);
            io[0][i] = a;
            io[1][i] = b;
            left = max(abs(a), left * peakLoss);
            right = max(abs(b), right * peakLoss);
        }
        peakL.set(max(-110.0, gainToDb(left)));
        peakR.set(max(-110.0, gainToDb(right)));
    }

#include "editor.h"
};
