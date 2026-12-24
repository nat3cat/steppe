// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Effective bell cut-on, two resonant bands, mouthpiece loss and direct lip
// motion. Frequencies are in Hz. See the fit for the measured constraints.
struct Column {
    double width = 0.0, cutoff = 0.0, lip = 0.0, loss = 0.0;
    double centre = 0.0, height = 0.0, focus = 0.0;
    double upper = 0.0, edge = 0.0, ring = 0.0;
    double rejection = 0.0, shock = 0.0;
    double throat = 0.0, neck = 237.0, throatQ = 1.95;
    bool conical = false;

    void shape(double spread, double bell, double core, double damping, double f1, double g1,
               double q1, double f2, double g2, double q2) {
        width = spread;
        cutoff = bell;
        lip = core;
        loss = damping;
        centre = f1;
        height = g1;
        focus = q1;
        upper = f2;
        edge = g2;
        ring = q2;
    }

    void set(int kind, int mute, double hz, double drive, double opening, double size,
             bool bandstand) {
        // Ease the change from a round front to a sharply steepening one.
        const double extra = drive > 1.07 ? drive - 1.0 : sq(max(0.0, drive - 0.93)) / 0.28;
        const double d = clamp(drive - extra, 0.0, 1.0);
        const double f = min(hz, 1050.0);
        const double stem = family(kind, 1.0, 0.64, 0.70, 0.43);
        conical = kind == 1;
        rejection = 0.0;
        throat = 0.0;
        if (kind == 0) {
            const double bright = ease((f - 280.0) / 310.0);
            const double middle = 1.0 / (1.0 + sq(2.4 * (f / 493.0 - 493.0 / f)));
            const double core = .29 + 1.66 * middle - .18 * ease((f - 614.) / 208.);
            shape(lerp(535. - .14 * min(f, 380.) + .98 * min(f, 230.), 160.0 + 4.2 * f, d),
                  lerp(265.0, 784.0 + 170.0 * bright, d), lerp(core, 2.75 - 0.36 * bright, d),
                  4330.0, 216.0, 1.34, 4.0, 1460.0, 0.4 + 0.63 * bright, 2.8);
        } else if (kind == 1) {
            const double core = lerp(2.94, 9.85, ease((f - 207.0) / 62.0));
            shape(lerp(345.0, 360.0 + 1.08 * f, d), 251.0 + 51.0 * ease((123.0 - f) / 60.0),
                  0.22 + core * sq(1.0 - d), 3100.0, 509.0, 4.23, 2.85, 1120.0, 0.71, 3.7);
            if (mute == 0) throat = 2.53 * ease((f - 54.0) / 49.0) * ease((190.0 - f) / 63.0);
        } else if (bandstand) {
            // The closer tenor has two distinct maxima, both below
            // the sharp cut-on of its smaller bell. At low pressure
            // a small leak carries a strong fundamental past this load.
            shape(lerp(176. + 1.8 * f, 832. + .53 * f, d), lerp(813., 1400., d), lerp(29.8, 5.2, d),
                  14900., 422., 2.33, 3.22, 757., 1.89, 2.27);
        } else if (kind == 2) {
            shape(lerp(291.0, 402.0 + 1.98 * f, d), 124.0, 0.81 * (1.0 - d), 6700.0, 630.0, 3.0,
                  1.07, 3550.0, 2.65, 0.46);
        } else {
            // The tuba radiates very little of the lip's own motion near
            // the pedal. At the top of the compass it almost sings alone.
            const double core = 2.85 + 15.8 * sq(1.0 - d) * ease((f - 51.0) / 40.0);
            if (mute == 0) {
                neck = 113.;
                throatQ = 1.32;
                throat = 4.05 * ease((84. - f) / 31.);
            }
            shape(lerp(250.0, 213.0 + min(650.0, 4.8 * f), d), lerp(201.0, 290.0, d), core, 3310.0,
                  235.0, 2.66, 1.70, 458.0, 0.81, 1.62);
        }
        // A mute changes both load and radiation. The narrow neck of the
        // wah leaves a low leak, a deep rejection and a bright cavity band.
        if (mute == 1) {
            conical = false;
            shape(lerp(425.0 * stem + 1.45 * f, 365.0 * stem + 4.85 * f, d), 900.0 * stem,
                  lerp(1.3, 0.45, d), 11700.0 * stem, 5160.0 * stem, 2.45 + 0.8 * d, 0.69,
                  2040.0 * stem, 2.3 - 0.25 * d, 4.25);
        } else if (mute == 2) {
            conical = false;
            shape(lerp(570.0 * stem + 2.05 * f, 425.0 * stem + 15.0 * f, d), 286.0 * stem, 0.1,
                  17400.0 * stem, 266.0 * stem, 14.25 - 0.95 * d, 3.6, 2520.0 * stem,
                  4.7 - 2.55 * d, 3.9);
            rejection = 1250.0 * stem;
        } else if (mute == 3) {
            conical = true;
            const double cup = family(kind, 1.56, 1.0, 0.95, 0.58);
            const double stop = 1.0 - sq(1.0 - d);
            shape(lerp(481.0 * cup, 180.0 * cup + 5.19 * f, stop), 283.0 * cup,
                  0.21 + 1.82 * (1.0 - d), 4480.0 * cup, 581.0 * cup, 1.21 + 1.8 * d, 3.1,
                  1100.0 * cup, 5.5, 4.0);
            rejection = 957.0 * cup;
        }
        const double shift = exp2(0.96 * (opening - 0.5)) * size;
        const double blast = family(kind, 4.4, 1.24, 4.3, 2.0);
        shock = extra * family(kind, 2.6, 0.91, 2.9, 1.0);
        if (mute == 2) shock += 2.15 * d * ease((f / stem - 290.0) / 210.0);
        width *= (1.0 + blast * extra) * clamp(1.0 + 1.8 * min(drive, 0.0), 0.35, 1.0);
        cutoff *= shift;
        centre *= size;
        upper *= shift;
        rejection *= shift;
        loss *= shift;
        edge *= 0.45 + 1.1 * opening + extra;
        if (mute == 2) height *= 1.75 - 1.5 * opening;
    }
};

struct Partial {
    double x = 0.0, y = 0.0, dx = 0.0, dy = 0.0;
    double targetX = 0.0, targetY = 0.0;
    double storedX = 0.0, storedY = 0.0;

    // Air already in the pipe still rings at the bore frequency as
    // the lip bends away. Solve a forced, damped resonator in each
    // partial's rotating frame. Backward Euler makes a sudden pitch
    // change dissipate the old standing wave.
    void respond(double dt, double offset, double f, double scale, double fraction) {
        const double a = dt * (51. + .108 * f);
        const double b = twoPi * dt * offset;
        const double inv = 1. / (sq(1. + a) + b * b);
        const double u = storedX + a * scale * targetX;
        const double v = storedY + a * scale * targetY;
        storedX = ((1. + a) * u - b * v) * inv;
        storedY = ((1. + a) * v + b * u) * inv;
        targetX = lerp(scale * targetX, storedX, fraction);
        targetY = lerp(scale * targetY, storedY, fraction);
    }

    // The phase turns most rapidly at an impedance maximum. Short internal
    // reflections make the response uneven as valves or slide move.
    double excite(const Column& c, double n, double f, double front, double echo, double seat) {
        const double a = c.focus * (f / c.centre - c.centre / f);
        const double b = c.ring * (f / c.upper - c.upper / f);
        const double ratio2 = sq(c.cutoff / f);
        const double roll = c.conical ? sq(ratio2) : ratio2;
        double gain = front * (1.0 + c.lip / (n * n)) / sqrt(1.0 + roll * roll);
        gain *= (1.0 + c.height / (1.0 + a * a)) * (1.0 + c.edge / (1.0 + b * b));
        gain /= 1.0 + sq(f / c.loss);
        if (c.throat > 0.0)
            gain *= 1.0 + c.throat / (1.0 + sq(c.throatQ * (f / c.neck - c.neck / f)));
        // A sharp pressure front travels faster on the compression than on
        // the rarefaction. Its extra slope reaches the bell above cut-on.
        gain *= 1.0 + c.shock / (1.0 + sq((2.65 * c.centre) / f));
        if (c.rejection > 0.0) {
            const double hole = sq(1.5 * (f / c.rejection - c.rejection / f));
            gain *= (0.035 + hole) / (1.0 + hole);
        }
        const double phase = 0.58 - 0.78 * atan(a) - 0.37 * atan(b);
        const double bounce = echo * f + seat;
        targetX = gain * (cos(phase) + 0.31 * cos(bounce) + 0.17 * cos(2.75 * bounce));
        targetY = gain * (sin(phase) + 0.31 * sin(bounce) + 0.17 * sin(2.75 * bounce));
        return sq(targetX) + sq(targetY);
    }
};

struct Radiation {
    Array<Partial, kModes> mode;
    int count = 0, live = 0;
    double phase = 0.0, step = 0.0, slope = 0.0;
    double aperture = 0.0;

    void start(double angle) {
        phase = angle;
        count = 0;
        live = 0;
        step = 0.0;
        slope = 0.0;
    }

    void drive(const Column& c, double hz, double bore, double rate, int frames, double gain,
               double echo, double seat, double trapped) {
        // In the steepening wave, the flow through the closing slot goes as
        // -log(1 - 2q cos(theta) + q²). Its derivative has exactly geometric
        // coefficients. Sum only propagating modes, with a guard band for a
        // rising bend. Finite bandwidth also bounds the work at pedal notes.
        const double q = exp(-hz / c.width);
        const int used = clamp(ceilToInt(min(0.438 * rate, hz + 9.6 * c.width) / hz), 1, kModes);
        double front = 1.0, energy = 0.0;
        for (int j = 0; j < used; ++j) {
            const double f = hz * (j + 1);
            const double edge = ease((0.45 - f / rate) * 12.0);
            energy += mode[j].excite(c, j + 1.0, f, front * edge, echo, seat);
            front *= q;
        }
        const double scale = gain / sqrt(energy + 1.0e-14);
        live = max(count, used);
        for (int j = 0; j < live; ++j) {
            Partial& m = mode[j];
            if (j >= count) {
                m.x = 0.0;
                m.y = 0.0;
                m.storedX = 0.;
                m.storedY = 0.;
            }
            if (j < used) {
                const double h = j + 1.;
                const double memory = trapped * ease((.422 - h * hz / rate) / .124);
                m.respond(frames / rate, h * (hz - bore), h * hz, scale, memory);
            } else {
                m.targetX = 0.;
                m.targetY = 0.;
            }
            m.dx = (m.targetX - m.x) / frames;
            m.dy = (m.targetY - m.y) / frames;
        }
        count = used;
        const double w = twoPi * hz / rate;
        if (step == 0.0) step = w;
        slope = (w - step) / frames;
    }

    double next(double fluctuation) {
        step += slope;
        phase += step;
        if (phase >= twoPi) phase -= twoPi;
        const double angle = phase + min(step, 0.17) * fluctuation;
        const double c = cos(angle), s = sin(angle);
        aperture = 1.0 - c;
        double x = c, y = s, total = 0.0;
        for (int j = 0; j < live; ++j) {
            Partial& m = mode[j];
            m.x += m.dx;
            m.y += m.dy;
            total += x * m.x + y * m.y;
            const double u = x * c - y * s;
            y = y * c + x * s;
            x = u;
        }
        return total;
    }
};
