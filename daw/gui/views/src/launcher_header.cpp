// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include <string>
#include <tuple>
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

ui::Rect LauncherHeader::addRect() const {
    LauncherColumns cols = launcherColumns(view_.session());
    cols.x = bounds().x;
    cols.w = bounds().w;
    cols.scroll = view_.launcherScroll();
    const ui::Rect row = scenesRow();
    return {cols.columnX(cols.scenes.size()), row.y, LauncherColumns::kArr, row.h};
}

void LauncherHeader::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const model::Session& s = view_.session();
    stats.refused = 0;
    stats.refusedScenes.clear();
    stats.names.clear();
    ui::drawPanelBar(c, b);
    c.fillRect({b.right() - 1, b.y, 1, b.h}, t.color("rule"));
    const float caption = t.type("caption");
    const auto stop = stopRect();
    ui::drawHeading(c, {b.x + 10, b.y, b.w - 20, stop.y - b.y}, ui::Icon::Launcher,
                    "Clip launcher");
    if (b.w > 242) {
        const auto n = s.scenes.size();
        c.text({b.right() - 96, b.y, 82, stop.y - b.y},
               std::to_string(n) + (n == 1 ? " scene" : " scenes"), ui::Font::Ui, caption,
               t.color("ink-quiet"), ui::kRight | ui::kMiddle);
    }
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
    for (const auto& [r, label, cell] :
         {std::tuple{stopRect(), "Stop all", Cell::Stop},
          std::tuple{arrangementRect(), "Arrangement", Cell::Arrangement}}) {
        const auto fg = key(r, cell);
        if (glyphs)
            ui::drawIcon(c, cell == Cell::Stop ? ui::Icon::Stop : ui::Icon::Arrange, r, fg, 16);
        else
            c.text(r, label, ui::Font::UiBold, caption, fg, ui::kCenter | ui::kMiddle);
    }
    // Capture, as the transport's record button: a red dot, the cell lit
    // while armed; ending on its boundary, outlined dashed as a queued cell;
    // a take kept, not committed: dark, the dot in outline, in the record red.
    stats.captureLit = view_.captureArmed();
    stats.captureEnding = stats.captureLit && view_.captureEnding();
    stats.captureKept = !stats.captureLit && !view_.captureKept().empty();
    {
        const ui::Rect r = captureRect();
        const ui::Color red = t.color("armed");
        const auto fg = key(r, Cell::Capture, stats.captureLit && !stats.captureEnding);
        if (stats.captureEnding) strokeDashed(c, r, red);
        const ui::Point dot{glyphs ? r.x + r.w / 2 : r.x + 12, r.y + r.h / 2};
        if (stats.captureKept)
            c.strokeCircle(dot, 4, red, 1.5f);
        else
            c.fillCircle(dot, 4, stats.captureLit && !stats.captureEnding ? fg : red);
        if (!glyphs)
            c.text({r.x + 18, r.y, r.w - 22, r.h}, "Capture", ui::Font::UiBold, caption, fg,
                   ui::kCenter | ui::kMiddle);
    }
    // The scene headers share the same columns and scrolling as the clips.
    const ui::Rect row = scenesRow();
    LauncherColumns cols = launcherColumns(s);
    cols.x = b.x;
    cols.w = b.w;
    cols.scroll = view_.launcherScroll();
    c.fillRect({b.x, row.y, b.w, row.h - 1}, t.color("chrome"));
    c.fillRect({b.x, row.y, b.w, 1}, t.color("rule"));
    c.save();
    c.clip({b.x, row.y, cols.scenesRight() - b.x, row.h});
    for (std::size_t col = 0; col < cols.scenes.size(); ++col) {
        const model::Scene* scene = s.scenes.find(cols.scenes[col]);
        if (!scene) continue;
        const ui::Rect cell{cols.columnX(col), row.y, LauncherColumns::kColumn, row.h};
        c.fillRect({cell.right() - 1, cell.y + 3, 1, cell.h - 6}, t.color("rule"));
        const bool playing = scenePlaying(s, view_.launchState(), cols.scenes[col]);
        const bool refused = view_.launchRefusals().scenes.contains(cols.scenes[col]);
        stats.refused += refused;
        if (refused) stats.refusedScenes.push_back(cols.scenes[col]);
        if (playing)
            drawPlaying(c, {cell.x + 4, cell.y, 14, cell.h});
        else
            drawPlay(c, {cell.x + 4, cell.y, 14, cell.h},
                     t.color("ink-quiet").withAlpha(refused ? 0.45f : 1.0f));
        if (playing) c.strokeRect(cell.inset(1), t.color("playing"), 1.5f);
        // An unnamed scene by its place, as a refusal says it (objectName).
        const std::string name = objectName(s, cols.scenes[col]);
        const std::string fit = c.elide(name, ui::Font::UiBold, caption, cell.w - 23);
        stats.names.push_back(fit);
        if (!fit.empty())
            c.text({cell.x + 19, cell.y, cell.w - 22, cell.h}, fit, ui::Font::UiBold, caption,
                   t.color(refused ? "ink-quiet" : "ink"), ui::kLeft | ui::kMiddle);
    }
    const ui::Rect add = addRect();
    ui::drawIcon(c, ui::Icon::Plus, add, t.color("ink-quiet"), 16);
    c.restore();
    // The Arr column's head.
    const ui::Rect arr{cols.arrX(), row.y, LauncherColumns::kArr, row.h};
    c.fillRect({arr.x, row.y, 1, row.h}, t.color("rule"));
    c.text(arr, "Arr", ui::Font::Ui, t.type("caption") - 1, t.color("ink-quiet"),
           ui::kCenter | ui::kMiddle);
}

std::optional<std::size_t> LauncherHeader::sceneAt(ui::Point p) const {
    const ui::Rect row = scenesRow();
    if (p.y < row.y || p.y >= row.bottom()) return std::nullopt;
    LauncherColumns cols = launcherColumns(view_.session());
    cols.x = bounds().x;
    cols.w = bounds().w;
    cols.scroll = view_.launcherScroll();
    return cols.columnAt(p.x);
}

ui::Rect LauncherHeader::sceneRect(std::size_t column) const {
    LauncherColumns cols = launcherColumns(view_.session());
    cols.x = bounds().x;
    cols.w = bounds().w;
    cols.scroll = view_.launcherScroll();
    const ui::Rect row = scenesRow();
    return {cols.columnX(column), row.y, LauncherColumns::kColumn, row.h};
}

bool LauncherHeader::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Wheel) return false;
    // The buttons' highlight: the cell under the pointer, the one pressed
    // until the press ends.
    if (e.type == T::Move || e.type == T::Enter) setHot(cellAt(e.pos));
    if (e.type == T::Leave) setHot(Cell::None);
    if (e.type == T::Up || e.type == T::Cancel) {
        setPressed(Cell::None);
        setHot(cellAt(e.pos));
    }
    if (e.type == T::Cancel) {
        if (drag_) view_.gestures().showSceneGhost(std::nullopt);
        drag_.reset();
        return true;
    }
    const LauncherColumns cols = [&] {
        LauncherColumns c = launcherColumns(view_.session());
        c.x = bounds().x;
        c.w = bounds().w;
        c.scroll = view_.launcherScroll();
        return c;
    }();
    if (drag_) {
        if (e.type == T::Move && !drag_->moving &&
            std::hypot(e.pos.x - drag_->press.x, e.pos.y - drag_->press.y) > 4)
            drag_->moving = true;
        if (e.type == T::Move && drag_->moving) {
            // Over the lanes: where the scene would lie, from the bar under
            // the pointer for its longest clip's whole bars.
            std::optional<ItemGestures::SceneGhost> ghost;
            if (const auto bar = dropBar(e.pos)) {
                const model::Session& s = view_.session();
                ItemGestures::SceneGhost g;
                g.start = s.timeMap->beatOfBar(*bar);
                g.end =
                    s.timeMap->beatOfBar(*bar + static_cast<int>(sceneBars(s, drag_->scene, *bar)));
                for (const auto& entry : s.clips)
                    if (entry.value->scene == drag_->scene) g.tracks.push_back(entry.value->track);
                ghost = std::move(g);
            }
            view_.gestures().showSceneGhost(std::move(ghost));
        }
        if (e.type == T::Up) {
            const Drag d = *drag_;
            drag_.reset();
            if (root()) root()->capture(nullptr);
            view_.gestures().showSceneGhost(std::nullopt);
            if (d.moving) {
                if (const auto bar = dropBar(e.pos)) {  // onto the timeline
                    (void)insertScene(d.scene, *bar);
                    return true;
                }
                // The column it is dropped on; past the last, the end.
                const float offset = e.pos.x - cols.x + cols.scroll;
                const auto to = static_cast<std::int64_t>(
                    std::clamp(offset / LauncherColumns::kColumn, 0.0f,
                               static_cast<float>(cols.scenes.size()) - 1.0f));
                const auto from = std::find(cols.scenes.begin(), cols.scenes.end(), d.scene);
                if (from != cols.scenes.end() && from - cols.scenes.begin() == to)
                    return true;  // back on its own column: nothing to move
                auto args = json::Value::object({{"scene", d.scene.str()}, {"to", to}});
                (void)view_.runLauncher("scene.move", std::move(args));
            }
        }
        return true;
    }
    if (e.type != T::Down) return e.type == T::Up;
    json::Value args = json::Value::object();
    if (e.button == 1 && cellAt(e.pos) != Cell::None) {
        setHot(cellAt(e.pos));
        setPressed(cellAt(e.pos));
    }
    if (e.button == 1 && stopRect().contains(e.pos)) {
        (void)view_.runLauncher("launch.stop", std::move(args));
        return true;
    }
    if (e.button == 1 && arrangementRect().contains(e.pos)) {
        (void)view_.runLauncher("launch.arrangement", std::move(args));
        return true;
    }
    if (e.button == 1 && captureRect().contains(e.pos)) {
        if (view_.launcherCallbacks().capture)
            view_.launcherCallbacks().capture(!view_.captureArmed());
        return true;
    }
    if (e.button == 1 && addRect().contains(e.pos)) {
        (void)view_.runLauncher("scene.add", std::move(args));
        return true;
    }
    const auto column = sceneAt(e.pos);
    if (!column) return true;
    const model::Id scene = cols.scenes[*column];
    const ui::Rect cell = sceneRect(*column);
    if (e.button == 3) {
        openSceneMenu(scene, e.pos);
        return true;
    }
    if (e.button != 1) return true;
    if (e.pos.x < cell.x + 16) {  // its ▶ launches it
        args["scene"] = scene.str();
        (void)view_.runLauncher("launch.scene", std::move(args));
    } else if (e.clicks >= 2) {
        renameScene(scene, e.pos);
    } else {
        drag_ = Drag{scene, e.pos, false};
        if (root()) root()->capture(this);
    }
    return true;
}

std::optional<int> LauncherHeader::dropBar(ui::Point p) const {
    if (!view_.lanesRect().contains(p) || view_.launcherFull()) return std::nullopt;
    const model::Session& s = view_.session();
    const double beat = s.timeMap->beatAt(std::max(0.0, view_.timeAt(p.x)));
    return s.timeMap->barBeat(beat).bar;
}

bool LauncherHeader::insertScene(model::Id scene, int bar) {
    auto args = json::Value::object({{"scene", scene.str()},
                                     {"bar", static_cast<std::int64_t>(bar)},
                                     {"bars", sceneBars(view_.session(), scene, bar)}});
    addLaying(args, view_.sceneLaying());
    return static_cast<bool>(view_.runLauncher("scene.insert", std::move(args)));
}

Result<json::Value> LauncherHeader::layOut(
    const std::vector<std::pair<model::Id, std::int64_t>>& sequence, int bar) {
    json::Value args = json::Value::object();
    json::Value entries = json::Value::array();
    for (const auto& [scene, bars] : sequence) {
        entries.push_back(json::Value::object({{"scene", scene.str()}, {"bars", bars}}));
    }
    args["sequence"] = std::move(entries);
    args["bar"] = static_cast<std::int64_t>(bar);
    addLaying(args, view_.sceneLaying());
    return view_.runLauncher("arrangement.build", std::move(args));
}

}  // namespace supple::views
