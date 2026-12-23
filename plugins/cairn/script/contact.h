// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A stick touching the plate briefly compresses the wood and springs
// back. The direct pressure is proportional to the second derivative of
// this displacement. The two overheads hear the pulse at different times.
struct Impact {
    int age = 0;
    int span = 0;
    int distance = 0;
    double level = 0.0;
    double second = 0.0;
    bool fromRight = true;
    double flight = 2.0;
    double advance = 0.0;
    double centre = 0.0;
    double excursion = 0.0;
    double phase = 0.0;
    double radius = 0.0;
    double delay = 0.0;
    double opposite = 0.14;
    double travel = 0.0;
    double tone = 0.0;
    double bend = 0.0;
    double stiffness = 1.0;
    double scale = 0.0;
    double returning = 0.0;
    double earlier = 0.0;
    double later = 0.0;
    double amplitude = 1.0;
    double remote = 1.0;
    int reach = 0;
    double reflection = 0.0;
    double flightMs = 0.0;
    double rimDelay = 0.0;

    void strike(const Stroke& stroke, double rate, double shade, double arrival, double force,
                double other, double leadMs = 0.0) {
        age = -roundToInt(rate * leadMs * 0.001);
        const double hardness = 0.56 + 0.89 * stroke.hardness;
        const double width = (95.0 - 37.0 * stroke.hardness) * 0.000001;
        span = 2 * max(3, roundToInt(width * rate));
        distance = roundToInt((abs(arrival) + 0.137 * stroke.place) * 0.001 * rate);
        fromRight = arrival > 0.0;
        level = stroke.level * force * hardness * sqrt(shade);
        second = other * (1.0 - 0.23 * stroke.place);
    }

    void recoil(const Stroke& stroke, double rate, double duration, double force) {
        travel = 1000.0 * stroke.pitch / rate;
        scale = stroke.level * force * (1.0 + 0.19 * stroke.place) / (6.0 * travel);
        returning = loss(duration / stroke.pitch, rate);
        earlier = 0.0;
        later = 0.0;
        amplitude = 1.0;
        remote = 1.0;
        reach = ceilToInt(12.0 * duration / travel);
    }

    // The first bend under the tip is broader than the compression of
    // the wood. Short waves leave first. The remaining motion slows as
    // the wavefront grows from the contact patch to the whole bell.
    void dome(const Stroke& stroke, double rate, bool dark, bool bell) {
        rimDelay = 0.0;
        tone = bell ? 0.403 : (dark ? 0.691 : 0.727);
        bend = bell ? 0.737 : (dark ? 0.145 : 0.198);
        stiffness = bell ? 0.536 : (dark ? 0.098 : 0.127);
        const double duration = bell ? 2.41 : (dark ? 1.97 : 2.91);
        const double force = bell ? 0.324 : (dark ? 0.123 : 0.101);
        recoil(stroke, rate, duration, force);
        // A bright, brief return from the shoulder travels back to the
        // far overhead. Its focus is sensitive to the angle of the stick.
        const double light = 1.0 - square(stroke.velocity);
        const double colour = dark ? 0.39 + 0.56 * light : 0.17 + 0.16 * light;
        reflection = stroke.level * colour * (1.0 + 0.47 * stroke.place);
        flightMs = 0.617 + 0.092 * stroke.place;
    }

    // A glancing strike reaches the rim in stages. A short, sharp wave
    // runs along the lip before the low flex can cross the diameter.
    void rim(const Stroke& stroke, double rate, bool dark, bool broad) {
        const double soft = 1.0 - square(stroke.velocity);
        rimDelay = 0.213 + 0.053 * stroke.place;
        tone = dark ? 1.14 : (broad ? 2.61 : 2.74);
        bend = dark ? 0.331 : 0.792;
        stiffness = dark ? 0.359 : 0.371;
        const double force =
            dark ? 0.267 + 0.053 * soft : (broad ? 0.089 + 0.042 * soft : 0.065 + 0.092 * soft);
        recoil(stroke, rate, dark ? 1.95 : 1.53, force);
        const double colour = dark ? 0.244 : (broad ? 0.191 : 0.124);
        reflection =
            stroke.level * colour * clamp((rate / stroke.pitch - 31200.0) / 9200.0, 0.0, 1.0);
        flightMs = 0.73 + 0.14 * stroke.place;
    }

    double velocity(int frame) const {
        const double t = frame * travel - rimDelay;
        if (t < 0.0) return 0.0;
        return cos(twoPi * t * (tone + bend / (t + stiffness))) - 1.0;
    }

    double shoulder(int frame) const {
        const double t = frame * travel - flightMs;
        const double cell = t / 0.314;
        if (abs(cell) >= 1.0) return 0.0;
        const double frequency = rimDelay > 0.0 ? 13.7 - 9.08 * t : 7.21 - 4.37 * t;
        return reflection * square(1.0 - square(cell)) * cos(twoPi * t * frequency);
    }

    // An edge stroke sends a travelling packet across the cymbal.
    // Long bending waves arrive after the short ones. The nearer
    // overhead hears the first few cycles before the reflections mix.
    void edge(const Stroke& stroke, double rate, double ms, double hz, double force, double offset,
              double spread, double remoteMs = 0.0, double amount = 0.14) {
        const double transit = 0.001 * ms * (1.0 + 0.041 * stroke.place);
        advance = stroke.pitch / (rate * transit);
        flight = 0.0;
        centre = twoPi * hz * transit;
        phase = offset + 0.67 * stroke.place;
        radius = spread;
        delay = remoteMs / ms;
        opposite = amount;
        excursion = stroke.level * force * (0.83 + 0.17 * stroke.velocity);
    }

    double packet(double t) const {
        const double time = t - 1.0;
        if (abs(time) >= radius) return 0.0;
        const double shape = 1.0 - square(time / radius);
        const double lag = 2.0 * time / (1.0 + t);
        return square(shape) * excursion * cos(phase + centre * lag);
    }

    double wave(int t) const {
        if (t <= 0 || t >= span) return 0.0;
        const double travel = square(sin(pi * t / span));
        return level * travel * (3.0 - 4.0 * travel);
    }

    void step(Stereo& out, double pan, double damping) {
        if (flight < 1.0 + radius + delay) {
            flight += advance;
            excursion *= damping;
            const double first = packet(flight);
            const double other = (delay <= 0.0 ? first : packet(flight - delay)) * opposite;
            out.spot(0.5 * (first + other), (fromRight ? -0.5 : 0.5) * (first - other), pan);
        }
        if (age < 0) {
            ++age;
            return;
        }
        if (age >= max(reach, span) + distance) return;
        double direct = wave(age);
        double distant = wave(age - distance);
        if (reach > 0) {
            // Pressure follows acceleration. Differencing velocity keeps
            // the impulse area at zero at any host rate.
            const double v = velocity(age) * amplitude;
            direct += scale * (v - earlier);
            earlier = v;
            amplitude *= returning * damping;
            if (age >= distance) {
                const double w = velocity(age - distance) * remote;
                distant += scale * (w - later);
                later = w;
                remote *= returning * damping;
            }
        }
        distant *= second;
        if (reach > 0) {
            direct += (rimDelay > 0.0 ? 1.0 : 0.31) * shoulder(age);
            distant += (rimDelay > 0.0 ? second : 1.0) * shoulder(age - distance);
        }
        const double side = fromRight ? distant - direct : direct - distant;
        out.spot(0.5 * (direct + distant), 0.5 * side, pan);
        ++age;
    }
};

// A ride stroke also leaves a short vibration in the stick. Where the
// player's fingers grip it changes which bending modes can ring. The
// wood keeps its pitch when the engineer tunes the bronze.
struct Stick {
    Array<Mode, 3> wood;
    Array<Coupling, 3> front;
    int left = 0;

    void rebound(const Stroke& hit, double rate, double force, bool dark) {
        const double grip = 1.0 + 0.039 * hit.place + 0.087 * (hit.hardness - 0.5);
        const Array<double, 3> hz = {2769.0, 3760.0, 6379.0};
        const Array<double, 3> gain = {dark ? 0.081 : 0.048, 0.043, 0.047};
        for (int i = 0; i < 3; ++i) {
            const double facet = 1.0 + (i == 1 ? -0.97 : 0.83) * hit.place;
            const double life = (5.37 + 2.11 * i) * (1.0 + 0.41 * hit.place);
            wood[i].tune(hz[i] * grip, life, 0.0, rate);
            front[i].launch(wood[i], force * gain[i] * facet, 2.71 * i + hit.place, 0.49, rate);
        }
        left = ceilToInt(0.108 * rate);
    }

    void step(Stereo& out, double pan) {
        --left;
        double centre = 0.0;
        double side = 0.0;
        for (int i = 0; i < 3; ++i) {
            const double value = wood[i].step();
            centre += value - front[i].waiting(wood[i]);
            side += (wood[i].v - front[i].v) * (i == 1 ? 0.47 : -0.57);
        }
        out.spot(centre, side, pan);
    }
};

// Holding one point of the rim changes the boundary condition. Part of
// the travelling energy collects in modes with a node under the fingers.
// A light grip leaves quite a clear, pitched sound above the fading wash.
struct Grip {
    Array<Mode, 24> flex;
    Array<Coupling, 24> front;
    int count = 0;
    int left = 0;
    double release = 1.0;

    void close(int piece, double rate, double pitch, double motion, double pressure, double phase) {
        const Array<double, 10> waist = {448, 390, 387, 409, 360, 479, 676, 763, 1059, 1590};
        const Array<double, 10> shoulder = {1337, 635, 617, 1733, 1223, 1457, 908, 786, 1085, 1797};
        const Array<double, 10> bend = {2519, 1686, 1871, 2134, 3722, 2982, 2083, 1155, 1196, 2714};
        const Array<double, 10> lip = {4964, 3694, 2274, 2547, 5728, 4547, 2225, 1252, 3126, 3839};
        // Wider bends are still audible under the clear high note. The
        // upturned rims are particularly good at radiating this motion.
        const Array<double, 10> rim = {184, 219, 238, 167, 344, 236, 218, 237, 610, 1061};
        const Array<double, 10> skirt = {492, 356, 308, 448, 835, 510, 437, 409, 902, 1357};
        const Array<double, 10> crown = {546, 842, 803, 907, 1156, 1123, 1053, 527, 1641, 2264};
        const Array<double, 10> edge = {1025, 1304, 1384, 1335, 1646, 1871, 1600, 2454, 4588, 5667};
        // A hand on the large edges leaves a second set of quieter notes.
        // These survive where both the thumb and the mount lie near nodes.
        const Array<double, 10> joint = {0, 0, 1824, 450, 2281, 0, 3787, 6766, 0, 0};
        const Array<double, 10> brace = {0, 0, 3844, 4309, 2950, 0, 1929, 3489, 0, 0};
        const Array<double, 10> ridge = {0, 0, 1408, 3338, 5461, 0, 778, 1313, 0, 0};
        const Array<double, 10> root = {0, 0, 7049, 1513, 2678, 0, 1482, 618, 0, 0};
        const Array<double, 12> hz = {waist[piece], shoulder[piece], bend[piece],  lip[piece],
                                      rim[piece],   skirt[piece],    crown[piece], edge[piece],
                                      joint[piece], brace[piece],    ridge[piece], root[piece]};
        const double leverage = piece == 6 || piece == 7 ? 0.81 : 0.66;
        const double load = leverage * sqrt(pressure) * min(1.18, 0.32 + 2.0 * (1.0 - pressure));
        const double resistance = piece == 6 || piece == 7 ? 644.0 : (piece == 2 ? 614.0 : 556.0);
        const double time = 6.42 + 1.13 * resistance * (1.0 - pressure);
        release = loss(11.0, rate);
        const Array<double, 12> ride = {0.415, 0.31, 0.651, 0.21, 0.107, 0.29,
                                        0.18,  0.25, 0.21,  0.09, 0.13,  0.046};
        const Array<double, 12> narrow = {0.269, 0.465, 0.45,  0.393, 0.09,  0.19,
                                          0.055, 0.062, 0.174, 0.097, 0.055, 0.034};
        const Array<double, 12> wide = {0.19,  0.38, 0.394, 0.514, 0.17,  0.09,
                                        0.194, 0.17, 0.202, 0.211, 0.193, 0.147};
        const Array<double, 12> deep = {0.19, 0.34,  0.515, 0.51,  0.09, 0.224,
                                        0.18, 0.156, 0.214, 0.157, 0.25, 0.142};
        const Array<double, 12> pale = {0.473, 0.377, 0.177, 0.326, 0.223, 0.131,
                                        0.141, 0.155, 0.084, 0.067, 0.064, 0.086};
        const Array<double, 12> compact = {0.34,  0.39, 0.48, 0.36, 0.09, 0.235,
                                           0.194, 0.17, 0,    0,    0,    0};
        count = joint[piece] > 0.0 ? 24 : 16;
        for (int i = 0; i < count / 2; ++i) {
            double gain = compact[i];
            if (piece == 2) gain = ride[i];
            if (piece == 3) gain = narrow[i];
            if (piece == 4) gain = wide[i];
            if (piece == 6) gain = deep[i];
            if (piece == 7) gain = pale[i];
            for (int j = 0; j < 2; ++j) {
                const int n = 2 * i + j;
                const double base = i < 4 ? 1.0 - 0.071 * i : 1.07 - 0.061 * (i - 4);
                const double duration = time * base * (1.0 - 0.31 * j);
                const double splitting =
                    j * (i % 2 ? -1.0 : 1.0) * ((i < 4 ? 4.73 : 19.31) + 0.0021 * hz[i]);
                const double f = (hz[i] + splitting) * pitch;
                flex[n].tune(f, duration, 0.0, rate);
                // Increasing pressure after contact changes only the loss.
                if (motion > 0.0) {
                    const double projection = 1.0 + 0.23 * sin(phase + i * 2.16);
                    const double force = motion * load * gain * (1.0 - 0.35 * j) * projection *
                                         clamp(21.0 * (0.45 - f / rate), 0.0, 1.0);
                    front[n].launch(flex[n], force, phase + 1.91 * i + 2.17 * j,
                                    4.11 + 18.0 * (1.0 - pressure), rate);
                }
            }
        }
        left = ceilToInt(0.016 * time * rate);
    }

    void sway(double outward, double sideways) {
        if (left <= 0) return;
        for (int i = 0; i < count; ++i)
            flex[i].move(0.0, 1.0, 0.59 * (outward + (i % 2 ? -sideways : sideways)));
    }

    void step(Stereo& out, double pan, bool ending) {
        if (left <= 0) return;
        --left;
        double centre = 0.0;
        double across = 0.0;
        for (int i = 0; i < count; ++i) {
            if (ending) flex[i].move(0.0, release);
            const double note = flex[i].step();
            centre += note - front[i].waiting(flex[i]);
            across += (flex[i].v - front[i].v) * (i % 2 ? 0.83 : -0.74);
        }
        out.spot(centre, across, pan);
    }
};
