// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A report as JSON, rounded to what the measurements can tell
// (docs/specs/core-analysis.md), and as a sentence or two.
#include <algorithm>
#include <sstream>

#include "measure.h"
#include "report_json.h"

namespace supple::analysis {

namespace {

json::Value tenth(double v) { return rounded(v, 1); }
json::Value milli(double v) { return rounded(v, 3); }
// Three significant digits, and no finer than `maxDecimals` places.
json::Value sig3(double v, int maxDecimals) {
    if (!std::isfinite(v)) return json::Value(nullptr);
    if (v == 0.0) return json::Value(0.0);
    const int decimals =
        std::min(maxDecimals, 2 - static_cast<int>(std::floor(std::log10(std::fabs(v)))));
    if (decimals >= 0) return rounded(v, decimals);
    const double scale = std::pow(10.0, -decimals);
    return json::Value(std::round(v / scale) * scale + 0.0);
}
json::Value hz(double v) { return sig3(v, 0); }  // minimum resolution 1 Hz
json::Value ms(double v) { return sig3(v, 6); }

json::Value statsJson(const Stats& s, bool full, json::Value (*fmt)(double)) {
    if (!full) return fmt(s.median);
    return json::Value::object({{"mean", fmt(s.mean)},
                                {"median", fmt(s.median)},
                                {"p10", fmt(s.p10)},
                                {"p90", fmt(s.p90)}});
}

std::string_view layoutName(Layout l) {
    switch (l) {
        case Layout::Mono:
            return "mono";
        case Layout::Stereo:
            return "stereo";
        case Layout::Surround50:
            return "5.0";
        case Layout::Surround51:
            return "5.1";
    }
    return "stereo";
}

json::Value series(const std::vector<double>& v, json::Value (*fmt)(double)) {
    json::Value a = json::Value::array();
    for (double x : decimate(v, 200)) a.push_back(fmt(x));
    return a;
}

json::Value loudnessJson(const LoudnessReport& l, Detail detail) {
    const bool full = detail == Detail::Full;
    auto v = json::Value::object({{"integrated_lufs", tenth(l.integrated)},
                                  {"lra_lu", tenth(l.lra)},
                                  {"max_momentary_lufs", tenth(l.maxMomentary)},
                                  {"max_short_term_lufs", tenth(l.maxShortTerm)},
                                  {"true_peak_dbtp", tenth(l.truePeak)},
                                  {"sample_peak_dbfs", tenth(l.samplePeak)},
                                  {"plr_lu", tenth(l.plr)}});
    if (full) {
        v["momentary_lufs"] = series(l.momentary, tenth);
        v["short_term_lufs"] = series(l.shortTerm, tenth);
    }
    return v;
}

json::Value spectralJson(const SpectralReport& sp, Detail detail, const StereoReport* stereo) {
    const bool standard = detail != Detail::Summary;
    const bool full = detail == Detail::Full;
    auto v = json::Value::object({{"centroid_hz", statsJson(sp.centroidHz, standard, hz)},
                                  {"rolloff_hz", statsJson(sp.rolloffHz, standard, hz)},
                                  {"flatness", statsJson(sp.flatness, standard, milli)},
                                  {"flux", statsJson(sp.flux, standard, milli)},
                                  {"tilt_db_per_oct", tenth(sp.tiltDbPerOct)}});
    json::Value bands = json::Value::object();
    for (int b = 0; b < kBandCount; ++b) {
        const Band& band = sp.bands[static_cast<std::size_t>(b)];
        if (!standard) {
            bands[bandName(b)] = tenth(band.levelDb);
        } else {
            auto bv = json::Value::object(
                {{"level_db", tenth(band.levelDb)}, {"share_pct", tenth(band.sharePct)}});
            if (stereo) bv["width"] = milli(stereo->bandWidth[static_cast<std::size_t>(b)]);
            bands[bandName(b)] = std::move(bv);
        }
    }
    v["bands"] = std::move(bands);
    if (standard) {
        json::Value ltas = json::Value::array();
        for (double x : sp.ltasDb) ltas.push_back(tenth(std::max(x, -120.0)));
        v["ltas_db"] = std::move(ltas);
    }
    if (full) v["centroid_track_hz"] = series(sp.centroidTrack, hz);
    return v;
}

json::Value harmonicJson(const HarmonicReport& h, Detail detail) {
    const bool full = detail == Detail::Full;
    auto v = json::Value::object({{"pitched", h.pitched}, {"voiced_pct", tenth(h.voicedPct)}});
    if (h.pitched) {
        v["f0_hz"] = hz(h.f0Hz);
        v["note"] = h.note;
        v["stability_cents"] = tenth(h.stabilityCents);
        json::Value harm = json::Value::array();
        const std::size_t count =
            full ? h.harmonicsDb.size() : std::min<std::size_t>(8, h.harmonicsDb.size());
        for (std::size_t k = 0; k < count; ++k) harm.push_back(tenth(h.harmonicsDb[k]));
        v["harmonics_db"] = std::move(harm);
        v["inharmonicity"] = milli(h.inharmonicity);
        v["hnr_db"] = tenth(h.hnrDb);
        if (full) v["f0_track_hz"] = series(h.f0Track, hz);
    }
    return v;
}

json::Value envelopeJson(const EnvelopeReport& e, Detail detail) {
    const bool full = detail == Detail::Full;
    auto v = json::Value::object(
        {{"attack_ms", ms(e.attackMs)},
         {"decay20_ms", e.decay20Ms ? ms(*e.decay20Ms) : json::Value(nullptr)}});
    if (e.releaseMs) {
        v["release_ms"] = ms(*e.releaseMs);
        if (e.releaseExtrapolated) v["release_extrapolated"] = true;
    }
    if (e.sustainDb) v["sustain_db"] = tenth(*e.sustainDb);
    v["crest_db"] = tenth(e.crestDb);
    v["onsets_per_s"] = tenth(e.onsetsPerSecond);
    if (full) {
        json::Value on = json::Value::array();
        for (double t : e.onsetTimes) on.push_back(milli(t));
        v["onset_times_s"] = std::move(on);
    }
    return v;
}

json::Value stereoJson(const StereoReport& s, Detail detail) {
    const bool standard = detail != Detail::Summary;
    auto v = json::Value::object({{"correlation", milli(s.correlation)},
                                  {"width", milli(s.width)},
                                  {"balance_db", tenth(s.balanceDb)},
                                  {"mono_loss_lu", tenth(s.monoLossLu)}});
    if (standard) {
        v["correlation_mean"] = milli(s.correlationMean);
        v["correlation_p5"] = milli(s.correlationP5);
    }
    return v;
}

}  // namespace

json::Value toJson(const Report& r, Detail detail) {
    auto out = json::Value::object({{"schema", "supple.analysis-report/1.0"}});
    auto src = json::Value::object({{"seconds", milli(r.seconds)},
                                    {"sample_rate", r.sampleRate},
                                    {"channels", r.channels},
                                    {"layout", layoutName(r.layout)}});
    out["source"] = std::move(src);
    if (r.loudness) out["loudness"] = loudnessJson(*r.loudness, detail);
    if (r.spectral)
        out["spectral"] = spectralJson(*r.spectral, detail, r.stereo ? &*r.stereo : nullptr);
    if (r.harmonic) out["harmonic"] = harmonicJson(*r.harmonic, detail);
    if (r.envelope) out["envelope"] = envelopeJson(*r.envelope, detail);
    if (r.stereo) out["stereo"] = stereoJson(*r.stereo, detail);
    return out;
}

std::string summarize(const Report& r) {
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(1);
    if (r.loudness && std::isfinite(r.loudness->integrated)) {
        o << r.loudness->integrated << " LUFS";
        if (std::isfinite(r.loudness->lra)) o << " (LRA " << r.loudness->lra << " LU)";
        o << ", true peak " << r.loudness->truePeak << " dBTP. ";
    } else if (r.loudness) {
        if (r.seconds < 0.4 && std::isfinite(r.loudness->samplePeak))
            o << "Too short to measure loudness. ";
        else
            o << "Silent. ";
    }
    if (r.harmonic) {
        if (r.harmonic->pitched) {
            o << "Pitched " << r.harmonic->note << " (";
            o.precision(0);
            o << r.harmonic->f0Hz << " Hz)";
            o.precision(1);
            if (r.harmonic->harmonicsDb.size() >= 3)
                o << ", 2nd/3rd harmonics " << r.harmonic->harmonicsDb[1] << "/"
                  << r.harmonic->harmonicsDb[2] << " dB";
            if (r.harmonic->inharmonicity > 0.01) o << ", inharmonic";
            o << ". ";
        } else {
            o << "Unpitched. ";
        }
    }
    if (r.spectral && std::isfinite(r.spectral->centroidHz.median)) {
        int loudest = 0;
        for (int b = 1; b < kBandCount; ++b)
            if (r.spectral->bands[static_cast<std::size_t>(b)].levelDb >
                r.spectral->bands[static_cast<std::size_t>(loudest)].levelDb)
                loudest = b;
        o.precision(0);
        o << "Centroid " << r.spectral->centroidHz.median << " Hz";
        o.precision(1);
        o << ", tilt " << r.spectral->tiltDbPerOct << " dB/oct, most energy in "
          << bandName(loudest) << ". ";
    }
    if (r.envelope) {
        o.precision(0);
        o << "Attack " << r.envelope->attackMs << " ms";
        if (r.envelope->decay20Ms) o << ", -20 dB after " << *r.envelope->decay20Ms << " ms";
        o << ". ";
    }
    if (r.stereo) {
        o.precision(2);
        o << "Width " << r.stereo->width << ", correlation " << r.stereo->correlation << ".";
    }
    std::string s = o.str();
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

}  // namespace supple::analysis
