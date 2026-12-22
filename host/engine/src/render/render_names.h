// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "supple/base/result.h"

namespace supple::engine {

// What a render's name pattern can say about one file (docs/specs/render.md#file-names).
struct RenderNames {
    std::string project, track, folderPath, region, marker, item, take, format = "wav", branch;
    int trackNumber = 0, regionNumber = 0, sampleRate = 48000, bitDepth = 32, counter = 1;
    std::uint64_t version = 0;
    double startSeconds = 0, startBeats = 0;
};

// The pattern with its {token|filter}s filled in, as text (metadata).
Result<std::string> expandRenderText(std::string_view pattern, const RenderNames& names);
// The same as a file name under the renders folder. Only the pattern and
// {folder_path} make folders: a name with a slash in it ("AC/DC") does not.
Result<std::string> expandRenderName(std::string_view pattern, RenderNames names);

// "1.5", "2": at most three decimals.
std::string compactNumber(double value);

}  // namespace supple::engine
