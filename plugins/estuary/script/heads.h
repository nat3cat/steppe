// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The offset is a fraction of one division. Even beats close each swung pair.
double offsetAt(int k, int count, double swing, double nudge) {
    return clamp(nudge + (k % 2 == 0 && k + 1 < count ? swing : 0.0), -0.45, 0.45);
}

double beatsIn(int division) {
    const Array<double, 20> beats = {
        1.0 / 16, 1.0 / 12, 1.0 / 8, 1.0 / 6, 3.0 / 16, 0.25,    1.0 / 3, 3.0 / 8, 0.5, 2.0 / 3,
        0.75,     1.0,      4.0 / 3, 1.5,     2.0,      8.0 / 3, 3.0,     4.0,     6.0, 8.0};
    return beats[division];
}

constexpr int kWing = 16;
constexpr int kWindow = 2 * kWing;
constexpr int kPhases = 256;
// Seconds of the input that are kept: the last step can be late by 45% even with
// one step in an eight-second cycle.
constexpr double kHeard = 11.63;
constexpr double kFedBack = 8.0;  // and of what is fed back

double cycleMs(double requested, int count, double sr) {
    // Even the earliest swung head must have a full interpolation window behind the writer.
    return clamp(requested, count * max(1.0, 1000.0 * kWing / (0.55 * sr)), 8000.0);
}

struct Glide {
    double value = 0.0, goal = 0.0;

    void aim(double to, bool snap) {
        goal = to;
        if (snap) value = to;
    }
    double tick(double speed) {
        if (value != goal) {
            const double d = goal - value;
            value = abs(d) < 1e-10 ? goal : value + speed * d;
        }
        return value;
    }
};

// Positive strengths glide in dB. Give zero its own fade so that muting is
// exact and starting an echo never sweeps up from an arbitrary dB floor.
struct Strength {
    Glide logarithm, gate;
    double gain = 0.0, value = 0.0;

    void aim(double to, bool snap) {
        if (to > 0.0) {
            gain = to;
            logarithm.aim(log(to), snap || value == 0.0);
        } else if (logarithm.value != logarithm.goal) {
            logarithm.goal = logarithm.value;
            gain = exp(logarithm.value);
        }
        gate.aim(to > 0.0 ? 1.0 : 0.0, snap);
        if (snap) value = to;
    }
    double tick(double speed) {
        const double open = gate.tick(speed);
        const double strength = logarithm.tick(speed);
        value = open * (strength == logarithm.goal ? gain : exp(strength));
        return value;
    }
};

// A second edit mid-splice replaces only the destination of the next splice. Neither
// head that's audible has to teleport, even with a time change on every sample.
struct Splice {
    double old = 0.0, next = 0.0, goal = 0.0;
    int elapsed = 0;

    void aim(double to, bool snap) {
        goal = to;
        if (snap) {
            old = to;
            next = to;
            elapsed = 0;
        }
    }
    bool starting() const { return elapsed == 0 && goal != next; }
    double tick(int frames) {
        if (elapsed == 0) {
            if (goal == next) return 1.0;
            old = next;
            next = goal;
        }
        if (++elapsed >= frames) {
            elapsed = 0;
            return 1.0;
        }
        const double u = (1.0 * elapsed) / frames;
        return u * u * (3.0 - 2.0 * u);
    }
};

// A moving read should have the same top end at and between samples. The two
// neighbouring fractional phases also interpolate continuously through an integer.
struct Kernel {
    Array<Array<double, kWindow>, kPhases + 1> weights;

    void prepare() {
        for (int p = 0; p <= kPhases; ++p) {
            double total = 0.0;
            for (int k = 0; k < kWindow; ++k) {
                const double x = kWing - k - (1.0 * p) / kPhases;
                const double a = pi * x / kWing;
                // A four-term window weighted for flatness through two thirds of Nyquist.
                const double window = 0.36488835 + 0.49146177 * cos(a) + 0.13511165 * cos(2.0 * a) +
                                      0.00853823 * cos(3.0 * a);
                const double weight = p == 0 || p == kPhases ? (x == 0.0 ? 1.0 : 0.0)
                                                             : window * sin(pi * x) / (pi * x);
                weights[p][k] = weight;
                total += weight;
            }
            for (int k = 0; k < kWindow; ++k) weights[p][k] /= total;
        }
    }
};

struct History {
    Buffer<double> data;
    int length = 0, write = 0;

    void prepare(int size) {
        length = size + kWindow;
        data.resize(length + kWindow);
    }
    void push(double value) {
        data[write] = value;
        // Mirror the beginning so that even a window straddling zero is contiguous.
        if (write < kWindow) data[write + length] = value;
        if (++write == length) write = 0;
    }
    double read(const Kernel& kernel, double time) const {
        const int whole = toInt(time);
        const double fraction = time - whole;
        int start = write - whole - kWing;
        if (start < 0) start += length;
        if (fraction < 1e-9) return data[start + kWing];
        if (fraction > 1.0 - 1e-9) return data[start + kWing - 1];
        const double position = fraction * kPhases;
        const int row = toInt(position);
        const double t = position - row;
        const auto& a = kernel.weights[row];
        const auto& b = kernel.weights[row + 1];
        double result = 0.0;
        for (int k = 0; k < kWindow; ++k) result += data[start + k] * (a[k] + t * (b[k] - a[k]));
        return result;
    }
};

double travelLimit(double depth, double hz, double sr) {
    // Reserve some head speed for automation above the steady sweep.
    return min(depth * 0.001, 0.16 / (twoPi * hz)) * sr;
}

double excursion(double delay, double travel) {
    return max(0.0, min(min(0.5 * delay, delay - kWing), travel));
}

// Moving a depth or polarity control can demand a faster read than the LFO
// itself. Limit the change in displacement on each audible head independently.
// A new, still silent head can start anywhere.
struct Movement {
    double old = 0.0, current = 0.0;

    double follow(double now, double target) const { return now + clamp(target - now, -0.2, 0.2); }

    double hear(const History& line, const Kernel& kernel, const Splice& head, double amount,
                double travel, double wave, bool start) {
        if (start) old = current;
        const double target = excursion(head.next, travel) * wave;
        current = start ? target : follow(current, target);
        const double value = line.read(kernel, head.next + current);
        if (amount == 1.0) return value;
        old = follow(old, excursion(head.old, travel) * wave);
        return lerp(line.read(kernel, head.old + old), value, amount);
    }
};

// A trapezoidal integrator keeps its state across changes of cutoff. Low and
// high sum to the input, so the middle of the colour lane can be exactly flat.
struct LowPass {
    double state = 0.0;

    double run(double x, double coefficient) {
        const double difference = (x - state) * coefficient;
        const double y = state + difference;
        state = abs(y + difference) < 1e-25 ? 0.0 : y + difference;
        return y;
    }
};

double corner(double hz, double sr) {
    const double k = tan(pi * min(hz / sr, 0.45));
    return k / (1.0 + k);
}

struct Colour {
    Glide coefficient, dark, thin;
    LowPass left, right;

    void aim(double value, double sr, bool snap) {
        const double hz = value < 0.0 ? 18000.0 * pow(48.0, value) : 45.0 * pow(80.0, value);
        coefficient.aim(corner(hz, sr), snap);
        dark.aim(clamp(-value * 3.0, 0.0, 1.0), snap);
        thin.aim(clamp(value * 3.0, 0.0, 1.0), snap);
    }
    void tick(double speed) {
        coefficient.tick(speed);
        dark.tick(speed);
        thin.tick(speed);
    }
    double paint(double x, LowPass& pole) {
        const double low = pole.run(x, coefficient.value);
        return x + dark.value * (low - x) - thin.value * low;
    }
};

struct Voice {
    Splice head;
    Movement offsetL, offsetR;
    Strength level;
    Glide left, right, side, motion;
    Colour colour;
    double cp = 0.0, sp = 0.0, cw = 0.0, sw = 0.0;
    double peak = 0.0;

    void start(int k) {
        // Adjacent echoes diverge even in patterns with just two divisions.
        const double angle = k * 2.399963229728653;
        cp = cos(angle);
        sp = sin(angle);
        cw = cos(0.71 - angle * 0.73);
        sw = sin(0.71 - angle * 0.73);
    }

    void position(double pan, bool snap) {
        const double a = (pan + 1.0) * (0.25 * pi);
        left.aim(pan == 0.0 ? 1.0 : pan == 1.0 ? 0.0 : sqrt(2.0) * cos(a), snap);
        right.aim(pan == 0.0 ? 1.0 : pan == -1.0 ? 0.0 : sqrt(2.0) * sin(a), snap);
        side.aim(1.0 - abs(pan), snap);
    }
};

struct Scatter {
    Buffer<double> samples;
    int at = 0;

    void prepare(double sr, double ms) { samples.resize(roundToInt(sr * ms * 0.001)); }
    double run(double x, double g) {
        const double old = samples[at];
        const double y = old - g * x;
        const double write = x + g * y;
        samples[at] = abs(write) < 1e-25 ? 0.0 : write;
        if (++at == samples.size()) at = 0;
        return y;
    }
};

struct Return {
    History line;
    LowPass bass, treble;
    Scatter a, b, c, d;

    void prepare(double sr, bool right) {
        line.prepare(ceilToInt(sr * kFedBack));
        // Unlike lengths decorrelate a mono return. Fixed allpasses have unit gain.
        a.prepare(sr, right ? 2.63 : 2.21);
        b.prepare(sr, right ? 4.07 : 4.71);
        c.prepare(sr, right ? 8.39 : 7.51);
        d.prepare(sr, right ? 12.17 : 13.31);
    }

    double listen(const Kernel& kernel, const Splice& head, double fade, double blur) {
        double x = line.read(kernel, head.next);
        if (fade < 1.0) x = lerp(line.read(kernel, head.old), x, fade);
        const double cloud = d.run(c.run(b.run(a.run(x, 0.61), -0.68), 0.57), 0.64);
        return lerp(x, cloud, blur);
    }

    double send(double x, double low, double high, double cutLow, double cutHigh) {
        const double hp = x - cutLow * bass.run(x, low);
        const double y = hp + cutHigh * (treble.run(hp, high) - hp);
        // Only the return sees the knee. Its slope is at most one, and a loud
        // transient on the first pass keeps its shape even with feedback on.
        const double excess = max(0.0, abs(y) - 0.75);
        const double limited =
            excess == 0.0 ? y : sign(y) * (0.75 + excess / sqrt(1.0 + 16.0 * excess * excess));
        line.push(abs(limited) < 1e-25 ? 0.0 : limited);
        return y;
    }
};
