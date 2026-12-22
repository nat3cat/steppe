// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "fresh_instance.h"

#include <utility>

#include "supple/clap/semantic_params.h"
#include "supple/json/json.h"

namespace supple::dsp_commands {
namespace {
// The plug-in's paths begin at its patch.
Error patchError(Error error) {
    error.path = "/patch" + error.path;
    for (auto& detail : error.details) detail = patchError(std::move(detail));
    return error;
}
}  // namespace

Result<std::unique_ptr<host::Instance>> freshInstance(const Host& host,
                                                      const host::PluginInfo& info,
                                                      const std::optional<json::Value>& patch) {
    auto made = host::Instance::create(info, host.identity);
    if (!made || !patch) return made;
    if (!(*made)->info().semantic)
        return Error("dsp.not_semantic", info.name + " takes no patch", "/patch",
                     "set it by plugin.load and param.set instead");
    if (auto applied = (*made)->setPatch(json::writeCompact(*patch), CLAP_SUPPLE_SET_MERGE);
        !applied)
        return patchError(std::move(applied).error());
    return made;
}

}  // namespace supple::dsp_commands
