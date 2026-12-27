// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI input from an operating system that delivers it on threads of its own (CoreMIDI, WinMM).
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include "supple/base/result.h"
#include "supple/base/spsc.h"
#include "supple/engine/backend_midi.h"

namespace supple::engine::detail {

inline constexpr std::size_t kMidiQueueSize = 2048;

// Carries messages from the system's MIDI threads to the audio thread: a queue for each port, with
// one producer. Losses count as the backend's.
class MidiInputQueues {
  public:
    explicit MidiInputQueues(BackendMidi& midi) : midi_(midi) {}

    // One complete message, heard at `seconds` on the source's clock.
    void push(std::size_t port, double seconds, const std::uint8_t* bytes,
              std::size_t size) SUPPLE_RT;
    // A message of at most three bytes, packed with the status in the low byte.
    void pushShort(std::size_t port, double seconds, std::uint32_t message) SUPPLE_RT;
    void lost() SUPPLE_RT { midi_.lostInput(); }
    // The device of `port` is gone, once for each time it goes. Any thread.
    void gone(std::size_t port) { midi_.inputGone(port); }
    // At startup, after closing a device that failed: its port goes to the next one.
    void discard(std::size_t port);

    // Audio thread, after BackendMidi::begin: gives it what was heard in the period of `frames`
    // that ends at `end`. Times outside it go to its first or last frame. What arrives meanwhile
    // waits for the next period, so a busy producer cannot hold the callback.
    void collect(double end, double rate, std::uint32_t frames) SUPPLE_RT;

  private:
    struct Message {
        double seconds = 0;
        std::array<std::uint8_t, 10> bytes{};
        std::uint8_t size = 0;
    };
    BackendMidi& midi_;
    std::array<SpscRing<Message, kMidiQueueSize>, BackendMidi::kMaxPorts> queues_;
};

class MidiSource {
  public:
    virtual ~MidiSource() = default;
    // Opens what it can, up to BackendMidi::kMaxPorts: `ports` names them in the order of their
    // queues and says what it left out. An error leaves the backend without MIDI input.
    virtual Status start(MidiInputQueues& queues, MidiPorts& ports) = 0;
    virtual void stop() = 0;  // returns once nothing pushes any more
    virtual double now() const SUPPLE_RT = 0;
    // Device monitor thread, a few times a second: whether the system's devices changed since the
    // start. The opened inputs keep working; the queues hear of one that is gone.
    virtual bool changed() = 0;
};
std::unique_ptr<MidiSource> nativeMidiSource();  // null: the platform has none

// The time of a WinMM message in seconds of the clock `anchor` and `now` are read from. WinMM
// stamps it in milliseconds since the input was started, at `anchor`, wrapping after 49.7 days.
double winMidiSeconds(std::uint32_t milliseconds, double anchor, double now) SUPPLE_RT;

}  // namespace supple::engine::detail
