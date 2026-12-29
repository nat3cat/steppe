// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Keep a little room above the protected phases for longer reconstruction
// filters. This limits the tops of crests. It never turns down the dry path.
constexpr double baseRoom = 0.005;
constexpr double coldRoom = 0.105;

struct Reserve {
    double one = 0.0, two = 0.0, three = 0.0;
    double power = 0.0, residue = 0.0, brightness = 0.0;
    double distant = 0.0;
    double fraction = coldRoom, inset = 0.0;

    // Track the long alternating tail separately from the short
    // band-edge filter. A carrier can leave a significant sum behind
    // even when all of its samples were quite small.
    void hear(double x) {
        distant = x - BandEdge::longPole * distant;
        if (abs(distant) < 1e-40) distant = 0.0;
    }

    double room(double sample, double energy, double confidence, double coefficient, double tonal,
                double recentMiss, double joint) {
        // The third difference rejects smooth motion. Normalise it to
        // unity gain at Nyquist. Even predictable motion needs some space.
        const double difference = 0.125 * ((sample - three) + 3.0 * (two - one));
        power += 0.09 * (difference * difference - power);

        // The predictor can follow the input exactly while the shoulder
        // generates harmonics. Cancel that fundamental on the shaped path
        // and measure how much of the remainder builds up near Nyquist.
        residue = 0.25 * (sample + two - coefficient * one) - 0.96 * residue;
        brightness += 0.045 * (residue * residue - brightness);
        three = two;
        two = one;
        one = sample;
        if (power < 1e-40) power = 0.0;
        if (brightness < 1e-40) brightness = 0.0;
        if (abs(residue) < 1e-40) residue = 0.0;

        const double miss = sqrt(max(0.0, 1.0 - confidence));
        // Below this energy coldRoom is the minimum. Here the uncertainty
        // is below .046 and even the highest spectral floor is below .1,
        // so none of the other requests can raise it.
        if (energy < 0.115 && coefficient >= -1.43 && power < 0.25 && abs(distant) < 25.0)
            return settle(coldRoom, miss);
        // A new sound can arrive as abruptly after a quiet, steady
        // note as it can after silence.
        const double regular = max(0.0, 1.0 - 50.0 * recentMiss);
        const double idle =
            energy < 0.115 ? coldRoom : coldRoom * clamp((1.0 - energy) / 0.75, 0.0, 1.0) * regular;
        // Use one allowance for a resolved cycle. All the motion and
        // uncertainty terms below have zero weight once the fit takes over.
        double cycle = 0.0;
        if (tonal > 0.0 && regular > 0.0) {
            const double speed = max(0.0, 0.2 - 0.5 * coefficient);
            const double slow = clamp(coefficient, 0.0, 1.0);
            cycle = baseRoom + 0.012 + 0.075 * speed * speed + 0.015 * slow;
            if (tonal == 1.0) return settle(max(cycle, idle), miss);
        }
        // The energy sum has a DC gain of four. Bring the harmonic
        // allowance in only as the recent RMS passes half the ceiling.
        const double weight = clamp(60.0 * miss, 0.063 * 0.063, 1.0);
        const double level = min(1.0, 0.7 * energy);
        const double uncertain = 1.12 * sqrt(power * weight) * level;
        // Only a fitted tone can reduce the maximum allowance.
        if (uncertain >= 0.215 && tonal == 0.0) return settle(baseRoom + 0.215, miss);
        const double generated =
            energy <= 1.0 || brightness <= 0.01
                ? 0.0
                : 0.95 * (sqrt(brightness) - 0.1) * min(1.0, 3.0 * (energy - 1.0));
        // Above 8.5 the level has reached one. From weight 0.16 up,
        // uncertainty already covers the driven term (1.12 × 0.4 > 0.44).
        const double driven = energy <= 8.5 || weight >= 0.16
                                  ? 0.0
                                  : min(1.0, 0.2 * (energy - 8.5)) * min(0.065, 0.44 * sqrt(power));
        // 1 - cos(w) leaves the bass alone, reaching unity at a
        // quarter of the sample rate.
        const double fast = 0.007 * min(1.0, 1.0 - 0.5 * coefficient) * level;
        double target = baseRoom + min(0.215, fast + max(uncertain, max(generated, driven)));
        // A regular waveform can stop at any phase. Keep some room to
        // end a run of near-ceiling samples, especially above the bass.
        if (regular > 0.0) {
            const double motion = clamp(260.0 * (1.0 - 0.5 * coefficient - 0.0025), 0.0, 1.0);
            target = max(target, baseRoom + (0.048 + 0.092 * max(0.0, -0.5 * coefficient)) *
                                                motion * level * regular);
            if (tonal > 0.0) {
                target += tonal * (cycle - target);
                // During the handover the two proposals can differ in phase.
                target = min(baseRoom + 0.215, target + 0.1 * tonal * (1.0 - tonal));
            }
        }
        // A new carrier can arrive before this reserve has time to
        // grow. Allow for both fast motion and imperfect prediction.
        const double motion = 0.062 * clamp(36.0 * (0.999 - 0.5 * coefficient), 0.0, 1.0);
        // Release some headroom on smooth, sustained overload. Save it
        // for the first attack and for abrupt changes of direction, since
        // the reserve can only grow by a tenth per sample.
        const double attack = min(0.019, max(0.019 - 0.002 * (energy - 4.0), 10.0 * recentMiss));
        // A narrow shoulder can hold a slow crest close to the ceiling.
        const double narrow = 0.033 * max(0.0, 2.0 * joint - 1.0);
        const double high = max(attack, 0.006 + max(narrow, -0.065 * coefficient));
        const double changed = 0.046 * min(1.0, 60.0 * recentMiss);
        const double tail = min(0.14, 0.004 * max(0.0, abs(distant) - 1.5));
        const double floor = max(max(high, motion), max(changed, tail));
        target = max(target, baseRoom + (1.0 - tonal) * floor);
        return settle(max(target, idle), miss);
    }

    double settle(double target, double miss) {
        // History was normalised with earlier limits. Bound their ratio
        // in both directions, including product rounding. See the tap
        // sum in the processor tests.
        fraction = clamp(target, 0.965 * fraction, (1.10 - 1e-15) * fraction);
        // When the forecast is uncertain, leave room to change direction
        // on the next sample without following a bad prediction.
        inset = min(0.275, 1.65 * (fraction - baseRoom) * min(1.0, 3.5 * miss));
        return fraction;
    }
};
