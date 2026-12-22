// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/base/result.h>
#include <supple/cmd/bus.h>
#include <supple/json/json.h>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace supple::gui {

// One engine job slot for the music editor: dispatch, the draft revision it
// started from, an audition ticket, polling and cancellation. It knows
// nothing about the music it carries. The editor decides what a request
// means, what a result changes and what the panel shows.
//
// Work is the editor's own payload. A Job is that payload with the job ID,
// revision and ticket stamped on it, so `job.request` still reads directly.
template <class Work>
class MusicJobs {
  public:
    using Value = json::Value;
    // Starts one job-mode command and returns its acceptance, {"job": id}.
    using Execute = std::function<Result<Value>(std::string command, Value args)>;
    // Every completion that changes the draft bumps this revision.
    using Revision = std::function<std::uint64_t()>;
    // An audition ticket ties a deferred preview to the newest request for
    // the device. A later reservation from anywhere makes it stale.
    struct Auditions {
        std::function<std::uint64_t()> reserve;
        std::function<bool(std::uint64_t)> current;
    };

    struct Job : Work {
        std::string id;
        std::uint64_t revision = 0;
        std::uint64_t ticket = 0;
    };

    // A job which stopped running. snapshot is its final status from the
    // job manager, or the reason the status could not be read.
    struct Finished {
        Job job;
        Result<Value> snapshot;

        bool done() const { return snapshot && field(*snapshot, "status") == "done"; }
        // The job's result, also a partial one a failed or late cancelled
        // job may carry. Null when it has none.
        const Value* result() const { return snapshot ? snapshot->find("result") : nullptr; }
        // The failure as an RPC error, including a lost status.
        std::optional<Value> error() const {
            if (!snapshot) return cmd::encodeError(snapshot.error(), cmd::ErrorFormat::Rpc);
            if (const auto* error = snapshot->find("error")) return *error;
            return {};
        }
    };

    // A job cancelled on request. result is set when it had already
    // produced one, such as a preview which already took the device.
    struct Cancelled {
        Job job;
        std::optional<Value> result;
    };

    MusicJobs(cmd::JobManager& jobs, Execute execute, Revision revision = {},
              Auditions auditions = {})
        : jobs_(jobs),
          execute_(std::move(execute)),
          revision_(std::move(revision)),
          auditions_(std::move(auditions)) {}
    MusicJobs(const MusicJobs&) = delete;
    MusicJobs& operator=(const MusicJobs&) = delete;

    // Dispatches command and holds its job, stamped with the current
    // revision. Callers stop the previous job first; one still held here is
    // released, as release() does.
    Status start(std::string command, Value args, Work work) {
        release();
        auto accepted = execute_(std::move(command), std::move(args));
        if (!accepted) return std::move(accepted).error();
        const auto* id = accepted->find("job");
        if (!id || !id->isString() || id->asString().empty())
            return Error("gui.music", "the command did not start a job");
        job_ = Job{std::move(work), id->asString(), revision(), 0};
        return {};
    }

    bool running() const { return job_.has_value(); }
    const Job* active() const { return job_ ? &*job_ : nullptr; }
    Job* active() { return job_ ? &*job_ : nullptr; }
    std::string id() const { return job_ ? job_->id : std::string(); }

    // A completion is only applied to the draft revision it was asked for.
    bool current(const Job& job) const { return job.revision == revision(); }

    // Reserve the device for whatever the running job hands over to on
    // completion. Returns false when no job is running.
    bool reserve() {
        if (!job_ || !auditions_.reserve) return false;
        job_->ticket = auditions_.reserve();
        return true;
    }
    // True only while nothing reserved the device after this job did.
    bool auditionCurrent(const Job& job) const {
        return job.ticket && auditions_.current && auditions_.current(job.ticket);
    }

    // Takes the job once it is no longer running and releases it.
    std::optional<Finished> poll() {
        if (!job_) return {};
        auto snapshot = jobs_.status(job_->id);
        if (snapshot && field(*snapshot, "status") == "running") return {};
        Finished finished{std::move(*job_), std::move(snapshot)};
        job_.reset();
        jobs_.release(finished.job.id);
        return finished;
    }

    // Cancels and releases the job. A completion already queued for it is
    // reported, not applied.
    std::optional<Cancelled> cancel() {
        if (!job_) return {};
        Cancelled cancelled{std::move(*job_), {}};
        job_.reset();
        if (auto snapshot = jobs_.status(cancelled.job.id))
            if (const auto* result = snapshot->find("result")) cancelled.result = *result;
        (void)jobs_.cancel(cancelled.job.id);
        jobs_.release(cancelled.job.id);
        return cancelled;
    }

    // How far the running job has come, {fraction, message}, or null.
    Value progress() const {
        if (!job_) return {};
        const auto snapshot = jobs_.status(job_->id);
        const auto* progress = snapshot ? snapshot->find("progress") : nullptr;
        return progress ? *progress : Value();
    }

    // Asks the job to stop and keeps it: poll() still hands over how it
    // ended, which may be with everything done.
    void requestStop() {
        if (job_) (void)jobs_.cancel(job_->id);
    }

    // Drops the job without reading it. The manager forgets it and tells its
    // worker to stop, but no status is read and nothing is reported.
    void release() {
        if (!job_) return;
        jobs_.release(job_->id);
        job_.reset();
    }

  private:
    static std::string field(const Value& value, const char* name) {
        const auto* found = value.find(name);
        return found && found->isString() ? found->asString() : std::string();
    }
    std::uint64_t revision() const { return revision_ ? revision_() : 0; }

    cmd::JobManager& jobs_;
    Execute execute_;
    Revision revision_;
    Auditions auditions_;
    std::optional<Job> job_;
};

}  // namespace supple::gui
