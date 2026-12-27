// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

FourWays action, monitor;
Flight flight;
Wings wing;
Passband pass;
Ear ear;
Crest peak, anticipate;
SampleDelay dryL, dryR, keyL, keyR, defer;
double aux = 0.0, penalty = 0.0, wet = 1.0;
double step = 0.0, sampleLevel = -144.0, multiplier = 1.0, loss = 0.0;
int stride = 0;
bool fresh = true;
Shared<int> cursor, count, delay;
Shared<bool> plugged;
SharedArray<float, 24576> cells;
SharedArray<float, 2048> strength, level, change;
SharedArray<int, 2048> motion;
double column = 0.0, strongest = 0.0, highest = -144.0, swing = 0.0;
int pos = 0, available = 0, stamp = 0;

void prepare() {
    restoreShared();
    pos = cursor.get();
    available = count.get();
    const double rate = sampleRate();
    const Array<int, 5> ms = {0, 3, 9, 18, 36};
    const int total = roundToInt(rate * .001 * ms[preview.index()]);
    const int evidence = roundToInt(total * (2.0 / 3.0));
    delay.set(total);
    setLatency(total);
    dryL.prepare(total);
    dryR.prepare(total);
    keyL.prepare(total);
    keyR.prepare(total);
    defer.prepare(evidence);
    peak.prepare(max(1, roundToInt(rate * .002)));
    anticipate.prepare(1 + total - evidence);
    wing.prepare(rate);
    ear.prepare(rate, evidence);
    step = 1.0 / (rate * .005);
}
void update() {
    pass.want(hp, lp, sampleRate());
    flight.set(attack, hold, release, sampleRate());
    for (int j = 0; j < 12; ++j) {
        ear.keep.weight[j] = band[j].keep.gain();
        ear.reject.weight[j] = band[j].reject.gain();
    }
    ear.match();
    // Only the key's filters ring, and only while they are listened to.
    Decay rings;
    rings.integrators(warp(hp, sampleRate()), 1.4142135623730951);
    rings.integrators(warp(lp, sampleRate()), 1.4142135623730951);
    setTail(listen.index() == 1 ? lasting(rings.time()) : 0);
    // It holds, closes, and in Expand takes on 96 dB until nothing is left.
    setSettling(lasting(0.001 * sampleRate() * (hold + 28.0 * release + 1000.0)));
}

void record(double pressure) {
    strongest = max(pressure, strongest);
    highest = max(highest, sampleLevel);
    if (abs(multiplier - 1.0) > abs(swing)) swing = multiplier - 1.0;
    if (wing.hit)
        stamp = 2;
    else if (wing.active)
        stamp = max(stamp, 1);
    column += 256.0;
    if (column < sampleRate()) return;
    column -= sampleRate();
    for (int j = 0; j < 12; ++j)
        cells[pos * 12 + j] = static_cast<float>(max(0.0, ear.row[j].energy));
    strength[pos] = static_cast<float>(gainToDb(strongest));
    level[pos] = static_cast<float>(highest);
    change[pos] = static_cast<float>(gainToDb(1.0 + swing));
    motion[pos] = stamp;
    strongest = 0.0;
    highest = -144.0;
    swing = 0.0;
    stamp = 0;
    pos = (pos + 1) & 2047;
    available = min(2048, available + 1);
}

double safe(double x) const { return isFinite(x) ? x : 0.0; }
void process(Block& io) {
    const bool pair = io.channels > 1;
    const bool jack = io.sidechainConnected;
    plugged.set(jack);
    for (int i = 0; i < io.frames; ++i) {
        const double inc = fresh ? 1.0 : step;
        aux = approach(aux, key.index() == 1 ? 1.0 : 0.0, inc);
        wet = approach(wet, key.index() == 1 && !jack ? 0.0 : 1.0, inc);
        monitor.move(listen.index(), step);
        action.move(mode.index(), step);
        const double l = safe(io[0][i]);
        const double r = pair ? safe(io[1][i]) : l;
        const double el = jack ? safe(io.sidechain(0)[i]) : 0.0;
        const double er = pair ? (jack ? safe(io.sidechain(1)[i]) : 0.0) : el;
        const double a = lerp(l, el, aux);
        const double b = lerp(r, er, aux);
        ear.push(a, b);
        if (stride == 0) {
            pass.tune(fresh);
            penalty = ear.penalty();
        }
        const double pressure = pass.read(a, b);
        const double raw = defer.step(peak.push(pressure));
        loss = penalty * focus.at(i);
        // The lowest close threshold is -120 dB. Silence must still
        // fall below it, even at the maximum hysteresis.
        const double db = raw > 6.31e-8 ? 20.0 * log10(raw) : -144.0;
        sampleLevel = anticipate.push(max(0.0, 144.0 + db - loss)) - 144.0;
        const double floorDb = threshold.at(i), range = depth.at(i);
        wing.follow(sampleLevel, floorDb, gap.at(i), retrigger, flight);
        wing.expand(floorDb - sampleLevel, slope.at(i), range, flight);
        wing.contour(strike.at(i), body.at(i), length.at(i), flight);
        multiplier = lerp(1.0, wing.apply(range, action), wet);
        record(pressure);
        const double u = dryL.step(l), v = dryR.step(r);
        const double k = keyL.step(pass.left), m = keyR.step(pass.right);
        io[0][i] = monitor.read(u * multiplier, k, u * (multiplier - 1.0), u);
        if (pair) io[1][i] = monitor.read(v * multiplier, m, v * (multiplier - 1.0), v);
        stride = (stride + 1) & 7;
        fresh = false;
    }
    gain.set(clamp(gainToDb(multiplier), -96.0, 18.0));
    discount.set(loss);
    meter.set(clamp(sampleLevel, -144.0, 24.0));
    cursor.set(pos);
    count.set(available);
}
