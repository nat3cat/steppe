// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Little-endian fields, as RIFF files hold them.
#pragma once

#include <cstddef>
#include <cstdint>

namespace supple::audio::detail {

template <class T>
void putLe(std::uint8_t* p, T v) {
    for (std::size_t i = 0; i < sizeof(T); ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}
inline void put16(std::uint8_t* p, std::uint16_t v) { putLe(p, v); }
inline void put32(std::uint8_t* p, std::uint32_t v) { putLe(p, v); }
inline void put64(std::uint8_t* p, std::uint64_t v) { putLe(p, v); }

inline std::uint64_t get64(const std::uint8_t* p, std::size_t bytes = 8) {
    std::uint64_t v = 0;
    while (bytes-- > 0) v = (v << 8) | p[bytes];
    return v;
}
inline std::uint32_t get32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(get64(p, 4));
}
inline std::uint16_t get16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(get64(p, 2));
}

}  // namespace supple::audio::detail
