// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/cmd/bus.h>
#include <cstddef>
#include <string_view>

namespace supple::cmd {

// The agent's way into the registry, in three steps (spec command-bus.md, "Describe"): the
// groups with one line each, one group's (or a search's) rows, then one command by
// registry.describe. Both builders take a command's result, so the MCP server (which may only hold
// an RPC connection) and the command line shape them alike.
inline constexpr std::size_t kIndexRowCap = 60;
// registry.groups' result as {columns: [group, count, summary], groups: [[...]], hint}.
json::Value groupIndex(const json::Value& groupsResult);
// registry.list's result as {columns: [name, kind, summary], namespaces: {group: [[...]]}}:
// the public commands only, at most kIndexRowCap rows; a longer answer says so (truncated: true,
// with a hint to narrow the filter) and is never cut silently.
json::Value rowIndex(const json::Value& listResult);
// Step 3's budget: a describe {command} answer (compact JSON bytes) stays under this. A
// registry.describe result over it keeps `args` whole and answers with a compact view of
// `result` instead (see compactDescribe).
inline constexpr std::size_t kDescribeCommandBudget = 16000;
// registry.describe's result as MCP describe {command} answers it. Unchanged while it fits under
// `budget`; otherwise `result` becomes a compact view of the result schema: each schema keeps
// title, type, description, enum/const, enumerating patterns, oneOf/anyOf, items and required,
// and object properties nest as deep as fits (top-level fields always), deeper objects listing
// only their field names under `fields`. The answer then carries result_view: "compact" and a
// hint naming where the full schema is (registry.describe through exec, the registry export and
// the generated Markdown reference). Replies are still validated against the full schema.
json::Value compactDescribe(json::Value described, std::size_t budget = kDescribeCommandBudget);
// The error for a group that does not exist, its hint listing the groups.
Error unknownGroup(std::string_view group, const json::Value& groupsResult);
// One definition for local registries, generated catalogues and the RPC proxy.
json::Value mcpTool(const CommandMetadata&, json::Value input);
// allTools includes every non-Internal command, regardless of MCP exposure.
json::Value mcpToolList(const Registry&, bool allTools = false);

}  // namespace supple::cmd
