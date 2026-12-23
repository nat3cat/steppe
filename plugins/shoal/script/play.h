// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Group<Zone, kZones> zones = group("Zone");
Param output = decibels("Output", -60, 12, -10)
                   .offAtMin()
                   .smoothed(12)
                   .in("Mix")
                   .help("Level of the main mix and all eight stereo pairs.");
Param mirror = toggle("Mirror pairs", false)
                   .in("Mix")
                   .help("Include zones routed to the stereo pairs in the main mix too.");
Param bend = integer("Bend", 1, 48, 2).in("Performance").help("Pitch wheel range in semitones.");
Param transpose = semitones("Transpose", -36, 36, 0)
                      .polyModulated()
                      .in("Performance")
                      .help("Tune all zones together. The key and velocity map stays put.");
Param scatter =
    cents("Scatter", 0, 150, 4)
        .in("Performance")
        .help("Give each layer a different tuning on each new strike, within this many cents.");
Param order =
    choice("Order", {"Cycle", "Shuffle"}, 0)
        .in("Performance")
        .help(
            "Play alternate takes in pad order or select one at random without adjacent repeats.");
Param chokeTime = milliseconds("Choke time", .5, 400, 14)
                      .in("Performance")
                      .help("Time for a new strike to silence older hits in its choke groups.");
Param brightness = continuous("Brightness", -6, 6, 0)
                       .polyModulated()
                       .in("Performance")
                       .help("Change the colour of all zones by moving Shade in octaves.");
Param snap = toggle("Snap", true)
                 .in("Editing")
                 .help(
                     "Pull trim and loop edges to a quiet crossing. Hold Shift to turn it off "
                     "while moving.");

Array<Head, kHeads> heads;
Array<StereoBus, kBuses> mix;
Array<int, kPlayers> playing;
Array<int, kZones> revision;
Array<int, 8 * 128> previous;
GainCache volume;
Ramp blendPairs;
double damping = 0.0, fall = 0.0;
int serial = 0, phase = 0;
bool firstMix = true, solo = false;
SharedArray<double, kZones> pulse, playhead;
SharedArray<int, kZones> pressed, force;
Shared<double> peakL, peakR;

void prepare() {
    damping = exp(-1.0 / (.00063 * sampleRate()));
    fall = exp(-1.0 / (.168 * sampleRate()));
    previous.fill(-1);
    revision.fill(-1);
}
void tail() {
    double frames = 0.0;
    for (int z = 0; z < kZones; ++z) {
        const Zone& zone = zones[z];
        const double duration =
            zone.mode.index() == 0
                ? min(64.0 * fileAt(z).frames(),
                      zone.decay <= 0.0 ? 1.e20 : zone.decay * .0024 * sampleRate())
                : zone.release * .001 * sampleRate();
        frames = max(frames, duration + zone.offset * .001 * sampleRate());
    }
    frames += .024 * sampleRate();
    setTail(frames < 2147480000.0 ? ceilToInt(frames) : -1);
}
void update() {
    setBendRange(bend.index());
    solo = false;
    for (const Zone& z : zones)
        if (z.monitor.index() == 2) solo = true;
    tail();
}
bool heard(const Zone& z) const { return z.monitor.index() == (solo ? 2 : 1); }
void noteNames(NoteNames& names) {
    // A stacked velocity layer or alternate is still one row in a piano roll.
    Array<bool, 128> named;
    named.fill(false);
    for (int i = 0; i < kZones; ++i) {
        const Zone& z = zones[i];
        const int key = clamp(z.root.index(), z.keyLow(), z.keyHigh());
        if (named[key] || (z.monitor.index() == 0 && z.role.index() == 0)) continue;
        named[key] = true;
        if (z.role.index() == 0)
            names.add(key, format("Slot %d", i + 1));
        else
            names.add(key, z.role.text());
    }
}
void retire(Head& h) {
    if (h.voice < 0) return;
    mix[h.bus].finish(h);
    --playing[h.voice];
    h.voice = -1;
}
int claim() {
    int best = 0;
    double priority = -1.0;
    for (int i = 0; i < kHeads; ++i) {
        const Head& h = heads[i];
        if (h.voice < 0) return i;
        // Drop the quiet part of a release before an unreleased strike.
        const double rank = (h.down > 0.0 ? 66000.0 : 0.0) + wrap(serial - h.order, 65521) +
                            4.0 * (1.0 - h.gate * h.sustain);
        if (rank > priority) {
            priority = rank;
            best = i;
        }
    }
    retire(heads[best]);
    return best;
}
void silence(int v) {
    for (Head& h : heads)
        if (h.voice == v) retire(h);
}
void stopVoice(int v) { silence(v); }
void releaseVoice(int v) {
    for (Head& h : heads)
        if (h.voice == v && !h.shot) h.release(zones[h.slot].release, sampleRate());
}

void startVoice(int v) {
    silence(v);
    const int key = voiceKey(v);
    const double velocity = voiceVelocity(v);
    const int vel = clamp(roundToInt(velocity * 127.0), 1, 127);
    serial = (serial + 1) % 65521;
    Array<double, kZones> weights;
    Array<bool, 9> alternates;
    Array<bool, 9> cut;
    alternates.fill(false);
    cut.fill(false);
    for (int i = 0; i < kZones; ++i) {
        const Zone& z = zones[i];
        weights[i] = heard(z) && fileAt(i).loaded() ? z.weight(key, vel) : 0.0;
        if (weights[i] > 0.0) alternates[z.take.index()] = true;
    }
    // Each MIDI key remembers the last pad in each group. An empty
    // slot or a different velocity layer cannot use up a turn.
    for (int group = 1; group <= 8; ++group) {
        if (!alternates[group]) continue;
        const int index = (group - 1) * 128 + key, last = previous[index];
        Array<int, kZones> candidates;
        int count = 0, fallback = -1;
        for (int j = 1; j <= kZones; ++j) {
            const int i = (last + j) % kZones;
            if (weights[i] <= 0.0 || zones[i].take.index() != group) continue;
            if (i == last)
                fallback = i;
            else
                candidates[count++] = i;
        }
        int selected = fallback;
        if (count > 0) {
            const int pick =
                order.index() == 0
                    ? 0
                    : clamp(floorToInt(.5 * (1.0 + hashUnit(serial + 17 * index)) * count), 0,
                            count - 1);
            selected = candidates[pick];
        }
        for (int i = 0; i < kZones; ++i)
            if (i != selected && zones[i].take.index() == group) weights[i] = 0.0;
        previous[index] = selected;
    }
    // Choke the previous stroke as a unit, before introducing any new layer.
    for (int i = 0; i < kZones; ++i)
        if (weights[i] > 0.0) cut[zones[i].cut.index()] = true;
    for (Head& h : heads)
        if (h.voice >= 0 && h.cut > 0 && cut[h.cut]) h.release(chokeTime, sampleRate());
    for (int i = 0; i < kZones; ++i) {
        if (weights[i] <= 0.0) continue;
        const Zone& z = zones[i];
        Head& h = heads[claim()];
        h.voice = v;
        ++playing[v];
        h.slot = i;
        h.order = serial;
        h.level = weights[i] * lerp(1.0, velocity, z.velocity);
        h.detune = .01 * scatter * hashUnit(serial * 13 + 719 * i + key * 43) +
                   (key - z.root.index()) * z.track;
        h.trigger(z, fileAt(i), sampleRate());
        pressed[i] = key;
        force[i] = vel;
    }
}
void advance(Head& h, int frame) {
    const int v = h.voice;
    const Zone& z = zones[h.slot];
    const double steps =
        h.detune + z.pitch + transpose.forVoice(v) + voicePitch(v, frame) - voiceKey(v);
    h.pitch.aim(exp2(clamp(steps / 12.0, -6.0, 6.0)), h.first);
    const double shade =
        z.tone * exp2(brightness.forVoice(v) + voicePressure(v) + voiceBrightness(v) * 2.5);
    const int type = shade >= 21999.99 ? 3 : 0;
    h.left.set(shade, sampleRate(), .0, type, h.first);
    h.right.set(shade, sampleRate(), .0, type, h.first);
    const double level =
        heard(z) ? z.level.gain() * h.level * (z.invert.on() ? -1.0 : 1.0) * voiceVolume(v) : 0.0;
    const double pan = clamp(z.pan + 2.0 * voicePan(v) - 1.0, -1.0, 1.0);
    h.gainL.aim(level * min(1.0, 1.0 - pan), h.first);
    h.gainR.aim(level * min(1.0, 1.0 + pan), h.first);
    h.first = false;
}
