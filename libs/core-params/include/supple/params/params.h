// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A plug-in's parameter as the host understands it (docs/specs/core-params.md,
// ADR-0010): read from the plug-in's semantic schema with fromDescription(),
// and from then on the one place that converts, shows and reads its values.
//
// Value domains: *physical* (bus, patches, envelopes: Hz, ms, dB, enum index,
// 0/1), *normalized* (curve position in [0, 1]) and the *CLAP value* a generic
// host sees (normalized for Float, the value for Int, the index for Enum, 0/1
// for Bool). Conversions are RT-safe; text and JSON functions are not.
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "supple/base/result.h"
#include "supple/base/rt.h"
#include "supple/base/units.h"
#include "supple/json/value.h"

namespace supple::params {

using units::Unit;

enum class Type : std::uint8_t { Float, Int, Bool, Enum };

enum class CurveKind : std::uint8_t {
    Linear,   // n = (v - min) / (max - min)
    Log,      // n = ln(v / min) / ln(max / min); 0 < min < max
    Pow,      // v = min + (max - min) * n^k; k > 0
    Bipolar,  // t = 2n - 1; v = mid + half * sign(t) * |t|^k
};

struct Curve {
    CurveKind kind = CurveKind::Linear;
    double k = 1.0;
};

struct Choice {
    std::string_view key;    // stable machine value: "lowpass"
    std::string_view label;  // display: "Low-pass"
};

enum Flag : std::uint32_t {
    kAutomatable = 1u << 0,
    kModulatable = 1u << 1,
    kReadonly = 1u << 2,
    kHidden = 1u << 3,
    kOffAtMin = 1u << 4,
    kBypass = 1u << 5,
    kPeriodic = 1u << 6,
};

struct ParamSpec {
    std::uint32_t id = 0;    // CLAP param id
    std::string_view key;    // "filter.cutoff"
    std::string_view name;   // "Cutoff"
    std::string_view group;  // "Filter" ('/' separates levels)
    Type type = Type::Float;
    Unit unit = Unit::none;                  // canonical unit of its dimension; none for Bool/Enum
    double min = 0.0, max = 1.0, def = 0.0;  // physical (Enum: index range, Bool: 0..1)
    Curve curve{};                           // Float only
    int digits = 3;                          // significant digits for display
    std::span<const Choice> choices{};
    std::uint32_t flags = kAutomatable;
};

// --- conversions (RT-safe) -------------------------------------------------------

double clampPhysical(const ParamSpec& p, double v) SUPPLE_RT;  // NaN -> def; rounds Int/Enum/Bool
double toNormalized(const ParamSpec& p, double physical) SUPPLE_RT;
double fromNormalized(const ParamSpec& p, double normalized) SUPPLE_RT;
double toClap(const ParamSpec& p, double physical) SUPPLE_RT;
double fromClap(const ParamSpec& p, double clapValue) SUPPLE_RT;

struct ClapRange {
    double min, max, def;
    bool stepped;
    bool isEnum;
};
ClapRange clapRange(const ParamSpec& p);

// --- text ------------------------------------------------------------------------

std::string format(const ParamSpec& p, double physical);  // "1.20 kHz", "-inf dB", "Low-pass"
Result<double> parse(const ParamSpec& p,
                     std::string_view text);  // whole string; no silent clamping

// --- JSON ------------------------------------------------------------------------

json::Value toJson(const ParamSpec& p, double physical);  // number / enum key / bool
// What toJson gives, or for a choice its index and for a switch 0 or 1, which automation holds.
Result<double> fromJson(const ParamSpec& p, const json::Value& v, bool acceptUnitStrings = true);

// --- a plug-in's description -----------------------------------------------------

// One entry of the "params" in a semantic schema
// (docs/specs/semantic-params-extension.md#the-schema-document), read so that
// the host converts values exactly as the plug-in does. Owns the strings its
// spec points into (keep it in place).
struct DescribedParam {
    ParamSpec spec;
    std::string key, name, group;
    std::vector<std::string> choiceKeys;
    std::vector<Choice> choices;
};
Result<std::unique_ptr<DescribedParam>> fromDescription(std::string_view key,
                                                        const json::Value& description);

}  // namespace supple::params
