// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A new selection starts at the current mix, even halfway through
// another switch. Every intermediate set of weights sums to one.
struct FourWays {
    Array<double, 4> weight, initial;
    int prior = -1;
    double position = 1.0;
    void move(int to, double step) {
        if (to != prior) {
            for (int i = 0; i < 4; ++i) initial[i] = weight[i];
            position = prior < 0 ? 1.0 : 0.0;
            prior = to;
        } else if (position >= 1.0)
            return;
        position = min(1.0, position + step);
        const double p = smoothStep(position);
        for (int i = 0; i < 4; ++i) weight[i] = (1.0 - p) * initial[i] + (i == to ? p : 0.0);
    }
    double read(double a, double b, double c, double d) const {
        return weight[0] * a + weight[1] * b + weight[2] * c + weight[3] * d;
    }
};

struct Flight {
    int hold = 0;
    double attack = 1.0, release = 1.0;
    double rise = 1.0, fall = 1.0, ms = 1.0;
    void set(double opening, double sustain, double closing, double rate) {
        ms = .001 * rate;
        hold = roundToInt(sustain * ms);
        attack = 1.0 / max(opening * ms, 1.0);
        release = 1.0 / max(closing * ms, 1.0);
        rise = opening == 0.0 ? 1.0 : 1.0 - exp(-1.0 / (opening * ms));
        fall = 1.0 - exp(-1.0 / (closing * ms));
    }
};

struct Wings {
    GainCache riseLevel;
    double phase = 0.0, open = 0.0, cut = 0.0, shape = 0.0;
    double length = 1.0, trend = 0.0, bodyRate = 0.0, slew = 0.0;
    bool active = false, first = true, wasSharp = false;
    int held = 0, expHold = 0, protectedFrames = 0, minGap = 0;
    GainCache low, expansion, accent;
    bool hit = false;

    void prepare(double rate) {
        bodyRate = 1.0 - exp(-1.0 / (rate * .023));
        slew = 1.0 - exp(-1.0 / (rate * .00042));
        minGap = roundToInt(rate * .012);
    }
    void follow(double level, double threshold, double gap, double reset, const Flight& time) {
        const bool start = !active && level >= threshold;
        if (start || (active && level >= threshold - gap)) {
            active = true;
            held = time.hold;
        } else if (held > 0)
            --held;
        else
            active = false;
        phase = active ? min(1.0, phase + time.attack) : max(0.0, phase - time.release);
        open = smoothStep(phase);
        const double amp = dbToGain(level);
        const bool sharp = level >= threshold && amp > riseLevel.get(reset) * trend;
        hit = start || (sharp && !wasSharp && protectedFrames == 0);
        if (hit)
            protectedFrames = max(time.hold, minGap);
        else if (protectedFrames > 0)
            --protectedFrames;
        wasSharp = sharp;
        trend += bodyRate * (amp - trend);
    }
    void expand(double deficit, double slope, double amount, const Flight& time) {
        const double need = clamp(deficit * (slope - 1.0), 0.0, amount);
        if (first) cut = need;
        if (deficit <= 0.0)
            expHold = time.hold;
        else if (expHold > 0)
            --expHold;
        if (need < cut)
            cut = towards(cut, need, time.rise);
        else if (expHold == 0)
            cut = towards(cut, need, time.fall);
        cut = min(cut, amount);
        first = false;
    }
    void contour(double impact, double body, double ms, const Flight& time) {
        if (hit) length = 0.0;
        const double wanted = lerp(impact, body, smoothStep(length));
        if (phase == 0.0 || phase <= time.attack)
            shape = wanted;
        else
            shape = towards(shape, wanted, slew);
        length = min(1.0, length + 1.0 / (ms * time.ms));
    }
    double apply(double range, const FourWays& action) {
        const double floorGain = range >= 96.0 ? 0.0 : low.get(-range);
        const double gate = open >= 1.0 ? 1.0 : floorGain + open * (1.0 - floorGain);
        const double duck = open >= 1.0 ? floorGain : 1.0 - open * (1.0 - floorGain);
        return action.read(gate, cut >= 96.0 ? 0.0 : expansion.get(-cut), duck,
                           1.0 + open * (accent.get(shape) - 1.0));
    }
};
