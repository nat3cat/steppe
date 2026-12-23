// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Air in motion. The travelling wave carries the entire sound, including
// the incoherent flow at the aperture and the impact of the tongue.

struct JetNoise {
    Biquad band;
    double gain = 0.0;

    // Unit rms for uniform noise from -1 to 1 at every sampling rate.
    void tune(double hz, double q, double sr) {
        const double f = min(0.43 * sr, hz);
        const double a = sin(twoPi * f / sr) / (2.0 * q);
        gain = sqrt(3.0 * (1.0 + a) / a);
        band.clear();
        band.bandpass(f, q);
    }
    double next(double x) { return gain * band.process(x); }
};

struct Column {
    Array<BoreMode, kModes> modes;
    DelayLine roundTrip;
    JetNoise rush;
    JetNoise hiss;
    JetNoise pad;
    Biquad falloff;
    Random turbulent;
    int count = 0;
    int family = 0;
    double sr = 0.0;
    double times = 1.0;
    double reflection = 0.0;
    double pole = 0.0;
    double lag = 0.0;
    double wave = 0.0;
    double power = 0.0;
    double follow = 0.0;
    double phase = 0.0;
    double increment = 0.0;
    double frequencyStep = 0.0;
    double lowerPhase = 0.0;
    double lowerRatio = 0.0;
    double coupling = 0.0;
    double couplingStep = 0.0;
    double distance = 0.0;
    double distanceStep = 0.0;
    double level = 0.0;
    double levelStep = 0.0;
    double air = 0.0;
    double airStep = 0.0;
    double clack = 0.0;
    double clickStep = 0.0;
    double angle = 0.0;
    double angleStep = 0.0;
    double left = 0.0;
    double right = 0.0;
    double highShare = 0.0;
    double fade = 0.0;
    double fadeStep = 0.0;

    void prepare(double rate) {
        sr = rate;
        roundTrip.prepare(ceilToInt(0.04 * sr) + 4);
        follow = 1.0 - exp(-1.0 / (0.024 * sr));
    }

    double path(double hz) const {
        // One sample is already in the line. Remove the wall filter's
        // phase delay too so the first mode sits on the playing pitch.
        return clamp(sr * times / hz - 1.0 - lag, 2.0, 0.04 * sr);
    }

    // In a settled wave, the valve supplies only what the pipe loses. The
    // round trip is negative for a single reed, even when it overblows a
    // twelfth. Higher even modes must then come from the valve alone.
    double replacement(double hz, double delay) const {
        const double w = twoPi * hz / sr;
        const double re = 1.0 - pole * cos(w);
        const double im = pole * sin(w);
        const double a = reflection * (1.0 - pole);
        return sqrt((square(re - a * cos(w * delay)) + square(im + a * sin(w * delay))) /
                    (re * re + im * im));
    }

    void open(int wind, int note, int seed) {
        family = wind;
        const double key = clamp(note, bottomKey(wind), topKey(wind));
        const double geometry = mtof(key);
        const double fundamental = mtof(note);
        const bool single = wind == kClarinet;
        const bool bass = wind == kBassoon;
        const bool piccolo = wind == kPiccolo;
        const bool jet = wind < kClarinet;
        const double wallHz = bass ? 2150.0 : (piccolo ? 6400.0 : (single ? 3300.0 : 4350.0));
        pole = exp(-twoPi * min(0.42 * sr, wallHz) / sr);
        const double w = twoPi * min(fundamental, 0.445 * sr) / sr;
        lag = atan2(pole * sin(w), 1.0 - pole * cos(w)) / w;
        times = single ? (key < 71 ? 0.5 : 1.5) : 1.0;
        if (wind == kFlute && key >= 74) times = key < 88 ? 2.0 : 3.0;
        if (piccolo && key >= 88) times = key < 100 ? 2.0 : 3.0;
        if (wind == kOboe && key >= 74) times = 2.0;
        if (bass && key >= 53) times = key < 62 ? 2.0 : 3.0;
        distance = path(fundamental);
        // Bound a returning wave including the worst case gain of a
        // fractional read. A low note makes fewer trips in a given time.
        const double decay = bass ? 0.020 : (single ? 0.013 : 0.009);
        reflection = (single ? -1.0 : 1.0) * min(0.765, exp(-times / (fundamental * decay)));
        count = clamp(ceilToInt(min(bass ? 6000.0 : 13500.0, 0.54 * sr) / fundamental), 1, kModes);
        turbulent.seed(seed);
        for (int i = 0; i < count; ++i) {
            BoreMode& m = modes[i];
            const double hz = fundamental * (i + 1);
            const double scatter = 1.5 * sin(0.57 * key * (i + 1));
            m.design(wind, i + 1, geometry * (i + 1), key, scatter);
            m.feed = replacement(hz, distance + 1.0);
            // The off-axis ray comes straight from the vent. It should
            // include the settled column's gain even at a narrow mode.
            m.side /= max(0.32, m.feed);
        }
        rush.tune(bass ? 810.0 : (piccolo ? 3300.0 : (single ? 1450.0 : 2070.0)), 1.15, sr);
        hiss.tune(bass ? 2350.0 : (piccolo ? 7100.0 : (single ? 3100.0 : 4650.0)), 0.92, sr);
        pad.tune((bass ? 390.0 : (jet ? 1490.0 : 810.0)) + 0.27 * geometry, 2.6, sr);
        highShare = bass ? 0.16 : (piccolo ? 0.91 : (jet ? 0.33 : 0.58));
        const double airCut = bass ? 2800.0 : (piccolo ? 8900.0 : (jet ? 6000.0 : 6800.0));
        falloff.clear();
        falloff.lowpass(min(airCut, 0.41 * sr), 0.66);
        roundTrip.clear();
        wave = 0.0;
        power = 0.0;
        phase = turbulent.next() * twoPi;
        lowerPhase = phase / times;
        lowerRatio = (1.0 + 0.021 * sin(key * 0.72)) / times;
        coupling = 0.0;
        increment = w;
        level = 0.0;
        air = 0.0;
        clack = 0.0;
        angle = 0.0;
        fade = 0.0;
    }

    // The formants are fixed by the fingering. Pressure, lip tension and
    // changes of pitch inside that fingering move continuously.
    void drive(int frames, double hz, double amplitude, double blowing, double tilt, double offset,
               double noise, double mechanism, double output, double pan, double under) {
        const double inv = 1.0 / frames;
        const double pitch = min(hz, 0.445 * sr);
        frequencyStep = (twoPi * pitch / sr - increment) * inv;
        distanceStep = (path(pitch) - distance) * inv;
        // Pan multiplies by (1 - pan) and (1 + pan) below. Keep the
        // sum of their squared gains constant as a note moves across.
        levelStep = (output / sqrt(1.0 + pan * pan) - level) * inv;
        airStep = (noise - air) * inv;
        clickStep = (mechanism - clack) * inv;
        angleStep = (pan - angle) * inv;
        // The main series tapers to zero at 0.45 of the host rate.
        // Leave the sidebands of the slower motion the remaining space.
        const double margin = 1.0 - crossing(pitch * lowerRatio / sr, 0.035, 0.049);
        couplingStep = (under * margin - coupling) * inv;
        const double force = (blowing - 0.625) / 0.55;
        double total = 0.0;
        for (int i = 0; i < count; ++i) {
            BoreMode& m = modes[i];
            const double x =
                dbToGain(m.loss + force * m.slope + tilt * m.tilt + offset * m.sensitivity);
            total += x * x;
            const double taper = 1.0 - crossing(pitch * (i + 1) / sr, 0.365, 0.45);
            m.aim = m.feed * x * taper;
        }
        const double amount = amplitude / sqrt(max(1.0e-16, total));
        for (int i = 0; i < count; ++i) {
            BoreMode& m = modes[i];
            m.move(amount * m.aim, offset, inv);
        }
    }

    // A key change leaves a little energy in the old column. Let it speak
    // at the old pitch while a new column fills under the same breath.
    void retire(double seconds) {
        fade = 1.0;
        fadeStep = 1.0 / (sr * seconds);
        frequencyStep = 0.0;
        distanceStep = 0.0;
        levelStep = 0.0;
        airStep = 0.0;
        clickStep = 0.0;
        angleStep = 0.0;
        couplingStep = 0.0;
        for (int i = 0; i < count; ++i) {
            modes[i].realStep = 0.0;
            modes[i].imagStep = 0.0;
        }
    }

    double remaining() const {
        if (fade <= 0.0) return 0.0;
        return square(ease(fade) * level) * (power + square(air) + square(clack));
    }

    void shorten(double seconds) {
        if (fade > 0.0) fadeStep = max(fadeStep, fade / (sr * seconds));
    }

    void next(double width) {
        const double c = cos(phase);
        const double s = sin(phase);
        double re = c;
        double im = s;
        double source = 0.0;
        double side = 0.0;
        // All the modes are locked to one physical period, including in a
        // bend. Form complex powers afresh each frame so they cannot drift.
        for (int i = 0; i < count; ++i) {
            BoreMode& m = modes[i];
            m.real += m.realStep;
            m.imag += m.imagStep;
            source += re * m.real - im * m.imag;
            side += m.side * (im * m.real + re * m.imag);
            const double nextRe = re * c - im * s;
            im = im * c + re * s;
            re = nextRe;
        }
        // Overblowing takes a few trips to lock. The residual motion
        // changes the opening at the spacing of the tube's resonances.
        // This produces the half or third orders around the played modes.
        // They too must pass through the bore before reaching the listener.
        coupling += couplingStep;
        if (coupling > 0.000003) {
            source *= 1.0 + coupling * sin(lowerPhase);
            lowerPhase += increment * lowerRatio;
            if (lowerPhase >= twoPi) lowerPhase -= twoPi;
        }
        increment += frequencyStep;
        phase += increment;
        if (phase >= twoPi) phase -= twoPi;
        distance += distanceStep;
        level += levelStep;
        air += airStep;
        clack += clickStep;
        angle += angleStep;
        const double jet = rush.next(turbulent.bipolar());
        const double breath = hiss.next(turbulent.bipolar());
        const double key = pad.next(turbulent.bipolar());
        // Shear is greatest where the jet crosses the lip. In a reed the
        // fluctuating flow follows the one opening in each cycle instead.
        const double opening = family < kClarinet ? 1.26 - 0.66 * s * s : 0.92 + 0.51 * c;
        const double turbulence = falloff.process(jet + highShare * breath) * air * opening;
        wave += (1.0 - pole) * (roundTrip.read(distance) - wave);
        const double pressure = source + turbulence + reflection * wave;
        roundTrip.push(pressure);
        power += follow * (2.0 * pressure * pressure - power);
        const double center = pressure + clack * key;
        const double difference = width * (side + 0.4 * air * breath);
        left = level * (1.0 - angle) * (center + difference);
        right = level * (1.0 + angle) * (center - difference);
    }
};
