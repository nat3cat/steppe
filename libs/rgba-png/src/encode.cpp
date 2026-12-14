// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/png/encode.h"

#include <limits>

#include <zlib.h>

namespace supple::png {
namespace {
using Bytes = std::vector<std::uint8_t>;

void put32(Bytes& out, std::uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<std::uint8_t>(v >> s));
}

void chunk(Bytes& out, const char (&tag)[5], std::span<const std::uint8_t> data) {
    put32(out, static_cast<std::uint32_t>(data.size()));
    const auto start = out.size();
    out.insert(out.end(), tag, tag + 4);
    out.insert(out.end(), data.begin(), data.end());
    const auto crc = crc32(0, out.data() + start, static_cast<uInt>(4 + data.size()));
    put32(out, static_cast<std::uint32_t>(crc));
}
}  // namespace

Bytes encode(int width, int height, std::span<const std::uint8_t> rgba) {
    if (width <= 0 || height <= 0) return {};
    const auto row = std::uint64_t(width) * 4;
    const auto h = std::uint64_t(height);
    const auto size = (row + 1) * h;
    // zlib's uLong is 32-bit on Windows, even in a 64-bit process.
    if (row * h != rgba.size() || size > std::numeric_limits<uLong>::max()) return {};
    const auto length = static_cast<uLong>(size);
    uLongf packed = compressBound(length);
    if (packed < length) return {};
    Bytes raw;
    raw.reserve(length);
    while (!rgba.empty()) {
        raw.push_back(0);  // filter: none
        const auto line = rgba.first(static_cast<std::size_t>(row));
        raw.insert(raw.end(), line.begin(), line.end());
        rgba = rgba.subspan(line.size());
    }
    Bytes z(packed);
    if (compress2(z.data(), &packed, raw.data(), length, 6) != Z_OK || packed > 0x7fffffffu)
        return {};  // PNG limits each chunk to 2^31 - 1 bytes.
    z.resize(packed);
    Bytes out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    Bytes header;
    put32(header, static_cast<std::uint32_t>(width));
    put32(header, static_cast<std::uint32_t>(height));
    header.insert(header.end(), {8, 6, 0, 0, 0});  // RGBA8, non-interlaced
    chunk(out, "IHDR", header);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return out;
}

}  // namespace supple::png
