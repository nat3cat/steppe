// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "transport_deck.h"
#include "supple/ui/root.h"
#include "supple/views/tcp_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace supple::gui {
namespace {

constexpr int kMiddle = ui::kCenter | ui::kMiddle;

void digits(ui::Canvas& c, const ui::Rect& b, std::string_view value, std::string_view caption,
            float size, ui::Color colour) {
    if (b.empty()) return;
    const auto& t = c.theme();
    const bool captioned = b.h >= 36;
    if (caption == "METER" && b.w < 42) caption = "SIG";
    const auto font = t.design() == ui::Design::Linen ? ui::Font::UiBold : ui::Font::MonoBold;
    if (captioned)
        c.text({b.x, b.y + (b.h - 37) / 2, b.w, 14}, caption,
               t.design() == ui::Design::Ion ? ui::Font::Mono : ui::Font::UiBold, t.type("micro"),
               t.color("ink-quiet"), kMiddle);
    const auto w = c.textWidth(value, font, size);
    if (w > b.w - 11) size = std::max(9.f, std::floor(size * (b.w - 11) / std::max(1.f, w)));
    c.text({b.x, b.y + (captioned ? 7 : 0), b.w, b.h}, value, font, size, colour, kMiddle);
}

}  // namespace

Counter::Counter(std::string id, std::string value, std::string caption, bool primary)
    : Label(std::move(id), std::move(value)), caption_(std::move(caption)), primary_(primary) {
    layout.width = ui::SizeRule::fraction();
}

void Counter::paint(ui::Canvas& c) {
    const auto& t = c.theme();
    const bool full = bounds().h >= 36;
    digits(c, bounds(), text(), caption_, full ? (primary_ ? 22.f : 18.f) : 14.f,
           t.color(primary_ ? "accent" : "ink"));
}

void drawTempoField(ui::Canvas& c, const ui::Rect& b, std::string_view caption,
                    std::string_view value, bool hover, bool pressed, bool focus,
                    const std::string& indicator) {
    const auto& t = c.theme();
    if (hover || pressed || !indicator.empty())
        c.fillRound(b.inset(2), t.radius("s"),
                    indicator.empty() ? t.color(pressed ? "selection" : "hover")
                                      : t.color(indicator).withAlpha(0.16f));
    if (focus) c.strokeRound(b.inset(1), t.radius("s"), t.color("focus"));
    digits(c, b, value, caption, b.h >= 36 ? 18.f : 14.f,
           t.color(indicator.empty() ? "ink" : indicator));
}

TransportDeck::TransportDeck() : Node("transport") {
    layout.height = ui::SizeRule::fixed(66);
    clipsChildren = true;
}

void TransportDeck::arrange(const ui::Canvas& c, const ui::Rect& b) {
    setBounds(b);
    const bool ion = c.theme().design() == ui::Design::Ion;
    const float w = b.w, cy = b.y + b.h / 2;
    const bool compact = w < 570, small = w < 850, wide = w >= 1200;
    // Give resizing priority to the keys, counters and play rate. Expand
    // them gradually so a wider display never costs a visible tool.
    const float expansion = std::clamp((w - 570) / 810, 0.f, 1.f);
    auto scale = [expansion](float a, float z) { return std::round(a + (z - a) * expansion); };
    const float pad = scale(6, 14), gap = scale(2, 4), between = scale(6, 14);
    const float count = static_cast<float>(keys.size());
    const float playExtra = scale(5, 10), groupGap = scale(4, 12);
    // Keep both counters, all keys, signature and tempo on one axis even
    // at minimum width. Only the rate readout folds under its dial.
    const float key =
        compact ? std::clamp(std::floor((w - 312) / count), 14.f, 25.f) : scale(25, 34);
    const float bankWidth = key * count + (count - 1) * gap + playExtra + groupGap;
    // Reserve the longest playrate even when stopped at 1.0. A rate
    // gesture must neither shift the deck nor hide the last decimals.
    const float knob = scale(22, 30);
    const float valueWidth =
        std::ceil(c.textWidth("0.0000", ui::Font::Mono, c.theme().type("small")));
    const float dial = compact ? valueWidth : std::max(knob + 5 + valueWidth, scale(61, 81));
    const float available = w - 2 * pad;
    const float fixed = bankWidth + dial + 2 * between;
    const bool metered = w >= 730;
    const float meterReserve = metered ? between + 102 : 0;
    const float minScreen = std::min(available - fixed - meterReserve, scale(254, 324));
    float spare = std::max(0.f, available - fixed - minScreen);
    const float renderWidth = render && w >= 1030 ? (w >= 1290 ? 96 : 36) : 0;
    if (renderWidth) spare -= renderWidth + between;
    // Let the project card grow up to the track column without pushing
    // the shared display past centre when the window has room for it.
    const float maxScreen = scale(316, 407);
    const float target = std::clamp(std::floor((w - maxScreen) / 2) - pad - bankWidth - between,
                                    166.f, views::TcpRowGeometry::kWidth);
    const float projectWidth = w >= 948 ? std::min(target, std::max(0.f, spare - meterReserve)) : 0;
    spare -= projectWidth;
    const float meterWidth = metered ? std::min(224.f, spare - between) : 0;
    if (metered) spare -= meterWidth + between;
    const float screenWidth = std::min(maxScreen, minScreen + std::max(0.f, spare));
    const float free = std::max(0.f, spare - (screenWidth - minScreen));
    const float panelHeight = small ? 40 : wide ? 50 : 46;
    const float keyHeight = small ? 30 : wide ? 38 : 34;
    const float y = cy - panelHeight / 2;
    const float keyY = cy - keyHeight / 2;
    auto place = [&](ui::Node* child, ui::Rect rect) {
        if (!child) return;
        child->visible = !rect.empty();
        child->arrange(c, rect);
    };
    projectBox_ = {b.x, b.y, projectWidth, b.h};
    if (projectWidth > 0) {
        const float left = b.x + pad, offset = open ? 36 : 0;
        const float room = projectWidth - pad - offset - (save ? 38 : 10);
        place(open, {left, cy - 16, 30, 32});
        place(project, {left + offset, cy - 22, room, 24});
        place(branch, {left + offset + 18, cy + 2, room - 18, 17});
        place(save, {b.x + projectWidth - 36, cy - 16, 30, 32});
    } else {
        place(open, {});
        place(project, {});
        place(branch, {});
        place(save, {});
    }

    const float left = b.x + pad + projectWidth + bankWidth + between;
    const float centre = b.x + std::floor((w - screenWidth) / 2);
    const float start = std::clamp(centre, left, left + free);
    display_ = {start, y, screenWidth, panelHeight};
    const float counters = std::floor(screenWidth * 0.65f);
    const float clock = start + std::floor(counters * 0.51f);
    const float meter = start + counters;
    const float bpm = meter + std::floor((screenWidth - counters) * 0.44f);
    auto cell = [&](ui::Node* child, float from, float to) {
        place(child, {from, y + 1, to - from, panelHeight - 2});
    };
    cell(position, start + 2, clock);
    cell(time, clock, meter);
    cell(signature, meter, bpm);
    cell(tempo, bpm, display_.right() - 2);

    float x = start - between - bankWidth;
    breakX_ = 0;
    mainKeys_ = {x, keyY, 0, keyHeight};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (i == 3) {
            mainKeys_.w = x - gap - mainKeys_.x;
            breakX_ = x + (groupGap - gap) / 2;
            x += groupGap;
        }
        const float width = key + (i == 1 ? playExtra : 0);
        const float h = ion && wide && i == 1 ? width : keyHeight;
        place(keys[i], {x, keyY + (keyHeight - h) / 2, width, h});
        x += width + gap;
    }
    x = display_.right() + between;
    if (compact) {
        place(rate, {x + (dial - knob) / 2, cy - 27, knob, knob});
        place(readout, {x, cy - 3, dial, 30});
    } else {
        place(rate, {x, cy - knob / 2, knob, knob});
        place(readout, {x + knob + 5, cy - 16, dial - knob - 5, 32});
    }

    float end = b.right() - pad;
    if (render) {
        render->iconOnly = renderWidth < 90;
        place(render, {end - renderWidth, cy - 17, renderWidth, 34});
        if (renderWidth) end -= renderWidth + between;
    }
    levels_ = {end - meterWidth, cy - 24, meterWidth, 48};
    place(master, {levels_.x, cy - 5, meterWidth, ion ? 16.f : 13.f});
}

void TransportDeck::paint(ui::Canvas& c) {
    const auto& t = c.theme();
    const auto b = bounds();
    const bool paper = t.design() == ui::Design::Linen;
    const bool ion = t.design() == ui::Design::Ion;
    const bool warm = t.design() == ui::Design::Ochre;
    if (ion) {
        c.gradient(b, 0, t.color("raised").toward(t.color("deck"), 0.44f), t.color("deck"));
        c.fillRect({b.x, b.y, b.w, 1}, t.color("key-edge"));
    } else if (warm) {
        c.gradient(b, 0, t.color("raised"), t.color("panel"));
        c.fillRect({b.x, b.y, b.w, 1}, t.color("key-edge"));
    } else
        c.fillRect(b, t.color("deck"));
    c.fillRect({b.x, b.bottom() - 1, b.w, 1}, t.color(paper ? "ink" : "rail"));
    if (!projectBox_.empty()) {
        const auto& box = projectBox_;
        if (paper) {
            c.fillRect({box.x, box.y, box.w, box.h - 1}, t.color("raised"));
            c.fillRect({box.right() - 1, box.y, 1, box.h - 1}, t.color("ink"));
        } else if (ion) {
            c.fillRound(box.inset(7), t.radius("l"), t.color("well").withAlpha(0.58f));
        } else {
            c.fillRect({box.right(), b.y + 12, 1, b.h - 24}, t.color(warm ? "key-edge" : "rule"));
        }
        const auto& text = branch->bounds();
        ui::drawIcon(c, ui::Icon::Branch, {text.x - 18, text.y, 14, text.h}, t.color("ink-quiet"),
                     13);
    }
    if (breakX_) {
        if (warm) {
            c.fillRound(mainKeys_.inset(-3), 5, t.color("well"));
            c.strokeRound(mainKeys_.inset(-3), 5, t.color("key-edge"));
        } else if (!ion) {
            const auto r = keys.front()->bounds();
            c.fillRect({std::round(breakX_), r.y + 5, 1, r.h - 10}, t.color("key-edge"));
        }
    }
    auto drawCase = [&](ui::Rect panel) {
        const auto radius = t.radius("m");
        if (paper) {
            c.fillRect({panel.x, panel.bottom() - 2, panel.w, 1}, t.color("ink"));
            return;
        }
        if (warm) {
            c.fillRound(panel.inset(-2), radius + 1, t.color("key-edge"));
            c.fillRound(panel.inset(-1), radius + 1, t.color("rail"));
        }
        c.fillRound(panel, radius, t.color("well"));
        c.strokeRound(panel, radius, t.color(ion ? "key-edge" : warm ? "rail" : "rule"));
    };
    drawCase(display_);
    for (auto* field : {static_cast<ui::Node*>(time), static_cast<ui::Node*>(signature),
                        static_cast<ui::Node*>(tempo)}) {
        const auto r = field->bounds();
        c.fillRect({r.x, r.y + 5, 1, r.h - 10}, t.color("rule"));
    }
    if (levels_.empty()) return;
    char value[24] = "—";
    if (master->maxPeakDb() > ui::Meter::kNoPeak)
        std::snprintf(value, sizeof value, "%.1f", static_cast<double>(master->maxPeakDb()));
    const auto peakInk = t.color(master->clipped() ? "meter-clip" : "ink");
    c.text({levels_.x, levels_.y, levels_.w - 42, 16}, "MASTER",
           ion ? ui::Font::Mono : ui::Font::UiBold, t.type("micro"), t.color("ink-quiet"));
    for (int db : {-60, -48, -36, -24, -12, 0}) {
        if (levels_.w < 164 && (db == -48 || db == -24 || db == -12)) continue;
        const float x =
            levels_.x + 4 + ui::Meter::position(static_cast<float>(db)) * (levels_.w - 4);
        c.text({std::clamp(x - 10, levels_.x, levels_.right() - 20), levels_.bottom() - 14, 20, 14},
               std::to_string(db), ui::Font::Mono, t.type("micro"), t.color("ink-faint"), kMiddle);
    }
    c.text({levels_.right() - 52, levels_.y, 52, 16}, value, ui::Font::MonoBold, t.type("caption"),
           peakInk, ui::kRight | ui::kMiddle);
}

}  // namespace supple::gui
