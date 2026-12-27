// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Generator gears;
Banks manuals;
Array<Finger, kPlayers> key;
Array<int, kPlayers> sounding;
SharedArray<int, kPlayers> pressed;
SharedArray<float, kWheels> energy;
Shared<double> wheelPosition, drumPosition, brush, tongue, outputLevel;
Random fingerNoise;
Scanner pickupLine;
Cabinet cabinet;
CabinetModel speaker;
GainCache master;
Biquad coilL, coilR;
double sr = 48000., recover = 0., charge = 1., accent = 0., crossL = 0., crossR = 0., drop = 0.;
double roundL = 0., roundR = 0., highPole = 0., lastTone = -2., level = 0., peakFall = 0.;
int latched = 0;

const Param& pull(int bank, int index) const {
    if (bank == 0) {
        if (index == 0) return a1;
        if (index == 1) return a2;
        if (index == 2) return a3;
        if (index == 3) return a4;
        if (index == 4) return a5;
        if (index == 5) return a6;
        if (index == 6) return a7;
        if (index == 7) return a8;
        return a9;
    }
    if (bank == 1) {
        if (index == 0) return b1;
        if (index == 1) return b2;
        if (index == 2) return b3;
        if (index == 3) return b4;
        if (index == 4) return b5;
        if (index == 5) return b6;
        if (index == 6) return b7;
        if (index == 7) return b8;
        return b9;
    }
    if (index == 0) return wire1;
    if (index == 1) return wire2;
    if (index == 2) return wire3;
    if (index == 3) return wire4;
    if (index == 4) return wire5;
    if (index == 5) return wire6;
    if (index == 6) return wire7;
    if (index == 7) return wire8;
    return wire9;
}
Controller expressionPedal, crossfade;
void prepare() {
    sr = sampleRate();
    expressionPedal.prepare(sr);
    crossfade.prepare(sr);
    gears.prepare(sr);
    coilL.bandpass(3110., 1.31);
    coilR.bandpass(3110., 1.31);
    manuals.prepare(sr);
    pickupLine.prepare(sr);
    speaker.prepare(sr);
    setLatency(speaker.latency());
    setTail(ceilToInt(sr * 1.7));
    setSettling(-1);  // the tone wheels turn, and the rotors
    cabinet.horn.slow = .772;
    cabinet.horn.fast = 6.71;
    cabinet.horn.arm = .164;
    cabinet.drum.slow = .63;
    cabinet.drum.fast = 5.69;
    cabinet.drum.arm = .151;
    cabinet.drum.angle = 184.;
    cabinet.port = .67;
    cabinet.second = .15;
    cabinet.beam = .55;
    cabinet.reflection = .47;
    cabinet.wall = 1.25;
    fingerNoise.seed(26336);
    recover = 1. - exp(-1. / (.032 * sr));
    drop = exp(-1. / (.0011 * sr));
    peakFall = exp(-1. / (.22 * sr));
    setBendRange(2.);
}
void update() {
    gears.set(reference, train);
    manuals.action(sr, click, release, fall);
    for (int i = 0; i < kTracks; ++i)
        manuals.switchBar(i, pull(0, i).index(), pull(1, i).index(), pull(2, i).index());
    cabinet.speed = rotor.index();
}
void startVoice(int v) {
    const int k = voiceKey(v), system = routing.index();
    const bool lower = system == 1 ? k <= splitKey.index() : system == 2 && voiceChannel(v) == 1;
    const int bank = system == 0 ? 0 : lower ? 2 : 1;
    key[v].on(k, bank, voiceVelocity(v), click, sr, gears, manuals, fingerNoise);
    if (!lower) {
        if (latched == 0) {
            accent = charge;
            charge = 0.;
        }
        ++latched;
    }
    pressed[v] = k + 1 + 128 * bank;
}
void releaseVoice(int v) {
    Finger& note = key[v];
    if (!note.down) return;
    if (note.mode != 2) latched = max(0, latched - 1);
    note.off(manuals.release, manuals.fall);
    pressed[v] = 0;
}
void stopVoice(int v) {
    Finger& note = key[v];
    if (!note.active) return;
    if (note.down && note.mode != 2) latched = max(0, latched - 1);
    crossL += note.lastL;
    crossR += note.lastR;
    note.disconnect(gears);
    pressed[v] = 0;
}
void shape(double bright, double pedal) {
    const double toneNow = (.36 + .64 * pedal) * bright;
    if (toneNow != lastTone) {
        highPole = 1. - exp(-twoPi * (930. + 11900. * toneNow * toneNow) / sr);
        lastTone = toneNow;
    }
}
void process(Block& io) {
    int count = 0;
    for (int v = 0; v < kPlayers; ++v) {
        if (!voicePlaying(v)) continue;
        sounding[count++] = v;
        Finger& note = key[v];
        note.gain = (1. + .28 * voicePressure(v)) * voiceVolume(v) *
                    lerp(1., .06 + .94 * note.velocity, velocity);
        note.panL = sqrt(2. - 2. * voicePan(v));
        note.panR = sqrt(2. * voicePan(v));
    }
    for (int i = 0; i < io.frames; ++i) {
        gears.turn(eccentric, pickup, leakage);
        manuals.move(crossfade.move(blendAB.routed(i)));
        const double hit = impact.at(i) * 1.44;
        double l = crossL, r = crossR, sparkL = 0., sparkR = 0.;
        crossL *= drop;
        crossR *= drop;
        if (!latched) charge += recover * (1. - charge);
        for (int j = 0; j < count; ++j) {
            const int v = sounding[j];
            if (v < 0) continue;
            Finger& note = key[v];
            if (!note.down && note.ticks >= note.limit) {
                note.disconnect(gears);
                voiceFinished(v);
                sounding[j] = -1;
                continue;
            }
            if (note.time == 0) note.pitch(voicePitch(v, i) - note.key);
            const double fire = relay.index() == 0 ? accent : note.attack;
            const double sample = note.strike(gears, manuals, harmonic.index(), hit, fire);
            note.lastL = sample * note.panL;
            note.lastR = sample * note.panR;
            sparkL += note.contact * note.panL;
            sparkR += note.contact * note.panR;
            l += note.lastL;
            r += note.lastR;
        }
        const double transient = 4.5 * (sr / 48000.) * click * click;
        l += transient * coilL.process(sparkL);
        r += transient * coilR.process(sparkR);
        accent *= manuals.accentLoss;
        const double pedal = expressionPedal.move(swell.routed(i));
        shape(tone.at(i), pedal);
        roundL += highPole * (l - roundL);
        roundR += highPole * (r - roundR);
        const double pre = .164 * pedal;
        pickupLine.scan(roundL * pre, roundR * pre, scanner.index(), pace.at(i), stereo.at(i));
        if (speaker.next == 0) {
            cabinet.drive = drive.at(i);
            cabinet.distance = radius.at(i);
            cabinet.separation = angle.at(i);
            cabinet.horn.ramp = .08 + inertia.at(i) * 1.78;
            cabinet.drum.ramp = .37 + inertia.at(i) * 8.21;
        }
        speaker.tick(cabinet, pickupLine.left, pickupLine.right, 1., 0);
        const double trim = master.get(output.at(i));
        const double a = speaker.read(speaker.left, amount.at(i)) * trim;
        const double b = speaker.read(speaker.right, amount.at(i)) * trim;
        level = max(level * peakFall, max(abs(a), abs(b)));
        io[0][i] += io.channels == 1 ? .5 * (a + b) : a;
        if (io.channels == 2) io[1][i] += b;
    }
    for (int j = 0; j < kWheels; ++j) energy[j] = gears.pick[j].load;
    bass.set(speaker.bottom.measured);
    treble.set(speaker.top.measured);
    capacitor.set(charge);
    wheelPosition.set(speaker.top.phase);
    drumPosition.set(speaker.bottom.phase);
    brush.set(pickupLine.a);
    tongue.set(accent);
    outputLevel.set(level);
}
