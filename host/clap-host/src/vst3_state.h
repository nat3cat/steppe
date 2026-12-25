// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: what a VST3 plug-in is given (its handler, its editor's frame, the bounded queues
// of a block) and what its backend keeps.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "main_thread_wake.h"
#include "pending_edits.h"
#include "pluginterfaces/base/funknownimpl.h"
#include "pluginterfaces/base/smartpointer.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "signals.h"
#include "supple/base/spsc.h"
#include "unicode.h"
#include "vst3_backend.h"

namespace supple::host {
namespace vst = Steinberg::Vst;
using Steinberg::FUnknownPtr;
using Steinberg::IPtr;
using Steinberg::kInvalidArgument;
using Steinberg::kResultFalse;
using Steinberg::kResultOk;
using Steinberg::kResultTrue;

inline constexpr std::size_t kMaxEvents = 2048;
inline constexpr std::size_t kMaxParams = 256;
// The SDK's ParameterChanges grows vectors during addPoint. These bounded
// queues allocate when they are made, on the main thread while nothing processes.
class FixedQueue : public Steinberg::U::Implements<Steinberg::U::Directly<vst::IParamValueQueue>> {
  public:
    FixedQueue() { points.reserve(kMaxEvents); }
    void clear(vst::ParamID id) {
        id_ = id;
        points.clear();
    }
    vst::ParamID PLUGIN_API getParameterId() override { return id_; }
    Steinberg::int32 PLUGIN_API getPointCount() override {
        return static_cast<Steinberg::int32>(points.size());
    }
    Steinberg::tresult PLUGIN_API getPoint(Steinberg::int32 i, Steinberg::int32& offset,
                                           vst::ParamValue& value) override {
        if (i < 0 || static_cast<std::size_t>(i) >= points.size()) return Steinberg::kResultFalse;
        offset = points[i].first;
        value = points[i].second;
        return kResultOk;
    }
    Steinberg::tresult PLUGIN_API addPoint(Steinberg::int32 offset, vst::ParamValue value,
                                           Steinberg::int32& index) override {
        if (points.size() == points.capacity()) return Steinberg::kResultFalse;
        index = static_cast<Steinberg::int32>(points.size());
        points.emplace_back(offset, value);
        return kResultOk;
    }

  private:
    vst::ParamID id_ = vst::kNoParamId;
    std::vector<std::pair<Steinberg::int32, vst::ParamValue>> points;
};

class FixedChanges
    : public Steinberg::U::Implements<Steinberg::U::Directly<vst::IParameterChanges>> {
  public:
    // Has a queue for each of `count` parameters, or as many as it ever has. Main thread, while
    // nothing processes.
    void prepare(std::size_t count) {
        count = std::min(count, kMaxParams);
        queues_.reserve(count);
        while (queues_.size() < count) queues_.push_back(Steinberg::owned(new FixedQueue));
    }
    bool prepared(std::size_t count) const { return queues_.size() >= std::min(count, kMaxParams); }
    void clear() { used_ = 0; }
    Steinberg::int32 PLUGIN_API getParameterCount() override { return used_; }
    vst::IParamValueQueue* PLUGIN_API getParameterData(Steinberg::int32 i) override {
        return i >= 0 && i < used_ ? queues_[i].get() : nullptr;
    }
    vst::IParamValueQueue* PLUGIN_API addParameterData(const vst::ParamID& id,
                                                       Steinberg::int32& index) override {
        for (Steinberg::int32 i = 0; i < used_; ++i)
            if (queues_[i]->getParameterId() == id) {
                index = i;
                return queues_[i].get();
            }
        if (used_ == static_cast<Steinberg::int32>(queues_.size())) return nullptr;
        index = used_++;
        queues_[index]->clear(id);
        return queues_[index].get();
    }

  private:
    std::vector<IPtr<FixedQueue>> queues_;
    Steinberg::int32 used_ = 0;
};

class Handler : public Steinberg::U::Implements<
                    Steinberg::U::Directly<vst::IComponentHandler, vst::IComponentHandler2>> {
  public:
    // The instance's; null once it is gone, since the plug-in may keep this object longer.
    std::atomic<Signals*> signals{nullptr};
    void notifyMain() SUPPLE_RT {
        if (auto* s = signals.load(std::memory_order_acquire)) s->notifyMain();
    }
    std::atomic<Steinberg::int32> restart{0};
    std::atomic<bool> edited{false};
    // An edit from the plug-in's editor (main thread): forwarded to the processor, whose block
    // reports it with its gesture, so that it is recorded and holds a writing lane as a CLAP
    // plug-in's gesture does and is never taken for an echo of the host. A performEdit outside
    // beginEdit/endEdit is a gesture of its own.
    std::function<bool(vst::ParamID, vst::ParamValue, PendingEdits::Kind)> edit;
    std::vector<vst::ParamID> open;  // main thread: parameters inside beginEdit
    // The instance's processing flag and its process request (State's).
    const std::atomic<bool>* processing = nullptr;
    std::atomic<bool>* request = nullptr;
    // The instance goes: whatever the plug-in still calls here reaches nothing of it.
    void detach() {
        signals = nullptr;
        edit = nullptr;
        processing = nullptr;
        request = nullptr;
        open.clear();
    }
    // Who commits the state an editor edit made. A processing instance reports the edit as its
    // gesture, and that commit carries the state: it asks to process (so that a bypassed stage
    // runs), and nothing captures the state apart, because in the anticipative executor a
    // capture would overtake the rendered gesture and drop it. An instance that is not
    // processing reports nothing: its state is captured (`edited`).
    void editorEdit() {
        // The edit was pushed (edit()); stopProcessing stores the flag, then reads the queue. A
        // seq_cst fence on each side, between its store and its load, lets at least one see the
        // other's store: acquire and release alone allow both to miss.
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (processing && processing->load(std::memory_order_acquire))
            request->store(true, std::memory_order_release);
        else
            edited = true;
        notifyMain();
    }
    Steinberg::tresult PLUGIN_API beginEdit(vst::ParamID id) override {
        if (std::find(open.begin(), open.end(), id) != open.end()) return kResultOk;
        if (!edit || !edit(id, 0, PendingEdits::Begin)) return kResultFalse;
        open.push_back(id);
        return kResultOk;
    }
    Steinberg::tresult PLUGIN_API performEdit(vst::ParamID id, vst::ParamValue value) override {
        const bool inside = std::find(open.begin(), open.end(), id) != open.end();
        const bool accepted = edit && (inside || edit(id, 0, PendingEdits::Begin)) &&
                              edit(id, value, PendingEdits::Edited) &&
                              (inside || edit(id, 0, PendingEdits::End));
        editorEdit();
        return accepted ? kResultOk : kResultFalse;
    }
    Steinberg::tresult PLUGIN_API endEdit(vst::ParamID id) override {
        const auto it = std::find(open.begin(), open.end(), id);
        if (it == open.end()) return kResultOk;
        open.erase(it);
        const bool queued = edit && edit(id, 0, PendingEdits::End);
        editorEdit();
        return queued ? kResultOk : kResultFalse;
    }
    Steinberg::tresult PLUGIN_API restartComponent(Steinberg::int32 flags) override {
        restart.fetch_or(flags, std::memory_order_release);
        notifyMain();
        return kResultOk;
    }

    // IComponentHandler2
    Steinberg::tresult PLUGIN_API setDirty(Steinberg::TBool state) override {
        if (state) edited = true;
        notifyMain();
        return kResultOk;
    }
    Steinberg::tresult PLUGIN_API requestOpenEditor(Steinberg::FIDString) override {
        return Steinberg::kNotImplemented;
    }
    Steinberg::tresult PLUGIN_API startGroupEdit() override { return Steinberg::kNotImplemented; }
    Steinberg::tresult PLUGIN_API finishGroupEdit() override { return Steinberg::kNotImplemented; }
};

// The editor's frame and, on Linux, its run loop: file descriptors and timers
// the plug-in registers are serviced from the host's main thread (the UI loop
// polls the descriptors and calls onFd; timers run from service()).
#if defined(__linux__)
using PlugFrameInterfaces =
    Steinberg::U::Directly<Steinberg::IPlugFrame, Steinberg::Linux::IRunLoop>;
#define SUPPLE_RUNLOOP_OVERRIDE override
#else
using PlugFrameInterfaces = Steinberg::U::Directly<Steinberg::IPlugFrame>;
#define SUPPLE_RUNLOOP_OVERRIDE
#endif
class PlugFrame : public Steinberg::U::Implements<PlugFrameInterfaces> {
  public:
    struct Timer {
        Steinberg::Linux::ITimerHandler* handler;
        std::uint32_t periodMs;
        std::chrono::steady_clock::time_point next;
    };
    std::vector<std::pair<Steinberg::Linux::IEventHandler*, int>> handlers;
    std::vector<Timer> timers;
    std::atomic<Signals*> signals{nullptr};  // as in Handler
    void notifyMain() {
        if (auto* s = signals.load(std::memory_order_acquire)) s->notifyMain();
    }
    std::atomic<bool> resize{false};
    std::atomic<std::uint64_t> size{0};

    Steinberg::tresult PLUGIN_API resizeView(Steinberg::IPlugView* view,
                                             Steinberg::ViewRect* r) override {
        if (!view || !r) return kInvalidArgument;
        size.store((std::uint64_t(std::max(0, r->getWidth())) << 32) |
                       static_cast<std::uint32_t>(std::max(0, r->getHeight())),
                   std::memory_order_release);
        resize = true;
        notifyMain();
        // The window follows on the UI loop's next pass; the view takes the
        // size now (the common host behaviour).
        return view->onSize(r);
    }
    Steinberg::tresult PLUGIN_API registerEventHandler(Steinberg::Linux::IEventHandler* h,
                                                       Steinberg::Linux::FileDescriptor fd)
        SUPPLE_RUNLOOP_OVERRIDE {
        if (!h) return kInvalidArgument;
        handlers.emplace_back(h, fd);
        notifyMain();
        return kResultOk;
    }
    Steinberg::tresult PLUGIN_API unregisterEventHandler(Steinberg::Linux::IEventHandler* h)
        SUPPLE_RUNLOOP_OVERRIDE {
        std::erase_if(handlers, [&](const auto& x) { return x.first == h; });
        notifyMain();
        return kResultOk;
    }
    Steinberg::tresult PLUGIN_API registerTimer(Steinberg::Linux::ITimerHandler* h,
                                                Steinberg::Linux::TimerInterval ms)
        SUPPLE_RUNLOOP_OVERRIDE {
        if (!h) return kInvalidArgument;
        const auto period = static_cast<std::uint32_t>(std::max<Steinberg::uint64>(ms, 1));
        timers.push_back(
            {h, period, std::chrono::steady_clock::now() + std::chrono::milliseconds(period)});
        notifyMain();
        return kResultOk;
    }
    Steinberg::tresult PLUGIN_API unregisterTimer(Steinberg::Linux::ITimerHandler* h)
        SUPPLE_RUNLOOP_OVERRIDE {
        std::erase_if(timers, [&](const Timer& t) { return t.handler == h; });
        notifyMain();
        return kResultOk;
    }
};

#undef SUPPLE_RUNLOOP_OVERRIDE

// The host context plugins get in initialize(): our name, and IMessage /
// IAttributeList creation for component-controller messages.
class HostContext : public vst::HostApplication {
  public:
    explicit HostContext(std::string name) : name_(std::move(name)) {}
    Steinberg::tresult PLUGIN_API getName(vst::String128 name) override {
        return unicode::toUtf16(name_, std::span(name, 128)) ? Steinberg::kResultTrue
                                                             : Steinberg::kInternalError;
    }

  private:
    std::string name_;
};

// The plug-in's output event list: the SDK list, counting the events it
// refused for want of room (OutputEvents::dropped).
class OutputEventList final : public vst::EventList {
  public:
    using vst::EventList::EventList;
    Steinberg::tresult PLUGIN_API addEvent(vst::Event& e) override {
        const auto result = vst::EventList::addEvent(e);
        if (result != kResultOk) ++refused;
        return result;
    }
    void reset() {
        clear();
        refused = 0;
    }
    std::uint32_t refused = 0;
};

struct Vst3Backend::State {
    std::shared_ptr<VST3::Hosting::Module> module;
    // Not reference counted (the SDK's HostApplication ignores addRef/release):
    // owned here and declared before the plug-in objects, so it outlives them.
    std::unique_ptr<HostContext> context;
    IPtr<vst::IComponent> component;
    FUnknownPtr<vst::IAudioProcessor> processor;
    IPtr<vst::IEditController> controller;
    IPtr<Handler> handler = Steinberg::owned(new Handler);
    IPtr<PlugFrame> frame = Steinberg::owned(new PlugFrame);
    IPtr<Steinberg::IPlugView> view;                                     // the open editor
    std::optional<bool> hasEditor;                                       // probed once
    FUnknownPtr<vst::IConnectionPoint> componentPoint, controllerPoint;  // when connected
    std::vector<ParamInfo> parameters;
    // Every audio bus gets buffers (the VST3 contract): the main buses carry
    // the track's audio, auxiliary ones (sidechains, extra outputs) silence
    // and scratch space, preallocated in activate().
    std::vector<std::uint32_t> inBusChannels, outBusChannels;
    std::vector<std::string> outBusNames;
    // The auxiliary output buses' channel pointers for one block (the block's
    // aux outputs, else scratch) and their scratch (ADR-0020).
    std::vector<float*> outAuxPointers, outAuxScratch;
    std::vector<vst::AudioBusBuffers> inBuses, outBuses;
    std::vector<std::vector<float>> auxStorage;
    std::vector<float*> auxPointers;
    std::vector<float**> silentIn;  // each auxiliary input bus's silent channels
    int keyBus = -1;                // the first auxiliary input bus (the key)
    bool keyActive = false;
    std::vector<float*> keyPointers;  // the block's key, padded with silence
    // Main bus 0's channel pointers for one block (the host's channels, then
    // silence/scratch), so the bus never reaches past the host's array.
    std::vector<float*> mainIn, mainOut;
    std::vector<float> padIn, padOut;
    // Notes delivered and not yet ended, per channel and key: a reset() ends
    // them at the next process() (a VST3 has no reset of its own).
    struct Note {
        std::int16_t channel = 0, key = 0;
        std::int32_t id = -1;
        std::uint32_t count = 0;
    };
    std::array<Note, kMaxEvents> sounding{};
    bool releaseAll = false;
    bool active = false;
    bool separateController = false;
    std::array<std::array<vst::ParamID, 130>, 16> midiParams{};
    double rate = 0;
    bool onlyRealtime = false;                      // it says it can't run faster
    Steinberg::int32 processMode = vst::kRealtime;  // of this activation, in every call
    FixedChanges inputChanges, outputChanges;
    vst::EventList inputEvents{static_cast<Steinberg::int32>(kMaxEvents)};
    OutputEventList outputEvents{static_cast<Steinberg::int32>(kMaxEvents)};
    PendingEdits changes;
    // This block's editor gestures and values (audio thread). A block takes from the queue only
    // while they can hold the next change's event and the ends that may follow; the rest waits
    // for the next block, which it asks for. A drag queued while not processing may be longer
    // than one block holds, and neither its moves nor its end may be lost.
    std::array<OutputEvent, 64> editorOutput{};
    std::size_t editorOutputs = 0;
    // The editor gestures begun and not yet ended (audio thread), and the requests to end them
    // all (main thread: a barrier dropped queued edits, the plug-in was deactivated, or an editor
    // edit found the queue full), so that an end that never comes leaves no gesture open.
    // A request is the queue's next sequence when it was made: the ends go out after every change
    // queued before it and before any queued after, as a queued end would. Handled before the
    // queue, a move still queued would come out after its gesture's end, and a Begin still queued
    // would never be ended. Each request keeps its own place, since edits may lie between two.
    // One with nothing queued since the last ends at the same place and is not repeated, so every
    // pending request but the last has a queued change after it: at most the queue's capacity
    // plus one are pending, and the ring cannot fill.
    std::array<vst::ParamID, 16> begun{};
    std::size_t begunCount = 0;
    SpscRing<std::uint64_t, 2048> endRequests;
    static_assert(decltype(endRequests)::kCapacity > PendingEdits::kCapacity + 1);
    std::uint64_t lastEndRequest = 0;  // main thread
    void endGestures() {
        if (lastEndRequest != 0 && changes.lastQueued() < lastEndRequest) return;
        lastEndRequest = changes.nextSequence();
        (void)endRequests.push(lastEndRequest);  // never full: see above
    }
    // Set while the processor processes (audio thread), and an editor edit's
    // request to process (main thread, taken by the audio thread).
    std::atomic<bool> processingNow{false}, editorRequest{false};
    std::atomic<std::uint32_t> dropped{0};
    std::atomic<bool> latencyChanged{false};
    std::uint32_t rescanFlags = 0;  // main thread: CLAP_PARAM_RESCAN_* to report
    void readParameters();
    // A queue for each parameter there is now: a plug-in may add some after it was made. Main
    // thread, while nothing processes.
    void prepareChanges() {
        for (auto* c : {&inputChanges, &outputChanges})
            c->prepare(std::max<std::size_t>(1, parameters.size()));
    }
};

}  // namespace supple::host
