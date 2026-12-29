// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "supple/model/session.h"
#include "supple/rack/module_type.h"

namespace supple::engine {

// One rack's saved topology. FX modulation ends belong to the module hosting the FX.
// Compute feedback on the complete graph, before selecting a signal path.
struct RackGraph {
    using Id = model::Id;
    struct Edge {
        Id from, to;
        bool feedback;
    };
    std::map<Id, int> component;
    std::map<Id, Edge> edges;
    // Loops are those of the cables that carry something (detail::carries): `absent` are the
    // plug-ins that aren't there.
    RackGraph(const model::Session& s, Id rack, const rack::Catalog& catalog,
              const std::set<Id>& absent);

    struct Selection {
        std::set<Id> modules, cables;
        bool truncated = false;
    };
    Selection trace(const model::Session& s, Id start, std::string_view direction,
                    const std::optional<std::string>& port, std::optional<int> depth) const;
};

// Generated across the entire rack so the same names appear in every view.
std::map<model::Id, std::string> rackAliases(const model::Session& s, model::Id rack);
}  // namespace supple::engine
