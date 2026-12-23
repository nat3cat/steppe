// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Two rotors share one cabinet. All distances are measured from the
// axle. The mean microphone radius is removed from each propagation
// delay so that moving the pair preserves the timing of the dry blend.
struct Shaft {
    double slow = .78, fast = 6.75, ramp = .83, arm = .174, angle = 32.;
    int gear = 0;
    double goal(int command) const {
        const int mode = gear == 0 ? command : gear - 1;
        return mode == 0 ? 0. : mode == 1 ? slow : fast;
    }
};

struct Cabinet {
    Shaft horn, drum;
    int speed = 1, direction = 0;
    double wear = .13, distance = .75, separation = 92., wall = 1.3, reflection = .35;
    double second = 0., port = .64, beam = .78, drive = 0., balance = 0., split = 810.;
};

struct Reproduction {
    Ring wide, soft;
    double memory = 0., pole = .1;
    void prepare(double sr, int size, double knee) {
        wide.prepare(size);
        soft.prepare(size);
        pole = 1. - exp(-twoPi * knee / sr);
    }
    void write(double x) {
        wide.push(x);
        memory += pole * (x - memory);
        soft.push(memory);
    }
};

struct Tap {
    Splitter crossover;
    SampleDelay clean;
    Valve tube;
    Reproduction treble, bass;
    PairOfPaths horn, counter, drum;
    Receiver mic, wall;
    double supply = 0., previous = 0., bias = 0.;
    double hornOut = 0., drumOut = 0.;
    double powerPole = 0., dcPole = 0., portMix = 0., pStep = 0.;
    double dry = 0.;
    int latency = 0;
    void prepare(const Flight& air, const SplitLaw& law) {
        const int size = ceilToInt(air.rate * .04) + 24;
        treble.prepare(air.rate, size, 1980.);
        bass.prepare(air.rate, size, 192.);
        crossover.prepare(law);
        latency = air.pad + law.centre + 1;
        clean.prepare(latency);
        powerPole = 1. - exp(-1. / (.066 * air.rate));
        dcPole = 1. - exp(-twoPi * 13. / air.rate);
    }
    void position(const Wheel& top, const Wheel& bottom, const Flight& air, const Cabinet& cab,
                  int side, bool first) {
        const double a = side * cab.separation * pi / 360.;
        const double d = cab.distance;
        mic.place(d * cos(a), d * sin(a), d);
        wall.place(-mic.x - 2. * cab.wall, mic.y, d);
        const double main = 1. / sqrt(1. + cab.second * cab.second);
        horn.aim(top, mic, wall, air, cab.horn.arm, cab.beam, main, cab.reflection, true, first);
        counter.aim(top, mic, wall, air, -max(1.e-12, cab.horn.arm), cab.beam, cab.second * main,
                    cab.reflection, true, first);
        drum.aim(bottom, mic, wall, air, cab.drum.arm, cab.beam, 1., cab.reflection, false, first);
        if (first) portMix = cab.port;
        pStep = (cab.port - portMix) * air.scale;
    }
    double excite(double x, double amount) {
        const double start = previous;
        previous = x;
        // A common supply for both drivers. The transfer has a one
        // sample delay even at minimum drive.
        supply += powerPole * (min(4., x * x) - supply);
        const double push = .5 + 14.5 * amount * amount;
        const double headroom = 1. + .55 * amount * supply;
        const double current = tube.step(x * push / headroom, .12);
        bias += dcPole * (current - bias);
        const double out = (current - bias) * sqrt(1. + .126 * push * push) / push;
        return lerp(start, out, min(1., amount * 3.2));
    }
    void run(double original, double source, double drive, const SplitLaw& law, int pad) {
        dry = clean.step(original);
        crossover.push(excite(source, drive), law);
        hornOut = horn.collect(treble.wide, treble.soft, 0.);
        hornOut += counter.collect(treble.wide, treble.soft, 0.);
        portMix += pStep;
        const double pressure = bass.soft.tap(pad);
        drumOut = drum.collect(bass.wide, bass.soft, portMix) + pressure * portMix;
        treble.write(crossover.high);
        bass.write(crossover.low);
    }
};

struct CabinetModel {
    Flight air;
    SplitLaw law;
    Wheel top, bottom;
    Tap left, right;
    int next = 0;
    bool first = true;
    double on = 0., drive = 0., stepDrive = 0., mixHorn = 1., mixDrum = 1.;
    void prepare(double sr) {
        air.prepare(sr);
        law.prepare(sr, 320.);
        left.prepare(air, law);
        right.prepare(air, law);
        on = 1. - exp(-1. / (.003 * sr));
    }
    int latency() const { return left.latency; }
    void move(const Cabinet& c) {
        const double high = c.horn.goal(c.speed) * (c.direction >= 2 ? -1. : 1.);
        const double low = c.drum.goal(c.speed) * (c.direction == 0 || c.direction == 3 ? -1. : 1.);
        top.spin(high, c.horn.angle, c.horn.ramp, c.wear, air.dt);
        bottom.spin(low, c.drum.angle, c.drum.ramp, c.wear, air.dt);
        if (first) drive = c.drive;
        stepDrive = (c.drive - drive) * air.scale;
        left.position(top, bottom, air, c, -1, first);
        right.position(top, bottom, air, c, 1, first);
        first = false;
    }
    void tick(const Cabinet& c, double l, double r, double width, int audition) {
        const double slew = first ? 1. : on;
        if (next == 0) {
            move(c);
            next = air.hop;
        }
        --next;
        drive += stepDrive;
        law.set(c.split);
        const double middle = .5 * (l + r), side = .5 * (l - r) * width;
        left.run(l, middle + side, drive, law, air.pad);
        right.run(r, middle - side, drive, law, air.pad);
        const double a = cos((c.balance - 1.) * pi * .25) * 1.4142135623730951;
        const double b = cos((c.balance + 1.) * pi * .25) * 1.4142135623730951;
        mixHorn += slew * ((audition == 2 ? 0. : a) - mixHorn);
        mixDrum += slew * ((audition == 1 ? 0. : b) - mixDrum);
    }
    double read(const Tap& t, double amount) const {
        if (amount == 0.) return t.dry;
        const double wet = t.hornOut * mixHorn + t.drumOut * mixDrum;
        return lerp(t.dry, wet, amount);
    }
};
