// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// music.module: install a module() export of music code as a custom rack
// module in the library (docs/specs/music-components.md#exported-modules).
#pragma once

#include "supple/cmd/bus.h"

namespace supple::engine::music_code {
void registerModuleExport(cmd::Registry& registry);
}  // namespace supple::engine::music_code
