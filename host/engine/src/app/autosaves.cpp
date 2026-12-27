// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/autosaves.h"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <memory>
#include <span>
#include <system_error>
#include <utility>
#include "app/project_file.h"
#include "midi/item_edges.h"
#include "project/media_files.h"
#include "supple/base/files.h"

namespace supple::engine {
namespace fs = std::filesystem;
namespace {
constexpr std::size_t kAutosaveKeep = 5;
}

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

fs::path autosaveFolder(const fs::path& project) {
    return project.parent_path() / (project.filename().string() + "-data");
}

Result<std::uint64_t> highestAutosave(const fs::path& project) {
    const fs::path folder = autosaveFolder(project);
    std::uint64_t highest = 0;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (const auto n = autosaveIndex(it->path().filename().string()))
            highest = std::max(highest, *n);
    // No folder (or a file in its place) holds none.
    if (ec && ec != std::errc::no_such_file_or_directory && ec != std::errc::not_a_directory)
        return Error("project.autosave_folder",
                     "could not read the autosave folder beside the file: " + ec.message(),
                     folder.string(),
                     "make the folder readable (or move it aside), then save again; or save "
                     "to another file");
    return highest;
}

WrittenAutosave writeAutosave(NextAutosave next) {
    WrittenAutosave out;
    std::vector<fs::path> kept = autosavesIn(next.folder);
    // Numbered above every one the project file holds too, even when those are gone: a number says
    // which is newer.
    const std::uint64_t last = std::max(
        kept.empty() ? 0 : autosaveIndex(kept.front().filename().string()).value_or(0), next.above);
    const fs::path file = next.folder / ("autosave-" + std::to_string(last + 1) + ".json");
    out.written = [&]() -> Status {
        if (last >= model::kAutosaveNumberMax)
            return Error("autosave.index", "autosave numbering is exhausted", next.folder.string(),
                         "move the highest numbered autosave to a backup name, or save the project "
                         "under a new name to number afresh");
        SUPPLE_TRY(checkpointJournals(next.journals));
        auto text = projectText(
            [&] { return model::serializeProjectFile(next.project, false, {}, next.held); },
            next.maxBytes);
        if (!text) return std::move(text).error();
        return writeFileAtomic(file, *text);
    }();
    if (!out.written) return out;
    out.retired = retireJournals(next.journals);
    kept.insert(kept.begin(), file);
    for (; kept.size() > kAutosaveKeep; kept.pop_back()) {
        std::error_code ignored;
        fs::remove(kept.back(), ignored);
    }
    return out;
}

bool isNewer(const fs::path& autosave, const SavedFile& than) {
    if (than.through)
        return autosaveIndex(autosave.filename().string()).value_or(0) > *than.through;
    std::error_code ec;
    const auto time = fs::last_write_time(autosave, ec);
    return !ec && time > than.time;
}

std::vector<fs::path> autosavesAfter(const fs::path& project,
                                     std::optional<std::uint64_t> through) {
    SavedFile file{through, {}};
    std::error_code ec;
    if (!through) file.time = fs::last_write_time(project, ec);
    if (ec) return {};
    auto out = autosavesIn(autosaveFolder(project));
    std::erase_if(out, [&](const fs::path& autosave) {
        return !fs::is_regular_file(fs::symlink_status(autosave, ec)) || !isNewer(autosave, file);
    });
    return out;
}

std::optional<ReadAutosave> firstReadable(
    const fs::path& folder, const std::vector<fs::path>& files,
    const std::function<void(const fs::path&, const Error&)>& unreadable) {
    for (const fs::path& file : files) {
        auto text = detail::readRecoveryText(folder, file, model::kMaxProjectBytes);
        if (!text) {
            if (unreadable) unreadable(file, text.error());
            continue;
        }
        std::vector<schema::Warning> warnings;
        auto opened = model::parseProjectFile(*text, &warnings, replayableStep);
        if (!opened) {
            if (unreadable) unreadable(file, opened.error());
            continue;
        }
        detail::warnItemEdges(*opened, warnings);
        return ReadAutosave{file, std::move(*text), std::move(*opened), std::move(warnings)};
    }
    return std::nullopt;
}

namespace {
// `why`: the reason when the bytes of `file` cannot be read.
Status copyTo(const fs::path& file, const fs::path& to, std::string& why) {
    struct Close {
        void operator()(std::FILE* stream) const { std::fclose(stream); }
    };
    std::error_code ec;
    const std::unique_ptr<std::FILE, Close> in(openRegular(file, FileOpen::ReadLinked, ec));
    if (!in) {
        why = ec.message();
        return okStatus();
    }
    auto out = FileWriter::create(to);
    if (!out) return std::move(out).error();
    std::vector<std::uint8_t> chunk(std::size_t{1} << 20);
    while (const std::size_t n = std::fread(chunk.data(), 1, chunk.size(), in.get()))
        SUPPLE_TRY(out->write(std::span(chunk).first(n)));
    if (std::ferror(in.get())) {
        why = std::generic_category().message(errno);
        return okStatus();
    }
    return out->finishNew();
}

Status linkTo(const fs::path& file, const fs::path& to, const std::string& why) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    const Status linked = fs::is_symlink(fs::symlink_status(file, ec))
                              ? Status(Error("file.link", file.string() + " is a link"))
                              : linkFile(file, to);
    if (!linked && linked.error().code == "file.exists") return linked;
    if (!linked)
        return Error("file.unreadable", "cannot read " + file.string() + ": " + why, file.string(),
                     "make the file readable, or move it away");
    const Status synced = syncParentDirectories(to);
    if (!synced) fs::remove(to, ec);
    return synced;
}
}  // namespace

Result<fs::path> keepCopy(const fs::path& file, const fs::path& folder, const std::string& base,
                          const std::string& extension) {
    std::error_code ec;
    for (int n = 1; n < 10000; ++n) {
        const fs::path to = folder / (base + (n == 1 ? "" : "-" + std::to_string(n)) + extension);
        if (fs::exists(fs::symlink_status(to, ec))) continue;
        std::string why;
        Status kept = copyTo(file, to, why);
        if (!why.empty()) kept = linkTo(file, to, why);
        if (kept) return to;
        if (kept.error().code != "file.exists") return kept.error();
    }
    return Error("file.exists", "too many copies of " + base + extension + " are kept",
                 folder.string(), "move the older copies away");
}
}  // namespace supple::engine
