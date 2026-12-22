// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include "supple/base/result.h"

namespace supple::gui::help {
enum class Platform { Posix, Windows };
enum class Harness { Claude, Codex, Hermes, Antigravity, Pi };
Platform nativePlatform();
bool isTranslocated(std::string_view executable);
std::filesystem::path ownExecutable();
std::string harnessCommand(Harness harness);
struct Executables {
    std::filesystem::path mcp, engine;
};
// Adjacent installed helpers take precedence over the build-tree layout.
Executables executables(const std::filesystem::path& gui, Platform platform);
std::vector<std::string> registrationArgs(Harness harness, const std::string& mcp);
// POSIX shell or Windows PowerShell, suitable for pasting into a terminal.
std::string commandText(const std::string& executable, const std::vector<std::string>& args,
                        Platform platform);
// A batch file, rather than CRT quoting of a cmd /c command string. Percent
// expansion is escaped, delayed expansion is disabled, all arguments are quoted.
Result<std::string> windowsScript(const std::string& executable,
                                  const std::vector<std::string>& args);
std::filesystem::path findHarness(Harness harness, const std::function<bool()>& cancelled = {});
struct ProcessResult {
    unsigned exitCode = 0;
    std::string text;
};
// Non-UI thread only. Bounded output and lifetime; destroys the whole child tree.
// captureStderr=false keeps stdout intact for structural JSON replies.
Result<ProcessResult> runCaptured(const std::filesystem::path& executable,
                                  const std::vector<std::string>& args,
                                  const std::function<bool()>& cancelled = {},
                                  const std::string& input = {}, const std::string& searchPath = {},
                                  bool captureStderr = true);

Result<ProcessResult> registerHarness(Harness harness, const std::filesystem::path& executable,
                                      const std::string& mcp,
                                      const std::function<bool()>& cancelled = {});

// Removes an exported tree without following symlinks or Windows reparse points.
Status removeExportTree(const std::filesystem::path& path);

enum class Target { Missing, Skill, Link, Refuse };
Target inspectTarget(const std::filesystem::path& target);
// Copies or links to <parent>/<product slug>. Existing targets require explicit
// replacement, and ordinary files/directories are never replaced. Link removal
// never traverses the linked tree. Preparation precedes replacement. The optional
// publication operation supports deterministic rollback/failure checks.
Result<std::filesystem::path> exportSkill(
    const std::filesystem::path& source, const std::filesystem::path& parent, bool link,
    bool replace,
    std::function<Status(const std::filesystem::path&, const std::filesystem::path&)> publish = {});

// The user-level skill folders a harness scans, the first being where Connect
// links the skill. Claude Code: <$CLAUDE_CONFIG_DIR or ~/.claude>/skills.
// Codex: ~/.agents/skills, then its deprecated <$CODEX_HOME or ~/.codex>/skills.
// Hermes: <$HERMES_HOME or ~/.hermes>/skills; %LOCALAPPDATA%\hermes on Windows.
// Antigravity (agy): ~/.gemini/config/skills; %USERPROFILE%\.gemini\config\skills on Windows.
// Pi: <pi agent folder>/skills, then the shared ~/.agents/skills it also scans.
// Relative variable values are ignored. Empty when no home folder is known.
std::vector<std::filesystem::path> skillFolders(Harness harness, Platform platform,
                                                const std::function<std::string(const char*)>& env);
std::vector<std::filesystem::path> skillFolders(Harness harness);
// Pi's agent folder, holding its mcp.json, skills and managed-install bin:
// $PI_CODING_AGENT_DIR (a leading ~ expands to the home folder, as Pi does),
// else ~/.pi/agent (%USERPROFILE%\.pi\agent on Windows). Empty when unknown.
std::filesystem::path piAgentFolder(Platform platform,
                                    const std::function<std::string(const char*)>& env);
// Whether a Pi mcp.json names a server <product slug> under mcpServers. A
// missing or unreadable file names none (`pi mcp add` reports a bad file).
bool piConfigHasServer(const std::filesystem::path& mcpJson);
enum class SkillLink {
    Created,   // a new link to the bundled skill
    Current,   // already a link to the bundled skill
    Other,     // another skill or link of that name, left as it is
    Occupied,  // something that is not a skill, left as it is
};
struct SkillLinkResult {
    SkillLink outcome = SkillLink::Created;
    std::filesystem::path target;
};
// Links source as <first folder>/<product slug>, creating the folder, unless
// any of the folders already holds that name. Never replaces an existing entry.
Result<SkillLinkResult> linkSkill(const std::filesystem::path& source,
                                  const std::vector<std::filesystem::path>& folders);
}  // namespace supple::gui::help
