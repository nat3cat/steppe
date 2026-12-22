// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Numbers with units, and words, as patches and error messages say them
// (internal to the semantic layer).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "core/Definition.h"

namespace supple::suite {

// A framework unit as docs/specs/core-params.md names it, and how many of
// those one plain unit is.
struct PhysicalUnit {
    const char* name;  // nullptr: none
    double scale;
};
PhysicalUnit physicalUnit(const ParamDef& p);

// A number as a person or a model writes it: "+1.5 kHz", "-3", "50 ct".
struct Written {
    double value = 0.0;
    std::string unit;  // what follows the number, in lower case; empty: nothing
};
// False when it does not start with a finite number.
bool readWritten(std::string_view text, Written& written);
// Its value in `unit`; false when it is written in another. Without a unit it
// is already in this one. `acrossPitch`: octaves, semitones and cents convert.
bool inUnit(const Written& written, const char* unit, bool acrossPitch, double& value);

// "1200.0 Hz", "3 st".
std::string quantity(double physical, const ParamDef& p);
// "+1.5 oct"; a null unit is a plain number.
std::string amountText(double amount, const char* unit);
// "log", "linear", "pow:0.5".
std::string curveText(const ParamDef& p);
// A value as the patch reports it: to 12 significant digits. Parameters are
// kept as host positions, and a value through a log or power taper and back
// lands an ulp or so off (507.49999999999994 for 507.5): reported rounded,
// a value set comes back as it was given, and a patch read and set again is
// the same patch.
double reported(double v);

// The candidate a word most resembles.
std::string closest(std::string_view word, const std::vector<std::string>& candidates);
// "low_pass, high_pass".
std::string listed(const std::vector<std::string>& words);
// `text` in at most `limit` bytes, ending in "..." when it was cut.
std::string shortened(std::string_view text, size_t limit);

}  // namespace supple::suite
