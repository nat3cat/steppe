// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Normalise velocity to the same reference frequency throughout the
// bed. A fast strand and a slow one then exchange the same momentum
// with the lower skin at the same closing speed.
struct Suspension {
    double x = 0.0, v = 0.0, c = 0.0, distance = 0.0, acceleration = 0.0;

    void set(double rate, double hz, double loss, bool first) {
        if (first) {
            x = 0.0;
            v = 0.0;
        }
        const double step = twoPi * hz / rate;
        const double damping = lossPerSample(loss, rate);
        const double cross = sin(step) * damping;
        c = cos(step) * damping;
        distance = cross * 236.0 / hz;
        acceleration = cross * hz / 236.0;
    }
    void step() {
        const double previous = x;
        x = c * previous + distance * v;
        v = c * v - acceleration * previous;
    }
};

struct WireBed {
    Suspension head, slope;
    Array<Suspension, 8> coil;
    Array<double, 8> lever, response;
    double drive = 0.0;

    void strike(double rate, double ring, double force, double position, double tension,
                bool first) {
        const double span = sqrt(ring);
        const double pull = exp2(1.87 * (tension - 0.5));
        head.set(rate, 242.1, 0.114 * span, first);
        slope.set(rate, 397.0, 0.117 * span, first);
        drive = 55.0 / rate;
        // The pressure pulse throws the wires clear of the lower head.
        // Crossing times fan out because the edge strands have shorter
        // free lengths, and each pair rests at a different tension.
        const Array<double, 8> hz = {66.4, 49.7, 37.2, 27.3, 32.8, 40.1, 52.0, 57.3};
        for (int j = 0; j < 8; ++j) {
            const double u = (j - 3.5) / 3.5;
            lever[j] = u;
            response[j] = (1.39 - 0.086 * u) / (1.009 + 0.013 * u * u);
            coil[j].set(rate, hz[j] * pull, 0.143 * span / sqrt(pull), first);
            coil[j].v += force * (1.05 + 0.32 * u * position) / sqrt(pull);
        }
    }

    double next(double batter, double offCentre) {
        head.step();
        slope.step();
        head.v += drive * batter;
        slope.v += drive * 8.0 * offCentre;
        double energy = 0.0;
        for (int j = 0; j < 8; ++j) {
            Suspension& p = coil[j];
            p.step();
            const double u = lever[j];
            const double surface = head.x + u * slope.x;
            if (p.x >= surface) continue;
            const double closing = head.v + u * slope.v - p.v;
            p.x = surface;
            if (closing <= 0.0) continue;
            // Resolve the unilateral contact with reduced mass. Only
            // part of the closing speed returns as rebound, the rest
            // excites the much faster oscillations of the wire coils.
            const double change = response[j] * closing;
            p.v += change;
            head.v -= 0.009 * change;
            slope.v -= 0.013 * u * change;
            energy += closing * closing;
        }
        return 0.125 * energy;
    }
};
