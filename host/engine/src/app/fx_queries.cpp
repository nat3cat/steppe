// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/fx_queries.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include "commands/param_ref.h"
#include "music/music_material.h"
#include "plugins/plugin_inspect.h"
#include "supple/base/sha256.h"
#include "supple/clap/semantic_params.h"
#include "supple/dsp/oversampler.h"
#include "supple/model/freeze.h"
#include "supple/params/params.h"

namespace supple::engine {
using model::Id;

namespace {
Status restoreState(host::Instance& instance, const model::FxInstance& fx,
                    const model::Blob& state) {
    SUPPLE_TRY(instance.loadState(state.data));
    // The instance may have no such parameter any more.
    for (const auto& [id, value] : displacedValues(fx)) (void)instance.setParam(id, value);
    return okStatus();
}

// `held`: the bytes of the state, where the session may not have them.
Status restoreFx(host::Instance& instance, const model::FxInstance& fx, const model::Session& s,
                 const model::Blob* held = nullptr) {
    if (!fx.patch && held) return restoreState(instance, fx, *held);
    if (!fx.patch && fx.state) {
        const auto blob = s.blobs.find(*fx.state);
        if (blob == s.blobs.end())
            return Error("fx.state", "the state blob is missing", "/fx/state",
                         "load a project or preset containing this state blob, or capture the FX "
                         "state again");
        return restoreState(instance, fx, *blob->second);
    }
    if (fx.patch)
        SUPPLE_TRY(music_code::applyPlayerPatch(instance, fx, *fx.patch, CLAP_SUPPLE_SET_REPLACE));
    for (const auto& [id, value] : fx.params) SUPPLE_TRY(instance.setParam(id, value));
    return {};
}

// One frame of silence through an active instance: a VST3 controller hands its parameter changes to
// the processor only then.
Status processOneFrame(host::Instance& instance, const char* what) {
    const auto refused = [&](const std::string& did) {
        return Error("fx.process", "plugin " + did + " the " + what + " probe", {},
                     "use fx.restart for the affected FX, or replace it with a plugin that accepts "
                     "the saved state and sample rate");
    };
    if (!instance.startProcessing()) return refused("refused");
    float left = 0, right = 0;
    const float* inputs[]{&left, &right};
    float* outputs[]{&left, &right};
    const bool processed = instance.process({.inputs = inputs,
                                             .inputChannels = 2,
                                             .outputs = outputs,
                                             .outputChannels = 2,
                                             .frames = 1});
    instance.stopProcessing();
    return processed ? okStatus() : Status(refused("failed"));
}

// What a private instance has for a state once it took `values`: it does as it plays a frame. No
// device is opened.
Result<std::shared_ptr<const model::Blob>> stateAfter(host::Instance& instance,
                                                      const std::map<std::uint32_t, double>& values,
                                                      double sampleRate) {
    for (const auto& [param, value] : values) SUPPLE_TRY(instance.setParam(param, value));
    SUPPLE_TRY(instance.activate(sampleRate, 1, 1));
    const Status processed = processOneFrame(instance, "state");
    instance.deactivate();
    SUPPLE_TRY(processed);
    auto state = instance.saveState();
    if (!state) return std::move(state).error();
    return std::make_shared<const model::Blob>(model::Blob{std::move(*state)});
}

// The FX's own state and parameters on `probe`, which must then be checked at once.
Status restoreForCheck(host::Instance& probe, const model::FxInstance& fx, model::Session session,
                       const std::shared_ptr<const model::Blob>& blob) {
    if (blob && fx.state) session.blobs.put(*fx.state, blob);
    SUPPLE_TRY(restoreFx(probe, fx, session));
    if (fx.params.empty()) return okStatus();
    if (probe.active()) probe.deactivate();  // a kept probe may have been used
    SUPPLE_TRY(probe.activate(session.project->sampleRate, 1, 1));
    probe.flushParams();
    return okStatus();
}
}  // namespace

// --- probes --------------------------------------------------------------------------------

Result<host::Instance*> FxQueries::probe(const model::FxInstance& fx) {
    const auto s = client_.view();
    for (const auto& e : s.fx)
        if (e.value.get() == &fx)
            if (const auto owner = model::frozenOwner(s, e.id))
                return model::frozenError(s, *owner, "/fx");
    if (auto* kept = library_.keptProbe(fx.plugin.id)) return kept;
    auto info = library_.find(fx.plugin.id);
    if (!info) return std::move(info).error();
    return library_.probe(*info, fx.plugin.id);
}

Result<FxQueries::Probe> FxQueries::probeFor(const host::PluginInfo& info,
                                             const model::FxInstance& fx) {
    Probe out;
    if (library_.overrides().mode(info) == LoadMode::Bridge && (fx.patch || fx.state)) {
        auto borrowed = library_.probe(info, fx.plugin.id);
        if (!borrowed) return std::move(borrowed).error();
        out.use = *borrowed;
        return out;
    }
    auto made = library_.make(info);
    if (!made) return std::move(made).error();
    out.own = std::move(*made);
    out.use = out.own.get();
    return out;
}

std::optional<Error> FxQueries::failure(Id id, const host::Instance& live) {
    if (const Error* error = client_.instances().failure(id)) return *error;
    if (!live.failed()) return std::nullopt;
    return Error("engine.fx_failed", live.failure(), "/fx/" + id.str(),
                 "Use fx.restart to recreate this instance");
}

// --- questions -----------------------------------------------------------------------------

Result<json::Value> FxQueries::schema(const model::FxInstance& fx) {
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    if (!(*in)->info().semantic) return json::Value();
    return (*in)->semanticSchema();
}

Result<json::Value> FxQueries::factoryPatches(Id id, const model::FxInstance& fx) {
    if (auto* live = client_.instances().find(id)) {
        if (auto failed = failure(id, *live)) return std::move(*failed);
        return live->factoryPatches();
    }
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    return (*in)->factoryPatches();
}

Result<std::vector<host::NativePreset>> FxQueries::programs(Id id, const model::FxInstance& fx) {
    if (auto* live = client_.instances().find(id)) {
        if (auto failed = failure(id, *live)) return std::move(*failed);
        return live->programs();
    }
    auto made = twin(id, fx);
    if (!made) return std::move(made).error();
    return (*made)->programs();
}

Result<std::unique_ptr<host::Instance>> FxQueries::twin(Id id, const model::FxInstance& fx) {
    const auto s = client_.view();
    if (const auto owner = model::frozenOwner(s, id)) return model::frozenError(s, *owner, "/fx");
    auto info = library_.find(fx.plugin.id);
    if (!info) return std::move(info).error();
    auto made = library_.make(*info);
    if (!made) return std::move(made).error();
    model::FxInstance now = fx;
    SUPPLE_TRY(restoreCurrent(**made, id, now));
    // Some plug-ins take a state over only once their main thread is served, or as they play.
    (*made)->serviceMainThread();
    SUPPLE_TRY((*made)->settleEdits(s.project->sampleRate));
    (*made)->serviceMainThread();
    return made;
}

Status FxQueries::restoreCurrent(host::Instance& probe, Id id, model::FxInstance& fx) {
    // Where the running one cannot say, the project's settings stand.
    const auto held = client_.instances().currentState(id, fx);
    return restoreFx(probe, fx, client_.view(), held ? held->get() : nullptr);
}

Result<std::vector<host::ParamInfo>> FxQueries::params(const model::FxInstance& fx) {
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    return (*in)->params();
}

Result<std::vector<host::ParamInfo>> FxQueries::stateParams(Id id, const model::FxInstance& fx) {
    if (auto* live = client_.instances().find(id))
        return failure(id, *live) ? std::vector<host::ParamInfo>{} : live->params();
    auto info = library_.find(fx.plugin.id);
    if (!info) return std::move(info).error();
    auto restored = probeFor(*info, fx);
    if (!restored) return std::move(restored).error();
    SUPPLE_TRY(restoreFx(*restored->use, fx, client_.view()));
    return restored->use->params();
}

Result<std::uint32_t> FxQueries::sidechainChannels(const model::FxInstance& fx) {
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    return (*in)->sidechainChannels();
}

Result<bool> FxQueries::outputsNotes(Id id, const model::FxInstance& fx) {
    if (const auto* live = client_.instances().find(id)) return live->outputsNotes();
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    return (*in)->outputsNotes();
}

Result<bool> FxQueries::acceptsNotes(Id id, const model::FxInstance& fx) {
    if (const auto* live = client_.instances().find(id)) return live->acceptsNotes();
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    return (*in)->acceptsNotes();
}

Result<std::vector<host::NoteNameInfo>> FxQueries::noteNames(Id id, const model::FxInstance& fx) {
    if (auto* live = client_.instances().find(id))
        return failure(id, *live) ? std::vector<host::NoteNameInfo>{} : live->noteNames();
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    if ((*in)->info().semantic)  // the names may follow the patch
        SUPPLE_TRY(mergedPatch(fx, json::Value::object(), false));
    return (*in)->noteNames();
}

Result<host::PluginPorts> FxQueries::ports(Id id, const model::FxInstance& fx) {
    if (const auto* live = client_.instances().find(id)) return live->ports();
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    return (*in)->ports();
}

Result<json::Value> FxQueries::mergedPatch(const model::FxInstance& fx, const json::Value& patch,
                                           bool replace) {
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    return checkedPatch(**in, fx, patch, replace);
}

Result<std::string> FxQueries::describe(const model::FxInstance& fx, bool changedOnly) {
    auto in = probe(fx);
    if (!in) return std::move(in).error();
    if (!(*in)->info().semantic) return (*in)->info().name;
    SUPPLE_TRY(mergedPatch(fx, json::Value::object(), false));
    return (*in)->describe(changedOnly);
}

std::string FxQueries::paramName(Id id, const std::string& param) {
    const auto session = client_.view();
    const model::FxInstance* fx = session.fx.find(id);
    if (!fx) return param;
    if (const auto described = schema(*fx); described && described->isObject()) {
        const json::Value* all = described->find("params");
        const json::Value* one = all && all->isObject() ? all->find(param) : nullptr;
        const json::Value* name = one ? one->find("name") : nullptr;
        return name && name->isString() ? name->asString() : param;
    }
    if (const auto plain = params(*fx))
        for (const host::ParamInfo& p : *plain)
            if (std::to_string(p.id) == param) return p.name;
    return param;
}

Result<std::uint32_t> FxQueries::latencySamples(Id id, const model::FxInstance& fx,
                                                bool compensated) {
    const auto s = client_.view();
    if (auto owner = model::frozenOwner(s, id)) return model::frozenError(s, *owner, "/fx");
    // A running instance already knows the plan's rate and block. Otherwise
    // activate a throwaway instance at the project rate: a plugin reports its
    // latency in samples, so a rate is needed even when nothing is playing.
    if (compensated && (fx.offline || fx.pdc == model::PdcMode::Ignore)) return 0;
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
    if (const auto* live = client_.instances().find(id)) {
        if (failure(id, *live)) return client_.instances().rememberedLatency(id);
        if (live->active()) return measured(*live);
    }
    auto info = library_.find(fx.plugin.id);
    if (!info) return std::move(info).error();
    auto restored = probeFor(*info, fx);
    if (!restored) return std::move(restored).error();
    host::Instance& probe = *restored->use;
    SUPPLE_TRY(restoreFx(probe, fx, s));
    constexpr std::uint32_t kProbeBlock = 512;  // OfflineSettings' default block
    const double rate = compensated ? client_.playingRate() : s.project->sampleRate;
    SUPPLE_TRY(probe.activate(rate * os, 1, kProbeBlock * os));
    if (probe.paramsNormalized() && !fx.params.empty())
        SUPPLE_TRY(processOneFrame(probe, "latency"));
    const std::uint32_t latency = measured(probe);
    probe.deactivate();
    return latency;
}

// --- edits ---------------------------------------------------------------------------------

Result<FxQueries::PlainEdit> FxQueries::withPlainParams(Id id, const json::Value& values) {
    const auto s = client_.view();
    if (const auto owner = model::frozenOwner(s, id)) return model::frozenError(s, *owner, "/fx");
    if (const auto home = model::frozenRackHome(s, id))  // a frozen home's rack (ADR-0062)
        return model::frozenError(s, *home, "/fx");
    if (!values.isObject())
        return Error("fx.params", "values must be an object", "/values",
                     "map parameter names or ids to numbers or plugin text");
    const auto* fx = s.fx.find(id);
    if (!fx)
        return Error("fx.unknown", "the plugin instance is missing", "/fx",
                     "use an fx id returned by fx.add, fx.copy or fx.chain.load");
    auto info = library_.find(fx->plugin.id);
    if (!info) return info.error();
    auto restored = probeFor(*info, *fx);
    if (!restored) return restored.error();
    auto& instance = *restored->use;
    // The state this makes replaces the running plug-in's, so it starts from what that holds.
    model::FxInstance now = *fx;
    SUPPLE_TRY(restoreCurrent(instance, id, now));
    const auto params = instance.params();
    std::map<std::uint32_t, double> pending;
    json::Value changed = json::Value::object();
    for (const auto& entry : values.asObject()) {
        const auto path = "/values/" + entry.key;
        // The one resolver;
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
    auto state = stateAfter(instance, pending, s.project->sampleRate);
    if (!state) return std::move(state).error();
    PlainEdit out{std::move(now), std::move(*state), std::move(changed)};
    out.fx.state = "sha256:" + sha256Hex(out.state->data);
    out.fx.displaced.clear();  // no automation reaches the instance that saved it
    for (const auto& [param, value] : pending) out.fx.params[param] = value;
    return out;
}

Result<std::shared_ptr<const model::Blob>> FxQueries::settledState(const model::FxInstance& fx,
                                                                   const model::Blob& state) {
    auto info = library_.find(fx.plugin.id);
    if (!info) return std::move(info).error();
    auto made = library_.make(*info);
    if (!made) return std::move(made).error();
    SUPPLE_TRY(restoreState(**made, fx, state));
    return stateAfter(**made, {}, client_.view().project->sampleRate);
}

// --- modulation targets --------------------------------------------------------------------

Result<std::unique_ptr<host::Instance>> FxQueries::restoredProbe(
    const model::FxInstance& fx, const model::Session& session,
    const std::shared_ptr<const model::Blob>& blob) {
    auto info = library_.find(fx.plugin.id);
    if (!info) return std::move(info).error();
    auto made = library_.make(*info);
    if (!made) return std::move(made).error();
    SUPPLE_TRY(restoreForCheck(**made, fx, session, blob));
    return made;
}

// Under a bridge override a probe is a process: a load with many cables to one plug-in must not
// start one per FX. An FX with state borrows the plug-in's kept probe and puts its own state on it
// for each check; one with none (and no parameters) shares a pristine probe of the load.
Result<host::Instance*> FxQueries::validationProbe(const model::FxInstance& fx,
                                                   const std::shared_ptr<const model::Blob>& blob,
                                                   ModValidation& load) {
    const std::string& name = fx.plugin.id;
    const auto info = library_.find(name);
    const bool stateful = fx.patch || fx.state;
    if (!info || library_.overrides().mode(*info) != LoadMode::Bridge ||
        (!stateful && !fx.params.empty())) {
        auto found = load.probes.find(&fx);
        if (found == load.probes.end())
            found = load.probes.emplace(&fx, restoredProbe(fx, load.session, blob)).first;
        if (!found->second) return found->second.error();
        return found->second->get();
    }
    if (const auto failed = load.failures.find(&fx); failed != load.failures.end())
        return failed->second;
    const auto fail = [&](const Error& error) {
        load.failures.emplace(&fx, error);
        return error;
    };
    if (!stateful) {
        auto& shared = load.pristine[name];
        if (!shared) {
            auto made = library_.make(*info);
            if (!made) return fail(made.error());
            shared = std::move(*made);
        }
        return shared.get();
    }
    auto borrowed = library_.probe(*info, name);
    if (!borrowed) return std::move(borrowed).error();
    if (load.restoredFor[name] != &fx) {
        load.restoredFor[name] = nullptr;  // unknown while it is half done
        if (Status st = restoreForCheck(**borrowed, fx, load.session, blob); !st)
            return fail(st.error());
        load.restoredFor[name] = &fx;
    }
    return *borrowed;
}

Status FxQueries::validateMod(Id id, const model::FxInstance& fx, const std::string& key,
                              const std::string& path, std::shared_ptr<const model::Blob> blob,
                              ModValidation* validation, ModTarget* target) {
    std::unique_ptr<host::Instance> own;
    host::Instance* use = nullptr;
    if (validation) {
        auto shared = validationProbe(fx, blob, *validation);
        if (!shared) return std::move(shared).error().at(path);
        use = *shared;
    } else if (auto* live = client_.instances().find(id)) {
        if (auto failed = failure(id, *live)) return std::move(*failed).at(path);
        use = live;
    } else {
        auto made = restoredProbe(fx, client_.view(), blob);
        if (!made) return std::move(made).error().at(path);
        own = std::move(*made);
        use = own.get();
    }
    json::Value schema;
    if (use->info().semantic) {
        auto described = use->semanticSchema();
        if (!described) return std::move(described).error().at(path);
        schema = std::move(*described);
    }
    // A stored cable binds an ambiguous name as the plan does; a new one must name one parameter.
    auto found = detail::resolvePluginMod(
        use->params(), &schema, key, use->info().format == "vst3",
        validation ? detail::Ambiguity::First : detail::Ambiguity::Refuse, use->info().name);
    if (!found) return std::move(found).error().at(path);
    if (target) *target = {found->canonical, found->param, found->envelope};
    return okStatus();
}

Result<double> FxQueries::envelopeValue(Id id, const model::FxInstance& fx, const std::string& key,
                                        std::uint32_t param) {
    std::unique_ptr<params::DescribedParam> semantic;
    if (auto described = schema(fx); described && described->isObject())
        if (const auto* all = described->find("params"); all && all->isObject())
            if (const auto* entry = all->find(key))
                if (auto d = params::fromDescription(key, *entry); d) semantic = std::move(*d);
    host::Instance* in = client_.instances().find(id);
    Probe probe;
    if (!in) {
        if (semantic && fx.patch)
            if (const auto* values = fx.patch->find("params"); values && values->isObject())
                if (const auto* v = values->find(key); v && v->isNumber()) return v->asDouble();
        auto info = library_.find(fx.plugin.id);
        if (!info) return std::move(info).error();
        auto made = probeFor(*info, fx);
        if (!made) return std::move(made).error();
        probe = std::move(*made);
        in = probe.use;
        SUPPLE_TRY(restoreForCheck(*in, fx, client_.view(), {}));
    }
    // An envelope just removed may still have the plug-in elsewhere.
    const auto own = client_.instances().ownValue(id, fx, param);
    auto value = own ? Result(*own) : in->paramValue(param);
    if (!value) return std::move(value).error();
    return semantic ? params::fromClap(semantic->spec, *value) : *value;
}
}  // namespace supple::engine
