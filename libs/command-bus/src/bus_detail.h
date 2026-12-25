// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the bus's own files share.
#pragma once

#include <supple/cmd/bus.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace supple::cmd::detail {

// How long a thread that waits for a job sleeps before it runs what the workers posted to it.
inline constexpr double kWaitSlice = 0.01;

std::string kindName(Kind);
std::string exposureName(Exposure);
// A command as registry.describe and the export show it.
json::Value commandJson(const CommandInfo&);

// `name` or `name@version`; 0 is the newest version.
struct CommandName {
    std::string name;
    int version = 0;
};
Result<CommandName> parseCommandName(std::string_view);

// registry.*, batch and job.*, which every registry has.
void addBuiltinCommands(Registry&);

struct BatchStep {
    std::string command;
    std::optional<json::Value> args;
    std::optional<std::string> as;
};
struct BatchArgs {
    std::optional<std::string> label;
    std::vector<BatchStep> steps;
};
const schema::Schema<BatchArgs>& batchArgsSchema();

// Handlers return what their own schema says. A reply can carry bus warnings on top: replySchema
// is the exported schema of such a reply, cmd::appendWarnings puts them in.
json::Value replySchema(json::Value handlerSchema);

}  // namespace supple::cmd::detail
