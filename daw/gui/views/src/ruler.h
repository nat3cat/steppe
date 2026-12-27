// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The ruler over the lanes (docs/specs/gui-arrange.md#ruler): the loop range in the bars
// row, the punch range in the time row, then the tempo and meter flags with
// the keys, the regions, the chord row and the markers.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/time/timeline.h"
#include "supple/ui/node.h"
#include "supple/views/arrange.h"

namespace supple::views {

std::string meterText(const time::MeterChange& m);

// A stored position in its timebase as seconds (Timebase::Time is already
// seconds).
inline double atSeconds(const time::TimeMap& tm, double pos, model::Timebase tb) {
    return tb == model::Timebase::Time ? pos : tm.secondsAt(pos);
}

class Ruler : public ui::Node {
  public:
    explicit Ruler(ArrangeView& view) : Node("ruler", ui::Role::Custom), view_(view) {
        interactive = true;
        focusable = true;
    }
    RulerCallbacks callbacks;
    void addMarker() {
        auto args =
            json::Value::object({{"pos", view_.session().timeMap->beatAt(view_.playhead())}});
        execute("marker.add", std::move(args));
    }
    void addRegion();
    bool onPointer(const ui::PointerEvent& e) override {
        const bool handled = handle(e);
        view_.noteDrag(e, true);  // a drag held at the lanes' edge scrolls in time
        return handled;
    }
    bool handle(const ui::PointerEvent& e);
    bool dragging() const { return drag_ != Drag::None; }
    // The ends of the loop range (bars row) and the punch range (time row)
    // are dragged; so is a range, a region or a marker once it moves.
    ui::Cursor cursorAt(ui::Point p) const override;
    bool onKey(const ui::KeyEvent& e) override;
    RulerStats stats;
    void paint(ui::Canvas& c) override;

    // Key changes in the meter half of the tempo row, in quiet ink: a key that
    // starts on a meter change's beat follows its label; any other has its own
    // tick. Each label stops short of the next flag. The key that holds at the
    // view's left edge, its change scrolled out of view, names itself there,
    // without a tick (nothing there to drag).
    struct KeyFlag {
        double beat = 0;
        std::string text;  // "Eb major", as written ("?") when this build cannot read it
        ui::Rect rect;     // what a press on it hits
    };
    std::vector<KeyFlag> keyFlags;  // the last paint's, left to right
    void paintKeys(ui::Canvas& c, const ui::Rect& tempoRow);
    // A key change being dragged: a tick and its words in the focus colour
    // where it would land.
    void paintKeyGhost(ui::Canvas& c, const ui::Rect& tempoRow);
    const KeyFlag* keyFlagAt(ui::Point p) const {
        for (const KeyFlag& k : keyFlags)
            if (k.rect.contains(p)) return &k;
        return nullptr;
    }
    double snapBeat(double beat) const;
    double gridBeat(float x) const;  // under `x`, on the grid
    // The key field: "Eb major" into key.set at `beat`.
    void keyField(double beat, const std::string& text, ui::Point at);
    // What a new key at `beat` starts from: the key holding there, else C major.
    std::string keyTextAt(double beat) const;

    // The chord row: each chord a cell from its beat to the next chord point,
    // named in letters as the notation writes it ("?" after a symbol this
    // build cannot read); a "no chord" point ends the cell before it and draws
    // a short tick. A chord being dragged is drawn where it would land.
    struct ChordCell {
        double beat = 0;
        double end = 0;      // the beat its cell ends at (the next chord point)
        std::string symbol;  // "" for no chord
        ui::Rect label;      // its start and its name (the menu's Edit chord…)
        ui::Rect box;        // what a press on it hits: the whole cell, or a no-chord tick
    };
    std::vector<ChordCell> chordCells;  // the last paint's, left to right
    void paintChords(ui::Canvas& c, const ui::Rect& row);
    // The chord whose box is under `p`; where boxes meet, the later one (a
    // chord's start, a no-chord tick) wins over the one before's tail.
    const ChordCell* chordAt(ui::Point p) const {
        for (auto it = chordCells.rbegin(); it != chordCells.rend(); ++it)
            if (it->box.contains(p)) return &*it;
        return nullptr;
    }
    // The chord field (views/chord_field.h) for the chord point at `beat`.
    void chordField(double beat, ui::Point at);

  private:
    void paintLoop(ui::Canvas& c);
    void paintPunch(ui::Canvas& c, const ui::Rect& row);
    void paintBars(ui::Canvas& c, const ui::Rect& row);
    void paintTime(ui::Canvas& c, const ui::Rect& row);
    void paintTempo(ui::Canvas& c, const ui::Rect& row);
    void paintRegions(ui::Canvas& c, const ui::Rect& row);
    void paintMarkers(ui::Canvas& c, const ui::Rect& row);
    enum class Drag {
        None,
        LoopNew,
        LoopMove,
        LoopLeft,
        LoopRight,
        Marker,
        RegionMove,
        RegionLeft,
        RegionRight,
        Chord,
        Key,
        Tempo,
        Meter
    };
    static bool isLoop(Drag d) { return d >= Drag::LoopNew && d <= Drag::LoopRight; }
    static bool isRegion(Drag d) { return d >= Drag::RegionMove && d <= Drag::RegionRight; }
    enum class Row { Loop, Punch, Tempo, Meter, Region, Chord, Marker };
    Row rowAt(float y) const;
    // The loop range (bars row) or the punch range (time row), in seconds.
    struct Range {
        double start = 0, end = 0;
        bool enabled = false;
    };
    Range rangeOf(bool punch) const;
    Drag rangeHit(float x, const Range& range) const;
    // What has its flag, or its span, under `x`.
    using Region = model::IdMap<model::Region>::Entry;
    using Marker = model::IdMap<model::Marker>::Entry;
    const time::TempoPoint* tempoAt(float x) const;
    const time::MeterChange* meterAt(float x) const;
    const Region* regionAt(float x) const;
    const Marker* markerAt(float x) const;
    void hold(Drag drag, double start, double end);
    void press(const ui::PointerEvent& e);
    bool pressNamed(const std::string& stem, model::Id id, const std::string& name,
                    const ui::PointerEvent& e);
    void dragTo(const ui::PointerEvent& e);
    void drop(Drag held);
    double position(float x, bool free) const { return positionAt(view_.timeAt(x), free); }
    double positionAt(double seconds, bool free) const;
    bool execute(const std::string& command, json::Value args);
    void rename(const std::string& stem, model::Id id, const std::string& name, ui::Point at) {
        nameField("ruler-name", name, at,
                  view_.about(id, [this, stem](model::Id to, const std::string& text) {
                      return execute(stem + ".set",
                                     json::Value::object({{"id", to.str()}, {"name", text}}));
                  }));
    }
    // A right-click in the loop and punch rows: the ranges' menu. Anywhere in
    // the rows below them (tempo and key, region, chord, marker): the menu of
    // what is under the pointer (a tempo point, meter or key change, chord,
    // region or marker: Edit or Rename, Delete), then, under a rule, what can
    // start there: a chord, a key, tempo or meter change, a region, a marker
    //. The first tempo point and bar 1's meter stay.
    bool contextMenu(ui::Point at);
    // The name field for a new region or marker, prefilled with the next
    // free "Region n" / "Marker n" and selected, so Return alone adds it.
    void nameField(const std::string& id, std::string name, ui::Point at,
                   std::function<bool(const std::string&)> submit);
    // Add marker here…: marker.add at the grid beat, named in the field.
    void markerField(double beat, ui::Point at);
    // Add region here…: region.add over the loop range when the pointer is in
    // it, else four bars from the bar under the pointer; named in the field.
    void regionField(float x, ui::Point at);
    static constexpr int kNewRegionBars = 4;
    // transport.loop / transport.punch: a new range (seconds) and/or the switch.
    void setRange(bool punch, std::optional<std::pair<double, double>> range, bool on);
    // Removes the loop or punch range, which also turns it off.
    void clearRange(bool punch);
    void remove(const std::string& stem, model::Id id) {
        auto args = json::Value::object({{"id", id.str()}});
        execute(stem + ".remove", std::move(args));
    }
    void endChordAt(double beat);  // a "no chord" point
    void captureScene(model::Id region);
    // Tempo edits send the whole curve (tempo.set).
    bool setTempo(const std::vector<time::TempoPoint>& points);
    bool removeTempo(double beat);
    bool setRamp(double beat, bool ramp);
    bool tempo(double beat, double bpm);  // a point there, or its BPM
    // The BPM field: a number into tempo() at `beat`.
    void bpmField(double beat, double bpm, ui::Point at);
    // The meter field: "3/4" into timesig.set at `bar`, prefilled with the
    // meter in effect there.
    void meterField(int bar, ui::Point at);
    // The point at `from` moved to `to`, with its BPM and shape. One already
    // there gives way.
    bool moveTempo(double from, double to);
    // The map without the meter change being dragged: where its bar lines
    // fall is where the change can land.
    time::TimeMap meterRest() const;
    // The bar line nearest `x` in that map, from bar 2 on.
    int meterBarAt(float x) const;
    // The meter change at bar `from` moved to bar `to`: timesig.remove and
    // timesig.set in one batch, one undo step (a change at `to` gives way).
    bool moveMeter(int from, int to);
    ArrangeView& view_;
    Drag drag_ = Drag::None;
    model::Id id_{};
    model::Timebase timebase_ = model::Timebase::Beats;
    double pressSeconds_ = 0;  // in time, not on screen: the view may move under the drag
    double originalStart_ = 0, originalEnd_ = 0, draftStart_ = 0, draftEnd_ = 0;
    bool moved_ = false;
    bool punch_ = false;      // the range gesture edits the punch range (time row), not the loop
    bool free_ = false;       // the mouse map frees the drag from the grid (not a range's: Shift)
    bool copy_ = false;       // a chord dragged with Alt: a copy lands, the chord stays
    std::string copySymbol_;  // the chord being copied
};

}  // namespace supple::views
