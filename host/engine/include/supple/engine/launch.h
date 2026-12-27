// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's requests, states and log (ADR-0097, launcher.md).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "supple/engine/transport.h"
#include "supple/model/ids.h"

namespace supple::model {
struct Session;
}

namespace supple::engine {

// One applied launch: at `runningFrame` (stream frames since the play start)
// `track` starts `clip`, returns to the arrangement or stops. `anchorSample`
// (song samples from the plan's start) and `anchorBeat` are the song position
// of that frame, from which the clip's phase runs. A replay ignores `epoch`,
// `scene`, `songFrame` and `version`.
struct LaunchLogEntry {
    enum class Action : std::uint8_t { Clip, Arrangement, Stop };
    std::int64_t runningFrame = 0;
    model::Id track;
    Action action = Action::Clip;
    model::Id clip;
    std::int64_t anchorSample = 0;
    double anchorBeat = 0;
    std::uint64_t epoch = 0;  // the transport epoch it applied in
    // The scene it was launched as part of (launch.scene), so a commit knows a
    // scene was launched whole; none for a track's own launch.
    std::optional<model::Id> scene;
    // The boundary on the song's own running count: the anchor plus the
    // transport loop passes before it. It measures song time between launches
    // under a master playrate too; at unity it moves with runningFrame.
    std::int64_t songFrame = 0;
    // The project's version that has the track, the clip and the scene under these ids
    // (LaunchCaptures gives them as the head has them); none where nothing says.
    std::optional<std::uint64_t> version;
    bool elsewhere = false;  // the head hasn't got the track or the clip (LaunchCaptures)
    bool operator==(const LaunchLogEntry&) const = default;
};

// An action's name in commands and recorded performances.
constexpr std::string_view actionName(LaunchLogEntry::Action action) {
    using Action = LaunchLogEntry::Action;
    return action == Action::Clip ? "clip" : action == Action::Stop ? "stop" : "arrangement";
}
constexpr LaunchLogEntry::Action actionNamed(std::string_view name) {
    using Action = LaunchLogEntry::Action;
    return name == "clip" ? Action::Clip : name == "stop" ? Action::Stop : Action::Arrangement;
}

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
    // The executors were past each frame that was tried, these too: the next service places it.
    bool placing = false;
};

struct LaunchPending {
    LaunchRequest request;
    LaunchPlaced placed;
};

// What a track with clips in the running plan plays as heard (an applied
// launch not yet heard is still queued), and its queued launch.
struct TrackLaunch {
    enum class Plays : std::uint8_t { Arrangement, Clip, Held, Stopped };
    model::Id track;
    Plays plays = Plays::Arrangement;
    model::Id clip;                  // Clip and Held
    std::optional<double> position;  // Clip: in its period, in the clip's unit
    std::optional<LaunchPending> queued;
    // What the player of the clip it plays (else of the one it has queued)
    // follows, and whether the follow budget forced that; unset when it plays
    // no clip and has none queued.
    enum class Followed : std::uint8_t { None, Key, Chords };
    std::optional<Followed> followed;
    bool followBudget = false;
};

struct ClipFollowed {
    TrackLaunch::Followed followed = TrackLaunch::Followed::None;
    bool budget = false;
};

// What a capture's performance cannot carry, for a render's as_heard
// (render.md): recorded while it runs, fixed when it ends.
struct CaptureFacts {
    bool fromPlayStart = false;  // it began where playing began (stream 0)
    // Begun while playing (not from a play start) inside a sounding note,
    // which live holds and its replay, starting inside the note, never
    // starts: an exact replay needs pre-roll.
    bool beganInNote = false;
    bool edited = false;        // the session changed apart from the playrate
    bool rateChanged = false;   // the playrate's controls, or a sync chase's scale
    bool liveInput = false;     // a plan monitoring live input played during it
    bool dropout = false;       // an anticipation miss, a late bridge cycle, an xrun
    bool pluginFailed = false;  // a processing error (processErrors)
    // The log misses a launch that was heard: its acknowledgement was lost to
    // a full ring, while this capture ran or before it began.
    bool launchUnlogged = false;
    // It lists a launch whose switch is not yet known to have been heard: its
    // epoch ended and that epoch's verdicts are not in.
    bool launchUnsettled = false;
    // Launched audio, or arrangement audio its switches cut, was read through
    // stretch converters (a playrate that keeps the pitch), which
    // launch.commit's items do not reproduce bit for bit. Its as-heard render
    // is exact all the same.
    bool stretched = false;
    bool operator==(const CaptureFacts&) const = default;
};

// A captured performance: from the song sample where it began, for `frames`
// of running time, under the transport loop it ran with. Running time is the
// song's, in samples: stream frames at unity, the song samples played under a
// master playrate. `launches` holds first, at running frame 0, what each track
// that was not following the arrangement played as it began (its own anchor
// kept), then each launch applied within it, its runningFrame counted from
// the capture's start.
struct LaunchCapture {
    bool on = false;  // still capturing: frames grows
    // Its start was placed (while stopped, at once: it begins where playing
    // starts). Once it has also heard a frame it replaces the capture before
    // it, which EngineApp keeps until then.
    bool placed = false;
    // The version launch.commit wrote it in, 0 for none. EngineApp counts it
    // committed while the head descends from that version, so an undo of the
    // commit makes it uncommitted.
    std::uint64_t committedIn = 0;
    std::uint64_t version = 0;  // the session version playing as it began
    // The session playing as it ended, or now: its tempo is the one the samples here count in.
    std::shared_ptr<const model::Session> heardIn;
    std::int64_t startSample = 0, frames = 0;
    LoopRange loop;
    std::vector<LaunchLogEntry> launches;
    CaptureFacts facts;  // so far, while it runs
    // A quantized end not reached yet: its running frame, and the beat of the
    // sample it ends on (after a loop wrap, the song's beat in the loop).
    std::optional<std::int64_t> endsFrame;
    std::optional<double> endsBeat;
};

}  // namespace supple::engine
