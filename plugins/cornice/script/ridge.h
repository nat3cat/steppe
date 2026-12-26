// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include "shoulder.h"

constexpr int reach = 175;
constexpr int revisit = 13;
constexpr int lag = 2 * wing + reach + 2 + revisit;

struct Tangent {
    double slope = 0.0, bend = 0.0;
    double shortDelta = 0.0, mediumDelta = 0.0;

    void add(const Tangent& weight, double odd, double even) {
        slope += weight.slope * odd;
        bend += weight.bend * even;
        shortDelta += weight.shortDelta * odd;
        mediumDelta += weight.mediumDelta * odd;
    }
};

// Distant sinc sidelobes change sign every sample but their magnitudes
// vary slowly. Group alternating samples under a triangle of radius 16.
// Doubling it at each step needs just two more neighbours, no running
// integral that could drift over a long render.
struct Flank {
    Array<double, 32> points, two, four, eight;
    Array<double, 256> groups;

    double grow(const Array<double, 32>& data, int at, int hop) const {
        return data[at & 31] + 0.5 * (data[(at - hop) & 31] + data[(at + hop) & 31]);
    }
    void push(int i, double sample) {
        points[i & 31] = sample;
        two[(i - 1) & 31] = points[(i - 1) & 31] - 0.5 * (points[(i - 2) & 31] + sample);
        four[(i - 3) & 31] = grow(two, i - 3, 2);
        eight[(i - 7) & 31] = grow(four, i - 7, 4);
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
        if (x == 0.0) {
            height = w * cutoff;
            slope = 0.0;
            bend = -k * k * height / 3.0;
        } else {
            height = w * sin(k * x) / (pi * x);
            slope = (w * cutoff * cos(k * x) - height) / x;
            bend = -k * k * height - 2.0 * slope / x;
        }
    }
    void add(const Profile& p, double a) {
        height += a * p.height;
        slope += a * p.slope;
        bend += a * p.bend;
    }
    // Divide by the response to DC. The window stays centred on the
    // interval, so that response varies a little across the interval.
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
    Array<Profile, 15> even, odd;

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

    void prepare() {
        // The triangles linearly interpolate kernel magnitudes between
        // centres 32, 48, ..., 160. Remove the first one's overlap with
        // the individual taps, leaving those coefficients exact.
        for (int i = 2; i <= 10; ++i) kernel(distant[i], 16 * i);
        double centre = 0.0;
        for (int i = 1; i < 32; ++i) {
            kernel(direct[i], i);
            response[31 + i] = direct[i];
            Tangent left;
            left.add(direct[i], -1.0, 1.0);
            response[31 - i] = left;
            if (i > 16) {
                const double scale = ((i & 1) == 1 ? 1.0 : -1.0) * (i - 16) / 16.0;
                direct[i].add(distant[2], scale, scale);
            }
            centre -= 2.0 * direct[i].bend;
        }
        response[31].bend = centre;

        // Reflect around the interval midpoint. Each pair contributes a
        // sum and a difference to both ends. The window vanishes at 15.5.
        Profile dc;
        for (int i = 0; i < 15; ++i) {
            const double w = window((i + 0.5) / 15.5);
            Profile l, r, sum, difference;
            l.kernel(i, w);
            r.kernel(-1 - i, w);
            dc.add(l, 1.0);
            dc.add(r, 1.0);
            sum.add(l, 0.5);
            sum.add(r, 0.5);
            difference.add(l, 0.5);
            difference.add(r, -0.5);
            even[i] = sum;
            odd[i] = difference;
        }
        for (int i = 0; i < 15; ++i) {
            even[i].normalize(dc);
            odd[i].normalize(dc);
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
    Array<double, 16> bent;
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
        for (int i = 2; i <= 10; ++i) {
            const double l = past.groups[(at - 16 * i) & 255];
            const double r = future.groups[(at + 16 * i) & 255];
            result.add(stencil.distant[i], r - l, r + l);
        }
        tangents[at & 15] = result;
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
    void move(int at, double step, int latest, const Stencil& stencil) {
        const double old = samples[at & 255];
        // Spend at most the local magnitude as well as the remaining
        // headroom. This fades the correction out through a zero crossing
        // and keeps a crest from extending into trailing silence.
        const double power = old * old + step * step;
        if (power == 0.0 || step == 0.0) return;
        const double local = step * (abs(old) / sqrt(power));
        const double next = deflect(old, local, limits[at & 255]);
        if (next == old) return;
        samples[at & 255] = next;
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
        for (int i = -side; i <= side + 1; ++i) move(at + i, share * shifts[i + 10], at, stencil);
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
        move(at - 1, a * step, latest, stencil);
        move(at, (1.0 - b) * step, latest, stencil);
        move(at + 1, (1.0 - a) * step, latest, stencil);
        move(at + 2, b * step, latest, stencil);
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
        const double up = max(0.0, max(narrow, medium));
        const double down = max(0.0, -min(narrow, medium));
        Hull hull;
        hull.interior(x, y, l, r, up, down);
        const double bound = max(hull.high, -hull.low);
        if (bound < 0.52 * cap) return;
        double before = 0.0, after = 0.0;
        for (int i = 0; i < 40; ++i) {
            before += roughness[(at - i) & 255];
            after += roughness[(at + 1 + i) & 255];
        }
        // A burst just a few samples long barely registers in the mean.
        const double burst = max(roughness[at & 255], roughness[(at + 1) & 255]);
        const double upper = max(0.125 * burst, 0.6 * (before + after) / 80.0);
        const double slew =
            0.002 * (abs(l.slope) + abs(r.slope)) + 0.004 * min(cap, abs(l.bend) + abs(r.bend));
        // A long run of alternating samples on even one side can make
        // the crest depend on sidelobes well outside the stencil.
        const double edge = max(0.0, max(before, after) / 40.0 - 0.6 * cap);
        const double error = min(0.11 * cap, upper + slew) + min(0.27 * cap, 0.75 * edge);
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

    // Inspect the same interval with a shorter, slightly bandlimited
    // reconstruction. Work from the corrected waveform, so only a crest
    // still exposed under this model needs a second bend.
    void rounded(int at, int latest, const Stencil& stencil) {
        const double cap = limits[at & 255];
        if (cap == 0.0) return;
        const double x = samples[at & 255], y = samples[(at + 1) & 255];
        // Absolute sums of the first three tap pairs bound their share
        // of every control point. Even during automation the other taps
        // contribute at most .344 at full scale, plus .034 for margins.
        const double centre = max(abs(x), abs(y));
        const double inner = max(abs(samples[(at - 1) & 255]), abs(samples[(at + 2) & 255]));
        const double outer = max(abs(samples[(at - 2) & 255]), abs(samples[(at + 3) & 255]));
        if (1.33 * centre + 0.49 * inner + 0.26 * outer < cap - 0.38) return;
        const double dc = x + y;
        Profile sum, difference;
        for (int i = 0; i < 15; ++i) {
            const double a = samples[(at - i) & 255], b = samples[(at + 1 + i) & 255];
            sum.add(stencil.even[i], a + b - dc);
            difference.add(stencil.odd[i], a - b);
        }
        // Reflection reverses the first derivative and preserves the
        // second. Removing the common level above keeps DC exact.
        const double a = 0.5 * dc + sum.height + difference.height;
        const double b = 0.5 * dc + sum.height - difference.height;
        Tangent l, r;
        l.slope = sum.slope + difference.slope;
        r.slope = difference.slope - sum.slope;
        l.bend = sum.bend + difference.bend;
        r.bend = sum.bend - difference.bend;
        // Allow for changes of window at the ends and interpolation
        // error in the interior. Both margins vanish on a flat stretch.
        const double limit = cap - 0.025 * max(abs(a - x), abs(b - y));
        const double margin = min(0.015 * cap, 0.0015 * (abs(l.bend) + abs(r.bend)));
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
        if (peak > limit) shape(at, t, -s * (peak - limit), latest, stencil);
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
        measure(at + 1, stencil);
        inspect(at, at, stencil);
        rounded(at - revisit, at, stencil);
        inspect(at - revisit, at, stencil);
        const int emit = (head - lag) & 255;
        const double output = selected.lower(samples[emit], limits[emit]);
        past.push(emit, output);
        return output;
    }
};
