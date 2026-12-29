// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// For each window ending k frames from now, collect all sixteen linear
// bounds together. The active centres straddle the twelve new samples.
// Positions before them depend mostly on the past, those after them
// only on the outer lobes. Leave room for roundoff and output conversion.
constexpr int shelterStart = 23 * 16;
constexpr int shelterEnd = 36 * 16;
constexpr int shelterRows = shelterEnd + 12;
constexpr int shelterTaps = 49 * 16;
constexpr double shelterLimit = 0.999998;
constexpr float shelterScreen = 0.996f;
constexpr double smallProjection = 0.0009;

// The fixed contribution from emitted samples plus this dot product
// gives the height. The same normal gives the shortest correction.
struct ShelterPoint {
    Array<double, 12> normal;
    double inverse = 0.0, width = 0.0;

    double read(const Array<double, 12>& path) const {
        double a = normal[0] * path[0] + normal[2] * path[2];
        double b = normal[1] * path[1] + normal[3] * path[3];
        a += normal[4] * path[4] + normal[6] * path[6];
        b += normal[5] * path[5] + normal[7] * path[7];
        a += normal[8] * path[8] + normal[10] * path[10];
        b += normal[9] * path[9] + normal[11] * path[11];
        return a + b;
    }
};

struct ShelterBank {
    // Only the eight meter bounds have any taps past this lag.
    static constexpr int deliveryLast = 39;
    // The longest filter spans lags 0 to 48, including the preceding three-quarter point.
    Array<double, shelterTaps> taps;
    Array<float, shelterEnd> screen;
    Array<double, shelterStart> threshold;
    Array<double, 49> tailSum;
    Array<ShelterPoint, shelterRows> points;

    double kaiser(double x, double beta) const {
        // Series for I0. The window's constant divisor cancels at unity DC.
        const double a = 0.25 * beta * beta * (1.0 - x * x);
        double term = 1.0, sum = 1.0;
        for (int i = 1; i <= 24; ++i) {
            term *= a / (i * i);
            sum += term;
        }
        return sum;
    }

    void prepare() {
        for (int phase = 0; phase < 5; ++phase) {
            double dc = 0.0;
            for (int j = 0; j < 32; ++j) {
                const double a = pi * 0.94 * (j - 15.25 - 0.25 * phase);
                const double w = kaiser((j - 15.5) / 15.5, 8.6);
                const double tap = w * (a == 0.0 ? 1.0 : sin(a) / a);
                taps[16 * (deliveryLast - j) + phase] = tap;
                dc += tap;
            }
            for (int k = 8; k <= deliveryLast; ++k) taps[16 * k + phase] /= dc;
        }
        // Keep the small DC ripple of the raw Hann reconstruction.
        for (int phase = 1; phase <= 3; ++phase) {
            for (int j = 0; j < 12; ++j) {
                const double a = pi * (j - 5.0 - 0.25 * phase);
                taps[16 * (29 - j) + 4 + phase] = (0.5 + 0.5 * cos(a / 6.0)) * sin(a) / a;
            }
        }
        // The four full-band phases of the true-peak meter. The sample
        // phase is exact. At either end the neighbour lies across a frame.
        Array<Array<double, 49>, 4> full;
        full[0][24] = 1.0;
        for (int p = 1; p < 4; ++p) {
            double dc = 0.0;
            for (int j = 0; j < 48; ++j) {
                const double u = j - 24.0 + 0.25 * p;
                const double w = kaiser(u / 24.0, 8.0);
                full[p][j] = w * sin(pi * u) / (pi * u);
                dc += full[p][j];
            }
            for (int j = 0; j < 48; ++j) full[p][j] /= dc;
        }
        // At a local maximum of the magnitudes the rise of the fitted
        // parabola is at most one eighth of the neighbours' difference.
        // Bounding both signs covers both polarities of the peak.
        for (int j = 0; j < 49; ++j) {
            for (int p = 0; p < 4; ++p) {
                const double a = p > 0 ? full[p - 1][j] : (j > 0 ? full[3][j - 1] : 0.0);
                const double b = p < 3 ? full[p + 1][j] : (j == 23 ? 1.0 : 0.0);
                const double shift = 0.125 * (a - b);
                taps[16 * j + 8 + 2 * p] = full[p][j] - shift;
                taps[16 * j + 9 + 2 * p] = full[p][j] + shift;
            }
        }
        // Beyond lag 35 the remaining absolute tap sum is below 0.71
        // for every phase. The twelve sample bounds already cover it.
        for (int j = 0; j < shelterEnd; ++j) {
            screen[j] = static_cast<float>(taps[j]);
            for (int i = 0; i < 12; ++i)
                if (j >= 16 * i) points[j].normal[i] = taps[j - 16 * i];
        }
        for (int i = 0; i < 12; ++i) points[shelterEnd + i].normal[i] = 1.0;
        // Round a little sooner where the first two samples carry weight.
        // A distant sidelobe must only ask for correspondingly tiny changes.
        for (auto& point : points) {
            double power = 0.0;
            for (double t : point.normal) power += t * t;
            point.inverse = power > 0.0 ? 1.0 / sqrt(power) : 0.0;
            point.width =
                0.001 * sqrt(power) + 0.001 * abs(point.normal[0]) + 0.0005 * abs(point.normal[1]);
        }
        for (int p = 0; p < 16; ++p) {
            // The absolute tap sum from lag k onward bounds a unit step
            // ending there. Taking the maximum keeps the bound decreasing.
            double tail = 0.0;
            for (int k = 48; k >= 0; --k) {
                tail += abs(taps[16 * k + p]);
                tailSum[k] = max(tailSum[k], tail);
            }
            // The sum covers all remaining inputs, even beyond this proposal.
            // A point with no remaining taps is already final.
            double room = shelterLimit;
            for (int i = p; i < shelterStart; i += 16) {
                room -= abs(taps[i]);
                threshold[i] = room == shelterLimit ? 1.0 : room;
            }
        }
    }
};

struct Shelter {
    Cycle cycle;
    Array<double, 12> safe;
    Array<double, shelterTaps> past;
    Array<double, 48> recent;
    Array<int, shelterStart> older;
    int head = 0, count = 0, deferred = 0;
    double release = 0.0;

    void remember(double x) {
        recent[head] = x;
        head = head == 47 ? 0 : head + 1;
    }

    // The caller has verified x followed by silence or a half-cosine
    // ending in silence. Keep only the history and the starting level
    // until a new proposal needs the sums and the continuation.
    void defer(double x, bool taper) {
        cycle.span = 0;
        release = taper ? x : 0.0;
        deferred = min(deferred + 1, 48);
        remember(x);
    }

    void resume() {
        if (cycle.span == Cycle::history) {
            cycle.finish(safe);
            return;
        }
        const Array<double, 12> fade = {0.9829629131445341,  0.9330127018922193,
                                        0.8535533905932737,  0.75,
                                        0.6294095225512604,  0.5,
                                        0.37059047744873963, 0.25,
                                        0.14644660940672627, 0.06698729810778065,
                                        0.0170370868554659,  0.0};
        for (int i = 0; i < 12; ++i) safe[i] = release * fade[i];
    }

    // Accumulate oldest first, in the same order as the transposed FIR.
    void rebuild(const ShelterBank& bank) {
        Array<double, 49> recentByAge;
        for (int i = 1; i < 49; ++i) recentByAge[i] = recent[(48 + head - i) % 48];
        for (int k = 0; k < 48; ++k) {
            Array<double, 16> sum;
            for (int i = 48; i > max(ShelterBank::deliveryLast, k); --i) {
                const double x = recentByAge[i - k];
                for (int j = 8; j < 16; ++j) sum[j] += x * bank.taps[16 * i + j];
            }
            for (int i = ShelterBank::deliveryLast; i > k; --i) {
                const double x = recentByAge[i - k];
                for (int j = 0; j < 16; j += 4) {
                    sum[j] += x * bank.taps[16 * i + j];
                    sum[j + 1] += x * bank.taps[16 * i + j + 1];
                    sum[j + 2] += x * bank.taps[16 * i + j + 2];
                    sum[j + 3] += x * bank.taps[16 * i + j + 3];
                }
            }
            for (int j = 0; j < 16; ++j) past[16 * k + j] = sum[j];
        }
        count = 0;
        for (int i = 0; i < shelterStart; ++i)
            if (abs(past[i]) > bank.threshold[i]) older[count++] = i;
    }

    // Each new sample moves every point one group nearer completion.
    // Once even full-scale future samples cannot reach a bound, drop it.
    // The indices stay in ascending order so the shift is safe in place.
    // Write the next slot unconditionally. A point that misses its
    // threshold leaves the slot free for its successor.
    void advance(double x, const ShelterBank& bank) {
        int size = 0;
        for (int j = 0; j < count; ++j) {
            const int i = older[j] - 16;
            if (i >= 0) {
                const double y = past[i + 16] + x * bank.taps[i + 16];
                older[size] = i;
                past[i] = y;
                size += abs(y) > bank.threshold[i] ? 1 : 0;
            }
        }
        // Past sums at lag k start with tap k + 1. Once that tap is
        // beyond both shorter filters, their sums stay zero.
        for (int i = shelterStart - 16; i < ShelterBank::deliveryLast * 16; ++i)
            past[i] = past[i + 16] + x * bank.taps[i + 16];
        for (int k = ShelterBank::deliveryLast; k < 48; ++k)
            for (int i = 16 * k + 8; i < 16 * k + 16; ++i)
                past[i] = past[i + 16] + x * bank.taps[i + 16];
        for (int i = shelterStart - 16; i < shelterStart; ++i) {
            older[size] = i;
            size += abs(past[i]) > bank.threshold[i] ? 1 : 0;
        }
        count = size;
    }

    // Follow the diagonal into the bend. The asymptote leaves half a
    // width of headroom so a later proposal can still change course.
    double bend(double excess, double width) const {
        const double h = 0.5 * width;
        return h * (excess / sqrt(h * h + excess * excess));
    }

    int candidates(const Array<double, 12>& path, const ShelterBank& bank,
                   Array<int, shelterRows>& active) const {
        int n = 0;
        for (int j = 0; j < count; ++j) {
            const int i = older[j];
            const auto& point = bank.points[i];
            if (abs(past[i] + point.read(path)) > shelterLimit - point.width * 2.0) active[n++] = i;
        }
        for (int i = 0; i < 12; ++i)
            if (abs(path[i]) > shelterScreen) active[n++] = shelterEnd + i;
        // Bound the past by one and each pair of new samples by the
        // largest magnitude from there on. This is the sum of seven
        // nonnegative steps ending after 0, 2, ... 12 new samples.
        Array<double, 7> steps;
        double next = 0.0;
        for (int i = 5; i >= 0; --i) {
            const double top = max(next, max(abs(path[2 * i]), abs(path[2 * i + 1])));
            steps[i + 1] = top - next;
            next = top;
        }
        steps[0] = max(0.0, 1.0 - next);
        int span = shelterEnd - shelterStart;
        for (int k = shelterStart / 16; k < shelterEnd / 16; ++k) {
            // If all seven steps fit here, they fit at every later centre.
            double bound = 0.0;
            for (int j = 0; j <= 6; ++j) bound += bank.tailSum[k + 1 - 2 * j] * steps[j];
            if (bound < shelterScreen) {
                span = 16 * k - shelterStart;
                break;
            }
        }
        // Screen the whole span together so independent phases can run
        // in parallel. The threshold leaves room for float roundoff and
        // a small projection. Only double-precision checks change a path.
        Array<float, shelterEnd - shelterStart> middle;
        for (int j = 0; j < span; ++j) middle[j] = static_cast<float>(past[shelterStart + j]);
        for (int i = 0; i < 12; i += 4) {
            const float x = static_cast<float>(path[i]), y = static_cast<float>(path[i + 1]);
            const float z = static_cast<float>(path[i + 2]), w = static_cast<float>(path[i + 3]);
            const int offset = shelterStart - 16 * i;
            for (int j = 0; j < span; ++j)
                middle[j] += x * bank.screen[offset + j] + y * bank.screen[offset + j - 16] +
                             z * bank.screen[offset + j - 32] + w * bank.screen[offset + j - 48];
        }
        // Most proposals fit. Count without branching before gathering indices.
        int hits = 0;
        for (int j = 0; j < span; ++j)
            hits += middle[j] * middle[j] > shelterScreen * shelterScreen ? 1 : 0;
        if (hits > 0)
            for (int j = 0; j < span; ++j)
                if (middle[j] * middle[j] > shelterScreen * shelterScreen)
                    active[n++] = shelterStart + j;
        return n;
    }

    double project(Array<double, 12>& path, const ShelterBank& bank,
                   const Array<int, shelterRows>& active, int n) const {
        double travel = 0.0;
        for (int pass = 0; pass < 4; ++pass) {
            double worst = 0.0, height = 0.0;
            int index = 0;
            for (int j = 0; j < n; ++j) {
                const int i = active[j];
                const auto& point = bank.points[i];
                const double fixed = i < shelterEnd ? past[i] : 0.0;
                const double y = fixed + point.read(path);
                const double d = abs(y) - shelterLimit;
                const double distance = (d + point.width) * point.inverse;
                if (distance > worst) {
                    index = i;
                    height = y;
                    worst = distance;
                }
            }
            if (worst <= 0.0) break;
            const auto& point = bank.points[index];
            const double excess = abs(height) - shelterLimit + point.width;
            const double distance = (excess - bend(excess, point.width)) * point.inverse;
            const double change = sign(height) * distance * point.inverse;
            travel += distance;
            for (int i = 0; i < 12; ++i) path[i] -= change * point.normal[i];
        }
        return travel;
    }

    // The last continuation is feasible. Every point moves linearly along
    // the segment from there to path. Each may shorten the same step.
    double allowed(const Array<double, 12>& path, const ShelterBank& bank,
                   const Array<int, shelterRows>& active, int n) const {
        double fraction = 1.0;
        for (int j = 0; j < n; ++j) {
            const int i = active[j];
            const auto& point = bank.points[i];
            const double fixed = i < shelterEnd ? past[i] : 0.0;
            const double y = fixed + point.read(path);
            const double d = abs(y) - shelterLimit;
            if (d <= -point.width) continue;
            const double room = shelterLimit - sign(y) * (fixed + point.read(safe));
            const double width = min(point.width, 0.5 * max(0.0, room));
            if (d > -width) {
                const double step = room - width + bend(d + width, width);
                fraction = room > 0.0 ? min(fraction, step / (room + d)) : 0.0;
            }
        }
        return fraction;
    }

    // First try this sample followed by zeros. The older list covers
    // every unfinished peak before lag 23. From lag 25 onwards even
    // a full-scale past contributes less than 0.71. Only two groups
    // in between need a complete check. Bring in the forecast gradually
    // as any of these points approaches its limit.
    double approach(double sample, const ShelterBank& bank) {
        // For a brief quiet gap, resume each partial sum where it stopped.
        // Limit the replay to keep the work within a single frame's script budget.
        if (deferred > 0) {
            resume();
            if (deferred > 8) {
                rebuild(bank);
            } else {
                for (int i = deferred; i > 0; --i) advance(recent[(48 + head - i) % 48], bank);
            }
            deferred = 0;
        }
        double peak = abs(sample);
        if (peak >= 0.97) return 1.0;
        for (int j = 0; j < count; ++j) {
            const int i = older[j];
            peak = max(peak, abs(past[i] + sample * bank.taps[i]));
            if (peak >= 0.97) return 1.0;
        }
        for (int i = shelterStart; i < 25 * 16; i += 4) {
            const double a = abs(past[i] + sample * bank.taps[i]);
            const double b = abs(past[i + 1] + sample * bank.taps[i + 1]);
            const double c = abs(past[i + 2] + sample * bank.taps[i + 2]);
            const double d = abs(past[i + 3] + sample * bank.taps[i + 3]);
            peak = max(peak, max(max(a, b), max(c, d)));
        }
        const double amount = clamp((peak - 0.9) / 0.07, 0.0, 1.0);
        return amount * amount * (3.0 - 2.0 * amount);
    }

    void accept(double sample, const ShelterBank& bank) {
        safe.fill(0.0);
        remember(sample);
        advance(sample, bank);
    }

    double protect(const Array<double, 12>& proposal, bool stopping, double carry,
                   const ShelterBank& bank) {
        Array<double, 12> path;
        Array<int, shelterRows> active;
        int n = 0;
        if (stopping) {
            // With a zero proposal only centres before the current sample
            // can exceed the ceiling. All later past contributions are < 0.71.
            for (int i = 0; i < count; ++i) active[n++] = older[i];
            for (int i = shelterStart; i < shelterStart + 16; ++i) active[n++] = i;
        } else {
            path = proposal;
            if (carry > 0.0)
                for (int i = 0; i < 12; ++i) path[i] += carry * (safe[i] - path[i]);
            // Keep even out-of-range proposals finite in the float screen.
            for (auto& value : path) {
                if (!(abs(value) <= 2.0))
                    value = isFinite(value) ? sign(value) * (4.0 - 4.0 / abs(value)) : 0.0;
            }
            n = candidates(path, bank, active);
            // A move of length d changes a height by at most d times
            // the normal's length. The older points were screened with
            // a spare width of at least 0.001 times that length.
            if (n > 0) {
                const double travel = project(path, bank, active, n);
                if (travel == 0.0) n = 0;
                if (travel >= smallProjection) n = candidates(path, bank, active);
            }
        }
        const double step = allowed(path, bank, active, n);
        const double fraction = stopping ? min(step, 1.0 - carry) : step;
        if (fraction < 1.0) {
            for (int i = 0; i < 12; ++i) path[i] = safe[i] + fraction * (path[i] - safe[i]);
        }
        // Commit just the first sample. Appending a zero changes no
        // reconstruction, and silence shortens the course by one each time.
        for (int i = 0; i < 11; ++i) safe[i] = path[i + 1];
        safe[11] = 0.0;
        remember(path[0]);
        advance(path[0], bank);
        return path[0];
    }
};
