// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/sandbox/workdir.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <supple/product.h>
#include "supple/base/files.h"
#include "supple/base/paths.h"

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace supple::sandbox {

namespace fs = std::filesystem;

namespace {

long processId() {
#if defined(_WIN32)
    return ::_getpid();
#else
    return static_cast<long>(::getpid());
#endif
}

// "<digits>-<digits>"
bool ours(std::string_view name) {
    const auto dash = name.find('-');
    const auto digits = [](std::string_view s) {
        return !s.empty() && std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
    };
    return dash != std::string_view::npos && digits(name.substr(0, dash)) &&
           digits(name.substr(dash + 1));
}

}  // namespace

void removeOldWorkdirs(const fs::path& parent, std::chrono::hours unused) {
    const auto limit = fs::file_time_type::clock::now() - unused;
    std::error_code ec;
    std::vector<fs::path> old;
    for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entry;
        if (it->is_symlink(entry) || !it->is_directory(entry) ||
            !ours(pathToUtf8(it->path().filename())))
            continue;
        // Files are only ever added to the folder and its subfolders, or
        // appended to the command log.
        bool keep = false;
        for (const auto& path :
             {it->path(), it->path() / "commands.ndjson", it->path() / "renders"}) {
            std::error_code missing;
            const auto written = fs::last_write_time(path, missing);
            keep |= !missing && written > limit;
        }
        // Presets someone saved there are theirs to delete.
        std::error_code presets;
        keep |= fs::exists(it->path() / "presets", presets) &&
                !fs::is_empty(it->path() / "presets", presets);
        if (!keep) old.push_back(it->path());
    }
    for (const auto& path : old) fs::remove_all(path, ec);
}

fs::path defaultWorkdir() {
    const fs::path parent = paths::cache(true) / std::string(product::kSlug) / "sandbox";
    removeOldWorkdirs(parent, std::chrono::hours(24 * 30));
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
    return parent / (std::to_string(now) + "-" + std::to_string(processId()));
}

}  // namespace supple::sandbox
