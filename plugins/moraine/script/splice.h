// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// One candidate per frame in the run-up to a handover. Keep both
// channels on one clock, even on a wide or polarity-inverted recording.
constexpr int kProbe = 24, kSearch = 132;
struct Alignment {
    Array<double, kProbe> signal;
    double energy = 0.0, spacing = 0.0;
    double desired = 0.0, radius = 0.0, offset = 0.0, centre = 0.0;
    double score = 0.0, best = 0.0, bias = 0.0;
    double low = 0.0, mid = 0.0, high = 0.0;
    int side = 0;
    bool fixed = true;

    double at(const AudioFile& f, const SampleRegion& region, double t, int c) const {
        const double p = region.position(t);
        if (p < 0.0 || p >= region.count) return 0.0;
        return f.read(c, region.frame(p));
    }
    double measure(const AudioFile& f, const SampleRegion& region, double t, int c) {
        double e = 0.0;
        for (int i = 0; i < kProbe; ++i) {
            // Unequal spacings prevent all probes landing on the same
            // phase when a held note divides the hop exactly.
            const double y = at(f, region, t + spacing * (i + .41 * ((i * 7) % 11) / 11.0), c);
            signal[i] = y;
            e += y * y;
        }
        return e;
    }
    double suggest(const AudioFile& f, const SampleRegion& region, double shift) {
        if (abs(shift) > radius) return -2.0;
        const double t = desired + shift;
        if (t < 0.0 || (region.mode == 0 && t >= region.count)) return -2.0;
        double xy = 0.0, yy = 0.0;
        for (int i = 0; i < kProbe; ++i) {
            const double y = at(f, region, t + spacing * (i + .41 * ((i * 7) % 11) / 11.0), side);
            xy += signal[i] * y;
            yy += y * y;
        }
        const double similarity = 2.0 * xy / (energy + yy + 1e-16);
        const double adjusted = similarity - bias * abs(shift) / max(1.0, radius);
        if (adjusted > score) {
            score = adjusted;
            offset = shift;
            best = t;
        }
        return adjusted;
    }
    // Put a shared attack at the same output sample in both overlapping
    // grains. Material around it plays at the requested pitch, taking
    // up or giving back the timing difference between attacks.
    bool anchor(const AudioFile& f, const SampleRegion& region, double pivot, double rate,
                double speed, int hop, double sr) {
        if (speed < .35 * rate || speed > 3.0 * rate || f.onsets() == 0) return false;
        const double local = region.position(pivot);
        const double direction =
            region.mode == 2 && region.fold(pivot) > region.hi - 1.0 ? -1.0 : 1.0;
        double limit = max(speed, rate) * hop + .015 * sr;
        double delta = 0.0;
        bool found = false;
        // A grain leaving a repeat can already hear the downbeat at
        // its beginning. Search the other side of the seam as well.
        for (int pass = 0; pass < 3; ++pass) {
            if (pass > 0 && region.mode != 1) break;
            if (pass == 1 && local + limit < region.hi) continue;
            if (pass == 2 && (local - limit > region.lo || local < region.lo)) continue;
            const double query = pass == 1 ? region.lo : pass == 2 ? region.hi : local;
            const int atIndex = f.nearestOnset(roundToInt(region.frame(query)));
            for (int i = atIndex - 2; i <= atIndex + 2; ++i) {
                if (f.onsetStrength(i) < .3) continue;
                const double p = region.sign * (f.onsetFrame(i) - region.first);
                if (p < 0.0 || p >= region.hi || (pass != 0 && p < region.lo)) continue;
                const double d = direction * (p - local) + (pass == 1   ? region.period()
                                                            : pass == 2 ? -region.period()
                                                                        : 0.0);
                if (abs(d) < limit) {
                    limit = abs(d);
                    delta = d;
                    found = true;
                }
            }
        }
        if (!found) return false;
        best = max(0.0, pivot - rate * hop + delta * (1.0 - rate / speed));
        return true;
    }
    void begin(const AudioFile& f, const SampleRegion& region, double previous, double target,
               double rate, double speed, int hop, double sr) {
        fixed = true;
        best = target;
        if (abs(previous - target) < 1e-7) {
            best = previous;
            return;
        }
        if (anchor(f, region, target + rate * hop, rate, speed, hop, sr)) return;
        const double width = max(1.0, rate * hop);
        // Do not walk off the far end of a one-shot when its pitch
        // and duration are far apart.
        desired = max(0.0, target);
        if (region.mode == 0) desired = min(desired, max(0.0, region.count - width));
        best = desired;
        spacing = width / kProbe;
        radius = max(1.0, min(sr * .0165, .4 * region.count));
        energy = measure(f, region, previous, 0);
        side = 0;
        if (f.channels() > 1) {
            const double e = measure(f, region, previous, 1);
            if (e > energy) {
                energy = e;
                side = 1;
            } else
                measure(f, region, previous, 0);
        }
        if (energy < 1e-12) return;
        fixed = false;
        score = -2.0;
        bias = .045;
        offset = 0.0;
        suggest(f, region, previous - desired);
    }
    void refine(const AudioFile& f, const SampleRegion& region, int i) {
        if (fixed) return;
        // Use distance to choose a period, then let phase alone decide
        // the subsample alignment. A distance penalty here bends bass
        // notes audibly toward the transport speed.
        if (i == 97) {
            score += bias * abs(offset) / max(1.0, radius);
            bias = 0.0;
        }
        if (i == 97 || i == 113) centre = offset;
        if (i <= 96)
            suggest(f, region, (i - 48) * radius / 48.0);
        else if (i <= 112)
            suggest(f, region, centre + (i - 104) * radius / 336.0);
        else if (i < 128)
            suggest(f, region, centre + (i - 120) * radius / 2352.0);
        else {
            // Interpolate the maximum so that a tiny phase error at a
            // splice cannot accumulate across a long sustained note.
            const double h = radius / 2352.0;
            if (i == 128) {
                centre = offset;
                mid = score;
                low = suggest(f, region, centre - h);
            } else if (i == 129)
                high = suggest(f, region, centre + h);
            else if (i == 130) {
                const double curvature = 2.0 * mid - low - high;
                if (curvature > 1e-14 && min(low, high) > -1.5) {
                    const double u = clamp(.5 * (high - low) / curvature, -1.0, 1.0);
                    suggest(f, region, centre + u * h);
                }
            }
        }
    }
};

struct Stretch {
    Alignment next;
    double before = 0.0, after = 0.0;
    int count = 0, hop = 0;
    void start(int frames) {
        count = 0;
        before = 0.0;
        after = 0.0;
        hop = max(kSearch + 1, frames);
    }
    void play(SamplePair& out, const AudioFile& f, const SampleRegion& region, double clock,
              double step, double speed, double sr) {
        const int left = hop - count;
        if (left == kSearch) {
            const double aim = clock + (left + hop) * speed - hop * step;
            next.begin(f, region, after + left * step, aim, step, speed, hop, sr);
        }
        if (left <= kSearch) next.refine(f, region, kSearch - left);
        out.read(f, region, before, step);
        if (after != before) {
            SamplePair b;
            b.read(f, region, after, step);
            const double u = count * 1.0 / hop;
            out.mix(b, u * u * (3.0 - 2.0 * u));
        }
        before += step;
        after += step;
        ++count;
        if (count == hop) {
            count = 0;
            before = region.fold(after);
            after = region.fold(next.best);
        }
    }
};
