// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Supply {
    double open = 0.0, head = 1.0, speed = 0.0, theta = 0.0;
    double stiffness = 0.0, resistance = 0.0, soften = 0.0, trem = 0.0, clockRate = 0.0,
           valve = 0.0;
    double wander = 0.0, target = 0.0, breeze = 0.0;
    int counter = 0, period = 0;
    Random random;

    void prepare(double sr) {
        const double resonance = twoPi * 3.86 / sr;
        stiffness = resonance * resonance;
        resistance = 1.09 * resonance;
        soften = 1.0 - exp(-1.0 / (.012 * sr));
        valve = 1.0 - exp(-1.0 / (.035 * sr));
        clockRate = twoPi / sr;
        period = roundToInt(.041 * sr);
        random.seed(9854);
    }

    void pump(double load, double give, double rate, double depth) {
        // The bellows has mass. On a chord the pressure dips first,
        // then the regulator catches up. Lifting the keys reverses it.
        open += soften * (load - open);
        const double resting = 1.0 - .178 * give * open / (open + 6.5);
        speed += stiffness * (resting - head) - resistance * speed;
        head += speed;
        theta += clockRate * rate;
        if (theta >= twoPi) theta -= twoPi;
        trem = depth * (.106 * sin(theta) + .022 * sin(2.0 * theta - .7));
        if (--counter <= 0) {
            counter = period;
            target = random.bipolar();
        }
        wander += valve * (target - wander);
        breeze += valve * ((open > 0.001 ? 1.0 : 0.0) - breeze);
    }
};

struct Key {
    Array<Pipe, kPipes> pipe;
    int key = 0, count = 0, tick = 0;
    bool lower = false, held = false;
    double left = 0.0, right = 0.0, peak = 0.0, load = 0.0, force = 0.0;
    double velocityGain = 1.0, placement = 0.0;
    double drift = 0.0, aim = 0.0, swirl = 0.0, last = 0.0;
    double color = 0.0, upper = 0.0, draught = 0.0, breath = 0.0, thump = 0.0;
    double knock = 0.0;
    int until = 0, step = 0;
    Random random;

    void start(int midi, bool foot, double velocity, double touch, double sr, int seed,
               Scale& fit) {
        key = midi;
        lower = foot;
        held = true;
        tick = 0;
        fit.at(key, lower);
        count = lower ? kPipes : kPipes - 1;
        load = 0.0;
        peak = 0.0;
        left = 0.0;
        right = 0.0;
        random.seed(seed);
        drift = 0.0;
        aim = 0.0;
        until = 0;
        step = roundToInt(sr * (.038 + .028 * random.next()));
        swirl = 1.0 - exp(-kTick / (sr * .021));
        force = 1.0 + touch * (pow(max(.02, velocity), 1.15) * 1.48 - 1.0);
        const double hz = mtof(midi);
        const double edge = clamp(hz * 4.0, 1150.0, 4500.0);
        color = 1.0 - exp(-twoPi * .32 * edge / sr);
        upper = 1.0 - exp(-twoPi * edge / sr);
        last = 0.0;
        draught = 0.0;
        breath = 0.0;
        thump = 0.0;
        knock = 1.0;
        for (int j = 0; j < count; ++j) {
            const int which = lower     ? (j == 11 ? kBombarde
                                           : j > 7 ? kPedalOctave
                                                   : min(j + kSub, kPedalTrumpet))
                              : j == 9  ? kMixture
                              : j == 10 ? kTrumpet
                                        : j;
            pipe[j].setup(fit, key, j, which, sr, seed + 107 * j);
        }
    }
    void lift() {
        held = false;
        knock = -.59;
    }

    void tune(double f, double wind, double scatter, double sr,
              const Array<double, kStops>& stops) {
        if (until <= 0) {
            until = step;
            aim = 1.6 * random.bipolar();
        }
        until -= kTick;
        drift += swirl * (aim - drift);
        for (int j = 0; j < count; ++j) {
            auto& p = pipe[j];
            if (stops[p.stop] > 0.0 || p.lip > 1.e-8 || p.gate > 1.e-8)
                p.tune(f, wind + scatter * drift * .55, drift, scatter, sr);
        }
    }

    void speak(const Array<double, kStops>& stops, double air, double touch, double action,
               double width, double balance) {
        double mid = 0.0, side = 0.0;
        double charge = 0.0, hiss = 0.0, amount = 0.0;
        peak = 0.0;
        for (int j = 0; j < count; ++j) {
            auto& p = pipe[j];
            const double strength = held ? stops[p.stop] : 0.0;
            const double v = p.speak(strength, touch);
            mid += v;
            side += v * p.pan + p.side;
            charge += p.gate * p.demand;
            hiss += max(0.0, p.gate - p.lip) * p.weight;
            amount += p.lip * p.weight;
            peak = max(peak, max(p.gate, p.lip));
        }
        load = charge;
        const double rush = random.bipolar();
        last += color * (rush - last);
        draught += upper * (rush - draught);
        breath += color * (draught - last - breath);
        thump += .24 * color * (last - thump);
        const double flutter = (breath + .2 * (draught - last)) * (hiss * .73 + .15 * amount) * air;
        mid += flutter + .22 * thump * knock * action * min(1.0, charge + amount);
        knock *= 1.0 - .032 * color;
        const double volume = velocityGain * (lower ? balance : 1.0);
        const double centre = mid * volume * force;
        const double lateral = side * volume * force * width + centre * placement;
        left = centre + lateral;
        right = centre - lateral;
    }
};
