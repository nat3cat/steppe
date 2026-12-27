// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/fx_presets.h"

#include "music/music_material.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"

namespace supple::engine::detail {
using model::Id;

std::string stateHash(std::span<const std::uint8_t> bytes) { return "sha256:" + sha256Hex(bytes); }

std::shared_ptr<const model::Blob> keptState(EngineApp& app, const std::string& hash) {
    std::shared_ptr<const model::Blob> blob;
    const auto look = [&](const model::Session& s) {
        if (const auto found = s.blobs.find(hash); !blob && found != s.blobs.end())
            blob = found->second;
    };
    look(app.view());
    app.versions().forEachVersion([&](const model::Version& v) { look(*v.session); });
    return blob;
}

namespace {
// Gives `fx` what a running plain plug-in holds now, as a project save takes
// it: a plug-in may change its state without telling the host (an editor
// edit), and the model's blob is then older. None when it is not running, is
// frozen or reports nothing; one that cannot report adds an fx.state warning.
std::shared_ptr<const model::Blob> liveState(EngineApp& app, const model::Session& s, Id id,
                                             model::FxInstance& fx,
                                             std::vector<schema::Warning>& unread) {
    if (model::frozenOwner(s, id) || model::frozenRackHome(s, id)) return nullptr;
    auto state = app.instances().currentState(id, fx);
    if (state) return std::move(*state);
    std::string where = fx.plugin.name.empty() ? id.str() : fx.plugin.name;
    if (const auto track = model::trackOfFx(s, id))
        if (const model::Track* t = s.tracks.find(*track)) where += " on " + t->name;
    unread.push_back({"fx.state",
                      where + ": its current state could not be read (" + state.error().message +
                          "); the state saved before is kept",
                      "/fx/" + id.str()});
    return nullptr;
}
}  // namespace

std::shared_ptr<const model::Blob> settleState(EngineApp& app, model::FxInstance& fx,
                                               std::shared_ptr<const model::Blob> state,
                                               std::string* why) {
    if (fx.displaced.empty()) return state;
    auto settled = app.fx().settledState(fx, *state);
    if (!settled) {
        if (why) *why = settled.error().message;
        return state;
    }
    fx.state = stateHash((*settled)->data);
    fx.displaced.clear();
    return std::move(*settled);
}

json::Value stateCaptureArgs(Id id, const model::FxInstance& fx) {
    auto args = json::Value::object({{"fx", id.str()},
                                     {"state", fx.state.value_or("")},
                                     {"params", model::paramValuesSchema().encode(fx.params)}});
    if (!fx.displaced.empty()) args["displaced"] = model::paramIdsSchema().encode(fx.displaced);
    return args;
}

Result<std::vector<json::Value>> encodeEffects(EngineApp& app, const model::Session& s,
                                               const std::vector<Id>& chain,
                                               std::vector<schema::Warning>* live) {
    std::vector<json::Value> effects;
    for (Id id : chain) {
        model::FxInstance fx = *s.fx.find(id);
        auto info = app.plugins().find(fx.plugin.id);
        if (!info) return std::move(info).error();
        std::shared_ptr<const model::Blob> state;
        if (!info->semantic) {
            if (live) state = liveState(app, s, id, fx, *live);
            if (!state && fx.state) {
                const auto blob = s.blobs.find(*fx.state);
                if (blob == s.blobs.end())
                    return Error("engine.blob_missing", "missing state for " + id.str(), "/effects",
                                 "capture the plugin state again");
                state = blob->second;
            }
            // Nothing automates the plug-in where this goes.
            if (state) state = settleState(app, fx, std::move(state));
        }
        auto value = model::toJson(fx);
        value["plugin"]["name"] = fx.plugin.name;
        value["plugin"]["vendor"] = fx.plugin.vendor;
        value["plugin"]["version"] = fx.plugin.version;
        value["label"] = fx.label;
        value["bypass"] = fx.bypass;
        value["offline"] = fx.offline;
        value["wet"] = fx.wet;
        static constexpr const char* isolation[] = {"inherit", "in_process", "shared_bridge",
                                                    "dedicated"};
        value["isolation"] = isolation[static_cast<std::size_t>(fx.isolation)];
        value["oversampling"] = fx.oversampling;
        if (info->semantic) {
            auto patch = app.fx().mergedPatch(fx, json::Value::object(), false);
            if (!patch) return std::move(patch).error();
            value["patch"] = std::move(*patch);
            value.asObject().erase("state");
        } else {
            if (!state) {
                auto probe = app.plugins().make(*info);
                if (!probe) return std::move(probe).error();
                for (const auto& [param, v] : fx.params) SUPPLE_TRY((*probe)->setParam(param, v));
                auto saved = (*probe)->saveState();
                if (!saved) return std::move(saved).error();
                state = std::make_shared<const model::Blob>(model::Blob{std::move(*saved)});
            }
            value.asObject().erase("patch");
            value["state"] = base64Encode(state->data);
        }
        effects.push_back(std::move(value));
    }
    return effects;
}

Result<std::vector<PreparedFx>> prepareEffects(EngineApp& app,
                                               const std::vector<json::Value>& entries,
                                               const std::string& base) {
    std::vector<PreparedFx> prepared;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::string at = base + "/" + std::to_string(i);
        auto fx = model::schemaOf<model::FxInstance>().decode(entries[i]);
        if (!fx) return std::move(fx).error().at(at);
        if ((fx->oversampling & (fx->oversampling - 1)) != 0)
            return Error("chain.invalid", "oversampling must be 1, 2, 4 or 8", at + "/oversampling",
                         "set oversampling to one of 1, 2, 4 or 8");
        auto info = app.plugins().find(fx->plugin.id);
        if (!info || info->id != fx->plugin.id || info->format != fx->plugin.format)
            return Error("chain.plugin_missing",
                         "plugin " + fx->plugin.name + " (" + fx->plugin.format + ":" +
                             fx->plugin.id + ") is not installed",
                         at + "/plugin", "install this plugin or choose another preset");
        PreparedFx p{*fx, {}};
        if (info->semantic) {
            if (!fx->patch || fx->state)
                return Error("chain.invalid", "a semantic effect needs a patch", at + "/patch",
                             "provide patch containing this semantic plugin's patch document and "
                             "omit state");
            auto patch = app.fx().mergedPatch(*fx, *fx->patch, true);
            if (!patch) return std::move(patch).error().at(at + "/patch");
            p.fx.patch = std::move(*patch);
        } else {
            if (!fx->state || fx->patch)
                return Error(
                    "chain.invalid", "a plain effect needs base64 state", at + "/state",
                    "provide base64 state from a saved instance of this plugin and omit patch");
            auto bytes = base64Decode(*fx->state);
            if (!bytes) return std::move(bytes).error().at(at + "/state");
            auto probe = app.plugins().make(*info);
            if (!probe) return std::move(probe).error().at(at + "/plugin");
            SUPPLE_TRY((*probe)->loadState(*bytes));
            p.fx.state = stateHash(*bytes);
            p.blob = std::make_shared<const model::Blob>(model::Blob{std::move(*bytes)});
        }
        prepared.push_back(std::move(p));
    }
    return prepared;
}

std::vector<json::Value> recordEffects(const std::vector<PreparedFx>& prepared) {
    std::vector<json::Value> entries;
    for (const PreparedFx& p : prepared) entries.push_back(model::toJson(p.fx));
    return entries;
}

Result<std::vector<PreparedFx>> recordedEffects(EngineApp& app,
                                                const std::vector<json::Value>& entries,
                                                const std::string& base) {
    std::vector<PreparedFx> prepared;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::string at = base + "/" + std::to_string(i);
        auto fx = model::schemaOf<model::FxInstance>().decode(entries[i]);
        if (!fx) return std::move(fx).error().at(at);
        PreparedFx p{std::move(*fx), {}};
        if (p.fx.state) {
            p.blob = keptState(app, *p.fx.state);
            if (!p.blob)
                return Error("fx.state_missing", "no kept version holds the state " + *p.fx.state,
                             at + "/state", "load the preset by its name again");
        } else if (p.fx.patch && app.plugins().find(p.fx.plugin.id)) {
            auto patch = app.fx().mergedPatch(p.fx, *p.fx.patch, true);
            if (!patch) return std::move(patch).error().at(at + "/patch");
            p.fx.patch = std::move(*patch);
        }
        prepared.push_back(std::move(p));
    }
    return prepared;
}

Status captureLiveState(EngineApp& app, Id id, model::FxInstance& fx,
                        std::shared_ptr<const model::Blob>& blob) {
    const auto song = app.view();
    if (model::frozenOwner(song, id)) return {};
    host::Instance* live = app.instanceOf(id);
    // A plan retained during source preparation can still refer to the
    // previous plug-in in this slot. Its patch belongs to that sound.
    if (live && !live->failed() && live->info().id == fx.plugin.id &&
        live->info().format == fx.plugin.format && live->info().semantic) {
        // A preset can pass an empty destination patch to distinguish a
        // live capture from the fallback. Read the binding from the song.
        const auto* stored = song.fx.find(id);
        auto parsed = music_code::playerPatch(
            *live, stored && stored->plugin.id == fx.plugin.id ? *stored : fx);
        if (!parsed) return std::move(parsed).error();
        fx.patch = std::move(*parsed);
        fx.state.reset();
        if (stored && stored->plugin.id == fx.plugin.id)
            app.instances().putOwnValues(id, *stored, *fx.patch);
        return {};
    }
    auto state = app.instances().currentState(id, fx);
    if (!state) return std::move(state).error();
    if (!*state) return {};
    blob = std::move(*state);
    fx.patch.reset();
    return {};
}

Id installEffect(EngineApp& app, PreparedFx& prepared, std::optional<Id> of) {
    if (prepared.blob) app.txn().putBlob(*prepared.fx.state, prepared.blob);
    return app.txn().create(std::move(prepared.fx), of);
}

std::vector<std::string> installEffects(EngineApp& app, std::vector<PreparedFx>& prepared,
                                        std::vector<Id>& chain) {
    std::vector<std::string> ids;
    for (PreparedFx& p : prepared) {
        chain.push_back(installEffect(app, p));
        ids.push_back(chain.back().str());
    }
    return ids;
}

}  // namespace supple::engine::detail
