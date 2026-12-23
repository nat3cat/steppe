// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The order of the strongest partial is not known. Look for a common
// fundamental, then allow the modes of a stiff string to pull sharp.

constexpr int kPeaks = 16;
constexpr int kModes = 16;

struct Peak {
    double hz = 0.0, amplitude = 0.0, phase = 0.0;
};

struct Pitch {
    Array<Peak, kModes> rows;
    double first = 0.0;
    double stretch = 0.0;
    double clarity = 0.0;
    double level = 0.0;
    int count = 0;
    bool found = false;
};

struct Comb {
    Array<Peak, kPeaks> peaks;
    int size = 0;
    double step = 1.0, sum = 0.0;
    double best = 0.0, base = 0.0;
    Pitch result;

    void clear(double spacing) {
        size = 0;
        step = spacing;
        sum = 0.0;
        best = 0.0;
        base = 0.0;
    }

    void keep(double hz, double a, double phase) {
        if (size == kPeaks && a <= peaks[kPeaks - 1].amplitude) return;
        int i = min(size, kPeaks - 1);
        for (; i > 0 && a > peaks[i - 1].amplitude; --i) peaks[i] = peaks[i - 1];
        peaks[i].hz = hz;
        peaks[i].amplitude = a;
        peaks[i].phase = phase;
        size = min(size + 1, kPeaks);
    }

    // Unwrap the motion of stable partials, once the window estimates
    // agree on the cycle count. A changing amplitude can skew a peak
    // position while the centre phase stays a good measure of period.
    void refine(const Pitch& old, double elapsed) {
        if (!old.found || elapsed < 0.001) return;
        const double band = 0.24 * step;
        for (int i = 0; i < size; ++i) {
            Peak& p = peaks[i];
            if (p.amplitude < peaks[0].amplitude * 0.008) break;
            for (int j = 0; j < kModes; ++j) {
                const Peak& q = old.rows[j];
                if (q.amplitude <= 0.0 || abs(p.hz - q.hz) > band) continue;
                const double cycles = p.phase - q.phase - p.hz * elapsed;
                const double shift = (cycles - roundToInt(cycles)) / elapsed;
                if (abs(shift) < 0.10 * step) p.hz += shift;
                break;
            }
        }
    }

    // Use amplitudes for the choice of octave. A quiet third harmonic
    // can break the tie between a missing fundamental and its octave.
    // Use powers for the amount of the input explained by this choice.
    void tryPitch(double f) {
        if (f < 15.1 || f > 4650.0 || f < 5.5 * step) return;
        const double scale = 1.0 / f;
        double score = 0.0;
        for (int i = 0; i < size; ++i) {
            const double a = peaks[i].amplitude;
            if (a < 0.012 * peaks[0].amplitude) break;
            const double hz = peaks[i].hz;
            const int n = roundToInt(hz * scale);
            if (n < 1 || n > kModes) continue;
            const double error = abs(hz - n * f);
            const double allowed = min(0.28 * f, 0.42 * step + 0.018 * hz + 0.001 * hz * n);
            if (error >= allowed) continue;
            const double u = error / allowed;
            score += a * (1.0 - 0.72 * u * u) / (1.0 + 0.021 * (n - 1) + 0.030 * max(0, n - 2));
        }
        if (score > best) {
            best = score;
            base = f;
        }
    }

    void candidates(int start, int end) {
        for (int i = start; i < min(end, size); ++i) {
            if (peaks[i].amplitude < 0.04 * peaks[0].amplitude) break;
            for (int h = 1; h <= 10; ++h) tryPitch(peaks[i].hz / h);
        }
    }

    // For a string, (frequency / order)^2 is affine in order squared.
    // Centre at the first partial. A missing fundamental is a short
    // extrapolation. With one reliable peak the slope is unobservable.
    void fit(double minimum) {
        result.found = false;
        result.first = 0.0;
        result.clarity = 0.0;
        result.level = 0.0;
        result.count = 0;
        result.stretch = 0.0;
        if (size == 0 || base == 0.0 || sum <= 0.0) return;
        const double peak = peaks[0].amplitude;
        double sw = 0.0, sx = 0.0, sy = 0.0, xx = 0.0, xy = 0.0;
        double recovered = 0.0;
        // On stiff strings the later modes can lie closer to the next
        // harmonic than their own. Establish the curve on the first seven.
        for (int pass = 0; pass < 2; ++pass) {
            const double anchor = pass == 0 ? base : result.first;
            const double b = result.stretch * 1.0e-6;
            if (pass == 1 && result.count == 0) break;
            result.count = 0;
            for (int i = 0; i < kModes; ++i) result.rows[i].amplitude = 0.0;
            sw = sx = sy = xx = xy = recovered = 0.0;
            for (int i = 0; i < size; ++i) {
                const Peak& p = peaks[i];
                if (p.amplitude < peak * 0.009) break;
                const double r = p.hz / anchor;
                // Solve b h^4 + (1 - b) h^2 - r^2 = 0 without subtracting
                // two nearly equal numbers as stiffness approaches zero.
                const double inverse =
                    b == 0.0 ? r
                             : sqrt(2.0 * r * r /
                                    (1.0 - b + sqrt((1.0 - b) * (1.0 - b) + 4.0 * b * r * r)));
                const int h = roundToInt(inverse);
                if (h < 1 || h > kModes || (pass == 0 && h > 7)) continue;
                if (result.rows[h - 1].amplitude > 0.0) continue;
                const double error = abs(p.hz - h * anchor * sqrt(1.0 + b * (h * h - 1.0)));
                const double limit = pass == 0 ? 0.019 + 0.0015 * h : 0.012;
                if (error >= min(0.30 * base, 0.43 * step + limit * p.hz)) continue;
                result.rows[h - 1] = p;
                result.count += 1;
                const double x = h * h - 1.0;
                const double y = p.hz / h;
                const double w = p.amplitude / peak;
                sw += w;
                sx += w * x;
                sy += w * y * y;
                xx += w * x * x;
                xy += w * x * y * y;
                recovered += p.amplitude * p.amplitude;
            }
            if (sw <= 0.0) return;
            const double det = sw * xx - sx * sx;
            double slope = 0.0;
            if (result.count > 1 && det > 1.0e-6)
                slope = clamp((sw * xy - sx * sy) / det, 0.0, 0.004 * base * base);
            const double f = sqrt(max(1.0, (sy - slope * sx) / sw));
            // A pair of slightly detuned partials need not be the modes
            // of a string. Keep a clearly audible fundamental authoritative.
            const Peak& low = result.rows[0];
            const double trust = clamp((low.amplitude / peak - 0.025) * 6.0, 0.0, 1.0);
            result.first = f + trust * (low.hz - f);
            result.stretch = 1000000.0 * slope / (result.first * result.first);
            if (result.count == size) break;
        }
        result.level = sqrt(recovered);
        result.clarity = min(1.0, (35.0 / 9.0) * recovered / sum);
        result.found = result.level > minimum && result.clarity >= 0.51 && result.first >= 15.4 &&
                       result.first <= 4600.0;
    }
};
