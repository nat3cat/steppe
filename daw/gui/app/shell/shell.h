// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The shell: the arrange view in the window with a transport bar above and a
// status line below. It also owns the wiring between the views and the app:
// selection, commands (the bus, Origin::Ui) and the meter feed.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "arrange/launch_capture.h"
#include "arrange/launch_views.h"
#include "arrange/selection_edit.h"
#include "mixer/live_automation.h"
#include "mixer/meter_feed.h"
#include "mixer/strip_menus.h"
#include "panels/browser_drag.h"
#include "panels/status_line.h"
#include "plugins/fx_attention.h"
#include "rack/modulation_status.h"
#include "shell/app_actions.h"
#include "shell/noted_ids.h"
#include "shell/ui_commands.h"
#include "shell/workspace.h"
#include "supple/engine/app.h"
#include "supple/json/value.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/geometry.h"
#include "supple/ui/node.h"
#include "supple/views/arrange.h"
#include "supple/views/selection.h"

namespace supple::ui {
class Root;
}  // namespace supple::ui

namespace supple::gui {

class TransportBar;
struct EngineReadout;

struct TrackMenu;

class Shell {
  public:
    Shell(UiCommands& commands, views::Selection& selection, std::string status,
          peaks::PeakService& peaks, MeterFeed& meters, StripMenus::InputsSource inputs = {});
    ~Shell();
    // The tree to hand to ui::Root::setContent (the shell keeps pointers into
    // it). Needs the root (the transport bar's forms are popups) and the
    // actions (its buttons run the same actions the keymap does).
    std::unique_ptr<Workspace> build(ui::Root& root, AppActions& actions, DockPanels panels = {});
    // The playhead lives on the root's overlay tree: call after
    // setContent.
    void installOverlay(ui::Root& root);
    void setStatus(const std::string& text);  // the note after the status line's counts
    StatusNote note;
    // Brings the view up to the model's head version; invalidates what changed.
    void sync(bool event = true);
    FxAttention& attention() { return attention_; }  // the marks' source (tests set its status)
    std::optional<std::chrono::steady_clock::time_point> nextDeadline() const;
    views::ArrangeView* arrange() const { return arrange_; }
    // The launcher header's Capture toggle (serviced on every pass).
    CaptureControl& capture() { return capture_; }
    // The track row under `p`, its control panel and its lane together, as
    // a place to drop something on the track (a plugin from the side
    // panel's browser). An automation lane is not one.
    std::optional<TrackTarget> trackTargetAt(ui::Point p) const;
    // Where a file dragged from the side panel's browser would land: the
    // lane of the row under `p` that can hold items, or the empty space
    // under the last row (a new track). Nothing elsewhere.
    std::optional<ui::Rect> fileTargetAt(ui::Point p) const;
    json::Value saveTransportLayout() const;
    void loadTransportLayout(const json::Value& value);
    // The meters the TCP shows; the app sets the source (EngineApp::meters())
    // and polls once per frame. Shared with the mixer: one feed, one poll.
    MeterFeed& meters() { return meters_; }
    views::Selection& selection() { return selection_; }
    // The strips' input, output and envelope menus, for the mixer too. Once built.
    StripMenus& menus() { return *menus_; }
    // The restart notice's "Show report": the app opens the crash report viewer on the incident.
    std::function<void(const std::string& incident)> showCrashReport;
    // The engine's events since the last batch (EngineApp::takeEvents): what
    // they say about a recording goes to the status line (recordingNote).
    void engineEvents(const std::vector<std::pair<std::string, json::Value>>& events);
    // The engine readout the transport bar reads, for the top bar to show
    // (Chrome::setEngineReadout); unset: it is not shown.
    std::function<void(const EngineReadout&)> onEngineReadout;
    std::function<void(double db)> onClickLevel;  // TransportBar::onClickLevel
    // The TCP's output click hands the matrix its strip and popup anchor.
    std::function<void(const model::Id&, const ui::Rect&)> onRouting;
    // The track's colour menu (model::kTrackColors and "None"), at `anchor`
    // (an empty rect: the window's centre). The ui.track.color action uses it;
    // the TCP's right-click menu offers it too.
    Status openColorMenu(const model::Id& track, const ui::Rect& anchor);
    // The channel count menu (the ui.track.channels action; the track menu's Channels…).
    Status openChannelsMenu(const model::Id& track, const ui::Rect& anchor);
    // Adds a strip of a type ("channel", "buss", "master") and selects it: the
    // TCP's "+ track", and a double-click on the TCP's or the mixer's empty space.
    void addStrip(std::string_view type);

  private:
    void buildArrange(ui::Node& body, AppActions& actions);
    void joinTrackPanel(AppActions& actions);
    void addViewActions(AppActions& actions);
    bool showProject();  // the head version, if it is not shown yet; true if so
    void commit(std::string_view command, json::Value args, std::string gesture);

    UiCommands& commands_;
    engine::EngineApp& app_;
    views::Selection& selection_;
    SelectionEdit selectionEdit_;    // a strip control on a selected track: all of them
    LiveModulation liveModulation_;  // the live offsets, inert routes left out
    LiveAutomation liveAutomation_{commands_};
    CaptureControl capture_{app_, commands_.dispatcher()};
    FxAttention attention_{app_};  // the "fx" mark's rule (disabled or failed plug-ins)
    RefusalWatch refusals_;        // the launcher's dimmed clips and scenes
    std::string status_;
    peaks::PeakService& peaks_;
    MeterFeed& meters_;
    StripMenus::InputsSource inputsSource_;
    std::shared_ptr<void> follows_;
    std::uint64_t shownVersion_ = ~std::uint64_t{0};
    std::uint64_t projectGeneration_ = ~std::uint64_t{0};
    // From build():
    ui::Root* root_ = nullptr;
    AppActions* actions_ = nullptr;
    std::unique_ptr<TransportBar> transport_;
    std::unique_ptr<StripMenus> menus_;
    std::unique_ptr<TrackMenu> trackMenu_;
    views::ArrangeView* arrange_ = nullptr;
    StatusLine* line_ = nullptr;
    ui::Node* empty_ = nullptr;
};

}  // namespace supple::gui
