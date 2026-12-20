// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <functional>
#include <memory>

#include "supple/ui/node.h"

namespace supple::gui {
class AppActions;

// A child of the lanes. The space between its buttons still accepts the
// normal seek, marquee and file drop gestures at the pointer's time.
std::unique_ptr<ui::Node> emptyArrangement(AppActions& actions, std::function<void()> addTrack);

}  // namespace supple::gui
