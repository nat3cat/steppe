// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The arrange view's side of the clip launcher (docs/specs/gui.md §4.15): the
// pane's place and width, the selected clips and cell, its commands, and what
// the engine says is playing or being captured.
#include <algorithm>
#include <string>
#include <utility>

#include "ruler.h"
#include "supple/views/arrange.h"
#include "supple/views/follow_words.h"
#include "supple/views/launcher.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"
#include "track_panel_header.h"

namespace supple::views {

bool ArrangeView::launcherShown() const {
    return launcherChoice_.value_or(!session().scenes.empty());
}
void ArrangeView::setLauncherShown(std::optional<bool> shown) {
    launcherChoice_ = shown;
    syncLauncher();
}
float ArrangeView::launcherWidth() const {
    return launcherPane_ && launcherPane_->visible ? launcherPane_->bounds().w : 0.0f;
}
float ArrangeView::launcherRoom() const {
    // The lanes keep at least this much before the pane takes the view.
    constexpr float kMinLanes = 120;
    return std::max(LauncherColumns::kMinWidth, bounds().w - TcpRowGeometry::width(bounds().w) -
                                                    ui::ScrollBar::kThickness - kMinLanes);
}
void ArrangeView::setLauncherWidth(float width, bool full) {
    launcherWidth_ = width > 0 ? std::max(width, LauncherColumns::kMinWidth) : 0.0f;
    launcherFull_ = full;
    syncLauncher();
}
void ArrangeView::dragLauncherWidth(float width) {
    // Past the room the lanes need, the pane fills the view; back under it,
    // the lanes return at the dragged width.
    const float room = launcherRoom();
    if (width >= room)
        setLauncherWidth(launcherWidth_ > 0 ? launcherWidth_ : room, true);
    else
        setLauncherWidth(width, false);
}
void ArrangeView::syncLauncher() {
    if (!launcherPane_) return;
    const bool shown = launcherShown();
    const bool full = shown && launcherFull_;
    LauncherColumns cols = launcherColumns(session());
    const float fit = std::max(LauncherColumns::kMinWidth, cols.contentWidth());
    const float width = launcherWidth_ > 0 ? launcherWidth_ : fit;
    const ui::SizeRule rule = full ? ui::SizeRule::fraction() : ui::SizeRule::fixed(width);
    const bool changed = launcherPane_->visible != shown || lanesColumn_->visible == full ||
                         launcherPane_->layout.width.value != rule.value ||
                         launcherPane_->layout.width.kind != rule.kind;
    launcherPane_->visible = launcherHeader_->visible = shown;
    launcherPane_->layout.width = launcherHeader_->layout.width = rule;
    lanesColumn_->visible = ruler_->visible = !full;
    // The scene columns scroll no further than their content needs.
    const float span = cols.contentWidth() - LauncherColumns::kArr;
    launcherScroll_ =
        std::clamp(launcherScroll_, 0.0f, std::max(0.0f, span - (width - LauncherColumns::kArr)));
    if (changed) {
        relayout();
        header_->invalidate();  // its Clips toggle
    }
    if (shown) {
        launcherPane_->invalidate();
        launcherHeader_->invalidate();
    }
}
void ArrangeView::selectClips(std::vector<model::Id> clips) {
    selectedCell_.reset();
    if (clips != selectedClips_) {
        selectedClips_ = std::move(clips);
        if (launcherCallbacks_.onSelection) launcherCallbacks_.onSelection(selectedClips_);
    }
    if (launcherPane_) launcherPane_->invalidate();
}
void ArrangeView::selectCell(std::optional<Cell> cell) {
    // Always told, cell or none: with a cell, a launcher cell was clicked last
    // (the app's Delete then takes clips only, and there are none).
    selectedClips_.clear();
    selectedCell_ = cell;
    if (launcherCallbacks_.onSelection) launcherCallbacks_.onSelection(selectedClips_);
    if (launcherPane_) launcherPane_->invalidate();
}
void ArrangeView::clearLauncherSelection() {
    if (selectedClips_.empty() && !selectedCell_) return;
    selectCell(std::nullopt);
}
Result<json::Value> ArrangeView::runLauncher(const std::string& command, json::Value args) {
    if (!launcherCallbacks_.run)
        return Error("gui.launcher", "the clip launcher has no command path", {},
                     "wire ArrangeView::setLauncherCallbacks");
    // Clips laid on the timeline: what they did with their keys goes to the
    // status line (gui.md §4.15).
    const bool lays =
        command == "item.add" || command == "scene.insert" || command == "arrangement.build";
    const json::Value asked = lays ? args : json::Value();
    const model::Session before = session();
    auto r = launcherCallbacks_.run(command, std::move(args));
    // Refusals reach the user with names, not ids (objectNames), and what
    // ADR-0096 M5 adds to a copy or a move in the GUI's words.
    if (!r && launcherCallbacks_.onError)
        launcherCallbacks_.onError(
            objectNames(before, modulationRefusal(before, command, r.error())));
    if (r && launcherCallbacks_.onNotice) {
        std::string notice;
        if (lays)
            if (const auto followed = followNotice(session(), command, asked, *r))
                notice = *followed;
        // Named from the session before it: a route a delete (Delete scene)
        // took with it is gone after it.
        if (const std::string mod = modulationNote(before, command, *r); !mod.empty())
            notice += (notice.empty() ? "" : " ") + mod;
        if (!notice.empty()) launcherCallbacks_.onNotice(notice);
    }
    return r;
}
void ArrangeView::setCaptureArmed(bool armed) {
    if (armed == captureArmed_) return;
    captureArmed_ = armed;
    if (launcherHeader_) launcherHeader_->invalidate();
}
void ArrangeView::setCaptureEnding(bool ending) {
    if (ending == captureEnding_) return;
    captureEnding_ = ending;
    if (launcherHeader_) launcherHeader_->invalidate();
}
void ArrangeView::setCaptureKept(std::string line) {
    if (line == captureKept_) return;
    captureKept_ = std::move(line);
    if (launcherHeader_) launcherHeader_->invalidate();
}
void ArrangeView::setLaunchRefusals(LaunchRefusals refusals) {
    if (refusals == launchRefusals_) return;
    launchRefusals_ = std::move(refusals);
    if (launcherPane_ && launcherPane_->visible) {
        launcherPane_->invalidate();
        launcherHeader_->invalidate();
    }
}
void ArrangeView::setLaunchState(LaunchViews views) {
    if (views == launchViews_) return;
    std::set<model::Id> held;
    for (const auto& [track, v] : views)
        if (v.plays != LaunchView::Plays::Arrangement) held.insert(track);
    if (held != layout_.heldTracks) {
        layout_.heldTracks = std::move(held);
        damageViews();
    }
    launchViews_ = std::move(views);
    if (launcherPane_ && launcherPane_->visible) {
        launcherPane_->invalidate();
        launcherHeader_->invalidate();
    }
}
void ArrangeView::addMarker() { ruler_->addMarker(); }
void ArrangeView::addRegion() { ruler_->addRegion(); }
const RulerStats& ArrangeView::rulerStats() const { return ruler_->stats; }

}  // namespace supple::views
