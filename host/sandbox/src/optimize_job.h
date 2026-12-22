// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One optimization, on a worker: a clone of the instance is set, rendered and scored again and
// again (docs/specs/optimizer.md).
#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "optimize_loss.h"
#include "supple/base/stop.h"
#include "supple/cmd/bus.h"
#include "supple/opt/cmaes.h"
#include "supple/sandbox/session.h"
#include "tuned_params.h"

namespace supple::sandbox {

// Made on the model thread, with everything the worker needs.
struct OptimizeWork {
    Session::CloneState state;  // of the instance to tune
    std::vector<Tuned> tuned;
    std::optional<std::filesystem::path> reference;  // what to sound like,
    std::optional<double> referenceNoteOff;
    std::optional<json::Value> profile;  // and/or what to measure like
    RenderInput input;                   // what each candidate plays
    SessionSettings settings;
    opt::Options options;
    RenderRecord best;  // the reserved render of the best candidate
    std::string sourceId, job;
    cmd::JobManager* jobs = nullptr;
    Session* session = nullptr;
};

class OptimizeJob {
  public:
    explicit OptimizeJob(OptimizeWork work) : w_(std::move(work)) {}
    // Completes, fails or cancels the job. The best candidate's render joins the session with the
    // completion, or its file is removed.
    void run(supple::StopToken stop);

  private:
    Status prepare();
    Result<opt::Outcome> search();
    // The loss of a point in the search; infinite for one that cannot be rendered or measured.
    double score(const opt::Vec& point, detail::Loss* terms = nullptr,
                 RenderResult* keep = nullptr);
    Result<detail::Loss> measure(const RenderResult& render);
    double failed(Error error);
    Result<json::Value> report(const opt::Outcome& outcome);
    Status writeBest(RenderResult render);

    bool cancelled();

    OptimizeWork w_;
    supple::StopToken stop_;
    std::unique_ptr<host::Instance> instance_;
    std::optional<analysis::Report> reference_;
    std::optional<double> referenceLufs_;
    int failed_ = 0;
    std::optional<Error> firstError_;
    bool written_ = false;  // the best candidate's render is on disk
};

}  // namespace supple::sandbox
