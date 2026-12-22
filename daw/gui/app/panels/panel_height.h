// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How tall a resizable dock (the mixer, the MIDI editor) may be: what its
// parent column has left once the siblings with a height of their own (the
// other docks) and a strip of the shell (transport, a little arrange) are kept.
// Docks re-apply it every sync so a stored preference survives a smaller window
// or a taller neighbour.
#pragma once

#include <algorithm>

#include "supple/ui/node.h"

namespace supple::gui {

// The main workspace budgets open docks together on every layout pass.
// A standalone panel uses its parent's remaining height instead.
class DockSlot : public ui::Node {
  public:
    using ui::Node::Node;
    float allowance = 4000;
};

inline constexpr float kMinShellHeight = 120;

inline float maxPanelHeight(const ui::Node* panel, float minimum,
                            float minShellHeight = kMinShellHeight) {
    const ui::Node* parent = panel ? panel->parent() : nullptr;
    if (const auto* page = dynamic_cast<const DockSlot*>(parent))
        return std::max(minimum, page->allowance);
    if (!parent || parent->bounds().h <= 0) return 4000;
    float others = 0;
    for (const auto& sibling : parent->children())
        if (sibling.get() != panel && sibling->visible &&
            sibling->layout.height.kind != ui::SizeRule::Kind::Fraction)
            others += sibling->bounds().h;
    return std::max(minimum, parent->bounds().h - others - minShellHeight);
}

}  // namespace supple::gui
