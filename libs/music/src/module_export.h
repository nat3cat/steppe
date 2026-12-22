// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// module() declarations in music code (docs/specs/music-components.md#exported-modules).
#pragma once

#include <supple/music/rack_module.h>

struct lua_State;

namespace supple::music::detail {

// A declaration as the plan keeps it: what moduleExports() reports, and the
// exported component's index in Plan::components.
struct ExportRecord {
    ModuleExport info;
    int component = -1;
    bool operator==(const ExportRecord&) const = default;
};

// The index in Plan::components of the component a declaration returned
// (`local f = component [[...]]`), or -1 when the value at `index` is
// anything else. Defined beside the component binding.
int componentFunction(lua_State* L, int index);

// Registers module(name, component, ports). Called by bindComponents.
void bindModuleExports(lua_State* L);

}  // namespace supple::music::detail
