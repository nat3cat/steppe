// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/base/result.h>
#include <optional>
#include <string_view>
namespace supple::units {
enum class Unit {
    Hz,
    ms,
    dB,
    LUFS,
    LU,
    st,
    ct,
    oct,
    percent,
    ratio,
    x,
    deg,
    bpm,
    beats,
    samples,
    m,
    none
};
std::string_view unitName(Unit unit);
// Inverse of unitName for declarations. Only parseQuantity accepts aliases.
std::optional<Unit> unitFromName(std::string_view name);
std::string_view dimensionName(Unit unit);
Result<double> parseQuantity(std::string_view text, Unit fieldUnit);
std::string formatQuantity(double value, Unit unit, int significantDigits = 3);
}  // namespace supple::units
