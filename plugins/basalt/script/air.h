// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kBearings = 8;
constexpr int kRays = 4 * kBearings;

// Four rings radiate into free space. Points mirrored in the microphone's
// meridian have the same path length and angle of incidence.
struct Aim {
    int mic = -1;
    double radius = 0., distance = 0., tilt = 0.;
    void move(int kind, double offset, double depth, double angle) {
        mic = kind;
        radius = offset;
        distance = depth;
        tilt = angle;
    }
    bool matches(const Aim& a) const {
        return a.mic == mic && a.radius == radius && a.distance == distance && a.tilt == tilt;
    }
};

struct Grille {
    Array<double, kRays> route, weight;
    double centre = 0., shortest = 0., longest = 0., proximity = 0.;
    void measure(const Aim& a, double radius) {
        const Array<double, 4> radial = {.161, .379, .628, .879};
        const Array<double, 4> area = {.0625, .1875, .3125, .4375};
        const Array<double, 4> recess = {.228, .241, .145, .046};
        const double angle = a.tilt * pi / 180., along = cos(angle), across = sin(angle);
        const double x = a.radius * radius;
        double mass = 0.;
        centre = 0.;
        shortest = 2.;
        longest = 0.;
        for (int i = 0; i < 4; ++i) {
            const double r = radial[i] * radius;
            const double z = a.distance + recess[i] * radius;
            for (int j = 0; j < kBearings; ++j) {
                const double dx = x - r * cos((j + .5) * pi / kBearings);
                const double length = sqrt(z * z + r * r + x * (2. * dx - x));
                const double incidence = (z * along + dx * across) / length;
                const double pattern = a.mic == 1 ? incidence : .5 + .5 * incidence;
                const double w = area[i] / length;
                const int k = kBearings * i + j;
                route[k] = length;
                weight[k] = w * pattern;
                mass += w;
                centre += w * length;
                shortest = min(shortest, length);
                longest = max(longest, length);
            }
        }
        centre /= mass;
        for (int i = 0; i < kRays; ++i) weight[i] /= mass;
        proximity = (a.mic == 1 ? 1.61 : a.mic == 2 ? .31 : .81) * .068 / (.043 + a.distance);
    }
};

// Even the longest path across the deep cabinet at 768 kHz fits in
// 2048 frames. Keep the four ring pressures together at each arrival.
constexpr int kHistory = 2048;
struct Radiation {
    Array<Array<double, 4>, kHistory> ring;
    int at = 0;
    void write(const Motor& speaker) {
        at = (at + 1) & (kHistory - 1);
        ring[at] = speaker.source;
    }
};

// Store the four Lagrange weights with the distance. Motion exchanges
// snapshots, keeping the pitch steady even on long moves.
struct Ray {
    int frames = 0;
    double a = 0., b = 0., c = 0., d = 0.;
    void set(double seconds, double gain, double rate) {
        const double t = seconds * min(768000., rate);
        const int n = clamp(floorToInt(t) - 1, 0, kHistory - 4);
        const double u = t - n;
        frames = n;
        a = -gain * (u - 1.) * (u - 2.) * (u - 3.) / 6.;
        b = gain * u * (u - 2.) * (u - 3.) * .5;
        c = -gain * u * (u - 1.) * (u - 3.) * .5;
        d = gain * u * (u - 1.) * (u - 2.) / 6.;
    }
};

struct Position {
    Array<Ray, kRays> rays;
    Array<Array<double, 4>, 4 * kRays> tap;
    Array<int, 4 * kRays> index;
    int count = 0;

    // Many rays hit the same sample. Collect one vector of ring
    // pressures per arrival and skip empty stretches between them.
    void collect(Array<int, kHistory>& bins, int frame, int ring, double value) {
        int k = bins[frame] - 1;
        if (k < 0) {
            k = count;
            ++count;
            bins[frame] = count;
            index[k] = frame;
            tap[k].fill(0.);
        }
        tap[k][ring] += value;
    }
    double bass = 0., colour = 0., ceiling = 0., rumble = 0.;
    Mode presence;
    void locate(const Grille& g, int mic, double offset, double rate) {
        count = 0;
        Array<int, kHistory> bins;
        for (int i = 0; i < kRays; ++i) {
            Ray& r = rays[i];
            r.set(max(0., g.route[i] + offset) / 343., g.weight[i], rate);
            const int ring = idiv(i, kBearings);
            collect(bins, r.frames, ring, r.a);
            collect(bins, r.frames + 1, ring, r.b);
            collect(bins, r.frames + 2, ring, r.c);
            collect(bins, r.frames + 3, ring, r.d);
        }
        bass = g.proximity;
        colour = mic == 0 ? 1.18 : mic == 1 ? .3 : .46;
        presence.tune(mic == 0 ? 4320. : mic == 1 ? 1720. : 8100., mic == 0 ? 1.65 : 1.12, rate);
        ceiling = bilinear(mic == 0 ? 8100. : mic == 1 ? 4620. : 16300., rate);
        rumble = bilinear(mic == 0 ? 66. : mic == 1 ? 29. : 43., rate);
    }
    double read(const Radiation& source) const {
        double a = 0., b = 0., c = 0., d = 0.;
        const int n = min(4 * kRays, count);
        for (int j = 0; j < n; ++j) {
            const Array<double, 4>& x = source.ring[(source.at - index[j]) & (kHistory - 1)];
            a += tap[j][0] * x[0];
            b += tap[j][1] * x[1];
            c += tap[j][2] * x[2];
            d += tap[j][3] * x[3];
        }
        return a + b + c + d;
    }
};

struct Microphone {
    Motion bell;
    Capacitor bass, hp, lp, lp2;
    double low = 0.;
    void prepare(double rate) { low = bilinear(215., rate); }
    double take(const Radiation& cone, const Position& p, const Position& old, double t) {
        double x = p.read(cone), level = p.bass, corner = p.rumble;
        double colour = p.colour, limit = p.ceiling;
        if (t < 1.) {
            x = lerp(old.read(cone), x, t);
            level = lerp(old.bass, level, t);
            corner = lerp(old.rumble, corner, t);
            colour = lerp(old.colour, colour, t);
            limit = lerp(old.ceiling, limit, t);
        }
        const double a = hp.high(x, corner);
        const double b = a + level * bass.low(a, low);
        const double c = b + colour * p.presence.loss * bell.step(b, p.presence);
        return lp2.low(lp.low(c, limit), limit);
    }
};

struct Stage {
    Position a, b;
};
struct Scene {
    Array<Stage, 2> shot;
    int current = 0;
    Aim a, b;
    Grille left, right;
    double rate = 0., radius = -1., mix = 1., fade = 1.;
    bool locked = true;

    void prepare(double sr) {
        rate = sr;
        fade = 1. / (.006 * sr);
    }
    void frame(const Aim& x, const Aim& y, bool pin, double cone) {
        if (mix < 1. || (a.matches(x) && b.matches(y) && locked == pin && cone == radius)) return;
        const bool first = radius < 0.;
        a = x;
        b = y;
        locked = pin;
        radius = cone;
        left.measure(a, cone);
        right.measure(b, cone);
        // The listener needs the *difference* in flight times. Put the
        // first wavefront at zero after optionally matching the centroids.
        const double da = pin ? -left.centre : 0., db = pin ? -right.centre : 0.;
        const double origin = min(left.shortest + da, right.shortest + db);
        current = 1 - current;
        shot[current].a.locate(left, a.mic, da - origin, rate);
        shot[current].b.locate(right, b.mic, db - origin, rate);
        mix = first ? 1. : 0.;
    }
    void advance() { mix = min(1., mix + fade); }
};
