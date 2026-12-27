// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Row geometry shared by the arrange view's two columns (docs/specs/gui-arrange.md#one-row-model):
// one ordered row list per session version, one height per row and the same vertical scroll in the
// track control panel and the lanes. The global row height and per-track
// overrides live here, never in the session.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "supple/model/session.h"
#include "supple/model/take_owner.h"
#include "supple/views/automated_controls.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/selection.h"
#include "supple/views/tcp_geometry.h"

namespace supple::views {

// A visible row: a track and its indentation under the first root (the
// masters' children are at depth 0). An automation lane is a row too: it
// carries its track (and type/depth) plus the parameter it shows, and that
// parameter's envelope when it has one. A lane is keyed by its target,
// not by an envelope, so a parameter can have a lane without automation (a
// modulated one); whether a row is a lane is lane(), never `env`.
struct TrackRow {
    model::Id track;
    model::StripType type = model::StripType::Channel;
    int depth = 0;
    std::optional<model::EnvTarget> target;  // set on an automation lane
    std::optional<model::Id> env;            // the target's envelope, when it has one
    std::size_t number = 0;  // one-based visible channel/buss order, zero for masters and lanes
    bool lane() const { return target.has_value(); }
    bool operator==(const TrackRow&) const = default;
};

// The masters that have an arrange row: their lane, for a master that is
// armed or holds items.
std::set<model::Id> masterLanes(const model::Session& session);

// Whether every take of `item` is audio (or empty).
inline bool audioItem(const model::Session& session, const model::Item& item) {
    for (model::Id id : item.takes)
        if (const model::Take* take = session.takes.find(id);
            take && take->source && take->source->kind != model::Kind::Media)
            return false;
    return true;
}

// Whether a row can hold `item` (any item when null): a channel any item, a
// master's lane audio items only, busses and automation lanes none.
inline bool holdsItem(const model::Session& session, const TrackRow& row, const model::Item* item) {
    if (row.lane() || row.type == model::StripType::Buss) return false;
    return row.type == model::StripType::Channel || !item || audioItem(session, *item);
}

// Track-panel order with masters pinned last. Only the mixer hides folded
// descendants. Track pickers and render lists still need the complete tree.
std::vector<model::Id> stripOrder(const model::Session& session, bool visibleOnly = false);

// Move selected siblings as a block before a sibling or to the end.
// Each index accounts for preceding moves in the same transaction.
struct TrackMove {
    model::Id track;
    std::size_t index = 0;
};
std::vector<TrackMove> reorderMoves(const model::Session& session, model::Id track,
                                    const std::function<bool(model::Id)>& selected,
                                    std::optional<model::Id> before);
// The tracks reorderMoves would move: `track` and the selected siblings,
// in their order (`track` alone when it is not selected itself).
std::vector<model::Id> reorderGroup(const model::Session& session, model::Id track,
                                    const std::function<bool(model::Id)>& selected);

// A select callback's flag for a plain press on a selected track: the
// selection stays (a drag from there moves all of it) and the press still
// focuses the tracks; a release without a drag selects the track alone.
inline constexpr unsigned kSelectKeep = 1u << 8;

// The arrange view's horizontal viewport and vertical scroll ( zoom and scroll
// are UI state).
struct Viewport {
    double startSeconds = 0;      // time at the left edge of the lanes
    double pixelsPerSecond = 40;  // design units per second
    float scrollY = 0;            // design units scrolled past the first row
};

class TrackLayout {
  public:
    // The new project height, before any per-project or per-row choice.
    static constexpr float kDefaultHeight = TcpRowGeometry::kAllLinesHeight;
    static constexpr float kMinHeight = TcpRowGeometry::kMinHeight;
    static constexpr float kMaxHeight = 400;

    // Updates the snapshot; returns true only when a row or its height
    // changed, and always for another generation (a project of its own). A
    // track whose ancestor is a collapsed folder (Track::folderCompact == 2)
    // is hidden; a "small" folder (== 1) gets half the global height.
    bool show(const model::Session& session, std::uint64_t generation = 0);

    std::uint64_t rebuilds() const { return rebuilds_; }  // how often show() returned true
    const model::Session& session() const { return session_; }
    const std::vector<TrackRow>& rows() const { return rows_; }
    std::size_t rowCount() const { return rows_.size(); }
    std::optional<std::size_t> indexOf(model::Id track) const;   // the track's own row
    std::optional<std::size_t> indexOfEnv(model::Id env) const;  // an automation lane
    // The item and take whose chain holds `fx`, when it is an item's take
    // effect: its lanes play only over that item, while that take is active.
    std::optional<std::pair<model::Id, model::Id>> takeFxOwner(model::Id fx) const;
    // A take envelope is drawn on its item only while that take is active.
    const model::Item* activeItem(model::Id take) const;
    float envHeight() const;  // an automation lane's height (follows the global height)

    float globalHeight() const { return globalHeight_; }
    void setGlobalHeight(float h);  // absolute height, including saved row_height
    // Add design units to every track row, preserving mixed heights and
    // compact-folder sizes. Expanded-take rows share the delta among takes.
    // One geometry notification; no model/history edits.
    void adjustAllTrackHeights(float delta);
    // Per-track height in design units; <= 0 clears the override.
    void setTrackHeight(model::Id track, float h);
    void clearTrackHeights();  // every track back to the global height
    bool hasTrackHeight(model::Id track) const { return heights_.count(track) != 0; }
    // The explicit per-track overrides, by track (saving UI state).
    const std::map<model::Id, float>& heights() const { return heights_; }
    // "Show all takes": an item whose takes are spread out
    // vertically, each in a lane as tall as its track's row; the row grows to
    // hold them. An item that goes or keeps fewer than two takes drops out.
    static constexpr float kTakeBar = 26;  // the item's name bar above its take lanes
    void setTakesExpanded(model::Id item, bool on);
    bool takesExpanded(model::Id item) const { return expanded_.contains(item); }
    const std::set<model::Id>& expandedItems() const { return expanded_; }
    void clearTakesExpanded();
    // The heights and the spread items of a session with other ids, to show() next.
    void rename(const Selection::Renamed& now);
    float heightOf(std::size_t row) const { return rowHeights_[row]; }
    float yOf(std::size_t row) const { return yOffsets_[row]; }  // content space
    std::optional<std::size_t> rowAt(float y) const;             // content space
    float contentHeight() const { return contentHeight_; }
    // A plugin parameter envelope's scale (the app reads fx.describe); empty
    // or nullopt: plugin lanes are not shown.
    std::function<std::optional<EnvScale>(const model::Envelope&)> pluginScales;
    // A lane's scale: a mixer parameter's, else the plugin's.
    std::optional<EnvScale> scaleOf(const model::Envelope& env) const;
    std::optional<EnvScale> scaleOf(const model::EnvTarget& target) const;
    // A modulation route's signal range (the app reads the rack catalog);
    // empty: every source -1..1. The lanes' bands read it.
    UnipolarSource unipolarSource;
    // Modulation telemetry: each bound route's target's live offset
    // (EngineApp::modulationOffsets), given each pass through
    // ArrangeView::setModulationOffsets; empty while nothing plays.
    std::map<model::Id, double> liveOffsets;
    // The curves that play the strips' controls (ArrangeView::setAutomatedControls).
    AutomatedControls automated;
    // The tracks a clip, or a launcher stop, holds now (given each pass
    // through ArrangeView::setLaunchState): their items dim, as muted ones,
    // since the arrangement is not what they play.
    std::set<model::Id> heldTracks;
    // The lane row of a target (with or without an envelope).
    std::optional<std::size_t> indexOfTarget(const model::EnvTarget& target) const;
    // Called when the rows or a height changed (the view re-clamps its scroll,
    // refreshes its scroll bars and repaints).
    std::function<void()> onChanged;

  private:
    float baseHeight(model::Id track) const;
    std::map<model::Id, std::size_t> expandedTakeCounts() const;
    std::vector<TrackRow> planRows() const;  // the rows session_ asks for
    bool placeRows();                        // heights and offsets; true when a height changed
    void heightsChanged();
    void pruneExpanded();

    static constexpr std::uint64_t kNever = ~std::uint64_t{0};
    std::uint64_t rebuilds_ = 0;
    model::Session session_;
    std::uint64_t generation_ = kNever;
    std::uint64_t indexed_ = kNever;
    std::vector<TrackRow> rows_;
    std::map<model::Id, std::size_t> trackRows_, envRows_;
    // Made when first asked for, and dropped when the items or takes change.
    mutable std::optional<std::map<model::Id, std::pair<model::Id, model::Id>>> takeFx_;
    mutable std::optional<model::TakeOwners> takeOwners_;
    std::map<model::Id, float> heights_;
    std::set<model::Id> expanded_;
    float globalHeight_ = kDefaultHeight;
    std::vector<float> rowHeights_;
    std::vector<float> yOffsets_;
    float contentHeight_ = 0;
};

// How many tracks the user has: channels and busses. A master is not
// counted, and an automation lane is a row of its track, not a track. The
// track list's heading and the status line both say this number.
std::size_t countTracks(const model::Session& session);

}  // namespace supple::views
