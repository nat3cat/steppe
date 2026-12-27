// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: recording (ADR-0014). The audio callback copies each armed
// track's input channels into an SPSC frame ring; a writer thread drains the
// rings into WAV files, rewriting their headers every few seconds so a crash
// leaves readable takes. The callback never blocks; overflow is counted.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

#include "recording/held_midi.h"
#include "recording/recording_files.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/main_thread_wake.h"
#include "supple/base/rt.h"
#include "supple/base/spsc.h"
#include "supple/engine/device_midi.h"
#include "supple/engine/recording_types.h"
#include "supple/engine/transport.h"

namespace supple::engine {
struct RecordingErrorTestAccess;
}  // namespace supple::engine

namespace supple::engine::detail {

// Interleaved float frames, one producer (the audio callback), one consumer.
class FrameRing {
  public:
    void init(std::uint32_t channels, std::size_t frames);
    // Copies `frames` of the selected input channels (missing ones: silence);
    // returns how many fitted.
    std::size_t write(const float* const* in, std::uint32_t inChannels, std::span<const int> select,
                      std::uint32_t frames, std::int64_t firstFrame = 0) SUPPLE_RT;
    // The same from `skip` frames on, each of its channels from the one of `in` with its number.
    std::size_t write(std::span<const float* const> in, std::uint32_t skip, std::uint32_t frames,
                      std::int64_t firstFrame) SUPPLE_RT;
    // With firstFrame, read only one contiguous file-time run.
    std::size_t read(float* out, std::size_t maxFrames, std::int64_t* firstFrame = nullptr);
    std::uint32_t channels() const { return channels_; }

  private:
    template <class Sample>
    std::size_t put(std::uint32_t frames, std::int64_t firstFrame, const Sample& sample) SUPPLE_RT;

    std::vector<float> buf_;
    std::vector<std::int64_t> positions_;
    std::size_t capacity_ = 0;  // frames
    std::uint32_t channels_ = 0;
    alignas(64) std::atomic<std::size_t> write_{0};
    alignas(64) std::atomic<std::size_t> read_{0};
};

// A track's input after its input FX: what it records instead of the raw
// device channels, as many as there are, and the latency of those FX. For a recorded master, its
// output before its own items; the recorder places it from the target's
// outputShift and ignores `latency`. A rack Out is recorded as its channel
// gets it, without the items there, with outputShift including its input FX.
struct ProcessedInput {
    model::Id track;
    std::vector<const float*> channels;
    std::int64_t latency = 0;
};

struct RoutedMidiEvent {
    std::uint32_t frame = 0;
    std::uint8_t bytes[3] = {0, 0, 0};
    model::Id route = {};
    int voice = -1;
};

// Where the song was over a part of a cycle, in its frames: from the first frame on, and to where
// it went, which lies past the end of a loop if it wraps there.
struct SongSpan {
    double from = 0, to = 0;
    // Another machine leads it, not the project's own playrate.
    bool followed = false;
    // Where it was in between, if its speed may have changed: at the frames after the first that
    // these say, in order.
    struct Point {
        std::uint32_t frame = 0;
        double song = 0;
    };
    std::span<const Point> between = {};
};

class Recorder {
  public:
    // `loop`: the one in effect as recording starts, which the journals'
    // headers name. `stood`: the song stands until it begins.
    Recorder(std::vector<RecordTarget> targets, double rate, std::int64_t latency,
             LoopRange loop = {}, RecordedPunch punch = {}, bool stood = false);
    Status setPunch(RecordedPunch punch);  // model thread; writer snapshots off RT
    ~Recorder();
    // Creates the files (WAVs, and the MIDI targets' journals at their
    // `file`) and starts the writer thread.
    Status open();
    void setMainThreadWake(MainThreadWake* wake) { mainWake_ = wake; }
    std::vector<RecordingError> takeErrors();  // model thread, immutable published errors
    // Model thread, while it runs (Engine::recordedMidi(), midiSoFar()).
    RecordedMidiProgress midiProgress() const {
        return {notesEnded_.load(std::memory_order_acquire),
                controlsHeard_.load(std::memory_order_acquire),
                runsAfterFirst_.load(std::memory_order_acquire)};
    }
    std::vector<RecordedTake> midiSoFar();
    // Where it is recording, as the runs of a take whose device is no way off and whose song moves
    // one frame per frame. Empty until it has captured something.
    std::vector<RecordedSegment> runsSoFar();
    // Audio thread, before capture(): the loop it plays from here on. A run
    // that begins at a wrap says which loop's.
    void setLoop(LoopRange loop) SUPPLE_RT { playing_ = loop; }
    // Audio thread: `song` is where this callback's output is in the song. A part
    // that begins where the last one went to goes on with its run, at whatever
    // speed the song moves; anchors say where it is once that isn't one frame per
    // frame. A track listed in `processed` records that signal, its first `latency`
    // frames dropped so the file lines up with what was played.
    void capture(const float* const* in, std::uint32_t inChannels, std::uint32_t frames,
                 SongSpan song, std::span<const ProcessedInput> processed = {}) SUPPLE_RT;
    void capture(const float* const* in, std::uint32_t inChannels, std::uint32_t frames,
                 std::int64_t pos, std::span<const ProcessedInput> processed = {}) SUPPLE_RT {
        capture(in, inChannels, frames, SongSpan{double(pos), double(pos + frames)}, processed);
    }
    // Audio thread, before each cycle, which begins at the device's frame `device`: the first
    // is when the recording was asked for.
    void await(std::int64_t device) SUPPLE_RT {
        if (asked_ < 0) asked_ = device;
    }
    bool started() const SUPPLE_RT { return started_.load(std::memory_order_acquire); }
    // Audio thread, after the first capture(), which began at the device's frame `device`: what
    // the player held by then.
    void takeOver(const HeldMidi& held, std::int64_t device) SUPPLE_RT;
    // Audio thread, after capture() for the same part of the cycle: the
    // device MIDI in frames [offset, offset + frames) of `events`.
    void captureMidi(std::span<const MidiInputEvent> events, std::uint32_t offset,
                     std::uint32_t frames) SUPPLE_RT;
    void captureRoutedMidi(model::Id track, std::span<const RoutedMidiEvent> events,
                           std::uint32_t frames) SUPPLE_RT;
    // The consumer of the MIDI rings and of the runs their events lie in: the
    // writer thread while recording, then finish() after joining it.
    void drainMidi();
    // Audio thread: input that could not be placed (a playback dropout).
    void lose(std::uint32_t frames) SUPPLE_RT;
    // Main thread, once capture() can no longer run: drains, closes, reports. One
    // that has captured nothing leaves no file and returns no take.
    std::vector<RecordedTake> finish();

  private:
    friend struct RecorderTestAccess;
    friend struct ::supple::engine::RecordingErrorTestAccess;
    struct Track {
        RecordTarget target;
        RecordingJournal journal;
        FrameRing ring;
        audio::WavStreamWriter writer;
        std::atomic<std::uint64_t> overflow{0};
        Status writeError = okStatus();  // writer thread, then finish after join
        Status sidecarError = okStatus();
        Status firstError = okStatus();
        std::atomic<bool> errorPending{false};
        // Input FX latency (set at the first frame), or a master's offset
        // (set at construction): `skip` frames still to drop, `shift` how far the
        // file runs behind the captured frames (ahead of them when negative: the
        // start is padded with silence).
        std::int64_t skip = 0, shift = 0;
        std::size_t processedHint = 0;  // audio-thread index hint into processedInputs
    };
    // MIDI: events stamped with the captured-frame position they arrived at
    // (placed on the timeline by finish(), knowing the runs).
    using MidiEvent = CapturedMidiEvent;
    struct MidiTrack {
        RecordTarget target;
        RecordingJournal journal;
        SpscRing<MidiEvent, 4096> ring;
        std::vector<MidiEvent> drained;  // the writer thread, then finish(); see drainMutex_
        std::atomic<std::uint64_t> overflow{0};
    };
    void writerLoop();
    Status openFiles();
    void openMidiJournals();
    void discardFiles();  // those it made, which hold nothing
    void closeFiles();
    void pushMidi(MidiTrack& track, const MidiEvent& event) SUPPLE_RT;
    // What the player did at the captured frame `at`, into the tracks that hear it.
    void hearMidi(const MidiInputEvent& event, std::int64_t at) SUPPLE_RT;
    // What was captured since the last call into the journals; `sync`: to the
    // disk too.
    void writeJournals(bool sync);
    void drainRuns();
    void takeRuns();  // drainRuns() with drainMutex_ held
    // What was captured for a MIDI target up to `captured`.
    MidiCapture captureOf(const MidiTrack& t, std::int64_t captured, const RecordedPunch& punch);
    void drain(Track& t, std::vector<float>& scratch);
    void padTo(Track& t, std::int64_t frame);
    // RecordedTake::begins of the audio files, once started.
    std::optional<std::int64_t> audioBegins() const {
        if (!stood_ || latency_ == 0) return {};
        return start_.load(std::memory_order_relaxed) + latency_;
    }
    void writeSidecars();
    void updateHeaders();
    void rememberError(Track& track, Status status, bool sidecar = false);

    std::vector<std::unique_ptr<Track>> tracks_;
    std::vector<std::unique_ptr<MidiTrack>> midiTracks_;
    double rate_;
    std::int64_t latency_;
    const bool stood_;
    std::int64_t asked_ = -1;  // audio thread
    std::atomic<bool> started_{false};
    std::atomic<std::int64_t> start_{0};
    // Audio thread: whether the song goes on in `song` from where it was, and the loop that
    // wrapped if it doesn't.
    bool goesOn(double from, RecordedLoop& wrapped) const SUPPLE_RT;
    // Audio thread: where the song goes on, and the frames captured so far.
    double expected_ = 0;
    std::int64_t captured_ = 0;
    // captured_ as of the end of the latest capture(), for the journals: a
    // MIDI event the writer has drained was captured no later than this.
    std::atomic<std::int64_t> published_{0};
    RecordedPunch getPunch();  // model/writer only; no file work while locked
    const RecordedPunch startPunch_;
    std::mutex punchMutex_;
    RecordedPunch punch_;
    const RecordedLoop loop_;  // as recording started
    // Audio thread: the loop from here on, and the one the latest capture() played in, whose end
    // the next may find itself behind.
    LoopRange playing_, played_;
    // Timeline segment transitions, drained into `segments_` on the writer
    // thread (then read by finish() after joining it).
    SpscRing<RecordedSegment, 4096> segmentRing_;
    std::vector<RecordedSegment> segments_;  // after the first run
    // Held by the writer thread to add to `segments_`, `anchors_` and a MIDI
    // track's `drained`, and by the model thread to copy them. Only the writer
    // changes them, so it reads them without.
    std::mutex drainMutex_;
    std::atomic<std::uint64_t> notesEnded_{0}, controlsHeard_{0}, runsAfterFirst_{0};
    // Where the song is at a captured frame, from when it first moves at another speed than the
    // recording: as a run begins, ten times a second, and where a playrate turns. A full ring
    // leaves some out.
    SpscRing<RecordedAnchor, 4096> anchorRing_;
    std::vector<RecordedAnchor> anchors_;  // as segments_
    // Audio thread: what of `song`, whose frames are the `frames` captured next, needs an anchor.
    void anchor(const SongSpan& song, std::uint32_t frames, bool begins) SUPPLE_RT;
    void anchorAt(RecordedAnchor at, double speed, bool followed, bool begins) SUPPLE_RT;
    bool anchored_ = false;  // audio thread, as the next four
    std::int64_t nextAnchor_ = 0;
    RecordedAnchor anchor_, lastSeen_;  // the last one, and the last place that could have been one
    double anchorSpeed_ = 1;
    std::atomic<bool> followed_{false};  // another machine led the song for some of it
    void endAnchors();                   // writer thread, after the last capture()
    // Writer thread, or with drainMutex_ held: RecordedTake::atPlayrate.
    bool atPlayrate() const {
        return !anchors_.empty() && !followed_.load(std::memory_order_acquire);
    }
    double startSpeed_ = 1;  // as start_ was stored
    std::atomic<bool> runsFull_{false};
    std::atomic<bool> segmentOverflowPending_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> writerStalled_{false}, writerStallAck_{false};  // test access
    std::thread writer_;
    bool sidecars_ = false;               // writer thread
    MainThreadWake* mainWake_ = nullptr;  // set before starting the writer
    // Cold writer instrumentation: deterministic cadence tests, never read by audio.
    std::chrono::steady_clock::time_point (*nowForTests_)(void*) = nullptr;
    void* clockContext_ = nullptr;
    std::atomic<std::uint64_t> writerPasses_{0};
};

}  // namespace supple::engine::detail
