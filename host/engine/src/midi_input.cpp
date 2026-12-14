// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi_input.h"
#include <algorithm>
#include <cmath>
namespace supple::engine::detail {
void MidiInputBuffer::push(std::size_t port, double seconds, std::uint32_t message) SUPPLE_RT {
    const auto status = static_cast<std::uint8_t>(message);
    const std::uint8_t bytes[3] = {status, static_cast<std::uint8_t>(message >> 8),
                                   static_cast<std::uint8_t>(message >> 16)};
    if (status == 0xF8 || status == 0xFA || status == 0xFB || status == 0xFC || status == 0xF1 ||
        status == 0xF2) {
        pushSync(port, seconds, bytes, syncMidiSize(bytes, 3));
        return;
    }
    // Match JACK's channel-message contract; system/SysEx and malformed messages are counted drops.
    const auto size = channelMidiSize(status);
    if (port >= kMidiInputPorts || !std::isfinite(seconds) || !validChannelMidi(bytes, size)) {
        drop();
        return;
    }
    TimedMidi event;
    event.seconds = seconds;
    event.size = size;
    std::copy_n(bytes, size, event.bytes);
    if (!queues_[port].push(event)) drop();
}
void MidiInputBuffer::pushSync(std::size_t port, double seconds, const std::uint8_t* bytes,
                               std::size_t size) SUPPLE_RT {
    TimedSync event;
    if (port >= kMidiInputPorts || !bytes || size == 0 || size > event.bytes.size() ||
        syncMidiSize(bytes, size) != size || !std::isfinite(seconds)) {
        drop();
        return;
    }
    event.seconds = seconds;
    event.size = static_cast<std::uint8_t>(size);
    std::copy_n(bytes, size, event.bytes.begin());
    if (!syncQueues_[port].push(event)) drop();
}
void MidiInputBuffer::discard(std::size_t port) {
    TimedMidi event;
    while (queues_[port].pop(event)) {
    }
    TimedSync sync;
    while (syncQueues_[port].pop(sync)) {
    }
}
void MidiInputBuffer::collectSync(double end, double rate, std::uint32_t frames) SUPPLE_RT {
    sync_.clear();
    for (std::size_t port = 0; port < names.size() && port < syncQueues_.size(); ++port) {
        const auto available = syncQueues_[port].size();
        for (std::size_t i = 0; i < available; ++i) {
            TimedSync input;
            if (!syncQueues_[port].pop(input)) break;
            if (!frames) {
                drop();
                continue;
            }
            const double frame = (input.seconds - end) * rate + frames;
            SyncMidiEvent event;
            event.frame = frame <= 0            ? 0
                          : frame >= frames - 1 ? frames - 1
                                                : static_cast<std::uint32_t>(std::llround(frame));
            event.port = static_cast<std::uint16_t>(port);
            event.size = input.size;
            event.bytes = input.bytes;
            if (!sync_.push(event)) drop();
        }
    }
    // Ports in order, arrival order within each: stable sort by frame keeps
    // port order and each port's sequence for equal frames.
    sync_.finalize();
}
std::span<const SyncMidiEvent> MidiInputBuffer::syncChunk(std::uint32_t offset,
                                                          std::uint32_t frames) SUPPLE_RT {
    return sync_.chunk(offset, frames);
}
void MidiInputBuffer::collect(double end, double rate, std::uint32_t frames) SUPPLE_RT {
    collectSync(end, rate, frames);
    midi_.clear();
    for (std::size_t port = 0; port < names.size() && port < queues_.size(); ++port) {
        const auto available = queues_[port].size();
        for (std::size_t i = 0; i < available; ++i) {
            TimedMidi input;
            if (!queues_[port].pop(input)) break;
            if (!frames) {
                drop();
                continue;
            }
            // Use relative arithmetic to preserve precision with large host times.
            const double frame = (input.seconds - end) * rate + frames;
            MidiInputEvent event;
            event.frame = frame <= 0            ? 0
                          : frame >= frames - 1 ? frames - 1
                                                : static_cast<std::uint32_t>(std::llround(frame));
            event.port = static_cast<std::uint16_t>(port);
            event.size = input.size;
            std::copy_n(input.bytes, input.size, event.bytes);
            if (!midi_.push(event)) drop();
        }
    }
    midi_.finalize();
}
std::span<const MidiInputEvent> MidiInputBuffer::chunk(std::uint32_t offset,
                                                       std::uint32_t frames) SUPPLE_RT {
    return midi_.chunk(offset, frames);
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
