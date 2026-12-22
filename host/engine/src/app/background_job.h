// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A command's work away from the model thread: a worker makes something, then
// the model thread puts it in the project.
#pragma once

#include <memory>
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
    // The render stops with the job and reports to it as `message`.
    void follow(OfflineSettings& settings, const std::string& message) const {
        if (!jobs_) return;
        settings.stopToken = stop_;
        settings.cancelFlag = cancel_;
        settings.progressFlag = jobs_->progressFlag(id_);
        settings.progress = [run = *this, message](double p) { run.progress(p, message); };
    }

  private:
    cmd::JobManager* jobs_ = nullptr;
    std::string id_;
    StopToken stop_;
    std::shared_ptr<const std::atomic<bool>> cancel_;
};

// Runs `work(const JobRun&)`, a Result<T>, on a worker and then `publish(T)`,
// a Result<json::Value>, on the model thread; the job's id. What a failed or
// cancelled job made is dropped, and so is what was made for a project or
// branch that is no longer the current one: the job fails with `stale`.
template <class Work, class Publish>
std::string startJob(cmd::Context& ctx, Work work, Publish publish, Error stale) {
    using Made =
        std::remove_cvref_t<decltype(*std::declval<std::invoke_result_t<Work&, const JobRun&>&>())>;
    EngineApp& app = ctx.service<EngineApp>();
    auto& jobs = ctx.service<cmd::JobManager>();
    auto& dispatcher = ctx.service<cmd::Dispatcher>();
    const std::string id = jobs.create();
    // Held once: std::function needs its callable copyable, and these may not be.
    struct Task {
        Work work;
        Publish publish;
    };
    auto task = std::make_shared<Task>(Task{std::move(work), std::move(publish)});
    app.startJob([&app, &jobs, &dispatcher, id, task, stale = std::move(stale),
                  target = renderTarget(app)](StopToken stop) {
        auto made = task->work(JobRun(jobs, id, stop));
        if (!made) {
            if (!jobs.cancelled(id)) (void)jobs.fail(id, std::move(made).error());
            return;
        }
        // Only the posted work holds what was made: whatever comes of it, its files are gone when
        // that has run, not when this thread ends.
        dispatcher.post(
            "job.publish",
            [&app, &jobs, id, task, stale, target,
             result = std::make_shared<Made>(std::move(*made))]() -> Status {
                if (jobs.cancelled(id)) return {};
                if (!checkRenderTarget(app, target)) return jobs.fail(id, stale);
                auto done = task->publish(std::move(*result));
                if (!done) return jobs.fail(id, std::move(done).error());
                return jobs.complete(id, std::move(*done));
            },
            cmd::Dispatcher::PostKind::Edit);
    });
    return id;
}

}  // namespace supple::engine
