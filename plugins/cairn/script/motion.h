// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Time constants are amplitude e-folds in milliseconds. The clock of a moving
// mode belongs to its piece, so splitting a block cannot move a pitch slide.
double loss(double ms, double rate) { return exp(-1000.0 / (rate * ms)); }

double square(double a) { return a * a; }

struct Stereo {
    double l = 0.0;
    double r = 0.0;

    void spot(double centre, double side, double pan) {
        l += (centre + side) * (1.0 - pan);
        r += (centre - side) * (1.0 + pan);
    }
};

struct Stroke {
    double velocity = 0.0;
    double level = 0.0;
    double scatter = 0.0;
    double pitch = 1.0;
    double length = 1.0;
    double hardness = 0.5;
    double place = 0.0;
};

// Each mode stores displacement and quadrature velocity. A short transfer
// carries the new energy to the microphone after a strike.
struct Mode {
    double x = 0.0;
    double v = 0.0;
    double re = 0.0;
    double im = 0.0;
    double c = 0.0;
    double s = 0.0;
    double sensitivity = 0.0;
    double turn = 0.0;

    void tune(double hz, double time, double stretch, double rate, double impulse = -1.0) {
        double w = twoPi * min(hz / rate, 0.449);
        double a = loss(time, rate);
        // The same surface can still be vibrating from a different stroke.
        // A quiet tap on the bell must not replace a whole ringing edge.
        const double stored = square(x) + square(v);
        const bool ringing = impulse >= 0.0 && stored > 1.0e-19;
        if (ringing) {
            const double power = square(impulse);
            const double change = power / (power + stored);
            a = lerp(sqrt(square(c) + square(s)), a, change);
            w = lerp(2.0 * turn, w, change);
        }
        c = a * cos(w);
        s = a * sin(w);
        turn = 0.5 * w;
        sensitivity = stretch * turn;
        // Finish the current interval at the moving pole. The instrument
        // will bring the new tuning in with the next tension update.
        if (!ringing) {
            re = c;
            im = s;
        }
    }

    // Rotate the pole by a small angle with the tangent half-angle formula.
    // Its length cannot increase, even under a very fast change of tension.
    void move(double tension, double grip, double velocity = 0.0) {
        const double t = sensitivity * tension + turn * velocity;
        const double sn = 2.0 * t / (1.0 + t * t);
        const double cs = 1.0 - t * sn;
        re = grip * (c * cs - s * sn);
        im = grip * (s * cs + c * sn);
    }

    double step() {
        const double u = re * x + im * v;
        v = re * v - im * x;
        x = u;
        return u;
    }
};

// The far face responds a little after the near one. The difference
// travels with the same phase as the mode, but decays faster. Subtracting
// that difference starts a strike continuously, even on a moving surface.
struct Coupling {
    double x = 0.0;
    double v = 0.0;
    double fade = 0.0;

    void clear() {
        x = 0.0;
        v = 0.0;
    }

    void launch(Mode& m, double force, double phase, double rise, double rate,
                double absorption = 0.65) {
        // A soft tap cannot absorb all the energy of an earlier accent.
        const double speed = sqrt(square(m.x) + square(m.v));
        const double hardening = clamp((speed - 0.12) * 4.0, 0.0, 1.0);
        const double resistance = lerp(absorption, 0.73, hardening);
        const double taken = min(resistance, resistance * 1.69 * abs(force) / (speed + 1.0e-8));
        const double dx = force * sin(phase) - taken * m.x;
        const double dv = force * cos(phase) - taken * m.v;
        m.x += dx;
        m.v += dv;
        const double travelling = square(x) + square(v);
        const double added = square(dx) + square(dv);
        const double amount = travelling < 1.0e-19 ? 1.0 : added / (added + travelling);
        x += dx;
        v += dv;
        fade = lerp(fade, loss(rise, rate), amount);
    }

    double waiting(const Mode& m) {
        const double next = fade * (m.re * x + m.im * v);
        v = fade * (m.re * v - m.im * x);
        x = next;
        return x;
    }
};

// Unity variance from a unit variance force. Normalising by the square root
// of the bandwidth keeps a brush of noise in proportion at every sample rate.
struct Resonance {
    double b = 0.0;
    double c = 0.0;
    double d = 0.0;
    double first = 0.0;
    double second = 0.0;

    void design(double hz, double q, double rate) {
        const double w = twoPi * min(hz / rate, 0.435);
        const double width = sin(w) / (2.0 * q);
        const double k = 1.0 / (1.0 + width);
        b = sqrt(width * k);
        c = 2.0 * cos(w) * k;
        d = (width - 1.0) * k;
    }

    double step(double drive) {
        const double input = b * drive;
        const double y = input + first;
        first = c * y + second;
        second = d * y - input;
        return y;
    }
};

// A single path of a scattering network. Reading the end and writing the
// junction are separate, so the order of the paths cannot form a short cut.
struct Path {
    Buffer<double> ring;
    int head = 0;

    void prepare(double ms, double rate) { ring.resize(max(2, roundToInt(0.001 * ms * rate))); }

    double end() const { return ring[head]; }

    void send(double x) {
        ring[head] = x;
        if (++head == ring.size()) head = 0;
    }
};

// The packet of bending waves that runs away from the stick arrives at the
// edge over time. Two reservoirs let the wash grow after the stick has left.
struct Packet {
    double travelling = 0.0;
    double sounding = 0.0;
    double transfer = 0.0;
    double fade = 0.0;

    void send(double force, double rise, double duration, double rate) {
        const double energy = square(force);
        const double available = energy + square(travelling);
        if (available < 1.0e-20) return;
        travelling = min(0.69, sqrt(available));
        transfer = lerp(transfer, 1.0 - loss(rise, rate), energy / available);
        fade = lerp(fade, loss(duration, rate), energy / available);
    }

    double step(double damping) {
        sounding += transfer * (travelling - sounding);
        travelling *= fade * damping;
        sounding *= damping;
        return sounding;
    }
};
