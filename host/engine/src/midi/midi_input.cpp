// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/midi_input.h"
#include <algorithm>
#include <cmath>
#include "midi/midi_message.h"

namespace supple::engine::detail {

void MidiInputQueues::push(std::size_t port, double seconds, const std::uint8_t* bytes,
                           std::size_t size) SUPPLE_RT {
    const auto kind = midiInputKind(bytes, size);
    if (kind == MidiInputKind::Unused) return;
    Message message;
    if (kind == MidiInputKind::Malformed || port >= queues_.size() || !std::isfinite(seconds)) {
        lost();
        return;
    }
    message.seconds = seconds;
    message.size = static_cast<std::uint8_t>(size);
    std::copy_n(bytes, size, message.bytes.begin());
    if (!queues_[port].push(message)) lost();
}

void MidiInputQueues::pushShort(std::size_t port, double seconds, std::uint32_t message) SUPPLE_RT {
    const std::uint8_t bytes[3] = {static_cast<std::uint8_t>(message),
                                   static_cast<std::uint8_t>(message >> 8),
                                   static_cast<std::uint8_t>(message >> 16)};
    push(port, seconds, bytes, shortMidiLength(bytes[0]));
}

void MidiInputQueues::discard(std::size_t port) {
    Message message;
    while (queues_[port].pop(message)) {
    }
}

void MidiInputQueues::collect(double end, double rate, std::uint32_t frames) SUPPLE_RT {
    for (std::size_t port = 0; port < queues_.size(); ++port) {
        const auto available = queues_[port].size();
        Message message;
        for (std::size_t i = 0; i < available && queues_[port].pop(message); ++i) {
            // Host times are large: subtracted first, they keep their precision.
            const double frame = (message.seconds - end) * rate + frames;
            const auto at =
                static_cast<std::uint32_t>(std::llround(std::clamp(frame, 0.0, double(frames))));
            midi_.accept(port, at, message.bytes.data(), message.size);
        }
    }
}

double winMidiSeconds(std::uint32_t milliseconds, double anchor, double now) SUPPLE_RT {
    constexpr double wrap = 4294967.296;
    const double elapsed = static_cast<double>(milliseconds) * .001;
    const double epochs = std::max(0.0, std::round((now - anchor - elapsed) / wrap));
    return anchor + elapsed + epochs * wrap;
}

#if !defined(__APPLE__) && !defined(_WIN32)
std::unique_ptr<MidiSource> nativeMidiSource() { return {}; }
#endif

}  // namespace supple::engine::detail
