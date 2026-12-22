// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An instance of its own for one test or picture, in this process.
#pragma once

#include <memory>
#include <optional>

#include "supple/commands/dsp.h"
#include "supple/host/instance.h"
#include "supple/json/value.h"

namespace supple::dsp_commands {

// With `patch` merged into its defaults. An error in the patch is about the argument "/patch".
Result<std::unique_ptr<host::Instance>> freshInstance(const Host& host,
                                                      const host::PluginInfo& info,
                                                      const std::optional<json::Value>& patch);

}  // namespace supple::dsp_commands
