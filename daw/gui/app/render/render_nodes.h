// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render dialog's own widgets.
#pragma once

#include <string>
#include <vector>

#include "supple/engine/app.h"
#include "supple/json/value.h"
#include "supple/ui/forms.h"
#include "supple/ui/node.h"
#include "supple/ui/widgets.h"

namespace supple::gui {

// The part of a version's arrangement the settings' bounds render, in beats and
// in seconds by the same map.
struct RenderSpan {
    double first = 0, last = 0, startSec = 0, endSec = 0;
    std::string duration() const;  // "Length 16 beats · 0:08.000"
};
RenderSpan renderSpan(const engine::EngineApp& app, const model::Session& s,
                      const json::Value& settings);

// A time-accurate miniature of the arrangement with the range on it. Not for a
// performance or regions, whose files have timelines of their own.
class RangeStrip : public ui::Node {
  public:
    explicit RangeStrip(const model::Session& s);
    void show(const model::Session& s);
    void setRange(double first, double last);
    void paint(ui::Canvas& c) override;

  private:
    struct Span {
        double start, end;
    };
    struct Lane {
        std::string colour;
        std::vector<Span> spans;
    };
    std::vector<Lane> lanes_;
    double project_ = 0, first_ = 0, last_ = 0;
};

// The dialog's two groups of settings, side by side when there is room, in one
// scroll view, traversal order and set of controls at both sizes.
class RenderColumns : public ui::Node {
  public:
    RenderColumns();
    ui::Node& selection() { return *children()[0]; }
    ui::Node& encoding() { return *children()[1]; }
    ui::Size measure(const ui::Canvas& c, ui::Size available) override;
    void arrange(const ui::Canvas& c, const ui::Rect& b) override;
    void paint(ui::Canvas& c) override;
};

// The preview and the last render's files, each with its own scroll position;
// the second only once there are some.
class FileReview : public ui::Node {
  public:
    FileReview();
    void arrange(const ui::Canvas& c, const ui::Rect& r) override;
    void paint(ui::Canvas& c) override;
};

// Two groups of controls on one line, or on two where they do not fit: a label
// stays with its value.
class SettingPair : public ui::Node {
  public:
    SettingPair(const std::string& key, float firstWidth);
    ui::Size measure(const ui::Canvas&, ui::Size room) override;
    void arrange(const ui::Canvas& c, const ui::Rect& b) override;
    ui::Node& first;
    ui::Node& second;

  private:
    float firstWidth_;
};

// The render queue's entries; valueText() is all their words.
class QueueList : public ui::Node {
  public:
    QueueList();
    std::string valueText() const override;
};

inline ui::Node& renderRow(ui::Node& parent, const std::string& id, float height = 30) {
    return ui::addRow(parent, id, height, 6);
}
ui::Label& renderCaption(ui::Node& parent, const std::string& id, const std::string& label,
                         float width = 110);

}  // namespace supple::gui
