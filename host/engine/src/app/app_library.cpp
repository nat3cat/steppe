// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where the library folders are: the user's own, or inside a run's workdir.
#include "app/app_library.h"

#include <supple/product.h>
#include "supple/base/paths.h"

namespace supple::engine {
namespace {
struct Folder {
    std::filesystem::path AppOptions::* path;
    const char* name;
};
constexpr Folder kSettings[] = {{&AppOptions::chainDir, "chains"},
                                {&AppOptions::presetDir, "presets"},
                                {&AppOptions::templateDir, "track-templates"},
                                {&AppOptions::projectTemplateDir, "templates"}};
constexpr Folder kData[] = {{&AppOptions::renderPresetDir, "render-presets"},
                            {&AppOptions::scriptDir, "scripts"},
                            {&AppOptions::musicDir, "music-code"},
                            {&AppOptions::moduleDir, "modules"},
                            {&AppOptions::rackPresetDir, "rack-presets"}};
constexpr Folder kDiagnostics = {&AppOptions::diagnosticsDir, "diagnostics"};

void fill(AppOptions& options, const Folder& folder, const std::filesystem::path& parent) {
    if ((options.*folder.path).empty()) options.*folder.path = parent / folder.name;
}
}  // namespace

void useUserLibrary(AppOptions& options) {
    if (const auto root = paths::config(); !root.empty())
        for (const Folder& folder : kSettings) fill(options, folder, root / product::kSlug);
    const auto root = paths::data(true) / product::kSlug;
    for (const Folder& folder : kData) fill(options, folder, root);
}

void completeLibrary(AppOptions& options) {
    for (const Folder& folder : kSettings) fill(options, folder, options.workdir);
    for (const Folder& folder : kData) fill(options, folder, options.workdir);
    fill(options, kDiagnostics, options.workdir);
}
}  // namespace supple::engine
