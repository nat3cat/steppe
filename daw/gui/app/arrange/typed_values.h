// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Values as a field shows them and as a person types them back: positions in
// bars and beats, and numbers with their unit.
#pragma once

#include <string>
#include <string_view>

#include "supple/base/result.h"
#include "supple/time/timeline.h"

namespace supple::gui {

// "3.1.000": bar, beat of the bar's meter and thousandths of that beat, each
// from 1 (as the transport shows it). And back: "3", "3.2" or "3.2.500"; an
// error says what to write.
std::string barsText(double beat, const time::TimeMap& map);
Result<double> parseBars(std::string_view text, const time::TimeMap& map);

// A number whose unit a person may or may not type: "-3", "-3 dB", "0.4s".
Result<double> parseAmount(std::string_view text, std::string_view unit);
std::string amountText(double value, int decimals, std::string_view unit);  // "-3.0 dB"
// At most `decimals`, no trailing zeros: "32", "0.5", "1.333".
std::string plainText(double value, int decimals);

}  // namespace supple::gui
