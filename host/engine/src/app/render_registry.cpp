// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/render_registry.h"

namespace supple::engine {
std::string RenderRegistry::reserve() {
    std::lock_guard lock(mutex_);
    return "rd_" + std::to_string(++rendered_);
}

void RenderRegistry::publish(std::string id, const std::filesystem::path& file) {
    std::lock_guard lock(mutex_);
    files_[std::move(id)] = file;
}

std::string RenderRegistry::remember(const std::filesystem::path& file) {
    std::string id = reserve();
    publish(id, file);
    return id;
}

Result<std::filesystem::path> RenderRegistry::find(std::string_view id) const {
    std::lock_guard lock(mutex_);
    if (const auto it = files_.find(id); it != files_.end()) return it->second;
    return Error("engine.unknown_render", "no such render " + std::string(id), {},
                 "render.mix returns a render id; use it or a WAV path");
}

const json::Value* RenderRegistry::meters(model::Id fx) const {
    const auto it = meters_.find(fx.str());
    return it == meters_.end() ? nullptr : &it->second;
}

void RenderRegistry::clear() {
    {
        std::lock_guard lock(mutex_);
        files_.clear();
    }
    meters_.clear();
    queue_.clear();
}
}  // namespace supple::engine
