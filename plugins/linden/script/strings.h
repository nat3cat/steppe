// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// An impact on two semi-infinite pieces of wire, with the first return from
// the tuning-pin end. Time is in felt time constants, speed in incident speed.
// The hammer can leave the string and meet it again on the returning wave.
struct Hammer {
    Buffer<double> force;
    double depth = 0.0;
    double speed = 1.0;
    double step = 0.0;
    double bend = 0.0;
    double mobility = 0.0;
    int delay = 0;
    double fraction = 0.0;
    int at = 0;
    int limit = 0;
    int last = 0;

    void prepare(double sr) { force.resize(ceilToInt(0.021 * sr) + 2); }

    void drop(double sr, double tau, double loading, double length, int flight) {
        depth = 0.0;
        speed = 1.0;
        mobility = loading;
        step = min(2.4, 1.0 / (sr * tau));
        bend = 0.5 * step * (mobility + 0.5 * step);
        const double frames = max(1.0, length * sr);
        delay = toInt(frames);
        fraction = frames - delay;
        at = -flight;
        last = 0;
        limit = min(force.size() - 1, ceilToInt((2.2 * length + 10 * tau) * sr));
    }

    double advance() {
        const int i = at;
        ++at;
        if (i < 0) return 0.0;
        const int j = i - delay;
        const double wave =
            j >= 0 ? 0.84 * lerp(force[j], j > 0 ? force[j - 1] : 0.0, fraction) : 0.0;
        // At the midpoint of a step, compression z satisfies
        // z + bend * max(z, 0)^2 = free. The positive root uses no subtraction.
        const double free = depth + 0.5 * step * (speed + mobility * wave);
        const double z = free > 0 ? 2 * free / (1 + sqrt(1 + 4 * bend * free)) : free;
        const double load = z > 0 ? z * z : 0.0;
        depth = 2 * z - depth;
        speed -= step * load;
        force[i] = load;
        if (load > 0) last = i;
        if (i > last + delay + 1 && speed <= 0) limit = at;
        return step * load;
    }
};

// If a sinusoid bends a wire in either direction, it gets longer.
// For small slopes the added length is half the integral of slope
// squared. Different modes are orthogonal along the speaking length.
// The time derivative of each square is proportional to 2*x*y in
// quadrature coordinates. It drives the much faster wave along the wire.
struct Axial {
    double first = 0., second = 0., pressure = 0., wound = 0.;
    void prepare(int key, int model, double velocity, double soft) {
        wound = 1. - span(key, 35, 45);
        // Axial speed relative to transverse speed depends on the core
        // area and the static tension. The wrap adds mass to both motions.
        const double bass = 1. - span(key, 21, 33);
        if (model == 0) {
            first = 23.6 + 2.64 * (1. - span(key, 36, 40)) + 6.7 * bass * bass;
            second = 2. * first;
        } else {
            first = 14.1 + 14.7 * (1. - span(key, 37, 40)) + (model == 2 ? 12. : 7.2) * bass;
            second = 28.4 + 14. * wound + 5.1 * bass;
        }
        pressure = velocity * (1. - .68 * soft) * (1. - span(key, 43, 61));
    }
    double coupling(double ratio) const {
        const double band = 2. * ratio;
        const double line = sqrt(resonance(band, first, 19.) + .14 * resonance(band, second, 17.));
        return pressure * (.42 + .58 * wound) * line * span(band, 6., 14.);
    }
};

// Complex coordinates keep the low bass stable at high sample rates and let
// a pair of microphones see two projections of the same moving string.
struct Mode {
    double x = 0.0;
    double y = 0.0;
    double c = 0.0;
    double s = 0.0;
    double sideX = 0.0;
    double sideY = 0.0;
    double felt = 0.0;
    double axial = 0.;
};

struct Drive {
    double pushX = 0.0;
    double pushY = 0.0;
    double c = 0.0;
    double s = 0.0;
    double bendAngle = 0.0;
    double rate = 0.0;
    double conversion = 0.;
    int pickup = -1;
};

struct Strings {
    Hammer hammer;
    Hammer crown;
    Bead bead;
    bool rolling = false;
    double edge = 0.0;
    double shock = 0., transfer = 0.;
    Array<Mode, kModes> modes;
    Array<Drive, kModes> drives;
    int count = 0;
    double mid = 0.0;
    double side = 0.0;
    double pitch = 0.0;
    double tension = 0.0;
    double returnRate = 0.0;
    double step = 0.0;
    double damping = 0.0;
    double fundamental = 0.0;

    void attach(double hz, double loss, double gain, double phase, double skew, double width) {
        if (count == kModes) return;
        Mode& m = modes[count];
        Drive& d = drives[count];
        d.bendAngle = hz * step;
        d.rate = damping * loss;
        d.pickup = -1;
        d.conversion = 0.;
        m.axial = 0.;
        const double r = exp(-d.rate);
        d.c = r * cos(d.bendAngle);
        d.s = r * sin(d.bendAngle);
        d.pushX = gain * cos(phase);
        d.pushY = gain * sin(phase);
        m.x = 0.0;
        m.y = 0.0;
        m.c = d.c;
        m.s = d.s;
        m.sideX = skew;
        m.sideY = width;
        m.felt = 0.93 * span(hz, 1.1 * fundamental, 6 * fundamental) + 0.37 * span(hz, 830, 3400);
        ++count;
    }

    // Two otherwise equally voiced keys may differ by many decibels when
    // their unisons happen to add or cancel early. Estimate their joint
    // pressure across the attack, without looking ahead at the audio.
    double balance(int start, double sr, double target) {
        const Drive& lead = drives[start];
        double sum = 0.0;
        double reference = 0.0;
        for (int i = 0; i < 6; ++i) {
            const double t = (0.013 + 0.011 * i + 0.0051 * i * i) * sr;
            double x = 0.0;
            double y = 0.0;
            double l = 0.0;
            double r = 0.0;
            for (int j = start; j < count; ++j) {
                const Drive& d = drives[j];
                const Mode& m = modes[j];
                const double delta = (d.bendAngle - lead.bendAngle) * t;
                const double g = exp(-d.rate * t);
                const double c = g * cos(delta);
                const double s = g * sin(delta);
                const double a = d.pushX * c - d.pushY * s;
                const double b = d.pushY * c + d.pushX * s;
                x += a;
                y += b;
                l += a * m.sideX + b * m.sideY;
                r += b * m.sideX - a * m.sideY;
            }
            sum += x * x + y * y + l * l + r * r;
            reference += exp(-2.0 * damping * target * t);
        }
        const double direct = lead.pushX * lead.pushX + lead.pushY * lead.pushY;
        return clamp(sum / max(0.000000001, 1.57 * reference * direct), 0.34, 3.2);
    }

    // The bridge moves first with the strings in phase. The weaker, slower
    // combinations radiate through a slightly different part of the board.
    void strike(const Course& a, int key, int model, double sr, double root, double v,
                double softness, double voicing, double age, double decay, double variation,
                double compression, int flight, const Preparation& prep) {
        rolling = prep.kind == 4;
        if (rolling) bead.set(sr, root, v, prep.depth);
        const double pad = prep.felt();
        count = 0;
        step = twoPi / sr;
        fundamental = root;
        damping = 0.11512925465 / (decay * sr);
        tension = (model == 1 ? 0.0021 : 0.00124) * v * v * (1.15 - 0.57 * span(key, 54, 96));
        returnRate = exp(-32.0 / (sr * (0.012 + 0.049 * span(key, 88, 26))));
        pitch = -1000.0;
        const double power = pow(max(v, 0.075), compression);
        const double impact = power * exp2(0.82 * voicing - 0.61 * softness);
        const double tau =
            (a.contact * (1 + variation * age * 0.019) / max(0.16, impact)) * (1. + .64 * pad);
        const double loading = a.mobility * power;
        const double point = strikePoint(key, model) + 0.0012 * variation * age +
                             (model == 0 ? 0.003 : 0.0006) * softness;
        hammer.drop(sr, tau, loading, point / root, flight);
        // The tangent stiffness increases in the compressed centre. Its
        // shorter pulse reaches the duplex and the highest bending modes.
        edge = (model == 0 ? 0.121 : (model == 1 ? 0.059 : 0.066)) * v * v *
               (1.0 - softness * 0.7) * span(key, 30, 64);
        const double woundEnd = 1. - span(key, 29, 40);
        const double stiff = span(key, 41, 61) * (1. - span(key, 84, 97));
        // A few compacted fibres meet even a slow, shallow indentation.
        // They carry a larger part of the blow on the shorter hammers.
        edge += (model == 0 ? .013 : .01) * stiff * (1. - v) * (1. - .73 * softness);
        edge *= 1. - .87 * pad;
        const double winding = 1. - span(key, 35, 54);
        const double corner = span(key, 77, 102);
        transfer = (.12 + .88 * v) * (1 - .66 * softness) * (.13 + .91 * winding + .69 * corner) *
                   (model == 2 ? .82 : 1.) * (1. - .34 * sin(.79 * key));
        crown.drop(sr, 0.38 * tau, loading * 0.58, point * 1.033 / root, flight);
        const double treble = span(key, 34, 69);
        const double lift = 0.92 * v + 0.085 * voicing - 0.21;
        const double transition = span(key, 35, 53) * (1 - span(key, 56, 68));
        const double notch =
            (model == 2 ? 0.51 : 1.25) * span(key, 58, 70) * (1.0 - span(key, 75, 85));
        const double focus = model == 1 ? 1.0 - 0.54 * span(key, 55, 81) : 1.0;
        const double bass = 1 - span(key, 30, 44);

        const double u = model == 1 ? 1.0 : (model == 2 ? 0.54 : 0.35);
        const double separation = a.separation * age * 0.000577623;
        const double multiple = span(key, 31, 39);
        const double third = span(key, 42, 52);
        const double unison = model == 0 ? 1 - 0.76 * softness : 1.0;
        const double lower = 1 - span(key, 36, 64);
        const double upper = span(key, 73, 98);
        const double tip = span(key, 88, 108);
        const double weight = span(key, 49, 59) * (1 - span(key, 70, 81));
        const double kick = (model == 0 ? .32 : (model == 1 ? .51 : .27)) * span(key, 29, 55);
        const double aftersound = span(key, 71, 84) * (model == 1 ? 0.28 : 0.53) * unison;
        Axial length;
        length.prepare(key, model, v, softness);
        double total = 0.0;
        for (int j = 0; j < a.count; ++j) {
            const Wire& w = a.wire[j];
            const double n = j + 1.0;
            Bolt bolt;
            if (prep.kind == 3) bolt.fasten(prep.steps, n, prep.mass, prep.point, point);
            const double f = root * w.ratio * bolt.ratio;
            if (f >= sr * 0.439) break;
            const double contact = prep.kind == 3 ? bolt.atHammer : sin(pi * n * point);
            const double band = 1 - span(f, sr * 0.372, sr * 0.439);
            const double leverage = contact * contact;
            const double imprint = sqrt(leverage + 0.0067) * (contact < 0 ? -1 : 1);
            const double tilt = exp2((voicing * 0.38 - softness * 0.18) * min(3.0, log2(n)));
            const double sound = span(f, 430, 1830) + 0.46 * span(f, 1750, 3950);
            const double harmonic = span(n, 2, 6);
            const double voice =
                (1 - treble) * sound * 0.95 + treble * harmonic * (0.7 + span(f, 1400, 3600));
            const double sheen = span(f, 2350, 6250) * span(key, 56, 72) * (1 - span(key, 76, 89));
            const double body = span(f, 650, 1420) * (1 - span(key, 37, 54));
            const double correction = (model == 1 ? 0.53 : 1.10) * sheen * v +
                                      0.20 * bass * span(f, 580, 1510) * v * v -
                                      0.29 * (1 - v) * (1 - treble) * span(f, 350, 1110) +
                                      (model == 0 ? .06 : (model == 2 ? .55 : .72)) * body * v -
                                      0.61 * transition * span(f, 2300, 4480) +
                                      (j == 1 ? 0.47 * transition - notch : 0.0);
            double brilliance = 0.0;
            if (model == 0) {
                brilliance = (1.19 * v - 0.51) * span(key, 41, 66) * span(f, 1250, 2650) *
                                 (1 - span(key, 83, 98)) -
                             0.79 * span(f, 3600, 5800) * (1 - span(key, 55, 69)) -
                             0.83 * (1 - span(key, 32, 43)) * span(f, 2250, 5100) +
                             .29 * transition * span(n, 4, 6) + (j == 1 ? 0.31 * weight : 0.0);
            } else if (model == 1) {
                brilliance =
                    -0.86 * span(key, 57, 70) * span(f, 1370, 2430) +
                    (j == 1 ? 0.17 * transition : 0.0) + .72 * transition * span(f, 1450, 3100) +
                    (j == 2 ? .55 * transition : 0.0) - 0.26 * (1 - v) * span(f, 650, 1500);
            } else {
                const double felt = span(key, 37, 59) * (1 - span(key, 71, 85));
                brilliance = -0.69 * span(f, 3450, 5400) -
                             .54 * (1 - span(key, 39, 58)) * span(f, 1100, 2500) - 0.67 * (1 - v) +
                             (j == 1 ? 0.89 * transition : 0.0) +
                             (1.71 * v - 0.94) * span(n, 2, 4) * felt -
                             (1 - v) * 0.61 * span(f, 730, 1850);
            }
            const double bridge = span(key, 36, 49) * (1 - span(key, 61, 72)) * span(f, 490, 980) *
                                  (1 - span(f, 1780, 3600));
            const double pass = model == 0 ? 0.47 * (1.25 - v) : (model == 1 ? 0.53 : 0.35);
            // The shorter hammers leave more energy in the lobes
            // around the first node at the point of contact.
            const double crest = span(n, 5, 8) * (1 - span(n, 11, 16));
            const double shoulder = (model == 0 ? .14 : .23) * crest * stiff;
            const double node = model == 0 && j == 1 ? .245 * woundEnd : 0.;
            const double colour = exp2(lift * voice * focus + correction + pass * bridge +
                                       shoulder - node + brilliance * span(n, 1, 2));
            const double push = band * w.radiationGain * imprint * tilt * colour *
                                (1. - .68 * pad * span(f, 173., 2700.));
            // Estimate stroke energy without running the impact in advance.
            // This is only for level matching. The force itself drives every mode.
            const double angle = twoPi * f * tau;
            const double square = angle * angle;
            const double bound = (1 + 0.83 * loading * leverage);
            const double estimate = push * 1.42 / bound;
            const double powerBound =
                estimate * estimate / (1 + square * (0.95 + square * (0.8 + square * 0.24)));
            const int first = count;
            const double distance = separation * w.detune;
            const double highLoss = (0.00000043 + 0.00000129 * span(key, 37, 76)) * f * f;
            const double crownLoss = tip * (model == 1 ? 20 : 10.7);
            const double sustain = model == 0 && j == 1 ? 1 - 0.19 * weight : 1.0;
            const double radiationLoss =
                4.1 * weight * span(n, 2, 4) + prep.loss(n, f) + 43. * bolt.participation;
            const double bright = (a.startLoss + highLoss + 0.075 * j) * w.loss * sustain +
                                  2.1 * crownLoss * tip + radiationLoss;
            const double slow = (a.endLoss + 0.36 * highLoss + 0.045 * j) * w.loss * sustain +
                                crownLoss + radiationLoss;
            const double scatter = (w.detune - 1) * 2.45;
            const double primary = f * (1 - distance * multiple * 0.08);
            attach(primary, bright, push, w.phase, w.spread, w.phaseWidth);
            if (length.pressure > 0. && j > 1)
                drives[first].conversion = .59 * length.coupling(w.ratio * bolt.ratio);
            if (rolling && j < bead.points.size())
                drives[first].pickup =
                    bead.follow(first, w.ratio, w.phase, sin(pi * prep.point * n));
            if (j < 16) {
                // A single wound string can also turn energy into the second
                // plane of motion. It does not acquire a second tuning pin.
                const double freq = f * (1 + distance * (0.31 + multiple * 0.49));
                // In the treble both out-of-phase combinations carry
                // appreciable energy long after the in-phase motion dies.
                const double pair = j < 3 ? aftersound : 0.0;
                // In the treble corner a quiet, glancing contact leaves the unisons
                // moving more independently than a hard, broad blow.
                const double heel = (model == 1 ? 0. : .54) * tip * (1. - v);
                const double tail =
                    a.coupling * (1 + heel) * (1 + .68 * scatter) * push / sqrt(1 + pair * pair);
                attach(freq, slow, tail, w.phase + 1.4 + scatter, -0.55 * w.spread, -w.phaseWidth);
                if (pair > 0) {
                    const double other = f * (1 - distance * (0.73 - 0.23 * scatter));
                    attach(other, slow * 1.05, tail * pair, w.phase - 0.91 - 1.1 * scatter,
                           0.46 * w.spread, 0.57 * w.phaseWidth);
                }
            }
            if (j < 19 && third > 0) {
                const double freq = f * (1 - distance * (0.78 + 0.53 * scatter));
                const double gain =
                    (0.18 + 0.28 * u + 0.22 * span(n, 1, 6)) * third * unison * push;
                attach(freq, lerp(bright, slow, 0.23 + 0.46 * u), gain,
                       w.phase - 1.12 + 1.47 * scatter, w.spread + 0.15, w.phaseWidth * 0.31);
            }
            if (j < 16 && f > 60) {
                // A short return through the ribs gives each partial its own
                // initial motion, before the much slower unison beats take over.
                const double flex = (3.2 + 11 * abs(w.recoil)) * sign(w.recoil);
                const double offset = flex * (0.56 + 0.36 * u + 0.65 * span(f, 330, 2400));
                const double strength = .25 + lower * .2 + upper * .12 + .14 * u + kick;
                const double prompt = bright + 101 + 48 * scatter + 171 * kick;
                attach(f + (1. + .63 * kick) * offset, prompt, push * strength,
                       w.phase + 4.7 * w.recoil, w.phaseWidth * 0.6, -w.spread);
            }
            if (j < 5) {
                const double expected = (a.startLoss + highLoss) * (1.0 - 0.14 * u);
                total += powerBound * lerp(1.0, balance(first, sr, expected), 0.71);
            } else {
                total += powerBound;
            }
        }
        const double normal = sqrt(2.0 / max(0.001, total));
        for (int j = 0; j < count; ++j) {
            Drive& d = drives[j];
            d.pushX *= normal;
            d.pushY *= normal;
            // A node in the transverse radiation pattern need not also
            // be a node for pressure along the string. Undo part of that
            // projection, with a finite bound at the nulls.
            if (d.conversion > 0.) {
                const double motion = sqrt(d.pushX * d.pushX + d.pushY * d.pushY);
                d.conversion /= .017 + .91 * motion;
            }
        }
        const int firstFixed = count;
        soundboard(key, model, sr, root, v, variation);
        // Tension and pitch expression move the speaking lengths alone.
        for (int j = firstFixed; j < count; ++j) drives[j].bendAngle = 0.0;
    }

    // Flexural modes on a rectangular plate scale with the squares of
    // both mode numbers. Short upper strings leave much more of this
    // impact exposed. The two upright cases have higher first resonances.
    void soundboard(int key, int model, double sr, double root, double speed, double variation) {
        const double base = model == 0 ? 87 : (model == 1 ? 127 : 136);
        const double aspect = model == 0 ? 0.33 : (model == 1 ? 0.48 : 0.39);
        const double position = 0.115 + 0.78 * span(key, 18, 111);
        const double treble = span(key, 56, 100);
        const double highKick = span(key, 85, 108);
        const double wood = model == 2 ? .42 : (model == 1 ? .22 : .32);
        const double size =
            (0.109 + 0.19 * treble + highKick * wood) * (0.41 + 0.59 / sqrt(max(0.08, speed)));
        for (int j = 0; j < 12; ++j) {
            const double along = 1 + j % 4;
            const double across = 1 + j / 4;
            const double f = base * (aspect * along * along + (1 - aspect) * across * across);
            const double shape = sin(pi * position * along + 0.089 * variation) *
                                 sin(pi * (0.34 + 0.28 * position) * across);
            const double belly = 1. + (model == 2 ? .22 : .78) * (1 - span(key, 53, 76)) +
                                 (model == 1 ? .24 : .71) * speed * span(key, 58, 78);
            const double gain =
                size * (j == 0 ? .70 : .46) * shape * (1 + (belly - 1) * (1. - span(f, 360, 720)));
            const double loss = 84 + .161 * f;
            attach(f, loss, gain, -1.53 + j * 0.22, 0.12 * shape, 0.31 * shape);
        }
        // Near the end of the bridge, a hard blow launches a short bending
        // wave in the treble corner of the board. Its small cells between
        // ribs respond before the lower plate modes start to ring.
        if (highKick > 0) {
            const double corner = model == 0 ? 0.57 : (model == 1 ? 0.99 : 1.84);
            const double kick = highKick * highKick * corner * (0.39 + 0.61 * speed);
            for (int j = 0; j < 30; ++j) {
                const double along = 3 + j % 6;
                const double across = 2 + j / 6;
                const double cell = aspect * along * along + (1 - aspect) * across * across;
                const double rib = sin(0.71 * key + j * 4.614);
                const double f = base * cell * (1 + 0.14 * rib);
                if (f >= sr * 0.43) continue;
                const double shape = sin(pi * position * along + variation * 0.079) *
                                     sin(pi * (0.34 + 0.28 * position) * across);
                const double loss = (model == 2 ? 557 : 275) + 0.13 * f;
                attach(f, loss, kick * shape, -1.61 + 3.9 * rib, 0.28 * shape, -0.46 * rib);
            }
        }
        // The initial bending wave also excites shorter sections of the
        // bridge on either side of the speaking string.
        const double haze = (.047 + .114 * treble * treble) * (.55 + .45 * speed);
        for (int j = 0; j < 7; ++j) {
            const double drift = (j - 3) * 0.154 + 0.053 * sin(j * key * 0.7);
            const double f = root * (1 + drift * (1.0 - 0.84 * treble));
            if (f >= sr * 0.43) break;
            const double signAtBridge = j % 2 == 1 ? -1.0 : 1.0;
            attach(f, 87 + 17 * j, haze * signAtBridge, -0.87 * j, 0.23 * signAtBridge,
                   0.48 * sin(j * 3.4));
        }
        // The short lengths beyond the bridge are most exposed under a
        // hard strike. Their irregular spacing breaks up the sharp attack.
        const double high = span(key, 34, 77);
        const double duplex =
            (model == 2 ? .009 : (model == 1 ? .075 : .050)) * (0.15 + 0.85 * speed * speed);
        const double pressure = duplex * (0.48 + high * 0.52) * (1 - 0.73 * span(key, 81, 102));
        for (int j = 0; j < 8; ++j) {
            const double jitter = sin(4.61 * j + 0.97 * key);
            const double f = (1080 + 2140 * high) * (0.75 + 0.17 * j + 0.06 * jitter);
            if (f >= sr * 0.43) break;
            attach(f, 51 + 7.3 * j, pressure, 3.1 * jitter, 0.48 * jitter, 0.52);
        }
    }

    // The first few cycles pull sharp from the extra tension at large
    // displacement. Use the original angle each time to prevent tuning drift.
    void tune(double bend) {
        if (tension < 0.0000003) tension = 0.0;
        if (tension == 0 && pitch == bend) return;
        pitch = tension == 0 ? bend : -1000.0;
        const double excess = exp2(bend / 12) * (1 + tension) - 1;
        tension *= returnRate;
        for (int j = 0; j < count; ++j) {
            const Drive& d = drives[j];
            Mode& m = modes[j];
            if (d.bendAngle == 0.0) continue;
            // An upward tuning expression can take the last partial past
            // Nyquist. Dissipate its motion as it approaches the limit.
            const double delta = min(excess * d.bendAngle, 0.984 * pi - d.bendAngle);
            const double cut = span(d.bendAngle + delta, 0.88 * pi, 0.984 * pi);
            // The length oscillates twice per period. Fade that component
            // before a bend can move it through Nyquist.
            if (d.conversion > 0.)
                m.axial = d.conversion * (1. - span(d.bendAngle + delta, .38 * pi, .481 * pi));
            const double rolloff = 1.0 - 0.27 * cut * cut;
            const double d2 = delta * delta;
            const double c = d2 < 0.001 ? 1 + d2 * (-0.5 + d2 / 24) : cos(delta);
            const double s = d2 < 0.001 ? delta * (1 + d2 * (-1.0 / 6 + d2 / 120)) : sin(delta);
            m.c = rolloff * (d.c * c - d.s * s);
            m.s = rolloff * (d.s * c + d.c * s);
        }
    }

    bool contacting() const { return hammer.at < hammer.limit || crown.at < crown.limit; }

    bool quiet() const { return count == 0 && (!rolling || bead.remaining == 0); }

    double collisions() {
        double height = 0., velocity = 0.;
        for (int j = 0; j < bead.count; ++j) {
            const Contact& p = bead.points[j];
            if (p.mode < 0) continue;
            const Mode& m = modes[p.mode];
            height += p.arm * (p.x * m.y - p.y * m.x);
            velocity += p.x * m.x + p.y * m.y;
        }
        const double ring = bead.advance(height, velocity);
        if (bead.recoil > 0.) {
            for (int j = 0; j < bead.count; ++j) {
                const Contact& p = bead.points[j];
                if (p.mode < 0) continue;
                Mode& m = modes[p.mode];
                m.x -= bead.recoil * p.x;
                m.y -= bead.recoil * p.y;
            }
        }
        return ring;
    }

    void advance(double contact) {
        shock = 0.;
        if (contacting()) {
            const double main = hammer.at < hammer.limit ? hammer.advance() : 0.0;
            const double tip = crown.at < crown.limit ? crown.advance() : 0.;
            const double force = main + edge * tip;
            shock = transfer * (.28 * main + .72 * tip);
            if (force != 0) {
                for (int j = 0; j < count; ++j) {
                    const Drive& d = drives[j];
                    Mode& m = modes[j];
                    m.x += d.pushX * force;
                    m.y += d.pushY * force;
                }
            }
        }
        const double rattle = rolling ? collisions() : 0.;
        double centre = rattle;
        double sides = .27 * rattle;
        int n = 0;
        for (Mode& m : modes) {
            if (n == count) break;
            ++n;
            centre += m.x + m.axial * (2. * m.x * m.y);
            sides += m.x * m.sideX + m.y * m.sideY;
            // A descending damper absorbs the short waves first. Once
            // the pedal catches a note their lost energy stays lost.
            const double fade = 1 - contact * m.felt;
            const double next = m.c * m.x - m.s * m.y;
            m.y = fade * (m.c * m.y + m.s * m.x);
            m.x = fade * next;
        }
        mid = centre;
        side = sides;
    }

    double prune(double gain) {
        double energy = 0.0;
        int j = 0;
        while (j < count) {
            const Mode& m = modes[j];
            const double power = (m.x * m.x + m.y * m.y) * gain * gain;
            if (power < 0.00000000000019) {
                --count;
                // Keep the bead on the moving wire as quiet modes retire.
                if (rolling) {
                    const int old = drives[j].pickup;
                    if (old >= 0) {
                        bead.mobility -= bead.points[old].weight;
                        bead.points[old].mode = -1;
                    }
                    const int moved = drives[count].pickup;
                    if (moved >= 0 && j != count) bead.points[moved].mode = j;
                }
                modes[j] = modes[count];
                drives[j] = drives[count];
            } else {
                energy += power;
                ++j;
            }
        }
        return energy;
    }
};
