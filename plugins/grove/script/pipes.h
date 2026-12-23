// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kNotes = 36;
constexpr int kStops = 17;
constexpr int kPipes = 12;
constexpr int kHarmonics = 32;
constexpr int kTick = 32;

// Modes of the chest, numbered in the same order as the stop jambs.
// The two high ranks under the single Mixture drawstop have separate air.
constexpr int kStopped = 0, kCeleste = 1, kPrincipal = 2, kOctave = 3, kQuint = 4;
constexpr int kFifteenth = 5, kMixture = 6, kBassoon = 7, kTrumpet = 8;
constexpr int kSub = 9, kBourdon = 10, kFlute = 11, kPedalPrincipal = 12;
constexpr int kPedalOctave = 13, kPosaune = 14, kPedalTrumpet = 15, kBombarde = 16;

// Chain the fifths from the flat third to the sharp fifth. The octave
// remains exactly 2:1, including at the gap in the circle.
double fifths(int key, int root, int temper) {
    if (temper == 0) return 0.0;
    const double unit = temper == 1 ? 1200.0 * log2(1.5) - 700.0 : 300.0 * log2(5.0) - 700.0;
    const int steps = wrap(7 * (key - root) + 3, 12) - 3;
    return steps * unit;
}

struct Scale {
#include "voicing.h"
    int row = 0;
    bool feet = false;
    double ratio = 0.0;
    void at(double key, bool lower) {
        feet = lower;
        const double pos = clamp((key - 36.0) / 6.0, 0.0, lower ? 5.0 : 10.0);
        const int j = min(floorToInt(pos), lower ? 4 : 9);
        row = j * 20;
        ratio = pos - j;
    }
    double point(int n) const {
        return feet ? lerp(pedal[row + n], pedal[row + 20 + n], ratio)
                    : lerp(manual[row + n], manual[row + 20 + n], ratio);
    }
    double amplitude(int stop, int pipe) const {
        // The solo flute is recorded on its own. A pair of stopped
        // ranks shares the quiet pedal registration.
        if (stop == kStopped) return .62;
        if (stop == kCeleste) return .43;
        if (stop == kMixture) return point(17) * (pipe == kMixture ? .94 : .79);
        if (!feet) {
            const double voice = point(11 + stop);
            return stop == kTrumpet     ? voice * .82
                   : stop == kBassoon   ? voice * .91
                   : stop == kFifteenth ? voice * 1.45
                   : stop == kQuint     ? voice * 1.34
                                        : max(.097, voice);
        }
        if (stop == kBombarde) return point(18) * 1.12;
        if (stop == kSub) return max(.22, point(13));
        if (stop == kPedalOctave)
            return point(15) * (pipe == 8 ? .71 : pipe == 9 ? .55 : pipe == 10 ? .40 : .91);
        if (stop == kBourdon || stop == kFlute) {
            const double balance = point(12);
            return .74 * (stop == kBourdon ? balance : 1.0) / sqrt(1.0 + balance * balance);
        }
        return point(stop + 2) * (stop == kPosaune ? .87 : stop == kPedalTrumpet ? .71 : 1.0);
    }
};

double multiple(int stop, int pipe) {
    if (stop == kBombarde) return .25;
    if (stop == kBassoon || stop == kPosaune || stop == kSub) return .5;
    if (stop == kPedalOctave) return pipe == 8 ? 4.0 : pipe == 9 ? 6.0 : pipe == 10 ? 8.0 : 2.0;
    if (stop == kOctave || stop == kFlute) return 2.0;
    if (stop == kQuint) return 3.0;
    if (stop == kFifteenth) return 4.0;
    if (stop == kMixture) return pipe == kMixture ? 6.0 : 8.0;
    return 1.0;
}

double reedGain(double f, int n, bool low) {
    const double x = f * n;
    const double center = low ? 365.0 : 565.0;
    const double high = low ? 1490.0 : 2180.0;
    const double a = (x - center) / (.56 * center);
    const double b = (x - high) / (.40 * high);
    const double throat = 1.0 / (1.0 + a * a);
    const double bell = 1.0 / (1.0 + b * b);
    const double load = low ? 160.0 : 246.0;
    const double opening = x / sqrt(x * x + load * load);
    const double cone = (.39 + 1.45 * throat + .54 * bell) * opening;
    const double slope = x * x / (4200.0 * 4200.0);
    return cone / (pow(n, low ? .59 : .85) * sqrt(1.0 + slope * slope));
}

double fluteGain(const Scale& fit, int stop, int n) {
    if (stop == kSub) return ((n & 1) ? .98 : .07) / pow(n, 1.32);
    if (n == 1) return 1.0;
    const int base = stop == kFlute ? 9 : 6;
    if (n == 2 || n == 3 || n == 5)
        return dbToGain(fit.point(base + (n == 2 ? 0 : n == 3 ? 1 : 2))) * (n == 3 ? .82 : 1.0);
    return (n & 1) ? dbToGain(fit.point(base + 2)) * pow(5.0 / n, 3.7)
                   : dbToGain(fit.point(base)) * pow(2.0 / n, 1.42);
}

double principalGain(int stop, double f, int n) {
    const int rank = stop == kPedalPrincipal ? 0
                     : stop == kPedalOctave  ? 1
                                             : min(stop - kPrincipal, 3);
    const double roll = f * n / 2650.0;
    return 1.0 / (pow(n, 1.21 + .16 * rank) * sqrt(1.0 + roll * roll * roll * roll));
}

// One valve, foot and oscillating air column. A phase-coherent harmonic
// series represents the radiated wave. Its driving pressure, pitch and
// speaking delay remain independent of every other pipe.
struct Pipe {
    Array<double, kHarmonics> partial;
    int stop = 0, size = 0, audible = 0, wait = 0;
    bool ready = false;
    double x = 1.0, y = 0.0, cosine = 1.0, sine = 0.0, shade = 0.0;
    double pan = 0.0, ratio = 1.0, centsOff = 0.0, weight = 0.0;
    double aperture = 0.0, side = 0.0;
    double pitchBend = 0.0, lip = 0.0, gate = 0.0;
    double rise = 0.0, fall = 0.0, drift = 0.0, overblow = 0.0;
    double demand = 0.0;

    void setup(const Scale& fit, int key, int column, int id, double sr, int seed) {
        stop = id;
        ready = false;
        const bool gamba = stop == kCeleste;
        const bool flue = stop == kStopped || stop == kFlute || stop == kBourdon || stop == kSub;
        const bool reed = stop == kBassoon || stop == kTrumpet || stop == kPosaune ||
                          stop == kPedalTrumpet || stop == kBombarde;
        ratio = multiple(stop, column);
        const double hz = mtof(key) * ratio;
        const int row = key * 113 + stop * 532 + column * 7;
        const double tune = hashUnit(row);
        const double deviation = fit.point(3);
        const double pitch = flue ? fit.point(1) : fit.point(2);
        centsOff = pitch + (flue ? .75 : 1.55 * deviation) * tune + (gamba ? 6.9 : 0.0);
        // C and C sharp halves of a divided chest radiate in opposite directions.
        pan = clamp((key & 1 ? .33 : -.33) + .31 * hashUnit(row + 2) + .09 * hashUnit(row + seed),
                    -.71, .71);
        aperture =
            clamp(.62 * sqrt(hz / 530.0), .13, .89) * sin(twoPi * hz * (.00086 + pan * .00052));
        demand = clamp(sqrt(168.0 / hz), .24, 2.0) * (reed ? 1.26 : .83);
        const double riseMs = fit.point(flue ? 4 : 5);
        const double attack = flue && fit.feet && key < 44 ? 1.32
                              : fit.feet && key < 44       ? .98
                                                           : .79;
        const double ms = clamp(riseMs * (attack + .15 * hashUnit(seed + row + 1)) *
                                    pow(ratio, -.31) * (reed ? .86 : 1.0),
                                10.0, 530.0);
        wait = roundToInt(sr * (.0015 + .00011 * ms * (1.0 + .66 * hashUnit(row + seed + 4))));
        rise = 1.0 - exp(-2000.0 / (sr * ms));
        fall = 1.0 - exp(-1.0 / (sr * (.011 + .016 * demand)));
        pitchBend = (reed ? -14.0 : 13.0) + 6.0 * hashUnit(row + 5);
        drift = hashUnit(row + 31);
        const double phase = pi * hashUnit(seed + row + 63);
        x = cos(phase);
        y = sin(phase);
        lip = 0.0;
        gate = 0.0;
        overblow = flue ? .59 : .09;
        const int limit = flue ? 9 : reed ? kHarmonics : 15;
        double power = 0.0;
        size = 0;
        for (int n = 1; n <= limit && hz * n <= min(17300.0, .497 * sr); ++n) {
            const double val = flue   ? fluteGain(fit, stop, n)
                               : reed ? reedGain(hz, n, ratio < 1.0)
                                      : principalGain(stop, hz, n);
            // The two ends contribute with opposite signs to the odd
            // standing waves of a stopped pipe.
            const double sign =
                (flue && (n & 2)) || (reed && hashUnit(row + 29 * n) < -.40) ? -1.0 : 1.0;
            partial[size] = sign * val;
            power += val * val;
            ++size;
        }

        weight = fit.amplitude(stop, column) / sqrt(max(power, 1.e-8));
        if (gamba) weight *= .80;
        if (stop == kBombarde) centsOff = fit.point(19) + 1.35 * tune;
        // The upper reed shares its draw with a more distant, slightly
        // wider tongue. The two contributions slip past each other.
        if ((fit.feet && column == 7) || (!fit.feet && column == 10)) {
            weight *= .68;
            pan = -.56;
            centsOff += 4.3;
        }
        if (reed && key > 48) weight *= 1.08;
        if (reed && fit.feet) {
            // A broad mouth emphasizes the upper modes of the tongue.
            double total = 0.0;
            for (int j = 0; j < size; ++j) {
                partial[j] *= min(3.9, pow(j + 1.0, stop == kBombarde ? .54 : .25));
                total += partial[j] * partial[j];
            }
            weight *= sqrt(power / max(total, .00000001));
        }
        audible = size;
    }

    void tune(double fundamental, double head, double driftCents, double wear, double sr) {
        ready = true;
        const double onset = pitchBend * clamp((gate - lip) * 2.2, -.78, 1.0);
        const double bend = wear * (centsOff + drift * driftCents) + head + onset;
        const double f = fundamental * ratio * exp2(bend / 1200.0);
        const double w = twoPi * f / sr;
        cosine = cos(w);
        sine = sin(w);
        const double compensate = 1.5 - .5 * (x * x + y * y);
        x *= compensate;
        y *= compensate;
        const double top = .485 * sr / f;
        audible = floorToInt(min(top, double(size)));
        shade = clamp((top - audible) * 1.2, 0.0, 1.0);
    }

    double speak(double target, double breath) {
        side = 0.0;
        if (wait > 0) {
            --wait;
            return 0.0;
        }
        if (!ready) return 0.0;
        if (target == 0.0 && gate < 1.0e-8 && lip < 1.0e-8) return 0.0;
        const double amount = target > gate ? rise * breath : fall;
        gate += amount * (target - gate);
        lip += amount * (gate - lip);
        const double tmp = cosine * x - sine * y;
        y = sine * x + cosine * y;
        x = tmp;
        if (audible <= 0) return 0.0;
        // Clenshaw's recurrence evaluates the whole set at one phase.
        double a = partial[audible - 1] * shade;
        double b = 0.0;
        for (int j = audible - 2; j >= 0; --j) {
            const double c = partial[j] + 2.0 * x * a - b;
            b = a;
            a = c;
        }
        // When the lip catches a new jet, a short overblown tone can
        // speak before the fundamental overcomes the losses.
        const double front = max(0.0, gate - lip);
        const double chiff = audible >= 3 ? overblow * front * (4.0 * x * x - 1.0) : 0.0;
        // The quadrature of the same series gives the difference in
        // arrival at spaced microphones. It cancels on a mono bus.
        side = aperture * (x * a - b) * lip * weight;
        return weight * y * (lip * a + chiff);
    }
};
