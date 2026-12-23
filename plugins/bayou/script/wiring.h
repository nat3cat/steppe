// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Each key closes nine separate sprung wires. The order is fixed for a
// key, the free travel and bounce depend on how the key was struck.
struct Wire {
    int wheel = 0, make = 0, lift = 0, settle = 0, open = 0;
    double value = 0., rebound = 0.;
    void touch(int elapsed, double closeRate, double openRate, bool down) {
        if (down) {
            if (elapsed < make) return;
            const double goal = elapsed >= lift && elapsed < settle ? rebound : 1.;
            value += closeRate * (goal - value);
        } else if (elapsed >= open)
            value -= openRate * value;
    }
};
struct Banks {
    Array<double, 9> a, b, toA, toB, manual;
    Array<int, 9> layout;
    Array<double, 3> load;
    double follow = 0., rise = 0., fall = 0., accentLoss = 0.;
    int release = 0, stable = 0;
    bool started = false;
    void prepare(double sr) { follow = 1. - exp(-1. / (.006 * sr)); }
    void action(double sr, double edge, double tail, double length) {
        const double contact = .00006 + .0028 * (1. - edge) * (1. - edge);
        rise = 1. - exp(-1. / (sr * contact));
        fall = 1. - exp(-6.907755 / (sr * .001 * tail));
        release = roundToInt(.0021 * sr * tail);
        stable = roundToInt(sr * (.014 + contact * 15.));
        accentLoss = exp(-4.60517 / (sr * .001 * length));
    }
    void switchBar(int j, int upper, int lower, int pitch) {
        toA[j] = drawGain(upper);
        toB[j] = drawGain(lower);
        if (!started) {
            a[j] = toA[j];
            b[j] = toB[j];
        }
        layout[j] = pitch;
    }
    void move(double mix) {
        started = true;
        double m = 0., one = 0., two = 0.;
        for (int i = 0; i < kTracks; ++i) {
            a[i] += follow * (toA[i] - a[i]);
            b[i] += follow * (toB[i] - b[i]);
            manual[i] = lerp(a[i], b[i], mix);
            m += manual[i];
            one += a[i];
            two += b[i];
        }
        // The fixed terminating resistance matters progressively less
        // as more taps are opened into the common mixing transformer.
        load[0] = 1. / (1. + .107 * max(0., m - 3.));
        load[1] = 1. / (1. + .107 * max(0., one - 3.));
        load[2] = 1. / (1. + .107 * max(0., two - 3.));
    }
};

struct Finger {
    Array<Wire, 9> wires;
    int key = 0, ticks = 0, mode = 0, limit = 0, time = 0, second = 0, third = 0;
    double velocity = 0., panL = 1., panR = 1., liftRate = 0., gain = 1., contact = 0., attack = 1.;
    double slip = 0., shift = 0., previous = 0., lastL = 0., lastR = 0.;
    bool active = false, down = false;
    void on(int k, int bank, double vel, double click, double sr, Generator& sound,
            const Banks& bus, Random& random) {
        key = k;
        mode = bank;
        active = true;
        down = true;
        ticks = 0;
        time = 0;
        velocity = vel;
        previous = 0.;
        shift = 0.;
        slip = 0.;
        attack = 1.;
        lastL = 0.;
        lastR = 0.;
        const double travel = sr * (.0011 + .0048 * (1. - vel));
        const Array<int, 9> order = {2, 5, 0, 1, 6, 3, 7, 4, 8};
        limit = 0;
        for (int j = 0; j < kTracks; ++j) {
            Wire& wire = wires[j];
            wire.wheel = pitchWheel(k + bus.layout[j]);
            sound.pick[wire.wheel].connect(1);
            const double lag = (order[j] + .38 * hashUnit(101 * k + j)) / 9.;
            wire.make = roundToInt(max(0., travel * (lag + .07 * random.next())));
            wire.lift = wire.make + max(1, roundToInt(sr * (.00005 + .0004 * random.next())));
            wire.settle = wire.lift + max(1, roundToInt(sr * (.00004 + .00037 * random.next())));
            wire.open = roundToInt(max(0., (.92 - lag) * (.0016 * sr)));
            wire.rebound = 1. - click * (.38 + .62 * random.next());
            wire.value = 0.;
            limit = max(limit, wire.open);
        }
        second = pitchWheel(k + 12);
        third = pitchWheel(k + 19);
    }
    void off(int release, double fall) {
        if (!down) return;
        down = false;
        ticks = 0;
        liftRate = fall;
        limit += release;
    }
    void disconnect(Generator& sound) {
        if (!active) return;
        for (int j = 0; j < kTracks; ++j) {
            const int w = wires[j].wheel;
            sound.pick[w].connect(-1);
        }
        active = false;
    }
    void pitch(double semitones) {
        if (semitones != previous) {
            previous = semitones;
            shift = exp2(clamp(semitones, -4., 4.) / 12.) - 1.;
        }
    }
    double strike(Generator& sound, const Banks& bus, int voice, double volume, double single) {
        const bool moving = !down || ticks < bus.stable;
        double volts = 0.;
        contact = 0.;
        for (int j = 0; j < kTracks; ++j) {
            Wire& w = wires[j];
            if (moving) w.touch(ticks, bus.rise, liftRate, down);
            const double level = mode == 0 ? bus.manual[j] : mode == 1 ? bus.a[j] : bus.b[j];
            if (level < .000001 || w.value < .000001) continue;
            const double tap = level * sound.output(w.wheel, slip);
            volts += w.value * tap;
            // The bus capacitance sees the actual switch discontinuity,
            // before the lead and its series resistance round the attack.
            if (moving) {
                if (down) {
                    if (ticks == w.make)
                        contact += tap;
                    else if (ticks == w.lift)
                        contact -= tap * (1. - w.rebound);
                    else if (ticks == w.settle)
                        contact += tap * (1. - w.rebound);
                } else if (ticks == w.open)
                    contact -= .54 * tap * w.value;
            }
        }
        volts *= bus.load[mode];
        contact *= gain * bus.load[mode];
        if (mode != 2 && voice > 0) {
            const double percussion = sound.output(voice == 1 ? second : third, slip);
            volts += percussion * volume * wires[2].value * single;
        }
        if (moving) ++ticks;
        attack *= bus.accentLoss;
        slip += sound.travel * shift;
        time = (time + 1) & (kPulse - 1);
        return volts * gain;
    }
};
