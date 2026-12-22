// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/autosaves.h"
#include <algorithm>
#include <charconv>
#include <utility>
#include "supple/model/project_file.h"

namespace supple::engine {
namespace fs = std::filesystem;

std::optional<std::uint64_t> autosaveIndex(std::string_view name) {
    constexpr std::string_view prefix = "autosave-", suffix = ".json";
    if (!name.starts_with(prefix) || !name.ends_with(suffix)) return std::nullopt;
    name.remove_prefix(prefix.size());
    name.remove_suffix(suffix.size());
    std::uint64_t index = 0;
    const auto parsed = std::from_chars(name.data(), name.data() + name.size(), index);
    // Above the largest count a project file holds, it is not an autosave.
    if (parsed.ec != std::errc{} || parsed.ptr != name.data() + name.size() || index == 0 ||
        index > model::kAutosaveNumberMax)
        return std::nullopt;
    return index;
}

std::vector<fs::path> autosavesIn(const fs::path& folder) {
    std::vector<std::pair<std::uint64_t, fs::path>> found;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (const auto n = autosaveIndex(it->path().filename().string());
            n && it->is_regular_file(ec))
            found.push_back({*n, it->path()});
    std::sort(found.begin(), found.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<fs::path> out;
    for (auto& f : found) out.push_back(std::move(f.second));
    return out;
}
}  // namespace supple::engine
