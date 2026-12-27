// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "supple/base/rt.h"
#include "supple/engine/device_midi.h"

namespace supple::engine {

// The MIDI ports of one direction a backend opened, named after their devices, and the devices it
// could not open.
struct MidiPorts {
    std::vector<std::string> names;
    std::vector<MidiPortWarning> warnings;
};

// The MIDI of an audio backend: its ports, what arrived in the device's period and what the engine
// sends in it. It is the same for every driver; one without MIDI leaves it empty.
class BackendMidi {
  public:
    static constexpr std::size_t kMaxPorts = 16;  // each way

    BackendMidi();
    ~BackendMidi();
    BackendMidi(const BackendMidi&) = delete;
    BackendMidi& operator=(const BackendMidi&) = delete;

    // Main thread. Fixed from the backend's start to its stop; empty when it does not run.
    const MidiPorts& inputs() const { return inputs_; }
    const MidiPorts& outputs() const { return outputs_; }

    // Any thread. Counted from the backend's last start, and readable after its stop.
    // Input messages that were malformed or did not fit.
    std::uint64_t inputDropped() const;
    // Output messages that were refused or lost, and those of one port that were lost after write()
    // took them.
    std::uint64_t outputDropped() const;
    std::uint64_t outputDropped(std::size_t port) const;

    // --- inside the callback -------------------------------------------------------------------
    // What arrived in this block, sorted by frame: at most kMaxMidiInputEvents and
    // kMaxSyncMidiEvents of a period.
    std::span<const MidiInputEvent> input() const SUPPLE_RT;
    std::span<const SyncMidiEvent> sync() const SUPPLE_RT;
    // The input ports, a bit each, that have lost their device: said once for each, with the last
    // block of a period.
    std::uint32_t inputsGone() const SUPPLE_RT;
    // False when the message was refused, which is counted.
    bool write(const MidiOutputEvent& event) SUPPLE_RT;
    // Whether the period has room for more than releases and resets (kMidiReleaseReserve).
    bool roomToWrite() const SUPPLE_RT;

    // --- the driver's side ---------------------------------------------------------------------
    // Main thread: open() before the device runs; publish() once the ports are connected, which may
    // be while it runs (MIDI flows from the next period); close() after its last callback.
    void open();
    void publish(MidiPorts inputs, MidiPorts outputs);
    void close();

    // Audio thread. A period is begin(), accept() for each message that arrived in it, block()
    // before each callback, then end() for what the callbacks wrote.
    // The number of ports to serve in this period: none before publish().
    struct Open {
        std::size_t inputs = 0, outputs = 0;
    };
    Open begin(std::uint32_t frames) SUPPLE_RT;
    void accept(std::size_t port, std::uint32_t frame, const std::uint8_t* bytes,
                std::size_t size) SUPPLE_RT;
    // The callback that follows covers `frames` of the period from `offset`.
    void block(std::uint32_t offset, std::uint32_t frames) SUPPLE_RT;
    std::span<const MidiOutputEvent> end() SUPPLE_RT;  // sorted by frame, ties as written

    // Any thread: a message lost outside this class.
    void lostInput() SUPPLE_RT;
    void lostOutput(std::size_t port) SUPPLE_RT;
    // Any thread: the device of an input is gone, or its connection to us, after all it has sent.
    // What is held on it will not be let go of by anybody.
    void inputGone(std::size_t port) SUPPLE_RT;

  private:
    struct Period;
    MidiPorts inputs_, outputs_;
    std::unique_ptr<Period> period_;
};

}  // namespace supple::engine
