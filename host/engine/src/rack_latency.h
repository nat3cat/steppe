// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <map>

#include "supple/model/session.h"
#include "supple/rack/schedule.h"

namespace supple::engine::detail {

struct RackLatencies {
    std::int64_t latency = 0;
    std::map<model::Id, std::int64_t> outputs;
};
// Longest paths after removing scheduler feedback cables; routed audio/MIDI Outs set the node.
RackLatencies rackLatencies(const model::Session& session, model::Id rack,
                            const std::map<model::Id, std::int64_t>& moduleLatencies,
                            const rack::Schedule* schedule = nullptr);
struct Node;
void prepareRackLatencies(Node& node, const model::Session& session);

}  // namespace supple::engine::detail
