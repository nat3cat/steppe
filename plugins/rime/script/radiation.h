// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A microphone hears both the motion of the low modes and a crowd of
// short waves too close to resolve. The latter have no repeatable phase.
// Drive a resonator at their mean pitch, normalising by its noise bandwidth.
struct Tooth {
    double x = 0.0, y = 0.0, a = 0.0, b = 0.0, g = 0.0, scale = 0.0;

    void reset() {
        x = 0.0;
        y = 0.0;
    }

    void set(double dt, double centre) {
        g = tan(pi * min(0.344, centre * dt));
        a = 1.0 / (1.0 + g * (1.13 + g));
        b = g * a;
        scale = 0.719 * sqrt(3.39 / b) * min(1.0, 0.392 / (centre * dt));
    }

    double rub(double input) {
        const double pass = a * x + b * (input - y);
        x = 2.0 * pass - x;
        y += 2.0 * g * pass;
        return scale * pass;
    }
};

struct Cone {
    double ic1 = 0.0, ic2 = 0.0, forward = 0.0, back = 0.0, g = 0.0;
    double height = 0.0, amplitude = 0.0, loss = 0.0, response = 0.0;

    void open(double dt, double pitch, double width, double strength, double attack, double fade) {
        g = tan(pi * min(0.418, pitch * dt));
        back = 1.0 / (1.0 + g * (g + width));
        forward = g * back;
        height = strength * sqrt(3.0 * width / forward);
        amplitude = 0.0;
        loss = exp(-dt / fade);
        response = 1.0 - exp(-dt / attack);
        ic1 = 0.0;
        ic2 = 0.0;
    }

    double next(double white) {
        const double pass = back * ic1 + forward * (white - ic2);
        ic1 = 2.0 * pass - ic1;
        ic2 += 2.0 * g * pass;
        amplitude += response * (height - amplitude);
        height *= loss;
        return amplitude * pass;
    }
};

struct Radiation {
    Cone click, cloud;
    double roughness = 0.0, wash = 0.0;

    void start(double dt, int body, double strength, double colour, double ratio, double grain,
               double ring) {
        const double edge = 0.4 + 0.6 * sqrt(ratio);
        const double scrape = strength * (0.391 + 1.17 * grain);
        if (body == 0) {
            click.open(dt, 8910.0 * edge, 1.18, scrape * (0.077 + 1.26 * sq(sq(colour))), 0.00106,
                       0.0157);
            cloud.open(dt, 4890.0 * edge, 0.69, scrape * (0.039 + 0.37 * sq(colour)), 0.0028,
                       0.139 * ring);
        } else if (body == 1) {
            // Dispersive growth of the gong. The short waves appear
            // after the blow and only radiate strongly under stress.
            const double crash = sq(strength) * sq(strength) * sq(colour);
            click.open(dt, 148.0 * edge, 0.63, sq(strength) * scrape * 0.079, 0.0076, 0.063);
            cloud.open(dt, 1681.0 * edge, 0.82, crash * 0.128, 0.331, 0.974 * ring);
        } else if (body == 2) {
            click.open(dt, 472.0 * edge, 1.1, scrape * 0.25, 0.00071, 0.0089);
            cloud.open(dt, 315.0 * edge, 0.69, scrape * 0.11, 0.0051, 0.147 * ring);
        } else {
            click.open(dt, 806.0 * edge, 1.32, scrape * 0.215, 0.0014, 0.0088);
            cloud.open(dt, 572.0 * edge, 0.69, scrape * 0.151, 0.0051, 0.079 * ring);
        }
    }

    void scatter(double along, double across) {
        roughness = click.next(along);
        wash = cloud.next(across);
    }
};
