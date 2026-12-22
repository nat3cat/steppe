// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// CLAP events, in the engine's terms and back.
#pragma once

#include <algorithm>
#include <cstdint>

#include <clap/clap.h>

#include "core/Engine.h"

namespace supple::plugin {

// Feeds the engine CLAP's input events in order, translated and filtered.
// Parameter values are taken as global: nothing here declares per-note
// automation, so a host may not send any. Modulation addressed to notes goes
// to the processor's noteModulation() for a parameter marked
// polyModulatable(), and is dropped for any other. Nor may a host set an
// output parameter, which is read-only. Notes, MIDI and expressions reach a
// plugin that takes notes; the rest drop them.
class ClapEvents {
  public:
    // `notes`: the plugin takes notes and MIDI.
    ClapEvents(const ParamTable& params, bool notes, const clap_input_events_t* in)
        : params_(params), notes_(notes), in_(in), count_(in ? in->size(in) : 0) {}

    bool next(EngineEvent& e) {
        while (index_ < count_) {
            const clap_event_header_t* h = in_->get(in_, index_++);
            if (!h || h->size < sizeof(clap_event_header_t)) continue;
            if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
            e = EngineEvent{};
            e.time = h->time;
            switch (h->type) {
                case CLAP_EVENT_PARAM_VALUE: {
                    if (h->size < sizeof(clap_event_param_value_t)) continue;
                    const auto* v = reinterpret_cast<const clap_event_param_value_t*>(h);
                    e.index = params_.indexOf(v->param_id);
                    if (e.index < 0 || params_.at(static_cast<size_t>(e.index)).isOutput()) continue;
                    e.type = EngineEvent::Type::Value;
                    e.value = v->value;
                    return true;
                }
                case CLAP_EVENT_PARAM_MOD: {
                    if (h->size < sizeof(clap_event_param_mod_t)) continue;
                    const auto* m = reinterpret_cast<const clap_event_param_mod_t*>(h);
                    e.index = params_.indexOf(m->param_id);
                    if (e.index < 0 || params_.at(static_cast<size_t>(e.index)).isOutput()) continue;
                    e.value = m->amount;
                    if (m->note_id == -1 && m->port_index == -1 && m->channel == -1 && m->key == -1) {
                        e.type = EngineEvent::Type::Modulation;
                        return true;
                    }
                    if (!params_.at(static_cast<size_t>(e.index)).is(pflag::kPolyMod)) continue;
                    e.type = EngineEvent::Type::NoteModulation;
                    e.address = NoteAddress{m->note_id, m->port_index, m->channel, m->key};
                    return true;
                }
                case CLAP_EVENT_NOTE_EXPRESSION: {
                    if (h->size < sizeof(clap_event_note_expression_t)) continue;
                    if (!notes_) continue;
                    const auto* x = reinterpret_cast<const clap_event_note_expression_t*>(h);
                    if (x->expression_id < CLAP_NOTE_EXPRESSION_VOLUME || x->expression_id > CLAP_NOTE_EXPRESSION_PRESSURE)
                        continue;
                    e.type = EngineEvent::Type::Expression;
                    e.expression = static_cast<NoteExpression::Type>(x->expression_id);
                    e.address = NoteAddress{x->note_id, x->port_index, x->channel, x->key};
                    e.value = x->value;
                    return true;
                }
                case CLAP_EVENT_NOTE_ON:
                case CLAP_EVENT_NOTE_OFF:
                case CLAP_EVENT_NOTE_CHOKE: {
                    if (h->size < sizeof(clap_event_note_t)) continue;
                    if (!notes_) continue;
                    const auto* n = reinterpret_cast<const clap_event_note_t*>(h);
                    e.type = EngineEvent::Type::Note;
                    e.note.type = h->type == CLAP_EVENT_NOTE_ON    ? NoteEvent::Type::On
                                  : h->type == CLAP_EVENT_NOTE_OFF ? NoteEvent::Type::Off
                                                                   : NoteEvent::Type::Choke;
                    e.note.key = n->key;
                    e.note.channel = n->channel;
                    e.note.port = n->port_index;
                    e.note.noteId = n->note_id;
                    e.note.velocity = std::clamp(n->velocity, 0.0, 1.0);
                    return true;
                }
                case CLAP_EVENT_MIDI: {
                    if (h->size < sizeof(clap_event_midi_t)) continue;
                    if (!notes_) continue;
                    const auto* m = reinterpret_cast<const clap_event_midi_t*>(h);
                    const uint8_t status = m->data[0] & 0xF0;
                    if (status >= 0xA0 && status <= 0xE0) {
                        // Controllers, pitch bend, pressure, program changes.
                        e.type = EngineEvent::Type::Midi;
                        e.midi = MidiMessage::make(status, m->data[0] & 0x0F, m->data[1], m->data[2]);
                        e.midi.port = static_cast<int16_t>(m->port_index);
                        return true;
                    }
                    if (status != 0x90 && status != 0x80) continue;
                    e.type = EngineEvent::Type::Note;
                    e.note.type = status == 0x90 && m->data[2] > 0 ? NoteEvent::Type::On : NoteEvent::Type::Off;
                    e.note.key = static_cast<int16_t>(m->data[1] & 0x7F);
                    e.note.channel = static_cast<int16_t>(m->data[0] & 0x0F);
                    e.note.port = static_cast<int16_t>(m->port_index);
                    e.note.velocity = (m->data[2] & 0x7F) / 127.0;
                    return true;
                }
                default: continue;
            }
        }
        return false;
    }

  private:
    const ParamTable& params_;
    bool notes_;
    const clap_input_events_t* in_;
    uint32_t count_;
    uint32_t index_ = 0;
};

// The host's transport at the start of the block.
inline Transport transportOf(const clap_event_transport_t& in) {
    Transport t;
    t.playing = (in.flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
    t.hasTempo = (in.flags & CLAP_TRANSPORT_HAS_TEMPO) != 0;
    t.tempo = in.tempo;
    t.hasBeats = (in.flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) != 0;
    t.beats = static_cast<double>(in.song_pos_beats) / CLAP_BEATTIME_FACTOR;
    t.barStart = static_cast<double>(in.bar_start) / CLAP_BEATTIME_FACTOR;
    t.timeSigNumerator = in.tsig_num;
    t.timeSigDenominator = in.tsig_denom;
    return t;
}

// An empty event for the host.
template <class Event>
Event outEvent(int type, uint32_t time) {
    Event e{};
    e.header.size = sizeof(e);
    e.header.time = time;
    e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    e.header.type = static_cast<uint16_t>(type);
    return e;
}

// A parameter's value, for every note.
inline clap_event_param_value_t valueEvent(clap_id id, double value, uint32_t time) {
    auto e = outEvent<clap_event_param_value_t>(CLAP_EVENT_PARAM_VALUE, time);
    e.param_id = id;
    e.note_id = -1;
    e.port_index = e.channel = e.key = -1;
    e.value = value;
    return e;
}

}  // namespace supple::plugin
