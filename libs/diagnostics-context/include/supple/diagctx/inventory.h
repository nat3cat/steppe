// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// What each cell of the execution table is: the plug-in instances and libraries this process
// holds, kept in the run's record (record.h) as they come, change and go.
//
// Cold: an announcement runs on whatever thread creates, activates or destroys an instance
// (the model thread, the plan compiler, a scan or sandbox thread), takes a lock and writes to
// a file. It is never made on an audio path. Nothing here is marked SUPPLE_RT, so clang's
// function-effects analysis rejects such a call, and the lock is taken in a process without a
// record too, so the `rtsan` preset aborts one (tests/rt-safety/rtsan_announce_check.cpp).
//
// The plug-in's own strings are untrusted text: they are bounded here and made printable by
// whoever makes a report of them. A path, a project's name, a parameter, a preset or
// anything a user typed is never announced.
#include <cstdint>
#include <string_view>

#include "supple/diagctx/record.h"

namespace supple::diagctx {

struct Identity {
    std::string_view name, vendor, version, id;
};

// The instance that owns `cell` exists, or is described again with new facts. `image` is an
// address inside the plug-in's binary (a function it exports), 0 when there is none to give:
// the build the report names comes from it. `bridge` is the bridge process it runs in, 0 for
// this one. A `cell` of kNoCell is ignored: a crash could not find it.
void announce(std::uint32_t cell, InstanceKind kind, InstanceOrigin origin, InstanceMode mode,
              InstanceState state, std::uint64_t image, const Identity& identity,
              std::uint16_t bridge = 0) noexcept;
void announceState(std::uint32_t cell, InstanceState state) noexcept;
// The instance is gone; call before the cell is given back. The last ones that went stay in
// the record.
void announceRemove(std::uint32_t cell) noexcept;

// What the record says of `cell` now; ordinal 0: nothing.
PluginRecord announced(std::uint32_t cell) noexcept;

}  // namespace supple::diagctx
