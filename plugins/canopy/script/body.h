// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The four instrument choices and the separately fitted solo violin
// index the body filters and their playing curves in the same order.
constexpr int kSoloViolin = 0;
constexpr int kViolin = 1;
constexpr int kViola = 2;
constexpr int kCello = 3;
constexpr int kBass = 4;

int stringStep(int part) { return part == kBass ? 5 : 7; }

// Pressure at the microphones per unit transverse force at the bridge.
// Two cascaded high-passes account for poor radiation at long wavelengths.
// Each mode has a conjugate pole pair and a nearby zero pair. The bridge
// can excite two areas of the plate that cancel in a given direction.
struct Body {
    Array<Biquad, 12> band;
    Array<Biquad, 8> plate;
    bool fine = false;

    void radiation(double low, double high, double rate) {
        band[0].highpass(low, 0.5411961);
        band[1].highpass(low, 1.306563);
        band[2].lowpass(min(0.45 * rate, high), 0.7071068);
    }

    void tune(int kind, double side, double rate) {
        // The two sides favour slightly different instruments in a section.
        const double d = 1.0 + side * (kind == kSoloViolin ? 0.003 : 0.016);
        fine = kind == kSoloViolin || kind == kBass;
        if (kind == kSoloViolin) {
            radiation(350, 7030, rate);
            band[3].peak(270 * d, 7, 14);
            band[4].peak(396 / d, 5.7, -8.4);
            band[5].peak(532 * d, 7.4, 8);
            band[6].peak(583 / d, 9, 6.5);
            band[7].peak(916 * d, 7.8, 7.5);
            band[8].peak(1338 / d, 6, -1.6);
            band[9].peak(2300 * d, 7.4, 6.6);
            band[10].peak(2810 / d, 1.4, 2.7);
            band[11].peak(min(rate * 0.45, 4450 * d), 2.7, 7.8);
            // Across a small change of pitch a partial can move from
            // cancellation to reinforcement. A section averages those
            // fine features across different instruments.
            const double b = 1.0 + 0.0023 * side;
            plate[0].peak(396.1 * b, 43, -23.4);
            plate[1].peak(1056 / b, 42, -5.8);
            plate[2].peak(1193 * b, 36, 6.9);
            plate[3].peak(1329 / b, 44, -5.3);
            plate[4].peak(383.2 * b, 21, 6.8);
            plate[5].peak(1970 / b, 15, -5.6);
            plate[6].peak(2646 * b, 44, -4.2);
            plate[7].peak(3571 / b, 43, -5.6);
        } else if (kind == kViolin) {
            radiation(465, 6200, rate);
            band[3].peak(291 * d, 6.2, 15.3);
            band[4].peak(366 / d, 7, 0.4);
            band[5].peak(476 * d, 5, 10.1);
            band[6].peak(562 / d, 6, 5.7);
            band[7].peak(637 * d, 6, -2.3);
            band[8].peak(935 / d, 4, 3.6);
            band[9].peak(1316 * d, 4, 2.1);
            band[10].peak(2216 / d, 4.6, 4.6);
            band[11].peak(3180 * d, 1.8, 4.9);
        } else if (kind == kViola) {
            radiation(311, 4370, rate);
            band[3].peak(256 * d, 6.7, 11);
            band[4].peak(337 / d, 6.3, 1.2);
            band[5].peak(423 * d, 6, 9.3);
            band[6].peak(536 / d, 5, -2);
            band[7].peak(576 * d, 6, 5.5);
            band[8].peak(774 / d, 6, 1.5);
            band[9].peak(934 * d, 4, -1.7);
            band[10].peak(1816 / d, 2.5, 2.2);
            band[11].peak(2564 * d, 2, 1.6);
        } else if (kind == kCello) {
            radiation(136, 4620, rate);
            band[3].peak(99 * d, 7, 14.1);
            band[4].peak(125 / d, 7.6, 5.4);
            band[5].peak(167 * d, 6, -1);
            band[6].peak(199 / d, 5.7, 4.6);
            band[7].peak(332 * d, 6.2, 6.8);
            band[8].peak(524 / d, 5, 0.1);
            band[9].peak(700 * d, 5.4, 4.5);
            band[10].peak(1250 / d, 3, 0.4);
            band[11].peak(2190 * d, 1.5, 2.4);
        } else {
            radiation(91, 1840, rate);
            band[3].peak(71 * d, 6, 15);
            band[4].peak(83 / d, 8.4, -12);
            band[5].peak(113 * d, 5.7, 12.4);
            band[6].peak(196 / d, 5.2, 3);
            band[7].peak(302 * d, 5.5, -9);
            band[8].peak(397 / d, 4.7, 5);
            band[9].peak(787 * d, 3.4, -1.6);
            band[10].peak(1116 / d, 4, 3.6);
            band[11].peak(1516 * d, 2.3, 5.45);
            const double b = 1.0 + 0.0039 * side;
            plate[0].peak(115.6 * b, 7.9, 5.1);
            plate[1].peak(247.8 / b, 43, 3.6);
            plate[2].peak(139.2 * b, 29, -4.2);
            plate[3].peak(583.2 / b, 23, -7.2);
            plate[4].peak(163.6 * b, 18, 3.9);
            plate[5].peak(59.8 / b, 5.1, 5.6);
            plate[6].peak(391.6 * b, 31, -5.8);
            plate[7].peak(408.9 / b, 15, 2.3);
        }
    }

    double power(double hz) const {
        double db = 0.0;
        for (const Biquad& b : band) db += b.responseDb(hz);
        if (fine)
            for (const Biquad& b : plate) db += b.responseDb(hz);
        return dbToGain(db * 2.0);
    }

    double sound(double x) {
        for (Biquad& b : band) x = b.process(x);
        if (fine)
            for (Biquad& b : plate) x = b.process(x);
        return x;
    }

    void clear() {
        for (Biquad& b : band) b.clear();
        if (fine)
            for (Biquad& b : plate) b.clear();
    }
};

// Bridge motion before the body. Lifting the bow onto another string
// leaves this length of travelling wave on the first one.
struct History {
    Buffer<float> left;
    Buffer<float> right;
    int length = 0;
    int head = 0;
    int count = 0;

    void prepare(int frames) {
        left.resize(frames);
        right.resize(frames);
        length = frames;
    }

    void push(double l, double r) {
        left[head] = static_cast<float>(l);
        right[head] = static_cast<float>(r);
        if (++head == length) head = 0;
        if (count < length) ++count;
    }
};

// A whole trip round the unloaded string, with a low-pass at the bridge.
// Its inputs are the desk's two sums of transverse motion. The players
// take their fingers off at slightly different times, so this stage only
// keeps the first few tens of milliseconds of the decay.
struct Crossing {
    int left = 0;
    int length = 0;
    int offset = 0;
    double fraction = 0.0;
    double gain = 0.0;
    double filter = 0.0;
    double press = 0.0;
    double fade = 0.0;
    double x = 0.0;
    double y = 0.0;

    bool begin(const History& h, double rate, double hz, bool open) {
        const double period = rate / hz;
        const double loss = 1.0 - exp(-twoPi * min(rate * 0.4, max(3.2 * hz, 3100.0)) / rate);
        const double delay = max(1.0, period - (1.0 - loss) / loss);
        if (delay >= h.count) return false;
        filter = loss;
        offset = toInt(delay);
        fraction = delay - offset;
        const double ring = open ? 0.114 : 0.065;
        gain = exp(-2.302585 / (hz * ring));
        press = 1.0 / (rate * 0.013);
        fade = 1.0 / (rate * 0.024);
        length = roundToInt(rate * ring * 1.67);
        left = length;
        const int last = h.head > 0 ? h.head - 1 : h.length - 1;
        x = h.left[last];
        y = h.right[last];
        return true;
    }

    void release(History& h, double& a, double& b) {
        int i = h.head - offset;
        if (i < 0) i += h.length;
        const int j = i > 0 ? i - 1 : h.length - 1;
        const double l = lerp(h.left[i], h.left[j], fraction);
        const double r = lerp(h.right[i], h.right[j], fraction);
        const double up = ease((length - left) * press);
        const double down = ease(left * fade);
        a = up * a + down * x;
        b = up * b + down * y;
        x += filter * (l * gain - x);
        y += filter * (r * gain - y);
        h.push(x, y);
        --left;
    }
};

int bottomKey(int part) {
    if (part <= kViolin) return 55;
    if (part == kViola) return 48;
    return part == kCello ? 36 : 28;
}

// The smooth envelope above cannot account for narrow plate modes. Four
// different paths across the box return energy to the bridge. The gains
// inside the return sum to less than one even for coincident reflections.
struct Plate {
    Buffer<float> path;
    int mask = 0;
    int head = 0;
    int a = 0;
    int b = 0;
    int c = 0;
    int d = 0;
    int valid = 0;
    double loss = 0.0;
    double memory = 0.0;
    double coupling = 0.0;

    void prepare(int kind, double rate) {
        const double scale = rate * (kind <= kViolin ? 1.0 : 1.0 + 0.27 * (kind - 1));
        a = roundToInt(0.00198 * scale);
        b = roundToInt(0.00433 * scale);
        c = roundToInt(0.00764 * scale);
        d = roundToInt(0.01379 * scale);
        int size = 16;
        while (size <= d) size *= 2;
        mask = size - 1;
        path.resize(size);
        loss = 1.0 - exp(-twoPi * min(6120.0, 0.4 * rate) / rate);
        coupling = kind == kSoloViolin ? 0.91 : 0.5;
    }

    double reflect(double x) {
        double returning = 0.0;
        if (valid >= a) returning += 0.29 * path[(head - a) & mask];
        if (valid >= b) returning -= 0.23 * path[(head - b) & mask];
        if (valid >= c) returning += 0.265 * path[(head - c) & mask];
        if (valid >= d)
            returning -= 0.205 * path[(head - d) & mask];
        else
            ++valid;
        memory += loss * (returning - memory);
        path[head] = static_cast<float>(x + 0.57 * memory);
        head = (head + 1) & mask;
        return coupling * memory;
    }

    void clear() {
        valid = 0;
        memory = 0.0;
    }
};

// Two rays from a plate. Cascaded all-passes preserve each ray's power.
// Their sum and difference therefore stay in quadrature at every frequency.
// Opposed radiation can widen the sound without pulling each successive
// note towards a different microphone.
struct Ray {
    Array<double, 3> coefficient;
    Array<double, 3> memory;

    void prepare(double base, double rate) {
        double f = base;
        for (int j = 0; j < 3; ++j) {
            const double w = pi * f / rate;
            coefficient[j] = (w - 1.0) / (w + 1.0);
            f *= 7.3;
        }
    }

    double send(double x) {
        for (int j = 0; j < 3; ++j) {
            const double y = coefficient[j] * x + memory[j];
            memory[j] = x - coefficient[j] * y;
            x = y;
        }
        return x;
    }
};

// A section shares its body modes and radiation. Carry the excitation
// and its direction per frame so overlapping plucks and bows can face
// the microphones differently, independent of the host block size.
struct Bridge {
    Buffer<double> left;
    Buffer<double> right;
    Buffer<double> effort;
    Buffer<double> lateral;
    Buffer<double> contactL, contactR;

    void prepare(int frames) {
        left.resize(frames);
        right.resize(frames);
        effort.resize(frames);
        lateral.resize(frames);
        contactL.resize(frames);
        contactR.resize(frames);
    }
};

struct Section {
    Plate wood;
    // Open strings return some of the motion at the bridge. The first two
    // modes of each ring at their own pitches between neighbouring notes.
    Array<Biquad, 8> open;
    Array<Ray, 4> rays;
    double angle = 0.0;
    double settle = 0.0;
    bool facing = false;
    Body left;
    Body right;
    Array<double, 81> trim;
    Buffer<double> fadeL;
    Buffer<double> fadeR;
    int fadeAt = 0;
    int fadeLength = 0;
    int ringing = 0;
    int decay = 0;

    void prepare(int kind, double rate, int frames) {
        wood.prepare(kind, rate);
        left.tune(kind, -1.0, rate);
        right.tune(kind, 1.0, rate);
        for (int i = 0; i < 4; ++i) {
            const double f = mtof(bottomKey(kind) + i * stringStep(kind));
            open[2 * i].bandpass(f, min(82.0, f * 0.095));
            open[2 * i + 1].bandpass(f * 2.001, min(91.0, f * 0.158));
        }
        const double bottom = mtof(bottomKey(kind));
        for (int j = 0; j < 4; ++j) rays[j].prepare(bottom * 1.17 * (j % 2 == 0 ? 1.0 : 2.7), rate);
        settle = 1.0 - exp(-1.0 / (0.009 * rate));
        fadeLength = frames;
        fadeL.resize(frames);
        fadeR.resize(frames);
        decay = roundToInt(rate * 0.32);
        // Estimate radiated power of an ideal travelling corner. Taking
        // back part of it lets the real peaks and weak notes still speak.
        for (int j = 0; j < trim.size(); ++j) {
            const double f0 = mtof(24 + j);
            double sum = 0.0;
            for (int h = 1; h <= 24; ++h) {
                const double f = f0 * h;
                if (f > min(8400.0, 0.44 * rate)) break;
                const double strength = left.power(f) + right.power(f);
                sum += strength / (h * h * (1.0 + f * f / 64000000.0));
            }
            trim[j] = pow(clamp(0.25 * sum, 0.16, 5.0), -0.37);
        }
    }

    double balance(double key) const {
        const double u = clamp(key - 24.0, 0.0, 80.0);
        const int i = min(79, toInt(u));
        return lerp(trim[i], trim[i + 1], u - i);
    }

    void retire(History& recent) {
        // A short reflection of the old motion meets a stolen note at
        // its last sample. The fade is before the shared body filters.
        int a = recent.head;
        int b = fadeAt;
        const int n = min(recent.count, fadeLength);
        for (int i = 0; i < n; ++i) {
            if (--a < 0) a = recent.length - 1;
            const double x = 1.0 - i * 1.0 / n;
            const double w = x * x * (3.0 - 2.0 * x);
            fadeL[b] += w * recent.left[a];
            fadeR[b] += w * recent.right[a];
            if (++b == fadeLength) b = 0;
        }
        recent.count = 0;
        ringing = max(ringing, decay);
    }

    void radiate(Block& io, Bridge& bridge, Buffer<double>& load, int played) {
        if (played > 0) ringing = max(ringing, played + decay);
        const int frames = min(ringing, io.frames);
        if (frames == 0) return;
        for (int i = 0; i < frames; ++i) {
            const double a = bridge.left[i] + fadeL[fadeAt];
            const double b = bridge.right[i] + fadeR[fadeAt];
            const double energy = bridge.effort[i];
            load[i] += energy;
            if (energy > 0.000001) {
                const double direction = bridge.lateral[i] / energy;
                angle = facing ? lerp(angle, direction, settle) : direction;
                facing = true;
            }
            const double drive = 0.5 * (a + b);
            double ring = 0.0;
            for (Biquad& mode : open) ring += mode.process(drive);
            const double returning = wood.reflect(drive) + 0.104 * ring;
            const double x = left.sound(a + returning);
            const double y = right.sound(b + returning);
            const double la = rays[0].send(x);
            const double lb = rays[1].send(x);
            const double ra = rays[2].send(y);
            const double rb = rays[3].send(y);
            const double side = 0.5 * angle * (la - lb + ra - rb);
            io[0][i] += 0.65 * (la + lb + side) + bridge.contactL[i];
            io[1][i] += 0.65 * (ra + rb - side) + bridge.contactR[i];
            bridge.contactL[i] = 0.0;
            bridge.contactR[i] = 0.0;
            bridge.left[i] = 0.0;
            bridge.right[i] = 0.0;
            bridge.effort[i] = 0.0;
            bridge.lateral[i] = 0.0;
            fadeL[fadeAt] = 0.0;
            fadeR[fadeAt] = 0.0;
            if (++fadeAt == fadeLength) fadeAt = 0;
        }
        ringing -= frames;
        if (ringing == 0) {
            left.clear();
            right.clear();
            for (Biquad& mode : open) mode.clear();
            wood.clear();
            facing = false;
            for (Ray& ray : rays) ray.memory.fill(0.0);
        }
    }
};

// A pair of spaced microphones. The shorter paths keep distinct images
// for the desks. The diffuse field falls faster at high frequencies.
struct Chamber {
    RoomDelays walls;
    Array<double, 8> shade;
    Array<double, 8> absorb;
    double loss = 0.0;
    double l = 0.0;
    double r = 0.0;

    void prepare(double rate) {
        const Array<double, 12> path = {6.8,  9.2,  11.3, 14.9, 17.1, 19.7,
                                        23.1, 26.6, 30.3, 34.2, 39.8, 45.6};
        const Array<double, 8> span = {28.7, 33.9, 38.3, 41.9, 46.1, 49.9, 55.3, 62.3};
        walls.prepare(0.048 * rate, 0.064 * rate);
        for (int j = 0; j < 12; ++j) {
            walls.tapL[j] = roundToInt(path[j] * rate * 0.001);
            const double ms = path[j] + (j % 2 == 1 ? 1.17 : -0.94) + 0.053 * j;
            walls.tapR[j] = roundToInt(ms * rate * 0.001);
            const double amp = 0.42 / (1.0 + j * 0.19);
            walls.gainL[j] = j % 3 == 1 ? -amp : amp;
            walls.gainR[j] = j % 4 == 0 ? -amp : amp;
        }
        for (int j = 0; j < 8; ++j) {
            walls.length[j] = roundToInt(span[j] * rate * 0.001) | 1;
            absorb[j] = exp(-6.907755 * span[j] * 0.001 / 1.58);
        }
        loss = 1.0 - exp(-twoPi * min(6250.0, 0.4 * rate) / rate);
    }

    void hear(double a, double b, double wet, double width) {
        walls.reflect(0.74 * a + 0.26 * b, 0.74 * b + 0.26 * a);
        Array<double, 8> scatter;
        for (int j = 0; j < 8; ++j) {
            shade[j] += loss * (walls.line(j) - shade[j]);
            scatter[j] = shade[j] * absorb[j];
        }
        walls.feed(scatter, 0.104 * (a + b + walls.el + walls.er),
                   0.092 * (a - b + walls.el - walls.er));
        const double left = a * (1.0 - 0.37 * wet) + wet * (walls.el + 0.82 * walls.tl);
        const double right = b * (1.0 - 0.37 * wet) + wet * (walls.er + 0.82 * walls.tr);
        const double mid = 0.5 * (left + right);
        const double side = 0.5 * (left - right) * width;
        l = mid + side;
        r = mid - side;
    }
};
