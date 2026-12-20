// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "transport_deck.h"
#include "supple/ui/root.h"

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
    const auto design = c.theme().design();
    const bool ion = design == ui::Design::Ion;
    const bool paper = design == ui::Design::Linen;
    const bool analog = design == ui::Design::Ochre;
    const float w = b.w, cy = b.y + b.h / 2;
    const bool wrap = w < 570, small = w < 850, wide = w >= 1200;
    split_ = (paper || ion) && !wrap;
    // Give resizing priority to the keys, counters and play rate. Expand
    // them gradually so a wider display never costs a visible tool.
    const float expansion = std::clamp((w - 570) / 810, 0.f, 1.f);
    auto scale = [expansion](float a, float z) { return std::round(a + (z - a) * expansion); };
    const float pad = scale(6, 14), gap = scale(2, 4), between = scale(6, 14);
    const float key = scale(25, 34), playExtra = scale(5, 10), groupGap = scale(4, 12);
    const float count = static_cast<float>(keys.size());
    const float bankWidth = key * count + (count - 1) * gap + playExtra + groupGap;
    const float dial = scale(61, 81);
    const float minScreen = scale(254, 324);
    const float available = w - 2 * pad;
    const float fixed = bankWidth + dial + between * (split_ ? 3 : 2);
    float spare = std::max(0.f, available - fixed - minScreen);
    const bool metered = w >= 730;
    const bool gauges = analog && w >= 1210;
    const float meterReserve = metered ? between + (gauges ? 240 : 102) : 0;
    const float renderWidth = render && w >= 1030 ? (w >= (analog ? 1440 : 1290) ? 96 : 36) : 0;
    if (renderWidth) spare -= renderWidth + between;
    const float target =
        paper && w >= kMastheadThreshold
            ? kProjectColumn
            : std::clamp(std::floor(166 + (w - 948) * .38f), 166.f, kProjectColumn);
    const float projectWidth = w >= 948 ? std::min(target, std::max(0.f, spare - meterReserve)) : 0;
    spare -= projectWidth;
    const float meterWidth = metered ? std::min(gauges ? 296.f
                                                : ion  ? 242.f
                                                       : 224.f,
                                                spare - between)
                                     : 0;
    if (metered) spare -= meterWidth + between;
    const float screenWidth = wrap ? std::min(340.f, std::max(0.f, available - dial - between))
                                   : std::min(scale(316, 407), minScreen + std::max(0.f, spare));
    const float free = std::max(0.f, spare - (screenWidth - minScreen));
    const float panelHeight = wrap ? 28 : small ? 40 : wide ? 50 : 46;
    const float keyHeight = wrap ? 27 : small ? 30 : wide ? 38 : 34;
    const float y = wrap ? b.bottom() - panelHeight - 4 : cy - panelHeight / 2;
    const float keyY = wrap ? b.y + 3 : cy - keyHeight / 2;
    const float axis = y + panelHeight / 2;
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

    const float left = b.x + pad + projectWidth + std::floor(free / 2);
    const float counterWidth = std::floor(screenWidth * 0.65f);
    const float tempoWidth = screenWidth - counterWidth;
    // In Linen the counters are read left to right like columns on a page.
    // Ion puts performance keys between the two displays. Slate and
    // Ochre have one contiguous display to the right of the keys.
    float x =
        wrap ? b.x + std::floor((w - bankWidth) / 2) : left + (split_ ? counterWidth + between : 0);
    const float counterX = wrap     ? b.x + std::floor((w - screenWidth - dial - between) / 2)
                           : split_ ? left
                                    : x + bankWidth + between;
    const float tempoX = counterX + counterWidth + (split_ ? bankWidth + 2 * between : 0);
    counterBox_ = {counterX, y, counterWidth, panelHeight};
    tempoBox_ = {tempoX, y, tempoWidth, panelHeight};
    const float barWidth = std::floor(counterWidth * 0.51f);
    auto cell = [&](ui::Node* child, float start, float width) {
        place(child, {start, y + 1, std::max(0.f, width), panelHeight - 2});
    };
    cell(position, counterX + 2, barWidth - 2);
    cell(time, counterX + barWidth, counterWidth - barWidth);
    const float signatureWidth = std::floor(tempoWidth * 0.44f);
    cell(signature, tempoX, signatureWidth);
    cell(tempo, tempoX + signatureWidth, tempoWidth - signatureWidth - 2);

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
    x = tempoBox_.right() + between;
    const float knob = scale(22, 30);
    place(rate, {x, axis - knob / 2, knob, knob});
    const float textHeight = wrap ? 26 : 32;
    place(readout, {x + knob + 5, axis - textHeight / 2, dial - knob - 5, textHeight});

    float end = b.right() - pad;
    if (render) {
        render->iconOnly = renderWidth < 90;
        place(render, {end - renderWidth, cy - 17, renderWidth, 34});
        if (renderWidth) end -= renderWidth + between;
    }
    const float meterHeight = gauges ? std::min(60.f, b.h - 10) : 48;
    levels_ = {end - meterWidth, cy - meterHeight / 2, meterWidth, meterHeight};
    gaugeLabel_ = {};
    if (gauges) {
        gaugeLabel_ = {levels_.x, cy - 20, 49, 40};
        place(master, {levels_.x + 53, levels_.y, meterWidth - 53, meterHeight});
    } else {
        place(master, {levels_.x, cy - 5, meterWidth, ion ? 16.f : 13.f});
    }
}

void TransportDeck::paint(ui::Canvas& c) {
    const auto& t = c.theme();
    const auto b = bounds();
    const bool paper = t.design() == ui::Design::Linen;
    const bool ion = t.design() == ui::Design::Ion;
    const bool analog = t.design() == ui::Design::Ochre;
    if (ion) {
        c.gradient(b, 0, t.color("raised").toward(t.color("deck"), 0.44f), t.color("deck"));
        c.fillRect({b.x, b.y, b.w, 1}, t.color("key-edge"));
    } else if (analog) {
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
            c.fillRect({box.right(), b.y + 12, 1, b.h - 24}, t.color(analog ? "key-edge" : "rule"));
        }
        const auto& text = branch->bounds();
        ui::drawIcon(c, ui::Icon::Branch, {text.x - 18, text.y, 14, text.h}, t.color("ink-quiet"),
                     13);
    }
    if (breakX_) {
        if (analog) {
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
        if (analog) {
            c.fillRound(panel.inset(-2), radius + 1, t.color("key-edge"));
            c.fillRound(panel.inset(-1), radius + 1, t.color("rail"));
        }
        c.fillRound(panel, radius, t.color("well"));
        c.strokeRound(panel, radius, t.color(ion ? "key-edge" : analog ? "rail" : "rule"));
    };
    if (split_) {
        drawCase(counterBox_);
        drawCase(tempoBox_);
    } else {
        drawCase({counterBox_.x, counterBox_.y, counterBox_.w + tempoBox_.w, counterBox_.h});
    }
    for (auto* field : {static_cast<ui::Node*>(time), static_cast<ui::Node*>(signature),
                        static_cast<ui::Node*>(tempo)}) {
        if (split_ && field == signature) continue;
        c.fillRect({field->bounds().x, counterBox_.y + 6, 1, counterBox_.h - 12}, t.color("rule"));
    }
    if (levels_.empty()) return;
    char value[24] = "—";
    if (master->maxPeakDb() > ui::Meter::kNoPeak)
        std::snprintf(value, sizeof value, "%.1f", static_cast<double>(master->maxPeakDb()));
    const auto peakInk = t.color(master->clipped() ? "meter-clip" : "ink");
    if (!gaugeLabel_.empty()) {
        const auto label = gaugeLabel_;
        c.text({label.x, label.y, label.w, 18}, "MASTER", ui::Font::UiBold, t.type("micro"),
               t.color("ink-quiet"), kMiddle);
        c.fillRound({label.x, label.y + 19, label.w, 19}, 2, t.color("well"));
        c.text({label.x, label.y + 19, label.w, 19}, value, ui::Font::MonoBold, t.type("small"),
               peakInk, kMiddle);
        return;
    }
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
