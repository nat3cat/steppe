// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Canonical MIDI item model and Standard MIDI File conversion. Non-real-time.
#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <supple/base/result.h>

namespace supple::midi {

// The identity a note needs to turn a knob on a generated instrument.
// A matching key alone is not enough when two names share a spelling.
struct Knob {
    std::string key, name;
    double minimum = 0, maximum = 1;
    auto operator<=>(const Knob&) const = default;
};

inline constexpr std::size_t kMaxTurns = 8;
struct Turn {
    // Retain the definition even when a note moves to another sequence.
    // It is shared by strikes and history entries, compared by value.
    std::shared_ptr<const Knob> knob;
    double amount = 0;
    std::partial_ordering operator<=>(const Turn& other) const;
    bool operator==(const Turn& other) const { return (*this <=> other) == 0; }
};

struct Note {
    std::int64_t start = 0;
    std::int64_t length = 0;
    std::uint8_t channel = 0;
    std::uint8_t pitch = 60;
    std::uint8_t velocity = 96;
    std::uint8_t offVelocity = 0;
    std::vector<Turn> turns = {};  // in parameter key order, at most one per key
    friend bool operator==(const Note&, const Note&) = default;
};

// The order used by canonicalize, including distinct performed unisons.
struct NoteLess {
    bool operator()(const Note& a, const Note& b) const;
};

enum class ControlKind : std::uint8_t {
    CC,
    ProgramChange,
    ChannelPressure,
    PolyPressure,
    PitchBend
};
struct Control {
    std::int64_t tick = 0;
    ControlKind kind = ControlKind::CC;
    std::uint8_t channel = 0;
    std::uint8_t number = 0;
    std::int32_t value = 0;
    friend bool operator==(const Control&, const Control&) = default;
};

struct Sysex {
    std::int64_t tick = 0;
    std::vector<std::uint8_t> bytes;
    friend bool operator==(const Sysex&, const Sysex&) = default;
};

struct Meter {
    int numerator = 4;
    int denominator = 4;
    friend bool operator==(const Meter&, const Meter&) = default;
};

struct Sequence {
    int ppq = 960;
    std::int64_t length = 0;
    std::vector<Note> notes;
    std::vector<Control> controls;
    std::vector<Sysex> sysex;

    // For destinations with no notion of an instrument knob. Count once
    // per note, before canonicalization merges identical plain unisons.
    std::size_t turnedNotes() const;
    std::size_t clearTurns();
    void canonicalize();
    friend bool operator==(const Sequence&, const Sequence&) = default;
};

// A track of a file as it is written there, whatever was read of it.
struct SmfTrack {
    std::string name;                      // its first name event, in the file's own encoding
    std::array<std::int64_t, 16> notes{};  // how many begin, by channel
    // Its other channel messages by channel, and its system exclusive messages.
    std::array<std::int64_t, 16> controls{};
    std::int64_t sysex = 0;
    std::int64_t noteCount() const;
};

struct SmfInfo {
    int ppq = 960;
    int format = 0;
    int trackCount = 0;
    std::vector<std::pair<std::int64_t, Meter>> meters;
    std::vector<std::pair<std::int64_t, double>> tempos;
    std::vector<SmfTrack> tracks;
    bool mpe = false;  // it sets up an MPE zone: the channels carry one instrument's notes
    int skippedEvents = 0;
};

// What of a file to read: one track (0-based), one channel (0-based), or both. System exclusive
// messages are of no channel, so a channel comes without them. A track comes with what the tracks
// that have no notes say to the channels it plays on: some programs set up all sounds in a track
// of their own.
struct SmfReadOptions {
    std::optional<int> track = {}, channel = {};
};

// What one instrument plays in a file.
struct SmfPart {
    SmfReadOptions where;
    std::string name;  // the track's; empty for a channel and a track without one
    std::int64_t notes = 0;
};
// The tracks of a file that have notes. A file with one such track, as every one of format 0, has
// its channels instead, unless they are those of one MPE instrument.
std::vector<SmfPart> smfParts(const SmfInfo& info);
// How many controllers and system exclusive messages of a file with several parts none of them has.
std::int64_t outsideParts(const SmfInfo& info);
Result<Sequence> readSmf(std::span<const std::uint8_t> bytes, SmfInfo* info = nullptr,
                         const SmfReadOptions& options = {});
// Encoded files are limited to 16 MiB (including headers and padding meta
// events for long deltas). Larger output returns midi.smf_too_large.
inline constexpr std::size_t kMaxSmfBytes = 16 * 1024 * 1024;
Result<std::vector<std::uint8_t>> writeSmf(
    const Sequence& sequence, const std::vector<std::pair<std::int64_t, Meter>>& meters,
    const std::vector<std::pair<std::int64_t, double>>& tempos);

}  // namespace supple::midi
