// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Slab a, b;
Shelves tone;
Material plate;
Reservoir heat;
double dryL = 0., dryR = 0., oldDrive = 1.;
GainCache source, output;
int factor = 0, stride = 0;
double inverse = 1., dcRate = 0.;
double workRate = 48000.0, recovery = 1.0, comp = 1.0;
double ease = 0.0, catchUp = 0.0;
double ac = 0.0, mid = 0.0, side = 0.0, cueDelta = 0.0, cueDry = 0.0;
double held = 0.0, drop = 0.0;
int timer = 0, duration = 0;
bool first = true, common = true, runA = true, runB = false;
Shared<int> pen, available;
SharedArray<float, 2048> push, pull;
SharedArray<float, 12> slip;
Array<double, 12> recent;
Shared<double> calibration, hottest;
double readRate = 0.0, controlFall = 0.0;
int index = 0, seen = 0;

void prepare() {
    const double sr = sampleRate();
    setLatency(kDelay);
    dcRate = 1. - exp(-twoPi * 5. / sr);
    ease = 1.0 / (sr * .006);
    catchUp = 1 - exp(-1.0 / (sr * .004));
    duration = roundToInt(sr * .36);
    drop = dbToGain(-20.0 / sr);
    controlFall = exp(-16.0 / (sr * .18));
}

void update() {
    const Array<int, 4> factors = {1, 2, 4, 8};
    const int steps = factors[quality.index()];
    if (factor != steps) {
        factor = steps;
        inverse = 1. / factor;
        workRate = sampleRate() * factor;
        plate.prepare(workRate, factor);
    }
    // Settle both displaced anchors and the return shelf and DC blocker.
    setTail(ceilToInt(sampleRate() * (.73 + .020 * time.value())));
}

double slide(double start, bool on, double step) const {
    return on ? min(1.0, start + step) : max(0.0, start - step);
}

void record(double x, double y, double u, double v, double sr) {
    const double peakNow = max(abs(u), abs(v));
    if (peakNow >= held) {
        held = peakNow;
        timer = duration;
    } else if (timer > 0)
        --timer;
    else
        held *= drop;
    readRate += min(24000.0, sr);
    if (readRate >= sr) {
        readRate -= sr;
        push[index] = static_cast<float>(x);
        pull[index] = static_cast<float>(y);
        index = (index + 1) & 2047;
        seen = min(2048, seen + 1);
    }
    if (stride == 0) {
        const double compliance = 1. - plate.sag * heat.temperature;
        const double up = 1. / (compliance * (1. - plate.symmetry));
        const double down = 1. / (compliance * (1. + plate.symmetry));
        for (int j = 0; j < 12; ++j) {
            const double l = a.loadBar(j, up, down, plate);
            const double r = common ? l : b.loadBar(j, up, down, plate);
            const double strain = max((1.0 - side) * l, (1.0 - mid) * r);
            recent[j] = max(recent[j] * controlFall, strain);
        }
        a.clearBars();
        if (!common) b.clearBars();
    }
}
double clean(double x) const { return isFinite(x) ? x : 0.0; }

void process(Block& io) {
    const bool pair = io.channels > 1;
    const int place = target.index(), tap = listen.index();
    const double sr = sampleRate();
    for (int i = 0; i < io.frames; ++i) {
        const double step = first ? 1.0 : ease;
        ac = slide(ac, dc.on(), step);
        mid = slide(mid, place == 1, step);
        side = slide(side, place == 2, step);
        cueDelta = slide(cueDelta, tap == 1, step);
        cueDry = slide(cueDry, tap == 2, step);
        const double special = mid + side;
        const double l = clean(io[0][i]);
        const double r = pair ? clean(io[1][i]) : l;
        const double d = source.get(drive.at(i));
        const double inv = oldDrive;
        oldDrive = 1. / d;

        tone.tune(emphasis.at(i), pivot.at(i), sr);
        plate.tune(knee.at(i), bias.at(i), drag.at(i), time.at(i), sag.at(i), workRate);
        if (stride == 0) recovery = plate.recover(d, recover.at(i));
        comp = first ? recovery : comp + catchUp * (recovery - comp);
        first = false;
        const double left = clamp(l, -128.0, 128.0);
        const double right = clamp(r, -128.0, 128.0);
        const double loadA = lerp(left, .5 * (left + right), special);
        const double loadB = lerp(right, .5 * (left - right), special);
        // Split only when the loads differ. Once the Mid or Side fade
        // is complete, put the unused bank to rest.
        if (common && (l != r || special > 0.)) {
            b = a;
            common = false;
        }
        if ((runA && side == 1.) || (runB && mid == 1.)) {
            Slab empty;
            if (side == 1.)
                a = empty;
            else
                b = empty;
        }
        runA = side < 1.;
        runB = !common && mid < 1.;
        if (runA) a.load(loadA, d, plate.follow, tone);
        if (runB) b.load(loadB, d, plate.follow, tone);
        for (int j = 0; j < factor; ++j) {
            const double compliance = 1.0 - plate.sag * heat.temperature;
            const double x = runA ? a.push(j, factor, inverse, compliance, plate) : 0.;
            const double y = runB ? b.push(j, factor, inverse, compliance, plate) : 0.;
            heat.charge(x * (1.0 - side), y * (1.0 - mid), plate);
        }
        const double x = dryL, y = dryR;
        dryL = l;
        dryR = r;
        const double u = lerp(x, .5 * (x + y), special);
        const double v = lerp(y, .5 * (x - y), special);
        const double makeup = output.get(trim.at(i)) * comp;
        const double ca = runA ? a.discharge(u, inv, makeup, ac, dcRate, tone) : 0.;
        const double cb = runB ? b.discharge(v, inv, makeup, ac, dcRate, tone) : ca;
        const double amount = mix.at(i) * (1.0 - cueDry);
        const double lChange = amount * ((1.0 - side) * ca + side * cb);
        const double rChange = amount * ((1.0 - special) * cb + mid * ca - side * cb);
        const double outL = (1.0 - cueDelta) * x + lChange;
        const double outR = (1.0 - cueDelta) * y + rChange;
        io[0][i] = outL;
        if (pair) io[1][i] = outR;
        record(side > .5 ? v : u, side > .5 ? v + cb : u + ca, outL, outR, sr);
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
