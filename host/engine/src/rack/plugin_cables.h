// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What every way of making a cable into a plug-in's parameter checks (rack.md#plug-ins).
#pragma once

#include <cstddef>
#include <string>

#include "supple/base/result.h"
#include "supple/model/session.h"

namespace supple::engine::detail {

// The cables into the parameters of a plugin module's `fx`.
std::size_t cablesInto(const model::Session& s, model::Id fx);
// Refuses `count` cables into one plug-in's parameters where the audio thread has room for fewer:
// the cable would look connected and do nothing.
Status checkPluginCables(const std::string& fx, std::size_t count, const std::string& path);

}  // namespace supple::engine::detail
