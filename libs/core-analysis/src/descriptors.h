// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The numbers of a report that can be compared and aimed for, in one table
// (internal): their dotted path, unit, and the change that is notable.
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "supple/analysis/analysis.h"

namespace supple::analysis {

struct Descriptor {
    // How a change is measured against `threshold`: as it is, as a fraction of
    // the reference, or as an interval in cents. None: never notable.
    enum class Change { None, Absolute, Relative, Cents };

    std::string key;
    std::string_view unit;
    Change change = Change::None;
    double threshold = 1.0;
    // NaN where the report does not have it.
    std::function<double(const Report&)> value;

    // How large a change from a to b is: 1 and more is notable.
    double score(double a, double b) const;
};

// Every one a report can carry, by key.
const std::vector<Descriptor>& descriptors();
// Null when there is none.
const Descriptor* findDescriptor(std::string_view key);

}  // namespace supple::analysis
