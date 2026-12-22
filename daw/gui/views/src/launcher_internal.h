// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the launcher's pane and its header share (views library internal).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "supple/json/value.h"
#include "supple/ui/canvas.h"
#include "supple/ui/popup.h"
#include "supple/ui/theme.h"
#include "supple/views/scene_laying.h"

namespace supple::views {

// The ▶ of a clip or a scene.
void drawPlay(ui::Canvas& c, const ui::Rect& box, ui::Color color);
// The ▶ of one that plays.
void drawPlaying(ui::Canvas& c, const ui::Rect& box);
// A dashed outline (a queued launch): dashes of 4 with gaps of 3.
void strokeDashed(ui::Canvas& c, const ui::Rect& r, ui::Color color);

// Colour rows for a launcher object: the track colours and None.
std::vector<ui::MenuItem> colorItems(const ui::Theme& theme, const std::string& current,
                                     std::function<void(std::string)> pick);

// The laying's choices as the commands take them (scene.insert,
// arrangement.build).
void addLaying(json::Value& args, const SceneLaying& laying);

}  // namespace supple::views
