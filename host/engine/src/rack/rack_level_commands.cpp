// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "commands/command_helpers.h"
#include "supple/engine/app.h"
#include "supple/rack/instance.h"

namespace supple::engine {
namespace {

struct RackLevelArgs {
    std::string rack;
};

Result<json::Value> rackLevels(const RackLevelArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    auto id = existing<model::Rack>(s, a.rack, "/rack");
    if (!id) return std::move(id).error();
    auto result = json::Value::object({{"modules", json::Value::object()}});
    for (const auto& m : s.modules) {
        if (m.value->rack != *id) continue;
        auto levels = json::Value::object();
        if (const auto* type = app.modules()->find(m.value->type))
            for (int output : type->type->outputs()) {
                const auto& port = type->type->ports()[static_cast<std::size_t>(output)];
                levels[port.key] = static_cast<double>(app.moduleOutputLevel(m.id, port.key));
            }
        result["modules"][m.id.str()] = std::move(levels);
    }
    return result;
}

}  // namespace

void registerRackLevelCommands(cmd::Registry& registry) {
    cmd::Command<RackLevelArgs, json::Value> c("rack.levels", cmd::Kind::Query);
    c.tags = {"rack", "modular"};
    c.summary = "Read every module output's linear peak, without subscribing to telemetry.";
    c.description =
        "Returns {modules: {mo_N: {port: level}}}. Each level is the maximum "
        "absolute sample across all channels in the latest processed rack block "
        "(at most 32 frames), including unconnected outputs. Levels may exceed 1. "
        "Stopped, silent or uninstantiated modules read zero; unavailable types "
        "have no known ports. Anticipative levels can lead the heard audio.";
    c.args = schema::object<RackLevelArgs>("rack_levels_args")
                 .field("rack", &RackLevelArgs::rack,
                        schema::string().pattern("^rk_[0-9]+$", "a rack id"))
                 .build();
    c.errors = {{"rack.unknown", "no such rack", "use a rack.list id"}};
    c.examples = {
        {"Read output peaks while stopped", json::parse(R"({"rack":"rk_1"})").value(),
         json::parse(
             R"({"modules":{"mo_1":{},"mo_2":{"pitch":0.0,"gate":0.0,"velocity":0.0,"pressure":0.0,"retrigger":0.0,"modwheel":0.0,"bend":0.0},"mo_3":{"out":0.0,"rest":0.0,"factor":0.0}}})")
             .value(),
         "song_with_rack"}};
    c.run = rackLevels;
    registry.add(std::move(c));
}
}  // namespace supple::engine
