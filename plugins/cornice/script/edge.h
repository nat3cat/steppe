// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The remote lobes of a sinc alternate in sign. A long run near Nyquist
// can add up at a later cut, even when the short meters are well below
// the ceiling. Track that component on both sides of the bend.
struct BandEdge {
    static constexpr double pole = 0.98;
    static constexpr double longPole = 0.9995;
    double input = 0.0, output = 0.0, previous = 0.0, depth = 0.0;
    double scale = 1.0, exposure = 0.0;

    double shape(double point, double sample, double turn, double coefficient, double distant,
                 double tonal) {
        input = point - pole * input;
        const double next = sample - pole * output;
        // A quiet alternating component under a second note can reinforce
        // a crest far back in time. A resolved tone already budgets for
        // that sum over its whole cycle.
        const double remote = (0.9 - 0.55 * tonal) * abs(distant);
        const double strength = max(remote, max(abs(input), 0.9 * abs(next)));
        if (strength < 2.8 && turn == 0.0 && depth == 0.0 && exposure == 0.0) {
            previous = sample;
            scale = 1.0;
            return sample;
        }
        const double demand = clamp((strength - 2.8) / 0.95, 0.0, 1.0);
        // Hold across the troughs of a slowly beating carrier. A two-tap
        // average puts a zero at Nyquist and leaves DC alone. Approach it
        // without reaching it, so alternating samples still have a voice.
        depth = max(demand, depth - 0.002);
        // After a loud cut, even a quiet carrier building up from zero
        // can lift a crest on the other side. Watch for frequencies high
        // enough for their third harmonic to reach Nyquist as well.
        exposure = max(turn, exposure - 0.002);
        const double carrier = clamp(2.0 * (1.6 - coefficient), 0.0, 1.0);
        const double amount = max(depth, exposure * carrier);
        const double mix = amount * amount * (3.0 - 2.0 * amount);
        const double y = sample + 0.495 * mix * (previous - sample);
        previous = sample;
        scale = 1.0 - 0.875 * mix;
        return y;
    }

    // The averaging filter leaves slow motion almost unchanged even
    // immediately after a burst at Nyquist.
    double forecastScale(double coefficient) const {
        return scale + (1.0 - scale) * (0.5 + 0.25 * coefficient);
    }

    void hear(double sample) { output = sample - pole * output; }
};
