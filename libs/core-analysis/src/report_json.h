// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cmath>

#include "supple/json/json.h"

namespace supple::analysis {

// Rounds to `decimals` places by scaling with a power of ten and dividing, so
// the result is the double nearest the decimal value (prints as "-9.2"); null
// when it is not finite.
inline json::Value rounded(double v, int decimals) {
    if (!std::isfinite(v)) return json::Value(nullptr);
    const double scale = std::pow(10.0, decimals);
    return json::Value(std::round(v * scale) / scale + 0.0);  // + 0.0: no "-0.0"
}

}  // namespace supple::analysis
