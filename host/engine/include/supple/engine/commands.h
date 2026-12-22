// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine's commands (session-model §7): project.*, track.*, item.*, midi.*, fx.*, render.mix,
// history.*, session.describe and the rest.
#pragma once

#include <string>
#include "supple/cmd/bus.h"
#include "supple/model/session.h"

namespace supple::engine {

void registerEngineCommands(cmd::Registry& registry);
// Shared by project validation and the dispatcher. Copy to add GUI commands.
const cmd::Registry& engineCommands();

// A session as compact text, for a reader that pays for every word (session.describe).
std::string describeSession(const model::Session& s);

}  // namespace supple::engine
