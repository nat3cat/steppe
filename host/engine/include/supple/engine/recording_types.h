// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What recording takes and gives (ADR-0014): the targets a recording is
// started with, and the takes, runs and failures it hands back.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/model/ids.h"

namespace supple::engine {

// The version of the project that an id is of. Another branch or a merge may have the same object
// under another id, and something else under this one (EditHistory::idsOf).
struct ProjectVersion {
    std::string branch;  // "": nothing says
    std::uint64_t version = 0;
    bool operator==(const ProjectVersion&) const = default;
};

// Recording: one armed track's input.
struct RecordTarget {
    model::Id track;
    std::vector<int> inputs;  // device input channels, 0-based (one per file channel)
    std::filesystem::path file;
    // MIDI instead of audio: which device events it records.
    struct Midi {
        std::uint64_t ports = 0;
        int fromChannel = 0, toChannel = 0;
        // Include Note Out routes, on the destination's musical input clock.
        // startRecording resolves its shift from the loaded plan.
        bool routed = false;
        std::int64_t shift = 0;
        bool operator==(const Midi&) const = default;
    };
    std::optional<Midi> midi;
    // A master's output instead of device input: two channels, the master's
    // mix before its own items. startRecording sets `outputShift`, the
    // master's timeline shift where that mix is produced.
    bool output = false;
    std::int64_t outputShift = 0;
    // A rack's Out instead of device channels: stereo input, before items
    // and inserts, after input FX. outputShift is its input clock + input FX.
    bool rackInput = false;
    ProjectVersion in = {};  // which has `track`
    bool operator==(const RecordTarget&) const = default;
};

// A master recording its output: its own items do not play within
// [startSeconds, endSeconds) (the punch range), or anywhere when
// `everywhere`, so what is heard there is what is recorded.
struct RecordingMaster {
    model::Id master;
    bool everywhere = true;
    double startSeconds = 0, endSeconds = 0;
};

// A track a recording under way takes: what it was called when that began, and what the session
// that plays calls it.
struct RecordedTrack {
    model::Id then;
    std::optional<model::Id> now;  // none: that session hasn't got it
};

// The items a recording under way will be heard instead of. They are silent
// within [startSeconds, endSeconds) (the punch range), or anywhere when
// `everywhere`, so that whoever plays doesn't hear what is being replaced.
struct ReplacedItems {
    std::vector<model::Id> items;  // in id order
    bool everywhere = true;
    double startSeconds = 0, endSeconds = 0;
    bool operator==(const ReplacedItems&) const = default;
};

// A recorded MIDI message, where it was heard, and in which run (loop pass).
struct RecordedMidiEvent {
    std::int64_t timeline = 0;
    std::uint32_t run = 0;
    std::uint8_t bytes[3] = {0, 0, 0};
    // Note Out's stable route/voice address; device messages retain -1.
    model::Id route = {};
    int voice = -1;
};

// A loop's range in recording frames; [0, 0] is none.
struct RecordedLoop {
    std::int64_t start = 0, end = 0;
    bool active() const { return end > start; }
    bool operator==(const RecordedLoop&) const = default;
};

// A contiguous run of a recording on the timeline: a loop wrap starts a new
// one. Frames from `fileFrame` on were heard at `timeline` on.
struct RecordedSegment {
    std::int64_t fileFrame = 0;
    std::int64_t timeline = 0;
    // The loop whose wrap began the run, inactive when none did (the first run,
    // one after a seek). Absent in steps of the history that don't say.
    std::optional<RecordedLoop> loop = {};
};

// Where in the song a frame of a recording was heard. A recording has some where the
// song didn't move one frame per frame: at a master playrate, or while the transport
// follows another machine. Between two of one run it moves straight.
struct RecordedAnchor {
    std::int64_t fileFrame = 0;
    double timeline = 0;
    bool operator==(const RecordedAnchor&) const = default;
};

// A writer-thread failure, consumed by the model before recording stops.
struct RecordingError {
    model::Id track;  // RecordTarget::in's
    std::filesystem::path file;
    Error error;
};

// Punch placement in recording sample-rate frames, independent of later transport.
struct RecordedPunch {
    bool enabled = false;
    std::int64_t start = 0, end = 0;
    bool operator==(const RecordedPunch&) const = default;
};

// How far the MIDI of a recording under way has got.
struct RecordedMidiProgress {
    std::uint64_t notes = 0;     // that have ended
    std::uint64_t controls = 0;  // the other channel messages: controllers, bend, pressure
    std::uint64_t runs = 0;      // after the first: passes of a loop, seeks
    bool any() const { return notes != 0 || controls != 0; }
    bool operator==(const RecordedMidiProgress&) const = default;
};

struct RecordedTake {
    model::Id track;
    std::filesystem::path file;
    // Optional known digest (e.g. a recovered take). stopRecording leaves it
    // empty: EngineApp hashes closed audio files in a background job.
    std::string hash;
    // The same for the files that were recorded together; empty for one alone. Named
    // when they are committed (model::MediaSource::recording).
    std::string recording = {};
    std::filesystem::path journal;  // owned audio placement journal, retired after save
    std::int64_t startSample = 0;   // timeline sample of the file's first frame (may be < 0)
    // Where the take begins, which is after startSample if the song stood until then: what came in
    // while its first beat was on the way out and back is before it. Absent if nothing says so.
    std::optional<std::int64_t> begins = {};
    std::int64_t frames = 0;
    // The runs, in file order; the first is {0, startSample}. More than one:
    // loop passes, or runs split by seeks, as each says.
    std::vector<RecordedSegment> segments;
    std::vector<RecordedAnchor> anchors;  // in file order; none: one frame per frame
    // The anchors are those of the project's own playrate, which the take undoes to the frame.
    // Where another machine led they aren't: its clock sways.
    bool atPlayrate = false;
    // Its pitch follows its speed: sung at half speed it is an octave higher at full. Set when it
    // is committed, from what the project's playrate does to a pitch then.
    bool tape = false;
    RecordedLoop loop;                 // the one in effect as the recording started
    std::uint64_t overflowFrames = 0;  // input lost because the disk fell behind
    std::string error;                 // first file/sidecar error of this target, if any
    std::optional<Error> failure;      // structured first error, including stop/close failures
    std::vector<Error> warnings;       // e.g. recording.loop_runs_full; retained passes are usable
    double sampleRate = 0;             // of the file and of startSample (the engine's rate)
    // MIDI: no file; `frames` is the length recorded, `segments` the runs, the
    // events in time order.
    std::optional<RecordedPunch> punch = {};  // authoritative when present
    bool isMidi = false;
    std::vector<RecordedMidiEvent> midi;
    ProjectVersion in = {};  // which has `track`
    bool elsewhere = false;  // the project as it is now hasn't
};

}  // namespace supple::engine
