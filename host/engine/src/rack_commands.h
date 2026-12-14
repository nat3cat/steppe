// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include "supple/cmd/bus.h"

namespace supple::engine {

template <class Args>
cmd::Command<Args, json::Value> rackCommand(std::string name, cmd::Kind kind, std::string summary) {
    cmd::Command<Args, json::Value> c(std::move(name), kind);
    c.summary = std::move(summary);
    c.tags = {"rack", "modular"};
    return c;
}
}  // namespace supple::engine
