// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Orbit loop;
FreeLfo clock;
Bank left, right;
GainCache trim;
int settled = 0, hurried = 0, step = 0, latency = 0, fades = 0, fadeLength = 1, target = -1,
    nVoices = 0, nPairs = 0, law = -1;
double sr = 48000., slew = 0., fall = 0., rise = 0., envelope = 0., cutoff = 0., damping = 0.;
double theta = 0., cs = 1., sn = 0., selectBass = .0, polarity = 1., energy = 0.;
bool initial = true;
Array<double, 4> level;
Array<double, 3> laws;
Array<double, unison> layer;
Array<double, pairs> stages;
Arc panC, panS;
SharedArray<double, unison> progress;
Shared<double> envelopeView, shownRate, speedHz;
Shared<bool> keyIn;

double clean(double x) const { return isFinite(x) ? x : .0; }
void prepare() {
    sr = sampleRate();
    latency = through.on() ? roundToInt(.008 * sr) : 0;
    setLatency(latency);
    left.prepare(sr, latency);
    right.prepare(sr, latency);
    rise = 1.0 - exp(-1.0 / (.0055 * sr));
    slew = 1.0 - exp(-quantum / (.0016 * sr));
    fadeLength = max(1, roundToInt(.009 * sr));
    shownRate.set(sr);
}
void update() {
    loop.build(path);
    fall = 1.0 - exp(-2.302585093 / (.001 * release * sr));
    const double fb = abs(feedback.value());
    // Include the final return even if a bank has just been deselected.
    const double echoes = 1.0 + 16.2 / max(.05, -log(max(.00001, fb)));
    // The longest phase path is the low-frequency group delay
    // of all the sections at their bottom stop.
    const double slow = 2.0 * notches.index() / (pi * 16.0);
    const double seconds = .21 + echoes * (mode.index() == 2 ? slow : .105);
    setTail(ceilToInt(seconds * sr));
    // The follower falls nine decades.
    settled = lasting(sr * max(seconds, 1. + .009 * release));
    if (target != mode.index() || nVoices != voices.index() || nPairs != notches.index() ||
        law != action.index()) {
        target = mode.index();
        nVoices = voices.index();
        nPairs = notches.index();
        law = action.index();
        fades = initial ? 1 : fadeLength;
    }
}
void crossfade() {
    if (fades <= 0) return;
    for (int i = 0; i < 4; ++i) level[i] += ((i == target ? 1. : .0) - level[i]) / fades;
    for (int i = 0; i < 3; ++i) laws[i] += ((i == law ? 1. : .0) - laws[i]) / fades;
    for (int i = 0; i < unison; ++i)
        layer[i] += ((i < nVoices ? 1. / nVoices : .0) - layer[i]) / fades;
    for (int i = 0; i < pairs; ++i) stages[i] += ((i + 1 == nPairs ? 1. : .0) - stages[i]) / fades;
    --fades;
}
void setMovement(int frame, double phase, bool parked) {
    const double separate = spread.at(frame);
    const double mod = parked ? 0. : drift.at(frame);
    const double influence = source.index() == 0 ? .0 : push * envelope / (.12 + envelope);
    const double motion = phase + (start + influence) / 360.;
    const double wetBase = latency + time.at(frame) * sr * .001;
    const double distance = depth.at(frame) * .001 * sr;
    double x = .0, y = .0;
    for (int j = 0; j < unison; ++j) {
        const double voice = j * 1.0 / nVoices;
        const double p = motion + voice + .098 * mod * sin(2 * pi * (.217 * phase + voice * .785));
        progress[j] = p - floor(p) - start / 360.;
        const double a = loop.pos(p, 0), b = lerp(a, loop.pos(p, 1), separate);
        const double spreadMs =
            nVoices <= 1 ? .0 : fan * (j * 1.0 / (nVoices - 1) - .5) * time.at(frame);
        const double rest = wetBase + spreadMs * .001 * sr;
        left.heads[j].seek(rest + distance * a, initial, slew);
        right.heads[j].seek(rest + distance * b, initial, slew);
        if (j == 0) {
            x = a;
            y = b;
        }
    }
    left.comb.seek(latency + .001 * sr * (offset.at(frame) + span.at(frame) * x), initial, slew);
    right.comb.seek(latency + .001 * sr * (offset.at(frame) + span.at(frame) * y), initial, slew);
    for (int j = 0; j < pairs; ++j) {
        const double octave =
            nPairs <= 1 ? .0 : (min(j, nPairs - 1) * 1.0 / (nPairs - 1) - .5) * spacing.at(frame);
        const double base = centre.at(frame);
        left.shift[j].place(base * exp2(octave + x * sweep.at(frame)), sr, initial);
        right.shift[j].place(base * exp2(octave + y * sweep.at(frame)), sr, initial);
    }
    const double angle = .125 * pi * (x - y) * amount.at(frame);
    panC.set(cos(angle), initial);
    panS.set(sin(angle), initial);
    bool hurry = left.comb.hurried || right.comb.hurried;
    for (int j = 0; j < nVoices; ++j)
        hurry = hurry || left.heads[j].hurried || right.heads[j].hurried;
    hurried = hurry ? 0 : min(hurried + quantum, 1 << 30);
    left.level.set(x, initial);
    right.level.set(y, initial);
    const double rate = initial ? 1. : slew;
    const double turn = channels() > 1 ? pi * twist / 180. : .0;
    theta += rate * (turn - theta);
    cs = cos(theta);
    sn = sin(theta);
    cutoff += rate * (1. - exp(-2 * pi * low / sr) - cutoff);
    const double top = shade >= 21999.99 ? 1. : 1. - exp(-2 * pi * shade / sr);
    damping += rate * (top - damping);
    initial = false;
}

double trem(double input, double panned, double x, double size) const {
    const double g = 1. - .5 * size * (1. - x);
    const double k = 1. - size * (1. - x);
    return input * (g * laws[0] + k * laws[2]) + panned * laws[1];
}
void process(Block& io) {
    const bool stereo = io.channels > 1;
    const int division = grid.index();
    const bool parked = division == 14;
    const bool sync = division != 0 && !parked;
    const bool song = sync && io.transport.playing;
    const double beats =
        4.0 * max(1, io.transport.timeSigNumerator) / max(1, io.transport.timeSigDenominator);
    const double length = syncBeats(division, beats);
    const double bpm = clamp(clean(io.transport.tempo), 1., 999.);
    const double hz = sync ? bpm / (60. * length) : parked ? .0 : rate.value();
    speedHz.set(hz);
    keyIn.set(io.sidechainConnected);
    clock.advance(io.slept);
    clock.run(hz, sr);
    if (song)
        clock.follow(io.transport.at(0), bpm, length, sr);
    else
        clock.synced = false;
    const double smooth = 1.0 - exp(-1. / (.003 * sr));
    const double direction = invert.on() ? -1. : 1.;
    const double bassCut = low > 20.0001 ? 1. : .0;
    const double powerTarget = power.on() ? 1. : .0;
    if (initial) {
        energy = powerTarget;
        polarity = direction;
        selectBass = bassCut;
    }
    if (io.slept > .0 && !initial) {
        // The movement went on meanwhile. The heads trail behind it: they
        // take their places from where it was a while ago.
        step = toInt(fmod(step + io.slept, 1. * quantum));
        initial = true;
        for (int k = 150; k > 0; --k) {
            const int back = step == 0 ? k * quantum : (k - 1) * quantum + step;
            setMovement(0,
                        parked ? .0
                        : song ? clock.songPhase(-back, sr)
                               : clock.freePhase(-back, sr) + clock.cycle,
                        parked);
            const int run = k == 1 && step > 0 ? step : quantum;
            left.land(run);
            right.land(run);
            panC.land(run);
            panS.land(run);
        }
    }
    for (int i = 0; i < io.frames; ++i) {
        const double a = clean(io[0][i]);
        const double b = stereo ? clean(io[1][i]) : a;
        double measure = max(abs(a), abs(b));
        if (source.index() == 2) {
            measure = io.sidechainConnected ? abs(clean(io.sidechain(0)[i])) : .0;
            if (stereo && io.sidechainConnected)
                measure = max(measure, abs(clean(io.sidechain(1)[i])));
        }
        envelope += (measure > envelope ? rise : fall) * (measure - envelope);
        if (step == 0) {
            const double p = parked ? .0
                             : song ? clock.songPhase(i, sr)
                                    : clock.freePhase(i, sr) + clock.cycle;
            setMovement(i, p, parked);
        }
        step = (step + 1) % quantum;
        crossfade();
        const double l = left.align.step(a), r = right.align.step(b);
        const double m = left.level.step(), n = right.level.step();
        const double c = panC.step(), s = panS.step();
        const double size = amount.at(i);
        const double pl = trem(l, stereo ? l * c - r * s : l, m, size);
        const double pr = trem(r, stereo ? r * c + l * s : r, n, size);
        const double ca = left.chorus(layer), cb = right.chorus(layer);
        const double da = left.comb.step(), db = right.comb.step();
        const double x = ca * level[0] + left.tape.read(da) * level[1];
        const double y = cb * level[0] + right.tape.read(db) * level[1];
        const double ml = x + level[2] * left.phase(l + left.send, stages);
        const double mr = y + level[2] * right.phase(r + right.send, stages);
        const double fb = feedback.at(i);
        const double nextL = left.recirculate(cs * ml - sn * mr, damping, fb);
        const double nextR = right.recirculate(sn * ml + cs * mr, damping, fb);
        left.send = nextL;
        right.send = nextR;
        left.tape.write(a + left.send);
        right.tape.write(b + right.send);
        polarity += smooth * (direction - polarity);
        selectBass += smooth * (bassCut - selectBass);
        const double wetL = left.filter(ml + pl * level[3], cutoff, selectBass);
        const double wetR = right.filter(mr + pr * level[3], cutoff, selectBass);
        const double balance = mix.at(i);
        energy += smooth * (powerTarget - energy);
        const double dr = 1.0 - balance;
        const double norm = 1.0 / sqrt(dr * dr + balance * balance);
        const double gain = trim.get(output.at(i)) * lerp(1.0, norm, energy * level[0]);
        io[0][i] = gain * lerp(l, polarity * wetL, balance);
        if (stereo) io[1][i] = gain * lerp(r, polarity * wetR, balance);
    }
    envelopeView.set(source.index() == 0 ? 0. : envelope / (.12 + envelope));
    cursorL.set(left.level.at);
    cursorR.set(right.level.at);
    clock.advance(io.frames);
    // Heads that cannot keep up with the movement are not where it says.
    setSettling(hurried < sr ? -1 : settled);
}
