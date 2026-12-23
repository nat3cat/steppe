// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A sample at t votes for gain reduction over the whole support of
// the smoothing kernel. At t + lead every term of the convolution is
// at least that sample's vote. The same argument holds for a margin
// around t if the peak window is widened at both ends.
struct Flight {
    WindowMean a, b, c;

    void prepare(int lead) {
        const int part = idiv(lead, 3);
        a.prepare(part + 1);
        b.prepare(idiv(lead - part, 2) + 1);
        c.prepare(lead - part - idiv(lead - part, 2) + 1);
    }
    double push(double x) { return max(0.0, c.push(b.push(a.push(x)))); }
};

double demand(double level, double width) {
    if (level <= -width * 0.5) return 0.0;
    if (level >= width * 0.5) return level;
    const double x = level / width + 0.5;
    return width * x * x * x * (1.0 - 0.5 * x);
}

struct Talon {
    Crest high, recent;
    WindowMean energy;
    Flight onset, recovery;
    double envelope = 0.0, peak = 0.0, cut = 0.0;

    void prepare(double rate, int lead, int guard) {
        const int period = max(1, roundToInt(rate * .032));
        high.prepare(lead + 2 * guard + 1);
        recent.prepare(period);
        energy.prepare(period);
        onset.prepare(lead);
        recovery.prepare(lead);
    }

    // Energy is measured before peak holding. A single steep attack
    // contributes one frame, a low note can support its own reduction
    // through the gap between two pressure maxima.
    void follow(double amplitude, double level, double width, double weight, double decay) {
        const double db = 20.0 * log10(max(1.0e-12, amplitude));
        const double request = demand(db, width);
        const double top = high.push(request);
        const double previous = recent.push(request);
        const double mean = max(0.0, energy.push(level * level));
        const double floorDb = 10.0 * log10(max(1.0e-24, mean * 5.0 * weight));
        const double floorCut = min(previous, demand(floorDb, width));
        envelope = max(max(top, floorCut), envelope * decay);
        if (envelope < 1.0e-10) envelope = 0.0;
        peak = onset.push(top);
        cut = max(peak, recovery.push(envelope));
        if (cut < 1.0e-9) cut = 0.0;
    }
};

// Set the stereo coupling from the part of the current envelope
// due to the actual peak. A returning channel can recover on its own
// without moving a sound across the image on the initial hit.
double coupling(const Talon& l, const Talon& r, double attack, double release) {
    const double peak = max(l.peak, r.peak);
    const double gain = max(l.cut, r.cut);
    return release + (attack - release) * clamp(peak / max(1.0e-10, gain), 0.0, 1.0);
}
