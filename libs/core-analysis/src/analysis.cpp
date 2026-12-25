// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/analysis/analysis.h"

#include "measure.h"

namespace supple::analysis {

namespace {
Status validate(const Options& o, double rate) {
    if (o.noteOffSeconds && (!std::isfinite(*o.noteOffSeconds) || *o.noteOffSeconds < 0))
        return Error("analysis.note_off", "note-off must be finite and nonnegative",
                     "/noteOffSeconds", "give the note-off time in seconds");
    if (o.f0RangeHz) {
        const auto [lo, hi] = *o.f0RangeHz;
        const double minHz = rate / (std::lround(4096.0 * rate / 48000.0) / 2.0);
        if (!std::isfinite(lo) || !std::isfinite(hi) || lo < minHz || hi <= lo || hi > rate / 2.0)
            return Error("analysis.f0_range", "invalid pitch frequency range", "/f0RangeHz",
                         "use finite ascending frequencies within the YIN window and Nyquist");
    }
    return {};
}
}  // namespace

Result<Report> analyze(FrameSource& given, std::optional<Layout> givenLayout, const Options& o) {
    if (!givenLayout) givenLayout = layoutOf(given.channels());
    if (auto shape = validate(given, givenLayout); !shape) return std::move(shape).error();
    const Layout layout = *givenLayout;
    const double rate = given.sampleRate();
    if (auto options = validate(o, rate); !options) return std::move(options).error();
    FiniteSource source(given);
    Report r;
    r.seconds = source.seconds();
    r.sampleRate = rate;
    r.channels = static_cast<int>(source.channels());
    r.layout = layout;
    // Before anything is measured every sample has been looked at once.
    if (o.loudness) {
        auto loudness = loudnessOf(source, layout);
        if (!loudness) return std::move(loudness).error();
        r.loudness = std::move(*loudness);
    } else if (auto read =
                   forEachRun(source, [](float* const*, std::size_t) { return okStatus(); });
               !read) {
        return std::move(read).error();
    }
    const bool stereo = o.stereo && layout == Layout::Stereo;
    Samples mono(source, downmix(layout));
    if (o.harmonic)
        r.harmonic =
            harmonicOf(mono, rate, o.f0RangeHz.value_or(std::pair{30.0, 4000.0}), o.pitchFrames);
    if (o.envelope) r.envelope = envelopeOf(mono, rate, o.noteOffSeconds);
    if (o.spectral || stereo) {
        Stft st(rate);
        std::vector<double> mid(stereo ? st.power.size() : 0);
        if (o.spectral)
            r.spectral = spectralOf(st, mono, mid);
        else
            st.accumulate(mono, mid);
        if (stereo && mono.status()) {
            auto image = stereoOf(source, o.monoLoss, r.loudness ? &*r.loudness : nullptr, st, mid);
            if (!image) return std::move(image).error();
            r.stereo = std::move(*image);
        }
    }
    if (!mono.status()) return mono.status().error();
    return r;
}

Result<Report> analyze(const Signal& s, const Options& o) {
    if (auto held = validate(s); !held) return std::move(held).error();
    SignalSource source(s);
    return analyze(source, s.layout, o);
}

}  // namespace supple::analysis
