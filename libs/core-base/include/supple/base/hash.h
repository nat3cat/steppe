// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// FNV-1a, 64 bits: a small hash that is the same on every machine, for cache
// file names and for finding candidates to compare. Not for untrusted input
// or for identity: use sha256.h there.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace supple {
class Fnv1a {
  public:
    constexpr Fnv1a& text(std::string_view bytes) {
        for (const char c : bytes) word(static_cast<unsigned char>(c));
        return *this;
    }
    Fnv1a& bytes(std::span<const std::byte> bytes) {
        for (const std::byte b : bytes) word(std::to_integer<std::uint64_t>(b));
        return *this;
    }
    // One step over a whole word rather than its bytes: faster and weaker.
    constexpr Fnv1a& word(std::uint64_t value) {
        hash_ = (hash_ ^ value) * 1099511628211u;
        return *this;
    }
    constexpr std::uint64_t value() const { return hash_; }

  private:
    std::uint64_t hash_ = 14695981039346656037u;
};
constexpr std::uint64_t fnv1a(std::string_view text) { return Fnv1a().text(text).value(); }
}  // namespace supple
