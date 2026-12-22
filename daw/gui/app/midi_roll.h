// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the piano roll shows (docs/specs/gui.md §4.7): the open take's notes,
// controls, lanes and context on the roll's axis, and the view and the drag
// its widgets share.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "supple/harmony/harmony.h"
#include "supple/midi/midi.h"
#include "supple/model/session.h"
#include "supple/ui/geometry.h"
#include "supple/ui/theme.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/envelope_lane.h"

namespace supple::gui {

// The MIDI take an editor opens (ADR-0097 "The take owner"): an item's active
// take, or a launcher clip's. A clip has no place in time: its beats count
// from its own start.
struct MidiOwner {
    std::optional<model::Id> takeId;
    const model::Take* take = nullptr;
    const model::MidiSource* source = nullptr;
    const model::Item* item = nullptr;  // set for an item
    const model::Clip* clip = nullptr;  // set for a clip
    model::Id track;
    // An audio clip's media (its take's source), when `source` is null: the
    // pane shows its waveform and its clip-time lanes (gui.md §4.7).
    const model::MediaSource* audio = nullptr;
};
std::optional<MidiOwner> midiOwner(const model::Session& session, const std::string& id);
// The roll's frame shift for an owner (RollState::frameShift): the whole
// loop lengths in a looped item's start_offset, over the playrate; 0 for an
// unlooped item, a clip or audio. The event list shares it, so both show an
// event where it plays.
double rollFrameShift(const MidiOwner& owner);

struct RollNote {
    int pitch = 60;
    double start = 0, length = 1;  // beats from the item's start
    int velocity = 96, channel = 1;
    // Copies and drag previews share these immutable offsets. Keep the
    // information even if this editor has no player to sound it.
    std::shared_ptr<const std::vector<midi::Turn>> turns = {};
    std::size_t chordIndex = 0, chordSize = 1;
    double nextOnset = 0;
    int releaseVelocity = 0;
};

struct RollKnob {
    midi::Knob knob;
    std::optional<double> base;  // unbound when its instrument is absent
};

// A clip-time lane (gui.md §4.7): one of a MIDI clip take's envelopes
// (volume, pan, mute) or one on its take FX, in clip beats from the clip's
// start, shown while the envelope is visible.
struct RollEnvLane {
    model::Id env;
    model::Envelope envelope;  // as the session had it at the last reload
    views::EnvScale scale;
    double fallback = 0;  // the value without points
    std::string title;    // "Volume (take)", "Teasel · Drive (take)": the lane's one name
    // A take FX parameter a modulation route shows (`lane`, ADR-0096 M5)
    // without any envelope on it: its value and the band, no points, no
    // press but hide; `env` and `envelope` name nothing.
    bool modOnly = false;
    model::EnvTarget target;
    // The lane's node id: "midi.env.<env>", or "midi.mod.<fx>.<param>".
    std::string key() const {
        return modOnly ? "midi.mod." + target.object.str() + "." + target.param
                       : "midi.env." + env.str();
    }
};

// What the roll, keyboard and velocity lane share.
struct CcPoint {
    double beat = 0;  // from the item's start
    int value = 0;    // 0..127
};

// A value drawn over time by dragging. A place is a whole number (of ticks or
// grid steps, as the lane says), so a place drawn again is the same one. What
// the pointer skipped between two events is filled in along a line, and a
// stretch drawn again takes the new values.
class Stroke {
  public:
    using Place = std::int64_t;
    Stroke(Place at, int value)
        : first_(at), last_(at), at_(at), value_(value), points_{{at, value}} {}
    // Places between are filled in `stride` apart.
    void to(Place at, int value, Place stride = 1);
    // The places the stroke went over, wherever it went last.
    Place first() const { return first_; }
    Place last() const { return last_; }
    // Where it is now.
    Place at() const { return at_; }
    int value() const { return value_; }
    const std::map<Place, int>& points() const { return points_; }

  private:
    Place first_, last_, at_;
    int value_;
    std::map<Place, int> points_;
};

struct RollState {
    std::uint64_t gestureVersion = 0;
    std::string item;         // "it_3", or a launcher clip "cl_2"; empty: closed
    bool clip = false;        // the owner is a clip: it sits at beat 0, in its own context
    double itemPosition = 0;  // project beats
    double itemLength = 4;    // beats
    // A looped item plays its content from start_offset wrapped into one loop
    // length (model::SourceBeatMapping::sourceOffset), and the roll's axis
    // wraps the same way, so a split loop's right part draws its notes where
    // they play. The engine's item beats (midi.get, midi.edit) don't wrap:
    // roll beat = engine beat + frameShift (the whole loop lengths in
    // start_offset, over the playrate; 0 without a loop or for a clip).
    double frameShift = 0;
    // What to hear, in the same beats as the drawn notes. Never a song edit.
    struct Passage {
        double from = 0, to = 0;
    };
    std::optional<Passage> passage;
    std::vector<RollNote> notes;
    std::set<std::size_t> selected;
    // The colour the notes are drawn in: the item's in the arrangement (its
    // own, else its track's, else its strip type's), so the roll and the
    // item it edits look alike. Unset: the accent.
    std::function<ui::Color(const ui::Theme&)> color;
    // The CC lane: one controller at a time (channel 1). The Lanes menu
    // shows or hides it and the velocity lane.
    int ccNumber = 1;
    bool ccShown = true, velocityShown = true;
    // Velocity and turns share a lane so a short panel keeps its roll.
    std::vector<RollKnob> knobs;
    std::optional<RollKnob> turn;
    std::size_t turnedNotes = 0;
    // A MIDI clip's take envelopes and take FX envelopes, in lane order
    // (volume, pan, mute, then the take FX in chain order); none for an item,
    // whose take lanes are on the timeline.
    std::vector<RollEnvLane> envLanes;
    // The lanes (keys) whose last paint drew a modulation band, and a live
    // value at the playhead (ADR-0096 M5; for tests).
    std::set<std::string> lanesBanded, lanesLive;
    // The clip-time lanes' point selection (gui.md §4.7, as the timeline's):
    // one lane's at a time, its points named by position and value, so
    // points an edit removed simply leave it.
    model::Id envSelLane;
    std::vector<model::EnvPoint> envSel;
    // The lane pressed last (none after a press on the roll): the editor's
    // copy and paste keys take its points.
    std::optional<model::Id> envLastLane;
    // Where the roll's last paint drew the end mark ("end"), if in view.
    std::optional<float> endMarkX;
    bool envSelected(model::Id env, const model::EnvPoint& p) const {
        return env == envSelLane && std::ranges::any_of(envSel, [&](const auto& selected) {
                   return views::samePoint(selected, p);
               });
    }
    // An audio clip (gui.md §4.7, mock 93): the roll draws its active take's
    // waveform and the axis is in seconds of played time from the clip's
    // start (the clip's own unit), not beats: itemLength, scrollBeat,
    // pixelsPerBeat and the lanes' positions are seconds then.
    bool audio = false;
    struct Wave {
        model::Take take;            // the active take: offset, rate, loop
        std::string hash;            // the media's, for the peak cache
        std::filesystem::path path;  // the media file, resolved
        float gain = 1;              // the clip's and the take's gain
        bool loop = false;           // the clip loops its take
        std::string label;           // the take's name, at the left
    };
    std::optional<Wave> wave;
    std::size_t waveColumns = 0;  // the last paint's waveform columns
    bool wavePending = false;     // its peaks were not ready
    std::vector<CcPoint> cc;
    struct CcStroke {
        Stroke stroke;  // on the project's grid lines, or in 1/960 beats off the grid
        bool erasing = false, snapped = true;
        double step = 0.25;  // beats between the grid lines
    };
    std::optional<CcStroke> ccStroke;  // in hand, not yet committed
    // View: beats from the item start at the left edge, the pitch at the top
    // edge, zoom.
    double scrollBeat = -0.5, pixelsPerBeat = 80;
    double topPitch = 84;
    float rowHeight = 15;
    double grid = 0.25;  // beats
    bool snap = true;
    double lastLength = 0.25;
    int lastVelocity = 96;
    // A drag in progress, previewed locally and committed once on release.
    enum class Drag {
        None,
        Move,
        ResizeEnd,
        ResizeStart,
        Marquee,
        Velocity,
        Turn
    } drag = Drag::None;
    double dBeats = 0, dLength = 0, dStart = 0;
    int dPitch = 0, dVelocity = 0;
    std::optional<std::size_t> velocityNote;  // the note a velocity drag picked
    ui::Rect marquee{};
    // Project grid for bars/beats (from the time map).
    std::vector<double> barLines;  // project beats of bar starts in view
    int firstBar = 1;              // the project bar barLines starts with
    double playheadBeat = -1;      // project beats; < 0: hidden
    // The context track over the roll (ADR-0095), in project beats, in a
    // window around the item: the key holding at its start and each change
    // after (none: no key holds; an unknown scale reads as none), and the
    // chord points the same way ("" for no chord, "?" after a symbol this
    // build cannot read).
    struct KeySpan {
        double beat = 0;
        std::optional<harmony::Key> key;
    };
    std::vector<KeySpan> keys;
    struct ChordMark {
        double beat = 0;
        std::string text;
        bool known = true;
        // A take row's cell that only names where the take's key changes
        // ("A minor: Am" over the chord holding there): no point to edit.
        bool keyOnly = false;
        // The length of a key change's name before the chord in `text`
        // ("A minor: " in "A minor: Am"), so a drag shows the chord alone.
        std::size_t keyPrefix = 0;
    };
    std::vector<ChordMark> chords;
    // A clip's key points (text: "D dorian"), drawn and dragged in the
    // strip's key row (ADR-0098 X3); none for an item.
    std::vector<ChordMark> keyMarks;
    // A clip's chords and keyMarks show at their clip beat + contextShift
    // (a looped clip's loop start: the roll's axis is the take's content,
    // gui::ClipContextAxis), its first pass only, the last chord ending at
    // contextEnd; `keys` are already in content beats (gui::clipKeySpans).
    double contextShift = 0, contextEnd = 0;
    // A following take (ADR-0098 amended; gui.md §4.7 "A following take"): an
    // item's heard take whose follow is key or chords. The roll draws each note
    // where it sounds and outlines its written pitch, or, with `written` (the
    // Written cell), the written pitches with the sounding ones outlined.
    bool following = false;
    bool written = false;
    bool soundingView() const { return following && !written; }
    // Whether note `i`, as `n`, lies outside the item or clip (drawn dim, as
    // nothing there is heard): a following take's note not heard in the pass
    // shown, else one wholly before the start or from the end on.
    bool outsideItem(std::size_t i, const RollNote& n) const;
    // What a drag of the take row's chord at project beat `beat` shows: the
    // chord alone, without a key change named on its cell ("Am" from
    // "A minor: Am"), as the drag moves only the chord; "r" for none.
    std::string heldTakeChord(double beat) const;
    // What each note sounds as in the pass shown, index for index with
    // `notes` (model::soundingNotes): its pitch (-1: not heard in that pass,
    // drawn as written) and that occurrence's song beat less the roll's
    // (itemPosition + start), so a preview at a moved place reads the same
    // pass.
    struct Sounds {
        int pitch = -1;
        double shift = 0;
        // Not heard in the pass shown (outside the item): `pitch` is what it
        // would sound as by the same place rule past the item's edges, so
        // trimming the edge out over it shows it where it was drawn.
        bool heard = true;
    };
    std::vector<Sounds> sounds;
    int pass = 0, passes = 1;   // the pass shown, of the passes the item plays
    double passShift = 0;       // its song beats less the roll's, for a new note
    bool passesDiffer = false;  // some note sounds otherwise in another pass
    // What a note written as `pitch` on `channel` (1..16) sounds as at song
    // beat `beat` (model::placeAt and soundsAt); set for a following take.
    std::function<int(int pitch, int channel, double beat)> soundsAt;
    // The take's own key at song beat `beat` (model::placeAt), which
    // midi.edit's degrees read on a following take; set with soundsAt.
    std::function<std::optional<harmony::Key>(double beat)> writtenKeyAt;
    // The place a note is named by (ADR-0100), as midi.get names it, so the
    // two spell it alike: `writtenPlace` at a written note's start in roll
    // beats (model::writtenNamePlace for an item's take, at its unwrapped
    // source beat; model::clipNamePlace for a clip, where the note first
    // sounds), `songPlace` at a song beat (model::songNamePlace). Set at
    // reload; unset, notes are named by the default table.
    std::function<harmony::Place(double rollBeat)> writtenPlace;
    std::function<harmony::Place(double songBeat)> songPlace;
    // Note `i`, as `n`, in the view shown: the place it is named by. In the
    // sounding view the song's where it sounds in the pass shown, else
    // writtenPlace at its start.
    harmony::Place namePlace(std::size_t i, const RollNote& n) const;
    // A sounding pitch at roll beat `rollBeat` in the pass shown: the song's
    // place there.
    harmony::Place heardPlace(double rollBeat, double shift) const;
    // The key a degree step of note `i` counts in, at roll-project beat
    // `projectBeat` (itemPosition + start): a following take's own at the
    // note's place (writtenKeyAt, in the pass shown), else the view's.
    std::optional<harmony::Key> degreeKeyAt(std::size_t i, double projectBeat) const;
    // What note `i` sounds as, as `n` (the note or its drag preview) has it;
    // none when the take does not follow or the note is not heard.
    std::optional<int> soundingPitch(std::size_t i, const RollNote& n) const;
    // The pitch note `i` is drawn at (the view's), and its outline's: none
    // where the two agree or the note is not heard.
    int drawnPitch(std::size_t i, const RollNote& n) const;
    std::optional<int> outlinePitch(std::size_t i, const RollNote& n) const;
    // The strip's rows for a take with a context (gui.md §4.7): `chords` is
    // the context the view reads, `otherChords` the other one, dim and
    // read-only, each labelled in the keyboard column ("song", "take"). A
    // take's chords end with the item (`chordsEnd`, `otherEnd`, roll beats);
    // the song's run on.
    std::vector<ChordMark> otherChords;
    std::string rowLabel, otherLabel;
    std::optional<double> chordsEnd, otherEnd;
    std::optional<harmony::Key> keyAt(double projectBeat) const;
    // A note off channel 10 whose pitch is not in the key holding at its
    // start (none holding: false). The roll outlines it, and the title
    // counts them: a clip laid in another key than the place's (ADR-0098
    // context.mismatch) shows on the item's roll, and a clip's notes outside
    // its own key show on its.
    bool outsideKey(const RollNote& note) const;
    // The key button (gui.md §4.7): a pitch drag and the arrow keys move the
    // selected notes by scale degrees of the key at each note's beat
    // (harmony::transposeDegrees, as midi.edit's transpose_degrees does).
    bool degrees = false;
    int dDegrees = 0;  // a degree drag's preview
    void cancelGesture() {
        drag = Drag::None;
        dBeats = dLength = dStart = 0;
        dPitch = dVelocity = 0;
        dDegrees = 0;
        velocityNote.reset();
        ccStroke.reset();
    }
    double snapBeat(double itemBeat) const;  // to the project grid when snapping
    // An audio clip's snap grid in seconds: the finest of 0.01, 0.02, 0.05,
    // 0.1, 0.2, 0.5, 1 s... at least 20 px wide at the zoom.
    double audioGrid() const;
};

// An audio clip's time ruler (gui.md §4.7): the seconds between labels at
// `pixelsPerSecond`, the first step at least `room` pixels wide, and a
// label as m:ss.d (two decimals for steps under a tenth).
double timeStep(double pixelsPerSecond, double room);
std::string timeLabel(double seconds, double step);

}  // namespace supple::gui
