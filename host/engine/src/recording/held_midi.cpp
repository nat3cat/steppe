// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "recording/held_midi.h"

#include <algorithm>

#include "midi/resting_controllers.h"

namespace supple::engine::detail {
namespace {

int kindOf(const MidiInputEvent& e) SUPPLE_RT { return e.bytes[0] & 0xf0; }
bool isOn(const MidiInputEvent& e) SUPPLE_RT { return kindOf(e) == 0x90 && e.bytes[2] != 0; }
bool isOff(const MidiInputEvent& e) SUPPLE_RT { return kindOf(e) == 0x80 || kindOf(e) == 0x90; }
bool isNote(const MidiInputEvent& e) SUPPLE_RT { return kindOf(e) == 0x80 || kindOf(e) == 0x90; }
bool ofChannel(const MidiInputEvent& a, const MidiInputEvent& b) SUPPLE_RT {
    return a.port == b.port && ((a.bytes[0] ^ b.bytes[0]) & 15) == 0;
}
bool ofKey(const MidiInputEvent& a, const MidiInputEvent& b) SUPPLE_RT {
    return ofChannel(a, b) && a.bytes[1] == b.bytes[1];
}
// Whether both say where one controller is.
bool sameControl(const MidiInputEvent& a, const MidiInputEvent& b) SUPPLE_RT {
    if (!ofChannel(a, b) || kindOf(a) != kindOf(b)) return false;
    return kindOf(a) != 0xb0 || a.bytes[1] == b.bytes[1];
}

}  // namespace

bool HeldMidi::begins(const Entry& e) SUPPLE_RT { return isOn(e.event); }

bool HeldMidi::release(MidiInputEvent& event) SUPPLE_RT {
    event.letsGo = true;
    if (isOn(event)) {
        event.bytes[0] = static_cast<std::uint8_t>(0x80 | (event.bytes[0] & 15));
        event.bytes[2] = 64;
        return true;
    }
    if (isNote(event) || !RestingControllers::hasRest(event.bytes) ||
        RestingControllers::atRest(event.bytes))
        return false;
    RestingControllers::toRest(event.bytes);
    return true;
}

std::size_t HeldMidi::onOf(const MidiInputEvent& event) const SUPPLE_RT {
    for (std::size_t i = 0; i < count_; ++i)
        if (isOn(entries_[i].event) && ofKey(entries_[i].event, event)) return i;
    return count_;
}

template <class Gone>
void HeldMidi::drop(Gone&& gone) SUPPLE_RT {
    std::size_t kept = 0;
    for (std::size_t i = 0; i < count_; ++i)
        if (!gone(entries_[i])) entries_[kept++] = entries_[i];
    count_ = kept;
}

void HeldMidi::hear(const MidiInputEvent& event, std::int64_t at, double rate) SUPPLE_RT {
    // A key's own pressure goes on moving while it is down, so it needs no memory.
    if (!validMidiInput(event) || kindOf(event) == 0xa0) return;
    bool keep = true;
    if (isOn(event)) {
        // Of one key only the last note can matter, and one that ended long ago none.
        const auto over = at - static_cast<std::int64_t>(kEarly * rate);
        drop([&](const Entry& e)
                 SUPPLE_RT { return isNote(e.event) && (ofKey(e.event, event) || e.end < over); });
    } else if (isOff(event)) {
        const std::size_t on = onOf(event);
        keep = on < count_ && entries_[on].end == kDown;
        if (keep) entries_[on].end = at;
    } else if (kindOf(event) == 0xb0 && event.bytes[1] >= 120) {
        const int mode = event.bytes[1];
        keep = false;
        if (mode == 121)
            drop([&](const Entry& e) SUPPLE_RT {
                return ofChannel(e.event, event) && RestingControllers::hasRest(e.event.bytes);
            });
        else if (mode != 122)  // the others end the channel's notes
            drop([&](const Entry& e)
                     SUPPLE_RT { return ofChannel(e.event, event) && isNote(e.event); });
    } else {
        drop([&](const Entry& e) SUPPLE_RT { return sameControl(e.event, event); });
    }
    if (!keep) return;
    if (count_ == entries_.size()) {
        std::copy(entries_.begin() + 1, entries_.end(), entries_.begin());
        --count_;
    }
    entries_[count_++] = {at, isNote(event) && !isOn(event) ? at : kDown, event};
}

bool HeldMidi::counts(const Entry& e, std::int64_t early, std::int64_t since) const SUPPLE_RT {
    if (isNote(e.event)) {
        const std::size_t on = onOf(e.event);
        return on < count_ && (entries_[on].end == kDown || entries_[on].at >= early);
    }
    return RestingControllers::hasRest(e.event.bytes) ? !RestingControllers::atRest(e.event.bytes)
                                                      : e.at >= since;
}

}  // namespace supple::engine::detail
