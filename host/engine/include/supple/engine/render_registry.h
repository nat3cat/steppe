// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include "supple/base/result.h"
#include "supple/json/json.h"
#include "supple/model/session.h"

namespace supple::engine {
// A render set up now and run later in one go (render.queue.*), pinned to the version it was
// queued at. Transport-like state: not versioned, not saved with the project.
struct QueuedRender {
    std::string id, command, label;
    json::Value args;  // the render command's arguments
    std::uint64_t version = 0;
    std::string branch;  // whose version it is
    std::shared_ptr<const model::Session> pin;
    json::Value files;  // what a dry run said it would write
};

// What the open project has rendered in this run and has queued to render.
class RenderRegistry {
  public:
    // Render ids (rd_<n>) name a finished file for later commands. Any thread. An id is reserved
    // when its render starts and found once the file is published.
    std::string reserve();
    void publish(std::string id, const std::filesystem::path& file);
    std::string remember(const std::filesystem::path& file);  // both at once
    // Error: "engine.unknown_render".
    Result<std::filesystem::path> find(std::string_view id) const;

    // Each plug-in's readouts as the last mix render ended (render.mix), by FX id: what
    // fx.meters {from: "render"} reads. Model thread.
    void setMeters(std::map<std::string, json::Value> meters) { meters_ = std::move(meters); }
    const json::Value* meters(model::Id fx) const;

    // Model thread.
    std::vector<QueuedRender>& queue() { return queue_; }
    std::string nextQueueId() { return "q" + std::to_string(++queued_); }

    // For another project: its FX ids and versions mean other things. Render and queue ids go on
    // counting, so that an old one is unknown rather than another project's.
    void clear();

  private:
    mutable std::mutex mutex_;  // files_, rendered_
    std::map<std::string, std::filesystem::path, std::less<>> files_;
    std::uint64_t rendered_ = 0;
    std::map<std::string, json::Value> meters_;
    std::vector<QueuedRender> queue_;
    std::uint64_t queued_ = 0;
};
}  // namespace supple::engine
