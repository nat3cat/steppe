// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Original MIT test module for the VST3 host. Its processor classes exercise the
// effect, note, latency, sidechain, layout and state paths without any external
// installed plug-in. The sidechain gain behaves like strict real plug-ins: it refuses
// a bus layout that leaves out its sidechain, outputs silence unless given
// every bus, and answers setProcessing with kNotImplemented.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

#include "pluginterfaces/base/funknownimpl.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/vstpresetkeys.h"
#include "public.sdk/source/common/pluginview.h"
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {
const FUID kGainId(0x11000101, 0x22000202, 0x33000303, 0x44000404);
const FUID kSineId(0x11000102, 0x22000202, 0x33000303, 0x44000404);
const FUID kDelayId(0x11000103, 0x22000202, 0x33000303, 0x44000404);
const FUID kSidechainId(0x11000104, 0x22000202, 0x33000303, 0x44000404);
const FUID kSeparateId(0x11000105, 0x22000202, 0x33000303, 0x44000404);
const FUID kControllerId(0x11000106, 0x22000202, 0x33000303, 0x44000404);
const FUID kMultiOutId(0x11000107, 0x22000202, 0x33000303, 0x44000404);
const FUID kAdapterId(0x11000108, 0x22000202, 0x33000303, 0x44000404);
// A separate controller with no state of its own: like sfizz, it keeps the
// SDK's getState, which answers kNotImplemented.
const FUID kStatelessId(0x11000109, 0x22000202, 0x33000303, 0x44000404);
const FUID kStatelessControllerId(0x1100010A, 0x22000202, 0x33000303, 0x44000404);
// Note output: an event input and an event output bus.
const FUID kNoteEchoId(0x1100010B, 0x22000202, 0x33000303, 0x44000404);
// A stepped parameter reported back quantized, and an editor edit the host can ask for.
const FUID kSteppedEchoId(0x1100010C, 0x22000202, 0x33000303, 0x44000404);
// A separate controller that keeps every state method of the SDK's
// EditController, setComponentState included: all answer kNotImplemented.
const FUID kBareId(0x1100010D, 0x22000202, 0x33000303, 0x44000404);
const FUID kBareControllerId(0x1100010E, 0x22000202, 0x33000303, 0x44000404);
// An effect whose own editor loads presets and renames its parameter.
const FUID kPresetsId(0x1100010F, 0x22000202, 0x33000303, 0x44000404);
// Its gain says what process mode it was given; the second says it only runs in real time.
const FUID kQualityId(0x11000110, 0x22000202, 0x33000303, 0x44000404);
const FUID kLiveOnlyId(0x11000111, 0x22000202, 0x33000303, 0x44000404);
// Main buses that are not a pair: six channels both ways, and no output at all.
const FUID kSurroundId(0x11000112, 0x22000202, 0x33000303, 0x44000404);
const FUID kMeterId(0x11000113, 0x22000202, 0x33000303, 0x44000404);
const FUID kProgramsId(0x11000114, 0x22000202, 0x33000303, 0x44000404);
const FUID kBankId(0x11000115, 0x22000202, 0x33000303, 0x44000404);
constexpr double kTau = 6.28318530717958647692;

// The host must call the edit controller on the thread that initialized the
// plug-in (the SDK marks the parameter conversions [UI-thread & Connected]) and
// never from the audio thread while processing. This counts the violations so a
// test can assert there are none.
std::atomic<int> gControllerCallsOffThread{0};
std::atomic<int> gLayoutMode{0};
std::atomic<bool> gUnterminatedText{false};
// The parameters that Presets adds at once: more than a host has queues for.
constexpr int32 kSlots = 300;
constexpr ParamID kFirstSlot = 100;
// The component handler of an instance made while `gKeepHandler`: kept after the
// instance has gone, as some plug-ins do.
bool gKeepHandler = false;
IPtr<IComponentHandler> gKeptHandler;
// The audio path's answer (0: kResultOk, 1: kResultFalse, 2: kInternalError)
// and how many main output channels it writes (-1: all).
std::atomic<int> gProcessAnswer{0}, gWrittenChannels{-1};

std::atomic<int> gRunLoopRemovedCalls{0}, gRunLoopTimerCalls{0}, gRunLoopFdCalls{0};
std::atomic<int> gNoteOffs{0}, gWildcardOffs{0};
// A view attached before the host asked its size (clap-wrapper's views size a
// resizable editor in attached() from the last size reported).
std::atomic<int> gAttachedUnsized{0};
std::array<std::atomic<int>, 64> gNoteIdOffs{};
// The last content scale factor a view was given, and how many it was given.
std::atomic<float> gContentScale{0};
std::atomic<int> gContentScaleCalls{0};
// Both test views implement the content-scale interface and only record it.
#define TEST_VIEW_SCALE_SUPPORT                                             \
    tresult PLUGIN_API setContentScaleFactor(ScaleFactor factor) override { \
        gContentScale = factor;                                             \
        ++gContentScaleCalls;                                               \
        return kResultOk;                                                   \
    }                                                                       \
    DEFINE_INTERFACES                                                       \
    DEF_INTERFACE(IPlugViewContentScaleSupport)                             \
    END_DEFINE_INTERFACES(CPluginView)                                      \
    REFCOUNT_METHODS(CPluginView)

#if defined(__linux__)
class TestHandler final
    : public U::Implements<U::Directly<Linux::ITimerHandler, Linux::IEventHandler>> {
  public:
    Linux::IRunLoop* loop = nullptr;
    TestHandler* other = nullptr;
    bool first = false;
    void PLUGIN_API onTimer() override {
        if (!first) {
            ++gRunLoopRemovedCalls;
            return;
        }
        loop->unregisterTimer(other);
        loop->unregisterTimer(this);
        ++gRunLoopTimerCalls;
    }
    void PLUGIN_API onFDIsSet(Linux::FileDescriptor) override {
        if (!first) {
            ++gRunLoopRemovedCalls;
            return;
        }
        loop->unregisterEventHandler(other);
        loop->unregisterEventHandler(this);
        ++gRunLoopFdCalls;
    }
};
class TestView final : public CPluginView, public IPlugViewContentScaleSupport {
  public:
    TestView() { rect = {0, 0, 300, 200}; }
    TEST_VIEW_SCALE_SUPPORT
    tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override {
        return std::strcmp(type, kPlatformTypeX11EmbedWindowID) == 0 ? kResultOk : kResultFalse;
    }
    tresult PLUGIN_API getSize(ViewRect* size) override {
        sized_ = true;
        return CPluginView::getSize(size);
    }
    tresult PLUGIN_API attached(void* parent, FIDString type) override {
        if (!sized_) ++gAttachedUnsized;
        return CPluginView::attached(parent, type);
    }
    tresult PLUGIN_API setFrame(IPlugFrame* frame) override {
        if (loop_) {
            loop_->unregisterTimer(&first_);
            loop_->unregisterTimer(&second_);
            loop_->unregisterEventHandler(&first_);
            loop_->unregisterEventHandler(&second_);
        }
        CPluginView::setFrame(frame);
        loop_ = FUnknownPtr<Linux::IRunLoop>(frame);
        if (loop_) {
            first_.loop = second_.loop = loop_;
            first_.first = true;
            first_.other = &second_;
            loop_->registerEventHandler(&first_, 123);
            loop_->registerEventHandler(&second_, 123);
            loop_->registerTimer(&first_, 1);
            loop_->registerTimer(&second_, 1);
        }
        return kResultOk;
    }

  private:
    bool sized_ = false;
    FUnknownPtr<Linux::IRunLoop> loop_;
    TestHandler first_, second_;
};

#else
class TestView final : public CPluginView, public IPlugViewContentScaleSupport {
  public:
    TestView() { rect = {0, 0, 300, 200}; }
    TEST_VIEW_SCALE_SUPPORT
    tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override {
#if defined(__APPLE__)
        return std::strcmp(type, kPlatformTypeNSView) == 0 ? kResultOk : kResultFalse;
#else
        return std::strcmp(type, kPlatformTypeHWND) == 0 ? kResultOk : kResultFalse;
#endif
    }
    tresult PLUGIN_API canResize() override { return kResultTrue; }
    tresult PLUGIN_API attached(void* parent, FIDString type) override {
        if (!parent || isPlatformTypeSupported(type) != kResultOk) return kResultFalse;
        auto result = CPluginView::attached(parent, type);
        if (plugFrame) {
            ViewRect size(0, 0, 320, 240);
            plugFrame->resizeView(this, &size);
        }
        return result;
    }
};

#endif

// The one parameter whose plain value is not its normalized one, and doesn't move evenly with it.
// It does nothing.
class Drive final : public RangeParameter {
  public:
    Drive() : RangeParameter(STR16("Drive"), 4, STR16("dB"), -24, 24) {
        setNormalized(info.defaultNormalizedValue = Drive::toNormalized(6));
    }
    ParamValue toPlain(ParamValue value) const override {
        return RangeParameter::toPlain(value * value * value);
    }
    ParamValue toNormalized(ParamValue plain) const override {
        return std::cbrt(RangeParameter::toNormalized(plain));
    }
};

class Fixture final : public SingleComponentEffect {
  public:
    // MultiOut: an instrument with a main output (0.125) and an auxiliary "Kick"
    // output bus (0.25), constant levels. Adapter: a gain that offers stereo but
    // refuses it at setBusArrangements and settles on mono. NoteEcho: a gain (as
    // Gain) whose input notes come out a fifth up (note on/off, same channel, id
    // and velocity); each note on is followed by a legacy CC 74 = velocity and a
    // poly pressure 0.5 on the new key, and a pitch bend (LSB 1, MSB 64) and a data
    // (SysEx) event at the block's end. SteppedEcho: "Steps" (id 1) has four steps,
    // and each value the host sends Steps or Level comes back in the processor's
    // output, a Steps value as the step it lands on, as a stepped plug-in reports
    // what it plays. Setting "Edit" (id 2) to v > 0 is the editor acting on the
    // continuous "Level" (id 3) through the component handler, on the main thread,
    // as a real editor's callback: below 0.1 it grabs Level (beginEdit), from 0.9
    // it lets go (endEdit), and in between it moves Level to v (performEdit: within
    // a grab, or alone). Presets: a gain whose hidden "Action" (id 2) stands for
    // its editor. 0.25 loads a preset (gain 0.9, announced as kParamValuesChanged
    // alone), 0.5 renames the gain "Drive" and adds "Tone" (id 3,
    // kParamTitlesChanged), 0.625 adds kSlots more (ids from kFirstSlot,
    // kParamTitlesChanged), 0.75 marks its project changed through
    // IComponentHandler2, 1 asks to be reloaded. A state it is given is announced
    // like a preset. Quality: half its input while played, all of it for a file, and an
    // error when a block's process mode is not the one of the setup. Surround: a gain on
    // 5.1 buses that refuses any other layout; channel c comes out at gain / (c + 1). Meter:
    // no output bus; the peak of its left input is its gain from then on. Programs: a gain with
    // a list of three programs, whose parameter (id kPrograms) only its processor acts on.
    // Bank: the same with a parameter "Trim" (id kTrim) that is not heard, and two banks. Its
    // state is three doubles: level, trim and which bank, whose names and levels the list has.
    enum Kind {
        Gain,
        Sine,
        Delay,
        Sidechain,
        Separate,
        MultiOut,
        Adapter,
        Stateless,
        NoteEcho,
        SteppedEcho,
        Bare,
        Presets,
        Quality,
        Surround,
        Meter,
        Programs,
        Bank
    };
    static constexpr ParamID kPrograms = 7, kTrim = 5;
    explicit Fixture(Kind kind, bool controller = false)
        : controller_(controller), kind_(kind), value_(kind == Delay ? 0.0 : 0.5) {}
    tresult PLUGIN_API initialize(FUnknown* context) override {
        if (SingleComponentEffect::initialize(context) != kResultOk) return kResultFalse;
        owner_ = std::this_thread::get_id();
        const auto main = kind_ == Surround ? SpeakerArr::k51 : SpeakerArr::kStereo;
        if (kind_ != Sine && kind_ != MultiOut) addAudioInput(STR16("Input"), main);
        if (kind_ == Sidechain)
            addAudioInput(STR16("Sidechain"), SpeakerArr::kStereo, BusTypes::kAux, 0);
        if (kind_ != Meter) addAudioOutput(STR16("Output"), main);
        if (kind_ == MultiOut)
            addAudioOutput(STR16("Kick"), SpeakerArr::kStereo, BusTypes::kAux, 0);
        if (kind_ == Sine || kind_ == NoteEcho) addEventInput(STR16("Notes"));
        if (kind_ == NoteEcho) addEventOutput(STR16("Notes Out"));
        if (kind_ == SteppedEcho) {
            parameters.addParameter(STR16("Steps"), nullptr, 3, 0, ParameterInfo::kCanAutomate, 1);
            parameters.addParameter(STR16("Edit"), nullptr, 0, 0, ParameterInfo::kCanAutomate, 2);
            parameters.addParameter(STR16("Level"), nullptr, 0, 0.5, ParameterInfo::kCanAutomate,
                                    3);
            parameters.addParameter(new Drive);
            return kResultOk;
        }
        if (kind_ == Programs || kind_ == Bank) {
            addUnit(new Unit(STR16("Root"), kRootUnitId, kNoParentUnitId, kPrograms));
            auto* list = new ProgramList(STR16("Sounds"), kPrograms, kRootUnitId);
            list->addProgram(STR16("Init"));
            list->addProgram(STR16("Loud"));
            list->addProgram(STR16("Quiet"));
            list->setProgramInfo(1, PresetAttributes::kInstrument, STR16("Lead|Bright"));
            list->setProgramInfo(2, PresetAttributes::kInstrument, STR16("Pad"));
            addProgramList(list);
            parameters.addParameter(list->getParameter());
            programs_ = list;
        }
        if (kind_ == Bank)
            parameters.addParameter(STR16("Trim"), nullptr, 0, 0.5, ParameterInfo::kCanAutomate,
                                    static_cast<int32>(kTrim));
        if (kind_ == Presets)
            parameters.addParameter(STR16("Action"), nullptr, 0, 0, ParameterInfo::kIsHidden, 2);
        parameters.addParameter(kind_ == Gain || kind_ == Sidechain ? STR16("Gain")
                                : kind_ == Delay                    ? STR16("Latency")
                                                                    : STR16("Level"),
                                nullptr, kind_ == Delay ? 1 : 0, kind_ == Delay ? 0 : 0.5,
                                ParameterInfo::kCanAutomate, 1);
        return kResultOk;
    }
    int32 PLUGIN_API getBusCount(MediaType type, BusDirection dir) override {
        return type == kAudio && gLayoutMode.load() == 2
                   ? 129
                   : SingleComponentEffect::getBusCount(type, dir);
    }
    tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index,
                                  BusInfo& bus) override {
        auto result = SingleComponentEffect::getBusInfo(type, dir, index, bus);
        if (result == kResultOk && type == kAudio && gLayoutMode.load() == 1) bus.channelCount = 65;
        if (result == kResultOk && gUnterminatedText) std::fill_n(bus.name, 128, u'B');
        return result;
    }
    tresult PLUGIN_API getParameterInfo(int32 index, ParameterInfo& info) override {
        const auto result = SingleComponentEffect::getParameterInfo(index, info);
        if (result == kResultOk && gUnterminatedText) std::fill_n(info.title, 128, u'N');
        return result;
    }
    tresult PLUGIN_API getParamStringByValue(ParamID id, ParamValue value,
                                             String128 text) override {
        if (gUnterminatedText) {
            std::fill_n(text, 128, u'V');
            return kResultOk;
        }
        // Asking the Stepped Echo for Edit's text acts as its editor too: an
        // edit the host itself sent nothing for (so it asked nothing to process).
        if (kind_ == SteppedEcho && id == 2 && value > 0) editorActs(value);
        return SingleComponentEffect::getParamStringByValue(id, value, text);
    }
    IPlugView* PLUGIN_API createView(FIDString name) override {
        return (controller_ || kind_ == SteppedEcho) && std::strcmp(name, ViewType::kEditor) == 0
                   ? new TestView
                   : nullptr;
    }
    tresult PLUGIN_API getControllerClassId(TUID id) override {
        if (kind_ != Separate && kind_ != Stateless && kind_ != Bare) return kResultFalse;
        (kind_ == Bare        ? kBareControllerId
         : kind_ == Stateless ? kStatelessControllerId
                              : kControllerId)
            .toTUID(id);
        return kResultOk;
    }
    tresult PLUGIN_API setProcessing(TBool state) override {
        processing_.store(state != 0, std::memory_order_relaxed);
        return kind_ == Sidechain ? kNotImplemented : kResultOk;
    }
    // Watched conversions: a call from another thread while processing is a
    // host bug (the count is read by the test).
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID id, ParamValue value) override {
        watchControllerCall();
        return EditControllerEx1::normalizedParamToPlain(id, value);
    }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID id, ParamValue value) override {
        watchControllerCall();
        return EditControllerEx1::plainParamToNormalized(id, value);
    }
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* inputs, int32 numIns,
                                          SpeakerArrangement* outputs, int32 numOuts) override {
        if (kind_ == Sidechain && (numIns != 2 || numOuts != 1)) return kResultFalse;
        if (kind_ == Surround && inputs[0] != SpeakerArr::k51) return kResultFalse;
        if (kind_ == Adapter) {
            for (auto* list : {&audioInputs, &audioOutputs})
                for (auto& bus : *list)
                    static_cast<AudioBus*>(bus.get())->setArrangement(SpeakerArr::kMono);
            return kResultFalse;
        }
        return SingleComponentEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
    }
    tresult PLUGIN_API setState(IBStream* stream) override {
        if (controller_ && kind_ == Bare) return kNotImplemented;
        int32 n = 0;
        if (kind_ == Bank) {
            std::array<double, 3> all{};
            if (stream->read(all.data(), sizeof(all), &n) != kResultOk || n != sizeof(all))
                return kResultFalse;
            value_ = std::clamp(all[0], 0.0, 1.0);
            trim_ = std::clamp(all[1], 0.0, 1.0);
            parameters.getParameter(1)->setNormalized(value_);
            parameters.getParameter(kTrim)->setNormalized(trim_);
            useBank(all[2] >= 1);
            return kResultOk;
        }
        double value = 0;
        if (stream->read(&value, sizeof(value), &n) != kResultOk || n != sizeof(value))
            return kResultFalse;
        value_ = std::clamp(value, 0.0, 1.0);
        parameters.getParameter(1)->setNormalized(value_);
        if (kind_ == Presets && componentHandler)
            componentHandler->restartComponent(kParamValuesChanged);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentHandler(IComponentHandler* handler) override {
        if (handler && gKeepHandler) gKeptHandler = handler;
        return SingleComponentEffect::setComponentHandler(handler);
    }
    tresult PLUGIN_API getState(IBStream* stream) override {
        if (controller_ && (kind_ == Stateless || kind_ == Bare)) return kNotImplemented;
        int32 n = 0;
        if (kind_ == Bank) {
            std::array<double, 3> all{value_, trim_, second_ ? 1.0 : 0.0};
            return stream->write(all.data(), sizeof(all), &n) == kResultOk && n == sizeof(all)
                       ? kResultOk
                       : kResultFalse;
        }
        double value = value_.load();
        return stream->write(&value, sizeof(value), &n) == kResultOk && n == sizeof(value)
                   ? kResultOk
                   : kResultFalse;
    }
    tresult PLUGIN_API setComponentState(IBStream* stream) override { return setState(stream); }
    tresult PLUGIN_API getEditorState(IBStream* stream) override { return getState(stream); }
    tresult PLUGIN_API setEditorState(IBStream* stream) override { return setState(stream); }
    tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue value) override {
        if (EditControllerEx1::setParamNormalized(id, value) != kResultOk) return kResultFalse;
        if (kind_ == SteppedEcho) {
            if (id == 2 && value > 0) editorActs(value);
            return kResultOk;
        }
        if (kind_ == Presets && id == 2) {
            presetEditorActs(value);
            return kResultOk;
        }
        if ((kind_ == Programs || kind_ == Bank) && id == kPrograms) return kResultOk;
        if (kind_ == Bank && id == kTrim) {
            trim_ = value;
            return kResultOk;
        }
        value_ = value;
        if (kind_ == Delay && componentHandler) componentHandler->restartComponent(kLatencyChanged);
        return kResultOk;
    }
    uint32 PLUGIN_API getLatencySamples() override {
        return kind_ == Delay && value_ >= 0.5 ? 64 : 0;
    }
    tresult PLUGIN_API process(ProcessData& data) override {
        if (data.inputEvents)
            for (int32 i = 0; i < data.inputEvents->getEventCount(); ++i) {
                Event event{};
                data.inputEvents->getEvent(i, event);
                if (event.type == Event::kNoteOffEvent) {
                    ++gNoteOffs;
                    if (event.noteOff.channel < 0 || event.noteOff.pitch < 0) ++gWildcardOffs;
                    if (event.noteOff.noteId >= 0 && event.noteOff.noteId < 64)
                        ++gNoteIdOffs[event.noteOff.noteId];
                }
            }
        if (kind_ == NoteEcho && data.numSamples > 0) echoNotes(data);
        if (kind_ == Quality) {
            if (data.processMode != processSetup.processMode) return kInternalError;
            const float gain = data.processMode == kOffline ? 1.0f : 0.5f;
            for (int32 c = 0; data.numSamples > 0 && c < data.outputs[0].numChannels; ++c)
                for (int32 i = 0; i < data.numSamples; ++i)
                    data.outputs[0].channelBuffers32[c][i] =
                        data.inputs[0].channelBuffers32[c][i] * gain;
            return kResultOk;
        }
        if (kind_ == Bank) {
            for (int32 q = 0;
                 data.inputParameterChanges && q < data.inputParameterChanges->getParameterCount();
                 ++q) {
                auto* changes = data.inputParameterChanges->getParameterData(q);
                int32 offset = 0;
                double value = 0;
                if (changes->getPoint(changes->getPointCount() - 1, offset, value) != kResultOk)
                    continue;
                const ParamID id = changes->getParameterId();
                (id == kTrim ? trim_ : value_) = levelOf(id, value);
            }
            for (int32 c = 0; data.numSamples > 0 && c < data.outputs[0].numChannels; ++c)
                for (int32 i = 0; i < data.numSamples; ++i)
                    data.outputs[0].channelBuffers32[c][i] =
                        data.inputs[0].channelBuffers32[c][i] * static_cast<float>(value_.load());
            return kResultOk;
        }
        if (data.numSamples == 0) {
            if (data.inputParameterChanges) {
                for (int32 q = 0; q < data.inputParameterChanges->getParameterCount(); ++q) {
                    auto* changes = data.inputParameterChanges->getParameterData(q);
                    if (kind_ == Presets && changes->getParameterId() != 1) continue;
                    for (int32 point = 0; point < changes->getPointCount(); ++point) {
                        int32 offset = 0;
                        double value = 0;
                        changes->getPoint(point, offset, value);
                        value_ = levelOf(changes->getParameterId(), value);
                    }
                }
            }
            return kResultOk;
        }
        if (kind_ == SteppedEcho) {
            for (int32 q = 0; data.inputParameterChanges && data.outputParameterChanges &&
                              q < data.inputParameterChanges->getParameterCount();
                 ++q) {
                auto* changes = data.inputParameterChanges->getParameterData(q);
                if (changes->getParameterId() == 2) continue;  // Edit is the test's trigger
                int32 queueIndex = 0;
                auto* output = data.outputParameterChanges->addParameterData(
                    changes->getParameterId(), queueIndex);
                for (int32 point = 0; output && point < changes->getPointCount(); ++point) {
                    int32 offset = 0, pointIndex = 0;
                    double value = 0;
                    changes->getPoint(point, offset, value);
                    if (changes->getParameterId() == 1) value = std::round(value * 3) / 3;
                    output->addPoint(offset, value, pointIndex);
                }
            }
            for (int32 c = 0; c < data.outputs[0].numChannels; ++c)
                std::fill_n(data.outputs[0].channelBuffers32[c], data.numSamples, 0.0f);
            return kResultOk;
        }
        if (kind_ == Surround) {
            for (int32 c = 0; c < data.outputs[0].numChannels; ++c)
                for (int32 i = 0; i < data.numSamples; ++i)
                    data.outputs[0].channelBuffers32[c][i] =
                        data.inputs[0].channelBuffers32[c][i] *
                        static_cast<float>(value_.load() / (c + 1));
            return data.outputs[0].numChannels == 6 ? kResultOk : kInternalError;
        }
        if (kind_ == Meter) {
            if (data.numOutputs != 0) return kInternalError;
            for (int32 i = 0; i < data.numSamples; ++i)
                value_ = std::max(value_.load(),
                                  static_cast<double>(data.inputs[0].channelBuffers32[0][i]));
            return kResultOk;
        }
        if (kind_ == MultiOut) {
            for (int32 bus = 0; bus < data.numOutputs; ++bus)
                for (int32 c = 0; c < data.outputs[bus].numChannels; ++c)
                    std::fill_n(data.outputs[bus].channelBuffers32[c], data.numSamples,
                                bus == 0 ? 0.125f : 0.25f);
            return kResultOk;
        }
        if (kind_ == Sidechain && data.numInputs != 2) {
            for (int32 c = 0; c < data.outputs[0].numChannels; ++c)
                std::fill_n(data.outputs[0].channelBuffers32[c], data.numSamples, 0.0f);
            return kResultOk;
        }
        auto* queue = data.inputParameterChanges && data.inputParameterChanges->getParameterCount()
                          ? data.inputParameterChanges->getParameterData(0)
                          : nullptr;
        if (queue && kind_ == Presets && queue->getParameterId() != 1) queue = nullptr;
        int32 nextPoint = 0, nextNote = 0;
        for (int32 i = 0; i < data.numSamples; ++i) {
            while (queue && nextPoint < queue->getPointCount()) {
                int32 offset = 0;
                double value = 0;
                if (queue->getPoint(nextPoint, offset, value) != kResultOk || offset > i) break;
                value_ = levelOf(queue->getParameterId(), value);
                if (data.outputParameterChanges) {
                    int32 queueIndex = 0, pointIndex = 0;
                    auto* output = data.outputParameterChanges->addParameterData(
                        queue->getParameterId(), queueIndex);
                    if (output) output->addPoint(offset, value, pointIndex);
                }
                ++nextPoint;
            }
            while (kind_ == Sine && data.inputEvents &&
                   nextNote < data.inputEvents->getEventCount()) {
                Event event{};
                if (data.inputEvents->getEvent(nextNote, event) != kResultOk ||
                    event.sampleOffset > i)
                    break;
                if (event.type == Event::kNoteOnEvent && event.noteOn.pitch >= 0 &&
                    event.noteOn.pitch < 128)
                    voices_[event.noteOn.pitch] = true;
                if (event.type == Event::kNoteOffEvent && event.noteOff.pitch >= 0 &&
                    event.noteOff.pitch < 128)
                    voices_[event.noteOff.pitch] = false;
                ++nextNote;
            }
            double sample = 0;
            if (kind_ == Sine) {
                for (int note = 0; note < 128; ++note) {
                    if (!voices_[note]) continue;
                    const double hz = 440.0 * std::exp2((note - 69) / 12.0);
                    sample += std::sin(kTau * phase_[note]) * value_;
                    phase_[note] += hz / processSetup.sampleRate;
                    if (phase_[note] >= 1) phase_[note] -= 1;
                }
            }
            const int32 written =
                gWrittenChannels.load() < 0
                    ? data.outputs[0].numChannels
                    : std::min<int32>(gWrittenChannels.load(), data.outputs[0].numChannels);
            for (int32 channel = 0; channel < written; ++channel) {
                auto* output = data.outputs[0].channelBuffers32[channel];
                const auto* input =
                    kind_ == Sine ? nullptr : data.inputs[0].channelBuffers32[channel];
                output[i] =
                    kind_ == Sine
                        ? static_cast<float>(sample)
                        : input[i] * static_cast<float>(kind_ == Delay ? 1.0 : value_.load()) +
                              (kind_ == Sidechain && data.inputs[1].silenceFlags == 0
                                   ? data.inputs[1].channelBuffers32[channel][i]
                                   : 0.0f);
            }
        }
        const int answer = gProcessAnswer.load();
        return answer == 1 ? kResultFalse : answer == 2 ? kInternalError : kResultOk;
    }
    OBJ_METHODS(Fixture, SingleComponentEffect)
  private:
    // What a value the processor is given makes of the gain.
    double levelOf(ParamID id, double value) const {
        if ((kind_ != Programs && kind_ != Bank) || id != kPrograms) return value;
        const double program = std::round(value * 2);
        if (second_) return program == 0 ? 0.125 : program == 1 ? 0.375 : 0.625;
        return program == 0 ? 0.5 : program == 1 ? 0.75 : 0.25;
    }
    void useBank(bool second) {
        second_ = second;
        programs_->setProgramName(0, second ? STR16("Warm") : STR16("Init"));
        programs_->setProgramName(1, second ? STR16("Cold") : STR16("Loud"));
        programs_->setProgramName(2, second ? STR16("Wide") : STR16("Quiet"));
    }
    // The Stepped Echo's editor acting on Level (id 3) for an Edit value v:
    // below 0.1 it grabs Level, from 0.9 it lets go, else it moves it to v.
    void editorActs(ParamValue value) {
        if (!componentHandler) return;
        if (value < 0.1) {
            componentHandler->beginEdit(3);
        } else if (value >= 0.9) {
            componentHandler->endEdit(3);
        } else {
            EditControllerEx1::setParamNormalized(3, value);
            componentHandler->performEdit(3, value);
        }
    }
    void presetEditorActs(ParamValue value) {
        if (!componentHandler) return;
        if (value == 0.25) {
            value_ = 0.9;
            EditControllerEx1::setParamNormalized(1, 0.9);
            componentHandler->restartComponent(kParamValuesChanged);
        } else if (value == 0.5) {
            UString(parameters.getParameter(1)->getInfo().title, 128).assign(STR16("Drive"));
            parameters.addParameter(STR16("Tone"), nullptr, 0, 0.5, ParameterInfo::kCanAutomate, 3);
            componentHandler->restartComponent(kParamTitlesChanged);
        } else if (value == 0.625) {
            for (int32 i = 0; i < kSlots; ++i)
                parameters.addParameter(STR16("Slot"), nullptr, 0, 0, ParameterInfo::kCanAutomate,
                                        static_cast<int32>(kFirstSlot) + i);
            componentHandler->restartComponent(kParamTitlesChanged);
        } else if (value == 0.75) {
            FUnknownPtr<IComponentHandler2> handler(componentHandler);
            if (handler) handler->setDirty(true);
        } else if (value == 1) {
            componentHandler->restartComponent(kReloadComponent);
        }
    }
    void echoNotes(ProcessData& data) {
        if (!data.inputEvents || !data.outputEvents) return;
        auto* out = data.outputEvents;
        for (int32 i = 0; i < data.inputEvents->getEventCount(); ++i) {
            Event in{};
            if (data.inputEvents->getEvent(i, in) != kResultOk) continue;
            Event e = in;
            if (in.type == Event::kNoteOnEvent) {
                e.noteOn.pitch = static_cast<int16>(in.noteOn.pitch + 7);
                out->addEvent(e);
                Event cc{};
                cc.sampleOffset = in.sampleOffset;
                cc.type = Event::kLegacyMIDICCOutEvent;
                cc.midiCCOut = {74, static_cast<int8>(in.noteOn.channel),
                                static_cast<int8>(std::lround(in.noteOn.velocity * 127)), 0};
                out->addEvent(cc);
                Event pressure{};
                pressure.sampleOffset = in.sampleOffset;
                pressure.type = Event::kPolyPressureEvent;
                pressure.polyPressure = {in.noteOn.channel, e.noteOn.pitch, 0.5f, in.noteOn.noteId};
                out->addEvent(pressure);
            } else if (in.type == Event::kNoteOffEvent) {
                e.noteOff.pitch = static_cast<int16>(in.noteOff.pitch + 7);
                out->addEvent(e);
            }
        }
        Event bend{};
        bend.sampleOffset = data.numSamples - 1;
        bend.type = Event::kLegacyMIDICCOutEvent;
        bend.midiCCOut = {kPitchBend, 0, 1, 64};
        out->addEvent(bend);
        static const uint8 sysex[] = {0xf0, 0x7e, 0x7f, 0x06, 0x01, 0xf7};
        Event data_{};
        data_.sampleOffset = data.numSamples - 1;
        data_.type = Event::kDataEvent;
        data_.data = {sizeof(sysex), DataEvent::kMidiSysEx, sysex};
        out->addEvent(data_);
    }
    void watchControllerCall() {
        if (processing_.load(std::memory_order_relaxed) && std::this_thread::get_id() != owner_)
            gControllerCallsOffThread.fetch_add(1, std::memory_order_relaxed);
    }
    bool controller_ = false;
    Kind kind_;
    std::atomic<double> value_, trim_{0.5};
    std::atomic<bool> second_{false};
    ProgramList* programs_ = nullptr;
    std::atomic<bool> processing_{false};
    std::thread::id owner_{};
    std::array<bool, 128> voices_{};
    std::array<double, 128> phase_{};
};

struct Class {
    const FUID& id;
    const char* name;
    Fixture::Kind kind;
    bool controller = false, onlyRealtime = false;
};
const Class kClasses[] = {
    {kGainId, "Test VST3 Gain", Fixture::Gain},
    {kSineId, "Test VST3 Sine", Fixture::Sine},
    {kDelayId, "Test VST3 Latency", Fixture::Delay},
    {kSidechainId, "Test VST3 Sidechain Gain", Fixture::Sidechain},
    {kSeparateId, "Test VST3 Separate Gain", Fixture::Separate},
    {kMultiOutId, "Test VST3 Multi-Out", Fixture::MultiOut},
    {kControllerId, "Test VST3 Gain Controller", Fixture::Gain, true},
    {kAdapterId, "Test VST3 Mono Adapter", Fixture::Adapter},
    {kStatelessId, "Test VST3 Stateless Controller Gain", Fixture::Stateless},
    {kStatelessControllerId, "Test VST3 Stateless Controller", Fixture::Stateless, true},
    {kNoteEchoId, "Test VST3 Note Echo", Fixture::NoteEcho},
    {kSteppedEchoId, "Test VST3 Stepped Echo", Fixture::SteppedEcho},
    {kBareId, "Test VST3 Bare Controller Gain", Fixture::Bare},
    {kBareControllerId, "Test VST3 Bare Controller", Fixture::Bare, true},
    {kPresetsId, "Test VST3 Presets", Fixture::Presets},
    {kQualityId, "Test VST3 Quality", Fixture::Quality},
    {kLiveOnlyId, "Test VST3 Live Only", Fixture::Quality, false, true},
    {kSurroundId, "Test VST3 Surround", Fixture::Surround},
    {kMeterId, "Test VST3 Meter", Fixture::Meter},
    {kProgramsId, "Test VST3 Programs", Fixture::Programs},
    {kBankId, "Test VST3 Bank", Fixture::Bank},
};

class Factory final
    : public U::Implements<U::Directly<IPluginFactory2>, U::Indirectly<IPluginFactory>> {
  public:
    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) override {
        if (!info) return kInvalidArgument;
        *info = PFactoryInfo("Supple Audio", "https://supple.audio", "dev@supple.audio", 0);
        return kResultOk;
    }
    int32 PLUGIN_API countClasses() override { return static_cast<int32>(std::size(kClasses)); }
    tresult PLUGIN_API getClassInfo(int32 index, PClassInfo* info) override {
        if (!info || index < 0 || index >= countClasses()) return kInvalidArgument;
        const Class& c = kClasses[index];
        *info = PClassInfo(c.id, PClassInfo::kManyInstances, category(c), c.name);
        return kResultOk;
    }
    tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2* info) override {
        if (!info || index < 0 || index >= countClasses()) return kInvalidArgument;
        const Class& c = kClasses[index];
        const bool instrument = c.kind == Fixture::Sine || c.kind == Fixture::MultiOut;
        *info = PClassInfo2(c.id, PClassInfo::kManyInstances, category(c), c.name, 0,
                            instrument       ? "Instrument"
                            : c.onlyRealtime ? "Fx|OnlyRT"
                                             : "Fx",
                            "Supple Audio", "1.0", kVstVersionString);
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(FIDString cid, FIDString iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        *obj = nullptr;
        for (const Class& c : kClasses) {
            if (std::memcmp(cid, c.id, 16) != 0) continue;
            auto* made = new Fixture(c.kind, c.controller);
            const auto result = made->queryInterface(iid, obj);
            made->release();
            return result;
        }
        return kNoInterface;
    }

  private:
    static const char* category(const Class& c) {
        return c.controller ? kVstComponentControllerClass : kVstAudioEffectClass;
    }
};
}  // namespace

// The controller-call watch, for the host tests (the module is dlopen'd).
extern "C" int fixtureOffThreadControllerCalls() { return gControllerCallsOffThread.load(); }
extern "C" void fixtureResetOffThreadControllerCalls() { gControllerCallsOffThread.store(0); }

extern "C" bool ModuleEntry(void*) { return true; }
extern "C" bool ModuleExit() { return true; }
extern "C" IPluginFactory* GetPluginFactory() { return new Factory; }

extern "C" int fixtureRemovedHandlerCalls() { return gRunLoopRemovedCalls.load(); }
extern "C" int fixtureTimerCalls() { return gRunLoopTimerCalls.load(); }
extern "C" int fixtureAttachedUnsized() { return gAttachedUnsized.load(); }
extern "C" float fixtureContentScale() { return gContentScale.load(); }
extern "C" int fixtureContentScaleCalls() { return gContentScaleCalls.load(); }
extern "C" int fixtureFdCalls() { return gRunLoopFdCalls.load(); }
extern "C" int fixtureNoteOffs(int id) {
    return id == -1 ? gNoteOffs.load() : id == -2 ? gWildcardOffs.load() : gNoteIdOffs[id].load();
}

// Whether instances made from now on keep their component handler (false lets go of it), and an
// edit through the one that was kept: what the host answers.
extern "C" void fixtureKeepHandler(bool keep) {
    gKeepHandler = keep;
    if (!keep) gKeptHandler = nullptr;
}
extern "C" int fixtureLateEdit() {
    if (!gKeptHandler) return -1;
    gKeptHandler->beginEdit(1);
    const tresult answer = gKeptHandler->performEdit(1, 0.7);
    gKeptHandler->endEdit(1);
    gKeptHandler->restartComponent(kParamValuesChanged);
    return static_cast<int>(answer);
}

extern "C" void fixtureLayoutMode(int mode) { gLayoutMode = mode; }
extern "C" void fixtureUnterminatedText(bool on) { gUnterminatedText = on; }
extern "C" void fixtureProcessAnswer(int answer, int channels) {
    gProcessAnswer = answer;
    gWrittenChannels = channels;
}

#if defined(__APPLE__)
extern "C" bool bundleEntry(void*) { return true; }
extern "C" bool bundleExit() { return true; }
#elif defined(_WIN32)
extern "C" __declspec(dllexport) bool InitDll() { return true; }
extern "C" __declspec(dllexport) bool ExitDll() { return true; }
#endif
