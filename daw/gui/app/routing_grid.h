// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The routing matrix's cells with their row and column names: it draws the model
// and hands its clicks to the window.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#include "routing_model.h"
#include "supple/ui/node.h"
#include "supple/ui/theme.h"

namespace supple::gui {

// What the grid's clicks do (RoutingMatrix carries them out).
struct GridHooks {
    std::function<std::optional<ui::Color>(const ui::Theme&, const std::string&)> tint;
    std::function<void(std::size_t, std::size_t, unsigned)> cell;
    std::function<void(std::size_t, std::size_t)> doubleCell;
    std::function<void(std::size_t, unsigned)> row;
    std::function<void(std::size_t, unsigned)> column;
    std::function<void(std::size_t, ui::Point)> rowContext, columnContext;
    std::function<void()> all;
    std::function<void()> remove;
    std::function<bool(std::size_t, std::size_t)> selected;
    std::function<void(std::optional<MatrixModel::At>)> hover;
};

class RoutingGrid : public ui::Node {
  public:
    RoutingGrid(const MatrixModel& m, GridHooks hooks);

    void modelChanged();
    void arrange(const ui::Canvas& canvas, const ui::Rect& bounds) override {
        Node::arrange(canvas, bounds);
        modelChanged();
    }

    std::optional<MatrixModel::At> cellAt(ui::Point p) const;
    std::optional<std::size_t> rowAt(float py) const;
    std::optional<std::size_t> columnAt(float px) const;

    void paint(ui::Canvas& c) override;

    // A cell that cannot be connected says so before the click (gui.md §2):
    // the cells drawn struck through, with no send to select.
    ui::Cursor cursorAt(ui::Point p) const override;

    bool onPointer(const ui::PointerEvent& e) override;
    bool onKey(const ui::KeyEvent& e) override;
    // A cell's centre in window coordinates (tests).
    ui::Point centre(std::size_t row, std::size_t col) const;

  private:
    void paintCorner(ui::Canvas& c);
    void paintColumns(ui::Canvas& c, const ui::Rect& cells);
    void paintRows(ui::Canvas& c, const ui::Rect& cells);
    void paintCells(ui::Canvas& c, const ui::Rect& cells);
    void paintCell(ui::Canvas& c, std::size_t row, std::size_t col, const ui::Rect& r);
    ui::Color typeColor(const ui::Theme& t, const std::string& type, const std::string& id) const;
    const MatrixModel& m_;
    GridHooks hooks_;
    std::optional<MatrixModel::At> hovered_;
    float scrollX_ = 0, scrollY_ = 0, cellSize_ = 22;
};

}  // namespace supple::gui
