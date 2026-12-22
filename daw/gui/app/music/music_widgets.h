// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/cmd/bus.h>
#include <supple/ui/popup.h>
#include <supple/ui/widgets.h>
#include <functional>
#include <string>
#include <utility>
#include "music/music_text.h"

namespace supple::gui::music_ui {
using ui::SizeRule;
using Dir = ui::Layout::Dir;
inline const cmd::Origin kOrigin{cmd::Origin::Type::Ui, "music", {}};

inline void enable(ui::Node& node, bool on) {
    if (node.enabled == on) return;
    node.enabled = on;
    node.invalidate();
}
inline ui::MenuItem menuEntry(std::string text, std::function<void()> run, bool enabled = true) {
    ui::MenuItem item;
    item.label = std::move(text);
    item.run = std::move(run);
    item.enabled = enabled;
    return item;
}
inline ui::Node& row(ui::Node& in, const char* id, float height, float gap = 8) {
    auto& node = in.emplace<ui::Node>(id);
    node.layout.dir = Dir::Row;
    node.layout.height = SizeRule::fixed(height);
    node.layout.gap = gap;
    return node;
}
inline ui::Label& label(ui::Node& in, const std::string& id, const std::string& text,
                        bool bold = false) {
    return in.emplace<ui::Label>(id, text, bold ? ui::Font::UiBold : ui::Font::Ui, "small",
                                 bold ? "ink" : "ink-quiet");
}
inline ui::Button& button(ui::Node& in, const std::string& id, const std::string& text,
                          std::function<void()> callback, float width = 0) {
    auto& node = in.emplace<ui::Button>(id, text, std::move(callback));
    if (width > 0) node.layout.width = SizeRule::fixed(width);
    return node;
}
}  // namespace supple::gui::music_ui
