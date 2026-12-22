// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI as devices give and take it, within one callback: short messages,
// sync messages and control messages in, complete messages out.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "supple/base/rt.h"

namespace supple::engine {

// A short MIDI message from a device input during one callback (ADR-0016).
struct MidiInputEvent {
    std::uint32_t frame = 0;  // within the callback's frames
    std::uint16_t port = 0;   // index into Backend::midiPorts()
    std::uint8_t size = 0;    // 1..3
    std::uint8_t bytes[3] = {0, 0, 0};
};
inline constexpr std::size_t kMaxMidiInputEvents = 1024;  // per callback

// Hardware output, relative to the current engine callback (ADR-0069).
// Complete MIDI 1.0 messages, including system common/realtime and bounded SysEx.
struct MidiOutputEvent {
    std::uint32_t frame = 0;
    std::uint16_t port = 0;  // index into midiOutputPorts()
    std::uint8_t size = 0;   // 1..10, no running status
    std::uint8_t bytes[10]{};
};
inline constexpr std::size_t kMaxMidiOutputEvents = 1024;  // per device period
// Of a period's output events, what only releases and resets may use: note
// streams and clock or MTC stop short of it, so a stop's whole-port
// all-notes-off always fits (16 channels x CC64 + CC123 x 16 ports).
inline constexpr std::size_t kMidiReleaseReserve = 512;
namespace detail {
// Fixed callback staging shared by all backends. Stable frame order at flush.
class MidiOutputCycle {
  public:
    void begin(std::uint32_t frames, std::size_t ports) SUPPLE_RT;
    void chunk(std::uint32_t offset, std::uint32_t frames) SUPPLE_RT;
    bool write(const MidiOutputEvent&) SUPPLE_RT;
    std::size_t size() const SUPPLE_RT { return count_; }  // written this period
    std::span<const MidiOutputEvent> sorted() SUPPLE_RT;
    void drop(std::uint64_t count = 1) SUPPLE_RT {
        dropped_.fetch_add(count, std::memory_order_relaxed);
    }
    std::uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }
    void reset() {
        dropped_.store(0);
        begin(0, 0);
    }

  private:
    std::array<MidiOutputEvent, kMaxMidiOutputEvents> events_{}, scratch_{};
    std::size_t count_ = 0, ports_ = 0;
    std::uint32_t offset_ = 0, frames_ = 0;
    std::atomic<std::uint64_t> dropped_{0};
};
}  // namespace detail

// Expected byte length of a MIDI 1.0 channel voice message (0x80..0xEF), or 0.
inline constexpr std::uint8_t channelMidiSize(std::uint8_t status) noexcept SUPPLE_RT {
    if (status < 0x80 || status >= 0xf0) return 0;
    return (status & 0xe0) == 0xc0 ? 2 : 3;
}
namespace detail {
// Whether `bytes[0..size)` is a complete, well-formed MIDI 1.0 channel voice
// message with 7-bit data bytes.
inline bool validChannelMidi(const std::uint8_t* bytes, std::size_t size) noexcept SUPPLE_RT {
    if (!bytes || size == 0) return false;
    const std::uint8_t expected = channelMidiSize(bytes[0]);
    if (expected == 0 || size != expected) return false;
    for (std::uint8_t i = 1; i < expected; ++i)
        if (bytes[i] >= 0x80) return false;
    return true;
}
inline bool validMidiInput(const MidiInputEvent& e) noexcept SUPPLE_RT {
    return e.size <= 3 && validChannelMidi(e.bytes, e.size);
}
}  // namespace detail

// Whether a device event passes a MIDI route: its port is in `ports` (bit
// per Backend::midiPorts() index) and its channel matches `fromChannel`
// (1-based, 0: any). `out` gets the message with its channel set to
// `toChannel` (0: kept). Only valid channel messages pass.
inline bool routeMidi(const MidiInputEvent& e, std::uint64_t ports, int fromChannel, int toChannel,
                      std::uint8_t out[3]) SUPPLE_RT {
    if (!detail::validMidiInput(e) || e.port >= 64 || ((ports >> e.port) & 1u) == 0) return false;
    const std::uint8_t status = e.bytes[0];
    const int ch = status & 0x0f;
    if (fromChannel > 0 && ch != fromChannel - 1) return false;
    out[0] =
        static_cast<std::uint8_t>((status & 0xf0) | (toChannel > 0 ? (toChannel - 1) & 0x0f : ch));
    out[1] = e.bytes[1];
    out[2] = e.size > 2 ? e.bytes[2] : 0;
    return true;
}
// A sync message from a device input (ADR-0071): Clock (F8), Start (FA),
// Continue (FB), Stop (FC), Song Position (F2 lsb msb), an MTC quarter
// frame (F1 dd) or an MTC full frame (F0 7F <id> 01 01 hh mm ss ff F7).
// Backends deliver them beside the channel messages of midiInput(), which
// keeps its contract.
struct SyncMidiEvent {
    std::uint32_t frame = 0;  // within the callback's frames
    std::uint16_t port = 0;   // index into Backend::midiPorts()
    std::uint8_t size = 0;    // 1..10
    std::array<std::uint8_t, 10> bytes{};
};
inline constexpr std::size_t kMaxSyncMidiEvents = 512;  // per callback
// The size of the sync message `bytes` starts with, or 0 when it is not one
// (a full frame needs all ten bytes in place). `size` bytes are readable.
inline std::size_t syncMidiSize(const std::uint8_t* bytes, std::size_t size) SUPPLE_RT {
    if (!bytes || size == 0) return 0;
    switch (bytes[0]) {
        case 0xF8:
        case 0xFA:
        case 0xFB:
        case 0xFC:
            return 1;
        case 0xF1:
            return size >= 2 && bytes[1] < 0x80 ? 2 : 0;
        case 0xF2:
            return size >= 3 && bytes[1] < 0x80 && bytes[2] < 0x80 ? 3 : 0;
        case 0xF0:
            return size >= 10 && bytes[1] == 0x7F && bytes[2] < 0x80 && bytes[3] == 0x01 &&
                           bytes[4] == 0x01 && bytes[5] < 0x80 && bytes[6] < 0x80 &&
                           bytes[7] < 0x80 && bytes[8] < 0x80 && bytes[9] == 0xF7
                       ? 10
                       : 0;
        default:
            return 0;
    }
}
// A device's control message for MIDI learn (ADR-0027): a note, a CC, a
// program change or a pitch bend, as heard, in arrival order.
struct ControlMidiEvent {
    std::uint16_t port = 0;  // index into Backend::midiPorts()
    std::uint8_t bytes[3] = {0, 0, 0};
};
// Note off/on, CC, program change and pitch bend; not aftertouch or system.
inline bool isControlMidi(std::uint8_t status) {
    const std::uint8_t kind = status & 0xf0;
    return kind == 0x80 || kind == 0x90 || kind == 0xb0 || kind == 0xc0 || kind == 0xe0;
}

// The ports a route's device name selects: a case-insensitive substring of
// the port name; "" or "*" selects every port.
std::uint64_t midiPortMask(const std::vector<std::string>& ports, std::string_view device);

// A native MIDI input that could not be opened. Owner thread only.
struct MidiInputWarning {
    std::string device;
    std::int64_t osError = 0;
    std::string message;
    std::string hint = "close the other application and restart the engine";
};

}  // namespace supple::engine
