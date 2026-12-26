// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "scan_mode.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <system_error>

#include "../src/preset_reading.h"
#include "../src/scan.h"
#include "supple/json/json.h"

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace supple::host {

namespace {

// The standard output as it was, for the reply alone; the process's own now goes nowhere.
// Null when either cannot be had.
FILE* takeStandardOutput() {
#if defined(_WIN32)
    const int saved = _dup(_fileno(stdout));
    if (saved < 0) return nullptr;
    if (!SetHandleInformation(reinterpret_cast<HANDLE>(_get_osfhandle(saved)), HANDLE_FLAG_INHERIT,
                              0) ||
        _setmode(saved, _O_BINARY) < 0) {
        _close(saved);
        return nullptr;
    }
    FILE* output = _fdopen(saved, "wb");
    if (!output) {
        _close(saved);
        return nullptr;
    }
    FILE* ignored = nullptr;
    if (freopen_s(&ignored, "NUL", "w", stdout) != 0) {
        std::fclose(output);
        return nullptr;
    }
    SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stdout))));
    return output;
#else
    const int saved = ::fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
    const int null = ::open("/dev/null", O_WRONLY | O_CLOEXEC);
    FILE* output = saved >= 0 ? ::fdopen(saved, "wb") : nullptr;
    const bool redirected = output && null >= 0 && ::dup2(null, STDOUT_FILENO) >= 0;
    if (null >= 0) ::close(null);
    if (redirected) return output;
    if (output)
        std::fclose(output);
    else if (saved >= 0)
        ::close(saved);
    return nullptr;
#endif
}

// Answers with `work` of the module, as JSON; the exit status.
template <class Work, class Encode>
int answer(const std::filesystem::path& module, Work work, Encode encode) {
    FILE* output = takeStandardOutput();
    if (!output) return 1;
    std::error_code ec;
    const auto path = std::filesystem::absolute(module, ec).lexically_normal();
    using Found = decltype(work(path));
    const Found found = ec ? Found(Error("host.scan.load", "cannot resolve plugin path", "/path",
                                         "check the module path"))
                           : work(path);
    const std::string text = json::writeCanonical(encode(found));
    const bool written = std::fwrite(text.data(), 1, text.size(), output) == text.size();
    const bool closed = std::fclose(output) == 0;
    return written && closed && found ? 0 : 1;
}

}  // namespace

int runScan(const std::filesystem::path& module) {
    return answer(module, scanModuleInProcess, scanReply);
}

int runPresets(const std::filesystem::path& module, const std::string& plugin) {
    // Less than the host waits by default: a long search then gives what it found.
    constexpr std::chrono::seconds kBudget(12);
    return answer(
        module, [&](const auto& path) { return discoverPresets(path, plugin, kBudget); },
        presetsReply);
}

}  // namespace supple::host
