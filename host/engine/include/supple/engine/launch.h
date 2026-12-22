// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's requests, states and log (ADR-0097, engine.md §1.4.2).
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "supple/engine/transport.h"
#include "supple/model/ids.h"

namespace supple::engine {

// One applied launch of the clip launcher (ADR-0097, engine.md §1.4.2), as
// the engine logs it: at `runningFrame` (stream frames since the play start)
// `track` starts `clip`, returns to the arrangement or stops; `anchorSample`
// (song samples from the plan's start) and `anchorBeat` are the song position
// of that frame, from which the clip's phase runs.
struct LaunchLogEntry {
    enum class Action : std::uint8_t { Clip, Arrangement, Stop };
    std::int64_t runningFrame = 0;
    model::Id track;
    Action action = Action::Clip;
    model::Id clip;
    std::int64_t anchorSample = 0;
    double anchorBeat = 0;
    std::uint64_t epoch = 0;  // the transport epoch it applied in (the replay ignores it)
    // The scene a scene launch (launch.scene) launched it as; none for a
    // track's own launch, so a commit knows a scene was launched whole
    // without guessing from clips that started together (the replay ignores it).
    std::optional<model::Id> scene;
    // The unwrapped song sample of the switch's boundary: its anchor plus
    // the transport loop passes before it, on the song's own running count
    // (the master playrate's timeline, or the song position at unity), so
    // a capture measures song time between launches under a playrate too
    // (S3 B). At unity it moves with runningFrame (the replay ignores it).
    std::int64_t songFrame = 0;
    bool operator==(const LaunchLogEntry&) const = default;
};

// What one track is to do: start a clip, return to the arrangement, stop.
struct LaunchRequest {
    model::Id track;
    LaunchLogEntry::Action action = LaunchLogEntry::Action::Clip;
    model::Id clip;
    std::optional<model::Id> scene;  // a scene launch's, logged with it
};
// Where a launch was placed: one target for all its tracks (a scene's),
// in the epoch's stream, and the song position there.
struct LaunchPlaced {
    std::uint64_t epoch = 0;
    std::int64_t stream = 0, anchorSample = 0;
    double anchorBeat = 0;
    std::int64_t songFrame = 0;  // LaunchLogEntry::songFrame
};
struct LaunchPending {
    LaunchRequest request;
    LaunchPlaced placed;
};
// Main thread: what each track with clips in the running plan plays as
// heard (an applied launch not yet heard is still queued), and its
// queued launch. The GUI's telemetry and launch.state read it.
struct TrackLaunch {
    enum class Plays : std::uint8_t { Arrangement, Clip, Held, Stopped };
    model::Id track;
    Plays plays = Plays::Arrangement;
    model::Id clip;                  // Clip and Held
    std::optional<double> position;  // Clip: in its period, in the clip's unit
    std::optional<LaunchPending> queued;
    // What the plan's player for the clip it plays (else the one it has
    // queued) follows by (ADR-0098 X4), and whether the follow budget
    // forced that; unset when it plays no clip and has none queued.
    enum class Followed : std::uint8_t { None, Key, Chords };
    std::optional<Followed> followed;
    bool followBudget = false;
};
struct ClipFollowed {
    TrackLaunch::Followed followed = TrackLaunch::Followed::None;
    bool budget = false;
};
// Capturing a performance (ADR-0097 L4, engine.md §1.4.2). A capture
// runs from the song sample where it began for `frames` of running
// time, under the transport loop it ran with. Running time is the
// song's, in samples (S3 B): stream frames at unity, the song samples
// played under a master playrate. `launches` holds first, at running
// frame 0, what each track that was not following the arrangement
// played as it began (its own anchor kept), then each launch applied
// within it, its runningFrame the song samples from the start to its
// boundary.
// What a capture's performance cannot carry, for a render's as_heard
// (engine.md §3.1): recorded while it runs, fixed when it ends.
struct CaptureFacts {
    bool fromPlayStart = false;  // it began where playing began (stream 0)
    // Begun while playing (not from a play start) inside a sounding
    // note, which live holds and its replay, starting inside the note,
    // never starts: an exact replay needs pre-roll (began_in_note).
    bool beganInNote = false;
    bool edited = false;        // the session changed apart from the playrate
    bool rateChanged = false;   // the playrate's controls, or a sync chase's scale
    bool liveInput = false;     // a plan monitoring live input played during it
    bool dropout = false;       // an anticipation miss, a late bridge cycle, an xrun
    bool pluginFailed = false;  // a processing error (processErrors)
    // A launch ack lost to a full ring while it ran, or at any time
    // before it began: the log misses a launch that was heard.
    bool launchUnlogged = false;
    // A launch it lists whose switch is not yet known to have been
    // heard: its epoch ended and that epoch's verdicts are not in
    // (round 201; launch_unsettled).
    bool launchUnsettled = false;
    // A plan that keeps the pitch under a master playrate played during
    // it: its launched audio and the arrangement audio its switches cut
    // read through stretch converters, which launch.commit's items do
    // not reproduce bit for bit (launch.commit.stretched; ADR-0097,
    // revision 2026-11-29). Its as-heard render is exact all the same.
    bool stretched = false;
    bool operator==(const CaptureFacts&) const = default;
};
struct LaunchCapture {
    bool on = false;  // still capturing: frames grows
    // Its start was placed (while stopped, at once: it begins where
    // playing starts). Once it has also heard a frame it replaces the capture before it
    // (EngineApp keeps that one until then).
    bool placed = false;
    // The version launch.commit wrote it in (markCaptureCommitted), 0
    // for none; EngineApp counts it committed while the head descends
    // from that version (an undo of the commit makes it uncommitted).
    std::uint64_t committedIn = 0;
    std::uint64_t version = 0;  // the session version playing as it began
    std::int64_t startSample = 0, frames = 0;
    LoopRange loop;
    std::vector<LaunchLogEntry> launches;
    CaptureFacts facts;  // so far, while it runs
    // A quantized end not reached yet: its running frame, and the beat
    // of the sample it ends on (the commit's `to`; after a loop wrap the
    // song's beat in the loop).
    std::optional<std::int64_t> endsFrame;
    std::optional<double> endsBeat;
};

}  // namespace supple::engine
