// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the piano roll shows (docs/specs/gui-editors.md#midi-editor): the open take's notes,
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

#include "supple/base/result.h"
#include "supple/harmony/harmony.h"
#include "supple/midi/midi.h"
#include "supple/model/clip_window.h"
#include "supple/model/session.h"
#include "supple/time/bar_grid.h"
#include "supple/ui/geometry.h"
#include "supple/ui/theme.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/warp_places.h"

namespace supple::gui {

// The MIDI take an editor opens: an item's active take, or a launcher clip's.
// A clip has no place in time: its beats count from its own start.
struct MidiOwner {
    model::Id id;  // the item's or the clip's
    std::optional<model::Id> takeId;
    const model::Take* take = nullptr;
    const model::MidiSource* source = nullptr;
    const model::Item* item = nullptr;  // set for an item
    const model::Clip* clip = nullptr;  // set for a clip
    model::Id track;
    // An audio clip's media (its take's source), when `source` is null: the
    // pane shows its waveform and its clip-time lanes.
    const model::MediaSource* audio = nullptr;
};
std::optional<MidiOwner> midiOwner(const model::Session& session, const std::string& id);
// The roll's frame shift for an owner (RollModel::frameShift): the whole
// loop lengths in a looped item's start_offset, over the playrate (rounded up
// for an item that begins before its source, whose first whole pass is shown);
// 0 for an unlooped item, a clip or audio. The event list shares it, so both
// show an event where it plays.
double rollFrameShift(const MidiOwner& owner);
// The active take plays at this rate; a file can hold 0.
inline double playrateOf(const model::Take& take) {
    return take.playrate > 0 ? take.playrate : 1.0;
}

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

// A clip-time lane: one of a MIDI clip take's envelopes
// (volume, pan, mute) or one on its take FX, in clip beats from the clip's
// start, shown while the envelope is visible.
struct RollEnvLane {
    model::Id env;
    model::Envelope envelope;  // as the session had it at the last reload
    views::EnvScale scale;
    double fallback = 0;  // the value without points
    std::string title;    // "Volume (take)", "Teasel · Drive (take)": the lane's one name
    // A take FX parameter a modulation route shows (`lane`) without any
    // envelope on it: its value and the band, no points, no press but hide;
    // `env` and `envelope` name nothing.
    bool modOnly = false;
    model::EnvTarget target;
    // The lane's node id: "midi.env.<env>", or "midi.mod.<fx>.<param>".
    std::string key() const {
        return modOnly ? "midi.mod." + target.object.str() + "." + target.param
                       : "midi.env." + env.str();
    }
};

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

// The key and the chords over the roll, at project beats (a clip's at its roll
// beats). Text is "" for no chord, and ends in "?" where this build cannot
// read the symbol.
struct RollKeySpan {
    double beat = 0;
    std::optional<harmony::Key> key;  // none: no key holds, or an unknown scale
    std::uint16_t scale = 0;          // the key's pitch classes, a bit each (scaleMask)
};
struct RollMark {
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
// A key's pitch classes as a mask; the white keys' where none holds.
std::uint16_t scaleMask(const std::optional<harmony::Key>& key);

// What the open take holds, on the roll's axis: made from a session by
// loadRoll, and replaced whole when the session changes.
//
// The axis is beats from the item's start. A looped item plays its content
// from start_offset wrapped into one loop length
// (model::SourceBeatMapping::sourceOffset), and the axis wraps the same way,
// so a split loop's right part draws its notes where they play. The engine's
// item beats (midi.get, midi.edit) don't wrap: roll beat = engine beat +
// frameShift. An audio clip's axis is seconds of played time from its start
// (the clip's own unit), for its length, its lanes and the view alike.
struct RollModel {
    std::string item;   // "it_3", or a launcher clip "cl_2"; empty: closed
    bool clip = false;  // the owner is a clip: it sits at beat 0, in its own context
    bool audio = false;
    double itemPosition = 0;  // project beats
    double itemLength = 4;
    double frameShift = 0;

    std::vector<RollNote> notes;
    std::size_t turnedNotes = 0;
    std::vector<CcPoint> cc;  // the shown controller's, on channel 1
    bool pressure = false;    // the take has polyphonic key pressure
    // A clip take's envelopes and its take FX's, in lane order (volume, pan,
    // mute, then the take FX in chain order); none for an item, whose take
    // lanes are on the timeline.
    std::vector<RollEnvLane> envLanes;

    // An audio clip's active take, which the roll draws as a waveform.
    struct Wave {
        // A hit or a stretch marker, at a time of the clip where it is heard.
        struct Mark {
            views::WarpPlace place;
            double at = 0;
        };
        model::Take take;
        std::string hash;            // the media's, for the peak cache
        std::filesystem::path path;  // the media file, resolved
        float gain = 1;              // the clip's and the take's
        model::ClipWindow window;    // where in the clip the take plays
        std::vector<Mark> marks;     // hits first
        std::string label;           // the take's name, at the left
        // From when to when the loop that plays at `at` does, in a clip that is `length` long.
        std::pair<double, double> passOf(double at, double length) const;
    };
    std::optional<Wave> wave;

    // The song's bars, which a clip counts from its own start.
    std::shared_ptr<const time::TimeMap> timeMap = std::make_shared<const time::TimeMap>();
    std::vector<double> barLines;  // project beats of the bars around the item
    int firstBar = 1;              // the project bar they start with

    // The context the view reads, in a window around the item: what holds at
    // its start and each change after.
    std::vector<RollKeySpan> keys;
    std::vector<RollMark> chords;
    std::vector<RollMark> keyMarks;  // a clip's own key points ("D dorian")
    // A clip's points show at their clip beat + contextShift (a looped clip's
    // loop start), its first pass only, the last chord ending at contextEnd.
    double contextShift = 0, contextEnd = 0;
    // A take with a context of its own has two rows: `chords` is the context
    // the view reads, `otherChords` the other, each labelled ("song", "take").
    // A take's chords end with the item; the song's run on.
    std::vector<RollMark> otherChords;
    std::string rowLabel, otherLabel;
    std::optional<double> chordsEnd, otherEnd;  // roll beats

    // A following take: the roll draws each note where it sounds and outlines
    // its written pitch, or, with `written`, the other way round.
    bool following = false;
    bool written = false;
    bool soundingView() const { return following && !written; }
    // What each note sounds as in the pass shown, index for index with
    // `notes`. `shift` is that occurrence's song beat less the roll's, so a
    // preview at a moved place reads the same pass. A note not heard in the
    // pass has the pitch it would sound as there, so trimming the edge out
    // over it shows it where it was drawn.
    struct Sounds {
        int pitch = -1;
        double shift = 0;
        bool heard = true;
    };
    std::vector<Sounds> sounds;
    // Note `i`'s, or a new note's where it has none.
    double shiftOf(std::size_t i) const { return i < sounds.size() ? sounds[i].shift : passShift; }
    int pass = 0, passes = 1;        // the pass shown, of those the item plays
    double passShift = 0;            // its song beats less the roll's, for a new note
    bool passesDiffer = false;       // some note sounds otherwise in another pass
    std::vector<double> passStarts;  // each pass's first heard song beat; -1: none

    // Read from the session the model was made from. Unset where they do not
    // apply; a note is then named by the default table.
    //
    // What a note written as `pitch` on `channel` (1..16) sounds as at a song
    // beat, and the take's own key there: a following take's.
    std::function<int(int pitch, int channel, double songBeat)> soundsAt;
    std::function<std::optional<harmony::Key>(double songBeat)> writtenKeyAt;
    // The place a note is named by, as midi.get names it: a written note's at
    // its start in roll beats, a sounding one's at its song beat.
    std::function<harmony::Place(double rollBeat)> writtenPlace;
    std::function<harmony::Place(double songBeat)> songPlace;

    // Whether note `i`, as `n`, lies outside the item or clip (drawn dim, as
    // nothing there is heard).
    bool outsideItem(std::size_t i, const RollNote& n) const;
    // The chord a drag of the take row's chord at `beat` shows: the chord
    // alone, as the drag moves only it; "r" for none.
    std::string heldTakeChord(double beat) const;
    // The place note `i`, as `n`, is named by in the view shown, and a
    // sounding pitch at a roll beat.
    harmony::Place namePlace(std::size_t i, const RollNote& n) const;
    harmony::Place heardPlace(double rollBeat, double shift) const;
    std::optional<harmony::Key> keyAt(double projectBeat) const;
    // The key a degree step of note `i` counts in: a following take's own at
    // the note's place, else the view's.
    std::optional<harmony::Key> degreeKeyAt(std::size_t i, double projectBeat) const;
    // What note `i` sounds as, as `n` (the note or its drag preview) has it;
    // none when the take does not follow or the note is not heard.
    std::optional<int> soundingPitch(std::size_t i, const RollNote& n) const;
    // The pitch note `i` is drawn at, and its outline's: none where the two
    // agree or the note is not heard.
    int drawnPitch(std::size_t i, const RollNote& n) const;
    std::optional<int> outlinePitch(std::size_t i, const RollNote& n) const;
    // A note off channel 10 whose pitch is not in the key holding at its
    // start. The roll outlines it and the title counts them.
    bool outsideKey(const RollNote& note) const;

  private:
    const RollKeySpan* spanAt(double projectBeat) const;
};

// What the view asks of loadRoll.
struct RollOptions {
    int ccNumber = 1;
    bool written = false;
    int pass = 0;
    std::filesystem::path mediaDir;
    // A plug-in parameter's scale; none hides its lane.
    std::function<std::optional<views::EnvScale>(const model::Envelope&)> pluginScale;
};
Result<RollModel> loadRoll(const model::Session& session, const std::string& item,
                           const RollOptions& options);

// The title's parts: the track, then the item or clip as the arrangement
// names it; and how many notes, how a following take reads and how many lie
// outside the key.
std::string rollTitle(const model::Session& session, const MidiOwner& owner);
std::string rollDetails(const model::Session& session, const MidiOwner& owner,
                        const RollModel& model);

struct RollState : RollModel {
    // The colour the notes are drawn in: the item's in the arrangement, so
    // the roll and the item it edits look alike. Unset: the accent.
    std::function<ui::Color(const ui::Theme&)> color;
    std::set<std::size_t> selected;
    // What to hear, in the same beats as the drawn notes. Never a song edit.
    struct Passage {
        double from = 0, to = 0;
    };
    std::optional<Passage> passage;

    // The lanes shown. Velocity and turns share one, so a short panel keeps
    // its roll.
    int ccNumber = 1;
    bool ccShown = true, velocityShown = true;
    std::vector<RollKnob> knobs;
    std::optional<RollKnob> turn;
    // The clip-time lanes' point selection: one lane's at a time, its points
    // named by position and value, so points an edit removed leave it.
    model::Id envSelLane;
    std::vector<model::EnvPoint> envSel;
    // The lane pressed last (none after a press on the roll): the editor's
    // copy and paste keys take its points.
    std::optional<model::Id> envLastLane;
    bool envSelected(model::Id env, const model::EnvPoint& p) const {
        return env == envSelLane && std::ranges::any_of(envSel, [&](const auto& point) {
                   return views::samePoint(point, p);
               });
    }

    // The beat at the left edge, the pitch at the top edge, the zoom.
    double scrollBeat = -0.5, pixelsPerBeat = 80;
    double topPitch = 84;
    float rowHeight = 15;
    double playheadBeat = -1;  // project beats; < 0: hidden

    double grid = 0.25;  // beats
    bool snap = true;
    // The key button: a pitch drag and the arrow keys move the selected notes
    // by scale degrees of the key at each note's beat.
    bool degrees = false;
    double lastLength = 0.25;  // a new note's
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
    // A hit or marker of an audio clip in hand, and where it is.
    struct Warp {
        Wave::Mark mark;
        double at = 0;
    };
    std::optional<Warp> warp;
    double dBeats = 0, dLength = 0, dStart = 0;
    int dPitch = 0, dVelocity = 0, dDegrees = 0;
    std::optional<std::size_t> velocityNote;  // the note a velocity drag picked
    ui::Rect marquee{};
    struct CcStroke {
        Stroke stroke;  // on the project's grid lines, or in 1/960 beats off the grid
        bool erasing = false, snapped = true;
        double step = 0.25;  // the grid's, in beats
    };
    std::optional<CcStroke> ccStroke;
    std::uint64_t gestureVersion = 0;  // the session's when it began
    void cancelGesture() {
        drag = Drag::None;
        dBeats = dLength = dStart = 0;
        dPitch = dVelocity = dDegrees = 0;
        velocityNote.reset();
        ccStroke.reset();
        warp.reset();
    }

    double snapBeat(double itemBeat) const;  // to the project grid when snapping
    // The grid's lines in project beats, every `step` from each bar's start.
    time::BarGrid lines(double step) const { return {*timeMap, step}; }
    // An audio clip's snap grid in seconds: the finest of 0.01, 0.02, 0.05,
    // 0.1, 0.2, 0.5, 1 s... at least 20 px wide at the zoom.
    double audioGrid() const;

    // What the last paint drew (tests).
    std::optional<float> endMarkX;                 // the end mark ("end"), if in view
    std::set<std::string> lanesBanded, lanesLive;  // lanes with a band, a live dot
    std::size_t waveColumns = 0;
    bool wavePending = false;  // the waveform's peaks were not ready
};

// An audio clip's time ruler: the seconds between labels at
// `pixelsPerSecond`, the first step at least `room` pixels wide, and a
// label as m:ss.d (two decimals for steps under a tenth).
double timeStep(double pixelsPerSecond, double room);
std::string timeLabel(double seconds, double step);

}  // namespace supple::gui
