// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A script as a C++ project of the plug-in template that builds the same plug-in: the framework and
// the suite from the export kit staged beside the stock plug-ins (plugins/suite/CMakeLists.txt),
// the script verbatim, and the product's files made from the kit's (plugins/suite/export).
#pragma once

#include <filesystem>
#include <string>

#include "supple/base/result.h"
#include "supple/script_program.hpp"

namespace supple::dsp_commands::exporting {

enum class License { Mit, Gpl3 };

// Writes the project for `program`, compiled from `source`, the library's script `name`, into the
// folder `dest`, which must be new or empty.
Status writeProject(const std::filesystem::path& dest, const std::string& name,
                    const std::string& source, const scriptc::Program& program, License license);

}  // namespace supple::dsp_commands::exporting
