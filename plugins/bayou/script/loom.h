// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// One shaft drives twelve geared stacks. Doubling the number of teeth
// doubles frequency exactly. The pickup phase belongs to the wheel,
// so different keys and different manuals can tap the very same voltage.
constexpr int kWheels = 91, kTracks = 9, kPlayers = 40, kPulse = 16;

double teeth(int pc) {
    const Array<int, 12> pinion = {22, 46, 22, 29, 21, 50, 37, 49, 84, 28, 89, 55};
    const Array<int, 12> flange = {37, 73, 33, 41, 28, 63, 44, 55, 89, 28, 84, 49};
    return 1. * pinion[pc] / flange[pc];
}
int pitchWheel(int key) {
    if (key < 24) return wrap(key, 12);
    if (key > 114) return 90 - wrap(114 - key, 12);
    return key - 24;
}
int stepOf(int i) {
    const Array<int, 9> ranks = {-12, 7, 0, 12, 19, 24, 28, 31, 36};
    return ranks[i];
}
double drawGain(int pull) {
    const Array<double, 9> gain = {0.,          .08838834765, .125,        .1767766953, .25,
                                   .3535533906, .5,           .7071067812, 1.};
    return gain[pull];
}

struct Pickup {
    double zero = 0., ratio = 1., trim = 1., colour = 0., field = 0., amount = 0.;
    int pc = 0, octave = 1, tap = 0, load = 0, stamp = -1, last = -1;
    double signal = 0., impedance = 1.;
    void connect(int change) {
        load = max(0, load + change);
        impedance = 1. / (1. + .038 * max(0, load - 1));
        last = -1;
    }
};
struct Generator {
    Array<Pickup, kWheels> pick;
    Array<double, 12> shaft, gear;
    Array<double, 8193> sine;
    double dt = 0., travel = 0., motor = 0., target = 0., pole = 0., vibration = 0.;
    double wow = 0., flutter = 0., bleed = 0., age = 0.;
    int count = 0, stamp = 0;
    void prepare(double sr) {
        dt = 1. / sr;
        pole = 1. - exp(-1. / (.023 * sr));
        for (int i = 0; i <= 8192; ++i) sine[i] = sin(twoPi * i / 8192.);
        const Array<int, 8> stacks = {1, 2, 4, 8, 16, 32, 64, 128};
        for (int i = 0; i < kWheels; ++i) {
            Pickup& p = pick[i];
            p.pc = i % 12;
            p.octave = stacks[idiv(i, 12)];
            p.zero = .5 * hashUnit(62 * i + 381);
            const double hz = mtof(i + 24);
            // A little more clearance near the top. Guard the two
            // terms above the fundamental even at maximum tuning and bend.
            p.trim = pow(1. + .000000037 * hz * hz, -.42) * (1. + .039 * hashUnit(i + 101));
            p.colour = (.245 + .076 * hashUnit(i + 201)) *
                       clamp((.33 * sr - 2. * hz) / (.055 * sr), 0., 1.);
            p.field = (.056 + .023 * hashUnit(i + 335)) *
                      clamp((.33 * sr - 3. * hz) / (.055 * sr), 0., 1.);
            p.tap = pitchWheel(24 + i + (i % 2 ? -7 : 7));
        }
    }
    double wave(double t) const {
        const double r = (t - floor(t)) * 8192.;
        const int i = min(8191, floorToInt(r));
        return lerp(sine[i], sine[i + 1], r - i);
    }
    void set(double tuning, double gears) {
        target = tuning * .125 * dt;
        if (count == 0) motor = target;
        for (int i = 0; i < 12; ++i) gear[i] = lerp(exp2((i - 9) / 12.), teeth(i), gears);
        for (int i = 0; i < kWheels; ++i) {
            Pickup& p = pick[i];
            p.ratio = p.octave * gear[p.pc];
        }
    }
    void turn(double eccentric, double clearance, double leakage) {
        count = 1;
        stamp = (stamp + 1) & 1048575;
        if (!stamp)
            for (int j = 0; j < kWheels; ++j) {
                pick[j].stamp = -1;
                pick[j].last = -1;
            }
        motor += pole * (target - motor);
        wow += .71 * dt;
        flutter += 8.07 * dt;
        if (wow >= 1.) wow -= 1.;
        if (flutter >= 1.) flutter -= 1.;
        vibration = eccentric * (.0016 * wave(wow) + .00087 * wave(flutter) +
                                 .00036 * wave(2. * flutter + .28));
        travel = motor * (1. + vibration);
        for (int j = 0; j < 12; ++j) {
            shaft[j] += travel * gear[j];
            if (shaft[j] >= 1.) shaft[j] -= 1.;
        }
        age = clearance;
        bleed = .032 * leakage;
    }
    double flux(const Pickup& p, double slip) const {
        const double t = shaft[p.pc] * p.octave + p.zero + slip * p.ratio;
        const double s = wave(t), c = wave(t + .25);
        // Differentiate the flux across a gap whose first term depends
        // on the tooth's distance. Stop at third order in tooth angle.
        return p.trim * s * (1. + age * (2. * p.colour * c + p.field * (3. - 4. * s * s)));
    }
    double voltage(int i, double slip) {
        Pickup& p = pick[i];
        if (slip != 0.) return flux(p, slip);
        if (p.stamp != stamp) {
            p.stamp = stamp;
            p.amount = flux(p, 0.);
        }
        return p.amount;
    }
    double output(int i, double slip) {
        Pickup& p = pick[i];
        if (slip == 0. && p.last == stamp) return p.signal;
        const double current = voltage(i, slip);
        const double leak = bleed > 0. ? bleed * voltage(pick[i].tap, slip) : 0.;
        // Source impedance matters most when a unison is wired to
        // several bars at once. The other contacts remain in circuit.
        const double result = (current + leak) * p.impedance;
        if (slip == 0.) {
            p.last = stamp;
            p.signal = result;
        }
        return result;
    }
};
