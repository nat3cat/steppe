// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: VST3 bundles: opened once for the life of the process, and read for the scan.
#pragma once

#include <filesystem>
#include <memory>
#include <vector>

#include "public.sdk/source/vst/hosting/module.h"
#include "supple/base/result.h"
#include "supple/host/scan.h"

namespace supple::host {

// A module stays loaded for the life of the process once opened (scan or
// instance), and is never unloaded, not even at exit: modules can bind to
// each other's GNU-unique symbols (two plugins built with the same fmt), so
// unloading one leaves the other calling unmapped code — a crash at exit
// seen with two locally built plugins. Hosts commonly keep VST3 modules
// loaded for the same reason.
std::shared_ptr<VST3::Hosting::Module> moduleFor(const std::filesystem::path& path);

Result<std::vector<PluginInfo>> scanVst3Module(const std::filesystem::path& path);
std::vector<std::filesystem::path> defaultVst3SearchPath();

}  // namespace supple::host
