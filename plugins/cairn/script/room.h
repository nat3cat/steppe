// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A coincident close pair and a spaced pair above it. The side component of
// the latter hears an extra, short path past the shell. Retain a centre
// image through the two positions so a mono fold-down keeps the weight.
struct Pair {
    Path left;
    Path right;
    Stereo source;
    double low = 0.0;
    double follow = 0.0;
    double peak = 0.0;
    double gate = 0.0;
    double fold = 0.0;
    double stem = 0.0;
    double open = 0.0;
    double mainTarget = 0.0;
    double stemTarget = 0.0;

    void prepare(double rate, int index) {
        left.prepare(1.71 + 0.19 * index, rate);
        right.prepare(3.91 - 0.23 * index, rate);
        follow = 1.0 - exp(-twoPi * 420.0 / rate);
    }

    void set(bool on, bool listen, int route, bool first) {
        open = on ? 1.0 : 0.0;
        mainTarget = listen && route != 2 ? 1.0 : 0.0;
        stemTarget = listen && route != 0 ? 1.0 : 0.0;
        if (first) {
            gate = open;
            fold = mainTarget;
            stem = stemTarget;
        }
    }

    void capture(Stereo& sound, double space, double width) {
        const double centre = (sound.l + sound.r) * 0.5;
        low += follow * (centre - low);
        const double high = centre - low;
        const double wall = left.end() - right.end();
        left.send(high);
        right.send(high);
        const double side = (sound.l - sound.r) * (0.18 + 0.43 * space) + 0.145 * space * wall;
        const double nearby = centre + (0.79 - space) * 0.36 * low;
        // The drummer stays in the same place when the listener walks
        // around the kit. Turn the room pair only when it comes back.
        source.l = nearby + side;
        source.r = nearby - side;
        sound.l = nearby + width * side;
        sound.r = nearby - width * side;
    }

    void place(Stereo& sound, double level, double pan, double ramp, double release) {
        gate += ramp * (open - gate);
        fold += ramp * (mainTarget - fold);
        stem += ramp * (stemTarget - stem);
        const double gain = level <= -71.9999 ? 0.0 : gate * dbToGain(level);
        const double levelL = gain * (1.0 - max(0.0, pan));
        const double levelR = gain * (1.0 + min(0.0, pan));
        sound.l *= levelL;
        sound.r *= levelR;
        source.l *= levelL;
        source.r *= levelR;
        peak = max(peak * release, max(abs(sound.l), abs(sound.r)));
    }
};

// Rough plaster and a wood floor. The short paths return first, then feed
// the diffuse field. Each path loses the same dB per metre, so changing
// decay never moves a reflection or bends a ringing cymbal's pitch.
struct Studio {
    Array<Path, 4> wall;
    Array<Path, 8> path;
    Array<double, 8> last;
    Array<double, 8> gain;
    Array<double, 8> target;
    Array<Biquad, 2> rumble;
    Array<Biquad, 2> absorb;
    double rate = 0.0;
    double soft = 0.0;
    double desired = 0.0;
    double follow = 0.0;

    void prepare(double sr) {
        rate = sr;
        follow = 1.0 - loss(17.0, sr);
        // The first floor bounce still has weight. The diffuse field
        // loses low-mid energy in the floor and the treated corners.
        for (int c = 0; c < 2; ++c) {
            rumble[c].highpass(152.0, 0.67);
            absorb[c].highpass(323.0, 0.67);
        }
        wall[0].prepare(4.31, sr);
        wall[1].prepare(7.59, sr);
        wall[2].prepare(12.83, sr);
        wall[3].prepare(16.03, sr);
        const Array<double, 8> lengths = {18.13, 30.49, 23.31, 41.23, 28.7, 36.19, 49.15, 33.31};
        for (int i = 0; i < 8; ++i) path[i].prepare(lengths[i], sr);
    }

    void tune(double decay, double air, bool first) {
        for (int i = 0; i < 8; ++i) {
            target[i] = exp(-6907.76 * path[i].ring.size() / (rate * decay));
            if (first) gain[i] = target[i];
        }
        desired = 1.0 - exp(-twoPi * (2650.0 + 11800.0 * air) / rate);
        if (first) soft = desired;
    }

    void space(Stereo& send) {
        const double l = rumble[0].process(send.l);
        const double r = rumble[1].process(send.r);
        const double a = wall[0].end(), b = wall[1].end(), c = wall[2].end(), d = wall[3].end();
        wall[0].send(l + 0.27 * r);
        wall[1].send(r + 0.19 * l);
        wall[2].send(r - 0.35 * a);
        wall[3].send(l + 0.42 * b);
        soft += follow * (desired - soft);
        double sum = 0.0;
        for (int i = 0; i < 8; ++i) {
            last[i] += soft * (path[i].end() - last[i]);
            gain[i] += follow * (target[i] - gain[i]);
            sum += last[i];
        }
        const double common = sum * 0.25;
        const double x = 0.18 * absorb[0].process(a - 0.71 * d + 0.59 * r);
        const double y = 0.18 * absorb[1].process(b + 0.59 * c - 0.81 * l);
        for (int i = 0; i < 8; ++i) {
            const double source = i % 2 == 0 ? x : y;
            const double next = last[(i + 3) % 8] - common;
            path[i].send(gain[i] * next + (i < 4 ? source : -source));
        }
        send.l = (a + 0.71 * c - 0.53 * d) * 0.37 + (last[0] + last[3] - last[5] + last[6]) * 0.68;
        send.r = (b - 0.59 * c + 0.81 * d) * 0.37 + (last[1] - last[2] + last[4] + last[7]) * 0.68;
    }
};

struct Bus {
    double memory = 0.0;
    double attack = 0.0;
    double relax = 0.0;
    double peakL = 0.0;
    double peakR = 0.0;
    double fall = 0.0;
    double reduction = 0.0;

    void prepare(double rate) {
        attack = 1.0 - loss(8.0, rate);
        relax = 1.0 - loss(114.0, rate);
        fall = loss(311.0, rate);
    }

    double protect(double x) const {
        const double excess = abs(x) - 0.81;
        if (excess <= 0.0) return x;
        return sign(x) * (0.81 + 0.174 * tanh(excess / 0.174));
    }

    void printMix(Stereo& sound, double blend, double trim) {
        const double pressure = max(abs(sound.l), abs(sound.r));
        memory += (pressure - memory) * (pressure > memory ? attack : relax);
        const double grip = 1.0 / sqrt(1.0 + square(8.3 * memory));
        reduction = 1.0 - blend * (1.0 - grip);
        const double level =
            trim <= -71.9999 ? 0.0 : dbToGain(trim) * lerp(1.0, 1.75 * grip, blend);
        sound.l = protect(level * sound.l);
        sound.r = protect(level * sound.r);
        peakL = max(abs(sound.l), peakL * fall);
        peakR = max(abs(sound.r), peakR * fall);
    }
};
