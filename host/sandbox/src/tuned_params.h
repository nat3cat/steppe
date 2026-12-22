// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The parameters an optimization moves, and how far (docs/specs/optimizer.md#search).
#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/json/json.h"
#include "supple/params/params.h"
#include "supple/sandbox/session.h"

namespace supple::sandbox {

// One tuned parameter: its spec (for the normalized mapping), search range
// in the normalized domain, and starting value.
struct Tuned {
    std::string key, unit;
    params::ParamSpec spec;
    double lo = 0.0, hi = 1.0;  // normalized sub-range
    double initial = 0.0;       // physical
    double toPhysical(double u) const {
        return params::fromNormalized(spec, lo + (hi - lo) * std::clamp(u, 0.0, 1.0));
    }
    double toUnit(double physical) const {
        const double n = params::toNormalized(spec, physical);
        return hi > lo ? std::clamp((n - lo) / (hi - lo), 0.0, 1.0) : 0.5;
    }
};

// Those `request` names ("auto", or a list of keys and ranges), at the values they have now.
Result<std::vector<Tuned>> resolveParams(Session& s, const std::string& instance,
                                         const json::Value& schema, const json::Value& request);

}  // namespace supple::sandbox
