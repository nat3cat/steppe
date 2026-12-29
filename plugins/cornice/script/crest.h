// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include "bloom.h"
#include "edge.h"
#include "harmonic.h"
#include "reserve.h"
#include "shelter.h"

// The colour filter drains first, then one sample of band-edge
// smoothing and the last eleven points in the reconstruction guard.
constexpr int bloomTail = 32;
constexpr int crestTail = bloomTail + 1 + 11;

struct Forecast {
    double last = 0.0, previous = 0.0;
    double energy = 0.0, product = 0.0, error = 0.0, coefficient = 0.0;
    double miss = 1.0;

    // A sinusoid obeys x[n] + x[n-2] = 2 cos(w) x[n-1]. Fit its coefficient
    // locally. Errors shorten the prediction on attacks and noise.
    double push(double x) {
        const double adjacent = x + previous;
        const double residual = adjacent - coefficient * last;
        error = 0.75 * error + residual * residual;
        if (error < 1e-40) error = 0.0;
        energy = 0.75 * energy + last * last;
        product = 0.75 * product + last * adjacent;
        coefficient = clamp(product / (energy + 1e-20), -2.0, 2.0);
        previous = last;
        last = x;
        // Compare the short fit with a longer one so a change of note
        // can be caught even after a long steady run.
        const double trust = energy / (energy + error + 1e-15);
        miss += (1.0 - trust - miss) / 16.0;
        if (miss < 1e-18) miss = 0.0;
        return trust;
    }

    void blend(Array<double, 12>& proposal, double trust, const Harmonic& tone,
               double toneScale) const {
        // The point after the one being emitted is known. Only the
        // following ten points have to be extrapolated.
        const double damping = 0.85 + 0.15 * trust;
        double l = previous, r = last;
        // Tapering the far end avoids generating a crest at the cut.
        Taper taper;
        for (int j = 1; j < 12; ++j) {
            const double harmonic = tone.project(r) * toneScale * taper.weight[j - 1];
            proposal[j] += tone.mix * (harmonic - proposal[j]);
            const double next = (coefficient * r - l) * damping;
            l = r;
            r = next;
        }
    }
};

constexpr double quietPeak = 0.37;
constexpr double bendLimit = 0.995;
constexpr int atRest = 1024;

// Bound every reconstruction of the audio already sent followed by the
// guard's cosine fade. Each row is a weighted pair of adjacent samples
// plus a sum of second differences. The processor test derives the pair
// and verifies both geometric envelopes for all positions of the cut.
struct Curvature {
    static constexpr int lastPair = 24;
    static constexpr double decay = 0.75;
    static constexpr double pair = 1.00136;
    static constexpr double older = 0.0948;
    static constexpr double newer = 0.1408;
    static constexpr double limit = 0.99999;

    double slope = 0.0, history = 0.0, available = 1.0;
    int wait = 0;

    bool accept(double x, double last) {
        const double step = x - last;
        const double change = abs(step - slope);
        slope = step;
        history = decay * history + older * change;
        // For the newest pair the older differences are already known.
        // For all earlier pairs one more difference has just arrived.
        // After spending it the remaining weights shrink by one power.
        const double now = limit - pair * max(abs(x), abs(last)) - history;
        const double prior = (available - newer * change - 1e-12) * (1.0 / decay);
        available = min(now, prior);
        if (available < 0.0) {
            // The general check covers the forgotten pairs until
            // every filter has moved its centre past them.
            available = 1.0;
            wait = lastPair;
            return false;
        }
        // The fade can put the centre just beyond the newest sample.
        // The first difference pays for extrapolation only at that cut.
        const bool fits = wait == 0 && now >= older * abs(step);
        wait = max(0, wait - 1);
        return fits;
    }
};

struct Crest {
    Curvature curvature;
    Bloom bloom;
    Forecast forecast;
    Harmonic tone;
    Reserve reserve;
    BandEdge edge;
    Shelter guard;
    double last = 0.0, recovery = 0.0, turn = 0.0, recentCrest = 0.0;
    int quietHold = 0, silent = atRest;

    // A sudden cut or change of pitch after a predictable loud stretch
    // can lift a peak several samples back on a longer reconstruction.
    // Let the old continuation finish the turn. An isolated hit from
    // silence must still pass immediately.
    double follow(double x, double cap) {
        // An onset close to Nyquist can lift a previous crest even
        // across a short quiet gap.
        recentCrest = abs(last) > 0.91 ? 1.7 : max(0.0, recentCrest - 0.018);
        const double prior = forecast.energy;
        const double miss = forecast.miss;
        const double trust = forecast.push(x);
        turn = max(0.0, turn - 0.05);
        // A slight error can mark the start of a new note on a pure
        // tone. On a mix, allow for the normal variation of the fit.
        if (miss >= 0.035 || reserve.fraction >= 0.12) return trust;
        const double surprise = 1.0 - trust - miss - 0.005 - min(0.075, 5.0 * miss);
        if (surprise > 0.0) {
            const double energy = max(recentCrest, prior / (cap * cap));
            if (energy <= 0.62) return trust;
            const double level = min(1.0, 2.0 * (energy - 0.62));
            const double regular = min(1.0, (0.035 - miss) / 0.025);
            const double tight = min(1.0, (0.12 - reserve.fraction) / 0.03);
            turn = max(turn, level * regular * min(1.0, 5.0 * sqrt(surprise)) * tight);
        }
        return trust;
    }

    double protect(double sample, const Petal& arc, double trust, double top, double toneScale,
                   const ShelterBank& bank) {
        // Keep the old cycle intact until the new sample is accepted.
        // If the fit breaks, the guard still needs its safe continuation.
        const bool regular = tone.mix == 1.0 && turn == 0.0 && silent == 0;
        Cycle next = guard.cycle;
        if (regular && next.admit(forecast.previous * tone.inverse, sample, forecast.coefficient,
                                  tone, tone.peak * toneScale)) {
            guard.defer(sample, false);
            guard.cycle = next;
            return sample;
        }
        const double y = propose(sample, arc, trust, top, toneScale, bank);
        if (regular && y == sample)
            guard.cycle = next;
        else
            guard.cycle.span = 0;
        return y;
    }

    double propose(double sample, const Petal& arc, double trust, double top, double toneScale,
                   const ShelterBank& bank) {
        const double carry =
            turn * (1.0 - 0.065 * min(1.0, 3.0 * abs(forecast.previous) / arc.cap));
        const double amount = max(carry, guard.approach(sample, bank));
        if (amount == 0.0) {
            guard.accept(sample, bank);
            return sample;
        }
        Array<double, 12> proposal;
        proposal[0] = sample;
        if (silent < bloomTail + 2) {
            if (tone.mix < 1.0) {
                // Use the neighbour we actually have, at the current
                // slope. Repeating its sign changes through a static
                // saturator would overstate the high harmonics of a mix.
                const double scale = edge.forecastScale(forecast.coefficient) * top;
                const double point = arc.project(forecast.last * bloom.scale) * scale / arc.cap;
                double next = point + 0.65 * (sample - point);
                for (int i = 1; i < 12; ++i) {
                    proposal[i] = next;
                    next *= 1.0 - i * 0.05;
                }
            }
            // Change the whole continuation gradually as a pitch becomes
            // recognisable. A jump here can lift a peak already emitted.
            if (tone.mix > 0.0) forecast.blend(proposal, trust, tone, toneScale);
            if (turn > 0.0) {
                double tail = sample;
                for (int i = 1; i < 12; ++i) {
                    tail *= 1.0 - i * 0.045;
                    proposal[i] += 0.91 * turn * (tail - proposal[i]);
                }
            }
            if (amount < 1.0)
                for (int i = 1; i < 12; ++i) proposal[i] *= amount;
        }
        return guard.protect(proposal, silent >= bloomTail + 2, carry, bank);
    }

    // Refit the last part of the bend into a smaller interval as
    // the reconstruction needs more room. Retain the tangent at the joint.
    double lower(double x, double cap, double reduced, double joint) const {
        if (abs(x) <= joint) return x;
        const double z = abs(x) - joint;
        const double h = reduced - joint;
        const double t = z / (cap - joint);
        return sign(x) * (joint + h * (z / sqrt(z * z + h * h * (1.0 - t * t))));
    }

    double process(double right, const Petal& arc, const ShelterBank& bank) {
        const double x = forecast.last;
        const double left = forecast.previous;
        if (x == 0.0) {
            if (silent == atRest) {
                forecast.last = right;
                return 0.0;
            }
            if (++silent == atRest) {
                Forecast emptyForecast;
                Reserve emptyReserve;
                BandEdge emptyEdge;
                Curvature emptyBound;
                curvature = emptyBound;
                Bloom emptyBloom;
                emptyBloom.rates = bloom.rates;
                bloom = emptyBloom;
                forecast = emptyForecast;
                forecast.last = right;
                reserve = emptyReserve;
                edge = emptyEdge;
                return 0.0;
            }
        } else {
            silent = 0;
        }
        const double cap = arc.cap;
        const double inverse = 1.0 / cap;
        const double trust = follow(right, cap);
        double bend = bloom.process(left, x, right, cap, arc.joint);
        if (silent > 1) {
            const double f = min(1.0, (silent - 1.0) / bloomTail);
            bend *= 1.0 - f * f * (3.0 - 2.0 * f);
        }
        tone.mix = 0.0;
        // On the attack a new pitch can already be clear in the short
        // fit while the longer one still remembers the preceding silence.
        const double miss = min(forecast.miss, 0.3 * (1.0 - trust));
        if (forecast.coefficient < Harmonic::maxCoefficient && miss < Harmonic::maxMiss)
            tone.fit(x, left, right, forecast.coefficient, miss, arc);
        const double energy = forecast.energy / (cap * cap);
        double shape = bend, projection = bend;
        if (tone.mix > 0.0) {
            projection = tone.project(x);
            shape += tone.mix * (projection - shape);
        }
        const double ratio = arc.joint * inverse;
        const double margin = reserve.room(shape * inverse, energy, trust, forecast.coefficient,
                                           tone.mix, forecast.miss, ratio);
        const double limit = cap * (1.0 - margin);
        // Until the pitch is resolved, a hot, fast attack needs space
        // for a reversal. Otherwise the guard can end up steering the
        // waveform for several cycles. The fitted tone has its own limit.
        double room = 0.0;
        if (forecast.coefficient < 1.45) {
            const double speed = min(1.0, (1.45 - forecast.coefficient) * (1.0 / 0.82));
            // Require energy here as well as in the fit. An isolated impulse
            // must not push the following quiet treble into the bend.
            const double local = (left * left + x * x + right * right) * inverse * inverse;
            const double level = clamp((min(energy, local) - 0.52) * 3.0, 0.0, 1.0);
            // A stable, subthreshold note might never need the harmonic
            // curve. Restore the full diagonal once the fit is reliable.
            const double unresolved = clamp((forecast.miss - 1e-6) * 100.0, 0.0, 1.0);
            room = 0.45 * speed * level * unresolved;
        }
        const double top = bendLimit * (1.0 - max(max(reserve.inset, recovery), room));
        double scale = 1.0, point = arc.project(x), shaped = bend;
        if (tone.mix < 1.0) {
            const double joint = min(arc.joint, limit * top * (0.45 + 0.55 * ratio));
            shaped = lower(bend, cap, limit * top, joint);
        }
        if (tone.mix > 0.0) {
            scale = tone.scale(limit, recovery);
            const double source = projection * scale;
            point += tone.mix * (source - point);
            shaped += tone.mix * (source - shaped);
        }
        // Even the last small bend above can generate a partial right
        // at Nyquist. Listen for alternation after both bends.
        const double unit = shaped * inverse;
        const double previous = edge.previous;
        const double filtered = edge.shape(point * inverse, unit, turn, forecast.coefficient,
                                           reserve.distant, tone.mix);
        const bool draining = silent >= bloomTail + 2;
        const double high = edge.afterCrest(filtered, tone.mix, margin, reserve.distant, draining);
        if (high != unit) shaped = high * cap;
        // Ease a sharp reversal towards the last requested and delivered
        // samples. Stop feeding back before the continuation starts to drain.
        const double target = high / (1.0 - margin);
        const double lean = draining ? 0.0 : 0.35 * turn;
        const double sample =
            lean > 0.0 ? target + lean * (0.5 * (last + previous) - target) : target;
        double y = sample;
        const Curvature before = curvature;
        if (curvature.accept(sample, last)) {
            guard.defer(sample, true);
        } else if (quietHold == 0 && abs(sample) <= quietPeak) {
            // Even the sum of absolute taps fits, so silence can follow.
            guard.defer(sample, false);
        } else {
            y = protect(sample, arc, trust, top, edge.scale * scale / limit, bank);
            if (y != sample) {
                curvature = before;
                curvature.accept(y, last);
            }
        }
        // A change of phase can strand a tone against its previous
        // continuation. Give the fitted crest space to settle again.
        const double change = max(0.0, abs(y - sample) - 0.025);
        recovery = max(recovery - 0.008, min(0.36, 1.3 * change));
        edge.hear(y * (1.0 - margin));
        reserve.hear(y * (1.0 - margin));
        quietHold = abs(y) > quietPeak ? 50 : max(0, quietHold - 1);
        last = y;
        return y == sample && lean == 0.0 ? shaped : y * limit;
    }
};
