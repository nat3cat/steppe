// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: what the sandbox's command files share.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "supple/cmd/bus.h"
#include "supple/json/json.h"
#include "supple/sandbox/commands.h"
#include "supple/sandbox/session.h"

namespace supple::sandbox {

using cmd::Command;
using cmd::Context;
using cmd::Empty;
using cmd::ErrorSpec;
using cmd::Example;
using cmd::Exposure;
using cmd::Kind;
using cmd::NoArgs;

inline json::Value obj(std::string_view text) { return json::parse(text).value(); }
inline Session& S(Context& ctx) { return ctx.service<Session>(); }

inline auto instanceField() {
    return schema::string()
        .pattern("^in_[0-9]+$", "instance id")
        .doc("Instance id from plugin.load, e.g. \"in_1\".");
}
inline auto stringList() { return schema::arrayOf(schema::string()); }

// What patch.set and preset.load answer.
struct DescriptionResult {
    std::string description;
};

// Each registers the commands of its file.
void registerPluginCommands(cmd::Registry& registry, const ExamplePlugins& examples);
void registerParamCommands(cmd::Registry& registry);
void registerPresetCommands(cmd::Registry& registry, const ExamplePlugins& examples);
void registerRenderCommands(cmd::Registry& registry);
void registerSessionCommands(cmd::Registry& registry);

}  // namespace supple::sandbox
