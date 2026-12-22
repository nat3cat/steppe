// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI 1.0 messages as Universal MIDI Packets, the form CoreMIDI takes and gives them in.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include "midi/midi_input.h"

namespace supple::engine::detail {

struct MidiOutputUmp {
    std::array<std::uint32_t, 4> words{};
    std::uint32_t count = 0;
};
// A message as Universal MIDI Packets of MIDI 1.0: one word, or up to two SysEx packets.
MidiOutputUmp midiOutputUmp(const MidiOutputEvent& event) SUPPLE_RT;

// Reads the Universal MIDI Packets of one CoreMIDI input as MIDI 1.0 messages.
class UmpReader {
  public:
    void read(std::span<const std::uint32_t> words, MidiInputQueues& queues, std::size_t port,
              double seconds) SUPPLE_RT;

  private:
    void readSysEx(std::uint32_t first, std::uint32_t second, MidiInputQueues& queues,
                   std::size_t port, double seconds) SUPPLE_RT;
    // The SysEx being put together, F0 and F7 included. A longer one than any we use is let go.
    std::array<std::uint8_t, 10> sysex_{};
    std::size_t sysexSize_ = 0;
    bool sysexTooLong_ = false;
};

}  // namespace supple::engine::detail
