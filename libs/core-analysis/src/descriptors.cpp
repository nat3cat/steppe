// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "descriptors.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace supple::analysis {

namespace {

constexpr double kNone = std::numeric_limits<double>::quiet_NaN();
using Change = Descriptor::Change;

// A number of one of the report's sections: get(section), where there is one.
template <class Section, class Get>
auto of(std::optional<Section> Report::* section, Get get) {
    return [=](const Report& r) -> double { return r.*section ? get(*(r.*section)) : kNone; };
}
double orNone(const std::optional<double>& v) { return v.value_or(kNone); }

std::vector<Descriptor> make() {
    std::vector<Descriptor> all;
    const auto loudness = [&](const char* key, std::string_view unit, double threshold,
                              double LoudnessReport::* v) {
        all.push_back({"loudness." + std::string(key), unit, Change::Absolute, threshold,
                       of(&Report::loudness, [=](const auto& l) { return l.*v; })});
    };
    loudness("integrated_lufs", "LUFS", 1.0, &LoudnessReport::integrated);
    loudness("lra_lu", "LU", 1.0, &LoudnessReport::lra);
    loudness("max_momentary_lufs", "LUFS", 1.0, &LoudnessReport::maxMomentary);
    loudness("max_short_term_lufs", "LUFS", 1.0, &LoudnessReport::maxShortTerm);
    loudness("true_peak_dbtp", "dBTP", 0.5, &LoudnessReport::truePeak);
    loudness("sample_peak_dbfs", "dBFS", 0.5, &LoudnessReport::samplePeak);
    loudness("plr_lu", "LU", 1.0, &LoudnessReport::plr);

    const auto statistics = [&](const char* key, std::string_view unit, Change change,
                                double threshold, Stats SpectralReport::* of4) {
        for (const auto& [name, v] : {std::pair{"mean", &Stats::mean},
                                      {"median", &Stats::median},
                                      {"p10", &Stats::p10},
                                      {"p90", &Stats::p90}})
            all.push_back({"spectral." + std::string(key) + "." + name, unit, change, threshold,
                           of(&Report::spectral, [=](const auto& s) { return (s.*of4).*v; })});
    };
    statistics("centroid_hz", "Hz", Change::Relative, 0.10, &SpectralReport::centroidHz);
    statistics("rolloff_hz", "Hz", Change::Relative, 0.10, &SpectralReport::rolloffHz);
    statistics("flatness", "", Change::Absolute, 0.05, &SpectralReport::flatness);
    statistics("flux", "", Change::None, 1.0, &SpectralReport::flux);
    all.push_back({"spectral.tilt_db_per_oct", "dB/oct", Change::Absolute, 1.0,
                   of(&Report::spectral, [](const auto& s) { return s.tiltDbPerOct; })});
    for (std::size_t b = 0; b < kBandCount; ++b) {
        const std::string name(bandName(static_cast<int>(b)));
        all.push_back({"spectral.bands." + name + ".level_db", "dB", Change::Absolute, 1.5,
                       of(&Report::spectral, [=](const auto& s) { return s.bands[b].levelDb; })});
        all.push_back({"spectral.bands." + name + ".share_pct", "%", Change::None, 1.0,
                       of(&Report::spectral, [=](const auto& s) { return s.bands[b].sharePct; })});
        all.push_back({"stereo.bands." + name + ".width", "", Change::Absolute, 0.05,
                       of(&Report::stereo, [=](const auto& s) { return s.bandWidth[b]; })});
    }

    all.push_back({"harmonic.voiced_pct", "%", Change::None, 1.0,
                   of(&Report::harmonic, [](const auto& h) { return h.voicedPct; })});
    const auto pitched = [&](const char* key, std::string_view unit, Change change,
                             double threshold, double HarmonicReport::* v) {
        all.push_back(
            {"harmonic." + std::string(key), unit, change, threshold,
             of(&Report::harmonic, [=](const auto& h) { return h.pitched ? h.*v : kNone; })});
    };
    pitched("f0_hz", "Hz", Change::Cents, 10.0, &HarmonicReport::f0Hz);
    pitched("stability_cents", "ct", Change::None, 1.0, &HarmonicReport::stabilityCents);
    pitched("inharmonicity", "", Change::None, 1.0, &HarmonicReport::inharmonicity);
    pitched("hnr_db", "dB", Change::None, 1.0, &HarmonicReport::hnrDb);
    // The first is 0 dB by definition. Past the eighth, which the summary ends
    // with, they are too weak for a change to lead the list.
    for (std::size_t k = 2; k <= 16; ++k)
        all.push_back({"harmonic.harmonics_db." + std::to_string(k), "dB",
                       k <= 8 ? Change::Absolute : Change::None, 3.0,
                       of(&Report::harmonic, [=](const auto& h) {
                           return h.pitched && k <= h.harmonicsDb.size() ? h.harmonicsDb[k - 1]
                                                                         : kNone;
                       })});

    all.push_back({"envelope.attack_ms", "ms", Change::Relative, 0.20,
                   of(&Report::envelope, [](const auto& e) { return e.attackMs; })});
    all.push_back({"envelope.decay20_ms", "ms", Change::Relative, 0.20,
                   of(&Report::envelope, [](const auto& e) { return orNone(e.decay20Ms); })});
    all.push_back({"envelope.release_ms", "ms", Change::Relative, 0.20,
                   of(&Report::envelope, [](const auto& e) { return orNone(e.releaseMs); })});
    all.push_back({"envelope.sustain_db", "dB", Change::None, 1.0,
                   of(&Report::envelope, [](const auto& e) { return orNone(e.sustainDb); })});
    all.push_back({"envelope.crest_db", "dB", Change::None, 1.0,
                   of(&Report::envelope, [](const auto& e) { return e.crestDb; })});
    all.push_back({"envelope.onsets_per_s", "/s", Change::None, 1.0,
                   of(&Report::envelope, [](const auto& e) { return e.onsetsPerSecond; })});

    const auto stereo = [&](const char* key, std::string_view unit, Change change, double threshold,
                            double StereoReport::* v) {
        all.push_back({"stereo." + std::string(key), unit, change, threshold,
                       of(&Report::stereo, [=](const auto& s) { return s.*v; })});
    };
    stereo("correlation", "", Change::Absolute, 0.1, &StereoReport::correlation);
    stereo("correlation_mean", "", Change::Absolute, 0.1, &StereoReport::correlationMean);
    stereo("correlation_p5", "", Change::Absolute, 0.1, &StereoReport::correlationP5);
    stereo("width", "", Change::Absolute, 0.05, &StereoReport::width);
    stereo("balance_db", "dB", Change::None, 1.0, &StereoReport::balanceDb);
    stereo("mono_loss_lu", "LU", Change::None, 1.0, &StereoReport::monoLossLu);
    std::ranges::sort(all, {}, &Descriptor::key);
    return all;
}

}  // namespace

const std::vector<Descriptor>& descriptors() {
    static const std::vector<Descriptor> all = make();
    return all;
}

const Descriptor* findDescriptor(std::string_view key) {
    const auto& all = descriptors();
    const auto at = std::ranges::lower_bound(all, key, {}, &Descriptor::key);
    return at != all.end() && at->key == key ? &*at : nullptr;
}

double Descriptor::score(double a, double b) const {
    const double moved = std::fabs(b - a);
    switch (change) {
        case Change::Absolute:
            return moved / threshold;
        case Change::Relative:
            return a != 0.0 ? moved / std::fabs(a) / threshold : (moved > 0.0 ? 1.0 : 0.0);
        case Change::Cents:
            return a > 0.0 && b > 0.0 ? std::fabs(1200.0 * std::log2(b / a)) / threshold : 0.0;
        case Change::None:
            break;
    }
    return 0.0;
}

std::map<std::string, double> flatten(const Report& r) {
    std::map<std::string, double> values;
    for (const Descriptor& d : descriptors())
        if (const double v = d.value(r); std::isfinite(v))
            values.emplace_hint(values.end(), d.key, v);
    return values;
}

}  // namespace supple::analysis
