// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/midi_ump.h"
#include <algorithm>
#include "midi/midi_message.h"

namespace supple::engine::detail {

MidiOutputUmp midiOutputUmp(const MidiOutputEvent& e) SUPPLE_RT {
    MidiOutputUmp result;
    if (!validMidiOutput(e)) return result;
    if (e.bytes[0] != 0xf0) {
        result.count = 1;
        result.words[0] =
            (e.bytes[0] < 0xf0 ? 0x20000000u : 0x10000000u) | std::uint32_t(e.bytes[0]) << 16;
        if (e.size > 1) result.words[0] |= std::uint32_t(e.bytes[1]) << 8;
        if (e.size > 2) result.words[0] |= e.bytes[2];
        return result;
    }
    const unsigned length = e.size - 2;
    for (unsigned at = 0; at < length || at == 0; at += 6) {
        const unsigned count = std::min(6u, length - at);
        const unsigned status = length <= 6 ? 0 : at == 0 ? 1 : 3;
        auto* words = result.words.data() + result.count;
        words[0] = 0x30000000u | status << 20 | count << 16;
        for (unsigned b = 0; b < count; ++b) {
            if (b < 2)
                words[0] |= std::uint32_t(e.bytes[1 + at + b]) << (8 * (1 - b));
            else
                words[1] |= std::uint32_t(e.bytes[1 + at + b]) << (8 * (5 - b));
        }
        result.count += 2;
        if (!length) break;
    }
    return result;
}

void UmpReader::read(std::span<const std::uint32_t> words, MidiInputQueues& queues,
                     std::size_t port, double seconds) SUPPLE_RT {
    // The packet's first four bits are its type, which decides its length.
    constexpr std::array<std::uint8_t, 16> kWords = {1, 1, 1, 2, 2, 4, 1, 1,
                                                     2, 2, 2, 3, 3, 4, 4, 4};
    enum : std::uint32_t { kUtility = 0, kSystem = 1, kChannel = 2, kSysEx7 = 3, kChannel2 = 4 };
    for (std::size_t i = 0; i < words.size();) {
        const std::uint32_t word = words[i];
        const std::uint32_t type = word >> 28;
        if (i + kWords[type] > words.size()) {
            queues.lost();
            return;
        }
        if (type == kSystem || type == kChannel)
            queues.pushShort(port, seconds,
                             (word >> 16 & 0xff) | (word & 0xff00) | (word & 0xff) << 16);
        else if (type == kSysEx7)
            readSysEx(word, words[i + 1], queues, port, seconds);
        else if (type == kChannel2)
            queues.lost();  // MIDI 2.0, which our protocol choice asks the system to convert
        i += kWords[type];
    }
}

void UmpReader::readSysEx(std::uint32_t first, std::uint32_t second, MidiInputQueues& queues,
                          std::size_t port, double seconds) SUPPLE_RT {
    enum : std::uint32_t { kComplete = 0, kStart = 1, kContinue = 2, kEnd = 3 };
    const std::uint32_t part = first >> 20 & 0xf;
    const std::uint32_t count = std::min<std::uint32_t>(first >> 16 & 0xf, 6);
    if (part == kComplete || part == kStart) {
        sysex_[0] = 0xf0;
        sysexSize_ = 1;
        sysexTooLong_ = false;
    }
    const std::uint8_t bytes[6] = {
        static_cast<std::uint8_t>(first >> 8),   static_cast<std::uint8_t>(first),
        static_cast<std::uint8_t>(second >> 24), static_cast<std::uint8_t>(second >> 16),
        static_cast<std::uint8_t>(second >> 8),  static_cast<std::uint8_t>(second)};
    for (std::uint32_t b = 0; b < count && !sysexTooLong_; ++b) {
        if (sysexSize_ + 1 == sysex_.size())
            sysexTooLong_ = true;
        else
            sysex_[sysexSize_++] = bytes[b] & 0x7f;
    }
    if (part != kComplete && part != kEnd) return;
    if (sysexSize_ && !sysexTooLong_) {
        sysex_[sysexSize_++] = 0xf7;
        queues.push(port, seconds, sysex_.data(), sysexSize_);
    }
    sysexSize_ = 0;
}

}  // namespace supple::engine::detail
