// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/instance_pool.h"

#include <algorithm>

#include "music/music_material.h"
#include "rack/rack_pool.h"
#include "supple/base/sha256.h"
#include "supple/clap/semantic_params.h"
#include "supple/engine/music.h"
#include "supple/host/app_paths.h"
#include "supple/host/bridge.h"
#include "supple/model/freeze.h"

namespace supple::engine {

using model::Id;
using model::Session;

InstancePool::InstancePool(Resolver resolve, host::HostIdentity identity)
    : racks_(std::make_unique<detail::RackPool>()),
      resolve_(std::move(resolve)),
      identity_(std::move(identity)) {}

void InstancePool::setGeneration(std::uint64_t generation) {
    generation_ = generation;
    racks_->setGeneration(generation);
}

InstancePool::~InstancePool() = default;

void InstancePool::setMainThreadWake(MainThreadWake& wake) {
    mainWake_ = &wake;
    for (auto* instance : instances()) instance->setMainThreadWake(wake);
}
std::vector<host::Instance*> InstancePool::instances() const {
    std::vector<host::Instance*> out;
    for (const auto& [id, entry] : instances_)
        if (entry.instance) out.push_back(entry.instance.get());
    for (const auto& [generation, instance] : retired_) out.push_back(instance.get());
    return out;
}

void InstancePool::setDefaultIsolation(model::Isolation isolation) {
    defaultIsolation_ =
        isolation == model::Isolation::Inherit ? model::Isolation::InProcess : isolation;
}

void InstancePool::setStockDir(std::filesystem::path dir) {
    std::error_code ec;
    auto canonical = std::filesystem::weakly_canonical(dir, ec);
    stockDir_ = std::optional<std::filesystem::path>(ec ? std::move(dir) : std::move(canonical));
    sessionDir_.reset();
}

bool InstancePool::isStock(const host::PluginInfo& info) const {
    if (!stockDir_) {
        std::error_code ec;
        auto dir = host::stockPluginDir();
        sessionDir_ = host::sessionPluginDir();
        if (dir) {
            auto canonical = std::filesystem::weakly_canonical(*dir, ec);
            if (!ec) dir = std::move(canonical);
        }
        stockDir_ = std::move(dir);
    }
    if (info.path.empty()) return false;
    std::error_code ec;
    const auto path = std::filesystem::weakly_canonical(info.path, ec);
    if (sessionDir_ && !ec && path.parent_path() == *sessionDir_) return true;
    if (!*stockDir_) return false;
    const auto inside = (ec ? info.path : path).lexically_relative(**stockDir_);
    return !inside.empty() && *inside.begin() != "..";
}

model::Isolation InstancePool::resolveIsolation(const model::FxInstance& fx,
                                                const host::PluginInfo& info,
                                                bool* fallback) const {
    if (fallback) *fallback = false;
    // The run's override first: a plug-in the user chose to bridge is bridged
    // whatever its fx or the preference says. With no bridge executable the
    // instance is refused at creation rather than loaded in process; the
    // command that sets the override has already said so.
    if (overrides_.mode(info) == LoadMode::Bridge) return model::Isolation::Dedicated;
    if (fx.isolation != model::Isolation::Inherit) return fx.isolation;
    if (defaultIsolation_ == model::Isolation::InProcess) return model::Isolation::InProcess;
    if (isStock(info)) return model::Isolation::InProcess;
    if (host::bridgeExecutable().empty()) {
        if (fallback) *fallback = true;
        return model::Isolation::InProcess;
    }
    return defaultIsolation_;
}

model::Isolation InstancePool::effectiveIsolation(Id id, const model::FxInstance& fx) const {
    if (auto it = instances_.find(id); it != instances_.end() && it->second.instance)
        return it->second.effective;
    if (fx.isolation != model::Isolation::Inherit && overrides_.empty()) return fx.isolation;
    if (defaultIsolation_ == model::Isolation::InProcess && overrides_.empty() &&
        fx.isolation == model::Isolation::Inherit)
        return model::Isolation::InProcess;
    auto info = resolve_(fx.plugin);
    if (!info) return model::Isolation::InProcess;  // nothing to make: nothing bridged
    return resolveIsolation(fx, *info, nullptr);
}

void InstancePool::restartPlugin(std::string_view format, std::string_view id) {
    for (auto it = instances_.begin(); it != instances_.end();) {
        if (it->second.instance && it->second.instance->info().format == format &&
            it->second.instance->info().id == id) {
            retire(std::move(it->second.instance));
            it = instances_.erase(it);
        } else
            ++it;
    }
}

std::vector<InstancePool::Ran> InstancePool::ranInProcess() const {
    std::map<LoadOverrides::Key, Ran> ran;
    for (const auto& [id, e] : instances_)
        if (e.instance && e.activated && e.effective == model::Isolation::InProcess && !e.failure &&
            !e.instance->failed()) {
            const auto key = LoadOverrides::Key(e.instance->info().format, e.instance->info().id);
            auto [it, fresh] = ran.try_emplace(key, Ran{e.instance->info(), e.activatedAt});
            if (!fresh && e.activatedAt < it->second.since) it->second.since = e.activatedAt;
        }
    std::vector<Ran> out;
    for (auto& [key, entry] : ran) out.push_back(std::move(entry));
    return out;
}

std::vector<model::Id> InstancePool::isolationFallbacks() const {
    std::vector<model::Id> out;
    for (const auto& [id, e] : instances_)
        if (e.instance && e.fallback) out.push_back(id);
    return out;
}

namespace {
Status applyStoredPatch(InstancePool& pool, Id id, host::Instance& in, const model::FxInstance& fx,
                        std::string_view state) {
    auto applied = music_code::applyPlayerPatch(in, fx, *fx.patch, CLAP_SUPPLE_SET_REPLACE,
                                                state.substr(6));  // skip "patch:"
    // A failed binding leaves the previous or default patch in the player.
    // Keep it alive for the old plan, but never offer it for capture.
    if (!applied && isMusicInstrument(fx.plugin)) pool.restart(id);
    return applied;
}
}  // namespace

Result<host::Instance*> InstancePool::get(Id id, const model::FxInstance& fx,
                                          const Session& session) {
    auto& e = instances_[id];
    // The session's object for this FX, if `fx` is it. One the instance was last configured from
    // (the pool keeps it, so its address is not reused) carries the same patch and state: nothing
    // to serialize. Any other, or a copy, is compared by its text.
    const auto* stored = session.fx.entry(id);
    const std::shared_ptr<const model::FxInstance> own =
        stored && stored->value.get() == &fx ? stored->value : nullptr;
    const bool unchanged = own && e.instance && e.appliedFx == own;
    std::string desired;
    if (unchanged) {
        desired = e.appliedState;
    } else if (fx.patch) {
        desired = "patch:" + json::writeCompact(*fx.patch);
        ++patchSerializations_;
    } else if (fx.state) {
        desired = "blob:" + *fx.state;
    }
    // A new state blob is loaded into a fresh instance when the current one
    // may be processing: CLAP's state.load runs on the main thread and a
    // plugin need not guard its DSP against a concurrent process() (semantic
    // patches are designed for live changes and stay in place). A quarantined
    // instance is never recreated implicitly on edits: fx.restart or replacing
    // the plug-in/isolation recreates it.
    const bool quarantined =
        e.instance && e.instance->processFault() != host::Instance::ProcessFault::None;
    const bool freshForState = !quarantined && e.instance && !fx.patch && fx.state &&
                               desired != e.appliedState && e.instance->processing();
    // Undo can return to the just-added FX, before it had any saved settings.
    // No state document exists to load in that case; recreate its defaults,
    // keeping any processing instance alive until its old plan is retired.
    const bool freshForDefaults =
        !quarantined && e.instance && desired.empty() && !e.appliedState.empty();
    if (!e.instance || e.pluginId != fx.plugin.id || e.isolation != fx.isolation || freshForState ||
        freshForDefaults) {
        // The plan playing now may still use the old instance: keep it alive
        // until prune() says every plan that could use it is gone.
        if (e.instance) retire(std::move(e.instance));
        auto info = resolve_(fx.plugin);
        if (!info) {
            instances_.erase(id);
            return std::move(info).error();
        }
        if (overrides_.mode(*info) == LoadMode::Disable) {
            instances_.erase(id);
            return LoadOverrides::disabled(*info);
        }
        bool fallback = false;
        const model::Isolation effective = resolveIsolation(fx, *info, &fallback);
        const bool isolated =
            effective == model::Isolation::SharedBridge || effective == model::Isolation::Dedicated;
        std::shared_ptr<host::BridgeProcess> bridge;
        if (effective == model::Isolation::SharedBridge) {
            if (!sharedBridge_ || host::bridgeProcessFailed(sharedBridge_)) {
                auto spawned = host::createBridgeProcess();
                if (!spawned) {
                    instances_.erase(id);
                    return std::move(spawned).error();
                }
                sharedBridge_ = std::move(*spawned);
            }
            bridge = sharedBridge_;
        }
        auto made = host::Instance::create(*info, identity_, isolated, std::move(bridge));
        if (!made) {
            instances_.erase(id);
            return std::move(made).error();
        }
        // What the pool knew was the old instance's, except the parameter slots
        // that plans keep (modulatedParams).
        Entry fresh;
        fresh.instance = std::move(*made);
        if (mainWake_) fresh.instance->setMainThreadWake(*mainWake_);
        fresh.pluginId = fx.plugin.id;
        fresh.isolation = fx.isolation;
        fresh.effective = effective;
        fresh.fallback = fallback;
        fresh.modulated = std::move(e.modulated);
        e = std::move(fresh);
        if (auto state = inactiveState(id, fx)) {
            auto restored = e.instance->loadState(state->data);
            if (!restored) {
                instances_.erase(id);
                return restored.error();
            }
            e.appliedState = desired;
        }
        inactive_.erase(id);
    }
    // An unchanged patch can be activated again at a new rate. The
    // plug-in would then read the WAV again, even after a file swap.
    if (desired == e.appliedState && fx.patch) {
        if (auto ok = music_code::playerMaterial(fx.plugin, *fx.patch); !ok) {
            restart(id);
            return ok.error();
        }
    }
    if (desired != e.appliedState && !desired.empty() &&
        e.instance->processFault() == host::Instance::ProcessFault::None) {
        if (fx.patch) {
            SUPPLE_TRY(applyStoredPatch(*this, id, *e.instance, fx, desired));
        } else {
            auto it = session.blobs.find(*fx.state);
            if (it == session.blobs.end())
                return Error("engine.blob_missing", id.str() + " refers to a missing state blob",
                             "/fx/" + id.str() + "/state",
                             "load a project/preset containing the missing FX state blob or "
                             "capture its state again");
            SUPPLE_TRY(e.instance->loadState(it->second->data));
        }
        e.appliedState = desired;
    }
    if (e.instance->processFault() == host::Instance::ProcessFault::None) e.appliedFx = own;
    service(id);
    return e.instance.get();
}

bool InstancePool::patchable(Id id, const model::FxInstance& fx) const {
    const auto it = instances_.find(id);
    if (it == instances_.end()) return false;
    const Entry& e = it->second;
    return e.instance && !e.instance->failed() && !e.failure && !e.restarting && fx.patch &&
           e.pluginId == fx.plugin.id && e.isolation == fx.isolation &&
           e.appliedState.starts_with("patch:");
}

Result<host::Instance::Notifications> InstancePool::applyPatch(Id id, const model::FxInstance& fx,
                                                               const Session& session) {
    if (!patchable(id, fx))
        return Error("engine.patch_unpatchable", id.str() + " needs a compile for its patch",
                     "/fx/" + id.str(), "reload the session");
    Entry& e = instances_[id];
    const auto* stored = session.fx.entry(id);
    const std::shared_ptr<const model::FxInstance> own =
        stored && stored->value.get() == &fx ? stored->value : nullptr;
    if (!own || e.appliedFx != own) {
        auto desired = "patch:" + json::writeCompact(*fx.patch);
        ++patchSerializations_;
        if (desired != e.appliedState) {
            SUPPLE_TRY(applyStoredPatch(*this, id, *e.instance, fx, desired));
            e.appliedState = std::move(desired);
        }
    }
    e.appliedFx = own;
    return service(id);
}

std::shared_ptr<const model::Blob> InstancePool::inactiveState(Id id,
                                                               const model::FxInstance& fx) const {
    const auto old = inactive_.find(id);
    if (old == inactive_.end() || fx.patch || old->second.base->plugin != fx.plugin ||
        old->second.base->state != fx.state)
        return {};
    return old->second.blob;
}

Result<std::shared_ptr<const model::Blob>> InstancePool::currentState(
    Id id, const model::FxInstance& fx) const {
    if (auto state = inactiveState(id, fx)) return state;
    const std::shared_ptr<const model::Blob> none;
    const auto it = instances_.find(id);
    if (fx.patch || it == instances_.end()) return none;
    const auto& entry = it->second;
    auto* player = entry.instance.get();
    // A still-running old plan must never win over a deliberate change to
    // the stored sound while the next plan prepares.
    if (!player || player->failed() || entry.failure || player->info().semantic ||
        entry.pluginId != fx.plugin.id || player->info().format != fx.plugin.format ||
        entry.appliedState != (fx.state ? "blob:" + *fx.state : ""))
        return none;
    auto saved = player->saveState();
    if (!saved) {
        if (saved.error().code == "host.state.unsupported") return none;
        return Error("fx.state",
                     "could not read the current settings of " + id.str() + " (" +
                         saved.error().message + ")",
                     "/fx/" + id.str(),
                     "check the plug-in and retry when it can save its settings");
    }
    if (saved->empty()) return none;
    return std::make_shared<const model::Blob>(model::Blob{std::move(*saved)});
}

void InstancePool::releaseTakeFx(Id id, const Session& session) {
    const auto it = instances_.find(id);
    if (it == instances_.end()) return;
    const auto& fx = session.fx.entry(id)->value;
    // A plug-in need not signal a file or editor change before the switch.
    // A failed save leaves this instance as the only owner of the settings.
    // Keep it until a later attempt succeeds. Project save reports the error.
    auto saved = currentState(id, *fx);
    if (!saved) return;
    if (*saved && (!fx->state || *fx->state != "sha256:" + sha256Hex((*saved)->data)))
        inactive_[id] = {fx, std::move(*saved)};
    instances_.erase(it);
}

void InstancePool::pruneInactiveTakes(const Session& session) {
    std::erase_if(inactive_, [&](const auto& p) {
        const auto* fx = session.fx.find(p.first);
        return !fx || !inactiveState(p.first, *fx);
    });
    if (instances_.empty()) return;
    // A take copy owns distinct FX. The old settings stay in the model for
    // undo or a later switch. Muting an item keeps its selected take open.
    const auto discard = [&](const auto& owners) {
        for (const auto& entry : owners) {
            const auto& owner = *entry.value;
            if (owner.activeTake && owner.takes.size() == 1) continue;
            for (Id take : owner.takes)
                if (take != owner.activeTake)
                    if (const auto* t = session.takes.find(take))
                        for (Id fx : t->chain) releaseTakeFx(fx, session);
        }
    };
    discard(session.items);
    discard(session.clips);
}

void InstancePool::prune(const Session& session, std::uint64_t liveGeneration) {
    pruneInactiveTakes(session);
    const model::FrozenObjects frozen(session);
    for (auto it = instances_.begin(); it != instances_.end();)
        it = session.fx.contains(it->first) && !frozen.owner(it->first) ? std::next(it)
                                                                        : instances_.erase(it);
    std::erase_if(retired_, [&](const auto& r) { return r.first <= liveGeneration; });
    racks_->prune(session, liveGeneration);
}

void InstancePool::retire(std::unique_ptr<host::Instance> instance) {
    // Its editor goes now, while the window it is embedded in still exists
    // (the UI reopens it on the replacement); the instance may play on.
    instance->closeEditor();
    retired_.emplace_back(generation_, std::move(instance));
}

void InstancePool::restart(Id id) {
    inactive_.erase(id);
    if (auto it = instances_.find(id); it != instances_.end()) {
        if (it->second.instance) retire(std::move(it->second.instance));
        instances_.erase(it);
        ++availabilityChanges_;
    }
}

std::vector<std::pair<Id, std::string>> InstancePool::failed() const {
    std::vector<std::pair<Id, std::string>> out;
    for (const auto& [id, e] : instances_)
        if (e.failure)
            out.emplace_back(id, e.failure->message);
        else if (e.instance && e.instance->failed())
            out.emplace_back(id, e.instance->failure());
    return out;
}

host::Instance* InstancePool::find(Id id) const {
    auto it = instances_.find(id);
    return it == instances_.end() ? nullptr : it->second.instance.get();
}

namespace {
Error instanceFailureError(Id id, const host::Instance& instance) {
    const auto fault = instance.processFault();
    if (fault == host::Instance::ProcessFault::Error)
        return Error("engine.plugin_process", instance.failure(), "/fx/" + id.str(),
                     "Use fx.restart to recreate this instance from its saved state");
    if (fault == host::Instance::ProcessFault::NonFinite)
        return Error("engine.plugin_nonfinite", instance.failure(), "/fx/" + id.str(),
                     "Use fx.restart to recreate this instance from its saved state");
    return Error("engine.bridge_failed", instance.failure(), "/fx/" + id.str(),
                 "Use fx.restart to recreate this instance");
}
}  // namespace

host::Instance::Notifications InstancePool::service(Id id) {
    auto it = instances_.find(id);
    if (it == instances_.end() || !it->second.instance) return {};
    auto& entry = it->second;
    const bool wasRestarting = entry.restarting, wasActive = entry.instance->active(),
               wasFailed = entry.failure.has_value();
    const std::uint32_t wasLatency = entry.rawLatency;
    // A restart requested while processing happens here once it has stopped.
    entry.instance->serviceMainThread();
    auto notes = entry.instance->takeNotifications();
    entry.restarting = entry.instance->restartPending();
    if (entry.instance->processFault() != host::Instance::ProcessFault::None && !entry.failure)
        entry.failure = instanceFailureError(id, *entry.instance);
    if (entry.instance->active() && !entry.failure) {
        if (!entry.activated) entry.activatedAt = std::filesystem::file_time_type::clock::now();
        entry.activated = true;
        const std::uint32_t latency = entry.instance->latency();
        notes.latencyChanged |= latency != entry.rawLatency;
        // A modulated parameter may be what moved it (ADR-0096).
        if (latency != entry.rawLatency && entry.modulatedNow) entry.latencyHit = true;
        entry.rawLatency = latency;
    }
    if (!entry.instance->active() && !entry.failure && !notes.restartError &&
        entry.instance->processRequested() && entry.instance->sampleRate() > 0 &&
        entry.instance->maxFrames() > 0) {
        auto activated =
            entry.instance->activate(entry.instance->sampleRate(), 1, entry.instance->maxFrames());
        if (!activated) notes.restartError = activated.error();
    }
    if (notes.restartError && !entry.failure) {
        entry.failure = notes.restartError;
        entry.failure->path = "/fx/" + id.str();
        entry.failure->hint = "Use fx.restart to recreate this instance from its saved state";
    }
    if (entry.restarting != wasRestarting || entry.instance->active() != wasActive ||
        entry.failure.has_value() != wasFailed || entry.rawLatency != wasLatency)
        ++availabilityChanges_;
    if (notes.paramsRescan) entry.clearedAutomation.clear();
    for (const auto& clear : notes.paramsClear)
        if (clear.flags & (CLAP_PARAM_CLEAR_ALL | CLAP_PARAM_CLEAR_AUTOMATIONS)) {
            if (std::find(entry.clearedAutomation.begin(), entry.clearedAutomation.end(),
                          clear.id) == entry.clearedAutomation.end())
                entry.clearedAutomation.push_back(clear.id);
        }
    return notes;
}

void InstancePool::rememberLatency(Id id, std::uint32_t latency) {
    if (auto it = instances_.find(id); it != instances_.end()) {
        it->second.latency = latency;
        it->second.rawLatency = it->second.instance->latency();
    }
}

bool InstancePool::restarting(Id id) const {
    auto it = instances_.find(id);
    return it != instances_.end() && it->second.restarting;
}

std::vector<const host::Instance*> InstancePool::restartingInstances() const {
    std::vector<const host::Instance*> out;
    for (const auto& [id, e] : instances_) {
        ++restartLookups_;
        if (e.restarting && e.instance) out.push_back(e.instance.get());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::uint32_t InstancePool::rememberedLatency(Id id) const {
    auto it = instances_.find(id);
    return it == instances_.end() ? 0 : it->second.latency;
}

const Error* InstancePool::failure(Id id) const {
    auto it = instances_.find(id);
    return it != instances_.end() && it->second.failure ? &*it->second.failure : nullptr;
}

std::vector<std::pair<Id, Error>> InstancePool::failedErrors() const {
    std::vector<std::pair<Id, Error>> out;
    for (const auto& [id, entry] : instances_) {
        if (entry.failure)
            out.emplace_back(id, *entry.failure);
        else if (entry.instance && entry.instance->failed())
            out.emplace_back(id, instanceFailureError(id, *entry.instance));
    }
    return out;
}

std::string InstancePool::failureIncident(Id id) const {
    const auto it = instances_.find(id);
    if (it == instances_.end() || !it->second.instance || !it->second.instance->failed() ||
        it->second.instance->processFault() != host::Instance::ProcessFault::None)
        return {};
    return it->second.instance->bridgeIncident();
}

std::vector<Id> InstancePool::bridgeThreadsRefused() const {
    std::vector<Id> out;
    for (const auto& [id, entry] : instances_)
        if (entry.instance && !entry.instance->failed() && entry.instance->bridgeThreadRefused())
            out.push_back(id);
    return out;
}

bool InstancePool::automationCleared(Id id, std::uint32_t param) const {
    auto it = instances_.find(id);
    return it != instances_.end() &&
           std::find(it->second.clearedAutomation.begin(), it->second.clearedAutomation.end(),
                     param) != it->second.clearedAutomation.end();
}

// Both forget the session object the instance was configured from: it no
// longer describes the instance, so the next get() compares by text.
void InstancePool::acknowledgeOutputPatch(Id id, const json::Value& patch) {
    if (auto it = instances_.find(id); it != instances_.end() && it->second.instance) {
        it->second.appliedState = "patch:" + json::writeCompact(patch);
        it->second.appliedFx.reset();
    }
}

void InstancePool::acknowledgeOutputState(Id id, const std::string& hash) {
    if (auto it = instances_.find(id); it != instances_.end() && it->second.instance) {
        it->second.appliedState = "blob:" + hash;
        it->second.appliedFx.reset();
    }
}

bool InstancePool::automationCleared(Id id) const {
    const auto it = instances_.find(id);
    return it != instances_.end() && !it->second.clearedAutomation.empty();
}

std::vector<std::uint32_t> InstancePool::modulatedParams(Id id,
                                                         std::span<const std::uint32_t> now) {
    auto it = instances_.find(id);
    if (it == instances_.end()) return {now.begin(), now.end()};
    it->second.modulatedNow = !now.empty();
    auto& set = it->second.modulated;
    for (std::uint32_t param : now)
        if (const auto at = std::lower_bound(set.begin(), set.end(), param);
            at == set.end() || *at != param)
            set.insert(at, param);
    return set;
}

bool InstancePool::modulationDisabled(Id id, const std::string& routes) {
    auto it = instances_.find(id);
    if (it == instances_.end()) return false;
    auto& e = it->second;
    if (e.latencyHit) {
        e.latencyHit = false;
        e.modulationOff = routes;
    }
    if (e.modulationOff && *e.modulationOff != routes) e.modulationOff.reset();
    return e.modulationOff.has_value();
}

bool InstancePool::modulationDisabled(Id id) const {
    const auto it = instances_.find(id);
    return it != instances_.end() && (it->second.latencyHit || it->second.modulationOff);
}

void InstancePool::noteAutomation(Id id, std::uint32_t param, const std::string& key) {
    if (auto it = instances_.find(id); it != instances_.end())
        it->second.automated.insert_or_assign(param, key);
}

void InstancePool::noteManualValue(Id id, std::uint32_t param) {
    if (auto it = instances_.find(id); it != instances_.end()) it->second.automated.erase(param);
}

const std::map<std::uint32_t, std::string>& InstancePool::automatedKeys(Id id) const {
    static const std::map<std::uint32_t, std::string> empty;
    const auto found = instances_.find(id);
    return found == instances_.end() ? empty : found->second.automated;
}

bool InstancePool::anyAutomationCleared() const {
    return std::any_of(instances_.begin(), instances_.end(),
                       [](const auto& entry) { return !entry.second.clearedAutomation.empty(); });
}

void InstancePool::resetAutomation(Id id) {
    if (auto it = instances_.find(id); it != instances_.end()) it->second.clearedAutomation.clear();
}

}  // namespace supple::engine
