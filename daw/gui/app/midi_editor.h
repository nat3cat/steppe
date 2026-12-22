// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor (docs/specs/gui.md §4.7), docked under the arrange view: a
// piano roll (draw, select, move, resize, velocity, quantize, transpose) and
// a velocity lane over midi.notes / midi.edit, and the notation panel — the
// item's notation text beside the roll, editable, compiled live with located
// diagnostics, written back with midi.write. Either side's edits reach the
// other through the session: one model, two views.
#pragma once

#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app_actions.h"
#include "midi_roll.h"
#include "supple/ui/edge_scroll.h"
#include "supple/ui/root.h"
#include "supple/ui/text_area.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/selection.h"

namespace supple::ui {
class Button;
class Toggle;
class Label;
class TextBlock;
}  // namespace supple::ui

namespace supple::views {
class MouseMap;
}  // namespace supple::views

namespace supple::peaks {
class PeakService;
}  // namespace supple::peaks

namespace supple::gui {

namespace midi_editor_detail {
class EditorTitle;
}
class MidiEventList;
class PluginScales;

class MidiEditor {
  public:
    MidiEditor(ui::Root& root, AppActions& actions, cmd::Dispatcher& dispatcher,
               engine::EngineApp& app, const views::Selection& selection);
    ~MidiEditor();

    std::unique_ptr<ui::Node> build();  // the docked panel (hidden until opened)
    Status open(const std::string& item);
    void close();
    bool isOpen() const { return !state_.item.empty(); }
    // Every loop pass: reload when the session changed, compile the notation
    // after a pause in typing, follow the playhead. `now` is the pass's time,
    // which the caller gives (the app the clock's, a test its own); it steps
    // the edge scroll and counts the pause after typing.
    void sync(std::chrono::steady_clock::time_point now);
    // When the next pass is due for the notation's compile: the pause's end,
    // or at once (a time in the past) when it was typed in since the last pass.
    std::optional<std::chrono::steady_clock::time_point> nextDeadline() const;

    // The panel's height, set by dragging its top border (double-click resets
    // to kDefaultHeight). The stored height is the preference; sync() shrinks
    // what is laid out when the window cannot fit it.
    static constexpr float kDefaultHeight = 476, kMinHeight = 216;
    float height() const { return height_; }
    void setHeight(float height);
    // {"height", "velocity", "cc", "written"}: the UI sidecar's "midi" section
    // ("cc" 0: the CC lane hidden; "written": a following take's Written cell).
    json::Value saveLayout() const;
    void loadLayout(const json::Value& v);
    // Row (key) height zoom, anchored at the window y whose pitch stays put.
    static constexpr float kMinRowHeight = 4, kMaxRowHeight = 48;
    void zoomRows(float wheel, float anchorY);
    // Scrolls the pitch axis by `wheel` notches, 3 keys each (up shows higher
    // notes), keeping the top row within the roll's range (12..127).
    void scrollPitch(float wheel);
    // The mouse modifiers (Edit > Mouse modifiers): what the wheel does here
    // for `mods`, from its midi.wheel bindings (the defaults when unset).
    void setMouseMap(const views::MouseMap* map) { mouse_ = map; }
    // The peak service an audio clip's waveform reads (the app's); none: no
    // waveform is drawn. peaksReady() repaints it when a pyramid arrives.
    void setPeaks(peaks::PeakService* peaks) { peaks_ = peaks; }
    // Modulation on the clip-time lanes (ADR-0096 M5, gui.md §4.7): which
    // sources are 0..1, for the band, and the engine's live offsets (the
    // arrange's, each pass), for the live dot. Unset: every source counts
    // as -1..1 and no live value is drawn.
    void setModulation(const views::UnipolarSource* unipolar,
                       const std::map<model::Id, double>* live) {
        unipolar_ = unipolar;
        live_ = live;
    }
    const views::UnipolarSource& unipolarSource() const;
    const model::Session& head() const;
    const std::map<model::Id, double>* liveOffsets() const { return live_; }
    peaks::PeakService* peaks() const { return peaks_; }
    void peaksReady();
    std::string_view wheelBehaviour(unsigned mods) const;

    // Tests and the actions.
    RollState& state() { return state_; }
    ui::Node* roll() const { return roll_; }
    // The bars the strip above the roll numbered in its last paint, left to
    // right, and the chords its chord row named (tests).
    const std::vector<int>& barLabels() const { return barLabels_; }
    const std::vector<std::string>& chordLabels() const { return chordLabels_; }
    // The strip's second row's names (a take's context, or the song's in the
    // written view), as last painted (tests).
    const std::vector<std::string>& otherChordLabels() const;
    // Edge scroll in the piano roll (gui.md §4.7): true while a drag is held
    // at an edge of the roll; autoScroll advances it by `seconds` and is
    // true when the view moved (sync calls it with the frame's time).
    bool autoScrolling() const;
    bool autoScroll(double seconds);
    ui::TextArea* notation() const { return text_; }
    MidiEventList* eventList() const { return eventList_.get(); }
    std::uint64_t beginGesture();
    bool beginPassage();
    void markPassage(double from, double to);
    void endPassage(bool accept);
    // A refusal the roll gives itself (the pencil in the sounding view), to
    // the actions' error hook, so the status line says it.
    void refuse(const std::string& message);
    // News an edit made (a sounding-view drag that lands on a pitch another
    // written pitch also sounds as), to the actions' notice hook.
    void notice(const std::string& message);
    Status edit(json::Value ops, std::optional<std::uint64_t> expectedVersion =
                                     {});  // midi.edit on the open item, keeping the selection
    void selectAll();
    void selectNone();
    void quantize();
    void transpose(int semitones);
    void transposeDegrees(int degrees);  // midi.edit transpose_degrees on the selection
    ui::Toggle* keyButton() const { return keyButton_; }
    ui::Toggle* writtenButton() const { return writtenButton_; }
    ui::Button* passButton() const { return passButton_; }
    const std::string& keyText() const { return keyText_; }  // the key button's words
    // The chord field (views/chord_field.h) for the chord point at the project
    // beat `beat`, opened at the window point `at` (the strip's double-click).
    // On a clip `beat` is a roll beat and it edits the clip's own chord at
    // the clip beat there (ADR-0098; clipBeatAt).
    void editChord(double beat, ui::Point at);
    // A clip's own context (ADR-0098 X3): the key field for the key at clip
    // beat `beat`; the strip's right-click menu at roll beat `rollBeat`
    // (`rollChord`: the roll beat of a chord point under the pointer); the
    // context replaced (clip.set {context}, printed as the lead sheet in clip
    // bars).
    void editClipKey(double beat, ui::Point at);
    void openContextMenu(double rollBeat, std::optional<double> rollChord, ui::Point at);
    // The clip's point of `type` at roll beat `rollFrom` moved to `rollTo`
    // (`copy`: a second one there, the first kept), as a strip drag does.
    void moveClipPoint(model::ContextType type, double rollFrom, double rollTo, bool copy = false);
    // A timeline item's take's own context (ADR-0098 amended, gui.md §4.7),
    // each edit one take.set {context} with the lead sheet in bars of the
    // meter at the item (takeLeadSheet). Beats here are project beats on the
    // strip; a point goes at the context beat of the place (model::placeAt),
    // so a looped context's repeats edit its one period. The chord field for
    // the take's chord there; its key field; the strip's right-click menu
    // (`chord`: a take chord's project beat under the pointer); a point
    // moved, as a strip drag does; the context replaced.
    void editTakeChord(double projectBeat, ui::Point at);
    void editTakeKey(double projectBeat, ui::Point at);
    void openTakeContextMenu(double projectBeat, std::optional<double> chord, ui::Point at);
    void moveTakePoint(model::ContextType type, double fromProject, double toProject,
                       bool copy = false);
    Status setTakeContext(const std::vector<model::ContextPoint>& points);
    // The context beat of a project beat in the open item's heard take, on
    // the 1/960 grid and inside its period; nothing without a MIDI take.
    std::optional<double> takeBeatAt(double projectBeat) const;
    // The clip beat of a roll beat on the clip's strip, or nothing (with the
    // reason in the status line) when a looped clip's point would fall
    // outside the first pass the strip shows.
    std::optional<double> clipBeatAt(double rollBeat);
    // An audio clip's key button: its menu (Key…, Remove key, Take from the
    // project at the playhead).
    void openAudioKeyMenu();
    // A clip-time lane's menu at window point `at` (`pos`, `value`: the
    // lane's position and value there): Insert point, Select all points,
    // Delete points, Point shape…, Hide.
    void openEnvLaneMenu(model::Id env, ui::Point at, double pos, double value);
    // The selected points of state_.envSelLane removed, or given `shape`.
    void deleteEnvSelection();
    // The selected points of state_.envSelLane copied (positions and values,
    // as the timeline copies them); pasted into lane `env` at `pos` (its own
    // clip time: beats, or an audio clip's seconds), replacing the points over
    // the pasted span, or at the place they were copied from. False when
    // there is nothing to paste or no such lane.
    void copyEnvSelection();
    const RollEnvLane* envLane(model::Id env) const;  // its lane, when shown with an envelope
    std::vector<model::EnvPoint> selectedEnvPoints() const;
    bool pasteEnvPoints(model::Id env, std::optional<double> pos = {});
    bool canPasteEnv() const { return !envClip_.empty(); }
    void repaint();       // every pane of the notes: roll, keys, bar strip and lanes
    void repaintLanes();  // the clip-time lanes, after their selection changed
    void shapeEnvSelection(model::PointShape shape);
    Status setClipContext(const std::vector<model::ContextPoint>& points);
    void nudge(int steps);  // the selected notes, by grid steps
    // The selected notes; with the event list shown, its selected rows.
    void removeSelected();
    void duplicate();
    // The note clipboard: copies keep the notes' pitches and their places
    // from the earliest; a paste puts the earliest at `itemBeat` (default: the
    // playhead, in the item) and selects what it added.
    void copySelected();
    void cutSelected();
    void paste(std::optional<double> itemBeat = {});
    bool canPaste() const { return !clipboard_.empty(); }
    // The grid's right-click menu at a window point (`itemBeat` under it):
    // Delete, Copy, Cut, Paste (there), Duplicate.
    void openNoteMenu(ui::Point at, double itemBeat);
    void openTurnMenu(ui::Point at);
    std::string hearingJob() const;  // the pending selection audition, empty when settled
    void enterTurn(ui::Point at, double amount);
    // A clip-time lane's edits (gui.md §4.7): its points replaced
    // (env.points.set, clip beats), and an envelope on the clip's take or
    // its take FX shown (made with one point at the parameter's value when it
    // has none) or hidden. Refusals go to the actions' error hook.
    Status setEnvPoints(model::Id env, const std::vector<model::EnvPoint>& points,
                        std::optional<std::uint64_t> expectedVersion = {});
    Status showEnvelope(const model::EnvTarget& target, bool shown);
    // The Lanes menu's parameter list for one take effect, at a window point.
    void openFxParamsMenu(model::Id fx, ui::Point at);

  private:
    // sync's work apart from the edge scroll. `pass`: the pass's time; none
    // when a gesture calls it (the pause after typing is not counted then).
    void follow(std::optional<std::chrono::steady_clock::time_point> pass);
    Status reload();
    void reloadText();
    // `submit`: the user pressed Ctrl+Enter, which also overwrites MIDI that
    // changed elsewhere while the draft was being typed.
    void compileText(bool write, bool submit = false);
    // The item's MIDI, decompiled: by the default table, or `named` by the
    // places the roll's labels read (RollState::writtenPlace).
    std::optional<std::string> modelText(bool named = false) const;
    void refreshTitle();
    void refreshScores();
    float maxHeight() const;
    void applyHeight();
    void showDiagnostics(const std::vector<ui::TextArea::Mark>& marks, const std::string& summary);
    ui::Root& root_;
    AppActions& actions_;
    cmd::Dispatcher& dispatcher_;
    engine::EngineApp& app_;
    const views::Selection& selected_;
    RollState state_;
    std::string lastItem_;             // the item opened last (ui.midi.toggle reopens it)
    views::EnvClip envClip_;           // the clip-time lanes' copied points
    double envClipAt_ = 0;             // where the first of them was
    std::vector<RollNote> clipboard_;  // starts from the earliest copied note
    float height_ = kDefaultHeight;
    float preferredRowHeight_ = state_.rowHeight;
    const views::MouseMap* mouse_ = nullptr;
    peaks::PeakService* peaks_ = nullptr;
    ui::Node* panel_ = nullptr;
    // The header's MIDI controls (grid, Snap, Quantize, Notation, List),
    // hidden for an audio clip; applyMode() shows the parts of the pane the
    // open take has.
    std::vector<ui::Node*> midiOnly_;
    bool audioShown_ = false;       // the pane is in its audio form
    bool notationWasShown_ = true;  // the notation pane, before an audio clip hid it
    void applyMode();
    Status reloadAudio();                          // reload() for an audio clip
    void collectEnvLanes(const MidiOwner& owner);  // state_.envLanes from the clip's take
    std::unique_ptr<MidiEventList> eventList_;
    ui::Node* listPane_ = nullptr;
    ui::Node* rollPane_ = nullptr;
    ui::Node* roll_ = nullptr;
    ui::EdgeScrollClock edgeClock_;  // the time sync steps the edge scroll by
    ui::Node* keys_ = nullptr;
    ui::Node* bars_ = nullptr;
    std::vector<int> barLabels_;
    std::vector<std::string> chordLabels_;
    ui::Node* velocity_ = nullptr;
    ui::Node* turnLane_ = nullptr;
    std::string laneOwner_;
    bool pickedVelocity_ = false;
    void collectKnobs(const json::Value& result);
    // Names only at open. Read a voice on request, on the layer chosen by
    // the player. The popup belongs to the root for the duration of a trial.
    struct Layer {
        std::string fx, name;
    };
    std::vector<Layer> wordLayers_;
    std::string wordPathIssue_;
    std::uint64_t loadVersion_ = 0;
    // One private performance through the selected notes' own track.
    // The word popup can replay several readings of the same selection.
    struct Performance {
        Performance(MidiEditor& editor, std::uint64_t version);
        ~Performance();
        Performance(const Performance&) = delete;
        Performance& operator=(const Performance&) = delete;
        bool current() const;
        bool busy() const { return !job.empty() || !playing.empty(); }
        json::Value notes() const;
        Status play(json::Value args);
        void stop();
        struct Report {
            std::string code, message;
            bool unchanged = false;
            double seconds = 0;
        };
        std::optional<Report> poll();

        MidiEditor& editor;
        const std::uint64_t version, generation, loadVersion;
        const std::string branch, item;
        const std::set<std::size_t> selected;
        std::optional<int> pass;
        std::string job, playing;
    };
    std::optional<Performance> listening_, marking_;
    std::optional<RollState::Passage> previousPassage_;
    std::set<std::size_t> passageSelection_;
    void forgetPassage();
    void refreshPassage();
    void hearSelection();
    void pollSelection();
    class WordPanel;
    WordPanel* words_ = nullptr;
    void openWords();
    void closeWords();
    void pollWords();
    bool hearingWords() const;
    void pickLane(const midi::Knob* knob);
    ui::Node* ccLane_ = nullptr;
    ui::Node* pressureLane_ = nullptr;
    ui::Button *hear_ = nullptr, *rulerHear_ = nullptr;
    void syncHearing();
    bool pressureShown_ = false;
    void pressureLane(bool show);
    ui::Button* lanesButton_ = nullptr;
    void openLanesMenu();
    void applyLanes();       // the lanes' visibility from the state
    void refreshEnvLanes();  // the clip-time lanes' nodes from state_.envLanes
    // A command on the open item or clip, then a reload; a refusal goes to
    // the error hook after `what` ("Lanes: …").
    Status command(std::string_view name, json::Value args,
                   std::optional<std::uint64_t> expectedVersion = {},
                   std::string_view what = "Lanes");
    std::unique_ptr<PluginScales> scales_;
    ui::Node* envColumn_ = nullptr;      // the clip-time lanes, under the CC lane
    std::vector<std::string> envNodes_;  // the lanes envColumn_ has nodes for (keys)
    const views::UnipolarSource* unipolar_ = nullptr;
    const std::map<model::Id, double>* live_ = nullptr;
    std::map<model::Id, double> liveDrawn_;  // the offsets the lanes last drew
    ui::Toggle* writtenButton_ = nullptr;    // a following take's Written cell
    ui::Button* passButton_ = nullptr;       // its Pass cell, while passes differ
    std::vector<double> passStarts_;         // each pass's first heard song beat
    void openPassMenu();
    ui::Toggle* keyButton_ = nullptr;
    std::string keyText_ = "No key";  // the key button's words (its width follows them)
    void refreshKeyButton();
    ui::Node* notationPane_ = nullptr;
    midi_editor_detail::EditorTitle* title_ = nullptr;
    ui::Button* snap_ = nullptr;
    std::vector<ui::Button*> grids_;
    ui::Button* scores_ = nullptr;
    ui::Label* notationTitle_ = nullptr;  // "Notation", "· written" while the take follows
    ui::TextArea* text_ = nullptr;
    ui::TextBlock* diagnostics_ = nullptr;
    ui::Root::OverlayHandle playheadHandle_;
    ui::Node* playhead_ = nullptr;  // in the root's overlay
    std::uint64_t version_ = 0;
    std::uint64_t gestureGeneration_ = 0;
    std::uint64_t projectGeneration_ = ~std::uint64_t{0};
    bool turnDraft_ = false;   // a notation draft protected when the first turn arrived
    std::string appliedText_;  // the text last compiled into the item
    std::string titleName_, titleDetails_;
    bool titleShared_ = false;
    bool textDirty_ = false, compilePending_ = false;
    bool textConflict_ = false;  // the MIDI changed under a draft: only Ctrl+Enter writes it
    std::string baseText_;  // the item's MIDI, decompiled by the default table, when the text last
                            // matched it
    std::uint64_t typingSession_ = 0;  // one undo step per focus of the notation panel
    // The first pass after the notation was last typed in: the pause before
    // it compiles counts from there. None: typed in since the last pass.
    std::optional<std::chrono::steady_clock::time_point> typedAt_;
};

}  // namespace supple::gui
