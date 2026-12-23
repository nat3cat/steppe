// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Transit left, right;
Fader invL, invR, src, reverse, filter, stop;
GainCache lTrim, rTrim, outGain;
Pivot fold;
Level lPeak, rPeak;
int hold = 0, base = 0;
double fall = 0.0, speed = 0.0, energy = 0.0;
double ll = 0.0, lr = 0.0, rr = 0.0;
bool fresh = true;
Array<double, 6> audition;
int which = -1, fade = 0, length = 0;
SharedArray<float, 8192> first, second, guide;
Shared<int> clock, available;
Shared<double> aHigh, bHigh, rateHz;
Shared<bool> keyed, stereoIn, sleeping;
int time = 0, seen = 0, quiet = 0;

void prepare() {
    const double rate = sampleRate();
    rateHz.set(rate);
    stereoIn.set(channels() > 1);
    base = precision.on() ? 2064 : 0;
    setLatency(base);
    left.prepare(rate);
    right.prepare(rate);
    hold = roundToInt(rate * .38);
    fall = dbToGain(-24.0 / rate);
    speed = 1.0 / (rate * .004);
    length = max(2, roundToInt(.005 * rate));
    energy = 1.0 - exp(-1.0 / (rate * .18));
}
void update() {
    // The other head may still sound for a fade after a move to zero.
    // Report only what remains beyond the host's latency compensation.
    const double late = (base > 0 ? offset.value() : 0.0) + abs(skew.value());
    const bool fraction = late != roundToInt(late) || skew.value() != roundToInt(skew.value());
    const int extra = max(0, ceilToInt(late) + (fraction ? 16 : 0));
    const int ring = low.on() ? roundToInt(sampleRate() * .16) : 0;
    setTail(max(extra + ring, fresh ? 0 : length));
}

void cue() {
    if (which != listen.index()) {
        fade = which < 0 ? 1 : length;
        which = listen.index();
    }
    if (fade > 0) {
        for (int i = 0; i < 6; ++i) audition[i] += ((which == i ? 1.0 : 0.0) - audition[i]) / fade;
        --fade;
    }
}
double clean(double x) const { return isFinite(x) ? x : 0.0; }

void process(Block& io) {
    const bool pair = io.channels > 1;
    const double common = base > 0 ? base + offset.value() : 0.0;
    const double waitA = common + max(-skew.value(), 0.0);
    const double waitB = common + max(skew.value(), 0.0);
    for (int i = 0; i < io.frames; ++i) {
        const double delta = fresh ? 1.0 : speed;
        fresh = false;
        const double a = clean(io[0][i]);
        const double b = pair ? clean(io[1][i]) : a;
        double key = 0.0;
        if (io.sidechainConnected) {
            key = clean(io.sidechain(0)[i]);
            if (pair) key = .5 * (key + clean(io.sidechain(1)[i]));
        }
        // Leave the last isolated hit in view after transport stops.
        // The first sound after a long silence opens a new window so
        // unrelated transients never become neighbours in the display.
        if (max(abs(key), max(abs(a), abs(b))) > 0.000003) {
            if (quiet > 3072) seen = 0;
            quiet = 0;
        } else
            quiet = min(3073, quiet + 1);
        if (quiet <= 3072) {
            const int here = time & 8191;
            first[here] = static_cast<float>(a);
            second[here] = static_cast<float>(b);
            guide[here] = static_cast<float>(key);
            time = (time + 1) & 268435455;
            seen = min(8192, seen + 1);
        }
        const double x = left.feed(a, waitA) * lTrim.get(trimA.at(i)) *
                         (1.0 - 2.0 * invL.step(flipA.on(), delta));
        const double y = right.feed(b, waitB) * rTrim.get(trimB.at(i)) *
                         (1.0 - 2.0 * invR.step(flipB.on(), delta));
        const double ms = src.step(decode.on(), delta);
        const double exchange = reverse.step(swap.on(), delta);
        const double u = x + y * ms;
        const double v = ms == 1.0 ? x - y : y + ms * (x - 2.0 * y);
        const double l = (1.0 - exchange) * u + exchange * v;
        const double r = (1.0 - exchange) * v + exchange * u;
        const double side = (l - r) * .5;
        const double cut = filter.step(low.on(), delta);
        const double hp = fold.high(side, corner.at(i), sampleRate());
        const double widthNow = width.at(i);
        const double extra = ((1.0 - cut) * side + cut * hp) * widthNow - side;
        const double pan = balance.at(i);
        const double db = gain.at(i);
        const double out = db <= -90.0 ? 0.0 : outGain.get(db);
        // Add only the change to the original pair. A narrow image with
        // one very small channel must survive a pass at unity bit for bit.
        const double aOut =
            (widthNow == 0.0 ? .5 * (l + r) : l + extra) * out * (1.0 - max(0.0, pan));
        const double bOut =
            (widthNow == 0.0 ? .5 * (l + r) : r - extra) * out * (1.0 + min(0.0, pan));
        ll += energy * (aOut * aOut - ll);
        rr += energy * (bOut * bOut - rr);
        lr += energy * (aOut * bOut - lr);
        const double mid = (aOut + bOut) * .5;
        const double difference = (aOut - bOut) * .5;
        cue();
        const double mono =
            audition[1] * mid + audition[2] * difference + audition[3] * aOut + audition[4] * bOut;
        const double pass = 1.0 - stop.step(mute.on(), delta);
        const double outA = pass * (audition[0] * aOut + mono + audition[5] * mid);
        const double outB = pass * (audition[0] * bOut + mono + audition[5] * difference);
        // A mono bus carries the first input. If the user chooses a
        // component explicitly it reaches the same port as in stereo.
        io[0][i] = outA;
        if (pair) io[1][i] = outB;
        lPeak.push(outA, fall, hold);
        rPeak.push(pair ? outB : outA, fall, hold);
    }
    const double scale = sqrt(max(0.0, ll * rr));
    corr.set(scale > 1e-16 ? clamp(lr / scale, -1.0, 1.0) : 0.0);
    const double dl = gainToDb(lPeak.peak), dr = gainToDb(rPeak.peak);
    peak.set(max(dl, dr));
    aHigh.set(dl);
    bHigh.set(dr);
    clock.set(time);
    available.set(seen);
    stereoIn.set(pair);
    sleeping.set(quiet > 3072);
    keyed.set(io.sidechainConnected);
}
