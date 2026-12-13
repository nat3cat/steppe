// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "supple/host/clap_host.h"
#include "supple/schema/schema.h"

namespace supple::plugin_commands {
struct ScanReason {
    std::string code, message, path, hint;
    std::optional<std::vector<json::Value>> details;
};

struct ScanFailure {
    std::string module;
    ScanReason reason;
    bool cached = false;
};

struct ScanReport {
    std::vector<ScanFailure> failures;
    std::vector<ScanReason> warnings;
    std::uint64_t cachedModules = 0;
};

ScanReport scanReport(const host::ScanReport&);
schema::Schema<ScanReport> scanReportSchema();

}  // namespace supple::plugin_commands
