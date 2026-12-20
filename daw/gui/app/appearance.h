// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A single application-wide interface choice, independent of the project.
#pragma once

#include <filesystem>
#include <functional>
#include <string_view>

#include "supple/base/result.h"
#include "supple/ui/theme.h"

namespace supple::ui {
class Root;
}

namespace supple::gui {

void openAppearance(ui::Root& root, std::function<void(ui::Design)> choose);

struct Appearance {
    ui::Design design = ui::Design::Slate;
    ui::Theme theme() const { return ui::Theme::builtIn(design); }
    static std::filesystem::path defaultFile(std::string_view slug);
    // The saved choice; the defaults when the file is missing or unreadable.
    static Appearance load(const std::filesystem::path& file);
    Status save(const std::filesystem::path& file) const;
};

}  // namespace supple::gui
