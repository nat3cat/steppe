// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Fit a single sinusoid to the driven samples. The same curve then serves
// both this sample and every point of its proposed continuation.
struct Harmonic {
    static constexpr double maxMiss = 0.005;
    double mix = 0.0;
    Shoulder curve;
    double amplitude = 0.0, inverse = 0.0, peak = 0.0, slope = 0.0;
    double third = 0.0, fifth = 0.0, seventh = 0.0, ninth = 0.0;
    double edge = 0.0, speed = 0.0;

    double rise(double value, double start, double end) const {
        const double t = clamp((value - start) / (end - start), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    }

    void fit(double x, double previous, double coefficient, double miss, const Shoulder& arc) {
        mix = 0.0;
        amplitude = 0.0;
        peak = 0.0;
        curve = arc;
        // Leave the lows alone. Close to either end of the band the
        // quadrature estimate divides by a vanishing sine.
        if (miss >= maxMiss || coefficient >= 1.99 || coefficient <= -1.999) return;
        const double cosine = 0.5 * coefficient;
        const double sine2 = 1.0 - cosine * cosine;
        // Tighten the confidence test as the quadrature estimate
        // becomes more sensitive to prediction errors.
        const double tolerance = maxMiss * sine2 * sine2;
        if (miss >= tolerance) return;
        // Subtract the in-phase part of the previous sample. What
        // remains is the quadrature component times the sine of the step.
        const double across = previous - cosine * x;
        const double square = x * x + across * across / sine2;
        // A sine drives the alternating sum by the reciprocal of
        // |1 + pole exp(-iw)|. Leave a little space before it engages.
        // At high frequencies the reconstruction can also need room
        // before a narrow shoulder starts to bend.
        const double pole = BandEdge::pole;
        const double response = 2.35 * sqrt(1.0 + pole * pole + pole * coefficient);
        edge = max(0.39, response);
        speed = max(0.0, -cosine);
        const double zone = max(0.39, 0.84 - 0.18 * speed * speed - max(0.0, 1.0 - response));
        const double onset = min(arc.joint, arc.cap * zone);
        // The two-sample estimate can round up at the joint.
        if (square <= onset * onset * (1.0 + 1e-11)) return;
        amplitude = sqrt(square);
        inverse = 1.0 / amplitude;
        mix = rise(-miss, -tolerance, -0.1 * tolerance) * rise(-coefficient, -1.99, -1.97) *
              rise(coefficient, -1.999, -1.99) *
              rise(amplitude - onset, 0.0, 0.1 * (arc.cap - onset));

        // Keep the diagonal and round the fitted crest a little earlier
        // to leave room for reconstruction, even on a narrow shoulder.
        Shoulder top = arc;
        top.cap -= 0.006 * arc.cap;
        peak = top.project(amplitude);
        const double ratio = peak * inverse;
        const double s = max(0.0, 1.0 - ratio * ratio);

        // Successive terms of u / sqrt(1 - s * (1 - u*u)) add at most
        // one odd partial each. Fade the third out early as it carries
        // the most energy. The others fade from 82 to 98% of Nyquist.
        // Thresholds of 2 cos(fraction * pi / degree) avoid an inverse cosine.
        // Each partial fades before the one below it. The derivative
        // in powers of 1 - u*u then has only nonnegative coefficients.
        const double s2 = s * s;
        third = 0.5 * s * rise(coefficient, 1.21, 1.33);
        fifth = 0.375 * s2 * rise(coefficient, 1.632679, 1.740368);
        seventh = 0.3125 * s2 * s * rise(coefficient, 1.809654, 1.866087);
        ninth = 0.2734375 * s2 * s2 * rise(coefficient, 1.884115, 1.918628);
        slope = ratio * (1.0 - 2.0 * third);
    }

    // Bend the amplitude once for the whole cycle. Bending individual
    // samples again would put the rejected harmonics straight back in.
    double scale(double limit, double recovery) const {
        Shoulder room;
        room.cap = limit * min(0.984 - 0.05 * speed * speed - recovery, edge);
        room.joint = room.cap - 0.01 * limit;
        return room.project(peak) / peak;
    }

    double project(double x) const {
        // Keep a safe fallback even if a forecast queries an unused fit.
        if (amplitude == peak) return curve.cap > 0.0 ? curve.project(x) : 0.0;
        const double excess = abs(x) - amplitude;
        if (excess > 0.0) {
            // Outside the fitted cycle, continue with the same tangent
            // and spend only the remaining space above the rounded crest.
            const double step = slope * excess;
            const double room = curve.cap - peak;
            return sign(x) * (peak + room * (step / sqrt(room * room + step * step)));
        }
        const double u = x * inverse;
        if (third == 0.0) return peak * u;
        const double z = 1.0 - u * u;
        return peak * u * (1.0 + z * (third + z * (fifth + z * (seventh + z * ninth))));
    }
};
