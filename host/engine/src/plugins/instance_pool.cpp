// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/instance_pool.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>

#include "music/music_material.h"
#include "rack/rack_pool.h"
#include "supple/base/sha256.h"
#include "supple/clap/semantic_params.h"
#include "supple/engine/music.h"
#include "supple/host/app_paths.h"
#include "supple/host/bridge.h"
#include "supple/model/freeze.h"
#include "supple/params/params.h"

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

model::Isolation InstancePool::inheritedIsolation(const model::FxInstance& fx) const {
    const auto info = resolve_(fx.plugin);
    if (!info) return defaultIsolation_;
    model::FxInstance inherits = fx;
    inherits.isolation = model::Isolation::Inherit;
    return resolveIsolation(inherits, *info, nullptr);
}

void InstancePool::restartPlugin(std::string_view format, std::string_view id) {
    for (auto it = instances_.begin(); it != instances_.end();) {
        if (it->second.instance && it->second.instance->info().format == format &&
            it->second.instance->info().id == id) {
            (void)keepSettings(it->first, it->second);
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

std::map<std::uint32_t, double> displacedValues(const model::FxInstance& fx) {
    std::map<std::uint32_t, double> own;
    for (const std::uint32_t param : fx.displaced)
        if (const auto value = fx.params.find(param); value != fx.params.end()) own.insert(*value);
    return own;
}

namespace {
// What tells the settings of an opaque FX apart: its state, and the own values that go with it.
std::string settingsKey(const model::FxInstance& fx) {
    if (!fx.state) return {};
    std::string key = "blob:" + *fx.state;
    for (const auto& [param, value] : displacedValues(fx))
        key +=
            " " + std::to_string(param) + "=" + std::to_string(std::bit_cast<std::uint64_t>(value));
    return key;
}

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
    } else {
        desired = settingsKey(fx);
    }
    // A new state blob is loaded into a fresh instance when the current one
    // is processing, or an executor is about to start it: CLAP's state.load runs on the main thread
    // and a plugin need not guard its DSP against a concurrent process() (semantic patches are
    // designed for live changes and stay in place). A quarantined instance is never recreated
    // implicitly on edits: fx.restart or replacing the plug-in/isolation recreates it.
    const bool quarantined =
        e.instance && e.instance->processFault() != host::Instance::ProcessFault::None;
    std::optional<host::Instance::Hold> hold;
    if (!quarantined && e.instance && !fx.patch && fx.state && desired != e.appliedState)
        hold.emplace(*e.instance);
    const bool freshForState = hold && !*hold;
    // Undo can return to the just-added FX, before it had any saved settings.
    // No state document exists to load in that case; recreate its defaults,
    // keeping any processing instance alive until its old plan is retired.
    const bool freshForDefaults =
        !quarantined && e.instance && desired.empty() && !e.appliedState.empty();
    const bool fresh = !e.instance || e.pluginId != fx.plugin.id || e.isolation != fx.isolation ||
                       freshForState || freshForDefaults;
    if (fresh) {
        hold.reset();
        // The plan playing now may still use the old instance: keep it alive
        // until prune() says every plan that could use it is gone.
        if (e.instance) {
            (void)keepSettings(id, e);
            retire(std::move(e.instance));
        }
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
        Entry next;
        next.instance = std::move(*made);
        SUPPLE_TRY(next.instance->setRenderMode(renderMode_));
        if (mainWake_) next.instance->setMainThreadWake(*mainWake_);
        next.pluginId = fx.plugin.id;
        next.isolation = fx.isolation;
        next.effective = effective;
        next.fallback = fallback;
        next.modulated = std::move(e.modulated);
        e = std::move(next);
        if (const auto kept = keptSettings(id, fx); kept != kept_.end()) {
            auto restored = load(e, *kept->blob, kept->own);
            if (!restored) {
                instances_.erase(id);
                return restored.error();
            }
            e.appliedState = desired;
            kept_.erase(kept);
        }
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
        if (!fresh) (void)keepSettings(id, e);
        if (fx.patch) {
            SUPPLE_TRY(applyStoredPatch(*this, id, *e.instance, fx, desired));
        } else if (const auto kept = keptSettings(id, fx); kept != kept_.end()) {
            SUPPLE_TRY(load(e, *kept->blob, kept->own));
            kept_.erase(kept);
        } else {
            auto it = session.blobs.find(*fx.state);
            if (it == session.blobs.end())
                return Error("engine.blob_missing", id.str() + " refers to a missing state blob",
                             "/fx/" + id.str() + "/state",
                             "load a project/preset containing the missing FX state blob or "
                             "capture its state again");
            SUPPLE_TRY(load(e, *it->second, displacedValues(fx)));
        }
        e.appliedState = desired;
        e.latencyMoves = 0;
    }
    hold.reset();  // a restart that the state asked for takes it itself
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
            e.latencyMoves = 0;
        }
    }
    e.appliedFx = own;
    return service(id);
}

// --- settings the project doesn't have ------------------------------------------------------

std::vector<InstancePool::Kept>::const_iterator InstancePool::keptSettings(
    Id id, const model::FxInstance& fx) const {
    if (fx.patch) return kept_.end();
    return std::find_if(kept_.begin(), kept_.end(), [&, state = settingsKey(fx)](const Kept& k) {
        return k.fx == id && k.plugin == fx.plugin.id && k.format == fx.plugin.format &&
               k.state == state;
    });
}

Result<std::shared_ptr<const model::Blob>> InstancePool::settings(Id id, const Entry& entry) const {
    const std::shared_ptr<const model::Blob> none;
    auto* player = entry.instance.get();
    if (!player || player->failed() || entry.failure || player->info().semantic ||
        entry.appliedState.starts_with("patch:"))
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

Result<std::shared_ptr<const model::Blob>> InstancePool::currentState(Id id,
                                                                      model::FxInstance& fx) const {
    const auto hashOf = [](const model::Blob& blob) { return "sha256:" + sha256Hex(blob.data); };
    // A still-running old plan must never win over a deliberate change to
    // the stored sound while the next plan prepares.
    if (const auto it = instances_.find(id);
        it != instances_.end() && !fx.patch && it->second.instance &&
        it->second.pluginId == fx.plugin.id &&
        it->second.instance->info().format == fx.plugin.format &&
        it->second.appliedState == settingsKey(fx)) {
        auto held = settings(id, it->second);
        if (held && *held) {
            fx.state = hashOf(**held);
            putOwnParams(id, fx);
        }
        return held;
    }
    const auto kept = keptSettings(id, fx);
    if (kept == kept_.end()) return std::shared_ptr<const model::Blob>();
    fx.state = hashOf(*kept->blob);
    fx.displaced.clear();
    for (const auto& [param, value] : kept->own) {
        fx.params.insert_or_assign(param, value);
        fx.displaced.insert(param);
    }
    return kept->blob;
}

bool InstancePool::keepSettings(Id id, const Entry& entry) {
    // A plug-in need not signal a file or editor change.
    auto held = settings(id, entry);
    if (!held) return false;
    // The own values that go with a state are changed with it.
    if (!*held || entry.appliedState.starts_with("blob:sha256:" + sha256Hex((*held)->data)))
        return true;
    Kept kept{id,
              entry.pluginId,
              entry.instance->info().format,
              entry.appliedState,
              std::move(*held),
              entry.own};
    std::erase_if(kept_, [&](const Kept& k) {
        return k.fx == id && k.plugin == kept.plugin && k.format == kept.format &&
               k.state == kept.state;
    });
    kept_.push_back(std::move(kept));
    return true;
}

void InstancePool::trimKept(const Session& session) {
    // What the session itself asks for has no other copy. The rest is for undo.
    constexpr std::size_t kMost = 1024;
    std::size_t bytes = 0, count = 0;
    for (auto it = kept_.end(); it != kept_.begin();) {
        --it;
        const auto* fx = session.fx.find(it->fx);
        if (fx && keptSettings(it->fx, *fx) == it) continue;
        bytes += it->blob->data.size();
        if (++count > 1 && (bytes > keptLimit_ || count > kMost)) it = kept_.erase(it);
    }
}

void InstancePool::forgetKept(Id id, const model::FxInstance& fx) {
    if (const auto kept = keptSettings(id, fx); kept != kept_.end()) kept_.erase(kept);
}

void InstancePool::loadAgain(Id id) {
    const auto it = instances_.find(id);
    if (it == instances_.end()) return;
    const auto held = settings(id, it->second);
    if (!held || !*held) return;
    it->second.appliedState = "blob:sha256:" + sha256Hex((*held)->data);
    it->second.appliedFx.reset();
}

void InstancePool::settingsSaved(Id id, const std::string& hash) {
    std::erase_if(kept_, [&](const Kept& k) {
        return k.fx == id && hash == "sha256:" + sha256Hex(k.blob->data);
    });
}

void InstancePool::pruneInactiveTakes(const Session& session) {
    // A take copy owns distinct FX. The old settings stay in the model for
    // undo or a later switch. Muting an item keeps its selected take open.
    const auto discard = [&](const auto& owners) {
        for (const auto& entry : owners) {
            const auto& owner = *entry.value;
            if (owner.activeTake && owner.takes.size() == 1) continue;
            for (Id take : owner.takes)
                if (take != owner.activeTake)
                    if (const auto* t = session.takes.find(take))
                        for (Id fx : t->chain)
                            // One that can't say what it holds is the only owner of it and
                            // stays until it can. Project save reports the error.
                            if (const auto it = instances_.find(fx);
                                it != instances_.end() && keepSettings(fx, it->second))
                                instances_.erase(it);
        }
    };
    if (!instances_.empty()) {
        discard(session.items);
        discard(session.clips);
    }
    trimKept(session);
}

void InstancePool::prune(const Session& session, std::uint64_t liveGeneration) {
    const model::FrozenObjects frozen(session);
    for (auto it = instances_.begin(); it != instances_.end();) {
        if (session.fx.contains(it->first) && !frozen.owner(it->first)) {
            ++it;
            continue;
        }
        // Undo may bring the FX back.
        (void)keepSettings(it->first, it->second);
        it = instances_.erase(it);
    }
    pruneInactiveTakes(session);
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
    std::erase_if(kept_, [&](const Kept& k) { return k.fx == id; });
    drop(id);
}

void InstancePool::renew(Id id) {
    if (const auto it = instances_.find(id); it != instances_.end())
        (void)keepSettings(id, it->second);
    drop(id);
}

void InstancePool::renamed(const Session& session,
                           const std::function<std::optional<Id>(Id)>& now) {
    std::map<Id, Entry> moved;
    std::vector<Id> elsewhere;
    for (auto it = instances_.begin(); it != instances_.end();) {
        const auto at = it++;
        const auto to = now(at->first);
        if (!to) elsewhere.push_back(at->first);
        if (!to || *to == at->first) continue;
        auto entry = instances_.extract(at);
        entry.key() = *to;
        moved.insert(std::move(entry));
    }
    // Two of one plug-in with the same settings in the project are the same to get(), and what
    // only the running one holds would go to the other.
    const auto alike = [&](Id id, const std::string& plugin, const std::string& state) {
        const auto* other = session.fx.find(id);
        return other && !other->patch && other->plugin.id == plugin && settingsKey(*other) == state;
    };
    for (const Id id : elsewhere) {
        const Entry& entry = instances_.at(id);
        const bool same = alike(id, entry.pluginId, entry.appliedState);
        if (!same && !moved.contains(id)) continue;  // get() keeps its settings and replaces it
        if (!same) (void)keepSettings(id, entry);
        drop(id);
    }
    instances_.merge(moved);
    std::erase_if(kept_, [&](Kept& kept) {
        const auto to = now(kept.fx);
        if (!to) return alike(kept.fx, kept.plugin, kept.state);
        kept.fx = *to;
        return false;
    });
}

void InstancePool::drop(Id id) {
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
    // (One that the callback is still to have restarts from there.)
    entry.restarting = entry.instance->restartPending() && !entry.instance->expected();
    if (entry.instance->processFault() != host::Instance::ProcessFault::None && !entry.failure)
        entry.failure = instanceFailureError(id, *entry.instance);
    if (entry.instance->active() && !entry.failure) {
        if (!entry.activated) entry.activatedAt = std::filesystem::file_time_type::clock::now();
        entry.activated = true;
        const std::uint32_t latency = entry.instance->latency();
        notes.latencyChanged |= latency != entry.rawLatency;
        if (latency != entry.rawLatency && entry.modulatedNow) {
            // An edit, or another rate, moves it once, and a plug-in that restarts for it perhaps
            // twice. Then a modulated parameter is what does (ADR-0096).
            constexpr int kByEdit = 2;
            if (std::exchange(entry.latencyRate, entry.instance->sampleRate()) !=
                entry.instance->sampleRate())
                entry.latencyMoves = 0;
            if (++entry.latencyMoves > kByEdit) entry.latencyHit = true;
        }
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
        it->second.latencyMoves = 0;
    }
}

void InstancePool::acknowledgeOutputState(Id id, const model::FxInstance& fx) {
    if (auto it = instances_.find(id); it != instances_.end() && it->second.instance) {
        // One without a state is made again when the project asks for it.
        it->second.appliedState = fx.state ? settingsKey(fx) : "blob:";
        it->second.appliedFx.reset();
        it->second.latencyMoves = 0;
        // It holds this state itself, not what an earlier instance made of it.
        std::erase_if(
            kept_, [&](const Kept& k) { return k.fx == id && k.state == it->second.appliedState; });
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
    auto& set = it->second.modulated;
    for (std::uint32_t param : now)
        if (const auto at = std::lower_bound(set.begin(), set.end(), param);
            at == set.end() || *at != param)
            set.insert(at, param);
    return set;
}

void InstancePool::noteModulated(Id id, bool modulated) {
    if (const auto it = instances_.find(id); it != instances_.end())
        it->second.modulatedNow = modulated;
}

bool InstancePool::modulationDisabled(Id id, const std::string& routes) {
    auto it = instances_.find(id);
    if (it == instances_.end()) return false;
    auto& e = it->second;
    if (e.routes != routes) {
        e.routes = routes;
        e.latencyMoves = 0;
    }
    if (e.latencyHit) {
        e.latencyMoves = 0;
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

// --- what automation moves -------------------------------------------------------------------

namespace {
// The description of a semantic plug-in's parameter; none if it isn't there.
std::unique_ptr<params::DescribedParam> describedParam(host::Instance& in, std::uint32_t param) {
    const auto schema = in.semanticSchema();
    const json::Value* all = schema && schema->isObject() ? schema->find("params") : nullptr;
    if (all && all->isObject())
        for (const auto& entry : all->asObject())
            if (auto d = params::fromDescription(entry.key, entry.value);
                d && (*d)->spec.id == param)
                return std::move(*d);
    return nullptr;
}

double patchValue(const params::ParamSpec& spec, const std::optional<json::Value>& patch) {
    if (patch && patch->isObject())
        if (const auto* values = patch->find("params"); values && values->isObject())
            if (const auto* v = values->find(std::string(spec.key)))
                if (const auto physical = params::fromJson(spec, *v)) return *physical;
    return spec.def;
}
}  // namespace

Status InstancePool::load(Entry& e, const model::Blob& state,
                          const std::map<std::uint32_t, double>& own) {
    SUPPLE_TRY(e.instance->loadState(state.data));
    e.automated.clear();
    e.own.clear();
    e.returning = 0;
    for (const auto& [param, value] : own) {
        // One that the plug-in has no longer is no reason to refuse the rest.
        if (!e.instance->setParam(param, value)) continue;
        e.own.emplace(param, value);
        ++e.returns;
        e.returning = 2;
    }
    return okStatus();
}

void InstancePool::noteAutomation(Id id, std::uint32_t param, const std::string& key) {
    const auto it = instances_.find(id);
    if (it == instances_.end() || !it->second.instance) return;
    Entry& e = it->second;
    // Before an envelope moves it, a plug-in stands at its own value.
    if (!e.instance->info().semantic && !e.automated.contains(param) && !e.own.contains(param))
        if (const auto stands = e.instance->paramValue(param)) e.own.emplace(param, *stands);
    e.automated.insert_or_assign(param, key);
}

void InstancePool::noteOwnValue(Id id, std::uint32_t param, double value) {
    if (auto it = instances_.find(id); it != instances_.end())
        if (const auto own = it->second.own.find(param); own != it->second.own.end())
            own->second = value;
}

void InstancePool::noteManualValue(Id id, std::uint32_t param) {
    if (auto it = instances_.find(id); it != instances_.end()) {
        it->second.automated.erase(param);
        it->second.own.erase(param);
    }
}

const std::map<std::uint32_t, std::string>& InstancePool::automatedKeys(Id id) const {
    static const std::map<std::uint32_t, std::string> empty;
    const auto found = instances_.find(id);
    return found == instances_.end() ? empty : found->second.automated;
}

std::optional<double> InstancePool::ownValue(Id id, const model::FxInstance& fx,
                                             std::uint32_t param) const {
    const auto it = instances_.find(id);
    if (it == instances_.end() || !it->second.instance) return std::nullopt;
    const Entry& e = it->second;
    if (const auto own = e.own.find(param); own != e.own.end()) return own->second;
    if (!e.instance->info().semantic || !e.automated.contains(param)) return std::nullopt;
    const auto described = describedParam(*e.instance, param);
    if (!described) return std::nullopt;
    return params::toClap(described->spec, patchValue(described->spec, fx.patch));
}

void InstancePool::putOwnValues(Id id, const model::FxInstance& fx, json::Value& patch) const {
    const auto it = instances_.find(id);
    if (it == instances_.end() || !it->second.instance || !patch.isObject()) return;
    const auto* values = patch.find("params");
    if (!values || !values->isObject()) return;
    std::map<std::string, json::Value> own;
    for (const auto& [param, key] : it->second.automated)
        if (const auto described = describedParam(*it->second.instance, param);
            described && values->find(described->key))
            own[described->key] =
                params::toJson(described->spec, patchValue(described->spec, fx.patch));
    for (auto& [key, value] : own) patch["params"][key] = std::move(value);
}

void InstancePool::putOwnParams(Id id, model::FxInstance& fx) const {
    const auto it = instances_.find(id);
    if (it == instances_.end() || !it->second.instance || it->second.pluginId != fx.plugin.id)
        return;
    const Entry& e = it->second;
    for (auto& [param, value] : fx.params)
        if (const auto stands = e.instance->paramValue(param)) value = *stands;
    fx.displaced.clear();
    // Whether the state has one elsewhere, only its bytes could say: automation goes on while it
    // is read, and what a VST3's controller says does not follow it.
    for (const auto& [param, value] : e.own) {
        fx.params.insert_or_assign(param, value);
        fx.displaced.insert(param);
    }
}

std::optional<double> InstancePool::valueBack(const Entry& e, const model::FxInstance& fx,
                                              std::uint32_t param) {
    // One whose automation the plug-in stopped means something else to it by now.
    if (std::ranges::find(e.clearedAutomation, param) != e.clearedAutomation.end())
        return std::nullopt;
    const auto params = e.instance->params();
    const auto info = std::ranges::find(params, param, [](const auto& p) { return p.id; });
    if (info == params.end() || (info->flags & CLAP_PARAM_IS_READONLY)) return std::nullopt;
    if (e.instance->info().semantic)
        if (const auto described = describedParam(*e.instance, param))
            return params::toClap(described->spec, patchValue(described->spec, fx.patch));
    const auto own = e.own.find(param);
    return own == e.own.end() ? std::nullopt : std::optional(own->second);
}

std::vector<std::pair<std::uint32_t, double>> InstancePool::returning(
    Id id, const model::FxInstance& fx) const {
    std::vector<std::pair<std::uint32_t, double>> out;
    const auto it = instances_.find(id);
    if (it == instances_.end() || !it->second.instance || it->second.instance->failed() ||
        it->second.failure)
        return out;
    for (const auto& [param, key] : it->second.automated)
        if (const auto value = valueBack(it->second, fx, param)) out.emplace_back(param, *value);
    return out;
}

void InstancePool::giveBack(Entry& e, const model::FxInstance& fx, std::uint32_t param) {
    const auto value = valueBack(e, fx, param);
    if (!value) {
        e.own.erase(param);
        return;
    }
    if (!e.instance->setParam(param, *value)) return;
    ++e.returns;
    e.returning = 2;
}

void InstancePool::returnAutomated(const Session& s) {
    if (std::none_of(instances_.begin(), instances_.end(),
                     [](const auto& entry) { return !entry.second.automated.empty(); }))
        return;
    std::set<std::pair<Id, std::string_view>> moved;
    for (const auto& entry : s.envelopes) {
        const auto& env = *entry.value;
        if (env.target.object.kind == model::Kind::Fx && env.active &&
            (!env.points.empty() || !model::effectivePoints(s, entry.id).empty()))
            moved.emplace(env.target.object, env.target.param);
    }
    for (auto& [id, e] : instances_) {
        const auto* fx = s.fx.find(id);
        if (!fx || !e.instance || e.instance->failed() || e.failure) continue;
        for (auto it = e.automated.begin(); it != e.automated.end();) {
            if (moved.contains({id, it->second})) {
                ++it;
                continue;
            }
            const std::uint32_t param = it->first;
            it = e.automated.erase(it);
            giveBack(e, *fx, param);
        }
    }
}

void InstancePool::takeBack(Id id, const model::FxInstance& fx, std::uint32_t param) {
    const auto it = instances_.find(id);
    if (it == instances_.end() || !it->second.instance || it->second.instance->failed() ||
        it->second.failure || !it->second.automated.contains(param))
        return;
    giveBack(it->second, fx, param);
}

std::uint64_t InstancePool::returns(Id id) const {
    const auto it = instances_.find(id);
    return it == instances_.end() ? 0 : it->second.returns;
}

// The plug-in has taken what was queued for it when the block after the request to process is
// over, so a service later.
void InstancePool::settleReturned(Id id) {
    const auto it = instances_.find(id);
    if (it == instances_.end() || !it->second.returning || !it->second.instance ||
        it->second.instance->processRequested() || --it->second.returning)
        return;
    Entry& e = it->second;
    std::erase_if(e.own, [&](const auto& own) { return !e.automated.contains(own.first); });
    ++e.returns;
}

bool InstancePool::anyAutomationCleared() const {
    return std::any_of(instances_.begin(), instances_.end(),
                       [](const auto& entry) { return !entry.second.clearedAutomation.empty(); });
}

void InstancePool::resetAutomation(Id id) {
    if (auto it = instances_.find(id); it != instances_.end()) it->second.clearedAutomation.clear();
}

}  // namespace supple::engine
