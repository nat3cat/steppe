// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The command reference as files: Markdown for people and the skill, LuaLS annotations for
// script editors.
#pragma once

#include <supple/cmd/bus.h>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace supple::cmd {

// The whole reference (`registry --markdown`): every public command, each result schema printed
// whole as JSON.
std::string markdownReference(const Registry&);
// Group files print a result schema whole while its canonical JSON fits this many bytes. A larger
// one gets a table of each shape's top-level fields (the job form and the finished result of a
// job command alike) and a link to <group>.results.md, which lists every nested field.
inline constexpr std::size_t kMarkdownResultBudget = 8000;
// The reference split by group, as the skill reads it: an index of the groups with one line each
// (linking a group's result fields file when it has one), then one file per group (every public
// command of the group), then markdownGroupResults: every field of the group's results over the
// budget, nested ones as paths (`a.b`, `a[].b`, `a.<key>`); empty when the group has none.
std::string markdownIndex(const Registry&, std::size_t resultBudget = kMarkdownResultBudget);
std::string markdownGroup(const Registry&, std::string_view group,
                          std::size_t resultBudget = kMarkdownResultBudget);
std::string markdownGroupResults(const Registry&, std::string_view group,
                                 std::size_t resultBudget = kMarkdownResultBudget);
// Writes index.md, <group>.md for each group and <group>.results.md for each group with a large
// result into `directory` (created if missing), removing a <group>.results.md the group no longer
// needs. Files of other names in it are left alone.
Status writeMarkdownDirectory(const Registry&, const std::filesystem::path& directory,
                              std::size_t resultBudget = kMarkdownResultBudget);
// LuaLS annotations of the generated bindings (ADR-0006): the `q` table a
// script sees — one class per command's arguments and result, one per command
// namespace, and the root. The script language itself is `libs/lua-bus`.
std::string luaStubs(const Registry&);

}  // namespace supple::cmd
