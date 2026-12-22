// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// The executable images loaded in this process: which one holds an address, and its build id.
#include <cstdint>

#include "supple/diagctx/record.h"

namespace supple::diagctx::detail {

struct Image {
    std::uint64_t start, end;  // its code
    std::uint64_t bias;        // load address minus link address
    BuildId build;
};
constexpr std::size_t kMaxImages = 2048;

// Cold: lists the images loaded now. Called when the handlers go in and when a plug-in's
// binary was loaded, so an image that came some other way since is not known until then.
void listImages() noexcept;
// Async-signal-safe. Null: in no listed image.
const Image* imageAt(std::uint64_t address) noexcept;

// What each platform supplies: writes the images to `out`, `kMaxImages` at most, and returns
// how many.
std::size_t loadedImages(Image* out) noexcept;

}  // namespace supple::diagctx::detail
