// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render commands (engine.md §3), one implementation over the resolved
// render settings (ADR-0055).
#pragma once

#include <string_view>
#include <vector>

#include "supple/cmd/bus.h"

namespace supple::engine {

// The codes render.mix, .stems, .regions or .dry-run answers.
std::vector<cmd::ErrorSpec> renderErrors(std::string_view which);

void registerRenderCommands(cmd::Registry& registry);
void registerRenderAuditionCommand(cmd::Registry& registry);
void registerRenderQueueCommands(cmd::Registry& registry);
// render.settings and render.preset.*.
void registerRenderSettingsCommands(cmd::Registry& registry);

}  // namespace supple::engine
