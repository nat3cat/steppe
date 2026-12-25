// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/cmd/bus.h>
#include <functional>
#include <memory>
#include <string_view>

namespace supple::cmd {

using FixtureFactory = std::function<std::unique_ptr<Host>(std::string_view)>;
// Puts the factory's host, on which the dispatcher runs, in the state a fixture names.
using FixtureSetup = std::function<void(Host&, Dispatcher&, std::string_view)>;
// Whether this build can provide a fixture (one that needs plugin editors,
// say); examples whose fixture it cannot are skipped. Every fixture when absent.
using FixtureAvailable = std::function<bool(std::string_view)>;
// Runs every public command's examples, each on a host of its own, and compares the results: for
// a caller of Dispatcher::execute and, since a job may then do the work, for one that can wait.
// "job_running", the state of the bus's own job examples, needs no setup.
Status runExamples(const Registry&, const FixtureFactory&, const FixtureSetup& = {},
                   const FixtureAvailable& = {});

}  // namespace supple::cmd
