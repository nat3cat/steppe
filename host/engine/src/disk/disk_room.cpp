// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "disk/disk_room.h"

#include <cmath>
#include <system_error>

namespace supple::engine {

std::optional<std::string> shortOfRoom(std::filesystem::path folder, double bytes) {
    std::error_code ec;
    while (!std::filesystem::exists(folder, ec) && folder.has_relative_path())
        folder = folder.parent_path();
    const auto space = std::filesystem::space(folder, ec);
    if (ec || bytes <= static_cast<double>(space.available)) return std::nullopt;
    const auto gigabytes = [](double n) { return std::to_string(std::llround(n / 1e9)); };
    return "takes about " + gigabytes(bytes) + " GB and " + folder.string() + " has " +
           gigabytes(static_cast<double>(space.available)) + " GB free";
}

}  // namespace supple::engine
