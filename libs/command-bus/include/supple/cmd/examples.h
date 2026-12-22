// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/cmd/bus.h>
#include <functional>
#include <memory>
#include <string_view>

namespace supple::cmd {

// Runs every public command's examples, each on a host of its own, and compares the results.
using FixtureFactory = std::function<std::unique_ptr<Host>(std::string_view)>;
// Whether this build can provide a fixture (one that needs plugin editors,
// say); examples whose fixture it cannot are skipped. Every fixture when absent.
using FixtureAvailable = std::function<bool(std::string_view)>;
Status runExamples(const Registry&, const FixtureFactory&, const FixtureAvailable& = {});

}  // namespace supple::cmd
