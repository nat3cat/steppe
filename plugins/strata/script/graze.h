// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// As the winding passes close to a fret, the ridges touch before
// the core can hit it. The little impacts depend on approach speed
// as well as distance. Two short ringing lengths colour the scrape.
struct Graze {
    Scrape winding, crown;
    double dt = 0., gain = 0., loss = 0., pressure = 0., touch = 0., mass = 0.;
    double first = 0., second = 0., advance = 0.;

    void start(const Stroke& hand, double force, double step) {
        winding.clear();
        crown.clear();
        dt = step;
        const double height = smoothStep((hand.key - 32.) / 18.);
        const double soft = hand.kind == 1 ? .238 + .31 * smoothStep((hand.speed - .62) / .29) : 1.;
        gain = hand.metal * force * soft * (.087 + .472 * height) * (.64 + .51 * hand.speed) *
               (1.26 - .68 * hand.wear);
        loss = exp(-dt * (3.09 + 1.77 * hand.wear));
        pressure = 0.;
        touch = 0.;
        mass = 1. / (.05 + force);
        first = twoPi * min(.18, dt * (860. + 148. * hand.course + 1083. * hand.point));
        second = twoPi * min(.33, dt * (2310. + 318. * hand.course));
        advance = 1. - exp(-dt * 700.);
    }

    void press(double plane, double speed, double limit) {
        const double approach = clamp(-speed * mass * 4.75, 0., .63);
        const double depth = clamp(.48 - plane * mass, 0., .91);
        touch = depth * approach / (.5 + limit);
    }

    double tick(double noise, double mute, double age) {
        if (gain < .0000001) return 0.;
        pressure += advance * (touch - pressure);
        gain *= loss;
        const double pinch = pressure * (1. - mute);
        const double force = noise * pinch;
        const double a = winding.ring(first, force, 0., .152);
        const double b = crown.ring(second, force, 0., .118);
        return gain * (.45 * a + .95 * b + .71 * force) * smoothStep((1.175 - age) * 6.);
    }
};
