// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_job.h"

#include <utility>

#include "supple/json/get.h"

namespace supple::gui {

Result<std::optional<json::Value>> RenderJob::start(const std::string& command, json::Value args) {
    args["job"] = true;
    auto reply = commands_.tryRun(command, std::move(args));
    if (!reply) return std::move(reply).error();
    id_ = json::text(*reply, "job");
    if (running()) return std::optional<json::Value>();
    return std::optional(std::move(*reply));
}

RenderJob::Progress RenderJob::poll() {
    using State = Progress::State;
    auto job = commands_.tryRun("job.get", json::Value::object({{"job", id_}}));
    if (!job) {
        id_.clear();
        return {.state = State::Failed, .error = std::move(job).error()};
    }
    const std::string status = json::text(*job, "status");
    if (status == "running") {
        Progress out;
        if (const json::Value* progress = job->find("progress"))
            if (const json::Value* fraction = progress->find("fraction");
                fraction && fraction->isNumber())
                out.fraction = fraction->asDouble();
        return out;
    }
    id_.clear();
    if (status == "failed") {
        const json::Value none;
        const json::Value* found = job->find("error");
        const json::Value& e = found ? *found : none;
        return {.state = State::Failed,
                .error = Error(json::text(e, "code", "render.failed"), json::text(e, "message"),
                               json::text(e, "path"), json::text(e, "hint"))};
    }
    Progress out{.state = status == "cancelled" ? State::Cancelled : State::Done};
    if (const json::Value* result = job->find("result"); result && result->isObject())
        out.result = *result;
    return out;
}

}  // namespace supple::gui
