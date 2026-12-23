// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Strata. The two coils listen to one moving string. See docs/specs/strata.md.
#include <supple/script.h>
#include "../../common/script/note_name.h"

double squareOf(double x) { return x * x; }

double smoothStep(double x) {
    double t = clamp(x, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

int openNote(int course) { return 28 + 5 * course; }

double bendingStiffness(int course) {
    if (course == 0) return 0.000159;
    if (course == 1) return 0.000074;
    if (course == 2) return 0.000050;
    return 0.000047;
}

// Distances from the bridge in fractions of the open length.
constexpr double neckCoil = 0.246;
constexpr double bridgeCoil = 0.121;
constexpr double pointSpan = 0.238;

double handPoint(int stroke, double point) {
    return (stroke == 1 ? 0.119 : (stroke == 2 ? 0.038 : 0.058)) + pointSpan * point;
}

double stoppedRatio(double fret) { return exp2(clamp(fret, 0.0, 21.0) / 12.0); }

struct Magnet {
    double neck = 0.0;
    double bridge = 0.0;

    void add(double n, double b, double amount) {
        neck += amount * n;
        bridge += amount * b;
    }
};

// u is displacement times angular frequency. In these coordinates the
// energy is (u^2 + v^2) / 2 at *every* length, including during a slide.
struct Mode {
    double u = 0.0;
    double v = 0.0;
    double n = 1.0;
    double split = 1.0;
    double push = 0.0;
    double tug = 0.0;
    double contact = 0.0;
    double lever = 0.0;
    double nearNeck = 0.0;
    double nearBridge = 0.0;
    double fret = 0.0;
    double deflection = 0.0;
    double neck = 0.0;
    double bridge = 0.0;
    double loss = 0.0;
    double palm = 0.0;
    double angle = 0.0;
    double cosBase = 1.0;
    double sinBase = 0.0;
    double re = 1.0;
    double im = 0.0;

    void length(double ratio, double rigidity, double hz, double dt, double worn) {
        double order = n * sqrt(1.0 + rigidity * ratio * ratio * (n * n - 1.0)) * split;
        double f = order * hz;
        double k = f * 0.001;
        // Bending and winding losses, with a lossy patch near a neck mode.
        double sink = 3.8 / (1.0 + squareOf((f - 111.0) / 21.0));
        double winding = 1.66 / (1.0 + squareOf((k - 1.31) / 0.84));
        double fall = 2.17 + sink + winding + (4.5 + worn * 11.6) * k + 1.57 * k * k;
        if (split != 1.0) fall *= 0.79;
        loss = fall * dt * 0.11512925;
        // A broad strip near the bridge damps modes in proportion to their
        // local kinetic energy. Even a node has some motion under the strip.
        palm = dt * (5.0 + 17.0 * squareOf(sin(0.151 * ratio * n)) + 7.0 * k);
        lever = contact / order;
        double coverage = 1.0 / (1.0 + squareOf(0.019 * n * ratio));
        nearNeck = coverage * sin(pi * neckCoil * ratio * n);
        nearBridge = coverage * sin(pi * bridgeCoil * ratio * n);
        angle = twoPi * f * dt;
        cosBase = cos(angle);
        sinBase = sin(angle);
    }

    void tune(double bend, double damping, double stopped) {
        // A wheel bend can move a mode out of the pickup bandwidth. Fade
        // it out at both sensors and at the contact before it can fold.
        double visible = 1.0 - smoothStep((angle * bend / twoPi - 0.30) / 0.13);
        neck = visible * nearNeck;
        bridge = visible * nearBridge;
        fret = visible * contact;
        deflection = visible * lever;
        double d = angle * (bend - 1.0);
        double radius = 1.0 / (1.0 + loss + palm * damping + stopped);
        if (abs(d) < 0.10) {
            double a = d * d;
            double c = 1.0 - a * (0.5 - a / 24.0);
            double s = d * (1.0 - a * (1.0 / 6.0 - a / 120.0));
            re = radius * (cosBase * c - sinBase * s);
            im = radius * (sinBase * c + cosBase * s);
        } else {
            re = radius * cos(angle * bend);
            im = radius * sin(angle * bend);
        }
    }
};

struct Stroke {
    int kind = 0;
    int key = 0;
    int course = 0;
    double speed = 0.0;
    double point = 0.0;
    double mute = 0.0;
    double metal = 0.0;
    double wear = 0.0;
    double variation = 0.0;
    double drift = 0.0;
    int count = 0;
};

// The fingertip sticks and slips on the winding. Pressure feeds energy
// back into the contact, bounded by the grip of the skin.
struct Scrape {
    double x = 0.0;
    double v = 0.0;

    void clear() {
        x = 0.0;
        v = 0.0;
    }

    double ring(double omega, double input, double grip, double damping) {
        double pull = grip * v / sqrt(1.0 + v * v);
        // Solve at the midpoint so even the fastest contact stays
        // damped as its frequency moves at a low session rate.
        double half = 0.5 * omega;
        double mean = (v + half * (input + pull - x)) / (1.0 + half * (damping + half));
        x += omega * mean;
        v = 2.0 * mean - v;
        return x;
    }
};

struct Wire {
    Array<Mode, 60> modes;
    Random grain;
    Random skin;
    Stroke hand;
    int used = 0;
    bool live = false;
    bool held = false;
    bool damping = false;
    double dt = 0.0;
    double pitch = 0.0;
    double from = 0.0;
    double move = 1.0;
    double travel = 0.0;
    bool sliding = false;
    int crossed = 0;
    double age = 0.0;
    double bend = 0.0;
    double stretch = 0.0;
    double settle = 0.0;
    double vibrato = 0.0;
    double wobble = 0.0;
    double previousBend = 0.0;
    double previousMute = -1.0;
    double previousStop = -1.0;
    double playingMute = 0.0;
    double envelope = 1.0;
    double volume = 1.0;
    double pan = 0.0;
    double volumeTarget = 1.0;
    double panTarget = 0.0;
    double close = 1.0;
    double force = 0.0;
    double limit = 0.0;
    double inverseMass = 0.0;
    double rub = 0.0;
    double knock = 0.0;
    double pressureTime = 0.0;
    double fingerNeck = 0.0;
    double fingerBridge = 0.0;
    double moveNoise = 0.0;
    double peak = 0.0;
    double scuff = 0.0;
    double glint = 0.0;
    double gritMix = 0.0;
    double gesture = 1.0;
    double slideForce = 0.0;
    double slideTouch = 0.0;
    double slideLoad = 0.0;
    double friction = 0.0;
    Scrape padMode, ridge, rasp, heel;
    double flatHand = 0.0;
    double velocityNoise = 0.0;
    double noise = 0.0;
    double lastGrain = 0.0;
    int clock = 0;

    void excite(Mode& m, int order, bool other, double point, double strength, double colour,
                double stiffness, double ratio, double f0) {
        double n = order;
        m.n = n;
        // The other transverse direction couples back through the bridge.
        // Its slightly different end correction lets the low partials beat.
        double direction = order % 3 == 0 ? -1.0 : 1.0;
        double spread = 0.00132 + 0.00062 * sin(2.18 * n + 0.91 * hand.course);
        m.split = other ? 1.0 + direction * spread : 1.0;
        double k = f0 * n / colour;
        double blur = 1.0 / sqrt(1.0 + k * k);
        double edge = 1.0 / sqrt(1.0 + squareOf(n * ratio * (hand.kind == 1 ? 0.061 : 0.019)));
        double softness = hand.kind == 1 ? 0.30 : 0.057;
        double taper = blur * edge / (1.0 + softness * k * k);
        double place = point + (other ? 0.011 : 0.0);
        // A triangular displacement and a shorter impulse as the skin lets
        // go. Their zeroes lie a few millimetres apart.
        double spatial = sin(pi * n * place) / (n * sin(pi * place));
        double contact = sin(pi * n * (place + 0.007));
        double attack = hand.kind == 2 ? 0.108 : (hand.kind == 1 ? 0.025 : 0.055);
        double speed = hand.speed;
        double phase = other ? 0.64 + 1.4 * sin(n * 1.86 + 4.0 * place) : 0.0;
        double texture = gritMix * grain.bipolar() + hand.variation * skin.bipolar();
        phase += 0.43 * texture * min(1.0, n * 0.12);
        double bite = hand.kind == 1 ? 0.27 : 0.51 + 0.13 * hand.course;
        double sparkle = 1.0 + bite * speed * speed * smoothStep((f0 * n - 215.0) / 320.0);
        double cross = n == 1.0 ? 0.17 : 0.39 + 0.14 * sin(n * 1.3 - hand.course);
        double level = strength * taper * sparkle * (other ? cross : (n == 1.0 ? 0.95 : 0.84));
        double snap = attack * speed * (0.2 + speed);
        // At the top of the board the fingertip spans more of the
        // remaining length and the fundamental carries a larger share.
        level *= 1.0 + smoothStep((ratio - 1.5) / 1.5) * (n <= 2.0 ? 0.15 : -0.14);
        m.u = level * spatial * cos(phase);
        m.v = level * (spatial * sin(phase) - snap * contact);
        m.contact = other ? 0.0 : sin(pi * 0.893 * n) / (1.0 + squareOf(n * 0.018));
        inverseMass += m.contact * m.contact;
        m.length(ratio, stiffness, f0, dt, hand.wear);
    }

    void start(const Stroke& touch, double step) {
        hand = touch;
        dt = step;
        live = true;
        held = true;
        damping = false;
        pitch = hand.key;
        from = pitch;
        move = 1.0;
        travel = 0.0;
        sliding = false;
        crossed = hand.key;
        age = 0.0;
        clock = 0;
        volume = 1.0;
        volumeTarget = 1.0;
        pan = 0.0;
        panTarget = 0.0;
        envelope = 1.0;
        close = 1.0;
        playingMute = hand.mute;
        bend = 0.0;
        wobble = 0.0;
        vibrato = 0.0;
        noise = 0.0;
        lastGrain = 0.0;
        previousBend = 0.0;
        previousMute = -1.0;
        grain.seed(57121 + 197 * hand.key);
        skin.seed(46163 + 79 * hand.count);
        gritMix = sqrt(1.0 - hand.variation * hand.variation);
        gesture = 1.0;
        slideForce = 0.0;
        slideTouch = 0.0;
        slideLoad = 0.0;
        friction = 0.0;
        padMode.clear();
        ridge.clear();
        rasp.clear();
        heel.clear();
        flatHand = smoothStep((hand.mute - 0.78) / 0.22);
        double speed = hand.speed;
        double hardness = speed * speed;
        bool thumb = hand.kind == 1;
        bool pick = hand.kind == 2;
        // Tension is greatest at let-go. A hard stroke both stretches
        // the string and shortens it briefly against the next fret.
        stretch = (thumb ? 9.0 : 17.0) * hardness * hardness;
        settle = (thumb ? 9.7 : 4.2) * hardness;
        double fret = pitch - openNote(hand.course);
        double ratio = stoppedRatio(fret);
        double f0 = mtof(pitch);
        double point = clamp(hand.point * ratio, 0.032, 0.79);
        // The right hand follows a high stopped note towards the bridge.
        hand.point = point / ratio;
        double angle = 0.86 + 0.14 * sin(pi * point);
        double high = smoothStep((fret - 3.0) / 10.0);
        double heavy = max(0.0, 1.0 - 0.5 * hand.course);
        double weight = 1.08 - 0.053 * hand.course;
        if (hand.course == 1) weight *= 0.90;
        if (hand.course == 2) weight *= 0.79;
        // The pad of the thumb takes up slack with very little effort.
        // Alternating fingers have more travel as the hand digs in.
        double pad = 1.0 - smoothStep((speed - 0.21) / 0.40);
        double pull = 0.72 + 0.34 * smoothStep((speed - 0.20) / 0.38) -
                      0.13 * smoothStep((speed - 0.61) / 0.24);
        double draw = thumb ? 0.262 * speed * (1.01 + 0.62 * pad)
                            : 0.415 * speed * (0.50 + 0.50 * speed) * pull;
        // Up the board the shorter speaking length loads the finger
        // sooner, narrowing the dynamic range of a finger stroke.
        draw *= 1.0 + (0.46 + (thumb ? 0.17 * hardness : 0.67 * (0.65 - speed))) * high;
        force = draw * weight * angle * (1.0 + 0.15 * hand.mute);
        // The pickup already hears the string moving as the finger loads
        // it. The two coils can be on opposite sides of the finger.
        peak = 0.0;
        pressureTime = (pick ? 0.0064 : 0.016) / (0.75 + 1.36 * hardness);
        if (thumb) pressureTime = 0.0089 - 0.0018 * hardness;
        pressureTime /= 1.0 + 0.006 * max(0, hand.key - 33);
        if (!thumb) pressureTime *= 1.0 - 0.34 * smoothStep((speed - 0.47) / 0.48);
        double push =
            thumb ? 0.31 + 0.71 * hardness + 0.32 * pad : 0.57 + 1.93 * hardness * hardness;
        if (pick) push *= 0.58;
        double sweep = force * push / (4.0 * clamp(f0, 39.0, 70.0) * pressureTime);
        if (!pick) sweep *= 1.0 + squareOf(hardness) * (0.03 + 0.21 * hand.course);
        if (thumb) sweep *= 1.0 + 0.45 * smoothStep(fret) * hardness;
        sweep *= 1.0 + 0.24 * heavy;
        sweep *= 0.5 * pi * pi / sin(pi * point);
        double xn = neckCoil * ratio;
        double xb = bridgeCoil * ratio;
        fingerNeck = sweep * (min(point, xn) - point * xn + 0.03 * hand.course);
        fingerBridge = sweep * (min(point, xb) - point * xb);
        moveNoise = 0.0;
        scuff = 0.0;
        velocityNoise = 0.0;
        double nail = smoothStep((speed - 0.67) / 0.26);
        glint = hand.metal * force *
                (thumb ? 0.022 + 0.121 * nail : 1.05 * hardness * hardness + (pick ? 0.22 : 0.036));
        double colour =
            thumb ? 505.0 + 290.0 * hardness + 597.0 * nail : 1090.0 + 2880.0 * hardness;
        if (pick) colour *= 1.6;
        // The finger sinks further into the string away from the saddle.
        // The wider contact takes the edge off a neck-side stroke.
        double reach = thumb ? 0.34 * (0.23 - hand.point) : 2.9 * (0.165 - hand.point);
        colour *= (1.30 - hand.wear) * (1.0 + 0.17 * hand.course) * (1.0 + reach);
        colour *= 1.0 - 0.16 * heavy * hardness * (1.0 - 0.75 * smoothStep(fret));
        colour *= 1.0 - 0.13 * high * (thumb ? 1.0 - 1.5 * nail : nail);
        double rigidity = bendingStiffness(hand.course);
        inverseMass = 0.0;
        used = 0;
        int count = clamp(floorToInt(min(6800.0, 0.39 / dt) / f0), 1, 48);
        for (int j = 1; j <= count; ++j) {
            excite(modes[used], j, false, point, force, colour, rigidity, ratio, f0);
            ++used;
            if (j <= 10 || j == 12 || j == 13) {
                excite(modes[used], j, true, point, force, colour, rigidity, ratio, f0);
                ++used;
            }
        }
        // The fret plane is in units of velocity / fundamental angular
        // frequency. Hard strokes touch it. Soft strokes usually clear it.
        // Thumb strokes across a stopped string put more motion into
        // the fret plane, especially on the thin strings.
        double drop = 0.049 + 0.018 * hand.course + nail * 0.014;
        double clearance = thumb ? 0.89 * (0.199 - smoothStep(fret) * drop) : 0.171;
        if (hand.course == 2) clearance *= 0.91 - 0.15 * smoothStep(fret);
        limit = clearance * (1.43 - 1.07 * hand.metal) * (1.0 + 0.14 * (ratio - 1.0));
        rub = hand.metal * force * (pick ? 0.12 : (thumb ? 0.012 : 0.023 + 0.114 * hardness));
        knock = hand.metal * force * (thumb ? 0.027 : 0.11 + 1.68 * hardness * hardness);
    }

    void join(int key, double speed, double seconds, bool glide) {
        bool hammer = key > pitch;
        from = pitch;
        crossed = roundToInt(from);
        hand.key = key;
        move = 0.0;
        sliding = glide;
        travel = 1.0 / max(0.004, seconds);
        clock = 0;
        if (glide) {
            // A hard shift can speak even on a dead string. The landing
            // velocity sets the finger pressure independently of the pull.
            slideTouch = speed * speed;
            slideLoad = hand.metal * (0.40 * force * sqrt(speed) + 0.20 * slideTouch) *
                        (1.0 + 0.28 * playingMute);
        }
        double attack = speed * (hammer ? 0.68 : 0.52);
        stretch = min(36.0, stretch + 4.0 * speed);
        double kick = (glide ? 0.06 : attack) * hand.metal;
        knock = min(0.51, knock + 0.32 * kick);
        rub = min(0.12, rub + 0.04 * kick);
        gesture = glide ? 1.0 : 0.0;
        // A stopped note retains the previous string motion. A hammer adds
        // a downward pulse near the fret, a pull-off catches it sideways.
        if (!glide) {
            int j = 0;
            for (Mode& m : modes) {
                if (j == used) break;
                ++j;
                double energy = 1.0 / (1.0 + squareOf(m.n * 0.14));
                double lift = sin(pi * m.n * (hammer ? 0.89 : 0.82));
                m.tug = hammer ? 0.0 : attack * lift * energy / m.n;
                m.push = -(hammer ? 0.16 : 0.018) * attack * lift * energy;
            }
        }
    }

    void hammerPulse() {
        // Integrate the contact over a millisecond. A pull or a hammer
        // changes the velocity continuously, even in the direct signal.
        double next = min(1.0, gesture + dt * 960.0);
        double amount = smoothStep(next) - smoothStep(gesture);
        gesture = next;
        int j = 0;
        for (Mode& m : modes) {
            if (j == used) break;
            ++j;
            double keep = 1.0 - amount * (0.19 - 0.13 / (1.0 + squareOf(m.n * 0.14)));
            m.u = keep * m.u + amount * m.tug;
            m.v = keep * m.v + amount * m.push;
        }
    }

    void release(double seconds, bool shortStop) {
        if (!live) return;
        if (held && !shortStop) {
            double lift = hand.metal * min(force, peak) * exp(-0.5 * age);
            double finger = hand.key == openNote(hand.course) ? 0.38 : 1.0;
            rub += 0.066 * finger * lift;
            knock += 0.52 * finger * lift;
            stretch -= 9.0 * finger;
        }
        held = false;
        if (shortStop && age == 0.0) live = false;
        damping = shortStop;
        close = exp(-6.908 * dt / seconds);
    }

    // A sparse control clock follows each string. A moving fret needs a
    // shorter interval than the gentle change of tension of a held note.
    void retune(double wheel, double pressure, double depth, double palmMute) {
        bool moving = move < 1.0;
        int span = moving ? 5 : 24;
        clock = span;
        double elapsed = span * dt;
        slideForce = 0.0;
        if (moving) {
            double before = lerp(from, hand.key, smoothStep(move));
            move = min(1.0, move + elapsed * travel);
            double t = lerp(from, hand.key, smoothStep(move));
            // The pitch dwells at each crown. The hand keeps moving, so
            // take the speed from its path before snapping the pitch.
            pitch = sliding ? t - 0.119 * sin(twoPi * t) : t;
            if (move == 1.0) pitch = hand.key;
            if (sliding) {
                double speed =
                    abs(t - before) / (elapsed * stoppedRatio(t - openNote(hand.course)));
                slideForce = speed / (speed + 33.0);
            }
            int next = roundToInt(pitch);
            if (next != crossed && sliding) {
                rub = min(0.12, rub + 0.041 * slideLoad);
                knock = min(0.35, knock + 0.48 * slideLoad);
                stretch = min(18.0, stretch + 1.6);
            }
            crossed = next;
        }
        bend += (wheel - bend) * (age == 0.0 ? 1.0 : min(1.0, elapsed * 235.0));
        playingMute += (palmMute - playingMute) * min(1.0, elapsed * 78.0);
        wobble += (depth - wobble) * min(1.0, elapsed * 40.0);
        vibrato += elapsed * 5.24;
        if (vibrato > 1.0) vibrato -= 1.0;
        double centsUp = stretch + settle + hand.drift + 6.0 * pressure;
        if (wobble > 0.0001) centsUp += 31.0 * wobble * sin(twoPi * vibrato);
        double multiplier = exp2(bend / 12.0 + centsUp / 1200.0);
        stretch *= exp(-elapsed * 28.0);
        settle *= exp(-elapsed * 3.7);
        // A light touch damps at the edge of the palm. With the palm
        // flat, a brief squeeze takes the edge off and a broad contact
        // stops even the modes which have a node under the finger.
        double flat = smoothStep((playingMute - 0.78) / 0.22);
        double muteLoss = squareOf(playingMute) * min(1.0, 0.19 + age * 17.0);
        double stopped = flat * muteLoss;
        double load = muteLoss + stopped * (0.02 + 2.6 * exp(-age * 37.0));
        if (!moving && abs(multiplier - previousBend) < 0.000002 &&
            abs(load - previousMute) < 0.00001 && abs(stopped - previousStop) < 0.00001)
            return;
        previousBend = multiplier;
        previousMute = load;
        previousStop = stopped;
        double ratio = stoppedRatio(pitch - openNote(hand.course));
        double f0 = mtof(pitch);
        double stiffness = bendingStiffness(hand.course);
        int j = 0;
        for (Mode& m : modes) {
            if (j == used) break;
            ++j;
            if (moving) m.length(ratio, stiffness, f0, dt, hand.wear);
            m.tune(multiplier, load, stopped * dt * 35.2);
        }
    }

    void freeMotion(Magnet& signal) {
        double plane = 0.0;
        double velocity = 0.0;
        double n = 0.0;
        double b = 0.0;
        int j = 0;
        for (Mode& m : modes) {
            if (j == used) break;
            ++j;
            double v = m.v;
            double u = m.u;
            m.u = m.re * u + m.im * v;
            m.v = m.re * v - m.im * u;
            plane += m.deflection * m.u;
            velocity += m.fret * m.v;
            n += m.neck * m.v;
            b += m.bridge * m.v;
        }
        // Project the approaching velocity onto the fret normal and
        // reflect *only* that component. Restitution never exceeds unity.
        if (plane < -limit && velocity < 0.0 && hand.metal > 0.0) {
            double hit = min(1.0, (-limit - plane) * 190.0);
            double impulse = -(1.0 + 0.72 * hand.metal) * hit * velocity / max(1.0, inverseMass);
            for (int i = 0; i < used; ++i) modes[i].v += impulse * modes[i].fret;
            rub = min(0.11, rub + hand.metal * impulse * 0.052);
        }
        signal.neck = n;
        signal.bridge = b;
    }

    void tick(Magnet& left, Magnet& right) {
        Magnet signal;
        double surface = 1.0;
        if (age < pressureTime) {
            // The broad thumb pad rolls into the string before the nail
            // catches the winding. A finger moves it from the first touch.
            bool thumb = hand.kind == 1;
            double t = age / pressureTime;
            if (thumb) surface = 0.1 + 0.9 * smoothStep(t);
            double rise = sin(pi * (thumb ? t * t : t));
            signal.neck = fingerNeck * rise;
            signal.bridge = fingerBridge * rise;
            if (age + dt >= pressureTime) {
                double edge = smoothStep((hand.speed - 0.63) / 0.33);
                double hit =
                    hand.metal * force * (thumb ? 0.135 + 0.60 * edge : 0.60 + 0.45 * edge);
                knock += hit;
                rub += 0.08 * hit;
                if (thumb) glint += 0.40 * edge * hand.metal * force;
                heel.v = 2.18 * force * flatHand;
            }
        } else {
            if (gesture < 1.0) hammerPulse();
            freeMotion(signal);
            // With a flat hand the heel takes some of the blow. It
            // rebounds below the note as the string dies under it.
            if (flatHand > 0.0 && age < 0.75) {
                double omega = twoPi * dt * (44.0 + 3.2 * hand.course);
                double returnStroke = heel.ring(omega, 0.0, 0.0, 0.197);
                signal.neck += returnStroke;
                signal.bridge += 0.47 * returnStroke;
            }
        }
        double grit = gritMix * grain.bipolar() + hand.variation * skin.bipolar();
        noise += min(1.0, dt * 5300.0) * (grit - noise);
        moveNoise += dt * 3700.0 * (noise - moveNoise);
        double swipe = (grit - lastGrain) * rub + knock * (noise - moveNoise) * 0.48;
        // The finger slides across the winding for only a few ridges.
        // Pulse spacing follows the local finger speed.
        if (glint > 0.00001) {
            velocityNoise += dt * 2700.0 * (grit - velocityNoise);
            double travelSpeed = 1.0 / (1.0 + 42.0 * age);
            scuff += dt * (660.0 + 970.0 * hand.speed) * (1.0 + 0.95 * velocityNoise) * travelSpeed;
            if (scuff >= 1.0) scuff -= 1.0;
            swipe += glint * (0.48 * sin(twoPi * scuff) + 0.59 * noise + 0.11 * grit);
            if (age > pressureTime) glint *= 1.0 - dt * (105.0 - 55.0 * flatHand);
        }
        // The pad barely follows the ridges. The shallow skin at the edge
        // of the contact responds more quickly. Both excite the pickups.
        if (slideForce > 0.0 || friction > 0.0001) {
            friction += dt * 138.0 * (slideForce - friction);
            double omega = twoPi * dt * (780.0 + 588.0 * friction + 82.0 * hand.course);
            double grip = friction * hand.metal * slideTouch;
            double body = padMode.ring(0.54 * omega, grit, 0.26 * grip, 0.098);
            double scrape = ridge.ring(omega, grit, 0.25 * grip, 0.077);
            double high = rasp.ring(1.51 * omega, grit, 0.20 * grip, 0.16);
            swipe += 0.11 * friction * slideLoad *
                     (1.19 * body + 0.77 * scrape + 1.62 * high + 1.10 * moveNoise);
        }
        lastGrain = grit;
        rub *= 1.0 - dt * 120.0;
        knock *= 1.0 - dt * 204.0;
        swipe *= surface;
        double n = signal.neck + swipe * 0.92;
        double b = signal.bridge + swipe;
        peak = max(peak * (1.0 - dt * 26.0), max(abs(n), abs(b)));
        volume += (volumeTarget - volume) * (dt * 220.0);
        pan += (panTarget - pan) * (dt * 220.0);
        double amount = envelope * volume * min(1.0, age * 1500.0);
        left.add(n, b, amount * min(1.0, 1.0 - pan));
        right.add(n, b, amount * min(1.0, 1.0 + pan));
        age += dt;
        --clock;
        if (!held) {
            envelope *= close;
            if (envelope < 0.00008) live = false;
        }
    }
};

// The modes need only cover the pickup bandwidth. Interpolate the
// pickup voltages before the two nonlinear paths at the session rate.
struct Cable {
    double a = 0.0;
    double b = 0.0;
    double c = 0.0;
    double d = 0.0;

    void push(double sample) {
        a = b;
        b = c;
        c = d;
        d = sample;
    }

    double read(double t) const {
        return b +
               0.5 * t *
                   (c - a + t * (2.0 * a - 5.0 * b + 4.0 * c - d + t * (3.0 * (b - c) + d - a)));
    }
};

// Mean slope of sqrt(1 + x^2), evaluated without subtraction. This
// gives a rounded transfer curve even across a large single-sample step.
struct Valve {
    double x = 0.0;
    double base = 1.0;

    double run(double y) {
        double now = sqrt(1.0 + y * y);
        double z = (x + y) / (base + now);
        x = y;
        base = now;
        return z;
    }
};

double protect(double x) {
    if (abs(x) < 0.74) return x;
    double over = (abs(x) - 0.74) / 0.25;
    return sign(x) * (0.74 + 0.25 * over / sqrt(1.0 + over * over));
}

struct Rig {
    Cable neck;
    Cable bridge;
    Biquad neckLow, bridgeLow, presence, nose, edge, hollow, bark, top, cone, dc, brightNeck, focus;
    Biquad directNeck, directBridge, directRoll, treble, bass, warmth;
    OnePole mass, wire, thin;
    Valve clean, dirt;
    DelayLine cabinet;
    double spacing = 0.0;
    double idle = 0.0;
    double low = 0.0;
    double high = 0.0;

    void setup(double rate) {
        neckLow.highpass(69.0, 0.86);
        mass.setCutoff(328.0);
        wire.setCutoff(2500.0);
        warmth.peak(361.0, 1.52, 1.89);
        bridgeLow.highpass(119.0, 0.56);
        thin.setCutoff(31.0);
        presence.peak(135.0, 1.7, 6.5);
        nose.peak(354.0, 0.72, 4.5);
        edge.peak(539.0, 5.7, 10.6);
        hollow.peak(654.0, 4.0, -3.2);
        bark.peak(923.0, 2.4, 9.1);
        brightNeck.highShelf(1070.0, 0.69, 7.6);
        focus.peak(1155.0, 4.0, 3.2);
        top.highShelf(2070.0, 0.74, 9.8);
        cone.lowpass(min(4070.0, rate * 0.43), 1.03);
        dc.highpass(24.0, 0.63);
        directNeck.highpass(32.0, 0.76);
        directBridge.highpass(39.0, 0.73);
        directRoll.lowpass(min(4500.0, rate * 0.42), 0.79);
        treble.lowpass(1720.0, 0.77);
        bass.lowpass(380.0, 0.89);
        spacing = 0.000255 * rate;
        cabinet.prepare(ceilToInt(spacing) + 3);
        dirt.run(0.105);
        idle = dirt.run(0.105);
    }

    void push(const Magnet& sample) {
        neck.push(sample.neck);
        bridge.push(sample.bridge);
    }

    double run(double t, double blend, double colour, double amp, double heat, double split) {
        double n = neck.read(t);
        double b = bridge.read(t);
        double dryN = directNeck.process(n);
        double dryB = directBridge.process(b);
        double neckVolts = brightNeck.process(wire.lowpass(mass.lowpass(neckLow.process(n))));
        neckVolts = warmth.process(neckVolts);
        double bridgeVolts = nose.process(presence.process(thin.highpass(bridgeLow.process(b))));
        double rounded = clean.run(1.36 * heat * neckVolts) * 0.92;
        double bright = bark.process(hollow.process(edge.process(bridgeVolts)));
        double fuzz = dirt.run(7.4 * heat * bright + 0.105) - idle;
        cabinet.push(cone.process(top.process(focus.process(fuzz * 0.210))));
        double neckGain = (1.0 - blend) * (1.0 + split);
        double bridgeGain = blend * (1.0 - split);
        double trim = 1.0 / sqrt(heat);
        double wet = trim * (neckGain * rounded + bridgeGain * cabinet.read(spacing));
        double dry = directRoll.process(0.88 * (neckGain * dryN + bridgeGain * dryB));
        low = neckGain * lerp(dryN, trim * rounded, amp);
        high = bridgeGain * lerp(dryB, trim * cabinet.read(spacing), amp);
        double full = lerp(dry, wet, amp);
        double body = treble.process(full);
        double dark = bass.process(full);
        double x =
            colour < 0.5 ? lerp(dark, body, colour * 2.0) : lerp(body, full, colour * 2.0 - 1.0);
        return dc.process(x);
    }
};

// The board uses the pickup and plucking distances from the model. Its
// taper only changes the separation of the strings on screen.
constexpr double scaleLength = 800.0;
constexpr double saddleX = 866.0;
constexpr double centreY = 193.0;
constexpr double pluckTravel = scaleLength * pointSpan;

double crownX(double fret) { return saddleX - scaleLength / stoppedRatio(fret); }

double stopX(double fret) {
    if (fret < 1.0) return lerp(44.0, (crownX(0.0) + crownX(1.0)) * 0.5, max(fret, 0.0));
    return (crownX(fret) + crownX(fret - 1.0)) * 0.5;
}

double spacingAt(double x) { return 21.6 + 0.016 * x; }

double stringY(double x, int c) { return centreY + (1.5 - c) * spacingAt(x); }

void screw(Canvas& g, double x, double y, double r) {
    g.fillStyle(0x48382d);
    g.fillCircle(x, y + 0.8, r + 0.5);
    g.linearGradient(x - r, y - r, x + 0.6 * r, y + r, 0xfff9ea, 0x5f6c67);
    g.fillCircle(x, y, r);
    g.setStroke(0x493c2f, 1.2);
    g.strokeLine(x - r * 0.60, y + r * 0.35, x + r * 0.60, y - r * 0.35);
}

void bezel(Canvas& g, double x, double y, double w, double h, double r) {
    g.fillStyle(0x2b211e);
    g.fillRoundRect(x - 1.5, y + 1.0, w + 3.0, h + 3.0, r + 1.5);
    g.linearGradient(x, y, x + w, y + h * 0.55, 0xf7e7cc, 0x636e70);
    g.fillRoundRect(x, y, w, h, r);
    g.setStroke(0xf3f2dc, 1.3);
    g.strokeRoundRect(x + 1.3, y + 1.0, w - 2.6, h - 3.0, r - 1.0);
    g.linearGradient(x, y, x - w * 0.85, y + h * 0.1, 0xb4c0bb, 0x515a5a);
    g.fillRoundRect(x + 3.0, y + 2.5, w - 6.0, h - 6.5, r - 2.5);
    g.setStroke(0x525958, 1.1);
    g.strokeLine(x + r, y + h - 3.6, x + w - r, y + h - 3.6);
    g.setStroke(0xfffff6, 1.1);
    g.strokeLine(x + r, y + 3.1, x + w - r, y + 3.1);
}

void coil(Canvas& g, double x, bool black) {
    double w = black ? 68.0 : 44.0;
    double y = black ? 113.0 : 118.0;
    double h = (centreY - y) * 2.0;
    bezel(g, x - w * 0.5, y, w, h, 8.0);
    if (black) {
        g.fillStyle(0x141b1d);
        g.fillRoundRect(x - 27.0, y + 5.5, 54.0, h - 11.0, 7.0);
        g.linearGradient(x - 20.0, y, x + 22.0, y + h, 0x45443e, 0x151714);
        g.fillRoundRect(x - 21.0, y + 12.0, 42.0, h - 24.0, 10.0);
        g.setStroke(0x65665a, 1.0);
        g.strokeRoundRect(x - 21.0, y + 12.0, 42.0, h - 24.0, 10.0);
        for (int i = 0; i < 4; ++i) {
            double cy = stringY(x, i);
            g.fillStyle(0x151817);
            g.fillCircle(x, cy + 1.0, 9.0);
            g.radialGradient(x - 2.5, cy - 4.0, 1.0, 10.0, 0xe0ddcd, 0x736d61);
            g.fillCircle(x, cy, 8.5);
        }
    } else {
        g.fillStyle(0x252827);
        g.fillRoundRect(x - 16.0, y + 11.0, 32.0, h - 22.0, 7.0);
        g.linearGradient(x - 12.0, y, x + 9.0, y, 0xe5e3d6, 0x717b7b);
        g.fillRoundRect(x - 10.5, y + 13.5, 21.0, h - 27.0, 4.0);
        for (int i = 0; i < 4; ++i) screw(g, x, stringY(x, i), 6.0);
    }
    screw(g, x, y + 6.5, 3.0);
    screw(g, x, y + h - 7.0, 3.0);
}

void tailpiece(Canvas& g) {
    bezel(g, 832.0, 120.0, 100.0, 146.0, 17.0);
    g.setStroke(0xebe6d1, 1.7);
    g.strokeLine(928.0, 138.0, 928.0, 251.0);
    g.fillStyle(0x423e36);
    g.fillRoundRect(839.0, 127.0, 76.0, 132.0, 11.0);
    for (int c = 0; c < 4; ++c) {
        double y = stringY(saddleX, c);
        double x = saddleX + 1.25 * (3 - c);
        g.linearGradient(x - 6.0, y, x + 7.0, y, 0x646c6a, 0xd8d8ca);
        g.fillRoundRect(x - 20.0, y - 12.0, 58.0, 24.0, 4.0);
        g.setStroke(0x4d4d45, 1.2);
        for (int i = 0; i < 9; ++i) {
            double d = x + 13.0 + 2.8 * i;
            g.strokeLine(d, y - 8.0, d - 3.0, y + 7.0);
        }
        bezel(g, x - 11.0, y - 11.0, 21.0, 21.0, 4.0);
        g.setStroke(0xfbf4dd, 2.2);
        g.strokeLine(x, y - 9.0, x, y + 9.0);
        screw(g, x - 5.0, y - 5.5, 2.1);
        screw(g, x - 5.0, y + 5.0, 2.1);
        g.fillStyle(0x162023);
        g.fillCircle(921.0, stringY(921.0, c), 5.2);
    }
}

void body(Canvas& g) {
    g.radialGradient(801.0, 187.0, 29.0, 288.0, 0xed9c3f, 0x6d1717);
    g.beginPath();
    g.moveTo(494.0, 69.0);
    g.bezierCurveTo(426.0, 149.0, 581.0, 74.0, 582.0, 148.0);
    g.lineTo(594.0, 230.0);
    g.bezierCurveTo(638.0, 288.0, 505.0, 241.0, 521.0, 322.0);
    g.lineTo(978.0, 322.0);
    g.lineTo(978.0, 68.0);
    g.closePath();
    g.setStroke(0x2e1610, 13.0);
    g.stroke();
    g.setStroke(0xfbe0b2, 8.0);
    g.stroke();
    g.setStroke(0x712f23, 2.8);
    g.stroke();
    g.fill();
    for (int j = 0; j < 68; ++j) {
        double y = 83.0 + j * 3.3;
        g.globalAlpha(0.145 + 0.072 * sin(1.72 * j));
        g.setStroke(j % 4 == 1 ? 0xffce7a : 0x601916, 0.9 + 0.48 * sin(1.31 * j));
        g.beginPath();
        g.moveTo(622.0, y);
        g.bezierCurveTo(777.0, y + 3.6 * sin(0.9 * j), 833.0, y + 13.0 * cos(1.19 * j), 966.0,
                        y - 2.0);
        g.stroke();
    }
    // Catch-light along the curved edge of the finish.
    g.globalAlpha(0.32);
    g.setStroke(0xffdfab, 2.5);
    g.beginPath();
    g.moveTo(490.0, 84.0);
    g.bezierCurveTo(462.0, 128.0, 571.0, 84.0, 589.0, 134.0);
    g.stroke();
    g.globalAlpha(1.0);
    // The guard ends under the bridge pickup. Its dark lamination and
    // separate bevel keep the two pieces distinct under the strings.
    g.linearGradient(550.0, 121.0, 784.0, 293.0, 0xf9ebce, 0xd7bf94);
    g.beginPath();
    g.moveTo(614.0, 82.0);
    g.bezierCurveTo(670.0, 93.0, 706.0, 104.0, 751.0, 104.0);
    g.lineTo(752.0, 271.0);
    g.bezierCurveTo(705.0, 279.0, 668.0, 286.0, 657.0, 313.0);
    g.lineTo(560.0, 313.0);
    g.bezierCurveTo(565.0, 287.0, 664.0, 289.0, 625.0, 235.0);
    g.lineTo(617.0, 154.0);
    g.bezierCurveTo(643.0, 139.0, 608.0, 110.0, 602.0, 89.0);
    g.closePath();
    g.setStroke(0x572516, 5.0);
    g.stroke();
    g.setStroke(0xffedcf, 2.2);
    g.stroke();
    g.fill();
    screw(g, 640.0, 112.0, 3.0);
    screw(g, 645.0, 271.0, 3.0);
    screw(g, 699.0, 130.0, 3.0);
    screw(g, 699.0, 254.0, 3.0);
    coil(g, saddleX - scaleLength * neckCoil, false);
    coil(g, saddleX - scaleLength * bridgeCoil, true);
    tailpiece(g);
}

void fretwood(Canvas& g) {
    double end = crownX(21) + 6.5;
    double half = 2.0 * spacingAt(0.0) + 2.0;
    double wide = 2.0 * spacingAt(end) + 1.0;
    g.beginPath();
    g.moveTo(-4.0, centreY - half);
    g.lineTo(end, centreY - wide);
    g.lineTo(end, centreY + wide);
    g.lineTo(-4.0, centreY + half);
    g.closePath();
    g.setStroke(0x281a12, 10.0);
    g.stroke();
    g.setStroke(0xe6c894, 6.0);
    g.stroke();
    g.linearGradient(0.0, 140.0, 2.0, 252.0, 0x70412a, 0x311e19);
    g.fill();
    // Long, fine streaks follow the taper of the board.
    for (int i = 0; i < 48; ++i) {
        double k = (i + 0.5) / 24.0 - 1.0;
        g.globalAlpha(0.17 + 0.10 * sin(2.3 * i));
        g.setStroke(i % 3 == 1 ? 0xf8b577 : 0x130609, 0.65 + 0.35 * cos(1.8 * i));
        g.beginPath();
        g.moveTo(0.0, centreY + half * k);
        g.bezierCurveTo(262.0, centreY + 51.0 * k + sin(0.7 * i), 411.0,
                        centreY + 58.0 * k + 7.0 * cos(1.1 * i), end, centreY + wide * k);
        g.stroke();
    }
    g.globalAlpha(1.0);
    g.fillStyle(0x251a15);
    g.fillRect(0.0, centreY - half, 62.0, half * 2.0);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.monoFont(12.0);
    for (int i = 0; i <= 21; ++i) {
        double x = crownX(i);
        double h = 2.0 * spacingAt(x) + 1.0;
        double w = i == 0 ? 7.5 : 3.2;
        if (i == 3 || i == 5 || i == 7 || i == 9 || i == 12 || i == 15 || i == 17 || i == 19 ||
            i == 21) {
            double a = crownX(i - 1) + 3.0;
            double b = x - 3.1;
            int count = i == 12 ? 2 : 1;
            for (int j = 0; j < count; ++j) {
                double y = centreY - h + 3.8 + j * h;
                g.linearGradient(a, y, b, y + h, 0xfff3d6, 0x99a9a4);
                g.beginPath();
                g.moveTo(a, y + 1.1);
                g.lineTo(b, y);
                g.lineTo(b, y + h * 0.89);
                g.closePath();
                g.fill();
            }
            if (i < 17) {
                g.fillStyle(0xc4d8cd);
                g.fillText(format("%d", i), stopX(i), centreY + h + 17.0);
            }
        }
        g.fillStyle(0x1b100c);
        g.fillRect(x - w * 0.5 - 0.7, centreY - h, w + 1.5, 2.0 * h);
        g.linearGradient(x - w * 0.5, centreY, x + w * 0.5, centreY, i == 0 ? 0xfef1c9 : 0xf5ecd4,
                         i == 0 ? 0xb8945b : 0x737679);
        g.fillRect(x - w * 0.5, centreY - h, w, 2.0 * h);
    }
}

void winding(Canvas& g, int course, double fret, double vigour) {
    double y = stringY(0.0, course);
    double end = stringY(921.0, course);
    double w = 4.9 - 0.86 * course;
    g.setStroke(0x231e1c, w + 1.5);
    g.globalAlpha(0.48);
    g.strokeLine(24.0, y + 2.3, 921.0, end + 2.6);
    g.globalAlpha(1.0);
    g.setStroke(0x464845, w + 0.75);
    g.strokeLine(24.0, y, 921.0, end);
    g.setStroke(0xc1b8a8, w);
    g.strokeLine(24.0, y - 0.33, 921.0, end - 0.33);
    g.setStroke(0xf4f5e8, w * 0.36);
    g.strokeLine(24.0, y - 0.22 * w, 921.0, end - 0.22 * w);
    if (course < 3) {
        g.beginPath();
        for (double x = 28.0; x < 918.0; x += 3.9 - 0.6 * course) {
            double v = stringY(x, course);
            g.moveTo(x, v - w * 0.53);
            g.lineTo(x + 1.1, v + w * 0.41);
        }
        g.setStroke(0x625e56, 0.68);
        g.globalAlpha(0.56 - course * 0.12);
        g.stroke();
        g.globalAlpha(1.0);
    }
    if (vigour > 0.002) {
        g.globalAlpha(min(0.83, vigour));
        g.setStroke(0xffc050, w + 1.8 * vigour);
        double start = crownX(fret);
        g.strokeLine(start, stringY(start, course), saddleX, stringY(saddleX, course));
        g.globalAlpha(1.0);
    }
    g.fillStyle(0x251a16);
    g.fillCircle(25.0, y, 9.8);
    g.boldFont(12.5);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillStyle(0xf3e8cf);
    g.fillText(course == 0 ? "E" : (course == 1 ? "A" : (course == 2 ? "D" : "G")), 25.0, y);
}

struct Strata : Instrument {
    static constexpr Info info = {
        .name = "Strata",
        .id = "com.suppleaudio.strata",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Electric bass guitar with four wound strings, two pickups and a split amp. Overlap "
            "notes to hammer on, pull off or slide.",
        .features = {"com.suppleaudio:bass-guitar", "synthesizer", "stereo"},
        .channels = {2, 1},
        .voices = 4};

    Param stroke =
        choice("Stroke", {"Finger", "Thumb", "Pick"}, 0)
            .in("Right hand")
            .help("Pull with alternating fingers, roll off the thumb or strike with a pick.");
    Param pluck = percent("Pluck Point", 45)
                      .polyModulated()
                      .in("Right hand")
                      .help("Move the stroke from the bridge toward the neck for a rounder note.");
    Param mute =
        percent("Palm Mute", 0)
            .polyModulated()
            .in("Right hand")
            .help("Rest the palm across the saddles. Turn fully up for short dead strokes.");
    Param variation =
        percent("Variation", 42)
            .in("Right hand")
            .help("Vary contact, strength and pitch between strokes. Zero repeats exactly.");
    Param fingering = choice("Fingering", {"Line", "Slide", "Chords"}, 0)
                          .in("Left hand")
                          .help(
                              "Overlap nearby notes for hammer-ons in Line, glide in Slide or play "
                              "four strings in Chords.");
    Param home =
        integer("Home Fret", 0, 12, 0)
            .in("Left hand")
            .help("Prefer nearby frets. Zero starts near the nut, or near fret five in Slide.");
    Param slideTime =
        milliseconds("Slide Time", 25, 480, 104)
            .in("Left hand")
            .activeWhen(fingering, {"Slide"})
            .help("Time to travel six frets. Wider leaps take longer. Hard landings scrape more.");
    Param frets =
        percent("Fret Noise", 48)
            .in("Left hand")
            .help("Lower the action and hear the frets, finger drag and lift on each new note.");
    Param release = milliseconds("Release", 24, 540, 115)
                        .in("Left hand")
                        .help("Time to damp a released note by 60 dB unless held under the pedal.");
    Param bendRange = semitones("Bend Range", 1, 12, 2)
                          .in("Left hand")
                          .help("Pitch wheel travel either side of the fretted note.");
    Param freshness = percent("Freshness", 67)
                          .in("Strings")
                          .help("Fresh windings keep the high partials ringing after the stroke.");
    Param pickup = percent("Pickup", 51)
                       .smoothed(20)
                       .modulated()
                       .in("Signal")
                       .help("Blend from neck pickup alone to bridge pickup alone.");
    Param tone = percent("Tone", 98)
                     .smoothed(20)
                     .modulated()
                     .in("Signal")
                     .help("Roll back from the full pickup sound to a soft, round top.");
    Param amp = percent("Amp", 97).smoothed(20).in("Signal").help(
        "Blend the direct cable with a clean low amp and a driven bridge cabinet.");
    Param drive = decibels("Drive", -15, 22, 0)
                      .smoothed(20)
                      .in("Signal")
                      .activeAbove(amp, 0)
                      .help("Push the bridge channel into grit and round the neck peaks.");
    Param split =
        percent("Split", 14)
            .smoothed(20)
            .in("Signal")
            .help("Separate the pickups in stereo, neck to the left and bridge to the right.");
    Param output =
        decibels("Output", -42, 9, -2)
            .offAtMin()
            .smoothed(20)
            .in("Signal")
            .help("Final level after the tone circuit. Turn fully down to silence the bass.");
    Param neckLevel = decibels("Neck Level", -100, 12, -100)
                          .meter()
                          .in("Readings")
                          .help("Peak of the neck path before the tone circuit and output trim.");
    Param bridgeLevel =
        decibels("Bridge Level", -100, 12, -100)
            .meter()
            .in("Readings")
            .help("Peak of the bridge path before the tone circuit and output trim.");
    Param active = integer("Strings", 0, 4, 0)
                       .meter()
                       .in("Readings")
                       .help("Number of strings sounding, including releases.");

    Array<Wire, 8> strings;
    Array<int, 4> side;
    Rig leftRig, rightRig;
    Random variationSource;
    int strokes = 0;
    int stride = 1;
    int phase = 0;
    double period = 0.0;
    double fall = 0.0;
    double neckPeak = 0.0;
    double bridgePeak = 0.0;
    double lastBlend = 0.0;
    double lastTone = 0.0;
    double gate = 1.0;
    bool fresh = true;
    SharedArray<double, 4> fretboard;
    SharedArray<double, 4> energy;
    SharedArray<double, 4> struck;

    void factoryPatches(Patches& p) {
        p.add("Two Cabinets")
            .set(amp, 100)
            .set(tone, 100)
            .set(pickup, 50)
            .set(split, 100)
            .set(output, 0);
        p.add("Copper DI")
            .set(amp, 0)
            .set(split, 0)
            .set(freshness, 78)
            .set(pickup, 38)
            .set(tone, 91)
            .set(frets, 34)
            .set(output, -2);
        p.add("Old Flats")
            .set(stroke, "thumb")
            .set(pluck, 80)
            .set(mute, 23)
            .set(variation, 30)
            .set(freshness, 9)
            .set(frets, 14)
            .set(pickup, 13)
            .set(tone, 39)
            .set(amp, 29)
            .set(split, 0)
            .set(release, 176)
            .set(output, 2);
        p.add("Thumb and Nail")
            .set(stroke, "thumb")
            .set(mute, 6)
            .set(pluck, 41)
            .set(frets, 57)
            .set(pickup, 47)
            .set(tone, 96)
            .set(amp, 86)
            .set(freshness, 89)
            .set(release, 78)
            .set(output, 2);
        p.add("Five Fret Slide")
            .set(fingering, "slide")
            .set(home, 5)
            .set(slideTime, 148)
            .set(frets, 62)
            .set(pluck, 58)
            .set(pickup, 39)
            .set(tone, 83)
            .set(amp, 77)
            .set(drive, 3)
            .set(release, 213)
            .set(bendRange, 5);
        p.add("Backbeat Ghosts")
            .set(pluck, 54)
            .set(mute, 100)
            .set(frets, 69)
            .set(variation, 66)
            .set(pickup, 57)
            .set(tone, 92)
            .set(amp, 78)
            .set(drive, 4)
            .set(release, 47)
            .set(output, 2);
        p.add("Dead String Slide")
            .set(fingering, "slide")
            .set(home, 5)
            .set(slideTime, 122)
            .set(mute, 100)
            .set(frets, 94)
            .set(pluck, 60)
            .set(freshness, 73)
            .set(tone, 100)
            .set(variation, 70)
            .set(amp, 100)
            .set(pickup, 48)
            .set(release, 79)
            .set(split, 33)
            .set(output, 0)
            .route("modwheel>mute", -100);
        p.add("Mute on the Wheel")
            .set(mute, 2)
            .set(pluck, 56)
            .set(amp, 66)
            .set(tone, 86)
            .set(release, 86)
            .set(output, 0)
            .route("modwheel>mute", 98)
            .route("velocity>pluck", -28);
        p.add("Short Wire")
            .set(stroke, "pick")
            .set(pluck, 29)
            .set(mute, 60)
            .set(frets, 42)
            .set(pickup, 59)
            .set(tone, 78)
            .set(amp, 54)
            .set(drive, -3)
            .set(release, 55)
            .set(output, -1);
        p.add("Over the Bridge")
            .set(stroke, "pick")
            .set(pluck, 23)
            .set(frets, 59)
            .set(pickup, 71)
            .set(tone, 100)
            .set(freshness, 88)
            .set(drive, 8)
            .set(split, 18)
            .set(output, 0);
        p.add("Open Fifths")
            .set(fingering, "chords")
            .set(stroke, "pick")
            .set(pluck, 56)
            .set(frets, 49)
            .set(freshness, 76)
            .set(pickup, 48)
            .set(tone, 91)
            .set(drive, 3)
            .set(amp, 89)
            .set(split, 37)
            .set(release, 138)
            .set(output, -4);
        p.add("Window Seat")
            .set(fingering, "chords")
            .set(pluck, 72)
            .set(frets, 26)
            .set(freshness, 54)
            .set(variation, 48)
            .set(home, 7)
            .set(amp, 32)
            .set(pickup, 31)
            .set(tone, 73)
            .set(drive, -4)
            .set(split, 55)
            .set(release, 382)
            .set(output, -3)
            .route("modwheel>tone", 27);
    }

    void prepare() {
        stride = clamp(floorToInt(sampleRate() / 21900.0), 1, 16);
        period = stride / sampleRate();
        fall = exp(-5.4 / sampleRate());
        leftRig.setup(sampleRate());
        rightRig.setup(sampleRate());
        variationSource.seed(817);
        setTail(ceilToInt(sampleRate() * 1.05));
    }

    void update() {
        setVoiceMode(fingering.index() == 2 ? VoiceMode::Poly : VoiceMode::Legato);
        setBendRange(bendRange);
    }

    int courseFor(int key, int v) const {
        int best = 0;
        double cost = 10000.0;
        // Leave space for a descending slide below the first note.
        int homeFret = fingering.index() == 1 && home.index() == 0 ? 5 : home.index();
        for (int c = 0; c < 4; ++c) {
            int fret = key - openNote(c);
            // Only the outer strings extend beyond the instrument. A
            // two-note chord above the last D fret must choke the G.
            if ((fret < 0 && c != 0) || (fret > 21 && c != 3)) continue;
            double price = abs(fret - homeFret);
            bool first = true;
            for (int i = 0; i < 4; ++i) {
                if (i == v) continue;
                const Wire& w = strings[2 * i + side[i]];
                if (!w.live || !w.held) continue;
                first = false;
                if (w.hand.course == c) price += 38.0;
                int other = w.hand.key - openNote(w.hand.course);
                if (other > 0 && fret > 0) price += 0.86 * max(0, abs(other - fret) - 3);
                if ((w.hand.key - key) * (w.hand.course - c) < 0) price += 4.0;
            }
            // Leave the highest string free for the top of a chord.
            if (first && fingering.index() == 2 && c == 3 && key <= 59) price += 5.4;
            if (price < cost) {
                cost = price;
                best = c;
            }
        }
        return best;
    }

    void startVoice(int v, bool retrigger) {
        int key = voiceKey(v);
        double speed = voiceVelocity(v);
        Wire& prior = strings[2 * v + side[v]];
        int course = courseFor(key, v);
        if (!retrigger && prior.live && prior.held && prior.age >= prior.pressureTime &&
            prior.hand.key != key) {
            double leap = abs(key - prior.pitch);
            bool glide = fingering.index() == 1;
            int stop = key - openNote(prior.hand.course);
            if ((glide || leap <= 4.0) && stop >= 0 && stop <= 21) {
                double seconds = glide ? slideTime * 0.001 * clamp(0.58 + 0.07 * leap, 0.60, 1.70)
                                       : 0.005 + leap * 0.001;
                prior.join(key, speed, seconds, glide);
                return;
            }
        }
        // A string can hold one stopped length. Give its old vibration a
        // few milliseconds to die under the finger, even on a voice steal.
        prior.release(0.010, true);
        for (int i = 0; i < 4; ++i) {
            if (i == v) continue;
            Wire& w = strings[2 * i + side[i]];
            if (w.live && w.hand.course == course) w.release(0.012, true);
        }
        side[v] = 1 - side[v];
        Stroke touch;
        touch.key = key;
        touch.course = course;
        touch.kind = stroke.index();
        touch.count = strokes;
        touch.variation = variation;
        double alt = strokes % 2 == 0 ? -1.0 : 1.0;
        double walk = (touch.kind == 0 ? 0.020 : 0.008) * alt;
        touch.speed =
            clamp(speed * (1.0 + variation * 0.075 * variationSource.bipolar()), 0.0, 1.0);
        double point = pluck.forVoice(v);
        // On a light stroke the pad of the thumb rests further up the
        // neck. Preserve full travel at either end of the control.
        double soft = 1.0 - smoothStep((speed - 0.32) / 0.22);
        if (touch.kind == 1) {
            double pad = 1.0 - squareOf(squareOf(1.0 - point));
            point += 0.96 * soft * (1.0 - point) * pad;
        } else if (touch.kind == 0) {
            point -= 0.081 * soft * sin(pi * point);
        }
        touch.point =
            handPoint(touch.kind, point) + variation * (walk + 0.016 * variationSource.bipolar());
        touch.drift = 3.3 * variation * variationSource.bipolar();
        touch.mute = mute.forVoice(v);
        touch.metal = frets;
        touch.wear = 1.0 - freshness;
        strings[2 * v + side[v]].start(touch, period);
        strokes = (strokes + 1) % 1048576;
    }

    void releaseVoice(int v) {
        Wire& w = strings[2 * v + side[v]];
        if (w.held) w.release(release * 0.001, false);
    }

    void stopVoice(int v) { strings[2 * v + side[v]].release(0.008, true); }

    void advance(int frame) {
        Magnet left, right;
        int k = 0;
        for (Wire& w : strings) {
            int v = k / 2;
            bool current = k % 2 == side[v];
            ++k;
            if (!w.live) {
                if (current && voicePlaying(v)) voiceFinished(v);
                continue;
            }
            if (w.clock <= 0 && !w.damping) {
                w.volumeTarget = voiceVolume(v);
                w.panTarget = 2.0 * voicePan(v) - 1.0;
                // Expressions at note-on belong to the attack too. Smooth
                // only later moves, once the string is already sounding.
                if (w.age == 0.0) {
                    w.volume = w.volumeTarget;
                    w.pan = w.panTarget;
                }
                w.retune(voicePitch(v, frame) - w.hand.key, voicePressure(v),
                         voiceVibrato(v) + 0.30 * voicePressure(v), mute.forVoice(v));
            }
            w.tick(left, right);
            if (!w.live && current) voiceFinished(v);
        }
        leftRig.push(left);
        rightRig.push(right);
    }

    void readings() {
        int playing = 0;
        for (int i = 0; i < 4; ++i) energy[i] = 0.0;
        for (int i = 0; i < 4; ++i) {
            const Wire& w = strings[2 * i + side[i]];
            if (!w.live || w.damping || w.envelope * w.peak < 0.00004) continue;
            ++playing;
            int c = w.hand.course;
            fretboard[c] = w.pitch - openNote(c);
            struck[c] = w.hand.point;
            energy[c] = min(1.0, 2.2 * sqrt(w.envelope * w.peak));
        }
        active.set(playing);
        neckLevel.set(clamp(gainToDb(neckPeak), -100.0, 12.0));
        bridgeLevel.set(clamp(gainToDb(bridgePeak), -100.0, 12.0));
    }

    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            if (phase == 0) advance(i);
            double t = static_cast<double>(phase) / stride;
            ++phase;
            if (phase == stride) phase = 0;
            double blend = pickup.routed(i);
            double colour = tone.routed(i);
            double step = fresh ? 1.0 : 560.0 / sampleRate();
            lastBlend += step * (blend - lastBlend);
            lastTone += step * (colour - lastTone);
            double gear = amp.at(i);
            double width = io.channels == 1 ? 0.0 : split.at(i);
            double heat = dbToGain(drive.at(i));
            double level = output.at(i);
            // Cross the last step to silence at the foot of the fader.
            // Every finite setting keeps its stated gain, even just above off.
            bool off = output.value() <= -42.0 && level < -40.5;
            if (fresh) gate = off ? 0.0 : 1.0;
            gate = clamp(gate + (off ? -500.0 : 500.0) / sampleRate(), 0.0, 1.0);
            fresh = false;
            double scale = dbToGain(level) * gate;
            double l = leftRig.run(t, lastBlend, lastTone, gear, heat, width);
            double r = rightRig.run(t, lastBlend, lastTone, gear, heat, -width);
            neckPeak = max(neckPeak * fall, max(abs(leftRig.low), abs(rightRig.low)));
            bridgePeak = max(bridgePeak * fall, max(abs(leftRig.high), abs(rightRig.high)));
            if (io.channels == 1) {
                io[0][i] = protect(scale * (l + r) * 0.5);
            } else {
                io[0][i] = protect(scale * l);
                io[1][i] = protect(scale * r);
            }
        }
        readings();
    }

    int hover = -1;
    int dragging = -1;
    int keyboard = -1;
    int selector = -1;
    int pressedKey = -1;
    int pointedCourse = 0;
    int pointedFret = 0;
    double dragValue = 0.0;

    void editor(Editor& e) {
        e.size(960, 568);
        e.keyInput();
    }

    // The order on the panel is also the order of keyboard traversal.
    const Param& control(int id) const {
        if (id == 0) return mute;
        if (id == 1) return frets;
        if (id == 2) return freshness;
        if (id == 3) return release;
        if (id == 4) return pickup;
        if (id == 5) return tone;
        if (id == 6) return drive;
        if (id == 7) return output;
        if (id == 8) return home;
        if (id == 9) return variation;
        if (id == 10) return slideTime;
        if (id == 11) return bendRange;
        if (id == 12) return amp;
        if (id == 13) return split;
        if (id == 14) return pluck;
        if (id == 15) return stroke;
        return fingering;
    }

    bool enabled(int id) const {
        if (id == 6) return amp > 0.0;
        if (id == 10) return fingering.index() == 1;
        return true;
    }

    int focused() const { return dragging >= 0 ? dragging : (hover >= 0 ? hover : keyboard); }

    bool lit(int id) const { return focused() == id; }

    double dialX(int id) const { return 81.0 + 112.0 * id + (id >= 4 ? 14.0 : 0.0); }

    double slideX(int id) const {
        if (id < 12) return dialX(id - 8) - 43.0;
        return dialX(4 + (id - 12) * 2) - 43.0;
    }

    double slideWidth(int id) const { return id < 12 ? 86.0 : 198.0; }

    double choiceX(int id) const { return id == 15 ? 209.0 : 476.0; }

    double pickEnd() const { return saddleX - handPoint(stroke.index(), 0.0) * scaleLength; }

    void logo(Canvas& g) const {
        g.lineCap(LineCap::Round);
        for (int i = 0; i < 4; ++i) {
            double y = 33.0 + 7.5 * i;
            g.beginPath();
            g.moveTo(24.0, y);
            g.bezierCurveTo(36.0, y - 3.0, 36.0, y - 15.0, 47.0, y - 10.5);
            g.quadraticCurveTo(57.0, y - 7.0, 65.0, y - 18.0);
            g.setStroke(i < 2 ? 0xf7c05c : 0xe37b42, 3.65);
            g.stroke();
        }
        g.lineCap(LineCap::Butt);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.serifItalicFont(37.0);
        g.fillStyle(0xffefd1);
        g.fillText("Strata", 75.0, 32.0);
        g.boldFont(9.6);
        g.fillStyle(0xd9bd8c);
        g.fillText("E L E C T R I C   B A S S", 78.0, 60.0);
    }

    void switches(Canvas& g, int id) const {
        double x = choiceX(id);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.boldFont(10.0);
        g.fillStyle(lit(id) ? 0xffc961 : 0xb1c5b8);
        g.fillText(id == 15 ? "S T R O K E" : "F I N G E R I N G", x + 1.0, 18.0);
        g.fillStyle(0x091719);
        g.fillRoundRect(x - 3.0, 29.0, 249.0, 39.0, 7.0);
        g.align(TextAlign::Center, TextBaseline::Middle);
        for (int i = 0; i < 3; ++i) {
            bool down = control(id).index() == i;
            bool hot = lit(id) && (i == selector || keyboard == id);
            double a = x + i * 81.0;
            if (down)
                g.linearGradient(a, 31.0, a, 65.0, 0xffcf7a, 0xe69841);
            else
                g.linearGradient(a, 31.0, a, 65.0, hot ? 0x526967 : 0x395250, 0x233c3c);
            g.fillRoundRect(a, 32.0, 79.8, 32.0, 4.0);
            g.setStroke(down ? 0xffedaa : (hot ? 0x9db8a6 : 0x53706b), 1.15);
            g.strokeLine(a + 4.0, 32.7, a + 75.0, 32.7);
            g.boldFont(13.0);
            g.fillStyle(down ? 0x382113 : 0xf4efdd);
            if (id == 15)
                g.fillText(i == 0 ? "Finger" : (i == 1 ? "Thumb" : "Pick"), a + 40.0, 47.5);
            else
                g.fillText(i == 0 ? "Line" : (i == 1 ? "Slide" : "Chords"), a + 40.0, 47.5);
        }
    }

    void meterBar(Canvas& g, double db, double y, const char* name) const {
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.boldFont(10.2);
        g.fillStyle(0xc2d4bf);
        g.fillText(name, 797.0, y);
        g.fillStyle(0x0d1a1a);
        g.fillRoundRect(806.0, y - 6.0, 131.0, 12.0, 3.0);
        for (int i = 0; i < 21; ++i) {
            double from = i < 10 ? -56.0 + 4.0 * i : -16.0 + (i - 10) * 2.0;
            int light = i < 14 ? 0x98e8c4 : (i < 18 ? 0xffbc52 : 0xf9784e);
            g.fillStyle(db > from ? light : 0x29423f);
            g.fillRect(809.0 + i * 6.0, y - 3.7, 4.7, 7.4);
        }
    }

    void pickWidget(Canvas& g) const {
        double b = pickEnd();
        double a = b - pluckTravel;
        double x = b - pluckTravel * pluck.value();
        bool focus = lit(14);
        g.globalAlpha(focus ? 0.87 : 0.66);
        g.setStroke(0x271914, focus ? 4.5 : 3.5);
        g.strokeLine(x, 121.0, x, 258.0);
        g.setStroke(0xffcf51, focus ? 3.0 : 2.0);
        g.strokeLine(x, 121.0, x, 258.0);
        g.globalAlpha(1.0);
        g.fillStyle(0x132524);
        g.fillRoundRect(a - 12.0, 89.0, pluckTravel + 24.0, 29.0, 7.0);
        g.setStroke(0xb98a55, 1.0);
        g.strokeRoundRect(a - 12.0, 89.0, pluckTravel + 24.0, 29.0, 7.0);
        g.fillStyle(0xeed8b1);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.boldFont(10.4);
        g.fillText("PLUCK POINT", a + 1.0, 99.6);
        g.monoFont(11.0);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(0xffc75f);
        g.fillText(pluck.text(), b, 99.2);
        g.setStroke(0x646154, 2.4);
        g.strokeLine(a, 110.0, b, 110.0);
        g.setStroke(0xec9f4d, 2.4);
        g.strokeLine(x, 110.0, b, 110.0);
        g.beginPath();
        g.moveTo(x - 7.5, 107.5);
        g.lineTo(x + 7.5, 107.5);
        g.quadraticCurveTo(x + 10.0, 116.0, x, 126.0);
        g.quadraticCurveTo(x - 10.0, 116.0, x - 7.5, 107.5);
        g.closePath();
        g.fillStyle(focus ? 0xffe99d : 0xffbd48);
        g.fill();
        g.setStroke(0x533119, 1.4);
        g.stroke();
        g.fillStyle(0x824218);
        g.fillCircle(x, 112.9, 2.1);
    }

    void fingerboard(Canvas& g) const {
        g.save();
        g.clip(0.0, 81.0, 960.0, 221.0);
        g.radialGradient(269.0, 173.0, 71.0, 410.0, 0x35534f, 0x102524);
        g.fillRect(0.0, 81.0, 960.0, 221.0);
        g.globalAlpha(0.10);
        g.setStroke(0x94b4a4, 0.7);
        for (int i = 0; i < 86; ++i) {
            double x = 8.0 * i;
            g.strokeLine(x, 78.0, x - 139.0, 307.0);
        }
        g.globalAlpha(1.0);
        body(g);
        fretwood(g);
        for (int c = 0; c < 4; ++c) {
            double level = energy[c];
            winding(g, c, fretboard[c], level);
            if (level > 0.015) {
                double fret = clamp(fretboard[c], 0.0, 21.0);
                double x = stopX(fret);
                double y = stringY(x, c);
                g.fillStyle(0x3e2718);
                g.fillCircle(x, y, 8.5);
                g.fillStyle(0xffc25a);
                g.fillCircle(x, y, 5.6 + level * 1.3);
                if (fretboard[c] < 0.0 || fretboard[c] > 21.0) {
                    g.fillStyle(0x392714);
                    g.boldFont(12.0);
                    g.fillText(fretboard[c] < 0.0 ? "<" : ">", x, y);
                } else {
                    g.fillStyle(0xffefb2);
                    g.fillCircle(x - 1.5, y - 1.5, 2.1);
                }
                double hit = saddleX - scaleLength * struck[c];
                g.fillStyle(0x392714);
                g.fillCircle(hit, stringY(hit, c), 4.8);
                g.fillStyle(0xffcd53);
                g.fillCircle(hit, stringY(hit, c), 3.3);
            }
        }
        if (lit(17)) {
            double x = stopX(pointedFret);
            double y = stringY(x, pointedCourse);
            g.setStroke(0xfff4c5, 1.8);
            g.strokeCircle(x, y, 9.4);
        }
        pickWidget(g);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.boldFont(11.4);
        g.fillStyle(0xb6cdc1);
        if (lit(17)) {
            g.fillText("NOTE", 26.0, 109.0);
            g.monoFont(16.0);
            g.fillStyle(0xffd172);
            fillNote(g, openNote(pointedCourse) + pointedFret, 68.0, 109.0);
            g.monoFont(12.0);
            g.fillStyle(0xd9e3d3);
            g.fillText(format("FRET %02d", pointedFret), 119.0, 109.0);
        } else if (active.value() > 0.0) {
            g.fillText("SOUNDING", 26.0, 109.0);
            g.monoFont(15.0);
            g.fillStyle(0xffd172);
            double x = 101.0;
            for (int c = 0; c < 4; ++c) {
                if (energy[c] <= 0.0) continue;
                fillNote(g, openNote(c) + roundToInt(fretboard[c]), x, 109.0);
                x += 44.0;
            }
        } else {
            g.fillText("PLAY THE STRINGS", 26.0, 109.0);
            g.font(11.8);
            g.fillText("Drag to connect notes", 149.0, 109.0);
        }
        g.restore();
    }

    void dial(Canvas& g, int id) const {
        const Param& parameter = control(id);
        double x = dialX(id);
        double y = 387.0;
        double value = parameter.normalized();
        bool red = id == 7;
        bool on = enabled(id);
        bool focus = lit(id);
        int accent = red ? 0xa43a1d : 0x9f481e;
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(13.5);
        g.fillStyle(!on ? 0x7e7665 : (focus ? accent : 0x1f3331));
        g.fillText(parameter.name(), x, 326.0);
        if (!on) g.globalAlpha(0.52);
        g.radialGradient(x, y + 3.8, 23.0, 40.0, 0x493b2c, 0xe6d7b9);
        g.fillCircle(x, y + 4.0, 40.0);
        g.lineCap(LineCap::Round);
        for (int j = 0; j <= 20; ++j) {
            double a = pi * (0.75 + j * 0.075);
            double r = j % 5 == 0 ? 45.0 : 42.0;
            g.setStroke(j * 0.05 <= value && on ? accent : 0x857d68, j % 5 == 0 ? 1.7 : 1.1);
            g.strokeLine(x + 39.5 * cos(a), y + 39.5 * sin(a), x + r * cos(a), y + r * sin(a));
        }
        g.setStroke(0xae9d80, 2.1);
        g.dialArc(x, y, 36.0, 1.0, 0.0);
        g.setStroke(focus ? 0xe37a24 : accent, focus ? 4.0 : 3.1);
        double a = g.dialArc(x, y, 36.0, value, id == 4 ? 0.5 : 0.0);
        g.fillStyle(red ? 0x411611 : 0x111f1f);
        g.fillCircle(x, y + 1.7, 31.7);
        g.linearGradient(x, y - 33.0, x, y + 28.0, red ? 0xbe5633 : 0x49605a,
                         red ? 0x722417 : 0x1b2726);
        g.fillCircle(x, y - 0.7, 31.3);
        for (int i = 0; i < 42; ++i) {
            double t = i * twoPi / 42.0;
            g.setStroke(red ? 0x571f19 : 0x152321, 1.75);
            g.strokeLine(x + 26.0 * cos(t), y - 0.7 + 26.0 * sin(t), x + 30.6 * cos(t),
                         y - 0.7 + 30.6 * sin(t));
        }
        g.linearGradient(x, y - 30.0, x, y + 26.0, red ? 0xf19862 : 0x98aba0,
                         red ? 0x51190e : 0x1c2620);
        g.fillCircle(x, y - 1.8, 27.2);
        g.radialGradient(x - 7.0, y - 19.0, 2.1, 43.0, red ? 0xc45530 : 0x3e5550,
                         red ? 0x7a251a : 0x182927);
        g.fillCircle(x, y - 1.8, 25.6);
        g.setStroke(red ? 0x671e0f : 0x10201e, 5.6);
        g.strokeLine(x + 11.0 * cos(a), y - 1.8 + 11.0 * sin(a), x + 26.5 * cos(a),
                     y - 1.8 + 26.5 * sin(a));
        g.setStroke(focus ? 0xffda72 : 0xffebc2, 3.7);
        g.strokeLine(x + 11.2 * cos(a), y - 2.0 + 11.2 * sin(a), x + 26.8 * cos(a),
                     y - 2.0 + 26.8 * sin(a));
        g.lineCap(LineCap::Butt);
        g.fillStyle(focus ? 0x8c371a : 0x33433d);
        g.monoFont(12.6);
        g.fillText(parameter.text(), x, 437.0);
        g.globalAlpha(1.0);
    }

    void slider(Canvas& g, int id) const {
        const Param& parameter = control(id);
        double a = slideX(id);
        double w = slideWidth(id);
        double x = a + w * parameter.normalized();
        bool on = enabled(id);
        bool focus = lit(id);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.boldFont(12.0);
        g.fillStyle(!on ? 0x7e7665 : (focus ? 0x9e451c : 0x223a37));
        g.fillText(parameter.name(), a - 4.0, 470.0);
        if (!on) g.globalAlpha(0.5);
        g.fillStyle(0x384841);
        g.monoFont(11.8);
        if (id < 12) {
            g.fillText(parameter.text(), a - 4.0, 487.0);
        } else {
            g.align(TextAlign::Right, TextBaseline::Middle);
            g.fillText(parameter.text(), a + w + 3.0, 470.0);
            g.align(TextAlign::Left, TextBaseline::Middle);
            g.monoFont(10.2);
            g.fillText(id == 12 ? "DI" : "MONO", a - 3.0, 488.0);
            g.align(TextAlign::Right, TextBaseline::Middle);
            g.fillText(id == 12 ? "STACK" : "DUAL", a + w + 3.0, 488.0);
        }
        g.fillStyle(0xf9f1d9);
        g.fillRoundRect(a - 4.0, 502.5, w + 8.0, 8.5, 4.2);
        g.fillStyle(0x7d7462);
        g.fillRoundRect(a - 4.0, 501.0, w + 8.0, 8.5, 4.2);
        g.fillStyle(0xb9ab90);
        g.fillRoundRect(a - 3.0, 503.0, w + 6.0, 6.0, 3.0);
        g.fillStyle(focus ? 0xef8737 : 0xb2592a);
        g.fillRoundRect(a - 3.0, 503.0, x - a + 5.0, 5.4, 2.6);
        g.fillStyle(0x1a2724);
        g.fillRoundRect(x - 6.4, 496.9, 12.8, 17.7, 3.1);
        g.linearGradient(x, 497.0, x, 512.0, 0x566e65, 0x213330);
        g.fillRoundRect(x - 5.6, 497.9, 11.2, 14.6, 2.6);
        g.fillStyle(0xffdf94);
        g.fillRect(x - 0.9, 499.6, 1.8, 10.1);
        g.globalAlpha(1.0);
    }

    void legend(Canvas& g) const {
        int id = focused();
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.font(12.2);
        g.fillStyle(0xe2dfcb);
        const char* cue =
            "Overlap nearby notes to hammer on and pull off. Use Slide to move along a string.";
        if (fingering.index() == 1)
            cue =
                "Overlap notes to slide. A harder landing scrapes the winding. Lift to pluck "
                "again.";
        if (fingering.index() == 2)
            cue = "Each string holds one pitch. Set Home Fret to move your chord up the neck.";
        if (id == 0) cue = "Rest your palm at the bridge. Turn fully up for dead strokes.";
        if (id == 1)
            cue = "Bring the string closer to the frets for more clank, scrape and finger noise.";
        if (id == 2) cue = "New strings keep more of the upper harmonics ringing.";
        if (id == 3) cue = "Set how long the note rings after the key comes up.";
        if (id == 4)
            cue = "Turn left for the neck pickup, right for the bridge. The centre blends both.";
        if (id == 5)
            cue = "Roll off the top for a rounder sound, or open up the full pickup bandwidth.";
        if (id == 6)
            cue = enabled(6) ? "Drive the bridge cabinet and soften the peaks on the neck channel."
                             : "Turn Amp up to hear the drive circuit.";
        if (id == 7) cue = "Trim the whole bass. Fully left mutes the output.";
        if (id == 8)
            cue = "Higher frets favour thicker strings. Zero starts near fret five in Slide.";
        if (id == 9)
            cue = "Alternate fingers and vary the touch. Turn down for repeatable attacks.";
        if (id == 10)
            cue = enabled(10) ? "Set the travel time for a slide of six frets."
                              : "Choose Slide to set the travel time between notes.";
        if (id == 11) cue = "Set the pitch wheel range in either direction.";
        if (id == 12) cue = "Blend the direct pickups with the two amp channels.";
        if (id == 13)
            cue =
                "Spread the neck to the left and bridge to the right. Fully right isolates the two "
                "paths.";
        if (id == 14)
            cue =
                "Drag the marker toward the bridge for a brighter stroke. A dot shows where you "
                "struck.";
        if (id == 15)
            cue =
                "Pull with two fingers, let the string roll off your thumb or strike with a pick.";
        if (id == 16)
            cue =
                "Line connects close notes. Slide glides over frets. Chords gives each string a "
                "voice.";
        if (id == 17)
            cue =
                "Click to play. Hold Shift for a softer stroke. Drag between frets to connect "
                "notes.";
        g.fillText(cue, 25.0, 547.5);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.monoFont(11.7);
        g.fillStyle(0xf7c578);
        if (id >= 0 && id < 17)
            g.fillText(control(id).text(), 934.0, 547.5);
        else
            g.fillText(format("%d / 4 STRINGS", active.value()), 934.0, 547.5);
    }

    void draw(Canvas& g) {
        g.linearGradient(0.0, 0.0, 0.0, 78.0, 0x24413e, 0x132b2b);
        g.fillRect(0, 0, 960, 81);
        logo(g);
        switches(g, 15);
        switches(g, 16);
        meterBar(g, neckLevel, 30.0, "NECK");
        meterBar(g, bridgeLevel, 53.0, "BRIDGE");
        g.setStroke(0x47605b, 1.0);
        g.strokeLine(194.0, 16.0, 194.0, 65.0);
        g.strokeLine(736.0, 16.0, 736.0, 65.0);
        g.strokeLine(0.0, 80.5, 960.0, 80.5);
        fingerboard(g);
        g.linearGradient(0, 302, 0, 528, 0xf1e4c9, 0xdfd0b1);
        g.fillRect(0, 302, 960, 226);
        g.setStroke(0xafa083, 1.0);
        g.strokeLine(24, 452, 456, 452);
        g.strokeLine(504, 452, 936, 452);
        g.strokeLine(480, 318, 480, 512);
        g.setStroke(0xffefd1, 1.0);
        g.strokeLine(481, 318, 481, 512);
        g.strokeLine(0, 303, 960, 303);
        for (int i = 0; i < 8; ++i) dial(g, i);
        for (int i = 8; i < 14; ++i) slider(g, i);
        g.fillStyle(0x172f2e);
        g.fillRect(0, 528, 960, 40);
        legend(g);
    }

    int hitTest(const Pointer& p) const {
        for (int i = 0; i < 8; ++i)
            if (p.over(dialX(i) - 52.0, 311.0, 104.0, 139.0)) return i;
        for (int i = 8; i < 14; ++i)
            if (p.over(slideX(i) - 11.0, 458.0, slideWidth(i) + 22.0, 66.0)) return i;
        if (p.over(choiceX(15), 29.0, 243.0, 39.0)) return 15;
        if (p.over(choiceX(16), 29.0, 243.0, 39.0)) return 16;
        if (p.over(pickEnd() - pluckTravel - 12.0, 87.0, pluckTravel + 24.0, 37.0) ||
            (p.over(pickEnd() - pluckTravel - 6.0, 116.0, pluckTravel + 12.0, 149.0) &&
             (p.x() > 635.0 || abs(p.x() - pickEnd() + pluckTravel * pluck.value()) < 6.0)))
            return 14;
        if (p.x() <= 635.0 && abs(p.y() - centreY) < 2.0 * spacingAt(p.x()) + 4.0) return 17;
        return -1;
    }

    void audition(const Pointer& p, bool play) {
        pointedCourse = clamp(roundToInt(1.5 + (centreY - p.y()) / spacingAt(p.x())), 0, 3);
        pointedFret = 0;
        while (pointedFret < 21 && p.x() > crownX(pointedFret)) ++pointedFret;
        int key = openNote(pointedCourse) + pointedFret;
        if (!play || key == pressedKey) return;
        double y = stringY(p.x(), pointedCourse);
        double speed = 0.90 - 0.041 * abs(p.y() - y);
        // Send the new note first so the overlap reaches the left hand.
        playNote(key, p.shift() ? 0.35 : clamp(speed, 0.48, 0.95), true);
        if (pressedKey >= 0) playNote(pressedKey, 0.0, false);
        pressedKey = key;
    }

    void nudge(int id, double by, bool fine) const {
        if (id < 0 || id >= 17 || !enabled(id)) return;
        const Param& parameter = control(id);
        if (id == 8 || id >= 15)
            parameter.edit(parameter.index() + by);
        else
            parameter.editNormalized(parameter.normalized() + by * (fine ? 0.003 : 0.025));
    }

    void keyPress(const Pointer& p) {
        if (p.key("Tab")) {
            int id = keyboard < 0 ? (p.shift() ? 0 : -1) : keyboard;
            do {
                id = (id + (p.shift() ? 16 : 1)) % 17;
            } while (!enabled(id));
            hover = -1;
            keyboard = id;
            return;
        }
        hover = -1;
        if (p.key("Escape")) keyboard = -1;
        if (keyboard < 0 || !enabled(keyboard)) return;
        if (p.key("Right") || p.key("Up")) nudge(keyboard, 1.0, p.shift());
        if (p.key("Left") || p.key("Down")) nudge(keyboard, -1.0, p.shift());
        if (p.key("Home")) control(keyboard).reset();
    }

    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Key) {
            keyPress(p);
            return;
        }
        if (p.action() == PointerAction::Blur || p.action() == PointerAction::Leave) {
            hover = -1;
            keyboard = -1;
            return;
        }
        bool press = p.action() == PointerAction::Press;
        bool drag = p.action() == PointerAction::Drag;
        hover = hitTest(p);
        if (p.action() == PointerAction::Release) {
            if (pressedKey >= 0) playNote(pressedKey, 0.0, false);
            pressedKey = -1;
            dragging = -1;
        }
        int id = drag ? dragging : hover;
        if (press) keyboard = id >= 0 && id < 17 ? id : -1;
        if (id < 0 || !enabled(id)) return;
        if (press) dragging = id;
        if (id == 17) {
            audition(p, press || drag);
            return;
        }
        if (id >= 15) selector = clamp(floorToInt((p.x() - choiceX(id)) / 81.0), 0, 2);
        if (p.action() == PointerAction::Wheel) nudge(id, p.wheel(), p.shift());
        if (!press && !drag) return;
        const Param& parameter = control(id);
        if (press && p.doubleClick()) {
            parameter.reset();
            dragging = -1;
            return;
        }
        if (id >= 15) {
            parameter.edit(selector);
            return;
        }
        if (press) dragValue = parameter.normalized();
        if (id < 8) {
            if (drag) dragValue -= p.dy() * (p.shift() ? 0.00075 : 0.006);
        } else if (p.shift()) {
            if (drag) dragValue += (id == 14 ? -1.0 : 1.0) * p.dx() * 0.001;
        } else if (id == 14) {
            dragValue = (pickEnd() - p.x()) / pluckTravel;
        } else {
            dragValue = (p.x() - slideX(id)) / slideWidth(id);
        }
        dragValue = clamp(dragValue, 0.0, 1.0);
        parameter.editNormalized(dragValue);
    }
};
