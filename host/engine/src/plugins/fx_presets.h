// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Effects as preset entries, shared by FX chain presets, track templates and
// rack presets (rack.md#modules-as-files): an entry is a model FxInstance with the plug-in's
// name and its settings as a semantic patch or base64 state, independent of
// session ids.
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "supple/base/result.h"
#include "supple/host/scan.h"
#include "supple/json/value.h"
#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::engine {
class EngineApp;
}

namespace supple::engine::detail {

// The effects, in order, as preset entries: the semantic patch when the
// plug-in has one, else its state as base64 (from the model, or from a probe
// instance when the model holds only parameter values). With `live`, a plain
// plug-in that is running gives the state it holds now (a plug-in may change
// it without telling the host), without changing the model or its history;
// one whose state cannot be read keeps the model's, with an fx.state warning
// in `live`.
Result<std::vector<json::Value>> encodeEffects(EngineApp& app, const model::Session& s,
                                               const std::vector<model::Id>& chain,
                                               std::vector<schema::Warning>* live = nullptr);

// How the model names an installed plug-in, whatever name found it.
inline model::PluginRef pluginRef(const host::PluginInfo& info) {
    return {info.format, info.id, info.name, info.vendor, info.version};
}

// A preset entry checked and ready to add: its plug-in installed, its patch
// merged or its state loaded once (nothing changes the model yet).
struct PreparedFx {
    model::FxInstance fx;
    std::shared_ptr<const model::Blob> blob;
};

// Checks entries (their JSON paths under `base`): errors chain.invalid and
// chain.plugin_missing, or the plug-in's own when its state does not load.
Result<std::vector<PreparedFx>> prepareEffects(EngineApp& app,
                                               const std::vector<json::Value>& entries,
                                               const std::string& base);

// The same effects as a step records them, for a merge to add what the step did whatever has become
// of the file they were read from: a state is there by its hash, which the kept versions hold.
std::vector<json::Value> recordEffects(const std::vector<PreparedFx>& prepared);
// Recorded effects, ready to add. One with a state needs no plug-in to be installed.
Result<std::vector<PreparedFx>> recordedEffects(EngineApp& app,
                                                const std::vector<json::Value>& entries,
                                                const std::string& base);

// The bytes of the state with this hash in any kept version, so that the log need not hold them;
// null when none has it.
std::shared_ptr<const model::Blob> keptState(EngineApp& app, const std::string& hash);

// Gives `fx` the settings the running plug-in has now, an editor edit the
// model has not seen included: a patch, or a state whose bytes go to `blob`,
// with the own values that automation has displaced in it. Without a running
// one `fx` stays as it is. Changes neither session nor history.
Status captureLiveState(EngineApp& app, model::Id id, model::FxInstance& fx,
                        std::shared_ptr<const model::Blob>& blob);

// `state`, `fx`'s, with the own values in it that automation had displaced, for a file
// that holds nothing but a state. A plug-in that a second instance cannot do that with
// keeps the state, and `fx.displaced` says so; `why`: what stood in the way.
std::shared_ptr<const model::Blob> settleState(EngineApp& app, model::FxInstance& fx,
                                               std::shared_ptr<const model::Blob> state,
                                               std::string* why = nullptr);

// The arguments of fx.state.capture that give the FX `id` the opaque settings of `fx`.
json::Value stateCaptureArgs(model::Id id, const model::FxInstance& fx);

// Creates a prepared effect, in no chain, in the open transaction; its id. `of`: as for
// EditTxn::create.
model::Id installEffect(EngineApp& app, PreparedFx& prepared, std::optional<model::Id> of = {});

// Creates prepared effects and appends them to `chain`; their ids.
std::vector<std::string> installEffects(EngineApp& app, std::vector<PreparedFx>& prepared,
                                        std::vector<model::Id>& chain);

// How the model refers to a state's bytes: "sha256:<hex>".
std::string stateHash(std::span<const std::uint8_t> bytes);

}  // namespace supple::engine::detail
