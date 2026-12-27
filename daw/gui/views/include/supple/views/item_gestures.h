// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Editing in the arrange view's lanes (docs/specs/gui-arrange.md#gestures): what a press
// takes hold of, the selection of items and automation points, the clipboard,
// the menus and files dropped on the lanes. The drags themselves are classes
// of their own (src/drag_tool.h); each shows a ghost on the root's overlay and
// commits one transaction on release.
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "supple/ui/root.h"

#include "supple/base/result.h"
#include "supple/json/json.h"
#include "supple/model/session.h"
#include "supple/ui/geometry.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/mouse_map.h"
#include "supple/views/selection.h"

namespace supple::ui {
class Root;
class Node;
struct PointerEvent;
}  // namespace supple::ui

namespace supple::views {

class ArrangeView;
class DragTool;
struct TrackRow;

struct EditStep {
    std::string command;
    json::Value args;
};

struct GridChoice {
    const char* name;
    double beats;
};
inline constexpr GridChoice kAudioGrids[] = {{"1/4", 1},     {"1/8", .5},       {"1/16", .25},
                                             {"1/32", .125}, {"1/8T", 1.0 / 3}, {"1/16T", 1.0 / 6}};

class ItemGestures {
  public:
    // Runs the steps as one transaction (one undo step) labelled `label`; the
    // result is the last step's.
    using Runner = std::function<Result<json::Value>(const std::string& label,
                                                     const std::vector<EditStep>& steps)>;
    explicit ItemGestures(ArrangeView& view);
    ~ItemGestures();

    Runner run;
    std::function<void(const std::vector<model::Id>&, const std::string&, double)> onAudioEdit;
    std::function<void(const std::vector<model::Id>&)> onConsolidate;
    // The item menu's Render with FX: `take` in place of its item's heard one.
    std::function<void(const std::vector<model::Id>& items, std::optional<model::Id> take,
                       const std::string& mode, bool deleteFx)>
        onRenderFx;
    // The item menu's Export…: the app asks where, then runs item.export.
    std::function<void(model::Id item)> onExport;
    // The item menu's Mix to new track (item.mix-to-track on the selection)
    // and Show or hide the MIDI editor; Edit MIDI uses onOpenMidi.
    std::function<void(const std::vector<model::Id>&)> onMixToTrack;
    std::function<void()> onToggleMidiEditor;
    std::function<std::uint64_t()>
        projectGeneration;  // app identity, even before the next resnapshot
    // Keep the copied version available to item.paste until the clipboard changes.
    std::function<std::shared_ptr<const model::Session>(std::uint64_t)> pinVersion;
    std::function<void(model::Id item)> onOpenMusic, onSampleMusic, onAnswerMusic, onUpdateMusic;
    std::function<std::size_t(model::Id item)> recordingReaders;
    std::function<void(model::Id target, double beat)> onDrawMusic;
    std::function<void(std::optional<model::Id> track, double beat)> onNewMusic;
    std::function<void(model::Id item)> onOpenMidi;  // double-click on a MIDI item
    std::function<void(model::Id take)> onTakeFx;  // the item menu's Take FX… (the app's FX window)
    // The Item menu's take entries for a MIDI take: Play as written and Follow
    // the song's key or chords (take.set {follow}, the app's takeFollowArgs),
    // greyed with followRefusal's words when the take cannot follow; and Bake
    // into notes (take.bake) on the selected items whose heard take follows.
    std::function<void(model::Id item, model::ClipFollow follow)> onFollow;
    std::function<std::optional<std::string>(model::Id item)> followRefusal;
    std::function<void(const std::vector<model::Id>& items)> onBake;
    std::function<void(double seconds)> onSeek;  // a click on empty space
    std::function<void(const Error&)> onError;   // a refused gesture (status line)
    // A comp's warnings (take.comp: a crossfade clamped or skipped, a held
    // note struck again), for the status line's transient note.
    std::function<void(const std::string&)> onNotice;
    // The keys bound to an app action ("Ctrl+C"), shown in the menus.
    std::function<std::string(std::string_view action)> keysFor;
    // REAPER's default: a move, copy or trim that makes two items overlap on a
    // track fades both over the overlap (in the same transaction).
    bool autoCrossfade = true;
    // The grid Quantize audio moves hits to, in beats: the one its menu chose last, whatever
    // the zoom. It is kept with the view's layout.
    double audioGrid = kAudioGrids[2].beats;
    // What an item's track plays over it goes along where the item is moved, copied, cut or
    // duplicated: its lanes, its sends', its racks' and its plug-ins'. Live, Pro Tools, Studio One
    // and Bitwig do so unless told otherwise. A delete leaves it.
    bool automationFollows = true;
    // What each modifier does where the press lands; the ruler reads it too.
    MouseMap mouse;

    // The selected items (views::Selection's). Selecting some takes along the
    // items grouped with them.
    const std::vector<model::Id>& selection() const;
    void select(std::vector<model::Id> items);
    bool isSelected(model::Id item) const;

    // From ArrangeView::onPointer (everything but the wheel); true when used.
    bool pointer(const ui::PointerEvent& e);
    // The pointer's shape at `p`: what the drag in hand is doing, or what a
    // press there would start (an item's edge or fade corner, an automation
    // item's end).
    ui::Cursor cursorAt(ui::Point p) const;
    bool dragging() const { return tool_ != nullptr; }
    const DragTool* tool() const { return tool_.get(); }  // the drag in hand
    // A drag that can cross rows (a move, a take leaving its item, a marquee).
    bool dragCrossesRows() const;
    // How far the drag in hand has come, where it moves by time or rows, and
    // the automation item it holds.
    struct DragInfo {
        double beats = 0;
        int rows = 0;
        std::optional<model::Id> autoItem = {};
    };
    DragInfo dragInfo() const;
    void installOverlay(ui::Root& root);  // the ghost / selection layer
    // Files dropped at a window point: an item per file, the first on the channel under
    // the point, further files on new tracks below. On a launcher cell they are clips,
    // down the scenes from there. Beside the lanes, where the point is no place in the
    // song, they go to the playhead. `ended` as for onImport.
    using ImportEnded = std::function<void(const Status&)>;
    void drop(const std::vector<std::filesystem::path>& files, ui::Point at,
              ImportEnded ended = {});
    // Makes the items once the files are read, as one undo step; without a track the
    // first file gets a new one too. `ended`, if any, hears how it went.
    std::function<void(const std::vector<std::filesystem::path>& files,
                       std::optional<model::Id> track, double beat, ImportEnded ended)>
        onImport;
    // The same as clips of `track`: the first in `scene`, the others in those after it.
    std::function<void(const std::vector<std::filesystem::path>& files, model::Id track,
                       model::Id scene, ImportEnded ended)>
        onImportClips;

    // The snap grid at the current zoom, in beats (1/16 .. 32), and the line of it nearest
    // to a beat: counted from each bar's start, so every bar line drawn can be hit whatever
    // the metre.
    double gridBeats() const;
    double snap(double beat, bool free) const;
    double beatAtX(float x) const;
    // The beat under a window x, snapped to the grid unless `free`, never
    // before the start.
    double snappedBeatAt(float x, bool free) const { return std::max(0.0, snap(beatAtX(x), free)); }
    // A launcher clip dragged over the lanes: where its copy
    // would land, drawn by the ghost layer.
    struct ClipGhost {
        model::Id track;
        double start = 0, end = 0;  // beats
        bool operator==(const ClipGhost&) const = default;
    };
    void showClipGhost(std::optional<ClipGhost> ghost);
    const std::optional<ClipGhost>& clipGhost() const { return clipGhost_; }
    // A launcher scene dragged over the lanes: the span it would lie over (a
    // drop marker at its start) and its clips' copies on their tracks.
    struct SceneGhost {
        double start = 0, end = 0;  // beats
        std::vector<model::Id> tracks;
        bool operator==(const SceneGhost&) const = default;
    };
    void showSceneGhost(std::optional<SceneGhost> ghost);
    const std::optional<SceneGhost>& sceneGhost() const { return sceneGhost_; }
    // An empty MIDI item on a channel from the start of the bar holding
    // `fromBeat` to `toBeat` (at least that bar), selected and opened
    // (onOpenMidi): one transaction. Also a double-click on empty lane space.
    Result<model::Id> newMidiItem(model::Id track, double fromBeat,
                                  std::optional<double> toBeat = {});

    // The clipboard (Ctrl+C/X/V, Ctrl+D): the selected items with the version
    // they were copied at, so a paste reproduces them as copied (item.paste),
    // even after a cut. A paste puts the earliest item at `atBeat` and the
    // topmost one on `track` (default: where it was), keeping the others'
    // offsets in time and rows; the pasted items become the selection.
    // Here and with the points below, an edit that finds nothing selected or
    // copied is refused.
    void clearClipboard() { clipboard_ = {}; }
    Status copySelection();
    Status cutSelection();
    Status paste(double atBeat, std::optional<model::Id> track = {});
    Status duplicateSelection();                    // right after the selection, on the same tracks
    Status placeItem(model::Id item, double beat);  // moves it, as a drag does
    // Removes the selected items (one undo step): the item menu's Delete.
    Status deleteSelection();
    bool canConsolidate() const;
    bool canHeal() const;
    void consolidateSelection();  // background action; completion is one engine edit
    Status healSelection();
    // Menu and S: split only items containing the edit cursor, one undo step.
    // Zero-crossing mode skips items without an active audio take.
    Status splitSelection(bool zeroCrossing = false);
    Status addStretchMarkerAtCursor();  // selected audio, one undo step; peers once
    // The two item menus, over the selection. itemMenu (a right-click on an
    // item): the clipboard, delete, consolidate/heal, the splits, Mix to new
    // track, the MIDI editor and the renders through FX (every selected item;
    // the clicked one's take under the pointer); Paste goes to `beat`
    // on `track`, `at` picks the take lane under it. itemBarMenu (the menu
    // bar's Item menu): Export…, timebases, audio warping, the target item's
    // take FX and envelopes, and its takes (the heard one stands for the take
    // under the pointer).
    struct MenuPlace {
        double beat = 0;
        std::optional<model::Id> track;
        std::optional<ui::Point> at;
        std::optional<model::Id> item;  // the one clicked, when the menu is an item's
    };
    std::vector<ui::MenuItem> itemMenu(const MenuPlace& place);
    std::vector<ui::MenuItem> itemBarMenu();
    // What an audio clip's menu and its editor offer of the audio edits; nothing for MIDI.
    std::vector<ui::MenuItem> clipAudioEdits(const std::vector<model::Id>& clips);
    bool canPaste() const {
        return !clipboard_.items.empty() &&
               (!projectGeneration || projectGeneration() == clipboard_.generation);
    }
    // Selected automation points, in any number of envelopes (a click selects
    // in one lane, a marquee in every lane it covers). The keyboard's Delete
    // and clipboard keys act on them while the selection's focus is on an
    // envelope; the lane's menu offers the same.
    std::optional<model::Id> pointEnvelope() const { return pointEnv_; }  // the lane clicked last
    std::vector<model::Id> pointEnvelopes() const;  // the envelopes with selected points
    // The selected points that the envelopes still have (as they are now):
    // every envelope's, or one's.
    std::vector<model::EnvPoint> selectedPoints() const;
    std::vector<model::EnvPoint> selectedPoints(model::Id env) const;
    // `points` of `env` become the whole point selection.
    void selectPoints(model::Id env, std::vector<model::EnvPoint> points);
    // Each envelope's selected points, with `last` the lane keys and pastes go to.
    using PointSelection = std::map<model::Id, std::vector<model::EnvPoint>>;
    void selectPoints(PointSelection points, std::optional<model::Id> last);
    const PointSelection& pointSelection() const { return pointSel_; }
    void selectAllPoints(model::Id env);
    void togglePoint(model::Id env, const model::EnvPoint& point);  // in or out
    void clearPoints();
    void renamePoints(const Selection::Renamed& now);  // the selected ones
    // A marquee took items and points: a drag of an item, the clipboard keys and Delete
    // (deleteAll) take both.
    bool mixedSelection() const { return mixed_ && !selection().empty() && !pointSel_.empty(); }
    Status deletePoints();  // in every envelope, one undo step
    Status deleteAll();     // the selected items and points, one undo step
    Status copyPoints();
    Status cutPoints();
    // Pastes the copied points at `atBeat`, replacing the points over their
    // span: one envelope's into `env` (default: the lane clicked last, an
    // error without one); several envelopes' back into their own, keeping
    // their offsets, and an error when none of those is here.
    Status pastePoints(double atBeat, std::optional<model::Id> env = {});
    bool canPastePoints() const { return !pointClip_.parts.empty(); }
    Status shapePoints(model::PointShape shape);

    // For the drags (src/drag_tool.h). An edit as one transaction, a refusal
    // to onError; runComp for take.comp, whose refusals and warnings are put
    // in the lanes' words. `alone`: past the track's edit group.
    std::optional<json::Value> runSteps(const std::string& label,
                                        const std::vector<EditStep>& steps);
    void runComp(const std::string& label, json::Value args, bool alone);
    // An item that goes to a beat of a track, or away.
    struct Goes {
        model::Id item;
        std::optional<double> to;
        model::Id track;
    };
    // The steps that take automation along with items: what their tracks play over them
    // (automationFollows) and the points a marquee selected with them. `points` are those points
    // afterwards.
    struct Along {
        std::vector<EditStep> steps;
        PointSelection points;
    };
    Along automationAlong(const std::vector<Goes>& items, bool copy) const;
    void keepPoints(PointSelection points);  // selected with the items still
    // A click on an item: its take badge switches the take, else it is
    // selected as the modifiers at the release say.
    void clickItem(model::Id item, bool badge, unsigned mods, unsigned pressMods);
    // A marquee's selection while it is drawn (what it adds to: the points in
    // `base`), and at its end, when the keys go to the points it took.
    void selectPointsIn(const ui::Rect& marquee, PointSelection base);
    void finishMarquee();
    void openItemMenu(ui::Point at, model::Id item);
    // A grid, then audio.quantize on the items or clips.
    void openQuantizeMenu(std::vector<model::Id> owners);
    void openSpaceMenu(ui::Point at);
    // A right-click on an automation lane: its points (insert, select, copy,
    // paste, delete, shape), automation items (insert, or edit the one under
    // the pointer) and the envelope (bypass, hide, remove).
    void openEnvMenu(model::Id env, ui::Point at);

    // What a press at a point takes hold of on an item.
    enum class Zone {
        Move,
        TrimLeft,
        TrimRight,
        FadeIn,
        FadeOut,
        Comp,     // a take's lane
        Seam,     // a comp's seam between two takes
        CompFade  // the top of a comp's seam: the comp's crossfade
    };
    struct Hit {
        model::Id item{};
        std::size_t row = 0;
        ui::Rect rect{};
        Zone zone = Zone::Move;
        bool takeBadge = false;
        std::optional<std::size_t> takeLane;  // a take lane under the point (comping)
        std::optional<model::Id> seamLeft;    // Seam: the piece before the seam (item: after it)
    };
    std::optional<Hit> hit(ui::Point p) const;
    // A visible take envelope of the item's active take at `p` (on a point or
    // near its line), if any: a press there edits the envelope, not the item.
    std::optional<model::Id> takeEnvelopeAt(model::Id item, ui::Point p) const;
    // The automation item of envelope `env` under `p`, the part pressed (its
    // points, its header band or its right edge) and the beat its loop pass
    // there starts at.
    enum class AutoZone { Points, Header, Length };
    struct AutoHit {
        model::Id item{};
        AutoZone zone = AutoZone::Points;
        double passStart = 0;
    };
    std::optional<AutoHit> autoItemAt(model::Id env, ui::Point p) const;
    ArrangeView& view() { return view_; }
    const ArrangeView& view() const { return view_; }

  private:
    // What a press takes hold of; null when it did all it does.
    std::unique_ptr<DragTool> press(const ui::PointerEvent& e);
    std::unique_ptr<DragTool> pressLane(const ui::PointerEvent& e, const TrackRow& lane);
    std::unique_ptr<DragTool> pressItem(const ui::PointerEvent& e, const Hit& hit);
    MenuPlace placeAt(ui::Point at) const;
    friend class ItemMenu;  // item_menus.cpp: the rows of the menus on items
    void openShapeMenu(ui::Point at);
    using EnvEdits = std::vector<std::pair<model::Id, EnvEdit>>;
    // One env.points.set per envelope; adoptPoints makes their selections the
    // point selection.
    std::vector<EditStep> pointSteps(const EnvEdits& edits) const;
    void adoptPoints(const EnvEdits& edits);
    Status setPoints(const EnvEdits& edits, const std::string& label);
    EnvEdits pointDeletions(std::size_t* count) const;
    // Lanes in row order, then visible take envelopes: what a marquee covers.
    std::vector<model::Id> shownEnvelopes() const;
    // A track's automation over items: where it is, and where it goes.
    struct Stretch {
        model::Id track, toTrack;
        double from = 0, to = 0;  // beats
        std::optional<double> at;
        bool seconds = false;  // its points keep their seconds, as the items do
    };
    std::vector<Stretch> stretchesOver(const std::vector<Goes>& items) const;
    std::optional<model::Id> pointEnv_;
    PointSelection pointSel_;  // none empty
    bool mixed_ = false;
    struct PointClip {
        struct Part {
            model::Id env;
            EnvClip clip;
            double at = 0;  // beats after the earliest copied point
        };
        std::vector<Part> parts;
        Selection::Renamed now;  // what the envelopes are called when it is pasted
    } pointClip_;
    ArrangeView& view_;
    std::optional<ClipGhost> clipGhost_;
    std::optional<SceneGhost> sceneGhost_;
    std::unique_ptr<DragTool> tool_;
    ui::Root::OverlayHandle overlay_;
    struct Clip {
        std::uint64_t generation = 0, version = 0;
        std::shared_ptr<const model::Session> pin;
        Selection::Renamed now;  // what the ids below are called when it is pasted
        std::optional<model::Id> anchorTrack;
        struct Entry {
            model::Id item;
            double position = 0, end = 0;
            model::Id track;
            std::ptrdiff_t channelOffset = 0;
            bool audio = true;  // a master's lane takes only audio items
        };
        std::vector<Entry> items;
        // What a track plays over the items on it (env.copy), at beats after the earliest item.
        struct Automation {
            model::Id track;
            std::ptrdiff_t channelOffset = 0;
            double at = 0;
            json::Value pieces;
        };
        std::vector<Automation> automation;
        PointClip points;  // selected with the items, where that is not taken along
    } clipboard_;
    Clip clip() const;  // the selection as a clip of the shown version
    // Removes items; those they crossfaded with lose the fade.
    std::vector<EditStep> removals(const std::vector<model::Id>& items) const;
    void copyAutomation(Clip& clip) const;
    // The clip's automation from beat `at` on, given the track of each row an item can go to.
    std::vector<EditStep> automationPaste(
        const Clip& clip, double at,
        const std::function<std::optional<model::Id>(std::ptrdiff_t channelOffset)>& target) const;
    EnvEdits pointPastes(const PointClip& clip, double atBeat, std::optional<model::Id> only) const;
    Status pasteClip(const Clip& clip, double atBeat, std::optional<model::Id> track,
                     const std::string& label);
    ui::Root* root_ = nullptr;
};

}  // namespace supple::views
