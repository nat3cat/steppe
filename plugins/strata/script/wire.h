// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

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
    double destination = 0.0;
    bool falling = false;
    double retreat = 1.;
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
    Drag drag;
    Scrape heel;
    BridgeSpan shortWire;
    RestStroke adjacent;
    Graze graze;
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
        // Under a flat palm the moving patch is wide from the first
        // instant. Its opposite edges cancel short waves before they
        // reach the pickup. The short span can still clank against it.
        if (flatHand > 0.) taper /= 1. + squareOf(.092 * flatHand * n * ratio);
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
        m.v = level * (spatial * sin(phase) - snap * contact * (1. - .72 * flatHand));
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
        destination = pitch;
        falling = false;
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
        drag.start(hand, dt);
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
        if (thumb) pressureTime = 0.0127 - 0.0048 * hardness;
        pressureTime /= 1.0 + 0.006 * max(0, hand.key - 33);
        if (!thumb) pressureTime *= 1.0 - 0.34 * smoothStep((speed - 0.47) / 0.48);
        double push =
            thumb ? 0.31 + 0.71 * hardness + 0.32 * pad : 0.57 + 1.93 * hardness * hardness;
        if (pick) push *= 0.58;
        if (thumb) push *= 1.51 + .74 * pad;
        if (!thumb) push *= 1.16 + .43 * smoothStep((.83 - speed) / .5);
        double sweep = force * push / (4.0 * clamp(f0, 39.0, 70.0) * pressureTime);
        if (!pick) sweep *= 1.0 + squareOf(hardness) * (0.03 + 0.21 * hand.course);
        if (thumb) sweep *= 1.0 + 0.45 * smoothStep(fret) * hardness;
        sweep *= 1.0 + 0.24 * heavy;
        sweep *= 0.5 * pi * pi / sin(pi * point);
        double xn = neckCoil * ratio;
        double xb = bridgeCoil * ratio;
        fingerNeck = sweep * (min(point, xn) - point * xn + 0.03 * hand.course);
        fingerBridge = sweep * (min(point, xb) - point * xb);
        fingerNeck *= 1. - .46 * flatHand;
        fingerBridge *= 1. - .67 * flatHand;
        shortWire.load(hand, force, dt, flatHand);
        adjacent.load(hand, force, dt);
        graze.start(hand, force, dt);
        moveNoise = 0.0;
        scuff = 0.0;
        velocityNoise = 0.0;
        double nail = smoothStep((speed - 0.67) / 0.26);
        glint = hand.metal * force * (1. - .22 * flatHand) *
                (thumb ? 0.022 + 0.121 * nail : 1.05 * hardness * hardness + (pick ? 0.22 : 0.036));
        double colour =
            thumb ? 505.0 + 290.0 * hardness + 597.0 * nail : 1090.0 + 2880.0 * hardness;
        if (pick) colour *= 1.6;
        // The finger sinks further into the string away from the saddle.
        // The wider contact takes the edge off a neck-side stroke.
        double reach = thumb ? 0.34 * (0.23 - hand.point) : 2.9 * (0.165 - hand.point);
        colour *= (1.31 - hand.wear) * (1.0 + 0.17 * hand.course) * (1.0 + reach);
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
        destination = key;
        move = 0.0;
        sliding = glide;
        travel = 1.0 / max(0.004, seconds);
        clock = 0;
        if (glide) {
            // A hard shift can speak even on a dead string. The landing
            // velocity sets the finger pressure independently of the pull.
            slideTouch = speed * speed;
            drag.stroke(seconds, key - from);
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

    // Lifting the last finger can pull the string back along a row
    // of frets. Keep the key for the host's bend and expression. Only
    // the stopped length travels, at nearly constant speed.
    void fallAway(double seconds) {
        const double distance = min(12., pitch - openNote(hand.course));
        if (distance < .5 || age < pressureTime || !live) return;
        from = pitch;
        destination = from - distance;
        crossed = roundToInt(from);
        move = 0.;
        sliding = true;
        falling = true;
        clock = 0;
        const double duration = seconds * max(.27, distance / 6.);
        travel = 1. / duration;
        retreat = exp(-dt * (1.13 * travel + .82));
        slideTouch = hand.speed * hand.speed;
        slideLoad = hand.metal * min(1., peak * 13.) * (.18 * force + .102 * slideTouch);
        drag.stroke(duration, -distance);
    }

    double position() const {
        const double t = falling ? move + .06 * move * (1. - move) : smoothStep(move);
        return lerp(from, destination, t);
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
        if (shortStop) falling = false;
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
            double before = position();
            move = min(1.0, move + elapsed * travel);
            double t = position();
            // The pitch dwells at each crown. The hand keeps moving, so
            // take the speed from its path before snapping the pitch.
            pitch = sliding ? t - 0.119 * sin(twoPi * t) : t;
            if (move == 1.0) pitch = destination;
            if (sliding) {
                double speed =
                    abs(t - before) / (elapsed * stoppedRatio(t - openNote(hand.course)));
                slideForce = speed / (speed + 26.0);
                drag.tension(speed, move, t, falling);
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
            // As the finger rolls off the string the fundamental keeps
            // moving. More of each higher mode rubs against the pad.
            const double smear = move < 1. && falling ? dt * travel * 1.63 * (1. - 1. / m.n) : 0.;
            m.tune(multiplier, load, stopped * dt * 35.2 + smear);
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
        if (age < 1.18) graze.press(plane, velocity, limit);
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
            if (thumb) surface = smoothStep((t - .38) / .62);
            double rise = sin(pi * (thumb ? t * t * t : t));
            signal.neck = fingerNeck * rise;
            signal.bridge = fingerBridge * rise;
            if (age + dt >= pressureTime) {
                double edge = smoothStep((hand.speed - 0.63) / 0.33);
                double hit =
                    hand.metal * force * (thumb ? 0.135 + 0.60 * edge : 0.60 + 0.45 * edge);
                knock += hit;
                rub += 0.08 * hit;
                if (thumb) glint += 0.40 * edge * hand.metal * force;
                heel.v = 2.34 * force * flatHand;
                shortWire.knock(.46);
            }
        } else {
            if (gesture < 1.0) hammerPulse();
            if (sliding || playingMute > .58) adjacent.stop();
            freeMotion(signal);
            const double spread = flatHand * (1. - smoothStep((age - pressureTime) / .0009));
            signal.neck *= 1. - spread;
            signal.bridge *= (1. - spread) * (1. - .32 * flatHand);
            // With a flat hand the heel takes some of the blow. It
            // rebounds below the note as the string dies under it.
            if (flatHand > 0.0 && age < 0.75) {
                double omega = twoPi * dt * (44.0 + 3.2 * hand.course);
                double returnStroke = heel.ring(omega, 0.0, 0.0, 0.192);
                signal.neck += returnStroke;
                signal.bridge += 0.48 * returnStroke;
            }
        }
        double grit = gritMix * grain.bipolar() + hand.variation * skin.bipolar();
        if (age < .125) shortWire.tick(signal, age, grit);
        if (age >= pressureTime) adjacent.tick(signal, age - pressureTime);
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
            if (age > pressureTime) glint *= 1.0 - dt * (105.0 - 63.0 * flatHand);
        }
        const double shift = slideLoad * drag.tick(slideForce, hand.metal * slideTouch, grit);
        // The moving hand is nearer the neck magnet.
        signal.neck += 1.35 * shift;
        signal.bridge += shift;
        lastGrain = grit;
        rub *= 1.0 - dt * 120.0;
        knock *= 1.0 - dt * 204.0;
        if (age < 1.18) swipe += graze.tick(grit, playingMute, age);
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
            envelope *= falling && move < 1. ? retreat : close;
            if (envelope < 0.00008) live = false;
        }
    }
};
