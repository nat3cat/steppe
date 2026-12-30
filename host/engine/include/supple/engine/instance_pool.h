// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The plug-in instances a session's FX play through (spec:
// docs/specs/session-plugins.md).
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/base/result.h"
#include "supple/engine/load_overrides.h"
#include "supple/host/instance.h"
#include "supple/model/session.h"

namespace supple::engine {

namespace detail {
class RackPool;  // the module instances of racks
}

// The own values of an opaque plug-in that the state of `fx` has elsewhere: whoever loads that
// state into an instance sets them after it.
std::map<std::uint32_t, double> displacedValues(const model::FxInstance& fx);

// Owns the plugin instances for a session's fx objects (main thread). An
// instance is created on first use and reused while its plugin stays the
// same; its patch or state is (re)applied when the model's changes.
class InstancePool {
  public:
    using Resolver = std::function<Result<host::PluginInfo>(const model::PluginRef&)>;
    InstancePool(Resolver resolve, host::HostIdentity identity = {});
    ~InstancePool();
    // Main thread, before use. Also applies to replaced/retired instances.
    void setMainThreadWake(MainThreadWake& wake);
    std::vector<host::Instance*> instances() const;

    // The instance for `id`, configured from `fx` (patch or state blob from
    // `session`). A plugin that cannot be found is an error the caller may
    // turn into a pass-through placeholder.
    Result<host::Instance*> get(model::Id id, const model::FxInstance& fx,
                                const model::Session& session);
    // Whether a changed patch of `fx` can reach
    // its instance without a compile. The instance exists, has not failed
    // and waits on no restart, was made for the same plug-in and isolation,
    // and was configured from a patch, as `fx` is.
    bool patchable(model::Id id, const model::FxInstance& fx) const;
    // Applies `fx`'s patch to that instance as get() would, then services
    // it, and returns what service() reported: the caller compiles when any
    // of it reaches a plan.
    Result<host::Instance::Notifications> applyPatch(model::Id id, const model::FxInstance& fx,
                                                     const model::Session& session);
    // Once no plan can use them, release FX belonging to non-selected
    // takes on items and clips. Also used with the engine stopped.
    void pruneInactiveTakes(const model::Session& session);
    // On the model thread, gives `fx` the latest opaque settings, even if
    // a take just became active and its player hasn't loaded yet: the state,
    // whose bytes this returns, and with it `params` and which of them the
    // state has displaced. An empty pointer leaves `fx` as it stands. A save
    // failure is distinct from a plug-in that doesn't offer opaque state.
    Result<std::shared_ptr<const model::Blob>> currentState(model::Id id,
                                                            model::FxInstance& fx) const;
    // Also destroys instances whose fx no longer exists in `session` (call it once
    // no plan uses them), keeping their settings for undo, and replaced
    // instances retired at a generation up to `liveGeneration` (the newest plan
    // the audio side has adopted).
    void prune(const model::Session& session, std::uint64_t liveGeneration = UINT64_MAX);
    // Instances replaced from now on may still be used by plans before
    // `generation` (the real-time engine sets the next plan's generation).
    void setGeneration(std::uint64_t generation);
    // The racks' module instances, which follow the same generations and
    // pruning.
    detail::RackPool& racks() { return *racks_; }
    // The next get() for `id` creates a new instance from what the session has
    // (fx.restart); the old one lives until prune().
    void restart(model::Id id);
    // The same, but the new one takes over what the old one holds and the
    // session doesn't know, as every instance does that replaces another.
    void renew(model::Id id);
    // The FX have the ids that `now` gives from here on, those of `session`. None: that one isn't
    // there, and another has its id.
    void renamed(const model::Session& session,
                 const std::function<std::optional<model::Id>(model::Id)>& now);
    // An edit gives `fx` the state it has, which is therefore not what a plug-in made of it before.
    void forgetKept(model::Id id, const model::FxInstance& fx);
    // The next get() gives `id` the state the session has, although it had that one before: the
    // plug-in may have changed without a word.
    void loadAgain(model::Id id);
    // The session has the state `hash` as a version of its own now: undoing
    // that version must not bring it back.
    void settingsSaved(model::Id id, const std::string& hash);
    // How many bytes are kept of settings that only undo can ask for. The newest
    // stay whatever their size.
    void setKeptLimit(std::size_t bytes) { keptLimit_ = bytes; }
    // Where an fx left on inherit runs: a stock plug-in (one in the stock
    // directory) in process, any other at this default (inherit means in
    // process), in process when it is bridged and no bridge executable is set.
    // It applies as instances are made: an instance made before keeps its
    // process until it is made again (fx.restart, a new plug-in, a project
    // opened). In process unless set.
    void setDefaultIsolation(model::Isolation isolation);
    model::Isolation defaultIsolation() const { return defaultIsolation_; }
    // What its plug-ins and rack modules are told as they are made. A device's pool stays at
    // Realtime: some sound different otherwise.
    void setRenderMode(host::RenderMode mode) { renderMode_ = mode; }
    host::RenderMode renderMode() const { return renderMode_; }
    // The stock plug-ins' directory; host::stockPluginDir() unless set.
    void setStockDir(std::filesystem::path dir);
    // Whether `info` is one of the stock plug-ins (in the stock directory).
    bool isStock(const host::PluginInfo& info) const;
    // How this run loads named plug-ins (plugin.override). A pool takes its own copy
    // on the main thread, when it is made; a disabled plug-in is refused by
    // get() with plugin.disabled, a bridged one is made on a dedicated bridge
    // whatever its fx asked, and neither the pool's default nor a stock
    // directory changes that. A changed override reaches instances already made
    // only through restartPlugin().
    void setOverrides(LoadOverrides overrides) { overrides_ = std::move(overrides); }
    const LoadOverrides& overrides() const { return overrides_; }
    // Retires the instances of one plug-in (every fx of it): the next get()
    // makes new ones, and the old stay until prune() like a renew().
    void restartPlugin(std::string_view format, std::string_view id);
    // The plug-ins, one entry each, with an instance in this process that was
    // active at some point and has not failed: a run that ended cleanly with
    // them loaded normally. `since` is when the first of their instances was
    // seen active (the file system's clock, so that it compares with a crash
    // report's file time): the run says nothing about a report written after
    // it.
    struct Ran {
        host::PluginInfo info;
        std::filesystem::file_time_type since;
    };
    std::vector<Ran> ranInProcess() const;
    // Where `id`'s instance runs, or would if it were made now.
    model::Isolation effectiveIsolation(model::Id id, const model::FxInstance& fx) const;
    // Where `fx` would run on inherit.
    model::Isolation inheritedIsolation(const model::FxInstance& fx) const;
    // Instances on inherit made in process because no bridge was set.
    std::vector<model::Id> isolationFallbacks() const;
    // Instances that failed (bridge crash/hang, reactivation failure, or
    // quarantined process fault), with the reason.
    std::vector<std::pair<model::Id, std::string>> failed() const;
    host::Instance* find(model::Id id) const;
    // Main thread: service and retain restart or process-fault failures until
    // fx.restart/replacement. A latency that moved since the last service (a
    // plug-in restarted, e.g. a low-latency mode) is reported as latencyChanged.
    host::Instance::Notifications service(model::Id id);
    // The plug-in asked for a restart that waits for its processing to stop:
    // plans leave it off their executors (its stage passes through,
    // compensated) until service() has restarted it.
    bool restarting(model::Id id) const;
    // Those instances, sorted, in one pass over the pool: a compile takes
    // them once, not once per stage.
    std::vector<const host::Instance*> restartingInstances() const;
    // Counts the changes service() makes to what a compile reads of an
    // instance (restarting, active, failed, latency) and the restarts asked
    // of the pool: two compiles of one session differ only if it moved.
    std::uint64_t availabilityChanges() const { return availabilityChanges_; }
    // Pool entries visited to find which instances are restarting: a
    // compile's cost by count.
    std::uint64_t restartLookups() const { return restartLookups_; }
    std::vector<std::pair<model::Id, Error>> failedErrors() const;
    // The id of the local crash report the death of this instance's bridge may have caused,
    // or empty: not isolated, not failed, the bridge did not die of a signal or an
    // exception, or its end has not been observed yet (the next service of the failed
    // instance does). The report may not exist.
    std::string failureIncident(model::Id id) const;
    // Isolated instances whose bridge audio thread was refused its class.
    std::vector<model::Id> bridgeThreadsRefused() const;
    const Error* failure(model::Id id) const;
    std::uint32_t rememberedLatency(model::Id id) const;
    void rememberLatency(model::Id id, std::uint32_t latency);  // what a plan compensated
    bool automationCleared(model::Id id, std::uint32_t param) const;
    bool automationCleared(model::Id id) const;  // for any of its parameters
    // The parameters that envelopes moved, each with the key it is automated under. A plug-in keeps
    // the last value it was sent, so the pool keeps what it had of its own: the patch's value, or
    // for an opaque plug-in the value it stood at when the first envelope came to it, or was
    // moved to since. A state read meanwhile has the envelope's value, so whoever keeps one keeps
    // the own values with it (FxInstance::displaced), and whoever loads one is given them.
    // Main thread, for as long as the instance lives.
    void noteAutomation(model::Id id, std::uint32_t param, const std::string& key);
    void noteOwnValue(model::Id id, std::uint32_t param, double value);  // a hand set it
    void noteManualValue(model::Id id, std::uint32_t param);  // it is its own again as it stands
    const std::map<std::uint32_t, std::string>& automatedKeys(model::Id id) const;
    // The plain value of a parameter that automation may have moved off it.
    std::optional<double> ownValue(model::Id id, const model::FxInstance& fx,
                                   std::uint32_t param) const;
    // `patch`, read from the running plug-in, with those values in it.
    void putOwnValues(model::Id id, const model::FxInstance& fx, json::Value& patch) const;
    // An opaque plug-in's `params` as they stand apart from automation, and which of them a state
    // it saves now has elsewhere.
    void putOwnParams(model::Id id, model::FxInstance& fx) const;
    // The parameters that a plan has automated and that weren't given back yet, by CLAP id, with
    // their own values. A plan sends those that it doesn't automate, so they are back at its first
    // frame, however far ahead it is rendered.
    std::vector<std::pair<std::uint32_t, double>> returning(model::Id id,
                                                            const model::FxInstance& fx) const;
    // Gives every parameter back its own value that no envelope of `session` moves any more. Once
    // no plan that automated it can send.
    void returnAutomated(const model::Session& session);
    // Gives one its own value while its envelope stays, for a hand that writes it from there on.
    void takeBack(model::Id id, const model::FxInstance& fx, std::uint32_t param);
    // How often own values were sent to `id` or arrived: its state changed, and nobody edited it.
    std::uint64_t returns(model::Id id) const;
    // Asked at every service: once what was given back has arrived, a state has it too.
    void settleReturned(model::Id id);
    bool anyAutomationCleared() const;   // for any instance
    void resetAutomation(model::Id id);  // explicit model reload
    // Main thread, from a plan's prepare: the CLAP parameters of `id` any plan
    // has modulated, `now` added, sorted. A plan keeps a memo slot for each,
    // so one carried from an earlier plan always fits, and a parameter no
    // longer modulated can still be sent its 0.
    std::vector<std::uint32_t> modulatedParams(model::Id id, std::span<const std::uint32_t> now);
    // A modulated FX whose latency keeps moving: service() marks an FX that the
    // last prepared plan modulated (noteModulated) when its latency changes more
    // often than an edit of the FX explains. A prepare asks with `routes`, the
    // text of the routes and rack cables into it: the first ask after the mark
    // keeps that text and says disabled; later asks say disabled while the text
    // is the same. A route edit or a replaced instance ends it; so does
    // reopening the project, which makes a new pool.
    void noteModulated(model::Id id, bool modulated);
    bool modulationDisabled(model::Id id, const std::string& routes);
    bool modulationDisabled(model::Id id) const;  // for reports
    // Main thread, only after applying plug-in-originated values to its model
    // patch: acknowledge that patch without sending it back on the next get().
    void acknowledgeOutputPatch(model::Id id, const json::Value& patch);
    // The equivalent acknowledgement for captured opaque state, `fx`'s.
    void acknowledgeOutputState(model::Id id, const model::FxInstance& fx);

    std::size_t retired() const { return retired_.size(); }
    // FX patches get() has serialized to compare or apply them (tests
    // count them).
    std::size_t patchSerializations() const { return patchSerializations_; }
    std::size_t size() const { return instances_.size(); }

  private:
    std::unique_ptr<detail::RackPool> racks_;
    std::size_t patchSerializations_ = 0;
    struct Entry {
        std::unique_ptr<host::Instance> instance;
        std::string pluginId;
        model::Isolation isolation = model::Isolation::InProcess;  // as the fx asked
        model::Isolation effective = model::Isolation::InProcess;  // where it runs
        bool fallback = false;         // inherit, bridged default, but no bridge: in process
        std::uint32_t latency = 0;     // prepared stage frames
        std::uint32_t rawLatency = 0;  // plug-in frames at its activation rate
        bool restarting = false;       // a restart the plug-in asked for waits on processing
        bool activated = false;        // it was active when last serviced, at some point
        std::filesystem::file_time_type activatedAt;  // when that was first seen
        std::optional<Error> failure;
        std::vector<std::uint32_t> clearedAutomation;
        std::map<std::uint32_t, std::string> automated;
        // The own values, plain, of what automation holds and of what was given back and has
        // not arrived; not of a semantic one.
        std::map<std::uint32_t, double> own;
        std::uint64_t returns = 0;
        int returning = 0;                         // services until what was given back has arrived
        std::vector<std::uint32_t> modulated;      // modulatedParams(), sorted
        bool modulatedNow = false;                 // the last prepare bound a route or cable
        int latencyMoves = 0;                      // since then or the FX's last edit
        double latencyRate = 0;                    // the sample rate they were seen at
        bool latencyHit = false;                   // more of them than an edit explains
        std::string routes;                        // as last asked with
        std::optional<std::string> modulationOff;  // the routes disabled for it
        std::string appliedState;                  // settingsKey() of what was last applied
        // The model's object it was applied from, while that is the
        // session's own (kept, so its address cannot be reused).
        std::shared_ptr<const model::FxInstance> appliedFx;
    };
    void retire(std::unique_ptr<host::Instance> instance);
    // Loads a state and gives the plug-in its own values that the state has elsewhere.
    static Status load(Entry& entry, const model::Blob& state,
                       const std::map<std::uint32_t, double>& own);
    // Its own value for `param`, if it has one to go back to.
    static std::optional<double> valueBack(const Entry& entry, const model::FxInstance& fx,
                                           std::uint32_t param);
    static void giveBack(Entry& entry, const model::FxInstance& fx, std::uint32_t param);
    model::Isolation resolveIsolation(const model::FxInstance& fx, const host::PluginInfo& info,
                                      bool* fallback) const;
    model::Isolation defaultIsolation_ = model::Isolation::InProcess;
    host::RenderMode renderMode_ = host::RenderMode::Realtime;
    LoadOverrides overrides_;
    mutable std::optional<std::optional<std::filesystem::path>> stockDir_;  // found when needed
    mutable std::optional<std::filesystem::path> sessionDir_;
    MainThreadWake* mainWake_ = nullptr;
    Resolver resolve_;
    host::HostIdentity identity_;
    std::shared_ptr<host::BridgeProcess> sharedBridge_;
    std::map<model::Id, Entry> instances_;
    // What a plain plug-in held when its instance went or took other settings,
    // where the session has something else because the plug-in never said so.
    // It belongs to the state the instance had been given: an FX that has that
    // state again (an active take, an undo) gets this instead.
    struct Kept {
        model::Id fx;
        std::string plugin, format;
        std::string state;  // Entry::appliedState
        std::shared_ptr<const model::Blob> blob;
        std::map<std::uint32_t, double> own;  // where the blob may have automation's values
    };
    std::vector<Kept> kept_;  // the oldest first
    std::size_t keptLimit_ = std::size_t{256} << 20;
    std::vector<Kept>::const_iterator keptSettings(model::Id id, const model::FxInstance& fx) const;
    // Reads an instance's own state; empty when it has none to give.
    Result<std::shared_ptr<const model::Blob>> settings(model::Id id, const Entry& entry) const;
    // False when the plug-in could not say what it holds.
    bool keepSettings(model::Id id, const Entry& entry);
    void trimKept(const model::Session& session);
    void drop(model::Id id);
    std::vector<std::pair<std::uint64_t, std::unique_ptr<host::Instance>>> retired_;
    std::uint64_t generation_ = 0;
    std::uint64_t availabilityChanges_ = 0;
    mutable std::uint64_t restartLookups_ = 0;
};

}  // namespace supple::engine
