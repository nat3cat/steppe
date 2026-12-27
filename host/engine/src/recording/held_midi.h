// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: what a player holds as a recording begins. Not a public interface.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "supple/base/rt.h"
#include "supple/engine/device_midi.h"

namespace supple::engine::detail {

// The notes of the devices that sound or have just ended, and where their controllers were left.
// The callback keeps it all the time, so that a take has the note struck a hair before it begins
// and the pedal that was down by then.
class HeldMidi {
  public:
    // How long before the beat a note may begin and still be meant for it, in seconds. One that is
    // over by then is remembered as long.
    static constexpr double kEarly = 0.1;

    // An event at the device's frame `at`, in the order they are played.
    void hear(const MidiInputEvent& event, std::int64_t at, double rate) SUPPLE_RT;

    // What a take has of it, each through `take(event, at)`, in the order it was played: the notes
    // that sound or began at `early` or later, and the controllers away from their rest. One that
    // has no rest, a volume or a cutoff, counts if it moved since `asked`, when the recording was
    // asked for, or since one of those notes was about to begin.
    template <class Take>
    void takeOver(std::int64_t early, std::int64_t asked, double rate,
                  Take&& take) const SUPPLE_RT {
        std::int64_t since = asked;
        for (const Entry& e : heard())
            if (begins(e) && (e.end == kDown || e.at >= early))
                since = std::min(since, e.at - static_cast<std::int64_t>(kEarly * rate));
        for (const Entry& e : heard())
            if (counts(e, early, since)) take(e.event, e.at);
    }

    // What lets go of all that is held on `port`, each through `say(event)`: its device can't any
    // more. A controller without a rest stays where it is.
    template <class Say>
    void letGo(std::size_t port, Say&& say) const SUPPLE_RT {
        for (const Entry& e : heard()) {
            MidiInputEvent event = e.event;
            if (event.port == port && e.end == kDown && release(event)) say(event);
        }
    }

  private:
    static constexpr std::int64_t kDown = INT64_MAX;
    struct Entry {
        std::int64_t at = 0, end = kDown;  // when its note ended
        MidiInputEvent event;
    };
    std::span<const Entry> heard() const SUPPLE_RT { return {entries_.data(), count_}; }
    static bool begins(const Entry& e) SUPPLE_RT;
    // Turns a held event into its release. False: there is none to it.
    static bool release(MidiInputEvent& event) SUPPLE_RT;
    bool counts(const Entry& e, std::int64_t early, std::int64_t since) const SUPPLE_RT;
    // The note-on of the key `event` names, of which there is one at most; count_ if there is none.
    std::size_t onOf(const MidiInputEvent& event) const SUPPLE_RT;
    template <class Gone>
    void drop(Gone&& gone) SUPPLE_RT;

    // In the order they were played. A hand, ten fingers and all controllers of a few channels
    // stay far below it; beyond it the oldest go.
    std::array<Entry, 1024> entries_;
    std::size_t count_ = 0;
};

}  // namespace supple::engine::detail
