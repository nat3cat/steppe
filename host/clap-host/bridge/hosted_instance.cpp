// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "hosted_instance.h"

#include <algorithm>
#include <chrono>
#include <utility>

#include "../src/bridge_notifications.h"
#include "audio_class.h"
#include "supple/dsp/dsp.h"

namespace supple::host::bridge {

namespace {
// The steady clock, as the host reads it (one clock for both processes).
std::int64_t steadyNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}  // namespace

bool BridgeInstance::collect() {
    auto n = instance->takeNotifications();
    auto outputs = instance->takeIdleOutputs();
    auto gui = instance->takeEditorRequests();
#if defined(__APPLE__)
    if (floating) {
        if (floating->closed() || gui.closed) {
            const auto last = floating->frame();
            instance->closeEditor();
            floating.reset();
            reportedFrame.reset();
            gui = {};
            gui.closed = true;
            gui.frame = last;  // where the user left it
        } else {
            unsigned width = 0, height = 0;
            if (floating->takeResize(width, height)) {
                if (auto size = instance->resizeEditor(width, height)) {
                    floatingSize = *size;
                    floating->resize(size->width, size->height, size->resizable);
                }
            }
            if (gui.resize) {
                floatingSize.width = gui.width;
                floatingSize.height = gui.height;
                floating->resize(gui.width, gui.height, floatingSize.resizable);
            }
            if (gui.show) floating->show();
            if (gui.hide) floating->hide();
            // Geometry belongs to the child window, not a DAW placeholder.
            gui.resize = gui.show = gui.hide = false;
            // The DAW remembers where the window is: report moves and resizes.
            if (const auto now = floating->frame(); now != reportedFrame) {
                reportedFrame = now;
                gui.frame = now;
            }
        }
    }
#endif
    auto lines = instance->takeLog();
    const bool process = instance->takeProcessRequest();
    const auto newLatency = instance->latency(), newTail = instance->tail();
    const bool newReports = instance->reportsTail(), newRestart = instance->restartPending(),
               newFlush = instance->needsAudioFlush();
    const bool changed = hasNotifications(n) || !outputs.events.empty() || outputs.dropped ||
                         hasEditorRequests(gui) || !lines.empty() || process ||
                         newLatency != latency || newTail != tail || newReports != reportsTail ||
                         newRestart != restartPending || newFlush != needsFlush;
    if (!mergeNotifications(notes, n)) clearOverflow = true;
    mergeIdleOutputs(idle, outputs);
    mergeEditorRequests(editor, gui);
    for (auto& line : lines) log.add(std::move(line));
    processRequested |= process;
    latency = newLatency;
    tail = newTail;
    reportsTail = newReports;
    restartPending = newRestart;
    needsFlush = newFlush;
    return changed;
}

void BridgeInstance::audioLoop(std::uint32_t last) {
    auto* base = static_cast<std::uint8_t*>(map);
    auto* events = reinterpret_cast<const Event*>(base + layout.events);
    auto* outEvents = reinterpret_cast<OutputEvent*>(base + layout.outEvents);
    auto* inAudio = reinterpret_cast<float*>(base + layout.inAudio);
    auto* outAudio = reinterpret_cast<float*>(base + layout.outAudio);
    auto* keyAudio = reinterpret_cast<float*>(base + layout.keyAudio);
    auto* auxOutAudio = reinterpret_cast<float*>(base + layout.auxOutAudio);
    const float* in[kMaxChannels];
    const float* key[kMaxChannels];
    float* out[kMaxChannels];
    float* auxOut[kMaxAuxChannels];
    for (std::uint32_t c = 0; c < layout.auxOutChannels; ++c)
        auxOut[c] = auxOutAudio + static_cast<std::size_t>(c) * layout.maxFrames;
    for (std::uint32_t c = 0; c < layout.keyChannels; ++c)
        key[c] = keyAudio + static_cast<std::size_t>(c) * layout.maxFrames;
    for (std::uint32_t c = 0; c < layout.inChannels; ++c)
        in[c] = inAudio + static_cast<std::size_t>(c) * layout.maxFrames;
    for (std::uint32_t c = 0; c < layout.outChannels; ++c)
        out[c] = outAudio + static_cast<std::size_t>(c) * layout.maxFrames;
    // Created by the bridge's main thread: normal until told otherwise.
    AudioClass taken;
    bool refused = false;
    ThreadPolicy applied{ThreadPolicy::Kind::Normal, 0};
    std::int32_t lastCpu = -1;
    std::uint32_t migrations = 0;
    while (!quit.load()) {
        const std::uint32_t req = hdr->request.load(std::memory_order_acquire);
        if (req == last) {
#if defined(__linux__)
            futexWait(hdr->request, last, -1);
#else
            signals.wait(hdr->request, last, -1);
#endif
            continue;
        }
        if (quit.load(std::memory_order_acquire)) break;
        last = req;
        hdr->seenNs = steadyNs();
        const std::int32_t cpu = currentCpu();
        if (cpu >= 0 && lastCpu >= 0 && cpu != lastCpu) ++migrations;
        if (cpu >= 0) lastCpu = cpu;
        const auto command = static_cast<Cmd>(hdr->cmd);
        // The class the host asks for with this command, taken before it
        // runs, only when it changed (best effort: a refusal keeps the
        // thread as it was, and the answer says so).
        if (hdr->audioClass == 1 || hdr->audioClass == 2) {
            // The live class's period is the device's, not the
            // activation's capacity (render-ahead blocks are larger);
            // a change of it is a change of class.
            const AudioClass want{hdr->audioClass, policyFrom(hdr->audioPolicy, hdr->audioPriority),
                                  policyFrom(hdr->livePolicy, hdr->livePriority),
                                  hdr->audioClass == 2 ? hdr->livePeriodNs : 0};
            if (want != taken) {
                refused = !takeAudioClass(want, rate,
                                          command == Cmd::Process ? hdr->frames : layout.maxFrames);
                taken = want;
                applied = appliedClass();
            }
        }
        bool hadFlush = false;
        std::uint32_t result = 1;
        switch (command) {
            case Cmd::Process: {
                // Lifecycle state is stable between start and stop. Other
                // commands take lifecycle below and always wake main.
                hadFlush = instance->needsAudioFlush();
                ProcessBlock b;
                b.inputs = layout.inChannels ? in : nullptr;
                b.inputChannels = layout.inChannels;
                b.outputs = out;
                b.outputChannels = layout.outChannels;
                if (layout.auxOutChannels) {
                    b.auxOutputs = auxOut;
                    b.auxOutputChannels = layout.auxOutChannels;
                }
                if (hdr->hasKey && layout.keyChannels) {
                    b.sidechain = key;
                    b.sidechainChannels = layout.keyChannels;
                }
                b.frames = std::min(hdr->frames, layout.maxFrames);
                b.events = std::span<const Event>(events, std::min(hdr->eventCount, kMaxEvents));
                b.transport = hdr->hasTransport ? &hdr->transport : nullptr;
                b.steadyTime = hdr->steadyTime;
                // The host sink's room, so overflow happens where it would
                // in process: the same events kept, dropped and counted.
                OutputEvents sink{std::span<OutputEvent>(
                    outEvents, std::min(hdr->outEventCapacity, kMaxOutEvents))};
                {
                    // The engine's environment for every node (ADR-0025).
                    dsp::DenormalGuard denormals;
                    result = instance->process(b, hdr->outSink ? &sink : nullptr) ? 1 : 0;
                }
                hdr->outEventCount = static_cast<std::uint32_t>(sink.count);
                hdr->outEventsDropped = static_cast<std::uint32_t>(sink.dropped);
                hdr->outEventsUnsupported = static_cast<std::uint32_t>(sink.unsupported);
                break;
            }
            case Cmd::StartProcessing: {
                std::lock_guard lock(lifecycle);
                result = instance->startProcessing() ? 1 : 0;
                break;
            }
            case Cmd::StopProcessing: {
                std::lock_guard lock(lifecycle);
                instance->stopProcessing();
                break;
            }
            case Cmd::Reset: {
                std::lock_guard lock(lifecycle);
                instance->reset();
                break;
            }
            case Cmd::Flush: {
                std::lock_guard lock(lifecycle);
                instance->flushParams();
                break;
            }
            case Cmd::Quit:
                quit = true;
                break;
        }
        hdr->result = result;
        hdr->processing = instance->processing() ? 1 : 0;
        hdr->classRefused = refused ? 1 : 0;
        hdr->cpu = cpu;
        hdr->migrations = migrations;
        hdr->appliedPolicy = static_cast<std::uint32_t>(applied.kind);
        hdr->appliedPriority = static_cast<std::uint32_t>(std::max(applied.priority, 0));
        hdr->finishedNs = steadyNs();
        hdr->done.store(req, std::memory_order_release);
#if defined(__linux__)
        futexWake(hdr->done);
#else
        signals.wake(hdr->done, true);
#endif
        if (wake && (command != Cmd::Process || hadFlush)) wake->notify();
    }
}

void BridgeInstance::stopAudio() {
    if (!audio.joinable()) return;
    requestAudioQuit(quit, hdr->request, signals);
    audio.join();
    quit = false;
}

void BridgeInstance::unmap() {
    unmapMemory(map, mapSize);
    signals.clear();
    map = nullptr;
    hdr = nullptr;
}

}  // namespace supple::host::bridge
