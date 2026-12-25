// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The files a project takes in: one list for the import dialog, the browser and
// the commands.
#pragma once

#include <filesystem>
#include <span>
#include <string_view>

namespace supple::engine {

struct ImportType {
    std::string_view extension;  // lower case, without its dot
    std::string_view name;       // "AIFF"
    bool midi = false;
};
std::span<const ImportType> importTypes();
// By the file's extension, in any case; null for one that is not offered. An audio
// file is read by its content all the same, whatever it is called.
const ImportType* importType(const std::filesystem::path& file);

}  // namespace supple::engine
