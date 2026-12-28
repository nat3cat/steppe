// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct FacetMeasure {
    double power = 0.0, overlap = 0.0;

    void join(double& level, double& repeated) {
        const double oldPower = power, oldOverlap = overlap;
        power = level;
        overlap = repeated;
        level += oldPower;
        repeated += oldOverlap;
    }
};

struct Facet {
    double previous = 0.0, earlier = 0.0;
    double lastEnergy = 0.0, lastChange = 0.0;
    double positive = 0.0, negative = 0.0;
    double mean = 0.0, projected = 0.0, limit = 0.0;
    double integration = 0.0;
    double one = 0.0, two = 0.0, three = 0.0, four = 0.0;
    Array<FacetMeasure, 46> window;
    int head = 0;

    // Sum 32 measurements and then 16 of those sums. Each stage joins
    // disjoint windows, so old samples fall out without a running sum.
    void smooth(double& level, double& repeated) {
        for (int hop = 1; hop <= 16; hop *= 2)
            window[hop - 1 + (head & (hop - 1))].join(level, repeated);
        for (int hop = 1; hop <= 8; hop *= 2)
            window[30 + hop + (head & (hop - 1))].join(level, repeated);
        head = (head + 1) & 15;
        level /= 256.0;
        repeated /= 512.0;
    }

    double depth(double area, double scale) const {
        const double dry = scale / (scale + area);
        return 1.0 - dry * dry;
    }

    double fade(double x) const {
        const double t = clamp(x, 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    }

    double shape(double x, const Shoulder& arc) {
        const double p = previous, q = earlier;
        // On a sine, p*p - x*q is constant through the cycle. A sudden
        // change means the slow estimate below can miss an attack or cut.
        const double energy = p * p - x * q;
        const double delta = abs(energy - lastEnergy);
        const double change = delta + lastChange;
        lastChange = delta;
        lastEnergy = energy;
        earlier = p;
        previous = x;
        const double old = projected, oldLimit = limit;
        const double point = arc.project(x);
        projected = point;
        limit = arc.cap;

        // Remember how far the signal reached on each side. A linear
        // release forgets even a full-scale point in eight samples at
        // a fixed ceiling.
        positive = max(max(point, 0.0), positive - 0.125 * arc.cap);
        negative = max(max(-point, 0.0), negative - 0.125 * arc.cap);

        // Use magnitudes so a sign change cannot hide a bent chord.
        // Give the endpoint a little extra weight on a steep attack.
        const double a = max(abs(x), abs(p));
        const double b = min(abs(x), abs(p));
        const double area = max(0.0, 0.5 * (a + b) - arc.above(a, b));
        const double missing = area + 0.3 * max(0.0, abs(x) - abs(point));
        const double past = two + three + four;
        const double recent = one + past;
        const double peak = max(max(one, two), max(three, four));
        four = three;
        three = two;
        two = one;
        one = missing;

        // A single hit can bend only two adjacent chords. Only repeated
        // bends get a longer window, to keep the phase of a sustained
        // tone from changing at each zero crossing. No audio is held here.
        const double square = arc.cap * arc.cap;
        double level = min(x * x, 2.0 * square);
        double repeated = min(missing, past);
        smooth(level, repeated);
        if (recent + missing == 0.0 && repeated == 0.0) {
            mean = x + (0.1825 / 0.45) * (p - x);
            integration = 0.0;
            return point;
        }

        // Integrate up to this instant, weighting the four half-chords
        // from newest to oldest by .22, .33, .31 and .14. Only the
        // integral of the previous chord can spill into this one.
        const double mid = 0.5 * (x + p);
        const double front = arc.mean(x, mid);
        const double back = arc.mean(p, mid);
        const double before = arc.lower(mean, oldLimit);
        mean = front + (14.0 / 45.0) * (back - front);

        // Start with the nearest half and a little of the preceding
        // endpoint. Open the other weights as more area goes missing.
        const double scale = 0.08 * arc.cap;
        const double total = depth(recent + missing, scale);
        const double current = depth(recent, scale);
        const double prior = depth(past, scale);
        const double edge = arc.lower(old, oldLimit);
        double y = point + 0.22 * total * (front - point) +
                   0.2 * (total - current) * (edge - point) + 0.33 * current * (back - point) +
                   0.45 * prior * (before - point);
        double weight = total;

        // Twice the mean square estimates a tone's squared peak. A
        // sudden jump can outrun this estimate, so keep its attack.
        const double bend = depth(repeated, 0.00001 * arc.cap);
        const double start = max(0.9 * square, 1.4 * arc.joint * arc.joint);
        const double wet = bend * fade((level - start) / (0.9 * square));
        const double jump = max(fade((max(peak, missing) - 0.4 * arc.cap) / (0.25 * arc.cap)),
                                fade(change / (0.5 * square)));
        const double mix =
            fade((level - 0.15 * square) / (0.45 * square)) * (1.0 - jump * (1.0 - wet));
        if (mix > 0.0) {
            // Near the joint, put back what the same integral would take
            // from a straight line. A deep bend needs the whole average.
            const double average =
                point + 0.22 * (front - point) + 0.33 * (back - point) + 0.45 * (before - point);
            const double straight = 0.57 * (x - p) + 0.1825 * (x - q);
            const double correction = average - point + straight;
            const double base = point + wet * (average - point);
            // Drop the straight-line correction on sudden changes. A
            // large past input could pull a cut through zero otherwise.
            const double step = (1.0 - wet) * (1.0 - jump) * correction;
            // On a one-sided pulse, move the opposite limit up to
            // zero. Open it again as that polarity returns.
            const double support = step > 0.0 ? positive : negative;
            const double shift = sign(step) * max(0.0, arc.cap - 8.0 * support);
            const double sustain = deflect(base + shift, step, arc.cap) - shift;
            y += mix * (sustain - y);
            weight += mix * (wet - weight);
        }

        // Carry the same phase estimate into the forecast. A wide
        // shoulder can be integrating even a moderate input.
        integration = weight;
        // Leave room for reconstruction without changing DC.
        const double motion = abs(energy);
        const double t = motion / (motion + square);
        // The short Hann reconstruction has a small ripple even under
        // a slow change of level. Allow for it without touching a constant.
        const double first = x - p, second = p - q;
        const double movement = motion + first * first + second * second;
        const double ripple = 0.00092 * movement / (movement + 0.00001 * square);
        return y * (1.0 - weight * (0.043 * t * t + ripple));
    }
};
