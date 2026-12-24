// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A key, rail or pedal can shake two parts of the case even when its string
// is damped. The first few fibres to meet the wood make the shorter sound.
struct Knuckle {
    Random dust;
    double x = 0.0;
    double y = 0.0;
    double c = 0.0;
    double s = 0.0;
    double u = 0.0;
    double v = 0.0;
    double a = 0.0;
    double b = 0.0;
    double grit = 0.0;
    double speed = 0.0;
    double friction = 0.0;
    double colour = 0.0;
    int left = 0;
    int spanFrames = 0;

    void set(double sr, double hz, double ratio, double life, int seed) {
        dust.seed(seed);
        const double w = twoPi * hz / sr;
        const double r = exp(-1.0 / (life * sr));
        const double h = exp(-2.6 / (life * sr));
        c = r * cos(w);
        s = r * sin(w);
        a = h * cos(ratio * w);
        b = h * sin(ratio * w);
        speed = exp(-5.3 / (life * sr));
        colour = 1.0 - exp(-twoPi * min(0.4 * sr, 15 * hz) / sr);
        spanFrames = ceilToInt(8.5 * sr * life);
        x = 0.0;
        y = 0.0;
        u = 0.0;
        v = 0.0;
        grit = 0.0;
        friction = 0.0;
        left = 0;
    }

    void knock(double strength, double felt) {
        y -= strength;
        v -= strength * (0.32 + 0.17 * dust.bipolar());
        grit += strength * felt;
        left = spanFrames;
    }

    double advance() {
        if (left == 0) return 0.0;
        --left;
        const double nx = x * c - y * s;
        y = x * s + y * c;
        x = nx;
        const double nu = u * a - v * b;
        v = u * b + v * a;
        u = nu;
        friction += colour * (dust.bipolar() * grit - friction);
        grit *= speed;
        return x + u + friction;
    }
};

// The pedal rod moves before its stop touches the wood. The whole damper
// rail moves through the same short range, even under very fast automation.
struct Trapwork {
    Knuckle rod;
    Knuckle stop;
    OnePole cloth;
    OnePole air;
    OnePole rail;
    Random dust;
    double amplitude = 0.0;
    double weight = 0.0;
    double travel = 0.0;
    double pressure = 0.0;
    int delay = 0;
    int settle = 0;
    int left = 0;

    void set(double sr) {
        rod.set(sr, 86, 2.27, 0.044, 149);
        stop.set(sr, 54, 2.27, 0.051, 861);
        cloth.setCutoff(151);
        rail.setCutoff(173);
        air.setCutoff(890);
        dust.seed(23);
        pressure = sqrt(sr / 48000.0);
        travel = sr * 0.071;
        settle = roundToInt(sr * 0.26);
    }

    void move(double strength) {
        if (left > settle - roundToInt(0.17 * travel)) return;
        const double reach = 1.0 + 0.21 * dust.bipolar();
        weight = reach * strength;
        rod.knock(0.71 * weight, 0.081);
        delay = roundToInt(travel * reach);
        amplitude = abs(weight) * pressure;
        left = settle;
    }

    double advance() {
        if (delay > 0 && --delay == 0) stop.knock(-0.66 * weight, 0.11);
        const double impact = rod.advance() + stop.advance();
        if (left == 0) return impact;
        --left;
        const double t = static_cast<double>(left) / settle;
        const double friction = dust.bipolar() * amplitude * t * t * (1 - t);
        return impact + 12.0 * rail.lowpass(cloth.lowpass(friction)) + 0.42 * air.lowpass(friction);
    }
};

struct OpenWire {
    double x = 0.0;
    double y = 0.0;
    double c = 0.0;
    double s = 0.0;
    double force = 0.0;
    double hammer = 0.;
    double side = 0.0;
};

// The same bridge motion drives the open strings, including the ones
// nobody struck. Close the dampers by raising their loss, never by clearing
// their displacement. Coincident harmonics share a resonator.
struct Harp {
    Array<OpenWire, 77> strings;
    Array<double, 128> open;
    double mid = 0.0;
    double side = 0.0;

    void lift(int key) {
        open[key] = 1.0;
        open[key + 12] = max(open[key + 12], 0.79);
        open[key + 19] = max(open[key + 19], 0.57);
    }

    void losses(double sr, double pedal, double reference, double scaling, const Scale& a,
                int undamped) {
        for (int n = 0; n < strings.size(); ++n) {
            OpenWire& p = strings[n];
            const int key = n + 32;
            const double lift = max(open[key], key >= undamped ? 0.88 : pedal);
            const double contact = 1.0 - lift;
            const double hz =
                mtof(key) * reference / 440.0 * exp2((scaling * offsetAt(key, a) - 0.72) / 1200.0);
            const double angle = twoPi * hz / sr;
            const double loss = 1.18 + 0.0036 * hz;
            const double band = 1. - span(hz / sr, .39, .47);
            const double r = exp(-(loss + 48 * contact * contact) / sr) * (.56 + .44 * band);
            p.c = r * cos(angle);
            p.s = r * sin(angle);
            p.force = band * (0.15 + 0.85 * lift) * 2 * loss / sr;
            // The first impulse through the bridge reaches the top strings
            // before a full period of the low string has passed. Opposite
            // lobes of the plate drive them with opposite signs.
            p.hammer = key >= undamped ? .158 * band * sin(.57 * key + .0084 * hz) : 0.;
            p.side = .72 * sin(key * 4.43);
        }
    }

    void advance(double pressure, double pulse) {
        double l = 0.0;
        double r = 0.0;
        for (OpenWire& p : strings) {
            const double x = p.c * p.x - p.s * p.y + pressure * p.force + pulse * p.hammer;
            p.y = p.c * p.y + p.s * p.x;
            p.x = x;
            l += x;
            r += p.side * p.y;
        }
        mid = l;
        side = r;
    }
};

// Four paths from the bridge to the ribs. The scattering matrix is an
// orthogonal reflection, and every round trip loses energy in the wood.
struct Plate {
    Buffer<double> waves;
    Array<int, 4> length;
    Array<double, 4> edge;
    int size = 0;
    int pos = 0;
    double colour = 0.0;
    double mid = 0.0;
    double side = 0.0;
    OnePole grain;
    OnePole grainSide;
    Biquad belly;
    Biquad cheek;

    void prepare(double sr) {
        size = 64;
        while (size < 0.009 * sr) size *= 2;
        waves.resize(4 * size);
        const Array<double, 4> mm = {2.67, 4.28, 6.39, 7.57};
        for (int j = 0; j < 4; ++j) length[j] = roundToInt(mm[j] * sr * 0.001);
        colour = 1 - exp(-twoPi * min(sr * 0.43, 3500.0) / sr);
        grain.setCutoff(580);
        grainSide.setCutoff(740);
        belly.bandpass(118, 4.3);
        cheek.bandpass(207, 3.2);
    }

    void advance(double centre, double width) {
        double sum = 0.0;
        for (int j = 0; j < 4; ++j) {
            const double incident = waves[j * size + ((pos - length[j]) & (size - 1))];
            edge[j] += colour * (incident - edge[j]);
            sum += edge[j];
        }
        const double base = 0.5 * sum;
        const double cross = edge[0] - edge[1] - edge[2] + edge[3];
        const double push = centre + 0.3 * belly.process(centre);
        waves[pos] = push + width + 0.57 * (base - edge[0]);
        waves[size + pos] = push - width + 0.54 * (base - edge[1]);
        waves[2 * size + pos] = 0.8 * width - push + 0.46 * (base - edge[2]);
        waves[3 * size + pos] = push + 0.8 * width + 0.51 * (base - edge[3]);
        pos = (pos + 1) & (size - 1);
        mid = 0.45 * grain.lowpass(sum - 2 * edge[2]) + 0.48 * cheek.process(push);
        side = 0.47 * grainSide.lowpass(cross);
    }
};

struct Air {
    RoomDelays room;
    Array<double, 8> wall;
    Array<double, 8> loss;
    double absorb = 0.0;
    OnePole farMid;
    OnePole farSide;
    Biquad floorMid;
    Biquad floorSide;
    double mid = 0.0;
    double side = 0.0;

    void prepare(double sr) {
        room.prepare(sr * 0.048, sr * 0.068);
        const Array<double, 8> line = {21.71, 26.39, 31.03, 34.57, 39.73, 46.31, 52.33, 64.81};
        for (int i = 0; i < 8; ++i) {
            room.length[i] = roundToInt(line[i] * 0.001 * sr);
            loss[i] = exp(-6.90776 * line[i] * 0.001 / 1.34);
        }
        Random walls;
        walls.seed(441);
        for (int i = 0; i < 12; ++i) {
            const double duration = 0.0064 + i * 0.00323;
            room.tapL[i] = roundToInt((duration + walls.bipolar() * 0.002) * sr);
            room.tapR[i] = roundToInt((duration + walls.bipolar() * 0.002) * sr);
            room.gainL[i] = (i % 3 == 0 ? -0.28 : 0.32) / (1 + i * 0.2);
            room.gainR[i] = (i % 4 == 1 ? -0.28 : 0.34) / (1 + i * 0.2);
        }
        absorb = 1 - exp(-twoPi * min(sr * 0.43, 4880.0) / sr);
        farMid.setCutoff(980);
        farSide.setCutoff(1210);
        floorMid.highpass(26, 0.66);
        floorSide.highpass(38, 0.67);
    }

    void advance(double m, double s, double distance, double ambience) {
        room.reflect(m + 0.69 * s, m - 0.69 * s);
        for (int i = 0; i < 8; ++i) wall[i] += absorb * (room.line(i) * loss[i] - wall[i]);
        const double earlyMid = (room.el + room.er) * 0.5;
        const double earlySide = (room.er - room.el) * 0.5;
        room.feed(wall, 0.58 * m + 0.39 * earlyMid, 0.68 * s + 0.36 * earlySide);
        const double proximity = 1.0 - 0.26 * distance;
        const double mix = ambience * (0.72 + 1.05 * distance);
        const double airLoss = distance * (.55 + .45 * distance);
        const double centre = lerp(m, farMid.lowpass(m), airLoss * 0.98);
        const double edges = lerp(s, farSide.lowpass(s), airLoss * 0.99);
        mid = floorMid.process(proximity * centre +
                               mix * (0.76 * earlyMid + (room.tl + room.tr) * 0.138));
        side = floorSide.process(proximity * edges +
                                 mix * (0.85 * earlySide + (room.tr - room.tl) * 0.158));
    }
};

// Pressure from the action reaches the microphones along many paths through
// the case. The hammer drives them for only a few milliseconds. Short paths
// lose their high frequencies first and leave the chest of the instrument.
struct Casework {
    Buffer<double> paths;
    Array<int, 8> frames;
    Array<double, 8> gain;
    Array<double, 8> end;
    Array<double, 4> rail;
    Array<int, 4> railFrames;
    Array<double, 4> railGain;
    Biquad tuck;
    Biquad cloth;
    Biquad heel;
    Biquad contact;
    Biquad crown;
    double mid = 0.0;
    double side = 0.0;
    double absorb = 0.0;
    double railLoss = 0.0;
    int pos = 0;
    int size = 0;

    void prepare(double sr) {
        size = 32;
        while (size < sr * 0.027) size *= 2;
        paths.resize(size * 12);
        const Array<double, 8> ms = {2.43, 4.09, 6.59, 8.87, 11.47, 14.71, 18.37, 23.11};
        for (int j = 0; j < 8; ++j) {
            frames[j] = roundToInt(ms[j] * 0.001 * sr);
            gain[j] = exp(-6.90776 * ms[j] * 0.001 / 0.72);
        }
        const Array<double, 4> lengths = {5.19, 9.71, 15.37, 22.39};
        for (int j = 0; j < 4; ++j) {
            railFrames[j] = roundToInt(lengths[j] * 0.001 * sr);
            railGain[j] = exp(-6.90776 * lengths[j] * 0.001 / 0.91);
        }
        absorb = 1 - exp(-twoPi * min(sr * 0.39, 3650.0) / sr);
        railLoss = 1 - exp(-twoPi * min(sr * 0.39, 10300.0) / sr);
        tuck.highpass(106, 0.55);
        cloth.lowpass(min(sr * 0.39, 1240.0), 0.50);
        heel.bandpass(347, 1.42);
        contact.highpass(1340, 0.67);
        crown.lowpass(min(sr * 0.39, 4900.0), 0.57);
    }

    void advance(double impact, double tap) {
        const double thrust = tuck.process(impact);
        const double x = cloth.process(thrust);
        const double heelTap = heel.process(thrust);
        double sum = 0;
        for (int j = 0; j < 8; ++j) {
            const double arrival = paths[j * size + ((pos - frames[j]) & (size - 1))];
            end[j] += absorb * (arrival - end[j]);
            sum += end[j];
        }
        const double cross = sum * 0.25;
        for (int j = 0; j < 8; ++j) {
            const double push = j % 3 == 0 ? x : (j % 2 == 0 ? heelTap : -x);
            paths[j * size + pos] = push + gain[j] * (cross - end[j]);
        }
        mid = 0.43 * x + 0.19 * heelTap + 0.39 * (end[0] + end[5] - end[2] - end[6]);
        side = 0.435 * (end[1] + end[3] - end[4] - end[7]);

        // On the shortest strings the shock at the bearing is nearly as
        // loud as the note. It travels in the metal, well above the low
        // flexural resonances of the case.
        const double force = crown.process(contact.process(tap));
        double reflected = 0.0;
        for (int j = 0; j < 4; ++j) {
            const int index = (pos - railFrames[j]) & (size - 1);
            rail[j] += railLoss * (paths[(8 + j) * size + index] - rail[j]);
            reflected += rail[j];
        }
        for (int j = 0; j < 4; ++j) {
            const double out = j == 2 ? -force : force;
            paths[(8 + j) * size + pos] = out + railGain[j] * (0.5 * reflected - rail[j]);
        }
        mid += 0.78 * force + 0.34 * (reflected - 2 * rail[1]);
        side += 0.21 * (rail[0] + rail[1] - rail[2] - rail[3]);
        pos = (pos + 1) & (size - 1);
    }
};
