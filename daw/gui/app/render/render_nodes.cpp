// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_nodes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <utility>

#include "supple/json/get.h"
#include "supple/model/objects.h"
#include "supple/views/track_layout.h"
#include "transport/transport_bar.h"

namespace supple::gui {

std::string RenderSpan::duration() const {
    char beats[32];
    std::snprintf(beats, sizeof beats, "%g", std::max(0., last - first));
    return "Length " + std::string(beats) + " beats · " + timeText(std::max(0., endSec - startSec));
}

RenderSpan renderSpan(const engine::EngineApp& app, const json::Value& settings) {
    const auto& s = app.head();
    const auto& loop = app.transport().loop();
    const auto bounds = json::text(settings, "bounds", "project");
    double first = 0, last = model::lastItemBeat(s);
    if (bounds == "loop" && loop.end > loop.start) {
        first = s.timeMap->beatAt(loop.start);
        last = s.timeMap->beatAt(loop.end);
    } else if (bounds == "custom") {
        first = json::number(settings, "start_beat");
        last = json::number(settings, "end_beat", last);
    }
    return {first, last, s.timeMap->secondsAt(first), s.timeMap->secondsAt(last)};
}

RangeStrip::RangeStrip(const model::Session& s, double start, double end)
    : Node("render.overview"), first_(start), last_(end) {
    layout.height = ui::SizeRule::fixed(72);
    std::map<model::Id, std::vector<Span>> tracks;
    for (const auto& e : s.items) {
        const auto& item = *e.value;
        auto extent = model::itemSpan(s, item);
        tracks[item.track].push_back({extent.startSec, extent.endSec});
        project_ = std::max(project_, extent.endSec);
    }
    for (const auto id : views::stripOrder(s)) {
        auto track = tracks.find(id);
        if (track == tracks.end()) continue;
        auto& spans = track->second;
        std::sort(spans.begin(), spans.end(),
                  [](const Span& a, const Span& b) { return a.start < b.start; });
        lanes_.push_back({s.tracks.find(id)->color, std::move(spans)});
    }
    visible = !lanes_.empty();
}

void RangeStrip::setRange(double first, double last, bool current) {
    const bool show = current && !lanes_.empty();
    if (show == visible && first_ == first && last_ == last) return;
    first_ = first;
    last_ = last;
    if (show != visible) {
        visible = show;
        relayout();
    }
    invalidate();
}

void RangeStrip::paint(ui::Canvas& c) {
    const auto b = bounds().inset(2);
    if (b.empty() || lanes_.empty()) return;
    const auto& t = c.theme();
    const auto scale = std::max({0.001, project_, last_, first_});
    const auto x = [&](double sec) {
        return b.x + static_cast<float>(std::clamp(sec / scale, 0., 1.)) * b.w;
    };
    const auto pitch = (b.h - 10) / static_cast<float>(lanes_.size());
    c.fillRound(b, t.radius("s"), t.color("field"));
    c.save();
    c.clip(b);
    for (std::size_t i = 0; i < lanes_.size(); ++i) {
        const auto& row = lanes_[i];
        const float y = b.y + 5 + pitch * static_cast<float>(i);
        const auto tint = t.trackColor(row.colour).value_or(t.color("channel"));
        float left = 0, right = 0;
        auto flush = [&] {
            if (right > left)
                c.fillRound({left, y, std::max(1.f, right - left - 1), std::max(1.f, pitch - 1.5f)},
                            std::max(0.f, std::min(1.5f, (pitch - 2) / 2)), tint);
        };
        for (const auto& span : row.spans) {
            const auto start = x(span.start);
            if (start > right + 1 || (start >= right && right - left >= 2)) {
                flush();
                left = start;
            }
            if (right == 0) left = start;
            right = std::max(right, x(span.end));
        }
        flush();
    }
    const auto a = x(first_), z = x(last_);
    const auto dim = t.color("ground").withAlpha(0.8f);
    c.fillRect({b.x, b.y, a - b.x, b.h}, dim);
    c.fillRect({z, b.y, b.right() - z, b.h}, dim);
    c.restore();
    if (z > a) {
        c.strokeRound({a, b.y, z - a, b.h}, t.radius("s"), t.color("accent"), 1.3f);
        c.fillRect({a, b.y, 5, 3}, t.color("accent"));
        c.fillRect({z - 5, b.y, 5, 3}, t.color("accent"));
    }
}

namespace {
bool wide(float width) { return width >= 1160; }
float columnWidth(float width) { return wide(width) ? std::floor((width - 1) / 2) : width; }
}  // namespace

RenderColumns::RenderColumns() : Node("render.columns") {
    layout.height = ui::SizeRule::content();
    for (const auto* key : {"render.selection", "render.encoding"}) {
        auto& side = emplace<ui::Node>(key);
        side.layout.dir = ui::Layout::Dir::Column;
        side.layout.gap = 6;
        side.layout.padding = ui::Insets::xy(17, 6);
    }
}

ui::Size RenderColumns::measure(const ui::Canvas& c, ui::Size available) {
    auto width = columnWidth(available.w);
    const auto a = children()[0]->measure(c, {width, available.h});
    const auto b = children()[1]->measure(c, {width, available.h});
    return {available.w, wide(available.w) ? std::max(a.h, b.h) : a.h + b.h};
}

void RenderColumns::arrange(const ui::Canvas& c, const ui::Rect& b) {
    setBounds(b);
    auto& first = *children()[0];
    auto& second = *children()[1];
    if (wide(b.w)) {
        const float width = columnWidth(b.w);
        first.arrange(c, {b.x, b.y, width, b.h});
        second.arrange(c, {b.x + width + 1, b.y, width, b.h});
    } else {
        const float h = first.measure(c, {b.w, b.h}).h;
        first.arrange(c, {b.x, b.y, b.w, h});
        second.arrange(c, {b.x, b.y + h, b.w, std::max(0.f, b.h - h)});
    }
}

void RenderColumns::paint(ui::Canvas& c) {
    const auto b = bounds();
    if (wide(b.w))
        c.fillRect({b.x + columnWidth(b.w), b.y + 10, 1, b.h - 20}, c.theme().color("rule"));
}

FileReview::FileReview() : Node("render.review") {
    layout.dir = ui::Layout::Dir::Row;
    layout.height = ui::SizeRule::fixed(92);
    layout.gap = 22;
    layout.padding = ui::Insets::xy(16, 5);
}

void FileReview::arrange(const ui::Canvas& c, const ui::Rect& r) {
    auto* last = find("render.results");
    children()[1]->visible = last && !last->valueText().empty();
    Node::arrange(c, r);
}

void FileReview::paint(ui::Canvas& c) {
    const auto b = bounds();
    c.fillRect(b, c.theme().color("field"));
    c.fillRect({b.x, b.y, b.w, 1}, c.theme().color("rule"));
}

SettingPair::SettingPair(const std::string& key, float firstWidth)
    : Node(key),
      first(renderRow(*this, key + ".first")),
      second(renderRow(*this, key + ".second")),
      firstWidth_(firstWidth) {
    layout.height = ui::SizeRule::content();
}

ui::Size SettingPair::measure(const ui::Canvas&, ui::Size room) {
    return {room.w, room.w < 550 ? 66.f : 30.f};
}

void SettingPair::arrange(const ui::Canvas& c, const ui::Rect& b) {
    setBounds(b);
    const bool stack = b.w < 550;
    first.arrange(c, {b.x, b.y, stack ? b.w : firstWidth_, 30});
    const float dx = stack ? 0 : firstWidth_ + 6;
    second.arrange(c, {b.x + dx, b.y + (stack ? 36.f : 0.f), b.w - dx, 30});
}

QueueList::QueueList() : Node("render.queue.list", ui::Role::List) {
    layout.dir = ui::Layout::Dir::Column;
    layout.height = ui::SizeRule::content();
    layout.gap = 8;
}

std::string QueueList::valueText() const {
    std::string result;
    for (const auto& child : children()) {
        if (const auto* group = dynamic_cast<ui::CommandRow*>(child.get())) {
            for (const auto& detail : group->children())
                if (detail->role() == ui::Role::Label) result += detail->valueText() + " ";
        } else
            result += child->valueText() + "\n";
    }
    return result;
}

ui::Label& renderCaption(ui::Node& parent, const std::string& id, const std::string& label,
                         float width) {
    auto& l = parent.emplace<ui::Label>(id, label, ui::Font::Ui, "caption", "ink-quiet");
    l.layout.width = ui::SizeRule::fixed(width);
    return l;
}

}  // namespace supple::gui
