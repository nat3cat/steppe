// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/params/params.h"
#include "supple/base/chars.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

#include "supple/base/ascii.h"
#include "supple/base/closest.h"
#include "supple/json/pointer.h"
#include "supple/json/write.h"

namespace supple::params {

namespace {

constexpr double kExactIntegerLimit = 9007199254740991.0;

bool inIntegerDomain(double v) { return std::isfinite(v) && std::fabs(v) <= kExactIntegerLimit; }

bool isInteger(double v) { return std::isfinite(v) && std::floor(v) == v; }

std::string fixed(double v, int decimals) {
    char buf[64];
    auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, decimals);
    if (ec != std::errc{}) return "?";
    std::string s(buf, end);
    if (s == "-0" || s.rfind("-0.", 0) == 0) {
        // Avoid "-0.00" for values that round to zero.
        bool allZero =
            std::all_of(s.begin() + 1, s.end(), [](char c) { return c == '0' || c == '.'; });
        if (allZero) s.erase(0, 1);
    }
    return s;
}

int decimalsFor(double v, int digits) {
    if (digits <= 0) digits = 3;
    if (v == 0.0 || !std::isfinite(v)) return std::min(1, digits - 1);
    const int magnitude = static_cast<int>(std::floor(std::log10(std::fabs(v))));
    return std::clamp(digits - 1 - magnitude, 0, 6);
}

struct Display {
    double value;
    std::string_view unit;  // label to print after the number ("" for none)
};

Display scaleForDisplay(const ParamSpec& p, double v) {
    switch (p.unit) {
        case Unit::Hz:
            if (std::fabs(v) >= 1000.0) return {v / 1000.0, "kHz"};
            return {v, "Hz"};
        case Unit::ms:
            if (std::fabs(v) >= 1000.0) return {v / 1000.0, "s"};
            return {v, "ms"};
        case Unit::none:
            return {v, ""};
        default:
            return {v, units::unitName(p.unit)};
    }
}

std::string formatNumber(const ParamSpec& p, double v) {
    const Display d = scaleForDisplay(p, v);
    const int decimals = p.type == Type::Int ? 0 : decimalsFor(d.value, p.digits);
    std::string s = fixed(d.value, decimals);
    if (p.min < 0.0 && s[0] != '-' && d.value != 0.0 &&
        s.find_first_not_of("0.") != std::string::npos)
        s.insert(0, "+");
    if (p.unit == Unit::ratio) return s + ":1";
    if (p.unit == Unit::percent) return s + " %";
    if (!d.unit.empty()) return s + " " + std::string(d.unit);
    return s;
}

Error rangeError(const ParamSpec& p, double v, std::string_view path) {
    Error e("params.out_of_range",
            std::string(p.key) + ": " + formatNumber(p, v) + " is out of range", std::string(path),
            "valid range: " + format(p, p.min) + " .. " + format(p, p.max));
    return e;
}

std::string exampleText(const ParamSpec& p) { return format(p, p.def); }

// In range, allowing a relative 1e-9 slack local to each boundary (so a
// boundary value that went through text or JSON still counts), never a slack
// scaled by the other, possibly much larger, endpoint.
bool withinRange(const ParamSpec& p, double v) {
    const double lo = 1e-9 * std::max(1.0, std::fabs(p.min));
    const double hi = 1e-9 * std::max(1.0, std::fabs(p.max));
    return v >= p.min - lo && v <= p.max + hi;
}

double midpoint(const ParamSpec& p) {
    const double sum = p.min + p.max;
    // Preserve ordinary rounding; halve first only when the sum overflows.
    return std::isfinite(sum) ? 0.5 * sum : 0.5 * p.min + 0.5 * p.max;
}
}  // namespace

// --- conversions -----------------------------------------------------------------

double clampPhysical(const ParamSpec& p, double v) SUPPLE_RT {
    if (std::isnan(v)) v = p.def;
    v = std::clamp(v, p.min, p.max);
    if (p.type != Type::Float) v = std::round(v);
    return v;
}

double toNormalized(const ParamSpec& p, double physical) SUPPLE_RT {
    const double v = clampPhysical(p, physical);
    if (v <= p.min) return 0.0;
    if (v >= p.max) return 1.0;
    double n = 0.0;
    if (p.type != Type::Float) {
        n = (v - p.min) / (p.max - p.min);
    } else {
        switch (p.curve.kind) {
            case CurveKind::Linear:
                n = (v - p.min) / (p.max - p.min);
                break;
            case CurveKind::Log:
                n = std::log(v / p.min) / std::log(p.max / p.min);
                break;
            case CurveKind::Pow:
                n = std::pow((v - p.min) / (p.max - p.min), 1.0 / p.curve.k);
                break;
            case CurveKind::Bipolar: {
                const double mid = midpoint(p);
                const double half = 0.5 * (p.max - p.min);
                const double u = (v - mid) / half;
                const double t = std::copysign(std::pow(std::fabs(u), 1.0 / p.curve.k), u);
                n = 0.5 * (t + 1.0);
                break;
            }
        }
    }
    return std::clamp(n, 0.0, 1.0);
}

double fromNormalized(const ParamSpec& p, double normalized) SUPPLE_RT {
    if (std::isnan(normalized)) return p.def;
    const double n = std::clamp(normalized, 0.0, 1.0);
    if (n <= 0.0) return p.min;
    if (n >= 1.0) return p.max;
    if (p.type != Type::Float) return clampPhysical(p, p.min + n * (p.max - p.min));
    double v = p.min;
    switch (p.curve.kind) {
        case CurveKind::Linear:
            v = p.min + n * (p.max - p.min);
            break;
        case CurveKind::Log:
            v = p.min * std::exp(n * std::log(p.max / p.min));
            break;
        case CurveKind::Pow:
            v = p.min + (p.max - p.min) * std::pow(n, p.curve.k);
            break;
        case CurveKind::Bipolar: {
            const double mid = midpoint(p);
            const double half = 0.5 * (p.max - p.min);
            const double t = 2.0 * n - 1.0;
            v = mid + half * std::copysign(std::pow(std::fabs(t), p.curve.k), t);
            break;
        }
    }
    return std::clamp(v, p.min, p.max);
}

double toClap(const ParamSpec& p, double physical) SUPPLE_RT {
    if (p.type == Type::Float) return toNormalized(p, physical);
    return clampPhysical(p, physical);
}

double fromClap(const ParamSpec& p, double clapValue) SUPPLE_RT {
    if (p.type == Type::Float) return fromNormalized(p, clapValue);
    return clampPhysical(p, clapValue);
}

ClapRange clapRange(const ParamSpec& p) {
    if (p.type == Type::Float) return {0.0, 1.0, toNormalized(p, p.def), false, false};
    return {p.min, p.max, clampPhysical(p, p.def), true, p.type == Type::Enum};
}

// --- text ------------------------------------------------------------------------

std::string format(const ParamSpec& p, double physical) {
    const double v = clampPhysical(p, physical);
    switch (p.type) {
        case Type::Enum: {
            const auto i = static_cast<std::size_t>(v);
            return i < p.choices.size() ? std::string(p.choices[i].label) : std::to_string(i);
        }
        case Type::Bool:
            return v >= 0.5 ? "on" : "off";
        default:
            break;
    }
    if ((p.flags & kOffAtMin) && v <= p.min) return p.unit == Unit::dB ? "-inf dB" : "off";
    return formatNumber(p, v);
}

Result<double> parse(const ParamSpec& p, std::string_view text) {
    const std::string_view t = ascii::trim(text);
    const std::string low = ascii::lower(t);
    if (t.empty())
        return Error("params.parse", std::string(p.key) + ": empty value", {},
                     "e.g. \"" + exampleText(p) + "\"");
    if (p.type == Type::Enum) {
        for (std::size_t i = 0; i < p.choices.size(); ++i)
            if (low == ascii::lower(p.choices[i].key) || low == ascii::lower(p.choices[i].label))
                return static_cast<double>(i);
        std::size_t index = 0;
        auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), index);
        if (ec == std::errc{} && end == t.data() + t.size() && index < p.choices.size())
            return static_cast<double>(index);
        std::vector<std::string_view> names;
        for (const Choice& c : p.choices) names.push_back(c.key);
        std::string hint;
        const std::string closest = closestMatch(t, names);
        if (!closest.empty()) hint = "did you mean \"" + closest + "\"? ";
        hint += "choices:";
        for (std::string_view n : names) hint += " " + std::string(n);
        return Error("params.enum",
                     std::string(p.key) + ": \"" + std::string(t) + "\" is not a choice", {},
                     std::move(hint));
    }
    if (p.type == Type::Bool) {
        if (low == "on" || low == "true" || low == "yes" || low == "1") return 1.0;
        if (low == "off" || low == "false" || low == "no" || low == "0") return 0.0;
        return Error("params.parse",
                     std::string(p.key) + ": \"" + std::string(t) + "\" is not on/off", {},
                     "use on, off, true or false");
    }
    if (p.flags & kOffAtMin) {
        if (low == "off" || low == "-inf" || low == "-inf db" || low == "-∞" || low == "-∞ db")
            return p.min;
    }
    auto q = units::parseQuantity(t, p.unit);
    if (!q)
        return Error("params.parse",
                     std::string(p.key) + ": cannot read \"" + std::string(t) + "\" as " +
                         std::string(units::dimensionName(p.unit)),
                     {}, "e.g. \"" + exampleText(p) + "\"");
    const double v = *q;
    if (!withinRange(p, v)) return rangeError(p, v, {});
    return clampPhysical(p, v);
}

// --- JSON ------------------------------------------------------------------------

json::Value toJson(const ParamSpec& p, double physical) {
    const double v = clampPhysical(p, physical);
    switch (p.type) {
        case Type::Float:
            return json::Value(v);
        case Type::Int:
            return json::Value(static_cast<long long>(v));
        case Type::Bool:
            return json::Value(v >= 0.5);
        case Type::Enum: {
            const auto i = static_cast<std::size_t>(v);
            return i < p.choices.size() ? json::Value(std::string(p.choices[i].key))
                                        : json::Value(static_cast<long long>(i));
        }
    }
    return {};
}

Result<double> fromJson(const ParamSpec& p, const json::Value& v, bool acceptUnitStrings) {
    auto typeError = [&]() {
        return Error("params.type", std::string(p.key) + ": wrong JSON type", {},
                     "e.g. " + json::writeCompact(toJson(p, p.def)));
    };
    switch (p.type) {
        case Type::Bool:
            if (v.isBool()) return v.asBool() ? 1.0 : 0.0;
            if (v.isNumber() && (v.asDouble() == 0 || v.asDouble() == 1)) return v.asDouble();
            if (v.isString() && acceptUnitStrings) return parse(p, v.asString());
            return typeError();
        case Type::Enum:
            if (v.isString()) return parse(p, v.asString());
            // An automation lane holds its choices as doubles.
            if (v.isNumber() && isInteger(v.asDouble())) {
                const double i = v.asDouble();
                if (i >= 0 && i < static_cast<double>(p.choices.size())) return i;
                return parse(p, json::writeCompact(v));
            }
            return typeError();
        case Type::Float:
        case Type::Int: {
            if (v.isNumber()) {
                const double x = v.asDouble();
                if (!std::isfinite(x)) return typeError();
                if (!withinRange(p, x)) return rangeError(p, x, {});
                return clampPhysical(p, x);
            }
            if (v.isString() && acceptUnitStrings) return parse(p, v.asString());
            return typeError();
        }
    }
    return typeError();
}

// --- a plug-in's description -----------------------------------------------------

Result<std::unique_ptr<DescribedParam>> fromDescription(std::string_view key,
                                                        const json::Value& e) {
    if (!e.isObject()) return Error("params.description", "a parameter description is an object");
    auto out = std::make_unique<DescribedParam>();
    out->key = std::string(key);
    ParamSpec& p = out->spec;
    auto num = [&](const char* name, double fallback) {
        const json::Value* v = e.find(name);
        return v && v->isNumber() ? v->asDouble() : fallback;
    };
    auto str = [&](const char* name) {
        const json::Value* v = e.find(name);
        return v && v->isString() ? v->asString() : std::string();
    };
    const json::Value* id = e.find("id");
    if (!id || !id->isNumber()) return Error("params.description", "no id", "/" + out->key);
    if (!isInteger(id->asDouble()) || id->asDouble() < 0 ||
        id->asDouble() > std::numeric_limits<std::uint32_t>::max())
        return Error("params.description", "id must be an integer 0..4294967295",
                     json::pointerJoin("", out->key) + "/id");
    p.id = static_cast<std::uint32_t>(id->asDouble());
    out->name = str("name");
    out->group = str("group");
    const std::string type = str("type");
    p.type = type == "int"    ? Type::Int
             : type == "bool" ? Type::Bool
             : type == "enum" ? Type::Enum
                              : Type::Float;
    if (const std::string unit = str("unit"); !unit.empty()) {
        const auto parsed = units::unitFromName(unit);
        if (!parsed) return Error("params.description", "unknown unit " + unit, "/" + out->key);
        p.unit = *parsed;
    }
    if (const json::Value* c = e.find("choices"); c && c->isArray()) {
        for (std::size_t i = 0; i < c->size(); ++i) {
            if (!c->at(i).isString())
                return Error("params.description", "choice must be a string",
                             json::pointerJoin(json::pointerJoin("", out->key), "choices") + "/" +
                                 std::to_string(i),
                             "use a string choice key");
            out->choiceKeys.push_back(c->at(i).asString());
        }
        for (const std::string& k : out->choiceKeys) out->choices.push_back({k, k});
        p.choices = out->choices;
        p.min = 0;
        p.max = static_cast<double>(out->choices.size()) - 1;
    } else if (p.type == Type::Bool) {
        p.min = 0;
        p.max = 1;
    } else {
        p.min = num("min", 0.0);
        p.max = num("max", 1.0);
    }
    if (const std::string curve = str("curve"); !curve.empty()) {
        // "linear", "log", "pow:<k>", "bipolar:<k>"
        const auto colon = curve.find(':');
        const std::string kind = curve.substr(0, colon);
        double k = 1.0;
        if (colon != std::string::npos) {
            const char* begin = curve.data() + colon + 1;
            const char* end = curve.data() + curve.size();
            const auto parsed = ::supple::fromChars(begin, end, k);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(k) || k <= 0)
                return Error("params.description", "curve exponent must be positive and finite",
                             json::pointerJoin(json::pointerJoin("", out->key), "curve"),
                             "use pow:<k> or bipolar:<k> with a positive finite exponent");
        }
        p.curve.kind = kind == "log"       ? CurveKind::Log
                       : kind == "pow"     ? CurveKind::Pow
                       : kind == "bipolar" ? CurveKind::Bipolar
                                           : CurveKind::Linear;
        p.curve.k = k;
    }
    p.key = out->key;
    p.name = out->name;
    p.group = out->group;
    p.flags = 0;
    if (const json::Value* f = e.find("flags"); f && f->isArray())
        for (std::size_t i = 0; i < f->size(); ++i) {
            if (!f->at(i).isString())
                return Error("params.description", "flag must be a string",
                             json::pointerJoin(json::pointerJoin("", out->key), "flags") + "/" +
                                 std::to_string(i),
                             "use a string flag name");
            const std::string flag = f->at(i).asString();
            p.flags |= flag == "automatable"   ? kAutomatable
                       : flag == "modulatable" ? kModulatable
                       : flag == "readonly"    ? kReadonly
                       : flag == "hidden"      ? kHidden
                       : flag == "off_at_min"  ? kOffAtMin
                       : flag == "bypass"      ? kBypass
                       : flag == "periodic"    ? kPeriodic
                                               : 0u;
        }
    if (p.type == Type::Int) {
        const auto* fallback = e.find("default");
        const std::pair<std::string_view, double> values[] = {
            {"min", p.min},
            {"max", p.max},
            {"default", fallback && fallback->isNumber() ? fallback->asDouble() : p.min}};
        for (const auto& [field, value] : values)
            if (!inIntegerDomain(value))
                return Error("params.description",
                             "int range and default exceed the exact integer domain",
                             json::pointerJoin(json::pointerJoin("", out->key), field),
                             "use min, max and default within -9007199254740991..9007199254740991");
    }
    if (const json::Value* d = e.find("default")) {
        auto v = fromJson(p, *d, false);
        p.def = v ? *v : p.min;
    } else {
        p.def = p.min;
    }
    return out;
}

}  // namespace supple::params
