// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/midi_output.h"
#include <algorithm>
#include <cmath>
#include "midi/resting_controllers.h"
#include "supple/base/sleep.h"
#include "supple/base/thread.h"
#include "supple/diagctx/table.h"
namespace supple::engine::detail {

bool endsNotes(const MidiOutputEvent& e) SUPPLE_RT {
    const auto status = e.bytes[0] & 0xf0;
    return e.size == 3 &&
           (status == 0x80 || (status == 0x90 && !e.bytes[2]) ||
            (status == 0xb0 && (e.bytes[1] == 64 || e.bytes[1] == 123) && !e.bytes[2]));
}

bool closingMessage(const MidiOutputEvent& e) SUPPLE_RT {
    if (!e.size) return false;
    return endsNotes(e) || RestingControllers::rests(e.bytes) ||
           (e.size == 1 && e.bytes[0] == 0xfc);
}

void MidiSink::waitUntil(double seconds) {
    const double delay = std::clamp(seconds - now(), 0.0, .001);
    if (delay > 0) sleepFor(std::chrono::duration<double>(delay));
}

Status MidiOutputSender::start() {
    if (thread_.joinable())
        return Error("backend.midi", "MIDI sender is already running", "/midi_outputs",
                     "stop before restarting the sender");
    lastDue_.fill(0);
    lastSent_ = 0;
    quit_.store(false);
    try {
        thread_ = std::thread([this] {
            nameThread("midi-output");
            (void)diagctx::registerThread(diagctx::ThreadRole::MidiOutput);
            sink_.prepareThread();
            while (!quit_.load(std::memory_order_acquire)) sink_.waitUntil(dispatch());
            sink_.releaseThread();
        });
    } catch (const std::system_error& error) {
        return Error("backend.midi", error.what(), "/midi_outputs",
                     "reduce the thread count and restart the engine");
    }
    return okStatus();
}

void MidiOutputSender::stop() {
    quit_.store(true, std::memory_order_release);
    if (thread_.joinable()) thread_.join();
    TimedMidiOutput message;
    for (std::size_t port = 0; port < queues_.size(); ++port)
        while (queues_[port].pop(message)) {
            if (!closingMessage(message.event)) {
                midi_.lostOutput(port);
                continue;
            }
            message.seconds = sink_.now();
            if (sink_.timestamped()) message.seconds = std::max(message.seconds, lastDue_[port]);
            if (sink_.send(message))
                lastSent_ = std::max(lastSent_, message.seconds);
            else
                midi_.lostOutput(port);
        }
    if (!sink_.timestamped()) return;
    const double now = sink_.now();
    const double deadline = now + std::clamp(lastSent_ - now, 0.0, kMidiOutputCloseWaitSeconds);
    // By our own clock too: the sink's can stand still.
    const auto limit = std::chrono::steady_clock::now() +
                       std::chrono::duration<double>(kMidiOutputCloseWaitSeconds);
    while (sink_.now() < deadline && std::chrono::steady_clock::now() < limit)
        sink_.waitUntil(deadline);
}

bool MidiOutputSender::push(const TimedMidiOutput& message) SUPPLE_RT {
    const std::size_t port = message.event.port;
    if (port >= queues_.size() || !std::isfinite(message.seconds)) {
        midi_.lostOutput(port);
        return false;
    }
    TimedMidiOutput queued = message;
    if (queued.closing) {
        queued.seconds = sink_.now();
        if (sink_.timestamped()) queued.seconds = std::max(queued.seconds, lastDue_[port]);
    } else {
        // Device clocks jitter, so a message can be due before its predecessor: it goes out with
        // it, keeping the port's order.
        queued.seconds = std::max(queued.seconds, lastDue_[port]);
    }
    if (!queues_[port].push(queued)) {
        midi_.lostOutput(port);
        return false;
    }
    if (!queued.closing) lastDue_[port] = queued.seconds;
    return true;
}

double MidiOutputSender::dispatch() {
    // At most what the queues hold, the earliest of their heads first; ports in order at a tie.
    for (std::size_t n = 0; n < kMidiOutputQueueSize * BackendMidi::kMaxPorts; ++n) {
        if (quit_.load(std::memory_order_acquire)) return sink_.now();
        TimedMidiOutput next, candidate;
        std::size_t port = queues_.size();
        for (std::size_t p = 0; p < queues_.size(); ++p)
            if (queues_[p].peek(candidate) &&
                (port == queues_.size() || candidate.seconds < next.seconds)) {
                port = p;
                next = candidate;
            }
        if (port == queues_.size()) return sink_.now() + .001;
        if (!sink_.timestamped() && !next.closing && next.seconds > sink_.now())
            return next.seconds;
        if (next.closing) next.seconds = std::max(next.seconds, sink_.now());
        if (sink_.send(next))
            lastSent_ = std::max(lastSent_, next.seconds);
        else
            midi_.lostOutput(port);
        queues_[port].consume();
    }
    return sink_.now();
}

#if !defined(__APPLE__) && !defined(_WIN32)
std::unique_ptr<MidiSink> nativeMidiSink(MidiSource*) { return {}; }
#endif
}  // namespace supple::engine::detail
