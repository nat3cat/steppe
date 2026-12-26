// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include "shoulder.h"

constexpr int reach = 175;
constexpr int revisit = 13;
constexpr int lag = 2 * wing + reach + 2 + revisit;
constexpr int turnSpan = 96;

struct Tangent {
    double slope = 0.0, bend = 0.0;
    double shortDelta = 0.0, mediumDelta = 0.0;
    double displacement = 0.0, filteredSlope = 0.0;

    void add(const Tangent& weight, double odd, double even) {
        slope += weight.slope * odd;
        bend += weight.bend * even;
        shortDelta += weight.shortDelta * odd;
        mediumDelta += weight.mediumDelta * odd;
        displacement += weight.displacement * even;
        filteredSlope += weight.filteredSlope * odd;
    }
};

// Distant sinc sidelobes change sign every sample but their magnitudes
// vary slowly. Group alternating samples under a triangle of radius 16.
// Doubling it at each step needs just two more neighbours, no running
// integral that could drift over a long render.
struct Flank {
    Array<double, 32> points, two, four, eight;
    Array<double, 256> groups, halves;

    double grow(const Array<double, 32>& data, int at, int hop) const {
        return data[at & 31] + 0.5 * (data[(at - hop) & 31] + data[(at + hop) & 31]);
    }
    void push(int i, double sample) {
        points[i & 31] = sample;
        two[(i - 1) & 31] = points[(i - 1) & 31] - 0.5 * (points[(i - 2) & 31] + sample);
        four[(i - 3) & 31] = grow(two, i - 3, 2);
        eight[(i - 7) & 31] = grow(four, i - 7, 4);
        halves[(i - 7) & 255] = eight[(i - 7) & 31];
        groups[(i - 15) & 255] = grow(eight, i - 15, 8);
    }
};

// A reconstruction with a gentler top octave can raise the waveform
// even at an integer sample. Keep its height as well as both derivatives.
struct Profile {
    double height = 0.0, slope = 0.0, bend = 0.0;

    void kernel(double x, double w) {
        const double cutoff = 0.94;
        const double k = pi * cutoff;
        // Both evaluation points fall a quarter sample off the grid.
        height = w * sin(k * x) / (pi * x);
        slope = (w * cutoff * cos(k * x) - height) / x;
        bend = -k * k * height - 2.0 * slope / x;
    }
    void add(const Profile& p, double a) {
        height += a * p.height;
        slope += a * p.slope;
        bend += a * p.bend;
    }
    // Divide by the response to DC. The window stays put while the
    // sinc moves, so that response varies a little across the interval.
    void normalize(const Profile& dc) {
        height /= dc.height;
        slope = (slope - dc.slope * height) / dc.height;
        bend = (bend - dc.bend * height - 2.0 * dc.slope * slope) / dc.height;
    }
};

struct Stencil {
    Array<Tangent, 32> direct;
    Array<Tangent, 11> distant;
    Array<Tangent, 63> response;
    Array<Profile, 30> leftProfile, rightProfile;
    Array<Tangent, 11> filtered;
    Array<Tangent, 6> brief;

    double window(double x) const {
        if (x >= 1.0) return 0.0;
        const double h = 0.5 + 0.5 * cos(pi * x);
        return h * (0.36 + 0.64 * h);
    }

    // Integer derivatives of a tapered sinc, including the taper's own
    // derivative in the curvature. Two shorter windows give the change
    // of slope if some of the distant contributions fall away.
    void kernel(Tangent& tap, int i) const {
        const double distance = i / 256.0;
        const double z = distance * distance;
        const double w = exp(-z * (4.75 + z * (1.125 + 0.95 * z)));
        const double g = w * (1.0 + 2.0 * z * (4.75 + z * (2.25 + 2.85 * z)));
        const double k = ((i & 1) == 1 ? 1.0 : -1.0) / i;
        tap.slope = k * w;
        tap.bend = 2.0 * k * g / i;
        tap.shortDelta = k * (window(i / 48.0) - w);
        tap.mediumDelta = k * (window(i / 128.0) - w);
    }

    // At integer positions a sinc with a steep cutoff just shy of
    // Nyquist leaves a slowly varying alternating component. Estimate
    // its height and the new slope under a 160-tap Blackman window.
    void lowpass(Tangent& tap, int i) const {
        const double angle = pi * 0.044 * i;
        const double u = pi * i / 80.0;
        const double w = window(i / 80.0);
        const double dw = -(pi / 80.0) * (0.5 * sin(u) + 0.16 * sin(2.0 * u));
        const double envelope = sin(angle) / (pi * i);
        const double polarity = (i & 1) == 1 ? 1.0 : -1.0;
        tap.displacement = polarity * w * envelope;
        tap.filteredSlope = polarity * ((0.956 * cos(angle) + envelope) * w / i - envelope * dw);
    }

    void prepare() {
        // The triangles linearly interpolate kernel magnitudes between
        // centres 32, 48, ..., 160. Remove the first one's overlap with
        // the individual taps, leaving those coefficients exact.
        for (int i = 2; i <= 10; ++i) kernel(distant[i], 16 * i);
        for (int i = 4; i <= 10; ++i) lowpass(filtered[i], 8 * i);
        double centre = 0.0, offset = 0.0;
        for (int i = 1; i < 32; ++i) {
            kernel(direct[i], i);
            lowpass(direct[i], i);
            response[31 + i] = direct[i];
            Tangent left;
            left.add(direct[i], -1.0, 1.0);
            response[31 - i] = left;
            if (i > 16) {
                const double scale = ((i & 1) == 1 ? 1.0 : -1.0) * (i - 16) / 16.0;
                direct[i].add(distant[2], scale, scale);
            }
            if (i > 24) {
                const double scale = ((i & 1) == 1 ? 1.0 : -1.0) * (i - 24) / 8.0;
                direct[i].add(filtered[4], scale, scale);
            }
            centre -= 2.0 * direct[i].bend;
            offset -= 2.0 * direct[i].displacement;
        }
        response[31].bend = centre;
        response[31].displacement = offset;

        // In a very short reconstruction a single neighbour can matter
        // more than the entire far flank. Use the derivatives of a sinc
        // under a Hann window with six samples to either side.
        for (int i = 1; i < 6; ++i) {
            const double u = pi * i / 6.0;
            const double w = 0.5 + 0.5 * cos(u);
            const double k = ((i & 1) == 1 ? 1.0 : -1.0) / i;
            brief[i].slope = k * w;
            brief[i].bend = 2.0 * k * (w + 0.5 * u * sin(u)) / i;
        }

        // A 32-tap meter can start at 15.5 and advance as far as 16.25
        // without moving its window. Fit one arc from 15.25 to 16.25.
        // Both outermost taps of our Blackman window are zero.
        Profile leftDC, rightDC;
        for (int i = 0; i < 30; ++i) {
            const double x = 14.25 - i;
            const double w = window(abs(x + 0.25) / 15.5);
            leftProfile[i].kernel(x, w);
            rightProfile[i].kernel(x + 1.0, w);
            leftDC.add(leftProfile[i], 1.0);
            rightDC.add(rightProfile[i], 1.0);
        }
        for (int i = 0; i < 30; ++i) {
            leftProfile[i].normalize(leftDC);
            rightProfile[i].normalize(rightDC);
        }
    }
};

// The four interior Bernstein control points bound a possible crest
// together with the two endpoints. Most intervals need no root search.
struct Hull {
    double high = 0.0, low = 0.0, tie = 0.0;

    void interior(double x, double y, const Tangent& l, const Tangent& r, double up, double down) {
        const double a = x + 0.2 * l.slope;
        const double b = x + 0.4 * l.slope + 0.05 * l.bend;
        const double c = y - 0.4 * r.slope + 0.05 * r.bend;
        const double d = y - 0.2 * r.slope;
        // In the quintic basis the allowance 4t(1-t) has coefficients
        // 0, .8, 1.2, 1.2, .8, 0. Retain the outer pair's smaller weight
        // so the two polarities compete fairly near Nyquist.
        high = max(max(a, d) + 0.8 * up, max(b, c) + 1.2 * up);
        low = min(min(a, d) - 0.8 * down, min(b, c) - 1.2 * down);
        tie = a != 0.0 ? a : b;
    }
    // A polarity inversion must invert the correction even on a tie.
    double polarity() const { return sign(high == -low ? tie : high + low); }
};

struct Lobe {
    double a = 0.0, b = 0.0, c = 0.0, d = 0.0, e = 0.0, f = 0.0;

    // Quintic Hermite interpolation matches value, tangent and curvature
    // at both ends. Work on its derivative, with no intermediate audio.
    void fit(double x, double y, const Tangent& l, const Tangent& r) {
        const double delta = y - x;
        a = x;
        b = l.slope;
        c = 0.5 * l.bend;
        d = 10.0 * delta - 6.0 * b - 4.0 * r.slope - 3.0 * c + 0.5 * r.bend;
        e = -15.0 * delta + 8.0 * b + 7.0 * r.slope + 3.0 * c - r.bend;
        f = 6.0 * delta - 3.0 * (b + r.slope) + 0.5 * r.bend - c;
    }
    double value(double t) const { return a + t * (b + t * (c + t * (d + t * (e + t * f)))); }
    double slope(double t) const {
        return b + t * (2.0 * c + t * (3.0 * d + t * (4.0 * e + 5.0 * f * t)));
    }
    double bend(double t) const { return 2.0 * c + t * (6.0 * d + t * (12.0 * e + 20.0 * f * t)); }

    // Keep Newton inside the part still bracketing the top. A nearly
    // straight tangent can otherwise throw the next guess far outside.
    double top(double polarity, double allowance) const {
        double lo = 0.0, hi = 1.0, t = 0.5;
        for (int i = 0; i < 5; ++i) {
            const double v = polarity * slope(t) + 4.0 * allowance * (1.0 - 2.0 * t);
            if (abs(v) < 1e-9) break;
            if (v > 0.0)
                lo = t;
            else
                hi = t;
            const double k = polarity * bend(t) - 8.0 * allowance;
            const double next = k < 0.0 ? t - v / k : -1.0;
            t = next < lo || next > hi ? 0.5 * (lo + hi) : next;
        }
        return t;
    }
};

struct Ridge {
    Array<double, 256> raw, samples, limits, inputs, roughness;
    Array<double, 256> turns;
    Array<double, 16> bent, beyond;
    Array<bool, 16> exposed;
    int revised = 0;
    Array<Tangent, 16> tangents;
    Surface surface;
    Flank past, future;

    void measure(int at, const Stencil& stencil) {
        const double centre = 2.0 * samples[at & 255];
        Tangent result;
        for (int i = 1; i < 32; ++i) {
            const double l = samples[(at - i) & 255];
            const double r = samples[(at + i) & 255];
            result.add(stencil.direct[i], r - l, r + l - centre);
        }
        double aligned = 0.0;
        for (int i = 2; i <= 10; ++i) {
            const double l = past.groups[(at - 16 * i) & 255];
            const double r = future.groups[(at + 16 * i) & 255];
            result.add(stencil.distant[i], r - l, r + l);
            if (i >= 4) aligned += l - r;
        }
        // With opposing flanks the alternating tail keeps adding up.
        // Doubling the reach of a 1/r tail adds about log(2)/pi times
        // their contrast. Average seven groups of weight 16 and split
        // the estimate between the two ends of the interval.
        beyond[at & 15] = aligned * (0.22 / (7.0 * 32.0));
        for (int i = 4; i <= 10; ++i) {
            const double l = past.halves[(at - 8 * i) & 255];
            const double r = future.halves[(at + 8 * i) & 255];
            result.displacement += stencil.filtered[i].displacement * (r + l);
            result.filteredSlope += stencil.filtered[i].filteredSlope * (r - l);
        }
        tangents[at & 15] = result;
    }

    // A phase change leaves a sharp turn in the alternating component.
    // The fourth difference stays small on a slowly rotating tone. Read
    // the untouched groups so a correction can't trigger its successor.
    void transition(int i) {
        const auto& g = future.groups;
        const double ends = g[(i - 16) & 255] + g[(i + 16) & 255];
        const double sides = g[(i - 8) & 255] + g[(i + 8) & 255];
        turns[i & 255] = abs(ends - 4.0 * sides + 6.0 * g[i & 255]) / 16.0;
    }

    double transitionSize(int at) const {
        double strongest = 0.0;
        for (int j = -turnSpan; j <= turnSpan; j += 8)
            strongest = max(strongest, turns[(at + j) & 255]);
        return strongest;
    }

    // Near Nyquist finite reconstructions disagree most. A tenth
    // difference measures energy there and is exactly zero on DC.
    double treble(const Array<double, 256>& data, int at) const {
        const double a = data[(at - 1) & 255] + data[(at + 1) & 255];
        const double b = data[(at - 2) & 255] + data[(at + 2) & 255];
        const double c = data[(at - 3) & 255] + data[(at + 3) & 255];
        const double d = data[(at - 4) & 255] + data[(at + 4) & 255];
        const double e = data[(at - 5) & 255] + data[(at + 5) & 255];
        const double m = 2.0 * data[at & 255];
        return (-210.0 * (a - m) + 120.0 * (b - m) - 45.0 * (c - m) + 10.0 * (d - m) - (e - m)) /
               1024.0;
    }

    // Correct the few cached derivatives too. A second look at this
    // interval will then see every edit made to either neighbour.
    void move(int at, double step, int latest, const Stencil& stencil, bool inward) {
        const double old = samples[at & 255];
        // The last pass has no chance to revisit the previous crest.
        // Don't lift it while bending its neighbour of opposite sign.
        if (inward && old * step > 0.0) return;
        // Spend at most the local magnitude as well as the remaining
        // headroom. This fades the correction out through a zero crossing
        // and keeps a crest from extending into trailing silence.
        const double power = old * old + step * step;
        if (power == 0.0 || step == 0.0) return;
        const double local = step * (abs(old) / sqrt(power));
        const double next = deflect(old, local, limits[at & 255]);
        if (next == old) return;
        samples[at & 255] = next;
        // Include edits ahead of the current pair. Even if no more
        // changes follow, revisit through the last sample we moved.
        revised = max(revised, revisit + 1 + max(0, at - latest));
        const double change = next - old;
        for (int i = latest - revisit; i <= latest + 1; ++i) {
            tangents[i & 15].add(stencil.response[31 + at - i], change, change);
        }
    }

    // At high slew even the outer neighbours can reinforce the crest.
    // Widen the correction only when the longer and shorter estimates
    // disagree. Keep the small footprint around isolated attacks.
    double spread(int at, double t, double s, double excess, double reserve, double difference,
                  const Stencil& stencil) {
        const double cap = limits[at & 255];
        const double weight = clamp((reserve / cap - 0.055) / 0.06, 0.0, 1.0) *
                              clamp((excess / cap - 0.02) / 0.07, 0.0, 1.0);
        if (weight == 0.0) return excess;
        Array<double, 22> shifts;
        const double width = 5.0 + 6.0 * clamp((difference / cap - 0.02) * 8.0, 0.0, 1.0);
        const int side = width > 5.0 ? 10 : 4;
        const double sine = s * sin(pi * t) / pi;
        double support = 0.0;
        for (int i = -side; i <= side + 1; ++i) {
            const double offset = t - i;
            const double sinc = ((i & 1) == 0 ? sine : -sine) / offset;
            const double w = max(0.0, 1.0 - offset * offset / (width * width));
            const double x = samples[(at + i) & 255];
            const double shift = x * sinc > 0.0 ? -x * w * w : 0.0;
            shifts[i + 10] = shift;
            support -= shift * sinc;
        }
        const double need = excess + 0.8 * reserve * t * (1.0 - t);
        const double share = weight * need / sqrt(support * support + need * need);
        for (int i = -side; i <= side + 1; ++i)
            move(at + i, share * shifts[i + 10], at, stencil, true);
        return excess - share * support;
    }

    // A quadratic pulse in two overlapping pairs. Even and odd taps sum
    // to the same value, so the correction has a zero at Nyquist. Divide
    // by its sinc response at t to spend precisely the measured excess.
    void shape(int at, double t, double amount, int latest, const Stencil& stencil) {
        const double u = t * (1.0 - t);
        const double response = u == 0.0 ? 1.0
                                         : sin(pi * min(t, 1.0 - t)) *
                                               (1.0 - 2.0 * u * (1.0 - u) / (2.0 + u)) / (pi * u);
        const double step = amount / response;
        const double a = 0.5 * (1.0 - t) * (1.0 - t);
        const double b = 0.5 * t * t;
        const bool inward = at != latest;
        move(at - 1, a * step, latest, stencil, inward);
        move(at, (1.0 - b) * step, latest, stencil, inward);
        move(at + 1, (1.0 - a) * step, latest, stencil, inward);
        move(at + 2, b * step, latest, stencil, inward);
    }

    // Near a reversal the middle pair can vanish while the two flanks
    // still add strongly. Keep only the part of their signed difference
    // present in all four outer pairs, where the taper has least effect.
    double agreement(int at, double direction, double cap) const {
        double common = 32.0;
        for (int i = 7; i <= 10; ++i) {
            const double l = past.groups[(at - 16 * i) & 255];
            const double r = future.groups[(at + 16 * i) & 255];
            common = min(common, direction * (l - r));
        }
        return clamp((common / (16.0 * cap) - 0.1) / 0.2, 0.0, 1.0);
    }

    void flanks(int at, int latest, double cap, double tail, double& support,
                double& advance) const {
        // Six equally spaced measurements of the original alternating
        // component. On a sine, b² - ac = amplitude² sin²(phase step)
        // everywhere. Its range detects a change without treating the
        // natural rotation of a high tone as a series of reversals.
        const auto& g = future.groups;
        const double a = g[(at - 60) & 255] / 16.0;
        const double b = g[(at - 16) & 255] / 16.0;
        const double c = g[(at + 28) & 255] / 16.0;
        const double d = g[(at + 72) & 255] / 16.0;
        const double e = g[(at + 116) & 255] / 16.0;
        const double f = g[(at + 160) & 255] / 16.0;
        const double u = b * b - a * c;
        const double v = c * c - b * d;
        const double w = d * d - c * e;
        const double z = e * e - d * f;
        const double range = max(max(u, v), max(w, z)) - min(min(u, v), min(w, z));
        const double change = clamp((range / (cap * cap) - 0.02) / 0.08, 0.0, 1.0);

        // Let the correction start gently as the outer flank turns,
        // before the abrupt change reaches the shorter window.
        const double direction = sign(tail);
        const double outer = direction * (a - f) / cap;
        const double inner = direction * (a - e) / cap;
        advance = change * clamp((outer - 0.35) / 0.35, 0.0, 1.0) *
                  clamp((abs(tail) / cap - 0.01) / 0.1, 0.0, 1.0);

        // The first pass can spread a correction across many samples.
        // Require a turn on both scales for that. On the final, inward
        // pass allow for a residual tail as the carrier returns.
        const double both = clamp((min(inner, outer) - 0.15) / 0.25, 0.0, 1.0);
        const double strength = max(change * both, at == latest ? 0.0 : 0.6);
        // Let the contribution fall away with carrier power on softer
        // reversals, even when the immediate pair contributes nothing.
        const double level = max(max(abs(a), abs(d)), abs(f)) / cap;
        const double weight = strength * min(1.0, max(level * level, (level - 0.4) / 0.2));
        if (weight > support) support = max(support, weight * agreement(at, direction, cap));
    }

    void inspect(int at, int latest, const Stencil& stencil) {
        const double cap = limits[at & 255];
        if (cap == 0.0) return;
        const double x = samples[at & 255], y = samples[(at + 1) & 255];
        const auto& l = tangents[at & 15];
        const auto& r = tangents[(at + 1) & 15];
        // The omitted sidelobes change the slopes at the two ends in
        // opposite directions. Their difference divided by 2 pi gives
        // the change at the midpoint for a half sine. Round up slightly
        // and keep the largest estimate in each direction.
        const double narrow = (l.shortDelta - r.shortDelta) / 6.0;
        const double medium = (l.mediumDelta - r.mediumDelta) / 6.0;
        double up = max(0.0, max(narrow, medium));
        double down = max(0.0, -min(narrow, medium));
        Hull hull;
        hull.interior(x, y, l, r, up, down);
        const double initial = max(hull.high, -hull.low);
        const double burst = max(roughness[at & 255], roughness[(at + 1) & 255]);
        if (at == latest) {
            // Save the other reconstructions for peaks near the ceiling,
            // strong treble or disagreement between the windows.
            const double level = max(initial, max(abs(x), abs(y)));
            exposed[at & 15] = level + 0.5 * burst + abs(medium) > 0.58 * cap;
        }
        // Extrapolate only when the shorter window loses a crest in
        // that direction and there is a marked change in the flanks.
        // Use the original pair to tell a small reversal from one that
        // looks small because the shoulder has already bent it.
        const double tail = beyond[at & 15] - beyond[(at + 1) & 15];
        if (initial + 1.2 * abs(tail) < 0.52 * cap) return;
        const double turn = transitionSize(at) / cap;
        const double pair = max(abs(inputs[at & 255]), abs(inputs[(at + 1) & 255]));
        double support =
            clamp((turn - 0.14) / 0.08, 0.0, 1.0) * clamp((pair / cap - 0.4) / 0.2, 0.0, 1.0);
        double advance = 0.0;
        if (abs(tail) > 0.01 * cap) flanks(at, latest, cap, tail, support, advance);
        const double extra = tail * support * clamp(-sign(tail) * medium / (0.08 * cap), 0.0, 1.0);
        if (extra > up || -extra > down) {
            up = max(up, extra);
            down = max(down, -extra);
            hull.interior(x, y, l, r, up, down);
        }
        const double bound = max(hull.high, -hull.low);
        if (bound < 0.52 * cap) return;
        double before = 0.0, after = 0.0;
        for (int i = 0; i < 40; ++i) {
            before += roughness[(at - i) & 255];
            after += roughness[(at + 1 + i) & 255];
        }
        // A burst just a few samples long barely registers in the mean.
        const double upper = max(0.125 * burst, 0.6 * (before + after) / 80.0);
        const double slew =
            0.002 * (abs(l.slope) + abs(r.slope)) + 0.004 * min(cap, abs(l.bend) + abs(r.bend));
        // A long run of alternating samples on even one side can make
        // the crest depend on sidelobes well outside the stencil.
        const double edge = max(max(before, after) / 40.0 - 0.6 * cap, 1.5 * (burst - 0.82 * cap));
        const double change = max(advance, clamp((turn - 0.05) / 0.07, 0.0, 1.0));
        const double error =
            min(0.11 * cap, upper + slew) + min(0.27 * cap, 0.75 * change * max(0.0, edge));
        if (bound < cap - 1.2 * (error + 0.02 * cap)) return;
        Lobe arc;
        arc.fit(x, y, l, r);
        const double s = hull.polarity();
        const double reserve = error + (s > 0.0 ? up : down);
        const double t = arc.top(s, reserve);
        if (t <= 0.0 || t >= 1.0) return;
        const double curvature = -s * arc.bend(t);
        if (curvature <= -8.0 * reserve) return;
        const double margin = reserve + clamp(0.0015 * curvature, 0.0, 0.02 * cap);
        const double excess = s * arc.value(t) - cap + 4.0 * t * (1.0 - t) * margin;
        if (excess <= 0.0) return;
        const double local =
            at == latest ? spread(at, t, s, excess, reserve, max(up, down), stencil) : excess;
        if (local > 0.0) shape(at, t, -s * local, latest, stencil);
    }

    // An alternative bandwidth can expose a crest at either endpoint.
    // Include those in the search even when the derivative has no root.
    void recheck(int at, int latest, const Stencil& stencil, const Tangent& l, const Tangent& r,
                 double a, double b, double offset, double limit, double margin) {
        Hull hull;
        hull.interior(a, b, l, r, margin, margin);
        hull.high = max(hull.high, max(a, b));
        hull.low = min(hull.low, min(a, b));
        if (max(hull.high, -hull.low) <= limit) return;
        const double s = hull.polarity();
        Lobe arc;
        arc.fit(a, b, l, r);
        double t = arc.top(s, margin);
        double peak = s * arc.value(t) + 4.0 * t * (1.0 - t) * margin;
        if (s * a >= peak) {
            t = 0.0;
            peak = s * a;
        }
        if (s * b > peak) {
            t = 1.0;
            peak = s * b;
        }
        if (peak <= limit) return;
        const double position = t + offset;
        if (position < 1.0)
            shape(at, position, -s * (peak - limit), latest, stencil);
        else
            shape(at + 1, position - 1.0, -s * (peak - limit), latest, stencil);
    }

    // A relatively gentle high-frequency rolloff in a fixed window.
    void rounded(int at, int latest, const Stencil& stencil) {
        const double cap = limits[at & 255];
        if (cap == 0.0) return;
        const double x = samples[at & 255], y = samples[(at + 1) & 255];
        // Absolute sums of the first four tap pairs bound their share
        // of every control point. Even during automation the other taps
        // contribute at most .296 at full scale, plus .031 for margins.
        const double centre = max(abs(x), abs(y));
        const double inner = max(abs(samples[(at - 1) & 255]), abs(samples[(at + 2) & 255]));
        const double outer = max(abs(samples[(at - 2) & 255]), abs(samples[(at + 3) & 255]));
        const double fourth = max(abs(samples[(at - 3) & 255]), abs(samples[(at + 4) & 255]));
        if (1.32 * centre + 0.48 * inner + 0.26 * outer + 0.15 * fourth < cap - 0.33) return;
        Profile left, right;
        for (int i = 0; i < 30; ++i) {
            // Remove a common level so a constant signal stays exact.
            const double z = samples[(at + i - 14) & 255] - y;
            left.add(stencil.leftProfile[i], z);
            right.add(stencil.rightProfile[i], z);
        }
        const double a = y + left.height, b = y + right.height;
        Tangent l, r;
        l.slope = left.slope;
        r.slope = right.slope;
        l.bend = left.bend;
        r.bend = right.bend;
        // Allow for changes of window at the ends and interpolation
        // error in the interior. Both margins vanish on a flat stretch.
        const double limit = cap - 0.0015 * (abs(l.slope) + abs(r.slope));
        const double margin = min(0.015 * cap, 0.0015 * (abs(l.bend) + abs(r.bend)));
        recheck(at, latest, stencil, l, r, a, b, 0.25, limit, margin);
    }

    void localPeak(int at, int latest, const Stencil& stencil) {
        const double cap = limits[at & 255];
        if (cap == 0.0) return;
        const double x = samples[at & 255], y = samples[(at + 1) & 255];
        Tangent l, r;
        for (int i = 1; i < 6; ++i) {
            const double a = samples[(at - i) & 255], b = samples[(at + i) & 255];
            const double c = samples[(at + 1 - i) & 255], d = samples[(at + 1 + i) & 255];
            l.slope += stencil.brief[i].slope * (b - a);
            l.bend += stencil.brief[i].bend * (b + a - 2.0 * x);
            r.slope += stencil.brief[i].slope * (d - c);
            r.bend += stencil.brief[i].bend * (d + c - 2.0 * y);
        }
        const double margin = min(0.025 * cap, 0.0015 * (abs(l.bend) + abs(r.bend)));
        // The raw Hann taps sum to 1.0009045 at the midpoint. Leave
        // room for that ripple only where the input moves within the
        // window. Read the unedited input so DC follows the exact curve.
        const double motion = abs(inputs[(at - 5) & 255] - inputs[at & 255]) +
                              abs(inputs[(at + 6) & 255] - inputs[(at + 1) & 255]);
        const double ripple = min(0.00091 * cap, 0.5 * motion);
        recheck(at, latest, stencil, l, r, x, y, 0.0, cap, margin + ripple);
    }

    // Only a thin strip at Nyquist separates the steep filter from
    // the full band. Its second derivative is approximately minus the
    // squared centre frequency in radians times its displacement.
    void steepPeak(int at, int latest, const Stencil& stencil) {
        const double cap = limits[at & 255];
        if (cap == 0.0) return;
        const auto& left = tangents[at & 15];
        const auto& right = tangents[(at + 1) & 15];
        const double x = samples[at & 255] + left.displacement;
        const double y = samples[(at + 1) & 255] + right.displacement;
        Tangent l, r;
        l.slope = left.filteredSlope;
        r.slope = right.filteredSlope;
        l.bend = left.bend - 9.5 * left.displacement;
        r.bend = right.bend - 9.5 * right.displacement;
        // Reconstructions with a slightly different cutoff can disagree
        // most when the rejected component is crossing zero. Include
        // the change in slope as well as the displacement there.
        const double tilt = abs(l.slope - left.slope) + abs(r.slope - right.slope);
        const double limit =
            cap - 0.05 * max(abs(left.displacement), abs(right.displacement)) - 0.015 * tilt;
        const double margin = min(0.025 * cap, 0.0015 * (abs(l.bend) + abs(r.bend)));
        recheck(at, latest, stencil, l, r, x, y, 0.0, limit, margin);
    }

    double process(int head, double input, const Shoulder& arc, const Shoulder& selected,
                   const Stencil& stencil) {
        surface.push(head, input, arc);
        const int now = head - wing;
        const auto& point = surface.path[now & 15];
        raw[now & 255] = surface.shape(now, bent[now & 15]);
        limits[now & 255] = point.arc.cap;
        inputs[now & 255] = point.input;
        // Roll off the very top of the spectrum only where the shoulder
        // has bent a chord. The linear path never passes through a filter.
        const int mid = now - wing;
        const double mix = bent[mid & 15];
        const double change = mix > 0.0 ? -0.42 * mix * treble(raw, mid) : 0.0;
        samples[mid & 255] = deflect(raw[mid & 255], change, limits[mid & 255]);
        roughness[(mid - wing) & 255] = abs(treble(samples, mid - wing));
        // The nearest groups end 17 samples from the tangent. All edits
        // lie in the gap. The past sees only finished samples and the
        // future only samples that have yet to be touched.
        future.push(mid, samples[mid & 255]);
        const int at = mid - reach - 1;
        transition(at + turnSpan);
        measure(at + 1, stencil);
        inspect(at, at, stencil);
        const int check = at - revisit;
        if (revised > 0 || exposed[check & 15]) {
            rounded(check, at, stencil);
            localPeak(check, at, stencil);
            steepPeak(check, at, stencil);
        }
        if (revised > 0) {
            inspect(check, at, stencil);
            --revised;
        }
        const int emit = (head - lag) & 255;
        const double output = selected.lower(samples[emit], limits[emit]);
        past.push(emit, output);
        return output;
    }
};
