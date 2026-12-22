// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "quantity.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>

#include "supple/base/ascii.h"
#include "supple/base/chars.h"
#include "supple/json/json.h"

namespace supple::suite {

namespace {

// What may follow a number, in lower case, and what it means in a physical
// unit.
struct Alias {
    const char* text;
    const char* unit;
    double scale;
};
constexpr Alias kAliases[] = {
    {"hz", "Hz", 1},        {"khz", "Hz", 1000},    {"k", "Hz", 1000},
    {"ms", "ms", 1},        {"s", "ms", 1000},      {"sec", "ms", 1000},
    {"us", "ms", 0.001},    {"db", "dB", 1},        {"st", "st", 1},
    {"semi", "st", 1},      {"semitones", "st", 1}, {"ct", "ct", 1},
    {"cent", "ct", 1},      {"cents", "ct", 1},     {"oct", "oct", 1},
    {"octave", "oct", 1},   {"octaves", "oct", 1},  {"%", "%", 1},
    {":1", "ratio", 1},     {"ratio", "ratio", 1},  {"deg", "deg", 1},
    {"\xC2\xB0", "deg", 1}, {"bpm", "bpm", 1},      {"samples", "samples", 1},
    {"smp", "samples", 1},  {"m", "m", 1},          {"meters", "m", 1},
    {"metres", "m", 1},     {"cm", "m", 0.01},      {"ft", "m", 0.3048},
};

double centsIn(std::string_view unit) {
    return unit == "oct" ? 1200.0 : unit == "st" ? 100.0 : unit == "ct" ? 1.0 : 0.0;
}

// A whole number without ".0".
std::string plainNumber(double v) {
    std::string text = json::formatDouble(v);
    if (text.size() > 2 && text.ends_with(".0")) text.resize(text.size() - 2);
    return text;
}

size_t editDistance(std::string_view a, std::string_view b) {
    std::vector<size_t> row(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        size_t diagonal = row[0];
        row[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t up = row[j];
            row[j] =
                std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0u : 1u)});
            diagonal = up;
        }
    }
    return row[b.size()];
}

}  // namespace

PhysicalUnit physicalUnit(const ParamDef& p) {
    switch (p.unit) {
        case Unit::Decibels:
            return {"dB", 1.0};
        case Unit::Hertz:
            return {"Hz", 1.0};
        case Unit::Milliseconds:
            return {"ms", 1.0};
        case Unit::Seconds:
            return {"ms", 1000.0};
        case Unit::Percent:
            return {"%", 100.0};
        case Unit::Ratio:
            return {"ratio", 1.0};
        case Unit::Semitones:
            return {"st", 1.0};
        case Unit::Cents:
            return {"ct", 1.0};
        case Unit::Degrees:
            return {"deg", 1.0};
        case Unit::Samples:
            return {"samples", 1.0};
        case Unit::Octaves:
            return {"oct", 1.0};
        case Unit::Bpm:
            return {"bpm", 1.0};
        case Unit::Meters:
            return {"m", 1.0};
        default:
            return {nullptr, 1.0};
    }
}

bool readWritten(std::string_view text, Written& written) {
    const std::string lower = ascii::lower(ascii::trim(text));
    const char* first = lower.data();
    const char* last = lower.data() + lower.size();
    if (first != last && *first == '+') ++first;
    const auto r = ::supple::fromChars(first, last, written.value);
    if (r.ec != std::errc() || !std::isfinite(written.value)) return false;
    written.unit = ascii::trim({r.ptr, static_cast<size_t>(last - r.ptr)});
    return true;
}

bool inUnit(const Written& written, const char* unit, bool acrossPitch, double& value) {
    value = written.value;
    if (written.unit.empty()) return true;
    const auto* alias = std::find_if(std::begin(kAliases), std::end(kAliases),
                                     [&](const Alias& a) { return written.unit == a.text; });
    if (alias == std::end(kAliases) || !unit) return false;
    value *= alias->scale;
    if (std::string_view(unit) == alias->unit) return true;
    const double from = centsIn(alias->unit), to = centsIn(unit);
    if (!acrossPitch || from == 0.0 || to == 0.0) return false;
    value = written.value * (alias->scale * from / to);
    return true;
}

std::string quantity(double physical, const ParamDef& p) {
    const PhysicalUnit u = physicalUnit(p);
    const std::string text =
        p.kind == ParamKind::Integer ? plainNumber(physical) : json::formatDouble(physical);
    return u.name ? text + " " + u.name : text;
}

std::string amountText(double amount, const char* unit) {
    std::string text = plainNumber(amount);
    if (amount >= 0.0) text = "+" + text;
    return unit ? text + " " + unit : text;
}

std::string curveText(const ParamDef& p) {
    if (p.taper == Taper::Log) return "log";
    if (p.taper != Taper::Power || p.curve == 1.0) return "linear";
    char fixed[32];
    std::snprintf(fixed, sizeof(fixed), "%.3f", p.curve);
    std::string s = fixed;
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    double back = 0.0;
    const auto r = ::supple::fromChars(s.data(), s.data() + s.size(), back);
    if (r.ec != std::errc() || back != p.curve) {
        char shortest[32];
        const auto t = std::to_chars(shortest, shortest + sizeof(shortest), p.curve);
        s.assign(shortest, t.ptr);
    }
    return "pow:" + s;
}

double reported(double v) {
    if (v == 0.0 || !std::isfinite(v)) return v;
    const double scale = std::pow(10.0, 11.0 - std::floor(std::log10(std::fabs(v))));
    return std::isfinite(scale) && std::fabs(v * scale) < 9.0e15 ? std::round(v * scale) / scale
                                                                 : v;
}

std::string closest(std::string_view word, const std::vector<std::string>& candidates) {
    std::string best;
    size_t bestDistance = std::string::npos;
    for (const std::string& c : candidates) {
        const size_t d = editDistance(ascii::lower(word), ascii::lower(c));
        if (d < bestDistance) bestDistance = d, best = c;
    }
    return best;
}

std::string listed(const std::vector<std::string>& words) {
    std::string all;
    for (const std::string& w : words) all += (all.empty() ? "" : ", ") + w;
    return all;
}

std::string shortened(std::string_view text, size_t limit) {
    return text.size() <= limit ? std::string(text)
                                : std::string(json::utf8Prefix(text, limit - 3)) + "...";
}

}  // namespace supple::suite
