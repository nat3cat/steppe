// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI output to an operating system that takes it from a thread of ours (CoreMIDI, WinMM).
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include "supple/base/result.h"
#include "supple/base/spsc.h"
#include "supple/engine/backend_midi.h"

namespace supple::engine::detail {

inline constexpr std::size_t kMidiOutputQueueSize = 2048;
// How long a stop waits for messages the system was given ahead of their time.
inline constexpr double kMidiOutputCloseWaitSeconds = .250;

// A note-off, sustain or all notes off at zero.
bool endsNotes(const MidiOutputEvent& event) SUPPLE_RT;
// Whether shutdown still delivers a message that waits for its time: what ends notes, a controller
// that goes back to rest, and a clock follower's Stop. The rest is dropped.
bool closingMessage(const MidiOutputEvent& event) SUPPLE_RT;

struct TimedMidiOutput {
    double seconds = 0;  // on the sink's clock: when its first byte should leave
    MidiOutputEvent event;
    bool closing = false;  // from the final callback: it leaves as soon as its port's order allows
};

class MidiSink {
  public:
    virtual ~MidiSink() = default;
    // Main thread, before the sender runs. Opens what it can, up to BackendMidi::kMaxPorts:
    // `ports` names them by index and says what it left out. An error leaves the backend without
    // MIDI output.
    virtual Status start(MidiPorts& ports) = 0;
    virtual void stop() = 0;  // after the sender has stopped
    virtual double now() const SUPPLE_RT = 0;
    // True when the system takes messages ahead of their time and sends each at it; otherwise the
    // sender waits.
    virtual bool timestamped() const { return false; }

    // --- the sender's thread ---
    virtual void prepareThread() {}
    virtual void releaseThread() {}
    virtual bool send(const TimedMidiOutput& message) = 0;
    // Sleeps until `seconds`, and at most 1 ms, so that a stop and new messages are noticed.
    virtual void waitUntil(double seconds);

    // Device monitor thread, a few times a second: whether the system's devices changed since the
    // start.
    virtual bool changed() = 0;
};
// `source`: the input whose system client the sink shares. Null: the platform has none.
std::unique_ptr<MidiSink> nativeMidiSink(class MidiSource* source);

// Takes messages from the audio thread to a sink in the order of their times, each port's in the
// order written. Losses count as the backend's.
class MidiOutputSender {
  public:
    MidiOutputSender(MidiSink& sink, BackendMidi& midi) : sink_(sink), midi_(midi) {}
    ~MidiOutputSender() { stop(); }
    Status start();
    // After the last push. Sends what is owed (closingMessage) and lets a timestamped sink deliver
    // what it was given, for at most kMidiOutputCloseWaitSeconds.
    void stop();
    bool push(const TimedMidiOutput& message) SUPPLE_RT;
    // One round of the thread: sends what is due and returns when to look again.
    double dispatch();

  private:
    MidiSink& sink_;
    BackendMidi& midi_;
    std::array<SpscRing<TimedMidiOutput, kMidiOutputQueueSize>, BackendMidi::kMaxPorts> queues_;
    std::array<double, BackendMidi::kMaxPorts> lastDue_{};  // the audio thread's
    double lastSent_ = 0;                                   // the sender's, then stop()'s
    std::atomic<bool> quit_{false};
    std::thread thread_;
};

}  // namespace supple::engine::detail
