// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio items, launcher clips and take chains as a plan plays them, and what
// a track's launcher is doing (ADR-0097).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "disk/source_audio.h"
#include "launcher/follow_tables.h"
#include "launcher/launch_retime.h"
#include "playback/chase.h"
#include "playback/plan_automation.h"
#include "playback/plan_notes.h"
#include "playback/plan_signal.h"
#include "playback/plan_stage.h"
#include "playrate/playrate_timeline.h"
#include "playrate/seams.h"
#include "supple/base/rt.h"
#include "supple/model/fade_shape.h"
#include "supple/model/session.h"

namespace supple::engine::detail {

// A take that the master playrate gives back as it was recorded: its own audio, read a frame for
// each of the device's from `offset` (a frame of it) at the item's start on, while the song moves
// 1 / `speed` as fast.
struct RecordedReading {
    std::shared_ptr<const SourceAudio> audio;  // null: it is not
    double offset = 0, speed = 1;
    bool endsWithin = false;  // the item, less than a frame after the audio at the latest
    // What is heard of it where its loop goes round, and where the item begins and ends, and at
    // which of its frames that is; null: nothing else.
    std::shared_ptr<const Seams> seams = {};
    std::int64_t from = 0, to = 0;
    bool begins = false, ends = false;  // whether its audio does there, and doesn't go on
    // How long a pass of its loop is in the song's frames, and where in that the item begins; 0: it
    // doesn't go round.
    double pass = 0, into = 0;
    friend bool operator==(const RecordedReading& a, const RecordedReading& b) {
        const auto same = [](const std::shared_ptr<const Seams>& x,
                             const std::shared_ptr<const Seams>& y) {
            return x == y || (x && y && x->start == y->start && x->end == y->end &&
                              x->pass == y->pass && x->fadesOut == y->fadesOut);
        };
        return a.audio == b.audio && a.offset == b.offset && a.speed == b.speed &&
               a.endsWithin == b.endsWithin && a.from == b.from && a.to == b.to &&
               a.begins == b.begins && a.ends == b.ends && a.pass == b.pass && a.into == b.into &&
               same(a.seams, b.seams);
    }
    // Frame `at` of it, in the first pass of the item's loop or in the last one, as the item plays
    // it.
    Heard heardAt(std::int64_t at, bool first, bool last) const SUPPLE_RT {
        if (seams) {
            const Seam *const start = first ? seams->start.get() : nullptr,
                              *const end = last ? seams->end.get() : nullptr;
            if (const auto edge = heardAtEdge(start, nullptr, INT64_MAX, at - from)) return *edge;
            if (const auto edge = heardAtEdge(nullptr, end, to, at)) return *edge;
            if (const auto turn =
                    heardInPass(*seams, audio->frames(), at, at, first, last && !seams->fadesOut))
                return *turn;
        }
        return {nullptr, at, at + 1};
    }
    // Whether [begin, until) has only frames of `audio`.
    bool plain(std::int64_t begin, std::int64_t until, bool first, bool last) const SUPPLE_RT {
        return !seams || !((first && seams->start && begin < from + seams->start->after) ||
                           (last && seams->end && until > to - seams->end->before) ||
                           (seams->pass && (begin < seams->pass->after ||
                                            until > audio->frames() - seams->pass->before)));
    }
};

struct RateClipState {
    TapeReader tape;
    std::unique_ptr<StretchReader> stretch;
    std::unique_ptr<RateClipState> previous;
    using Output = std::vector<std::array<float, kRateQuantum>>;
    Output output;
    std::vector<float*> pointers;
    std::int64_t quantum = std::numeric_limits<std::int64_t>::min();
    // The quantum before that. The items that share a converter each play their own frames of a
    // block, which may lie in two.
    Output earlier;
    std::vector<float*> earlierPointers;
    std::int64_t earlierQuantum = std::numeric_limits<std::int64_t>::min();
    std::int64_t gateFrom = INT64_MIN, gateUntil = INT64_MAX;  // the quantum's (Clip::gateFrom)
    bool primed = false, failed = false;
    bool preserve = false;
    RecordedReading recorded;  // what it reads instead of the clip's audio
    RateClipState(std::size_t channels, double rate, bool mode)
        : tape(channels),
          stretch(mode ? std::make_unique<StretchReader>(rate, channels) : nullptr),
          output(channels),
          pointers(channels),
          earlier(channels),
          earlierPointers(channels),
          preserve(mode) {
        for (std::size_t c = 0; c < channels; ++c) {
            pointers[c] = output[c].data();
            earlierPointers[c] = earlier[c].data();
        }
    }
    // The next quantum is `q`: this one becomes the one before it.
    void turn(std::int64_t q) SUPPLE_RT {
        std::swap(output, earlier);
        std::swap(pointers, earlierPointers);
        earlierQuantum = quantum;
        quantum = q;
    }
    std::size_t channels() const SUPPLE_RT { return output.size(); }
};

// The items a recording will be heard instead of (Engine::setReplacedItems):
// left out of the plan, or silent within [from, to), samples from its start.
struct Silenced {
    std::vector<Id> items;  // in id order
    bool everywhere = false;
    std::int64_t from = 0, to = 0;
    bool leavesOut(Id item) const { return everywhere && has(item); }
    bool cuts(Id item) const { return !everywhere && to > from && has(item); }

  private:
    bool has(Id item) const { return std::binary_search(items.begin(), items.end(), item); }
};

// Where a recording silences what an item plays, in samples; the fades lie before and after it.
struct SilentSpan {
    double from = HUGE_VAL, to = HUGE_VAL, fade = 1;
    friend bool operator==(const SilentSpan&, const SilentSpan&) = default;

    static SilentSpan between(double from, double to, double rate) {
        return {from, to, std::max(1., std::round(0.005 * rate))};
    }
    double gainAt(double k) const SUPPLE_RT {
        if (k <= from - fade || k >= to + fade) return 1;
        return std::max({0., from - k, k - to}) / fade;
    }
};

// How a take of an item or a clip is heard: the item's (or clip's) gain, the
// take's gain, polarity and pan, and its fades.
struct ItemLevel {
    double gainL = 1.0, gainR = 1.0;
    std::int64_t fadeIn = 0, fadeOut = 0;  // samples
    model::FadeShape fadeInShape = model::FadeShape::Linear,
                     fadeOutShape = model::FadeShape::Linear;
    double fadeInCurve = 0, fadeOutCurve = 0;
    SilentSpan silent;  // in samples of its span
    friend bool operator==(const ItemLevel&, const ItemLevel&) = default;

    // The fades' gain `k` samples into a span of `length`.
    double fadeAt(double k, double length) const SUPPLE_RT {
        double fade = 1.0;
        if (fadeIn > 0 && k < double(fadeIn))
            fade *= model::fadeGain(fadeInShape, fadeInCurve, k / double(fadeIn));
        if (fadeOut > 0 && k >= length - double(fadeOut))
            fade *= model::fadeGain(fadeOutShape, fadeOutCurve, (length - k) / double(fadeOut));
        return fade * silent.gainAt(k);
    }
};

struct ClipPlayer;
// A launched audio clip read on the playrate path: a tape converter fed the
// player's source positions, one per frame from the song position the rate
// timeline gives. Its 64-frame output holds for one quantum and one reading
// (player, anchor, unanchored, the output's loop pass); another reading of
// the same quantum computes it again (the tape reader keeps no state between
// quanta).
struct PlayerReading {
    std::int64_t until = INT64_MAX;  // the reading's (PlayerSource::until)
    std::int64_t hold = INT64_MAX;   // and its PlayerSource::hold
    const ClipPlayer* player = nullptr;
    std::int64_t anchor = 0, pass = 0;
    bool unanchored = false;
    // A stretched reading (a pitch-keeping plan): a converter with history,
    // read every quantum in order from `startQuantum`. Its source plays
    // before the anchor only in a later loop cycle than the switch's
    // (`launchCycle`); `primes` of the converter's warm-up are done.
    std::int64_t startQuantum = INT64_MIN, launchCycle = 0;
    std::uint32_t primes = 0;
    std::uint32_t credit = 0;  // frames played since its warm-up's last prime
};
struct PlayerReader : PlayerReading {
    std::unique_ptr<RateClipState> state;
    // Across a trajectory change: the reading as the previous plan read it,
    // on the old trajectory (Plan::previousTimelines), heard until
    // rateSwitchDevice and crossfaded into this one over smoothFrames; only
    // it when this reader holds no reading for the switch (one going out).
    // Allocated with the reader at compile, its state handed over at
    // adoption, released with the plan on the main thread. It rotates with
    // its reader (applyLaunch).
    std::unique_ptr<PlayerReader> previous;
    bool previousLive = false;
    bool previousOnly = false;  // no reading of its own for the switch
    // What becomes of what the reader in its place in the last plan was reading (decideReads).
    enum class Goes : std::uint8_t {
        No,  // nothing: this one begins anew
        On,  // it goes on here, past a change of trajectory (Plan::rateSwitchDevice) on the new one
        Ends,  // it is heard to its end on the old one: what goes out, or what a launch that warms
               // up replaces before the change
        Warms  // it warms up for a switch after the change, and begins that again on the new one
    } goes = Goes::No;
};
// A converter primed on the control thread for the clip a track is predicted
// to read where a plan takes over: across a trajectory change (taken at
// adoption), or from a play start, a seek or a loop change (taken by the first
// block that reads it). Only an exact match may take it. The old converter then
// stays here for reclamation with the plan on the control thread.
struct LaunchSpare {
    std::unique_ptr<RateClipState> state;
    const ClipPlayer* player = nullptr;
    const PlayrateTimeline* timeline = nullptr;
    std::int64_t anchor = 0, startQuantum = INT64_MIN, launchCycle = 0;
    bool unanchored = false;
    std::uint32_t primes = 0;
    // The loop its source folded by while it primed (PlayerSource).
    double loopStart = 0, loopEnd = 0;
    bool looping = false;
};
// What a track plays there, and at a start with a launch what that one ends.
using LaunchSpares = std::array<std::unique_ptr<LaunchSpare>, 2>;

// An audio item ready to play: which source frames land on which samples.
struct Clip {
    Id item, take;
    ItemLevel level;
    std::unique_ptr<RateClipState> rateState;  // null: `reader` has it
    std::shared_ptr<const SourceAudio> data;
    std::int64_t start = 0, length = 0;  // samples on the track's timeline (PDC-shifted)
    std::int64_t deviceShift = 0;
    std::int64_t offset = 0;       // source frame at the item start
    std::int64_t end = INT64_MAX;  // from which source frame on it is silent (PreparedSource)
    bool loop = false;
    // The clip launcher's cut of the arrangement on the playrate path, song
    // samples, set by launchAudio each block: a switch away's crossfade end,
    // from which its tape source reads nothing, and a switch back's anchor,
    // before which it reads nothing, as the commit's split items.
    std::int64_t gateFrom = INT64_MIN, gateUntil = INT64_MAX;
    model::ChannelMode mode = model::ChannelMode::Normal;
    int takeChain = -1;  // >= 0: it plays into that take chain, not the track's sum
    RecordedReading recorded;
    // On a playrate plan, the items of its track that lie against it and go on from it or to it.
    // The converter reads on into them, so that a row of them sounds as one item. Those that are
    // read equally far ahead share the converter of one, `reader`.
    Clip *before = nullptr, *after = nullptr, *reader = nullptr;
    std::span<Clip* const> row;  // all of them in their order, itself among them (Node::rows)
    std::shared_ptr<const Seams> seams;  // null: nothing is heard but `data`
    // One that is never heard (Node::beside) and that a converter alone reads: `item` plays a print
    // of it. If no take has its audio, `data` is null, and `take` the file that it was.
    bool printed = false;
    // Whether its file begins and ends with it, and whether it fades there (joinItems).
    bool fromStart = false, toEnd = false, fadesIn = false, fadesOut = false;
    double gainDb = 0;  // the item's and the take's
    // Whether something lies directly before it and behind it, with no fade there.
    bool follows = false, followed = false;
    // What is played `k` samples into the item: a frame of `data`, or of what is heard where that
    // goes on from another place. Outside of `data` it is silent.
    Heard heardAt(std::int64_t k) const SUPPLE_RT {
        const std::int64_t frames = data->frames();
        std::int64_t frame = offset + k, until = INT64_MAX;
        if (loop && frames > 0) {
            frame = (frame % frames + frames) % frames;
            until = k + frames - frame;
        }
        if (end != INT64_MAX) {
            if (frame >= end) return {nullptr, frames, INT64_MAX};
            until = std::min(until, end - offset);
        }
        if (!seams) return {nullptr, frame, until};
        if (const auto edge = heardAtEdge(seams->start.get(), seams->end.get(), length, k))
            return *edge;
        if (seams->end) until = std::min(until, length - seams->end->before);
        if (loop && seams->pass) {
            // It ends in the file's end there, unless it is heard no more by then or has ended
            // before, where it doesn't matter how it would have gone on.
            const bool first = k <= frame;
            const bool last = k - frame + frames == length && !seams->fadesOut;
            if (auto pass = heardInPass(*seams, frames, frame, k, first, last)) {
                if (seams->end) pass->until = std::min(pass->until, until);
                return *pass;
            }
            const std::int64_t tail = frames - seams->pass->before - frame;
            if (tail > 0) until = std::min(until, k + tail);
        }
        return {nullptr, frame, until};
    }
};

// A clip of the clip launcher (launcher.md), compiled into its channel's
// node. Its phase is a pure function of the song position and the anchor
// its launch set: `(song − anchor) mod period`, in beats for a MIDI clip
// and timeline samples for an audio clip.
struct ClipEvent {
    double beat = 0;  // within the period, [0, period]; note-offs may sit at the period
    // Of a note-on, its note-off and its pressures. Where the note is struck: for
    // one its pass begins inside, the pass's start.
    double strike = 0;
    // Where it begins, maybe before the strike and the clip. A following clip
    // reads the song there, and its own context at `context`, the same beat
    // around its period.
    double begins = 0, context = 0;
    host::Event event;
    NoteOrigin origin{};
    std::uint32_t sourceRow = 0;  // one-based original note, or zero for a non-strike
    bool turned = false;
    bool withOnset = false;    // it concerns notes struck where it is, and comes after them
    bool firstPeriod = false;  // ClipControl's
};
struct ClipPlayer {
    Id clip;
    bool midi = true, once = false, muted = false;
    // Audio: its prepared take (`audio.start`/`length` unused), the period
    // and the loop window, in timeline samples.
    Clip audio;
    std::int64_t periodFrames = 0, loopStartFrames = 0, loopFrames = 0;
    bool loopOn = false;
    // The loop is over the whole file, and goes on from its end to its beginning
    // wherever the take starts (model::ClipWindow).
    bool loopsWhole = false;
    // The frame of the file at `phase` samples into the period.
    std::int64_t frameAt(std::int64_t phase) const SUPPLE_RT {
        if (!loopOn) return audio.offset + phase;
        if (!loopsWhole) return audio.offset + loopStartFrames + phase % loopFrames;
        const std::int64_t frame = (audio.offset + phase) % loopFrames;
        return frame < 0 ? frame + loopFrames : frame;
    }
    // The same as Clip::heardAt tells it, a frame at a time. `began`: the clip was played before
    // this period, whose start then has a seam.
    Heard heardAt(std::int64_t phase, bool began) const SUPPLE_RT {
        const Heard plain{nullptr, frameAt(phase), phase + 1};
        if (!audio.seams) return plain;
        const Seams& seams = *audio.seams;
        const auto& end = !began && seams.first ? seams.first : seams.end;
        if (const auto edge =
                heardAtEdge(began ? seams.start.get() : nullptr, end.get(), periodFrames, phase))
            return *edge;
        if (!loopOn) return plain;
        const std::int64_t in = loopsWhole ? plain.frame : phase % loopFrames;
        const bool first = phase <= in && !(loopGoesOn && began);
        const bool last = phase - in + loopFrames == periodFrames && !loopGoesOn && !seams.fadesOut;
        return heardInPass(seams, loopFrames, in, phase, first, last).value_or(plain);
    }
    // launch.commit lays it one item per period (clipLaysAsOneItem false): going out at a switch
    // it plays on in the period it was in, as the last of them does.
    bool periodItems = false;
    // Its period holds the loop a number of times, and the loop goes on into the next one.
    bool loopGoesOn = false;
    // A switch less than this many frames before the end of a period lets it play to that end, and
    // go out from there on (outgoing). 0: it goes out at the switch.
    std::int64_t playsOut = 0;
    // MIDI: the period in beats and its events, sorted by beat (offs first at
    // a beat), every pass of the loop window already laid out.
    double periodBeats = 0;
    std::vector<ClipEvent> events;
    ChaseIndex chase;  // over them
    // A following clip's pitch tables; none: it plays as written.
    std::optional<ClipFollowTables> follow;
    // What it follows by (launch.state's `followed`), and whether the budget
    // forced that (`follow_budget`).
    FollowOutcome followed = FollowOutcome::None;
    bool followBudget = false;
    // Its take's chain (Node::takeChains), or -1: it plays straight into the
    // track.
    int chain = -1;
    // An instrument in that chain plays its notes, whose audio takes the clip's gain, and of the
    // track only the sends hear them: as hard as `sentGain` makes them.
    bool ownInstrument = false;
    double sentGain = 1;
    int retired = 0;  // in Node::retiring: the plans it has gone on through (addRetiring)
};
// An audio clip's own fades at `phase` song samples into a pass of its
// period, as an item one period long fades. 0 past the period's end where it
// has a fade-out: a pass held on past it is heard no more.
inline double clipFade(const ClipPlayer& pl, double phase) SUPPLE_RT {
    return pl.audio.level.fadeAt(phase, double(pl.periodFrames));
}
inline bool clipFades(const ClipPlayer& pl) SUPPLE_RT {
    return !pl.midi && (pl.audio.level.fadeIn > 0 || pl.audio.level.fadeOut > 0);
}
// What a channel plays (launcher.md): transport state, carried across
// plan swaps by node and clip id, never in the model.
struct LaunchState {
    enum class Kind : std::uint8_t { Arrangement, Clip, Held, Stopped };
    Kind kind = Kind::Arrangement;
    int player = -1;                // Kind::Clip: its Node::players entry
    std::int64_t anchorSample = 0;  // song samples (plan origin 0)
    double anchorBeat = 0;          // the same position in beats
    LaunchTempo tempo;              // whose the two are in
    // A wrap or a relocation since the launch: the song may now be before
    // the anchor, and a loop clip plays there by its phase.
    bool unanchored = false;
    // The switch's crossfade: what goes out, and the song sample where the
    // switch began (kFadeAtNext: the next block the node plays), on
    // launchClock.
    enum class Fade : std::uint8_t { None, Arrangement, Player, Retiring };
    Fade fade = Fade::None;
    int fadePlayer = -1;  // Player: its Node::players entry; Retiring: Node::retiring's
    std::int64_t fadeStart = 0, fadeAnchorSample = 0;  // the outgoing player's anchor
    double fadeAnchorBeat = 0;
    bool fadeUnanchored = false;  // whether it played unanchored
    // The arrangement returned in the middle of an item, which fades in then.
    bool comesIn = false;
    bool plays(int p) const SUPPLE_RT { return kind == Kind::Clip && player == p; }
    bool fadesOut(int p) const SUPPLE_RT { return fade == Fade::Player && fadePlayer == p; }
};
// LaunchState::fadeStart: the crossfade begins at the next block played.
inline constexpr std::int64_t kFadeAtNext = INT64_MIN;
// What a launch does to one channel, at the block boundary where the
// channel's song position reaches `anchorSample` (launcher.md).
struct LaunchAction {
    LaunchState::Kind kind = LaunchState::Kind::Arrangement;
    int player = -1;
    std::int64_t anchorSample = 0;
    double anchorBeat = 0;
};
// A launch that has reached a node ahead of its switch. `key`: its switch
// frame (LaunchUndo::key), so a take-back drops one whose switch was heard.
struct PendingSwitch {
    LaunchAction action;
    std::int64_t key = INT64_MIN;
    bool on = false;
    // The switch `a` has been taken: it is no longer pending.
    void taken(const LaunchAction& a) SUPPLE_RT {
        if (action.kind == a.kind && action.player == a.player &&
            action.anchorSample == a.anchorSample)
            on = false;
    }
};
// What launches change on a node, and a take-back restores: what it plays,
// and the launches that have reached it early. One reaches it Node::launchLead
// before its switch as `next`, so its clip chains' input takes the new clip;
// and an audio clip on a pitch-keeping plan Node::launchWarm before its switch
// as `warm`, while its converter warms up.
struct NodeLaunch {
    LaunchState now;
    PendingSwitch next, warm;
    // Those that have reached it behind `next`, closer to it than the lead, in their order.
    std::array<PendingSwitch, 3> later{};
    // The stream frame of `warm`'s switch (the slot's target, or a replay's
    // running frame), without the node's shift, so a plan that moves the shift
    // during the warm-up keeps it.
    std::int64_t warmAt = 0;
    // A launch applied at this block's start (applyLaunch): on a playrate
    // plan its first frame takes the clip's notes from the anchor on, which
    // may lie behind the previous frame's song position.
    bool fresh = false;
    // The device frame of the last switch, set by the first block after it
    // (until then `switchPending`): a cold reading starts from its quantum and
    // takes its loop cycle, as a warm-up does. And its absolute song phase on a
    // playrate plan, taken in that block while the timeline still holds the
    // frame, for the loop cycle of the switch (switchCycle); NaN without a
    // playrate.
    bool switchPending = false;
    std::int64_t switchAt = INT64_MIN;
    double switchPhase = std::numeric_limits<double>::quiet_NaN();
    // The frame after the last one it played lies in the crossfade of a switch, or in what a clip
    // still plays after one: what ends or jumps there needs a glide (glideItems).
    bool crossfades = false;

    template <class F>
    void eachEarly(F&& f) SUPPLE_RT {
        f(next);
        for (PendingSwitch& s : later) f(s);
        f(warm);
    }
    // Another launch has reached it early.
    void reach(const LaunchAction& a, std::int64_t key) SUPPLE_RT {
        PendingSwitch* at = &next;
        for (PendingSwitch& s : later)
            if (at->on) at = &s;
        *at = {a, key, true};
    }
    // The switch `a` has been made: it is no longer pending, nor is what came before it.
    void taken(const LaunchAction& a) SUPPLE_RT {
        warm.taken(a);
        next.taken(a);
        for (std::size_t i = 0; i < later.size(); ++i) {
            const bool was = later[i].on;
            later[i].taken(a);
            if (!was || later[i].on) continue;
            next.on = false;
            for (std::size_t before = 0; before < i; ++before) later[before].on = false;
        }
        closeUp();
    }
    // `next` is the first of those that are still on their way.
    void closeUp() SUPPLE_RT {
        std::size_t to = 0;
        for (PendingSwitch& s : later) {
            if (!s.on) continue;
            PendingSwitch& at = !next.on ? next : later[to++];
            if (&at != &s) at = std::exchange(s, {});
        }
    }
};
// A crossfade's length at a switch: 5 ms of timeline samples.
inline constexpr double kLaunchFadeSeconds = 0.005;
// What one launch did to a node, or to one of its rack's Notes feeds, kept
// until the listener has heard its switch: the state before, so that a stop or
// locate before the switch is heard takes it back (takeBackLaunches).
struct LaunchUndo {
    std::uint64_t epoch = 0;  // the epoch it was applied in
    std::int64_t key = 0;     // its switch frame: its slot's target plus its channel's shift
    int feed = -1;            // a Notes feed of the node's rack (by index; `feedId`), else the node
    Id feedId;
    NodeLaunch before;  // the node's; of a feed's, only `now` and `fresh`
    bool releaseHeld = false;
    // applyLaunch rotated the node's readers (and swapped in reader 2's
    // warm-up), to be rotated back.
    bool rotated = false, warmSwapped = false;
    // It only reached the node early (prelaunch, prewarm): undone, it restores
    // the pending switches, not what a switch made after it set.
    bool early = false;
    // The launch slot it applies (an index into the engine's slots), and
    // whether it applied there as a relocation in a later epoch than the
    // slot's own. An executor judges each record once, at its leave of the
    // epoch (the slot's verdict, or a relocation's frame against the end),
    // and marks those to undo.
    int slot = -1;
    std::uint64_t generation = 0;
    bool relocated = false;
    bool undo = false;
};
// A node's records, oldest first. A full list drops its oldest, whose key is
// kept in `lostKey`: a take-back past it is not exact (warned).
struct LaunchUndos {
    static constexpr std::size_t kMost = 16;
    std::array<LaunchUndo, kMost> records;
    std::size_t count = 0;
    std::int64_t lostKey = INT64_MIN;
    std::uint64_t lostEpoch = UINT64_MAX;
    void clear() SUPPLE_RT {
        count = 0;
        lostKey = INT64_MIN;
        lostEpoch = UINT64_MAX;
    }
    void lose(const LaunchUndo& u) SUPPLE_RT {
        lostKey = std::max(lostKey, u.key);
        lostEpoch = u.epoch;
    }
};

// A take with its own FX chain or envelopes: the item plays through it before
// it reaches the track's input. Its input runs `latency` samples ahead (the
// chain's PDC), its output is cut to the item's span and gets the item and
// take gain, pan, fades and the take's envelopes there.
struct TakeChain;
struct TakePlan {
    Id item, take;
    TakeChain* was = nullptr;  // in an adoption: the same take's on the node before (matchPlans)
    ItemLevel level;
    std::int64_t start = 0, end = 0;  // the item's span, track timeline (PDC-shifted)
    std::int64_t latency = 0;         // the chain's
    int clip = -1;                    // its audio (an index into Node::clips), or -1
    std::vector<TimedEvent> events;   // a MIDI take's, for its instrument, input side
    ChaseIndex chase;                 // over its events
    ChaseState chasing;               // its instrument's starts
    StreamPast past;                  // what an edit changed of its controllers
    int noteTarget = -1;
    std::vector<Stage> chain;
    Automation volume, pan, mute;  // the take's envelopes (dB, %, 0/1), output side
    Stereo buf;
    // The file's channels past the second, where a pin of the chain names one: only its plug-ins
    // hear them, the pair is what the track gets.
    std::vector<std::vector<float>> more;
    ChainAudio audio() SUPPLE_RT { return {buf, more}; }
    // What it asks of the frames that all chains of one callback may catch up with, and whether it
    // goes without (shareCatchUp).
    std::int64_t asks = 0;
    bool refused = false;
    // A clip launcher clip's chain: `item` is the clip, `player` its
    // Node::players entry (-1: none, it never plays). Its input runs the
    // node's launch lead ahead (Node::launchLead), its output is delayed by
    // the lead less its own latency, so every clip chain on a node switches at
    // the same frame. The take's envelopes are from the clip's start as heard:
    // beats on a MIDI clip (kClipBeatTicks per beat), samples on an audio clip
    // (its points are seconds).
    bool clipChain = false;
    int player = -1;
    Stereo delay;             // lead - latency frames, a ring
    std::size_t delayAt = 0;  // its next write
    // Launched again while it plays, its input goes from one place of the clip to another.
    std::vector<RestartTail> inputSteps;  // by channel
    PlayerReader clipReader;              // its audio input on the playrate path
    // On a pitch-keeping plan, the reading a launch of its clip warms up
    // while clipReader may still play the current one (prewarm): its input takes whichever of the
    // two holds the reading it reads (clipChainAudio).
    PlayerReader clipWarm;
};
// How far it has come while it played.
struct TakeRunning {
    bool active = false;  // processed in the last block: the chain is fresh at each entry
    // On a unity plan, where in the song its input goes on, as long as it runs: it finds itself
    // before that where a pass of the loop has begun there.
    std::int64_t inputNext = INT64_MIN;
    // Its pair as it leaves the chain: a new plan's step there, or the end of the silence of one
    // that could not catch up, is taken off.
    std::array<RestartTail, 2> ends{};
    // A clip chain's: the player and anchor its input last read, and whether the song had gone back
    // since that launch.
    int inputPlayer = -1;
    std::int64_t inputAnchor = INT64_MIN;
    bool inputUnanchored = false;
};
struct TakeChain : TakePlan, TakeRunning {};  // no fields here, as Stage

// What an item adds to its track at one frame of the song (decideReads).
struct SoundingItem {
    const Clip* audio = nullptr;  // null: a take of notes, with an instrument of its own
    const std::vector<Stage>* chain = nullptr;  // the take's plug-ins, if it has any
    double left = 0, right = 0;                 // its gains
    bool taken = false;                         // the other plan has it too
};
// What a node or a rack's Notes feed plays of the clip launcher as its plan takes over from
// another, and whether that is the arrangement again because its clip is gone.
struct LaunchReads {
    LaunchState launch;
    bool returned = false;
};
// What goes on of what a node reads as its plan takes over from another, decided before anything is
// carried (decideReads).
struct ReadsOn : LaunchReads {
    // The song goes on by the last plan's playrate clock, and with it what converters have read.
    bool clock = false;
    // Where the launch switches that a converter was warming up for (PlayerReader::goes).
    // INT64_MAX: there is none.
    std::int64_t warmSwitch = INT64_MAX;
    // By clip that has a converter (Clip::reader): the clip of the last plan's node whose converter
    // goes on with it. -1: its own begins.
    std::vector<std::int32_t> converters;
    // By take chain: other audio comes to it than the same take's had, or from elsewhere.
    std::vector<std::uint8_t> chainMoved;
    // There is a step in what its items and its launched clip add to it, or in what its print does.
    bool step = false, printStep = false;

    // Room to decide in: what sounds there. By clip, whether its converter is given to the plan
    // that takes over from this one, or there is none to give. And the last clip of the other
    // plan's node that was compared with it in vain. -1: none.
    std::vector<SoundingItem> sounding;
    std::vector<std::uint8_t> handedOn;
    std::vector<std::int32_t> refused;

    void prepare(std::size_t clips, std::size_t chains) {
        converters.assign(clips, -1);
        chainMoved.assign(chains, false);
        sounding.resize(clips + chains);
        handedOn.assign(clips, false);
        refused.assign(clips, -1);
    }
    void clear() SUPPLE_RT;
};
// Positions of a MIDI clip chain's take envelopes: clip-relative beats, scaled.
inline constexpr double kClipBeatTicks = 1 << 20;

}  // namespace supple::engine::detail
