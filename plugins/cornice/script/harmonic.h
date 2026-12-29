// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The sinusoid and its continuation must use the same partials. A third
// harmonic approaching the transition band needs a little extra room
// because removing part of it can raise the crest.
struct Partials {
    double third = 0.0, fifth = 0.0;

    double value(double u, double peak) const {
        if (third == 0.0) return peak * u;
        const double z = 1.0 - u * u;
        return peak * u * (1.0 + z * (third + z * fifth));
    }

    double margin(double coefficient) const {
        const double speed = max(0.0, -0.5 * coefficient);
        return 0.05 * speed * speed + 0.5 * third * max(0.0, 1.38 - coefficient);
    }
};

struct Taper {
    Array<double, 12> weight = {1.0,        1.0,        1.0,  0.96984631, 0.88302222, 0.75,
                                0.58682409, 0.41317591, 0.25, 0.11697778, 0.03015369, 0.0};
};

// Fit a single sinusoid to the driven samples. The same curve then serves
// both this sample and every point of its proposed continuation.
struct Harmonic {
    static constexpr double maxMiss = 0.005;
    static constexpr double maxCoefficient = 1.99;
    double mix = 0.0;
    Petal curve;
    double amplitude = 0.0, inverse = 0.0, peak = 0.0, slope = 0.0;
    Partials partials;
    double edge = 0.0, top = 0.0;

    double rise(double value, double start, double end) const {
        const double t = clamp((value - start) / (end - start), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    }

    void fit(double x, double left, double right, double coefficient, double miss,
             const Petal& arc) {
        mix = 0.0;
        amplitude = 0.0;
        peak = 0.0;
        curve = arc;
        // Leave the lows to the two chords. At Nyquist both neighbours
        // coincide, so keep the estimate defined even for an exact
        // alternating sequence. The in-phase part still measures its peak.
        if (miss >= maxMiss || coefficient >= maxCoefficient) return;
        const double cosine = 0.5 * coefficient;
        const double sine2 = max(1e-8, 1.0 - cosine * cosine);
        // Tighten the confidence test as the quadrature estimate
        // becomes more sensitive to prediction errors. Leave room for
        // quantisation noise even at a zero crossing near Nyquist.
        const double tolerance = maxMiss * max(0.0001, sine2 * sine2);
        if (miss >= tolerance) return;
        // Taking the central difference cancels the in-phase part.
        // What remains is the quadrature component times the sine of the step.
        const double across = 0.5 * (right - left);
        const double square = x * x + across * across / sine2;
        // A sine drives each alternating sum by the reciprocal of
        // |1 + pole exp(-iw)|. Leave space before either one engages.
        // At high frequencies the reconstruction can also need room
        // before a narrow shoulder starts to bend.
        const double pole = BandEdge::pole;
        const double longPole = BandEdge::longPole;
        const double quick = 2.35 * 2.35 * (1.0 + pole * pole + pole * coefficient);
        const double slow = 6.4 * 6.4 * (1.0 + longPole * longPole + longPole * coefficient);
        edge = sqrt(min(quick, slow));
        const double speed = max(0.0, -cosine);
        // Bring in the fit before the alternating sum starts to colour
        // different parts of a steady cycle by different amounts.
        const double zone =
            max(min(0.39, 0.56 * edge), 0.84 - 0.18 * speed * speed - max(0.0, 1.0 - edge));
        const double onset = min(arc.joint, arc.cap * zone);
        // The two-sample estimate can round up at the joint.
        if (square <= onset * onset * (1.0 + 1e-11)) return;
        amplitude = sqrt(square);
        inverse = 1.0 / amplitude;
        const double span = min(0.1 * (arc.cap - onset), 0.2 * arc.cap * edge);
        mix = rise(-miss, -tolerance, -0.1 * tolerance) *
              rise(-coefficient, -maxCoefficient, -1.97) * rise(amplitude - onset, 0.0, span);

        // Keep the diagonal and round the fitted crest a little earlier
        // to leave room for reconstruction, even on a narrow shoulder.
        Petal crest = arc;
        crest.cap -= 0.006 * arc.cap;
        peak = crest.project(amplitude);
        const double ratio = peak * inverse;
        const double s = max(0.0, 1.0 - ratio * ratio);

        // A cubic with a small fifth-order shoulder leaves room for
        // a rounded crest even at extreme levels. Taper each harmonic
        // before it can return through Nyquist.
        partials.third = 0.46 * s * rise(coefficient, 1.21, 1.33);
        partials.fifth = 0.12 * s * s * rise(coefficient, 1.632679, 1.740368);
        top = 0.984 - partials.margin(coefficient);
        slope = ratio * (1.0 - 2.0 * partials.third);
    }

    // Bend the amplitude once for the whole cycle. Bending individual
    // samples again would put the rejected harmonics straight back in.
    double scale(double limit, double recovery) const {
        Petal room;
        room.cap = limit * min(top - recovery, edge);
        room.joint = room.cap - min(0.01 * limit, 0.2 * room.cap);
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
        return partials.value(x * inverse, peak);
    }
};

// Certify a whole window of a resolved note against one fixed model.
// A high confidence estimate alone cannot justify skipping the filters.
// Check both the recurrence and the actual normalised output. The
// processor tests bound every reconstruction of this model and its fade.
struct Cycle {
    static constexpr int history = 49;
    static constexpr double residual = 1e-6;
    static constexpr double mismatch = 2e-5;
    static constexpr double radiusError = 1.9e-5;
    static constexpr double maxStep = 1.97;

    Partials partials;
    double step = 0.0, peak = 0.0, previous = 0.0, last = 0.0;
    int span = 0;

    bool admit(double unit, double sample, double coefficient, const Harmonic& tone, double gain) {
        if (span == 0 || abs(sample - partials.value(unit, peak)) > mismatch ||
            (span >= 2 && abs(unit + previous - step * last) > residual)) {
            span = 0;
            if (abs(coefficient) > maxStep || gain > tone.top + 1e-12) return false;
            step = coefficient;
            partials = tone.partials;
            peak = gain;
            if (abs(sample - partials.value(unit, peak)) > mismatch) return false;
        }
        previous = last;
        last = unit;
        span = min(span + 1, history);
        if (span < history) return false;
        // The last pair fixes a sine in both directions. Its squared
        // amplitude, times sin²(w), must be close to sin²(w).
        const double sine2 = 1.0 - 0.25 * step * step;
        const double power = last * last + previous * previous - step * last * previous;
        return abs(power - sine2) < radiusError * sine2;
    }

    void finish(Array<double, 12>& path) const {
        Taper taper;
        double a = previous, b = last;
        for (int j = 0; j < 11; ++j) {
            const double next = step * b - a;
            path[j] = partials.value(next, peak) * taper.weight[j];
            a = b;
            b = next;
        }
        path[11] = 0.0;
    }
};
