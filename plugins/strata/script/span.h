// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The short part of the string between the saddle and the hand
// still moves as the main string comes to rest. Its resonances are
// quite different from those of the speaking length. They sound at
// the first touch and again as the string slips past the fingertip.
struct BridgeSpan {
    Scrape string, twist, edge;
    double omega = 0., contact = 0., amplitude = 0., pressure = 0.;

    double pinch = 0., slip = 0., loss = 0.;

    void load(const Stroke& hand, double force, double dt, double flat) {
        string.clear();
        edge.clear();
        twist.clear();
        const double distance = clamp(.46 * hand.point + .011 + .018 * hand.course, .06, .27);
        const double f = mtof(openNote(hand.course)) / distance;
        const double angle = 1. + hand.variation * (.26 * sin(1.62 * hand.count + 7. * hand.point) +
                                                    .17 * sin(1.183 * hand.key));
        omega = twoPi * min(.114, dt * f * angle);
        pinch = 1.;
        slip = 1. / (1. + dt * (92. + 66. * (1. - hand.speed)));
        loss = 2. * dt / omega;
        double hard = hand.kind == 1 ? .14 + .38 * smoothStep((hand.speed - .66) / .24)
                                     : (hand.kind == 2 ? 1.13 : 1.);
        amplitude = force * hand.metal * hard * (.23 + .24 * flat);
        pressure = flat;
        contact = .00129 + .0016 * (1. - hand.speed);
    }

    void knock(double weight) {
        string.v += weight * amplitude;
        twist.v -= .81 * weight * amplitude;
        edge.v += .71 * weight * amplitude;
    }

    void tick(Magnet& signal, double age, double rough) {
        if (age >= contact && contact > 0.) {
            knock(1.);
            contact = 0.;
        }
        if (amplitude == 0.) return;
        // The travelling edge of the hand shortens this span at
        // first. As the pressure comes off the overtones fall back.
        pinch *= slip;
        const double w = omega * (1. + .26 * pinch);
        const double excite =
            rough * amplitude * pressure * pressure * .095 * smoothStep((.101 - age) / .084);
        const double a = string.ring(w, excite, 0., loss * (179. - 114. * pressure));
        const double b = twist.ring(1.81 * w, -.71 * excite, 0., loss * (111. - 79. * pressure));
        const double c = edge.ring(3.78 * w, .69 * excite, 0., loss * (88. - 64. * pressure));
        const double fade = smoothStep((.125 - age) / .062) * smoothStep(age / .0035);
        signal.neck += fade * (.48 * a + .26 * b - .23 * c);
        signal.bridge += fade * (a - .65 * b + .67 * c);
    }
};
