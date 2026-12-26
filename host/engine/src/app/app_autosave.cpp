// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's autosaves (docs/specs/session-model.md#autosaves-and-unsaved-projects).
#include <algorithm>
#include <chrono>
#include <future>
#include <memory>
#include <utility>
#include "app/autosaves.h"
#include "app/project_file.h"
#include "app/scratch_session.h"
#include "supple/engine/app.h"

namespace supple::engine {

namespace fs = std::filesystem;

namespace {
constexpr std::uint64_t kAutosaveIntervalMs = 60'000;
}  // namespace

fs::path EngineApp::autosaveDir() const {
    return file_->path.empty() ? scratchSession_->folder() : autosaveFolder(file_->path);
}

fs::path EngineApp::newerAutosave(const fs::path& project) const {
    if (project.empty()) return {};
    const auto newer =
        autosavesAfter(project, project == file_->path ? file_->through : std::nullopt);
    return newer.empty() ? fs::path() : newer.front();
}

std::optional<std::uint64_t> EngineApp::autosaveDueMs() const {
    if (autosaving_ || autosaveDir().empty() || versions().heads() == written_.heads)
        return std::nullopt;
    return written_.ms + kAutosaveIntervalMs;
}

void EngineApp::serviceAutosave() {
    if (autosaving_ &&
        autosaving_->written.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        finishAutosave();
    if (const auto due = autosaveDueMs(); due && *due <= serviceClockMs()) startAutosave();
}

void EngineApp::startAutosave() {
    if (file_->path.empty()) scratchSession_->hold();
    auto next = std::make_shared<NextAutosave>(NextAutosave{
        .folder = autosaveDir(),
        .above = file_->path.empty() ? 0 : file_->through.value_or(0),
        .project = versions().snapshot(false),
        .held = file_->held,
        .journals = file_->journals,
        .maxBytes = options_.maxProjectBytes,
    });
    auto write = std::make_shared<std::packaged_task<WrittenAutosave()>>(
        [next = std::move(next)] { return writeAutosave(std::move(*next)); });
    autosaving_ = std::make_unique<Autosaving>(Autosaving{versions().heads(), write->get_future()});
    // It goes on when the jobs are asked to stop: what it holds may be all that a crash leaves.
    startJob([write = std::move(write)](StopToken) { (*write)(); });
}

void EngineApp::finishAutosave() {
    if (!autosaving_) return;
    const WrittenAutosave made = autosaving_->written.get();
    file_->forgetJournals(made.retired);
    written_.ms = serviceClockMs();  // after a failure too: the next try waits an interval
    if (made.written)
        written_.heads = std::move(autosaving_->heads);
    else
        emit("engine.error", json::Value(made.written.error().toString()));
    autosaving_.reset();
}

}  // namespace supple::engine
