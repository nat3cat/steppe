// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// `<slug>-bridge --scan MODULE` and `--presets MODULE PLUGIN`: the process a plug-in file is read
// in (../src/scan.h, askReader()).
#include <filesystem>
#include <string>

namespace supple::host {

// Loads the module, writes the scan reply to the standard output and nothing else there: what
// the plug-in prints, from any thread and as it unloads, goes nowhere. The exit status.
int runScan(const std::filesystem::path& module);
// The same for the presets its discovery finds for one of its plug-ins.
int runPresets(const std::filesystem::path& module, const std::string& plugin);

}  // namespace supple::host
