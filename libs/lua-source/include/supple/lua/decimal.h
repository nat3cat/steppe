// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace supple::lua::source {

// A plain decimal token and one of its digits. Own the spelling so the
// source buffer may change while the user tries different values.
class Decimal {
  public:
    std::size_t begin() const { return first_; }
    std::size_t end() const { return first_ + token_.size(); }
    // From the original, up to 10,000 steps. Fine steps use the next
    // smaller place. A sign is a separate Lua token and is never changed.
    std::string shifted(int steps, bool fine = false) const;

  private:
    friend std::optional<Decimal> decimalAt(std::string_view text, std::size_t byte);
    Decimal() = default;
    std::string token_;
    std::size_t first_ = 0;
    std::int64_t value_ = 0, unit_ = 1;
};

// A decimal point picks the tenths place. Skip exponents, hexadecimal
// numbers, malformed tokens and numbers with more than 15 digits.
std::optional<Decimal> decimalAt(std::string_view text, std::size_t byte);
}  // namespace supple::lua::source
