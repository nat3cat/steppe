// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// When a VST3 has its host restart it. kLatencyChanged and kIoChanged make a
// host deactivate the plug-in and activate it again, which cuts off what it
// plays. A plug-in's tail follows its parameters and its notes, so it changes
// while the plug-in plays, and VST3 has no word for that: a host reads
// getTailSamples() when it wants to know. This plays a note, turns every
// parameter that can be automated, lets the plug-in fall silent and watches
// what it asks for: nothing. Then it turns a parameter that needs a restart, as
// one that changes the latency does, and expects one.
//
// Linux only, like vst3-unload: it opens the module with dlopen.
#include <chrono>
#include <cmath>
#include <set>
#include <thread>

#include "vst3_host.h"

using namespace Steinberg;
using namespace vst3_host;

namespace {

constexpr int kBlock = 256;
constexpr double kRate = 48000.0;

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("  %-72s %s\n", what, ok ? "ok" : "FAIL");
    if (!ok) ++failures;
}

struct Player {
    explicit Player(Vst3Module& module) : v(module) {}

    bool start() {
        if (!v.processor || !v.controller) return false;
        v.controller->setComponentHandler(&handler);
        (void)v.arrange(Vst::SpeakerArr::kStereo);
        Vst::ProcessSetup setup{Vst::kRealtime, Vst::kSample32, kBlock, kRate};
        for (const Vst::BusDirection dir : {Vst::kInput, Vst::kOutput}) {
            auto& buses = dir == Vst::kInput ? in : out;
            for (int32 b = 0; b < v.buses(Vst::kAudio, dir); ++b) {
                v.component->activateBus(Vst::kAudio, dir, b, true);
                Bus bus;
                bus.samples.assign(static_cast<size_t>(v.bus(Vst::kAudio, dir, b).channelCount),
                                   std::vector<float>(kBlock));
                buses.push_back(std::move(bus));
            }
        }
        if (v.processor->setupProcessing(setup) != kResultOk || v.component->setActive(true) != kResultOk)
            return false;
        v.processor->setProcessing(true);
        return true;
    }
    void stop() {
        v.processor->setProcessing(false);
        v.component->setActive(false);
        v.controller->setComponentHandler(nullptr);
    }

    void play(int blocks, bool sound, EventList* events = nullptr, ParameterChanges* changes = nullptr) {
        for (int n = 0; n < blocks; ++n) {
            EventList none, sent;
            ParameterChanges unchanged, outChanges;
            for (auto& bus : in)
                for (auto& c : bus.samples)
                    for (int i = 0; i < kBlock; ++i)
                        c[static_cast<size_t>(i)] =
                            sound ? 0.3f * std::sin(0.03f * static_cast<float>(n * kBlock + i)) : 0.0f;
            std::vector<Vst::AudioBusBuffers> ins = buffers(in), outs = buffers(out);
            Vst::ProcessData data{};
            data.processMode = Vst::kRealtime;
            data.symbolicSampleSize = Vst::kSample32;
            data.numSamples = kBlock;
            data.numInputs = static_cast<int32>(ins.size());
            data.numOutputs = static_cast<int32>(outs.size());
            data.inputs = ins.empty() ? nullptr : ins.data();
            data.outputs = outs.empty() ? nullptr : outs.data();
            data.inputEvents = events && n == 0 ? events : &none;
            data.outputEvents = &sent;
            data.inputParameterChanges = changes && n == 0 ? changes : &unchanged;
            data.outputParameterChanges = &outChanges;
            if (v.processor->process(data) != kResultOk) processed = false;
            tails.insert(v.processor->getTailSamples());
        }
    }
    void note(bool on) {
        if (v.buses(Vst::kEvent, Vst::kInput) == 0) return play(1, true);
        EventList events;
        Vst::Event e{};
        e.type = on ? Vst::Event::kNoteOnEvent : Vst::Event::kNoteOffEvent;
        if (on) e.noteOn = {0, 60, 0.0f, 0.8f, 0, 1};
        else e.noteOff = {0, 60, 0.0f, 1, 0.0f};
        events.addEvent(e);
        play(1, true, &events);
    }
    void turn(Vst::ParamID id, double value) {
        ParameterChanges changes;
        int32 index = 0, at = 0;
        changes.addParameterData(id, index)->addPoint(0, value, at);
        play(1, true, nullptr, &changes);
    }

    ComponentHandler handler;  // before the instance, which knows it until it ends
    Vst3Instance v;
    std::set<uint32> tails;  // every one it reported
    bool processed = true;

  private:
    struct Bus {
        std::vector<std::vector<float>> samples;
        std::vector<float*> channels;
    };
    static std::vector<Vst::AudioBusBuffers> buffers(std::vector<Bus>& buses) {
        std::vector<Vst::AudioBusBuffers> all(buses.size());
        for (size_t b = 0; b < buses.size(); ++b) {
            buses[b].channels.clear();
            for (auto& c : buses[b].samples) buses[b].channels.push_back(c.data());
            all[b].numChannels = static_cast<int32>(buses[b].channels.size());
            all[b].channelBuffers32 = buses[b].channels.data();
        }
        return all;
    }
    std::vector<Bus> in, out;
};

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: vst3-restart-tests <module.so>\n");
        return 2;
    }
    Vst3Module module(argv[1]);
    if (!module.factory) return check(false, "the VST3 module loads and has an audio effect class"), 1;
    Player p(module);
    if (!p.start()) return check(false, "it starts"), 1;
    p.play(4, false);

    // The parameters that stand for MIDI controllers.
    std::set<Vst::ParamID> controllers;
    Vst::ParamID id = 0;
    for (int16 channel = 0; p.v.midi && channel < 16; ++channel)
        for (int16 number = 0; number < Vst::kCountCtrlNumber; ++number)
            if (p.v.midi->getMidiControllerAssignment(0, channel, number, id) == kResultOk) controllers.insert(id);
    std::vector<Vst::ParameterInfo> automated, others;
    for (int32 i = 0; i < p.v.controller->getParameterCount(); ++i) {
        Vst::ParameterInfo info{};
        if (p.v.controller->getParameterInfo(i, info) != kResultOk) continue;
        if (controllers.count(info.id)) continue;
        using Flags = Vst::ParameterInfo;
        if (info.flags & (Flags::kIsReadOnly | Flags::kIsHidden | Flags::kIsBypass)) continue;
        (info.flags & Flags::kCanAutomate ? automated : others).push_back(info);
    }

    p.note(true);
    p.play(20, true);
    for (const auto& info : automated)
        for (const double value : {1.0, 0.0, info.defaultNormalizedValue}) p.turn(info.id, value);
    p.note(false);
    p.play(static_cast<int>(20 * kRate) / kBlock, false);  // most have let go of their notes by then
    std::printf("  %zu parameters turned, %zu tails reported\n", automated.size(), p.tails.size());

    // The requests go to the host from an idle thread, one after another. So
    // whatever was asked for has arrived with a restart that is asked for last.
    using namespace std::chrono_literals;
    bool restarted = false;
    for (const auto& info : others) {
        const int before = p.handler.restarts - p.handler.latencies;
        const double now = p.v.controller->getParamNormalized(info.id);
        p.turn(info.id, now < 0.5 ? 1.0 : 0.0);
        // Half a minute: only one that asks for nothing takes it.
        for (int n = 0; n < 3000 && !restarted; ++n) {
            p.play(1, false);
            std::this_thread::sleep_for(10ms);
            restarted = p.handler.restarts - p.handler.latencies > before;
        }
        if (restarted) break;
    }
    if (others.empty()) std::this_thread::sleep_for(500ms);  // nothing to wait for
    check(p.processed, "every block is processed");
    check(others.empty() || restarted, others.empty() ? "(no parameter of it needs a restart)"
                                                      : "a parameter that needs a restart asks for one");
    const int unasked = p.handler.restarts - (restarted ? 1 : 0);
    if (unasked) std::printf("     %d restarts, %d of them for the latency\n", unasked, p.handler.latencies.load());
    check(unasked == 0, "nothing else does, whatever becomes of its tail");
    p.stop();
    std::printf("\n%s\n", failures == 0 ? "all checks passed" : "FAILURES PRESENT");
    return failures == 0 ? 0 : 1;
}
