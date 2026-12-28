// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include "edge.h"
#include "facet.h"
#include "harmonic.h"
#include "reserve.h"
#include "shelter.h"

// Two overlapping chords and the pair at the band edge can sound after
// the input ends. Then the continuation loses one point per frame.
constexpr int liveTail = 2 + 1 + 11;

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
        // A few predictable points suffice for a provisional continuation.
        // Wait for a longer run before changing the curve itself.
        const double trust = energy / (energy + error + 1e-15);
        miss += (1.0 - trust - miss) / 16.0;
        if (miss < 1e-18) miss = 0.0;
        return trust;
    }

    void fill(Array<double, 12>& proposal, const Shoulder& arc, double trust, double scale,
              double depth, const Harmonic& tone, double toneScale) const {
        const double damping = 0.85 + 0.15 * trust;
        const double decay = 0.9 + 0.1 * trust;
        // Approximate the phase of the integrated bend with the centre of
        // mass of three projected points. Only the current point (slot 0)
        // can reach the output, and it uses the full chord integrals.
        double l = previous, r = last;
        double a = tone.mix < 1.0 ? arc.project(l) : 0.0;
        double b = tone.mix < 1.0 ? arc.project(r) : 0.0;
        double weight = scale / arc.cap;
        // Taper the end to silence to keep a sudden stop from creating
        // an artificial crest at the far end of the proposal.
        const Array<double, 12> fade = {1.0,  1.0,        1.0,        1.0,  0.96984631, 0.88302222,
                                        0.75, 0.58682409, 0.41317591, 0.25, 0.11697778, 0.03015369};
        // Close to Nyquist a small phase error in the average can put
        // the forecast on the wrong side of zero. Follow the polarity
        // of the actual proposal there with a short alternating decay.
        const double mix = (1.0 - tone.mix) * clamp(8.0 * (-coefficient - 1.4), 0.0, 1.0);
        double alternate = proposal[0];
        if (mix == 1.0) {
            for (int j = 1; j < 12; ++j) {
                alternate *= 0.425 * coefficient;
                proposal[j] = alternate * fade[j];
            }
            return;
        }
        for (int j = 1; j < 12; ++j) {
            const double next = (coefficient * r - l) * damping;
            double value = 0.0;
            if (tone.mix < 1.0) {
                const double point = arc.project(next);
                const double average = 0.1825 * a + 0.57 * b + 0.2475 * point;
                weight *= decay;
                value = (point + depth * (average - point)) * weight;
                a = b;
                b = point;
            }
            if (tone.mix > 0.0) value += tone.mix * (tone.project(next) * toneScale - value);
            proposal[j] = value * fade[j];
            if (mix > 0.0) {
                alternate *= 0.425 * coefficient;
                proposal[j] += mix * (alternate * fade[j] - proposal[j]);
            }
            l = r;
            r = next;
        }
    }
};

constexpr double quietPeak = 0.37;
constexpr double lightPeak = 0.59, lightStep = 0.49;
constexpr double gentlePeak = 0.78, gentleStep = 0.20;
constexpr double smoothPeak = 0.998, smoothStep = 0.265;
constexpr double bendLimit = 0.995;
constexpr int atRest = 1024;

struct Live {
    Facet facet;
    Forecast forecast;
    Harmonic tone;
    Reserve reserve;
    BandEdge edge;
    Shelter guard;
    double last = 0.0, recovery = 0.0, turn = 0.0;
    int quietHold = 0, gentleHold = 0, lightHold = 0, smoothHold = 0, silent = atRest;

    // A negative tap can be paired with a neighbouring positive tap.
    // Bound that pair by the change between samples, and the residual by
    // the largest sample. Each pair of limits below covers every prefix
    // of every protected filter, even followed immediately by silence.
    bool clear(double sample) const {
        const double level = abs(sample), step = abs(sample - last);
        return (quietHold == 0 && level <= quietPeak) ||
               (lightHold == 0 && level <= lightPeak && step <= lightStep) ||
               (gentleHold == 0 && level <= gentlePeak && step <= gentleStep);
    }

    // A sustained crest can be close to the ceiling if the steps shrink
    // with the remaining space. Then the slack grows by at most 1 + smoothStep
    // per sample in either direction, and a cosine fade fits after it.
    bool smooth(double sample) const {
        return abs(sample - last) <= smoothStep * (smoothPeak - max(abs(last), abs(sample)));
    }

    void remember(double sample) {
        const double level = abs(sample), step = abs(sample - last);
        quietHold = level > quietPeak ? 50 : max(0, quietHold - 1);
        lightHold = level > lightPeak || step > lightStep ? 50 : max(0, lightHold - 1);
        gentleHold = level > gentlePeak || step > gentleStep ? 50 : max(0, gentleHold - 1);
        smoothHold = smooth(sample) ? max(0, smoothHold - 1) : 48;
        last = sample;
    }

    // A sudden cut or change of pitch after a predictable loud stretch
    // can lift a peak several samples back on a longer reconstruction.
    // Let the old continuation finish the turn. An isolated hit from
    // silence must still pass immediately.
    double follow(double x, double cap) {
        const double energy = forecast.energy / (cap * cap);
        const double miss = forecast.miss;
        const double trust = forecast.push(x);
        turn = max(0.0, turn - 0.05);
        // A slight error can mark the start of a new note on a pure
        // tone. On a mix, allow for the normal variation of the fit.
        const double surprise = 1.0 - trust - miss - 0.005 - min(0.075, 5.0 * miss);
        if (surprise > 0.0 && miss < 0.035 && energy > 0.62 && reserve.fraction < 0.12) {
            const double level = min(1.0, 2.0 * (energy - 0.62));
            const double regular = min(1.0, (0.035 - miss) / 0.025);
            const double tight = min(1.0, (0.12 - reserve.fraction) / 0.03);
            turn = max(turn, level * regular * min(1.0, 5.0 * sqrt(surprise)) * tight);
        }
        return trust;
    }

    double protect(double sample, const Shoulder& arc, double trust, double top, double toneScale,
                   const ShelterBank& bank) {
        const double carry =
            turn * (0.75 + 0.25 * max(0.0, 1.0 - 3.0 * abs(forecast.last) / arc.cap));
        const double amount = max(carry, guard.approach(sample, bank));
        if (amount == 0.0) {
            guard.accept(sample, bank);
            return sample;
        }
        Array<double, 12> proposal;
        proposal[0] = sample;
        if (silent < 4) {
            const double scale = edge.forecastScale(forecast.coefficient) * top;
            forecast.fill(proposal, arc, trust, scale, facet.integration, tone, toneScale);
            if (amount < 1.0)
                for (int i = 1; i < 12; ++i) proposal[i] *= amount;
        }
        return guard.protect(proposal, silent >= 4, carry, bank);
    }

    double process(double x, const Shoulder& arc, const Shoulder& selected,
                   const ShelterBank& bank) {
        // By this point the chord history, the release at the band edge
        // and all 48 emitted samples are clear. Retire the decaying sums,
        // including any left over from an extreme floating-point input.
        if (x == 0.0) {
            if (silent == atRest) return 0.0;
            if (++silent == atRest) {
                Forecast emptyForecast;
                Reserve emptyReserve;
                BandEdge emptyEdge;
                forecast = emptyForecast;
                reserve = emptyReserve;
                edge = emptyEdge;
                return 0.0;
            }
        } else {
            silent = 0;
        }
        const double trust = follow(x, arc.cap);
        const double cap = min(arc.cap, selected.cap);
        const double bend = selected.lower(facet.shape(x, arc), arc.cap);
        // Keep the fit out of the ordinary path. Only a sustained run of
        // predictable samples can use it, even away from the band edges.
        tone.mix = 0.0;
        if (forecast.miss < Harmonic::maxMiss)
            tone.fit(x, forecast.previous, forecast.coefficient, forecast.miss, arc);
        const double energy = forecast.energy / (arc.cap * arc.cap);
        double shape = bend, projection = bend;
        if (tone.mix > 0.0) {
            projection = tone.project(x);
            shape += tone.mix * (projection - shape);
        }
        const double margin =
            reserve.room(shape / cap, energy, trust, forecast.coefficient, tone.mix, forecast.miss);

        // The solver works in units of the remaining headroom. Feed the
        // bend into that range tangentially, leaving the diagonal intact.
        // Keep a little space above the bend for a smooth continuation.
        const double limit = cap * (1.0 - margin);
        const double top = bendLimit * (1.0 - max(reserve.inset, recovery));
        double scale = 1.0, point = facet.projected, shaped = bend;
        if (tone.mix > 0.0) {
            scale = tone.scale(limit, recovery);
            const double source = projection * scale;
            point += tone.mix * (source - point);
            shaped += tone.mix * (source - shaped);
        }
        if (tone.mix < 1.0) {
            const double ratio = arc.joint / arc.cap;
            Shoulder local;
            local.cap = limit * top;
            // Keep the chosen joint unless the remaining shoulder would
            // be narrower than 55% of its original relative width.
            local.joint = min(cap * ratio, local.cap * (0.45 + 0.55 * ratio));
            const double lowered = local.lower(shaped, cap);
            shaped = lowered + tone.mix * (shaped - lowered);
        }
        // Even the last small bend above can generate a partial right
        // at Nyquist. Listen for alternation after both bends.
        const double unit = shaped / cap;
        const double previous = edge.previous;
        const double high = edge.shape(point / arc.cap, unit, turn, forecast.coefficient);
        if (high != unit) shaped = high * cap;
        // Ease a sharp reversal towards the last requested and delivered
        // samples. Stop feeding back before the continuation starts to drain.
        const double target = shaped / limit;
        const double lean = silent >= 3 ? 0.0 : 0.35 * turn;
        const double sample = target + lean * (0.5 * (last + previous) - target);
        double y = sample;
        if (clear(sample))
            guard.defer(sample, false);
        else if (smoothHold == 0 && smooth(sample))
            guard.defer(sample, true);
        else
            y = protect(sample, arc, trust, top, edge.scale * scale / limit, bank);
        // A change of phase can strand a tone against its previous
        // continuation. Give the fitted crest space to settle again.
        const double change = max(0.0, abs(y - sample) - 0.025);
        recovery = max(recovery - 0.008, min(0.19, 0.72 * change));
        edge.hear(y * (1.0 - margin));
        remember(y);
        return y == sample && lean == 0.0 ? shaped : y * limit;
    }
};
