// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The one place that reads vendored Lua internals: the size of the block Lua
// asks the allocator for when it creates a string. Kept in its own file so
// Lua's internal macros stay out of the bindings.
#include "compiler.h"

// After every project header, so Lua's internal macros cannot reach them.
#include <lstring.h>

namespace supple::music::detail {
// Header plus terminating NUL, measured from the vendored TString layout of
// this build. A short header keeps the per-string allowance tight.
static_assert(sizelstring(0) <= 64, "unexpected Lua string header size");

std::size_t luaStringAllocation(std::size_t length) { return sizelstring(length); }
}  // namespace supple::music::detail
