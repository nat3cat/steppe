// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the EngineApp sources split from app.cpp (app*.cpp) share.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string_view>

#include "recording.h"
#include "supple/engine/app.h"

namespace supple::engine {

namespace fs = std::filesystem;

constexpr std::uint64_t kAutosaveIntervalMs = 60'000;
constexpr int kAutosaveKeep = 5;
constexpr std::uint64_t kRestartGiveUpMs = 30'000;
// A touch envelope's hold ends this long after its last write (ADR-0061):
// nothing reports a strip control's release.
constexpr std::uint64_t kTouchReleaseMs = 500;

// Every project file the engine reads (opened, autosaves listed or
// recovered) checks its saved steps with the same rule (ADR-0076).
Status replayableStep(const model::Invocation& step);

// autosave-<n>.json's n (defined with the autosave code, app_autosave.cpp).
std::optional<std::uint64_t> autosaveIndex(std::string_view name);

Status recordingBounds(const model::Session& s, const detail::RecordingInfo& side,
                       std::uint64_t frames, double fileRate = 0);

namespace detail {
// One recording's hash worker and the file it reads. The worker opens the file and reads it a
// chunk at a time under `mutex`; a first save that is about to remove the scratch file takes the
// mutex between two chunks, closes the stream, and sets `held` until the file is where it will
// be. Then the worker opens it again there and starts over (`generation`). So no handle of ours
// is open on the file when it is removed, which Windows needs, and the hash is still the file's.
struct HashRead {
    explicit HashRead(fs::path file) : path(std::move(file)) {}
    std::mutex mutex;
    std::condition_variable wake;
    fs::path path;                 // where the file is now
    std::ifstream in;              // open only while the worker reads
    bool held = false;             // closed for a move that has not finished
    std::uint64_t generation = 1;  // changes when the file moves
};
}  // namespace detail

}  // namespace supple::engine
