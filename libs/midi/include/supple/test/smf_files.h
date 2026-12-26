// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI files as other programs write them, with several tracks: midi::writeSmf() makes one.
#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace smf_files {

using Bytes = std::vector<std::uint8_t>;
inline constexpr int kPpq = 4;

inline void put(Bytes& to, std::initializer_list<int> bytes) {
    for (const int b : bytes) to.push_back(static_cast<std::uint8_t>(b));
}

// A track's bytes, event by event. Times are quarter notes since the event before.
struct Track {
    Bytes bytes;

    explicit Track(std::string_view name = {}) {
        if (name.empty()) return;
        put(bytes, {0, 0xff, 3, static_cast<int>(name.size())});
        bytes.insert(bytes.end(), name.begin(), name.end());
    }
    Track& meter(int after, int numerator, int power) {
        put(bytes, {after * kPpq, 0xff, 0x58, 4, numerator, power, 24, 8});
        return *this;
    }
    Track& tempo(int after, int microseconds) {
        put(bytes, {after * kPpq, 0xff, 0x51, 3, microseconds >> 16, (microseconds >> 8) & 0xff,
                    microseconds & 0xff});
        return *this;
    }
    Track& note(int after, int channel, int pitch) {  // one quarter; channels from 1
        put(bytes, {after * kPpq, 0x8f + channel, pitch, 100, kPpq, 0x7f + channel, pitch, 0});
        return *this;
    }
    Track& control(int after, int channel, int number, int value) {
        put(bytes, {after * kPpq, 0xaf + channel, number, value});
        return *this;
    }
    Track& program(int after, int channel, int program) {
        put(bytes, {after * kPpq, 0xbf + channel, program});
        return *this;
    }
    Track& reset() {  // General MIDI on, a system exclusive message
        put(bytes, {0, 0xf0, 5, 0x7e, 0x7f, 9, 1, 0xf7});
        return *this;
    }
    Track& marker() {  // which nothing here can hold
        put(bytes, {0, 0xff, 6, 1, 'A'});
        return *this;
    }
};

inline Bytes file(std::vector<Track> tracks) {
    Bytes out{'M', 'T', 'h', 'd'};
    put(out,
        {0, 0, 0, 6, 0, tracks.size() > 1 ? 1 : 0, 0, static_cast<int>(tracks.size()), 0, kPpq});
    for (Track& track : tracks) {
        put(track.bytes, {0, 0xff, 0x2f, 0});
        out.insert(out.end(), {'M', 'T', 'r', 'k'});
        put(out, {0, 0, static_cast<int>(track.bytes.size() >> 8),
                  static_cast<int>(track.bytes.size() & 0xff)});
        out.insert(out.end(), track.bytes.begin(), track.bytes.end());
    }
    return out;
}

// "Bass" with two notes on channel 2 and "Drums" with three on channel 10, after a track that only
// holds the song's name, tempo and metre: 3/4 at 93 BPM, from bar 3 on 4/4 at 120.
inline Bytes band() {
    return file({Track("Song").meter(0, 3, 2).tempo(0, 645161).meter(6, 4, 2).tempo(0, 500000),
                 Track("Bass").note(0, 2, 40).note(5, 2, 43),
                 Track("Drums").note(0, 10, 36).note(0, 10, 38).note(0, 10, 36)});
}

// The same two parts in the one track of a format 0 file.
inline Bytes channels() {
    return file({Track("Loop").note(0, 2, 40).note(0, 10, 36).note(0, 10, 38)});
}

}  // namespace smf_files
