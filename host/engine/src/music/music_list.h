// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#pragma once

#include "commands/command_helpers.h"

namespace supple::engine::music_code {
// The caller validates a generated item or automation item in this snapshot.
json::Value readScore(const model::Session& song, Id id);
void registerList(cmd::Registry& registry);
}  // namespace supple::engine::music_code
