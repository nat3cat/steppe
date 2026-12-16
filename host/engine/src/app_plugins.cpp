// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's plug-in catalogue and the FX queries on scratch instances.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <string_view>
#include "music_material.h"
#include "rack_runtime.h"
#include "supple/base/closest.h"
#include "supple/base/sha256.h"
#include "supple/clap/semantic_params.h"
#include "supple/dsp/oversampler.h"
#include "supple/engine/app.h"
#include "supple/engine/music.h"
#include "supple/model/freeze.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

namespace {
bool iequals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) ==
                      std::tolower(static_cast<unsigned char>(y));
           });
}
}  // namespace

// --- plugins -------------------------------------------------------------------------

Result<std::span<const host::PluginInfo>> EngineApp::plugins(bool rescan) {
    if (!catalogue_ || rescan) {
        const auto path =
            options_.pluginPath.empty() ? host::defaultSearchPath() : options_.pluginPath;
        auto list = host::scan(path, host::ScanOptions{}, &scanReport_);
        if (!list) return std::move(list).error();
        host::orderCatalogue(*list);  // the first location on the path wins an id
        catalogue_ = std::move(*list);
    }
    return std::span<const host::PluginInfo>(*catalogue_);
}

void EngineApp::installPlugins(std::vector<host::PluginInfo> list, host::ScanReport report) {
    host::orderCatalogue(list);  // the first location on the path wins an id
    catalogue_ = std::move(list);
    scanReport_ = std::move(report);
}

Result<host::PluginInfo> EngineApp::lookupPlugin(std::string_view idOrName) {
    auto all = plugins();
    if (!all) return std::move(all).error();
    return findPlugin(*all, idOrName);
}

Result<host::PluginInfo> EngineApp::findPlugin(std::string_view idOrName) {
    auto info = lookupPlugin(idOrName);
    if (info && overrides_.mode(*info) == LoadMode::Disable) return LoadOverrides::disabled(*info);
    return info;
}

LoadMode EngineApp::loadModeOf(const model::PluginRef& ref) const {
    if (overrides_.empty()) return LoadMode::Normal;
    if (const auto direct = overrides_.mode(ref.format, ref.id); direct != LoadMode::Normal)
        return direct;
    if (catalogue_)
        if (auto info = findPlugin(std::span<const host::PluginInfo>(*catalogue_), ref.id))
            return overrides_.mode(*info);
    return LoadMode::Normal;
}

Result<std::unique_ptr<host::Instance>> EngineApp::makeInstance(const host::PluginInfo& info) {
    const LoadMode mode = overrides_.mode(info);
    if (mode == LoadMode::Disable) return LoadOverrides::disabled(info);
    auto made = host::Instance::create(info, options_.identity, mode == LoadMode::Bridge);
    if (made) ++instancesMade_;
    return made;
}

Result<bool> EngineApp::setLoadOverride(const host::PluginInfo& info, LoadMode mode) {
    if (mode == LoadMode::Bridge) {
        if (host::bridgeExecutable().empty())
            return Error("plugin.override_unavailable",
                         "no plug-in bridge executable was found, so \"" + info.name +
                             "\" cannot be bridged",
                         "/mode",
                         "reinstall so that the bridge sits beside the app, or use mode "
                         "\"disable\" or \"normal\"");
        if (pool_->isStock(info))
            return Error("plugin.override_unavailable",
                         "\"" + info.name + "\" is a stock plug-in; stock plug-ins are not bridged",
                         "/mode", "use mode \"disable\" or \"normal\"");
    }
    if (!overrides_.set(info.format, info.id, mode)) return false;
    ++overridesVersion_;
    pool_->setOverrides(overrides_);
    // A probe made before is of the wrong kind now (in process, or bridged).
    std::erase_if(scratch_, [&](const auto& entry) {
        return entry.second && entry.second->info().format == info.format &&
               entry.second->info().id == info.id;
    });
    pool_->restartPlugin(info.format, info.id);
    for (const auto& entry : head().fx) {
        const auto& ref = entry.value->plugin;
        const bool same =
            ref.id == info.id || (catalogue_ && [&] {
                auto found = findPlugin(std::span<const host::PluginInfo>(*catalogue_), ref.id);
                return found && found->id == info.id && found->format == info.format;
            }());
        if (same) reportedFailures_.erase(entry.id);
    }
    headChanged();  // a running engine plays fresh instances from its next plan
    return true;
}

Result<host::PluginInfo> EngineApp::findPlugin(std::span<const host::PluginInfo> catalogue,
                                               std::string_view idOrName) {
    for (const auto& p : catalogue)
        if (p.id == idOrName) return p;
    for (const auto& p : catalogue)
        if (iequals(p.id, idOrName) || iequals(p.name, idOrName)) return p;
    std::vector<std::string_view> ids;
    for (const auto& p : catalogue) ids.push_back(p.id);
    const std::string best = closestMatch(idOrName, ids);
    return Error(
        "plugin.unknown", "no plugin \"" + std::string(idOrName) + "\"", {},
        (best.empty() ? std::string() : "did you mean \"" + best + "\"? ") + "see plugin.list");
}

Result<host::Instance*> EngineApp::scratch(const model::FxInstance& fx) {
    const auto s = view();
    for (const auto& e : s.fx)
        if (e.value.get() == &fx)
            if (const auto owner = model::frozenOwner(s, e.id))
                return model::frozenError(s, *owner, "/fx");
    auto& slot = scratch_[fx.plugin.id];
    if (!slot) {
        auto info = findPlugin(fx.plugin.id);
        if (!info) {
            scratch_.erase(fx.plugin.id);
            return std::move(info).error();
        }
        return scratch(*info, fx.plugin.id);
    }
    return slot.get();
}

Result<host::Instance*> EngineApp::scratch(const host::PluginInfo& info, std::string key) {
    auto& slot = scratch_[key];
    if (!slot) {
        auto made = makeInstance(info);
        if (!made) {
            scratch_.erase(key);
            return std::move(made).error();
        }
        slot = std::move(*made);
        slot->setMainThreadWake(mainWake_);
    }
    return slot.get();
}

Result<EngineApp::Probe> EngineApp::probeFor(const host::PluginInfo& info,
                                             const model::FxInstance& fx) {
    Probe probe;
    if (overrides_.mode(info) == LoadMode::Bridge && (fx.patch || fx.state)) {
        auto borrowed = scratch(info, fx.plugin.id);
        if (!borrowed) return std::move(borrowed).error();
        probe.use = *borrowed;
        return probe;
    }
    auto made = makeInstance(info);
    if (!made) return std::move(made).error();
    probe.own = std::move(*made);
    probe.use = probe.own.get();
    probe.use->setMainThreadWake(mainWake_);
    return probe;
}

Result<json::Value> EngineApp::fxSchema(const model::FxInstance& fx) {
    auto in = scratch(fx);
    if (!in) return std::move(in).error();
    if (!(*in)->info().semantic) return json::Value();
    return (*in)->semanticSchema();
}

Result<json::Value> EngineApp::fxFactoryPatches(model::Id id, const model::FxInstance& fx) {
    if (auto* live = instanceOf(id)) {
        if (live->failed() || (pool_ && pool_->failure(id))) {
            if (const Error* err = pool_ ? pool_->failure(id) : nullptr) return *err;
            return Error("engine.fx_failed", live->failure(), "/fx/" + id.str(),
                         "Use fx.restart to recreate this instance");
        }
        return live->factoryPatches();
    }
    auto in = scratch(fx);
    if (!in) return std::move(in).error();
    return (*in)->factoryPatches();
}

Result<std::vector<host::ParamInfo>> EngineApp::fxParams(const model::FxInstance& fx) {
    auto in = scratch(fx);
    if (!in) return std::move(in).error();
    return (*in)->params();
}

Result<std::uint32_t> EngineApp::fxSidechainChannels(const model::FxInstance& fx) {
    auto in = scratch(fx);
    if (!in) return std::move(in).error();
    return (*in)->sidechainChannels();
}

Result<bool> EngineApp::fxOutputsNotes(model::Id id, const model::FxInstance& fx) {
    if (const host::Instance* live = instanceOf(id)) return live->outputsNotes();
    auto in = scratch(fx);
    if (!in) return std::move(in).error();
    return (*in)->outputsNotes();
}

Result<bool> EngineApp::fxAcceptsNotes(model::Id id, const model::FxInstance& fx) {
    if (const host::Instance* live = instanceOf(id)) return live->acceptsNotes();
    auto in = scratch(fx);
    if (!in) return std::move(in).error();
    return (*in)->acceptsNotes();
}

Result<std::vector<host::NoteNameInfo>> EngineApp::fxNoteNames(model::Id id,
                                                               const model::FxInstance& fx) {
    if (host::Instance* live = instanceOf(id)) {
        if (live->failed() || (pool_ && pool_->failure(id)))
            return std::vector<host::NoteNameInfo>{};
        return live->noteNames();
    }
    auto inr = scratch(fx);
    if (!inr) return std::move(inr).error();
    host::Instance& in = **inr;
    if (in.info().semantic) {
        auto patch = mergedPatch(fx, json::Value::object(), false);
        if (!patch) return std::move(patch).error();
    }
    return in.noteNames();
}

Result<std::vector<host::AudioPortInfo>> EngineApp::fxAuxOutputs(const model::FxInstance& fx) {
    auto in = scratch(fx);
    if (!in) return std::move(in).error();
    return (*in)->auxOutputPorts();
}

namespace {
Status restoreFx(host::Instance& instance, const model::FxInstance& fx, const model::Session& s) {
    if (fx.patch)
        SUPPLE_TRY(music_code::applyPlayerPatch(instance, fx, *fx.patch, CLAP_SUPPLE_SET_REPLACE));
    else if (fx.state) {
        const auto blob = s.blobs.find(*fx.state);
        if (blob == s.blobs.end())
            return Error("fx.state", "the state blob is missing", "/fx/state",
                         "load a project or preset containing this state blob, or capture the FX "
                         "state again");
        SUPPLE_TRY(instance.loadState(blob->second->data));
    }
    for (const auto& [id, value] : fx.params) SUPPLE_TRY(instance.setParam(id, value));
    return {};
}
}  // namespace

Result<std::vector<host::ParamInfo>> EngineApp::fxStateParams(model::Id id,
                                                              const model::FxInstance& fx) {
    if (host::Instance* live = instanceOf(id)) {
        if (live->failed() || (pool_ && pool_->failure(id))) return std::vector<host::ParamInfo>{};
        return live->params();
    }
    auto info = findPlugin(fx.plugin.id);
    if (!info) return std::move(info).error();
    auto probe = probeFor(*info, fx);
    if (!probe) return std::move(probe).error();
    SUPPLE_TRY(restoreFx(*probe->use, fx, view()));
    return probe->use->params();
}

Result<json::Value> EngineApp::setPlainParams(model::Id id, const json::Value& values) {
    if (const auto owner = model::frozenOwner(view(), id))
        return model::frozenError(view(), *owner, "/fx");
    if (const auto home = model::frozenRackHome(view(), id))  // a frozen home's rack (ADR-0075)
        return model::frozenError(view(), *home, "/fx");
    if (!values.isObject())
        return Error("fx.params", "values must be an object", "/values",
                     "map parameter names or ids to numbers or plugin text");
    const auto s = view();
    const auto* fx = s.fx.find(id);
    if (!fx)
        return Error("fx.unknown", "the plugin instance is missing", "/fx",
                     "use an fx id returned by fx.add, fx.copy or fx.chain.load");
    auto info = findPlugin(fx->plugin.id);
    if (!info) return info.error();
    auto probe = probeFor(*info, *fx);
    if (!probe) return probe.error();
    auto& instance = *probe->use;
    SUPPLE_TRY(restoreFx(instance, *fx, s));
    const auto params = instance.params();
    std::map<std::uint32_t, double> pending;
    json::Value changed = json::Value::object();
    for (const auto& entry : values.asObject()) {
        const auto path = "/values/" + entry.key;
        // The one resolver (session-model "Plug-in parameter references");
        // a plain plug-in has no semantic schema.
        auto ref = detail::resolveParam(params, nullptr, entry.key, info->name);
        if (!ref) {
            Error e = std::move(ref).error();
            if (e.code == "param.unknown")
                e.hint = "use a parameter name or id from fx.describe full";
            e.code = e.code == "param.ambiguous" ? "fx.param_ambiguous" : "fx.param_unknown";
            e.path = path;
            return e;
        }
        const host::ParamInfo* found = ref->info;
        if (found->flags & CLAP_PARAM_IS_READONLY)
            return Error("fx.param_readonly", "parameter is read-only", path,
                         "choose a writable parameter");
        double value = 0;
        if (entry.value.isNumber())
            value = entry.value.asDouble();
        else if (entry.value.isString()) {
            auto parsedText = instance.paramFromText(found->id, entry.value.asString());
            if (!parsedText) return std::move(parsedText).error().at(path);
            value = *parsedText;
        } else
            return Error("fx.param_value", "value must be a number or plugin text", path,
                         "provide a number or parameter text such as \"-6 dB\", using the unit in "
                         "fx.describe");
        if (!std::isfinite(value) || value < found->min || value > found->max)
            return Error("fx.param_range", "parameter value is outside its declared range", path,
                         "use " + std::to_string(found->min) + ".." + std::to_string(found->max));
        if (found->flags & CLAP_PARAM_IS_STEPPED) value = std::round(value);
        if (pending.contains(found->id))
            return Error("fx.param_duplicate", "parameter appears twice", path,
                         "use one name or id per parameter");
        pending[found->id] = value;
        changed[entry.key] = value;
    }
    for (const auto& [param, value] : pending) SUPPLE_TRY(instance.setParam(param, value));
    // VST3 controllers enqueue processor changes: consume them on this private
    // instance before saving the component state. No device is opened.
    SUPPLE_TRY(instance.activate(s.project->sampleRate, 1, 1));
    if (!instance.startProcessing())
        return Error("fx.process", "plugin refused the state probe", {},
                     "use fx.restart for the affected FX, or replace it with a plugin that accepts "
                     "the saved state and sample rate");
    float left = 0, right = 0;
    const float* inputs[]{&left, &right};
    float* outputs[]{&left, &right};
    const bool processed = instance.process({.inputs = inputs,
                                             .inputChannels = 2,
                                             .outputs = outputs,
                                             .outputChannels = 2,
                                             .frames = 1});
    instance.stopProcessing();
    instance.deactivate();
    if (!processed)
        return Error("fx.process", "plugin failed the state probe", {},
                     "use fx.restart for the affected FX, or replace it with a plugin that accepts "
                     "the saved state and sample rate");
    auto state = instance.saveState();
    if (!state) return state.error();
    const auto hash = "sha256:" + sha256Hex(*state);
    txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{std::move(*state)}));
    auto next = *fx;
    next.state = hash;
    for (const auto& [param, value] : pending) next.params[param] = value;
    txn().put<model::FxInstance>(id, std::move(next));
    return changed;
}

Status EngineApp::validatePluginMod(model::Id id, const model::FxInstance& fx,
                                    const std::string& key, const std::string& path,
                                    std::shared_ptr<const model::Blob> blob,
                                    PluginModValidation* validation, std::string* canonical) {
    auto check = [&](host::Instance& instance) -> Status {
        json::Value schema;
        if (instance.info().semantic) {
            auto described = instance.semanticSchema();
            if (!described) return std::move(described).error().at(path);
            schema = std::move(*described);
        }
        // A stored cable (validation at open) binds an ambiguous name as the
        // plan does; a new one must name one parameter.
        auto target = detail::resolvePluginMod(
            instance.params(), &schema, key, instance.info().format == "vst3", false,
            validation ? detail::Ambiguity::First : detail::Ambiguity::Refuse,
            instance.info().name);
        if (!target) return std::move(target).error().at(path);
        if (canonical) *canonical = target->canonical;
        return {};
    };
    if (!validation)
        if (auto* live = instanceOf(id)) {
            if (live->failed() || (pool_ && pool_->failure(id))) {
                if (const Error* err = pool_ ? pool_->failure(id) : nullptr)
                    return Error(*err).at(path);
                return Error("engine.fx_failed", live->failure(), path,
                             "Use fx.restart to recreate this instance");
            }
            return check(*live);
        }
    // The fx's own state and parameters, put on `probe` (which must then be checked at once).
    auto prepare = [&](host::Instance& probe) -> Status {
        auto state = validation ? validation->session : view();
        if (blob && fx.state) state.blobs.put(*fx.state, blob);
        SUPPLE_TRY(restoreFx(probe, fx, state));
        if (!fx.params.empty()) {
            if (probe.active()) probe.deactivate();  // a borrowed probe may have been used
            SUPPLE_TRY(probe.activate(state.project->sampleRate, 1, 1));
            probe.flushParams();
        }
        return {};
    };
    auto makeProbe = [&]() -> Result<std::unique_ptr<host::Instance>> {
        auto info = findPlugin(fx.plugin.id);
        if (!info) return std::move(info).error();
        auto probe = makeInstance(*info);
        if (!probe) return std::move(probe).error();
        SUPPLE_TRY(prepare(**probe));
        return std::move(*probe);
    };
    if (validation) {
        // Under a bridge override a probe is a process: a load with many cables to the same
        // plug-in must not start one per fx. A fx with state borrows the plug-in's one cached
        // scratch probe and restores its own state onto it for each check; one with none (and
        // no parameters) shares a pristine probe of the load.
        if (auto info = findPlugin(fx.plugin.id);
            info && overrides_.mode(*info) == LoadMode::Bridge) {
            const std::string pluginKey = fx.plugin.id;
            if (const auto failed = validation->failures.find(&fx);
                failed != validation->failures.end())
                return Error(failed->second).at(path);
            const bool stateful = fx.patch || fx.state;
            if (stateful || fx.params.empty()) {
                host::Instance* use = nullptr;
                if (stateful) {
                    auto borrowed = scratch(*info, pluginKey);
                    if (!borrowed) return std::move(borrowed).error().at(path);
                    use = *borrowed;
                    if (validation->restoredFor[pluginKey] != &fx) {
                        validation->restoredFor[pluginKey] =
                            nullptr;  // unknown while it is half done
                        if (Status st = prepare(*use); !st) {
                            validation->failures.emplace(&fx, st.error());
                            return std::move(st).error().at(path);
                        }
                        validation->restoredFor[pluginKey] = &fx;
                    }
                } else {
                    auto& slot = validation->pristine[pluginKey];
                    if (!slot) {
                        auto made = makeInstance(*info);
                        if (!made) {
                            validation->failures.emplace(&fx, made.error());
                            return std::move(made).error().at(path);
                        }
                        slot = std::move(*made);
                    }
                    use = slot.get();
                }
                return check(*use);
            }
        }
        auto found = validation->probes.find(&fx);
        if (found == validation->probes.end())
            found = validation->probes.emplace(&fx, makeProbe()).first;
        if (!found->second) return Error(found->second.error()).at(path);
        return check(**found->second);
    }
    auto probe = makeProbe();
    if (!probe) return std::move(probe).error().at(path);
    return check(**probe);
}

Result<std::uint32_t> EngineApp::fxLatencySamples(model::Id id, const model::FxInstance& fx,
                                                  bool compensated) {
    if (auto owner = model::frozenOwner(view(), id))
        return model::frozenError(view(), *owner, "/fx");
    // A running instance already knows the plan's rate and block. Otherwise
    // activate a throwaway instance at the project rate: a plugin reports its
    // latency in samples, so a rate is needed even when nothing is playing.
    if (compensated && fx.offline) return 0;
    const int os =
        compensated && (fx.oversampling == 2 || fx.oversampling == 4 || fx.oversampling == 8)
            ? fx.oversampling
            : 1;
    const auto measured = [&](const host::Instance& instance) -> std::uint32_t {
        if (os == 1) return instance.latency();
        dsp::HalfbandOversampler filters;
        filters.prepare(os);
        const auto trip = filters.latency() * static_cast<std::uint32_t>(os);
        const std::uint64_t high = std::uint64_t(instance.latency()) +
                                   (instance.audioInputChannels() == 0 ? trip / 2 : trip);
        return static_cast<std::uint32_t>((high + os - 1) / os);
    };
    if (const host::Instance* live = instanceOf(id)) {
        if (live->failed() || (pool_ && pool_->failure(id)))
            return pool_ ? pool_->rememberedLatency(id) : 0u;
        if (live->active()) return measured(*live);
    }
    auto info = findPlugin(fx.plugin.id);
    if (!info) return std::move(info).error();
    auto lease = probeFor(*info, fx);
    if (!lease) return std::move(lease).error();
    host::Instance& probe = *lease->use;
    SUPPLE_TRY(restoreFx(probe, fx, view()));
    constexpr std::uint32_t kProbeBlock = 512;  // OfflineSettings' default block
    const auto rate =
        compensated && engine_ ? engine_->config().sampleRate : head().project->sampleRate;
    SUPPLE_TRY(probe.activate(rate * os, 1, kProbeBlock * os));
    if (probe.paramsNormalized() && !fx.params.empty()) {
        if (!probe.startProcessing())
            return Error("fx.process", "plugin refused the latency probe", {},
                         "use fx.restart for the affected FX, or replace it with a plugin that "
                         "accepts the saved state and sample rate");
        float l = 0, r = 0;
        const float* inputs[]{&l, &r};
        float* outputs[]{&l, &r};
        const bool processed = probe.process({.inputs = inputs,
                                              .inputChannels = 2,
                                              .outputs = outputs,
                                              .outputChannels = 2,
                                              .frames = 1});
        probe.stopProcessing();
        if (!processed)
            return Error("fx.process", "plugin failed the latency probe", {},
                         "use fx.restart for the affected FX, or replace it with a plugin that "
                         "accepts the saved state and sample rate");
    }
    const std::uint32_t latency = measured(probe);
    probe.deactivate();
    return latency;
}

Result<json::Value> EngineApp::mergedPatch(const model::FxInstance& fx, const json::Value& patch,
                                           bool replace) {
    auto inr = scratch(fx);
    if (!inr) return std::move(inr).error();
    host::Instance& in = **inr;
    if (!in.info().semantic)
        return Error("fx.not_semantic", fx.plugin.id + " has no semantic patch", {},
                     "use fx.param.set with CLAP ids or names");
    // An explicit replacement recording must work even if the original
    // WAV has gone missing. Keep the rest of the saved values on merge.
    const auto* sample = music_code::materialLocation(patch);
    if (fx.patch && isMusicInstrument(fx.plugin) && (replace || sample)) {
        if (!replace) {
            auto base = *fx.patch;
            base["properties"]["material"] = *sample;
            SUPPLE_TRY(music_code::applyPlayerPatch(in, fx, base, CLAP_SUPPLE_SET_REPLACE));
        }
    } else if (fx.patch) {
        SUPPLE_TRY(music_code::applyPlayerPatch(in, fx, *fx.patch, CLAP_SUPPLE_SET_REPLACE));
    } else {
        auto schema = in.semanticSchema();
        if (!schema) return std::move(schema).error();
        json::Value defaults = json::Value::object();
        defaults["schema"] =
            schema->find("patch_type") ? *schema->find("patch_type") : json::Value("");
        SUPPLE_TRY(in.setPatch(json::writeCompact(defaults), CLAP_SUPPLE_SET_REPLACE));
    }
    SUPPLE_TRY(music_code::applyPlayerPatch(
        in, fx, patch, replace ? CLAP_SUPPLE_SET_REPLACE : CLAP_SUPPLE_SET_MERGE));
    return music_code::playerPatch(in, fx, &patch);
}

Result<std::string> EngineApp::describeFx(const model::FxInstance& fx, bool changedOnly) {
    auto inr = scratch(fx);
    if (!inr) return std::move(inr).error();
    host::Instance& in = **inr;
    if (!in.info().semantic) return in.info().name;
    auto patch = mergedPatch(fx, json::Value::object(), false);
    if (!patch) return std::move(patch).error();
    return in.describe(changedOnly);
}

}  // namespace supple::engine
