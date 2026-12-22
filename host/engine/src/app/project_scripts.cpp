// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/project_scripts.h"
#include <algorithm>
#include "supple/commands/script_library.h"

namespace supple::engine {
namespace fs = std::filesystem;

ProjectScripts projectScripts(const fs::path& project, const std::string& mediaDir,
                              const fs::path& library) {
    ProjectScripts out;
    if (project.empty()) return out;
    std::error_code ec;
    const fs::path beside = fs::absolute(project, ec).parent_path();
    for (const auto& folder : {beside / "scripts", beside / mediaDir / "scripts"}) {
        const auto same = [&](const fs::path& other) {
            std::error_code unequal;
            return fs::equivalent(folder, other, unequal);
        };
        if (!fs::is_directory(folder, ec) || same(library) ||
            std::any_of(out.folders.begin(), out.folders.end(), same))
            continue;
        if (dsp_commands::nameable(folder))
            out.folders.push_back(folder);
        else
            out.warnings.push_back(
                {"project.scripts",
                 "the project's DSP scripts cannot be used: the script player cannot read a folder "
                 "with this character in its path: " +
                     std::string(1, dsp_commands::kFolderSeparator),
                 folder.string()});
    }
    const auto changed = dsp_commands::changedInLibrary(library, out.folders);
    if (changed.empty()) return out;
    std::string ids;
    for (const auto& id : changed) ids += (ids.empty() ? "" : ", ") + id;
    out.warnings.push_back({"project.scripts",
                            "your script library has other versions of the project's DSP scripts, "
                            "and those play: " +
                                ids,
                            library.string()});
    return out;
}

}  // namespace supple::engine
