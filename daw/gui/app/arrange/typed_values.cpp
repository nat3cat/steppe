// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "arrange/typed_values.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>

#include "supple/base/chars.h"

namespace supple::gui {
namespace {

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    return text;
}

}  // namespace

std::string barsText(double beat, const time::TimeMap& map) {
    const time::BarBeat at = map.barBeat(beat);
    // To the nearest thousandth, never a fourth digit: .9996 stays .999.
    const long long parts = std::min(999LL, std::llround(at.fraction * 1000.0));
    char buf[48];
    std::snprintf(buf, sizeof buf, "%d.%d.%03lld", at.bar, at.beat, parts);
    return buf;
}

Result<double> parseBars(std::string_view text, const time::TimeMap& map) {
    const Error bad("gui.value",
                    "write a bar, or bar.beat, or bar.beat.fraction: 3, 3.2 or 3.2.500");
    text = trimmed(text);
    long long part[3] = {1, 1, 0};
    int count = 0;
    while (true) {
        const auto dot = text.find('.');
        const std::string_view piece = text.substr(0, dot);
        if (count == 3 || piece.empty()) return bad;
        const auto [end, ec] =
            std::from_chars(piece.data(), piece.data() + piece.size(), part[count]);
        if (ec != std::errc{} || end != piece.data() + piece.size() || part[count] < 0) return bad;
        // The third part is the digits after the beat's decimal point, up to
        // three: "3.2.5" is half a beat on, as "3.2.500" is, and "3.2.005"
        // five thousandths.
        if (count == 2) {
            if (piece.size() > 3 || piece.front() == '+') return bad;
            for (std::size_t digits = piece.size(); digits < 3; ++digits) part[2] *= 10;
        }
        ++count;
        if (dot == std::string_view::npos) break;
        text.remove_prefix(dot + 1);
    }
    if (part[0] < 1 || part[0] > 1'000'000 || part[1] < 1 || part[2] > 999) return bad;
    const int bar = static_cast<int>(part[0]);
    const time::MeterChange meter = map.meterAt(bar);
    if (part[1] > meter.numerator)
        return Error("gui.value", "bar " + std::to_string(bar) + " has " +
                                      std::to_string(meter.numerator) + " beats");
    // A beat of the meter is 4/denominator quarter notes, the session's beat.
    const double unit = 4.0 / meter.denominator;
    return map.beatOfBar(bar) +
           (static_cast<double>(part[1] - 1) + static_cast<double>(part[2]) / 1000.0) * unit;
}

Result<double> parseAmount(std::string_view text, std::string_view unit) {
    text = trimmed(text);
    // The unit, if typed, in either case and with or without a space.
    if (text.size() >= unit.size() && !unit.empty()) {
        const std::string_view end = text.substr(text.size() - unit.size());
        bool same = true;
        for (std::size_t i = 0; i < unit.size(); ++i)
            same = same && std::tolower(static_cast<unsigned char>(end[i])) ==
                               std::tolower(static_cast<unsigned char>(unit[i]));
        if (same) text.remove_suffix(unit.size());
    }
    if (const auto value = parseNumber(text)) return *value;
    return Error("gui.value",
                 "write a number" +
                     (unit.empty() ? std::string() : ", for example 1.5 " + std::string(unit)));
}

std::string amountText(double value, int decimals, std::string_view unit) {
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.*f ", decimals, value);
    return buf + std::string(unit);
}

std::string plainText(double value, int decimals) {
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.*f", decimals, value);
    std::string text(buf);
    if (text.find('.') != std::string::npos) {
        while (text.back() == '0') text.pop_back();
        if (text.back() == '.') text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

}  // namespace supple::gui
