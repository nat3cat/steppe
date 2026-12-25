// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/base/result.h>
#include <supple/json/json.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace supple::cmd {

// Workers update jobs through this thread-safe store. Events are queued until
// drainEvents() is called on the model thread, so Host::emit stays model-thread only.
//
// The longest `wait` blocks; a longer timeout_s is clamped to this, not
// rejected (the result then carries timeout_clamped_s).
inline constexpr double kMaxWaitSeconds = 30.0;
// How long a caller waits for a command that a job works for before it is told to follow the
// job: well inside the 30 s an rpc::Client gives a call by default.
inline constexpr double kAnswerSeconds = 20.0;

class JobManager {
  public:
    // Install before starting workers; outlives workers. Called after releasing
    // the store lock, only when an event was queued. Never dispatch inline.
    void setWaker(std::function<void()> wake) { wake_ = std::move(wake); }
    // A transient job has one local consumer. Its completion still wakes
    // the model thread but isn't broadcast or kept in the public history.
    // The owner calls release after consuming the result or cancelling.
    enum class Retention { Public, Transient };
    std::string create(Retention retention = Retention::Public);
    void release(std::string_view id);
    bool cancelled(std::string_view id) const;
    std::shared_ptr<const std::atomic<bool>> cancellationFlag(std::string_view id) const;
    std::shared_ptr<std::atomic<double>> progressFlag(std::string_view id) const;
    Status progress(std::string_view id, double fraction, std::string message,
                    json::Value extra = json::Value::object());
    Status complete(std::string_view id, json::Value result);
    // Runs publish under the job lock only if the job is still running, then
    // makes the result visible. A concurrent cancel cannot publish afterwards.
    Status completeWith(std::string_view id, json::Value result,
                        const std::function<void()>& publish);
    // `result`, when given, is what the job did before it failed (a render
    // job's files written so far); the failed job's snapshot carries it.
    Status fail(std::string_view id, Error error, std::optional<json::Value> result = {});
    // A late completion may attach a result to an already cancelled job (for
    // example render.stale_target); this never changes its cancelled status.
    Status cancel(std::string_view id, std::optional<json::Value> result = {});
    Result<json::Value> status(std::string_view id) const;
    struct Outcome {
        std::string status;  // done, failed or cancelled
        json::Value result;
        Error error;  // of a failed one
    };
    // How the job ended; none while it runs. One the store has dropped is cancelled.
    std::optional<Outcome> outcome(std::string_view id) const;
    Result<json::Value> wait(std::string_view id, double timeoutSeconds);
    // Until a job reports something, for at most `seconds`.
    void waitForChange(double seconds);
    json::Value list() const;
    std::vector<std::pair<std::string, json::Value>> drainEvents();

  private:
    struct Job {
        std::string id;
        std::string status = "running";
        json::Value progress = json::Value::object();
        json::Value result;
        Error error;
        bool transient = false;
        std::shared_ptr<std::atomic<bool>> cancelFlag = std::make_shared<std::atomic<bool>>(false);
        std::shared_ptr<std::atomic<double>> fraction = std::make_shared<std::atomic<double>>(0.0);
        std::chrono::steady_clock::time_point lastProgressEvent{};
    };
    static json::Value snapshot(const Job& job);
    // Under the lock; an ended job is `job.finished`.
    Result<Job*> findRunning(std::string_view id);
    void ended(const Job& job, std::unique_lock<std::mutex>& lock);
    void prune();
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::map<std::string, Job> jobs_;
    std::vector<std::string> order_;
    std::vector<std::pair<std::string, json::Value>> events_;
    std::uint64_t next_ = 1;
    std::function<void()> wake_;
};

}  // namespace supple::cmd
