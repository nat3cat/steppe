// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace supple::png {

// Top-to-bottom RGBA8 rows, tightly packed. Empty on invalid input or a
// compression failure. Shared by GUI snapshots and headless DSP previews.
std::vector<std::uint8_t> encode(int width, int height, std::span<const std::uint8_t> rgba);

}  // namespace supple::png
