// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Integrating 3u² - 2u³ gives a knee with a continuous second derivative.
// Subtracting a translated copy bends the slope back to unity at the
// reduction limit. It still works when the two knees overlap.
double bend(double level, double span) {
    const double distance = level + 0.5 * span;
    if (distance <= 0.0) return 0.0;
    if (distance >= span) return level;
    const double u = distance / span;
    return distance * u * u * (1.0 - 0.5 * u);
}

struct CurveLaw {
    double threshold = -18.0, slope = 0.0, range = 0.0, span = 0.0;
    void set(double start, double ratio, double width, double maximum) {
        threshold = start;
        slope = 1.0 - 1.0 / ratio;
        span = width * slope;
        range = maximum;
    }
    double reduction(double db) const {
        const double excess = (db - threshold) * slope;
        return bend(excess, span) - bend(excess - range, span);
    }
};

double pole(double ms, double rate) { return 1.0 - exp(-1000.0 / (ms * rate)); }

struct Times {
    double attack = 0.0, release = 0.0, memory = 0.0, charge = 0.0, relax = 0.0;
    double integrate = 0.0;
    int hang = 0;
    void set(double rate, double riseMs, double fallMs, double stayMs, double soak) {
        attack = pole(riseMs, rate);
        release = pole(fallMs, rate);
        hang = roundToInt(stayMs * 0.001 * rate);
        memory = 3.0 * soak;
        charge = pole(180.0, rate);
        relax = pole(max(150.0, 2.5 * fallMs), rate);
        integrate = pole(7.5, rate);
    }
};

struct Envelope {
    double amount = 0.0, stored = 0.0;
    int stay = 0;

    double next(double request, const Times& t) {
        if (request >= amount) {
            amount += (request - amount) * t.attack;
            stay = t.hang;
        } else if (stay > 0) {
            stay = min(stay - 1, t.hang);
        } else {
            // A snare spike barely charges the slow cell. The same peak
            // on a long bed leaves it full. Use the ratio of stored to
            // live reduction to stretch recovery, never to add gain.
            const double support = min(1.0, stored / max(0.5, amount));
            amount += (request - amount) * t.release / (1.0 + t.memory * support);
            if (amount < 1e-8) amount = 0.0;
        }
        stored += (amount - stored) * (amount > stored ? t.charge : t.relax);
        return amount;
    }
};

struct Detector {
    Crest peak, horizon;
    Envelope envelope;
    double a = 0.0, b = 0.0, level = -120.0;

    void prepare(double rate, int advance) {
        peak.prepare(1 + roundToInt(0.0025 * rate));
        horizon.prepare(advance + 1);
    }

    double read(double x, double average, const Times& t, const CurveLaw& law) {
        const double power = x * x;
        a += (power - a) * t.integrate;
        b += (a - b) * t.integrate;
        const double captured = peak.push(power);
        // Crossfade energies. Avoid cancellation at the RMS end after
        // a very large isolated sample.
        const double sensed = horizon.push(captured * (1.0 - average) + b * average);
        level = 10.0 * log10(max(1e-12, sensed));
        return envelope.next(law.reduction(level), t);
    }
};

// A short ramp with exact endpoints keeps a unity setting transparent.
double fade(double here, bool target, double step) {
    return target ? min(1.0, here + step) : max(0.0, here - step);
}
