// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Numbers about a piece of audio.
#pragma once

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "supple/audio/audio_file.h"

namespace supple::dsp_commands::test {

// -200 dB at the least.
double toDb(double amplitude);
// What a reader needs: dB to a hundredth, the rest to a few digits. Divided
// by a power of ten, so the result is the double nearest the decimal.
double rounded(double v, int decimals);
// The largest difference of two adjacent samples.
double maxStep(const audio::AudioData& audio);
double windowRmsDb(const audio::AudioData& audio, std::size_t begin, std::size_t end);
// The fundamental of x over 4096 samples from `begin` (the difference
// function's first dip, as YIN finds it), between 40 Hz and 2 kHz, and how
// periodic the sound is there (1: exactly); nothing when it is not a tone.
std::optional<std::pair<double, double>> pitchOf(const std::vector<float>& x, std::size_t begin,
                                                 double rate);
// The amplitude of a tone at hz in x[begin, end): a Hann-windowed DFT bin.
double toneAmplitude(const std::vector<float>& x, std::size_t begin, std::size_t end, double hz,
                     double rate);

}  // namespace supple::dsp_commands::test
