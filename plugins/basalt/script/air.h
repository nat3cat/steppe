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

struct Radiation {
    Buffer<double> ring;
    int size = 1, at = 0;
    void prepare(double rate) {
        size = ceilToInt(1.4 * rate / 343.) + 12;
        ring.resize(8 * size);
        ring.fill(0.);
    }
    void write(const Motor& speaker) {
        at = at + 1 == size ? 0 : at + 1;
        for (int i = 0; i < 4; ++i) {
            const int k = (2 * i) * size + at;
            ring[k] = speaker.source[i];
            ring[k + size] = speaker.source[i];
        }
    }
};

// Store the four Lagrange weights with the distance. Motion exchanges
// snapshots, keeping the pitch steady even on long moves.
struct Ray {
    int offset = 0, frames = 0;
    double a = 0., b = 0., c = 0., d = 0.;
    void set(double seconds, double gain, double rate, int index, int size) {
        const double t = seconds * rate;
        const int n = clamp(floorToInt(t) - 1, 0, size - 4);
        const double u = t - n;
        frames = n;
        offset = (2 * index + 1) * size - n;
        a = -gain * (u - 1.) * (u - 2.) * (u - 3.) / 6.;
        b = gain * u * (u - 2.) * (u - 3.) * .5;
        c = -gain * u * (u - 1.) * (u - 3.) * .5;
        d = gain * u * (u - 1.) * (u - 2.) / 6.;
    }
    double read(const Radiation& cone) const {
        const int k = offset + cone.at;
        return a * cone.ring[k] + b * cone.ring[k - 1] + c * cone.ring[k - 2] +
               d * cone.ring[k - 3];
    }
};

struct Position {
    Array<Ray, kRays> rays;
    double bass = 0., colour = 0., ceiling = 0., rumble = 0.;
    Mode presence;
    void locate(const Grille& g, int mic, double offset, double rate, int size) {
        for (int i = 0; i < kRays; ++i)
            rays[i].set((g.route[i] + offset) / 343., g.weight[i], rate, idiv(i, kBearings), size);
        bass = g.proximity;
        colour = mic == 0 ? 1.18 : mic == 1 ? .3 : .46;
        presence.tune(mic == 0 ? 4320. : mic == 1 ? 1720. : 8100., mic == 0 ? 1.65 : 1.12, rate);
        ceiling = bilinear(mic == 0 ? 8100. : mic == 1 ? 4620. : 16300., rate);
        rumble = bilinear(mic == 0 ? 66. : mic == 1 ? 29. : 43., rate);
    }
    double read(const Radiation& source) const {
        double x = 0.;
        for (int j = 0; j < kRays; ++j) x += rays[j].read(source);
        return x;
    }
};

struct Microphone {
    Motion bell;
    Capacitor bass, hp, lp, lp2;
    double low = 0.;
    void prepare(double rate) { low = bilinear(215., rate); }
    double take(const Radiation& cone, const Position& p, const Position& old, double t) {
        const double y = p.read(cone);
        const double x = t >= 1. ? y : lerp(old.read(cone), y, t);
        const double level = lerp(old.bass, p.bass, t);
        const double a = hp.high(x, lerp(old.rumble, p.rumble, t));
        const double b = a + level * bass.low(a, low);
        const double c =
            b + lerp(old.colour, p.colour, t) * p.presence.loss * bell.step(b, p.presence);
        const double limit = lerp(old.ceiling, p.ceiling, t);
        return lp2.low(lp.low(c, limit), limit);
    }
};

struct Stage {
    Position a, b;
};
struct Scene {
    Array<Stage, 2> shot;
    int current = 0, size = 0;
    Aim a, b;
    Grille left, right;
    double rate = 0., radius = -1., mix = 1., fade = 1.;
    bool locked = true;

    void prepare(double sr, int length) {
        rate = sr;
        size = length;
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
        const double ref = pin ? max(left.centre, right.centre) : 0.;
        current = 1 - current;
        shot[current].a.locate(left, a.mic, max(0., ref - left.centre), rate, size);
        shot[current].b.locate(right, b.mic, max(0., ref - right.centre), rate, size);
        mix = first ? 1. : 0.;
    }
    void advance() { mix = min(1., mix + fade); }
};
