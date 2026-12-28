// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Keep a little room above the protected phases for longer reconstruction
// filters. This limits the tops of crests. It never turns down the dry path.
constexpr double baseRoom = 0.005;
constexpr double coldRoom = 0.105;

struct Reserve {
    double one = 0.0, two = 0.0, three = 0.0;
    double power = 0.0, residue = 0.0, brightness = 0.0;
    double fraction = coldRoom, inset = 0.0;

    double room(double sample, double energy, double confidence, double coefficient, double tonal,
                double recentMiss) {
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
        // The energy sum has a DC gain of four. Bring the harmonic
        // allowance in only as the recent RMS passes half the ceiling.
        const double weight = clamp(60.0 * miss, 0.063 * 0.063, 1.0);
        const double level = min(1.0, 0.7 * energy);
        const double uncertain = 1.12 * sqrt(power * weight) * level;
        const double generated =
            energy <= 1.0 || brightness <= 0.01
                ? 0.0
                : 0.95 * (sqrt(brightness) - 0.1) * min(1.0, 3.0 * (energy - 1.0));
        const double driven =
            energy <= 8.5 ? 0.0 : min(1.0, 0.2 * (energy - 8.5)) * min(0.065, 0.44 * sqrt(power));
        // 1 - cos(w) leaves the bass alone, reaching unity at a
        // quarter of the sample rate.
        const double fast = 0.007 * min(1.0, 1.0 - 0.5 * coefficient) * level;
        double target = baseRoom + min(0.215, fast + max(uncertain, max(generated, driven)));
        // A regular waveform can stop at any phase. Keep some room to
        // end a run of near-ceiling samples, especially above the bass.
        const double regular = max(0.0, 1.0 - 50.0 * recentMiss);
        if (regular > 0.0) {
            const double motion = clamp(260.0 * (1.0 - 0.5 * coefficient - 0.0025), 0.0, 1.0);
            target = max(target, baseRoom + 0.048 * motion * level * regular);
            // For a resolved tone, hold the space constant over its cycle.
            // Modulating it at the crests would generate new partials.
            if (tonal > 0.0) {
                const double speed = max(0.0, 0.2 - 0.5 * coefficient);
                target += tonal * (baseRoom + 0.012 + 0.075 * speed * speed - target);
                // During the handover the two proposals can differ in phase.
                target = min(baseRoom + 0.215, target + 0.1 * tonal * (1.0 - tonal));
            }
            // A new sound can arrive as abruptly after a quiet, steady
            // note as it can after silence.
            const double idle = clamp((1.0 - energy) / 0.75, 0.0, 1.0);
            target = max(target, coldRoom * idle * regular);
        }
        // On an unpredictable signal the first loud crest can arrive
        // before the reserve has had time to rise. Keep a small floor.
        target = max(target, baseRoom + 0.015 * (1.0 - regular));
        if (energy < 0.115) target = max(target, coldRoom);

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
