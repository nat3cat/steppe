// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Average the entries of a stereo covariance matrix before forming
// any ratio. An interval of silence then has no opinion about width.
struct Panorama {
    Array<double, kColumns> sum, difference, cross, db;
    bool valid = false;
    int last = 0;

    double leaning(int i) const {
        return sum[i] > 1e-12 ? clamp(difference[i] / sum[i], -1.0, 1.0) : 0.0;
    }
    double mono(int i) const {
        const double u = sum[i] > 1e-12 ? clamp(cross[i] / sum[i], -1.0, 1.0) : 1.0;
        return 10.0 * log10(max(1e-12, .5 + .5 * u));
    }
    double correlation(int i) const {
        const double a = sum[i], b = difference[i];
        const double both = sqrt(max(0.0, a * a - b * b));
        return both > 1e-12 ? clamp(cross[i] / both, -1.0, 1.0) : 0.0;
    }
    void widen(const Panorama& p) {
        valid = p.valid;
        if (!valid) return;
        for (int j = 0; j < kColumns; ++j) {
            double total = 0.0, diff = 0.0, covariance = 0.0, norm = 0.0;
            for (int k = max(0, j - 17); k <= min(kColumns - 1, j + 17); ++k) {
                const double w = 18.0 - abs(k - j);
                total += p.sum[k] * w;
                diff += p.difference[k] * w;
                covariance += p.cross[k] * w;
                norm += w;
            }
            sum[j] = total / norm;
            difference[j] = diff / norm;
            cross[j] = covariance / norm;
            db[j] = 10.0 * log10(max(1e-14, sum[j]));
        }
    }
    void copy(const Panorama& p) {
        for (int j = 0; j < kColumns; ++j) {
            sum[j] = p.sum[j];
            difference[j] = p.difference[j];
            cross[j] = p.cross[j];
            db[j] = p.db[j];
        }
        valid = p.valid;
    }
};

struct Projection {
    Spectrum fft;
    Array<double, 2049> across, pan;
    Array<double, kColumns> mix, lr, stereo;

    // Split L+iR at a pair of conjugate bins. The same Hann kernel
    // and the same handovers apply to total, right minus left and dot
    // product, so the three remain the entries of a valid matrix.
    void split() {
        const double scale = 8.0 / (kPane * kPane);
        for (int i = 0; i <= 2048; ++i) {
            const int j = (kPane - i) & 4095;
            const double a = fft.real[i], b = fft.real[j], c = fft.imag[i], d = fft.imag[j];
            const double l = .5 * (a + b), p = .5 * (c - d);
            const double r = .5 * (c + d), q = .5 * (b - a);
            across[i] = 2.0 * scale * (l * r + p * q);
            pan[i] = scale * (r * r + q * q - l * l - p * p);
        }
    }
    void measure(Panorama& view, const SharedArray<float, 24576>& data, int now, double rate,
                 int average) {
        if (!fft.made) fft.tables();
        fft.nyquist = min(24000.0, rate * .5);
        int elapsed = now - view.last;
        if (elapsed < 0) {
            view.valid = false;
            elapsed = now;
        }
        if (!elapsed || (view.valid && elapsed < roundToInt(rate * .027))) return;
        view.last = now;
        const int fast = fullStage(rate), mid = middleStage(rate);
        const double medium = rate * exp2(-mid);
        for (int pane = 0; pane < 3; ++pane) {
            const int stage = pane == 0 ? fast : pane == 1 ? mid : mid + 2;
            const int factor = roundToInt(exp2(stage));
            fft.transform(data, 8192 * pane, idiv(now, factor));
            split();
            for (int j = 0; j < kColumns; ++j) {
                const double f = fft.hz(j);
                const double w =
                    pane == 0 ? 1.0
                              : clamp(2.0 - f / (medium * (pane == 1 ? .102 : .022)), 0.0, 1.0);
                if (w <= 0.0) continue;
                const double u = kPane * factor * f / rate;
                mix[j] = lerp(mix[j], fft.read(u), w);
                lr[j] = lerp(lr[j], fft.weighted(across, u), w);
                stereo[j] = lerp(stereo[j], fft.weighted(pan, u), w);
            }
        }
        const double seconds = elapsed / rate;
        for (int j = 0; j < kColumns; ++j) {
            const double tau = average == 1   ? 1.0
                               : average == 2 ? 5.0
                                              : .058 + .28 / (1.0 + fft.hz(j) / 180.0);
            const double w = view.valid ? 1.0 - exp(-seconds / tau) : 1.0;
            view.sum[j] = lerp(view.sum[j], mix[j], w);
            view.difference[j] = lerp(view.difference[j], stereo[j], w);
            view.cross[j] = lerp(view.cross[j], lr[j], w);
            const double db = 10.0 * log10(max(view.sum[j], 1e-14));
            const double alpha =
                view.valid ? 1.0 - exp(-seconds / (db > view.db[j] ? .033 : .083)) : 1.0;
            view.db[j] = lerp(view.db[j], db, alpha);
        }
        view.valid = true;
    }
    void select(const Panorama& p) {
        for (int i = 0; i < kColumns; ++i) fft.shown[i] = p.db[i];
        fft.valid = p.valid;
    }
};
