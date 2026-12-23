// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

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
