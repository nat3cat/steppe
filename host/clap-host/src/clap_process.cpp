// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The audio thread's side of a CLAP plug-in: the host's events, channels and transport in
// CLAP's form, and the calls that take them.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "clap_backend.h"
#include "clap_thread.h"

namespace supple::host {

namespace {
clap_event_header_t header(std::size_t size, std::uint32_t time, std::uint16_t type) SUPPLE_RT {
    return {static_cast<std::uint32_t>(size), time, CLAP_CORE_EVENT_SPACE_ID, type, 0};
}
clap_beattime beats(double value) SUPPLE_RT {
    return static_cast<clap_beattime>(std::llround(value * CLAP_BEATTIME_FACTOR));
}
clap_sectime seconds(double value) SUPPLE_RT {
    return static_cast<clap_sectime>(std::llround(value * CLAP_SECTIME_FACTOR));
}
}  // namespace

bool ClapBackend::addParam(std::uint32_t time, std::uint32_t id, double value) SUPPLE_RT {
    if (eventCount_ >= events_.size()) return false;
    auto& e = events_[eventCount_++].param;
    e = {};
    e.header = header(sizeof(e), time, CLAP_EVENT_PARAM_VALUE);
    e.param_id = id;
    e.value = value;
    e.note_id = -1;
    e.port_index = e.channel = e.key = -1;
    return true;
}

void ClapBackend::takeQueuedEdits(std::size_t reserve) SUPPLE_RT {
    const std::size_t limit = events_.size() > reserve ? events_.size() - reserve : 0;
    PendingEdits::Change change{};
    while (eventCount_ < limit && edits_.pop(change)) addParam(0, change.id, change.value);
}

void ClapBackend::addNote(const host::Event& event, std::uint32_t time) SUPPLE_RT {
    using Kind = host::Event::Kind;
    Event& e = events_[eventCount_++];
    if (!midiNotes_) {
        e.note = {};
        e.note.header = header(sizeof(e.note), time,
                               event.kind == Kind::NoteOn    ? CLAP_EVENT_NOTE_ON
                               : event.kind == Kind::NoteOff ? CLAP_EVENT_NOTE_OFF
                                                             : CLAP_EVENT_NOTE_CHOKE);
        e.note.note_id = event.noteId;
        e.note.port_index = event.port;
        e.note.channel = event.channel;
        e.note.key = event.key;
        e.note.velocity = event.velocity;
        return;
    }
    // MIDI has no choke: it becomes a note-off without velocity.
    const int status = (event.kind == Kind::NoteOn ? 0x90 : 0x80) | (event.channel & 0x0f);
    const double velocity =
        event.kind == Kind::NoteChoke ? 0 : std::clamp(event.velocity * 127.0 + 0.5, 0.0, 127.0);
    e.midi = {};
    e.midi.header = header(sizeof(e.midi), time, CLAP_EVENT_MIDI);
    e.midi.port_index = static_cast<uint16_t>(event.port);
    e.midi.data[0] = static_cast<std::uint8_t>(status);
    e.midi.data[1] = static_cast<std::uint8_t>(event.key & 0x7f);
    e.midi.data[2] = static_cast<std::uint8_t>(velocity);
}

void ClapBackend::addEvent(const host::Event& event, std::uint32_t frames) SUPPLE_RT {
    using Kind = host::Event::Kind;
    if (eventCount_ >= events_.size()) {
        droppedEvents_.fetch_add(1);
        return;
    }
    const std::uint32_t time = std::min(event.time, frames - 1);
    switch (event.kind) {
        case Kind::Param:
            addParam(time, event.paramId, event.value);
            break;
        case Kind::ParamMod: {
            auto& e = events_[eventCount_++].mod;
            e = {};
            e.header = header(sizeof(e), time, CLAP_EVENT_PARAM_MOD);
            e.param_id = event.paramId;
            e.note_id = event.noteId;
            e.port_index = e.channel = e.key = -1;
            e.amount = event.value;
            break;
        }
        case Kind::NoteExpression: {
            // A port that takes MIDI notes has no expressions, CLAP none past its last id.
            if (midiNotes_ ||
                event.paramId > static_cast<std::uint32_t>(CLAP_NOTE_EXPRESSION_PRESSURE) ||
                !std::isfinite(event.value))
                break;
            auto& e = events_[eventCount_++].expression;
            e = {};
            e.header = header(sizeof(e), time, CLAP_EVENT_NOTE_EXPRESSION);
            e.expression_id = static_cast<clap_note_expression>(event.paramId);
            e.note_id = event.noteId;
            e.port_index = event.port;
            e.channel = event.channel;
            e.key = event.key;
            e.value = event.value;
            break;
        }
        case Kind::NoteOn:
        case Kind::NoteOff:
        case Kind::NoteChoke:
            addNote(event, time);
            break;
        case Kind::Midi: {
            auto& e = events_[eventCount_++].midi;
            e = {};
            e.header = header(sizeof(e), time, CLAP_EVENT_MIDI);
            e.port_index = static_cast<uint16_t>(event.port);
            std::memcpy(e.data, event.midi, sizeof(e.data));
            break;
        }
    }
}

void ClapBackend::connectPorts(const ProcessBlock& block) SUPPLE_RT {
    for (std::size_t p = 0; p < in_.channels.size(); ++p) {
        const float* const* from = nullptr;
        std::uint32_t given = 0;
        if (static_cast<int>(p) == in_.main) {
            from = block.inputs;
            given = block.inputChannels;
        } else if (static_cast<int>(p) == key_ && (!portsActivation_ || keyActive_)) {
            // Without port activation the key may come and go while the plug-in processes: the
            // block says whether there is one.
            from = block.sidechain;
            given = block.sidechainChannels;
        }
        float** channels = in_.channelsOf(p);
        std::uint64_t silent = 0;
        for (std::uint32_t c = 0; c < in_.channels[p]; ++c) {
            const bool have = from && c < given && from[c];
            channels[c] = have ? const_cast<float*>(from[c]) : in_.spareOf(p, c);
            if (!have) silent |= std::uint64_t{1} << (c & 63);
        }
        in_.buffers[p] = {};
        in_.buffers[p].data32 = channels;
        in_.buffers[p].channel_count = in_.channels[p];
        in_.buffers[p].constant_mask = silent;
    }
    // The channels past the main pair, then the other ports', share the block's list (ADR-0020).
    std::uint32_t mainAux = 0, portAux = ports_.outPastPair;
    for (std::size_t p = 0; p < out_.channels.size(); ++p) {
        const bool main = static_cast<int>(p) == out_.main;
        float** channels = out_.channelsOf(p);
        for (std::uint32_t c = 0; c < out_.channels[p]; ++c) {
            float* to = nullptr;
            if (main && c < 2) {
                if (c < block.outputChannels) to = block.outputs[c];
            } else {
                const std::uint32_t aux = (main ? mainAux : portAux)++;
                if (block.auxOutputs && aux < block.auxOutputChannels) to = block.auxOutputs[aux];
            }
            channels[c] = to ? to : out_.spareOf(p, c);
        }
        out_.buffers[p] = {};
        out_.buffers[p].data32 = channels;
        out_.buffers[p].channel_count = out_.channels[p];
    }
}

const clap_event_transport_t* ClapBackend::transportOf(const ProcessBlock& block) SUPPLE_RT {
    if (!block.transport) return nullptr;
    const auto& from = *block.transport;
    auto& to = transport_;
    to = {};
    to.header = header(sizeof(to), 0, CLAP_EVENT_TRANSPORT);
    to.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE |
               CLAP_TRANSPORT_HAS_SECONDS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE;
    if (from.playing) to.flags |= CLAP_TRANSPORT_IS_PLAYING;
    to.song_pos_beats = beats(from.beat);
    to.song_pos_seconds = seconds(from.seconds);
    to.tempo = from.tempo;
    to.bar_start = beats(from.barStartBeat);
    to.bar_number = from.bar;
    to.tsig_num = from.numerator;
    to.tsig_denom = from.denominator;
    if (from.loopActive) {
        to.flags |= CLAP_TRANSPORT_IS_LOOP_ACTIVE;
        to.loop_start_beats = beats(from.loopStartBeat);
        to.loop_end_beats = beats(from.loopEndBeat);
        to.loop_start_seconds = seconds(from.loopStartSeconds);
        to.loop_end_seconds = seconds(from.loopEndSeconds);
    }
    return &to;
}

bool ClapBackend::Key::is(const Key& released) const SUPPLE_RT {
    const auto names = [](std::int32_t one, std::int32_t other)
                           SUPPLE_RT { return one < 0 || other < 0 || one == other; };
    return names(released.port, port) && names(released.channel, channel) &&
           names(released.key, key) && names(released.noteId, noteId);
}

// By what the plug-in is sent, notes or MIDI.
void ClapBackend::followKeys(const clap_event_header_t& event) SUPPLE_RT {
    const auto down = [&](const Key& key) SUPPLE_RT {
        if (keysDown_.size() < kMostKeys) keysDown_.push_back(key);
    };
    const auto silenced = [&](const Key& key) SUPPLE_RT {
        std::erase_if(keysDown_, [&](const Key& held) { return held.is(key); });
    };
    const auto dropLetGo = [&]() SUPPLE_RT {
        const int pedals = sustained_ | sostenuto_;
        std::erase_if(keysDown_, [&](const Key& held) {
            return held.letGo && !(pedals >> std::clamp(held.channel, 0, 15) & 1);
        });
    };
    const auto up = [&](const Key& key) SUPPLE_RT {
        for (Key& held : keysDown_) held.letGo |= held.is(key);
        dropLetGo();
    };
    if (event.type == CLAP_EVENT_NOTE_ON || event.type == CLAP_EVENT_NOTE_OFF ||
        event.type == CLAP_EVENT_NOTE_CHOKE) {
        const auto& note = reinterpret_cast<const clap_event_note_t&>(event);
        const Key key{note.port_index, note.channel, note.key, note.note_id};
        if (event.type == CLAP_EVENT_NOTE_ON) down(key);
        if (event.type == CLAP_EVENT_NOTE_OFF) up(key);
        if (event.type == CLAP_EVENT_NOTE_CHOKE) silenced(key);
        return;
    }
    if (event.type != CLAP_EVENT_MIDI) return;
    const auto& midi = reinterpret_cast<const clap_event_midi_t&>(event);
    const int status = midi.data[0] & 0xf0, channel = midi.data[0] & 0x0f;
    const int first = midi.data[1], second = midi.data[2];
    const Key key{midi.port_index, channel, first, -1}, all{midi.port_index, channel, -1, -1};
    const auto pedal = [&](std::uint16_t& channels, bool pressed) SUPPLE_RT {
        const int bit = 1 << channel;
        channels = static_cast<std::uint16_t>(pressed ? channels | bit : channels & ~bit);
        dropLetGo();
    };
    if (status == 0x90 && second > 0) {
        down(key);
    } else if (status == 0x80 || status == 0x90) {
        up(key);
    } else if (status == 0xb0 && first == 64) {
        pedal(sustained_, second >= 64);
    } else if (status == 0xb0 && first == 66) {
        pedal(sostenuto_, second >= 64);
    } else if (status == 0xb0 && first == 121) {  // all controllers as they were
        pedal(sustained_, false);
        pedal(sostenuto_, false);
    } else if (status == 0xb0 && first == 120) {  // all sound off
        silenced(all);
    } else if (status == 0xb0 && first >= 123) {  // all notes off
        up(all);
    }
}

std::int64_t ClapBackend::steadyTime(const ProcessBlock& block) SUPPLE_RT {
    if (block.steadyTime < 0) return -1;
    const std::int64_t at =
        std::max(steadyFrom_ + static_cast<std::int64_t>(block.leftOut), block.steadyTime);
    steadyFrom_ = at + block.frames;
    return at;
}

Instance::ProcessResult ClapBackend::process(const ProcessBlock& block,
                                             OutputEvents* out) SUPPLE_RT {
    const ClapAudioThread scope;
    eventCount_ = 0;
    flushRequested_.store(false);  // processing flushes too
    takeQueuedEdits(block.events.size());
    for (const host::Event& event : block.events) addEvent(event, block.frames);
    for (std::uint32_t i = 0; i < eventCount_; ++i) followKeys(events_[i].header);
    const std::uint32_t heardUntil = eventCount_ ? events_[eventCount_ - 1].header.time + 1 : 0;
    if (block.stirred) unheardFor_ = 0;

    clap_process_t p{};
    p.steady_time = steadyTime(block);
    p.frames_count = block.frames;
    p.transport = transportOf(block);
    p.in_events = &inEvents_;
    p.out_events = &outEvents_;
    clap_audio_buffer_t mainIn{}, mainOut{};
    if (in_.channels.empty() && out_.channels.empty()) {
        // It describes no ports: the block's channels are one port each way.
        mainIn.data32 = const_cast<float**>(block.inputs);
        mainIn.channel_count = block.inputChannels;
        mainOut.data32 = const_cast<float**>(block.outputs);
        mainOut.channel_count = block.outputChannels;
        if (block.inputChannels) p.audio_inputs = &mainIn;
        if (block.outputChannels) p.audio_outputs = &mainOut;
        p.audio_inputs_count = block.inputChannels ? 1 : 0;
        p.audio_outputs_count = block.outputChannels ? 1 : 0;
    } else {
        connectPorts(block);
        if (!in_.buffers.empty()) p.audio_inputs = in_.buffers.data();
        if (!out_.buffers.empty()) p.audio_outputs = out_.buffers.data();
        p.audio_inputs_count = static_cast<uint32_t>(in_.buffers.size());
        p.audio_outputs_count = static_cast<uint32_t>(out_.buffers.size());
    }
    sink_ = out;
    blockFrames_ = block.frames;
    const clap_process_status status = plugin_->process(plugin_, &p);
    sink_ = nullptr;
    eventCount_ = 0;
    if (!block.askRest) unheardFor_ = quietFor_ = 0;  // nobody has looked
    restsFor_.store(block.askRest ? mayRest(status, block, heardUntil) : 0,
                    std::memory_order_relaxed);
    return status == CLAP_PROCESS_ERROR ? Instance::ProcessResult::Fault
                                        : Instance::ProcessResult::Ok;
}

std::uint64_t ClapBackend::mayRest(clap_process_status answer, const ProcessBlock& block,
                                   std::uint32_t heardUntil) SUPPLE_RT {
    // The frame behind the last at which a channel is louder than `level`, if that is past `until`.
    // Looked for from the end, so that a plug-in that sounds costs one look.
    const auto louder = [&](float level, const float* const* channels, std::uint32_t count,
                            std::uint32_t until) SUPPLE_RT {
        for (std::uint32_t c = 0; channels && c < count; ++c)
            for (std::uint32_t i = block.frames; channels[c] && i > until; --i)
                if (!(std::fabs(channels[c][i - 1]) <= level)) until = i;
        return until;
    };
    heardUntil = louder(0, block.inputs, block.inputChannels, heardUntil);
    heardUntil = louder(0, block.sidechain, block.sidechainChannels, heardUntil);
    constexpr float kQuiet = 1e-6f;  // -120 dBFS
    std::uint32_t playedUntil = louder(kQuiet, block.outputs, block.outputChannels, 0);
    playedUntil = louder(kQuiet, block.auxOutputs, block.auxOutputChannels, playedUntil);
    unheardFor_ = block.frames - heardUntil + (heardUntil ? 0 : unheardFor_);
    quietFor_ = block.frames - playedUntil + (playedUntil ? 0 : quietFor_);
    const std::uint64_t idle = std::min(unheardFor_, quietFor_);
    if (answer == CLAP_PROCESS_SLEEP) return idle;
    // The other two are about what goes on after it was last given something, which a key that is
    // down goes on to. What it holds back it hasn't played yet, however quiet it is.
    if (!keysDown_.empty() || unheardFor_ < delay_) return 0;
    const std::uint64_t since = unheardFor_ - delay_;
    if (answer == CLAP_PROCESS_TAIL) return tail() != UINT32_MAX && since >= tail() ? idle : 0;
    if (answer != CLAP_PROCESS_CONTINUE_IF_NOT_QUIET) return 0;
    // Quiet is a second of it: an oscillator crosses zero and an echo leaves gaps. Where notes are
    // all that it puts out, nothing says how long its next one takes.
    if (ports_.outputsNotes && ports_.out == 0 && ports_.aux.empty()) return 0;
    return std::min(since, quietFor_) >= second_ ? idle : 0;
}

bool ClapBackend::startProcessing() SUPPLE_RT {
    const ClapAudioThread scope;
    return plugin_->start_processing(plugin_);
}

void ClapBackend::stopProcessing() SUPPLE_RT {
    const ClapAudioThread scope;
    plugin_->stop_processing(plugin_);
}

void ClapBackend::reset() SUPPLE_RT {
    const ClapAudioThread scope;
    forgetPlayed();
    plugin_->reset(plugin_);
}

void ClapBackend::forgetPlayed() SUPPLE_RT {
    keysDown_.clear();
    sustained_ = sostenuto_ = 0;
    unheardFor_ = quietFor_ = 0;
    steadyFrom_ = 0;
}

void ClapBackend::flushParams() SUPPLE_RT {
    const ClapAudioThread scope;
    eventCount_ = 0;
    takeQueuedEdits(0);
    if (flushRequested_.exchange(false) || eventCount_) flushEvents();
}

void ClapBackend::flushEvents() SUPPLE_RT {
    if (params_) {
        flushing_ = true;
        params_->flush(plugin_, &inEvents_, &outEvents_);
        flushing_ = false;
    }
    eventCount_ = 0;
}

}  // namespace supple::host
