// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "render/render_dialog.h"

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "supple/json/get.h"
#include "supple/ui/dialog.h"
#include "supple/ui/forms.h"
#include "supple/ui/root.h"
#include "supple/views/object_name.h"
#include "supple/views/track_layout.h"

namespace supple::gui {
namespace {

// Only the visible part of the regions × tracks product owns controls.
// The grid is a single tab stop. A cell can leave the viewport during
// a drag or a resize without losing the keyboard's place.
struct AxisEntry {
    std::string key, title, color;
};

class OutputCell : public ui::Checkbox {
  public:
    OutputCell(const ui::Node& grid, const AxisEntry& row, const AxisEntry& column, bool active)
        : Checkbox("render.matrix." + row.key + "." + column.key, "", active),
          grid_(grid),
          color_(column.color) {
        focusable = false;
        hint.name = row.title + "  /  " + column.title;
    }
    bool current = false;

    void paint(ui::Canvas& c) override {
        const auto b = bounds().inset(2);
        if (b.empty()) return;
        const auto& t = c.theme();
        const auto tint = t.trackColor(color_).value_or(t.color("accent"));
        auto face = checked() ? tint : t.color("well");
        if (hovered()) face = face.toward(tint, 0.28f).toward(t.color("ink"), 0.06f);
        const auto radius = t.radius("s");
        c.fillRound(b, radius, face);
        ui::drawIcon(c, checked() ? ui::Icon::Check : ui::Icon::Plus, b,
                     checked() ? t.on(face) : t.color(hovered() ? "ink" : "ink-faint"),
                     checked() ? 17 : 12);
        if (current && grid_.focused())
            c.strokeRound(b.inset(-1), radius + 1, t.color("focus"), 1.5f);
    }

  private:
    const ui::Node& grid_;
    std::string color_;
};

class OutputGrid : public ui::Node {
    static constexpr float kHead = 36, kLine = 34, kBar = ui::ScrollBar::kThickness;
    struct Viewport {
        int col = 0, row = 0, width = 0, height = 0;
        bool operator==(const Viewport&) const = default;
    };

  public:
    explicit OutputGrid(ui::Label& status)
        : Node("render.matrix.grid", ui::Role::List), status_(status) {
        layout.height = ui::SizeRule::content();
        interactive = focusable = true;
        cells_ = &emplace<ui::Node>("render.matrix.cells");
        x_ = &emplace<ui::ScrollBar>("render.matrix.x", ui::ScrollBar::Axis::Horizontal);
        y_ = &emplace<ui::ScrollBar>("render.matrix.y", ui::ScrollBar::Axis::Vertical);
        x_->onScroll = y_->onScroll = [this](float) {
            relayout();
            invalidate();
        };
    }

    // What there is to choose from now, and what is chosen. `now` says what one that was listed is
    // called. The keyboard stays on its cell, and the cell where it is seen. If its row or column
    // went, it is on what came in that place.
    void list(std::vector<AxisEntry> rows, std::vector<AxisEntry> tracks, const json::Value& matrix,
              const std::function<std::optional<std::string>(const std::string&)>& now) {
        const auto place = [&](int at, const std::vector<AxisEntry>& was,
                               const std::vector<AxisEntry>& is) {
            const auto key = was.empty() ? std::nullopt : now(was[at].key);
            const auto same = key ? std::ranges::find(is, *key, &AxisEntry::key) : is.end();
            if (same != is.end()) return static_cast<int>(same - is.begin());
            return std::clamp(at, 0, std::max(0, static_cast<int>(is.size()) - 1));
        };
        const int row = place(row_, rows_, rows), col = place(col_, tracks_, tracks);
        const int down = row - std::exchange(row_, row), right = col - std::exchange(col_, col);
        rows_ = std::move(rows);
        tracks_ = std::move(tracks);
        chosen_.clear();
        if (matrix.isObject())
            for (const auto& [region, group] : matrix.asObject())
                for (const auto& track : group.asArray()) chosen_.emplace(region, track.asString());
        view_.width = std::min(view_.width, columnCount());
        view_.height = std::min(view_.height, rowCount());
        x_->setRange(static_cast<float>(columnCount()), static_cast<float>(view_.width));
        y_->setRange(static_cast<float>(rowCount()), static_cast<float>(view_.height));
        x_->setValue(static_cast<float>(view_.col + right));
        y_->setValue(static_cast<float>(view_.row + down));
        view_.col = static_cast<int>(std::round(x_->value()));
        view_.row = static_cast<int>(std::round(y_->value()));
        populate();
        describe();
        invalidate();
    }

    std::function<void(const std::string&, const std::string&, bool)> onChange;

    ui::Size measure(const ui::Canvas&, ui::Size available) override {
        const float content = kHead + kLine * static_cast<float>(rows_.size()) + kBar;
        return {available.w, std::min({content, available.h, 520.f})};
    }

    void arrange(const ui::Canvas& c, const ui::Rect& b) override {
        setBounds(b);
        if (tracks_.empty() || rows_.empty()) return;
        gutter_ = std::min(168.f, b.w * 0.32f);
        const float w = std::max(0.f, b.w - gutter_ - kBar);
        const float h = std::max(0.f, b.h - kHead - kBar);
        const int cols = std::clamp(static_cast<int>(w / 93), 1, columnCount());
        const int lines = std::clamp(static_cast<int>(h / kLine), 1, rowCount());
        pitch_ = w / static_cast<float>(cols);
        height_ = std::min(kLine + 4, h / static_cast<float>(lines));
        x_->setRange(static_cast<float>(columnCount()), static_cast<float>(cols));
        y_->setRange(static_cast<float>(rowCount()), static_cast<float>(lines));
        x_->visible = x_->needed();
        y_->visible = y_->needed();
        x_->arrange(c, {b.x + gutter_, b.bottom() - kBar, w, kBar});
        y_->arrange(c, {b.right() - kBar, b.y + kHead, kBar, h});
        const Viewport next{static_cast<int>(std::round(x_->value())),
                            static_cast<int>(std::round(y_->value())), cols, lines};
        if (next != view_) {
            view_ = next;
            populate();
        }
        const ui::Rect area{b.x + gutter_, b.y + kHead, w, h};
        cells_->arrange(c, area);
        int index = 0;
        for (const auto& node : cells_->children()) {
            node->arrange(c, {area.x + pitch_ * (index % cols), area.y + height_ * (index / cols),
                              pitch_, height_});
            ++index;
        }
    }

    void paint(ui::Canvas& c) override {
        const auto& t = c.theme();
        const auto b = bounds();
        const float size = t.type("small");
        const auto label = [&](ui::Rect box, const std::string& title, bool active, int align) {
            c.text(box, title, active ? ui::Font::UiBold : ui::Font::Ui, size,
                   t.color(active ? "ink" : "ink-quiet"), align | ui::kMiddle);
        };
        label({b.x + 6, b.y, gutter_ - 12, kHead}, "Region", false, ui::kLeft);
        for (int i = 0; i < view_.width; ++i) {
            const auto& track = tracks_[view_.col + i];
            const float x = b.x + gutter_ + pitch_ * i;
            const auto color = t.trackColor(track.color).value_or(t.color("accent"));
            c.fillRound({x + 3, b.y, pitch_ - 6, 3}, 1, color);
            label({x + 5, b.y, pitch_ - 10, kHead}, track.title, col_ == view_.col + i,
                  ui::kCenter);
        }
        for (int i = 0; i < view_.height; ++i) {
            const float y = b.y + kHead + i * height_;
            const bool active = row_ == view_.row + i;
            const auto& row = rows_[view_.row + i];
            if (active)
                c.fillRound({b.x, y + 2, gutter_ - 5, height_ - 4}, t.radius("s"),
                            t.color("accent").withAlpha(0.12f));
            label({b.x + 6, y, gutter_ - 16, height_}, row.title, active, ui::kLeft);
        }
    }

    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type != ui::PointerEvent::Type::Wheel) return false;
        const bool sideways = (e.mods & ui::kShift) || !y_->needed();
        x_->setValue(x_->value() - e.wheelX - (sideways ? e.wheelY : 0));
        if (!sideways) y_->setValue(y_->value() - e.wheelY * 2);
        relayout();
        invalidate();
        return true;
    }

    bool onKey(const ui::KeyEvent& e) override {
        if (view_.width == 0 || view_.height == 0) return false;
        switch (e.key) {
            case SDLK_UP:
                --row_;
                break;
            case SDLK_DOWN:
                ++row_;
                break;
            case SDLK_LEFT:
                --col_;
                break;
            case SDLK_RIGHT:
                ++col_;
                break;
            case SDLK_PAGEUP:
                row_ -= view_.height;
                break;
            case SDLK_PAGEDOWN:
                row_ += view_.height;
                break;
            case SDLK_HOME:
                col_ = 0;
                break;
            case SDLK_END:
                col_ = columnCount() - 1;
                break;
            case SDLK_SPACE:
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
                if (!e.repeat) change(row_, col_, !selected(row_, col_));
                break;
            default:
                return false;
        }
        row_ = std::clamp(row_, 0, rowCount() - 1);
        col_ = std::clamp(col_, 0, columnCount() - 1);
        x_->setValue(static_cast<float>(std::clamp(view_.col, col_ - view_.width + 1, col_)));
        y_->setValue(static_cast<float>(std::clamp(view_.row, row_ - view_.height + 1, row_)));
        describe();
        relayout();
        invalidate();
        return true;
    }

  private:
    int rowCount() const { return static_cast<int>(rows_.size()); }
    int columnCount() const { return static_cast<int>(tracks_.size()); }
    bool selected(int r, int k) const { return chosen_.contains({rows_[r].key, tracks_[k].key}); }

    void change(int r, int k, bool checked) {
        row_ = r;
        col_ = k;
        const auto& region = rows_[r].key;
        const auto& track = tracks_[k].key;
        if (checked)
            chosen_.emplace(region, track);
        else
            chosen_.erase({region, track});
        describe();
        invalidate();
        if (onChange) onChange(region, track, checked);
    }

    void describe() {
        if (rows_.empty() || tracks_.empty()) return;
        status_.setText(rows_[row_].title + "  /  " + tracks_[col_].title);
        status_.setMark("   ·   " + std::to_string(chosen_.size()) + " selected", "accent");
        int n = 0;
        for (const auto& item : cells_->children()) {
            auto& cell = static_cast<OutputCell&>(*item);
            const int r = view_.row + n / view_.width, k = view_.col + n % view_.width;
            cell.current = r == row_ && k == col_;
            cell.setChecked(selected(r, k));
            ++n;
        }
    }

    void populate() {
        cells_->clear();
        for (int r = view_.row; r < view_.row + view_.height; ++r)
            for (int k = view_.col; k < view_.col + view_.width; ++k) {
                auto& cell =
                    cells_->emplace<OutputCell>(*this, rows_[r], tracks_[k], selected(r, k));
                cell.current = (r == row_ && k == col_);
                cell.onToggle = [this, r, k](bool checked) { change(r, k, checked); };
            }
    }
    std::vector<AxisEntry> rows_, tracks_;
    std::set<std::pair<std::string, std::string>> chosen_;
    ui::Label& status_;
    ui::ScrollBar *x_, *y_;
    ui::Node* cells_;
    Viewport view_;
    int row_ = 0, col_ = 0;
    float gutter_ = 0, pitch_ = 0, height_ = 0;
};

// The tracks and masters that a render of regions can give files of.
std::vector<model::Id> matrixTracks(const model::Session& s) {
    std::vector<model::Id> out = views::stripOrder(s);
    std::erase_if(out, [&](model::Id id) {
        const auto* track = s.tracks.find(id);
        return track->type != model::StripType::Master && track->parent != model::kMaster;
    });
    return out;
}
}  // namespace

void RenderDialog::relistMatrix(const views::Selection::Renamed& now) {
    auto* grid = dynamic_cast<OutputGrid*>(root_.find("render.matrix.grid"));
    if (!grid) return;
    const model::Session& s = shown();
    std::vector<AxisEntry> rows{{"project", "Project", {}}}, tracks;
    for (const auto& e : s.regions) rows.push_back({e.id.str(), views::objectName(s, e.id), {}});
    for (const auto id : matrixTracks(s))
        tracks.push_back({id.str(), views::objectName(s, id), s.tracks.find(id)->color});
    const std::uint64_t from = std::exchange(matrixOf_, s.version);
    grid->list(std::move(rows), std::move(tracks), version_.ticked(RenderVersion::Ticks::Matrix),
               [&](const std::string& key) -> std::optional<std::string> {
                   auto id = model::Id::parse(key);
                   if (!id) return key;  // the project's
                   if (!version_.isHead())
                       id = version_.here(from, *id);
                   else if (now)
                       id = now(*id);
                   return id ? std::optional(id->str()) : std::nullopt;
               });
}

void RenderDialog::openMatrix() {
    using Ticks = RenderVersion::Ticks;
    const float width =
        std::clamp(220.f + 110.f * static_cast<float>(matrixTracks(shown()).size()), 520.f, 1120.f);
    auto panel = std::make_unique<ui::Dialog>("render.matrix.panel", ui::Icon::Grid,
                                              "Render matrix", width, "render.matrix.title");
    auto& bar = panel->actions();
    auto& status =
        bar.emplace<ui::Label>("render.matrix.status", "", ui::Font::Ui, "small", "ink-quiet");
    status.layout.width = ui::SizeRule::fraction();
    auto& grid = panel->body().emplace<OutputGrid>(status);
    grid.onChange = [this](const std::string& region, const std::string& track, bool checked) {
        json::Value matrix = version_.ticked(Ticks::Matrix);
        if (matrix.isNull()) matrix = json::Value::object();
        auto kept = json::Value::array();
        for (const auto& value : json::items(matrix, region))
            if (value.asString() != track) kept.push_back(value);
        if (checked) kept.push_back(track);
        if (kept.size() > 0)
            matrix[region] = std::move(kept);
        else
            matrix.asObject().erase(region);
        version_.tick(Ticks::Matrix, matrix.size() > 0 ? std::move(matrix) : json::Value());
        edited();
    };
    auto& done =
        bar.emplace<ui::Button>("render.matrix.close", "Done", [this] { root_.closePopup(); });
    done.icon = ui::Icon::Check;
    done.primary = true;
    root_.openPopup(std::move(panel), {}, ui::Placement::Center, [this] { rebuild(); });
    relistMatrix({});
}
}  // namespace supple::gui
