// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// At each harmonic a pair of waves meet, scatter without loss and
// travel to the next pair. The two ends send a wave back down the
// opposite lane. The round trip of a transparent row takes 2N steps.
struct Flight {
    Array<double, kRays> up, down, toUp, toDown, launch;
    double phase = 0.0;
    int size = 0;

    void scatter(double angle) {
        const double a = cos(angle), b = sin(angle);
        for (int i = 0; i < size; ++i) {
            const double u = a * up[i] - b * down[i];
            const double d = b * up[i] + a * down[i];
            if (i == size - 1)
                toDown[i] = u;
            else
                toUp[i + 1] = u;
            if (i == 0)
                toUp[0] = d;
            else
                toDown[i - 1] = d;
        }
    }
    void strike(const Array<double, kRays>& spectrum, int reach, double angle) {
        size = reach;
        phase = 0.0;
        for (int i = 0; i < kRays; ++i) {
            launch[i] = spectrum[i];
            up[i] = launch[i];
            down[i] = launch[i];
            toUp[i] = launch[i];
            toDown[i] = launch[i];
        }
        scatter(angle);
    }
    void advance(double amount, double angle) {
        phase += amount;
        while (phase >= 1.0) {
            phase -= 1.0;
            for (int i = 0; i < size; ++i) {
                up[i] = toUp[i];
                down[i] = toDown[i];
            }
            scatter(angle);
        }
    }
};

struct Pair {
    double x = 1.0, y = 0.0, u = 1.0, v = 0.0;
    double c = 1.0, s = 0.0, a = 1.0, b = 0.0;
    double oldLeft = -1.0, oldRight = -1.0;
    Ramp left, right;
    void begin(double at, double other) {
        x = cos(at);
        y = sin(at);
        u = cos(other);
        v = sin(other);
    }
    void turn(double l, double r, double intensity, double lGain, double rGain, bool now) {
        if (l != oldLeft) {
            oldLeft = l;
            c = cos(twoPi * min(l, .48));
            s = sin(twoPi * min(l, .48));
        }
        if (r != oldRight) {
            oldRight = r;
            a = cos(twoPi * min(r, .48));
            b = sin(twoPi * min(r, .48));
        }
        // Keep the direction through pitch bends. Correct the tiny
        // length error of a finite precision rotation.
        const double ll = 1.5 - .5 * (x * x + y * y);
        const double rr = 1.5 - .5 * (u * u + v * v);
        x *= ll;
        y *= ll;
        u *= rr;
        v *= rr;
        left.aim(lGain * intensity * ease((.478 - l) * 18.0), now);
        right.aim(rGain * intensity * ease((.478 - r) * 18.0), now);
    }
    void next(double& l, double& r) {
        l += left.next() * y;
        r += right.next() * v;
        const double prev = x;
        x = x * c - y * s;
        y = y * c + prev * s;
        const double other = u;
        u = u * a - v * b;
        v = v * a + other * b;
    }
};

struct Weather {
    double speed = 0.0, angle = 0.0, travel = 0.0;
    double level = 0.0, spacing = 1.0, stretch = 0.0, detune = 0.0;
    int size = kRays;
};

struct Halo {
    Array<Pair, kRays> ray;
    Flight flight;
    int mark = -1;
    void begin(double scatter, int seed) {
        Random r;
        r.seed(seed);
        for (Pair& p : ray) {
            const double origin = pi * scatter * r.bipolar();
            p.begin(origin, pi * scatter * r.bipolar());
        }
    }
    void set(const Array<double, kRays>& spectrum, int revision, const Weather& w, double hz,
             double sr, bool now) {
        if (now || revision != mark || w.size != flight.size) {
            flight.strike(spectrum, w.size, w.angle);
            mark = revision;
        } else {
            flight.advance(w.speed * kStep / sr, w.angle);
        }

        const double f = ease(flight.phase);
        const double pitch = hz / sr;
        const double ratio = exp2(w.detune / 1200.0);
        const double amount = .65 * w.level;
        for (int i = 0; i < kRays; ++i) {
            const double base = flight.launch[i];
            const double left = lerp(base, lerp(flight.up[i], flight.toUp[i], f), w.travel);
            const double right = lerp(base, lerp(flight.down[i], flight.toDown[i], f), w.travel);
            const double n = 1.0 + i * w.spacing;
            // The first line stays at concert pitch. A stretched row
            // spreads at the bright end, as a stiff tine does.
            const double step = pitch * n * sqrt(1.0 + w.stretch * (n * n - 1.0));
            ray[i].turn(step / ratio, step * ratio, amount, left, right, now);
        }
    }
    void next(double& l, double& r) {
        for (Pair& pair : ray) pair.next(l, r);
    }
};
