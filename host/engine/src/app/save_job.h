// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <atomic>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include "project/media_stage.h"
#include "supple/engine/app.h"

namespace supple::engine {
// Where a save has the project's media.
struct MediaMove {
    std::filesystem::path from, to;
    bool first = false;      // an unsaved project's, which go with it
    bool elsewhere = false;  // to another folder; else they stay
};

// EngineApp::startSave()'s.
struct SaveJob {
    std::filesystem::path path;
    bool history = false;
    EngineApp::SaveReply reply;
    cmd::Dispatcher* bus = nullptr;  // whose job it is
    std::string id;
    std::shared_ptr<const std::atomic<bool>> cancelled;

    std::shared_ptr<MediaStage> stage;  // the worker's until `made` is there
    std::shared_future<Status> made;
    int rounds = 0;        // how often a worker was given files to copy
    bool waiting = false;  // for a recording, and has said so
};
}  // namespace supple::engine
