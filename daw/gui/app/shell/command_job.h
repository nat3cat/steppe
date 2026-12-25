// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A command that runs as a job of the bus: started, then polled until it ends.
#pragma once

#include <optional>
#include <string>

#include "shell/ui_commands.h"
#include "supple/base/result.h"
#include "supple/json/value.h"

namespace supple::gui {

class CommandJob {
  public:
    struct Progress {
        enum class State { Running, Done, Cancelled, Failed } state = State::Running;
        std::optional<double> fraction;              // running
        json::Value result = json::Value::object();  // done, or what a cancelled one wrote
        std::optional<Error> error;                  // failed, or the job is gone
    };

    explicit CommandJob(UiCommands& commands) : commands_(commands) {}

    bool running() const { return !id_.empty(); }
    const std::string& id() const { return id_; }
    // Runs `command`, whose arguments ask for a job. A command that answered at
    // once gives its reply, and nothing runs.
    Result<std::optional<json::Value>> start(const std::string& command, json::Value args);
    // How the running job is; any state but Running ends it.
    Progress poll();

  private:
    UiCommands& commands_;
    std::string id_;
};

}  // namespace supple::gui
