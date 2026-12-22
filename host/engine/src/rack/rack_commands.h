// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the rack, module and cable commands share.
#pragma once

#include <string>

#include "supple/cmd/bus.h"
#include "supple/json/value.h"
#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::engine {
class EngineApp;

template <class Args>
cmd::Command<Args, json::Value> rackCommand(std::string name, cmd::Kind kind, std::string summary) {
    cmd::Command<Args, json::Value> c(std::move(name), kind);
    c.summary = std::move(summary);
    c.tags = {"rack", "modular"};
    return c;
}

inline auto idOf(const char* prefix, const char* what) {
    return schema::string().pattern(std::string("^") + prefix + "_[0-9]+$",
                                    std::string(what) + " id");
}
inline auto rackCoordinate() {
    return schema::number().range(-model::kMaxRackCoordinate, model::kMaxRackCoordinate);
}

// A module as rack.get and module.add show it. Full adds its port and knob
// keys. Graph leaves out the layout, for a graph keyed by alias.
enum class ModuleDetail { Brief, Full, Graph };
json::Value moduleJson(EngineApp& app, const model::Session& s, model::Id id, ModuleDetail detail);

void registerModuleEditCommands(cmd::Registry& registry);
void registerCableCommands(cmd::Registry& registry);
void registerRackPresetCommands(cmd::Registry& registry);
void registerRackPatchCommands(cmd::Registry& registry);

}  // namespace supple::engine
