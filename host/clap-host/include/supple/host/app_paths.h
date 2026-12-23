// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where the running application keeps what it ships: its stock plug-ins, skill and fonts.
#pragma once

#include <filesystem>
#include <optional>
#include <vector>

namespace supple::host {

// The stock plugins that ship with the running binary, when the folder exists:
// installed, plugins/clap beside it (Windows), ../PlugIns/CLAP (macOS bundle) or
// ../lib/<slug>/plugins (Linux); in a build tree, build/<preset>/plugins/clap,
// two folders above daw/gui/ and host/engine/. The apps search it before
// defaultSearchPath(), so an older stock copy in ~/.clap never wins.
std::optional<std::filesystem::path> stockPluginDir();
// The private CLAPs which implement the IDs in saved projects. They stay
// separate from the stock copies offered to other hosts.
std::optional<std::filesystem::path> sessionPluginDir();
// Preserve explicit entries, then add the stock folder, session readers,
// the installed Script Player and defaultSearchPath(), in that order.
// Build trees already stage the player in the stock folder.
void appendAppPluginPaths(std::vector<std::filesystem::path>& paths);
// The agent skill (the folder holding SKILL.md) that ships with the running
// binary, found as stockPluginDir() is: skill beside it (Windows),
// ../Resources/skill (macOS bundle), ../share/<slug>/skill (Linux), or
// build/<preset>/skill, the build's copy of the repository's skill/.
std::optional<std::filesystem::path> skillDir();
// The interface fonts, beside the skill (../share/<slug>/fonts on Linux), or
// build/<preset>/fonts, the build's copy of assets/fonts/.
std::optional<std::filesystem::path> fontsDir();

}  // namespace supple::host
