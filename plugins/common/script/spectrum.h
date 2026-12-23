// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A stereo spectrum at three time scales. A 4096-sample window should
// neither smear a consonant for a second nor put four bass notes in one bin.
// The audio side only keeps samples. All transforms run in the editor.

constexpr int kPane = 4096, kColumns = 768;

struct Octave {
    Array<double, 32> memory;
    // A half-band FIR. The odd taps other than the middle one vanish.
    // Its DC response is exactly one, including after many stages.
    double read(int p) const {
        return 0.5 * memory[(p - 15) & 31] +
               0.31455790677 * (memory[(p - 14) & 31] + memory[(p - 16) & 31]) -
               0.09507248852 * (memory[(p - 12) & 31] + memory[(p - 18) & 31]) +
               0.04670609228 * (memory[(p - 10) & 31] + memory[(p - 20) & 31]) -
               0.02444082994 * (memory[(p - 8) & 31] + memory[(p - 22) & 31]) +
               0.01225365017 * (memory[(p - 6) & 31] + memory[(p - 24) & 31]) -
               0.00551534895 * (memory[(p - 4) & 31] + memory[(p - 26) & 31]) +
               0.00206100508 * (memory[(p - 2) & 31] + memory[(p - 28) & 31]) -
               0.00054998689 * (memory[p & 31] + memory[(p - 30) & 31]);
    }
};

int fullStage(double rate) { return rate <= 108000.0 ? 0 : rate <= 216000.0 ? 1 : 2; }
int middleStage(double rate) {
    if (rate <= 32000.0) return 1;
    if (rate <= 64000.0) return 2;
    if (rate <= 128000.0) return 3;
    if (rate <= 256000.0) return 4;
    return 5;
}

struct SpectrumTap {
    Array<Octave, 7> left, right;
    int fast = 0, medium = 0, clock = 0;
    void tune(double rate) {
        fast = fullStage(rate);
        medium = middleStage(rate);
    }
    void push(SharedArray<float, 24576>& samples, double a, double b) {
        int frame = clock;
        clock = (clock + 1) & 268435455;
        double l = a, r = b;
        for (int i = 0; i <= medium + 2; ++i) {
            if (i == fast || i == medium || i == medium + 2) {
                const int base = i == fast ? 0 : i == medium ? 8192 : 16384;
                const int at = base + (frame & 4095);
                samples[at] = static_cast<float>(l);
                samples[at + kPane] = static_cast<float>(r);
            }
            if (i == medium + 2) break;
            left[i].memory[frame & 31] = l;
            right[i].memory[frame & 31] = r;
            if ((frame & 1) == 0) break;
            l = left[i].read(frame);
            r = right[i].read(frame);
            frame = frame >> 1;
        }
    }
};

struct Spectrum {
    Array<int, kPane> reverse;
    Array<double, kPane> real, imag, window;
    Array<double, 2048> cosine, sine;
    Array<double, 2049> power;
    Array<double, kColumns> target, shown, smoothed;
    bool made = false, valid = false;
    int last = 0, frames = 0;
    double nyquist = 24000.0;
    double hz(int i) const { return 10.0 * exp2(i * log2(nyquist / 10.0) / (kColumns - 1)); }

    double column(double frequency) const {
        return clamp(log2(frequency / 10.0) * (kColumns - 1) / log2(nyquist / 10.0), 0.0,
                     kColumns - 1.0);
    }
    double level(double frequency) const {
        const double at = column(frequency);
        const int i = min(kColumns - 2, floorToInt(at));
        return lerp(shown[i], shown[i + 1], at - i);
    }

    // Prefer a local summit near the cursor. A taller neighbour can win
    // across a small trough, but a distant harmonic won't take over.
    double peak(double frequency) const {
        if (!valid) return 0.0;
        const double scale = log2(nyquist / 10.0) / (kColumns - 1);
        const double center = column(frequency);
        const int range = ceilToInt(0.18 / scale);
        const int a = max(1, floorToInt(center) - range);
        const int b = min(kColumns - 2, ceilToInt(center) + range);
        double best = -200.0;
        int index = 0;
        for (int i = a; i <= b; ++i) {
            if (shown[i] < -100.0 || shown[i] < shown[i - 1] || shown[i] <= shown[i + 1]) continue;
            const double distance = (center - i) * scale;
            const double score = shown[i] - 540.0 * distance * distance;
            if (score > best) {
                best = score;
                index = i;
            }
        }
        if (index == 0) return 0.0;
        const double l = shown[index - 1], m = shown[index], r = shown[index + 1];
        const double delta = 0.5 * (r - l) / max(0.00001, 2.0 * m - l - r);
        return hz(index) * exp2(delta * scale);
    }

    void tables() {
        for (int k = 0; k < kPane; ++k) {
            int n = k, r = 0;
            for (int j = 0; j < 12; ++j) {
                r = (r << 1) + (n & 1);
                n = n >> 1;
            }
            reverse[k] = r;
            const double angle = twoPi * k / kPane;
            window[k] = 0.5 - 0.5 * cos(angle);
            if (k < 2048) {
                cosine[k] = cos(angle);
                sine[k] = -sin(angle);
            }
        }
        made = true;
    }

    // The real channel and the imaginary channel share a transform.
    // The sum of conjugate-bin powers rejects their cross term, even
    // for equal and opposite inputs. A full-scale sine in both reads 0.
    void transform(const SharedArray<float, 24576>& data, int base, int head) {
        for (int i = 0; i < kPane; ++i) {
            const int from = base + ((head + i) & 4095);
            const int to = reverse[i];
            real[to] = data[from] * window[i];
            imag[to] = data[from + kPane] * window[i];
        }
        int stride = kPane;
        for (int width = 1; width < kPane; width *= 2) {
            stride = stride >> 1;
            for (int start = 0; start < kPane; start += width * 2) {
                for (int k = 0; k < width; ++k) {
                    const int a = start + k, b = a + width;
                    const double c = cosine[k * stride], s = sine[k * stride];
                    const double x = c * real[b] - s * imag[b];
                    const double y = s * real[b] + c * imag[b];
                    real[b] = real[a] - x;
                    imag[b] = imag[a] - y;
                    real[a] += x;
                    imag[a] += y;
                }
            }
        }
        for (int k = 0; k <= 2048; ++k) {
            const int j = (kPane - k) & 4095;
            power[k] =
                (real[k] * real[k] + imag[k] * imag[k] + real[j] * real[j] + imag[j] * imag[j]) *
                (4.0 / (kPane * kPane));
        }
    }

    // A biweight kernel around the cursor bins. It widens with frequency
    // but the level of an isolated sinusoid must stay put. Account for
    // the two neighbours of a Hann-windowed tone in the normalization.
    double weighted(const Array<double, 2049>& bins, double position) const {
        const double radius = max(2.0, 0.027 * position);
        const int first = max(0, ceilToInt(position - radius));
        const int end = min(2048, floorToInt(position + radius));
        double sum = 0.0;
        for (int k = first; k <= end; ++k) {
            const double x = (k - position) / radius;
            const double w = 1.0 - x * x;
            sum += w * w * bins[k];
        }
        const double w = 1.0 - 1.0 / (radius * radius);
        return sum / (1.0 + 0.5 * w * w);
    }

    double read(double position) const { return weighted(power, position); }

    void measure(const SharedArray<float, 24576>& data, int now, double rate) {
        if (!made) tables();
        nyquist = min(24000.0, rate * 0.5);
        const int fast = fullStage(rate), mid = middleStage(rate);
        const double midRate = rate * exp2(-mid);
        for (int pane = 0; pane < 3; ++pane) {
            const int stage = pane == 0 ? fast : pane == 1 ? mid : mid + 2;
            transform(data, 8192 * pane, idiv(now, roundToInt(exp2(stage))));
            const double toBin = kPane * exp2(stage) / rate;
            for (int i = 0; i < kColumns; ++i) {
                const double f = hz(i);
                const double mix =
                    pane == 0 ? 1.0
                              : clamp(2.0 - f / (midRate * (pane == 1 ? 0.102 : 0.022)), 0.0, 1.0);
                if (mix <= 0.0) continue;
                target[i] = lerp(target[i], read(f * toBin), mix);
            }
        }
    }

    void advance(const SharedArray<float, 24576>& data, int now, double rate, bool freeze) {
        if (freeze && valid) return;
        int elapsed = now - last;
        if (elapsed == 0) return;
        if (elapsed < 0) {
            valid = false;
            elapsed = now;
        }
        last = now;
        frames += elapsed;
        if (frames >= roundToInt(rate * 0.028) || !valid) {
            measure(data, now, rate);
            const double dt = frames / rate;
            for (int i = 0; i < kColumns; ++i) {
                const double time = 0.048 + 0.26 / (1.0 + hz(i) / 155.0);
                smoothed[i] =
                    valid ? lerp(smoothed[i], target[i], 1.0 - exp(-dt / time)) : target[i];
            }
            frames = 0;
        }
        for (int i = 0; i < kColumns; ++i) {
            const double db = 10.0 * log10(1.0e-14 + smoothed[i]);
            const double age = db > shown[i] ? 0.035 : 0.10;
            shown[i] = valid ? lerp(shown[i], db, 1.0 - exp(-elapsed / (rate * age))) : db;
        }
        valid = true;
    }
};
