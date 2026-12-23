// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace supple::mcp {
// The shell command that opens the app belonging to `proxy`, this program's own
// file: beside it when installed, in the same build tree otherwise. Empty when
// there is no app there. `args` are the app's.
std::string startCommand(const std::filesystem::path& proxy, const std::vector<std::string>& args);
}  // namespace supple::mcp
