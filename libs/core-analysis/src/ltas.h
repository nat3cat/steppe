// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <array>

#include "supple/analysis/analysis.h"

namespace supple::analysis {

// How far two long-term spectra differ in shape: the RMS of the band
// differences without their mean, in dB, over the bands either has.
double ltasRms(const std::array<double, kThirdOctaves>& a,
               const std::array<double, kThirdOctaves>& b,
               std::array<double, kThirdOctaves>* deltas);

}  // namespace supple::analysis
