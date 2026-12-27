// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The arrange view (docs/specs/gui-arrange.md): the ruler (bars|beats, time,
// tempo/meter, markers/regions, the loop range) above the lanes, with the
// track control panel column to the left sharing the row geometry and the
// vertical scroll; the playhead lives on the root's overlay tree so a running
// transport never repaints the content.
//
// Edits go through command callbacks; drags preview locally and commit once.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <vector>
#include "supple/ui/root.h"

#include "supple/model/session.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/edge_scroll.h"
#include "supple/ui/geometry.h"
#include "supple/ui/list.h"
#include "supple/ui/node.h"
#include "supple/views/item_gestures.h"
#include "supple/views/lanes.h"
#include "supple/views/launcher.h"
#include "supple/views/selection.h"
#include "supple/views/tcp.h"
#include "supple/views/track_layout.h"

namespace supple::ui {
class Root;
struct PointerEvent;
struct KeyEvent;
}  // namespace supple::ui

namespace supple::views {

class Ruler;
class TcpHeader;

// Transport state the arrange view reads (telemetry, not
// commands). Wired by the app to `EngineApp`; tests inject it.
struct Transport {
    bool playing = false;
    double seconds = 0;
    bool loopEnabled = false;
    double loopStart = 0, loopEnd = 0;
    bool punchEnabled = false;
    double punchStart = 0, punchEnd = 0;
};

using TransportSource = std::function<Transport()>;

struct RulerCallbacks {
    // One command per completed gesture. Transport actions are not undoable.
    std::function<Result<json::Value>(const std::string&, json::Value)> run;
    std::function<void(const Error&)> onError;
};

// The view follows the playhead off, by page (default: it jumps
// when the playhead leaves it) or continuously (while playing it scrolls with
// the playhead held in the middle; stopped, it pages).
enum class Follow { Off, Page, Continuous };

// The UI file stores the follow mode by name.
std::string_view followName(Follow f);
std::optional<Follow> followFrom(std::string_view name);

// What the ruler's last paint produced (tests: tick density, label overlap).
// `minBarSlack` / `minTimeSlack` are the smallest gap between two labels minus
// the previous label's width and the 12-unit breathing space: < 0 would mean
// labels can touch.
struct RulerStats {
    int barLabels = 0, beatLabels = 0, subTicks = 0, timeLabels = 0;
    float minBarLabelGap = 1e9f, minTimeLabelGap = 1e9f;  // design units
    float minBarSlack = 1e9f, minTimeSlack = 1e9f;
    std::vector<int> labelledBars;         // the bars that carry a label, left to right
    std::vector<std::string> keyLabels;    // the key changes' labels, left to right
    std::vector<float> keyLabelXs;         // where each one's text starts
    std::vector<std::string> chordLabels;  // the chord cells' labels in view, left to right
    std::vector<std::pair<float, float>> chordSpans;  // those cells' left and right edges
    std::vector<float> chordLabelXs;                  // where each label's text starts
};

// The ruler's rows, top to bottom. Its height is their sum, a
// run-time value: the header row, the ruler's painting and hit tests and the
// tracks' visible height all read it from here, so a row can be added or
// hidden (the context track's chord row) with nothing else to change.
struct RulerRows {
    static constexpr float kChordHeight = 22;  // the chord row, when shown
    float beat = 26;                           // bars | beats; the loop range
    float time = 15;                           // m:ss.mmm; the punch range
    float tempo = 24;                          // tempo and meter flags, key changes
    float region = 17;                         // regions
    float chord = 0;                           // chords: kChordHeight when shown, else 0
    float marker = 18;                         // markers
    float tempoTop() const { return beat + time; }
    float regionTop() const { return beat + time + tempo; }
    float chordTop() const { return regionTop() + region; }
    float markerTop() const { return chordTop() + chord; }
    float height() const { return markerTop() + marker; }
    bool operator==(const RulerRows&) const = default;
};

class ArrangeView : public ui::Node {
  public:
    using Resolve = Lanes::Resolve;

    // `selection` is the app's, which all its windows share; a view given none
    // has its own.
    ArrangeView(peaks::PeakService& peaks, Resolve resolve, TransportSource transport = {},
                Selection* selection = nullptr);
    ~ArrangeView() override;

    // Before show() of a session in which the objects have other ids: a drag ends.
    void rename(const Selection::Renamed& now);
    // What an id of now is called by the time it is asked for: the project may go to another branch
    // while a prompt is open or something is in the clipboard. The app's (shell/noted_ids.h).
    std::function<Selection::Renamed()> noteIds = [] {
        return [](model::Id id) { return std::optional(id); };
    };
    // A text prompt's answer about one object, by the name it has then. Of one that isn't here
    // that is said, and the prompt closes.
    std::function<bool(const std::string&)> about(
        model::Id id, std::function<bool(model::Id, const std::string&)> submit);
    // Takes the session to show (cheap: sessions share structure) and
    // updates only the affected rows/items; history hints are relative to the
    // currently displayed snapshot (forward or backward).
    void show(const model::Session& session, const std::vector<model::Change>* changes = nullptr,
              std::uint64_t generation = 0);
    // Files came back, or changed, without a change of the session: what was
    // looked up about them is looked up again.
    void mediaChanged();
    // Reads the transport (at most once per 16 ms) and moves the playhead;
    // true when the playhead moved (the app loop keeps its wait short then).
    // force after input/model service, bypassing the throttle. `now` is the
    // pass's time, which the caller gives (the app the clock's, a test its
    // own); it also steps the edge scroll.
    bool poll(bool force, std::chrono::steady_clock::time_point now);

    // A drag in the lanes or the ruler keeps the thing in hand under the
    // pointer while the view moves: any scroll or zoom counts as a move of
    // the pointer over the content, and the view does not follow the
    // playhead until the drag ends. noteDrag is told of each pointer event
    // (by the view and its ruler).
    //
    // Edge scroll: held within the zone at an edge of the lanes, or past it,
    // the drag scrolls the view that way, faster the further out. The lanes'
    // moves and marquees also scroll the rows. autoScroll advances the scroll
    // by `seconds` and is true when the view moved (poll calls it with the
    // time since the last pass, at most ui::EdgeScrollClock::kMaxStep of it).
    void noteDrag(const ui::PointerEvent& e, bool ruler);
    bool autoScroll(double seconds);
    bool autoScrolling() const { return held_ && (held_->vx != 0 || held_->vy != 0); }

    const Viewport& viewport() const { return view_; }
    void setViewport(const Viewport& v);
    const TrackLayout& trackLayout() const { return layout_; }
    TrackLayout& trackLayout() { return layout_; }

    void setPlayhead(double seconds);
    double playhead() const { return playhead_; }
    bool playing() const { return transport_.playing; }
    void setFollow(Follow f) { follow_ = f; }
    Follow follow() const { return follow_; }
    // Per-project UI sidecar/screensets: viewport, row heights, follow and takes.
    json::Value saveLayout() const;
    void loadLayout(const json::Value& value);
    // A screenset's share of it: the same but the scene laying, a choice
    // about what laying a scene does rather than layout, so a
    // screenset neither stores it nor changes it when recalled.
    json::Value saveScreenLayout() const;
    void loadScreenLayout(const json::Value& value);
    // Clamps the vertical scroll once the children have their bounds (a
    // viewport set before the first layout cannot know the visible height).
    void arrange(const ui::Canvas& canvas, const ui::Rect& r) override;
    void setLoopRange(double start, double end, bool on);
    bool loopEnabled() const { return transport_.loopEnabled; }
    double loopStart() const { return transport_.loopStart; }
    double loopEnd() const { return transport_.loopEnd; }
    void setPunchRange(double start, double end, bool on);
    bool punchEnabled() const { return transport_.punchEnabled; }
    double punchStart() const { return transport_.punchStart; }
    double punchEnd() const { return transport_.punchEnd; }
    void installOverlay(ui::Root& root);  // the playhead, over the whole window
    // Modulation telemetry, each pass: the modulated controls' live values and
    // the lanes' live dot at the playhead follow.
    void setModulationOffsets(std::map<model::Id, double> offsets);
    // The curves that play the strips' controls, each pass: the controls follow them.
    void setAutomatedControls(AutomatedControls now);

    Lanes& lanes() { return *lanes_; }
    const Lanes& lanes() const { return *lanes_; }
    ItemGestures& gestures() { return *gestures_; }
    ui::Node& tcp();
    ui::Node& ruler();
    void setRulerCallbacks(RulerCallbacks callbacks);
    const RulerRows& rulerRows() const { return rulerRows_; }
    void setRulerRows(const RulerRows& rows);  // resizes the header row and relays out
    // The chord row: shown while the project has a chord, unless
    // View > Chords chose (`shown`, saved in the UI file); nullopt: that rule.
    void setChordRow(std::optional<bool> shown);
    bool chordRowShown() const { return rulerRows_.chord > 0; }
    // The clip launcher pane: shown while View > Clip launcher
    // chose it (`shown`, saved in the UI file) or, with no choice, while the
    // project has scenes.
    void setLauncherShown(std::optional<bool> shown);
    // How scenes are laid on the timeline (the scene menu's checks; saved in
    // the layout's "clips" object).
    const SceneLaying& sceneLaying() const { return sceneLaying_; }
    void setSceneLaying(SceneLaying laying) { sceneLaying_ = laying; }
    bool launcherShown() const;
    // Its width as laid out; set by dragging its right edge (0: wide enough
    // for its columns). Dragged all the way it fills the view and the lanes
    // and ruler hide; dragged back, they return.
    float launcherWidth() const;
    bool launcherFull() const { return launcherFull_; }
    void dragLauncherWidth(float width);
    void setLauncherWidth(float width, bool full = false);  // 0: fit the columns
    // The clips by cell and the scenes in column order, of the session shown.
    const LauncherGrid& launcherGrid() const { return launcherGrid_; }
    // The scene columns as they lie in the pane or its header cell.
    LauncherColumns launcherColumns(const ui::Rect& in) const {
        return {launcherGrid_.scenes().size(), in.x, in.w, launcherScroll_};
    }
    void setLauncherCallbacks(LauncherCallbacks callbacks) {
        launcherCallbacks_ = std::move(callbacks);
    }
    const LauncherCallbacks& launcherCallbacks() const { return launcherCallbacks_; }
    // What each track with clips plays (EngineApp::launchState), each pass:
    // the pane's playing, queued and held cells and Arr dots, and the held
    // tracks' dimmed lanes. Redraws only when it changes.
    void setLaunchState(LaunchViews views);
    const LaunchViews& launchState() const { return launchViews_; }
    // What a press on each clip and scene would be refused for now, set by
    // the app when its answers can change (EngineApp::launchRefusalGeneration):
    // the pane dims those clips and scenes' ▶. Redraws only when it changes.
    void setLaunchRefusals(LaunchRefusals refusals);
    const LaunchRefusals& launchRefusals() const { return launchRefusals_; }
    // The launcher header's Capture toggle, lit while the app has it armed
    // (set each pass).
    void setCaptureArmed(bool armed);
    bool captureArmed() const { return captureArmed_; }
    // Lit and ending on its launch quantize boundary (CaptureControl::ending):
    // drawn as a queued cell is, dashed, until the engine has heard it.
    void setCaptureEnding(bool ending);
    bool captureEnding() const { return captureEnding_; }
    // A take is kept, not committed (CaptureControl::keptLine): the cell
    // draws its dot in outline, and the line is its hover hint. Empty: none.
    void setCaptureKept(std::string line);
    const std::string& captureKept() const { return captureKept_; }
    Selection& selection() { return selection_; }
    const Selection& selection() const { return selection_; }
    // Redraws what shows the selection if it changed: call each pass, since
    // other windows change it too.
    void showSelection();
    // The launcher selects clips (a click on a body; Ctrl adds), or one empty
    // cell (a click beside its square) where a clip can be made or pasted. A
    // click on the lanes clears both and gives the keys to the timeline.
    void selectClips(std::vector<model::Id> clips);
    struct Cell {
        model::Id track, scene;
        bool operator==(const Cell&) const = default;
    };
    // Selects the clips in `cells` once the session holds them (the next
    // show): a drop of several items makes its clips in one transaction,
    // which answers only the last one's id.
    void selectClipsIn(std::vector<Cell> cells) { landing_ = std::move(cells); }
    const std::optional<Cell>& selectedCell() const { return selectedCell_; }
    void selectCell(Cell cell);
    void leaveLauncher();
    // Runs a launcher command through its callbacks; a failure goes to onError.
    Result<json::Value> runLauncher(const std::string& command, json::Value args);
    LauncherPane& launcherPane() { return *launcherPane_; }
    LauncherHeader& launcherHeader() { return *launcherHeader_; }
    void addMarker();  // at the playhead, through marker.add
    void addRegion();  // over the loop range, through region.add
    // What the panel needs from the app (selection, commands, meters). Call
    // before build/insert; the panel keeps the callbacks.
    void setTcpCallbacks(TcpCallbacks callbacks);  // resizeTrack is the view's own
    const TcpCallbacks& tcpCallbacks() const;
    // The track panel header's Mixer and Racks toggles follow the app's
    // windows (TcpCallbacks::mixerShown, racksShown): call each pass; the
    // header redraws only when one changed.
    void refreshPanelToggles();
    TcpPanel& tcpPanel() { return *tcp_; }
    // Row rectangles: the lanes' and the TCP's x, the same y and height.
    ui::Rect rowRect(std::size_t row) const;
    ui::Rect tcpRowRect(std::size_t row) const;
    // The row a height over the lanes falls in.
    std::optional<std::size_t> rowAt(float y) const;
    float rowHeight() const { return layout_.globalHeight(); }
    const RulerStats& rulerStats() const;

    std::uint64_t projectGeneration() const { return generation_; }
    const model::Session& session() const { return layout_.session(); }
    double timeAt(float x) const { return lanes_->timeAt(x); }
    float xAt(double seconds) const { return lanes_->xAt(seconds); }
    float xAtBeat(double beat) const { return xAt(session().timeMap->secondsAt(beat)); }
    ui::Rect lanesRect() const { return lanes_->bounds(); }
    float playheadX() const { return lanes_->xAt(playhead_); }
    double viewWidthSeconds() const;
    // The session's length plus a margin (the horizontal scrollbar's extent).
    double totalSeconds() const;

    // The zoom keys (ui.arrange.zoom_in/out): one 1.25x step, holding the
    // playhead's time in place.
    void zoomStep(bool in);

    bool onPointer(const ui::PointerEvent& e) override;
    ui::Cursor cursorAt(ui::Point p) const override;

  private:
    void invalidateModulatedLanes();
    void damageViews();
    void selectLanded();
    void showChanges(const model::Session& before, const std::vector<model::Change>* changes);
    void damageRow(std::size_t row);
    void damageLanes(const model::Session& before, const std::set<model::Id>& headers,
                     const std::set<model::Id>& laneTracks, const std::set<model::Id>& envelopes,
                     const std::vector<model::Change>* changes);
    void damageItems(const model::Session& before, const std::set<model::Id>& items);
    float scrollHeight() const;
    void clampScroll();
    void applyFollow();
    void syncScrollbars();
    void zoomBy(double factor, double seconds, float offset, bool cursor);

    peaks::PeakService& peaks_;
    Resolve resolve_;
    TransportSource transportSource_;
    std::uint64_t generation_ = ~std::uint64_t{0};
    TrackLayout layout_;
    mutable std::optional<double> contentEnd_;  // seconds; made when asked for
    Viewport view_;
    Transport transport_;
    double playhead_ = 0;
    // The last horizontal zoom step's anchor (zoomBy): the time held, where on
    // the lanes it was held, and the offset given for it (the pointer's, for a
    // pointer anchor). Any other move in time clears it.
    struct ZoomHold {
        double seconds = 0;
        float offset = 0;
        float given = 0;
        bool cursor = false;
    };
    std::optional<ZoomHold> zoomHold_;
    Follow follow_ = Follow::Page;
    Lanes* lanes_ = nullptr;
    TcpPanel* tcp_ = nullptr;
    Ruler* ruler_ = nullptr;
    TcpHeader* header_ = nullptr;
    ui::Node* headerRow_ = nullptr;  // the TCP header, the ruler and the corner
    RulerRows rulerRows_;
    std::optional<bool> chordRowChoice_;
    void syncChordRow();
    LauncherPane* launcherPane_ = nullptr;
    LauncherHeader* launcherHeader_ = nullptr;
    ui::Node* lanesColumn_ = nullptr;
    std::optional<bool> launcherChoice_;
    SceneLaying sceneLaying_;
    std::vector<Cell> landing_;  // selectClipsIn's cells, until the next show
    float launcherWidth_ = 0;    // 0: fit the columns
    bool launcherFull_ = false;
    float launcherScroll_ = 0;
    LauncherGrid launcherGrid_;
    LauncherCallbacks launcherCallbacks_;
    LaunchViews launchViews_;
    LaunchRefusals launchRefusals_;
    bool captureArmed_ = false;
    bool captureEnding_ = false;
    std::string captureKept_;
    std::optional<Cell> selectedCell_;
    float launcherRoom() const;  // the widest the pane is before it fills the view
    void syncLauncher();
    std::unique_ptr<Selection> ownSelection_;  // unless the app gave its own
    Selection& selection_;
    std::uint64_t shownSelection_ = 0;  // Selection::revision() drawn last
    std::unique_ptr<ItemGestures> gestures_;
    ui::ScrollBar* hbar_ = nullptr;
    ui::ScrollBar* vbar_ = nullptr;
    double lastPollMs_ = -1e9;
    struct HeldDrag {
        bool ruler = false;     // the ruler's, not the lanes'
        ui::PointerEvent last;  // where the pointer is, as a move
        float vx = 0, vy = 0;   // the edge scroll, design units per second
    };
    std::optional<HeldDrag> held_;
    ui::EdgeScrollClock edgeClock_;  // the time poll steps the edge scroll by
    bool dragging() const;           // held_ is still in hand
    ui::Root::OverlayHandle overlay_;
};

}  // namespace supple::views
