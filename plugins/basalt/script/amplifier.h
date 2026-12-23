// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Integrate the valve over the triangle spanned by three successive
// inputs. At fixed radius r the curvature is r*u*(1+.5/(1+u^2))/sqrt(1+u^2).
// Twice the second divided difference of G gives this average,
// where G(x)=.75*r^2*x*(sqrt(1+u^2)-1), u=x/(1.5*r). The linear
// limit is (x+y+z)/3. Its delay is one sample.
struct Valve {
    double old = 0., older = 0.;
    double grad(double a, double b, double ra, double rb, double u, double v, double s,
                double t) const {
        // For two points on one branch, factor out (a-b) analytically.
        if (ra == rb) return ra * ra * (u * u / (1. + s) + v * (u + v) / (s + t));
        return (ra * ra * a * u * u / (1. + s) - rb * rb * b * v * v / (1. + t)) / (a - b);
    }
    double step(double z, double bias) {
        const double x = older, y = old;
        older = y;
        old = z;
        const double a = x < 0. ? 1. + bias : 1. - bias;
        const double b = y < 0. ? 1. + bias : 1. - bias;
        const double c = z < 0. ? 1. + bias : 1. - bias;
        const double u = x / (1.5 * a), v = y / (1.5 * b), w = z / (1.5 * c);
        const double s = sqrt(1. + u * u), t = sqrt(1. + v * v), h = sqrt(1. + w * w);
        if (a == b && a == c) {
            // Since s(u)^2 = 1 + u^2, (s0+s2) * s[0,1,2] +
            // s[0,1]*s[1,2] = 1. Neither division is by a difference.
            const double d = (u + v) / (s + t), e = (v + w) / (t + h);
            return a * (d + w * (1. - d * e) / (s + h));
        }
        // The divided difference is symmetric in its arguments. Put
        // the two most distant inputs on the outside.
        const double xy = abs(x - y), yz = abs(y - z), xz = abs(x - z);
        if (xz >= xy && xz >= yz)
            return 1.5 * (grad(x, y, a, b, u, v, s, t) - grad(y, z, b, c, v, w, t, h)) / (x - z);
        if (xy >= yz)
            return 1.5 * (grad(x, z, a, c, u, w, s, h) - grad(z, y, c, b, w, v, h, t)) / (x - y);
        return 1.5 * (grad(y, x, b, a, v, u, t, s) - grad(x, z, a, c, u, w, s, h)) / (y - z);
    }
};

struct Capacitor {
    double state = 0.;
    double low(double x, double a) {
        const double v = (x - state) * a;
        const double y = v + state;
        state = v + y;
        return y;
    }
    double high(double x, double a) { return x - low(x, a); }
};
double bilinear(double hz, double rate) {
    const double x = tan(pi * min(.42, hz / rate));
    return x / (1. + x);
}

struct Mode {
    double a = 0., b = 0., c = 0., loss = 0.;
    void tune(double hz, double q, double rate) {
        const double g = tan(pi * min(.43, hz / rate));
        loss = 1. / q;
        a = 1. / (1. + g * (g + loss));
        b = a * g;
        c = b * g;
    }
};

struct Motion {
    double velocity = 0., position = 0.;
    double offset(const Mode& m) const { return velocity * m.a - position * m.b; }
    double step(double x, const Mode& m) {
        const double left = x - position;
        const double v = velocity * m.a + m.b * left;
        const double s = position + m.b * velocity + m.c * left;
        velocity += 2. * (v - velocity);
        position += 2. * (s - position);
        return v;
    }
    double positionNow(double x, const Mode& m) const {
        return position + m.b * velocity + m.c * (x - position);
    }
};

struct Circuit {
    double rate = 48000., attack = 0., release = 0., link = 0., cap = 0., bright = 0.;
    double input = 1., low = 0., high = 0., bass = 0., middle = 0., treble = 0.;
    double roll = 0., squeeze = 0., power = 1., bias = 0.;
    double last = -1., lastMid = -200., lastBass = -200., lastHigh = -200., lastTight = -1.;
    double attackSag = 0., releaseSag = 0., two = 0., three = 0., on = 0.;
    Mode shape;
    GainCache drive, master;

    void prepare(double workRate) {
        rate = workRate;
        link = bilinear(24., rate);
        cap = bilinear(8., rate);
        bright = bilinear(7200., rate);
        attack = 1. - exp(-1. / (.00062 * rate));
        release = 1. - exp(-1. / (.038 * rate));
        attackSag = 1. - exp(-1. / (.009 * rate));
        releaseSag = 1. - exp(-1. / (.126 * rate));
    }
    void tune(double gain, double cutoff, double lean, double l, double m, double hz, double h,
              double db, double sag) {
        input = drive.get(gain);
        power = master.get(db);
        bias = .58 * lean;
        squeeze = .63 * sag;
        if (lastTight != cutoff) {
            lastTight = cutoff;
            roll = bilinear(cutoff, rate);
        }
        if (lastBass != l) {
            lastBass = l;
            bass = dbToGain(l) - 1.;
            low = bilinear(170. / sqrt(bass + 1.), rate);
        }
        if (lastHigh != h) {
            lastHigh = h;
            treble = dbToGain(h) - 1.;
            high = bilinear(1900. * sqrt(treble + 1.), rate);
        }
        if (lastMid != m || last != hz) {
            lastMid = m;
            last = hz;
            const double gainMid = dbToGain(m);
            shape.tune(hz, .69 * sqrt(gainMid), rate);
            middle = (gainMid - 1.) * shape.loss;
        }
    }
    double move(double x, bool enable, double step) const {
        return enable ? min(1., x + step) : max(0., x - step);
    }
    void select(int mode, double step) {
        on = move(on, mode > 0, step);
        two = move(two, mode >= 2, step);
        three = move(three, mode >= 3, step);
    }
};

struct Grid {
    Valve valve;
    double charge = 0., prev = 0., old = 0.;
    Capacitor coupling;
    double stage(double x, double amount, double gain, double bias, const Circuit& p) {
        const double u = x * gain;
        const double v = u - charge;
        const double y = valve.step(v, bias);
        // Excess over either grid threshold charges the coupling
        // capacitor. The valve conducts only into that half of the cycle.
        const double over = u - clamp(u, -1. - bias, 1. - bias);
        const double goal = .6 * over / (1. + abs(over));
        const double k = abs(goal) > abs(charge) ? p.attack : p.release;
        charge += k * (goal - charge);
        const double plain = (prev + old + x) / 3.;
        prev = old;
        old = x;
        return lerp(plain, coupling.high(y, p.link), amount);
    }
};

struct Rails {
    double loss = 0.;
    double voltage(const Circuit& p) const { return 1. - p.squeeze * loss; }
    void draw(double l, double r, const Circuit& p) {
        const double load = .5 * (abs(l) + abs(r));
        const double target = load / (.27 + load);
        loss += (target > loss ? p.attackSag : p.releaseSag) * (target - loss);
    }
};

struct Amplifier {
    Oversampler converter;
    Capacitor tight, plate, bypass, lows, highs, dc;
    Motion mid;
    Grid one, two, three;
    Valve pair;
    double current = 0.;
    Array<double, 8> pad;
    int at = 0, count = 0;

    void prepare(int factor) {
        converter.prepare(factor, Oversampler::Phase::Linear);
        count = max(0, factor - 4);
    }
    void run(int j, const Circuit& p, double voltage) {
        const double x = tight.high(converter.sample(j), p.roll);
        const double y = one.stage(plate.low(x, p.bright), 1., p.input, p.bias, p);
        const double bite = y + p.two * .65 * bypass.high(y, p.roll);
        const double z = two.stage(bite, p.two, 3.1, -.77 * p.bias, p);
        const double w = three.stage(z, p.three, 3.8, .64 * p.bias, p);
        const double a = w + p.bass * lows.low(w, p.low);
        const double b = a + p.middle * mid.step(a, p.shape);
        const double c = b + p.treble * highs.high(b, p.high);
        current = c * p.power;
        // The output pair has common headroom but equal and opposite knees.
        const double v = pair.step(current / voltage, 0.);
        double s = dc.high(v * voltage, p.cap);
        if (count > 0) {
            const double next = pad[at];
            pad[at] = s;
            s = next;
            at = at + 1 == count ? 0 : at + 1;
        }
        converter.set(j, s);
    }
};
