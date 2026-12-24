// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// In a rest stroke the finger lands on the next string down. For
// a moment that string can move between the two hands. Its fret
// follows the hand position and its pickups see its own wavelength.
struct RestStroke {
    Array<Mode, 6> modes;
    int course = -1;
    double touch = 0., damp = 1., dt = 0.;
    bool quiet = false;
    void load(const Stroke& hand, double force, double step) {
        course = hand.course - 1;
        dt = step;
        quiet = false;
        damp = 1.;
        if (course < 0 || hand.metal == 0. || hand.mute > .58) {
            course = -1;
            return;
        }
        const double drag = hand.variation * sin(5.47 * hand.count + 1.93 * hand.key);
        const double distance = clamp(hand.key - openNote(hand.course), 0, 21);
        const double fret = max(0., distance - round(1. + .47 * hand.speed + drag));
        const double hz = mtof(openNote(course) + fret);
        const double ratio = stoppedRatio(fret);
        const double finger = hand.kind == 0 ? 1. : (hand.kind == 1 ? .19 : .09);
        const double height =
            .072 * finger * force * hand.metal * (1. + .98 * hand.speed + .62 * drag);
        touch = .005 + (.012 + .007 * drag) * (1. - hand.speed);
        const double place = clamp((hand.point + .014) * ratio, .034, .84);
        int i = 0;
        for (Mode& m : modes) {
            ++i;
            m.n = i;
            m.u = 0.;
            m.v = -height * sin(pi * place * i) / i;
            m.length(ratio, bendingStiffness(course), hz, dt, hand.wear);
            m.tune(1., hand.mute, dt * (4.19 + .69 * i + 1.93 * drag));
        }
    }

    void stop() { quiet = true; }

    void tick(Magnet& signal, double age) {
        if (course < 0) return;
        if (quiet) {
            damp *= 1. - min(.9, 760. * dt);
            if (damp < .00002) {
                course = -1;
                return;
            }
        }
        if (age < touch) return;
        if (age >= .9) {
            course = -1;
            return;
        }
        double n = 0., b = 0.;
        for (Mode& m : modes) {
            const double u = m.u;
            m.u = m.re * u + m.im * m.v;
            m.v = m.re * m.v - m.im * u;
            n += m.neck * m.v;
            b += m.bridge * m.v;
        }
        const double window = smoothStep((age - touch) / .0018) * smoothStep((.9 - age) / .17);
        signal.add(n, b, window * damp);
    }
};
