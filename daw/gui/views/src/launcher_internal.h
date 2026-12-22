// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the launcher's pane and its header share (views library internal).
#pragma once

#include "supple/json/value.h"
#include "supple/ui/canvas.h"
#include "supple/ui/node.h"
#include "supple/views/scene_laying.h"

namespace supple::views {

class ArrangeView;

// How far a press travels before it is a drag.
inline constexpr float kDragStart = 4;

// The ▶ of a clip or a scene.
void drawPlay(ui::Canvas& c, const ui::Rect& box, ui::Color color);
// The ▶ of one that plays, on a solid backing that holds it apart from the
// clip's colour.
void drawPlaying(ui::Canvas& c, const ui::Rect& box);
// A dashed outline (a queued launch): dashes of 4 with gaps of 3.
void strokeDashed(ui::Canvas& c, const ui::Rect& r, ui::Color color);

// The laying's choices as the commands take them (scene.insert,
// arrangement.build).
void addLaying(json::Value& args, const SceneLaying& laying);

// Lay out scenes…: the scenes in column order, each with a check and its bars,
// a start bar and the laying's two checks. A refusal shows in the dialog,
// which stays open. `owner` is in the root it opens over.
void openLayOutDialog(ui::Node& owner, ArrangeView& view);

}  // namespace supple::views
