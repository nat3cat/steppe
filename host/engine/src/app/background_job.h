// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A command's work away from the model thread: a worker makes something, then
// the model thread puts it in the project.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

#include "render/render_host.h"
#include "supple/cmd/bus.h"
#include "supple/engine/app.h"

namespace supple::engine {

// A worker's view of its job. Without one (the command waits for the work)
// nothing cancels it and nobody hears its progress.
class JobRun {
  public:
    JobRun() = default;
    JobRun(cmd::JobManager& jobs, std::string id, StopToken stop)
        : jobs_(&jobs),
          id_(std::move(id)),
          stop_(std::move(stop)),
          cancel_(jobs.cancellationFlag(id_)) {}

    bool cancelled() const {
        return stop_.stop_requested() || (cancel_ && cancel_->load(std::memory_order_acquire));
    }
    void progress(double fraction, const std::string& message) const {
        if (jobs_) (void)jobs_->progress(id_, fraction, message);
    }
    // The render stops with the job and reports to it as `message`: the whole of
    // the job's work, or one part of `parts` like it.
    void follow(OfflineSettings& settings, const std::string& message, std::size_t part = 0,
                std::size_t parts = 1) const {
        if (!jobs_) return;
        settings.stopToken = stop_;
        settings.cancelFlag = cancel_;
        if (parts == 1) settings.progressFlag = jobs_->progressFlag(id_);
        settings.progress = [run = *this, message, part, parts](double p) {
            run.progress((static_cast<double>(part) + p) / static_cast<double>(parts), message);
        };
    }

  private:
    cmd::JobManager* jobs_ = nullptr;
    std::string id_;
    StopToken stop_;
    std::shared_ptr<const std::atomic<bool>> cancel_;
};

// A job of the app's: the project and branch it works for.
struct Job {
    EngineApp& app;
    cmd::JobManager& jobs;
    cmd::Dispatcher& dispatcher;
    std::string id;
    RenderTarget target;
    static Job create(cmd::Context& ctx) {
        EngineApp& app = ctx.service<EngineApp>();
        auto& jobs = ctx.service<cmd::JobManager>();
        return {app, jobs, ctx.service<cmd::Dispatcher>(), jobs.create(), renderTarget(app)};
    }
};

// Runs `work(const JobRun&)`, a Result<T>, on a worker and then `publish(T)` on
// the model thread. That gives the job's result: a Result<json::Value>, or a
// Result<std::optional<json::Value>> with none when it has called runJob for
// more work of the same job. What a failed or cancelled job made is dropped, and
// so is what was made for a project or branch that is no longer the current one:
// the job fails with `stale`.
template <class Work, class Publish>
void runJob(const Job& job, Work work, Publish publish, Error stale) {
    using Made =
        std::remove_cvref_t<decltype(*std::declval<std::invoke_result_t<Work&, const JobRun&>&>())>;
    // Held once: std::function needs its callable copyable, and these may not be.
    struct Task {
        Work work;
        Publish publish;
    };
    auto task = std::make_shared<Task>(Task{std::move(work), std::move(publish)});
    job.app.startJob([job, task, stale = std::move(stale)](StopToken stop) {
        auto& [app, jobs, dispatcher, id, target] = job;
        auto made = task->work(JobRun(jobs, id, stop));
        if (!made) {
            if (!jobs.cancelled(id)) (void)jobs.fail(id, std::move(made).error());
            return;
        }
        // Only the posted work holds what was made: whatever comes of it, its files are gone when
        // that has run, not when this thread ends.
        dispatcher.post(
            "job.publish",
            [job, task, stale, result = std::make_shared<Made>(std::move(*made))]() -> Status {
                if (job.jobs.cancelled(job.id)) return {};
                if (!checkRenderTarget(job.app, job.target)) return job.jobs.fail(job.id, stale);
                auto done = task->publish(std::move(*result));
                if (!done) return job.jobs.fail(job.id, std::move(done).error());
                std::optional<json::Value> value = std::move(*done);
                return value ? job.jobs.complete(job.id, std::move(*value)) : okStatus();
            },
            cmd::Dispatcher::PostKind::Edit);
    });
}

// runJob for a new job; its id.
template <class Work, class Publish>
std::string startJob(cmd::Context& ctx, Work work, Publish publish, Error stale) {
    const Job job = Job::create(ctx);
    runJob(job, std::move(work), std::move(publish), std::move(stale));
    return job.id;
}

// The same for work that leaves the project alone: `work(const JobRun&)`, a
// Result<json::Value>, gives the job's result, whatever project is open by then.
template <class Work>
std::string startJob(cmd::Context& ctx, Work work) {
    const Job job = Job::create(ctx);
    auto held = std::make_shared<Work>(std::move(work));
    job.app.startJob([&jobs = job.jobs, id = job.id, held](StopToken stop) {
        Result<json::Value> made = (*held)(JobRun(jobs, id, stop));
        if (jobs.cancelled(id)) return;
        (void)(made ? jobs.complete(id, std::move(*made)) : jobs.fail(id, std::move(made).error()));
    });
    return job.id;
}

// Runs `work(const JobRun&, cmd::Context&)`, a Result<Res> that leaves the project alone and may
// warn: now, or on a worker for a caller that can wait without this thread.
template <class Res, class Work>
Result<Res> workedOut(cmd::Context& ctx, const schema::Schema<Res>& shape, Work work) {
    if (!ctx.canAnswerLater()) return work(JobRun(), ctx);
    auto job = [shape, work = std::move(work)](const JobRun& run) mutable -> Result<json::Value> {
        cmd::Context notes;
        auto made = work(run, notes);
        if (!made) return std::move(made).error();
        auto answer = shape.encode(*made);
        cmd::appendWarnings(answer, notes.warnings());
        return answer;
    };
    return ctx.answerLater({.job = startJob(ctx, std::move(job))});
}

}  // namespace supple::engine
