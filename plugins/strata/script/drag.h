// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The pad compresses as it catches a winding. The outer skin moves
// much faster and can sing under pressure. A quick shift pulls its
// pitch up, while on a long shift it slips at a nearly steady pitch.
struct Drag {
    Scrape pad, ridge, rasp;
    double dt = 0., grip = 0., pitch = 0., load = 0.;
    double lift = 0., bright = 0., change = 0.;
    double width = 0., frequency = 0., course = 0., surface = 0.;

    void start(const Stroke& hand, double step) {
        pad.clear();
        ridge.clear();
        rasp.clear();
        dt = step;
        grip = 0.;
        course = hand.course;
        pitch = 1000.;
        surface = 0.;
        frequency = 0.;
        load = 0.;
        width =
            1. + hand.variation * .132 * sin(hand.count * 1.986 + hand.point * 9. + .57 * hand.key);
    }

    void stroke(double seconds, double interval) {
        lift = smoothStep((.31 - seconds) / .185);
        bright = smoothStep((abs(interval) - 3.) / 7.);
        change = interval < 0. ? -.32 : .24;
    }

    void tension(double speed, double move, double position, bool falling) {
        const double tight = smoothStep(speed / 55.);
        const double speedUp = lift * speed / (speed + 57.);
        const double curl = sin(twoPi * position) * change;
        // The finger presses hardest as the shift accelerates. Then
        // the contact lengthens again as it reaches the destination.
        const double drive = 1. - smoothStep((move - .37) / .5);
        frequency =
            width * (1123. + 23. * course + lift * (.72 * course + drive) * (622. * tight - 380.) +
                     34. * curl - 34. * (1. - tight));
        // The hand can slow almost to a stop at either end of the
        // thinnest string. Its own stiffness still sets a lower bound.
        frequency = max(485., frequency);
        load = 1.12 + speedUp * (.17 * drive - .56 + .13 * bright) + .11 * curl;
        // The last edge to leave the string catches the winding,
        // briefly brightening the end of the gesture.
        if (falling) {
            const double leave = smoothStep((move - .52) / .44);
            load *= .65 + 3.88 * leave;
            frequency *= 1. + leave * (.29 + .12 * course);
        }
    }

    double tick(double force, double press, double grit) {
        if (force == 0. && grip < .00001) return 0.;
        grip += dt * (force > grip ? 183. : 84.) * (force - grip);
        surface += dt * 413. * (grit - surface);
        pitch += dt * 98. * (frequency - pitch);
        double w = twoPi * dt * pitch * (1. + .064 * surface);
        const double pressure = grip * press;
        const double impulse = grit * (1. + .66 * surface);
        const double a = pad.ring(.562 * w, impulse, .277 * pressure, .11);
        const double b = ridge.ring(w, impulse - .16 * a, .228 * pressure, .064);
        const double c = rasp.ring(1.89 * w, impulse + .13 * b, .192 * pressure, .126);
        return .095 * grip * load * (.79 * a + .87 * b + 1.19 * c + .81 * surface);
    }
};
