// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The audio thread's side of a VST3 plug-in.
#include <algorithm>
#include <cmath>

#include "midi_output.h"
#include "vst3_state.h"

namespace supple::host {

bool Vst3Backend::startProcessing() SUPPLE_RT {
    // kNotImplemented means "nothing to do" (the SDK documents it as OK; sfizz returns it).
    const auto result = state_->processor->setProcessing(true);
    const bool started = result == kResultOk || result == Steinberg::kNotImplemented;
    if (started) state_->processingNow.store(true, std::memory_order_release);
    return started;
}
void Vst3Backend::stopProcessing() SUPPLE_RT {
    auto& s = *state_;
    s.processingNow.store(false, std::memory_order_release);
    // Pairs with editorEdit's fence: an edit pushed after it sees the flag
    // down and captures the state itself; one before it is in the queue here.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    s.processor->setProcessing(false);
    // Editor edits it will now not report: their state is captured instead.
    if (s.changes.queued()) {
        s.handler->edited = true;
        s.handler->notifyMain();
    }
}
bool Vst3Backend::processRequested() const SUPPLE_RT {
    return state_->editorRequest.load(std::memory_order_acquire);
}
bool Vst3Backend::takeProcessRequest() SUPPLE_RT {
    return state_->editorRequest.exchange(false, std::memory_order_acq_rel);
}
void Vst3Backend::reset() SUPPLE_RT {
    // A VST3 has no reset: the notes the host delivered and did not end are
    // remembered, and the next process() prepends their note-offs.
    state_->releaseAll = true;
}

namespace {
// One legacy MIDI CC output event as a MIDI 1.0 short message.
bool legacyMidi(const vst::LegacyMIDICCOutEvent& cc, OutputEvent& out) SUPPLE_RT {
    if (cc.channel < 0 || cc.channel > 15 || cc.value < 0 || cc.value2 < 0) return false;
    const auto channel = static_cast<std::uint8_t>(cc.channel);
    const auto value = static_cast<std::uint8_t>(cc.value),
               value2 = static_cast<std::uint8_t>(cc.value2);
    auto message = [&](std::uint8_t status, std::uint8_t d1 = 0, std::uint8_t d2 = 0) {
        return midiout::shortMessage(status, d1, d2, out);
    };
    if (cc.controlNumber < 128) return message(0xb0 | channel, cc.controlNumber, value);
    switch (cc.controlNumber) {
        case vst::kAfterTouch:
            return message(0xd0 | channel, value);
        case vst::kPitchBend:
            return message(0xe0 | channel, value, value2);  // LSB, MSB
        case vst::kCtrlProgramChange:
            return message(0xc0 | channel, value);
        case vst::kCtrlPolyPressure:
            return message(0xa0 | channel, value, value2);  // key, pressure
        case vst::kCtrlQuarterFrame:
            return message(0xf1, value);
        case vst::kSystemSongSelect:
            return message(0xf3, value);
        case vst::kSystemSongPointer:
            return message(0xf2, value, value2);  // LSB, MSB
        case vst::kSystemTuneRequest:
            return message(0xf6);
        case vst::kSystemMidiClockStart:
            return message(0xfa);
        case vst::kSystemMidiClockContinue:
            return message(0xfb);
        case vst::kSystemMidiClockStop:
            return message(0xfc);
        case vst::kSystemActiveSensing:
            return message(0xfe);
        default:  // kSystemCableSelect and unknown numbers: no MIDI 1.0 message
            return false;
    }
}

// The plug-in's note and MIDI output (ADR-0068): note on/off, poly pressure
// and legacy MIDI CC output. Note expressions, data (SysEx), chord and scale
// events have no MIDI 1.0 short message and are counted as unsupported.
void collectNoteOutput(OutputEventList& list, std::uint32_t frames, OutputEvents& out) SUPPLE_RT {
    out.dropped += list.refused;
    const auto count = list.getEventCount();
    for (Steinberg::int32 i = 0; i < count; ++i) {
        vst::Event e{};
        if (list.getEvent(i, e) != kResultOk) continue;
        OutputEvent event{};
        bool mapped = false;
        switch (e.type) {
            case vst::Event::kNoteOnEvent:
                mapped = midiout::note(OutputEvent::Kind::NoteOn, e.busIndex, e.noteOn.channel,
                                       e.noteOn.pitch, e.noteOn.noteId,
                                       static_cast<double>(e.noteOn.velocity), event);
                break;
            case vst::Event::kNoteOffEvent:
                mapped = midiout::note(OutputEvent::Kind::NoteOff, e.busIndex, e.noteOff.channel,
                                       e.noteOff.pitch, e.noteOff.noteId,
                                       static_cast<double>(e.noteOff.velocity), event);
                break;
            case vst::Event::kPolyPressureEvent: {
                const auto& p = e.polyPressure;
                std::uint8_t amount = 0;
                mapped = p.channel >= 0 && p.channel < 16 && p.pitch >= 0 && p.pitch < 128 &&
                         midiout::seven(static_cast<double>(p.pressure), amount) &&
                         midiout::shortMessage(static_cast<std::uint8_t>(0xa0 | p.channel),
                                               static_cast<std::uint8_t>(p.pitch), amount, event);
                event.noteId = p.noteId;
                break;
            }
            case vst::Event::kLegacyMIDICCOutEvent:
                mapped = legacyMidi(e.midiCCOut, event);
                break;
            default:
                break;
        }
        if (!mapped || e.busIndex < 0 || e.busIndex > 0x7fff) {
            ++out.unsupported;
            continue;
        }
        event.port = static_cast<std::int16_t>(e.busIndex);
        event.time = midiout::blockTime(e.sampleOffset, frames);
        if (out.count == out.storage.size()) {
            ++out.dropped;
            continue;
        }
        out.storage[out.count++] = event;
    }
}
}  // namespace

Instance::ProcessResult Vst3Backend::process(const ProcessBlock& block,
                                             OutputEvents* out) SUPPLE_RT {
    auto& s = *state_;
    s.inputChanges.clear();
    s.outputChanges.clear();
    s.inputEvents.clear();
    s.outputEvents.reset();
    auto addNormalized = [&](std::uint32_t id, double value, std::uint32_t time) {
        Steinberg::int32 queueIndex = 0;
        auto* q = s.inputChanges.addParameterData(id, queueIndex);
        if (!q) {
            s.dropped.fetch_add(1);
            return;
        }
        Steinberg::int32 index = 0;
        if (q->addPoint(static_cast<Steinberg::int32>(time), value, index) != kResultOk)
            s.dropped.fetch_add(1);
    };
    // Everything here is already normalized: setParam() converted on the main
    // thread and the engine's param events arrive normalized for a VST3 (its
    // automation lanes compile into the normalized domain, Instance::
    // paramsNormalized()). No edit-controller call happens on this thread: the
    // controller is not the processor, is not real-time safe, and the host
    // calls it from the main thread only.
    // The editor's gestures and values go out after what the processor reports in this block: its
    // report of the lanes' values stays outside them (an echo, dropped), and a gesture's last
    // value is the hand's.
    s.editorOutputs = 0;
    const auto endBegun = [&] {
        for (std::size_t k = 0; k < s.begunCount; ++k)
            if (s.editorOutputs < s.editorOutput.size())
                s.editorOutput[s.editorOutputs++] = {.kind = OutputEvent::Kind::GestureEnd,
                                                     .time = 0,
                                                     .paramId = s.begun[k],
                                                     .noteId = -1};
        s.begunCount = 0;
    };
    // End requests are read for each change: one pushed after a request is
    // popped only once the request is visible (release, then acquire), and
    // once it is, every change pushed before it is too.
    PendingEdits::Change change{};
    std::uint64_t request = 0;
    for (;;) {
        if (s.editorOutputs + s.begunCount + 1 >= s.editorOutput.size()) {
            // Full for this block: the rest waits, and asks for the next.
            if (s.changes.queued() || s.endRequests.peek(request))
                s.editorRequest.store(true, std::memory_order_release);
            break;
        }
        if (!s.changes.pop(change)) {
            if (!s.endRequests.peek(request)) break;
            if (!s.changes.pop(change)) {  // nothing queued before it is left
                endBegun();
                s.endRequests.consume();
                continue;
            }
        }
        while (s.endRequests.peek(request) && change.sequence >= request) {
            endBegun();
            s.endRequests.consume();
        }
        if (change.kind == PendingEdits::Value || change.kind == PendingEdits::Edited)
            addNormalized(change.id, change.value, 0);
        if (change.kind == PendingEdits::Value) continue;
        const OutputEvent e{
            .kind = change.kind == PendingEdits::Begin ? OutputEvent::Kind::GestureBegin
                    : change.kind == PendingEdits::End ? OutputEvent::Kind::GestureEnd
                                                       : OutputEvent::Kind::ParamValue,
            .time = 0,
            .paramId = change.id,
            .value = change.value,
            .noteId = -1};
        if (s.editorOutputs < s.editorOutput.size()) s.editorOutput[s.editorOutputs++] = e;
        if (change.kind == PendingEdits::Begin && s.begunCount < s.begun.size())
            s.begun[s.begunCount++] = change.id;
        else if (change.kind == PendingEdits::End)
            for (std::size_t k = 0; k < s.begunCount; ++k)
                if (s.begun[k] == change.id) {
                    s.begun[k] = s.begun[--s.begunCount];
                    break;
                }
    }
    // What the processor reports for a parameter the editor moved in this
    // block is that edit repeated: with no lane
    // sending, it would be a second, gestureless edit, and inside a drag a
    // second point for each move.
    const auto editorMoved = [&](vst::ParamID id) {
        for (std::size_t k = 0; k < s.editorOutputs; ++k)
            if (s.editorOutput[k].paramId == id &&
                s.editorOutput[k].kind == OutputEvent::Kind::ParamValue)
                return true;
        return false;
    };
    auto endNotes = [&](std::int16_t port, std::int16_t channel, std::int16_t key, std::int32_t id,
                        std::uint32_t time, float velocity) {
        if (port != -1 && port != 0) return true;
        for (auto& note : s.sounding) {
            if (!note.count || (channel != -1 && channel != note.channel) ||
                (key != -1 && key != note.key) || (id != -1 && id != note.id))
                continue;
            while (note.count) {
                vst::Event off{};
                off.busIndex = 0;
                off.sampleOffset = static_cast<Steinberg::int32>(time);
                off.type = vst::Event::kNoteOffEvent;
                off.noteOff = {note.channel, note.key, velocity, note.id, 0};
                if (s.inputEvents.addEvent(off) != kResultOk) {
                    s.dropped.fetch_add(1);
                    return false;
                }
                --note.count;
            }
        }
        return true;
    };
    if (s.releaseAll) s.releaseAll = !endNotes(-1, -1, -1, -1, 0, 0);
    for (const auto& incoming : block.events) {
        Event event = incoming;
        if (event.kind == Event::Kind::Midi && event.midi[1] < 128 && event.midi[2] < 128) {
            const auto status = event.midi[0] & 0xf0;
            if (status == 0x80 || status == 0x90) {
                event.kind =
                    status == 0x90 && event.midi[2] ? Event::Kind::NoteOn : Event::Kind::NoteOff;
                event.port = 0;
                event.channel = event.midi[0] & 15;
                event.key = event.midi[1];
                event.noteId = -1;
                event.velocity = event.midi[2] / 127.0;
            }
        }
        const auto time = std::min(event.time, block.frames ? block.frames - 1 : 0u);
        // VST3 has no modulation; its note expressions are not offered.
        if (event.kind == Event::Kind::ParamMod || event.kind == Event::Kind::NoteExpression)
            continue;
        if (event.kind == Event::Kind::Param) {
            addNormalized(event.paramId, event.value, time);
            continue;
        }
        if (event.kind == Event::Kind::Midi) {
            if (event.midi[1] >= 128 || event.midi[2] >= 128) {
                s.dropped.fetch_add(1);
                continue;
            }
            const auto channel = event.midi[0] & 15;
            const auto type = event.midi[0] & 0xf0;
            int control = -1;
            double normalized = 0;
            if (type == 0xb0) {
                control = event.midi[1];
                normalized = event.midi[2] / 127.0;
            } else if (type == 0xe0) {
                control = vst::kPitchBend;
                normalized = (event.midi[1] | (event.midi[2] << 7)) / 16383.0;
            } else if (type == 0xd0) {
                control = vst::kAfterTouch;
                normalized = event.midi[1] / 127.0;
            }
            if (control >= 0) {
                const auto target = s.midiParams[channel][static_cast<std::size_t>(control)];
                if (target != vst::kNoParamId) addNormalized(target, normalized, time);
            }
            continue;
        }
        if (event.channel < -1 || event.channel >= 16 || event.key < -1 || event.key >= 128 ||
            event.port < -1 || event.noteId < -1 || !std::isfinite(event.velocity)) {
            s.dropped.fetch_add(1);
            continue;
        }
        if (event.kind != Event::Kind::NoteOn) {
            (void)endNotes(event.port, event.channel, event.key, event.noteId, time,
                           static_cast<float>(event.velocity));
            continue;
        }
        if (event.port != 0 || event.channel < 0 || event.key < 0) {
            s.dropped.fetch_add(1);
            continue;
        }
        auto note = std::find_if(s.sounding.begin(), s.sounding.end(), [&](const auto& n) {
            return n.count && n.channel == event.channel && n.key == event.key &&
                   n.id == event.noteId;
        });
        if (note == s.sounding.end())
            note = std::find_if(s.sounding.begin(), s.sounding.end(),
                                [](const auto& n) { return n.count == 0; });
        if (note == s.sounding.end() || note->count == UINT32_MAX) {
            s.dropped.fetch_add(1);
            continue;
        }
        vst::Event e{};
        e.busIndex = 0;
        e.sampleOffset = static_cast<Steinberg::int32>(time);
        e.type = vst::Event::kNoteOnEvent;
        e.noteOn = {event.channel, event.key, 0, static_cast<float>(event.velocity), 0,
                    event.noteId};
        if (s.inputEvents.addEvent(e) != kResultOk) {
            s.dropped.fetch_add(1);
        } else {
            note->channel = event.channel;
            note->key = event.key;
            note->id = event.noteId;
            ++note->count;
        }
    }
    // An out-of-place output channel starts silent, so one the plug-in leaves
    // unwritten, whole or in part (kResultFalse is no error), is not the
    // buffer's last block; one that is also an input (in place) keeps it.
    const auto clearOutput = [&](float* channel) {
        for (std::uint32_t c = 0; block.inputs && c < block.inputChannels; ++c)
            if (block.inputs[c] == channel) return;
        for (std::uint32_t c = 0; block.sidechain && c < block.sidechainChannels; ++c)
            if (block.sidechain[c] == channel) return;
        if (channel) std::fill_n(channel, block.frames, 0.0f);
    };
    // Main bus 0: the host's channels, then silence (input) or scratch (output)
    // up to the width the plug-in settled on, so the bus never reaches past the
    // host's channel array.
    if (!s.inBuses.empty()) {
        const std::uint32_t have = std::min(block.inputChannels, ports_.in);
        for (std::uint32_t c = 0; c < ports_.in; ++c)
            s.mainIn[c] = c < have && block.inputs[c] ? const_cast<float*>(block.inputs[c])
                                                      : s.padIn.data();
        s.inBuses[0].numChannels = static_cast<Steinberg::int32>(ports_.in);
        s.inBuses[0].channelBuffers32 = s.mainIn.data();
        s.inBuses[0].silenceFlags = 0;
    }
    if (!s.outBuses.empty()) {
        const std::uint32_t have = std::min(block.outputChannels, ports_.out);
        for (std::uint32_t c = 0; c < have; ++c) {
            s.mainOut[c] = block.outputs[c];
            clearOutput(block.outputs[c]);
        }
        for (std::uint32_t c = have; c < ports_.out; ++c) s.mainOut[c] = s.padOut.data();
        s.outBuses[0].numChannels = static_cast<Steinberg::int32>(ports_.out + ports_.outPastPair);
        s.outBuses[0].channelBuffers32 = s.mainOut.data();
    }
    // Auxiliary outputs: the block's, then scratch (ADR-0020). The main bus's own channels past
    // its pair are the first of them.
    for (std::size_t c = 0; c < s.outAuxPointers.size(); ++c) {
        const bool given = block.auxOutputs && c < block.auxOutputChannels;
        s.outAuxPointers[c] = given ? block.auxOutputs[c] : s.outAuxScratch[c];
        if (given) clearOutput(block.auxOutputs[c]);
        if (c < ports_.outPastPair) s.mainOut[ports_.out + c] = s.outAuxPointers[c];
    }
    for (std::size_t b = 1; b < s.inBuses.size(); ++b) {  // silent auxiliary inputs
        s.inBuses[b].channelBuffers32 = s.silentIn[b];
        s.inBuses[b].silenceFlags = ~0ull;
    }
    if (s.keyActive && block.sidechain && block.sidechainChannels > 0) {
        auto& key = s.inBuses[static_cast<std::size_t>(s.keyBus)];
        for (std::size_t c = 0; c < s.keyPointers.size(); ++c)
            s.keyPointers[c] = c < block.sidechainChannels ? const_cast<float*>(block.sidechain[c])
                                                           : key.channelBuffers32[c];
        key.channelBuffers32 = s.keyPointers.data();
        key.silenceFlags = 0;
    }
    vst::ProcessContext context{};
    context.sampleRate = s.rate;
    if (block.transport) {
        const auto& t = *block.transport;
        context.state = vst::ProcessContext::kTempoValid | vst::ProcessContext::kTimeSigValid |
                        vst::ProcessContext::kProjectTimeMusicValid |
                        vst::ProcessContext::kBarPositionValid;
        if (t.playing) context.state |= vst::ProcessContext::kPlaying;
        if (t.loopActive)
            context.state |= vst::ProcessContext::kCycleActive | vst::ProcessContext::kCycleValid;
        context.tempo = t.tempo;
        context.timeSigNumerator = t.numerator;
        context.timeSigDenominator = t.denominator;
        context.projectTimeMusic = t.beat;
        context.barPositionMusic = t.barStartBeat;
        context.cycleStartMusic = t.loopStartBeat;
        context.cycleEndMusic = t.loopEndBeat;
        context.projectTimeSamples = static_cast<Steinberg::int64>(t.seconds * s.rate);
    } else
        context.projectTimeSamples = block.steadyTime;
    vst::ProcessData data;
    data.processMode = s.processMode;
    data.numSamples = static_cast<Steinberg::int32>(block.frames);
    data.numInputs = static_cast<Steinberg::int32>(s.inBuses.size());
    data.numOutputs = static_cast<Steinberg::int32>(s.outBuses.size());
    data.inputs = s.inBuses.empty() ? nullptr : s.inBuses.data();
    data.outputs = s.outBuses.empty() ? nullptr : s.outBuses.data();
    data.inputParameterChanges = &s.inputChanges;
    data.outputParameterChanges = &s.outputChanges;
    data.inputEvents = &s.inputEvents;
    data.outputEvents = &s.outputEvents;
    data.processContext = &context;
    // kResultFalse is no failure: plug-ins return it with valid audio.
    const Steinberg::tresult result = s.processor->process(data);
    // A plug-in that settled on a narrower output bus than the host passes
    // writes only its own channels: the host clears the rest, so a persistent
    // buffer cannot repeat the previous block.
    for (std::uint32_t c = std::min(block.outputChannels, ports_.out); c < block.outputChannels;
         ++c)
        std::fill_n(block.outputs[c], block.frames, 0.0f);
    const auto push = [&](const OutputEvent& e) {
        if (out->count == out->storage.size())
            ++out->dropped;
        else
            out->storage[out->count++] = e;
    };
    if (out) {
        for (Steinberg::int32 i = 0; i < s.outputChanges.getParameterCount(); ++i) {
            auto* q = s.outputChanges.getParameterData(i);
            if (!q || editorMoved(q->getParameterId())) continue;
            for (Steinberg::int32 j = 0; j < q->getPointCount(); ++j) {
                Steinberg::int32 offset;
                double value;
                if (q->getPoint(j, offset, value) != kResultOk) continue;
                if (out->count == out->storage.size()) {
                    ++out->dropped;
                    continue;
                }
                // The normalized value, as the plug-in reported it: a
                // main-thread consumer converts with Instance::plainParam()
                // when paramsNormalized() (nothing consumes these yet).
                out->storage[out->count++] = {.kind = OutputEvent::Kind::ParamValue,
                                              .time = static_cast<std::uint32_t>(offset),
                                              .paramId = q->getParameterId(),
                                              .value = value,
                                              .noteId = -1};
            }
        }
        for (std::size_t i = 0; i < s.editorOutputs; ++i) push(s.editorOutput[i]);
        collectNoteOutput(s.outputEvents, block.frames, *out);
    }
    return result == kResultOk || result == kResultFalse ? Instance::ProcessResult::Ok
                                                         : Instance::ProcessResult::Fault;
}

}  // namespace supple::host
