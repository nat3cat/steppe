// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Channel {
    Talon gain;
    Receiver detector;
    TruePeak meter;
    SampleDelay dry;
    KWeighting curve;
    Ppm held;
    GainCache change;
    double source = 0.0, out = 0.0, gr = 0.0, power = 0.0, peak = 0.0;

    void prepare(double rate, int n, int leadFrames, int margin) {
        gain.prepare(rate, leadFrames, margin);
        dry.prepare(n);
        held.prepare(rate, .6);
        curve.design(rate);
    }
    void read(double x, double multiplier, double width, double mass, double decay,
              bool intersample, const PhaseBank& broadBand, const PhaseBank& midBand,
              const PhaseBank& narrowBand) {
        const double clean = isFinite(x) ? x : 0.0;
        source = dry.step(clean);
        const double normalized = clean * multiplier;
        const double high = intersample ? detector.push(normalized, broadBand, midBand, narrowBand)
                                        : abs(normalized);
        const double level = intersample ? detector.level : normalized;
        gain.follow(high, level, width, mass, decay);
    }
    double apply(double top, double link, double amp, double maximum, const Array<double, 4>& mix,
                 bool intersample, const Array<Array<double, 4>, 48>& fir) {
        gr = gain.cut + link * (top - gain.cut);
        held.push(gr);
        const double changed = source * change.get(-gr);
        out = clamp(changed * amp, -maximum, maximum);
        const double result =
            out * mix[0] + changed * mix[1] + (source - changed) * mix[2] + source * mix[3];
        const double weighted = curve.process(result);
        power = weighted * weighted;
        peak = intersample ? meter.push(result, fir) : abs(result);
        return result;
    }
};

Channel left, right;
PhaseBank broad, middle, narrow;
Array<Array<double, 4>, 48> fir;
Array<double, 4> mixes;
SampleDelay boost, cap;
GainCache inputGain, headroom;
WindowMean energy;
Ppm meter;
double relax = 0.0, loudness = -120.0;
int mode = -1, ramp = 0, fadeTime = 0;
bool isp = false;
SharedArray<float, 4096> y1, y2, push1, push2, gr1, gr2;
Shared<double> aHold, bHold, outputPeak, moment;
Shared<int> cursor, available, framesBehind;
View view;
int pen = 0, used = 0;
double phase = 0.0;

void prepare() {
    restoreShared();
    pen = cursor.get();
    used = available.get();
    const double rate = sampleRate();
    isp = detect.index() == 1;
    if (isp) {
        designTruePeak(fir);
        broad.design(8);
        middle.design(kHalf);
        narrow.design(kRadius);
    }
    const Array<double, 6> waits = {0.0, .5, 1.5, 4.0, 9.0, 18.0};
    const int extra = isp ? kRadius : 0;
    const int look = roundToInt(waits[lead.index()] * .001 * rate) + extra;
    const int n = look + 2 * extra;
    setLatency(n);
    framesBehind.set(n);
    left.prepare(rate, n, look, extra);
    right.prepare(rate, n, look, extra);
    boost.prepare(n);
    cap.prepare(n);
    energy.prepare(roundToInt(rate * .4));
    meter.prepare(rate, .4);
    fadeTime = max(1, roundToInt(rate * .004));
}
void update() {
    relax = exp(-1000.0 / (sampleRate() * release));
    // The gain lets go of all it holds; the momentary loudness takes 0.4 s.
    setSettling(lasting(sampleRate() * (1.0 + 0.028 * release)));
}

void audition() {
    if (listen.index() != mode) {
        ramp = mode < 0 ? 1 : fadeTime;
        mode = listen.index();
    }
    if (ramp > 0) {
        for (int i = 0; i < 4; ++i) {
            const double target = i == mode ? 1.0 : 0.0;
            mixes[i] += (target - mixes[i]) / ramp;
        }
        --ramp;
    }
}

void record(double amp) {
    view.add(left.out, right.out, left.source * amp, right.source * amp, left.gr, right.gr);
    phase += 512.0;
    if (phase < sampleRate()) return;
    phase -= sampleRate();
    y1[pen] = static_cast<float>(view.up);
    y2[pen] = static_cast<float>(view.down);
    push1[pen] = static_cast<float>(clamp(view.driveUp, 0.0, 100.0));
    push2[pen] = static_cast<float>(clamp(view.driveDown, -100.0, 0.0));
    gr1[pen] = static_cast<float>(view.a);
    gr2[pen] = static_cast<float>(view.b);
    pen = (pen + 1) & 4095;
    used = min(4096, used + 1);
    view.clear();
}

void process(Block& io) {
    const bool stereo = io.channels > 1;
    for (int i = 0; i < io.frames; ++i) {
        audition();
        const double gain = inputGain.get(drive.at(i));
        const double ceiling = headroom.get(limitDb.at(i));
        const double normalized = gain / ceiling;
        const double l = io[0][i];
        const double r = stereo ? io[1][i] : l;
        left.read(l, normalized, knee.at(i), weight.at(i), relax, isp, broad, middle, narrow);
        right.read(r, normalized, knee.at(i), weight.at(i), relax, isp, broad, middle, narrow);
        const double link = coupling(left.gain, right.gain, impact.at(i), recovery.at(i));
        const double top = max(left.gain.cut, right.gain.cut);
        const double amp = boost.step(gain);
        const double maximum = cap.step(ceiling);
        io[0][i] = left.apply(top, link, amp, maximum, mixes, isp, fir);
        const double out = right.apply(top, link, amp, maximum, mixes, isp, fir);
        if (stereo) io[1][i] = out;
        meter.push(max(left.peak, right.peak));
        loudness = energy.push(left.power + (stereo ? right.power : 0.0));
        record(amp);
    }
    const double db = gainToDb(meter.top);
    cursor.set(pen);
    available.set(used);
    aHold.set(left.held.top);
    bHold.set(right.held.top);
    outputPeak.set(db);
    moment.set(lufs(loudness));
    reduction.set(max(left.held.top, right.held.top));
    peakMeter.set(db);
    loud.set(lufs(loudness));
}
