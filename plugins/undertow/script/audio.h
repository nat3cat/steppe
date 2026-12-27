// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Detector left, right, mid, side;
SampleDelay dryL, dryR, keyL, keyR;
KeyFilter colour;
CurveLaw law;
Times times;
GainCache makeupGain;
double external = 0.0, useMS = 0.0, keepM = 1.0, keepS = 1.0;
double cue = 0.0, delta = 0.0, bypass = 0.0;
double gainA = 0.0, gainB = 0.0, drive = -120.0;
double before = 0.0, after = 0.0, compensation = 0.0, powerRate = 0.0, matchRate = 0.0;
double fall = 0.0, step = 0.0, outL = 0.0, outR = 0.0;
int grid = 0;
bool first = true;

SharedArray<float, 2048> incoming, detector, reductionDb;
Shared<int> head, length;
Shared<double> sampleHz, meterL, meterR, firstGain, secondGain;
Shared<bool> connected;
double clock = 0.0, highIn = 0.0, highKey = -120.0, highGain = 0.0;
int pen = 0, used = 0;

void prepare() {
    restoreShared();
    pen = head.get();
    used = length.get();
    const double rate = sampleRate();
    sampleHz.set(rate);
    const Array<int, 5> waits = {0, 1, 3, 6, 12};
    const int n = roundToInt(rate * 0.001 * waits[lookahead.index()]);
    setLatency(n);
    dryL.prepare(n);
    dryR.prepare(n);
    keyL.prepare(n);
    keyR.prepare(n);
    colour.prepare(rate);
    left.prepare(rate, n);
    right.prepare(rate, n);
    mid.prepare(rate, n);
    side.prepare(rate, n);
    fall = exp(-1.0 / (0.32 * rate));
    powerRate = pole(1250.0, rate);
    matchRate = pole(75.0, rate / 8.0);
    step = 1.0 / (0.005 * rate);
}
void update() {
    colour.want.read(sampleRate(), lowCut, highCut, tilt);
    times.set(sampleRate(), attack, release, hold, memory);
    // Only the key's filters ring, and only while they are listened to.
    Decay rings;
    rings.integrators(warp(1500.0, sampleRate()), 0.0);
    if (colour.want.high) rings.integrators(colour.want.hp, 1.4142135623730951);
    if (colour.want.low) rings.integrators(colour.want.lp, 1.4142135623730951);
    setTail(monitor.index() == 1 ? lasting(rings.time(abs(tilt.value()))) : 0);
    // The gain lets go of 36 dB until a millionth is left, slower while the
    // memory is charged, which empties after it. Makeup matching remembers
    // the level of what came before.
    const double back =
        hold + 18.0 * release * (1.0 + 3.0 * memory) + 18.0 * max(150.0, 2.5 * release) + 2000.0;
    setSettling(lasting(0.001 * sampleRate() * max(back, match.on() ? 40000.0 : 0.0)));
}

void record(double input, double amount) {
    highIn = max(highIn, input);
    highKey = max(highKey, drive);
    highGain = max(highGain, amount);
    clock += 256.0;
    if (clock < sampleRate()) return;
    clock -= sampleRate();
    incoming[pen] = static_cast<float>(gainToDb(highIn));
    detector[pen] = static_cast<float>(highKey);
    reductionDb[pen] = static_cast<float>(highGain);
    highIn = 0.0;
    highKey = -120.0;
    highGain = 0.0;
    used = min(2048, used + 1);
    pen = (pen + 1) & 2047;
}

// Each domain has its own history. Changing the image does not subject
// the new pair to the old pair's release or restart a long attack.
void compress(double& l, double& r, double kl, double kr, int i) {
    law.set(threshold.at(i), slope.at(i), knee.at(i), range.at(i));
    const double detectorMix = average.at(i);
    const double a = left.read(kl, detectorMix, times, law);
    const double b = right.read(kr, detectorMix, times, law);
    const double m = mid.read(0.5 * (kl + kr), detectorMix, times, law);
    const double s = side.read(0.5 * (kl - kr), detectorMix, times, law);
    const double join = link.at(i);
    const double lr = max(a, b);
    const double ms = max(m, s);
    const double lCut = a + join * (lr - a);
    const double rCut = b + join * (lr - b);
    const double mCut = keepM * (m + keepS * join * (ms - m));
    const double sCut = keepS * (s + keepM * join * (ms - s));
    gainA = lCut + useMS * (mCut - lCut);
    gainB = rCut + useMS * (sCut - rCut);
    drive = mode.index() == 0   ? max(left.level, right.level)
            : mode.index() == 2 ? mid.level
            : mode.index() == 3 ? side.level
                                : max(mid.level, side.level);
    double dl = 0.0, dr = 0.0;
    if (useMS < 1.0) {
        const double gl = dbToGain(-lCut) - 1.0;
        const double gr = rCut == lCut ? gl : dbToGain(-rCut) - 1.0;
        dl = gl * l * (1.0 - useMS);
        dr = gr * r * (1.0 - useMS);
    }
    if (useMS > 0.0) {
        const double gm = dbToGain(-mCut) - 1.0;
        const double gs = sCut == mCut ? gm : dbToGain(-sCut) - 1.0;
        const double centre = gm * 0.5 * (l + r);
        const double width = gs * 0.5 * (l - r);
        dl += (centre + width) * useMS;
        dr += (centre - width) * useMS;
    }
    // Work with the change so unprocessed audio survives M/S exactly.
    l += mix.at(i) * dl;
    r += mix.at(i) * dr;
}

void process(Block& io) {
    const bool stereo = io.channels > 1;
    const bool jack = io.sidechainConnected;
    connected.set(jack);
    const int modeIndex = mode.index();
    const int listen = monitor.index();
    for (int i = 0; i < io.frames; ++i) {
        const double inputL = isFinite(io[0][i]) ? io[0][i] : 0.0;
        const double inputR = stereo ? (isFinite(io[1][i]) ? io[1][i] : 0.0) : inputL;
        const double auxL = jack && isFinite(io.sidechain(0)[i]) ? io.sidechain(0)[i] : 0.0;
        const double auxR = !stereo                                ? auxL
                            : jack && isFinite(io.sidechain(1)[i]) ? io.sidechain(1)[i]
                                                                   : 0.0;
        const double inc = first ? 1.0 : step;
        external = fade(external, key.index() == 1, inc);
        useMS = fade(useMS, modeIndex != 0, inc);
        keepM = fade(keepM, modeIndex != 3, inc);
        keepS = fade(keepS, modeIndex != 2, inc);
        cue = fade(cue, listen == 1, inc);
        delta = fade(delta, listen == 2, inc);
        bypass = fade(bypass, listen == 3, inc);
        if (grid == 0) colour.tune(first);
        const double kl = colour.left.filter(inputL * (1.0 - external) + auxL * external, colour.hp,
                                             colour.lp, colour.now, colour.pivot);
        const double kr = colour.right.filter(inputR * (1.0 - external) + auxR * external,
                                              colour.hp, colour.lp, colour.now, colour.pivot);
        const double cleanL = dryL.step(inputL);
        const double cleanR = dryR.step(inputR);
        const double keyM = 0.5 * (kl + kr) * keepM;
        const double keyS = 0.5 * (kl - kr) * keepS;
        const double hearL = keyL.step(keyM + keyS);
        const double hearR = keyR.step(keyM - keyS);
        double l = cleanL, r = cleanR;
        compress(l, r, kl, kr, i);
        before += (cleanL * cleanL + cleanR * cleanR - before) * powerRate;
        after += (l * l + r * r - after) * powerRate;
        if (grid == 0) {
            const double aim = match.on() && before > 1e-10
                                   ? clamp(10.0 * log10(before / max(1e-14, after)), 0.0, 12.0)
                                   : 0.0;
            compensation += (aim - compensation) * matchRate;
            if (compensation < 1e-8) compensation = 0.0;
        }
        const double gain = makeupGain.get(output.at(i) + compensation);
        const double result = max(0.0, 1.0 - bypass - delta - cue) * gain;
        l = result * l + (cleanL - l) * delta + hearL * cue + cleanL * bypass;
        r = result * r + (cleanR - r) * delta + hearR * cue + cleanR * bypass;
        io[0][i] = l;
        if (stereo) io[1][i] = r;
        outL = max(abs(l), outL * fall);
        outR = max(abs(r), outR * fall);
        record(max(abs(cleanL), abs(cleanR)), max(gainA, gainB));
        grid = (grid + 1) & 7;
        first = false;
    }
    head.set(pen);
    length.set(used);
    meterL.set(gainToDb(outL));
    meterR.set(gainToDb(outR));
    firstGain.set(gainA);
    secondGain.set(gainB);
    keyLevel.set(clamp(drive, -120.0, 24.0));
    makeup.set(compensation);
    reduction.set(max(gainA, gainB));
}
