// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/commands/scan.h"

namespace supple::plugin_commands {
namespace {
ScanReason scanReason(const Error& e) {
    ScanReason r{e.code, e.message, e.path, e.hint, {}};
    if (!e.details.empty()) {
        auto encode = [](auto&& self, const Error& error) -> json::Value {
            json::Value v = json::Value::object();
            v["code"] = error.code;
            v["message"] = error.message;
            v["path"] = error.path;
            v["hint"] = error.hint;
            if (!error.details.empty()) {
                v["details"] = json::Value::array();
                for (const auto& d : error.details) v["details"].push_back(self(self, d));
            }
            return v;
        };
        r.details = std::vector<json::Value>{};
        for (const auto& d : e.details) r.details->push_back(encode(encode, d));
    }
    return r;
}

}  // namespace
ScanReport scanReport(const host::ScanReport& source) {
    ScanReport r;
    for (const auto& f : source.failures)
        r.failures.push_back({f.module.string(), scanReason(f.reason), f.cached});
    for (const auto& w : source.warnings) r.warnings.push_back(scanReason(w));
    r.cachedModules = source.cachedModules;
    return r;
}

schema::Schema<ScanReport> scanReportSchema() {
    auto reason = schema::object<ScanReason>("scan_reason")
                      .field("code", &ScanReason::code, schema::string())
                      .field("message", &ScanReason::message, schema::string())
                      .field("path", &ScanReason::path, schema::string())
                      .field("hint", &ScanReason::hint, schema::string())
                      .field("details", &ScanReason::details, schema::arrayOf(schema::any()))
                      .build();
    auto failure = schema::object<ScanFailure>("scan_failure")
                       .field("module", &ScanFailure::module, schema::string())
                       .field("reason", &ScanFailure::reason, reason)
                       .field("cached", &ScanFailure::cached, schema::boolean())
                       .build();
    return schema::object<ScanReport>("scan_report")
        .field("failures", &ScanReport::failures, schema::arrayOf(failure))
        .field("warnings", &ScanReport::warnings, schema::arrayOf(reason))
        .field("cached_modules", &ScanReport::cachedModules, schema::integerOf<std::uint64_t>())
        .build();
}

}  // namespace supple::plugin_commands
