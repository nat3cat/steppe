// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "settings/appearance.h"
#include <supple/base/paths.h>

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"

namespace supple::gui {

namespace {

constexpr std::string_view kSchema = "supple.appearance/2.1";

class DesignButton final : public ui::Button {
  public:
    DesignButton(ui::Design design, bool bottom, std::function<void()> click)
        : Button("appearance." + std::string(ui::designName(design)),
                 std::string(ui::designTitle(design)), std::move(click)),
          preview_(ui::Theme::builtIn(design)),
          bottom_(bottom) {
        layout.width = ui::SizeRule::fraction();
        layout.height = ui::SizeRule::fraction();
    }

    void paint(ui::Canvas& c) override {
        const auto& t = c.theme();
        const auto& p = preview_;
        const auto b = bounds().inset(2);
        const bool current = t.design() == p.design();
        const bool paper = p.design() == ui::Design::Linen;
        const bool ion = p.design() == ui::Design::Ion;
        const bool warm = p.design() == ui::Design::Ochre;
        const auto r = t.radius("m");
        c.fillRound(b, r, p.color("ground"));
        c.strokeRound(b, r,
                      t.color(current     ? "accent"
                              : hovered() ? "ink"
                                          : "key-edge"),
                      current ? 2 : 1);
        if (focused()) c.strokeRound(b.inset(-2), r + 2, t.color("focus"));
        const float mini = b.h >= 155 ? 26.f : 0;
        const ui::Rect scene{b.x + 9, b.y + 10 + (bottom_ ? 0 : mini), b.w - 18, b.h - 60 - mini};
        if (scene.w > 29 && scene.h > 39) {
            if (mini && scene.w > 75) {
                const ui::Rect deck{scene.x, bottom_ ? scene.bottom() + 3 : scene.y - mini, scene.w,
                                    mini - 3};
                c.fillRound(deck, p.radius("s"), p.color("deck"));
                const float y = deck.y + deck.h / 2;
                const float x = deck.x + 6;
                const auto key = p.color(paper ? "ink" : "accent");
                const float display = deck.w - 64;
                const float playX = x;
                const ui::Rect play{playX, y - 6, ion ? 12.f : 15.f, 12};
                if (ion)
                    c.strokeRound(play, 6, key);
                else
                    c.fillRound(play, warm ? 2.f : paper ? 1.f : 3.f, key);
                ui::drawIcon(c, ui::Icon::Play, play, ion ? key : p.on(key), 10);
                const ui::Rect read{play.right() + 5, y - 7, display, 14};
                if (paper)
                    c.fillRect({read.x, read.bottom(), read.w, 1}, p.color("ink"));
                else
                    c.fillRound(read, ion ? 5 : 2, p.color("well"));
                c.text(read, "1.1.000", paper ? ui::Font::UiBold : ui::Font::MonoBold, 9,
                       p.color("accent"), ui::kCenter | ui::kMiddle);
                for (float offset : {-3, 1}) {
                    const ui::Rect meter{deck.right() - 31, y + offset, 26, 2};
                    c.fillRect(meter, p.color("well"));
                    c.fillRect({meter.x, meter.y, offset < 0 ? 18.f : 14.f, 2}, p.color("meter"));
                }
            }
            c.fillRound(scene, p.radius("s"), p.color("lane"));
            const float unit = scene.w / 12;
            const float h = (scene.h - 15) / 3;
            for (int i = 1; i < 12; ++i) {
                const float x = scene.x + unit * static_cast<float>(i);
                c.fillRect({x, scene.y + 2, 1, scene.h - 2}, p.color(i % 3 ? "grid-beat" : "grid"));
            }
            auto clip = [&](float pos, float length, float row, ui::Color dye, bool audio) {
                const ui::Rect tile{scene.x + pos * unit, scene.y + 10 + row * h, length * unit,
                                    h - 3};
                const auto style = ui::clipStyle(p, dye);
                const auto ink = style.content;
                const float radius = p.radius("clip") * 0.6f;
                c.fillRound(tile, radius, style.face);
                c.fillRect({tile.x + 1, tile.y + 1, tile.w - 2, 3}, style.title);
                c.strokeRound(tile, radius, style.rim);
                if (audio) {
                    for (float x = 2; x < tile.w - 2; x += 2) {
                        const float amp = (0.21f + 0.73f * std::abs(std::sin(x * 0.15f))) *
                                          (0.67f + 0.33f * std::sin(x * 7.3f)) * (tile.h - 5);
                        c.fillRect({tile.x + x, tile.y + 2 + (tile.h - amp) / 2, 1.3f, amp}, ink);
                    }
                } else {
                    constexpr int notes[] = {1, 2, 3, 2, 4, 3};
                    const float dx = (tile.w - 4) / 6;
                    if (dx > 1)
                        for (int i = 0; i < 6; ++i)
                            c.fillRect(
                                {tile.x + 2 + dx * static_cast<float>(i),
                                 tile.y + 4 + (tile.h - 5) * static_cast<float>(notes[i]) * 0.18f,
                                 dx - 1, 2},
                                ink);
                }
            };
            clip(0.3f, 5.5f, 0, p.color("track-teal"), false);
            clip(6, 5.7f, 0, p.color("track-teal"), false);
            clip(1.5f, 9.5f, 1, p.color("track-violet"), true);
            clip(0.3f, 4.1f, 2, p.color("track-orange"), false);
            clip(6.7f, 4.9f, 2, p.color("track-orange"), false);
            const float cursor = scene.x + 7.6f * unit;
            const auto accent = p.color("accent");
            c.fillRect({cursor - 0.8f, scene.y + 2, 1.6f, scene.h - 3}, accent);
            c.fillPath({{cursor - 4, scene.y}, {cursor + 4, scene.y}, {cursor, scene.y + 6}},
                       accent);
        }
        const ui::Rect label{b.x + 12, b.bottom() - 45, b.w - 24, 35};
        c.text(label, valueText(), ui::titleFace(p.design()), p.type("title"), p.color("ink"));
        if (current && label.w > 82) {
            const auto accent = p.color("accent");
            c.fillCircle({label.right() - 11, label.y + 17}, 9, accent);
            ui::drawIcon(c, ui::Icon::Check, {label.right() - 20, label.y + 8, 18, 18},
                         p.on(accent), 15);
        }
    }
    bool onKey(const ui::KeyEvent& e) override {
        if (e.key != SDLK_LEFT && e.key != SDLK_RIGHT) return Button::onKey(e);
        const auto& siblings = parent()->children();
        for (std::size_t i = 0; i < siblings.size(); ++i)
            if (siblings[i].get() == this) {
                const auto next =
                    (i + (e.key == SDLK_LEFT ? siblings.size() - 1 : 1)) % siblings.size();
                root()->focus(siblings[next].get());
                break;
            }
        return true;
    }

  private:
    ui::Theme preview_;
    bool bottom_;
};
}  // namespace

void openAppearance(ui::Root& root, std::function<void(ui::Design)> choose,
                    bool transportAtBottom) {
    auto content = std::make_unique<ui::Node>("appearance");
    content->layout.dir = ui::Layout::Dir::Column;
    content->layout.width = ui::SizeRule::fixed(814);
    content->layout.height = ui::SizeRule::fixed(288);
    content->layout.padding = ui::Insets::all(18);
    content->layout.gap = 14;
    auto& header = content->emplace<ui::Node>("appearance.header");
    header.layout.dir = ui::Layout::Dir::Row;
    header.layout.height = ui::SizeRule::fixed(30);
    header.layout.align = ui::Layout::Align::Center;
    auto& title = header.emplace<ui::Heading>("appearance.title", ui::Icon::Theme, "Appearance");
    title.layout.width = ui::SizeRule::fraction();
    auto& close =
        header.emplace<ui::Button>("appearance.close", "Close", [&root] { root.closePopup(); });
    close.icon = ui::Icon::Close;
    close.iconOnly = close.quiet = true;
    auto& row = content->emplace<ui::Node>("appearance.options");
    row.layout.dir = ui::Layout::Dir::Row;
    row.layout.gap = 10;
    ui::Node* active = nullptr;
    for (auto design : ui::kDesigns) {
        auto& button =
            row.emplace<DesignButton>(design, transportAtBottom, [&root, design, choose] {
                root.closePopup();
                choose(design);
            });
        if (design == root.theme().design()) active = &button;
    }
    root.openPopup(std::move(content), {}, ui::Placement::Center);
    root.focus(active);
}

std::filesystem::path Appearance::defaultFile(std::string_view slug) {
    if (const auto root = paths::config(); !root.empty()) return root / slug / "appearance.json";
    return {};
}

json::Loaded<Appearance> Appearance::load(const std::filesystem::path& file) {
    return json::loadConfig(
        file, kSchema, Appearance{},
        [](const json::Value& doc, Appearance& look, std::vector<Error>& problems) {
            auto text = [&](const char* key) -> std::optional<std::string> {
                const json::Value* v = doc.find(key);
                if (!v) return std::nullopt;
                return v->isString() ? v->asString() : std::string();
            };
            if (const auto name = text("design")) {
                if (const auto design = ui::designFrom(*name))
                    look.design = *design;
                else
                    problems.push_back(Error("appearance.design",
                                             "unknown design \"" + *name + "\"", "/design",
                                             "slate, linen, ion or ochre"));
            }
            if (const auto place = text("transport")) {
                look.transportAtBottom = *place == "bottom";
                if (*place != "bottom" && *place != "top")
                    problems.push_back(
                        Error("appearance.transport", "transport is top or bottom", "/transport"));
            }
        });
}

Status Appearance::save(const std::filesystem::path& file) const {
    if (file.empty()) return Error("appearance.file", "no config directory (HOME is not set)");
    return json::saveConfig(
        file, json::Value::object({{"schema", std::string(kSchema)},
                                   {"design", std::string(ui::designName(design))},
                                   {"transport", transportAtBottom ? "bottom" : "top"}}));
}

}  // namespace supple::gui
