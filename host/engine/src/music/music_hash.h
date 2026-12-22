// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The "sha256:<64 lowercase hex>" hashes music code writes and guards with.
#pragma once

#include <supple/base/sha256.h>
#include <supple/schema/schema.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace supple::engine::music_code {
inline std::string sha256Text(std::string_view text) { return "sha256:" + sha256Hex(text); }
inline std::string sha256Text(std::span<const std::uint8_t> bytes) {
    return "sha256:" + sha256Hex(bytes);
}
// A string argument that must be such a hash; `label` documents it.
inline schema::Schema<std::string> hashArg(std::string label) {
    return schema::string().pattern("^sha256:[a-f0-9]{64}$", std::move(label));
}
}  // namespace supple::engine::music_code
