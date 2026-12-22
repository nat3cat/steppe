// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Studio-independent sample bindings for generated instruments (ADR-0128).
#pragma once

#include <supple/base/result.h>
#include <supple/json/json.h>
#include <supple/model/objects.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace supple::host {
class Instance;
}

namespace supple::engine::music_code {
const json::Value* materialLocation(const json::Value& patch);
// A sample selector or the exact two-component suffix of an older library
// path. Other file properties and user-picked files keep their usual meaning.
std::string materialDigest(std::string_view script, std::string_view location);

// Model/worker threads only. The plug-in sees an absolute filename. The
// project, captured presets and guarded edits keep the original reference.
// Return an empty path when the patch has no project recording reference.
Result<std::filesystem::path> playerMaterial(const model::PluginRef& plugin,
                                             const json::Value& patch);
Status applyPlayerPatch(host::Instance& in, const model::FxInstance& fx, const json::Value& patch,
                        std::uint32_t mode, std::string_view serialized = {});
Result<json::Value> playerPatch(host::Instance& in, const model::FxInstance& fx,
                                const json::Value* update = nullptr);
}  // namespace supple::engine::music_code
