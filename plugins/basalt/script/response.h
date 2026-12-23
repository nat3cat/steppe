// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The editor solves the same system at e^(jw), including the four weights
// of each fractional delay. No stimulus is needed. The amp and output trim
// sit outside the linear cabinet response.
struct Vector {
    double x = 0., y = 0.;
    void set(double a, double b) {
        x = a;
        y = b;
    }
    void add(const Vector& other, double gain) {
        x += gain * other.x;
        y += gain * other.y;
    }
    void times(double a, double b) {
        const double re = x * a - y * b;
        y = y * a + x * b;
        x = re;
    }
    void tone(double t, double k, bool high) {
        const double u = t * (1. - k) / k;
        const double mag = 1. / (1. + u * u);
        if (high)
            times(1. - mag, u * mag);
        else
            times(mag, -u * mag);
    }
    void velocity(double t, const Mode& m) {
        const double u = t * m.a / m.b;
        const double a = 1. - u * u, b = m.loss * u;
        const double mag = u / (a * a + b * b);
        set(mag * b, mag * a);
    }
    double power() const { return x * x + y * y; }
};

struct Wave {
    Array<double, 4> re, im;
    double t = 0., omega = 0.;
    Vector zInv;
    void pressure(const Driver& d, double hz, double rate) {
        omega = twoPi * hz / rate;
        t = tan(.5 * omega);
        Vector z, v;
        z.set(d.resistance, t / d.ge);
        Array<double, 7> x, y;
        Vector paper;
        for (int j = 0; j < 7; ++j) {
            v.velocity(t, d.mode[j]);
            z.add(v, d.back[j]);
            if (j == 0) {
                const double u = t * d.mode[j].a / d.mode[j].b;
                paper.set(-v.y * u, v.x * u);
            } else {
                x[j] = v.x * d.mode[j].loss;
                y[j] = v.y * d.mode[j].loss;
            }
        }
        const double k = d.resistance / z.power();
        zInv.set(k * z.x, -k * z.y);
        paper.x += .41 * x[1] - .38 * x[2];
        paper.y += .41 * y[1] - .38 * y[2];
        paper.tone(t, d.low, false);
        Vector focus = paper, top = paper;
        focus.tone(t, d.high, true);
        top.tone(t, d.damping, true);
        radiate(paper.x, focus.x, top.x, x, d.shade, re);
        radiate(paper.y, focus.y, top.y, y, d.shade, im);
    }
    void path(const Position& p, double rate, Vector& sum) const {
        sum.set(0., 0.);
        const double a = cos(omega), b = -sin(omega);
        for (int j = 0; j < kRays; ++j) {
            const Ray& r = p.rays[j];
            Vector u;
            u.set(r.d, 0.);
            u.times(a, b);
            u.x += r.c;
            u.times(a, b);
            u.x += r.b;
            u.times(a, b);
            u.x += r.a;
            u.times(cos(r.frames * omega), -sin(r.frames * omega));
            const int ring = idiv(j, kBearings);
            u.times(re[ring], im[ring]);
            sum.add(u, 1.);
        }
        sum.times(zInv.x, zInv.y);
        sum.tone(t, p.rumble, true);
        Vector bass = sum;
        bass.tone(t, bilinear(215., rate), false);
        sum.add(bass, p.bass);
        Vector v;
        v.velocity(t, p.presence);
        const double k = p.colour * p.presence.loss;
        sum.times(1. + k * v.x, k * v.y);
        sum.tone(t, p.ceiling, false);
        sum.tone(t, p.ceiling, false);
    }
};

constexpr int kBins = 356;
struct Plot {
    Array<double, kBins> left, right, sum;
    Array<Vector, kBins> a, b;
    double hzHigh = 16500., rate = 0., damping = -1., edge = -1., bend = -1.;
    bool pinned = false;
    int type = -1;
    Scene geometry;
    Driver speaker;
    double freq(double column) const { return 30. * pow(hzHigh / 30., column / (kBins - 1.)); }
    double column(double hz) const { return (kBins - 1.) * log2(hz / 30.) / log2(hzHigh / 30.); }
    void update(double sr, int cabinet, double brake, double brightness, double breakup,
                const Aim& x, const Aim& y, bool lock) {
        if (rate == sr && type == cabinet && damping == brake && edge == brightness &&
            bend == breakup && pinned == lock && geometry.a.matches(x) && geometry.b.matches(y))
            return;
        damping = brake;
        type = cabinet;
        rate = sr;
        hzHigh = min(16500., .46 * rate);
        pinned = lock;
        edge = brightness;
        bend = breakup;
        speaker.lastType = -1.;
        speaker.tune(type, damping, edge, bend, sr);
        geometry.prepare(sr, ceilToInt(1.4 * sr / 343.) + 12);
        geometry.radius = -1.;
        geometry.frame(x, y, pinned, speaker.radius);
        Wave w;
        for (int j = 0; j < kBins; ++j) {
            w.pressure(speaker, freq(j), rate);
            w.path(geometry.shot[geometry.current].a, rate, a[j]);
            w.path(geometry.shot[geometry.current].b, rate, b[j]);
            left[j] = .5 * gainToDb(a[j].power());
            right[j] = .5 * gainToDb(b[j].power());
        }
    }
    void blendMics(double mix, bool flip) {
        for (int i = 0; i < kBins; ++i) {
            Vector out;
            out.set(0., 0.);
            out.add(a[i], 1. - mix);
            out.add(b[i], flip ? -mix : mix);
            sum[i] = .5 * gainToDb(out.power());
        }
    }
};
