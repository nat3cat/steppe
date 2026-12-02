// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The look the user picked (gui.md §7): dark or light, and the accent colour
// (tangerine by default). Kept in <config>/<slug>/appearance.json
// (supple.appearance/1.0); the View menu's theme entries change and save it.
#pragma once

#include <filesystem>
#include <string_view>

#include "supple/base/result.h"
#include "supple/ui/theme.h"

namespace supple::gui {

struct Appearance {
    bool dark = true;
    ui::Accent accent = ui::kDefaultAccent;

    ui::Theme theme() const { return dark ? ui::Theme::dark(accent) : ui::Theme::light(accent); }
    static std::filesystem::path defaultFile(std::string_view slug);
    // The saved choice; the defaults when the file is missing or unreadable.
    static Appearance load(const std::filesystem::path& file);
    Status save(const std::filesystem::path& file) const;
};

}  // namespace supple::gui
