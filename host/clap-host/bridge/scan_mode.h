// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// `<slug>-bridge --scan MODULE`: the process a plug-in file is read in (scan.h, supervise()).
#include <filesystem>

namespace supple::host {

// Loads the module, writes the scan reply to the standard output and nothing else there: what
// the plug-in prints, from any thread and as it unloads, goes nowhere. The exit status.
int runScan(const std::filesystem::path& module);

}  // namespace supple::host
