// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/plugin_failures.h"
#include <utility>
#include "supple/cmd/bus.h"
#include "supple/engine/engine_status.h"
#include "supple/engine/instance_pool.h"

namespace supple::engine {
void PluginFailures::check(const InstancePool& pool, EngineStatus* status) {
    FxFailures failed;
    for (const auto& [id, error] : pool.failedErrors()) {
        // The incident can be known later than the failure.
        const FxFailure& now =
            failed.emplace(id, FxFailure{error.message, pool.failureIncident(id)}).first->second;
        const bool fresh = !reported_.contains(id);
        if (!fresh && !status) continue;
        // fx.failed and failed_errors have one shape.
        auto report = json::Value::object(
            {{"fx", id.str()}, {"reason", error.message}, {"error", cmd::encodeError(error)}});
        if (!now.incident.empty()) report["incident"] = now.incident;
        if (status) {
            status->failedFx.push_back(id.str());
            status->failedErrors.asArray().push_back(report);
        }
        if (fresh) env_.emit("fx.failed", std::move(report));
    }
    reported_ = std::move(failed);  // one that recovered can fail afresh
}
}  // namespace supple::engine
