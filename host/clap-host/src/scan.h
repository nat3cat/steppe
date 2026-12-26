// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "supple/host/scan.h"
#include "supple/json/json.h"

namespace supple::host {
// Both directories and the module paths are resolved by the scanner.
void omitRetiredCopies(std::vector<std::filesystem::path>& files,
                       const std::filesystem::path& stock, const std::filesystem::path& sessions);

// Internal, used only for trusted modules and the bridge's --scan mode.
Result<std::vector<PluginInfo>> scanModuleInProcess(const std::filesystem::path& module);
json::Value scanReply(const Result<std::vector<PluginInfo>>& result);
Result<std::vector<PluginInfo>> parseScanReply(const json::Value& reply,
                                               const std::filesystem::path& module,
                                               std::optional<bool> vst3Format = {});

// The bridge that reads plug-in files: `given`, else the one set or found beside the program.
// Empty when there is none that runs.
std::filesystem::path readerExecutable(const std::filesystem::path& given);
// Something only a plug-in's own code can answer, asked in a bridge process of its own so that
// one that crashes or hangs is reported and nothing else.
struct ReaderTask {
    std::vector<std::string> args;
    std::string code;   // what its errors' codes begin with
    std::string what;   // "scan": "the plugin's scan timed out"
    std::string again;  // how a person repeats it
    int timeoutMs = 0;
    std::size_t maxOutputBytes = 0;
    std::function<bool()> cancelled = {};  // asked while it runs; empty: never
    Error invalidOutput() const;
};
struct ReaderAnswer {
    json::Value reply;
    bool failed = false;  // by its exit status, which has to agree with the reply
};
Result<ReaderAnswer> askReader(const std::filesystem::path& bridge, const ReaderTask& task);
}  // namespace supple::host
