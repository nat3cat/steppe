// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Material {
    Array<double, 12> scale, reciprocal;
    double hard = -1.0, symmetry = 0.0, grip = 0.0, hold = 0.0, sag = 0.0;
    double previous = -1.0;
    double priorD = -1.0, priorA = 0.0, priorH = 0.0, priorB = 0.0, factor = 1.0;
    double follow = 0., up = 0.0, down = 0.0, decay = 0., dt = 0.;
    void prepare(double rate, int factor) {
        dt = 1000. * factor / rate;
        follow = 1.0 - exp(-dt);
        up = 1.0 - exp(-1.0 / (rate * .018));
        previous = -1.;
    }
    void tune(double firmness, double lean, double depth, double ms, double amount, double rate) {
        if (firmness != hard) {
            hard = firmness;
            for (int i = 0; i < 12; ++i) {
                scale[i] = radius(i, hard);
                reciprocal[i] = 1. / scale[i];
            }
        }
        symmetry = .63 * lean;
        grip = .95 * depth * (1.0 - abs(symmetry));
        sag = .73 * amount;
        if (ms != previous) {
            previous = ms;
            decay = dt / ms;
            hold = exp(-1000.0 / (rate * ms));
            down = 1.0 - exp(-1000.0 / (rate * (58.0 + 2.8 * ms)));
        }
    }

    // First-harmonic gain of one clipped half-cycle at a reference
    // amplitude. Calibrate without tracking the level of the music.
    double harmonic(double u) const {
        if (u >= 1.0) return 1.0;
        return (2.0 / pi) * (asin(u) + u * sqrt(1.0 - u * u));
    }
    double recover(double drive, double amount) {
        if (amount <= 0.0) return 1.0;
        if (priorD == drive && priorA == amount && priorH == hard && priorB == symmetry)
            return factor;
        priorD = drive;
        priorA = amount;
        priorH = hard;
        priorB = symmetry;
        double sum = 0.0;
        for (int j = 0; j < 12; ++j) {
            const double relative = scale[j] / (.25 * drive);
            sum += harmonic(relative * (1.0 - symmetry)) + harmonic(relative * (1.0 + symmetry));
        }
        factor = pow(clamp(24.0 / sum, 1.0, 15.848932), amount);
        return factor;
    }
};

struct Reservoir {
    double temperature = 0.0;
    void charge(double a, double b, const Material& block) {
        const double peak = max(abs(a), abs(b));
        const double target = peak * peak / (.85 + peak * peak);
        const double k = target > temperature ? block.up : block.down;
        temperature += k * (target - temperature);
    }
};

struct Shelves {
    double bottom = 1.0, top = 1.0, forward = .5, back = .5;
    double lastHz = -1.0, lastTone = -99.0;
    void tune(double emphasis, double corner, double rate) {
        if (corner == lastHz && emphasis == lastTone) return;
        lastHz = corner;
        lastTone = emphasis;
        top = dbToGain(.5 * emphasis);
        bottom = 1.0 / top;
        const double k = tan(pi * min(.42, corner / rate));
        forward = k / (1.0 + k);
        const double reverse = k * bottom / top;
        back = reverse / (1.0 + reverse);
    }
};

// A bilinear pole and zero exchange places on the way out. Only the
// nonlinear residual has to go through the reciprocal shelf.
struct Shelf {
    double state = 0.0;
    double feed(double x, double k, double lo, double hi) {
        const double d = k * (x - state);
        const double low = state + d;
        state = low + d;
        return hi * x + (lo - hi) * low;
    }
};

struct Slab {
    Motion movement;
    Orbit orbit;
    Friction fast;
    Shelf emphasis, restore;
    Array<double, 12> anchor;
    double dc = 0., previous = 0., sum = 0., loss = 0., top = 0., bottom = 0.;
    int active = 0;

    void load(double x, double drive, double follow, const Shelves& tone) {
        const double field = emphasis.feed(x, tone.forward, tone.bottom, tone.top) * drive;
        movement.push(field, follow);
    }

    double bend(const Load& m, double compliance, const Material& block) {
        const double x = m.x;
        const double under = compliance * (1. + block.symmetry);
        const double over = compliance * (1. - block.symmetry);
        const double spread = compliance * block.grip;
        Contact touch;
        touch.open(m, over, under, spread, block.hold);
        const double width = abs(x) + touch.width;
        top = max(top, x);
        bottom = max(bottom, -x);
        // The stops are ordered. A group beyond the reach of the
        // excursion can rest once all its anchors have returned.
        const double stop = min(under, over);
        double a = 0., b = 0., c = 0., d = 0.;
        for (int j = 0; j < 12; j += 4) {
            if (j >= active) {
                if (block.scale[j] * stop > width) break;
                active = j + 4;
            }
            // Read the whole group before storing any new anchor so
            // the four independent contacts can run in parallel.
            double qa = 0., qb = 0., qc = 0., qd = 0.;
            a += touch.step(block.scale[j], anchor[j], qa);
            b += touch.step(block.scale[j + 1], anchor[j + 1], qb);
            c += touch.step(block.scale[j + 2], anchor[j + 2], qc);
            d += touch.step(block.scale[j + 3], anchor[j + 3], qd);
            anchor[j] = qa;
            anchor[j + 1] = qb;
            anchor[j + 2] = qc;
            anchor[j + 3] = qd;
        }
        return ((a + b) + (c + d)) * (1. / 12.);
    }

    double push(int j, int factor, double inverse, double compliance, const Material& block) {
        // Average the change over a project interval, adding half its
        // endpoint difference to centre the result on the later frame.
        if (j == 0) sum = .5 * (inverse - 1.) * previous;
        if (j + 1 == factor) {
            previous = bend(movement.now, compliance, block);
            const double force = sum + .5 * (1. + inverse) * previous;
            const double direct = fast.sample(movement, block.follow, force, compliance);
            if (movement.blend > 0.) {
                loss = orbit.sample(movement, block.hard, compliance, block.symmetry, block.grip,
                                    block.decay, direct);
            } else {
                orbit.clear();
                loss = direct;
            }
            return movement.now.x;
        }
        Load m;
        // Undo the substep's radius correction in the residual.
        // At full slip the dry contribution still cancels exactly.
        const double scale = movement.interpolate(m, (j + 1) * inverse);
        sum += inverse * scale * bend(m, compliance, block);
        return m.x;
    }

    double loadBar(int j, double positive, double negative, const Material& block) const {
        const double x = (top - anchor[j]) * positive;
        const double y = (bottom + anchor[j]) * negative;
        return min(1., max(x, y) * block.reciprocal[j]);
    }
    void clearBars() {
        top = 0.;
        bottom = 0.;
        active = 0;
        for (int j = 0; j < 12; ++j)
            if (anchor[j] != 0.) active = j + 1;
    }
    double discharge(double dry, double inverse, double makeup, double remove, double dcRate,
                     const Shelves& tone) {
        const double wet = dry + restore.feed(loss * inverse, tone.back, tone.top, tone.bottom);
        dc += dcRate * (wet - dc);
        return (wet - dc * remove) * makeup - dry;
    }
};
