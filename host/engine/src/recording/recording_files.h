// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: what a recording leaves on the disk beside its audio
// (ADR-0014): sidecars and crash-recovery journals, and placing a MIDI take
// from what was captured.
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "recording/song_map.h"
#include "supple/base/rt.h"
#include "supple/engine/realtime.h"
#include "supple/json/json.h"

namespace supple::engine {
struct TransportRange;
}

namespace supple::engine::detail {

// A recording's sidecar, next to its WAV file: where the take belongs.
// Written as soon as capture starts, so a crash before the stop commits
// the take still leaves enough to place it (project.recover).
struct RecordingInfo {
    model::Id track;
    std::int64_t startSample = 0;  // timeline sample of the file's first frame
    double sampleRate = 0;
    // Written when the recording ends (loop passes); empty before.
    std::vector<RecordedSegment> segments;
    std::int64_t loopStart = 0, loopEnd = 0;
    std::string hash = {};                    // optional; finalized by the background recording job
    std::optional<std::int64_t> frames = {};  // trusted placement prefix, sidecar 1.1
    std::optional<RecordedPunch> punch = {};  // sidecar 1.2; old files default disabled
    std::vector<RecordedAnchor> anchors = {};  // sidecar 1.3
    std::optional<std::int64_t> begins = {};   // RecordedTake::begins, sidecar 1.3
    bool atPlayrate = false;                   // RecordedTake::atPlayrate, sidecar 1.3
    ProjectVersion in = {};                    // which has `track`; older builds don't say
};
// A take's, with its length and punch.
RecordingInfo recordingInfo(const RecordedTake& take);

// A MIDI message as captured: `at` counts captured frames, as an audio
// file's frames do; the runs place it on the timeline. Before 0 it is what the
// player held as the recording began, and was struck then.
struct CapturedMidiEvent {
    std::int64_t at = 0;
    std::uint8_t bytes[3] = {0, 0, 0};
    model::Id route = {};
    int voice = -1;
};

// What placing a MIDI take needs. The recorder has it when recording stops;
// a crash leaves it in the take's journal.
struct MidiCapture {
    model::Id track;
    double rate = 0;
    std::int64_t start = 0;    // timeline sample of captured frame 0, less the device round trip
    std::int64_t latency = 0;  // the device round trip
    // Whether the song stood until it began (RecordedTake::begins). Absent in older journals.
    std::optional<bool> stood;
    RecordTarget::Midi midi;              // ports: only whether there are any
    std::vector<RecordedSegment> runs;    // after the first: {captured frame, timeline, loop}
    std::vector<RecordedAnchor> anchors;  // {captured frame, timeline}
    bool atPlayrate = false;              // RecordedTake::atPlayrate
    std::int64_t captured = 0;            // frames captured
    RecordedLoop loop;                    // as recording started
    std::vector<CapturedMidiEvent> events;
    std::uint64_t overflow = 0;
    bool runsFull = false;
    bool goesOn = false;           // it is not over: a note that still sounds has no end yet
    std::int64_t audioFrames = 0;  // audio journal: complete physical prefix
    std::uint32_t channels = 0;
    RecordedPunch punch;
    ProjectVersion in;  // which has `track`; older builds don't say
};
// The clock a MIDI target's events are captured on: the device round trip,
// or a Note Out destination's input shift.
std::int64_t midiClock(const RecordTarget::Midi& midi, std::int64_t latency) SUPPLE_RT;
// The take stop commits, from what was captured (events in time order). Of a capture that goes on,
// what stop would commit now without the notes that still sound.
RecordedTake placeMidi(const MidiCapture& capture);

// Every clock a recording's file (its MIDI journal) or replayed commit
// (record.commit) holds is within this many frames of zero (over 23 years at
// 384 kHz). A value beyond it is damage, and the bound keeps placement's
// sums, of at most six such terms, far inside int64.
inline constexpr std::int64_t kRecordingClockLimit = std::int64_t(1) << 48;

// A MIDI take's crash-recovery journal, <name>.midi.jsonl beside the WAVs:
// a header line, then events, runs and how far capture got, one canonical
// JSON value per line, appended by the recorder's writer thread.
bool isMidiJournal(const std::filesystem::path& file);
std::filesystem::path audioJournalPath(const std::filesystem::path& wav);
bool isAudioJournal(const std::filesystem::path& file);
Result<RecordingInfo> readAudioJournal(const std::filesystem::path& wav,
                                       const std::filesystem::path& root, bool* torn = nullptr);
// Reads one, only inside `root` (media_files.h). A torn last line (the
// write a crash interrupted) is left out and `torn` set; so is everything
// from the first line that does not read. record.journal when the header
// does not read, with `torn` set when it was never written whole.
Result<MidiCapture> readMidiJournal(const std::filesystem::path& file,
                                    const std::filesystem::path& root, bool* torn = nullptr);

// The channels of an audio target's file.
std::uint32_t recordedChannels(const RecordTarget& target);

// Writes a take's journal while it records: the header once, then what is new
// since the last call. After a failure nothing more is written.
class RecordingJournal {
  public:
    struct Take {  // the header's facts
        const RecordTarget& target;
        double rate = 0;
        std::int64_t start = 0, latency = 0;
        bool stood = false;
        RecordedLoop loop;
        RecordedPunch punch;
    };
    struct Progress {  // each from the start of the take
        std::span<const RecordedSegment> runs;
        std::span<const RecordedAnchor> anchors;
        bool atPlayrate = false;
        std::span<const CapturedMidiEvent> events;
        std::int64_t captured = 0;
        std::int64_t frames = 0;  // audio: whole frames in the file
        RecordedPunch punch;
    };
    RecordingJournal() = default;
    RecordingJournal(const RecordingJournal&) = delete;
    RecordingJournal& operator=(const RecordingJournal&) = delete;
    ~RecordingJournal() { close(); }
    // Never over an existing file. May be tried again until it is created.
    void open(const std::filesystem::path& file);
    // Hands the lines to the OS; `sync`: to the disk too.
    void append(const Take& take, const Progress& progress, bool sync);
    void close();
    bool created() const { return created_; }
    const std::filesystem::path& file() const { return file_; }
    const Status& status() const { return status_; }

  private:
    std::string lines(const Take& take, const Progress& progress);
    void fail(std::string message, std::string hint);

    std::FILE* stream_ = nullptr;
    std::filesystem::path file_;
    bool created_ = false, header_ = false;
    Status status_ = okStatus();
    // What the file holds.
    std::size_t runs_ = 0, anchors_ = 0, events_ = 0;
    std::int64_t captured_ = -1, frames_ = -1;
    bool atPlayrate_ = false;
    std::optional<RecordedPunch> punch_;
};

// record.commit's arguments for takes committed with `punch` (take_commands.cpp):
// files relative to `media` when inside it, so they resolve after a save
// moves the project.
Status validateRecordingPunch(RecordedPunch punch);

// `stack`: the commit made takes of the items under the passes; a replay does the same.
json::Value recordCommitArgs(const std::vector<RecordedTake>& takes, const TransportRange& punch,
                             const std::filesystem::path& media, bool stack);

std::filesystem::path sidecarPath(const std::filesystem::path& wav);
Status writeSidecar(const std::filesystem::path& wav, const RecordingInfo& info);
// `root` (optional): the sidecar is read only if it resolves inside it
// (recover.outside otherwise; media_files.h).
Result<RecordingInfo> readSidecar(const std::filesystem::path& wav,
                                  const std::filesystem::path& root = {});

// Where the audio of `wav` belongs, by its journal while that is there: one that
// cannot be read is never passed over for the sidecar, which may know fewer runs.
// But a journal is empty when the first write of audio failed, and then the
// sidecar counts, if the recording ended and left the frames there are in it.
Result<RecordingInfo> readPlacement(const std::filesystem::path& wav,
                                    const std::filesystem::path& root);

// Why no second recording starts.
Error alreadyRecording();
Error notRecording();
Error nothingArmed();
// Why a take stops where its segment ring overflowed.
Error segmentOverflowError();

}  // namespace supple::engine::detail
