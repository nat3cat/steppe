// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// How long what a plug-in holds takes to die away, for setTail() and
// setSettling(). Included in a script's namespace.

// Time constants from full scale down to -120 dBFS: ln(10^6).
constexpr double kToSilence = 13.8155;

// Stages one after another (filters, a follower and the gain it moves), each
// given by the time it takes to fall to 1/e, in samples or in seconds. The
// slowest decides how long they ring; each of the others lets it start later.
struct Decay {
    double slowest = 0.0, others = 0.0;

    void add(double tau) {
        others += min(tau, slowest);
        slowest = max(tau, slowest);
    }
    // Two poles with this damping (1/Q), at `hz`; one pole with damping 0.
    void resonance(double hz, double damping) {
        const double w = twoPi * hz;
        if (damping <= 0.0)
            add(1.0 / w);
        else if (damping < 2.0)
            add(2.0 / (damping * w));
        else
            add(0.5 * (damping + sqrt(damping * damping - 4.0)) / w);
    }
    // Two trapezoidal integrators warped to `g`, or one (damping 0), in samples.
    void integrators(double g, double damping) {
        if (damping <= 0.0) {
            radius(abs(1.0 - g) / (1.0 + g));
        } else if (damping < 2.0) {
            const double k = damping * g;
            radius(sqrt((1.0 - k + g * g) / (1.0 + k + g * g)));
        } else {
            // Near half the sample rate it is the fast one of the two that
            // lands close to the unit circle, at the far side.
            const double fast = g * (0.5 * damping + sqrt(0.25 * damping * damping - 1.0));
            const double slow = g * g / fast;
            radius(max(abs(1.0 - fast) / (1.0 + fast), abs(1.0 - slow) / (1.0 + slow)));
        }
    }
    // The poles of 1 + a1/z + a2/z^2, in samples.
    void poles(double a1, double a2) {
        const double d = a1 * a1 - 4.0 * a2;
        radius(d < 0.0 ? sqrt(a2) : 0.5 * (abs(a1) + sqrt(d)));
    }
    // A pole's distance from the centre of the unit circle.
    void radius(double r) {
        if (r > 1e-9) add(-1.0 / log(min(r, 1.0 - 1e-12)));
    }
    // Until nothing above -120 dBFS is left of a sound that began `above` dB
    // over full scale. Ten more for a stage that answers louder than it was
    // asked, as a resonance does.
    double time(double above = 0.0) const {
        return slowest * (kToSilence + 0.1151293 * (10.0 + max(above, 0.0))) + 3.0 * others;
    }
};

// How long a loop repeats itself: each lap comes back `gain` times as loud. A
// steady tone's laps have added up to 1 / (1 - gain) when it ends.
double echoes(double lap, double gain) {
    const double g = abs(gain);
    if (g >= 1.0) return 1e12;
    return g < 1e-6 ? lap : lap * (1.0 + ceil((kToSilence - log(1.0 - g)) / -log(g)));
}

// A length for setTail() and setSettling(): rounded up in steps of an eighth
// of its size, so a modulated setting does not tell the host a new one with
// every block; endless beyond what they can say.
int lasting(double samples) {
    if (samples > 1.5e9) return -1;
    if (samples < 8.0) return ceilToInt(max(samples, 0.0));
    const double step = exp2(floor(log2(samples)) - 3.0);
    return ceilToInt(ceil(samples / step) * step);
}
