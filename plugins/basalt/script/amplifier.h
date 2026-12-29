// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kDelay = 1;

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
    double follow = 0., reserve = 0.;
    double rate = 48000., attack = 0., release = 0., link = 0., cap = 0., bright = 0.;
    double input = 1., low = 0., high = 0., bass = 0., middle = 0., treble = 0.;
    double roll = 0., squeeze = 0., power = 1., bias = 0.;
    double last = -1., lastMid = -200., lastBass = -200., lastHigh = -200., lastTight = -1.;
    double attackSag = 0., releaseSag = 0., two = 0., three = 0., on = 0.;
    Mode shape;
    GainCache drive, master;

    void prepare(double projectRate, int factor) {
        rate = projectRate * factor;
        last = -1.;
        lastTight = -1.;
        lastHigh = -200.;
        lastBass = -200.;
        follow = 1. - exp(-1. / (.00052 * projectRate));
        reserve = 1. - exp(-1. / (.0028 * rate));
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
        bias = .46 * lean;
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

// A single centred difference serves every stage. The second coordinate
// measures how far the voltage is travelling, in the same units as x.
// Passing it through the same filters keeps the two in quadrature on a
// sustained note. Only x drives the speaker.
struct Swing {
    double x = 0., d = 0.;
};

struct Pickup {
    Swing before, now;
    double energy = 0., adjacent = 0., skew = 0., shade = 0.;
    void load(double x, double next, const Circuit& p) {
        before = now;
        now.x = x;
        // On a sinusoid the mean of the neighbours is x cos(w). At
        // high frequencies the difference shrinks again as Nyquist
        // approaches. Correct its scale, with a bounded wideband gain.
        energy += p.follow * (x * x - energy);
        adjacent += p.follow * (.5 * x * (before.x + next) - adjacent);
        const double c = clamp((adjacent + 1.e-18) / (energy + 1.e-18), -1., 1.);
        const double w = max(0., c);
        skew = p.bias * w * w * (3. - 2. * w);
        const double t = clamp((.9 - c) * 4., 0., 1.);
        shade = t * t * (3. - 2. * t);
        const double width = c > .6 ? 1.25 : 1. / sqrt(max(.04, 1. - c * c));
        // A first hit must not begin charging a biased grid one
        // sample early, even across several internal circuit steps.
        now.d = x == 0. && before.x == 0. ? 0. : .5 * width * (next - before.x);
    }
};

// On high chords the grid can reopen at every beat between notes.
// Estimate an upper excursion from two smoothed moments of the load.
// A single note with constant load needs no extra reserve. A new hit
// always uses at least the instantaneous load, even during the attack.
struct Headroom {
    double first = 0., second = 0., mean = 0., meanSquare = 0.;
    double load(double x, double amount, const Circuit& p) {
        if (amount == 0.) {
            first = 0.;
            second = 0.;
            mean = 0.;
            meanSquare = 0.;
            return x;
        }
        first += p.reserve * (x - first);
        mean += p.reserve * (first - mean);
        second += p.reserve * (x * x - second);
        meanSquare += p.reserve * (second - meanSquare);
        const double expected = mean + 2.8 * sqrt(max(0., meanSquare - mean * mean));
        return lerp(x, max(x, expected), amount);
    }
};

struct Grid {
    Headroom demand;
    Swing charge;
    Capacitor coupling, shunt;
    void stage(Swing& s, double amount, double gain, double bias, double shade, const Circuit& p) {
        const double u = s.x * gain - charge.x;
        const double v = s.d * gain - charge.d;
        // A fast crossing spends some of the available swing on motion.
        // Both coordinates see the same gain, even when the grid blocks.
        const double g = 1. / sqrt(1. + demand.load(u * u + v * v, shade, p));
        const double x = u * g, d = v * g;
        const double lean = 1. - bias * x;
        const double y = coupling.high(x * lean, p.link);
        const double z = shunt.high(d * lean, p.link);
        const double over = 1. - g;
        const double rise = lerp(p.release, p.attack, over * over);
        charge.x += rise * (.4 * (x + .5 * bias) * over - charge.x);
        charge.d += rise * (.4 * d * over - charge.d);
        s.x = amount == 1. ? y : lerp(s.x, y, amount);
        s.d = amount == 1. ? z : lerp(s.d, z, amount);
    }
};

struct Rails {
    double loss = 0.;
    double voltage(const Circuit& p) const { return 1. - p.squeeze * loss; }
    void draw(double l, double r, const Circuit& p) {
        const double load = .5 * (l + r);
        const double target = load / (.18 + load);
        loss += (target > loss ? p.attackSag : p.releaseSag) * (target - loss);
    }
};

struct Network {
    Capacitor tight, plate, bypass, lows, highs;
    Motion mid;
    double feed(double x, const Circuit& p) { return plate.low(tight.high(x, p.roll), p.bright); }
    double bite(double x, const Circuit& p) { return x + p.two * .65 * bypass.high(x, p.roll); }
    double tone(double w, const Circuit& p) {
        const double a = w + p.bass * lows.low(w, p.low);
        const double b = a + p.middle * mid.step(a, p.shape);
        return (b + p.treble * highs.high(b, p.high)) * p.power;
    }
};

struct Amplifier {
    Pickup lead;
    Network signal, motion;
    Capacitor dc;
    Grid one, two, three;
    Headroom pair;
    double current = 0., out = 0., previous = 0., sum = 0.;

    void disconnect(bool twin, bool stack) {
        Grid cold;
        if (twin) {
            two = cold;
            signal.bypass.state = 0.;
            motion.bypass.state = 0.;
        }
        if (stack) three = cold;
    }

    double run(double x, double d, const Circuit& p, double voltage) {
        Swing s;
        s.x = signal.feed(x, p);
        s.d = motion.feed(d, p);
        one.stage(s, 1., p.input, lead.skew, lead.shade, p);
        if (p.two > 0.) {
            s.x = signal.bite(s.x, p);
            s.d = motion.bite(s.d, p);
            two.stage(s, p.two, 3.1, -.77 * lead.skew, lead.shade, p);
            if (p.three > 0.) three.stage(s, p.three, 3.8, .64 * lead.skew, lead.shade, p);
        }
        const double a = signal.tone(s.x, p), b = motion.tone(s.d, p);
        const double load = a * a + b * b;
        current = load;
        return dc.high(a * voltage / sqrt(voltage * voltage + pair.load(load, lead.shade, p)),
                       p.cap);
    }

    // Advance the circuit between two known points. Average the output
    // over the interval and return half the endpoint change to centre it
    // on the later sample. A ramp then arrives exactly on time.
    void step(int j, int factor, double inverse, const Circuit& p, double voltage) {
        if (factor == 1) {
            out = run(lead.now.x, lead.now.d, p, voltage);
            previous = out;
            return;
        }
        const double t = (j + 1) * inverse;
        const double x = lerp(lead.before.x, lead.now.x, t);
        const double d = lerp(lead.before.d, lead.now.d, t);
        const double y = run(x, d, p, voltage);
        if (j == 0) sum = .5 * (inverse - 1.) * previous;
        if (j + 1 == factor) {
            out = sum + .5 * (1. + inverse) * y;
            previous = y;
        } else
            sum += inverse * y;
    }
};
