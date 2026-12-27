// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A host for a built VST3, as little of one as the tests here need: the
// interfaces that a plug-in asks a host for, a module and an instance of its
// audio effect. Linux only: it opens the module with dlopen.
#pragma once

#include <dlfcn.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/ivstevents.h>
#include <pluginterfaces/vst/ivsthostapplication.h>
#include <pluginterfaces/vst/ivstmidicontrollers.h>
#include <pluginterfaces/vst/ivstparameterchanges.h>

namespace vst3_host {

using namespace Steinberg;

// --- the host side of VST3's interfaces ---------------------------------------------------

#define SUPPLE_UNKNOWN(Interface)                                                         \
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {              \
        if (FUnknownPrivate::iidEqual(iid, Interface::iid) ||                             \
            FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {                              \
            *obj = this;                                                                  \
            return kResultOk;                                                             \
        }                                                                                 \
        *obj = nullptr;                                                                   \
        return kNoInterface;                                                              \
    }                                                                                     \
    uint32 PLUGIN_API addRef() override { return 1; }                                     \
    uint32 PLUGIN_API release() override { return 1; }

struct HostApplication final : Vst::IHostApplication {
    SUPPLE_UNKNOWN(Vst::IHostApplication)
    tresult PLUGIN_API getName(Vst::String128 name) override {
        const char* n = "vst3-tests";
        for (int i = 0; i < 128; ++i) {
            name[i] = static_cast<Vst::TChar>(n[i]);
            if (!n[i]) break;
        }
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(TUID, TUID, void** obj) override {
        *obj = nullptr;
        return kNotImplemented;
    }
};

// The plugin adds to these from inside its process call, where nothing may
// allocate (the rtsan preset checks): room is made beforehand.
struct EventList final : Vst::IEventList {
    SUPPLE_UNKNOWN(Vst::IEventList)
    std::vector<Vst::Event> events;
    EventList() { events.reserve(1024); }
    int32 PLUGIN_API getEventCount() override { return static_cast<int32>(events.size()); }
    tresult PLUGIN_API getEvent(int32 index, Vst::Event& e) override {
        if (index < 0 || index >= getEventCount()) return kResultFalse;
        e = events[static_cast<size_t>(index)];
        return kResultOk;
    }
    tresult PLUGIN_API addEvent(Vst::Event& e) override {
        if (events.size() == events.capacity()) return kResultFalse;
        events.push_back(e);
        return kResultOk;
    }
};

struct ValueQueue final : Vst::IParamValueQueue {
    SUPPLE_UNKNOWN(Vst::IParamValueQueue)
    Vst::ParamID id = 0;
    std::vector<std::pair<int32, Vst::ParamValue>> points;
    ValueQueue() { points.reserve(64); }
    Vst::ParamID PLUGIN_API getParameterId() override { return id; }
    int32 PLUGIN_API getPointCount() override { return static_cast<int32>(points.size()); }
    tresult PLUGIN_API getPoint(int32 index, int32& offset, Vst::ParamValue& value) override {
        if (index < 0 || index >= getPointCount()) return kResultFalse;
        offset = points[static_cast<size_t>(index)].first;
        value = points[static_cast<size_t>(index)].second;
        return kResultOk;
    }
    tresult PLUGIN_API addPoint(int32 offset, Vst::ParamValue value, int32& index) override {
        if (points.size() == points.capacity()) return kResultFalse;
        index = getPointCount();
        points.push_back({offset, value});
        return kResultOk;
    }
};

// Every queue exists beforehand: the plugin adds output parameter changes
// from inside its process call.
struct ParameterChanges final : Vst::IParameterChanges {
    SUPPLE_UNKNOWN(Vst::IParameterChanges)
    std::vector<ValueQueue> queues = std::vector<ValueQueue>(64);
    size_t used = 0;
    int32 PLUGIN_API getParameterCount() override { return static_cast<int32>(used); }
    Vst::IParamValueQueue* PLUGIN_API getParameterData(int32 index) override {
        return index >= 0 && index < getParameterCount() ? &queues[static_cast<size_t>(index)] : nullptr;
    }
    Vst::IParamValueQueue* PLUGIN_API addParameterData(const Vst::ParamID& id, int32& index) override {
        for (size_t k = 0; k < used; ++k)
            if (queues[k].id == id) {
                index = static_cast<int32>(k);
                return &queues[k];
            }
        if (used == queues.size()) return nullptr;
        index = static_cast<int32>(used);
        queues[used].id = id;
        return &queues[used++];
    }
};

// What the plug-in asks of its host, counted. Its idle thread asks as well.
struct ComponentHandler final : Vst::IComponentHandler {
    SUPPLE_UNKNOWN(Vst::IComponentHandler)
    // Calls of restartComponent() that make a host deactivate and reactivate
    // the plug-in, and those of them that say no more than kLatencyChanged.
    std::atomic<int> restarts{0}, latencies{0};
    tresult PLUGIN_API beginEdit(Vst::ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(Vst::ParamID, Vst::ParamValue) override { return kResultOk; }
    tresult PLUGIN_API endEdit(Vst::ParamID) override { return kResultOk; }
    tresult PLUGIN_API restartComponent(int32 flags) override {
        if (flags & (Vst::kLatencyChanged | Vst::kIoChanged | Vst::kReloadComponent)) ++restarts;
        if (flags == Vst::kLatencyChanged) ++latencies;
        return kResultOk;
    }
};

#undef SUPPLE_UNKNOWN

// --- a module, and what it makes ------------------------------------------------------------

struct Vst3Module {
    void* handle = nullptr;
    IPluginFactory* factory = nullptr;
    bool (*exitModule)() = nullptr;
    TUID cid{};

    explicit Vst3Module(const char* path) {
        handle = dlopen(path, RTLD_LAZY | RTLD_LOCAL);
        if (!handle) {
            std::printf("  dlopen: %s\n", dlerror());
            return;
        }
        auto entry = reinterpret_cast<bool (*)(void*)>(dlsym(handle, "ModuleEntry"));
        exitModule = reinterpret_cast<bool (*)()>(dlsym(handle, "ModuleExit"));
        auto get = reinterpret_cast<IPluginFactory* (*)()>(dlsym(handle, "GetPluginFactory"));
        if (!entry || !exitModule || !get || !entry(handle)) return;
        factory = get();
        for (int32 i = 0; factory && i < factory->countClasses(); ++i) {
            PClassInfo c{};
            if (factory->getClassInfo(i, &c) == kResultOk && !std::strcmp(c.category, kVstAudioEffectClass)) {
                std::memcpy(cid, c.cid, sizeof(TUID));
                return;
            }
        }
        factory = nullptr;
    }
    ~Vst3Module() {
        if (factory) factory->release();
        if (exitModule) exitModule();
        if (handle) dlclose(handle);
    }
};

struct Vst3Instance {
    HostApplication host;
    Vst::IComponent* component = nullptr;
    Vst::IAudioProcessor* processor = nullptr;
    Vst::IEditController* controller = nullptr;
    Vst::IMidiMapping* midi = nullptr;

    explicit Vst3Instance(Vst3Module& m) {
        if (!m.factory || m.factory->createInstance(m.cid, Vst::IComponent::iid, reinterpret_cast<void**>(&component)) != kResultOk)
            return;
        if (component->initialize(&host) != kResultOk) return;
        component->queryInterface(Vst::IAudioProcessor::iid, reinterpret_cast<void**>(&processor));
        component->queryInterface(Vst::IEditController::iid, reinterpret_cast<void**>(&controller));
        component->queryInterface(Vst::IMidiMapping::iid, reinterpret_cast<void**>(&midi));
    }
    ~Vst3Instance() {
        if (midi) midi->release();
        if (controller) controller->release();
        if (processor) processor->release();
        if (component) {
            component->terminate();
            component->release();
        }
    }
    int32 buses(Vst::MediaType type, Vst::BusDirection dir) { return component->getBusCount(type, dir); }
    Vst::BusInfo bus(Vst::MediaType type, Vst::BusDirection dir, int32 index) {
        Vst::BusInfo b{};
        component->getBusInfo(type, dir, index, b);
        return b;
    }
    // Every audio bus in one arrangement.
    tresult arrange(Vst::SpeakerArrangement a) {
        std::vector<Vst::SpeakerArrangement> ins(static_cast<size_t>(buses(Vst::kAudio, Vst::kInput)), a),
            outs(static_cast<size_t>(buses(Vst::kAudio, Vst::kOutput)), a);
        return processor->setBusArrangements(ins.data(), static_cast<int32>(ins.size()), outs.data(),
                                             static_cast<int32>(outs.size()));
    }
};

}  // namespace vst3_host
