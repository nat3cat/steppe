// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "launcher_internal.h"
#include "supple/time/timeline.h"
#include "supple/ui/canvas.h"
#include "supple/ui/design.h"
#include "supple/ui/root.h"
#include "supple/ui/theme.h"
#include "supple/views/arrange.h"
#include "supple/views/launcher.h"
#include "supple/views/object_name.h"

namespace supple::views {

// The laying's choices as the commands take them (scene.insert,
// arrangement.build).
void addLaying(json::Value& args, const SceneLaying& laying) {
    if (laying.followSong) args["follow"] = "chords";
    if (laying.writeContext) args["write_context"] = true;
}

LauncherHeader::LauncherHeader(ArrangeView& view) : Node("launcher-header"), view_(view) {
    interactive = true;
    clipsChildren = true;
}

ui::Rect LauncherHeader::scenesRow() const {
    const ui::Rect b = bounds();
    const float h = std::min(31.f, b.h * 0.32f);
    return {b.x, b.bottom() - h, b.w, h};
}

namespace {
// The header's row of cells: their widths with words, the gap and margin.
// Each as wide as its words need with a little room (Capture's after its
// dot), so the words fit a pane three scenes wide.
constexpr float kStopWide = 60, kArrangementWide = 92, kCaptureWide = 76, kCellGap = 6,
                kCellMargin = 8;
}  // namespace

bool LauncherHeader::glyphCells() const {
    return bounds().w <
           2 * kCellMargin + kStopWide + kArrangementWide + kCaptureWide + 2 * kCellGap;
}

ui::Rect LauncherHeader::stopRect() const {
    const ui::Rect b = bounds();
    return {b.x + kCellMargin, scenesRow().y - 33, glyphCells() ? kGlyphCell : kStopWide, 26};
}

ui::Rect LauncherHeader::arrangementRect() const {
    const ui::Rect s = stopRect();
    return {s.right() + kCellGap, s.y, glyphCells() ? kGlyphCell : kArrangementWide, s.h};
}

ui::Rect LauncherHeader::captureRect() const {
    const ui::Rect a = arrangementRect();
    return {a.right() + kCellGap, a.y, glyphCells() ? kGlyphCell : kCaptureWide, a.h};
}

ui::Hint LauncherHeader::hintAt(ui::Point p) const {
    if (stopRect().contains(p)) return {"Stop all", {}};
    if (arrangementRect().contains(p)) return {"Arrangement", {}};
    if (captureRect().contains(p))
        return {view_.captureKept().empty() ? std::string("Capture") : view_.captureKept(), {}};
    return hint;
}

LauncherHeader::Cell LauncherHeader::cellAt(ui::Point p) const {
    if (stopRect().contains(p)) return Cell::Stop;
    if (arrangementRect().contains(p)) return Cell::Arrangement;
    if (captureRect().contains(p)) return Cell::Capture;
    return Cell::None;
}

void LauncherHeader::setHot(Cell cell) {
    if (cell == hot_) return;
    hot_ = cell;
    invalidate();
}

void LauncherHeader::setPressed(Cell cell) {
    if (cell == pressed_) return;
    pressed_ = cell;
    invalidate();
}

void LauncherHeader::onHover(bool hovered) {
    if (!hovered) setHot(Cell::None);
}

LauncherColumns LauncherHeader::columns() const { return view_.launcherColumns(bounds()); }

ui::Rect LauncherHeader::addRect() const {
    const LauncherColumns cols = columns();
    const ui::Rect row = scenesRow();
    return {cols.columnX(cols.count), row.y, LauncherColumns::kArr, row.h};
}

std::optional<std::size_t> LauncherHeader::sceneAt(ui::Point p) const {
    const ui::Rect row = scenesRow();
    if (p.y < row.y || p.y >= row.bottom()) return std::nullopt;
    return columns().columnAt(p.x);
}

ui::Rect LauncherHeader::sceneRect(std::size_t column) const {
    const ui::Rect row = scenesRow();
    return {columns().columnX(column), row.y, LauncherColumns::kColumn, row.h};
}

void LauncherHeader::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    stats = {};
    ui::drawPanelBar(c, b);
    c.fillRect({b.right() - 1, b.y, 1, b.h}, t.color("rule"));
    const float top = stopRect().y - b.y;
    ui::drawHeading(c, {b.x + 10, b.y, b.w - 20, top}, ui::Icon::Launcher, "Clip launcher");
    if (b.w > 242) {
        const std::size_t n = view_.launcherGrid().scenes().size();
        c.text({b.right() - 96, b.y, 82, top}, std::to_string(n) + (n == 1 ? " scene" : " scenes"),
               ui::Font::Ui, t.type("caption"), t.color("ink-quiet"), ui::kRight | ui::kMiddle);
    }
    paintButtons(c);
    paintScenes(c);
}

void LauncherHeader::paintButtons(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const float caption = t.type("caption");
    const bool glyphs = glyphCells();
    stats.glyphCells = glyphs;
    stats.hot = pressed_ == Cell::None ? hot_ : Cell::None;
    stats.pressed = pressed_;
    auto key = [&](const ui::Rect& r, Cell cell, bool active = false) {
        ui::KeyState state;
        state.down = pressed_ == cell;
        state.hot = stats.hot == cell;
        if (active) state.active = t.color("armed");
        return ui::drawKey(c, r, state);
    };
    auto button = [&](const ui::Rect& r, Cell cell, ui::Icon icon, const char* label) {
        const ui::Color ink = key(r, cell);
        if (glyphs)
            ui::drawIcon(c, icon, r, ink, 16);
        else
            c.text(r, label, ui::Font::UiBold, caption, ink, ui::kCenter | ui::kMiddle);
    };
    button(stopRect(), Cell::Stop, ui::Icon::Stop, "Stop all");
    button(arrangementRect(), Cell::Arrangement, ui::Icon::Arrange, "Arrangement");
    // Capture, as the transport's record button: a red dot, the cell lit
    // while armed; ending on its boundary, outlined dashed as a queued cell;
    // a take kept, not committed: dark, the dot in outline.
    stats.captureLit = view_.captureArmed();
    stats.captureEnding = stats.captureLit && view_.captureEnding();
    stats.captureKept = !stats.captureLit && !view_.captureKept().empty();
    const bool lit = stats.captureLit && !stats.captureEnding;
    const ui::Rect r = captureRect();
    const ui::Color red = t.color("armed");
    const ui::Color ink = key(r, Cell::Capture, lit);
    if (stats.captureEnding) strokeDashed(c, r, red);
    const ui::Point dot{glyphs ? r.x + r.w / 2 : r.x + 12, r.y + r.h / 2};
    if (stats.captureKept)
        c.strokeCircle(dot, 4, red, 1.5f);
    else
        c.fillCircle(dot, 4, lit ? ink : red);
    if (!glyphs)
        c.text({r.x + 18, r.y, r.w - 22, r.h}, "Capture", ui::Font::UiBold, caption, ink,
               ui::kCenter | ui::kMiddle);
}

void LauncherHeader::paintScenes(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const float caption = t.type("caption");
    const LauncherGrid& grid = view_.launcherGrid();
    const LauncherColumns cols = columns();
    const ui::Rect b = bounds(), row = scenesRow();
    c.fillRect({b.x, row.y, b.w, row.h - 1}, t.color("chrome"));
    c.fillRect({b.x, row.y, b.w, 1}, t.color("rule"));
    c.save();
    c.clip({b.x, row.y, cols.scenesRight() - b.x, row.h});
    for (std::size_t col = 0; col < cols.count; ++col) {
        const model::Id scene = grid.scenes()[col];
        const ui::Rect cell = sceneRect(col);
        c.fillRect({cell.right() - 1, cell.y + 3, 1, cell.h - 6}, t.color("rule"));
        const bool refused = view_.launchRefusals().scenes.contains(scene);
        if (refused) {
            ++stats.refused;
            stats.refusedScenes.push_back(scene);
        }
        const ui::Rect symbol{cell.x + 4, cell.y, 14, cell.h};
        if (grid.scenePlaying(view_.launchState(), scene)) {
            drawPlaying(c, symbol);
            c.strokeRect(cell.inset(1), t.color("playing"), 1.5f);
        } else {
            drawPlay(c, symbol, t.color("ink-quiet").withAlpha(refused ? 0.45f : 1.0f));
        }
        const std::string fit =
            c.elide(objectName(view_.session(), scene), ui::Font::UiBold, caption, cell.w - 23);
        stats.names.push_back(fit);
        if (!fit.empty())
            c.text({cell.x + 19, cell.y, cell.w - 22, cell.h}, fit, ui::Font::UiBold, caption,
                   t.color(refused ? "ink-quiet" : "ink"), ui::kLeft | ui::kMiddle);
    }
    ui::drawIcon(c, ui::Icon::Plus, addRect(), t.color("ink-quiet"), 16);
    c.restore();
    // The Arr column's head.
    const ui::Rect arr{cols.arrX(), row.y, LauncherColumns::kArr, row.h};
    c.fillRect({arr.x, row.y, 1, row.h}, t.color("rule"));
    c.text(arr, "Arr", ui::Font::Ui, caption - 1, t.color("ink-quiet"), ui::kCenter | ui::kMiddle);
}

bool LauncherHeader::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    switch (e.type) {
        case T::Wheel:
            return false;
        case T::Leave:
            setHot(Cell::None);
            return drag_.has_value();
        case T::Down:
            if (!drag_) press(e);
            return true;
        case T::Cancel:
            setPressed(Cell::None);
            setHot(cellAt(e.pos));
            if (drag_) view_.gestures().showSceneGhost(std::nullopt);
            drag_.reset();
            return true;
        case T::Up:
            setPressed(Cell::None);
            setHot(cellAt(e.pos));
            if (drag_) drop(e);
            return true;
        default:
            setHot(cellAt(e.pos));
            if (drag_) dragTo(e);
            return drag_.has_value();
    }
}

void LauncherHeader::press(const ui::PointerEvent& e) {
    const Cell cell = cellAt(e.pos);
    if (e.button == 1 && cell != Cell::None) {
        setHot(cell);
        setPressed(cell);
        pressCell(cell);
        return;
    }
    if (e.button == 1 && addRect().contains(e.pos)) {
        (void)view_.runLauncher("scene.add", json::Value::object());
        return;
    }
    const auto column = sceneAt(e.pos);
    if (!column) return;
    const model::Id scene = view_.launcherGrid().scenes()[*column];
    if (e.button == 3) openSceneMenu(scene, e.pos);
    if (e.button != 1) return;
    if (e.pos.x < sceneRect(*column).x + 16) {  // its ▶
        (void)view_.runLauncher("launch.scene", json::Value::object({{"scene", scene.str()}}));
    } else if (e.clicks >= 2) {
        renameScene(scene, e.pos);
    } else {
        drag_ = Drag{scene, e.pos, false};
        if (root()) root()->capture(this);
    }
}

void LauncherHeader::pressCell(Cell cell) {
    if (cell == Cell::Stop) (void)view_.runLauncher("launch.stop", json::Value::object());
    if (cell == Cell::Arrangement)
        (void)view_.runLauncher("launch.arrangement", json::Value::object());
    if (cell == Cell::Capture && view_.launcherCallbacks().capture)
        view_.launcherCallbacks().capture(!view_.captureArmed());
}

void LauncherHeader::dragTo(const ui::PointerEvent& e) {
    if (std::hypot(e.pos.x - drag_->press.x, e.pos.y - drag_->press.y) > kDragStart)
        drag_->moving = true;
    if (!drag_->moving) return;
    // Over the lanes: where the scene would lie, for its longest clip's whole
    // bars.
    std::optional<ItemGestures::SceneGhost> ghost;
    if (const auto bar = dropBar(e.pos)) {
        const model::Session& s = view_.session();
        const auto bars = static_cast<int>(sceneBars(s, drag_->scene, *bar));
        ghost = ItemGestures::SceneGhost{};
        ghost->start = s.timeMap->beatOfBar(*bar);
        ghost->end = s.timeMap->beatOfBar(*bar + bars);
        for (const auto& clip : s.clips)
            if (clip.value->scene == drag_->scene) ghost->tracks.push_back(clip.value->track);
    }
    view_.gestures().showSceneGhost(std::move(ghost));
}

void LauncherHeader::drop(const ui::PointerEvent& e) {
    const Drag held = *drag_;
    drag_.reset();
    if (root()) root()->capture(nullptr);
    view_.gestures().showSceneGhost(std::nullopt);
    if (!held.moving) return;
    if (const auto bar = dropBar(e.pos)) return insertScene(held.scene, *bar);
    // The column it is dropped on; past the last, the end.
    const LauncherColumns cols = columns();
    const float along = (e.pos.x - cols.columnX(0)) / LauncherColumns::kColumn;
    const auto last = static_cast<float>(cols.count) - 1.0f;
    const auto to = static_cast<std::size_t>(std::clamp(along, 0.0f, std::max(0.0f, last)));
    if (view_.launcherGrid().columnOf(held.scene) == to) return;
    (void)view_.runLauncher("scene.move",
                            json::Value::object({{"scene", held.scene.str()},
                                                 {"to", static_cast<std::int64_t>(to)}}));
}

std::optional<int> LauncherHeader::dropBar(ui::Point p) const {
    if (!view_.lanesRect().contains(p) || view_.launcherFull()) return std::nullopt;
    const time::TimeMap& map = *view_.session().timeMap;
    return map.barBeat(map.beatAt(std::max(0.0, view_.timeAt(p.x)))).bar;
}

void LauncherHeader::insertScene(model::Id scene, int bar) {
    auto args = json::Value::object({{"scene", scene.str()},
                                     {"bar", static_cast<std::int64_t>(bar)},
                                     {"bars", sceneBars(view_.session(), scene, bar)}});
    addLaying(args, view_.sceneLaying());
    (void)view_.runLauncher("scene.insert", std::move(args));
}

}  // namespace supple::views
