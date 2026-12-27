// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An instrument is immutable in the library. Revise just the reference in
// one track, so undo can restore the original and other players keep it.
#include "midi/midi_turns.h"
#include "music/music_material.h"
#include "music/music_publish.h"

#include <supple/engine/music.h>
#include <supple/model/schemas.h>
#include <algorithm>
#include "music/music_hash.h"

namespace supple::engine::music_code {
using Value = json::Value;
namespace {
// A live hash can include a move the editor hasn't committed. Replay can
// compare only the stored sound. Mixer settings, names and wiring can
// change independently on the receiving branch.
std::string basis(const model::FxInstance& fx) {
    return sha256Text(fx.plugin.id + "\n" +
                      (fx.patch ? json::writeCanonical(*fx.patch) : "defaults"));
}

Error staleInstrument() {
    return Error("music.stale", "the instrument on this track has changed", "/fx",
                 "read its current voice and fx_hash with music.check");
}

struct Revision {
    Id fx;
    std::string basisHash;
    model::FxInstance sound;
    std::vector<std::string> compatible;
    std::vector<midi::Knob> displaced;
};

const auto& revisionSchema() {
    static const auto schema =
        schema::object<Revision>("music_instrument_commit")
            .field("fx", &Revision::fx, model::idSchema())
            .field("basis_hash", &Revision::basisHash, hashArg("hash of the old sound"))
            .field("sound", &Revision::sound, model::schemaOf<model::FxInstance>())
            .field("compatible", &Revision::compatible,
                   schema::arrayOf(schema::string()).maxItems(68))
            .field("displaced", &Revision::displaced,
                   schema::arrayOf(model::schemaOf<midi::Knob>()).maxItems(64))
            .defaultValue(std::vector<midi::Knob>{})
            .omitIfDefault()
            .build();
    return schema;
}

// Also runs on branch replay. No Lua, file access, patch loading or plug-in
// discovery is required. Only the sound moves, never the surrounding strip.
Result<Value> attachRevision(const Revision& change, Context& ctx) {
    auto& host = app(ctx);
    const auto song = host.view();
    const auto* old = song.fx.find(change.fx);
    if (!old || basis(*old) != change.basisHash) return staleInstrument();
    if (!isMusicInstrument(old->plugin) || !isMusicInstrument(change.sound.plugin) || old->state ||
        change.sound.state || !change.sound.patch || !change.sound.patch->isObject())
        return Error("music.instrument", "invalid recorded instrument revision", "/sound",
                     "recover the project from a previous save");
    SUPPLE_TRY(checkRevision(song, change.fx, change.compatible, change.displaced));
    host.txn().modify<model::FxInstance>(change.fx, [&](auto& effect) {
        effect.plugin = change.sound.plugin;
        effect.patch = change.sound.patch;
        effect.state.reset();
        effect.params.clear();
        effect.displaced.clear();
    });
    recordPatch(ctx, song, change.fx, *change.sound.patch);
    return Value::object({{"fx", change.fx.str()}});
}
}  // namespace

Panel instrumentPanel(const music::Instrument& voice, const music::Score& score) {
    Panel panel;
    // Reserved instrument settings cannot be claimed by a user knob.
    panel["output_gain"] = {"", 0, 1};
    panel["voice_limit"] = {"", 1, 64};
    if (voice.usesVelocity) {
        panel["key_dynamics"] = {"", 0, 2};
        panel["articulation"] = {"", 0, 1};
    }
    for (const auto& control : score.controls) {
        auto key = voice.parameters.find(control.name);
        if (key != voice.parameters.end())
            panel[key->second] = {control.name, control.minimum, control.maximum};
    }
    return panel;
}

Status checkRevision(const model::Session& song, Id fx, const std::vector<std::string>& compatible,
                     const std::vector<midi::Knob>& displaced) {
    const auto* effect = song.fx.find(fx);
    const auto track = model::trackOfFx(song, fx);
    // A rack's plugin module owns its FX outside any chain (rack.md#in-the-project).
    const auto module = track ? std::nullopt : model::moduleOfFx(song, fx);
    if (!effect || (!track && !module))
        return Error("music.target", "this instrument is not on a track's main chain or in a rack",
                     "/fx",
                     "choose a track or rack instrument, or install one with target=track or "
                     "target=rack");
    if (auto owner = model::frozenOwner(song, fx)) return model::frozenError(song, *owner, "/fx");
    if (auto home = model::frozenRackHome(song, fx)) return model::frozenError(song, *home, "/fx");
    const auto check = [&](const std::string& key, const std::string& usedBy) -> Status {
        if (std::find(compatible.begin(), compatible.end(), key) != compatible.end()) return {};
        return Error("music.connected", usedBy + " still uses the parameter '" + key + "'", "/fx",
                     "keep its name, parameter key and range, disconnect it, or make a new track");
    };
    // The wet level and the bypass are the host's, whatever plug-in is under them.
    for (const auto& e : song.envelopes)
        if (e.value->target.object == fx && !model::hostControl(e.value->target))
            SUPPLE_TRY(check(e.value->target.param, "Envelope " + e.id.str()));
    for (const auto& m : song.modulations)
        if (m.value->target.object == fx)
            SUPPLE_TRY(check(m.value->target.param, "Modulation " + m.id.str()));
    for (const auto& learn : effect->learn)
        if (!model::hostControl({fx, learn.param})) SUPPLE_TRY(check(learn.param, "MIDI learn"));
    for (const auto& c : song.cables)
        if (c.value->to.object == fx) SUPPLE_TRY(check(c.value->to.key, "Cable " + c.id.str()));
    if (track && !displaced.empty()) {
        auto used = detail::channelTurns(song, *track);
        for (const auto& knob : displaced)
            if (used.contains(knob))
                return Error("music.connected", "Piano-roll notes still turn '" + knob.name + "'",
                             "/fx",
                             "keep its name, key and range, clear the turns or make a new track");
    }
    return {};
}

Status prepareRevision(const Request& work, const music::Score& score, Live& live) {
    const auto& before = *work.voiceFile;
    const auto after = instrumentPanel(live.instrument, score);
    for (const auto& [key, knob] : before.panel)
        if (auto it = after.find(key); it != after.end() && it->second == knob)
            live.compatible.push_back(key);
        else if (!knob.name.empty())
            live.displaced.push_back({key, knob.name, knob.minimum, knob.maximum});
    const auto& keys = live.instrument.mappedKeys;
    if (!keys.empty()) {
        int lost = 0;
        for (int key = 0; key <= 127; ++key)
            if ((before.mappedKeys.empty() ||
                 std::binary_search(before.mappedKeys.begin(), before.mappedKeys.end(), key)) &&
                !std::binary_search(keys.begin(), keys.end(), key))
                ++lost;
        if (lost)
            live.warnings.push_back(
                std::to_string(lost) +
                " previously playable keys are now silent. Existing MIDI stays on the track.");
    }
    return checkRevision(work.snapshot, work.installed->fx, live.compatible, live.displaced);
}

Status reviseInstrument(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                        const Request& work, const Live& live, Value& result) {
    const auto& original = *work.installed;
    const auto fx = original.fx;
    const auto& before = *work.snapshot.fx.find(fx);
    Revision change{fx, basis(before), {}, live.compatible, live.displaced};
    auto info = host.plugins().find(live.instrument.id);
    if (!info) return info.error();
    change.sound.plugin = {info->format, info->id, info->name, info->vendor, info->version};
    auto patch = Value::object();
    if (live.instrument.material) {
        const auto* saved = materialLocation(original.patch);
        // Keep a legacy spelling when the player and recording are unchanged.
        // Recorded revisions guard the exact model patch across branch replay.
        const bool same =
            saved && saved->isString() && before.plugin.id == live.instrument.id &&
            materialDigest(live.instrument.script, saved->asString()) == live.materialHash;
        patch["properties"] = Value::object({{"material", same ? *saved : result["sample_input"]}});
    }
    // Session metadata belongs to this player's copy. Never put it in the
    // independent score saved with the script.
    for (const auto* key : {"name", "author", "tags", "notes"})
        if (const auto* saved = original.patch.find(key)) patch[key] = *saved;
    auto merged = host.fx().mergedPatch(change.sound, patch, false);
    if (!merged) return merged.error();
    change.sound.patch = std::move(*merged);
    SUPPLE_TRY(current(host, work));
    const auto song = host.view();
    const auto* now = song.fx.find(fx);
    if (!now || basis(*now) != change.basisHash) return staleInstrument();
    SUPPLE_TRY(checkRevision(song, fx, change.compatible, change.displaced));
    result["fx"] = fx.str();
    if (const auto track = model::trackOfFx(song, fx)) {
        result["track"] = track->str();
    } else if (const auto module = model::moduleOfFx(song, fx)) {
        result["module"] = module->str();
        result["rack"] = song.modules.find(*module)->rack.str();
    }
    result["previous_fx_hash"] = original.hash;
    // The single instrument cannot store an example phrase, a helper
    // outside the graph or a comment. A UI must keep that draft available.
    const auto header = live.origin.find('\n');
    result["standalone"] = work.recipe.source == work.voiceFile->source ||
                           (header != std::string::npos &&
                            std::string_view(live.origin).substr(header + 1) == work.recipe.source);
    const auto unchanged = now->plugin.id == change.sound.plugin.id &&
                           (!live.instrument.material ||
                            (original.patch.find("properties") &&
                             *original.patch.find("properties") == patch["properties"])) &&
                           (!original.patch.isObject() || original.patch == *change.sound.patch);
    result["changed"] = !unchanged;
    if (!unchanged) {
        auto applied = bus.transact("Revise instrument", origin, [&] {
            return bus.execute(
                {"music.instrument.commit", revisionSchema().encode(change), origin});
        });
        if (!applied) return applied.error();
        if (const auto* unheard = applied->find("warnings")) {
            if (!result.find("warnings")) result["warnings"] = Value::array();
            for (const auto& warning : unheard->asArray()) result["warnings"].push_back(warning);
        }
    }
    // A live instance may round a setting to its internal precision.
    auto installed = captureInstrument(host, fx);
    if (installed)
        result["fx_hash"] = installed->hash;
    else
        result["fx_hash"] = unchanged ? original.hash : basis(change.sound);
    return {};
}

void registerRevision(cmd::Registry& registry) {
    Command<Revision, Value> command("music.instrument.commit", Kind::Edit,
                                     cmd::Exposure::Internal);
    command.summary = "Install one recorded instrument revision on its existing FX.";
    command.args = revisionSchema();
    command.run = attachRevision;
    addChecked(registry, std::move(command));
}
}  // namespace supple::engine::music_code
