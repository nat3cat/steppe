// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "routing_grid.h"

#include <SDL3/SDL_keycode.h>
#include <nanovg.h>

#include <algorithm>
#include <cmath>
#include <numbers>

#include "supple/ui/design.h"

namespace supple::gui {
namespace {

constexpr float kLabelW = 202, kHeaderH = 112;

}  // namespace

RoutingGrid::RoutingGrid(const MatrixModel& m, GridHooks hooks)
    : Node("routing.grid"), m_(m), hooks_(std::move(hooks)) {
    interactive = true;
    focusable = true;  // Ctrl+A, Delete
    layout.height = ui::SizeRule::fraction();
}

void RoutingGrid::modelChanged() {
    // Keep a dense matrix navigable while making small patches easy
    // to target. Drawing, hit testing and scrolling share this pitch.
    const float width = (bounds().w - kLabelW) /
                        static_cast<float>(std::max<std::size_t>(1, m_.destinations.size()));
    const float height =
        (bounds().h - kHeaderH) / static_cast<float>(std::max<std::size_t>(1, m_.sources.size()));
    cellSize_ = std::clamp(std::floor(std::min(width, height)), 22.f, 36.f);
    scrollX_ = std::clamp(scrollX_, 0.0f,
                          std::max(0.0f, static_cast<float>(m_.destinations.size()) * cellSize_ -
                                             std::max(0.0f, bounds().w - kLabelW)));
    scrollY_ = std::clamp(scrollY_, 0.0f,
                          std::max(0.0f, static_cast<float>(m_.sources.size()) * cellSize_ -
                                             std::max(0.0f, bounds().h - kHeaderH)));
    hovered_.reset();
    invalidate();
}

std::optional<MatrixModel::At> RoutingGrid::cellAt(ui::Point p) const {
    const auto r = rowAt(p.y);
    const auto c = columnAt(p.x);
    if (!r || !c || p.x < bounds().x + kLabelW || p.y < bounds().y + kHeaderH) return std::nullopt;
    return MatrixModel::At{*r, *c};
}

std::optional<std::size_t> RoutingGrid::rowAt(float py) const {
    const float y = py - (bounds().y + kHeaderH) + scrollY_;
    if (py < bounds().y + kHeaderH || y < 0) return std::nullopt;
    const auto row = static_cast<std::size_t>(y / cellSize_);
    return row < m_.sources.size() ? std::optional(row) : std::nullopt;
}

std::optional<std::size_t> RoutingGrid::columnAt(float px) const {
    const float x = px - (bounds().x + kLabelW) + scrollX_;
    if (px < bounds().x + kLabelW || x < 0) return std::nullopt;
    const auto col = static_cast<std::size_t>(x / cellSize_);
    return col < m_.destinations.size() ? std::optional(col) : std::nullopt;
}

void RoutingGrid::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const ui::Rect cells{b.x + kLabelW, b.y + kHeaderH, b.w - kLabelW, b.h - kHeaderH};
    c.fillRect(b, t.color("panel"));
    c.fillRect(cells, t.color("ground"));
    c.fillRect({b.x, b.y, kLabelW, kHeaderH}, t.color("deck"));
    paintCorner(c);
    paintColumns(c, cells);
    paintRows(c, cells);
    paintCells(c, cells);
    c.fillRect({cells.x - 1, b.y, 1, b.h}, t.color("rule"));
    c.fillRect({b.x, cells.y - 1, b.w, 1}, t.color("rule"));
}

// The frozen corner labels the axes and doubles as the key.
void RoutingGrid::paintCorner(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const auto signal = t.color(m_.midi() ? "midi-send" : "accent");
    const auto x0 = b.x + 16, y0 = b.y + 13;
    ui::drawIcon(c, ui::Icon::Next, {x0, y0, 15, 18}, signal, 14);
    c.text({x0 + 21, y0, 160, 18}, std::to_string(m_.destinations.size()) + " destinations",
           ui::Font::UiBold, t.type("small"), t.color("ink"));
    ui::drawIcon(c, ui::Icon::Down, {x0, y0 + 22, 15, 18}, signal, 14);
    c.text({x0 + 21, y0 + 22, 160, 18}, std::to_string(m_.sources.size()) + " sources",
           ui::Font::UiBold, t.type("small"), t.color("ink"));
    c.fillRect({x0, y0 + 50, kLabelW - 32, 1}, t.color("rule"));
    c.fillCircle({x0 + 7, y0 + 73}, 5, signal);
    c.text({x0 + 21, y0 + 62, 64, 22}, m_.hardwareAudio() ? "Assigned" : "Send", ui::Font::Ui,
           t.type("caption"), t.color("ink-quiet"));
    const bool parents = !m_.hardwareAudio() && !m_.midi();
    if (parents)
        c.strokeRound({x0 + 81, y0 + 67, 12, 12}, 3, t.color("ink-quiet"), 1.5f);
    else
        c.line({x0 + 81, y0 + 79}, {x0 + 93, y0 + 67}, t.color("ink-quiet"));
    c.text({x0 + 101, y0 + 62, 76, 22}, parents ? "Parent" : "Unavailable", ui::Font::Ui,
           t.type("caption"), t.color("ink-quiet"));
}

ui::Color RoutingGrid::typeColor(const ui::Theme& t, const std::string& type,
                                 const std::string& id) const {
    if (type == "channel" || type == "master" || type == "buss")
        if (auto colour = hooks_.tint(t, id)) return *colour;
    // A rack's Out and Note Out rows are teal (ADR-0075, gui.md §4.6).
    return t.color(type == "note_out" || type == "rack_out" ? "track-teal"
                   : type == "master"                       ? "master"
                   : type == "buss"                         ? "buss"
                                                            : "channel");
}

// Column headers: rotated names.
void RoutingGrid::paintColumns(ui::Canvas& c, const ui::Rect& cells) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const float gx = cells.x - scrollX_;
    c.save();
    c.clip({cells.x, b.y, cells.w, kHeaderH});
    NVGcontext* vg = c.vg();
    for (std::size_t col = 0; col < m_.destinations.size(); ++col) {
        const auto& d = m_.destinations[col];
        const float x = gx + static_cast<float>(col) * cellSize_;
        if (x + cellSize_ < cells.x || x > cells.right()) continue;
        if (hovered_ && hovered_->col == col)
            c.fillRect({x, b.y, cellSize_, kHeaderH}, t.color("selection"));
        // A master's mark is heavier (its spine, gui.md §7).
        const float mark = d.type == "master" ? 5.0f : 3.0f;
        // A key's mark is violet, a rack In module's teal: hues no strip
        // type uses.
        if (d.kind == "midi_output" || d.kind == "audio_output") {
            c.strokeCircle({x + cellSize_ / 2, b.y + kHeaderH - 6}, 4,
                           t.color(m_.hardwareAudio() ? "signal-audio" : "midi-send"), 1.5f);
            c.line({x + cellSize_ / 2 - 2, b.y + kHeaderH - 6},
                   {x + cellSize_ / 2 + 2, b.y + kHeaderH - 6},
                   t.color(m_.hardwareAudio() ? "signal-audio" : "midi-send"));
        } else
            c.fillRect({x + 4, b.y + kHeaderH - 3 - mark, cellSize_ - 8, mark},
                       d.kind == "key"      ? t.color("agent")
                       : d.kind == "module" ? t.color("track-teal")
                                            : typeColor(t, d.type, d.id));
        nvgSave(vg);
        nvgTranslate(vg, x + cellSize_ / 2, b.y + kHeaderH - 13);
        nvgRotate(vg, -std::numbers::pi_v<float> / 2);
        if (d.clock) {
            c.strokeCircle({5, 0}, 4, t.color("ink"));
            c.line({5, -3}, {5, 0}, t.color("ink"));
            c.line({5, 0}, {8, 1}, t.color("ink"));
        }
        c.text({d.clock ? 14.0f : 0.0f, -8, kHeaderH - (d.clock ? 32.f : 18.f), 16},
               d.name.empty() ? d.id : d.name, ui::Font::UiBold, t.type("small"),
               d.kind == "key" ? t.color("ink-quiet") : t.color("ink"), ui::kLeft | ui::kMiddle);
        nvgRestore(vg);
    }
    c.restore();
}

// Row labels: indented by depth, type colour bar.
void RoutingGrid::paintRows(ui::Canvas& c, const ui::Rect& cells) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const float gy = cells.y - scrollY_;
    c.save();
    c.clip({b.x, cells.y, kLabelW, cells.h});
    for (std::size_t row = 0; row < m_.sources.size(); ++row) {
        const auto& s = m_.sources[row];
        const float y = gy + static_cast<float>(row) * cellSize_;
        if (y + cellSize_ < cells.y || y > cells.bottom()) continue;
        if (hovered_ && hovered_->row == row)
            c.fillRect({b.x, y, kLabelW, cellSize_}, t.color("selection"));
        else if (row % 2 == 1)
            c.fillRect({b.x, y, kLabelW, cellSize_}, t.color("deck"));
        const float indent = 18 + static_cast<float>(s.depth) * 12;
        if (s.pair != 1) {  // an auxiliary pair, under its strip: quieter, no bar
            c.text({b.x + indent, y, kLabelW - indent - 6, cellSize_}, s.name, ui::Font::Ui,
                   t.type("caption"), t.color("ink-quiet"));
            continue;
        }
        const float mark = s.type == "master" ? 5.0f : 3.0f;
        if (s.type == "midi_input" || s.type == "audio_input") {
            c.strokeCircle({b.x + indent - 3, y + cellSize_ / 2}, 3.5f,
                           t.color(m_.hardwareAudio() ? "signal-audio" : "midi-send"), 1.5f);
            c.line({b.x + indent - 5, y + cellSize_ / 2}, {b.x + indent - 1, y + cellSize_ / 2},
                   t.color(m_.hardwareAudio() ? "signal-audio" : "midi-send"));
        } else
            c.fillRound({b.x + indent - 6 - mark, y + 5, mark, cellSize_ - 10}, 1,
                        typeColor(t, s.type, s.id));
        c.text({b.x + indent + ((s.type == "midi_input" || s.type == "audio_input") ? 4 : 0), y,
                kLabelW - indent - 10, cellSize_},
               s.name.empty() ? s.id : s.name, ui::Font::UiBold, t.type("small"), t.color("ink"));
    }
    c.restore();
}

void RoutingGrid::paintCells(ui::Canvas& c, const ui::Rect& cells) {
    const float gx = cells.x - scrollX_;
    const float gy = cells.y - scrollY_;
    c.save();
    c.clip(cells);
    // Quiet registration dots outside the active patch bay.
    for (float y = gy + cellSize_ / 2 + std::floor(scrollY_ / cellSize_) * cellSize_;
         y < cells.bottom(); y += cellSize_) {
        if (y < cells.y) continue;
        const bool hasRow = y < gy + cellSize_ * static_cast<float>(m_.sources.size());
        const float startX = gx + cellSize_ / 2 +
                             cellSize_ * static_cast<float>(hasRow ? m_.destinations.size() : 0);
        for (float x = std::max(startX,
                                gx + cellSize_ / 2 + std::floor(scrollX_ / cellSize_) * cellSize_);
             x < cells.right(); x += cellSize_)
            c.fillCircle({x, y}, 1, c.theme().color("grid"));
    }
    for (std::size_t row = 0; row < m_.sources.size(); ++row) {
        const float y = gy + static_cast<float>(row) * cellSize_;
        if (y + cellSize_ < cells.y || y > cells.bottom()) continue;
        for (std::size_t col = 0; col < m_.destinations.size(); ++col) {
            const float x = gx + static_cast<float>(col) * cellSize_;
            if (x + cellSize_ < cells.x || x > cells.right()) continue;
            paintCell(c, row, col, {x + 1, y + 1, cellSize_ - 2, cellSize_ - 2});
        }
    }
    c.restore();
}

void RoutingGrid::paintCell(ui::Canvas& c, std::size_t row, std::size_t col, const ui::Rect& r) {
    const ui::Theme& t = c.theme();
    const auto signal = t.color(m_.midi() ? "midi-send" : "accent");
    const auto sends = m_.sendsAt(row, col);
    const bool blocked = sends.empty() && !m_.blocked(row, col).empty();
    const bool hovered = hovered_ && hovered_->row == row && hovered_->col == col;
    const bool sel = hooks_.selected(row, col);
    const bool crossed = hovered_ && (hovered_->row == row || hovered_->col == col);
    const auto tile = t.color(blocked ? "lane" : "key");
    const auto radius = t.radius("s");
    c.fillRound(r, radius,
                tile.toward(signal, sel       ? 0.24f
                                    : hovered ? 0.21f
                                    : crossed ? 0.09f
                                              : 0.f));
    if (blocked)
        c.line({r.x + 6, r.bottom() - 6}, {r.right() - 6, r.y + 6}, t.color("rule"), 1.2f);
    else if (hovered && sends.empty())
        ui::drawIcon(c, ui::Icon::Plus, r, signal, 14);
    if (!sends.empty()) {
        const auto dot = r.inset(std::max(4.f, (r.w - 15) / 2));
        const auto colour = sends.front()->mute ? t.color("ink-faint")
                                                : t.color(m_.midi() ? "midi-send" : "accent");
        if (m_.hardwareAudio() && sends.front()->mono) {
            c.strokeRound(dot, 3, colour);
            c.text(dot, "M", ui::Font::UiBold, t.type("caption"), colour,
                   ui::kCenter | ui::kMiddle);
        } else if (sends.front()->allInputs) {
            c.strokeRound(dot, 3, colour);
            c.text(dot, "*", ui::Font::UiBold, t.type("small"), colour, ui::kCenter | ui::kMiddle);
        } else
            c.fillCircle({dot.x + dot.w / 2, dot.y + dot.h / 2}, dot.w / 2, colour);
    }
    if (!sends.empty() && !sends.front()->warning.empty()) {
        c.strokeRound(r, 3, t.color("track-orange"), 2);
        c.text(r, "!", ui::Font::UiBold, t.type("small"), t.color("track-orange"),
               ui::kCenter | ui::kMiddle);
    }
    if (sel) c.strokeRound({r.x + 1, r.y + 1, r.w - 2, r.h - 2}, 3, t.color("focus"), 2);
    // The implicit parent send: outlined when on, a faint corner mark when off.
    if (m_.parentAt(row, col)) {
        if (m_.sources[row].parentSend)
            c.strokeRound(r.inset(3), 3, t.color("ink-quiet"), 1.4f);
        else
            c.fillRect({r.x + 2, r.y + 2, 4, 4}, t.color("ink-faint"));
    }
}

ui::Cursor RoutingGrid::cursorAt(ui::Point p) const {
    const auto cell = cellAt(p);
    if (!cell || !m_.sendsAt(cell->row, cell->col).empty()) return ui::Cursor::Arrow;
    return m_.blocked(cell->row, cell->col).empty() ? ui::Cursor::Arrow : ui::Cursor::NotAllowed;
}

bool RoutingGrid::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Move || e.type == T::Enter) {
        const auto cell = cellAt(e.pos);
        if (cell != hovered_) {
            hovered_ = cell;
            hooks_.hover(cell);
            invalidate();
        }
        return true;
    }
    if (e.type == T::Leave) {
        hovered_.reset();
        hooks_.hover(std::nullopt);
        invalidate();
        return true;
    }
    if (e.type == T::Down && e.button == 3) {
        const auto b = bounds();
        if (e.pos.x < b.x + kLabelW && e.pos.y >= b.y + kHeaderH) {
            if (auto row = rowAt(e.pos.y)) hooks_.rowContext(*row, e.pos);
        } else if (e.pos.y < b.y + kHeaderH && e.pos.x >= b.x + kLabelW) {
            if (auto col = columnAt(e.pos.x)) hooks_.columnContext(*col, e.pos);
        }
        return true;
    }
    if (e.type == T::Down && e.button == 1) {
        const ui::Rect b = bounds();
        const bool inLabels = e.pos.x < b.x + kLabelW, inHeader = e.pos.y < b.y + kHeaderH;
        if (inLabels && inHeader)
            hooks_.all();
        else if (inLabels) {
            if (auto row = rowAt(e.pos.y)) hooks_.row(*row, e.mods);
        } else if (inHeader) {
            if (auto col = columnAt(e.pos.x)) hooks_.column(*col, e.mods);
        } else if (auto cell = cellAt(e.pos)) {
            if (e.clicks >= 2)
                hooks_.doubleCell(cell->row, cell->col);
            else
                hooks_.cell(cell->row, cell->col, e.mods);
        }
        invalidate();
        return true;
    }
    if (e.type == T::Wheel) {
        const float maxX = std::max(
            0.0f, static_cast<float>(m_.destinations.size()) * cellSize_ - (bounds().w - kLabelW));
        const float maxY = std::max(
            0.0f, static_cast<float>(m_.sources.size()) * cellSize_ - (bounds().h - kHeaderH));
        if (e.mods & ui::kShift)
            scrollX_ = std::clamp(scrollX_ - (e.wheelY + e.wheelX) * cellSize_, 0.0f, maxX);
        else {
            scrollY_ = std::clamp(scrollY_ - e.wheelY * cellSize_ * 2, 0.0f, maxY);
            scrollX_ = std::clamp(scrollX_ - e.wheelX * cellSize_, 0.0f, maxX);
        }
        invalidate();
        return true;
    }
    return false;
}

bool RoutingGrid::onKey(const ui::KeyEvent& e) {
    if (e.key == SDLK_A && (e.mods & ui::kCtrl)) {
        hooks_.all();
        invalidate();
        return true;
    }
    if ((e.key == SDLK_DELETE || e.key == SDLK_BACKSPACE) && !e.mods) {
        hooks_.remove();
        return true;
    }
    return false;
}

ui::Point RoutingGrid::centre(std::size_t row, std::size_t col) const {
    const ui::Rect b = bounds();
    return {b.x + kLabelW - scrollX_ + (static_cast<float>(col) + 0.5f) * cellSize_,
            b.y + kHeaderH - scrollY_ + (static_cast<float>(row) + 0.5f) * cellSize_};
}

}  // namespace supple::gui
