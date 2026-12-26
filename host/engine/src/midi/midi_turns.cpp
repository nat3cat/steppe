// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/midi_turns.h"
#include <algorithm>
#include "supple/clap/semantic_params.h"
#include "supple/engine/app.h"
#include "supple/engine/music.h"
#include "supple/model/env_curve.h"
#include "supple/model/schemas.h"
#include "supple/params/params.h"

namespace supple::engine::detail {
TurnParams turnParams(const json::Value& schema, std::span<const host::ParamInfo> list) {
    TurnParams result;
    const auto* entries = schema.find("params");
    if (!entries || !entries->isObject()) return result;
    for (const auto& entry : entries->asObject()) {
        auto desc = params::fromDescription(entry.key, entry.value);
        if (!desc) continue;
        const auto& spec = (*desc)->spec;
        if (spec.type != params::Type::Float || spec.curve.kind != params::CurveKind::Linear)
            continue;
        for (const auto& param : list)
            if (param.id == spec.id && param.min == 0 && param.max == 1 &&
                (param.flags & CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID))
                result.emplace(midi::Knob{entry.key, std::string(spec.name), spec.min, spec.max},
                               TurnParam{param.id, spec.def});
    }
    return result;
}

namespace {
// A generated instrument in a rack that the track's notes play. A cable
// carries pitch and gate but not the note, so a turn cannot reach its voice.
const model::FxInstance* rackVoice(const model::Session& s, model::Id track) {
    std::set<model::Id> racks;
    const auto follow = [&](model::Id module) { racks.insert(s.modules.find(module)->rack); };
    for (const auto& entry : s.modules) {
        const auto& m = *entry.value;
        if (m.type == model::kNotesModule && !m.sourceOff &&
            m.source.value_or(s.racks.find(m.rack)->track) == track)
            follow(entry.id);
    }
    for (const auto& entry : s.routes) {
        const auto& r = *entry.value;
        if (!r.midi || r.mute || r.from.track != track) continue;
        if (r.to.module) follow(*r.to.module);
        if (r.to.track)
            for (auto module : model::midiFollowers(s, *r.to.track, track)) follow(module);
    }
    for (const auto& entry : s.modules) {
        const auto& m = *entry.value;
        if (!m.fx || !racks.contains(m.rack)) continue;
        const auto* fx = s.fx.find(*m.fx);
        if (isMusicInstrument(fx->plugin)) return fx;
    }
    return nullptr;
}

TurnPath chainPlayers(EngineApp& app, const model::Session& s, model::Id track, model::Id take) {
    TurnPath result;
    const auto& tc = s.takes.find(take)->chain;
    const auto& chain = s.tracks.find(track)->chain;
    // Ordinary piano rolls never need to load a plug-in for this query.
    const auto generated = [&](model::Id id) { return isMusicInstrument(s.fx.find(id)->plugin); };
    auto remaining = std::count_if(tc.begin(), tc.end(), generated) +
                     std::count_if(chain.begin(), chain.end(), generated);
    for (const auto* path : {&tc, &chain}) {
        const bool bus = path == &chain && s.tracks.find(track)->chainMidi == model::ChainMidi::Bus;
        for (auto id : *path) {
            if (!remaining) return result;
            const auto& fx = *s.fx.find(id);
            const bool music = generated(id);
            if (music) --remaining;
            if (fx.offline) continue;
            if (!music) {
                if (bus && (fx.bypass || fx.midiOutput != model::MidiOutputMode::Replace)) continue;
                // A missing synth or note processor may be the stage that
                // consumed or replaced the notes in the original studio.
                auto stops = bus ? app.fx().outputsNotes(id, fx) : app.fx().acceptsNotes(id, fx);
                if (!stops) {
                    result.blocked = std::move(stops).error();
                    return result;
                }
                if (*stops) return result;
                continue;
            }
            if (model::staysBypassed(s, id)) {
                if (!bus) return result;
                continue;
            }
            auto& player = result.layers.emplace_back(TurnPlayer{id, {}});
            auto schema = app.fx().schema(fx);
            if (!schema) {
                player.unavailable = schema.error();
                if (!bus) return result;
                continue;
            }
            auto list = app.fx().params(fx);
            if (!list) {
                player.unavailable = list.error();
                if (!bus) return result;
                continue;
            }
            const auto* stored = fx.patch ? fx.patch->find("params") : nullptr;
            for (const auto& [knob, param] : turnParams(*schema, *list)) {
                const auto* base = stored ? stored->find(knob.key) : nullptr;
                player.knobs.emplace(knob,
                                     base && base->isNumber() ? base->asDouble() : param.initial);
            }
            if (!bus) return result;
        }
    }
    return result;
}
}  // namespace

TurnPath turnPlayers(EngineApp& app, const model::Session& s, model::Id owner, model::Id take) {
    const auto track =
        owner.kind == model::Kind::Clip ? s.clips.find(owner)->track : s.items.find(owner)->track;
    auto result = chainPlayers(app, s, track, take);
    if (!result.layers.empty() || result.blocked) return result;
    if (const auto* voice = rackVoice(s, track))
        result.blocked =
            Error("midi.word",
                  voice->plugin.name +
                      " is in a rack, where gates play it. Put it on the track to use its words",
                  "", "fx.add {track, plugin} adds it to the track");
    return result;
}

void describeKnobs(EngineApp& app, const model::Session& s, model::Id owner, model::Id take,
                   json::Value& result) {
    using Value = json::Value;
    result["knobs"] = Value::array();
    std::set<midi::Knob> seen;
    const auto path = turnPlayers(app, s, owner, take);
    if (path.blocked) result["turn_warning"] = path.blocked->message;
    const auto& players = path.layers;
    if (players.empty()) return;
    result["turn_fx"] = players.front().fx.str();
    result["turn_players"] = Value::array();
    for (const auto& player : players) {
        const auto& plugin = s.fx.find(player.fx)->plugin;
        auto info = Value::object({{"fx", player.fx.str()}, {"name", plugin.name}});
        if (player.unavailable) info["unavailable"] = player.unavailable->message;
        result["turn_players"].push_back(std::move(info));
        for (const auto& [knob, base] : player.knobs) {
            if (!seen.insert(knob).second) continue;
            result["knobs"].push_back(Value::object(
                {{"knob", model::toJson(knob)}, {"fx", player.fx.str()}, {"base", base}}));
        }
    }
}

// A revision protects matching gestures on this channel, including
// alternative takes and clips. The test is independent of mute, bypass,
// current playback and the availability of third-party plug-ins at replay.
// A take with its own music instrument has its own destination.
std::set<midi::Knob> channelTurns(const model::Session& s, model::Id track) {
    std::set<model::Id> seen;
    std::set<midi::Knob> knobs;
    const auto collect = [&](const auto& owners) {
        for (const auto& row : owners) {
            if (row.value->track != track) continue;
            for (const auto& id : row.value->takes) {
                const auto* take = s.takes.find(id);
                if (!take || !take->source || take->source->kind != model::Kind::Midi) continue;
                if (std::any_of(take->chain.begin(), take->chain.end(), [&](auto fx) {
                        const auto* effect = s.fx.find(fx);
                        return effect && !effect->offline && isMusicInstrument(effect->plugin);
                    }))
                    continue;
                if (!seen.insert(*take->source).second) continue;
                const auto* source = s.midi.find(*take->source);
                if (!source) continue;
                for (const auto& n : source->sequence.notes)
                    for (const auto& turn : n.turns) knobs.insert(*turn.knob);
            }
        }
    };
    collect(s.items);
    collect(s.clips);
    return knobs;
}
}  // namespace supple::engine::detail
