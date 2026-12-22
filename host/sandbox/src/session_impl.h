// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: what a session keeps, and helpers its source files share.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "supple/base/closest.h"
#include "supple/sandbox/session.h"

namespace supple::sandbox {

struct Session::Loaded {
    std::string id;
    host::PluginInfo info;
    std::unique_ptr<host::Instance> instance;
    json::Value schema;  // semantic schema, or null
};

struct Session::Txn {
    SessionSettings settings;
    std::vector<std::string> chain;
    std::set<std::string> instanceIds, renderIds;
    std::map<std::string, host::PluginInfo> infos;
    std::map<std::string, std::vector<std::uint8_t>> states;  // saved at begin
    std::map<std::string, std::unique_ptr<Loaded>> removed;   // kept until commit
};

// Whether a schema entry's parameter applies with the current values: unless
// it says "active": false.
inline bool applies(const json::Value* entry) {
    const json::Value* active = entry ? entry->find("active") : nullptr;
    return !(active && active->isBool() && !active->asBool());
}

inline std::string label(const std::string& id, const host::PluginInfo& info) {
    return id + " (" + info.name + ")";
}

inline std::string closestHint(std::string_view input, const std::vector<std::string>& names,
                               std::string_view listCommand) {
    std::vector<std::string_view> views(names.begin(), names.end());
    const std::string best = closestMatch(input, views);
    std::string hint;
    if (!best.empty()) hint = "did you mean '" + best + "'? ";
    hint += std::string("see ") + std::string(listCommand);
    return hint;
}

inline bool isPowerOfTwo(unsigned v) { return v && !(v & (v - 1)); }

// Its WAV, its MIDI sidecar and its preview.
void removeRenderFiles(const RenderRecord& render);

}  // namespace supple::sandbox
