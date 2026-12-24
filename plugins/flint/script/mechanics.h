// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Motion in the struck object. A strike changes velocity. Displacement
// stays continuous even when the beater returns during a roll.

constexpr int kModes = 72;
constexpr int kBands = 6;
constexpr double kLogThousand = 6.907755278982137;

double square(double x) { return x * x; }

double lossPerSample(double seconds, double rate) { return exp(-kLogThousand / (seconds * rate)); }

#include "wires.h"

struct Mode {
    int wait = 0;
    double displacement = 0.0, velocity = 0.0;
    double angular = 0.0, radius = 1.0;
    double c = 0.0, s = 0.0;
    double across = 0.0, quadrature = 0.0;
    double addition = 0.0, momentum = 0.0, pathAngle = 0.0, localAge = 1.0;

    void turn(double scale) {
        const double w = angular * scale;
        const double a = min(w, 0.9 * pi);
        // A bend can carry a mode past the range the host can represent.
        const double r = w > 0.9 * pi ? radius * 0.98 : radius;
        c = r * cos(a);
        s = r * sin(a);
    }
};

// Dense bands of rubbing, bouncing and colliding surfaces left between
// resolvable modes. The noise bandwidth of a trapezoidal band-pass is
// g / (k * (1 + g*(k + g))). Normalising it keeps the same force at any rate.
struct Band {
    double ic1 = 0.0, ic2 = 0.0, ic3 = 0.0, ic4 = 0.0;
    double a1 = 0.0, a2 = 0.0, g = 0.0;
    double energy = 0.0, amplitude = 0.0, rise = 0.0, loss = 0.0;
    double across = 0.0, tapPower = 0.0;

    void hit(double incoming) { energy = sqrt(energy * energy + tapPower * incoming); }

    void excite(double rate, double frequencyHz, double q, double rms, double attack, double t60,
                double impact, bool first) {
        if (first) {
            ic1 = 0.0;
            ic2 = 0.0;
            ic3 = 0.0;
            ic4 = 0.0;
            energy = 0.0;
            amplitude = 0.0;
        }
        const double cutoff = min(frequencyHz, 0.45 * rate);
        g = tan(pi * cutoff / rate);
        const double k = 1.0 / q;
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        tapPower = rms * rms * 3.0 * k / a2;
        hit(impact * impact);
        rise = 1.0 - exp(-1.0 / (attack * rate));
        loss = lossPerSample(t60, rate);
    }

    double next(double input) {
        const double hp = input - ic2;
        const double mid = a1 * ic1 + a2 * hp;
        const double low = ic2 + g * mid;
        ic1 = 2.0 * mid - ic1;
        ic2 = 2.0 * low - ic2;
        amplitude += rise * (energy - amplitude);
        energy *= loss;
        return amplitude * mid;
    }

    double diffuse(double input) {
        const double mid = a1 * ic3 + a2 * (input - ic4);
        ic3 = 2.0 * mid - ic3;
        ic4 += 2.0 * g * mid;
        return amplitude * mid;
    }
};

// Dense high bending waves on a plate, and air inside a kettle, scatter
// on their way to the far side. Four dispersive paths return energy to a
// junction. Reflection in the junction mean preserves their total energy.
struct Path {
    Buffer<double> samples;
    int cursor = 0, length = 0;
    double previous = 0.0, scattering = 0.0, gain = 0.0, pole = 0.0, low = 0.0;

    void prepare(double duration, double rate, double dispersion) {
        length = roundToInt(rate * duration);
        samples.resize(length);
        scattering = dispersion;
        pole = exp(-twoPi * min(8400.0 / rate, 0.4));
    }

    void excite(double rate, double t60, bool empty) {
        if (empty) {
            // Unwritten parts of the ring read zero on this trip round.
            cursor = 0;
            previous = 0.0;
            low = 0.0;
        }
        gain = exp(-kLogThousand * length / (rate * t60));
    }

    double read(int age) {
        const double wave = age < length ? 0.0 : samples[cursor];
        const double dispersive = previous - scattering * wave;
        previous = wave + scattering * dispersive;
        low = dispersive + pole * (low - dispersive);
        return gain * lerp(dispersive, low, 0.055);
    }

    void write(double sample) {
        samples[cursor] = sample;
        ++cursor;
        if (cursor == length) cursor = 0;
    }
};

struct Plate {
    Path north, south, west, east;
    int frames = 0, remaining = 0;
    double side = 0.0, airSend = 0.0, modeSend = 0.0;

    void prepare(double rate) {
        north.prepare(0.01163, rate, 0.38);
        south.prepare(0.01613, rate, -0.61);
        west.prepare(0.02251, rate, 0.72);
        east.prepare(0.02819, rate, -0.26);
    }

    void start(double rate, double t60, double air, double modes) {
        const bool empty = remaining == 0;
        north.excite(rate, t60, empty);
        south.excite(rate, t60, empty);
        west.excite(rate, t60, empty);
        east.excite(rate, t60, empty);
        if (empty) frames = 0;
        airSend = air;
        modeSend = modes;
        remaining = roundToInt(rate * t60 * 1.6);
    }

    double next(double pressure, double modes) {
        const double a = north.read(frames);
        const double b = south.read(frames);
        const double c = west.read(frames);
        const double d = east.read(frames);
        const double half = (a + b + c + d) * 0.5;
        const double launch = 0.5 * (pressure * airSend + modes * modeSend);
        north.write(half - a + launch);
        south.write(half - b - launch);
        west.write(half - c + launch);
        east.write(half - d + launch);
        if (frames < east.length) ++frames;
        --remaining;
        side = 0.5 * (a - b - c + d);
        return 0.5 * (a + b - c + d);
    }
};

struct Body {
    Array<Mode, kModes> modes;
    Array<Band, kBands> bands;
    Plate plate;
    WireBed snare;
    Random noise, diffuseNoise, radiation;

    int count = 0, colours = 0;
    double rate = 48000.0, fundamental = 440.0, tempo = 12.6;
    double impact = 1.0, ring = 1.0, position = 0.25, hardness = 0.5;
    double strength = 0.8, stick = 1.0, dispersion = 0.0;
    double bend = 0.0, bendLoss = 0.0;
    double tension = 0.5;
    double contactAge = 0.0, contactRate = 1.0, scatter = 0.0;
    double travel = 0.0, delay = 0.0;
    double pan = 0.0, scale = 1.0;
    bool first = true, rolling = false, wires = false, collisions = false, sweep = false;
    double cutoff = 1.0, skin1 = 0.0, skin2 = 0.0, skin3 = 0.0;
    double side1 = 0.0, side2 = 0.0, side3 = 0.0;
    int transferred = kModes;
    double delayed = 0.0, transferLoss = 0.0;
    double bounce = 0.0, strikeChance = 0.0, bounceLoss = 0.0;

    void prepare(double sr) {
        rate = sr;
        plate.prepare(sr);
        strikeChance = 408.0 / sr;
        bounceLoss = exp(-1.0 / (0.00213 * sr));
    }

    // Integrate the momentum increment over the finite time of contact.
    // Rotating the increment with the body gives a smooth join onto the
    // old motion, without interrupting a roll or starting a new voice.
    void collision(double seconds, double width) {
        contactAge = 0.0;
        contactRate = 1.0 / max(1.0, seconds * rate);
        dispersion = width;
        travel = seconds * 0.41;
        delay = scatter * noise.bipolar() * 0.198;
    }

    void soften(double corner) {
        cutoff = 1.0 - exp(-twoPi * min(0.45, corner / rate));
        if (first) {
            skin1 = 0.0;
            skin2 = 0.0;
            skin3 = 0.0;
            side1 = 0.0;
            side2 = 0.0;
            side3 = 0.0;
        }
    }

    // A soft stroke on a plate reaches its shorter waves indirectly.
    // They grow while energy scatters out of the first, longer waves.
    void transfer(double seconds) {
        transferred = count;
        if (first) {
            delayed = 1.0;
            transferLoss = exp(-1.0 / (rate * seconds));
        }
    }

    // The slope of the force spectrum follows the contact time. A felted
    // head compresses further and leaves sooner when played more firmly.
    double contact(double hz, double corner) const { return exp(-0.5 * square(hz / corner)); }

    void mode(double hz, double level, double t60, bool coupled = false, double offset = 0.0) {
        if (hz >= rate * 0.45 || hz < 16.0 || count == kModes) return;
        Mode& p = modes[count];
        p.angular = twoPi * hz / rate;
        if (first) {
            p.displacement = 0.0;
            p.velocity = 0.0;
            // Each mode radiates from a different part of the surface.
            // A difference of phase between the microphones appears in
            // the side channel alone. Folding to mono preserves the note.
            p.across = 0.46 * dispersion * radiation.bipolar();
            const double direction = radiation.bipolar();
            p.quadrature = dispersion * sign(direction) * (0.48 + 0.52 * abs(direction));
            p.pathAngle = radiation.bipolar() * min(pi, twoPi * travel * hz);
            if (coupled) {
                p.pathAngle = modes[0].pathAngle;
                p.across = modes[0].across;
                p.quadrature = modes[0].quadrature;
            }
        }
        // The beater takes a little momentum back from a moving surface.
        const double taper = min(1.0, (0.45 - hz / rate) * 18.0);
        const double angle = p.pathAngle + delay * min(6.0, travel * hz * twoPi);
        const double force = impact * level * taper;
        p.wait = roundToInt(offset * rate);
        p.localAge = 1.0;
        p.addition = force * sin(angle);
        p.momentum = force * cos(angle);
        if (p.wait == 0) {
            p.momentum -= 0.201 * p.velocity;
            p.displacement += p.addition;
            p.velocity += p.momentum;
        }
        p.radius = lossPerSample(clamp(t60 * ring, 0.006, 22.0), rate);
        ++count;
    }

    void band(double hz, double q, double rms, double attack, double t60) {
        if (colours == kBands) return;
        Band& b = bands[colours];
        if (first) b.across = dispersion * radiation.bipolar();
        b.excite(rate, hz, q, rms, attack, t60 * sqrt(ring), sweep ? 0.11 * impact : impact, first);
        ++colours;
    }

    void stretch(double amount, double seconds) {
        bend = amount;
        bendLoss = exp(-32.0 / (rate * seconds));
    }

    void retune(double ratio) {
        scale = ratio;
        for (int n = 0; n < count; ++n) modes[n].turn(ratio);
    }

    // While the beaters are returning the slots keep their mode numbers.
    // Once the last stroke has landed, a quiet pole can leave the bank.
    bool prune(double fade) {
        if (delayed > 0.00001) return false;
        int i = 0;
        while (i < count) {
            const Mode& p = modes[i];
            if (p.wait == 0 &&
                square(fade) * (square(p.displacement) + square(p.velocity)) < 2.5e-12) {
                --count;
                if (i != count) modes[i] = modes[count];
            } else {
                ++i;
            }
        }
        // A silent band between consecutive cups still has work to do.
        if (sweep && count > 0) return false;
        // The last four bands still have assigned wire contacts.
        if (wires && (count > 0 || plate.remaining > 0)) return false;
        wires = false;
        i = 0;
        while (i < colours) {
            if (fade * (bands[i].energy + bands[i].amplitude) < 0.000003) {
                --colours;
                if (i != colours) bands[i] = bands[colours];
            } else {
                ++i;
            }
        }
        return count + colours + plate.remaining == 0;
    }

    double side = 0.0, head = 0.0;

    double next() {
        double mid = 0.0;
        side = 0.0;
        double behind = 0.0;
        double contactPower = 0.0;
        if (contactAge < 1.0) {
            behind = square(1.0 - contactAge) * (1.0 + 2.0 * contactAge);
            contactAge += contactRate;
        }
        for (int i = 0; i < count; ++i) {
            Mode& p = modes[i];
            double pending = behind;
            if (p.wait > 0) {
                --p.wait;
                if (p.wait == 0) {
                    // A later cup starts its own contact, even if the
                    // first one has already parted from the striker.
                    p.displacement += p.addition;
                    p.velocity += p.momentum;
                    if (sweep) contactPower += square(p.addition) + square(p.momentum);
                    p.localAge = 0.0;
                } else if (p.displacement == 0.0 && p.velocity == 0.0) {
                    continue;
                }
            }
            if (p.localAge < 1.0) {
                pending = square(1.0 - p.localAge) * (1.0 + 2.0 * p.localAge);
                p.localAge += contactRate;
            }
            const double x = p.displacement, y = p.velocity;
            p.displacement = x * p.c + y * p.s;
            p.velocity = y * p.c - x * p.s;
            double source = x, phase = y;
            if (pending > 0.0 && p.wait == 0) {
                const double increment = p.addition;
                source -= pending * increment;
                phase -= pending * p.momentum;
                p.addition = increment * p.c + p.momentum * p.s;
                p.momentum = p.momentum * p.c - increment * p.s;
            }
            if (i >= transferred) {
                source *= 1.0 - delayed;
                phase *= 1.0 - delayed;
            }
            if (i == 0) head = source;
            mid += source;
            side += p.across * source + p.quadrature * phase;
        }
        if (delayed > 0.0) {
            delayed *= transferLoss;
            if (delayed < 0.00001) delayed = 0.0;
        }
        double air = 0.0;
        double airSide = 0.0;
        if (wires) {
            const double buzz = snare.next(mid, side);
            if (buzz > 0.0)
                for (int j = 2; j < colours; ++j) bands[j].hit(buzz);
        }
        if (contactPower > 0.0)
            for (int i = 0; i < colours; ++i) bands[i].hit(contactPower);
        for (int i = 0; i < colours; ++i) {
            Band& b = bands[i];
            const double pressure = b.next(noise.bipolar());
            air += pressure;
            const double diffuse = b.diffuse(diffuseNoise.bipolar());
            airSide += 0.45 * b.across * pressure + 0.93 * dispersion * diffuse;
        }
        if (cutoff < 1.0) {
            skin1 += cutoff * (air - skin1);
            skin2 += cutoff * (skin1 - skin2);
            skin3 += cutoff * (skin2 - skin3);
            air = skin3;
            side1 += cutoff * (airSide - side1);
            side2 += cutoff * (side1 - side2);
            side3 += cutoff * (side2 - side3);
            airSide = side3;
        }
        if (collisions) {
            bounce *= bounceLoss;
            if (noise.next() < strikeChance) bounce += 0.81;
            const double force = 0.33 + min(1.89, bounce);
            air *= force;
            airSide *= force;
        }
        if (plate.remaining > 0) {
            mid += 0.49 * plate.next(air, mid);
            side += 0.29 * plate.side;
        }
        side += airSide;
        return mid + air;
    }
};
