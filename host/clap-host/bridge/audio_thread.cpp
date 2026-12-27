// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "audio_thread.h"

#include <algorithm>
#include <chrono>
#include <span>

#include "../src/bridge_notifications.h"
#include "audio_class.h"
#include "supple/base/rt.h"
#include "supple/base/thread.h"
#include "supple/diagctx/table.h"
#include "supple/dsp/dsp.h"

namespace supple::host::bridge {

namespace {

// The steady clock, as the host reads it: one clock for both processes.
std::int64_t steadyNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// The class the thread runs in, changed when a command asks for another one, before it runs.
class CurrentClass {
  public:
    void take(const Header& h, double rate, std::uint32_t frames) {
        if (h.audioClass != 1 && h.audioClass != 2) return;
        // The live class's period is the device's: a change of it is a change of class.
        const AudioClass want{h.audioClass, policyFrom(h.audioPolicy, h.audioPriority),
                              policyFrom(h.livePolicy, h.livePriority),
                              h.audioClass == 2 ? h.livePeriodNs : 0};
        if (want == taken_) return;
        // A refusal leaves the thread as it was, and the answer says so.
        refused_ = !takeAudioClass(want, rate, frames);
        taken_ = want;
        applied_ = appliedClass();
    }
    void report(Header& h) const {
        h.classRefused = refused_ ? 1 : 0;
        h.appliedPolicy = static_cast<std::uint32_t>(applied_.kind);
        h.appliedPriority = static_cast<std::uint32_t>(std::max(applied_.priority, 0));
    }

  private:
    AudioClass taken_;
    bool refused_ = false;
    ThreadPolicy applied_{ThreadPolicy::Kind::Normal, 0};  // as the main thread made it
};

// How often the thread has changed CPU.
class CpuWatch {
  public:
    void look(Header& h) {
        const std::int32_t cpu = currentCpu();
        if (cpu >= 0 && last_ >= 0 && cpu != last_) ++migrations_;
        if (cpu >= 0) last_ = cpu;
        h.cpu = cpu;
        h.migrations = migrations_;
    }

  private:
    std::int32_t last_ = -1;
    std::uint32_t migrations_ = 0;
};

}  // namespace

Result<std::unique_ptr<AudioThread>> AudioThread::open(const msg::Activate& how, Resource memory) {
    std::unique_ptr<AudioThread> self(new AudioThread);
#if defined(_WIN32)
    if (!self->signals_.adopt(static_cast<Resource>(how.requestEvent),
                              static_cast<Resource>(how.doneEvent)))
        return Error("bridge.activate", "invalid shared audio signal handles", "/events",
                     "send a distinct request/done auto-reset event pair");
#endif
    if (memory == noResource)
        return Error("bridge.activate", "no shared memory", "/fd",
                     "send the shared memory with the request");
    if (how.memorySize < sizeof(Header))
        return Error("bridge.activate", "the shared memory has no room for its header",
                     "/memorySize", "size it with the layout the ports need");
    self->size_ = how.memorySize;
    self->map_ = mapMemory(memory, self->size_);
    if (!self->map_)
        return Error("bridge.activate", "could not map the shared memory", "/fd",
                     "send shared memory of at least the size named");
    self->header_ = static_cast<Header*>(self->map_);
    const Header& h = *self->header_;
    self->layout_ =
        Layout(h.maxFrames, h.inChannels, h.outChannels, h.keyChannels, h.auxOutChannels);
    const Layout& layout = self->layout_;
    if (h.magic != kMagic || h.version != kVersion || layout.size > self->size_ ||
        layout.maxFrames != how.maxFrames || how.maxFrames == 0 ||
        layout.inChannels > kMaxChannels || layout.outChannels > kMaxChannels ||
        layout.keyChannels > kMaxChannels || layout.auxOutChannels > kMaxAuxChannels)
        return Error("bridge.activate", "shared memory layout mismatch", "/fd",
                     "write the header of this protocol version before sending it");
    self->rate_ = how.sampleRate;
    return self;
}

AudioThread::~AudioThread() {
    stop();
    unmapMemory(map_, size_);
}

void AudioThread::start(Instance& instance, std::mutex& lifecycle, MainThreadWake& wake) {
    const std::uint32_t served = header_->request.load(std::memory_order_acquire);
    // Numbered from 1 in the order they are made, for the crash report, whose field wraps.
    static std::atomic<std::uint32_t> made{0};
    const auto number =
        static_cast<std::uint16_t>(1 + made.fetch_add(1, std::memory_order_relaxed) % 65535);
    thread_ = std::thread([this, served, number, &instance, &lifecycle, &wake] {
        nameThread("audio-bridge");
        // Before the first block, so that a crash report names this thread.
        (void)diagctx::registerThread(diagctx::ThreadRole::BridgeAudio, number);
        rt::prefaultStack();
        serve(served, instance, lifecycle, wake);
    });
}

void AudioThread::stop() {
    if (!thread_.joinable()) return;
    requestAudioQuit(quit_, header_->request, signals_);
    thread_.join();
}

void AudioThread::serve(std::uint32_t last, Instance& instance, std::mutex& lifecycle,
                        MainThreadWake& wake) {
    CurrentClass audioClass;
    CpuWatch cpu;
    while (!quit_.load()) {
        const std::uint32_t request = header_->request.load(std::memory_order_acquire);
        if (request == last) {
#if defined(__linux__)
            futexWait(header_->request, last, -1);
#else
            signals_.wait(header_->request, last, -1);
#endif
            continue;
        }
        if (quit_.load(std::memory_order_acquire)) break;
        last = request;
        header_->seenNs = steadyNs();
        cpu.look(*header_);
        const auto command = static_cast<Cmd>(header_->cmd);
        audioClass.take(*header_, rate_,
                        command == Cmd::Process ? header_->frames : layout_.maxFrames);
        bool ok = true, mainHasWork = true;
        if (command == Cmd::Process) {
            mainHasWork = instance.needsAudioFlush();
            ok = process(instance);
        } else {
            const std::lock_guard lock(lifecycle);
            switch (command) {
                case Cmd::StartProcessing:
                    ok = instance.startProcessing();
                    break;
                case Cmd::StopProcessing:
                    instance.stopProcessing();
                    break;
                case Cmd::Reset:
                    instance.reset();
                    break;
                case Cmd::Flush:
                    instance.flushParams();
                    break;
                case Cmd::Quit:
                    quit_ = true;
                    break;
                case Cmd::Process:
                    break;
            }
        }
        header_->result = ok ? 1 : 0;
        header_->processing = instance.processing() ? 1 : 0;
        audioClass.report(*header_);
        header_->finishedNs = steadyNs();
        header_->done.store(request, std::memory_order_release);
#if defined(__linux__)
        futexWake(header_->done);
#else
        signals_.wake(header_->done, true);
#endif
        if (mainHasWork) wake.notify();
    }
}

bool AudioThread::process(Instance& instance) {
    auto* base = static_cast<std::uint8_t*>(map_);
    const auto channels = [&](auto** list, std::size_t offset, std::uint32_t count) {
        auto* first = reinterpret_cast<float*>(base + offset);
        for (std::uint32_t c = 0; c < count; ++c)
            list[c] = first + static_cast<std::size_t>(c) * layout_.maxFrames;
    };
    const float* in[kMaxChannels];
    const float* key[kMaxChannels];
    float* out[kMaxChannels];
    float* aux[kMaxAuxChannels];
    channels(in, layout_.inAudio, layout_.inChannels);
    channels(key, layout_.keyAudio, layout_.keyChannels);
    channels(out, layout_.outAudio, layout_.outChannels);
    channels(aux, layout_.auxOutAudio, layout_.auxOutChannels);

    ProcessBlock block;
    block.inputs = layout_.inChannels ? in : nullptr;
    block.inputChannels = layout_.inChannels;
    block.outputs = out;
    block.outputChannels = layout_.outChannels;
    if (layout_.auxOutChannels) {
        block.auxOutputs = aux;
        block.auxOutputChannels = layout_.auxOutChannels;
    }
    if (header_->hasKey && layout_.keyChannels) {
        block.sidechain = key;
        block.sidechainChannels = layout_.keyChannels;
    }
    block.frames = std::min(header_->frames, layout_.maxFrames);
    block.events = {reinterpret_cast<const Event*>(base + layout_.events),
                    std::min(header_->eventCount, kMaxEvents)};
    block.transport = header_->hasTransport ? &header_->transport : nullptr;
    block.steadyTime = header_->steadyTime;
    block.askRest = header_->askRest != 0;
    block.stirred = header_->stirred != 0;
    block.leftOut = header_->leftOut;
    // As much room as the host's sink has, so that the same events are kept, dropped and
    // counted as in one process.
    OutputEvents sink{std::span(reinterpret_cast<OutputEvent*>(base + layout_.outEvents),
                                std::min(header_->outEventCapacity, kMaxOutEvents))};
    const dsp::DenormalGuard denormals;  // as the engine's nodes have it (ADR-0012)
    const bool ok = instance.process(block, header_->outSink ? &sink : nullptr);
    header_->restsFor = instance.restsFor();
    header_->outEventCount = static_cast<std::uint32_t>(sink.count);
    header_->outEventsDropped = static_cast<std::uint32_t>(sink.dropped);
    header_->outEventsUnsupported = static_cast<std::uint32_t>(sink.unsupported);
    return ok;
}

}  // namespace supple::host::bridge
