// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The mixer (docs/specs/gui-arrange.md#mixer), docked under the arrange view: strips
// in track panel order with masters pinned last, each with its
// type colour, its name (a double-click renames it), "fx" (the chain) and "+"
// (the plugin browser) at its top right, a channel's rack slots (the racks
// that feed it; click: the rack's device in the FX window; double-click: the
// rack window), the plug-in chain (click: the
// plug-in's editor; drag: reorder it, or copy it onto another strip; a
// double-click on its empty part: the browser), sends (two in view, more
// scroll; click: the routing matrix; Alt+click or right-click: delete), the
// input and "out" (click: the routing matrix; drag: a send), monitoring and arm on channels,
// pan, fader and meter, mute and solo; the project's console encode and decode
// (ADR-0019) in the header. The panel's top edge resizes it (only the chain section grows).
// Dragging a strip's empty part reorders it among its siblings. Every change is a command,
// and a control on a selected strip acts on the whole selection (SelectionEdit); a fader or
// pan drag, a reorder or a copy is one undo step.
#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "arrange/selection_edit.h"
#include "mixer/live_automation.h"
#include "mixer/meter_feed.h"
#include "mixer/track_menu.h"
#include "panels/browser_drag.h"
#include "plugins/fx_attention.h"
#include "rack/modulation_status.h"
#include "shell/app_actions.h"
#include "supple/ui/edge_scroll.h"
#include "supple/ui/root.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/track_layout.h"

namespace supple::ui {
class Label;
class Fader;
class PanControl;
class Toggle;
class Button;
class Dropdown;
class Meter;
class MonitorButton;
}  // namespace supple::ui

namespace supple::gui {

namespace mixer_detail {
class StripFrame;
class FxSlot;
}  // namespace mixer_detail

class Mixer {
  public:
    Mixer(ui::Root& root, AppActions& actions, MeterFeed& meters);
    ~Mixer();
    std::unique_ptr<ui::Node> build();  // the docked panel (hidden until shown)
    void toggle();
    void setVisible(bool visible);
    bool visible() const;
    // Every loop pass. `now` is the pass's time, which the caller gives (the
    // app the clock's, a test its own); it steps the edge scroll.
    void sync(std::chrono::steady_clock::time_point now);
    // Edge scroll: true while a drag is held at an edge of the
    // strips that scroll, or a plug-in at an end of its strip's plug-in
    // list; autoScroll advances it by `seconds` and is true when the strips
    // or the list moved (sync calls it with the pass's time step).
    bool autoScrolling() const;
    bool autoScroll(double seconds);
    FxAttention& attention() { return attention_; }  // the marks' source (tests set its status)

    // The panel's height (UI state, persisted with the panels): clamped to what
    // the window can give it; the default fits about five plug-ins.
    float height() const { return height_; }
    void setHeight(float height);
    static float defaultHeight();
    json::Value saveLayout() const;  // the "mixer" section of the UI sidecar
    void loadLayout(const json::Value& v);
    // A double-click on the strips' empty space adds a channel, a right-click
    // there offers channel, buss or master: the app hands the shell's addStrip
    // (which selects it); unset, the mixer runs track.add.
    std::function<void(const std::string& type)> onAddStrip;
    // The channels' input button: what it says and its picker (the shell's,
    // shared with the TCP).
    // The same position as in the track list, or zero for hidden tracks.
    std::function<std::size_t(model::Id)> trackNumber;
    std::function<std::string(const model::Id& track)> inputText;
    std::function<void(const model::Id& track, const ui::Rect& anchor)> pickInput;
    // The masters' output button: what it says ("out 1/2") and the hardware
    // outputs menu (the shell's, shared with the TCP).
    std::function<std::string(const model::Id& track)> outputText;
    std::function<void(const model::Id& track, const ui::Rect& anchor)> pickOutput;
    std::function<void(const model::Id&, const ui::Rect&)> envelopes;
    // A channel's rack slot (a rack that feeds it, above its plug-ins): a
    // click opens the rack window on the rack.
    std::function<void(const model::Id& rack)> openRack;

    // Tests.
    struct Strip {
        model::Id id;
        std::string track, type;
        ui::Node* node = nullptr;
        ui::Label* name = nullptr;
        ui::Fader* fader = nullptr;
        ui::PanControl* pan = nullptr;
        ui::Toggle *mute = nullptr, *solo = nullptr, *arm = nullptr;
        ui::Toggle *polarity = nullptr, *mono = nullptr;  // docs/specs/session-model.md
        ui::MonitorButton* monitor = nullptr;
        ui::Label* value = nullptr;
        ui::Meter* meter = nullptr;
        ui::Node* peak = nullptr;        // the meter's highest peak, in dB; a click clears it
        ui::Button* fx = nullptr;        // "fx" at the strip's top right: the chain
        ui::Button* addFx = nullptr;     // "+" beside it: the plugin browser
        ui::Button* input = nullptr;     // channels: the record input
        ui::Button* out = nullptr;       // the output (click: matrix; drag: a send)
        ui::Node* rename = nullptr;      // the name's in-place editor (a double-click)
        ui::Node* chain = nullptr;       // the plug-in list
        std::vector<ui::Button*> racks;  // the rack slots, above the plug-ins
    };
    const std::vector<Strip>& strips() const { return strips_; }
    // The strip under `p` while the mixer is shown, as a place to drop
    // something on its track (a plugin from the side panel's browser).
    std::optional<TrackTarget> trackTargetAt(ui::Point p) const;

    enum class DragPhase { Begin, Move, End, Cancel };
    // A drag in progress, for the feedback layer (and tests).
    struct DragView {
        enum class Kind { None, Strip, Fx, Send } kind = Kind::None;
        enum class Drop { None, Reorder, Copy } drop = Drop::None;
        // Drop::None over the dragged thing's own place: a release changes
        // nothing there, but nothing refuses it either.
        bool home = false;
        bool active = false;  // past the movement threshold
        std::string track;    // the dragged strip, or the plug-in's own strip
        std::string fx;       // the dragged plug-in
        std::string label;    // chip text (plug-ins)
        ui::Point pos;
        ui::Rect source, marker;  // the dragged item; the insertion bar or target strip
        std::string target;       // Copy: the strip dropped on
        bool chain = false;       // Copy: the plug-in's whole chain (Ctrl held)
        std::size_t index = 0;    // Reorder: the track.move (masters) / fx.move index
        // Reorder of channels or busses: the track.move steps (the dragged strip
        // and the selected strips of its parent move together).
        std::vector<views::TrackMove> moves;
    };
    const DragView& drag() const { return *drag_; }

  private:
    void addStrip(const std::string& type);
    float maxHeight() const;
    void applyHeight();
    void rebuild(bool keepLists);  // keepLists: the plug-in lists stay scrolled where they are
    // A track's strip, part by part from its top, and a VCA group's.
    void addTrackStrip(model::Id id, const model::Track& t);
    void addNameRow(Strip& st, ui::Node& frame, const model::Track& t);
    void addFxRow(Strip& st, ui::Node& body, const model::Track& t);
    void addChain(Strip& st, ui::Node& body, const model::Track& t);
    std::unique_ptr<mixer_detail::FxSlot> makeSlot(const Strip& st, const model::Track& t,
                                                   const model::FxInstance& f, std::size_t at);
    void addGroupTabs(Strip& st, ui::Node& body);
    void addSends(Strip& st, ui::Node& body);
    void addRouting(Strip& st, ui::Node& body, const model::Track& t);
    void addPosition(Strip& st, ui::Node& body, const model::Track& t);
    void addStateRow(Strip& st, ui::Node& body, const model::Track& t);
    void addFader(Strip& st, mixer_detail::StripFrame& frame, ui::Node& body,
                  const model::Track& t);
    void addVcaStrip(model::Id gid, const model::TrackGroup& group);
    std::unique_ptr<mixer_detail::StripFrame> makeFrame(Strip& st, const std::string& nodeId,
                                                        std::function<void(ui::Point)> menu);
    static void shareCells(Strip& st, ui::Node& row);
    void selectStrip(model::Id id, unsigned mods);
    void update();
    void follow();  // sync without the pass's time: the session, the selection, the height
    void idsMoved(const NotedIds& ids);
    void drag(DragView::Kind kind, const std::string& track, DragPhase phase, ui::Point p,
              const std::function<void()>& resolve);
    void dragStrip(const std::string& track, DragPhase phase, ui::Point p);
    void dragFx(const std::string& track, model::Id fx, DragPhase phase, ui::Point p,
                unsigned mods);
    void openFxMenu(model::Id fx, const ui::Rect& slot, ui::Point at);
    void openFxRename(model::Id fx, const ui::Rect& slot);
    void duplicateFx(model::Id fx);
    void removeFx(model::Id fx);
    void openSendMenu(model::Id route, ui::Point at);
    void removeSend(model::Id route);
    void dragSend(const std::string& track, DragPhase phase, ui::Point p);
    void endDrag(bool commit);
    void showDragCursor();
    void noteDragEdge(ui::Point p, bool begin = false);
    float edgeV_ = 0, edgeListV_ = 0;  // units per second: the strips'; a plug-in list's
    // The zone of its plug-in list a plug-in was picked up in (top -1,
    // bottom 1): it does not scroll until the pointer has left it once.
    int edgeListHeld_ = 0;
    bool edgeIdle_ = false, edgeResolving_ = false;  // at an end; inside autoScroll
    unsigned dragMods_ = 0;                          // a plug-in drag's last modifiers
    ui::EdgeScrollClock edgeClock_;                  // the time sync steps the edge scroll by
    void resolveStripDrop();
    void resolveFxDrop();
    void resolveSendDrop();
    void moveTracks(const std::vector<views::TrackMove>& moves);
    void copyChain(const std::string& from, const std::string& to);
    const Strip* stripAt(ui::Point p) const;
    // The control of `track`'s strip (or a VCA's: its group's id) under `p`
    // that MIDI learn binds, as their `learn` names it, or null.
    const char* learnableAt(const std::string& track, ui::Point p) const;
    Result<json::Value> set(const std::string& track, const char* field, json::Value value,
                            const std::string& gesture = {}, bool bypassGroups = false);
    void setVca(model::Id group, const char* field, json::Value value,
                const std::string& gesture = {});
    std::optional<std::string> changing(const std::string& control, ui::Gesture g);
    // Runs a command; false when it was refused, which the status line says.
    bool edit(const char* command, json::Value args, const std::string& gesture = {});
    ui::Root& root_;
    AppActions& actions_;
    UiCommands& commands_;
    engine::EngineApp& app_;
    MeterFeed& meters_;
    SelectionEdit selectionEdit_;       // a strip control on a selected track: all of them
    TrackMenu trackMenu_;               // a strip's right-click menu
    std::uint64_t shownSelection_ = 0;  // Selection::revision() the strips show
    void showSelection();
    ui::Node* panel_ = nullptr;
    ui::Node* row_ = nullptr;  // the strips' container
    ui::Dropdown *consoleEncode_ = nullptr, *consoleDecode_ = nullptr;
    void setConsole(const char* field, const std::string& algorithm);
    std::vector<Strip> strips_, vcaStrips_;
    float height_ = defaultHeight(), shown_ = 0;  // asked for; on screen
    std::shared_ptr<DragView> drag_ = std::make_shared<DragView>();
    ui::Root::OverlayHandle ghost_;
    std::shared_ptr<const model::Session> displayed_;
    // A control can move and be refused or undone before the next frame.
    std::set<std::string> edited_;
    bool editing(const std::string& control);
    std::vector<std::pair<model::Id, ui::Button*>> sendRows_;
    FxAttention attention_{app_};  // disabled and failed plug-ins: the marks' one rule
    std::uint64_t projectGeneration_ = ~std::uint64_t{0};
    std::uint64_t gesture_ = 0;  // a serial per drag: separate drags are separate undo steps
    // Modulation: a depth drag on a control's bar (modulation.set on the route
    // it edits; a drag is one undo step), and the bars.
    void setDepth(const model::EnvTarget& target, double depth, ui::Gesture g);
    void showModulation(Strip& st, const model::Track& t);
    std::map<model::Id, double> live_;  // telemetry: each route's target's offset now
    LiveModulation liveModulation_;     // reads live_, inert routes left out
    // What a strip's fader, pan and mute show: their own values, or a curve's at the playhead.
    void showLevels(Strip& st);
    void showState(mixer_detail::FxSlot& slot, model::Id fx, const model::FxInstance& f) const;
    views::AutomatedControls automated_;
    LiveAutomation liveAutomation_{commands_};
    std::shared_ptr<void> follows_ =
        commands_.heldIds().add([this](const NotedIds& ids) { idsMoved(ids); });
};

}  // namespace supple::gui
