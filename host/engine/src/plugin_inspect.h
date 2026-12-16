// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A catalogue probe and an FX on a channel describe the same parameters.
#pragma once
#include <supple/engine/app.h>

namespace supple::engine {
inline constexpr std::size_t kMaxListedParams = 512;
struct ParameterListing {
    json::Value params;
    std::int64_t total = 0;
};
ParameterListing plainParams(const model::FxInstance& fx, std::span<const host::ParamInfo> params,
                             std::string_view filter);
ParameterListing semanticParams(const json::Value& params, bool vst3, std::string_view filter,
                                std::size_t limit);

// Start from fx's stored patch or the factory defaults. Never pass a live
// instance here. The disposable probe and the app's scratch take the same path.
Result<json::Value> checkedPatch(host::Instance& in, const model::FxInstance& fx,
                                 const json::Value& patch, bool replace);
Error patchError(Error error, std::string_view path = "/patch");
void registerPluginDescribe(cmd::Registry& registry);
}  // namespace supple::engine
