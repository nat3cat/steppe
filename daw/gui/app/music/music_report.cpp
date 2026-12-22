// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A readable view of a checked score. The raw report remains available for
// inspecting precision, copying numbers and checking arbitrary structures.
#include "music/music_report.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include "supple/json/write.h"

namespace supple::gui {
namespace {
using json::Value;

std::string column(std::string text, std::size_t width) {
    text.resize(std::max(text.size(), width), ' ');
    return text;
}

std::string fixed(double value, int digits = 2) {
    char text[64];
    auto r = std::to_chars(text, std::end(text), value, std::chars_format::fixed, digits);
    if (r.ec != std::errc()) return json::formatDouble(value);
    return std::string(text, r.ptr);
}

bool numbers(const Value& row, std::initializer_list<const char*> fields) {
    if (!row.isObject() || row.size() != fields.size()) return false;
    for (const auto key : fields) {
        auto* v = row.find(key);
        if (!v || !v->isNumber()) return false;
    }
    return true;
}

std::string pitch(int key) {
    constexpr const char* names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                     "F#", "G",  "G#", "A",  "A#", "B"};
    return names[key % 12] + std::to_string(key / 12 - 1);
}

std::string dataRow(const Value& row) {
    if (numbers(row, {"hz", "key", "midi", "cents", "amplitude", "strength"})) {
        const auto key = row.find("key")->asDouble();
        const auto cents = row.find("cents")->asDouble();
        if (key >= 0 && key <= 255 && key == std::floor(key)) {
            return column(pitch(static_cast<int>(key)), 6) +
                   column((cents >= 0 ? "+" : "") + fixed(cents, 1) + " ct", 13) +
                   column(fixed(row.find("hz")->asDouble()) + " Hz", 16) +
                   column(fixed(row.find("amplitude")->asDouble(), 5) + " amp", 17) +
                   fixed(100 * row.find("strength")->asDouble(), 1) + "%";
        }
    }
    if (numbers(row, {"beat", "seconds", "strength"}))
        return column(fixed(row.find("seconds")->asDouble(), 3) + " s", 14) +
               column("Beat " + fixed(row.find("beat")->asDouble(), 3), 20) +
               fixed(100 * row.find("strength")->asDouble(), 1) + "%";
    return json::writeCanonical(row, 86);
}
}  // namespace

std::string musicReport(const Value& report) {
    std::string text;
    for (const auto& [key, value] : report.asObject()) {
        if (!text.empty()) text += "\n\n";
        const auto title = json::writeCompact(key);
        text += title.substr(1, title.size() - 2);
        if (value.isArray() && !value.asArray().empty() && value.at(0).isObject()) {
            for (const auto& item : value.asArray()) text += "\n  " + dataRow(item);
        } else {
            text += "    " + dataRow(value);
        }
    }
    return text;
}
}  // namespace supple::gui
