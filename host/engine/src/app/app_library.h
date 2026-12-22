// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include "supple/engine/app.h"

namespace supple::engine {
// Puts the library folders the caller left empty inside options.workdir.
void completeLibrary(AppOptions& options);
}  // namespace supple::engine
