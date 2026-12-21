// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Each octave has its own set of landmarks. Indexing them by location
// rather than drawing from a stream makes every point playable in reverse.
double landmark(int index, int salt) {
    int word = index * 1209737 + salt;
    word = (word ^ shr(word, 16)) * 1555690823;
    word = (word ^ shr(word, 12)) * 993683389;
    word = word ^ shr(word, 16);
    return shr(word, 8) / 8388607.5 - 1.0;
}

struct Span {
    int first = -1;
    int second = -1;
    double start = 0.0;
    double delta = 0.0;

    void select(int left, int right, int salt) {
        if (left != first || right != second) {
            first = left;
            second = right;
            start = landmark(left, salt);
            delta = landmark(right, salt) - start;
        }
    }
};

struct Wander : Module {
    static constexpr ModuleInfo info = {
        .name = "Wander",
        .id = "com.suppleaudio.rack.wander",
        .vendor = "Supple Audio",
        .description =
            "Explore a smooth random curve with finer ripples, a slope output and seamless loops.",
        .tags = {"random", "modulation", "noise", "loop"}};

    Param rate =
        frequency("Rate", 0.005, 32, 0.48)
            .help(
                "Large landmarks crossed per second. Finer ripples move up to eight times faster.");
    Param detail = percent("Detail", 54)
                       .help(
                           "How strongly each finer layer follows the previous layer in level. "
                           "Zero leaves only Trend.");
    Param repeat =
        toggle("Loop", false)
            .help("Revisit the same path each time Phase wraps. Off explores new ground.");
    Param length =
        integer("Length", 2, 128, 8).help("Number of large landmarks per phase cycle or loop.");
    Param voices = integer("Voices", 1, 16, 1)
                       .help(
                           "Minimum channels of independent curves, sampled from channel one on "
                           "the rack grid.");

    Input reset = gateIn("Reset").help(
        "A rising edge returns to the first landmark. The seed stays the same.");
    Input hold = gateIn("Hold").help("High freezes internal travel, even mid-curve.");
    Input scan = phaseIn("Scan").help(
        "Read a closed curve directly at phase 0 to 1, overriding internal travel and Loop.");
    Output out = cvOut("Out").help("Combined curve, bounded from -1 to 1.");
    Output trend = cvOut("Trend").help(
        "Just the broadest layer, before Detail. Use it for a related slower movement.");
    Output slope = cvOut("Slope").help(
        "Local slope from -1 to 1. Positive means uphill in the forward direction.");
    Output phase = phaseOut("Phase").help("Position from 0 to 1 over Length landmarks.");

    struct Trail {
        Array<Span, 4> layer;
        Trigger rewind;
        Trigger pause;
        int salt = 0;
        int index = 0;
        double travel = 0.0;
    };
    Array<Trail, 16> trails;
    int count = 0;

    void prepare() {
        for (int c = 0; c < 16; ++c) trails[c].salt = seed() + c * 63079;
    }

    void process(int frames) {
        const Transport t = gridTransport();
        if (count == 0 || t.offset == 0) count = roundToInt(voices.at(0, 0));
        const int n = max(count, channels());
        out.setChannels(n);
        trend.setChannels(n);
        slope.setChannels(n);
        phase.setChannels(n);
        for (int c = 0; c < n; ++c) {
            Trail& trail = trails[c];
            for (int i = 0; i < frames; ++i) {
                if (trail.rewind.rose(reset[c][i])) {
                    trail.index = 0;
                    trail.travel = 0.0;
                }
                trail.pause.rose(hold[c][i]);
                const int size = roundToInt(length.at(i, c));
                const bool closed = repeat.on() || scan.connected();
                // Wrap the integer landmark first so later laps have the exact
                // same fractional coordinates as the first.
                const double fraction = trail.travel / sampleRate();
                const double within = imod(trail.index, size) + fraction;
                const double part = scan.connected() ? clamp(scan[c][i], 0.0, 1.0) : within / size;
                phase[c][i] = part;
                double at = closed ? within : trail.index + fraction;
                if (scan.connected()) at = part >= 1.0 ? 0.0 : size * part;

                // Quintic interpolation has zero first and second derivatives
                // at a landmark. Different layers meet without hard corners.
                const double amount = detail.at(i, c);
                double weight = 1.0;
                double total = 0.0;
                double gradient = 0.0;
                double mass = 0.0;
                double speed = 0.0;
                int scale = 1;
                for (int k = 0; k < 4; ++k) {
                    Span& s = trail.layer[k];
                    // Stagger the octaves so the ripples keep flowing when
                    // the broadest layer stops to turn around.
                    const double p = at * scale + 0.27 * k;
                    const int index = floorToInt(p);
                    const int a = closed && index == size * scale ? 0 : index;
                    const int b = closed && a + 1 == size * scale ? 0 : a + 1;
                    s.select(a, b, trail.salt + 501391 * k);
                    const double u = p - index;
                    const double f = u * u * u * (10.0 + u * (6.0 * u - 15.0));
                    const double value = s.start + s.delta * f;
                    if (k == 0) trend[c][i] = value;
                    total += weight * value;
                    mass += weight;
                    const double q = u * (1.0 - u);
                    gradient += weight * scale * s.delta * 30.0 * q * q;
                    speed += weight * scale;
                    weight *= amount;
                    scale *= 2;
                }
                out[c][i] = total / mass;
                // Max derivative of the interpolant is 1.875, spans can be 2 high.
                slope[c][i] = gradient / (3.75 * speed);
                if (!scan.connected() && !trail.pause.high()) {
                    trail.travel += rate.at(i, c);
                    if (trail.travel >= sampleRate()) {
                        trail.travel -= sampleRate();
                        trail.index = (trail.index + 1) & 134217727;
                    }
                }
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Slow Weather").set(rate, 0.14).set(detail, 26).set(voices, 4);
        p.add("Loose Hand").set(rate, 3.5).set(detail, 75);
        p.add("Returning Tide").set(rate, 1).set(detail, 43).set(repeat, true).set(length, 8);
    }
};
