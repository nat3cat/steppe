// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Distances on a reed are measured in pickup gaps. See docs/specs/firefly.md.

constexpr int kHammer = 0;
constexpr int kPluck = 1;
constexpr int kGrand = 2;
constexpr int kPoly = 32;

double squareOf(double x) { return x * x; }

// The two coordinates of a free mode are velocity (divided by angular speed)
// and displacement. Exponential loss is part of the rotation.
struct Mode {
    double x = 0.0;
    double y = 0.0;
    double c = 0.0;
    double s = 0.0;
    double radius = 0.0;
    double angle = 0.0;

    void pitch(double ratio) {
        c = radius * cos(angle * ratio);
        s = radius * sin(angle * ratio);
    }

    void start(double hz, double amplitude, double phase, double loss, double dt) {
        angle = twoPi * dt * hz;
        radius = exp(-loss * dt);
        pitch(1.0);
        x = amplitude * cos(phase);
        y = amplitude * sin(phase);
    }

    double advance() {
        const double old = x;
        x = old * c - y * s;
        y = y * c + old * s;
        return old;
    }

    double energy() const { return x * x + y * y; }
};

// A struck tongue moves across a charged slot. Two rounded lips present
// different areas to its tip. Current is proportional to dC/dt, so it
// reverses on passing a lip, even before the reed itself turns round.
double lip(double distance) {
    const double field = 1.0 / (1.0 + distance * distance);
    const double square = field * field;
    return -2.0 * distance * square * (1.0 + 0.15 * square);
}

struct Reed {
    Mode tongue;
    Mode flex;
    double ratio = 0.0;
    double offset = 0.0;
    double rim = 0.0;
    double scale = 0.0;
    double initial = 0.0;
    double pull = 0.0;

    void hammer(double key, double hz, double speed, double gap, double trim, double ring,
                double dt) {
        const double bass = ramp(key, 32, 1, 56, 0);
        const double high = ramp(key, 59, 0, 80, 1);
        const double travel =
            max(0.15, 4.55 + 5.95 * bass - 3.36 * high - 0.068 * max(0.0, key - 80.0));
        // A narrow pulse at the slot has a bandwidth set by tip speed.
        const double impulse = 0.159 * sqrt(speed) + speed * (0.29 + 0.58 * speed);
        const double sweep = min(travel * gap * impulse, 0.046 / (dt * hz));
        initial = max(0.0001, sweep * ramp(hz * dt, 0.075, 1, 0.24, 0.025));
        offset = 0.62 + 0.21 * bass + 0.38 * ramp(key, 52, 0, 67, 1) + 0.085 * trim;
        rim = 0.53 + 0.16 * max(0.0, 1.0 - abs(key - 58.0) / 10.0) + 0.05 * trim;
        const double loss = max(0.18, 0.30 + 0.032 * (key - 34.0)) +
                            0.096 * clamp(key - 66.0, 0.0, 16.0) -
                            0.065 * clamp(key - 79.0, 0.0, 13.0);
        tongue.start(hz, initial, 0.0, loss / ring, dt);
        // The hammer also bends the short part of the tongue. Its faint
        // inharmonic sidebands disappear well before the main vibration.
        ratio = ramp(key, 39, 3.85, 66, 4.76) + 0.13 * trim;
        const double secondary =
            initial * (0.0015 + 0.0025 * speed) * ramp(hz * dt, 0.016, 1, 0.07, 0);
        flex.start(hz * ratio, secondary, -0.24 * trim, 8.7 + loss * 3.5, dt);
        // Compensate the shrinking fraction of a cycle spent in the slot.
        const double duty = initial * (0.38 + min(hz, 950.0) * 0.0012);
        scale = 1.82 * sqrt(1.0 + duty * duty) * sqrt(1.0 + squareOf(min(hz, 2400.0) / 860.0)) /
                initial;
        pull = min(6.5, 0.76 * initial);
    }

    void pluck(double key, double hz, double speed, double gap, double trim, double ring,
               double dt) {
        // A sticky pad lets go at maximum displacement, with zero speed.
        const double bass = ramp(key, 29, 1, 59, 0);
        const double travel = 2.74 * bass + ramp(key, 59, 1.34, 86, 0.18);
        const double preload = 0.27 * bass + 0.05;
        initial = max(
            0.0001, travel * gap * lerp(preload, 1.0, speed) * ramp(hz * dt, 0.08, 1, 0.25, 0.04));
        offset = 1.38 + 0.12 * trim;
        const double loss = 0.16 + 0.0197 * max(0.0, key - 29.0) + 0.047 * max(0.0, key - 59.0) +
                            0.15 * max(0.0, key - 82.0);
        ratio = 0.0;
        tongue.start(hz, initial, -0.5 * pi, loss / ring, dt);
        const double load = squareOf(min(hz, 1800.0) / 1000.0);
        scale = 1.30 * sqrt((1.0 + 0.4 * initial) * (1.0 + load * load)) / initial;
        pull = min(6.0, initial * 1.35);
    }

    void tune(double shift) {
        tongue.pitch(shift);
        if (ratio != 0.0) flex.pitch(shift);
    }

    double remaining() {
        if (ratio != 0.0 && flex.energy() < 1e-14 * initial * initial) ratio = 0.0;
        return sqrt(tongue.energy()) / initial;
    }

    double voltage(bool plucked, double damping) {
        double d = damping * tongue.y;
        double v = damping * tongue.advance();
        // The coil reads the rate of change of flux in a field with a
        // gradient across the gap. Its even harmonics fade with excursion.
        if (plucked) return scale * v * (1.0 + offset * d) / (1.0 + d * d);
        if (ratio != 0.0) {
            d += damping * flex.y;
            v += damping * ratio * flex.advance();
        }
        const double z = d - offset;
        return scale * v * (lip(z) + (rim / 1.88) * lip((z - 1.48) / 1.88));
    }
};

double wireStretch(double key) {
    return ramp(key, 23, -20, 43, -1.2) + ramp(key, 64, 0, 84, 6.6) + ramp(key, 84, 0, 97, 8.7) +
           ramp(key, 97, 0, 109, 25);
}

// At the bridge, the pressure from a pair of strings includes a short
// in-phase motion and a more lightly loaded difference mode. They share
// a hammer, but have slightly different frequencies and loss.
struct Course {
    Array<Mode, 52> modes;
    int count = 0;
    double trim = 1.0;
    double arrival = 0.0;
    double sweep = 0.0;
    double impact = 0.0;

    void pair(double hz, double amount, double phase, double loss, double split, double share,
              double coupling, double dt) {
        if (share > 0.01) {
            modes[count].start(hz * (1.0 - share * split), amount * (1.0 - share), phase,
                               loss * 1.09, dt);
            ++count;
            modes[count].start(hz * (1.0 + (1.0 - share) * split), amount * share, phase,
                               loss * coupling, dt);
        } else {
            modes[count].start(hz, amount, phase, loss, dt);
        }
        ++count;
    }

    void hit(double key, double hz, double strength, double character, double wear,
             double variation, double ring, double dt) {
        count = 0;
        const double high = ramp(key, 48, 0, 74, 1);
        const double stiffness = 0.00020 * exp2(max(0.0, 42.0 - key) / 5.6) +
                                 0.000136 * max(0.0, exp2((key - 56.0) / 6.9) - 0.38);
        const double spread = (0.00031 + 0.00225 * wear) * (1.0 + 0.53 * variation);
        const double twin = ramp(key, 40, 0, 50, 1);
        const double strike = pi / (8.3 + 1.6 * high + variation * 0.24);
        const double bridge = ramp(key, 78, 0, 88, 1);
        const double contact = lerp(strike, pi / 2.06, bridge);
        const double force = clamp(strength * (0.63 + character * 0.74), 0.01, 1.32);
        // Low modes see the whole contact. The short, hard front of the
        // compression wave reaches past the first zero of the felt pulse.
        const double softness = squareOf(max(0.0, 0.66 - force) / 0.49);
        const double dwell = (0.019 + 0.00298 * max(0.0, key - 27.0) +
                              0.00112 * squareOf(clamp(key - 45.0, 0.0, 23.0)) -
                              0.49 * max(0.0, 1.0 - abs(key - 80.0) * 0.115)) *
                                 (1.10 - 0.15 * force + 0.53 * softness) +
                             softness * ramp(key, 51, 0, 72, 0.14);
        const double corner = 570.0 + 3780.0 * force + high * 590.0;
        const double edge =
            (0.079 + ramp(key, 27, 0, 42, 0.056) + 0.22 * high * high + bridge * 0.12) *
            pow(force, 1.51);
        // The first pressure crest reaches the bridge before the ringing
        // waves have made a round trip. It stands out in the short scale.
        const double flight = 0.101 / hz + 0.000062;
        const double width = (0.00042 - force * 0.00015) * (1.0 + 0.5 * (1.0 - high));
        arrival = 0.5 - flight / width;
        sweep = dt / width;
        impact = (0.40 + 1.36 * high) * ramp(key, 52, 0.0, 76, 1.0) *
                 ramp(key, 87, 1.0, 105, 0.12) * (0.86 + 0.3 * force);
        const double winding = 0.127 * ramp(key, 29, 1.0, 58, 0.0);
        double power = 0.0;
        for (int n = 1; n <= 44; ++n) {
            const double h = n;
            const double f = h * hz * sqrt((1.0 + stiffness * h * h) / (1.0 + stiffness));
            if (n > 1 && f > min(11200.0, 0.427 / dt)) break;
            const double a = h * strike;
            const double front = sin(a);
            const double fundamental = exp(-dwell * (h * h - 1.0)) * front / (h * sin(strike));
            // Bridge compliance and the stop at the strike point produce
            // distinct notches. The felt footprint softens the latter.
            const double pressure = f / 1760.0;
            const double scrape = n == 1 ? 0.0
                                         : edge * (0.56 + 0.44 * min(pressure, 1.35)) *
                                               exp(-squareOf(f / corner)) *
                                               (0.93 * sin(h * contact) + 0.07 * sin(1.36 * a)) *
                                               (1.0 + 0.16 * cos(a * 4.2 + variation));
            const double recoil = winding * (1.0 - exp(-0.13 * squareOf(h - 1.0))) * sin(0.83 * a) *
                                  exp(-squareOf(f / (540.0 + force * 910.0)));
            const double lowAngle = lerp(1.57 - 2.58 * atan(f / 166.0) - 0.41 * (h - 1.0),
                                         -twoPi * f * flight - 0.36, high);
            const double highAngle = lerp(-1.03 - f * 0.00069, -twoPi * f * flight, high) +
                                     0.28 * sin(h * 4.36 + variation);
            const double x = fundamental * cos(lowAngle) + scrape * cos(highAngle) +
                             recoil * cos(lowAngle - 0.84 * h);
            const double y = fundamental * sin(lowAngle) + scrape * sin(highAngle) +
                             recoil * sin(lowAngle - 0.84 * h);
            const double seat = squareOf(70.0 / f);
            const double magnitude = sqrt((x * x + y * y) / (1.0 + seat * seat));
            if (magnitude < 0.0004) continue;
            const double kHz = f * 0.001;
            // Winding loss rises rapidly as short waves bend the wrapping.
            const double bend = 94.0 * stiffness * max(0.0, h * h - 68.0) * (1.0 - high);
            const double radiation = n == 1 ? 17.2 : 9.8 - high * 3.25;
            const double loss = (1.25 + radiation * kHz + 1.17 * kHz * kHz + bend) / (8.686 * ring);
            // At the fundamental the strings move more nearly together.
            // More energy survives in the weakly coupled mode after the attack.
            const double share = n <= 8 ? twin * ((n == 1 ? 0.32 : 0.23) + 0.08 * variation) : 0.0;
            const double coupling = n == 1 ? 0.37 + 0.07 * high : 0.63;
            const double split = spread * (n == 1 ? 0.91 - 0.77 * high + 0.14 * sin(kHz * 24.7)
                                                  : 1.0 + 0.29 * sin(h * 2.91) + 0.006 * h * h);
            pair(f, magnitude, atan2(y, x), loss, split, share, coupling, dt);
            power += magnitude * magnitude;
        }
        trim = 1.4142 / sqrt(max(power, 0.0001));
    }

    void tune(double ratio) {
        for (int j = 0; j < count; ++j) modes[j].pitch(ratio);
    }

    double pressure() {
        double out = 0.0;
        for (int j = 0; j < count; ++j) out += modes[j].advance();
        double impulse = 0.0;
        if (arrival < 1.0) {
            if (arrival > 0.0) impulse = impact * squareOf(4.0 * arrival * (1.0 - arrival));
            arrival += sweep;
        }
        return out * trim + impulse;
    }

    double remaining() {
        int j = 0;
        double power = 0.0;
        while (j < count) {
            const double e = modes[j].energy();
            if (e < 1e-12) {
                --count;
                modes[j] = modes[count];
            } else {
                power += e;
                ++j;
            }
        }
        return trim * sqrt(power * 0.5);
    }
};

// The pad or felt puts a short impulse back into the action on landing.
// Its pitch follows the shortened free section, much less than the note does.
struct Contact {
    Mode pad;
    Mode rail;
    Mode flex;
    int left = 0;
    int travel = 0;
    double taper = 0.0;

    void touch(int mechanism, double key, double force, double scatter, bool landing, double dt) {
        if (force == 0.0) {
            left = 0;
            return;
        }
        const bool suction = mechanism == kPluck;
        const double bar = clamp(6.1 * key - 19.0, 135.0, 495.0) * (1.0 + 0.036 * scatter);
        const double tip = suction ? bar : bar * (mechanism == kGrand ? 2.17 : 1.42);
        const double colour = landing ? 1.0 : 1.45;
        const double bed = mechanism == kGrand && !landing ? ramp(key, 48, 1.0, 88, 3.2) : 1.0;
        travel = landing ? roundToInt((0.0024 + 0.0019 * scatter) / dt) : 0;
        const double loss = (landing && suction ? 54.0 : 89.0) * (1.0 + 0.14 * scatter);
        pad.start(tip * colour, force, -0.5 * pi, loss, dt);
        rail.start((68.0 + 0.86 * key) * (1.0 - 0.07 * scatter),
                   force * (suction ? 0.47 : 0.89) * bed, 0.5 * pi, loss * 0.69 / bed, dt);
        const double snap = landing ? 0.17 : 0.32;
        flex.start((1880.0 + bar * 3.3) * (1.0 + 0.07 * scatter), force * snap, -0.5 * pi,
                   loss * 2.95, dt);
        left = roundToInt(0.27 / dt);
        taper = dt / 0.05;
    }

    double sound() {
        if (left <= 0) return 0.0;
        if (travel > 0) {
            --travel;
            return 0.0;
        }
        --left;
        const double tick = pad.advance();
        const double thump = rail.advance();
        const double tap = tick + thump + flex.advance();
        // The long key-bed vibration in the treble can outlast this contact.
        const double t = min(1.0, left * taper);
        return tap * t * t * (3.0 - 2.0 * t);
    }
};
