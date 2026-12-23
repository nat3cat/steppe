// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double centreHz(int i) { return 48.0 * pow(2.0, .75 * i); }
double approach(double x, double y, double rate) { return x + clamp(y - x, -rate, rate); }
double smoothStep(double x) { return x * x * (3.0 - 2.0 * x); }
double towards(double a, double b, double k) { return abs(b - a) < 1e-10 ? b : a + (b - a) * k; }

struct LowHigh {
    Integrators lower, upper;
    double feed(double x, const Corner& low, const Corner& high) {
        return upper.pass(lower.pass(x, low, true), high, false);
    }
};

struct Passband {
    LowHigh l, r;
    Corner low, high;
    double g = 0.0, f = 0.0, gGoal = 0.0, fGoal = 0.0;
    double left = 0.0, right = 0.0, hp = 0.0, lp = 0.0;
    double hpOn = 0.0, lpOn = 0.0;
    double pole = 0.0, inc = 0.0;
    void want(double bottom, double top, double rate) {
        gGoal = warp(bottom, rate);
        fGoal = warp(top, rate);
        hpOn = bottom > 20.0 ? 1.0 : 0.0;
        lpOn = top < 22000.0 ? 1.0 : 0.0;
        pole = 1.0 - exp(-8.0 / (rate * .004));
        inc = 8.0 / (rate * .005);
    }
    void tune(bool fresh) {
        g = towards(g, gGoal, fresh ? 1.0 : pole);
        f = towards(f, fGoal, fresh ? 1.0 : pole);
        hp = approach(hp, hpOn, fresh ? 1.0 : inc);
        lp = approach(lp, lpOn, fresh ? 1.0 : inc);
        low.set(g, hp);
        high.set(f, lp);
    }
    double read(double a, double b) {
        left = l.feed(a, low, high);
        right = r.feed(b, low, high);
        return max(abs(left), abs(right));
    }
};

// Two short power integrators place the greatest weight a little
// behind the playhead. The longer wait settings let the classifier
// hear the resonant body immediately following the leading edge.
struct Resonator {
    double a = 0.0, b = 0.0, c = 0.0, d = 0.0;
    double l1 = 0.0, l2 = 0.0, r1 = 0.0, r2 = 0.0;
    double power = 0.0, energy = 0.0;
    void prepare(double rate, int i) {
        const double g = tan(pi * min(.46, centreHz(i) / rate));
        const double k = .625;
        a = 1.0 / (1.0 + g * (k + g));
        b = g * a;
        c = g * b;
        d = .5 * k * k;
    }
    double sample(double x, double& u, double& v) const {
        const double diff = x - v;
        const double band = a * u + b * diff;
        const double lp = v + b * u + c * diff;
        u = 2.0 * band - u;
        v = 2.0 * lp - v;
        return band;
    }
    void push(double l, double r, double fast, double slow) {
        const double u = sample(l, l1, l2), v = sample(r, r1, r2);
        power += fast * ((u * u + v * v) * d - power);
        energy += slow * (power - energy);
    }
};
struct Profile {
    Array<double, 12> weight;
    bool enabled = false;
    void normalize() {
        double n = 0.0;
        for (int j = 0; j < 12; ++j) n += weight[j] * weight[j];
        enabled = n > 0.0;
        if (n > 0.0) {
            const double scale = 1.0 / sqrt(n);
            for (int j = 0; j < 12; ++j) weight[j] *= scale;
        }
    }
};

struct Ear {
    Profile keep, reject;
    Array<Resonator, 12> row;
    double correlation = 0.0, fast = 0.0, slow = 0.0;
    Array<double, 12> weights;
    Buffer<double> store;
    int oldest = 0, early = 0, size = 0, now = 0;
    double confirmation = 0.0;
    void prepare(double rate, int evidence) {
        // The match runs once every eight frames. Each instant has an
        // early reading, a later one and the same pre-onset background.
        oldest = roundToInt((evidence + .013 * rate) / 8.0);
        early = roundToInt(evidence / 12.0);
        confirmation = min(1.0, evidence / (.024 * rate));
        size = oldest + 1;
        store.resize(size * 12);
        store.fill(0.0);
        fast = 1.0 - exp(-1.0 / (rate * .0042));
        slow = 1.0 - exp(-1.0 / (rate * .00336));
        for (int i = 0; i < 12; ++i) row[i].prepare(rate, i);
    }
    void match() {
        double top = 0.0;
        for (int j = 0; j < 12; ++j) top = max(top, keep.weight[j]);
        for (int j = 0; j < 12; ++j) {
            // A neighbouring loud source should not drown out a quieter
            // wanted one in the few bands where it really has energy.
            weights[j] = top > 0.0 ? sqrt(.05 + keep.weight[j] / top) : 1.0;
            keep.weight[j] *= weights[j];
            reject.weight[j] *= weights[j];
        }
        keep.normalize();
        reject.normalize();
        correlation = 0.0;
        for (int j = 0; j < 12; ++j) correlation += keep.weight[j] * reject.weight[j];
        correlation = min(1.0, correlation);
    }
    void push(double left, double right) {
        for (int j = 0; j < 12; ++j) row[j].push(left, right, fast, slow);
    }
    int at(int n) const { return (now >= n ? now - n : now + size - n) * 12; }
    double read(int offset) const {
        const int frame = at(offset), bed = at(oldest);
        double yes = 0.0, no = 0.0, norm = 0.0;
        for (int j = 0; j < 12; ++j) {
            const double current = store[frame + j];
            const double prior = store[bed + j];
            const double power = max(.05 * current, current - .9 * prior);
            const double level = sqrt(power) * weights[j];
            yes += level * keep.weight[j];
            no += level * reject.weight[j];
            norm += level * level;
        }
        if (norm < 1e-24) return keep.enabled ? 144.0 : 0.0;
        const double scale = 1.0 / sqrt(norm);
        yes = clamp(yes * scale, 0.0, 1.0);
        no = clamp(no * scale, 0.0, 1.0);
        if (!keep.enabled) return 144.0 * max(0.0, (no - .6) * 2.5);
        double cost = 190.0 * (1.0 - yes);
        if (reject.enabled) {
            // Coefficient of Keep after projecting out the competing
            // example. Bound the condition number for similar examples.
            const double scaleDown = min(.98, correlation);
            const double support = (yes - scaleDown * no) / (1.0 - scaleDown * correlation);
            cost -= 50.0 * log10(clamp(support, .01, 1.0));
        }
        return min(144.0, cost);
    }
    double penalty() {
        now = now + 1 == size ? 0 : now + 1;
        for (int j = 0; j < 12; ++j) store[12 * now + j] = max(0.0, row[j].energy);
        if (!keep.enabled && !reject.enabled) return 0.0;
        const double settled = read(0);
        if (!keep.enabled || !early) return settled;
        const double attack = read(early);
        return settled + confirmation * max(0.0, attack - settled);
    }
};
