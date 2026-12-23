// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Slab a, b;
Shelves tone;
Material plate;
Reservoir heat;
SampleDelay dryL, dryR, oldDrive;
GainCache source, output;
int factor = 1, stride = 0;
double workRate = 48000.0, recovery = 1.0, comp = 1.0;
double ease = 0.0, catchUp = 0.0;
double ac = 0.0, mid = 0.0, side = 0.0, cueDelta = 0.0, cueDry = 0.0;
double held = 0.0, drop = 0.0;
int timer = 0, duration = 0;
bool first = true;
Shared<int> latencyFrames, pen, available;
SharedArray<float, 2048> push, pull;
SharedArray<float, 12> slip;
Array<double, 12> recent;
Shared<double> calibration, hottest;
double readRate = 0.0, controlFall = 0.0;
int index = 0, seen = 0;

void prepare() {
    const double sr = sampleRate();
    const Array<int, 4> factors = {1, 2, 4, 8};
    factor = factors[quality.index()];
    workRate = sr * factor;
    plate.prepare(workRate);
    a.prepare(factor, sr);
    b.prepare(factor, sr);
    const int frames = idiv(16, factor) + a.os.latency();
    setLatency(frames);
    latencyFrames.set(frames);
    dryL.prepare(frames);
    dryR.prepare(frames);
    oldDrive.prepare(frames);

    ease = 1.0 / (sr * .006);
    catchUp = 1 - exp(-1.0 / (sr * .004));
    duration = roundToInt(sr * .36);
    drop = dbToGain(-20.0 / sr);
    controlFall = exp(-16.0 / (sr * .18));
}

void update() {
    // Settle both displaced anchors and the return shelf and DC blocker.
    setTail(ceilToInt(sampleRate() * (.73 + .020 * time.value())));
}

double slide(double start, bool on, double step) const {
    return on ? min(1.0, start + step) : max(0.0, start - step);
}

void record(double x, double y, double u, double v) {
    const double peakNow = max(abs(u), abs(v));
    if (peakNow >= held) {
        held = peakNow;
        timer = duration;
    } else if (timer > 0)
        --timer;
    else
        held *= drop;
    readRate += min(24000.0, sampleRate());
    if (readRate >= sampleRate()) {
        readRate -= sampleRate();
        push[index] = static_cast<float>(x);
        pull[index] = static_cast<float>(y);
        index = (index + 1) & 2047;
        seen = min(2048, seen + 1);
    }
    if (stride == 0) {
        for (int j = 0; j < 12; ++j) {
            const double strain =
                max((1.0 - side) * a.layer[j].strain, (1.0 - mid) * b.layer[j].strain);
            recent[j] = max(recent[j] * controlFall, strain);
            a.layer[j].strain = 0.0;
            b.layer[j].strain = 0.0;
        }
    }
}
double clean(double x) const { return isFinite(x) ? x : 0.0; }

void process(Block& io) {
    const bool pair = io.channels > 1;
    for (int i = 0; i < io.frames; ++i) {
        const double step = first ? 1.0 : ease;
        ac = slide(ac, dc.on(), step);
        mid = slide(mid, target.index() == 1, step);
        side = slide(side, target.index() == 2, step);
        cueDelta = slide(cueDelta, listen.index() == 1, step);
        cueDry = slide(cueDry, listen.index() == 2, step);
        const double special = mid + side;
        const double l = clean(io[0][i]);
        const double r = pair ? clean(io[1][i]) : l;
        const double d = source.get(drive.at(i));
        const double inv = oldDrive.step(1.0 / d);

        tone.tune(emphasis.at(i), pivot.at(i), sampleRate());
        plate.tune(knee.at(i), bias.at(i), drag.at(i), time.at(i), sag.at(i), workRate);
        if (stride == 0) recovery = plate.recover(d, recover.at(i));
        comp = first ? recovery : comp + catchUp * (recovery - comp);
        first = false;
        const double left = clamp(l, -128.0, 128.0);
        const double right = clamp(r, -128.0, 128.0);
        a.load(lerp(left, .5 * (left + right), special), d, tone);
        b.load(lerp(right, .5 * (left - right), special), d, tone);
        for (int j = 0; j < factor; ++j) {
            const double x = a.os.sample(j), y = b.os.sample(j);
            const double compliance = 1.0 - plate.sag * heat.temperature;
            a.push(j, x, compliance, plate);
            b.push(j, y, compliance, plate);
            heat.charge(x * (1.0 - side), y * (1.0 - mid), plate);
        }
        const double x = dryL.step(l), y = dryR.step(r);
        const double u = lerp(x, .5 * (x + y), special);
        const double v = lerp(y, .5 * (x - y), special);
        const double makeup = output.get(trim.at(i)) * comp;
        const double ca = a.discharge(u, inv, makeup, ac, tone);
        const double cb = b.discharge(v, inv, makeup, ac, tone);
        const double amount = mix.at(i) * (1.0 - cueDry);
        const double lChange = amount * ((1.0 - side) * ca + side * cb);
        const double rChange = amount * ((1.0 - special) * cb + mid * ca - side * cb);
        const double outL = (1.0 - cueDelta) * x + lChange;
        const double outR = (1.0 - cueDelta) * y + rChange;
        io[0][i] = outL;
        if (pair) io[1][i] = outR;
        record(side > .5 ? v : u, side > .5 ? v + cb : u + ca, outL, outR);
        stride = (stride + 1) & 15;
    }
    peak.set(gainToDb(held));
    heatMeter.set(heat.temperature);
    calibration.set(gainToDb(comp));
    hottest.set(plate.sag * heat.temperature);
    for (int j = 0; j < 12; ++j) slip[j] = static_cast<float>(recent[j]);
    pen.set(index);
    available.set(seen);
}
