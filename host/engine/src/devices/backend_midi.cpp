// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/backend_midi.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <utility>

#include "midi/midi_message.h"
#include "playback/time_sort.h"
#include "supple/base/ascii.h"

namespace supple::engine {

std::uint64_t midiPortMask(const std::vector<std::string>& ports, std::string_view device) {
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < ports.size() && i < 64; ++i)
        if (device == "*" || ascii::containsIgnoreCase(ports[i], device))
            mask |= std::uint64_t{1} << i;
    return mask;
}

namespace {

// The messages of a period, given out block by block with frames from the block's start.
template <class Event, std::size_t Capacity>
class PeriodInput {
  public:
    void clear() SUPPLE_RT { count_ = next_ = blockCount_ = 0; }
    bool push(const Event& event) SUPPLE_RT {
        if (count_ == Capacity) return false;
        period_[count_++] = event;
        return true;
    }
    // Before the first block, whose storage the sort uses.
    void sort() SUPPLE_RT {
        detail::stableFrameSort(std::span<Event>(period_.data(), count_), std::span<Event>(block_));
    }
    void block(std::uint32_t offset, std::uint32_t frames) SUPPLE_RT {
        blockCount_ = 0;
        const std::uint64_t end = std::uint64_t(offset) + frames;
        while (next_ < count_ && period_[next_].frame < end) {
            Event event = period_[next_++];
            event.frame = event.frame > offset ? event.frame - offset : 0;
            block_[blockCount_++] = event;
        }
    }
    std::span<const Event> current() const SUPPLE_RT { return {block_.data(), blockCount_}; }

  private:
    std::array<Event, Capacity> period_{}, block_{};
    std::size_t count_ = 0, next_ = 0, blockCount_ = 0;
};

}  // namespace

struct BackendMidi::Period {
    std::atomic<std::size_t> openInputs{0}, openOutputs{0};
    std::atomic<std::uint64_t> inputDropped{0}, outputDropped{0};
    std::array<std::atomic<std::uint64_t>, kMaxPorts> portDropped{};
    std::atomic<std::uint32_t> gone{0};  // ports, a bit each

    // The audio thread's.
    std::uint32_t frames = 0, blockGone = 0;
    bool sorted = false;
    PeriodInput<MidiInputEvent, kMaxMidiInputEvents> input;
    PeriodInput<SyncMidiEvent, kMaxSyncMidiEvents> sync;
    std::array<MidiOutputEvent, kMaxMidiOutputEvents> written{}, scratch{};
    std::size_t writtenCount = 0, outputs = 0;
    std::uint32_t blockOffset = 0, blockFrames = 0;
};

BackendMidi::BackendMidi() : period_(std::make_unique<Period>()) {}
BackendMidi::~BackendMidi() = default;

std::uint64_t BackendMidi::inputDropped() const {
    return period_->inputDropped.load(std::memory_order_relaxed);
}
std::uint64_t BackendMidi::outputDropped() const {
    return period_->outputDropped.load(std::memory_order_relaxed);
}
std::uint64_t BackendMidi::outputDropped(std::size_t port) const {
    return port < kMaxPorts ? period_->portDropped[port].load(std::memory_order_relaxed) : 0;
}

void BackendMidi::open() {
    close();
    period_->inputDropped.store(0, std::memory_order_relaxed);
    period_->outputDropped.store(0, std::memory_order_relaxed);
    for (auto& dropped : period_->portDropped) dropped.store(0, std::memory_order_relaxed);
}

void BackendMidi::publish(MidiPorts inputs, MidiPorts outputs) {
    period_->gone.store(0, std::memory_order_relaxed);
    inputs_ = std::move(inputs);
    outputs_ = std::move(outputs);
    period_->openInputs.store(std::min(inputs_.names.size(), kMaxPorts), std::memory_order_release);
    period_->openOutputs.store(std::min(outputs_.names.size(), kMaxPorts),
                               std::memory_order_release);
}

void BackendMidi::close() { publish({}, {}); }

BackendMidi::Open BackendMidi::begin(std::uint32_t frames) SUPPLE_RT {
    Period& p = *period_;
    p.frames = frames;
    p.sorted = false;
    p.input.clear();
    p.sync.clear();
    p.writtenCount = 0;
    p.blockGone = 0;
    p.outputs = p.openOutputs.load(std::memory_order_acquire);
    p.blockFrames = 0;
    return {p.openInputs.load(std::memory_order_acquire), p.outputs};
}

void BackendMidi::accept(std::size_t port, std::uint32_t frame, const std::uint8_t* bytes,
                         std::size_t size) SUPPLE_RT {
    Period& p = *period_;
    const auto place = [&](auto& event) SUPPLE_RT {
        event.frame = std::min(frame, p.frames - 1);
        event.port = static_cast<std::uint16_t>(port);
        event.size = static_cast<std::uint8_t>(size);
        std::copy_n(bytes, size, std::begin(event.bytes));
    };
    bool taken = false;
    switch (detail::midiInputKind(bytes, size)) {
        case detail::MidiInputKind::Channel:
            if (p.frames) {
                MidiInputEvent event;
                place(event);
                taken = p.input.push(event);
            }
            break;
        case detail::MidiInputKind::Sync:
            if (p.frames) {
                SyncMidiEvent event;
                place(event);
                taken = p.sync.push(event);
            }
            break;
        case detail::MidiInputKind::Unused:
            return;
        case detail::MidiInputKind::Malformed:
            break;
    }
    if (!taken) lostInput();
}

void BackendMidi::block(std::uint32_t offset, std::uint32_t frames) SUPPLE_RT {
    Period& p = *period_;
    if (!std::exchange(p.sorted, true)) {
        p.input.sort();
        p.sync.sort();
    }
    p.input.block(offset, frames);
    p.sync.block(offset, frames);
    if (std::uint64_t(offset) + frames >= p.frames)
        p.blockGone = p.gone.exchange(0, std::memory_order_acquire);
    p.blockOffset = offset;
    p.blockFrames = frames;
}

std::span<const MidiOutputEvent> BackendMidi::end() SUPPLE_RT {
    Period& p = *period_;
    p.input.clear();
    p.sync.clear();
    p.blockFrames = 0;  // a write outside the callback is refused
    const std::span<MidiOutputEvent> written(p.written.data(), p.writtenCount);
    detail::stableFrameSort(written, std::span<MidiOutputEvent>(p.scratch));
    return written;
}

std::span<const MidiInputEvent> BackendMidi::input() const SUPPLE_RT {
    return period_->input.current();
}
std::span<const SyncMidiEvent> BackendMidi::sync() const SUPPLE_RT {
    return period_->sync.current();
}

std::uint32_t BackendMidi::inputsGone() const SUPPLE_RT { return period_->blockGone; }

bool BackendMidi::write(const MidiOutputEvent& event) SUPPLE_RT {
    Period& p = *period_;
    if (event.port >= p.outputs || event.frame >= p.blockFrames ||
        p.writtenCount == p.written.size() || !detail::validMidiOutput(event)) {
        p.outputDropped.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    MidiOutputEvent& written = p.written[p.writtenCount++];
    written = event;
    written.frame += p.blockOffset;
    return true;
}

bool BackendMidi::roomToWrite() const SUPPLE_RT {
    return period_->writtenCount < kMaxMidiOutputEvents - kMidiReleaseReserve;
}

void BackendMidi::lostInput() SUPPLE_RT {
    period_->inputDropped.fetch_add(1, std::memory_order_relaxed);
}
void BackendMidi::inputGone(std::size_t port) SUPPLE_RT {
    if (port < kMaxPorts) period_->gone.fetch_or(1u << port, std::memory_order_release);
}
void BackendMidi::lostOutput(std::size_t port) SUPPLE_RT {
    period_->outputDropped.fetch_add(1, std::memory_order_relaxed);
    if (port < kMaxPorts) period_->portDropped[port].fetch_add(1, std::memory_order_relaxed);
}

}  // namespace supple::engine
