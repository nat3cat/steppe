// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
double formant(double phase, double f, double centre, double width, double rate) {
    // f is the oscillator's positive frequency. Four widths either side
    // leave at most 65 partials and omit terms quieter than -138 dB.
    const double w = clamp(width, 1.0, 8.0 * f);
    const double c = max(0.0, centre);
    const double high = 0.49 * rate;
    const double first = max(1.0, -floor((4.0 * w - c) / f));
    const double last = floor(min(high, c + 4.0 * w) / f);
    if (first > last) return 0.0;

    const double u = (first * f - c) / w;
    double weight = exp(-u * u);
    double wave = sin(first * phase);
    const double fade = 0.04 * rate;
    double y = weight * wave * min(1.0, max(0.0, high - first * f) / fade);
    if (first == last) return y;

    // The ratios of successive Gaussian weights form a geometric
    // progression. Here at least two terms fit, so f/w is at most 8.
    const double step = f / w;
    double ratio = exp(-step * (2.0 * u + step));
    const double change = exp(-2.0 * step * step);
    // sin((h+1)*phase) from the two preceding harmonics.
    const double twice = 2.0 * cos(phase);
    double previous = sin((first - 1.0) * phase);
    for (int j = 1; j <= 64; ++j) {
        const double h = first + j;
        if (h > last) break;
        const double next = twice * wave - previous;
        previous = wave;
        wave = next;
        weight *= ratio;
        ratio *= change;
        y += weight * wave * min(1.0, max(0.0, high - h * f) / fade);
    }
    return y;
}
