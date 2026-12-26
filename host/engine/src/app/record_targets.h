// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include "supple/engine/realtime.h"
#include "supple/model/session.h"

namespace supple::engine {
// What recording `session` now writes: a target for every armed track with an input and every
// armed master, each with a file in `folder` whose name nothing there uses. `midiPorts`: the
// device's MIDI inputs, in its order.
std::vector<RecordTarget> recordTargets(const model::Session& session,
                                        const std::filesystem::path& folder,
                                        const std::vector<std::string>& midiPorts);
// The same without the files.
std::vector<RecordTarget> armedTargets(const model::Session& session,
                                       const std::vector<std::string>& midiPorts);
}  // namespace supple::engine
