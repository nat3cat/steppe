// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/media_collect_plan.h"
#include <algorithm>
#include <functional>
#include <map>
#include <set>

#include "music/music_hash.h"
#include "project/media_files.h"
#include "supple/base/ascii.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/base/sha256.h"

namespace supple::engine::media_collect {
namespace fs = std::filesystem;
using json::Value;
using model::Id;

Error mediaError(std::string message, std::string path, std::string hint) {
    return Error("project.media", std::move(message), std::move(path), std::move(hint));
}

std::optional<std::string> entryIdentity(const fs::path& file) {
    std::error_code ec;
    const auto status = fs::symlink_status(file, ec);
    if (status.type() == fs::file_type::not_found) return std::string{};
    if (ec || status.type() != fs::file_type::regular) return std::nullopt;
    return fileIdentity(file, true);
}

std::string folderUnsafe(const fs::path& root, const std::string& mediaDir) {
    const fs::path named(mediaDir);
    if (named.is_absolute()) return "is not inside the project folder";
    for (const auto& part : named)
        if (part == "..") return "names '..'";
    if (!detail::resolvedInside(root, root / named)) return "is outside the project folder";
    return {};
}

namespace {

// The sources of a session that name one file, and whether they spell it from a root. A rooted
// spelling ("/a/b.wav", "C:/a/b.wav", "C:b.wav") does not travel with the project even when it
// names a file inside it, so it is a row apart from relative spellings of the same file.
using Key = std::pair<fs::path, bool>;  // the file, rooted
struct Use {
    std::set<std::string> spellings, hashes, branches;
    std::vector<std::pair<Id, std::string>> sources;  // id, its path as written
};
using Uses = std::map<Key, Use>;

Uses usesOf(const model::Session& song, const fs::path& media, const std::string& branch) {
    Uses out;
    for (const auto& row : song.media) {
        const auto& source = *row.value;
        const fs::path named(source.path);
        const bool rooted = named.has_root_path();
        // As playback finds it: on Windows a root without a drive is one of the project's drive.
        auto& use = out[{(media / named).lexically_normal(), rooted}];
        use.spellings.insert(source.path);
        if (!source.hash.empty()) use.hashes.insert(source.hash);
        use.branches.insert(branch);
        use.sources.emplace_back(row.id, source.path);
    }
    return out;
}

// present, missing, not_file or external: where the file stands, without opening it. A rooted
// spelling is external wherever it leads.
std::string whereIs(const fs::path& root, const Key& key) {
    const auto& [file, rooted] = key;
    std::error_code ec;
    const auto status = fs::symlink_status(file, ec);
    if (status.type() == fs::file_type::not_found) return "missing";
    if (ec || status.type() != fs::file_type::regular) return "not_file";
    return !rooted && detail::resolvedInside(root, file) ? "present" : "external";
}

std::string hintFor(const std::string& status) {
    if (status == "missing") return "find it with project.media.locate, or import it again";
    if (status == "changed")
        return "the file no longer has the recorded bytes: restore it or import it again";
    if (status == "external") return "switch to that branch and collect its media there";
    if (status == "blocked") return "move the conflicting entry in the media folder aside";
    return "replace it with an ordinary audio file";
}

// Every file the plan relies on, by the identity it had ("" for none). It becomes part of the
// plan's hash, so a plan is stale as soon as one of them is another file.
using Guard = std::map<fs::path, std::string>;

// The media folder's names, compared without case as macOS and Windows do, so that a plan is the
// same everywhere, and the names planned copies have taken.
class Names {
  public:
    Names(fs::path folder, std::function<bool()> stop)
        : folder_(std::move(folder)), stop_(std::move(stop)) {}

    Status list() {
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(folder_, ec))) return {};
        for (auto it = fs::directory_iterator(folder_, ec); !ec && it != fs::end(it);
             it.increment(ec)) {
            const auto name = it->path().filename().string();
            entries_[ascii::lower(name)].push_back({name});
        }
        if (ec)
            return mediaError("cannot list the media folder " + folder_.string(),
                              "/project/media_dir", "make it a readable folder, then check again");
        for (auto& [key, list] : entries_) std::ranges::sort(list, {}, &Entry::name);
        return {};
    }

    struct Place {
        std::string name;
        bool reused = false;  // a file with these bytes is there, or will be
    };
    // Where a copy of `file` goes: its own name made portable, then "-2", "-3"…: the first name
    // nothing has taken, or one whose file holds the same bytes.
    Result<Place> placeFor(const fs::path& file, const std::string& hash, Guard& guard) {
        const fs::path portable(paths::portableName(file.filename().string()));
        const std::string stem = portable.stem().string(), ext = portable.extension().string();
        for (int n = 1; n < 10000; ++n) {
            const std::string name = n == 1 ? stem + ext : stem + "-" + std::to_string(n) + ext;
            const auto key = ascii::lower(name);
            if (const auto taken = claimed_.find(key); taken != claimed_.end()) {
                if (taken->second.hash == hash) return Place{taken->second.name, true};
                continue;
            }
            const auto there = entries_.find(key);
            if (there == entries_.end()) {
                guard[folder_ / name] = {};
                claimed_.emplace(key, Claim{name, hash});
                return Place{name, false};
            }
            for (Entry& entry : there->second) {
                SUPPLE_TRY(read(entry, guard));
                if (*entry.hash != hash) continue;
                claimed_.emplace(key, Claim{entry.name, hash});
                return Place{entry.name, true};
            }
        }
        return mediaError("too many files named like " + file.filename().string(), {},
                          "rename some files in the media folder, then check again");
    }

  private:
    struct Entry {
        std::string name;
        std::optional<std::string> identity = {}, hash = {};  // once read
    };
    struct Claim {
        std::string name, hash;
    };

    // Each entry is read once, however many copies look at its name.
    Status read(Entry& entry, Guard& guard) {
        const fs::path file = folder_ / entry.name;
        if (!entry.identity) {
            entry.identity = entryIdentity(file).value_or("");
            if (!entry.identity->empty())
                if (auto bytes = sha256File(file, stop_)) entry.hash = std::move(*bytes);
        }
        if (entry.identity->empty())
            return mediaError(
                "the media folder holds a link, a folder or an unreadable entry named " +
                    entry.name,
                {}, "move it aside, then check again");
        guard[file] = *entry.identity;
        if (!entry.hash)
            return mediaError("cannot read " + file.string(), {},
                              "make it readable or move it aside, then check again");
        return {};
    }

    fs::path folder_;
    std::function<bool()> stop_;
    std::map<std::string, std::vector<Entry>> entries_;  // by lower-case name
    std::map<std::string, Claim> claimed_;               // by lower-case name
};

Value stringsJson(const std::set<std::string>& values) {
    Value out = Value::array();
    for (const auto& v : values) out.push_back(v);
    return out;
}

class Check {
  public:
    Check(const Song& song, const JobRun& job)
        : song_(song),
          job_(job),
          stop_([this] { return job_.cancelled(); }),
          names_(song.media, stop_) {
        plan_.media = song.media;
    }

    Result<Plan> run() {
        SUPPLE_TRY(names_.list());
        const auto files = usesOf(song_.head, song_.media, song_.heads.current);
        for (const auto& [key, use] : files) {
            job_.progress(static_cast<double>(rows_.size()) / static_cast<double>(files.size()),
                          "Checking media files");
            addRow(key, use);
            if (stop_()) return cancelledError();
        }
        addOtherBranches();
        report();
        return std::move(plan_);
    }

  private:
    void addRow(const Key& key, const Use& use) {
        const std::string& path = *use.spellings.begin();
        Value sources = Value::array();
        for (const auto& [id, spelled] : use.sources) sources.push_back(id.str());
        Value row = Value::object(
            {{"path", path}, {"file", key.first.string()}, {"sources", std::move(sources)}});
        if (use.hashes.size() == 1) row["hash"] = *use.hashes.begin();
        if (key.second) row["rooted"] = true;
        std::string status = whereIs(song_.root, key);
        if (status == "external") {
            auto collected = collect(key.first, use, row);
            if (collected)
                status = *collected;
            else {
                status = "blocked";
                Error error = std::move(collected).error();
                error.path = "/rows/" + std::to_string(rows_.size());
                row["error"] = Value::object({{"code", error.code},
                                              {"message", error.message},
                                              {"path", error.path},
                                              {"hint", error.hint}});
                if (!plan_.blocked) plan_.blocked = std::move(error);
            }
        }
        row["status"] = status;
        if (status != "present" && status != "collect") remains(path, use.branches, status);
        rows_.push_back(std::move(row));
    }

    // Plans the copy of a file outside the project; the row's status.
    Result<std::string> collect(const fs::path& file, const Use& use, Value& row) {
        const auto identity = entryIdentity(file);
        if (!identity || identity->empty()) return std::string("unreadable");
        guard_[file] = *identity;
        const auto bytes = sha256File(file, stop_);
        if (!bytes) return std::string("unreadable");
        // Two sources that name one file with different digests cannot both be right.
        for (const auto& recorded : use.hashes)
            if (recorded != *bytes) return std::string("changed");
        const auto place = names_.placeFor(file, *bytes, guard_);
        if (!place) return place.error();
        row["hash"] = *bytes;
        row["to"] = place->name;
        row["reuse"] = place->reused;
        if (use.hashes.empty()) row["fills_hash"] = true;
        if (!place->reused) ++created_;
        plan_.copies.push_back({file, place->name, *bytes});
        for (const auto& [id, spelled] : use.sources)
            plan_.links.push_back({id, spelled, place->name, *bytes});
        return std::string("collect");
    }

    // The other branches keep their own sources: what they name outside the folder stays a
    // dependency until it is collected on that branch.
    void addOtherBranches() {
        Uses elsewhere;
        for (const auto& [name, head] : song_.otherHeads)
            for (auto& [key, use] : usesOf(*head, song_.media, name)) {
                auto& into = elsewhere[key];
                into.spellings.insert(use.spellings.begin(), use.spellings.end());
                into.branches.insert(use.branches.begin(), use.branches.end());
            }
        for (const auto& [key, use] : elsewhere)
            if (const auto status = whereIs(song_.root, key); status != "present")
                remains(*use.spellings.begin(), use.branches, status);
    }

    void remains(const std::string& path, const std::set<std::string>& branches,
                 const std::string& status) {
        remaining_.push_back(Value::object({{"kind", "media"},
                                            {"key", path},
                                            {"status", status},
                                            {"branches", stringsJson(branches)},
                                            {"hint", hintFor(status)}}));
    }

    void report() {
        const bool portable = !plan_.blocked && !remaining_.size();
        auto create = Value::object(
            {{"copies", created_}, {"relinks", static_cast<std::int64_t>(plan_.links.size())}});
        plan_.report = Value::object({{"operation", "project.media.collect"},
                                      {"scope", "active_branch"},
                                      {"branch", song_.heads.current},
                                      {"project", song_.file.string()},
                                      {"folder", song_.media.string()},
                                      {"rows", std::move(rows_)},
                                      {"create", std::move(create)},
                                      {"ready", !plan_.blocked.has_value()},
                                      {"remaining", std::move(remaining_)}});
        plan_.report["plan_hash"] = hash();
        plan_.report["portable_media"] = portable;
        plan_.report["unsaved"] = song_.unsaved;
    }

    // Over what the report says and everything it was read from.
    std::string hash() const {
        Value guard = Value::array();
        guard.push_back(song_.heads.current);
        for (const auto& [name, version] : song_.heads.heads)
            guard.push_back(name + "@" + std::to_string(version));
        guard.push_back(song_.head.project->mediaDir);
        for (const auto& [file, identity] : guard_) {
            guard.push_back(file.string());
            guard.push_back(identity);
        }
        return music_code::sha256Text(json::writeCanonical(guard) +
                                      json::writeCanonical(plan_.report));
    }

    const Song& song_;
    const JobRun& job_;
    const std::function<bool()> stop_;
    Names names_;
    Guard guard_;
    Plan plan_;
    Value rows_ = Value::array(), remaining_ = Value::array();
    std::int64_t created_ = 0;
};
}  // namespace

Error cancelledError() {
    return Error("job.cancelled", "media collection cancelled", {}, "check again");
}

Result<Song> songOf(const EngineApp& app) {
    if (app.history().replaying())
        return mediaError("cannot collect media during replay", {},
                          "finish the merge, then check again");
    if (app.projectPath().empty())
        return mediaError("the song has no project file yet", "/project",
                          "save the project in a folder of its own first");
    Song song{app.projectPath(),      app.projectDir(), app.mediaDir(),
              app.versions().heads(), app.head(),       {},
              app.projectUnsaved()};
    if (const auto why = folderUnsafe(song.root, song.head.project->mediaDir); !why.empty())
        return mediaError("the media folder " + song.media.string() + " " + why,
                          "/project/media_dir",
                          "set media_dir to a folder inside the project without '..'");
    for (const auto& name : app.versions().branches())
        if (name != song.heads.current)
            if (auto head = app.versions().head(name))
                song.otherHeads.emplace_back(name, std::move(head));
    return song;
}

Result<Plan> check(const Song& song, const JobRun& job) { return Check(song, job).run(); }

}  // namespace supple::engine::media_collect
