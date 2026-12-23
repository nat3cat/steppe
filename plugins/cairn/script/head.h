// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A wave travels faster along a tighter strand. Lengthen the return path
// for a slack strainer and slide the pickup if a stroke changes tension
// while energy is still coming back.
struct Strand {
    Path path;
    double nominal = 0.0;
    double transit = 0.0;
    double target = 0.0;
    double slide = 0.0;

    void prepare(double ms, double rate) {
        path.prepare(ms * 1.5 + 0.51, rate);
        nominal = max(2, roundToInt(0.001 * ms * rate));
        target = nominal;
        transit = target;
        slide = 1.0 - loss(4.17, rate);
    }

    void pull(double speed, double amount, bool still) {
        target = lerp(target, nominal / speed, amount);
        if (still) transit = target;
    }

    double arrival() {
        transit += slide * (target - transit);
        const int whole = floorToInt(transit);
        int tap = path.head - whole;
        const int size = path.ring.size();
        if (tap < 0) tap += size;
        const int earlier = tap == 0 ? size - 1 : tap - 1;
        return lerp(path.ring[tap], path.ring[earlier], transit - whole);
    }
};

// The snare bed. Three bundles reach the opposite butt plate at different
// times. Each returning wave can lift a wire off the resonant head and send
// it back into contact. The thinning cloud of impacts outlasts the head.
struct Wires {
    Array<Strand, 3> strand;
    Resonance coil;
    Resonance knot;
    Resonance skin;
    Resonance edge;
    Resonance crossing;
    Biquad aperture;
    Biquad side;
    Random chance;
    double drive = 0.0;
    double loose = 0.0;
    double tensioning = 0.0;
    double sideGain = 0.0;
    double centreGain = 0.0;
    double slap = 0.0;
    double fall = 0.0;
    double coupled = 0.0;
    double decay = 0.0;
    double relax = 0.0;
    double follow = 0.0;
    double probability = 0.0;
    double pickup = 0.0;
    double offset = 0.0;
    double rate = 0.0;
    double pressure = 0.0;
    double shimmer = 0.0;
    double wander = 0.0;
    double speed = 0.0;
    double fluctuation = 0.0;
    double scatter = 0.0;
    double lifting = 1.0;
    double slack = 0.0;
    double travel = 1.0;
    double brushing = 0.0;
    int left = 0;

    void prepare(double sr, int shell) {
        rate = sr;
        chance.seed(16457 + 193 * shell);
        const double size = shell == 0 ? 1.0 : 1.12;
        strand[0].prepare(1.37 * size, rate);
        strand[1].prepare(2.21 * size, rate);
        strand[2].prepare(3.19 * size, rate);
        skin.design(1790.0 / size, 1.72, rate);
        aperture.lowpass(min(8330.0, rate * 0.42), 0.72);
        side.lowpass(min(9360.0, rate * 0.42), 0.76);
        coil.design(4130.0 / size, 1.19, rate);
        knot.design(7460.0 / size, 1.33, rate);
        edge.design(11680.0 / size, 1.16, rate);
        crossing.design(9970.0 / size, 1.21, rate);
        follow = 1.0 - loss(8.32 * size, rate);
        sideGain = shell == 0 ? 1.04 : 1.07;
        centreGain = shell == 0 ? 0.19 : 0.32;
        probability = min(0.95, 25800.0 / rate);
        offset = loss(6.1, rate);
        wander = 1.0 - loss(1.71, rate);
        speed = 1.0 - loss(1.25, rate);
        fluctuation = 4.21 * sqrt(rate / 48000.0);
    }

    void lift() {
        if (left > 0 && lifting == 1.0) {
            lifting = loss(2.84, rate);
            left = min(left, ceilToInt(rate * 0.069));
        }
    }

    void shake(double amplitude, double duration, double tension, double velocity,
               double transfer = 0.054) {
        if (amplitude <= 0.0) return;
        lifting = 1.0;
        const double weight = square(amplitude) / (square(amplitude) + square(drive) + 1.0e-24);
        const double waveSpeed = sqrt(0.49 + tension);
        for (Strand& wire : strand) wire.pull(waveSpeed, weight, left <= 0);
        // A light stroke needs a little travel to pick up all the wires.
        // A bed still rattling from a louder stroke starts closer to contact.
        slack = lerp(slack, clamp((0.91 - velocity) * 2.37, 0.0, 1.0), weight);
        brushing = lerp(brushing, square(clamp((0.83 - velocity) * 1.64, 0.0, 1.0)), weight);
        travel = 1.0 / ((0.0221 - 0.0076 * tension) * rate);
        drive = min(0.36, sqrt(square(amplitude) + square(drive)));
        slap = min(0.22, slap + amplitude * (0.018 + square(velocity) * tension * 0.21));
        // A sympathetic buzz should not re-damp a sounding snare.
        fall = lerp(fall, loss(duration, rate), weight);
        // The bottom head keeps feeding a few strands after the first
        // splash has stopped. This return is especially clear under toms.
        const double push = amplitude * transfer;
        const double stored = square(push) + square(coupled);
        coupled = min(0.024, sqrt(stored));
        decay = lerp(decay, loss(3.46 * duration, rate), square(push) / (stored + 1.0e-24));
        relax = 0.42 - 0.21 * tension;
        pressure = tension;
        left = max(left, ceilToInt(rate * 0.033 * duration));
    }

    double collision(double p, double strength) {
        const double toss = chance.next();
        return toss < p ? (2.0 * toss / p - 1.0) * strength : 0.0;
    }

    double step(double bottom, double tilt) {
        if (left <= 0) return 0.0;
        --left;
        // The lower skin must first bow, then load the wires. This
        // two-stage rise keeps the tip clear, especially on a ghost note.
        tensioning += follow * (sqrt(square(drive) + square(coupled)) - tensioning);
        loose += follow * (tensioning - loose);
        drive *= fall * lifting;
        coupled *= decay * lifting;
        slap *= offset * lifting;
        tensioning *= lifting;
        loose *= lifting;
        const double a = strand[0].arrival();
        const double b = strand[1].arrival();
        const double c = strand[2].arrival();

        // Below the last few rebounds, isolated taps replace the continuous
        // rattle. The spring has a longer memory than the stick itself.
        slack = max(0.0, slack - travel);
        const double contact = 1.0 - 0.93 * square(slack) * (3.0 - 2.0 * slack);
        const double energy = loose * contact + slap;
        const double contactLoad = 3.0 * energy + 0.00001;
        const double motion = bottom / (abs(bottom) + contactLoad);
        scatter += wander * (chance.bipolar() - scatter);
        shimmer += speed * (scatter - shimmer);
        const double p = probability * (0.098 + 0.902 * energy / (energy + 0.0031));
        const double centre = centreGain * (1.0 - 0.49 * pressure) * (1.0 - 0.77 * brushing);
        const double strength = sqrt(3.0 / p) * energy * (1.0 + motion * centre) *
                                (1.0 + clamp(fluctuation * shimmer, -0.68, 0.68));
        // The first asymmetric mode presses one side into the bed while
        // letting the other go. A whole row rebounding in unison would
        // imprint the head pitch too strongly on the noise.
        const double lean = 0.48 * tilt / (abs(tilt) + contactLoad);
        const double first = collision(p, strength * (1.0 + lean));
        const double second = collision(p, strength * (1.0 - lean));
        const double force = 0.74 * first + 0.67 * second;
        strand[0].path.send(first + relax * (b - 0.4 * a));
        strand[1].path.send(second + relax * (c + 0.4 * b));
        strand[2].path.send(force - relax * (a + 0.4 * c));
        const double buzz = force + 0.54 * a - 0.43 * b + 0.32 * c;
        // Light rebounds excite the long coils before the short bends
        // at the ends of the strands begin to hit the lower head.
        const double treble = 1.0 - 0.52 * brushing;
        const double wire = (1.0 + 0.091 * brushing) * coil.step(buzz) +
                            (0.41 + 0.41 * pressure) * treble * knot.step(force - 0.6 * c);
        const double head = skin.step(a + 0.3 * b);
        const double ends = crossing.step(first - second);
        pickup = sideGain * side.process(0.46 * coil.second + 0.241 * treble * knot.second +
                                         0.34 * head + 0.19 * treble * ends);
        return aperture.process(wire + (0.75 + 0.29 * brushing) * head +
                                0.37 * treble * edge.step(0.74 * buzz - 0.52 * b));
    }
};

struct Shell {
    // Kick, two snares, floor through high tom, cross-stick and cowbell.
    Array<Mode, 32> mode;
    Array<double, 32> path;
    Array<Coupling, 32> front;
    int attack = 0;
    Biquad rolloff;
    Biquad lateral;
    Biquad hoop;
    Path reflection;
    Path opposite;
    Resonance dent;
    Resonance click;
    Resonance felt;
    Resonance slap;
    Random grain;
    Random player;
    double rate = 0.0;
    double tuning = 1.0;
    double hold = 1.0;
    double loud = 0.0;
    double transfer = 1.0;
    double fast = 0.0;
    double slow = 0.0;
    double fastLoss = 0.0;
    double slowLoss = 0.0;
    double drag = 0.0;
    double relaxation = 0.0;
    double noise = 0.0;
    double dust = 0.0;
    double contactRise = 0.0;
    double tipForce = 0.0;
    double compression = 0.0;
    double bodyForce = 0.0;
    double pickupDelay = 0.0;
    double colourTilt = 0.0;
    double softness = 0.0;
    double dustLoss = 0.0;
    double noiseLoss = 0.0;
    double stick = 0.0;
    double variance = 0.0;
    double position = 0.0;
    double side = 0.0;
    int piece = 0;
    int count = 0;
    int control = 0;
    int interval = 0;
    int left = 0;

    void prepare(double sr, int index) {
        piece = index;
        rate = sr;
        const Array<double, 9> separation = {0.000018, 0.000341, -0.000416, -0.000112, -0.000085,
                                             0.000064, 0.000051, -0.00034,  0.000112};
        pickupDelay = separation[piece];
        if (piece == 1 || piece == 2) {
            reflection.prepare(piece == 1 ? 6.89 : 7.63, sr);
            lateral.highpass(1290.0, 0.72);
            if (piece == 1) {
                opposite.prepare(27.69, sr);
                hoop.lowpass(635.0, 0.74);
            }
        }
        interval = max(4, roundToInt(sr * 0.00036));
        grain.seed(31013 + 1747 * piece);
        player.seed(7993 + 137 * piece);
        click.design(piece == 8 ? 8150.0 : 4980.0, piece == 0 ? 3.8 : 1.35, sr);
        felt.design(piece == 0 ? 2020.0 : 2260.0, 1.75, sr);
        slap.design(piece == 0 ? 770.0 : 1130.0, 2.3, sr);
        dent.design(piece == 0 ? 2880.0 : 1930.0, 2.8, sr);
        rolloff.lowpass(min(0.42 * sr, piece == 0 ? 8980.0 : (piece == 8 ? 16700.0 : 8040.0)),
                        0.71);
    }

    void bend(double a, double b, double shortMs, double longMs) {
        fastLoss = loss(shortMs, rate / interval);
        slowLoss = loss(longMs, rate / interval);
        // Sample the time-varying tension at the middle of each interval.
        fast = lerp(fast, a * sqrt(fastLoss), transfer);
        slow = lerp(slow, b * sqrt(slowLoss), transfer);
    }

    void add(double hz, double drive, double ms, double coupling, double phase = 0.0,
             double rise = 0.74) {
        // The nodal circles near the rim make high modes especially
        // sensitive to a small displacement of the stick.
        const double place = count == 0 ? 0.0 : position * min(1.0, 0.002 * hz);
        const double rim = piece == 8 && count < 2 ? 0.21 : 1.0;
        const double colour = 1.0 + rim * (place * sin(1.27 * count) + variance * player.bipolar());
        const double freq = hz * tuning * (1.0 + variance * 0.018 * player.bipolar());
        // A wider contact patch averages the shorter wavelengths away.
        const double pressure = 1.0 - softness * (1.0 - 1.0 / (1.0 + square(hz / 617.0)));
        const double force = loud * drive * colour * pressure;
        Mode& m = mode[count];
        m.tune(freq, ms * hold, coupling, rate, abs(force));
        // Both pickups see the whole lower head. At shorter wavelengths
        // the opposite sides of the shell make a much wider stereo image.
        double field = piece == 7 ? 0.91 : 0.67;
        if (piece == 1) field = lerp(0.21, 1.09, clamp((hz - 208.0) / 108.0, 0.0, 1.0));
        if (piece == 2) field = 0.84;
        path[count] = sin(m.turn * rate * pickupDelay) * field;
        const double angle = phase + 0.11 * variance * player.bipolar();
        front[count].launch(m, force, angle, rise, rate);
        ++count;
    }

    void contact(double brightness, double hit, double body, double shortMs, double longMs) {
        stick = lerp(stick, brightness, transfer);
        const double rise = piece == 0 ? 1.71 : (piece == 7 ? 1.16 : 0.81);
        contactRise = 1.0 - loss(rise, rate);
        const double retained = 1.0 - 0.52 * transfer;
        noise = min(0.5, (1.0 - softness) * loud * hit * (1.0 + rise / shortMs) + noise * retained);
        dust = min(0.4, (1.0 - 0.46 * softness) * loud * body + dust * retained);
        noiseLoss = loss(shortMs, rate);
        dustLoss = loss(longMs, rate);
    }

    void bass(const Stroke& hit, bool hard) {
        const double v = hit.velocity;
        const double tip = clamp(hit.hardness + (hard ? 0.21 : -0.22), 0.0, 1.0);
        const double t = hard ? 0.0 : 1.0;
        const double sustain = 125.0 - 41.0 * v + 3.7 * t;
        bend(1.13 + 0.64 * t, 0.124 + 0.192 * v, 7.73, 86.0);
        // The two faces of the bass drum launch at different phases.
        // The quicker, opposing motion makes the first pressure lobe.
        add(40.6, -0.96 + 0.19 * v, sustain, 1.0, -1.48 - 1.28 * t, 4.5);
        add(40.6, -0.43, 23.0, 1.0, -2.81 + 0.79 * v - 0.42 * t, 3.6);
        add(121.8, 0.215 + 0.069 * v + 0.029 * t, 65.0 - 19.0 * tip, 0.91, 2.86 - 2.2 * t, 2.3);
        add(84.3, 0.383 - 0.108 * v - 0.089 * t, 21.0, 0.21, -1.0 + 1.41 * v - 1.18 * t);
        add(206.0, 0.047 + 0.17 * v + 0.124 * t * (1.0 - v), 31.0, 0.15,
            -2.57 + 0.78 * v + t * 0.31);
        add(113.0, 0.03 + 0.27 * (1.0 - t) * (1.0 - v), 15.0, 0.063, 1.47);
        add(332.0, -0.093 - 0.021 * v, 19.0, 0.07, -0.86 + 2.0 * v);
        add(387.0, 0.053, 31.0, 0.025, -2.16 - 0.43 * v);
        add(478.0, -0.065, 23.0, 0.04);
        add(573.0, 0.048, 35.0, 0.013);
        add(798.0, 0.054, 15.0, 0.04);
        add(182.0, -0.165, 31.0, 0.036, 1.19 + 1.38 * v + 1.02 * t, 2.7);
        add(228.0, 0.022 + 0.043 * v, 43.0, 0.038, -0.43 + t * 0.46, 3.2);
        add(95.0, 0.12 + 0.068 * v + t * 0.04, 38.0, 0.48, 0.46 + 0.98 * v + 1.34 * t);
        add(891.0, 0.031, 19.0, 0.01, -0.8);
        add(1086.0, -0.053, 11.4, 0.023, 0.71, 1.29);
        add(1301.0, 0.032, 10.6, 0.021, -0.44);
        add(1693.0, 0.016 + 0.024 * (1.0 - v), 8.2, 0.027, 2.3, 1.67);
        add(2956.0, -0.036 * tip, 6.8, 0.011, 1.07, 2.9);
        add(2080.0, -0.032 - 0.05 * tip, 5.4, 0.023, 0.29, 1.11);
        add(4520.0, -0.083 * tip, 4.8, 0.006, -1.07, 5.81);
        add(5030.0, 0.107 * tip, 5.1, 0.008, 0.85, 4.27);
        contact(tip, (0.014 + 0.112 * tip) * (0.41 + 0.59 * v), 0.018, 2.91, 42.0);
    }

    void snare(const Stroke& hit, double bed, double rim) {
        const double v = hit.velocity;
        const double hard = hit.hardness * (0.31 + 0.69 * v);
        const double crack = square(v);
        const bool deep = piece == 2;
        const double open = 1.0 - bed;
        // Once the last coils disengage, the two faces can move against
        // each other much farther. The main pressure lobe shifts in phase
        // and the resonant head carries a much longer tone.
        const double free = square(square(open));
        const double rebound = clamp((v - 0.22) / 0.59, 0.0, 1.0);
        // The shallower head transfers most of the hoop modes into the
        // bed midway between a brush and the sharp rebound of an accent.
        const double spring = 1.0 - 0.68 * bed * exp(-square((v - 0.597) / 0.235));
        const double touch = bed * square(1.0 - v);
        bend(lerp(crack * (deep ? 0.72 : 0.67) * (1.0 - 0.26 * open),
                  deep ? 0.113 * v : 0.465 + 0.51 * v, free),
             lerp(0.015 + (deep ? 0.083 : 0.045) * crack, deep ? 0.003 : 0.0038, free),
             lerp(2.81, deep ? 7.25 : 2.16, free), 25.0);
        if (!deep) {
            add(205.4, -1.05 + 0.52 * crack * bed - (0.47 - 0.35 * rebound) * free,
                22.3 - 4.9 * v + 26.8 * open + free * (6.9 - 3.1 * v), 1.0,
                lerp(3.43 + 0.13 * v - 0.46 * open, 2.24 - 0.4 * v, free),
                lerp(5.14 - 2.85 * crack, 3.61 - 0.88 * v, free));
            add(313.7, 0.038 + 0.05 * v + 0.037 * bed * (1.0 - v) + 0.146 * rim, 38.0, 0.34,
                lerp(-2.91 + 0.74 * crack, -4.34, free));
            add(511.5,
                (lerp(0.294 + 0.232 * crack, 0.641 - 0.08 * v, free) + 0.23 * rim) *
                    (0.73 + 0.27 * spring),
                15.6 - 1.6 * free, 0.33, lerp(3.03 - 0.55 * crack, 1.9 + 0.15 * v, free), 1.4);
            add(480.0, (lerp(-0.009 - 0.012 * v, -0.0063, free) - 0.011 * rim) * spring, 164.0,
                0.028, 2.37);
            add(376.0, lerp(-0.071 * v, -0.082, free), 34.0 - 7.0 * free, 0.3, -1.41 - 1.83 * free);
            add(610.0, (0.078 - 0.028 * free) * spring, 44.0 + open * 21.0, 0.17,
                lerp(0.27 + 1.41 * crack, -1.68, free));
            add(784.0 + 13.0 * free, (0.085 - 0.012 * v + 0.052 * free) * spring,
                lerp(61.0 + 17.0 * crack, 29.0, free), lerp(0.67, 0.12, free), -0.53 * free);
            add(773.0, -0.033 * spring, 73.0 - 21.0 * free, 0.08);
            add(962.0, -0.042 * spring, 48.0 - 21.0 * free, 0.21);
            add(1108.0 - 25.0 * free, -0.041 * v - 0.04 * free, 27.0, 0.14);
        } else {
            add(150.5, -1.07 + 0.58 * crack * bed - (0.71 - 0.68 * rebound) * free,
                22.0 - 6.1 * v + 35.0 * open + free * (17.0 - 15.9 * v), 1.0,
                lerp(4.17 + 0.64 * v - 1.31 * open, 3.696 + 1.074 * v, free),
                lerp(4.13 - 2.07 * v, 3.53 - 1.43 * v, free));
            add(233.0, 0.064 + 0.087 * touch, 143.0 + 21.0 * touch + 22.0 * free, 0.32,
                -0.42 + 1.48 * v);
            add(302.0 + 8.0 * free,
                0.235 + 0.1 * v + 0.067 * (1.0 - v) * bed + (0.01 + 0.26 * v) * free,
                lerp(29.0 + 34.0 * (1.0 - v), 26.0, free), 0.38,
                lerp(2.86 + 1.08 * crack - 0.72 * open, 2.91, free), 1.2);
            add(418.0 - 41.0 * free, lerp(-0.161 - 0.075 * v, -0.16 + 0.14 * v, free) - 0.26 * rim,
                32.0, 0.2, lerp(1.18 + 0.87 * v, -1.45, free), 1.44);
            add(465.0, 0.096 - 0.019 * crack + 0.028 * open + 0.049 * touch, 138.0 + 43.0 * free,
                0.11, -1.98);
            add(504.0, -0.021, 148.0, 0.26, -2.49);
            add(599.0, -0.167 - 0.037 * touch, 69.0 - 22.0 * crack * bed, 0.32,
                lerp(0.88 + 1.16 * v, 0.79 + 0.47 * v, free));
            add(834.0, 0.084 - 0.033 * v + 0.059 * touch + 0.058 * free, 66.0, 0.23, 2.34 * free);
            add(1066.0, -0.061, 26.0, 0.19);
            add(1176.0, 0.059 + 0.16 * rim, 23.0, 0.17);
        }
        add(1265.0, deep ? 0.102 : 0.077, 28.0 - 8.0 * free, 0.12);
        add(1567.0, deep ? -0.091 : -0.073, 24.0 - 7.0 * free, 0.03);
        add(1716.0, 0.031 + 0.021 * free, 21.0, 0.026);
        add(3320.0, (0.066 + 0.23 * rim) * hard, 8.9, 0.028);
        add(deep ? 423.0 : 212.0,
            deep ? 0.03 + 0.029 * touch + 0.008 * free : 0.0029 + 0.006 * free,
            deep ? 319.0 : 399.0, 0.032);
        add(deep ? 1312.0 : 1117.0, (deep ? -0.025 : -0.019) * bed, 68.0, 0.085);
        if (deep) {
            add(351.0, lerp(-0.245, -0.067 - 0.38 * v, free), 9.0, 0.36,
                lerp(-1.17 + 1.98 * v, 0.88, free), 1.13);
            add(198.0, lerp(0.041 + 0.24 * v, 0.5, free), 12.0, 0.71,
                lerp(-1.23 + 0.97 * v, -0.51, free), 1.3);
        } else {
            add(296.0, -0.082 * v * bed - 0.062 * free, 31.0, 0.28,
                lerp(1.14 + 1.62 * v, 2.35, free), 2.1);
            add(573.0, 0.083 * bed * v + 0.031 * free, 34.0, 0.19, -1.46, 2.4);
        }
        add(637.0 - (deep ? 26.0 : 0.0) * free, -0.078 * bed * v - (deep ? 0.216 : 0.05) * free,
            39.0 + (deep ? 10.0 : 0.0) * free, 0.16, 2.1 - (deep ? 1.26 * (1.0 - v) : 0.49) * free,
            1.8);
        add(878.0, 0.056 * bed, 40.0, 0.06, -0.33, 3.0);
        add(1094.0, 0.067 * bed * v, 23.0, 0.19, -0.79, 1.8);
        add(1813.0, -0.064 * bed * v, 15.0, 0.037, 1.8, 1.9);
        add(2521.0, 0.087 * bed * v + (deep ? 0.021 : 0.009) * free, 12.0, 0.09, 0.28, 1.7);
        add(deep ? 1210.0 : 1462.0, 0.064 * bed * v, 24.0, 0.1, 1.76, 2.1);
        // The shell and the lower hoop ring on after the upper skin has
        // given up most of its energy. These modes barely follow its bend.
        if (deep) {
            add(235.0 - 6.0 * free, -0.013 - 0.034 * free, 295.0, 0.066, -0.41, 4.6);
            add(325.0, 0.009, 254.0, 0.03, 1.43, 3.9);
            add(505.0, 0.012 + 0.008 * free, 353.0, 0.041, 1.37, 4.2);
            add(134.0, 0.019 * free, 332.0, 0.08, 2.41, 4.2);
            // Uneven loading under the lugs splits the ring. On a quiet
            // stroke the pair beats well after the first wire impacts.
            add(819.0, bed * (0.063 + 0.024 * touch), 88.0, 0.17, 0.69, 2.64);
            add(754.0, bed * (0.051 + 0.068 * crack), 23.0, 0.29, -1.06, 0.93);
            add(582.0, bed * 0.046, 73.0, 0.41, 2.14, 3.89);
            add(325.0, bed * 0.054, 68.0, 0.29, -0.75, 4.1);
        } else {
            add(627.0, 0.005 * spring, 192.0, 0.058, 1.43, 4.1);
            add(769.0, -0.006 * spring, 248.0, 0.03, 0.77, 4.2);
            add(908.0, 0.0024 * spring, 421.0, 0.019, -1.07, 4.6);
            add(797.0, 0.064 * bed * spring, 49.0, 0.33, -1.71, 2.1);
            add(425.0, 0.048 * bed, 37.0, 0.09, 1.51, 1.87);
            add(263.0, 0.062 * bed * v, 25.0, 0.24, 0.56, 1.4);
            add(946.0, 0.04 * bed * spring, 71.0, 0.2, 0.84, 3.4);
        }
        const double tip = (deep ? 0.031 + 0.103 * crack + 0.047 * touch : 0.012 + 0.04 * crack) +
                           (0.027 + 0.29 * rim) * v;
        const double wood = deep ? 0.041 + 0.104 * (1.0 - v) : 0.008 + 0.027 * (1.0 - v);
        colourTilt += transfer * free * (deep ? 0.28 : 0.12);
        contact(hard, tip * (0.21 + 0.75 * bed) + wood * free,
                (0.009 + (deep ? 0.046 : 0.024) * crack + 0.064 * rim) * (0.17 + 0.78 * bed) +
                    0.27 * wood * free,
                2.4, 16.0);
    }

    void tom(const Stroke& hit) {
        const double t = (piece - 3) / 3.0;
        const double v = hit.velocity;
        const double pitch = 60.3 * pow(134.0 / 60.3, t);
        const double bass = 60.3 / pitch;
        const double treble = 134.0 / pitch;
        const double size = (0.67 + 0.33 * bass);
        bend(lerp(0.24, 0.15, t) * v, lerp(0.052, 0.011, t) + lerp(0.12, 0.045, t) * v,
             lerp(54.0, 35.0, t), lerp(271.0, 189.0, t));
        const double phase = lerp(2.87 + min(0.87, 1.47 * v), 1.24, t);
        // The large head loses more energy to the air at wide excursions.
        // As it settles the tail approaches the quiet stroke's longer decay.
        const double life = lerp(462.0, 279.0, t);
        drag = lerp(drag, (1.0 - t) * square(v) * (1.0 - loss(354.0 * hold, rate)), transfer);
        relaxation = loss(321.0 * hold, rate / interval);
        add(pitch, lerp(-0.324 - 0.118 * v, -0.92, t), life, 1.0, phase, 3.45);
        add(pitch, lerp(-0.128 - 0.281 * v, -0.084 * v, t), 61.0, 1.0,
            lerp(2.04 - 0.064 * v, 1.24, t), 2.8);
        add(pitch * 1.62, -0.129, 35.0, 0.65, (1.0 - t) * (0.19 - 0.62 * v));
        add(pitch * lerp(2.21, 2.12, t), 0.115 - 0.032 * t, 43.0 - 18.0 * t, 0.63,
            lerp(-1.82 + 3.62 * v, 1.47, t));
        add(pitch * lerp(2.72, 2.93, t), lerp(-0.306 - 0.067 * v, -0.12, t), 28.0 * size, 0.41,
            lerp(-0.71 + 0.62 * v, 0.77, t));
        add(pitch * 3.12, lerp(0.087 + 0.176 * v, 0.052, t), 30.0 + 115.0 * square(t), 0.36,
            (1.0 - t) * (0.71 + 2.33 * v));
        add(lerp(228.0, 346.0, t), -0.109 - 0.063 * v * (1.0 - t), 28.0, 0.041,
            lerp(-2.51 + 3.14 * v, -1.07, t));
        add(lerp(363.0, 450.0, t), 0.113 + 0.024 * t, 19.0 + t * 6.0, 0.32,
            (1.0 - t) * (1.04 + 3.83 * v));
        add(lerp(522.0, 581.0, t), -0.074, 41.0, 0.13, (1.0 - t) * (-2.91 + 2.41 * v));
        add(lerp(543.0, 648.0, t), lerp(-0.072 - 0.174 * v, -0.14, t), 9.8, 0.21,
            -2.14 * (1.0 - t));
        add(lerp(632.0, 773.0, t), 0.052, 27.0, 0.27);
        add(lerp(859.0, 841.0, t), 0.086, 17.0, 0.15);
        add(987.0, 0.058, 21.0, 0.26);
        add(1175.0, -0.078, 15.0, 0.075);
        add(1504.0 / treble, 0.057, 23.0, 0.09);
        add(lerp(1795.0, 1860.0, t), 0.056, 19.0, 0.107, 1.22);
        add(lerp(142.0, 233.0, t), lerp(-0.069, -0.096, t), 79.0 - 28.0 * t, 0.35, -0.377, 1.43);
        add(lerp(297.0, 438.0, t), 0.074, 41.0, 0.12, lerp(-2.52, -0.8, t), 1.25);
        add(lerp(422.0, 537.0, t), 0.039, 68.0, 0.22, 0.34, 2.14);
        add(lerp(604.0, 628.0, t), 0.054, 36.0, 0.14, 1.38, 2.08);
        add(lerp(734.0, 827.0, t), 0.063, 24.0, 0.38, -0.91);
        add(1230.0, 0.063, 26.0, 0.21, -0.382);
        add(lerp(561.0, 724.0, t), 0.029, 92.0, 0.082, 2.21, 3.52);
        add(lerp(838.0, 871.0, t), -0.015 - 0.012 * t, 97.0, 0.053, 1.19, 5.39);
        add(lerp(120.6, 218.0, t), 0.017, 512.0, 0.84, 0.63, 4.1);
        add(lerp(181.0, 327.0, t), -0.015, 374.0, 0.93, 1.68, 3.7);
        add(lerp(241.0, 425.0, t), 0.013, 339.0, 0.82, -2.14, 4.2);
        contact(hit.hardness, 0.031 + 0.042 * v, 0.033 * (0.47 + 0.53 * v), 2.9, 21.0);
    }

    void stickHit(const Stroke& hit) {
        bend(0.031 * hit.velocity, 0.009, 7.3, 23.0);
        add(252.0, 0.071, 18.0, 0.45);
        add(402.0, 0.138, 21.0, 0.43);
        add(583.0, 0.139, 25.0, 0.32);
        add(676.0, -0.47, 13.0, 1.0);
        add(762.0, 0.14, 23.0, 0.3);
        add(931.0, 0.083, 23.0, 0.74);
        add(1051.0, -0.31, 24.0, 0.6);
        add(1133.0, 0.31, 16.0, 0.69);
        add(1190.0, 0.126, 22.0, 0.021);
        add(1481.0, 0.185, 9.1, 0.28);
        add(1879.0, -0.14, 13.0, 0.25);
        add(2825.0, -0.17, 7.1, 0.41);
        add(2490.0, -0.078, 9.4, 0.19);
        add(3761.0, -0.11, 4.2, 0.086);
        add(1412.0, 0.13, 15.0, 0.22);
        add(339.0, 0.066, 39.0, 0.22);
        add(457.0, 0.04, 71.0, 0.25);
        add(191.0, 0.027, 33.0, 0.21);
        contact(hit.hardness, 0.119, 0.139, 3.9, 26.6);
    }

    void bell(const Stroke& hit) {
        const double v = hit.velocity;
        const double impact = clamp((v - 0.16) * 2.47, 0.0, 1.0);
        const double shoulder = 1.0 - impact;
        bend(0.011 * v, -0.004, 9.0, 49.0);
        // A tip near the lip excites the short transverse modes. A harder
        // stroke sets both faces, with their different pitches, in motion.
        add(512.0, 0.133 + 0.483 * impact, 56.0, 1.0, 3.48 - 1.12 * v, 2.1);
        add(447.0, 0.041 + 0.443 * impact, 25.0, 0.53, 0.56 - 0.42 * v, 2.3);
        add(1029.0, 0.014 + 0.016 * impact, 205.0, 0.026, 0.7, 2.4);
        add(535.0, 0.018 + 0.053 * impact, 58.0, 0.32, 2.93);
        add(451.0, 0.013 + 0.084 * impact, 53.0, 0.1, 0.87);
        add(160.0, 0.009, 52.0, 0.15);
        add(1300.0, 0.044, 34.0, 0.07);
        add(1718.0, 0.059 * impact, 42.0, 0.2);
        add(1973.0, -0.046, 19.0, 0.18);
        add(2571.0, -0.131, 21.0, 0.072);
        add(2963.0, 0.038, 42.0, 0.11);
        add(3356.0, 0.115 + 0.214 * shoulder, 25.0, 0.11, -0.58, 1.31);
        add(3996.0, 0.073, 19.0, 0.33);
        add(4496.0, 0.065 + 0.041 * shoulder, 17.0, 0.14, 2.88, 0.93);
        add(4816.0, 0.045 + 0.091 * shoulder, 21.0, 0.12, 2.19);
        add(5825.0, 0.078, 13.0, 0.21);
        add(8298.0, 0.099, 5.3, 0.19);
        add(9166.0, 0.083 + 0.104 * shoulder, 12.0, 0.16, 0.64, 0.57);
        add(9625.0, 0.049 + 0.251 * shoulder, 7.1, 0.11, -2.29, 0.37);
        const double wood = clamp(0.27 + 0.37 * v + 0.59 * hit.hardness, 0.0, 1.0);
        contact(wood, 0.146, 0.041, 3.43, 11.0);
    }

    void strike(const Stroke& hit, bool hard, double bed, double rim) {
        // The large excursions of the lowest modes stretch the whole
        // membrane. A brush on a ringing head cannot restart its bend.
        const double stored =
            square(mode[0].x) + square(mode[0].v) + square(mode[1].x) + square(mode[1].v);
        transfer = stored < 1.0e-19 ? 1.0 : square(hit.level) / (square(hit.level) + stored);
        tuning = hit.pitch * (1.0 + hit.scatter * 0.005 * player.bipolar());
        hold = hit.length * (1.0 + 0.075 * hit.scatter * player.bipolar());
        variance = 0.24 * hit.scatter;
        loud = hit.level;
        position = hit.place;
        const double soft = 1.0 - hit.velocity;
        softness = 0.0;
        if (piece == 0) softness = 0.31 * soft;
        if (piece == 1 || piece == 2) softness = 0.17 + 0.59 * soft;
        if (piece >= 3 && piece <= 6) softness = 0.85 * soft;
        const double previous = colourTilt;
        colourTilt = 1.0;
        if (piece == 0) colourTilt = 0.38 + 0.47 * hit.velocity;
        if (piece == 1 || piece == 2)
            colourTilt = 0.22 + (piece == 1 ? 0.52 : 0.81) * bed * hit.velocity;
        if (piece >= 3 && piece <= 6) colourTilt = 0.105 + 0.64 * square(hit.velocity);
        colourTilt = lerp(previous, colourTilt, transfer);
        count = 0;
        control = 0;
        attack = ceilToInt(rate * 0.065);
        if (piece == 0)
            bass(hit, hard);
        else if (piece == 1 || piece == 2)
            snare(hit, bed, rim);
        else if (piece <= 6)
            tom(hit);
        else if (piece == 7)
            stickHit(hit);
        else
            bell(hit);
        double tail = 2.0;
        if (piece == 7) tail = 0.51;
        if (piece == 0) tail = 1.54;
        if (piece >= 3 && piece <= 6) tail = 5.5;
        left = max(left, ceilToInt(rate * tail * max(0.65, hold)));
    }

    double step() {
        --left;
        if (control == 0) {
            mode[0].move(fast + slow, 1.0 - drag);
            for (int n = 1; n < count; ++n) mode[n].move(fast + slow, 1.0);
            drag *= relaxation;
            fast *= fastLoss;
            slow *= slowLoss;
            control = interval;
        }
        --control;
        double out = 0.0;
        side = 0.0;
        if (attack > 0) {
            for (int n = 0; n < count; ++n) {
                const double moving = mode[n].step();
                out += moving - front[n].waiting(mode[n]);
                side += path[n] * (mode[n].v - front[n].v);
            }
            if (--attack == 0) {
                for (Coupling& c : front) c.clear();
            }
        } else {
            for (int n = 0; n < count; ++n) {
                out += mode[n].step();
                side += path[n] * mode[n].v;
            }
        }
        if (piece == 1 || piece == 2) {
            // The first pressure lobe arrives nearly in phase at both
            // microphones. The shell spreads out on the first reflection.
            const double bounce = reflection.end();
            reflection.send(side);
            double returning = 0.0;
            if (piece == 1) {
                // A slower return carries the shallow shell's low modes
                // to the other overhead after the direct sound.
                returning = opposite.end();
                opposite.send(hoop.process(side));
            }
            side = 0.115 * side + 0.65 * bounce + 0.571 * lateral.process(side);
            side += 0.267 * returning;
        }
        if (noise + dust > 0.00000003) {
            const double x = grain.bipolar() * 1.73205;
            compression += (noise - compression) * contactRise;
            tipForce += (compression - tipForce) * contactRise;
            bodyForce += (dust - bodyForce) * contactRise;
            const double snap =
                click.step(x) * (0.23 + stick) * colourTilt * (tipForce + bodyForce * 0.41);
            const double crack = dent.step(x) * (tipForce * 0.41 + bodyForce * 0.73);
            const double wood = felt.step(x) * (1.1 - 0.47 * stick) * (tipForce + bodyForce);
            const double knock = slap.step(x) * (0.31 * tipForce + bodyForce);
            side += (snap - wood) * (piece == 7 ? 0.64 : 0.17);
            if (piece == 1 || piece == 2) side += 0.22 * snap;
            out += snap + wood + knock + crack;
            noise *= noiseLoss;
            dust *= dustLoss;
        }
        return rolloff.process(out);
    }
};
