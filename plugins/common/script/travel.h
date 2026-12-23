// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// An acoustic source on a rotating arm. Position history is in units of
// the mechanical step. Each receiver looks up where the mouth was when
// its sound left the cabinet, even across a change of speed or direction.
struct Wheel {
    Array<double, 512> x, y;
    int head = 0, valid = 0;
    double phase = 0., velocity = 0., measured = 0., first = 0., initial = 0., step = 0.;
    bool homing = false;
    void spin(double speed, double mark, double seconds, double roughness, double dt) {
        const double park = mark / 360.;
        if (!valid) {
            step = dt;
            initial = speed;
            velocity = speed;
            measured = speed;
            first = park;
            phase = park - floor(park);
            homing = speed == 0.;
        } else {
            // The belt applies torque, with more drag at speed. An
            // eccentric pulley changes the rate as it goes round.
            const double drag = 1. + .022 * abs(velocity);
            const double tau = max(.005, seconds * (abs(speed) >= abs(velocity) ? 1. : 1.26));
            const double clutch = 1. - exp(-2.302585 * dt * drag / tau);
            if (!homing || speed != 0.) velocity += (speed - velocity) * clutch;
            if (speed != 0.)
                homing = false;
            else if (abs(velocity) < .32)
                homing = true;
            double advance =
                velocity *
                (1. + .047 * roughness * (x[head] + .46 * (2. * x[head] * x[head] - 1.))) * dt;
            if (homing) {
                const double diff = park - phase;
                const double shortest = diff - floor(diff + .5);
                // A critically damped return. Capture with the current
                // velocity, including a moving target or a reversal.
                const double pole = 6.;
                const double loss = exp(-dt * pole);
                const double impulse = velocity - pole * shortest;
                advance = shortest + (impulse * dt - shortest) * loss;
                velocity = (velocity - impulse * pole * dt) * loss;
                if (abs(shortest) < 1.e-9 && abs(velocity) < 1.e-8) {
                    advance = shortest;
                    velocity = 0.;
                }
            }
            phase += advance;
            phase -= floor(phase);
            measured = advance / dt;
            head = (head + 1) & 511;
        }
        x[head] = cos(twoPi * phase);
        y[head] = sin(twoPi * phase);
        valid = min(512, valid + 1);
    }
    double project(double ago, double a, double b) const {
        const int i = floorToInt(ago);
        if (i + 1 >= valid) {
            const double angle = twoPi * (first - initial * (ago - (valid - 1)) * step);
            return a * cos(angle) + b * sin(angle);
        }
        const int j = (head - i) & 511, k = (j - 1) & 511;
        const double r = ago - i;
        return a * lerp(x[j], x[k], r) + b * lerp(y[j], y[k], r);
    }
};

struct Flight {
    double rate = 48000., samples = 140., dt = 1. / 6000., scale = .125;
    int hop = 8, pad = 52;
    void prepare(double sr) {
        rate = sr;
        samples = sr / 343.;
        pad = ceilToInt(.325 * samples) + 3;
        hop = max(1, roundToInt(sr / 6000.));
        dt = hop / sr;
        scale = 1. / hop;
    }
};

struct Receiver {
    double x = 0., y = 0., radius = 1., square = 1.;
    void place(double a, double b, double d) {
        x = a;
        y = b;
        radius = d;
        square = x * x + y * y;
    }
};

struct Ray {
    double lag = 0., gain = 0., shade = 0., dl = 0., dg = 0., ds = 0.;
    // With a 30 cm arm at 12 Hz the source moves less than 7% of
    // the speed of sound. Fixed-point iteration converges rapidly.
    void aim(const Wheel& motor, const Receiver& mic, const Flight& air, double arm, double beam,
             double scale, bool horn, bool image, bool first) {
        const double r2 = arm * arm, sum = mic.square + r2;
        const double offset = air.pad - mic.radius * air.samples;
        double delay = first ? offset + air.samples * sqrt(mic.square) : lag;
        double projected = 0., distance = 0.;
        for (int i = 0; i < (first ? 7 : 4); ++i) {
            projected = motor.project(delay * air.scale, mic.x, mic.y);
            distance = sqrt(max(.001, sum - 2. * arm * projected));
            delay = offset + air.samples * distance;
        }
        const double cosView = (arm < 0. ? -1. : 1.) * (projected - arm) / distance;
        const double front = clamp(.5 + .5 * cosView, 0., 1.);
        const double cone = front * front;
        // The mouth has a finite area. Its near field is bounded.
        const double level = scale * mic.radius / sqrt(distance * distance + .31 * r2);
        const double dark = horn ? .70 + 1.03 * cone : .79 + .44 * front;
        const double bright = horn ? .265 + 1.76 * cone * cone : .62 + .82 * cone;
        const double main = level * lerp(1., bright, beam) * (image ? .46 : 1.);
        const double hf = level * lerp(1., dark, beam) - main;
        if (first) {
            lag = delay;
            gain = main;
            shade = hf;
        }
        dl = (delay - lag) * air.scale;
        dg = (main - gain) * air.scale;
        ds = (hf - shade) * air.scale;
    }
    double collect(Ring& raw, Ring& dark, double port) {
        lag += dl;
        gain += dg;
        shade += ds;
        if (gain == 0. && shade == 0.) return 0.;
        return gain * raw.read(lag) + (shade - port * (gain + shade)) * dark.read(lag);
    }
};

struct PairOfPaths {
    Ray direct, bounce;
    void aim(const Wheel& motor, const Receiver& mic, const Receiver& wall, const Flight& air,
             double arm, double beam, double scale, double returnGain, bool horn, bool first) {
        direct.aim(motor, mic, air, arm, beam, scale, horn, false, first);
        bounce.aim(motor, wall, air, arm, beam, scale * returnGain, horn, true, first);
    }
    double collect(Ring& raw, Ring& dark, double port) {
        const double main = direct.collect(raw, dark, port);
        return main + bounce.collect(raw, dark, port);
    }
};
