// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher pane (docs/specs/gui.md §4.15; ADR-0097, step L3):
// scenes as columns between the track panel and the lanes, on the arrange
// view's one row model, and its cell in the arrange header row. The pane
// draws what the session holds and what the engine plays (LaunchView, given
// each pass); every edit and launch is a command through its callbacks.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/base/result.h"
#include "supple/json/value.h"
#include "supple/model/session.h"
#include "supple/peaks/peaks.h"
#include "supple/time/timeline.h"
#include "supple/ui/geometry.h"
#include "supple/ui/gl.h"
#include "supple/ui/node.h"
#include "supple/ui/theme.h"
#include "supple/views/item_gestures.h"
#include "supple/views/object_name.h"
#include "supple/views/scene_laying.h"

namespace supple::views {

class ArrangeView;

// What one track with clips plays, as the engine hears it (from
// EngineApp::launchState; the views do not see the engine).
struct LaunchView {
    enum class Plays { Arrangement, Clip, Held, Stopped };
    Plays plays = Plays::Arrangement;
    std::optional<model::Id> clip;   // Clip and Held
    std::optional<double> position;  // Clip: in its period, in the clip's unit
    // A queued launch: a clip, a stop, or the arrangement.
    enum class Queued { None, Clip, Stop, Arrangement };
    Queued queued = Queued::None;
    std::optional<model::Id> queuedClip;
    bool operator==(const LaunchView&) const = default;
};
using LaunchViews = std::map<model::Id, LaunchView>;  // by track

// What a press would be refused for right now, by clip and by scene, with
// the refusal's code (EngineApp::launchRefusal and sceneLaunchRefusal; the
// views do not see the engine). A clip: track.frozen, launch.memory,
// launch.clip. A scene: launch.scene (nothing it holds can
// play) or the first refusal among the clips it would launch together.
// Transport-state refusals (no engine, a relocation, a full queue) are not
// here. The pane draws these clips, and these scenes' ▶, dimmed as a muted
// clip is; a click still asks, and its refusal reaches the status line.
struct LaunchRefusals {
    std::map<model::Id, std::string> clips, scenes;
    bool operator==(const LaunchRefusals&) const = default;
};

struct LauncherCallbacks {
    // One command per gesture (launches are actions, edits one undo step).
    std::function<Result<json::Value>(const std::string&, json::Value)> run;
    std::function<void(const Error&)> onError;
    // A double-click on a clip: open its editor (MIDI: the piano roll; audio:
    // the inspector).
    std::function<void(model::Id clip)> open;
    // The selected clips changed, or a cell was selected (selectedCell set
    // then): the app's selection and Delete follow.
    std::function<void(const std::vector<model::Id>& clips)> onSelection;
    // Removes clips in one undo step (the menu's Delete).
    std::function<void(const std::vector<model::Id>& clips)> remove;
    // The header's Capture toggle pressed: arm (true) or end and commit
    // (false) the capture of launches (launch.capture, launch.commit).
    std::function<void(bool on)> capture;
    // The clip menu's Take FX…: open the chain of the clip's active take.
    std::function<void(model::Id take)> takeFx;
    // What laying clips on the timeline did with their keys (followNotice),
    // for the status line; not called when there is nothing to say.
    std::function<void(const std::string&)> onNotice;
};

// The scenes, in column order.
std::vector<model::Id> scenesInOrder(const model::Session& session);

// Which clip is in each cell. A paint asks this of every cell in view, so it
// is worked out once for a session (ArrangeView::launcherGrid).
class LauncherGrid {
  public:
    LauncherGrid() = default;
    explicit LauncherGrid(const model::Session& session);
    const std::vector<model::Id>& scenes() const { return scenes_; }  // in column order
    std::optional<std::size_t> columnOf(model::Id scene) const;
    std::optional<model::Id> clip(model::Id track, model::Id scene) const;
    // Whether a track has any clip (an empty cell's stop square shows only then).
    bool hasClips(model::Id track) const { return clips_.contains(track); }
    // Whether every clip of a scene plays now (its header is outlined).
    bool scenePlaying(const LaunchViews& views, model::Id scene) const;

  private:
    std::vector<model::Id> scenes_;
    std::map<model::Id, std::map<model::Id, model::Id>> clips_;  // by track, then scene
};

// The pane's geometry, shared by its body and its header cell: one column
// per scene, then the Arr column, which stays at the pane's right edge while
// the scene columns scroll under it.
struct LauncherColumns {
    static constexpr float kColumn = 82;  // a scene's column
    static constexpr float kArr = 28;     // the Arr column, and the header's + cell
    static constexpr float kMinWidth = 2 * kColumn + kArr;
    std::size_t count = 0;  // the scenes
    float x = 0, w = 0;     // the pane's
    float scroll = 0;       // the scene columns scrolled left
    // The x of a scene column's left edge, and the column under an x.
    float columnX(std::size_t column) const {
        return x + static_cast<float>(column) * kColumn - scroll;
    }
    std::optional<std::size_t> columnAt(float px) const;
    float arrX() const { return x + w - kArr; }
    // The right edge the scene columns are drawn up to (the Arr column's left).
    float scenesRight() const { return arrX(); }
    // Width that shows every column, the + cell and the Arr column.
    float contentWidth() const { return static_cast<float>(count) * kColumn + 2 * kArr; }
};

// A clip's colour: its own when the theme knows it, else its track's, else the
// channel colour.
ui::Color clipColor(const ui::Theme& theme, const model::Session& session, const model::Clip& clip);

class LauncherPane : public ui::Node {
  public:
    static constexpr float kEdge = 4;  // the resize zone at the pane's right edge
    // `peaks` and `resolve` draw audio clips' waveforms, as the lanes do.
    using Resolve = std::function<std::filesystem::path(const model::MediaSource&)>;
    LauncherPane(ArrangeView& view, peaks::PeakService& peaks, Resolve resolve);
    void paint(ui::Canvas& canvas) override;
    // The clips' content (notes or waveform, over one period) by the shared
    // item-body functions (item_body.h).
    void paintGl(const ui::GlFrame& frame) override;
    bool onPointer(const ui::PointerEvent& e) override;
    ui::Cursor cursorAt(ui::Point p) const override;
    // A row's cell in a scene column (window coordinates).
    ui::Rect cellRect(std::size_t row, std::size_t column) const;
    // A clip's launch zone (the ▶ in its name bar) and an empty cell's stop
    // square, as a press finds them.
    static ui::Rect playZone(const ui::Rect& cell);
    static ui::Rect stopZone(const ui::Rect& cell);
    // The strip at the foot of a clip's body that holds its key mark
    // (clipKeyMark), under the preview: its height, 0 for no mark or a body
    // too low for one.
    static constexpr float kKeyStrip = 12;
    static float keyStrip(const ui::Rect& body, const std::string& keyMark);
    // A clip's content area: its cell under the name bar.
    static ui::Rect bodyRect(const ui::Rect& cell);
    // The lowest body (above its key strip) that shows an audio clip's fades.
    static constexpr float kFadeRoom = 8;
    // What a press at `p` lands on: a clip's ▶ or body, an empty cell's stop
    // square or the rest of it, a row's Arr dot.
    struct Hit {
        enum class Kind { None, Play, Body, Stop, Cell, Arr };
        Kind kind = Kind::None;
        std::size_t row = 0;
        model::Id track;
        std::optional<model::Id> scene, clip;
    };
    Hit hitAt(ui::Point p) const;
    // Where one dragged item would become a clip, from the cell under the
    // pointer: rows down (a move's row offset) and scenes along (its place in
    // its track's run).
    struct DropCell {
        std::ptrdiff_t row = 0, scene = 0;
    };
    // Items dragged from the lanes over the pane (ItemGestures): each item's
    // cell (`cells`, from the cell under `at`) outlined as it would take its
    // clip (empty, on a channel) or not. A cell past the rows or the scenes,
    // or on an automation lane, or `refused` (an item on a hidden track),
    // refuses the whole drop: the cell under `at` is outlined so.
    void showDrop(std::optional<ui::Point> at, std::vector<DropCell> cells = {},
                  bool refused = false);
    ui::Rect arrRect(std::size_t row) const;
    // What the last paint drew (tests).
    struct Stats {
        std::size_t cells = 0, clips = 0, empty = 0;
        std::vector<std::string> names;  // the clips' names as drawn
        std::vector<std::string> keys;   // their key marks as drawn ("Dm"; "" for none)
        std::size_t playing = 0, held = 0, queued = 0, arrLit = 0, selected = 0, squares = 0,
                    dropShown = 0;
        bool dropTakes = false;      // the cell under a drop outlined as taking it (focus)
        std::size_t dropHidden = 0;  // a drop's cells out of view, said as "+N" at the edge
        int refused = 0;  // clips drawn dimmed: a press is refused (ArrangeView::launchRefusals)
        std::vector<model::Id> refusedClips;  // those clips, in drawing order
        std::size_t notes = 0, columns = 0, pending = 0, fades = 0;  // the last paintGl's
    } stats;

  private:
    LauncherColumns columns() const;
    // Calls draw(row's index, its track) for each channel's own row between `top`
    // and `bottom`: clips are on channels only.
    template <typename Draw>
    void eachChannelRow(float top, float bottom, Draw draw) const;
    void paintEmpty(ui::Canvas& c, const ui::Rect& cell, model::Id track, model::Id scene);
    void paintClip(ui::Canvas& c, const ui::Rect& cell, model::Id id, const model::Clip& clip);
    void paintArr(ui::Canvas& c, const ui::Rect& rect, model::Id track);
    // Where what is in hand would land, or that the cell refuses it.
    void paintDrop(ui::Canvas& c);
    void paintItemsDrop(ui::Canvas& c, const Hit& over);
    // A drop's cells out of view, as "+N" at the edge most of them lie beyond.
    struct Hidden {
        std::size_t right = 0, left = 0, below = 0, above = 0;
    };
    void paintHidden(ui::Canvas& c, const Hidden& hidden, const ui::Rect& shown,
                     const ui::Rect& under) const;
    // A clip's notes or waveform and fades, up to `right`.
    void paintBody(const ui::GlFrame& frame, const ui::Rect& cell, model::Id id,
                   const model::Clip& clip, float right);
    // An audio clip's fades over its body, one pass across `full`; the fades drawn.
    std::size_t drawClipFades(const ui::Rect& body, const ui::Rect& full, const model::Clip& clip,
                              std::uint32_t rgba, std::uint32_t shade);
    // What the track plays; null while the engine has not said.
    const LaunchView* playsOn(model::Id track) const;

    void press(const ui::PointerEvent& e);
    void pressClip(const ui::PointerEvent& e, const Hit& hit);
    void addClip(const Hit& hit);
    void dragTo(const ui::PointerEvent& e);
    void drop(const ui::PointerEvent& e);
    ArrangeView& view_;
    peaks::PeakService& peaks_;
    Resolve resolve_;
    std::optional<ui::RectRenderer> notes_;
    std::optional<ui::StripRenderer> strips_;
    bool glFailed_ = false;
    const ui::Theme* theme_ = nullptr;  // from the last paint (paintGl has no canvas)
    bool resizing_ = false;
    float pressX_ = 0, pressWidth_ = 0;
    // A clip held by the pointer: dragged to another cell it moves there
    // (with Ctrl a copy); an occupied cell refuses it.
    struct Drag {
        model::Id clip;
        ui::Point press;
        bool moving = false;
        Hit over;
    };
    std::optional<Drag> drag_;
    std::optional<ui::Point> dropAt_;
    std::vector<DropCell> dropCells_;
    bool dropRefused_ = false;
    bool dropAllowed(const Hit& over) const;
    // The clip's copy on the lanes under `p` (a channel's own row), if any.
    std::optional<ItemGestures::ClipGhost> timelineGhost(model::Id clip, ui::Point p,
                                                         bool free) const;
    void openClipMenu(model::Id clip, ui::Point at);
    void renameClip(model::Id clip, ui::Point at);
    void setClip(model::Id clip, const char* field, json::Value value);
    void duplicateClip(model::Id clip);
};

// The pane's cell in the arrange header row: stop and arrangement for every
// track, and the scene headers in the ruler band's lowest row.
class LauncherHeader : public ui::Node {
  public:
    explicit LauncherHeader(ArrangeView& view);
    void paint(ui::Canvas& canvas) override;
    bool onPointer(const ui::PointerEvent& e) override;
    void onHover(bool hovered) override;
    // The buttons, and the scene headers' row (window coordinates).
    ui::Rect stopRect() const;
    ui::Rect arrangementRect() const;
    ui::Rect scenesRow() const;
    ui::Rect captureRect() const;  // the Capture toggle, lit while armed
    ui::Rect addRect() const;      // the + cell after the last scene
    // Stop all, Arrangement and Capture sit in one row. Where their words
    // don't fit (a pane one or two scenes wide), all three are glyph cells
    // (kGlyphCell wide) whose names are their hints, so none overlaps at
    // any width the pane allows.
    static constexpr float kGlyphCell = 32;
    bool glyphCells() const;
    ui::Hint hintAt(ui::Point p) const override;
    // The header's three buttons. Each highlights as a ui::Button does: its
    // face raised under the pointer, the selection while pressed (until the
    // press ends, wherever the pointer goes), under any lit state of its own.
    enum class Cell { None, Stop, Arrangement, Capture };
    Cell cellAt(ui::Point p) const;
    Cell hotCell() const { return hot_; }          // under the pointer
    Cell pressedCell() const { return pressed_; }  // held by a press
    // What the last paint drew (tests).
    struct Stats {
        Cell hot = Cell::None;      // the cell drawn raised (hovered, not pressed)
        Cell pressed = Cell::None;  // the cell drawn in the selection
        bool captureLit = false;
        bool captureEnding = false;  // lit, outlined dashed (ArrangeView::captureEnding)
        bool captureKept = false;    // dark, its dot in outline (ArrangeView::captureKept)
        bool glyphCells = false;     // Stop all, Arrangement and Capture drawn as glyphs
        int refused = 0;             // scenes whose ▶ is dimmed (ArrangeView::launchRefusals)
        std::vector<model::Id> refusedScenes;  // those scenes, in column order
        std::vector<std::string> names;        // the scenes' names as drawn
    } stats;
    // The scene column under x in the headers' row, and its ▶.
    std::optional<std::size_t> sceneAt(ui::Point p) const;
    ui::Rect sceneRect(std::size_t column) const;

  private:
    void openSceneMenu(model::Id scene, ui::Point at);
    void renameScene(model::Id scene, ui::Point at);
    // A scene laid on the timeline from `bar`; a refusal goes to onError.
    void insertScene(model::Id scene, int bar);
    LauncherColumns columns() const;
    void paintButtons(ui::Canvas& c);
    void paintScenes(ui::Canvas& c);
    void press(const ui::PointerEvent& e);
    void pressCell(Cell cell);
    void dragTo(const ui::PointerEvent& e);
    void drop(const ui::PointerEvent& e);
    // The bar a scene dragged onto the lanes lands on: the bar under `p`.
    std::optional<int> dropBar(ui::Point p) const;
    ArrangeView& view_;
    // A scene header held by the pointer: dragged sideways it moves its column.
    struct Drag {
        model::Id scene;
        ui::Point press;
        bool moving = false;
    };
    std::optional<Drag> drag_;
    Cell hot_ = Cell::None;
    Cell pressed_ = Cell::None;
    void setHot(Cell cell);
    void setPressed(Cell cell);
};

}  // namespace supple::views
