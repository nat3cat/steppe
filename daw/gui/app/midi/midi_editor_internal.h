// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the MIDI editor's sources (midi_editor*.cpp) share: its widgets,
// each defined in its own midi_editor_<widget>.cpp, and their helpers.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "midi/midi_editor.h"
#include "supple/ui/gl.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"

namespace supple::gui::midi_editor_detail {

constexpr float kKeysWidth = 64;
constexpr float kCommandHeight = 46;
// The controllers the Lanes menu offers: mod wheel, volume, pan, expression,
// sustain.
inline constexpr std::pair<int, const char*> kCcs[] = {
    {1, "mod"}, {7, "volume"}, {10, "pan"}, {11, "expression"}, {64, "sustain"}};

// Room for the full title on wide docks; extra rows at smaller widths.
// Both measurement and placement use the same visible command sequence.
class EditorCommands : public ui::PanelBar {
  public:
    EditorCommands();
    ui::Size measure(const ui::Canvas&, ui::Size available) override;
    void arrange(const ui::Canvas&, const ui::Rect&) override;

  private:
    float place(const ui::Canvas&, const ui::Rect&, bool arrange);
};
class EditorTitle : public ui::Label {
  public:
    explicit EditorTitle(const RollState& state);
    void describe(const std::string& name, const std::string& details, bool shared);
    void paint(ui::Canvas&) override;

  private:
    const RollState& state_;
    std::string name_, details_;
};
// The note grid and ruler stay pinned when the chosen lanes outgrow the dock.
class LaneView final : public ui::ScrollView {
  public:
    explicit LaneView(ui::Node& ruler);
    ui::Size measure(const ui::Canvas&, ui::Size room) override;
    bool onPointer(const ui::PointerEvent&) override;

  private:
    const ui::Node& ruler_;
};
class EditorBody : public ui::Node {
  public:
    EditorBody();
    ui::Node* notation = nullptr;
    void arrange(const ui::Canvas&, const ui::Rect&) override;
};

void paintLane(ui::Canvas& c, const ui::Rect& area, const RollState& s, std::string_view name);
// The selected notes as midi.edit takes them.
json::Value selectionOf(const RollState& s);

// ----------------------------------------------------------------- geometry

struct Geometry {
    const RollState& s;
    ui::Rect area;  // the roll's bounds (notes area)
    float xOf(double beat) const {
        return area.x + static_cast<float>((beat - s.scrollBeat) * s.pixelsPerBeat);
    }
    double beatOf(float x) const {
        return s.scrollBeat + static_cast<double>(x - area.x) / s.pixelsPerBeat;
    }
    float yOf(int pitch) const {
        return area.y + static_cast<float>(s.topPitch - pitch) * s.rowHeight;
    }
    int pitchOf(float y) const {
        return static_cast<int>(std::ceil(s.topPitch - static_cast<double>(y - area.y) /
                                                           static_cast<double>(s.rowHeight)));
    }
    // A note as drawn, with the drag preview applied when it is selected.
    RollNote shown(std::size_t i) const {
        RollNote n = s.notes[i];
        if (!s.selected.contains(i)) return n;
        switch (s.drag) {
            case RollState::Drag::Move:
                n.start += s.dBeats;
                if (!s.degrees) {
                    n.pitch = std::clamp(n.pitch + s.dPitch, 0, 127);
                } else if (s.dDegrees != 0) {  // by the key where the note lands
                    if (const auto key = s.degreeKeyAt(i, s.itemPosition + n.start))
                        n.pitch =
                            harmony::transposeDegrees(n.pitch, *key, s.dDegrees).value_or(n.pitch);
                }
                break;
            case RollState::Drag::ResizeEnd:
                n.length = std::max(1.0 / 64, n.length + s.dLength);
                break;
            case RollState::Drag::ResizeStart: {
                const double end = n.start + n.length;
                n.start = std::min(end - 1.0 / 64, n.start + s.dStart);
                n.length = end - n.start;
                break;
            }
            case RollState::Drag::Velocity:
                n.velocity = std::clamp(n.velocity + s.dVelocity, 1, 127);
                break;
            default:
                break;
        }
        return n;
    }
    // The note at the pitch the view draws it at (a following take's sounding
    // pitch): as it is, for hit tests, and with the drag preview.
    RollNote placed(std::size_t i) const {
        RollNote n = s.notes[i];
        n.pitch = s.drawnPitch(i, n);
        return n;
    }
    RollNote drawn(std::size_t i) const {
        const RollNote n = shown(i);
        RollNote d = n;
        d.pitch = s.drawnPitch(i, n);
        return d;
    }
    void paintPassage(ui::Canvas& c, bool ruler = false) const;
    ui::Rect rectOf(const RollNote& n) const {
        const float x = xOf(n.start);
        return {x, yOf(n.pitch) + 1, std::max(3.0f, xOf(n.start + n.length) - x - 1),
                s.rowHeight - 2};
    }
};

// A note's colour: the item's (the selection's when selected), fuller the
// harder the note is played. A soft note keeps 45% of it and is drawn the
// rest of the way towards the ground, so it fades in either theme.
ui::Color velocityColor(const ui::Theme& t, const RollState& s, int velocity, bool selected);

// ----------------------------------------------------------------- the roll

class Roll : public ui::Node {
  public:
    Roll(RollState& s, MidiEditor& editor);
    void paint(ui::Canvas& c) override;
    // An audio clip's waveform (midi_editor_wave.cpp).
    void paintGl(const ui::GlFrame& frame) override;
    // A note's ends set its length; a note in hand is being moved. A stretch marker moves in time.
    ui::Cursor cursorAt(ui::Point p) const override;
    bool onPointer(const ui::PointerEvent& e) override;

    // Edge scroll, as in the arrange view: a note drag or a
    // marquee held within the zone at the roll's left or right edge, or
    // past it, scrolls in time; a move and a marquee also scroll the
    // pitches at the top and bottom.
    bool autoScrolling() const { return edgeVx_ != 0 || edgeVy_ != 0; }
    bool autoScroll(double seconds);

  private:
    static constexpr double kLeftLimit = -0.5;  // beats before the item's start
    void paintAudio(ui::Canvas& c, const Geometry& g);
    // Before the start and past the end: shaded; the end a line with "end".
    void paintBounds(ui::Canvas& c, const Geometry& g);
    std::optional<std::size_t> noteAt(ui::Point p, int* edge) const;
    // The hit or stretch marker under the pointer, and a drag of one.
    const RollModel::Wave::Mark* markAt(ui::Point p) const;
    bool onWave(const ui::PointerEvent& e);

    void wheel(const ui::PointerEvent& e);
    bool press(const ui::PointerEvent& e);
    void pencil(double beat, int pitch);
    void drag(const ui::PointerEvent& e);
    void release(const ui::PointerEvent& e);
    int degreesInHand() const;
    std::string mergedWith(const RollNote& landed) const;
    // The written pitch nearest `sounding` that sounds as it at roll beat
    // `at` (channel 1), within an octave either way; none when no written
    // pitch does (the mapping can merge two pitches and skip one).
    std::optional<int> writtenFor(int sounding, double at) const;

    bool dragging() const;  // notes or a marquee
    void noteDrag(const ui::PointerEvent& e);
    // The view moved under a drag: the pointer is over other content now,
    // which for the drag is a move.
    void replayDrag();
    float edgeVx_ = 0, edgeVy_ = 0;  // design units per second
    ui::PointerEvent last_;          // where a drag's pointer is, as a move

    RollState& s_;
    MidiEditor& editor_;
    // The press on the content, not the screen: the view can scroll and zoom
    // under a drag. `pitch` is a row's place on the axis, with its fraction.
    struct Press {
        double beat = 0, pitch = 0;
    } press_;
    ui::Point pressPoint() const;  // where it is in the window now
    bool moved_ = false;
    std::size_t anchor_ = 0;
    std::set<std::size_t> marqueeBase_;
    std::optional<ui::StripRenderer> strips_;  // the waveform's, made on first use
    bool glFailed_ = false;
    const ui::Theme* theme_ = nullptr;  // from the last paint (paintGl has no canvas)
};

// ----------------------------------------------------------------- keyboard

class Keys : public ui::Node {
  public:
    Keys(RollState& s, MidiEditor& editor);
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;

  private:
    RollState& s_;
    MidiEditor& editor_;
};

// ----------------------------------------------------------------- bar strip

// The project's bar numbers over the roll, at its bar lines, so a part can be
// placed in the song without the arrangement in view. As in the arrange
// ruler, every bar is numbered, or every 2nd, 4th, 8th... counted from bar 1:
// the first stride whose spacing fits the widest number (three digits at
// least), set by the zoom and the narrowest bar around the item (barLines),
// never by the scroll; no two numbers ever touch.
class BarStrip : public ui::Node {
    struct ChordHit {
        double beat = 0;  // the chord point's project beat
        ui::Rect label;   // its start and name, as the last paint drew them
    };

  public:
    static constexpr float kHeight = 24, kGap = 12;
    BarStrip(const RollState& s, MidiEditor& editor, std::vector<int>& labelled,
             std::vector<std::string>& chords);
    ui::Hint hintAt(ui::Point p) const override;
    ui::Cursor cursorAt(ui::Point p) const override;
    bool onKey(const ui::KeyEvent& e) override;
    // The chord row's window x of a project beat.
    float chordX(double beat) const;
    // A double-click on the chord row edits the chord whose start or name is
    // under it, as the ruler's chord row does; elsewhere it starts a chord at
    // the grid beat there.
    bool onPointer(const ui::PointerEvent& e) override;
    // The strip's height: the bar numbers, and the chord row while chords
    // hold over the roll (ADR-0095).
    float wanted() const;
    void paint(ui::Canvas& c) override;

  private:
    // An audio clip's ruler: seconds from its start, labelled m:ss.d at a
    // step that fits the label (timeStep), as the roll's time lines.
    void paintTime(ui::Canvas& c, const ui::Rect& b, const ui::Rect& area);
    // A row's name in the keyboard column ("song", "take"), when the strip
    // shows two contexts.
    void rowLabel(ui::Canvas& c, const ui::Rect& row, const std::string& text);
    // Each chord a cell from its beat to the next chord point, in the
    // ruler's cell and letters; a "no chord" point a short faint tick. The
    // last cell ends at `lastEnd` when given, else runs on. A `dim` row is
    // drawn quieter and counted apart; each cell's start and name go to
    // `hits` when given (the row that takes edits).
    void paintChords(ui::Canvas& c, const ui::Rect& row, const std::vector<RollMark>& marks,
                     std::optional<float> lastEnd, bool dim, std::vector<ChordHit>* hits);
    // A clip's key points: a tick at each and its name, as the ruler's key
    // row draws them; a name this build cannot read is quiet.
    void paintKeys(ui::Canvas& c, const ui::Rect& row);
    enum class Held { None, Chord, Key, Passage };
    Geometry geometry() const;
    double passageBeat(const ui::PointerEvent& e) const;
    bool dragPassage(const ui::PointerEvent& e);
    void endPassage(bool accept);
    bool dragPoint(const ui::PointerEvent& e);
    void takePoint(const ui::PointerEvent& e, Held what, double beat, std::string text);
    bool pressRows(const ui::PointerEvent& e);
    Held held_ = Held::None;
    double from_ = 0, draft_ = 0;  // the held point's beat, and where it would land
    float pressX_ = 0;
    bool moved_ = false, copy_ = false;
    std::string heldText_;
    std::vector<ChordHit> keyHits_;
    const RollState& s_;
    MidiEditor& editor_;
    std::vector<int>& labelled_;
    std::vector<std::string>& chordLabels_;
    std::vector<ChordHit> chordHits_;
    std::vector<ChordHit> takeHits_;  // the take's row, wherever it is drawn
    ui::Rect takeRow_{};              // that row as last painted; empty without one
    bool takeHeld_ = false;           // the point in hand is the take's

  public:
    std::vector<std::string> otherLabels_;  // the dim row's names, as last painted (tests)
};

// ----------------------------------------------------------------- velocity lane

void drawLanePicker(ui::Canvas& c, ui::Point p, std::string_view label);

// A lane under the roll, its time aligned with the roll's.
class LaneNode : public ui::Node {
  public:
    // Where the values are: right of the keyboard column, between the insets.
    ui::Rect area() const;

  protected:
    LaneNode(std::string id, RollState& s, MidiEditor& editor, ui::Node*& roll, float height,
             float topInset, float bottomInset);
    Geometry geometry() const { return {s_, roll_ ? roll_->bounds() : area()}; }
    // The value from 0 at the area's bottom to 127 at its top.
    int midiValueAt(float y) const;
    // A gesture on the notes or the controller ends uncommitted.
    void cancelGesture();
    RollState& s_;
    MidiEditor& editor_;
    ui::Node*& roll_;

  private:
    float topInset_, bottomInset_;
};

class VelocityLane : public LaneNode {
  public:
    VelocityLane(RollState& s, MidiEditor& editor, ui::Node*& roll);
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
};

void placeTurnHandles(const std::vector<RollNote>& before, std::vector<RollNote>& notes);

class TurnLane : public LaneNode {
  public:
    TurnLane(RollState& s, MidiEditor& editor, ui::Node*& roll);
    void forgetClick() { previous_.reset(); }
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
    ui::Hint hintAt(ui::Point pos) const override;
    ui::Cursor cursorAt(ui::Point pos) const override;

  private:
    ui::Point handle(std::size_t i) const;
    double amount(std::size_t i) const;
    std::optional<std::size_t> noteAt(ui::Point pos, bool* crowded = nullptr) const;
    std::string readout(std::size_t i) const;
    std::size_t anchor_ = 0;
    std::set<std::size_t> selection_;
    std::optional<std::size_t> previous_;
    bool clearOnRelease_ = false, moved_ = false;
    double delta_ = 0;
    float lastY_ = 0;
};

// ----------------------------------------------------------------- CC lane

// One controller's values over time: a step line (a CC holds until the next
// value). Drag to draw (a point per grid step), Alt- or right-drag to erase;
// one midi.edit on release.
class CcLane : public LaneNode {
  public:
    CcLane(RollState& s, MidiEditor& editor, ui::Node*& roll);
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;

  private:
    Stroke::Place placeAt(float x) const;    // the stroke's place under the pointer
    double beatOf(Stroke::Place at) const;   // where it is drawn, in item beats
    std::pair<double, double> span() const;  // the beats the stroke replaces
    void commit();
};

// A note picks one key and channel. Pressure messages address all
// sounding unisons there. A stroke lives in ticks from the chosen attack.
class PressureLane : public LaneNode {
  public:
    PressureLane(RollState& s, MidiEditor& editor, ui::Node*& roll);
    void refresh(bool reload = false);
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
    ui::Hint hintAt(ui::Point p) const override;
    ui::Cursor cursorAt(ui::Point p) const override;
    bool onKey(const ui::KeyEvent& e) override;

  private:
    using Tick = std::int64_t;
    using Curve = std::map<Tick, int>;
    double beat(Tick tick) const;
    std::pair<Tick, int> point(ui::Point p) const;
    bool inside(ui::Point p) const;
    void finish();
    void cancel();

    std::optional<std::size_t> note_;
    std::string key_, caption_;
    int pitch_ = 0, channel_ = 1;
    double attack_ = 0, ticksPerBeat_ = 960;
    Tick length_ = 0;
    Curve points_;
    std::uint64_t version_ = 0;
    std::optional<Stroke> stroke_;  // in ticks from the attack
    bool erasing_ = false;
};

// ----------------------------------------------------------------- clip-time lanes

// One of a MIDI clip take's envelopes, or one on its take FX:
// the curve in clip beats on the roll's axis, dimmed past the clip's end,
// where it holds its last value (dashed). A click adds a point and drags it;
// a point drags in beat (snapped to the grid) and value; a right- or
// Alt-click removes one; each is one env.points.set on release. The header
// at the left names the lane and hides it. Clip time takes no writing mode
// and no automation items, so there is no read/write cell.
class EnvLane : public LaneNode {
  public:
    static constexpr float kHeight = 56, kTitle = 14;
    EnvLane(RollState& s, MidiEditor& editor, ui::Node*& roll, const std::string& key);
    // The header column holds only "hide": the lane's title row names it in
    // full ("Volume (take)"), which the narrow column could only cut short.
    ui::Rect hideRect() const;
    const RollEnvLane* lane() const;
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;

  private:
    std::string key_;
    model::Id env_;  // none for a modulation-only lane
    ui::Point place(const RollEnvLane& lane, const model::EnvPoint& point) const;
    double valueAt(const RollEnvLane& lane, float y) const;
    double beatAt(float x) const;  // on the grid, inside the clip
    void press(const RollEnvLane& lane, const ui::PointerEvent& e);
    void drag(const RollEnvLane& lane, const ui::PointerEvent& e);
    void release(const RollEnvLane& lane, const ui::PointerEvent& e);
    // A marquee: from where it was pressed to the pointer, inside the lane.
    struct Marquee {
        ui::Point from, to;
        int button = 0;
        bool adds = false;  // to the selection, rather than replacing it
    };
    ui::Rect markRect(const Marquee& mark) const;
    std::optional<Marquee> marquee_;
    std::optional<views::EnvPointDrag> points_;  // in hand
    // Where the press was, in the clip rather than on the screen: the roll
    // can scroll and zoom under a drag.
    double pressBeat_ = 0;
    float pressY_ = 0;
    bool moved_ = false;  // past the slop of a click
    std::uint64_t version_ = 0;
};

// ----------------------------------------------------------------- playhead (overlay)

class RollPlayhead : public ui::Node {
  public:
    RollPlayhead(const RollState& s, ui::Node*& roll) : Node("midi.playhead"), s_(s), roll_(roll) {}
    void place(const ui::Rect& r) { setBounds(r); }
    void paint(ui::Canvas& c) override;

  private:
    const RollState& s_;
    ui::Node*& roll_;
};

// ----------------------------------------------------------------- panel

// The docked panel. The wheel anywhere in it that no child used (the keys, the
// lanes, the header) zooms the rows when the mouse map says so for its
// modifiers (Alt by default), the same as over the roll.
class Panel : public ui::Node {
  public:
    explicit Panel(MidiEditor& editor);
    // The key and chord rows and the command bar can change height on
    // opening. Fit once, after the roll has been laid out.
    void centrePitches(int low, int high, float preferred);
    void arrange(const ui::Canvas&, const ui::Rect&) override;
    bool onPointer(const ui::PointerEvent& e) override;

  private:
    MidiEditor& editor_;
    struct Fit {
        int low, high;
        float preferred;
        double previous;
    };
    std::optional<Fit> fit_;
};

}  // namespace supple::gui::midi_editor_detail
