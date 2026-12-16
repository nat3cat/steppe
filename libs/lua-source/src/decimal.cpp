// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/lua/decimal.h>
#include <supple/lua/source.h>

#include <algorithm>

namespace supple::lua::source {

std::optional<Decimal> decimalAt(std::string_view text, std::size_t byte) {
    if (byte >= text.size()) return {};
    Scanner scanner(text);
    while (const auto t = scanner.next()) {
        if (byte < t->begin) break;
        if (byte >= t->end) continue;
        if (t->kind != Kind::Number) break;
        Decimal d;
        d.first_ = t->begin;
        const auto number = text.substr(t->begin, t->end - t->begin);
        const auto grab = byte - d.first_;
        bool dot = false;
        int digits = 0;
        for (std::size_t i = 0; i < number.size(); ++i) {
            const char c = number[i];
            if (c == '.' && !dot) {
                dot = true;
                continue;
            }
            if (c < '0' || c > '9' || ++digits > 15) return {};
            d.value_ = 10 * d.value_ + (c - '0');
            if (i > grab + (number[grab] == '.' ? 1 : 0)) d.unit_ *= 10;
        }
        if (!digits) return {};
        // The point in '2.' stands for a tenth even without a following digit.
        if (number[grab] == '.' && grab + 1 == number.size()) d.unit_ = 0;
        d.token_ = number;
        return d;
    }
    return {};
}

std::string Decimal::shifted(int steps, bool fine) const {
    if (!steps) return token_;
    const auto dot = token_.find('.');
    const bool point = dot != std::string::npos;
    const auto width = point ? dot : token_.size();
    const auto whole = token_.front() == '0' ? width : std::min<std::size_t>(width, 1);
    auto places = point ? token_.size() - dot - 1 : 0;
    auto value = value_, unit = unit_;
    if (unit == 0) {
        ++places;
        value *= 10;
        unit = 1;
    }
    if (fine) {
        if (unit > 1)
            unit /= 10;
        else {
            ++places;
            value *= 10;
        }
    }
    // 15 input digits bound the largest product at 10^18. Keep the
    // number non-negative, even next to a subtraction or a unary minus.
    value = std::max<std::int64_t>(0, value + unit * std::clamp(steps, -10000, 10000));
    if (value == 0 && value_ == 0) return token_;
    auto out = std::to_string(value);
    if (out.size() < whole + places) out.insert(0, whole + places - out.size(), '0');
    if (point || places) out.insert(out.size() - places, 1, '.');
    return out;
}
}  // namespace supple::lua::source
