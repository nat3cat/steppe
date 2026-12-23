// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/keyboard.h"
#include "../../common/script/note_name.h"
#include "../../common/script/paint.h"
#include "../../common/script/room.h"

// The lips and the ringing air move together near the played resonance.
// Solve their slow motion in a frame turning at the key's frequency. The
// fast motion, including the pressure front, is built at the audio rate.
constexpr int kNotes = 12;
constexpr int kModes = 56;

double sq(double x) { return x * x; }

double ease(double x) {
    const double t = clamp(x, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

double family(int kind, double trumpet, double horn, double slide, double tuba) {
    if (kind == 0) return trumpet;
    if (kind == 1) return horn;
    if (kind == 2) return slide;
    return tuba;
}

double openPedal(int kind) { return family(kind, 116.54, 43.65, 58.27, 29.14); }

// Allow the lip to tune a nearby open resonance before lengthening the pipe.
double slot(double ratioToPedal) { return max(2.0, ceil(ratioToPedal * 0.982)); }

int extension(int kind, int key) {
    const double pedal = openPedal(kind);
    return clamp(roundToInt(ftom(slot(mtof(key) / pedal) * pedal) - key), 0, 6);
}

bool pressed(int distance, int i) {
    if (i == 0) return distance == 2 || distance == 3 || distance >= 5;
    if (i == 1) return distance == 1 || distance == 3 || distance == 4 || distance == 6;
    return distance >= 4;
}

struct Valve {
    double x = 0.0, y = 0.0;
    double bx = 0.0, by = 0.0;
    double radius = 0.0, offset = 0.0;

    void start() {
        x = 0.062;
        y = 0.0;
        bx = 0.0;
        by = 0.0;
        radius = 0.0;
        offset = 0.0;
    }

    // Exponential splitting. A saturating aerodynamic negative resistance
    // drives the lip. In between, the two resonators exchange energy by
    // passive steps. The bell follows the phase of the air, not the lip.
    void blow(double dt, double hz, double detune, double pressure, double growth) {
        const double band = 1.0 / (0.0028 + 0.68 / hz);
        const double load = 1.0 - exp(-0.57 * dt * band);
        const double w = twoPi * dt * clamp(detune, -38.0, 38.0);
        const double c = cos(w), s = sin(w);
        const double u = lerp(c * x - s * y, bx, load);
        const double v = lerp(s * x + c * y, by, load);
        const double e = exp(-2.0 * dt * growth);
        const double p2 = sq(pressure);
        // Exact radial solution of dr/dt = growth * r * (1 - r² / p²).
        const double scale = pressure / sqrt(e * p2 + (1.0 - e) * (u * u + v * v) + 1.0e-18);
        x = u * scale;
        y = v * scale;
        if (pressure > 0.0 && x * x + y * y < 1.0e-10) x = min(pressure, 0.0001);
        const double oldX = bx, oldY = by;
        const double follow = 1.0 - exp(-dt * band);
        bx += follow * (x - bx);
        by += follow * (y - by);
        radius = sqrt(bx * bx + by * by);
        const double cross = oldX * by - oldY * bx;
        const double dot = oldX * bx + oldY * by;
        offset = atan2(cross, dot + 1.0e-15) / (twoPi * dt);
    }
};

// Effective bell cut-on, two resonant bands, mouthpiece loss and direct lip
// motion. Frequencies are in Hz. See the fit for the measured constraints.
struct Column {
    double width = 0.0, cutoff = 0.0, lip = 0.0, loss = 0.0;
    double centre = 0.0, height = 0.0, focus = 0.0;
    double upper = 0.0, edge = 0.0, ring = 0.0;
    double rejection = 0.0, throat = 0.0, shock = 0.0;
    bool conical = false;

    void shape(double spread, double bell, double core, double damping, double f1, double g1,
               double q1, double f2, double g2, double q2) {
        width = spread;
        cutoff = bell;
        lip = core;
        loss = damping;
        centre = f1;
        height = g1;
        focus = q1;
        upper = f2;
        edge = g2;
        ring = q2;
    }

    void set(int kind, int mute, double hz, double drive, double opening, double size) {
        // Ease the change from a round front to a sharply steepening one.
        const double extra = drive > 1.07 ? drive - 1.0 : sq(max(0.0, drive - 0.93)) / 0.28;
        const double d = clamp(drive - extra, 0.0, 1.0);
        const double f = min(hz, 1050.0);
        const double stem = family(kind, 1.0, 0.64, 0.70, 0.43);
        conical = kind == 1;
        rejection = 0.0;
        throat = 0.0;
        if (kind == 0) {
            const double bright = ease((f - 280.0) / 310.0);
            const double middle = 1.0 / (1.0 + sq(2.4 * (f / 493.0 - 493.0 / f)));
            const double core = 0.43 + 1.44 * middle - 0.24 * ease((f - 614.0) / 208.0);
            shape(lerp(475.0 + 0.73 * f, 160.0 + 4.2 * f, d),
                  lerp(265.0, 784.0 + 170.0 * bright, d), lerp(core, 2.75 - 0.36 * bright, d),
                  4330.0, 216.0, 1.34, 4.0, 1460.0, 0.4 + 0.63 * bright, 2.8);
        } else if (kind == 1) {
            const double core = lerp(3.25, 9.85, ease((f - 207.0) / 62.0));
            shape(lerp(345.0, 360.0 + 1.08 * f, d), 251.0 + 51.0 * ease((123.0 - f) / 60.0),
                  0.22 + core * sq(1.0 - d), 3100.0, 509.0, 4.23, 2.85, 1120.0, 0.71, 3.7);
            if (mute == 0) throat = 1.1 * ease((f - 66.0) / 44.0) * ease((191.0 - f) / 65.0);
        } else if (kind == 2) {
            shape(lerp(291.0, 402.0 + 1.98 * f, d), 124.0, 0.81 * (1.0 - d), 6700.0, 630.0, 3.0,
                  1.07, 3550.0, 2.65, 0.46);
        } else {
            // The tuba radiates very little of the lip's own motion near
            // the pedal. At the top of the compass it almost sings alone.
            const double core = 2.95 + 25.5 * sq(1.0 - d) * ease((f - 51.0) / 36.0);
            shape(lerp(250.0, 230.0 + min(650.0, 5.1 * f), d), lerp(201.0, 290.0, d), core, 3310.0,
                  235.0, 2.66, 1.70, 458.0, 0.81, 1.62);
        }
        // A mute changes both load and radiation. The narrow neck of the
        // wah leaves a low leak, a deep rejection and a bright cavity band.
        if (mute == 1) {
            conical = false;
            shape(lerp(425.0 * stem + 1.45 * f, 365.0 * stem + 4.85 * f, d), 900.0 * stem,
                  lerp(1.3, 0.45, d), 11700.0 * stem, 5160.0 * stem, 2.45 + 0.8 * d, 0.69,
                  2040.0 * stem, 2.3 - 0.25 * d, 4.25);
        } else if (mute == 2) {
            conical = false;
            shape(lerp(570.0 * stem + 2.05 * f, 425.0 * stem + 15.0 * f, d), 286.0 * stem, 0.1,
                  17400.0 * stem, 266.0 * stem, 14.25 - 0.95 * d, 3.6, 2520.0 * stem,
                  4.7 - 2.55 * d, 3.9);
            rejection = 1250.0 * stem;
        } else if (mute == 3) {
            conical = true;
            const double cup = family(kind, 1.56, 1.0, 0.95, 0.58);
            const double stop = 1.0 - sq(1.0 - d);
            shape(lerp(481.0 * cup, 180.0 * cup + 5.19 * f, stop), 311.0 * cup,
                  0.1 + 1.82 * (1.0 - d), 4480.0 * cup, 581.0 * cup, 1.21 + 1.8 * d, 3.1,
                  1100.0 * cup, 5.5, 4.0);
            rejection = 957.0 * cup;
        }
        const double shift = exp2(0.96 * (opening - 0.5)) * size;
        const double blast = family(kind, 4.4, 1.24, 4.3, 2.0);
        shock = extra * family(kind, 2.6, 0.91, 2.9, 1.0);
        if (mute == 2) shock += 2.15 * d * ease((f / stem - 290.0) / 210.0);
        width *= (1.0 + blast * extra) * clamp(1.0 + 1.8 * min(drive, 0.0), 0.35, 1.0);
        cutoff *= shift;
        centre *= size;
        upper *= shift;
        rejection *= shift;
        loss *= shift;
        edge *= 0.45 + 1.1 * opening + extra;
        if (mute == 2) height *= 1.75 - 1.5 * opening;
    }
};

struct Partial {
    double x = 0.0, y = 0.0, dx = 0.0, dy = 0.0;
    double targetX = 0.0, targetY = 0.0;

    // The phase turns most rapidly at an impedance maximum. Short internal
    // reflections make the response uneven as valves or slide move.
    double excite(const Column& c, double n, double f, double front, double echo, double seat) {
        const double a = c.focus * (f / c.centre - c.centre / f);
        const double b = c.ring * (f / c.upper - c.upper / f);
        const double ratio2 = sq(c.cutoff / f);
        const double roll = c.conical ? sq(ratio2) : ratio2;
        double gain = front * (1.0 + c.lip / (n * n)) / sqrt(1.0 + roll * roll);
        gain *= (1.0 + c.height / (1.0 + a * a)) * (1.0 + c.edge / (1.0 + b * b));
        gain /= 1.0 + sq(f / c.loss);
        if (c.throat > 0.0) gain *= 1.0 + c.throat / (1.0 + sq(1.95 * (f / 237.0 - 237.0 / f)));
        // A sharp pressure front travels faster on the compression than on
        // the rarefaction. Its extra slope reaches the bell above cut-on.
        gain *= 1.0 + c.shock / (1.0 + sq((2.65 * c.centre) / f));
        if (c.rejection > 0.0) {
            const double hole = sq(1.5 * (f / c.rejection - c.rejection / f));
            gain *= (0.035 + hole) / (1.0 + hole);
        }
        const double phase = 0.58 - 0.78 * atan(a) - 0.37 * atan(b);
        const double bounce = echo * f + seat;
        targetX = gain * (cos(phase) + 0.31 * cos(bounce) + 0.17 * cos(2.75 * bounce));
        targetY = gain * (sin(phase) + 0.31 * sin(bounce) + 0.17 * sin(2.75 * bounce));
        return sq(targetX) + sq(targetY);
    }
};

struct Radiation {
    Array<Partial, kModes> mode;
    int count = 0, live = 0;
    double phase = 0.0, step = 0.0, slope = 0.0;
    double aperture = 0.0;

    void start(double angle) {
        phase = angle;
        count = 0;
        live = 0;
        step = 0.0;
        slope = 0.0;
    }

    void drive(const Column& c, double hz, double rate, int frames, double gain, double echo,
               double seat) {
        // In the steepening wave, the flow through the closing slot goes as
        // -log(1 - 2q cos(theta) + q²). Its derivative has exactly geometric
        // coefficients. Sum only propagating modes, with a guard band for a
        // rising bend. Finite bandwidth also bounds the work at pedal notes.
        const double q = exp(-hz / c.width);
        const int used = clamp(ceilToInt(min(0.438 * rate, hz + 9.6 * c.width) / hz), 1, kModes);
        double front = 1.0, energy = 0.0;
        for (int j = 0; j < used; ++j) {
            const double f = hz * (j + 1);
            const double edge = ease((0.45 - f / rate) * 12.0);
            energy += mode[j].excite(c, j + 1.0, f, front * edge, echo, seat);
            front *= q;
        }
        const double scale = gain / sqrt(energy + 1.0e-14);
        live = max(count, used);
        for (int j = 0; j < live; ++j) {
            Partial& m = mode[j];
            if (j >= count) {
                m.x = 0.0;
                m.y = 0.0;
            }
            const double amp = j < used ? scale : 0.0;
            m.dx = (amp * m.targetX - m.x) / frames;
            m.dy = (amp * m.targetY - m.y) / frames;
        }
        count = used;
        const double w = twoPi * hz / rate;
        if (step == 0.0) step = w;
        slope = (w - step) / frames;
    }

    double next(double fluctuation) {
        step += slope;
        phase += step;
        if (phase >= twoPi) phase -= twoPi;
        const double angle = phase + min(step, 0.17) * fluctuation;
        const double c = cos(angle), s = sin(angle);
        aperture = 1.0 - c;
        double x = c, y = s, total = 0.0;
        for (int j = 0; j < live; ++j) {
            Partial& m = mode[j];
            m.x += m.dx;
            m.y += m.dy;
            total += x * m.x + y * m.y;
            const double u = x * c - y * s;
            y = y * c + x * s;
            x = u;
        }
        return total;
    }
};

// Modes on either side of the played slot respond to a burst of wind
// before the air locks to the lip. Keep their free decay through a slur.
struct FreeMode {
    double x = 0.0, y = 0.0, u = 0.0, v = 0.0;
    double radius = 0.0, drive = 0.0;

    void start(double rate, double seconds) {
        radius = exp(-1.0 / (rate * seconds));
        drive = sqrt(6.0 * (1.0 - radius * radius));
        x = 0.0;
        y = 0.0;
    }

    void tune(double turns) {
        const double angle = twoPi * min(0.44, turns);
        u = radius * cos(angle);
        v = radius * sin(angle);
    }

    double next(double force) {
        const double a = u * x - v * y + force * drive;
        y = v * x + u * y;
        x = a;
        return y;
    }
};

// Turbulence passes through the same length of air. A round trip stores
// breath and tongue noise between closures, building a pitched rasp. Both
// interpolants are convex, even on a slur or a fall.
struct Jet {
    Buffer<float> pipe;
    int mask = 0, at = 0, written = 0;
    double low = 0.0, high = 0.0, middle = 0.0, shell = 0.0;
    double kLow = 0.0, kHigh = 0.0;
    double eddy = 0.0, kEddy = 0.0, transit = 0.0;
    double delay = 0.0, drift = 0.0, amplitude = 0.0, rise = 0.0;
    FreeMode lower, upper;
    double pedal = 0.0, burst = 0.0, attack = 0.0;
    Random noise;

    void prepare(double rate) {
        int n = 256;
        while (n < rate / 18.0 + 4.0) n *= 2;
        pipe.resize(n);
        mask = n - 1;
    }

    void start(double rate, int seed, int kind, int mute) {
        noise.seed(seed);
        pedal = openPedal(kind) / rate;
        lower.start(rate, 0.013);
        upper.start(rate, 0.008);
        burst = 0.0;
        at = 0;
        written = 0;
        low = 0.0;
        high = 0.0;
        middle = 0.0;
        shell = 0.0;
        eddy = 0.0;
        kLow = 1.0 - exp(-twoPi * family(kind, 285.0, 165.0, 165.0, 85.0) / rate);
        const double top = family(kind, 3200.0, 1010.0, 2210.0, 825.0);
        kHigh = 1.0 - exp(-twoPi * min(top * (mute == 0 ? 1.0 : 1.87), rate * 0.41) / rate);
        kEddy = 1.0 - exp(-twoPi * 123.0 / rate);
        // A random change in transit time perturbs the higher modes more
        // than the fundamental. Hold its rms in seconds across rates.
        const double us = family(kind, 6.7, 4.1, 6.2, 12.0);
        transit = 1.0e-6 * us * rate * sqrt(3.0 * (2.0 - kEddy) / kEddy);
        delay = 0.0;
        amplitude = 0.0;
    }

    void drive(double period, double gain, double noiseGain, int frames) {
        const double length = clamp(period, 2.0, mask - 1.0);
        if (delay == 0.0) delay = length;
        drift = (length - delay) / frames;
        rise = (gain - amplitude) / frames;
        const double f = 1.0 / period;
        const double spacing = f / slot(f / pedal);
        lower.tune(f - spacing);
        upper.tune(2.0 * f + spacing);
        attack = (noiseGain - burst) / frames;
    }

    double next(double opening) {
        delay += drift;
        amplitude += rise;
        burst += attack;
        const int back = floorToInt(delay);
        double wave = 0.0;
        if (written > back) {
            wave = lerp(pipe[(at - back) & mask], pipe[(at - back - 1) & mask], delay - back);
        }
        const double turbulence = noise.bipolar();
        eddy += kEddy * (turbulence - eddy);
        const double wind = turbulence * (0.37 + 0.63 * opening) + 0.81 * wave;
        high += kHigh * (wind - high);
        middle += kHigh * (high - middle);
        shell += kHigh * (middle - shell);
        low += kLow * (shell - low);
        pipe[at] = static_cast<float>(high);
        at = (at + 1) & mask;
        written = min(mask, written + 1);
        const double rough = lower.next(turbulence) + 0.71 * upper.next(turbulence);
        return (shell - low) * amplitude + burst * rough;
    }
};

struct Phrase {
    int kind = 0, mute = 0, style = 0, players = 1;
    double breath = 0.0, tongue = 0.0, buzz = 0.0, opening = 0.0;
    double air = 0.0, motion = 0.0, vibrato = 0.0, speed = 0.0, flutter = 0.0;
    double swell = 0.0, release = 0.0, length = 1.0;
    double pitch = 0.0, pan = 0.0, volume = 0.0;
    bool held = false;
};

struct Player {
    Valve valve;
    Radiation bell;
    Jet wind;
    Random random;
    double age = 0.0, closing = 0.0, mouth = 0.0, strength = 0.0;
    double lag = 0.0, lifted = 0.0, travel = 0.0;
    double nerves = 0.0, hand = 0.0, gust = 0.0, tremor = 0.0;
    double vibratoPhase = 0.0, flutterPhase = 0.0;
    double seat = 0.0, detune = 0.0, speed = 0.0, size = 0.0, response = 0.0;
    double lean = 0.0, slip = 0.0, vent = 0.0, oldHz = 0.0;
    double disorder = 0.0, coupling = 0.0, dDisorder = 0.0, dCoupling = 0.0;
    double left = 0.0, right = 0.0, dl = 0.0, dr = 0.0;
    bool active = false, done = false;

    void start(int seed, int index, const Phrase& p, double rate) {
        random.seed(seed);
        wind.start(rate, seed + 1729, p.kind, p.mute);
        valve.start();
        bell.start(twoPi * random.next());
        active = false;
        done = false;
        lag = index == 0 ? 0.0 : 0.008 * index + 0.014 * random.next();
        age = -lag;
        lifted = 0.0;
        closing = 0.0;
        travel = 0.0;
        mouth = 0.0;
        strength = 0.0;
        nerves = 0.0;
        hand = 0.0;
        gust = 0.0;
        tremor = 0.0;
        vibratoPhase = random.next();
        flutterPhase = random.next();
        seat = index == 0 ? 0.0 : (index == 1 ? -1.0 : 1.0);
        if (p.players == 2) seat = index == 0 ? 0.8 : -0.8;
        detune = 4.8 * seat + 1.35 * random.bipolar();
        speed = 1.0 + 0.073 * random.bipolar();
        size = 1.0 + 0.04 * random.bipolar();
        response = 1.0 + 0.16 * random.bipolar();
        lean = random.bipolar();
        slip = 0.0;
        vent = 0.0;
        oldHz = 0.0;
        disorder = 0.0;
        coupling = 0.0;
        left = 0.0;
        right = 0.0;
    }

    void slur(int from, int to, int kind) {
        // A valve in transit briefly vents the pipe. Lip slurs with the
        // same fingering and travel along the slide keep the bore closed.
        const int a = extension(kind, from), b = extension(kind, to);
        int moved = 0;
        for (int i = 0; i < 3; ++i)
            if (pressed(a, i) != pressed(b, i)) ++moved;
        const double interval = to - from;
        const double change = kind == 2 ? 0.05 : 0.08 + 0.11 * moved;
        vent = from == to ? 0.0 : change * response;
        slip = clamp(interval, -12.0, 12.0) * (kind == 2 ? -1.9 : -0.82) * response;
        closing = 0.0;
        lifted = 0.0;
        travel = 0.0;
    }

    // Detuning while the air first finds a slot. A strongly tongued
    // tuba locks much closer to pitch than a gentle puff. With a long
    // breath it is the bottom register that needs the strongest pull.
    double entrance(const Phrase& p, double tau, bool shortNote) {
        if (age >= 0.31) return 0.0;
        const int kind = p.kind;
        const double lock = shortNote ? 1.24 : family(kind, 1.77, 2.55, 2.2, 2.36);
        const double settle = exp(-age / (lock * tau)) * ease((0.31 - age) / 0.14);
        double scoop = family(kind, -54.0 + 37.0 * ease((p.pitch - 61.0) / 11.0),
                              -112.0 + 127.0 * ease((p.pitch - 43.0) / 19.0), -19.0,
                              -139.0 + 68.0 * ease((40.0 - p.pitch) / 8.0));
        double dip = 0.0;
        if (shortNote) {
            scoop *= kind == 3 ? 0.47 - 0.37 * ease((p.breath - 0.49) / 0.36) : 0.47;
        } else if (p.mute == 0 && p.style != 2) {
            const double force = ease((p.breath - 0.43) / 0.41);
            if (kind == 0) {
                dip = 116.0 * force * ease((68.0 - p.pitch) / 8.0) * (1.0 - exp(-age / 0.019)) *
                      exp(-age / 0.055) * ease((0.31 - age) / 0.14);
            } else if (kind == 1) {
                // A low horn may catch the underside of the resonance
                // after the first few waves, before settling above it.
                scoop = -21.0 + 36.0 * ease((p.pitch - 44.0) / 16.0);
                dip = (65.0 + 130.0 * sq(max(0.0, -lean))) * ease((58.0 - p.pitch) / 11.0) *
                      p.motion * ease((age - 0.018) / 0.043) * ease((0.16 - age) / 0.09);
            } else if (kind == 2) {
                scoop = -7.0;
                dip = 43.0 * force * ease((44.0 - p.pitch) / 7.0) * ease((age - 0.003) / 0.024) *
                      ease((0.134 - age) / 0.088);
            } else {
                scoop *= 0.64 + 0.36 * ease((p.pitch - 39.0) / 7.0);
                scoop = lerp(-14.0, scoop, force * ease((53.0 - p.pitch) / 6.0));
            }
        }
        return settle * (scoop + (58.0 * lean + 135.0 * nerves) * p.motion) - dip;
    }

    void shape(const Phrase& p, int frames, double rate) {
        if (done) return;
        const double dt = frames / rate;
        age += dt;
        if (!p.held) lifted += dt;
        if (age < 0.0) return;
        active = true;
        const int kind = p.kind;
        const bool shortNote = p.style == 3;
        const bool falling = p.style == 5;
        // The player can finger a silent note or take another breath
        // without changing keys.
        if (p.held && !shortNote && p.breath == 0.0 && mouth < 0.00001) age = 0.0;
        const double length = family(kind, 0.187, 0.150, 0.084, 0.13) * response * p.length;
        const bool shut = (!p.held && lifted >= lag && age > 0.03) || (shortNote && age >= length);
        if (shut) closing += dt;

        // Air first passes the tongue. A soft entrance carries a small
        // initial swell. After it the jaw and the supply change separately.
        const double bass = shortNote ? 0.039 : 0.016 + 0.034 * p.breath;
        const double tau = family(kind, 0.020, 0.041, 0.027, bass) * response;
        const double accent = p.style == 2 ? 1.0 : (shortNote ? 0.76 : 0.0);
        const double tongue = min(1.0, p.tongue + 0.25 * accent);
        const double strike = age / (tau * (1.36 - 0.82 * tongue));
        const double pulse = strike * exp(1.0 - strike);
        const double shoulder = exp(-age / 0.23);
        const double swell = p.style == 4 ? 0.26 + 0.74 * ease(age / p.swell) : 1.0;
        nerves += 0.10 * (random.bipolar() - nerves);
        hand += 0.015 * (random.bipolar() - hand);
        gust += 0.038 * (random.bipolar() - gust);
        tremor += 0.008 * (random.bipolar() - tremor);
        vibratoPhase += dt * p.speed * speed * (1.0 + 0.48 * tremor);
        vibratoPhase -= floor(vibratoPhase);
        // With a tight lip the rolled tongue can give way to a faster
        // growl. Its rate follows the air and it tugs at the lip itself.
        const double growl = ease((p.buzz - 0.55) / 0.28);
        const double roll = lerp(22.5, 29.75 + 14.45 * p.breath, growl);
        flutterPhase += dt * (roll + 8.0 * nerves + 5.0 * hand + 1.3 * lean);
        flutterPhase -= floor(flutterPhase);
        const double vibrato =
            (sin(twoPi * vibratoPhase) + 0.15 * sin(2.0 * twoPi * vibratoPhase)) * p.vibrato *
            ease((age - 0.095) / 0.38);
        const double tongueWave = sin(twoPi * flutterPhase);
        const double flutter = p.flutter * sq(0.5 + 0.5 * tongueWave);
        const double high = ease((p.pitch - family(kind, 60.0, 48.0, 43.0, 35.0)) /
                                 family(kind, 12.0, 14.0, 14.0, 17.0));
        const double push = shoulder * ((0.25 + (1.0 - high) * 0.12) * (1.0 - p.breath) +
                                        0.29 * accent + 0.098 * lean);
        const double movement = (0.81 * gust + 1.6 * tremor + 0.027 * lean) * p.motion;
        const double support = shortNote ? 0.09 * (1.0 - p.breath) : 0.0;
        // The bottom of a slide or a tuba can speak with a burst. A high
        // sustained note often takes another breath of support to fill.
        const double climb = lerp(family(kind, 0.044, 0.123, 0.061, 0.023),
                                  family(kind, 0.153, 0.14, 0.30, 0.211), high);
        const double lift = (1.0 - accent) * sq(p.breath) * climb * (p.mute == 0 ? 1.0 : 0.38) *
                            exp(-age / (0.16 + 0.12 * high));
        const double surge = age / (3.2 * tau);
        const bool sustained = p.mute == 0 && accent == 0.0;
        const double startPush = (1.0 - high) * (1.0 - accent) * sq(surge * exp(1.0 - surge)) *
                                 family(kind, sustained ? -0.063 : 0.045, 0.02, 0.095, 0.076);
        const double taper = shortNote ? 0.34 * ease((age / length - 0.61) / 0.46) : 0.0;
        const double target = shut ? 0.0
                                   : clamp(p.breath * swell *
                                               (1.0 + push + movement + support + startPush - lift -
                                                taper + 0.0024 * vibrato - 0.40 * flutter - vent),
                                           0.0, 1.12);
        double time = (1.95 - 1.46 * tongue) * tau;
        if (sustained)
            time *= family(kind, 1.0 + 0.47 * ease((68.0 - p.pitch) / 8.0),
                           1.0 + 0.25 * (1.0 - high), 1.0 + 0.25 * high, 1.0 + 0.20 * sq(p.breath));
        if (shortNote) time *= family(kind, 1.58, 1.28, 1.38, 1.35);
        if (p.mute == 3) time *= 0.62;
        if (p.style == 1 && age > 0.16) time = 0.016;
        if (shut) time = shortNote ? (kind == 2 ? 0.01 : 0.013) : p.release * 0.23;
        // Integrate travel so changing Release cannot turn the fall
        // around. Support a moving slide with air, then shut it quickly.
        if (shut && falling) {
            travel += dt / p.release;
            time = kind == 2 ? p.release / (0.08 + 1.30 * travel * sqrt(travel))
                             : p.release * (travel < 2.9 ? 1.04 : 0.09);
        }
        if (oldHz == 0.0) mouth = target * (0.14 + 0.44 * tongue);
        mouth += (target - mouth) * (1.0 - exp(-dt / time));

        // A little unsteadiness remains behind the vibrato.
        const double lip = entrance(p, tau, shortNote);
        const double looseLip = (1.76 - 0.8 * high) * (1.0 + 0.48 * ease((0.62 - p.breath) / 0.35));
        const double looseness = family(kind, looseLip, 0.97, 0.48, 1.08 + 1.7 * (1.0 - high)) *
                                 (1.12 - 0.35 * p.breath);
        const double wander = (26.0 * nerves + 83.0 * hand) * p.motion * looseness;
        double bend = -10.0 * sq(min(travel / 2.9, 1.0));
        if (falling && kind == 2) {
            const double reach = 0.19 * (1.0 + 0.28 * lean * p.motion);
            const double extraLength = reach * (1.0 - exp(-0.63 * sq(travel)));
            bend = -12.0 * log2(1.0 + extraLength);
        }
        const double hz = clamp(mtof(p.pitch + bend), 8.0, rate * 0.42);
        const double relax = falling && kind == 2 ? 45.0 : 130.0;
        const double centsOff =
            detune + lip + wander + slip + vibrato + 17.0 * flutter - relax * closing;
        const double growth = (2.24 + 3.2 * tongue + 1.8 * p.breath) / tau;
        valve.blow(dt, hz, hz * 0.00091 * centsOff, mouth, growth);
        slip *= exp(-dt / 0.046);
        vent *= exp(-dt / 0.025);

        const double r = valve.radius;
        if (closing > 0.0 && r < 0.00002 && mouth < 0.00002) {
            done = true;
            active = false;
            strength = 0.0;
            return;
        }
        // Limit a jump in the target pitch. A bend never drives a mode
        // from the audible band through Nyquist within a single ramp.
        const double loose = 0.055 - 0.011 * ease((p.breath - 0.65) / 0.22);
        const double pull = p.flutter * growl * tongueWave * min(loose * hz, 18.0);
        double f = clamp(hz + valve.offset - pull, 8.0, rate * 0.42);
        if (oldHz > 0.0) f = clamp(f, 0.89 * oldHz, 1.105 * oldHz);
        oldHz = f;
        const double bloom = shoulder * (0.30 - 0.38 * p.breath) * (1.0 + 0.64 * lean);
        const double attack = accent * (shortNote ? ease((1.18 - age / length) / 0.48) : shoulder);
        const double bite = family(kind, 0.53 - 0.2 * p.breath, 0.17, -0.04 + 0.06 * p.breath,
                                   0.20 - 0.985 * p.breath);
        const double colour = (r - 0.28) / 0.59 + 0.90 * (p.buzz - 0.5) + bloom +
                              0.17 * tongue * pulse + bite * attack + 0.14 * p.flutter -
                              0.25 * flutter + p.motion * (0.45 * gust + 0.035 * lean);
        Column column;
        column.set(kind, p.mute, f, colour, p.opening, size);
        // The first waves in the pipe carry more of the lip and little
        // of the steepening from consecutive round trips.
        if (p.mute == 0) {
            column.lip += family(kind, 2.9, 8.4, 7.7, 2.1) * sq(p.breath) * (1.0 - 0.75 * accent) *
                          exp(-age / 0.043);
            // A hard tongue can close the lip completely. The sharp
            // compression carries the high trumpet and the trombone bark.
            if (kind == 0) {
                const double closure =
                    attack * ease((f - 345.0) / 485.0) * (0.35 + 0.65 * ease((r - 0.35) / 0.45));
                column.lip *= 1.0 - 0.98 * closure;
                column.loss *= 1.0 + 1.15 * closure;
            } else if (kind == 2) {
                const double bark = attack * ease((p.breath - 0.855) / 0.113);
                column.width *= 1.0 + (0.37 + 0.29 * ease((f - 78.0) / 78.0)) * bark;
                column.loss *= 1.0 + 1.42 * bark;
                column.shock += 0.74 * bark;
            }
        }
        const double position = clamp(p.pan + 0.247 * seat, 0.0, 1.0);
        const double weight = p.players == 1 ? 1.0 : (p.players == 2 ? 0.665 : 0.548);
        dl = (sqrt(2.0 * (1.0 - position)) * weight - left) / frames;
        dr = (sqrt(2.0 * position) * weight - right) / frames;
        const double trim = family(kind, 0.93, 1.08, 1.02, 1.24);
        const double registerGain =
            exp2(clamp((p.pitch - family(kind, 68.0, 55.0, 52.0, 43.0)) * 0.017, -0.42, 0.38));
        const double gain = 0.37 * p.volume * trim * registerGain;
        // A rolled tongue interrupts the jet even while the slower air
        // supply remains steady. Escaping air excites the free modes.
        strength = r * (0.15 + 0.85 * r) * (1.0 + 0.12 * p.flutter - 0.69 * flutter);
        const double echo = twoPi * family(kind, 0.00073, 0.0019, 0.00158, 0.00255) * size;
        const double handAngle = 1.3 * lean + 1.7 * r + p.motion * (hand + tremor + 0.5 * gust);
        bell.drive(column, f, rate, frames, gain * strength, echo, handAngle);
        // At low pitches the neighbouring standing wave also shakes the
        // aperture. These faint sidebands stay below the upper guard band.
        const double shake = family(kind, 0.006, 0.021, 0.033, 0.088) * ease((230.0 - f) / 155.0) *
                             p.motion * (0.32 + 0.68 * r);
        const double irregular = 1.25 * p.motion + 1.11 * p.air;
        const double jitter = wind.transit * (p.mute == 0 ? 1.0 : 0.56) *
                              (irregular * (1.0 + 1.8 * pulse + 1.25 * vent) + flutter);
        dCoupling = (shake - coupling) / frames;
        dDisorder = (jitter - disorder) / frames;
        const double hiss = family(kind, 0.178, 0.095, 0.132, 0.19);
        const double flow =
            hiss * strength + 0.50 * mouth * (tongue * pulse + vent + 0.46 * flutter);
        const double transient =
            (pulse * (0.10 + 0.1 * tongue) + 0.3 * vent + 0.075 * flutter) * mouth;
        const double leak =
            family(kind, 0.02 + 0.045 * (1.0 - high) * ease((0.56 - p.breath) / 0.28), 0.015, 0.018,
                   0.04 + 0.044 * ease((194.0 - f) / 97.0));
        const double jet = gain * p.air * (p.mute == 0 ? 1.0 : 1.0 - 0.55 * r);
        wind.drive(rate / f, jet * flow * sqrt(rate / 48000.0), jet * (transient + leak * strength),
                   frames);
    }

    double next() {
        left += dl;
        right += dr;
        coupling += dCoupling;
        disorder += dDisorder;
        const double tone = bell.next(wind.eddy * disorder);
        const double opening = 1.0 + coupling * wind.lower.y;
        return tone * opening + wind.next(bell.aperture);
    }
};

// A horn faces the back of the chamber. More of its pressure reaches
// us by reflection. Keep the direction of each bell through a patch
// change and the end of a stolen note.
struct Seats {
    Buffer<double> l, r, wall;
    int head = 0, mask = 0;

    void prepare(int frames) {
        int n = 64;
        while (n < frames) n *= 2;
        l.resize(n);
        r.resize(n);
        wall.resize(n);
        mask = n - 1;
    }

    void add(int ahead, double x, double y, double angle) {
        const int pos = (head + ahead) & mask;
        l[pos] += x;
        r[pos] += y;
        wall[pos] += 0.5 * angle * (x + y);
    }

    void advance() {
        l[head] = 0.0;
        r[head] = 0.0;
        wall[head] = 0.0;
        head = (head + 1) & mask;
    }
};

// A stolen note can be in the middle of a steep pressure front. Play
// back its recent path into a short fade while its slot is already free.
struct History {
    Buffer<double> l, r;
    int mask = 0, head = 0, used = 0;

    void prepare(int n) {
        l.resize(n);
        r.resize(n);
        mask = n - 1;
    }

    void remember(double x, double y) {
        l[head] = x;
        r[head] = y;
        head = (head + 1) & mask;
        used = min(used + 1, mask);
    }

    void spill(Seats& seats, double angle) {
        for (int i = 0; i < used; ++i) {
            const int src = (head - 1 - i) & mask;
            const double a = ease(1.0 - i / (used + 0.0));
            seats.add(i, a * l[src], a * r[src], angle);
        }
        used = 0;
    }
};

struct Note {
    Array<Player, 3> desk;
    History history;
    Phrase p;
    int tick = 0, key = 0;
    double envelope = 0.0, angle = 0.0;

    bool shape(int frames, double rate) {
        envelope = 0.0;
        bool playing = false;
        for (int j = 0; j < p.players; ++j) {
            Player& a = desk[j];
            a.shape(p, frames, rate);
            playing = playing || !a.done;
            envelope = max(envelope, a.strength);
        }
        tick = frames;
        return playing;
    }
};

struct Stage {
    RoomDelays room;
    Buffer<double> back;
    Array<int, 4> path;
    Array<double, 8> filter, decay;
    double damping = 0.0;
    double left = 0.0, right = 0.0;

    void prepare(double rate) {
        room.prepare(0.09 * rate, 0.07 * rate);
        back.resize(room.earlyMask + 1);
        path[0] = roundToInt(rate * 0.0043);
        path[1] = roundToInt(rate * 0.00694);
        path[2] = roundToInt(rate * 0.01386);
        path[3] = roundToInt(rate * 0.01837);
        const Array<double, 12> taps = {8.7,  13.2,  15.95, 20.3, 24.1, 29.85,
                                        33.4, 37.05, 46.3,  52.8, 61.7, 72.45};
        const Array<double, 8> paths = {28.1, 30.7, 34.3, 37.9, 42.7, 47.3, 53.9, 59.1};
        for (int i = 0; i < 12; ++i) {
            const double t = taps[i];
            room.tapL[i] = roundToInt(rate * 0.001 * t);
            room.tapR[i] = roundToInt(rate * 0.001 * (t + 3.5 * cos(i * 1.7)));
            room.gainL[i] = 0.56 * exp(-t * 0.025) * (i % 3 == 1 ? -1.0 : 1.0);
            room.gainR[i] = 0.54 * exp(-t * 0.024) * (i % 4 == 2 ? -1.0 : 1.0);
        }
        for (int i = 0; i < 8; ++i) {
            room.length[i] = roundToInt(rate * 0.001 * paths[i]);
            decay[i] = exp(-6.91 * 0.001 * paths[i] / 1.24);
        }
        damping = 1.0 - exp(-twoPi * 4700.0 / rate);
    }

    double echo(int j) { return back[(room.earlyAt - path[j]) & room.earlyMask]; }

    void play(Seats& seats, double mix) {
        const int i = seats.head;
        const double l = seats.l[i], r = seats.r[i];
        room.reflect(l, r);
        // Only the difference between the two paths to each ear is
        // missing from the centred room. It vanishes towards DC and
        // leaves the balance of the bell intact when folded to mono.
        back[room.earlyAt] = seats.wall[i];
        const double side = 1.13 * (1.0 - mix) * (echo(0) - echo(1) + 0.61 * (echo(2) - echo(3)));
        seats.advance();
        Array<double, 8> output;
        for (int j = 0; j < 8; ++j) {
            filter[j] += damping * (room.line(j) - filter[j]);
            output[j] = decay[j] * filter[j];
        }
        room.feed(output, 0.124 * (l + r + room.el + room.er), 0.16 * (l - r + room.el - room.er));
        left = (1.0 - 0.58 * mix) * l + mix * (room.el + room.tl + side);
        right = (1.0 - 0.58 * mix) * r + mix * (room.er + room.tr - side);
    }
};

double protect(double x) {
    const double a = abs(x);
    if (a < 0.84) return x;
    return sign(x) * (1.0 - 0.16 / (1.0 + 6.25 * (a - 0.84)));
}

#include "illustration.h"

struct Aurora : Instrument {
    static constexpr Info info = {
        .name = "Aurora",
        .id = "com.suppleaudio.aurora",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Orchestral brass with vibrating lips and a resonant air column. Play trumpet, French "
            "horn, tenor trombone or tuba.",
        .features = {"com.suppleaudio:brass", "synthesizer", "stereo"},
        .channels = {2, 1},
        .voices = kNotes,
    };

    Param instrument = choice("Instrument", {"Trumpet", "Horn", "Trombone", "Tuba"}, 0)
                           .in("Brass")
                           .help("Choose the bore and bell for the next note, at concert pitch.");
    Param mute = choice("Mute", {"Open", "Straight", "Wah", "Stopped"}, 0)
                     .in("Brass")
                     .help("Change the bell load on the next note. Move Opening to shape a wah.");
    Param players =
        choice("Players", {"Solo", "Pair", "Section"}, 0)
            .in("Brass")
            .help("One, two or three independent players per note, seated across the stage.");
    Param articulation =
        choice("Articulation", {"Sustain", "Legato", "Marcato", "Staccato", "Swell", "Fall"}, 0)
            .in("Brass")
            .help("Legato connects overlapping keys in one line. Fall bends down on release.");
    Param breath = percent("Breath", 60)
                       .polyModulated()
                       .in("Player")
                       .help(
                           "Ride blowing pressure from silence to full brass. Pressure expression "
                           "adds force.");
    Param touch = percent("Touch", 85)
                      .in("Player")
                      .help("How much key velocity moves the breath around its setting.");
    Param tongue = percent("Tongue", 56)
                       .polyModulated()
                       .in("Player")
                       .help("From a rounded entry to a quick, sharply tongued attack.");
    Param buzz =
        percent("Buzz", 50)
            .polyModulated()
            .in("Player")
            .help("Tighten the lip closure to bring out upper harmonics without blowing harder.");
    Param air = percent("Air", 29).polyModulated().in("Player").help(
        "Turbulence through the lip opening and the puff at each attack.");
    Param opening =
        percent("Opening", 50)
            .polyModulated()
            .in("Player")
            .help("Drag the bell to the right to open the hand and raise the upper resonance.");
    Param motion =
        percent("Motion", 51)
            .in("Expression")
            .help("Small independent movements of jaw, breath and pitch in a held note.");
    Param vibrato =
        cents("Vibrato", 0, 45, 3.6)
            .polyModulated()
            .in("Expression")
            .help("Pitch depth after the note settles. Note vibrato adds up to 28 cents.");
    Param rate = frequency("Rate", 3, 8, 5.2)
                     .in("Expression")
                     .help("Vibrato speed before each player's small variations.");
    Param flutter = percent("Flutter", 0)
                        .polyModulated()
                        .in("Expression")
                        .help("Roll the tongue. Turn up Buzz with Flutter for a faster growl.");
    Param release = milliseconds("Release", 35, 620, 158)
                        .activeUnless(articulation, {"Staccato"})
                        .in("Expression")
                        .help("Time to let the air go. Longer values draw out a fall.");
    Param length = percent("Length", 100, 40, 400)
                       .curved(Curve::Log)
                       .activeWhen(articulation, {"Staccato"})
                       .in("Expression")
                       .help("Shorten or lengthen the next staccato. An early lift still ends it.");
    Param glide = milliseconds("Glide", 0, 350, 21)
                      .activeWhen(articulation, {"Legato"})
                      .in("Expression")
                      .help("Travel time between overlapping keys in a legato line.");
    Param swell = milliseconds("Swell Time", 150, 4800, 960)
                      .activeWhen(articulation, {"Swell"})
                      .in("Expression")
                      .help("Time to reach full breath in a swell.");
    Param hall = percent("Hall", 33)
                     .smoothed(20)
                     .in("Stage")
                     .help(
                         "Move back from the bell into a chamber with early reflections and a "
                         "diffuse tail.");
    Param level =
        decibels("Level", -48, 6, -9).smoothed(20).in("Stage").help("Output level after the room.");
    Param peakL = decibels("Left Peak", -100, 0, -100)
                      .meter()
                      .in("Stage")
                      .help("Left output peak with a slow return.");
    Param peakR = decibels("Right Peak", -100, 0, -100)
                      .meter()
                      .in("Stage")
                      .help("Right output peak with a slow return.");

    Array<Note, kNotes> notes;
    Seats seats;
    Stage stage;
    SharedArray<int, kNotes> keyLight;
    SharedArray<float, kNotes> keyForce;
    SharedArray<float, kNotes> keyOpening;
    int strokes = 0, frames = 1;
    double peakLeft = 0.0, peakRight = 0.0, decay = 0.0;

    void factoryPatches(Patches& p) {
        p.add("Concert Trumpet").set(instrument, "trumpet").route("modwheel>vibrato", 18);
        p.add("Trumpets at the Gate")
            .set(players, "pair")
            .set(articulation, "marcato")
            .set(breath, 65)
            .set(tongue, 83)
            .set(opening, 62)
            .set(hall, 42)
            .set(level, -11);
        p.add("Trumpet in Blue")
            .set(articulation, "legato")
            .set(glide, 28)
            .set(breath, 48)
            .set(tongue, 32)
            .set(buzz, 43)
            .set(vibrato, 15)
            .set(rate, 4.7)
            .set(air, 46)
            .set(level, -6)
            .route("modwheel>breath", 39);
        p.add("Straight Mute Calls")
            .set(mute, "straight")
            .set(articulation, "staccato")
            .set(length, 84)
            .set(touch, 73)
            .set(tongue, 72)
            .set(air, 19)
            .set(buzz, 42)
            .set(hall, 24);
        p.add("Wah on the Wheel")
            .set(mute, "wah")
            .set(opening, 18)
            .set(breath, 56)
            .set(vibrato, 13)
            .set(tongue, 47)
            .set(hall, 21)
            .route("modwheel>opening", 82);
        p.add("Last Train Fall")
            .set(mute, "wah")
            .set(articulation, "fall")
            .set(breath, 61)
            .set(buzz, 56)
            .set(opening, 68)
            .set(release, 165)
            .set(hall, 23);
        p.add("Horn by the Lake")
            .set(instrument, "horn")
            .set(articulation, "legato")
            .set(breath, 56)
            .set(tongue, 36)
            .set(glide, 24)
            .set(vibrato, 6)
            .set(release, 235)
            .set(hall, 42)
            .route("modwheel>breath", 29);
        p.add("Hillside Horns")
            .set(instrument, "horn")
            .set(players, "section")
            .set(breath, 69)
            .set(touch, 66)
            .set(vibrato, 2)
            .set(hall, 49)
            .set(release, 201)
            .set(motion, 62);
        p.add("Stopped Horns")
            .set(instrument, "horn")
            .set(mute, "stopped")
            .set(players, "pair")
            .set(articulation, "marcato")
            .set(tongue, 72)
            .set(breath, 56)
            .set(buzz, 55)
            .set(opening, 36)
            .set(hall, 29);
        p.add("Horn Choir Swell")
            .set(instrument, "horn")
            .set(players, "section")
            .set(articulation, "swell")
            .set(swell, 1470)
            .set(release, 290)
            .set(breath, 72)
            .set(vibrato, 7)
            .set(tongue, 27)
            .set(hall, 54);
        p.add("Tenor Slide")
            .set(instrument, "trombone")
            .set(articulation, "legato")
            .set(tongue, 48)
            .set(glide, 110)
            .set(vibrato, 9)
            .set(hall, 24)
            .route("modwheel>vibrato", 21);
        p.add("Trombone Chorale")
            .set(instrument, "trombone")
            .set(players, "section")
            .set(touch, 70)
            .set(breath, 58)
            .set(air, 18)
            .set(buzz, 41)
            .set(vibrato, 2)
            .set(release, 278)
            .set(tongue, 40)
            .set(hall, 45);
        p.add("Trombone Punches")
            .set(instrument, "trombone")
            .set(players, "pair")
            .set(articulation, "staccato")
            .set(length, 148)
            .set(tongue, 78)
            .set(breath, 66)
            .set(buzz, 56)
            .set(hall, 22)
            .set(level, -11);
        p.add("Fluttering Slides")
            .set(instrument, "trombone")
            .set(articulation, "legato")
            .set(glide, 72)
            .set(motion, 64)
            .set(breath, 68)
            .set(buzz, 58)
            .set(air, 49)
            .set(flutter, 62)
            .route("modwheel>flutter", 38);
        p.add("Trombone Growl")
            .set(instrument, "trombone")
            .set(buzz, 83)
            .set(flutter, 73)
            .set(breath, 58)
            .set(tongue, 61)
            .set(air, 37)
            .set(hall, 18)
            .route("modwheel>flutter", 27);
        p.add("Slide Fall")
            .set(instrument, "trombone")
            .set(articulation, "fall")
            .set(buzz, 88)
            .set(release, 176)
            .set(hall, 12);
        p.add("Bandstand Tenor")
            .set(instrument, "trombone")
            .set(buzz, 69)
            .set(opening, 59)
            .set(touch, 74)
            .set(breath, 62)
            .set(motion, 22)
            .set(vibrato, 1.2)
            .set(tongue, 54)
            .set(air, 26)
            .set(hall, 16)
            .route("modwheel>vibrato", 15);
        p.add("Grand Tuba")
            .set(instrument, "tuba")
            .set(breath, 66)
            .set(tongue, 47)
            .set(vibrato, 1)
            .set(air, 24)
            .set(hall, 32)
            .set(release, 177);
        p.add("Tuba Footsteps")
            .set(instrument, "tuba")
            .set(articulation, "staccato")
            .set(tongue, 79)
            .set(breath, 63)
            .set(touch, 63)
            .set(hall, 21);
        p.add("Tuba and Shadow")
            .set(instrument, "tuba")
            .set(players, "pair")
            .set(articulation, "swell")
            .set(swell, 738)
            .set(motion, 73)
            .set(breath, 66)
            .set(buzz, 61)
            .set(release, 360)
            .set(hall, 52);
        p.add("Breath Controller")
            .set(articulation, "legato")
            .set(breath, 0)
            .set(touch, 0)
            .set(vibrato, 0)
            .set(air, 38)
            .set(glide, 13)
            .route("breath>breath", 100)
            .route("modwheel>vibrato", 28);
    }

    void prepare() {
        const double sr = sampleRate();
        frames = roundToInt(sr * 0.00145);
        decay = exp(-1.0 / (0.31 * sr));
        int n = 64;
        while (n < 0.00275 * sr) n *= 2;
        seats.prepare(max(n, maxBlockSize()));
        for (Note& note : notes) {
            note.history.prepare(n);
            for (Player& a : note.desk) a.wind.prepare(sr);
        }
        stage.prepare(sr);
        // The longest fall can feed the room for nearly two seconds.
        // Allow the low modes of a full section to decay after that.
        setTail(roundToInt(4.5 * sr));
    }

    void update() {
        setVoiceMode(articulation.index() == 1 ? VoiceMode::Legato : VoiceMode::Poly);
        setGlide(articulation.index() == 1 && voicePlaying(0) && notes[0].p.held ? glide.value()
                                                                                 : 0.0);
    }

    void startVoice(int v, bool retrigger) {
        Note& note = notes[v];
        Phrase& p = note.p;
        const int key = voiceKey(v);
        p.held = true;
        // The voice bank takes its slide time at note-on. Arm the
        // next join only while the player is still blowing this note.
        if (articulation.index() == 1) setGlide(glide);
        if (!retrigger) {
            for (int j = 0; j < p.players; ++j) note.desk[j].slur(note.key, key, p.kind);
        } else {
            note.history.spill(seats, note.angle);
            note.tick = 0;
            p.kind = instrument.index();
            p.mute = mute.index();
            note.angle = family(p.kind, 0.0, 0.76, 0.72, 0.36);
            if (p.mute == 1) note.angle = max(0.56, note.angle);
            if (p.mute == 3) note.angle *= 0.68;
            p.style = articulation.index();
            p.players = 1 + players.index();
            p.length = length;
            strokes = (strokes + 1) & 65535;
            for (int j = 0; j < p.players; ++j) {
                const int seed = 293 + key * 1009 + 7919 * strokes + j * 16831;
                note.desk[j].start(seed, j, p, sampleRate());
            }
        }
        note.key = key;
    }

    void releaseVoice(int v) {
        notes[v].p.held = false;
        if (v == 0) setGlide(0.0);
    }

    void stopVoice(int v) {
        notes[v].history.spill(seats, notes[v].angle);
        if (v == 0) setGlide(0.0);
    }

    bool drive(int v, int i) {
        Note& note = notes[v];
        Phrase& p = note.p;
        const double airSupply = breath.forVoice(v);
        const double accent = (voiceVelocity(v) - 0.6) * touch * 1.075;
        p.breath = clamp(airSupply + min(1.0, 2.0 * airSupply) * (accent + 0.28 * voicePressure(v) +
                                                                  0.24 * voiceExpression(v)),
                         0.0, 1.0);
        p.tongue = tongue.forVoice(v);
        p.buzz = clamp(buzz.forVoice(v) + 0.42 * voiceBrightness(v), 0.0, 1.0);
        p.opening = opening.forVoice(v);
        p.air = air.forVoice(v);
        p.motion = motion;
        p.vibrato = vibrato.forVoice(v) + 28.0 * voiceVibrato(v);
        p.speed = rate;
        p.flutter = flutter.forVoice(v);
        p.swell = swell * 0.001;
        p.release = release * 0.001;
        p.pitch = voicePitch(v, i);
        p.volume = voiceVolume(v);
        p.pan = voicePan(v);
        return note.shape(frames, sampleRate());
    }

    void process(Block& io) {
        for (int v = 0; v < voiceCount(); ++v) {
            if (!voicePlaying(v)) continue;
            Note& note = notes[v];
            for (int i = 0; i < io.frames; ++i) {
                if (note.tick == 0 && !drive(v, i)) {
                    note.history.used = 0;
                    voiceFinished(v);
                    break;
                }
                --note.tick;
                double l = 0.0, r = 0.0;
                for (int j = 0; j < note.p.players; ++j) {
                    Player& a = note.desk[j];
                    if (!a.active) continue;
                    const double x = a.next();
                    l += x * a.left;
                    r += x * a.right;
                }
                note.history.remember(l, r);
                seats.add(i, l, r, note.angle);
            }
        }
        for (int i = 0; i < io.frames; ++i) {
            stage.play(seats, hall.at(i));
            const double output = dbToGain(level.at(i));
            const double x = protect(stage.left * output);
            const double y = protect(stage.right * output);
            io[0][i] = io.channels == 1 ? 0.5 * (x + y) : x;
            if (io.channels == 2) io[1][i] = y;
            peakLeft = max(peakLeft * decay, abs(x));
            peakRight = max(peakRight * decay, abs(y));
        }
        for (int v = 0; v < voiceCount(); ++v) {
            keyLight[v] = voicePlaying(v) ? notes[v].key : -1;
            keyForce[v] = static_cast<float>(notes[v].envelope);
            keyOpening[v] = static_cast<float>(notes[v].p.opening);
        }
        peakL.set(max(-100.0, gainToDb(peakLeft)));
        peakR.set(max(-100.0, gainToDb(peakRight)));
    }

    PianoKeys keys;
    int hover = -1, drag = -1, sounding = -1;
    double travel = 0.0;

    void editor(Editor& e) {
        e.size(960, 664);
        e.routes(494, 527, 443, 120);
        keys.lay(24, 61, 23, 466, 0.615);
        keys.top = 557.0;
        keys.bottom = 642.0;
        keys.blackLength = 52.0;
    }

    const Param& knob(int id) {
        if (id == 0) return tongue;
        if (id == 1) return buzz;
        if (id == 2) return air;
        if (id == 3 || id == 15) return opening;
        if (id == 4) return touch;
        if (id == 5) return motion;
        if (id == 6) return vibrato;
        if (id == 7) return rate;
        if (id == 8) return flutter;
        if (id == 9) return hall;
        if (id == 10) return level;
        if (id == 11) return breath;
        if (id == 12 && articulation.index() == 3) return length;
        if (id == 12) return release;
        if (id == 13) return glide;
        return swell;
    }

    double dialX(int id) {
        if (id < 5) return 50.0 + id * 81.0;
        if (id < 9) return 473.0 + (id - 5) * 82.0;
        return 821.0 + (id - 9) * 83.0;
    }

    void smallControls(Canvas& g) {
        g.linearGradient(0, 378, 0, 496, 0x193239, 0x10262e);
        g.fillRect(0, 378, 960, 118);
        g.setStroke(kLine, 1);
        g.strokeLine(0, 378.5, 960, 378.5);
        g.strokeLine(0, 495.5, 960, 495.5);
        g.strokeLine(423, 393, 423, 480);
        g.strokeLine(770, 393, 770, 480);
        g.align(TextAlign::Center, TextBaseline::Middle);
        for (int i = 0; i < 11; ++i) {
            const Param& p = knob(i);
            const int colour = i < 5 ? kGold : (i < 9 ? kLeaf : kBlue);
            const double x = dialX(i);
            const bool hot = i == hover || drag == i || (i == 3 && (hover == 15 || drag == 15));
            g.boldFont(12.3);
            g.fillStyle(hot ? colour : kIvory);
            g.fillText(p.name(), x, 398);
            controlRing(g, x, 437, 21.7, p.normalized(), i == 1 || i == 3 ? 0.5 : 0.0, colour, hot,
                        false);
            g.monoFont(11.7);
            g.fillStyle(colour);
            g.fillText(p.text(), x, 476);
        }
    }

    double stripStart(int id) { return id == 12 ? 91.0 : 324.0; }

    double stripSpan(int id) { return id == 12 ? 88.0 : 82.0; }

    void strip(Canvas& g, int id) {
        const Param& p = knob(id);
        const double x = id == 12 ? 23.0 : 250.0;
        const double left = stripStart(id);
        const double span = stripSpan(id);
        const int colour = id == 12 ? kGold : kLeaf;
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillStyle(kIvory);
        g.boldFont(12.0);
        g.fillText(p.name(), x, 526.0);
        g.setStroke(0x304a50, 4.0);
        g.lineCap(LineCap::Round);
        g.strokeLine(left, 526, left + span, 526);
        const double pos = left + span * p.normalized();
        g.setStroke(colour, 3.0);
        g.strokeLine(left, 526, pos, 526);
        g.fillStyle(hover == id || drag == id ? kIvory : colour);
        g.fillCircle(pos, 526, 5.3);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(colour);
        g.monoFont(11.8);
        g.fillText(p.text(), x + 216.0, 526);
        g.lineCap(LineCap::Butt);
    }

    void keyboard(Canvas& g) {
        const int kind = instrument.index();
        const int low = toInt(family(kind, 53.0, 33.0, 34.0, 29.0));
        const int high = toInt(family(kind, 84.0, 77.0, 65.0, 62.0));
        g.fillStyle(0x050f13);
        g.fillRoundRect(20, 553, 449, 92, 5);
        Array<bool, 61> down;
        for (int i = 0; i < kNotes; ++i) {
            const int k = keyLight[i] - 24;
            if (k >= 0 && k < keys.count && keyForce[i] > 0.002) down[k] = true;
        }
        for (int slot = 0; slot < 2; ++slot) {
            for (int j = 0; j < keys.count; ++j) {
                const bool black = keys.black[j];
                if (black != (slot == 1)) continue;
                const double x = keys.left[j];
                const double w = keys.right[j] - x;
                const bool inRange = j + 24 >= low && j + 24 <= high;
                const double height = black ? keys.blackLength : keys.bottom - keys.top;
                if (down[j] || sounding == j) {
                    g.linearGradient(x, 553, x, 641, 0xc98034, kGold);
                } else if (hover == 200 + j) {
                    g.fillStyle(kLeaf);
                } else if (black) {
                    g.linearGradient(x, 553, x + w, 553, 0x0e1c24, 0x26383c);
                } else if (inRange) {
                    g.linearGradient(x, 553, x, 640, 0xadac99, 0xfff5d9);
                } else {
                    g.linearGradient(x, 553, x, 640, 0x707f7d, 0xb4c0b5);
                }
                g.fillRoundRect(x + 0.48, keys.top, w - 0.96, height, 1.8);
                if (black) {
                    g.setStroke(0x041117, 1.1);
                    g.stroke();
                    g.fillStyle(0x455459);
                    g.fillRoundRect(x + 1.6, keys.top + height - 4.3, w - 3.2, 2.6, 1.0);
                } else if (j % 12 == 0) {
                    g.align(TextAlign::Center, TextBaseline::Middle);
                    g.monoFont(9.0);
                    g.fillStyle(0x344347);
                    g.fillText(format("C%d", 1 + j / 12), x + 0.5 * w, keys.bottom - 10);
                }
            }
        }
        g.fillStyle(kGold);
        g.fillRoundRect(keys.left[low - 24], 553, keys.right[high - 24] - keys.left[low - 24], 2.4,
                        1.1);
    }

    void rail(Canvas& g, const Param& param, int first, int count, double x, double y, double size,
              int colour) {
        const Array<const char*, 3> groups = {"Solo", "Pair", "Section"};
        const Array<const char*, 4> dampers = {"Open", "Straight", "Wah", "Stopped"};
        const Array<const char*, 6> styles = {"Sustain",  "Legato", "Marcato",
                                              "Staccato", "Swell",  "Fall"};
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(0x08181f);
        g.fillRoundRect(x - 2, y - 2, size * count + 4, 34, 6);
        for (int i = 0; i < count; ++i) {
            const double px = x + size * i;
            const bool lit = param.index() == i;
            g.fillStyle(lit ? colour : (hover == first + i ? 0x355159 : 0x152c34));
            g.fillRoundRect(px + 0.65, y, size - 1.3, 30.0, 4);
            g.fillStyle(lit ? kInk : kIvory);
            g.boldFont(12.0);
            const char* label = first == 110 ? groups[i] : (first == 120 ? dampers[i] : styles[i]);
            g.fillText(label, px + 0.5 * size, y + 15);
        }
    }

    void heading(Canvas& g, const char* text, double x, double y) {
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillStyle(kMist);
        g.boldFont(10.4);
        g.fillText(text, x, y);
    }

    void header(Canvas& g) {
        g.fillStyle(kInk);
        g.fillRect(0, 0, 960, 62);
        mark(g, 24, 31);
        g.fillStyle(kIvory);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.serifFont(32.5);
        g.fillText("Aurora", 68, 31);
        heading(g, "ORCHESTRAL BRASS", 192, 34);
        heading(g, "PLAYERS", 372, 31);
        rail(g, players, 110, 3, 436, 16, 73, kGold);
        heading(g, "OUT", 726, 31);
        g.fillStyle(0x263d43);
        const double l = clamp((60.0 + peakL) / 60.0, 0.0, 1.0);
        const double r = clamp((60.0 + peakR) / 60.0, 0.0, 1.0);
        for (int i = 0; i < 24; ++i) {
            const double x = 762.0 + 5.0 * i;
            const int colour = i > 21 ? 0xf2a568 : (i > 17 ? kGold : kLeaf);
            g.fillStyle(l * 24.0 > i ? colour : 0x263d43);
            g.fillRoundRect(x, 24, 3.7, 5.7, 0.7);
            g.fillStyle(r * 24.0 > i ? colour : 0x263d43);
            g.fillRoundRect(x, 33, 3.7, 5.7, 0.7);
        }
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(kIvory);
        g.monoFont(11.5);
        const double highest = max(peakL.value(), peakR.value());
        g.fillText(highest > -99.0 ? format("%.1f dB", highest) : "–", 943, 31);
        g.setStroke(kLine, 1);
        g.strokeLine(0, 61.5, 960, 61.5);
    }

    void hero(Canvas& g) {
        const int kind = instrument.index();
        horizon(g);
        heading(g, "INSTRUMENT", 25, 88);
        const Array<const char*, 4> names = {"Trumpet", "Horn", "Trombone", "Tuba"};
        const Array<const char*, 4> ranges = {"F3 – C6", "A1 – F5", "Bb1 – F4", "F1 – D4"};
        for (int i = 0; i < 4; ++i) {
            const double y = 123.0 + 40.0 * i;
            const bool chose = i == kind;
            if (chose || hover == 100 + i) {
                g.fillStyle(chose ? 0x344642 : 0x254047);
                g.fillRoundRect(15, y - 18.0, 141, 36, 4);
            }
            g.fillStyle(chose ? kGold : 0xd8e6dd);
            g.serifFont(19.0);
            g.fillText(names[i], 25, y);
            if (chose) {
                g.fillStyle(kGold);
                g.beginPath();
                g.moveTo(142, y - 4);
                g.lineTo(147, y);
                g.lineTo(142, y + 4);
                g.lineTo(137, y);
                g.closePath();
                g.fill();
            }
        }
        g.monoFont(11.5);
        g.fillStyle(kMist);
        g.fillText(ranges[kind], 25, 284);
        BellView view;
        view.mute = mute.index();
        view.hot = hover == 15 || drag == 15 || hover == 3 || drag == 3;
        view.opening = opening.normalized();
        int key = -1;
        for (int i = 0; i < kNotes; ++i) {
            if (keyLight[i] >= 0 && keyForce[i] > view.pressure) {
                view.pressure = keyForce[i];
                if (!view.hot) view.opening = keyOpening[i];
                key = keyLight[i];
            }
        }
        if (sounding >= 0) key = 24 + sounding;
        int distance = 0;
        if (key >= 0 && (sounding >= 0 || view.pressure > 0.002)) {
            distance = extension(kind, key);
            g.fillStyle(kGold);
            g.align(TextAlign::Right, TextBaseline::Middle);
            fillNote(g, key, 148, 284);
        }
        g.save();
        g.clip(174, 62, 581, 246);
        g.translate(200, 73);
        if (kind == 0) trumpetPicture(g, view, distance);
        if (kind == 1) hornPicture(g, view, distance);
        if (kind == 2) trombonePicture(g, view, distance);
        if (kind == 3) tubaPicture(g, view, distance);
        g.restore();
        if (hover == 15 || drag == 15) {
            g.fillStyle(kInk);
            g.fillRoundRect(590, 266, 158, 27, 6);
            g.align(TextAlign::Center, TextBaseline::Middle);
            g.fillStyle(kLeaf);
            g.boldFont(12);
            g.fillText(drag == 15 ? format("Opening   %.0f%%", 100.0 * view.opening)
                                  : "Drag to open the bell",
                       669, 280);
        }
        controlRing(g, 858, 176, 55, breath.normalized(), 0.0, kGold, hover == 11 || drag == 11,
                    true);
        if (view.pressure > 0.0001) {
            g.setStroke(kLeaf, 2.0);
            g.dialArc(858, 176, 44, sqrt(min(view.pressure, 1.0)), 0.0);
        }
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(kIvory);
        g.serifFont(26);
        g.fillText(format("%.0f%%", breath.value() * 100.0), 858, 176);
        g.boldFont(13.0);
        g.fillText(breath.name(), 858, 263);
        g.serifItalicFont(15);
        g.fillStyle(kGold);
        g.fillText("pp", 805, 244);
        g.fillText("ff", 911, 244);
    }

    void draw(Canvas& g) {
        g.fillStyle(0x0e212a);
        g.fillRect(0, 0, 960, 664);
        header(g);
        hero(g);
        heading(g, "MUTE", 23, 323);
        heading(g, "ARTICULATION", 413, 323);
        rail(g, mute, 120, 4, 23, 335, 91, kGold);
        rail(g, articulation, 130, 6, 413, 335, 87.5, kLeaf);
        smallControls(g);
        heading(g, "MODULATION", 495, 514);
        const int style = articulation.index();
        strip(g, 12);
        if (style == 1 || style == 4) {
            strip(g, style == 1 ? 13 : 14);
        } else {
            g.align(TextAlign::Right, TextBaseline::Middle);
            g.fillStyle(kMist);
            g.serifItalicFont(13.8);
            if (style == 0)
                g.fillText(mute.index() == 0 ? "Play near the front for more force"
                                             : "Drag the bell to move the hand",
                           466, 526);
            if (style == 2) g.fillText("Lean into the start of each note", 466, 526);
            if (style == 3) g.fillText("Lift early to clip the note", 466, 526);
            if (style == 5) g.fillText("Lift a key to start the fall", 466, 526);
        }
        keyboard(g);
    }

    int hit(const Pointer& p) {
        for (int i = 0; i < 11; ++i)
            if (p.over(dialX(i) - 37, 388, 74, 99)) return i;
        if (p.within(858, 176, 79)) return 11;
        const int kind = instrument.index();
        if (kind == 0 && p.over(581, 88, 168, 141)) return 15;
        if (kind == 1 && p.over(551, 85, 150, 157)) return 15;
        if (kind == 2 && p.over(482, 87, 153, 127)) return 15;
        if (kind == 3 && p.over(336, 70, 170, 99)) return 15;
        if (p.over(16, 510, 224, 33)) return 12;
        if (p.over(245, 510, 230, 33)) {
            if (articulation.index() == 1) return 13;
            if (articulation.index() == 4) return 14;
        }
        if (p.over(15, 103, 141, 160)) return 100 + clamp(toInt((p.y() - 103.0) / 40.0), 0, 3);
        if (p.over(436, 16, 219, 30)) return 110 + clamp(toInt((p.x() - 436.0) / 73.0), 0, 2);
        if (p.over(23, 335, 364, 30)) return 120 + clamp(toInt((p.x() - 23.0) / 91.0), 0, 3);
        if (p.over(413, 335, 525, 30)) return 130 + clamp(toInt((p.x() - 413.0) / 87.5), 0, 5);
        const int key = keys.at(p.x(), p.y());
        return key >= 0 ? 200 + key : -1;
    }

    void play(int key, double y) {
        if (key == sounding) return;
        // Start before releasing, so a drag across a legato keyboard slurs.
        if (key >= 0) playNote(24 + key, keys.velocity(key, y), true);
        if (sounding >= 0) playNote(24 + sounding, 0.0, false);
        sounding = key;
    }

    void pointer(const Pointer& p) {
        const auto action = p.action();
        hover = action == PointerAction::Leave ? -1 : hit(p);
        if (action == PointerAction::Release) {
            play(-1, p.y());
            drag = -1;
            return;
        }
        if (action == PointerAction::Wheel && hover >= 0 && hover <= 15) {
            const Param& param = knob(hover);
            param.editNormalized(param.normalized() + p.wheel() * (p.shift() ? 0.004 : 0.03));
        }
        if (action == PointerAction::Press) {
            drag = hover;
            if (drag < 0) return;
            if (drag >= 200) {
                play(drag - 200, p.y());
            } else if (drag >= 130) {
                articulation.edit(drag - 130);
            } else if (drag >= 120) {
                mute.edit(drag - 120);
            } else if (drag >= 110) {
                players.edit(drag - 110);
            } else if (drag >= 100) {
                instrument.edit(drag - 100);
            } else {
                const Param& param = knob(drag);
                if (p.doubleClick())
                    param.reset();
                else if (drag >= 12 && drag <= 14 && !p.shift()) {
                    const double offset = stripStart(drag);
                    const double span = stripSpan(drag);
                    if (p.x() >= offset - 5.0 && p.x() <= offset + span + 5.0)
                        param.editNormalized((p.x() - offset) / span);
                }
                travel = param.normalized();
            }
        }
        if (action == PointerAction::Drag && drag >= 0) {
            if (drag >= 200) {
                play(keys.at(p.x(), p.y()), p.y());
            } else if (drag <= 15) {
                const double delta =
                    drag == 15 ? (p.dx() - p.dy()) / 156.0
                               : (drag >= 12 ? p.dx() / stripSpan(drag) : -p.dy() / 167.0);
                travel = clamp(travel + delta * (p.shift() ? 0.16 : 1.0), 0.0, 1.0);
                knob(drag).editNormalized(travel);
            }
        }
    }
};
