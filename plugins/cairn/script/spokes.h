// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The crowded upper modes of a plate. Four paths scatter bending waves at
// a common junction. The orthogonal two-port at each return disperses them
// and stays passive as the plate flexes. The density of the modes depends on
// the area. Two orthogonal pairs of outputs carry the high wash at the rim
// and the more persistent ringing under the bow.
struct Flexure {
    Array<Path, 4> arc;
    Array<double, 4> memory;
    double a = 0.0;
    double b = 1.0;
    double front = 0.0;
    double side = 0.0;
    double radial = 0.0;
    double across = 0.0;
    double reflect = 0.0;
    double drive = 0.0;

    void prepare(double rate, double area, double spread) {
        arc[0].prepare((2.13 + spread * 0.18) * area, rate);
        arc[1].prepare((7.13 - spread * 0.42) * area, rate);
        arc[2].prepare((17.17 + spread * 0.71) * area, rate);
        arc[3].prepare((31.03 - spread * 1.13) * area, rate);
    }

    void curve(double bend, double feedback) {
        a = clamp(-0.63 + bend, -0.94, 0.55);
        b = sqrt(1.0 - a * a);
        reflect = feedback;
        drive = sqrt(1.0 - feedback * feedback);
    }

    void step(double x, double y) {
        const double u = arc[0].end(), v = arc[1].end();
        const double w = arc[2].end(), z = arc[3].end();
        const double junction = 0.5 * (u + v + w + z);
        radial = junction;
        across = (u - v + w - z) * 0.5;
        front = (u - w + z - v) * 0.5;
        side = (u - w + v - z) * 0.5;
        for (int i = 0; i < 4; ++i) {
            const double incoming = arc[i].end() - junction;
            const double back = a * incoming + b * memory[i];
            memory[i] = b * incoming - a * memory[i];
            const double push = i < 2 ? x : y;
            arc[i].send(back * reflect + (i % 2 == 0 ? drive : -drive) * push);
        }
    }
};

struct Grain {
    Resonance bowl;
    Resonance bow;
    Resonance rim;
    Resonance air;
    Resonance point;
    Resonance shoulder;
    Resonance crown;
    Resonance reed;
    Resonance halo;
    Biquad rumble;
    Biquad edge;
    Biquad rolloff;
    Biquad inner;
    bool paired = false;

    void prepare(double middle, double top, double stick, double q, double roll, double rate) {
        bowl.design(middle * 0.355, 1.4, rate);
        rolloff.lowpass(min(roll, rate * 0.44), 0.72);
        bow.design(middle, q, rate);
        rim.design(middle * 0.68, q * 0.82, rate);
        air.design(top, 1.67 * q, rate);
        point.design(stick, q * 1.29, rate);
        shoulder.design(0.71 * stick, 2.1, rate);
        crown.design(0.73 * middle, 1.38, rate);
        reed.design(stick * 0.429, 11.8, rate);
        halo.design(stick * 1.194, 2.64, rate);
        rumble.highpass(min(0.44 * middle, 0.38 * rate), 0.703);
        edge.highpass(min(top * 0.62, 0.38 * rate), 0.71);
    }

    double impact(double force, double ribs, double fibres) {
        return reed.step(force) * ribs + halo.step(force) * fibres;
    }

    void faceLowerPlate(double rate) {
        // The facing surfaces screen the bow. The shorter waves raised
        // where their edges meet have a clear path to the microphones.
        paired = true;
        inner.lowpass(min(8230.0, 0.388 * rate), 0.71);
    }

    double radiate(double wave, double strike, double middle, double bright, double tip,
                   double throat) {
        const double field = rumble.process(wave);
        const double reflected = edge.process(wave);
        const double metal = bow.step(field) + 0.46 * rim.step(field);
        const double shine = air.step(reflected);
        const double dome = bowl.step(wave);
        // The shoulder of the stick makes a broader contact than its tip.
        const double wood =
            point.step(strike) + 0.42 * shoulder.step(strike) + 0.19 * crown.step(strike);
        const double body = metal + throat * dome;
        const double ring = paired ? inner.process(body) : body;
        return rolloff.process(middle * ring + bright * shine) + tip * wood;
    }
};

// Each microphone also picks up the dense family of less prominent modes.
// The flexural network has many more poles than can be stepped individually.
// Different losses in each register let the bronze darken as it rings.
struct Radiation {
    Biquad support;
    Biquad air;
    Biquad lip;
    Biquad dome;
    Resonance waist;
    Resonance bell;
    Resonance roof;

    void prepare(double rate, int piece, double shift) {
        const bool hat = piece == 0;
        support.highpass(min((hat ? 529.0 : 279.0) * shift, 0.34 * rate), 0.71);
        air.lowpass(min((piece == 1 ? 10930.0 : 9210.0) * shift, 0.43 * rate), 0.71);
        lip.lowpass(
            min((piece == 1 ? 9630.0 : (piece == 2 ? 9290.0 : 8170.0)) * shift, 0.43 * rate), 0.68);
        dome.lowpass(min((piece == 2 ? 3980.0 : 5260.0) * shift, 0.37 * rate), 0.72);
        waist.design((hat ? 1590.0 : 1240.0) * shift, 1.04, rate);
        bell.design((hat ? 3770.0 : (piece == 2 ? 3290.0 : 3880.0)) * shift, 1.95, rate);
        roof.design((piece == 1 ? 9190.0 : 7770.0) * shift, 2.03, rate);
    }

    double step(double x, double body, double middle, double top) {
        const double wave = support.process(x);
        const double lower = dome.process(waist.step(wave) * body + bell.step(wave) * middle);
        return air.process(lip.process(lower + roof.step(wave) * top));
    }
};

// Between the conspicuous doublets, a plate has a much denser set of weak
// modes. The count of bending modes grows roughly linearly with frequency.
// Draw fixed irregular spacings in three regions of the plate's response.
// Their different losses keep shifting the centre of energy as it rings.
struct Spokes {
    Array<Mode, 96> vibration;
    Array<double, 96> frequency;
    Array<double, 96> decay;
    Array<double, 96> weight;
    Array<double, 96> angle;
    Array<double, 96> spread;
    Array<Coupling, 96> front;
    Radiation face;
    Radiation reverse;
    Packet low;
    Packet middle;
    Packet high;
    double rate = 0.0;
    double amount = 0.0;
    double absorption = 0.0;
    int rising = 0;

    void prepare(double sr, int piece, double area) {
        rate = sr;
        face.prepare(rate, piece, 1.0);
        reverse.prepare(rate, piece, 0.926);
        amount = piece == 2 ? 0.87 : (piece == 1 ? 0.55 : 0.61);
        absorption = piece == 1 || piece == 2 ? 0.104 : 0.29;
        const double airLoss = piece == 1 ? 2.41 : (piece == 2 ? 0.96 : 1.89);
        Random build;
        build.seed(17717 + piece * 733);
        const double start = (piece == 0 ? 410.0 : 224.0) / sqrt(area);
        for (int i = 0; i < 96; ++i) {
            const double radial = (i % 32 + build.next()) / 32.0;
            const double hz =
                i < 32 ? lerp(start, 2150.0, radial)
                       : (i < 64 ? lerp(2150.0, 5600.0, radial) : lerp(5600.0, 11230.0, radial));
            frequency[i] = hz;
            // A partial close to a support loses more on each cycle than
            // one with its node there. Air loading grows in the top octave.
            const double wind = max(0.0, (hz - 9220.0) / 1970.0);
            decay[i] = (0.49 + 0.98 * build.next()) /
                       (1.0 + square(hz / 14800.0) + airLoss * square(wind));
            weight[i] = 0.18 * (0.35 + 1.14 * build.next());
            angle[i] = twoPi * build.next();
            spread[i] = build.next() < 0.5 ? -1.0 : 1.0;
        }
    }

    void strike(const Stroke& hit, double bottom, double body, double top, double life, double rise,
                double colour) {
        const double strength = hit.level * amount;
        low.send(strength * bottom, 1.39 * rise, life * hit.length, rate);
        middle.send(strength * body, rise, 0.79 * life * hit.length, rate);
        high.send(strength * top * colour, rise, 0.327 * life * hit.length, rate);
        rising = max(rising, roundToInt(0.012 * rise * rate));
        for (int i = 0; i < 96; ++i) {
            const double resolved = 1.0 - 0.485 * amount;
            const double gain = resolved * (i < 32 ? bottom : (i < 64 ? body : top * colour));
            const double band = i < 32 ? 1.0 : (i < 64 ? 0.78 : 0.52);
            const double hz = frequency[i] * hit.pitch;
            const double pickup = 1.0 + 0.62 * hit.place * spread[i];
            const double impulse =
                hit.level * weight[i] * gain * pickup * clamp(23.0 * (0.45 - hz / rate), 0.0, 1.0);
            vibration[i].tune(hz, decay[i] * life * hit.length * band, spread[i] * 0.24, rate,
                              abs(impulse));
            front[i].launch(vibration[i], impulse, angle[i] + hit.place * 2.3, rise, rate,
                            absorption);
        }
    }

    void move(double tension, double grip, double held, double velocity, double cross) {
        // Long waves with little displacement near the fingers keep
        // a fading wash around the clearer notes of a choked plate.
        for (int i = 0; i < 96; ++i) {
            const double damping = i < 64 && i % 3 != 0 ? held : grip;
            vibration[i].move(tension, damping, velocity + spread[i] * cross);
        }
    }

    double energy() const { return low.sounding + middle.sounding + high.sounding; }

    void step(Stereo& field, double rock, double centre, double flash, double damping, double held,
              double x, double y) {
        const double base = low.step(held);
        const double tone = middle.step(held) * centre;
        const double sheen = high.step(damping) * flash;
        field.l += face.step(x, base, tone, sheen);
        field.r += reverse.step(y, base, tone, sheen);
        // The higher modes radiate more strongly along the changing
        // normal to the plate. Only their projection moves, not the loss.
        for (int region = 0; region < 3; ++region) {
            double u = 0.0, v = 0.0;
            if (rising > 0) {
                for (int i = region * 32; i < region * 32 + 32; ++i) {
                    Mode& m = vibration[i];
                    const double y = m.step();
                    u += y - front[i].waiting(m);
                    v += (m.v - front[i].v) * spread[i];
                }
            } else {
                for (int i = region * 32; i < region * 32 + 32; ++i) {
                    Mode& m = vibration[i];
                    u += m.step();
                    v += m.v * spread[i];
                }
            }
            const double light = region == 0 ? 0.57 + 0.43 * rock : (region == 1 ? centre : flash);
            field.l += u * light;
            field.r += v * light;
        }
        if (rising > 0 && --rising == 0) {
            for (Coupling& f : front) f.clear();
        }
    }
};
