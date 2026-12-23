// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Two fixed read positions trade places. Dragging past a transient crossfades
// two copies of it without the pitch sweep of a moving delay line.
struct ReadHead {
    Array<double, 32> tap;
    int start = 0, count = 1;
    double position = -1.0;

    void place(double shift) {
        position = shift;
        const int lag = floorToInt(shift);
        const double part = shift - lag;
        if (part == 0.0) {
            start = lag;
            count = 1;
            return;
        }
        const int radius = min(16, lag + 1);
        start = lag - radius + 1;
        count = 2 * radius;
        // In live mode a sub-frame correction has no future samples.
        // Meet the moment conditions of the longest centred interpolant
        // that fits. At one tap on either side this is linear interpolation.
        const double x = shift - start;
        if (radius < 8) {
            for (int j = 0; j < count; ++j) {
                double c = 1.0;
                for (int k = 0; k < count; ++k)
                    if (j != k) c *= (x - k) / (j - k);
                tap[j] = c;
            }
            return;
        }
        // Shift the window with the fractional position. A Blackman
        // window's sidelobes keep the passband ripple small enough for
        // a cancellation test. Normalise DC even for an asymmetric tail.
        double norm = 0.0;
        double s = sin(pi * x) / pi;
        for (int j = 0; j < count; ++j) {
            const double z = x - j;
            const double c = cos(pi * z / radius);
            tap[j] = (0.34 + 0.5 * c + 0.16 * c * c) * s / z;
            norm += tap[j];
            s = -s;
        }
        for (int j = 0; j < count; ++j) tap[j] /= norm;
    }
    double read(const Buffer<double>& ring, int head) const {
        const int at = head - start;
        if (count == 1) return ring[at & 8191];
        double result = 0.0;
        for (int j = 0; j < count; ++j) result += tap[j] * ring[(at - j) & 8191];
        return result;
    }
};

struct Transit {
    Buffer<double> ring;
    Array<ReadHead, 2> reads;
    int head = 0, active = 0, remaining = 0, length = 0;
    void prepare(double rate) {
        ring.resize(8192);
        length = max(4, roundToInt(rate * .005));
    }
    double feed(double x, double shift) {
        ring[head] = x;
        if (remaining == 0 && reads[active].position != shift) {
            remaining = reads[active].position < 0.0 ? 0 : length;
            active = 1 - active;
            reads[active].place(shift);
        }
        double y = reads[active].read(ring, head);
        if (remaining > 0) {
            --remaining;
            const double d = remaining * 1.0 / length;
            y = lerp(y, reads[1 - active].read(ring, head), d * d * (3 - 2 * d));
        }
        head = (head + 1) & 8191;
        return y;
    }
};

struct Pivot {
    double s1 = 0.0, s2 = 0.0, g = 0.0, k = 0.0, last = 0.0;
    double high(double x, double hz, double rate) {
        if (last != hz) {
            last = hz;
            g = tan(pi * hz / rate);
            k = 1.0 / (1.0 + g * (g + 1.41421356237));
        }
        const double hp = (x - s2 - (1.41421356237 + g) * s1) * k;
        const double bp = g * hp + s1;
        s1 = bp + g * hp;
        s2 += 2.0 * g * bp;
        return hp;
    }
};

struct Fader {
    double value = 0.0;
    double step(bool on, double speed) {
        value = on ? min(1.0, value + speed) : max(0.0, value - speed);
        return value;
    }
};

struct Level {
    double peak = 0.0;
    int hold = 0;
    void push(double x, double fall, int keep) {
        if (abs(x) >= peak) {
            peak = abs(x);
            hold = keep;
        } else if (hold > 0)
            --hold;
        else
            peak *= fall;
    }
};
