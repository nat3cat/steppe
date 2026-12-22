// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <chrono>
#include <filesystem>

namespace supple::sandbox {

// The work folder of a session started without one: a new one in the user's
// cache, <cache>/<slug>/sandbox/<start time>-<process>. Old ones are
// removed on the way (removeOldWorkdirs, 30 days).
std::filesystem::path defaultWorkdir();

// Removes the folders in `parent` named as defaultWorkdir() names them that
// nothing was written in since `unused` ago and that hold no presets. Anything
// else there stays.
void removeOldWorkdirs(const std::filesystem::path& parent, std::chrono::hours unused);

}  // namespace supple::sandbox
