// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void prepare() {
    stride = clamp(floorToInt(sampleRate() / 21900.0), 1, 16);
    period = stride / sampleRate();
    fall = exp(-5.4 / sampleRate());
    leftRig.setup(sampleRate());
    rightRig.setup(sampleRate());
    variationSource.seed(817);
    setTail(ceilToInt(sampleRate() * 1.93));
}

void update() {
    setVoiceMode(fingering.index() == 2 ? VoiceMode::Poly : VoiceMode::Legato);
    setBendRange(bendRange);
}

int courseFor(int key, int v) const {
    int best = 0;
    double cost = 10000.0;
    // Leave space for a descending slide below the first note.
    int homeFret = home.index();
    if (homeFret == 0) {
        if (fingering.index() == 1) homeFret = 5;
        if (fingering.index() == 3) homeFret = 12;
    }
    for (int c = 0; c < 4; ++c) {
        int fret = key - openNote(c);
        // Only the outer strings extend beyond the instrument. A
        // two-note chord above the last D fret must choke the G.
        if ((fret < 0 && c != 0) || (fret > 21 && c != 3)) continue;
        double price = abs(fret - homeFret);
        bool first = true;
        for (int i = 0; i < 4; ++i) {
            if (i == v) continue;
            const Wire& w = strings[2 * i + side[i]];
            if (!w.live || !w.held) continue;
            first = false;
            if (w.hand.course == c) price += 38.0;
            int other = w.hand.key - openNote(w.hand.course);
            if (other > 0 && fret > 0) price += 0.86 * max(0, abs(other - fret) - 3);
            if ((w.hand.key - key) * (w.hand.course - c) < 0) price += 4.0;
        }
        // Leave the highest string free for the top of a chord.
        if (first && fingering.index() == 2 && c == 3 && key <= 59) price += 5.4;
        if (price < cost) {
            cost = price;
            best = c;
        }
    }
    return best;
}

void startVoice(int v, bool retrigger) {
    int key = voiceKey(v);
    double speed = voiceVelocity(v);
    Wire& prior = strings[2 * v + side[v]];
    int course = courseFor(key, v);
    if (!retrigger && prior.live && prior.held && prior.age >= prior.pressureTime &&
        prior.hand.key != key) {
        double leap = abs(key - prior.pitch);
        bool glide = fingering.index() == 1 || fingering.index() == 3;
        int stop = key - openNote(prior.hand.course);
        if ((glide || leap <= 4.0) && stop >= 0 && stop <= 21) {
            double seconds =
                glide ? slideTime.routed(0) * 0.001 * clamp(0.58 + 0.07 * leap, 0.60, 1.70)
                      : 0.005 + leap * 0.001;
            prior.join(key, speed, seconds, glide);
            return;
        }
    }
    // A string can hold one stopped length. Give its old vibration a
    // few milliseconds to die under the finger, even on a voice steal.
    prior.release(0.010, true);
    bool occupied = false;
    for (int i = 0; i < 4; ++i) {
        if (i == v) continue;
        Wire& w = strings[2 * i + side[i]];
        if (!w.live) continue;
        if (w.hand.course == course) w.release(0.012, true);
        if (w.held && w.hand.course == course - 1) occupied = true;
        if (w.adjacent.course == course) w.adjacent.stop();
    }
    side[v] = 1 - side[v];
    Stroke touch;
    touch.key = key;
    touch.course = course;
    touch.kind = stroke.index();
    touch.count = strokes;
    touch.variation = variation;
    double alt = strokes % 2 == 0 ? -1.0 : 1.0;
    double walk = (touch.kind == 0 ? 0.020 : 0.008) * alt;
    touch.speed = clamp(speed * (1.0 + variation * 0.075 * variationSource.bipolar()), 0.0, 1.0);
    double point = pluck.forVoice(v);
    // On a light stroke the pad of the thumb rests further up the
    // neck. Preserve full travel at either end of the control.
    double soft = 1.0 - smoothStep((speed - 0.32) / 0.22);
    if (touch.kind == 1) {
        double pad = 1.0 - squareOf(squareOf(1.0 - point));
        point += 0.96 * soft * (1.0 - point) * pad;
    } else if (touch.kind == 0) {
        point -= 0.081 * soft * sin(pi * point);
    }
    touch.point =
        handPoint(touch.kind, point) + variation * (walk + 0.016 * variationSource.bipolar());
    touch.drift = 3.3 * variation * variationSource.bipolar();
    touch.mute = mute.forVoice(v);
    touch.metal = frets;
    touch.wear = 1.0 - freshness;
    Wire& next = strings[2 * v + side[v]];
    next.start(touch, period);
    if (occupied) next.adjacent.course = -1;
    strokes = (strokes + 1) % 1048576;
}

void releaseVoice(int v) {
    Wire& w = strings[2 * v + side[v]];
    if (!w.held) return;
    w.release(release * 0.001, false);
    if (fingering.index() == 3) w.fallAway(slideTime.routed(0) * 0.001);
}

void stopVoice(int v) { strings[2 * v + side[v]].release(0.008, true); }

void advance(int frame) {
    Magnet left, right;
    int k = 0;
    for (Wire& w : strings) {
        int v = k / 2;
        bool current = k % 2 == side[v];
        ++k;
        if (!w.live) {
            if (current && voicePlaying(v)) voiceFinished(v);
            continue;
        }
        if (w.clock <= 0 && !w.damping) {
            w.volumeTarget = voiceVolume(v);
            w.panTarget = 2.0 * voicePan(v) - 1.0;
            // Expressions at note-on belong to the attack too. Smooth
            // only later moves, once the string is already sounding.
            if (w.age == 0.0) {
                w.volume = w.volumeTarget;
                w.pan = w.panTarget;
            }
            w.retune(voicePitch(v, frame) - w.hand.key, voicePressure(v),
                     voiceVibrato(v) + 0.30 * voicePressure(v), mute.forVoice(v));
        }
        w.tick(left, right);
        if (!w.live && current) voiceFinished(v);
    }
    leftRig.push(left);
    rightRig.push(right);
}

void readings() {
    int playing = 0;
    for (int i = 0; i < 4; ++i) energy[i] = 0.0;
    for (int i = 0; i < 4; ++i) {
        const Wire& w = strings[2 * i + side[i]];
        if (!w.live || w.damping || w.envelope * w.peak < 0.00004) continue;
        ++playing;
        int c = w.hand.course;
        fretboard[c] = w.pitch - openNote(c);
        struck[c] = w.hand.point;
        energy[c] = min(1.0, 2.2 * sqrt(w.envelope * w.peak));
    }
    active.set(playing);
    neckLevel.set(clamp(gainToDb(neckPeak), -100.0, 12.0));
    bridgeLevel.set(clamp(gainToDb(bridgePeak), -100.0, 12.0));
}

void process(Block& io) {
    for (int i = 0; i < io.frames; ++i) {
        if (phase == 0) advance(i);
        double t = static_cast<double>(phase) / stride;
        ++phase;
        if (phase == stride) phase = 0;
        double blend = pickup.routed(i);
        double colour = tone.routed(i);
        double step = fresh ? 1.0 : 560.0 / sampleRate();
        lastBlend += step * (blend - lastBlend);
        lastTone += step * (colour - lastTone);
        double gear = amp.at(i);
        double width = io.channels == 1 ? 0.0 : split.at(i);
        double heat = dbToGain(drive.at(i));
        double level = output.at(i);
        // Cross the last step to silence at the foot of the fader.
        // Every finite setting keeps its stated gain, even just above off.
        bool off = output.value() <= -42.0 && level < -40.5;
        if (fresh) gate = off ? 0.0 : 1.0;
        gate = clamp(gate + (off ? -500.0 : 500.0) / sampleRate(), 0.0, 1.0);
        fresh = false;
        double scale = dbToGain(level) * gate;
        double l = leftRig.run(t, lastBlend, lastTone, gear, heat, width);
        double r = rightRig.run(t, lastBlend, lastTone, gear, heat, -width);
        neckPeak = max(neckPeak * fall, max(abs(leftRig.low), abs(rightRig.low)));
        bridgePeak = max(bridgePeak * fall, max(abs(leftRig.high), abs(rightRig.high)));
        if (io.channels == 1) {
            io[0][i] = protect(scale * (l + r) * 0.5);
        } else {
            io[0][i] = protect(scale * l);
            io[1][i] = protect(scale * r);
        }
    }
    readings();
}
