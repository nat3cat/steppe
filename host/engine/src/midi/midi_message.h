// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include "supple/engine/device_midi.h"
#include "supple/host/process.h"

namespace supple::engine::detail {

// The length of the MIDI 1.0 message that starts with `status`, SysEx aside; 0 when none does.
inline constexpr std::uint8_t shortMidiLength(std::uint8_t status) noexcept SUPPLE_RT {
    if (status < 0xf0) return channelMidiSize(status);
    switch (status) {
        case 0xf2:
            return 3;
        case 0xf1:
        case 0xf3:
            return 2;
        case 0xf6:
        case 0xf8:
        case 0xfa:
        case 0xfb:
        case 0xfc:
        case 0xfe:
        case 0xff:
            return 1;
        default:
            return 0;
    }
}

// A plug-in's message has three bytes, whatever its length: zeroes those it
// does not use. False when it is malformed.
inline bool cleanShortMidi(std::uint8_t* bytes) noexcept SUPPLE_RT {
    const std::uint8_t size = shortMidiLength(bytes[0]);
    if (!size || (size > 1 && bytes[1] >= 0x80) || (size > 2 && bytes[2] >= 0x80)) return false;
    if (size < 2) bytes[1] = 0;
    if (size < 3) bytes[2] = 0;
    return true;
}

// 1 to 127: a note-on at zero would be a note-off.
inline std::uint8_t velocityTo7Bit(double velocity) noexcept SUPPLE_RT {
    if (!std::isfinite(velocity)) return 1;
    return static_cast<std::uint8_t>(
        std::clamp<long>(std::lround(std::clamp(velocity, 0.0, 1.0) * 127.0), 1, 127));
}

// A note or a MIDI event as the three bytes of a short message. False for other
// events and for what MIDI 1.0 cannot say.
inline bool shortMidiOf(const host::Event& e, std::uint8_t* bytes) noexcept SUPPLE_RT {
    using Kind = host::Event::Kind;
    if (e.kind == Kind::Midi) {
        std::copy_n(e.midi, 3, bytes);
        return cleanShortMidi(bytes);
    }
    const bool on = e.kind == Kind::NoteOn;
    if (!on && e.kind != Kind::NoteOff && e.kind != Kind::NoteChoke) return false;
    if (e.channel < 0 || e.channel > 15 || e.key < 0 || e.key > 127) return false;
    if (on && !std::isfinite(e.velocity)) return false;
    bytes[0] = static_cast<std::uint8_t>((on ? 0x90 : 0x80) | e.channel);
    bytes[1] = static_cast<std::uint8_t>(e.key);
    bytes[2] = on ? velocityTo7Bit(e.velocity) : std::uint8_t{0};
    return true;
}

// Whether `bytes` is one complete MIDI 1.0 message, SysEx of any length included.
inline bool wellFormedMidi(const std::uint8_t* bytes, std::size_t size) noexcept SUPPLE_RT {
    if (!bytes || !size) return false;
    const bool sysex = bytes[0] == 0xf0;
    if (sysex ? size < 2 || bytes[size - 1] != 0xf7 : size != shortMidiLength(bytes[0]))
        return false;
    for (std::size_t i = 1; i < size - (sysex ? 1 : 0); ++i)
        if (bytes[i] >= 0x80) return false;
    return true;
}

// What the engine sends to a device: any complete message of at most ten bytes.
inline bool validMidiOutput(const MidiOutputEvent& e) noexcept SUPPLE_RT {
    return e.size <= sizeof(e.bytes) && wellFormedMidi(e.bytes, e.size);
}

// What a message from a device is to the engine.
enum class MidiInputKind : std::uint8_t {
    Channel,  // notes and controllers: BackendMidi::input()
    Sync,     // clock, transport and timecode: BackendMidi::sync()
    Unused,   // well-formed, and nothing listens to it: other SysEx, active sensing, …
    Malformed,
};
inline MidiInputKind midiInputKind(const std::uint8_t* bytes, std::size_t size) noexcept SUPPLE_RT {
    if (!wellFormedMidi(bytes, size)) return MidiInputKind::Malformed;
    if (bytes[0] < 0xf0) return MidiInputKind::Channel;
    return syncMidiSize(bytes, size) == size ? MidiInputKind::Sync : MidiInputKind::Unused;
}

}  // namespace supple::engine::detail
