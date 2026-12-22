// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Visual preferences shared by every project and window.
#pragma once

#include <filesystem>
#include <functional>
#include <string_view>

#include "supple/base/result.h"
#include "supple/json/config.h"
#include "supple/ui/theme.h"

namespace supple::ui {
class Root;
}

namespace supple::gui {

void openAppearance(ui::Root& root, std::function<void(ui::Design)> choose,
                    bool transportAtBottom = false);

struct Appearance {
    ui::Design design = ui::Design::Slate;
    bool transportAtBottom = false;
    ui::Theme theme() const { return ui::Theme::builtIn(design); }
    static std::filesystem::path defaultFile(std::string_view slug);
    static json::Loaded<Appearance> load(const std::filesystem::path& file);
    Status save(const std::filesystem::path& file) const;
};

}  // namespace supple::gui
