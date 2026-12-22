// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include "rack/rack_node.h"

namespace supple::engine::detail {

// Compiles rack `rack` into node `n` (main thread): instances from the pool,
// the schedule, its Out/In bindings and Notes feeds. Warnings for what it
// leaves out.
Status compileRack(Plan& p, Node& n, const Session& s, Id rack, InstancePool& pool);
// After the plan's timeline shifts are solved (prepare): events and curves.
void prepareRack(Plan& p, Node& n, const Session& s);

}  // namespace supple::engine::detail
