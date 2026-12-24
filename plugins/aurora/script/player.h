// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Phrase {
    int kind = 0, mute = 0, style = 0, players = 1;
    double breath = 0.0, tongue = 0.0, buzz = 0.0, opening = 0.0;
    double air = 0.0, motion = 0.0, vibrato = 0.0, speed = 0.0, flutter = 0.0;
    double swell = 0.0, release = 0.0, length = 1.0;
    double pitch = 0.0, pan = 0.0, volume = 0.0;
    bool held = false, bandstand = false;
};

// One set of gestures for the tongue, bore and bell on this tick.
struct Gesture {
    bool shortNote = false, falling = false;
    double tau = 0., accent = 0., tongue = 0., pulse = 0., shoulder = 0.;
    double growl = 0., vibrato = 0., tongueWave = 0., flutter = 0.;
    double high = 0., light = 0., middle = 0.;
};

struct Player {
    Valve valve;
    Radiation bell;
    Jet wind;
    Random random;
    double age = 0.0, closing = 0.0, mouth = 0.0, strength = 0.0;
    double lag = 0.0, lifted = 0.0, travel = 0.0, length = 0.0;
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
                scoop = -21.0 + 17.0 * ease((p.pitch - 44.0) / 16.0);
                dip = (65.0 + 130.0 * sq(max(0.0, -lean))) * ease((58.0 - p.pitch) / 11.0) *
                      p.motion * ease((age - 0.018) / 0.043) * ease((0.16 - age) / 0.09);
            } else if (kind == 2) {
                scoop = p.bandstand && p.style == 6 ? -33. : -7.;
                dip = 43.0 * force * ease((44.0 - p.pitch) / 7.0) * ease((age - 0.003) / 0.024) *
                      ease((0.134 - age) / 0.088);
            } else {
                scoop *= 0.64 + 0.36 * ease((p.pitch - 39.0) / 7.0);
                scoop =
                    lerp(-14.0, scoop, ease((p.breath - .34) / .25) * ease((50.0 - p.pitch) / 9.0));
            }
        }
        return settle * (scoop + (58.0 * lean + 135.0 * nerves) * p.motion) - dip;
    }

    // The trumpet leans into the start of a long line. The big
    // slide saves its wind for the crest. The smaller bell speaks
    // closer to the microphone and softens at the end of the breath.
    double contour(const Phrase& p) const {
        if (p.style == 4) return .26 + .74 * ease(age / p.swell);
        if (p.style != 6) return 1.;
        const double t = age / (p.swell * response);
        if (p.bandstand) return .72 + .29 * ease(t / .29) - .36 * ease((t - .44) / 1.42);
        if (p.kind == 2) return .42 + .69 * ease(t / 1.06) - .15 * ease((t - 1.68) / 1.36);
        if (p.kind == 0) return 1.10 - .21 * ease((t - .35) / 1.37);
        return .55 + .54 * ease(t / .73) - .22 * ease((t - .84) / 1.1);
    }
    double stroke(const Phrase& p) const {
        if (!p.bandstand)
            return family(p.kind, .223 + .06 * p.breath, .209 + .061 * p.breath, .149, .235);
        const double medium = 1. / (1. + sq((p.breath - .6) / .118));
        return .218 + .226 * medium + .116 * (1. - p.breath);
    }

    void move(Gesture& a, const Phrase& p, double dt) {
        const int kind = p.kind;
        a.shortNote = p.style == 3;
        a.falling = p.style == 5;
        // Air first passes the tongue. A soft entrance carries a small
        // initial swell. After it the jaw and the supply change separately.
        const double bass = a.shortNote ? 0.039 : 0.016 + 0.034 * p.breath;
        a.tau = family(kind, 0.020, 0.041, 0.027, bass) * response;
        a.accent = p.style == 2 ? 1.0 : (a.shortNote ? 0.76 : 0.0);
        a.tongue = min(1.0, p.tongue + 0.25 * a.accent);
        const double strike = age / (a.tau * (1.36 - 0.82 * a.tongue));
        a.pulse = strike * exp(1.0 - strike);
        a.shoulder = exp(-age / 0.23);
        nerves += 0.10 * (random.bipolar() - nerves);
        hand += 0.015 * (random.bipolar() - hand);
        gust += 0.038 * (random.bipolar() - gust);
        tremor += 0.008 * (random.bipolar() - tremor);
        vibratoPhase += dt * p.speed * speed * (1.0 + (p.style == 6 ? 1.52 : 0.48) * tremor);
        vibratoPhase -= floor(vibratoPhase);
        // With a tight lip the rolled tongue can give way to a faster
        // growl. Its rate follows the air and it tugs at the lip itself.
        a.growl = ease((p.buzz - 0.55) / 0.28);
        const double roll = lerp(22.5, 29.75 + 14.45 * p.breath, a.growl);
        flutterPhase += dt * (roll + 8.0 * nerves + 5.0 * hand + 1.3 * lean);
        flutterPhase -= floor(flutterPhase);
        a.vibrato = (sin(twoPi * vibratoPhase) + 0.15 * sin(2.0 * twoPi * vibratoPhase)) *
                    p.vibrato * ease((age - 0.095) / .38) *
                    (p.style == 6 ? 1. + .19 * sin(twoPi * (age * 1.64 + lean)) + .72 * hand : 1.);
        a.tongueWave = sin(twoPi * flutterPhase);
        a.flutter = p.flutter * sq(0.5 + 0.5 * a.tongueWave);
        a.high = ease((p.pitch - family(kind, 60.0, 48.0, 43.0, 35.0)) /
                      family(kind, 12.0, 14.0, 14.0, 17.0));
        a.light = 1. - ease((p.breath - .38) / .45);
        a.middle = 1. / (1. + sq((p.breath - .6) / .14));
    }

    void fill(const Phrase& p, const Gesture& a, double dt, bool shut) {
        const int kind = p.kind;
        const double swell = contour(p);
        const double push = a.shoulder * ((0.25 + (1.0 - a.high) * 0.12) * (1.0 - p.breath) +
                                          0.29 * a.accent + 0.098 * lean);
        const double movement = (1.08 * gust + 2.17 * tremor + .031 * lean) * p.motion *
                                (p.bandstand ? 1.99
                                 : kind == 1 ? 1.3
                                             : 1.);
        const double soft = ease((.62 - p.breath) / .29);
        const double vibratoAir = family(kind, .0064, .0054, p.bandstand ? .014 : .009, .007);
        const double singing = p.style == 6 ? clamp(vibratoAir * a.vibrato, -.23, .23) : 0.;
        const double support = a.shortNote ? 0.09 * (1.0 - p.breath) : 0.0;
        // The bottom of a slide or a tuba can speak with a burst. A high
        // sustained note often takes another breath of support to fill.
        const double climb = lerp(family(kind, 0.044, 0.123, 0.061, 0.023),
                                  family(kind, 0.153, 0.14, 0.30, 0.211), a.high);
        const double lift = (1.0 - a.accent) * sq(p.breath) * climb * (p.mute == 0 ? 1.0 : 0.38) *
                            exp(-age / (0.16 + 0.12 * a.high)) * (p.bandstand ? .29 : 1.);
        const double surge = age / (3.2 * a.tau);
        const bool sustained = p.mute == 0 && a.accent == 0.0;
        const double startPush = (1.0 - a.high) * (1.0 - a.accent) * sq(surge * exp(1.0 - surge)) *
                                 family(kind, sustained ? -0.063 : 0.045, 0.02, 0.095, 0.076);
        const double taper = a.shortNote ? 0.34 * ease((age / length - 0.61) / 0.46) : 0.0;
        // The air crosses the tongue and fills the bore before it
        // reaches its working pressure. Leave the fast physical onset
        // intact and vary the second rise with register and effort.
        const double swelling = p.bandstand ? .139 * a.middle
                                            : family(kind, .018 * (1. - a.light), .039,
                                                     .05 + .248 * a.middle, .095 * (1. - a.light));
        const double leanIn = p.style == 0 && p.mute == 0
                                  ? swelling * exp(-age / (.196 + .132 * a.middle)) *
                                        (1. - .69 * ease((p.tongue - .6) / .35))
                                  : 0.;
        // On the close slide the first few centimetres of air leak
        // through the tongue at piano. The rush follows the release,
        // sooner and more abruptly as the player blows harder.
        const double leakTime =
            p.bandstand
                ? (a.shortNote ? .072 : .046) *
                      max(soft, p.style == 6 ? 1.67 - .94 * ease((p.pitch - 57.) / 4.) : 0.) *
                      (1.25 - .84 * a.tongue)
                : 0.;
        const double valveLift = leakTime > .001 ? .21 + .79 * ease(age / (1.84 * leakTime)) : 1.;
        // Emptying a large bore costs the player a burst of air. A
        // low soft note settles back as the lips take over. At forte
        // even a supported tone loses some of its push with time.
        double airCost = 0.;
        if (kind == 3 && p.style == 0 && p.mute == 0) {
            const double low = ease((48. - p.pitch) / 12.);
            const double foot = ease((40. - p.pitch) / 10.);
            const double moment = age / (.16 * response);
            const double overrun = sq(moment * exp(1. - moment));
            airCost = (.064 * low * soft + .119 * foot * (1. - a.middle)) * overrun -
                      .085 * low * soft * ease((age - .19) / .34) -
                      (.044 + .066 * low) * sq(p.breath) * ease((age - .48) / (1.29 * response));
        }
        const double target =
            shut ? 0.0
                 : clamp(p.breath * swell * valveLift *
                             (1.0 + push + movement + support + startPush + airCost - lift - taper -
                              leanIn + singing + 0.0024 * a.vibrato - 0.40 * a.flutter - vent),
                         0.0, 1.12);
        double time = (1.95 - 1.46 * a.tongue) * a.tau;
        if (sustained)
            time *=
                family(kind, 1.0 + 0.47 * ease((68.0 - p.pitch) / 8.0), 1.0 + 0.25 * (1.0 - a.high),
                       1.0 + 0.25 * a.high, 1.0 + 0.20 * sq(p.breath));
        if (a.shortNote) time *= family(kind, 1.58, 1.28, 1.38, 1.35);
        if (p.style == 0 || p.style == 6) {
            if (p.bandstand)
                time *= p.style == 6 ? 1.12 : .98 + .66 * a.middle + .068 * a.light;
            else if (p.mute == 0)
                time *= family(kind, .78 + .18 * a.light, .95 + .06 * a.light, 1.15 + .19 * a.light,
                               1.18 - .34 * a.light);
        }
        if (a.shortNote && p.bandstand) time *= .33 + 1.212 * a.middle;
        if (a.shortNote && !p.bandstand) time *= family(kind, .99, .79, .96, .73);
        if (p.mute == 3) time *= .47;
        if (kind == 3 && sustained) time *= 1. - .32 * ease((40. - p.pitch) / 5.);
        if (kind == 1 && sustained) time *= .93 + .23 * ease((p.pitch - 58.) / 13.);
        if (p.style == 1 && age > 0.16) time = 0.016;
        if (shut) time = a.shortNote ? (kind == 2 ? 0.01 : 0.013) : p.release * 0.23;
        // Integrate travel so changing Release cannot turn the fall
        // around. Support a moving slide with air, then shut it quickly.
        if (shut && a.falling) {
            travel += dt / p.release;
            time = kind == 2 ? p.release / (0.08 + 1.30 * travel * sqrt(travel))
                             : p.release * (travel < 2.9 ? 1.04 : 0.09);
        }
        if (oldHz == 0.) {
            const double seed =
                p.style == 2 || a.falling ? .14 + .44 * a.tongue : .036 + .38 * a.tongue * a.tongue;
            mouth = target * seed;
        }
        mouth += (target - mouth) * (1.0 - exp(-dt / time));
    }

    void tuba(Column& column, const Phrase& p, const Gesture& a, double f) const {
        // On a long, strongly supported note the standing
        // wave can tip into a much brighter register. Keep
        // the first few cycles round while the shock builds.
        const double force = ease((p.breath - .655) / .263);
        const double pulse = ease((f - 63.) / 36.) * ease((159. - f) / 26.);
        const double phase = age / (.43 * response);
        const double crest = ease(phase) * (1. - .63 * ease((phase - 1.8) / 2.));
        const double pedal = ease((78. - f) / 24.);
        const double rim = ease((f - 136.) / 36.) * ease((228. - f) / 42.);
        const double spring = clamp(1. + p.motion * (3.7 * hand + 1.6 * gust), .42, 1.53);
        const double bark = force * spring * (.39 + .64 * crest);
        const double low = ease((130. - f) / 60.);
        const double arrival = exp(-age / (.156 * response));
        column.width *= 1. + .54 * low * arrival + .13 * pedal * a.light;
        // Where the broad rim couples to the third harmonic, the
        // middle octave projects strongly without a piercing edge.
        const double shoulder = ease((f - 123.) / 27.) * ease((216. - f) / 27.);
        column.edge *= 1. + .77 * pedal * a.light + 2.14 * shoulder * a.middle;
        column.ring *= 1. + .84 * shoulder * a.middle;
        column.lip *= 1. - .39 * shoulder * a.middle;
        column.height *= 1. + .27 * pulse * a.middle;
        column.cutoff *= 1. + .31 * a.middle * shoulder;
        column.throat *= 1. + 1.67 * ease((59. - f) / 14.);
        column.neck *= 1. + .13 * p.motion * (hand + 1.87 * gust);
        column.width *= 1. + (.42 * pedal + .48 * rim) * bark;
        column.width *= 1. + (.38 * crest - .26) * force * pulse;
        column.height *= 1. - (.23 * pedal + .29 * rim) * bark;
        column.throat *= 1. - .44 * pedal * bark;
        column.shock += (.76 * pedal + .98 * rim + .27) * bark;
        column.loss *= 1. + .6 * bark;
        column.cutoff *= 1. - .22 * a.middle * pulse;
        column.lip *= max(.08, 1. - .55 * rim * (.99 * a.middle + bark));
    }

    void ring(Column& column, const Phrase& p, const Gesture& a, double f) const {
        const int kind = p.kind;
        const double r = valve.radius;
        const double bloom = a.shoulder * (0.30 - 0.38 * p.breath) * (1.0 + 0.64 * lean);
        const double attack =
            a.accent * (a.shortNote ? ease((1.18 - age / length) / 0.48) : a.shoulder);
        const double bite = family(kind, 0.53 - 0.2 * p.breath, 0.17, -0.04 + 0.06 * p.breath,
                                   0.20 - 0.985 * p.breath);
        const double colour = (r - 0.28) / 0.59 + 0.90 * (p.buzz - 0.5) + bloom +
                              0.17 * a.tongue * a.pulse + bite * attack + 0.14 * p.flutter -
                              0.25 * a.flutter +
                              p.motion * (.51 * gust + .49 * hand + .18 * tremor + .037 * lean);
        const double vowel =
            p.style == 6 ? family(kind, .20 + .026 * a.high, 0., p.bandstand ? 0. : .047, 0.) : 0.;
        const double edge =
            p.bandstand ? lerp(a.falling ? .236 : .188 + a.middle * (a.shortNote ? .284 : .159),
                               .047 + .238 * a.middle, p.flutter)
                        : 0.;
        column.set(kind, p.mute, f, colour + vowel - edge, p.opening, size, p.bandstand);
        // The player's hand and jaw move on different time scales. A
        // small change of load lets one partial bloom as another recedes.
        const double load = clamp(p.motion * (hand + 1.54 * tremor) *
                                      (p.bandstand ? 1.86
                                       : kind == 1 ? 1.53
                                                   : 1.),
                                  -.82, .82);
        column.centre *= 1. + .21 * load;
        column.cutoff *= 1. + .35 * load;
        column.width *= 1. - (kind == 1 || kind == 3 ? .64 : .24) * load;
        column.edge *= 1. + .26 * load;
        // The first waves in the pipe carry more of the lip and little
        // of the steepening from consecutive round trips.
        if (p.mute != 0) return;
        const double entry = exp(-age / .043);
        column.lip +=
            family(kind, 2.9, 8.4, 7.7, 2.1) * sq(p.breath) * (1. - .75 * a.accent) * entry;
        // A soft lip initially lets through the fundamental. When
        // the buzz catches up the upper modes begin to project.
        column.lip += family(kind, 1.7, 19., p.bandstand ? 68. : 5.3, 0.) *
                      (a.shortNote && kind == 2 ? 1. : a.light) * entry;
        const double relaxJaw = a.shortNote ? ease((age / length - .42) / .62) : 0.;
        if (kind == 1 || kind == 3) {
            const double winding = ease(age / .124);
            column.width *= 1. - .35 * relaxJaw;
            column.cutoff *= 1. - .29 * relaxJaw;
            if (kind == 1) {
                column.width *= 1. - .29 * a.light * (1. - winding);
                if (a.shortNote) {
                    const double lift = ease((f - 334.) / 174.) * ease((p.breath - .29) / .51);
                    const double push = 1. - .8 * relaxJaw;
                    column.width *= 1. + (.32 * a.high + .88 * lift) * winding * push;
                    column.shock += 1.64 * lift * winding;
                    column.loss *= 1. + 1.78 * lift;
                    column.lip *= 1. - .47 * a.high * winding;
                }
                column.cutoff *= 1. + .1 * a.light * winding * a.shoulder;
            } else {
                column.width *= 1. + .51 * (a.shortNote ? .09 : 1.) * (1. - winding);
                column.cutoff *= 1. + .14 * (1. - winding);
                if (!a.shortNote) tuba(column, p, a, f);
            }
        }
        // A hard tongue can close the lip completely. The sharp
        // compression carries the high trumpet and the trombone bark.
        if (kind == 0) {
            const double crown = ease((f - 531.) / 134.);
            // A short, high note is often pinched at the release.
            column.width *= 1. - .21 * crown * relaxJaw;
            if (a.shortNote) column.width *= 1. + .17 * a.middle - .11 * (1. - a.light);
            column.lip *= 1. - .43 * crown * ease((r - .31) / .38);
            const double closure =
                attack * ease((f - 345.0) / 485.0) * (0.35 + 0.65 * ease((r - 0.35) / 0.45));
            column.lip *= 1.0 - 0.98 * closure;
            column.loss *= 1.0 + 1.15 * closure;
        } else if (kind == 2) {
            const double low = ease((161. - f) / 71.);
            const double start = p.bandstand ? .91 : .794 - .15 * low;
            const double body = ease((f - 61.) / 46.) * ease((364. - f) / 76.);
            const double bark = attack * ease((p.breath - start) / .185) * ease(age / .076);
            // The widest strokes have a brief, bright leading edge.
            column.width *= 1. + (.32 + .57 * body) * bark;
            column.height *= 1. - .27 * bark;
            if (a.shortNote || p.bandstand) column.width *= 1. - .25 * (1. - ease(age / .079));
            column.height *= 1. + .37 * (1. - low) * relaxJaw;
            if (p.bandstand) {
                column.width *=
                    1. + ((.42 - .58 * low) * ease((p.breath - .68) / .21) - .08) * attack;
                column.cutoff *= 1. - .16 * attack;
            }
            column.loss *= 1.0 + 2.05 * bark;
            column.shock += (.46 + 1.16 * body) * bark;
        }
    }

    void project(const Phrase& p, const Gesture& a, double f, double hz, int frames, double rate) {
        const int kind = p.kind;
        const double r = valve.radius;
        Column column;
        ring(column, p, a, f);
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
        strength = r * (0.15 + 0.85 * r) * (1.0 + 0.12 * p.flutter - 0.69 * a.flutter);
        const double echo = twoPi * family(kind, 0.00073, 0.0019, 0.00158, 0.00255) * size;
        const double handAngle =
            1.3 * lean + 1.7 * r +
            p.motion * (3.2 * hand + 3.7 * tremor + .93 * gust) * family(kind, 1., 1.28, 1., 1.93);
        // The closed tongue damps a returning wave. During a roll much
        // less of the previous cycle makes it back to the bell.
        const double trapped = .6 * (1. - .92 * p.flutter);
        bell.drive(column, f, hz, rate, frames, gain * strength, echo, handAngle, trapped);
        // At low pitches the neighbouring standing wave also shakes the
        // aperture. These faint sidebands stay below the upper guard band.
        const double shake = family(kind, .006, .021, .036, .071) * ease((230.0 - f) / 155.0) *
                             p.motion * (0.32 + 0.68 * r);
        const double irregular = (1.25 * p.motion + 1.11 * p.air) *
                                 family(kind, .98, 1.12, p.bandstand ? 1.7 : 1.05, 1.58);
        const double jitter = wind.transit * (p.mute == 0 ? 1.0 : 0.56) *
                              (irregular * (1.0 + 1.8 * a.pulse + 1.25 * vent) + a.flutter);
        dCoupling = (shake - coupling) / frames;
        dDisorder = (jitter - disorder) / frames;
        const double hiss = family(kind, .18, .073, p.bandstand ? .3 : .145, .213);
        const double flow =
            hiss * strength + 0.50 * mouth * (a.tongue * a.pulse + vent + 0.46 * a.flutter);
        const double rasp = family(kind, 1.39, 1.08, p.bandstand ? 1.87 : 1.14, 2.62);
        const double transient =
            (a.pulse * rasp * (.10 + .1 * a.tongue) + .3 * vent + .075 * a.flutter) * mouth;
        const double leak =
            family(kind, 0.02 + 0.067 * (1.0 - a.high) * ease((0.56 - p.breath) / 0.28), 0.019,
                   p.bandstand ? .043 : .022, 0.04 + 0.044 * ease((194.0 - f) / 97.0));
        const double jet = gain * p.air * (p.mute == 0 ? 1.0 : 1.0 - 0.55 * r);
        wind.drive(rate / f, jet * flow * sqrt(rate / 48000.0), jet * (transient + leak * strength),
                   frames);
    }

    void shape(const Phrase& p, int frames, double rate) {
        if (done) return;
        const double dt = frames / rate;
        age += dt;
        if (!p.held) lifted += dt;
        if (age < 0.0) return;
        // Catch the length when each tongue first moves. A change of
        // pressure in a short note must never reopen a closed stroke.
        if (!active && p.style == 3) length = stroke(p) * response * p.length;
        active = true;
        const int kind = p.kind;

        // The player can finger a silent note or take another breath
        // without changing keys.
        if (p.held && p.style != 3 && p.breath == 0.0 && mouth < 0.00001) age = 0.0;
        Gesture a;
        move(a, p, dt);
        const bool shut =
            (!p.held && lifted >= lag && age > 0.03) || (a.shortNote && age >= length);
        if (shut) closing += dt;
        fill(p, a, dt, shut);

        // A little unsteadiness remains behind the vibrato.
        const double lip = entrance(p, a.tau, a.shortNote);
        const double looseLip =
            (1.76 - 0.8 * a.high) * (1.0 + 0.48 * ease((0.62 - p.breath) / 0.35));
        const double looseness = family(kind, looseLip, 1.52 - .78 * a.high,
                                        p.bandstand ? .76 : .56, 1.18 + 2.12 * (1.0 - a.high)) *
                                 (1.12 - 0.35 * p.breath);
        const double wander = (26.0 * nerves + 83.0 * hand) * p.motion * looseness;
        double bend = -10.0 * sq(min(travel / 2.9, 1.0));
        if (a.falling && kind == 2) {
            const double reach = 0.19 * (1.0 + 0.28 * lean * p.motion);
            const double extraLength = reach * (1.0 - exp(-0.63 * sq(travel)));
            bend = -12.0 * log2(1.0 + extraLength);
        }
        const double hz = clamp(mtof(p.pitch + bend), 8.0, rate * 0.42);
        const double relax = a.falling && kind == 2 ? 45.0 : 130.0;
        const double centsOff =
            detune + lip + wander + slip + a.vibrato + 17.0 * a.flutter - relax * closing;
        const double growth = (2.24 + 3.2 * a.tongue + 1.8 * p.breath) / a.tau;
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
        const double pull = p.flutter * a.growl * a.tongueWave * min(loose * hz, 18.0);
        double f = clamp(hz + valve.offset - pull, 8.0, rate * 0.42);
        if (oldHz > 0.0) f = clamp(f, 0.89 * oldHz, 1.105 * oldHz);
        oldHz = f;
        project(p, a, f, hz, frames, rate);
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
