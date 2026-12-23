// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A player can move to another fingering before the preceding wave dies.
// Normally only one column runs. A third lets the first two die away
// together when a trill interrupts a slow change of fingering.

struct Gesture {
    double mouth = 0.0;
    double vibrato = 0.0;
    double focus = 0.0;
    double air = 0.0;
    double note = 60.0;
    double pan = 0.0;
    double volume = 1.0;
    double motion = 0.0;
    double speed = 0.0;
    double delay = 0.0;
    double keys = 0.0;
};

struct Player {
    Array<Column, 3> tube;
    int live = 0;
    int tailA = 1;
    int tailB = 2;
    bool active = false;
    int family = 0;
    int key = 60;
    bool shortNote = false;
    bool joined = false;
    double velocity = 0.0;
    double untilCut = 0.0;
    double decay = 0.0;
    double attack = 0.0;
    double seedFloor = 0.0;
    double change = 0.0;
    double startBend = 0.0;
    double tongue = 0.0;
    double time = 0.0;
    double phrase = 0.0;
    double sinceCut = -1.0;
    double supply = 0.0;
    double pressure = 0.0;
    double energy = 0.0;
    double tremor = 0.0;
    double depth = 0.0;
    double character = 0.0;
    double support = 0.0;
    double wind = 0.0;
    double jitter = 0.0;
    double attackAir = 0.0;
    double toneDb = 0.0;
    double airDb = 0.0;
    double lowerPulse = 0.0;
    double pitchDepth = 0.0;
    double swell = 0.0;
    double jaw = 0.0;
    double tickSeconds = 0.0;
    double left = 0.0;
    double right = 0.0;
    Random player;
    int tick = 0;
    int span = 0;

    void prepare(double sr) {
        for (Column& t : tube) t.prepare(sr);
        span = max(1, roundToInt(sr / 1200.0));
        tickSeconds = span / sr;
    }

    bool sounding() const { return active || tube[tailA].fade > 0.0 || tube[tailB].fade > 0.0; }

    void retire(double duration) {
        if (!active) return;
        active = false;
        // Several keys can arrive together. A new wave that has yet to
        // speak can simply yield its slot without displacing a sounding one.
        if (time <= 0.0) return;
        tube[live].retire(duration);
        // If another key follows immediately, the still-filling wave
        // may be much quieter than either of the two already in flight.
        // Reuse the slot with the least remaining pressure.
        if (tube[tailB].remaining() < tube[tailA].remaining()) {
            const int spare = tailB;
            tailB = tailA;
            tailA = spare;
        }
        if (tube[live].remaining() >= tube[tailA].remaining()) {
            const int spare = tailA;
            tailA = live;
            live = spare;
        }
        tube[tailB].shorten(duration);
        tube[tailA].shorten(duration);
    }

    void begin(int kind, int midi, double strength, bool join, bool staccato, double contact,
               double length, double link, double variation, int seed) {
        joined = join && active && family == kind && time > 0.0;
        // Follow the played tempo. Let the new fingering speak before
        // moving on, even if the player has set a long, leisurely slur.
        const double held = time - tick * tickSeconds / span;
        change = joined ? min(link, max(0.001, 0.78 * held)) : 0.007;
        retire(change);
        family = kind;
        const int interval = midi - key;
        key = midi;
        velocity = strength;
        shortNote = staccato;
        active = true;
        tick = 0;
        time = 0.0;
        sinceCut = -1.0;
        player.seed(seed);
        if (!joined) {
            // On a quick-speaking double reed the cane is already moving
            // when the tongue comes away. The long bassoon still has to
            // build up, except when a firm short stroke sets it in motion.
            energy = kind == kOboe || (staccato && kind == kBassoon) ? 0.0058 : 0.0012;
            phrase = 0.0;
            supply = -1.0;
            depth = -1.0;
            tremor = player.next() * twoPi;
            support = 0.0;
            wind = 0.0;
            jitter = 0.0;
            jaw = 0.0;
        }
        character = player.bipolar() * variation;
        tube[live].open(family, key, seed + 37813);
        const bool jet = family < kClarinet;
        tongue = clamp(contact + 0.18 * (velocity - 0.65) + 0.07 * character, 0.0, 1.0);
        const double upper = crossing(key, bottomKey(kind) + 3.0, topKey(kind) - 4.0);
        // The air jet has to spread across the mouth before it locks
        // to the edge. The reed starts from a smaller aperture at rest.
        // Preserve its energy when changing fingering within a slur.
        seedFloor = 0.00023;
        if (!joined && !staccato) {
            const double poised = 1.0 - crossing(tongue, 0.65, 1.0);
            double distance = 0.0;
            if (kind == kClarinet) distance = 1.64 + 1.02 * upper + 1.16 * (velocity - 0.56);
            if (kind == kFlute) {
                const double longTube = 1.0 - crossing(key, 64.0, 77.0);
                distance = 1.64 * longTube + 0.65 * (1.0 - velocity) + 0.80 * upper;
            }
            if (kind == kPiccolo) distance = 2.24 - 1.23 * upper;
            const double fraction = exp(-distance * poised);
            energy *= fraction;
            seedFloor *= fraction;
        }
        const Array<double, 5> rise = {0.102, 0.042, 0.137, 0.099, 0.062};
        const Array<double, 5> duration = {0.896, 0.567, 0.828, 1.55, 1.67};
        const Array<double, 5> sustain = {0.55, 0.76, 0.50, 0.62, 0.65};
        const Array<double, 5> pitch = {13.7, 18.5, 7.5, 10.3, 4.55};
        const Array<double, 5> pulse = {0.225, 0.38, 0.10, 0.26, 0.116};
        const Array<double, 5> lip = {5.0, 10.0, -8.0, 4.5, -5.0};
        pitchDepth = pitch[kind];
        swell = pulse[kind];
        startBend = joined ? clamp(-3.5 * interval, -25.0, 25.0) : lip[kind] + 9.0 * character;
        if (staccato && kind == kClarinet) startBend -= 16.0 + 10.0 * (1.0 - upper);
        if (!staccato && !joined && kind == kClarinet) startBend -= 10.0 + 6.0 * upper;
        if (staccato && kind == kFlute) startBend += 17.0;
        // When the tongue lifts the tube can briefly sound both
        // registers. This is strongest on the long cone and much
        // weaker across a slur.
        const Array<double, 5> coupling = {0.046, 0.068, 0.021, 0.022, 0.165};
        const double strokeAir = staccato && kind == kClarinet ? 1.72 : 1.0;
        lowerPulse = 0.0;
        if (tube[live].times > 1.0) {
            const double vent = kind == kBassoon ? crossing(key, 51.0, 59.0) : 1.0;
            lowerPulse = coupling[kind] * vent * (1.0 + 0.75 * character) *
                         (joined ? 0.15 : strokeAir * (0.85 + 0.31 * tongue));
        }
        const double stroke = length * duration[kind] * (0.92 + 0.12 * velocity + 0.05 * character);
        untilCut = 0.010 + sustain[kind] * stroke;
        decay = stroke * (1.02 - sustain[kind]);
        double longRise = rise[kind] * (1.0 - (kind == kBassoon ? 0.08 : 0.52) * upper);
        if (kind == kBassoon) longRise *= 1.0 - 0.28 * crossing(velocity, 0.62, 0.95);
        const double shortRise =
            min(0.27 * stroke, min(jet ? 0.037 : (kind == kClarinet ? 0.043 : 0.055), longRise));
        attack = (shortNote ? shortRise : longRise) * (1.95 - 1.64 * tongue) *
                 (1.32 - 0.55 * velocity + 0.12 * character);
        attack = max(attack, 0.009);
        const Array<double, 5> hiss = {0.36, 0.67, 0.40, 0.93, 0.45};
        attackAir = (joined ? 0.012 : 0.015 + 0.078 * tongue * tongue) * hiss[kind] * strokeAir;
        if (kind == kFlute) {
            toneDb = -3.6 + 3.6 * crossing(key, 60.0, 75.0) - 1.5 * upper;
            airDb = -36.8 + 6.0 * (1.0 - crossing(key, 60.0, 69.0)) - 1.5 * upper;
        } else if (kind == kPiccolo) {
            toneDb = -2.7 - 2.0 * upper;
            airDb = -28.5 - 7.0 * upper;
        } else if (kind == kClarinet) {
            toneDb = -0.3 - 1.4 * upper;
            airDb = (staccato ? -26.0 : -33.0) - 8.0 * crossing(key, 52.0, 67.0);
        } else if (kind == kOboe) {
            toneDb = -1.3 - 1.2 * upper;
            airDb = (staccato ? -37.0 : -39.0) - 3.0 * upper;
        } else {
            toneDb = -0.85 + 0.7 * upper;
            airDb = (staccato ? -30.0 : -34.0) - 12.0 * crossing(key, 37.0, 56.0);
        }
    }

    void lift(double releaseSeconds) {
        if (sinceCut >= 0.0) return;
        if (!shortNote)
            decay = releaseSeconds * (family == kBassoon ? 1.28 : (family == kPiccolo ? 0.7 : 1.0));
        sinceCut = 0.0;
    }

    // Near oscillation threshold the wave gains energy in proportion to
    // its present energy. Finite aperture limits growth. Integrate that
    // logistic law analytically, holding the returning pressure for a tick.
    void excite(double target, double returning) {
        const double dt = tickSeconds;
        if (sinceCut >= 0.0) {
            energy *= exp(-4.605170186 * dt / decay);
            return;
        }
        const double drive = target - 0.14 * returning;
        const double rate = 6.45 / (max(0.39, supply) * attack);
        if (drive > 0.001) {
            const double equilibrium = drive / 0.86;
            const double loss = exp(-rate * drive * dt);
            const double seed = max(energy, seedFloor * target);
            energy = equilibrium * seed / (seed + (equilibrium - seed) * loss);
        } else {
            energy *= exp(-dt / 0.015);
        }
    }

    void control(const Gesture& g) {
        Column& t = tube[live];
        const double dt = tickSeconds;
        time += dt;
        phrase += dt;
        if (shortNote && time >= untilCut) lift(decay);
        const bool cut = sinceCut >= 0.0;
        if (cut) sinceCut += dt;
        // Rib cage, wind and lip move on different time scales. The slow
        // component carries across an entire phrase, including a slur.
        const double drift = player.bipolar();
        const double shake = player.bipolar();
        support += 0.0017 * (player.bipolar() - support);
        wind += 0.005 * (drift - wind);
        jitter += 0.082 * (shake - jitter);
        if (supply < 0.0) supply = g.mouth;
        if (depth < 0.0) depth = g.vibrato;
        supply += 0.045 * (g.mouth - supply);
        depth += 0.045 * (g.vibrato - depth);
        jaw += 0.009 * (player.bipolar() - jaw);
        const double driftScale = family == kPiccolo ? 1.34 : (family == kBassoon ? 0.67 : 1.0);
        const double play = g.motion * driftScale * (15.8 * support + 5.4 * wind + 0.12 * jitter);
        const double displacement = g.motion * (14.5 * jaw + 0.47 * jitter);
        tremor += twoPi * dt * g.speed * (1.0 + 0.056 * character + 0.27 * play);
        if (tremor >= twoPi) tremor -= twoPi;
        const double opening = crossing(phrase, 0.55 * g.delay, 0.12 + g.delay);
        const double shimmer = family == kPiccolo ? 1.2 - 0.37 * crossing(key, 79.0, 93.0) : 1.0;
        const double expression = depth * opening * shimmer * (1.0 + 0.80 * play);
        const double beat = sin(tremor) + 0.10 * sin(2.0 * tremor - 0.7);
        const double shakePitch = expression * pitchDepth * beat;
        const double pulse = expression * swell * (0.68 * beat + 0.65 * cos(tremor));
        const double shape = joined ? 1.0 : 1.0 - exp(-time / (0.018 - 0.014 * tongue));
        const double strength = shortNote || family == kBassoon ? 0.21 : 0.12;
        const double accent =
            joined ? 0.0 : (strength * tongue + (shortNote ? 0.095 : 0.0)) * exp(-time / 0.083);
        const double finish = shortNote ? 0.18 * crossing(time / untilCut, 0.47, 1.0) : 0.0;
        const double airMotion = family == kBassoon ? 0.46 : 0.68;
        const double push =
            clamp(supply * (1.0 + pulse + play * airMotion + accent - finish + 0.023 * character),
                  0.0, 1.18);
        excite(push * shape, t.power);
        const double oscillation = sqrt(energy);
        pressure = oscillation * min(1.0, supply * 12.0);
        const double fall = cut ? (1.0 - exp(-sinceCut * 2.8 / decay)) : 0.0;
        const double settle = family == kClarinet ? 0.076 : 0.033;
        const double approach = joined ? exp(-time / (0.5 * change)) : exp(-time / settle);
        const double slump =
            shortNote && family != kPiccolo ? 3.0 : (family < kClarinet ? 16.0 : 8.0);
        const double scoop = startBend * approach - fall * slump;
        const double loss = clamp(supply - energy, 0.0, 1.0);
        // A brief tongue stroke leaves the single reed less time
        // to open at the junction of the two joints.
        double extra = 0.0;
        if (shortNote) {
            extra = family == kFlute ? 0.19 : 0.02;
            if (family == kClarinet)
                extra = 0.12 * (1.0 - crossing(key, 52.0, 57.0)) + 0.15 * crossing(key, 58.0, 65.0);
        }
        const double lip = clamp(push + extra + 0.15 * (energy - push) - 0.36 * loss, 0.0, 1.0);
        const double wander = family == kFlute ? 3.8 : (family == kBassoon ? 2.8 : 10.5);
        // A quick change in blowing bends the pitch briefly before
        // the embouchure catches up. A single reed bends the other way.
        const double pull = family < kClarinet ? 9.0 : (family == kClarinet ? -5.0 : 4.0);
        const double offset = shakePitch + scoop + 1.4 * character + wander * play +
                              displacement * 0.82 + pull * (g.mouth - supply);
        const double hz = mtof(g.note + offset * 0.01);
        double contact = shortNote ? (family == kFlute ? 0.53 : 0.28) : 0.0;
        if (shortNote && family == kClarinet)
            contact += 1.15 * (velocity - 0.6) + 0.73 * crossing(key, 69.0, 87.0);
        // The first modes of a reed start before the narrower pulses at
        // full excursion. This difference is audible even in the third
        // register where much of the second mode radiates at the bell.
        const double filling = 1.0 - crossing(energy / max(push, 0.03), 0.02, 0.97);
        const double dark = family == kBassoon ? 2.9 : (family < kClarinet ? 0.27 : 1.75);
        const double shade = dark * (cut ? 0.35 * fall : filling) * (shortNote ? 0.58 : 1.0);
        const double color = 3.6 * (g.focus - 0.5) + 0.24 * character + 0.91 * play +
                             0.61 * displacement + contact - shade;
        const double airSlope = family == kOboe ? 14.0 : 7.0;
        const double airGain = dbToGain(airDb + airSlope * (0.6 - lip) + 2.3 * play);
        const double bite = shortNote && family >= kClarinet ? 1.49 : 1.0;
        const double transient = bite * attackAir * (1.0 - exp(-time / 0.003)) * exp(-time / 0.031);
        // Tonguing a short note off closes the aperture. An ordinary
        // release lets the last of the breath escape around the lip.
        const double breath =
            shortNote ? 0.65 * airGain * (1.0 - 0.46 * fall) : 0.65 * airGain + 0.015 * fall;
        const double noise =
            square(2.0 * g.air) * (breath * oscillation + transient * (1.0 - fall));
        const double down = exp(-time / 0.007) * (1.0 - exp(-time / 0.0012));
        const double up = cut ? exp(-sinceCut / 0.010) * (1.0 - exp(-sinceCut / 0.001)) : 0.0;
        const double mechanism =
            g.keys * (0.040 * bite * down + 0.014 * up) * (0.4 + 0.8 * velocity);
        const double slur = joined ? crossing(time / change, 0.0, 0.84) : 1.0;
        const double output = 0.149 * pow(push, 0.70) * dbToGain(toneDb) * g.volume * slur;
        const double angle =
            displacement + 0.52 * play + 0.19 * character + 0.24 * expression * beat;
        if (lowerPulse > 0.0) {
            const double damping = family == kClarinet ? 20.0 : 12.0;
            const double capture = 0.70 + 0.39 * pressure + 1.33 * crossing(time, 0.09, 0.26);
            lowerPulse *= exp(-dt * damping * capture);
            if (lowerPulse < 0.000001) lowerPulse = 0.0;
        }
        t.drive(span, hz, oscillation, lip, color, angle, noise, mechanism, output, g.pan,
                lowerPulse);
        tick = span;
    }

    bool done() const { return sinceCut >= 0.0 && sinceCut > 4.5 * decay + 0.063; }

    void fading(Column& b, double width) {
        if (b.fade <= 0.0) return;
        b.next(width);
        const double weight = ease(b.fade);
        left += weight * b.left;
        right += weight * b.right;
        b.fade -= b.fadeStep;
    }

    void next(double width) {
        left = 0.0;
        right = 0.0;
        if (active) {
            Column& a = tube[live];
            a.next(width);
            left = a.left;
            right = a.right;
            --tick;
        }
        fading(tube[tailA], width);
        fading(tube[tailB], width);
    }
};
