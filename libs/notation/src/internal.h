// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The words of the notation, shared by the compiler and the decompiler.
#pragma once

#include <supple/notation/lanes.h>
#include <supple/notation/notation.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace supple::notation::internal {

inline constexpr char kStaccato = '\'';
inline constexpr char kAccent = '>';
inline constexpr int kLastBar = 100000;

using ::supple::notation::ccNames;

const std::map<std::string, int>& dynamics();
const std::vector<std::pair<std::string, std::uint8_t>>& gmDrums();

std::optional<std::int64_t> integer(std::string_view text);
std::optional<double> number(std::string_view text);
std::optional<int> pitch(std::string_view text);

// Meters of 1..64 over a power of two up to 64.
bool validMeter(midi::Meter meter);
// 0 for a meter or PPQ that has no whole-tick bar length to speak of.
std::int64_t barTicks(midi::Meter meter, int ppq);
bool wholeTickBars(midi::Meter meter, int ppq);

// `fraction` tells a duration that falls between ticks from a malformed one.
std::optional<std::int64_t> duration(std::string_view token, int ppq, bool& fraction);
// One duration token, a sum of two, or Nt.
std::string durationName(std::int64_t ticks, int ppq);

}  // namespace supple::notation::internal
