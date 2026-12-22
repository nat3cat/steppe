// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "arrange/empty_arrangement.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "shell/app_actions.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {

// The blank canvas is the only place these illustrations appear. All four
// use a small set of amplitudes sampled in design units, at the real scale.
float bell(float x) { return std::exp(-x * x); }

void sunset(ui::Canvas& c, ui::Rect b) {
    const auto& t = c.theme();
    const auto paper = t.color("parchment"), sun = t.color("accent"), earth = t.color("ground");
    const float cx = b.x + b.w / 2;
    const float half = std::min(b.w / 2, 236.f);
    const float height = std::min(b.h, 0.72f * half);
    const float y = b.bottom() - height * 0.10f;
    const float r = height * 0.32f;
    ui::Point centre{cx + half * 0.16f, y - height * 0.55f};
    c.gradient({centre.x - r, centre.y - r, 2 * r, 2 * r}, r, paper, sun);
    for (int i = 0; i < 7; ++i) {
        const float k = static_cast<float>(i);
        c.fillRect({centre.x - r, centre.y - 0.22f * r + 0.17f * r * k, 2 * r, 0.55f + k * 0.22f},
                   earth);
    }
    // Overlapping ridges. A shared envelope brings all four layers to a
    // single point at the horizon on each side.
    std::vector<ui::Point> edge;
    edge.reserve(161);
    for (int layer = 0; layer < 4; ++layer) {
        edge.clear();
        const float z = static_cast<float>(layer) / 3;
        const auto colour = paper.toward(sun, std::min(1.f, 0.48f + z));
        for (int k = -80; k <= 80; ++k) {
            const float x = static_cast<float>(k) / 80;
            const float u = x - z * 0.35f;
            const float shape = (0.23f + 0.32f * bell((u + 0.3f) * 4) +
                                 0.22f * bell((u - 0.36f) * 6) + 0.17f * bell(8 * (u + 0.74f)) +
                                 0.036f * std::sin(25 * u + z * 6) + 0.015f * std::cos(47 * u)) *
                                (1 - x * x);
            edge.push_back({cx + x * half, y - height * shape * (1 - 0.79f * z)});
        }
        c.fillPath(edge, colour.toward(earth, 0.29f + 0.57f * z));
        c.strokePath(edge, colour.withAlpha(0.86f - 0.19f * z), 1.2f, false);
    }
    c.line({cx - half, y}, {cx + half, y}, sun.withAlpha(0.8f));
    for (int i = -38; i <= 38; ++i) {
        const float f = static_cast<float>(i) / 40;
        const float x = cx + half * f;
        c.line({x, y + 3}, {x, y + (i % 4 == 0 ? 9.f : 5.f)}, paper.withAlpha((1 - f * f) * 0.55f));
    }
}

void pulse(ui::Canvas& c, ui::Rect b) {
    const auto& t = c.theme();
    const float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    const float half = std::min(b.w / 2, 260.f);
    const float peak = b.h * 0.48f;
    const int bins = static_cast<int>(half / 5);
    for (int i = -bins; i <= bins; ++i) {
        const float x = static_cast<float>(i) / static_cast<float>(bins);
        const float a = 0.86f * bell(9 * (x + 0.06f)) + 0.45f * bell(6 * (x - 0.20f)) +
                        0.72f * bell(10 * (x + 0.49f)) + 0.42f * bell(9 * (x - 0.53f)) +
                        0.19f * bell(11 * (x + 0.75f));
        const float h = 1.5f + peak * a * (0.8f + 0.2f * std::cos(31 * x));
        const float u = cx + half * x;
        const auto col = t.color("track-violet").toward(t.color("accent"), a);
        c.fillRound({u - 1.5f, cy - h, 3, h * 2}, 1.5f, col.withAlpha(1 - 0.67f * x * x));
        if (h > 4)
            c.fillRound({u - 1.5f, cy - h - 6, 3, 3}, 1.5f, t.color("accent").withAlpha(0.7f));
    }
}

void contours(ui::Canvas& c, ui::Rect b) {
    const auto& t = c.theme();
    const bool paper = t.design() == ui::Design::Linen;
    if (t.design() == ui::Design::Ochre) return sunset(c, b);
    if (t.design() == ui::Design::Ion) return pulse(c, b);
    const auto foreground = t.color("accent");
    const auto back = t.color(paper ? "ink" : "track-blue");
    const int voices = paper ? 10 : 19;
    const float x = b.x + b.w / 2;
    const float y = b.y + b.h * 0.61f;
    const float span = std::min(b.w, paper ? 395.f : 530.f);
    const float peak = std::min(b.h, span * 0.28f) * 0.75f;
    std::vector<ui::Point> points;
    points.reserve(201);
    for (int i = 0; i < voices; ++i) {
        points.clear();
        const float q = static_cast<float>(i) / static_cast<float>(voices - 1);
        const float phase = q - 0.5f;
        for (int k = -100; k <= 100; ++k) {
            const float a = static_cast<float>(k) / 100;
            const float u = a - phase * 0.23f;
            const float wave = 0.64f * bell(6 * (u + 0.27f)) + 0.92f * bell(5 * (u - 0.16f)) +
                               0.40f * bell(7 * (u - 0.51f)) + 0.24f * bell(8 * (u + 0.65f));
            const float relief = paper ? wave * (0.7f + 0.3f * std::cos(16 * u))
                                       : wave * (0.38f + 0.53f * std::cos(14 * u + q * 4) +
                                                 0.20f * std::sin(27 * u - 3 * q));
            points.push_back(
                {x + a * span / 2, y + phase * peak * 0.35f - peak * relief * (1 - q * 0.45f)});
        }
        const auto line = back.toward(foreground, q);
        c.strokePath(points, line.withAlpha(paper ? 0.54f : 0.24f + q * 0.57f), paper ? 1.2f : 1.f,
                     false);
    }
}

class EmptyArrangement final : public ui::Node {
  public:
    EmptyArrangement(AppActions& actions, std::function<void()> addTrack) : Node("arrange.empty") {
        clipsChildren = true;
        auto& add = emplace<ui::Button>("arrange.empty.add", "Add track", std::move(addTrack));
        add.primary = true;
        add.icon = ui::Icon::Plus;
        add.hint.name = "Add a channel";
        auto fileAction = [&](const char* id, const char* label, ui::Icon symbol) {
            if (!actions.registry().find(id)) return;
            auto& key = emplace<ui::Button>(std::string("arrange.empty.") + id, label,
                                            [&actions, id] { actions.invoke(id); });
            key.icon = symbol;
            key.hint.action = id;
        };
        fileAction("ui.file.import", "Import", ui::Icon::Import);
        fileAction("ui.file.open", "Open project", ui::Icon::Folder);
    }
    void arrange(const ui::Canvas& c, const ui::Rect& b) override {
        setBounds(b);
        const bool roomy = b.h >= 266 && b.w > 280;
        const bool usable = b.h >= 100 && b.w >= 165;
        const float centre = std::round(b.x + b.w / 2);
        const float base = std::round(b.y + b.h / 2) + (roomy ? 35.f : -21.f);
        art_ = roomy ? ui::Rect{b.x + 16, base - 146, b.w - 32, 116} : ui::Rect{};
        title_ = usable ? ui::Rect{b.x + 8, base - 12, b.w - 16, 34} : ui::Rect{};
        const float count = static_cast<float>(children().size());
        const bool compact = b.w < 390;
        const float w = compact ? 40 : std::min(135.f, std::floor((b.w - 48) / count));
        const float gap = 8;
        float left = std::round(centre - (w * count + gap * (count - 1)) / 2);
        for (const auto& item : children()) {
            auto& key = static_cast<ui::Button&>(*item);
            key.visible = usable;
            key.iconOnly = compact;
            key.arrange(c, {left, base + 34, w, 34});
            left += w + gap;
        }
    }
    void paint(ui::Canvas& c) override {
        if (title_.empty()) return;
        const auto& t = c.theme();
        c.fillRect(bounds(), t.color("ground").withAlpha(0.68f));
        if (!art_.empty()) contours(c, art_);
        const bool tiny = title_.w < 245;
        c.text(title_, tiny ? "Drop files here" : "Drop audio or MIDI here",
               ui::titleFace(t.design()), t.type(tiny || title_.w < 360 ? "title" : "display"),
               t.color("ink"), ui::kCenter | ui::kMiddle);
    }

  private:
    ui::Rect title_, art_;
};

}  // namespace

std::unique_ptr<ui::Node> emptyArrangement(AppActions& actions, std::function<void()> addTrack) {
    return std::make_unique<EmptyArrangement>(actions, std::move(addTrack));
}

}  // namespace supple::gui
