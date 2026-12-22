// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/analysis/analysis.h"

#include "measure.h"

namespace supple::analysis {

Result<Report> analyze(const Signal& s, const Options& o) {
    if (auto checked = validate(s); !checked) return std::move(checked).error();
    if (o.noteOffSeconds && (!std::isfinite(*o.noteOffSeconds) || *o.noteOffSeconds < 0))
        return Error("analysis.note_off", "note-off must be finite and nonnegative",
                     "/noteOffSeconds", "give the note-off time in seconds");
    if (o.f0RangeHz) {
        const auto [lo, hi] = *o.f0RangeHz;
        const double minHz = s.sampleRate / (std::lround(4096.0 * s.sampleRate / 48000.0) / 2.0);
        if (!std::isfinite(lo) || !std::isfinite(hi) || lo < minHz || hi <= lo ||
            hi > s.sampleRate / 2.0)
            return Error("analysis.f0_range", "invalid pitch frequency range", "/f0RangeHz",
                         "use finite ascending frequencies within the YIN window and Nyquist");
    }
    Report r;
    r.seconds = static_cast<double>(s.frames) / s.sampleRate;
    r.sampleRate = s.sampleRate;
    r.channels = static_cast<int>(s.channels.size());
    r.layout = s.layout;
    if (o.loudness) r.loudness = loudnessOf(s);
    const bool stereo = o.stereo && s.layout == Layout::Stereo;
    if (!o.spectral && !stereo && !o.harmonic && !o.envelope) return r;
    auto mono = downmix(s);
    if (o.harmonic)
        r.harmonic = harmonicOf(mono, s.sampleRate, o.f0RangeHz.value_or(std::pair{30.0, 4000.0}),
                                o.pitchFrames);
    if (o.envelope) r.envelope = envelopeOf(mono, s.sampleRate, o.noteOffSeconds);
    if (o.spectral || stereo) {
        Stft st(s.sampleRate);
        std::vector<double> mid(stereo ? st.power.size() : 0);
        if (o.spectral)
            r.spectral = spectralOf(st, mono, mid);
        else
            st.accumulate(mono, mid);
        if (stereo)
            r.stereo = stereoOf(s, o.monoLoss, r.loudness ? &*r.loudness : nullptr, st,
                                std::move(mono), mid);
    }
    return r;
}

}  // namespace supple::analysis
