// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kChairs = 5;
constexpr int kVoices = 20;
constexpr int kArco = 0;
constexpr int kPizz = 1;
constexpr int kSpic = 2;
constexpr int kTrem = 3;

constexpr int kFullStrings = 0;
constexpr int kCelloSplit = 41;
constexpr int kViolaSplit = 54;
constexpr int kViolinSplit = 65;

int family(int choiceIndex, int key) {
    if (choiceIndex != kFullStrings) return choiceIndex;
    if (key < kCelloSplit) return kBass;
    if (key < kViolaSplit) return kCello;
    return key < kViolinSplit ? kViola : kViolin;
}

int chairCount(int part, int size) {
    if (size != 2) return size + 1;
    if (part <= kViolin) return 5;
    return part == kBass ? 3 : 4;
}

int stringIndex(int part, double midi) {
    const int interval = stringStep(part);
    return clamp(idiv(roundToInt(midi) - bottomKey(part), interval), 0, 3);
}

bool openString(int part, int key) {
    const int local = key - bottomKey(part);
    const int gap = stringStep(part);
    return local >= 0 && local <= 3 * gap && imod(local, gap) == 0;
}

double orchestraPan(int part) {
    if (part <= kViolin) return -0.31;
    if (part == kViola) return -0.07;
    return part == kCello ? 0.24 : 0.34;
}

double seat(int i, int count) {
    if (count == 1) return 0.0;
    return (2.0 * i) / (count - 1) - 1.0;
}

double softKnee(int part) {
    if (part == kSoloViolin) return 2475;
    if (part == kViolin) return 4090;
    if (part == kViola) return 2900;
    return part == kCello ? 1660 : 2690;
}

double attackScale(int part) {
    if (part == kSoloViolin) return 0.76;
    if (part == kViolin) return 2.84;
    if (part == kViola) return 1.18;
    return part == kCello ? 1.12 : 1.6;
}

double bowRate(int part, double dynamic) {
    const Array<double, 5> full = {1.1, 1.04, 0.94, 0.76, 0.79};
    const Array<double, 5> light = {1.08, 0.96, 0.82, 0.78, 0.77};
    return lerp(light[part], full[part], ease((dynamic - 0.35) / 0.51));
}

double positionOnNeck(int part, double key) { return ease((key - bottomKey(part) - 11.0) / 14.0); }

struct Touch {
    double pitch = 60.0;
    double dynamic = 0.0;
    double contact = 0.0;
    double rosin = 0.0;
    double vibrato = 0.0;
    double vibratoHz = 5.4;
    double bowTime = 3.8;
    double tremoloHz = 11.4;
    double scatter = 0.0;
    double volume = 1.0;
    double pan = 0.0;
};

struct Note {
    int part = kViolin;
    int count = 1;
    int style = 0;
    int key = 60;
    double age = 0.0;
    double lifting = -1.0;
    double release = 0.0;
    double rise = 0.0;
    double lift = 0.0;
    double edge = 0.0;
    double decay = 0.0;
    double stage = 0.0;
    double angle = 0.0;
    double trim = 1.0;
    double exponent = 1.72;
    double startKey = 60.0;
    double finger = 60.0;
    double transit = 0.0;
    double journey = 0.0;

    void begin(int instrument, int seats, int articulation, int midi, double velocity,
               double attackMs, double lengthMs, double snap, double damping) {
        key = midi;
        part = family(instrument, midi);
        count = chairCount(part, seats);
        if (part == kViolin && count == 1) part = kSoloViolin;
        style = articulation;
        stage = instrument == kFullStrings ? orchestraPan(part) : 0.0;
        const Array<double, 5> sideways = {0.84, 0.71, 0.2, 0.41, 0.63};
        angle = sideways[part];
        const Array<double, 5> seatLevel = {0.98, 1.045, 1.02, 0.99, 0.98};
        trim = instrument == kFullStrings ? seatLevel[part] : 1.0;
        // A bouncing bow gives up most of its energy at the first
        // contact. The short strokes span a smaller range of levels.
        exponent = style == kSpic ? 1.36 : 1.72;
        if (style == kPizz && part == kCello) exponent = 1.78;
        if (style == kSpic && part == kCello) exponent = 1.8;
        if (style == kPizz && part == kSoloViolin) exponent = 1.93;
        if (style == kTrem && (part == kViola || part == kCello)) exponent = 2.18;
        age = 0.0;
        lifting = -1.0;
        startKey = midi;
        finger = midi;
        transit = 0.0;
        journey = 0.0;
        lift = 0.0;
        edge = unit(snap + 0.44 * (velocity - 0.67));
        const double hz = clamp(mtof(midi), 32.0, 2200.0);
        const bool open = openString(part, key);
        // An unstopped string rings longer under the same hand.
        if (style == kSpic) {
            rise = lengthMs * 0.001 * (part == kSoloViolin ? 0.93 : (part == kBass ? 1.85 : 1.12));
            if (part == kViolin) rise *= 1.32;
            if (part == kCello) {
                rise *= 1.11;
                trim *= 1.16 - 0.42 * positionOnNeck(part, key);
            }
            decay = (0.1 + 0.36 * sqrt(24.0 / hz)) * (open ? 1.34 : 1.0);
            if (part == kBass) decay *= 2.22;
            if (part == kCello) decay *= 1.31 + 1.63 * ease((velocity - 0.36) / 0.52);
            decay = min(1.06, decay * exp2(3.0 * (0.40 - damping)));
        } else if (style == kPizz) {
            rise = 0.0;
            const Array<double, 5> down = {0.43, 0.81, 0.28, 0.17, 0.37};
            const Array<double, 5> reach = {0.27, 0.04, 0.07, 0.16, 0.05};
            angle = down[part] + reach[part] * positionOnNeck(part, key);
            const Array<double, 5> pull = {0.006, 0.021, 0.022, 0.015, 0.028};
            lift = pull[part] * (1.32 - 0.64 * edge);
            // Finger losses matter more as the speaking length shortens.
            const double length = 0.234 * pow(440.0 / hz, 0.76);
            decay = sqrt(length * length + 0.0042) * (open ? 1.36 : 1.0);
            if (part == kBass) decay *= 1.39;
            if (part == kCello) decay *= 0.76 + 0.30 * positionOnNeck(part, key);
            if (part == kViola) decay *= 0.82 + 0.12 * velocity;
            if (part == kViolin) decay *= 0.75;
            if (part == kSoloViolin) decay *= 1.10;
            decay = min(2.2, decay * exp2(3.1 * (0.40 - damping)));
        } else {
            const double scale = part == kBass ? 1.6 : (part == kViolin ? 2.67 : 4.6);
            rise = 0.00135 * attackMs * attackScale(part) * exp2((0.78 - velocity) * scale);
            if (part == kBass && style == kArco) {
                // The lower positions allow more bow to bear on the
                // string just as the first reflected waves arrive.
                rise *= 0.30 + 0.29 * ease((key - bottomKey(part) - 5.0) / 6.0);
                trim *= 0.92 + 0.22 * ease((key - bottomKey(part) - 3.0) / 6.0);
            }
            if (part == kSoloViolin && style == kArco) rise *= 1.07;
            if (style == kTrem) {
                const Array<double, 5> light = {0.78, 1.31, 2.06, 1.1, 0.71};
                const Array<double, 5> hard = {0.82, 0.59, 1.34, 1.1, 1.02};
                const double press = lerp(light[part], hard[part], ease((velocity - 0.35) / 0.52));
                rise =
                    press * attackMs * 0.00056 * attackScale(part) * exp2(1.5 * (0.78 - velocity));
            }
            decay = 0.0;
        }
    }

    void join(int midi, double shiftMs) {
        startKey = finger;
        key = midi;
        transit = 0.0;
        journey = shiftMs * 0.001 * (0.48 + 0.076 * min(abs(key - startKey), 12.0));
    }

    void advance(double dt) {
        age += dt;
        transit += dt;
        if (lifting >= 0.0) lifting += dt;
    }

    double fade() const {
        double left = 1.0;
        if (style == kPizz || style == kSpic)
            left = min(left, (rise + 0.056 + 3.0 * decay - age) / 0.057);
        if (lifting >= 0.0 && style != kSpic)
            left = min(left, (0.055 + 3.0 * release - lifting) / 0.055);
        return ease(left);
    }

    double energy() const {
        if (style == kSpic || style == kPizz)
            return exp(-4.6 * max(0.0, age - rise - 0.05) / decay);
        return lifting <= 0.0 ? 1.0 : exp(-4.6 * lifting / release);
    }

    double bowWeight(double strength) const {
        if (style == kPizz && part == kCello) {
            const double time = max(0.0, age - lift);
            return 0.76 + 0.74 * exp(-time / 0.082);
        }
        if (style != kArco) return 1.0;
        // The catch and the longer swell have different time scales.
        // A forte cello leans into the catch. A soft violin section
        // continues gathering weight well after its strings speak.
        const Array<double, 5> softCatch = {-3.5, -1.0, -7.0, -8.0, 3.0};
        const Array<double, 5> hardCatch = {1.5, -1.0, 5.9, 8.4, 5.4};
        const Array<double, 5> softDraw = {-8.5, -9.5, -4.1, -2.3, -1.6};
        const Array<double, 5> hardDraw = {0.0, -2.8, 1.1, 0.4, 0.1};
        const Array<double, 5> length = {1.7, 1.68, 1.17, 0.92, 1.0};
        const double strong = ease((strength - 0.35) / 0.51);
        const double first = exp(-age / clamp(rise * 0.18, 0.004, 0.12));
        const double draw = exp(-age / clamp(rise * length[part], 0.018, 1.8));
        return dbToGain(first * lerp(softCatch[part], hardCatch[part], strong) +
                        draw * lerp(softDraw[part], hardDraw[part], strong));
    }
};

struct Gesture {
    double age = 0.0;
    double attack = 0.0;
    double crossing = 0.0;
    double contactChange = 0.0;
    double turning = 0.0;
    double landing = 0.0;
    double high = 0.0;
    double wristForce = 0.0;
};

struct Player {
    String wire;
    Random hand;
    bool started = false;
    double delay = 0.0;
    double shade = 0.0;
    double sway = 0.0;
    double drift = 0.0;
    double flex = 0.0;
    double weight = 0.0;
    double wobble = 0.0;
    double pulse = 0.0;
    double depth = 0.0;
    double onset = 0.0;
    double change = 0.0;
    double stretch = 0.0;
    double lean = 0.0;
    double startCents = 0.0;
    double error = 0.0;
    double tip = 0.0;
    double gainL = 0.0;
    double gainR = 0.0;
    double direction = 1.0;
    double handStart = 60.0;
    double finger = 60.0;
    double moveTime = 0.0;
    double moveDelay = 0.0;
    double emphasis = 0.0;

    void begin(const Note& n, int index, int seed, const Touch& t) {
        hand.seed(seed);
        started = false;
        finger = n.key;
        handStart = finger;
        moveTime = 0.0;
        moveDelay = 0.0;
        emphasis = 0.0;
        const double chair = seat(index, n.count);
        const double spread =
            n.part <= kViolin ? 0.91 : (n.style == kPizz ? (n.part == kViola ? 0.44 : 0.22) : 0.66);
        const double pan = clamp(n.stage + spread * chair, -0.93, 0.93);
        const double scatter = t.scatter;
        const double late = n.style == kPizz
                                ? (n.part == kViolin ? 0.078 : 0.055)
                                : (n.style == kSpic && n.part == kViolin ? 0.073 : 0.043);
        const double window = late * scatter * 1.5;
        delay = n.count == 1 ? 0.0 : window * hand.next();
        if (n.style == kPizz && index == idiv(n.count, 2)) delay *= 0.09;
        if (n.style == kTrem) delay *= 0.69;
        // A section normally adds power. Nearly simultaneous plucks
        // push in the same direction and their amplitudes add instead.
        const double cycles = window * mtof(t.pitch);
        const double overlap =
            n.style == kPizz ? (n.count - 1) / (1.0 + 4.8 * cycles * cycles) : 0.0;
        const double trim = 1.0 / sqrt(n.count * (1.0 + pan * pan) * (1.0 + overlap));
        gainL = (1.0 - pan) * trim;
        gainR = (1.0 + pan) * trim;
        error = n.count == 1 ? 0.0 : 5.2 * hand.bipolar() + 3.5 * chair;
        startCents = -3.0 + 13.0 * hand.bipolar();
        onset = n.rise * (1.0 + 0.28 * scatter * hand.bipolar());
        shade = 0.065 * hand.bipolar();
        pulse = hand.next();
        wobble = 1.0 + 0.116 * hand.bipolar();
        depth = 1.0 + 0.22 * hand.bipolar();
        stretch = 1.0 + 0.12 * hand.bipolar();
        lean = 1.0;
        change = n.style == kTrem ? 0.038 + 0.13 * hand.next() : 0.08 + 0.33 * hand.next();
        direction = hand.bipolar() < 0.0 ? 1.0 : -1.0;
        sway = 0.0;
        drift = 0.0;
        flex = 0.0;
        weight = 0.0;
        // A row of players can release the same note at different angles.
        // The fingertip's edge sets both the displacement and the brief rub.
        const double phase = hand.next();
        tip = unit(n.edge + 0.26 * scatter * (2.0 * phase - 1.0));
        const double pluck = n.style == kPizz ? 1.0 + scatter * (depth - 1.0) : 0.0;
        const double mobility = n.part == kBass ? 315.0 : (n.part == kCello ? 660.0 : 1470.0);
        wire.begin((seed & 0x03FFFFFF) * 17 + 89, unit(t.contact + shade), mtof(t.pitch), pluck,
                   phase, n.lift, tip, mobility, positionOnNeck(n.part, n.key));
    }

    void join(const Note& n, double amount, bool cross) {
        // On a new string the next finger can be down before the bow
        // crosses. Notes stopped on the same string keep more of the slide.
        handStart = cross ? lerp(n.key, finger, ease(n.journey / 0.14)) : finger;
        const double stagger = n.count == 1 ? 0.0 : amount * hand.next();
        moveTime = n.journey * (cross ? 0.56 : 1.0) * (1.0 + amount * 0.24 * hand.bipolar());
        moveDelay = (0.004 + 0.017 * stagger) * unit(n.journey / 0.022);
        emphasis = cross ? 1.0 : 0.64;
        if (cross) {
            started = false;
            wire.mount(hand.next());
            moveDelay *= 0.59;
        }
    }

    void moveHand(const Note& n, Gesture& g, double dt) {
        // Separate, mean-reverting motions for the finger and the arm.
        const double wind = sqrt(6.0 * dt) * hand.bipolar();
        const double flutter = sqrt(115.0 * dt) * hand.bipolar();
        drift += wind - 3.0 * dt * drift;
        flex += flutter - 56.0 * dt * flex;
        sway += 8.0 * dt * (drift - sway);
        weight += 18.0 * dt * (flex - weight);
        const double u = n.transit - moveDelay;
        const double slide = moveTime > 0.0 ? ease(u / moveTime) : 1.0;
        finger = lerp(handStart, n.key, slide);
        const double landingTime = u - moveTime;
        const double tapTime = abs(landingTime);
        g.contactChange = emphasis * exp(-tapTime / (landingTime < 0.0 ? 0.008 : 0.021));
        g.crossing = max(g.contactChange, 4.0 * slide * (1.0 - slide));
    }

    double turnBow(const Note& n, const Touch& t, double dt) {
        if (n.style == kPizz || n.style == kSpic) return 0.0;
        const bool trem = n.style == kTrem;
        const double bowHz = trem ? t.tremoloHz * bowRate(n.part, t.dynamic)
                                  : (0.422 + 0.817 * t.dynamic) / t.bowTime;
        const double haste = trem ? 0.19 * t.scatter : 0.076;
        change += dt * bowHz * stretch * clamp(1.0 + haste * sway, 0.64, 1.39);
        if (change >= 1.0) {
            change -= 1.0;
            direction = -direction;
            // Reverse the corner as the bow reverses. Half a cycle
            // keeps the first mode moving in the same direction.
            wire.phase += 0.5 + (trem ? 0.452 : 0.141) * hand.bipolar();
            if (wire.phase >= 1.0) wire.phase -= 1.0;
            // Short returns vary more from stroke to stroke. The
            // player's arm balances stroke length against weight.
            stretch = 1.0 + (trem ? 0.105 + 0.23 * t.scatter : 0.135) * hand.bipolar();
            lean = 1.0 + (trem ? 0.45 : 0.12) * hand.bipolar();
            if (trem) lean -= 0.28 * (stretch - 1.0);
        }
        const double turnTime = min(change, 1.0 - change) / bowHz;
        return 1.0 - ease(turnTime / (trem ? 0.042 : 0.065));
    }

    double vibrate(const Note& n, const Touch& t, Gesture& g, double dt, double freedom) {
        const double vibAge = ease((g.age - 0.054) / (0.42 - 0.23 * t.dynamic));
        const double reg = clamp((n.key - bottomKey(n.part)) / 24.0, 0.0, 1.0);
        const double pace = (n.part == kBass ? 0.73 : (n.part == kViolin ? 0.89 : 0.99)) *
                            (1.0 - 0.16 * max(0.0, 0.86 - t.dynamic));
        const double speed =
            t.vibratoHz * pace * wobble * (1.0 + t.scatter * (0.156 * sway + 0.061 * flex));
        pulse += speed * dt * (0.91 + 0.15 * reg);
        if (pulse >= 1.0) pulse -= 1.0;
        const double wave = sin(twoPi * pulse) + 0.097 * sin(2.0 * twoPi * pulse + 0.6);
        const double amount =
            n.part == kBass ? 0.31
                            : (n.part == kSoloViolin ? 0.91 : (n.part == kViolin ? 0.94 : 0.83));
        const double hand = n.part == kSoloViolin ? 0.69 + 0.49 * reg : 0.51 + 0.67 * reg;
        const double depthScale = amount * hand * (0.27 + t.dynamic * 0.86);
        const double wrist = t.vibrato * depthScale * depth * freedom;
        const double arm = clamp(1.0 + 0.48 * sway + 0.23 * weight, 0.31, 1.51);
        // The solo takes put most of the friction change near peak
        // finger speed, about a quarter cycle from peak displacement.
        double rolling = wave;
        if (n.part == kSoloViolin) rolling = 0.17 * wave + 0.79 * cos(twoPi * pulse);
        if (n.part == kBass) rolling = -0.47 * wave + 0.88 * cos(twoPi * pulse);
        g.wristForce = clamp(wrist / 15.0, 0.0, 1.2) * rolling * vibAge;
        return wrist * wave * vibAge * (n.style == kTrem ? 0.54 : 1.0) * arm *
               (1.0 - 0.79 * g.crossing);
    }

    double frequency(const Note& n, const Touch& t, Gesture& g, double dt) {
        const bool pluck = n.style == kPizz;
        const bool shortBow = n.style == kSpic;
        // Higher open pitches can also be stopped on the next lower
        // string. At the bottom only motion of the whole instrument remains.
        const double freedom = n.key == bottomKey(n.part) ? 0.14 : 1.0;
        const double live = pluck || shortBow ? 0.0 : vibrate(n, t, g, dt, freedom);
        const double entry = pluck ? 5.0 * t.dynamic + startCents * (n.part >= kCello ? 2.83 : 1.64)
                                   : 1.4 * startCents + 15.5 * weight;
        const double spring = shortBow ? 1.36 * (1.0 - g.attack) * startCents + 9.0 * weight : 0.0;
        // A stopped note settles into position, then the hand drifts as
        // weight shifts along the bow. On a long bass string the larger
        // excursions come later than the small movement of the wrist.
        const double roaming = n.part == kBass
                                   ? (6.9 + 8.3 * t.dynamic) * ease((g.age - 0.25) / 1.7)
                                   : (n.count == 1 ? 2.0 + 10.0 * t.dynamic * t.dynamic : 2.1);
        const double reach = pluck || shortBow ? 3.4 : 3.4 + roaming * freedom;
        const double tuning = pluck ? 1.74 * error : error;
        const double bend =
            t.scatter * (tuning + reach * drift + 0.89 * flex + g.landing * entry + spring);
        return mtof(t.pitch + (finger - n.finger) + (live + bend) * 0.01);
    }

    void pluckString(const Note& n, const Gesture& g, double hz, Excitation& x) const {
        x.grip = 0.0;
        const double noiseTime = abs(g.age - n.lift);
        const Array<double, 5> winding = {0.11, 0.28, 0.21, 0.054, 0.215};
        const double tap =
            winding[n.part] + 0.34 * (n.part == kSoloViolin ? ease((finger - 60) / 12.0) : g.high);
        x.grain = tap * (0.26 + 1.35 * tip) * ease(g.age / 0.002) * exp(-noiseTime * 56);
        if (n.part == kCello) {
            // A sharp fingertip can hit a nearly stopped string against
            // the fingerboard. Clearance falls towards the bridge.
            const double hit = ease((tip - 0.31) / 0.36) * sqrt(g.high);
            x.direct = (0.012 + 0.46 * hit) * ease(g.age / 0.003) * exp(-noiseTime * 84);
            x.bite = 0.64 * (0.24 + 1.18 * tip);
            x.edge = 0.04 + 0.39 * hit;
            x.grain *= 0.96 + 1.29 * hit;
        }
        if (n.lifting >= 0.0 && g.age > 0.048) x.decay = min(x.decay, n.release * 1.3);
        const Array<double, 5> response = {1.0, 1.0, 0.94, 0.82, 0.75};
        x.cutoff = max(hz * 2.2, (860.0 + 3600.0 * x.contact) * response[n.part]);
        x.cutoff *= (0.71 + 0.48 * g.high) * ((n.part == kCello ? 0.44 : 0.56) + 0.64 * tip);
    }

    void drawBow(const Note& n, const Touch& t, const Gesture& g, Excitation& x) const {
        const bool shortBow = n.style == kSpic;
        const bool trem = n.style == kTrem;
        const double intro = ease(g.age * 165.0);
        if (shortBow) {
            if (n.part == kCello) {
                // The low cello string speaks early under a bouncing bow.
                // Its second and third modes ring on after the hair leaves.
                x.grip = 1.0 - ease((g.attack - 0.78) / 0.22);
                x.speed = ease(g.attack * (3.9 - 1.28 * g.high)) * (1.28 - 0.35 * g.attack);
                x.flexure = 0.072 + 0.21 * g.high;
            } else {
                x.grip = 1.0 - ease((g.attack - 0.61) / 0.39);
                x.speed = ease(g.attack * 2.25) * (1.31 - 0.62 * g.attack);
            }
        } else {
            x.decay = max(0.04, n.release);
            if (n.lifting >= 0.0) x.grip = 1.0 - ease(n.lifting / 0.023);
            const double build = (0.48 * sqrt(g.attack) + 0.52 * ease(g.attack)) * intro;
            const double fall = trem ? (n.count == 1 ? 0.42 : 0.58) : 0.54;
            const double turn = 1.0 - fall * g.turning;
            const double bowTravel = sin(pi * change);
            const double weightShift = 1.0 + (lean - 1.0) * t.scatter;
            const double first = exp(-g.age * 5.1);
            const double accent = n.count == 1 ? 0.47 : 0.94;
            x.speed = build * turn * weightShift *
                      (trem ? 1.13 + accent * first : 0.89 + 0.19 * bowTravel);
            // Bow weight comes off for the change of direction. A
            // moment of free motion precedes the next catch.
            x.grip *= 1.0 - (trem ? fall : 0.39) * g.turning;
        }
        const double accent = 0.18 * t.dynamic * g.landing * intro;
        const double breath = (n.count == 1 ? 0.76 : 0.54) * (n.part == kBass ? 0.64 : 1.0) *
                              (1.0 + 1.31 * (1.0 - t.dynamic));
        const double activity = n.part == kSoloViolin ? 0.53 : n.part == kBass ? 0.58 : 1.0;
        const double movement = 1.0 + t.scatter * breath * activity * (0.41 * sway + 0.22 * weight);
        x.speed = direction * (x.speed + accent) * clamp(movement, 0.54, 1.52) *
                  (1.0 - 0.42 * g.crossing);
        // A fresh catch has irregular slips. The smaller sustained
        // scrape follows the bow through its turns and finger changes.
        const double texture = n.part == kBass ? 0.153 : (n.part == kCello ? 0.86 : 1.0);
        const double softness = 1.0 - t.dynamic;
        const double rub = (0.16 + 1.12 * softness * softness) * texture;
        const Array<double, 5> start = {1.07, 0.29, 1.38, 1.38, 0.63};
        double catchNoise = start[n.part];
        double rough = trem ? 0.41 : 0.0;
        if (shortBow) {
            catchNoise = n.part == kBass ? 0.89 : 1.53;
            rough = 0.25;
            if (n.part == kCello) {
                catchNoise = (1.36 + 0.57 * g.high) * ease(g.age / 0.019);
                rough = 0.38 + 0.39 * g.high;
            }
        }
        x.grain = t.rosin * intro * x.grip *
                  ((rub + rough) * abs(x.speed) + catchNoise * g.landing +
                   (trem ? 1.32 : 0.68) * g.turning + 0.94 * g.contactChange);
    }

    void bowTone(const Note& n, const Touch& t, const Gesture& g, Excitation& x) const {
        const bool shortBow = n.style == kSpic;
        const bool trem = n.style == kTrem;
        x.cutoff = softKnee(n.part) * exp2(4.1 * (t.dynamic - 0.35) + 4.0 * (x.contact - 0.46));
        if (n.style == kArco && (n.part == kViolin || n.part == kCello)) {
            const double opening = n.part == kViolin ? 0.082 : 0.27;
            x.cutoff *= lerp(opening, 1.0, ease(g.age / clamp(onset, 0.008, 0.173)));
        }
        if (shortBow) {
            if (n.part == kCello)
                x.cutoff *= 0.32 + 1.27 * ease((finger - bottomKey(n.part) - 8.0) / 11.0);
            else
                x.cutoff *= n.part == kSoloViolin ? 0.68 : (n.part == kViolin ? 0.96 : 1.14);
        }
        if (trem) x.cutoff *= 1.78;
        double push = 0.0;
        if (shortBow && n.part == kCello) push = 1.03;
        if (trem) push = n.part == kCello ? 0.76 : 0.27;
        if (n.part == kCello && shortBow) {
            x.bite = 1.80 * (0.35 + t.dynamic);
            x.cutoff *= 0.58;
        }
        if (n.part == kBass && n.style == kArco) {
            x.bite = 0.87;
            x.direct = 0.10 + 0.09 * g.landing;
        }
        if (n.part == kViolin && trem) {
            x.cutoff *= 0.76;
            x.bite = 0.19;
        }
        const double pointShare = n.part == kSoloViolin ? 0.20 : 0.079;
        const double base =
            n.part == kBass ? (n.style == kArco ? 0.13 : -0.04) : (n.part == kViola ? 0.10 : 0.13);
        x.load = clamp(base + push + 0.73 * (x.contact - 0.46) + 0.29 * (t.dynamic - 0.54) +
                           pointShare * g.wristForce + 0.37 * g.landing,
                       -0.28, 1.46);
        const double large = n.part >= kCello ? 1.0 : 0.0;
        const double reset = trem ? g.turning : (shortBow ? 0.61 : 0.74 * g.turning);
        const double scrape = min(1.0, g.landing + reset + 0.49 * g.crossing);
        const double tremor = clamp(flex - weight, -1.4, 1.4);
        const double drag = n.part == kCello ? 0.011 : n.part == kBass ? 0.003 : 0.005;
        const double shudder =
            n.part == kCello ? (trem ? 0.21 : (shortBow ? 0.21 * g.high : 0.0)) : 0.0;
        x.warp = t.rosin * tremor *
                 (drag + ((n.part == kBass ? 0.087 : 0.149 + 0.127 * large) + shudder) * scrape);
        const double edge = shortBow && n.part <= kViola ? 0.055 : 0.14;
        x.secondSlip = (edge + 0.064 * large + 0.085 * weight) * scrape;
        const double kick =
            (n.part == kCello && n.style == kArco ? 0.29 : 0.21 + 0.69 * large) * scrape;
        // Stopping high on the string shortens the radiating length and
        // leaves more of each slip's upper partials in the bridge force.
        const double fibre =
            n.part == kCello ? 0.11 + 0.95 * g.high : (n.part == kSoloViolin ? 0.22 : 0.0);
        const double changeTone =
            (n.count == 1 ? 0.83 : 0.22) * (weight + sway * 0.54 + 0.62 * g.wristForce);
        const double registerGain = n.part <= kViola ? g.high * 0.38 : 0.0;
        const Array<double, 5> struck = {-0.27, -0.06, -0.27, -0.12, -0.18};
        const Array<double, 5> sustained = {0.0, 0.13, 0.22, 0.0, 0.22};
        double edgeGain = sustained[n.part] * (n.part == kViolin ? 1.0 - g.high : 1.0);
        if (shortBow) edgeGain = struck[n.part];
        if (trem) edgeGain = n.part == kBass ? 0.0 : n.part == kViolin ? -0.012 : 0.15;
        x.edge =
            clamp(kick + fibre + registerGain + edgeGain + t.scatter * changeTone, -0.37, 1.67);
    }

    void follow(const Note& n, const Touch& t, double dt, double step) {
        Gesture g;
        g.age = n.age - delay;
        if (g.age < 0.0 || (!started && n.transit < moveDelay)) return;
        moveHand(n, g, dt);
        g.high = positionOnNeck(n.part, finger);
        g.attack = n.style == kPizz ? 1.0 : unit(g.age / onset);
        g.landing = n.style == kPizz ? exp(-max(0.0, g.age - n.lift) / 0.064)
                                     : exp(-g.age / (0.027 + 0.018 * (1.0 - t.dynamic)));
        Excitation x;
        x.pressure = t.dynamic;
        x.decay = n.decay;
        const double driftWidth = n.part == kSoloViolin ? 0.21 : 0.114;
        const double path = n.style == kArco ? 0.16 * direction * (change - 0.5) : 0.0;
        x.contact = unit(t.contact + t.scatter * (shade + driftWidth * sway + 0.050 * weight +
                                                  0.025 * flex + path));
        g.turning = turnBow(n, t, dt);
        const double hz = frequency(n, t, g, dt);
        if (n.style == kPizz)
            pluckString(n, g, hz, x);
        else {
            drawBow(n, t, g, x);
            bowTone(n, t, g, x);
        }
        wire.tune(hz, x, step, !started);
        started = true;
    }
};

struct Desk {
    Array<Player, kChairs> strings;
    Array<History, 2> memory;
    Crossing previous;
    double rate = 0.0;
    int live = 0;
    Note note;
    Touch touch;
    Motion left;
    Motion right;
    Motion effort;
    int remaining = 0;
    bool active = false;

    void prepare(double sr) {
        rate = sr;
        for (History& h : memory) h.prepare(roundToInt(rate / 28.0) + 4);
        for (Player& p : strings) p.wire.prepare(rate);
    }

    void start(int seed, const Touch& first) {
        remaining = 0;
        touch = first;
        previous.left = 0;
        memory[live].count = 0;
        active = true;
        for (int i = 0; i < note.count; ++i) strings[i].begin(note, i, seed + 9011 * i, first);
    }

    int latest() const { return previous.left > 0 && memory[live].count == 0 ? 1 - live : live; }

    void join(int key, double shiftMs) {
        bool cross = stringIndex(note.part, note.finger) != stringIndex(note.part, key);
        if (cross) {
            cross = previous.begin(memory[live], rate, mtof(touch.pitch),
                                   openString(note.part, note.key));
            if (cross) {
                live = 1 - live;
                memory[live].count = 0;
                remaining = 0;
            }
        }
        note.join(key, shiftMs);
        for (int k = 0; k < note.count; ++k) strings[k].join(note, touch.scatter, cross);
    }

    void render(int first, int length, Bridge& bridge) {
        for (int i = first; i < first + length; ++i) {
            double a = 0.0;
            double b = 0.0;
            double contactA = 0.0, contactB = 0.0;
            for (int k = 0; k < note.count; ++k) {
                Player& player = strings[k];
                if (!player.started) continue;
                const double x = player.wire.next();
                a += x * player.gainL;
                b += x * player.gainR;
                contactA += player.wire.direct * player.gainL;
                contactB += player.wire.direct * player.gainR;
            }
            const double l = left.advance(), r = right.advance();
            a *= l;
            b *= r;
            bridge.contactL[i] += contactA * l;
            bridge.contactR[i] += contactB * r;
            if (previous.left > 0) previous.release(memory[1 - live], a, b);
            bridge.left[i] += a;
            bridge.right[i] += b;
            const double energy = effort.advance();
            bridge.effort[i] += energy;
            bridge.lateral[i] += energy * note.angle;
            memory[live].push(a, b);
        }
        remaining -= length;
    }
};
