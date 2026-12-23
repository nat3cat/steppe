// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The sampler measures distance along the initial direction of travel.
// In reverse the same loop therefore has its two ends exchanged.
struct SampleRegion {
    int first = 0, count = 0, mode = 0;
    double lo = 0.0, hi = 0.0, fade = 0.0, sign = 1.0;

    void trim(int begin, int end, bool backwards) {
        sign = backwards ? -1.0 : 1.0;
        first = backwards ? end - 1 : begin;
        count = max(0, end - begin);
        mode = 0;
        lo = 0.0;
        hi = count;
        fade = 0.0;
    }
    void repeat(int kind, int start, int end, double splice) {
        if (count < 2 || kind == 0) return;
        mode = kind;
        const int base = sign > 0.0 ? first : first + 1 - count;
        const int low = clamp(start - base, 0, count - 2);
        const int high = clamp(end - base, low + 2, count);
        lo = sign > 0.0 ? low : count - high;
        hi = sign > 0.0 ? high : count - low;
        if (mode == 1) fade = min(floor(splice + .5), floor(.5 * (hi - lo)));
    }
    double frame(double pos) const { return first + sign * pos; }
    double period() const {
        if (mode == 2) return 2.0 * (hi - lo - 1.0);
        return hi - lo - fade;
    }
    // Keep the unreflected phase of a round trip. Large steps can cross
    // several repeats even in a single output frame.
    double fold(double t) const {
        if (mode == 0) return t;
        const double firstPass = mode == 2 ? lo + period() : hi;
        // Decimal tempo ratios can arrive a fraction of a millionth
        // of a frame early. Rounding that seam to its intended sample
        // keeps the first impulse from being replaced by the last one.
        if (t < firstPass - .000001) return t;
        const double d = period();
        const double cycles = floor((t - firstPass + .000001) / d) + 1.0;
        return max(firstPass - d, t - cycles * d);
    }
    double position(double t) const {
        const double p = fold(t);
        return mode == 2 && p > hi - 1.0 ? 2.0 * (hi - 1.0) - p : p;
    }
    double channel(const AudioFile& file, int c, double local, double step) const {
        if (local < 0.0 || local >= count) return 0.0;
        const double x = file.readPitched(c, frame(min(count - 1.0, local)), step);
        if (fade <= 0.0 || local < hi - fade) return x;
        const double p = local - (hi - fade);
        const double u = p / fade;
        const double y = file.readPitched(c, frame(lo + p), step);
        return lerp(x, y, u * u * (3.0 - 2.0 * u));
    }
};

struct SamplePair {
    double l = 0.0, r = 0.0;
    void read(const AudioFile& source, const SampleRegion& region, double t, double step) {
        const double pos = region.position(t);
        l = region.channel(source, 0, pos, step);
        r = source.channels() == 1 ? l : region.channel(source, 1, pos, step);
    }
    void mix(const SamplePair& b, double amount) {
        l += (b.l - l) * amount;
        r += (b.r - r) * amount;
    }
};
