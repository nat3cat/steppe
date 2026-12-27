// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/plugin_cables.h"

#include <algorithm>

#include "rack/plugin_module.h"

namespace supple::engine::detail {

std::size_t cablesInto(const model::Session& s, model::Id fx) {
    return static_cast<std::size_t>(std::count_if(
        s.cables.begin(), s.cables.end(), [&](const auto& c) { return c.value->to.object == fx; }));
}

Status checkPluginCables(const std::string& fx, std::size_t count, const std::string& path) {
    if (count <= kPluginCables) return {};
    return Error(
        "rack.limit",
        fx + " takes at most " + std::to_string(kPluginCables) + " cables into its parameters",
        path, "remove one, or sum sources in a mixer module first");
}

}  // namespace supple::engine::detail
