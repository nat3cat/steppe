// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// These searches run only on a direct editor gesture. The resulting
// root, fine tune and boundaries are ordinary, undoable parameters.
struct SampleTuner {
    Array<double, 2048> x;
    Array<double, 641> agreement;
    double pitch = 0.0, strength = 0.0;

    void find(const AudioFile& f, int start, int finish, double sr) {
        pitch = 0.0;
        strength = 0.0;
        const int stride = max(1, roundToInt(sr / 12000.0));
        const int size = min(2048, idiv(finish - start, stride));
        if (size < 40) return;
        const int width = size * stride;
        const int stop = min(finish - width, start + roundToInt(sr * 1.75));
        int pos = start, side = 0;
        double power = 0.0;
        // A tonal passage just behind the attack is more reliable than
        // the key or stick noise at the loudest single sample.
        for (int j = 0; j < 26; ++j) {
            const int a = min(stop, start + idiv(width, 10) + j * max(1, idiv(width, 3)));
            for (int c = 0; c < min(2, f.channels()); ++c) {
                const double rms = f.rms(c, a, a + width);
                if (rms > power) {
                    power = rms;
                    side = c;
                    pos = a;
                }
            }
            if (a >= stop) break;
        }
        if (power < 1e-7) return;
        double mean = 0.0;
        for (int i = 0; i < size; ++i) {
            double value = 0.0;
            for (int j = 0; j < stride; ++j) value += f.sample(side, pos + i * stride + j);
            x[i] = value / stride;
            mean += x[i];
        }
        for (int i = 0; i < size; ++i) x[i] -= mean / size;
        const int limit = min(640, min(roundToInt(sr / stride / 24.0), idiv(size, 2)));
        const int low = max(2, floorToInt(sr / stride / 3000.0));
        double peak = 0.0;
        bool valley = false;
        for (int lag = 0; lag <= limit; ++lag) {
            double xx = 0.0, xy = 0.0;
            for (int i = lag; i < size; i += 2) {
                const double a = x[i], b = x[i - lag];
                xx += a * a + b * b;
                xy += a * b;
            }
            agreement[lag] = 2.0 * xy / (xx + 1e-18);
            if (agreement[lag] < 0.0) valley = true;
            if (valley && lag >= low) peak = max(peak, agreement[lag]);
        }
        if (peak < .47) return;
        valley = false;
        for (int i = 1; i < limit; ++i) {
            const double a = agreement[i - 1], v = agreement[i], b = agreement[i + 1];
            if (v < 0.0) valley = true;
            if (!valley || i < low || v < .94 * peak || v < a || v <= b) continue;
            const double delta = .5 * (b - a) / max(1e-12, 2.0 * v - a - b);
            pitch = ftom(sr / ((i + delta) * stride));
            strength = v;
            return;
        }
    }
};

double seamScore(const AudioFile& f, int a, int b, int span, int skip) {
    double error = 0.0, energy = 1e-15;
    for (int c = 0; c < min(f.channels(), 2); ++c) {
        for (int i = -span; i < span; i += skip) {
            const double x = f.sample(c, a + i);
            const double y = f.sample(c, b + i);
            const double w = 1.0 - abs(i) * 1.0 / span;
            error += (x - y) * (x - y) * w;
            energy += (x * x + y * y) * w;
        }
    }
    return error / energy;
}

int joinLoop(const AudioFile& f, int start, int current, int stop, double sr) {
    const int span = clamp(roundToInt(.0045 * sr), 32, 1024);
    const int radius = min(roundToInt(.06 * sr), max(1, idiv(current - start, 3)));
    const int first = max(start + 2, current - radius), last = min(stop, current + radius);
    int best = current;
    double low = 1e10;
    int stride = max(1, idiv(span, 34));
    for (int pass = 0; pass < 2; ++pass) {
        const int a = pass == 0 ? first : max(first, best - stride);
        const int b = pass == 0 ? last : min(last, best + stride);
        const int step = pass == 0 ? stride : 1;
        low = 1e10;
        for (int candidate = a; candidate <= b; candidate += step) {
            const double cost = seamScore(f, start, candidate, span, step) +
                                .005 * abs(candidate - current) / max(1, radius);
            if (cost < low) {
                best = candidate;
                low = cost;
            }
        }
    }
    return best;
}

// Prefer a crossing common to both channels. Return the closest quiet
// frame on material without a sign change in the visible neighbourhood.
int crossing(const AudioFile& f, int at, int radius) {
    if (radius < 1 || at <= 0 || at >= f.frames()) return at;
    double best = 1e25;
    int selected = at;
    const double peak =
        max(f.peak(0, at - radius, at + radius + 1), f.peak(1, at - radius, at + radius + 1));
    for (int i = max(1, at - radius); i <= min(at + radius, f.frames() - 1); ++i) {
        double score = .28 * peak * abs(i - at) / radius;
        for (int c = 0; c < 2; ++c) {
            const double a = f.sample(c, i - 1), b = f.sample(c, i);
            score += abs(b) + (a * b > 0.0 ? .20 * peak : 0.0);
        }
        if (score < best || (score == best && abs(i - at) < abs(selected - at))) {
            best = score;
            selected = i;
        }
    }
    return selected;
}
