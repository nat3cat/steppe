// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// music.instrument target rack: one named voice becomes a plugin module in an
// existing rack. The module owns an ordinary Script Player FX in no chain, so
// the voice stays editable (music.check {fx}, target fx) like a track's.
#include <supple/model/freeze.h>
#include "music/music_publish.h"

namespace supple::engine::music_code {
using Value = json::Value;

Status checkRack(const model::Session& song, const std::string& rack) {
    const auto id = Id::parse(rack);
    const auto* found = id && id->kind == model::Kind::Rack ? song.racks.find(*id) : nullptr;
    if (!found)
        return Error("rack.unknown", "no rack " + rack, "/rack",
                     "give a rack from rack.list, or make one with rack.add");
    if (const auto* home = song.tracks.find(found->track); home && home->freeze)
        return model::frozenError(song, found->track, "/rack");
    return {};
}

json::Value rackPorts(const json::Value& module) {
    const auto& id = module.find("module")->asString();
    auto ports = Value::object({{"inputs", Value::object()}, {"outputs", Value::object()}});
    for (const char* side : {"inputs", "outputs"})
        if (const auto* keys = module.find(side); keys && keys->isArray())
            for (const auto& key : keys->asArray())
                ports[side][key.asString()] = id + "." + key.asString();
    return ports;
}

json::Value rackKnobs(const music::Instrument& voice, const std::string& fx) {
    // A cable into a plugin module's parameter names the plug-in, by key.
    auto knobs = Value::object();
    for (const auto& [name, key] : voice.parameters) knobs[name] = fx + "." + key;
    return knobs;
}

Status installRack(cmd::Dispatcher& bus, const cmd::Origin& origin, const Live& live,
                   json::Value& result) {
    const auto& voice = live.instrument;
    auto made = bus.transact("Make rack instrument", origin, [&]() -> Result<Value> {
        auto module = bus.execute(
            {"module.add",
             Value::object({{"rack", live.rack}, {"plugin", voice.id}, {"label", voice.name}}),
             origin});
        if (!module) return module.error();
        if (voice.material) {
            // As on a new track, the patch names the installed recording.
            auto patch = Value::object(
                {{"properties", Value::object({{"material", result["sample_input"]}})}});
            auto merged =
                bus.execute({"fx.patch.merge",
                             Value::object({{"fx", (*module)["fx"]}, {"patch", patch}}), origin});
            if (!merged) return merged.error();
        }
        return module;
    });
    if (!made) return made.error();
    const auto fx = (*made)["fx"].asString();
    result["rack"] = live.rack;
    result["module"] = (*made)["module"];
    result["fx"] = fx;
    result["ports"] = rackPorts(*made);
    result["knobs"] = rackKnobs(voice, fx);
    return {};
}
}  // namespace supple::engine::music_code
