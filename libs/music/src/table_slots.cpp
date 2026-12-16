// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// This is the only music-code dependency on the pinned Lua table layout.
// A table can retain hundreds of thousands of slots after every element
// has been removed. Neither the length operator nor counting live keys
// bounds the work of lua_next. Keep this file independent of the player.
#include <ltable.h>
#include <lua.h>
#include <cstddef>

namespace supple::music::detail {

std::size_t tableSlots(lua_State* state, int index) {
    static_assert(LUA_VERSION_NUM == 504, "check Lua table identity and storage on upgrade");
    // In the vendored 5.4 VM, lua_topointer on a table returns the address
    // of its Table object. Read the capacities before making another VM call.
    const auto* table = static_cast<const Table*>(lua_topointer(state, index));
    return static_cast<std::size_t>(luaH_realasize(table)) +
           static_cast<std::size_t>(allocsizenode(table));
}

}  // namespace supple::music::detail
