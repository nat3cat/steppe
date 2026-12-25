// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <map>

#include "supple/model/session.h"

namespace supple::engine::detail {

struct RackLatencies {
    std::int64_t latency = 0;
    std::map<model::Id, std::int64_t> outputs;
};
// When each way out of a rack arrives, from what its modules take: the rack
// has the longest of those something outside hears.
RackLatencies rackLatencies(const model::Session& session, model::Id rack,
                            const std::map<model::Id, std::int64_t>& moduleLatencies);
struct Node;
// The same for a rack in a plan, whose stages are prepared: aligns its schedule
// if the rack asks for it.
void prepareRackLatencies(Node& node, const model::Session& session);

}  // namespace supple::engine::detail
