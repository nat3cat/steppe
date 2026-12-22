// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "internal.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <functional>
#include <limits>

#include "supple/base/chars.h"

namespace supple::notation {

std::optional<int> parsePitch(std::string_view text) { return internal::pitch(text); }

bool validWord(std::string_view text) {
    if (text.empty() || text.size() > 32) return false;
    const auto letter = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               static_cast<unsigned char>(c) >= 128;
    };
    return letter(text.front()) && std::all_of(text.begin() + 1, text.end(), [&](char c) {
               return letter(c) || (c >= '0' && c <= '9') || c == '-' || c == '_';
           });
}

Result<std::int64_t> parseDuration(std::string_view token, int ppq) {
    bool fraction = false;
    const auto ticks = internal::duration(token, ppq, fraction);
    if (!ticks || *ticks == 0)
        return Error(fraction ? "notation.tick_fraction" : "notation.bad_duration",
                     "invalid duration '" + std::string(token) + "'", "",
                     "use w, h, q, e, s, t, x, dots, tuplets, sums such as h+e, or positive Nt "
                     "ticks");
    return *ticks;
}

std::string durationText(std::int64_t ticks, int ppq) { return internal::durationName(ticks, ppq); }

namespace internal {

const std::map<std::string, int>& dynamics() {
    static const std::map<std::string, int> values = {{"ppp", 16}, {"pp", 32},  {"p", 48},
                                                      {"mp", 64},  {"mf", 80},  {"f", 96},
                                                      {"ff", 112}, {"fff", 127}};
    return values;
}

const std::vector<std::pair<std::string, std::uint8_t>>& gmDrums() {
    static const std::vector<std::pair<std::string, std::uint8_t>> drums = {
        {"kick", 36},    {"kick2", 35},     {"rim", 37},      {"snare", 38},  {"clap", 39},
        {"snare2", 40},  {"hat", 42},       {"pedal", 44},    {"ohat", 46},   {"tom_floor", 41},
        {"tom_low", 45}, {"tom_mid", 47},   {"tom_high", 50}, {"crash", 49},  {"crash2", 57},
        {"ride", 51},    {"ride_bell", 53}, {"china", 52},    {"splash", 55}, {"tamb", 54},
        {"cowbell", 56}, {"shaker", 70},    {"clave", 75},    {"cabasa", 69}};
    return drums;
}

std::optional<std::int64_t> integer(std::string_view text) {
    std::int64_t value = 0;
    auto [p, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || p != text.data() + text.size()) return std::nullopt;
    return value;
}

std::optional<double> number(std::string_view text) {
    if (!text.empty() && text.front() == '+') text.remove_prefix(1);
    double value = 0;
    auto [p, error] = ::supple::fromChars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || p != text.data() + text.size() || !std::isfinite(value))
        return std::nullopt;
    return value;
}

bool validMeter(midi::Meter m) {
    return m.numerator >= 1 && m.numerator <= 64 && m.denominator >= 1 && m.denominator <= 64 &&
           (m.denominator & (m.denominator - 1)) == 0;
}

std::int64_t barTicks(midi::Meter meter, int ppq) {
    if (meter.numerator < 1 || meter.denominator < 1 || meter.denominator > 128 ||
        (meter.denominator & (meter.denominator - 1)) != 0 || ppq < 1)
        return 0;
    return (std::int64_t(ppq) * 4 * meter.numerator) / meter.denominator;
}

bool wholeTickBars(midi::Meter meter, int ppq) {
    return (std::int64_t(ppq) * 4 * meter.numerator) % meter.denominator == 0;
}

std::optional<int> pitch(std::string_view text) {
    if (text.size() >= 2 && text[0] == 'n') {
        auto n = integer(text.substr(1));
        if (n && *n >= 0 && *n <= 127) return static_cast<int>(*n);
        return std::nullopt;
    }
    if (text.size() < 2) return std::nullopt;
    const char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    int semitone = 0;
    switch (letter) {
        case 'C':
            semitone = 0;
            break;
        case 'D':
            semitone = 2;
            break;
        case 'E':
            semitone = 4;
            break;
        case 'F':
            semitone = 5;
            break;
        case 'G':
            semitone = 7;
            break;
        case 'A':
            semitone = 9;
            break;
        case 'B':
            semitone = 11;
            break;
        default:
            return std::nullopt;
    }
    std::size_t i = 1;
    for (int j = 0; j < 2 && i < text.size() && (text[i] == '#' || text[i] == 'b'); ++j, ++i)
        semitone += text[i] == '#' ? 1 : -1;
    auto octave = integer(text.substr(i));
    if (!octave || *octave < -1 || *octave > 9) return std::nullopt;
    const auto result = (*octave + 1) * 12 + semitone;
    if (result < 0 || result > 127) return std::nullopt;
    return static_cast<int>(result);
}

std::optional<std::int64_t> duration(std::string_view token, int ppq, bool& fraction) {
    fraction = false;
    std::int64_t total = 0;
    while (!token.empty()) {
        const auto split = token.find('+');
        const auto part = token.substr(0, split);
        if (part.empty()) return std::nullopt;
        std::int64_t numerator = 0, denominator = 1;
        if (part.size() > 1 && part.back() == 't') {
            auto n = integer(part.substr(0, part.size() - 1));
            if (!n || *n < 0) return std::nullopt;
            numerator = *n;
        } else {
            int divisor = 0;
            switch (part[0]) {
                case 'w':
                    divisor = 1;
                    break;
                case 'h':
                    divisor = 2;
                    break;
                case 'q':
                    divisor = 4;
                    break;
                case 'e':
                    divisor = 8;
                    break;
                case 's':
                    divisor = 16;
                    break;
                case 't':
                    divisor = 32;
                    break;
                case 'x':
                    divisor = 64;
                    break;
                default:
                    return std::nullopt;
            }
            numerator = std::int64_t(ppq) * 4;
            denominator = divisor;
            const auto suffix = part.substr(1);
            if (suffix == ".") {
                numerator *= 3;
                denominator *= 2;
            } else if (suffix == "..") {
                numerator *= 7;
                denominator *= 4;
            } else if (!suffix.empty()) {
                auto n = integer(suffix);
                if (!n || *n < 3 || *n > 1000000) return std::nullopt;
                int power = 1;
                while (power * 2 < *n) power *= 2;
                numerator *= power;
                denominator *= *n;
            }
        }
        if (numerator % denominator != 0) {
            fraction = true;
            return std::nullopt;
        }
        if (numerator / denominator > std::numeric_limits<std::int64_t>::max() - total)
            return std::nullopt;
        total += numerator / denominator;
        if (split == std::string_view::npos) break;
        token.remove_prefix(split + 1);
        if (token.empty()) return std::nullopt;
    }
    return total;
}

namespace {
// Every single duration token with a whole number of ticks at one PPQ,
// longest first. Of two spellings of one length the first listed is kept.
class DurationNames {
  public:
    explicit DurationNames(int ppq) : ppq_(ppq) {
        for (const char* suffix : {"", ".", "..", "3", "5", "6", "7", "9"})
            for (const char unit : {'w', 'h', 'q', 'e', 's', 't', 'x'}) {
                auto name = unit + std::string(suffix);
                bool fraction = false;
                const auto ticks = duration(name, ppq, fraction);
                if (ticks && *ticks > 0) names_.emplace(*ticks, std::move(name));
            }
    }
    int ppq() const { return ppq_; }
    std::string name(std::int64_t ticks) const {
        if (const auto it = names_.find(ticks); it != names_.end()) return it->second;
        // The sum with the longest first part.
        for (auto a = names_.lower_bound(ticks); a != names_.end(); ++a) {
            const auto rest = ticks - a->first;
            if (rest > a->first) break;
            if (const auto b = names_.find(rest); b != names_.end())
                return a->second + "+" + b->second;
        }
        return std::to_string(ticks) + "t";
    }

  private:
    int ppq_;
    std::map<std::int64_t, std::string, std::greater<>> names_;
};
}  // namespace

std::string durationName(std::int64_t ticks, int ppq) {
    thread_local std::optional<DurationNames> names;
    if (!names || names->ppq() != ppq) names.emplace(ppq);
    return names->name(ticks);
}

}  // namespace internal
}  // namespace supple::notation
