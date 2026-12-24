// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The modes need only cover the pickup bandwidth. Interpolate the
// pickup voltages before the two nonlinear paths at the session rate.
struct Cable {
    double a = 0.0;
    double b = 0.0;
    double c = 0.0;
    double d = 0.0;

    void push(double sample) {
        a = b;
        b = c;
        c = d;
        d = sample;
    }

    double read(double t) const {
        return b +
               0.5 * t *
                   (c - a + t * (2.0 * a - 5.0 * b + 4.0 * c - d + t * (3.0 * (b - c) + d - a)));
    }
};

// Mean slope of sqrt(1 + x^2), evaluated without subtraction. This
// gives a rounded transfer curve even across a large single-sample step.
struct Valve {
    double x = 0.0;
    double base = 1.0;

    double run(double y) {
        double now = sqrt(1.0 + y * y);
        double z = (x + y) / (base + now);
        x = y;
        base = now;
        return z;
    }
};

double protect(double x) {
    if (abs(x) < 0.74) return x;
    double over = (abs(x) - 0.74) / 0.25;
    return sign(x) * (0.74 + 0.25 * over / sqrt(1.0 + over * over));
}

struct Rig {
    Cable neck;
    Cable bridge;
    Biquad neckLow, bridgeLow, presence, nose, edge, hollow, bark, top, cone, dc, brightNeck, focus;
    Biquad directNeck, directBridge, directRoll, treble, bass, warmth;
    OnePole mass, wire, thin;
    Valve clean, dirt;
    DelayLine cabinet;
    double spacing = 0.0;
    double idle = 0.0;
    double low = 0.0;
    double high = 0.0;

    void setup(double rate) {
        neckLow.highpass(69.0, 0.86);
        mass.setCutoff(328.0);
        wire.setCutoff(2500.0);
        warmth.peak(361.0, 1.52, 1.89);
        bridgeLow.highpass(119.0, 0.56);
        thin.setCutoff(31.0);
        presence.peak(135.0, 1.7, 6.5);
        nose.peak(354.0, 0.72, 4.5);
        edge.peak(539.0, 5.7, 10.6);
        hollow.peak(654.0, 4.0, -3.2);
        bark.peak(923.0, 2.4, 9.1);
        brightNeck.highShelf(1070.0, 0.69, 7.6);
        focus.peak(1155.0, 4.0, 3.2);
        top.highShelf(2070.0, 0.74, 9.8);
        cone.lowpass(min(4070.0, rate * 0.43), 1.03);
        dc.highpass(24.0, 0.63);
        directNeck.highpass(32.0, 0.76);
        directBridge.highpass(39.0, 0.73);
        directRoll.lowpass(min(4500.0, rate * 0.42), 0.79);
        treble.lowpass(1720.0, 0.77);
        bass.lowpass(380.0, 0.89);
        spacing = 0.000255 * rate;
        cabinet.prepare(ceilToInt(spacing) + 3);
        dirt.run(0.105);
        idle = dirt.run(0.105);
    }

    void push(const Magnet& sample) {
        neck.push(sample.neck);
        bridge.push(sample.bridge);
    }

    double run(double t, double blend, double colour, double amp, double heat, double split) {
        double n = neck.read(t);
        double b = bridge.read(t);
        double dryN = directNeck.process(n);
        double dryB = directBridge.process(b);
        double neckVolts = brightNeck.process(wire.lowpass(mass.lowpass(neckLow.process(n))));
        neckVolts = warmth.process(neckVolts);
        double bridgeVolts = nose.process(presence.process(thin.highpass(bridgeLow.process(b))));
        double rounded = clean.run(1.36 * heat * neckVolts) * 0.92;
        double bright = bark.process(hollow.process(edge.process(bridgeVolts)));
        double fuzz = dirt.run(7.4 * heat * bright + 0.105) - idle;
        cabinet.push(cone.process(top.process(focus.process(fuzz * 0.210))));
        double neckGain = (1.0 - blend) * (1.0 + split);
        double bridgeGain = blend * (1.0 - split);
        double trim = 1.0 / sqrt(heat);
        double wet = trim * (neckGain * rounded + bridgeGain * cabinet.read(spacing));
        double dry = directRoll.process(0.88 * (neckGain * dryN + bridgeGain * dryB));
        low = neckGain * lerp(dryN, trim * rounded, amp);
        high = bridgeGain * lerp(dryB, trim * cabinet.read(spacing), amp);
        double full = lerp(dry, wet, amp);
        double body = treble.process(full);
        double dark = bass.process(full);
        double x =
            colour < 0.5 ? lerp(dark, body, colour * 2.0) : lerp(body, full, colour * 2.0 - 1.0);
        return dc.process(x);
    }
};
