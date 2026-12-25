// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Whether a long file fits, asked before hours go into making it.
#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace supple::engine {

// What is wrong when `bytes` more do not fit on the disk `folder` is on (or will
// be on): "takes about 12 GB and /music has 3 GB free". None when they do, and
// when the disk does not say.
std::optional<std::string> shortOfRoom(std::filesystem::path folder, double bytes);

}  // namespace supple::engine
