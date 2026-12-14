// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include "supple/engine/realtime.h"

namespace supple::engine::detail {

// Expected byte length of a short MIDI 1.0 message (channel voice, system
// common, or system real-time; excludes SysEx 0xF0), or 0 for invalid/reserved.
inline constexpr std::uint8_t shortMidiOutputSize(std::uint8_t status) noexcept SUPPLE_RT {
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

// Whether `e` is a complete, well-formed MIDI 1.0 output message (short
// message or bounded SysEx up to 10 bytes) with 7-bit data bytes.
inline bool validMidiOutput(const MidiOutputEvent& e) noexcept SUPPLE_RT {
    if (!e.size || e.size > 10) return false;
    if (e.bytes[0] == 0xf0) {
        if (e.size < 2 || e.bytes[e.size - 1] != 0xf7) return false;
        for (std::uint8_t i = 1; i + 1 < e.size; ++i)
            if (e.bytes[i] >= 0x80) return false;
        return true;
    }
    const std::uint8_t expected = shortMidiOutputSize(e.bytes[0]);
    if (!expected || e.size != expected) return false;
    for (std::uint8_t i = 1; i < expected; ++i)
        if (e.bytes[i] >= 0x80) return false;
    return true;
}

inline bool validSyncMidi(const SyncMidiEvent& e) noexcept SUPPLE_RT {
    return e.size > 0 && e.size <= e.bytes.size() && syncMidiSize(e.bytes.data(), e.size) == e.size;
}

}  // namespace supple::engine::detail
