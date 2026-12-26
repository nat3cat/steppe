// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "vst3_backend.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>

#include "editor_platform.h"
#include "main_thread_wake.h"
#include "pluginterfaces/vst/ivstunits.h"
#include "pluginterfaces/vst/vstpresetkeys.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include "preset_reading.h"
#include "public.sdk/source/vst/utility/memoryibstream.h"
#include "unicode.h"
#include "vst3_module.h"
#include "vst3_state.h"

namespace supple::host {
namespace {
std::uint32_t read32(std::span<const std::uint8_t> b, std::size_t at) {
    return std::uint32_t(b[at]) | (std::uint32_t(b[at + 1]) << 8) |
           (std::uint32_t(b[at + 2]) << 16) | (std::uint32_t(b[at + 3]) << 24);
}
}  // namespace

void Vst3Backend::State::readParameters() {
    parameters.clear();
    if (!controller) return;
    const auto count = controller->getParameterCount();
    for (Steinberg::int32 i = 0; i < count; ++i) {
        vst::ParameterInfo p{};
        if (controller->getParameterInfo(i, p) != kResultOk) continue;
        p.title[std::size(p.title) - 1] = 0;
        std::uint32_t flags = 0;
        if (p.stepCount > 0) flags |= CLAP_PARAM_IS_STEPPED;
        if (p.flags & vst::ParameterInfo::kCanAutomate) flags |= CLAP_PARAM_IS_AUTOMATABLE;
        if (p.flags & vst::ParameterInfo::kIsList) flags |= CLAP_PARAM_IS_ENUM;
        if (p.flags & vst::ParameterInfo::kIsReadOnly) flags |= CLAP_PARAM_IS_READONLY;
        if (p.flags & vst::ParameterInfo::kIsHidden) flags |= CLAP_PARAM_IS_HIDDEN;
        if (p.flags & vst::ParameterInfo::kIsBypass) flags |= CLAP_PARAM_IS_BYPASS;
        parameters.push_back(
            {p.id, unicode::toUtf8(p.title), "", controller->normalizedParamToPlain(p.id, 0),
             controller->normalizedParamToPlain(p.id, 1),
             controller->normalizedParamToPlain(p.id, p.defaultNormalizedValue), flags});
    }
}

Vst3Backend::Vst3Backend(Signals& signals, PluginLog& log)
    : Backend(signals, log), state_(std::make_unique<State>()) {
    state_->handler->signals = &signals;
    state_->frame->signals = &signals;
}
Vst3Backend::~Vst3Backend() {
    auto& s = *state_;
    if (s.componentPoint && s.controllerPoint) {
        s.componentPoint->disconnect(s.controllerPoint);
        s.controllerPoint->disconnect(s.componentPoint);
    }
    if (s.controller) {
        s.controller->setComponentHandler(nullptr);
        if (s.separateController) s.controller->terminate();
    }
    if (s.component) s.component->terminate();
    s.handler->detach();
    s.frame->signals = nullptr;
}

Result<std::unique_ptr<Vst3Backend>> Vst3Backend::create(const PluginInfo& info,
                                                         const HostIdentity& host, Signals& signals,
                                                         PluginLog& log) {
    auto module = moduleFor(info.path);
    if (!module) return Error("host.load", "cannot load VST3 module " + info.path.string());
    if (info.id.rfind("vst3:", 0) != 0 || info.id.size() != 37)
        return Error("host.create", "invalid VST3 class id " + info.id);
    auto id = VST3::UID::fromString(info.id.substr(5));
    if (!id) return Error("host.create", "invalid VST3 class id " + info.id);
    std::unique_ptr<Vst3Backend> self(new Vst3Backend(signals, log));
    auto& s = *self->state_;
    s.module = std::move(module);
    // From the module itself: a bridge is told no more of a plug-in than what names it.
    for (const auto& cls : s.module->getFactory().classInfos())
        if (cls.ID() == *id)
            s.onlyRealtime = std::ranges::count(cls.subCategories(),
                                                std::string(vst::PlugType::kOnlyRealTime)) > 0;
    s.context = std::make_unique<HostContext>(host.name);
    s.component = s.module->getFactory().createInstance<vst::IComponent>(*id);
    if (!s.component || s.component->initialize(s.context.get()) != kResultOk)
        return Error("host.create", "VST3 component could not initialize");
    s.processor = FUnknownPtr<vst::IAudioProcessor>(s.component);
    if (!s.processor) return Error("host.create", "VST3 class has no audio processor");
    Steinberg::TUID controllerId{};
    if (s.component->getControllerClassId(controllerId) == kResultOk)
        s.controller =
            s.module->getFactory().createInstance<vst::IEditController>(VST3::UID(controllerId));
    s.separateController = static_cast<bool>(s.controller);
    if (!s.controller) s.controller = FUnknownPtr<vst::IEditController>(s.component);
    if (s.separateController) {
        if (s.controller->initialize(s.context.get()) != kResultOk)
            return Error("host.create", "VST3 controller could not initialize");
        // The SDK's host sequence: connect the two halves, then give the
        // controller the component's state (its parameter values).
        s.componentPoint = FUnknownPtr<vst::IConnectionPoint>(s.component);
        s.controllerPoint = FUnknownPtr<vst::IConnectionPoint>(s.controller);
        if (s.componentPoint && s.controllerPoint) {
            s.componentPoint->connect(s.controllerPoint);
            s.controllerPoint->connect(s.componentPoint);
        } else {
            s.componentPoint = nullptr;
            s.controllerPoint = nullptr;
        }
        Steinberg::ResizableMemoryIBStream state;
        if (s.component->getState(&state) == kResultOk) {
            state.rewind();
            s.controller->setComponentState(&state);
        }
    }
    if (s.controller) s.controller->setComponentHandler(s.handler);
    // Editor edits reach the processor through the same queue as setParam().
    s.handler->processing = &s.processingNow;
    s.handler->request = &s.editorRequest;
    s.handler->edit = [state = &s](vst::ParamID param, vst::ParamValue normalized,
                                   PendingEdits::Kind kind) {
        const bool queued = state->changes.push(param, normalized, kind);
        if (!queued && kind != PendingEdits::Value) state->endGestures();
        return queued;
    };
    for (auto& channel : s.midiParams) channel.fill(vst::kNoParamId);
    if (s.controller) {
        FUnknownPtr<vst::IMidiMapping> mapping(s.controller);
        if (mapping) {
            for (Steinberg::int16 channel = 0; channel < 16; ++channel)
                for (Steinberg::int16 control = 0; control < 130; ++control) {
                    vst::ParamID target = vst::kNoParamId;
                    if (mapping->getMidiControllerAssignment(0, channel, control, target) ==
                        kResultOk)
                        s.midiParams[channel][control] = target;
                }
        }
    }
    for (auto [dir, channels] :
         {std::pair{vst::kInput, &s.inBusChannels}, std::pair{vst::kOutput, &s.outBusChannels}}) {
        const auto count = s.component->getBusCount(vst::kAudio, dir);
        if (count < 0 || count > 128)
            return Error("host.layout", "VST3 layout exceeds 128 audio buses");
        for (Steinberg::int32 b = 0; b < count; ++b) {
            vst::BusInfo bus{};
            const bool ok = s.component->getBusInfo(vst::kAudio, dir, b, bus) == kResultOk;
            bus.name[std::size(bus.name) - 1] = 0;
            if (ok && (bus.channelCount < 0 || bus.channelCount > 64))
                return Error("host.layout", "VST3 audio bus exceeds 64 channels");
            channels->push_back(ok ? static_cast<std::uint32_t>(std::max(bus.channelCount, 0)) : 0);
            if (dir == vst::kOutput)
                s.outBusNames.push_back(ok ? unicode::toUtf8(bus.name) : std::string());
            if (ok && dir == vst::kInput && b > 0 && bus.busType == vst::kAux && s.keyBus < 0 &&
                bus.channelCount > 0)
                s.keyBus = b;
        }
    }
    // A plug-in that starts out as surround is asked for stereo now, so that its ports are known
    // before it plays: what a track gets for them, and which of them a command names.
    if ((!s.inBusChannels.empty() && s.inBusChannels[0] > 2) ||
        (!s.outBusChannels.empty() && s.outBusChannels[0] > 2))
        self->offerLayout();
    SUPPLE_TRY(self->readPorts());
    self->ports_.acceptsNotes = s.component->getBusCount(vst::kEvent, vst::kInput) > 0;
    self->ports_.outputsNotes = s.component->getBusCount(vst::kEvent, vst::kOutput) > 0;
    s.readParameters();
    return self;
}

Status Vst3Backend::readPorts() {
    const auto& s = *state_;
    for (const auto* channels : {&s.inBusChannels, &s.outBusChannels})
        if (std::ranges::any_of(*channels, [](auto n) { return n > 64; }))
            return Error("host.layout", "negotiated VST3 audio bus exceeds 64 channels");
    ports_.in = s.inBusChannels.empty() ? 0 : s.inBusChannels[0];
    ports_.key = s.keyBus < 0 ? 0 : s.inBusChannels[static_cast<std::size_t>(s.keyBus)];
    std::vector<AudioPortInfo> others;
    for (std::size_t b = 1; b < s.outBusChannels.size(); ++b)
        others.push_back({s.outBusNames[b], s.outBusChannels[b]});
    if (s.outBusChannels.empty())
        setOutputs(0, {}, {});
    else
        setOutputs(s.outBusChannels[0], s.outBusNames[0], std::move(others));
    return okStatus();
}

// Offers one arrangement per bus, the main ones stereo or as narrow as they are and the auxiliary
// ones as the plug-in has them (a partial list is refused, and the plug-in then puts out silence),
// and reads what it settled on: it may adapt a layout it refuses, or keep its own.
void Vst3Backend::offerLayout() {
    auto& s = *state_;
    const auto arrangements = [&](vst::BusDirection dir,
                                  const std::vector<std::uint32_t>& channels) {
        std::vector<vst::SpeakerArrangement> out;
        for (std::size_t b = 0; b < channels.size(); ++b) {
            vst::SpeakerArrangement a = channels[b] >= 2   ? vst::SpeakerArr::kStereo
                                        : channels[b] == 1 ? vst::SpeakerArr::kMono
                                                           : vst::SpeakerArr::kEmpty;
            if (b > 0) s.processor->getBusArrangement(dir, static_cast<Steinberg::int32>(b), a);
            out.push_back(a);
        }
        return out;
    };
    auto ins = arrangements(vst::kInput, s.inBusChannels);
    auto outs = arrangements(vst::kOutput, s.outBusChannels);
    s.processor->setBusArrangements(ins.data(), static_cast<Steinberg::int32>(ins.size()),
                                    outs.data(), static_cast<Steinberg::int32>(outs.size()));
    for (auto [dir, channels] :
         {std::pair{vst::kInput, &s.inBusChannels}, std::pair{vst::kOutput, &s.outBusChannels}})
        for (std::size_t b = 0; b < channels->size(); ++b) {
            vst::SpeakerArrangement a = 0;
            if (s.processor->getBusArrangement(dir, static_cast<Steinberg::int32>(b), a) ==
                kResultOk)
                (*channels)[b] = static_cast<std::uint32_t>(vst::SpeakerArr::getChannelCount(a));
        }
}

Status Vst3Backend::activate(const Activation& how) {
    const std::uint32_t maxFrames = how.maxFrames;
    if (maxFrames > static_cast<std::uint32_t>(std::numeric_limits<Steinberg::int32>::max()))
        return Error("host.activate", "maximum block size exceeds the VST3 limit");
    auto& s = *state_;
    offerLayout();
    // The ports are the plug-in's own as it settled on them, not as they were offered: one that
    // adapted the layout is served its own width. Every output bus is activated below, since a
    // multi-out instrument's outputs reach the track (ADR-0020), and the key only while something
    // is connected to it.
    SUPPLE_TRY(readPorts());
    if (ports_.in) s.component->activateBus(vst::kAudio, vst::kInput, 0, true);
    if (ports_.out) s.component->activateBus(vst::kAudio, vst::kOutput, 0, true);
    for (std::size_t b = 1; b < s.outBusChannels.size(); ++b)
        if (s.outBusChannels[b])
            s.component->activateBus(vst::kAudio, vst::kOutput, static_cast<Steinberg::int32>(b),
                                     true);
    s.mainIn.assign(std::max<std::uint32_t>(ports_.in, 1), nullptr);
    s.mainOut.assign(std::max<std::uint32_t>(ports_.out + ports_.outPastPair, 1), nullptr);
    s.padIn.assign(maxFrames, 0.0f);
    s.padOut.assign(maxFrames, 0.0f);
    s.inBuses.assign(s.inBusChannels.size(), {});
    s.outBuses.assign(s.outBusChannels.size(), {});
    s.auxStorage.clear();
    s.auxPointers.clear();
    std::size_t auxChannels = 0;
    for (std::size_t b = 1; b < s.inBusChannels.size(); ++b) auxChannels += s.inBusChannels[b];
    s.auxPointers.reserve(auxChannels);
    s.outAuxPointers.assign(ports_.auxChannels(), nullptr);
    s.outAuxScratch.clear();
    const auto scratch = [&](std::uint32_t channels) {
        for (std::uint32_t c = 0; c < channels; ++c) {
            s.auxStorage.emplace_back(maxFrames, 0.0f);
            s.outAuxScratch.push_back(s.auxStorage.back().data());
        }
    };
    scratch(ports_.outPastPair);  // the main bus's own come first
    for (std::size_t b = 1; b < s.inBusChannels.size(); ++b) {
        s.inBuses[b].numChannels = static_cast<Steinberg::int32>(s.inBusChannels[b]);
        s.inBuses[b].channelBuffers32 = s.auxPointers.data() + s.auxPointers.size();
        for (std::uint32_t c = 0; c < s.inBusChannels[b]; ++c) {
            s.auxStorage.emplace_back(maxFrames, 0.0f);
            s.auxPointers.push_back(s.auxStorage.back().data());
        }
    }
    for (std::size_t b = 1; b < s.outBusChannels.size(); ++b) {
        s.outBuses[b].numChannels = static_cast<Steinberg::int32>(s.outBusChannels[b]);
        s.outBuses[b].channelBuffers32 = s.outAuxPointers.data() + s.outAuxScratch.size();
        scratch(s.outBusChannels[b]);
    }
    s.silentIn.assign(s.inBuses.size(), nullptr);
    for (std::size_t b = 1; b < s.inBuses.size(); ++b)
        s.silentIn[b] = s.inBuses[b].channelBuffers32;
    // The key bus only while a route feeds it: some plug-ins take an active
    // auxiliary bus as "key from it" and would otherwise key from silence.
    s.keyActive = how.keyActive && s.keyBus >= 0;
    if (s.keyBus >= 0) s.component->activateBus(vst::kAudio, vst::kInput, s.keyBus, s.keyActive);
    s.keyPointers.assign(s.keyBus >= 0 ? s.inBusChannels[static_cast<std::size_t>(s.keyBus)] : 0,
                         nullptr);
    s.prepareChanges();
    if (ports_.acceptsNotes) s.component->activateBus(vst::kEvent, vst::kInput, 0, true);
    if (ports_.outputsNotes) s.component->activateBus(vst::kEvent, vst::kOutput, 0, true);
    s.processMode =
        how.mode == RenderMode::Offline && !s.onlyRealtime ? vst::kOffline : vst::kRealtime;
    vst::ProcessSetup setup{s.processMode, vst::kSample32, static_cast<Steinberg::int32>(maxFrames),
                            how.sampleRate};
    if (s.processor->setupProcessing(setup) != kResultOk ||
        s.component->setActive(true) != kResultOk)
        return Error("host.activate", "VST3 component refused processing setup");
    s.active = true;
    s.rate = how.sampleRate;
    // A latency the plug-in reports while being activated is already current:
    // a notification, not a request to activate it again.
    if (s.handler->restart.fetch_and(~vst::kLatencyChanged) & vst::kLatencyChanged)
        s.latencyChanged = true;
    return okStatus();
}
void Vst3Backend::deactivate() {
    state_->component->setActive(false);
    state_->active = false;
    state_->handler->open.clear();
    state_->endGestures();
    state_->releaseAll = true;  // as reset(): no note outlives the activation it began in
}
std::uint32_t Vst3Backend::latency() const { return state_->processor->getLatencySamples(); }
std::uint32_t Vst3Backend::tail() const {
    const auto samples = state_->processor->getTailSamples();
    return samples == vst::kInfiniteTail ? UINT32_MAX : samples;
}
std::vector<ParamInfo> Vst3Backend::params() { return state_->parameters; }

Result<double> Vst3Backend::paramValue(std::uint32_t id) {
    if (!state_->controller) return Error("host.param", "VST3 has no controller");
    for (const auto& p : state_->parameters)
        if (p.id == id)
            return state_->controller->normalizedParamToPlain(
                id, state_->controller->getParamNormalized(id));
    return Error("host.param", "no parameter with id " + std::to_string(id));
}
Result<std::string> Vst3Backend::paramText(std::uint32_t id, double plain) {
    if (!state_->controller) return Error("host.param", "VST3 has no controller");
    vst::String128 text{};
    const double normalized = state_->controller->plainParamToNormalized(id, plain);
    if (state_->controller->getParamStringByValue(id, normalized, text) != kResultOk)
        return Error("host.param", "VST3 has no text for parameter " + std::to_string(id));
    text[std::size(text) - 1] = 0;
    return unicode::toUtf8(text);
}
Result<double> Vst3Backend::paramFromText(std::uint32_t id, std::string_view text) {
    if (!state_->controller) return Error("host.param_text", "VST3 has no controller");
    vst::String128 utf16{};
    if (!unicode::toUtf16(text, utf16)) return Error("host.param_text", "invalid parameter text");
    vst::ParamValue normalized = 0;
    if (state_->controller->getParamValueByString(id, utf16, normalized) != kResultOk)
        return Error("host.param_text", "VST3 could not read parameter text");
    return state_->controller->normalizedParamToPlain(id, normalized);
}
Result<double> Vst3Backend::normalizedParam(std::uint32_t id, double plain) {
    if (!state_->controller) return Error("host.param", "VST3 has no controller");
    return state_->controller->plainParamToNormalized(id, plain);
}
Result<double> Vst3Backend::plainParam(std::uint32_t id, double normalized) {
    if (!state_->controller) return Error("host.param", "VST3 has no controller");
    return state_->controller->normalizedParamToPlain(id, normalized);
}
Status Vst3Backend::setParam(std::uint32_t id, double plain) {
    auto& s = *state_;
    const auto found = std::find_if(s.parameters.begin(), s.parameters.end(),
                                    [&](const ParamInfo& p) { return p.id == id; });
    if (found == s.parameters.end())
        return Error("host.param", "no parameter with id " + std::to_string(id));
    if (!std::isfinite(plain) || plain < found->min || plain > found->max)
        return Error("host.param", "parameter value is outside its range");
    // The conversion is a controller call: main thread, here, not in process().
    const double normalized = s.controller->plainParamToNormalized(id, plain);
    if (!s.changes.push(id, normalized))
        return Error("host.param_queue", "too many queued parameter changes");
    s.controller->setParamNormalized(id, normalized);
    return okStatus();
}

// The answer of a state method. kNotImplemented is what the SDK's Component and
// EditController say when a plug-in overrides none of them: nothing to keep or restore.
static bool stateAccepted(Steinberg::tresult result) {
    return result == kResultOk || result == Steinberg::kNotImplemented;
}

Result<std::vector<std::uint8_t>> Vst3Backend::saveState() {
    auto& s = *state_;
    if (!s.active && !s.changes.pending().empty()) {
        vst::ProcessData data{};
        data.processMode = s.processMode;
        data.symbolicSampleSize = vst::kSample32;
        data.inputParameterChanges = &s.inputChanges;
        s.prepareChanges();
        s.inputChanges.clear();
        const auto add = [&s](const PendingEdits::Change& edit) {
            Steinberg::int32 queueIndex = 0, pointIndex = 0;
            auto* queue = s.inputChanges.addParameterData(edit.id, queueIndex);
            return queue && queue->addPoint(0, edit.value, pointIndex) == kResultOk;
        };
        const auto flush = [&] {
            const bool taken = s.processor->process(data) == kResultOk;
            s.inputChanges.clear();
            return taken;
        };
        bool taken = true;
        for (const auto& edit : s.changes.pending()) {
            if (edit.kind == PendingEdits::Begin || edit.kind == PendingEdits::End) continue;
            // More parameters than one call has queues for go in several.
            if (!add(edit)) taken = taken && flush() && add(edit);
        }
        if (!taken || !flush()) return Error("host.state", "VST3 idle parameter flush failed");
        s.changes.barrier();
        s.handler->open.clear();
        s.endGestures();
    }
    // A half with no state of its own answers kNotImplemented: its part is empty.
    Steinberg::ResizableMemoryIBStream component, controller;
    if (!stateAccepted(state_->component->getState(&component)))
        return Error("host.state", "VST3 component could not save state");
    if (state_->separateController && !stateAccepted(state_->controller->getState(&controller)))
        return Error("host.state", "VST3 controller could not save state");
    return encodeVst3State(component.take(), controller.take());
}
Status Vst3Backend::loadState(std::span<const std::uint8_t> bytes) {
    // Framing first; then the component, the controller's copy of it and the
    // controller's own state. A rejection at any step restores the state the
    // plug-in had before, so a failed load leaves it as it was.
    auto check = [](std::span<const std::uint8_t> b) -> Status {
        if (b.size() < 16 || read32(b, 0) != 0x33545356 || read32(b, 4) != 1)
            return Error("host.state", "invalid VST3 state header");
        const auto c = read32(b, 8), e = read32(b, 12);
        if (std::uint64_t(c) + e != b.size() - 16)
            return Error("host.state", "invalid VST3 state lengths");
        if (c > static_cast<std::uint32_t>(std::numeric_limits<Steinberg::int32>::max()) ||
            e > static_cast<std::uint32_t>(std::numeric_limits<Steinberg::int32>::max()))
            return Error("host.state", "VST3 state is too large");
        return okStatus();
    };
    auto apply = [&](std::span<const std::uint8_t> b) -> Status {
        const auto c = read32(b, 8), e = read32(b, 12);
        Steinberg::ResizableMemoryIBStream component, controller;
        component.write(const_cast<std::uint8_t*>(b.data() + 16), static_cast<Steinberg::int32>(c),
                        nullptr);
        component.rewind();
        if (!stateAccepted(state_->component->setState(&component)))
            return Error("host.state", "VST3 component rejected state");
        if (state_->separateController) {
            component.rewind();
            if (!stateAccepted(state_->controller->setComponentState(&component)))
                return Error("host.state", "VST3 controller rejected component state");
            if (e) {
                controller.write(const_cast<std::uint8_t*>(b.data() + 16 + c),
                                 static_cast<Steinberg::int32>(e), nullptr);
                controller.rewind();
                if (!stateAccepted(state_->controller->setState(&controller)))
                    return Error("host.state", "VST3 controller rejected state");
            }
        }
        return okStatus();
    };
    SUPPLE_TRY(check(bytes));
    // A plug-in may announce the values a state gave it. They came from the host, so there is no
    // edit in them to capture, as there is in a preset picked in the plug-in's own editor.
    struct Loading {
        Handler& handler;
        ~Loading() { handler.restart.fetch_and(~vst::kParamValuesChanged); }
    } const loading{*state_->handler};
    auto previous = saveState();
    state_->changes.barrier();
    state_->handler->open.clear();
    state_->endGestures();
    auto status = apply(bytes);
    if (status) return status;
    Error error = status.error();
    if (!previous || !check(*previous) || !apply(*previous))
        error.message += "; restoring the previous state also failed";
    error.hint = "check that the state was saved by this plug-in and version";
    return error;
}

namespace {
// The parameter that selects from a program list, and how many it can.
struct ProgramList {
    vst::ParamID param = vst::kNoParamId;
    Steinberg::int32 steps = 0;
};
double normalizedProgram(Steinberg::int32 index, Steinberg::int32 steps) {
    return steps > 0 ? static_cast<double>(index) / steps : 0;
}
}  // namespace

Result<std::vector<NativePreset>> Vst3Backend::programs() {
    std::vector<NativePreset> out;
    const FUnknownPtr<vst::IUnitInfo> units(state_->controller);
    if (!units) return out;
    // Each list with the first parameter that selects from it: a unit names its list, and a
    // parameter its unit. The parts of a multi-timbral plug-in may share one.
    std::map<vst::UnitID, vst::ProgramListID> listOf;
    for (Steinberg::int32 i = 0, n = units->getUnitCount(); i < n; ++i) {
        vst::UnitInfo unit{};
        if (units->getUnitInfo(i, unit) == kResultOk) listOf.emplace(unit.id, unit.programListId);
    }
    std::map<vst::ProgramListID, ProgramList> selected;
    for (Steinberg::int32 i = 0, n = state_->controller->getParameterCount(); i < n; ++i) {
        vst::ParameterInfo p{};
        if (state_->controller->getParameterInfo(i, p) != kResultOk ||
            !(p.flags & vst::ParameterInfo::kIsProgramChange))
            continue;
        const auto list = listOf.find(p.unitId);
        if (list != listOf.end() && list->second != vst::kNoProgramListId)
            selected.try_emplace(list->second, ProgramList{p.id, p.stepCount});
    }
    const Steinberg::int32 lists = units->getProgramListCount();
    for (Steinberg::int32 l = 0; l < lists; ++l) {
        vst::ProgramListInfo list{};
        if (units->getProgramListInfo(l, list) != kResultOk) continue;
        const auto by = selected.find(list.id);
        // One program is what the plug-in starts with: there is nothing to choose.
        if (by == selected.end() || list.programCount < 2) continue;
        const auto count = std::min(list.programCount, by->second.steps + 1);
        for (Steinberg::int32 k = 0; k < count && out.size() < kMaxPresets; ++k) {
            vst::String128 name{}, kind{};
            if (units->getProgramName(list.id, k, name) != kResultOk) continue;
            NativePreset preset{.kind = NativePreset::Kind::Vst3Program,
                                .name = unicode::toUtf8(name),
                                .factory = true,
                                .location = std::to_string(by->second.param),
                                .key = std::to_string(k)};
            if (preset.name.empty()) continue;
            if (units->getProgramInfo(list.id, k, vst::PresetAttributes::kInstrument, kind) ==
                kResultOk)
                preset.group = unicode::toUtf8(kind);
            std::ranges::replace(preset.group, '|', '/');
            if (preset.group.empty() && lists > 1) preset.group = unicode::toUtf8(list.name);
            out.push_back(std::move(preset));
        }
    }
    return out;
}

Status Vst3Backend::loadPreset(const NativePreset& preset) {
    if (preset.kind != NativePreset::Kind::Vst3Program || !state_->controller) return unsupported();
    vst::ParamID param = vst::kNoParamId;
    Steinberg::int32 index = -1;
    const auto number = [](const std::string& text, auto& value) {
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        return error == std::errc() && end == text.data() + text.size();
    };
    if (number(preset.location, param) && number(preset.key, index))
        for (Steinberg::int32 i = 0, n = state_->controller->getParameterCount(); i < n; ++i) {
            vst::ParameterInfo p{};
            if (state_->controller->getParameterInfo(i, p) != kResultOk || p.id != param ||
                !(p.flags & vst::ParameterInfo::kIsProgramChange) || index < 0 ||
                index > p.stepCount)
                continue;
            // Both halves hear of it, as of any parameter; either may be the one that knows the
            // programs.
            const double value = normalizedProgram(index, p.stepCount);
            if (!state_->changes.push(param, value))
                return Error("host.param_queue", "too many queued parameter changes");
            state_->controller->setParamNormalized(param, value);
            return okStatus();
        }
    return Error("host.preset", "the plug-in has no program \"" + preset.name + "\" now", {},
                 "list its presets again");
}

bool Vst3Backend::service() {
    const auto flags = state_->handler->restart.exchange(0);
    if (flags & vst::kLatencyChanged) {
        state_->latencyChanged = true;
        restart_ = true;  // "the host has to deactivate and reactivate"
    }
    // A preset picked in the plug-in's own editor: its state is captured whole.
    if (flags & vst::kParamValuesChanged) {
        state_->handler->edited = true;
        state_->rescanFlags |= CLAP_PARAM_RESCAN_VALUES;
    }
    if (flags & vst::kParamTitlesChanged) {
        state_->readParameters();
        state_->rescanFlags |= CLAP_PARAM_RESCAN_INFO | CLAP_PARAM_RESCAN_TEXT;
        // activate() makes the queues the new parameters need.
        if (state_->active && !state_->inputChanges.prepared(state_->parameters.size()))
            restart_ = true;
    }
    if (flags & (vst::kReloadComponent | vst::kIoChanged))
        log_.add(
            "warning: the plug-in changed its buses or asked to be reloaded; it keeps the layout "
            "it had until it is made again");
    bool did = flags != 0;
    const auto now = std::chrono::steady_clock::now();
    // Copy first: a timer callback may (un)register timers.
    const auto timers = state_->frame->timers;
    for (const auto& t : timers)
        if (now >= t.next) {
            auto& liveTimers = state_->frame->timers;
            const auto live =
                std::find_if(liveTimers.begin(), liveTimers.end(),
                             [&](const auto& timer) { return timer.handler == t.handler; });
            if (live == liveTimers.end()) continue;
            live->next = now + std::chrono::milliseconds(live->periodMs);
            t.handler->onTimer();
            did = true;
        }
    return did;
}

bool Vst3Backend::hasEditor() {
    auto& s = *state_;
    if (!s.hasEditor) {
        s.hasEditor = false;
        if (s.controller)
            if (IPtr<Steinberg::IPlugView> v =
                    Steinberg::owned(s.controller->createView(vst::ViewType::kEditor)))
                s.hasEditor = v->isPlatformTypeSupported(editorVst3Api()) == kResultTrue;
    }
    return *s.hasEditor;
}

Result<Instance::EditorSize> Vst3Backend::openEditor(NativeWindow parent, double scale,
                                                     std::optional<EditorFrame>) {
    auto& s = *state_;
    s.view = Steinberg::owned(s.controller->createView(vst::ViewType::kEditor));
    if (!s.view) return Error("host.editor", "the plug-in could not create its editor");
    s.frame->resize = false;
    s.view->setFrame(s.frame);
#if defined(__APPLE__)
    (void)scale;  // NSView uses points; the view observes its backing scale.
#else
    if (FUnknownPtr<Steinberg::IPlugViewContentScaleSupport> scaling(s.view); scaling)
        scaling->setContentScaleFactor(static_cast<float>(scale));
#endif
    // The view's size is asked before it is attached, as VST3 hosts do: some
    // views (clap-wrapper's) size a resizable editor in attached() from the
    // last size reported, and would otherwise open at their minimum.
    Steinberg::ViewRect r;
    (void)s.view->getSize(&r);
    if (s.view->attached(reinterpret_cast<void*>(parent.handle), editorVst3Api()) != kResultOk) {
        s.view->setFrame(nullptr);
        s.view = nullptr;
        return Error("host.editor", "the plug-in refused the parent window");
    }
    Instance::EditorSize size;
    if (s.view->getSize(&r) == kResultOk) {
        size.width = static_cast<std::uint32_t>(std::max(0, r.getWidth()));
        size.height = static_cast<std::uint32_t>(std::max(0, r.getHeight()));
    }
    size.resizable = s.view->canResize() == kResultTrue;
    return size;
}

Result<Instance::EditorSize> Vst3Backend::resizeEditor(std::uint32_t width, std::uint32_t height) {
    auto& s = *state_;
    Steinberg::ViewRect r(0, 0, static_cast<Steinberg::int32>(width),
                          static_cast<Steinberg::int32>(height));
    Instance::EditorSize size{width, height, s.view->canResize() == kResultTrue};
    if (size.resizable) {
        (void)s.view->checkSizeConstraint(&r);
        (void)s.view->onSize(&r);
    }
    if (s.view->getSize(&r) == kResultOk) {
        size.width = static_cast<std::uint32_t>(std::max(0, r.getWidth()));
        size.height = static_cast<std::uint32_t>(std::max(0, r.getHeight()));
    }
    return size;
}

Result<Instance::EditorSize> Vst3Backend::setEditorScale(double scale, double from) {
    auto& s = *state_;
    const auto read = [&](Steinberg::ViewRect& r, Instance::EditorSize& size) {
        if (s.view->getSize(&r) != kResultOk) return;
        size.width = static_cast<std::uint32_t>(std::max(0, r.getWidth()));
        size.height = static_cast<std::uint32_t>(std::max(0, r.getHeight()));
    };
    Steinberg::ViewRect r;
    Instance::EditorSize before;
    before.resizable = s.view->canResize() == kResultTrue;
    read(r, before);
    Instance::EditorSize size = before;
    if (!editorTakesScale(nativeWindowKind())) return size;
    if (FUnknownPtr<Steinberg::IPlugViewContentScaleSupport> scaling(s.view); scaling)
        scaling->setContentScaleFactor(static_cast<float>(scale));
    read(r, size);
    // A view that rescaled itself has answered; otherwise a resizable editor
    // keeps the logical size it had.
    if (before.resizable && size.width == before.width && size.height == before.height) {
        rescaleEditorSize(size.width, size.height, from, scale);
        r = Steinberg::ViewRect(0, 0, static_cast<Steinberg::int32>(size.width),
                                static_cast<Steinberg::int32>(size.height));
        (void)s.view->checkSizeConstraint(&r);
        (void)s.view->onSize(&r);
        read(r, size);
    }
    return size;
}

std::optional<EditorFrame> Vst3Backend::closeEditor() {
    auto& s = *state_;
    // An editor closed mid-drag sends no endEdit: its grabs end here, so that the drag is
    // recorded now, not when something else ends it. Each grab's end is queued behind the
    // editor's moves; one the full queue refuses asks for the ends in queue order instead
    // (edit(), endGestures()).
    if (!s.handler->open.empty()) {
        for (const auto id : s.handler->open) (void)s.handler->edit(id, 0, PendingEdits::End);
        s.handler->open.clear();
        s.handler->editorEdit();
    }
    if (s.view) {
        s.view->removed();
        s.view->setFrame(nullptr);
        s.view = nullptr;
    }
    return {};
}

Instance::EditorRequests Vst3Backend::takeEditorRequests() {
    Instance::EditorRequests r;
    if (state_->frame->resize.exchange(false)) {
        r.resize = true;
        const auto size = state_->frame->size.load(std::memory_order_acquire);
        r.width = static_cast<std::uint32_t>(size >> 32);
        r.height = static_cast<std::uint32_t>(size);
    }
    return r;
}

std::vector<std::pair<int, std::uint32_t>> Vst3Backend::watchedFds() const {
    std::vector<std::pair<int, std::uint32_t>> out;
    for (const auto& [h, fd] : state_->frame->handlers) out.emplace_back(fd, CLAP_POSIX_FD_READ);
    return out;
}

void Vst3Backend::onFd(int fd, std::uint32_t) {
    const auto handlers = state_->frame->handlers;  // a callback may unregister
    for (const auto& [h, f] : handlers)
        if (f == fd && std::find(state_->frame->handlers.begin(), state_->frame->handlers.end(),
                                 std::pair{h, f}) != state_->frame->handlers.end())
            h->onFDIsSet(fd);
}

int Vst3Backend::nextTimerMs() const {
    const auto& timers = state_->frame->timers;
    if (timers.empty()) return -1;
    auto next = timers.front().next;
    for (const auto& t : timers) next = std::min(next, t.next);
    return timerTimeout(next, std::chrono::steady_clock::now());
}

Instance::Notifications Vst3Backend::takeNotifications() {
    Instance::Notifications n;
    n.latencyChanged = state_->latencyChanged.exchange(false);
    n.droppedEvents = state_->dropped.exchange(0);
    n.stateDirty = state_->handler->edited.exchange(false);
    n.paramsRescanFlags = std::exchange(state_->rescanFlags, 0);
    n.paramsRescan = n.paramsRescanFlags != 0;
    return n;
}

}  // namespace supple::host
