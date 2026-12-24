// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The bow and plate see the same contact velocity. Given the relative
// velocity before the impulse, solve the friction law at the midpoint
// of the impulse, including the recoil of *all* the excited modes.
//
// For slip speed s the available force is load * (d + (1-d)/(1+s/c)).
// Within the static cone the two velocities agree. Outside, substitution
// of s = |v| - admittance * force leaves a quadratic with one positive
// root. No iteration count, delayed feedback or sign flip near zero.
struct Contact {
    double slip = 0.0;
    double power = 0.0;

    double force(double velocity, double admittance, double load, double d, double c) {
        const double speed = abs(velocity);
        const double limit = admittance * load;
        double drag = 0.0;
        if (speed <= limit) {
            slip = 0.0;
            drag = speed / admittance;
        } else {
            const double b = c + d * limit - speed;
            const double a = c * (speed - limit);
            const double root = sqrt(b * b + 4.0 * a);
            slip = b > 0.0 ? 2.0 * a / (root + b) : 0.5 * (root - b);
            drag = load * (d + (1.0 - d) * c / (c + slip));
        }
        power = drag * slip;
        return velocity < 0.0 ? -drag : drag;
    }
};
