// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The scene and clip arguments of the launcher's commands.
#pragma once

#include <string>
#include <vector>

#include "commands/command_helpers.h"

namespace supple::engine {

inline auto sceneIdArg() { return idArg("sc", "Scene"); }
inline auto clipIdArg() { return idArg("cl", "Clip"); }

// The scenes in column order.
std::vector<Id> scenesInOrder(const model::Session& s);

// As existing<T>, with what to do when there are none.
Result<Id> sceneArg(const model::Session& s, const std::string& text, const std::string& path);
Result<Id> clipArg(const model::Session& s, const std::string& text, const std::string& path);

}  // namespace supple::engine
