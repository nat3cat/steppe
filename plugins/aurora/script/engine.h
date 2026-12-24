// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void prepare() {
    const double sr = sampleRate();
    frames = roundToInt(sr * 0.00145);
    decay = exp(-1.0 / (0.31 * sr));
    int n = 64;
    while (n < 0.00275 * sr) n *= 2;
    seats.prepare(max(n, maxBlockSize()));
    for (Note& note : notes) {
        note.history.prepare(n);
        for (Player& a : note.desk) a.wind.prepare(sr);
    }
    stage.prepare(sr);
    // The longest fall can feed the room for nearly two seconds.
    // Allow the low modes of a full section to decay after that.
    setTail(roundToInt(4.5 * sr));
}

void update() {
    setVoiceMode(articulation.index() == 1 ? VoiceMode::Legato : VoiceMode::Poly);
    setGlide(articulation.index() == 1 && voicePlaying(0) && notes[0].p.held ? glide.value() : 0.0);
}

void startVoice(int v, bool retrigger) {
    Note& note = notes[v];
    Phrase& p = note.p;
    const int key = voiceKey(v);
    p.held = true;
    // The voice bank takes its slide time at note-on. Arm the
    // next join only while the player is still blowing this note.
    if (articulation.index() == 1) setGlide(glide);
    if (!retrigger) {
        for (int j = 0; j < p.players; ++j) note.desk[j].slur(note.key, key, p.kind);
    } else {
        note.history.spill(seats, note.angle);
        note.tick = 0;
        p.kind = instrument.index();
        p.bandstand = p.kind == 2 && tenor.index() == 1;
        p.mute = mute.index();
        note.angle = family(p.kind, .24, .76, .96, .77);
        if (articulation.index() == 3) note.angle = max(note.angle, .97);
        if (articulation.index() == 6 && p.kind == 0) note.angle = .88;
        if (p.bandstand) note.angle = 1.08;
        if (p.mute == 1) note.angle = max(0.56, note.angle);
        if (p.mute == 3) note.angle *= 0.68;
        p.style = articulation.index();
        p.players = 1 + players.index();
        p.length = length;
        strokes = (strokes + 1) & 65535;
        for (int j = 0; j < p.players; ++j) {
            const int seed = 293 + key * 1009 + 7919 * strokes + j * 16831;
            note.desk[j].start(seed, j, p, sampleRate());
        }
    }
    note.key = key;
}

void releaseVoice(int v) {
    notes[v].p.held = false;
    if (v == 0) setGlide(0.0);
}

void stopVoice(int v) {
    notes[v].history.spill(seats, notes[v].angle);
    if (v == 0) setGlide(0.0);
}

bool drive(int v, int i) {
    Note& note = notes[v];
    Phrase& p = note.p;
    const double airSupply = breath.forVoice(v);
    const double accent = (voiceVelocity(v) - 0.6) * touch * 1.075;
    p.breath = clamp(airSupply + min(1.0, 2.0 * airSupply) *
                                     (accent + 0.28 * voicePressure(v) + 0.24 * voiceExpression(v)),
                     0.0, 1.0);
    p.tongue = tongue.forVoice(v);
    p.buzz = clamp(buzz.forVoice(v) + 0.42 * voiceBrightness(v), 0.0, 1.0);
    p.opening = opening.forVoice(v);
    p.air = air.forVoice(v);
    p.motion = motion;
    p.vibrato = vibrato.forVoice(v) + 28.0 * voiceVibrato(v);
    p.speed = rate;
    p.flutter = flutter.forVoice(v);
    p.swell = swell * 0.001;
    p.release = release * 0.001;
    p.pitch = voicePitch(v, i);
    p.volume = voiceVolume(v);
    p.pan = voicePan(v);
    return note.shape(frames, sampleRate());
}

void process(Block& io) {
    for (int v = 0; v < voiceCount(); ++v) {
        if (!voicePlaying(v)) continue;
        Note& note = notes[v];
        for (int i = 0; i < io.frames; ++i) {
            if (note.tick == 0 && !drive(v, i)) {
                note.history.used = 0;
                voiceFinished(v);
                break;
            }
            --note.tick;
            double l = 0.0, r = 0.0;
            for (int j = 0; j < note.p.players; ++j) {
                Player& a = note.desk[j];
                if (!a.active) continue;
                const double x = a.next();
                l += x * a.left;
                r += x * a.right;
            }
            note.history.remember(l, r);
            seats.add(i, l, r, note.angle);
        }
    }
    for (int i = 0; i < io.frames; ++i) {
        stage.play(seats, hall.at(i));
        const double output = dbToGain(level.at(i));
        const double x = protect(stage.left * output);
        const double y = protect(stage.right * output);
        io[0][i] = io.channels == 1 ? 0.5 * (x + y) : x;
        if (io.channels == 2) io[1][i] = y;
        peakLeft = max(peakLeft * decay, abs(x));
        peakRight = max(peakRight * decay, abs(y));
    }
    for (int v = 0; v < voiceCount(); ++v) {
        keyLight[v] = voicePlaying(v) ? notes[v].key : -1;
        keyForce[v] = static_cast<float>(notes[v].envelope);
        keyOpening[v] = static_cast<float>(notes[v].p.opening);
    }
    peakL.set(max(-100.0, gainToDb(peakLeft)));
    peakR.set(max(-100.0, gainToDb(peakRight)));
}
