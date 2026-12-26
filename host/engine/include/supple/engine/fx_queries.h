// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "supple/engine/plugin_library.h"
#include "supple/json/json.h"
#include "supple/model/session.h"

namespace supple::engine {

// What the plug-ins of the session say about themselves: from the instance that plays where there
// is one, else from a probe of the library's. Model thread.
class FxQueries {
  public:
    class Client {
      public:
        virtual ~Client() = default;
        virtual model::Session view() const = 0;
        virtual InstancePool& instances() = 0;
        // The rate the FX play at: the engine's, or the project's while it is stopped.
        virtual double playingRate() const = 0;
    };
    FxQueries(PluginLibrary& library, Client& client) : library_(library), client_(client) {}

    // The plug-in's semantic schema; null for one without the extension.
    Result<json::Value> schema(const model::FxInstance& fx);
    Result<json::Value> factoryPatches(model::Id id, const model::FxInstance& fx);
    // The programs a VST3 lists with the settings the FX has: a bank may be among them. None for
    // others.
    Result<std::vector<host::NativePreset>> programs(model::Id id, const model::FxInstance& fx);
    // An instance of its own that has taken over the settings the FX has now, those of the
    // running one where there is one.
    Result<std::unique_ptr<host::Instance>> twin(model::Id id, const model::FxInstance& fx);
    // Its CLAP parameters as a new instance has them.
    Result<std::vector<host::ParamInfo>> params(const model::FxInstance& fx);
    // The same with the FX's patch, state and parameters restored: a plug-in's list and flags may
    // depend on them.
    Result<std::vector<host::ParamInfo>> stateParams(model::Id id, const model::FxInstance& fx);
    Result<std::uint32_t> sidechainChannels(const model::FxInstance& fx);  // 0: no key input
    // It sends notes or MIDI (ADR-0068).
    Result<bool> outputsNotes(model::Id id, const model::FxInstance& fx);
    Result<bool> acceptsNotes(model::Id id, const model::FxInstance& fx);
    // The names it gives notes now (CLAP_EXT_NOTE_NAME).
    Result<std::vector<host::NoteNameInfo>> noteNames(model::Id id, const model::FxInstance& fx);
    // Its audio ports (ADR-0020), as the instance that plays settled on them where there is one.
    Result<host::PluginPorts> ports(model::Id id, const model::FxInstance& fx);
    // The latency it reports, in samples: activated at the project's rate when nothing plays it.
    // `compensated`: in the frames the plan makes up for, with oversampling and offline FX.
    Result<std::uint32_t> latencySamples(model::Id id, const model::FxInstance& fx,
                                         bool compensated = false);
    // The FX's complete patch after `patch` is applied (merged, or in its place when `replace`),
    // as the plug-in accepts it.
    Result<json::Value> mergedPatch(const model::FxInstance& fx, const json::Value& patch,
                                    bool replace);
    Result<std::string> describe(const model::FxInstance& fx, bool changedOnly);
    // A parameter's name for people, where commands use a semantic key or a plain id.
    std::string paramName(model::Id id, const std::string& param);

    // What `values` (by parameter name or id, a number or the plug-in's text) make of the FX.
    struct PlainEdit {
        model::FxInstance fx;
        std::shared_ptr<const model::Blob> state;  // fx.state names it
        json::Value changed;                       // the values as they were set
    };
    Result<PlainEdit> withPlainParams(model::Id id, const json::Value& values);
    // `state`, the opaque one of `fx`, with the plug-in's own values in it instead of those that
    // automation had given it (FxInstance::displaced).
    Result<std::shared_ptr<const model::Blob>> settledState(const model::FxInstance& fx,
                                                            const model::Blob& state);

    // The probes of one load, so that each FX is restored once and each failure met once. The FX
    // objects must outlive it.
    struct ModValidation {
        const model::Session& session;
        std::map<const model::FxInstance*, Result<std::unique_ptr<host::Instance>>> probes = {};
        // Under a bridge override (one process per probe) the FX share probes, see validateMod().
        std::map<std::string, std::unique_ptr<host::Instance>> pristine = {};
        std::map<std::string, const model::FxInstance*> restoredFor = {};
        std::map<const model::FxInstance*, Error> failures = {};
    };
    // Where a cable into a plug-in ends.
    struct ModTarget {
        std::string canonical;    // the reference a new cable stores
        std::uint32_t param = 0;  // its CLAP id
        // Only the parameter's envelope moves it (every VST3 parameter): an active one must
        // carry the cable.
        bool envelope = false;
    };
    // Whether a cable can drive the parameter `key` of the FX, and which one it is. With
    // `validation` the FX comes from a session being opened, and an ambiguous name binds as the
    // plan binds it.
    Status validateMod(model::Id id, const model::FxInstance& fx, const std::string& key,
                       const std::string& path, std::shared_ptr<const model::Blob> blob = {},
                       ModValidation* validation = nullptr, ModTarget* target = nullptr);
    // Where a parameter stands, in its envelope's unit: physical for a semantic key, the plug-in's
    // plain value otherwise. The running instance says it, else a probe with the FX's settings.
    Result<double> envelopeValue(model::Id id, const model::FxInstance& fx, const std::string& key,
                                 std::uint32_t param);

  private:
    struct Probe {
        std::unique_ptr<host::Instance> own;
        host::Instance* use = nullptr;
    };
    // The library's kept probe for a plug-in of the session; refused for a frozen FX.
    Result<host::Instance*> probe(const model::FxInstance& fx);
    // A probe for a one-off job on `fx`: a fresh instance, except under Bridge when the FX carries
    // a saved state or patch (loading it replaces everything), where the kept one is borrowed so
    // that a call does not start a process of its own.
    Result<Probe> probeFor(const host::PluginInfo& info, const model::FxInstance& fx);
    // Gives `probe` the settings that the FX has now, and `fx` the same. The running plug-in need
    // not have said what changed in its editor, so it is asked.
    Status restoreCurrent(host::Instance& probe, model::Id id, model::FxInstance& fx);
    // Why the instance that plays `id` cannot answer, or none.
    std::optional<Error> failure(model::Id id, const host::Instance& live);
    Result<host::Instance*> validationProbe(const model::FxInstance& fx,
                                            const std::shared_ptr<const model::Blob>& blob,
                                            ModValidation& validation);
    Result<std::unique_ptr<host::Instance>> restoredProbe(
        const model::FxInstance& fx, const model::Session& session,
        const std::shared_ptr<const model::Blob>& blob);

    PluginLibrary& library_;
    Client& client_;
};
}  // namespace supple::engine
