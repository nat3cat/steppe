// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's saves whose media a worker copies (docs/specs/session-model.md#media).
#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <utility>
#include "app/background_job.h"
#include "app/save_job.h"
#include "supple/cmd/bus.h"
#include "supple/engine/app.h"

namespace supple::engine {

namespace fs = std::filesystem;

namespace {
// What came or changed while the worker copied, it copies as well: a take is as large as what was
// there before. Only the little that comes at the end is copied while everything waits.
constexpr int kRounds = 4;
}  // namespace

Result<std::string> EngineApp::startSave(const fs::path& where, bool history, SaveReply reply) {
    if (!commands_)
        return Error("project.save_job", "there is no bus to run a job", {}, "save without one");
    if (saving_ && saving_->cancelled->load()) (void)finishSave();  // its worker is about to notice
    if (saving_)
        return Error("project.saving",
                     "the project is being saved as " + saving_->path.string() + " already", {},
                     "wait for that job, or cancel it");
    const fs::path path = resolve(where);
    const MediaMove move = mediaMove(path);
    SUPPLE_TRY(mayMove(move));
    auto files = filesToMove(move);
    if (!files) return std::move(files).error();
    auto& jobs = commands_->jobs();
    const std::string id = jobs.create();
    saving_ = std::make_unique<SaveJob>(SaveJob{.path = path,
                                                .history = history,
                                                .reply = std::move(reply),
                                                .bus = commands_,
                                                .id = id,
                                                .cancelled = jobs.cancellationFlag(id)});
    stageSave(move, std::move(*files));
    return id;
}

std::optional<EngineApp::Saving> EngineApp::saving() const {
    if (!saving_ || saving_->cancelled->load()) return std::nullopt;
    return Saving{saving_->path, saving_->id};
}

void EngineApp::stageSave(const MediaMove& move, std::vector<fs::path> files) {
    SaveJob& job = *saving_;
    ++job.rounds;
    const auto originals = move.first ? MediaStage::Originals::Go : MediaStage::Originals::Stay;
    if (!job.stage || !job.stage->is(move.from, move.to, originals))
        job.stage = std::make_shared<MediaStage>(move.from, move.to, originals);
    auto work = std::make_shared<std::packaged_task<Status(StopToken)>>(
        [stage = job.stage, files = std::move(files), &jobs = job.bus->jobs(),
         id = job.id](StopToken stop) {
            const JobRun run(jobs, id, std::move(stop));
            return stage->make(files, {.stop = [&] { return run.cancelled(); },
                                       .progress =
                                           [&](double fraction, const fs::path& file) {
                                               run.progress(fraction,
                                                            "Copying " + file.filename().string());
                                           }});
        });
    job.made = work->get_future().share();
    startJob([this, work, bus = job.bus](StopToken stop) {
        (*work)(std::move(stop));
        // For job.wait, during which nothing ticks. Edit: a save has no place in a transaction.
        bus->post(
            "project.save",
            [this] {
                serviceSave();
                return okStatus();
            },
            cmd::Dispatcher::PostKind::Edit);
    });
}

void EngineApp::serviceSave() {
    if (!saving_ || saving_->made.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    if (!saving_->cancelled->load() && saving_->made.get()) {
        const MediaMove move = mediaMove(saving_->path);
        if (!mayMove(move)) {  // until the recording ends: tick() asks again
            if (!std::exchange(saving_->waiting, true) && saving_->bus == commands_)
                (void)commands_->jobs().progress(saving_->id, 1.0,
                                                 "Waiting for the recording to end");
            return;
        }
        saving_->waiting = false;
        const auto originals = move.first ? MediaStage::Originals::Go : MediaStage::Originals::Stay;
        auto files = filesToMove(move);
        if (files && !files->empty() && saving_->rounds < kRounds && saving_->bus == commands_ &&
            !(saving_->stage->is(move.from, move.to, originals) && saving_->stage->made(*files)))
            return stageSave(move, std::move(*files));
    }
    (void)finishSave();
}

Status EngineApp::finishSave() {
    if (!saving_) return okStatus();
    Status saved = saving_->made.get();
    // The jobs were stopped, for the program ends: what is left is copied here.
    const bool writes = saved || saved.error().code == "save.stopped";
    if (writes && !saving_->cancelled->load() && !mayMove(mediaMove(saving_->path)))
        SUPPLE_TRY(transport_.stop());
    if (!saving_) return okStatus();
    const std::unique_ptr<SaveJob> job = std::move(saving_);
    if (job->cancelled->load()) return okStatus();
    std::vector<schema::Warning> warnings;
    if (writes) saved = writeProject(job->path, &warnings, job->history, job->stage.get());
    if (job->bus == commands_) {
        auto& jobs = commands_->jobs();
        if (saved)
            (void)jobs.complete(job->id, job->reply(warnings));
        else
            (void)jobs.fail(job->id, saved.error());
    }
    return saved;
}

}  // namespace supple::engine
