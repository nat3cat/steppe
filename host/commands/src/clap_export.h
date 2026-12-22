// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A script as a CLAP plug-in of its own: a copy of the script player with the script in it
// (supple/script_export.hpp). The copy offers that one plug-in, under the script's id, and reads no
// library.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "supple/base/result.h"

namespace supple::dsp_commands::binary_export {
namespace fs = std::filesystem;

struct Exported {
    fs::path file;
    fs::path notices;  // the licences to ship with it
    std::int64_t bytes = 0;
};
// Copies the player at `player` into `folder`, as the plug-in `name`, with the library's script
// `script` in it. `id` names the plug-in in errors.
Result<Exported> writeClap(const fs::path& player, const std::string& id, const fs::path& folder,
                           const std::string& name, const std::string& script,
                           const std::string& source);

#if defined(__APPLE__)
// Copies the bundle, adds the payload, signs it and puts it in place of what is at `file`. The
// bytes written.
Result<std::int64_t> writeBundle(const fs::path& module, const fs::path& file,
                                 std::string_view payload);
#endif

}  // namespace supple::dsp_commands::binary_export
