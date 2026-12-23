// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The analysis runs in the editor. Absence of a view costs the audio
// thread three writes per frame, regardless of buffer size.
constexpr int kLens = 8192;

struct Survey {
    Array<int, kLens> index;
    Array<double, 4096> cosine, sine, co, quad;
    Array<double, kLens> real, imag;
    Array<double, kLens> a, b;
    bool made = false, sound = false, clear = false, inverse = false;
    double match = 0.0, confidence = 0.0, proposed = 0.0;
    double scale = 1.0, best = 0.0;
    int anchor = 4096;
    void tables() {
        for (int i = 0; i < kLens; ++i) {
            int dst = 0, n = i;
            for (int j = 0; j < 13; ++j) {
                dst = dst * 2 + (n & 1);
                n = n >> 1;
            }
            index[i] = dst;
            if (i < 4096) {
                cosine[i] = cos(twoPi * i / kLens);
                sine[i] = -sin(twoPi * i / kLens);
            }
        }
        made = true;
    }
    void fft() {
        int stride = kLens;
        for (int half = 1; half < kLens; half *= 2) {
            stride = stride >> 1;
            for (int j = 0; j < kLens; j += 2 * half) {
                for (int i = 0; i < half; ++i) {
                    const int lo = j + i, hi = lo + half;
                    const double c = cosine[i * stride], s = sine[i * stride];
                    const double u = c * real[hi] - s * imag[hi];
                    const double v = c * imag[hi] + s * real[hi];
                    real[hi] = real[lo] - u;
                    imag[hi] = imag[lo] - v;
                    real[lo] += u;
                    imag[lo] += v;
                }
            }
        }
    }
    // Continue the same correlation function between samples. Repeated
    // differentiation of a rotating phasor costs one complex multiply.
    double refine(int peak) const {
        double lag = peak;
        for (int pass = 0; pass < 4; ++pass) {
            double slope = 0.0, bend = 0.0, x = 1.0, y = 0.0;
            const double u = cos(twoPi * lag / kLens), v = sin(twoPi * lag / kLens);
            for (int i = 1; i < 4096; ++i) {
                const double t = x * u - y * v;
                y = x * v + y * u;
                x = t;
                const double w = twoPi * i / kLens;
                slope -= w * (x * quad[i] + y * co[i]);
                bend -= w * w * (x * co[i] - y * quad[i]);
            }
            if (abs(bend) < 1e-10) break;
            lag = clamp(lag - clamp(slope / bend, -.4, .4), peak - .58, peak + .58);
        }
        if (abs(lag - peak) < .007) return peak;
        return clamp(lag, -2048.0, 2048.0);
    }

    void compare() {
        if (!made) tables();
        sound = false;
        clear = false;
        inverse = false;
        match = 0.0;
        best = 0.0;
        proposed = 0.0;
        confidence = 0.0;
        double aa = 0.0, bb = 0.0, maximum = 0.0, level = 0.0;
        anchor = 4096;
        for (int i = 0; i < kLens; ++i) {
            const int d = min(i, 8191 - i);
            const double edge = d >= 512 ? 1.0 : .5 - .5 * cos(pi * d / 512.0);
            const double x = a[i] * edge, y = b[i] * edge;
            aa += x * x;
            bb += y * y;
            real[index[i]] = x;
            imag[index[i]] = y;
            maximum = max(maximum, max(abs(a[i]), abs(b[i])));
            if (abs(x) + abs(y) > level) {
                level = abs(x) + abs(y);
                anchor = i;
            }
        }
        scale = .925 / max(maximum, .000001);
        if (min(aa, bb) < 1e-10) return;
        sound = true;
        fft();

        // A+iB packs the two real transforms. Recover their cross spectrum
        // from the mirrored bins. Return two correlations in one transform:
        // a partially whitened estimate for timing and a full-band reading
        // to tell a shared event from two unrelated sources.
        const double norm = sqrt(aa * bb);
        double weight = 0.0;
        for (int i = 1; i < 4096; ++i) {
            const int j = kLens - i;
            const double ar = .5 * (real[i] + real[j]);
            const double ai = .5 * (imag[i] - imag[j]);
            const double br = .5 * (imag[i] + imag[j]);
            const double bi = .5 * (real[j] - real[i]);
            const double x = (ar * br + ai * bi) / norm;
            const double y = (ai * br - ar * bi) / norm;
            const double radius = sqrt(x * x + y * y);
            const double flatten = 1.0 / sqrt(.003 + radius);
            co[i] = flatten * x;
            quad[i] = flatten * y;
            weight += 2.0 * radius * flatten;
            real[i] = co[i] + y;
            imag[i] = x - quad[i];
            real[j] = co[i] - y;
            imag[j] = x + quad[i];
        }
        real[0] = 0.0;
        real[4096] = 0.0;
        imag[0] = 0.0;
        imag[4096] = 0.0;
        for (int i = 0; i < kLens; ++i) {
            const int j = index[i];
            if (j > i) {
                const double r = real[i], s = imag[i];
                real[i] = real[j];
                imag[i] = imag[j];
                real[j] = r;
                imag[j] = s;
            }
        }
        fft();
        int peak = 0;
        for (int i = -2048; i <= 2048; ++i) {
            const double h = abs(real[i & 8191]);
            if (h > best) {
                peak = i;
                best = h;
            }
        }
        if (best < 1e-9) return;
        double next = 0.0;
        for (int i = -2048; i <= 2048; ++i)
            if (abs(i - peak) > 8) next = max(next, abs(real[i & 8191]));
        inverse = real[peak & 8191] < 0.0;
        match = imag[peak & 8191] / kLens;
        confidence = best / max(.001, weight);
        // Repeating tones often have excellent correlation at many lags.
        // A prompt guess on those signals is worse than a manual nudge.
        clear =
            next < .81 * best && confidence > .155 && abs(match) > .12 && (match < 0) == inverse;
        proposed = refine(peak);
        // Centre the strongest common event. Averaging its two times
        // keeps both on screen as the user closes the gap between them.
        if (clear) {
            double strongest = 0.0;
            for (int i = max(0, peak); i < min(kLens, kLens + peak); ++i) {
                const double shared = abs(a[i] * b[i - peak]);
                if (shared > strongest) {
                    strongest = shared;
                    anchor = i - idiv(peak, 2);
                }
            }
        }
    }
};
