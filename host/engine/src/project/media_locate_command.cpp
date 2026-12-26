// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.media.locate (docs/specs/project-transfer.md): finds the audio files that are not where
// the project names them, in a folder a person points at. A file of the media folder is put back
// under its own name, which mends every branch without an edit. Any other is copied into the media
// folder and its sources are pointed there by project.media.collect.commit.
#include <algorithm>
#include <map>
#include <set>
#include <tuple>

#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "project/media_collect_plan.h"
#include "project/media_files.h"
#include "project/new_media.h"
#include "supple/base/ascii.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/base/sha256.h"

namespace supple::engine {
namespace {
namespace plan = media_collect;
using json::Value;

struct Options {
    std::optional<std::string> path, source;
    bool dry = false, other = false, job = false;
};

schema::Schema<Options> optionsSchema() {
    return schema::object<Options>("project_media_locate")
        .field("path", &Options::path,
               schema::string().minLength(1).doc(
                   "The folder to look in, subfolders included, or the file itself. Without it the "
                   "answer only lists what is missing."))
        .field("source", &Options::source,
               schema::string()
                   .pattern("^md_[0-9]+$", "media source id")
                   .doc("The one missing source to look for. Without it: all of them."))
        .field("dry_run", &Options::dry, schema::boolean().doc("Look, and change nothing."))
        .defaultValue(false)
        .field("other_content", &Options::other,
               schema::boolean().doc("Also use a file that has the name but other audio. Trims, "
                                     "fades and warp markers then lie on what is new."))
        .defaultValue(false)
        .field("job", &Options::job,
               schema::boolean().doc("Answer {job} at once and work in the background: job.status "
                                     "has the reply, job.cancel stops it."))
        .defaultValue(false)
        .build();
}

// A file that is not where the project names it, and what the project knows of it.
struct Lost {
    model::MediaSource source;
    std::vector<Id> ids;
    // Of the media folder itself: it can be put back under its name.
    bool own = false;
    // What was found.
    enum class Found { No, Same, OtherContent } found = Found::No;
    fs::path file = {};
};

// The last part of a path written on any system.
std::string nameIn(const std::string& path) {
    const auto cut = path.find_last_of("/\\");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

Result<std::vector<Lost>> lostOf(const EngineApp& host, const std::optional<std::string>& only) {
    const model::Session& song = host.head();
    std::vector<Id> ids = detail::missingMedia(song, host.projectDir());
    if (only) {
        const auto id = Id::parse(*only);
        if (!id || !song.media.contains(*id))
            return Error("media.unknown", "no " + *only, "/source",
                         "leave source out to see what is missing");
        if (std::find(ids.begin(), ids.end(), *id) == ids.end())
            return plan::mediaError("the file of " + *only + " is where the project names it",
                                    "/source", "leave source out to see what is missing");
        ids = {*id};
    }
    std::vector<Lost> out;
    for (const Id id : ids) {
        const model::MediaSource& source = *song.media.find(id);
        const auto same = std::find_if(out.begin(), out.end(), [&](const Lost& lost) {
            return lost.source.path == source.path && lost.source.hash == source.hash;
        });
        if (same != out.end()) {
            same->ids.push_back(id);
            continue;
        }
        const fs::path named(source.path);
        out.push_back({source, {id}, named == named.filename() && !named.empty()});
    }
    return out;
}

// The audio files of a folder by their names without case, nearest first.
Result<std::map<std::string, std::vector<fs::path>>> filesIn(const fs::path& folder,
                                                             const std::set<std::string>& wanted,
                                                             const JobRun& job) {
    std::map<std::string, std::vector<fs::path>> out;
    bool cancelled = false;
    const auto ec = walkFolder(folder, [&](const fs::directory_entry& entry, int) {
        if ((cancelled = job.cancelled())) return Walk::End;
        std::error_code unread;
        if (entry.is_directory(unread))
            return detail::isPendingFolder(entry.path().filename()) ? Walk::Past : Walk::On;
        const std::string name = ascii::lower(entry.path().filename().string());
        if (wanted.contains(name) && entry.is_regular_file(unread))
            out[name].push_back(entry.path());
        return Walk::On;
    });
    if (cancelled) return plan::cancelledError();
    if (ec)
        return plan::mediaError("cannot read " + folder.string() + ": " + ec.message(), "/path",
                                "choose a folder that can be read");
    for (auto& [name, files] : out)
        std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) {
            const auto depth = [](const fs::path& p) { return std::distance(p.begin(), p.end()); };
            return std::tuple(depth(a), a) < std::tuple(depth(b), b);
        });
    return out;
}

// Looks at `files` for the audio of `lost`: the bytes it had, or where the project does not know
// them the same rate, channels and length.
Status match(Lost& lost, const std::vector<fs::path>& files, const JobRun& job) {
    for (const fs::path& file : files) {
        if (job.cancelled()) return plan::cancelledError();
        const auto info = audio::inspect(file);
        if (!info) continue;
        const model::MediaSource& was = lost.source;
        bool same =
            was.frames <= 0 || (info->sampleRate == was.sampleRate &&
                                info->channels == was.channels && info->frames == was.frames);
        if (same && !was.hash.empty()) {
            const auto hash = sha256File(file, [&] { return job.cancelled(); });
            same = hash && *hash == was.hash;
        }
        if (!same && lost.found == Lost::Found::OtherContent) continue;
        lost.found = same ? Lost::Found::Same : Lost::Found::OtherContent;
        lost.file = file;
        if (same) break;
    }
    return {};
}

struct Located {
    std::vector<Lost> lost;
    NewMedia media;
    // `to` is known once the copies have their names: each link's is the `copyOf`th.
    std::vector<plan::Link> links;
    std::vector<std::size_t> copyOf;
    std::int64_t restored = 0;
};

// The names of the media folder's own missing files. They stay free for those: another branch may
// name them too.
std::set<std::string> keptNames(const std::vector<Lost>& lost) {
    std::set<std::string> out;
    for (const Lost& l : lost)
        if (l.own) out.insert(ascii::lower(l.source.path));
    return out;
}

Result<Located> look(std::vector<Lost> lost, const std::optional<fs::path>& where,
                     const Options& options, NewMedia media, const JobRun& job) {
    Located out{std::move(lost), std::move(media), {}, {}, 0};
    if (!where) return out;
    std::error_code ec;
    const auto kind = fs::status(*where, ec).type();
    if (kind == fs::file_type::directory) {
        std::set<std::string> wanted;
        for (const Lost& l : out.lost) wanted.insert(ascii::lower(nameIn(l.source.path)));
        job.progress(0, "Looking in " + where->filename().string());
        auto files = filesIn(*where, wanted, job);
        if (!files) return std::move(files).error();
        for (Lost& l : out.lost)
            SUPPLE_TRY(match(l, (*files)[ascii::lower(nameIn(l.source.path))], job));
    } else if (kind == fs::file_type::regular) {
        const std::string name = ascii::lower(where->filename().string());
        for (Lost& l : out.lost)  // whatever its name, if only one file can be meant
            if (out.lost.size() == 1 || ascii::lower(nameIn(l.source.path)) == name)
                SUPPLE_TRY(match(l, {*where}, job));
    } else {
        return plan::mediaError("there is no file or folder " + where->string(), "/path",
                                "pass a folder to look in, or the file");
    }
    if (options.dry) return out;
    const auto stop = [&job] { return job.cancelled(); };
    const std::set<std::string> kept = keptNames(out.lost);
    std::size_t copies = 0;
    for (std::size_t i = 0; i < out.lost.size(); ++i) {
        const Lost& l = out.lost[i];
        const bool same = l.found == Lost::Found::Same;
        if (l.found == Lost::Found::No || (!same && !options.other)) continue;
        job.progress(static_cast<double>(i) / static_cast<double>(out.lost.size()),
                     "Copying " + l.file.filename().string());
        model::MediaSource source = l.source;
        if (same && l.own) {
            if (source.hash.empty()) {
                auto hash = sha256File(l.file, stop);
                if (!hash) return std::move(hash).error();
                source.hash = std::move(*hash);
            }
            const auto added = out.media.addCopy(l.file, std::move(source), stop);
            if (stop()) return plan::cancelledError();
            if (!added) return added.error();
            ++out.restored;
            ++copies;
            continue;
        }
        const std::string own = paths::portableName(l.file.filename().string());
        std::string name = own;
        for (int n = 2; kept.contains(ascii::lower(name)); ++n) name = detail::numberedName(own, n);
        const auto hash = out.media.addBeside(l.file, std::move(name), std::move(source), stop);
        if (stop()) return plan::cancelledError();
        if (!hash) return hash.error();
        for (const Id id : l.ids) {
            out.links.push_back(
                {id, l.source.path, {}, *hash, same ? std::nullopt : std::optional(true)});
            out.copyOf.push_back(copies);
        }
        ++copies;
    }
    return out;
}

Value reportOf(const Located& made, const Options& options) {
    Value rows = Value::array();
    std::int64_t missing = 0;
    for (const Lost& l : made.lost) {
        const bool used =
            l.found == Lost::Found::Same || (l.found == Lost::Found::OtherContent && options.other);
        missing += !used || options.dry;
        Value row = Value::object({{"path", l.source.path}});
        Value ids = Value::array();
        for (const Id id : l.ids) ids.push_back(id.str());
        row["sources"] = std::move(ids);
        row["status"] = l.found == Lost::Found::Same           ? "found"
                        : l.found == Lost::Found::OtherContent ? "other_content"
                                                               : "missing";
        if (l.found != Lost::Found::No) row["file"] = l.file.string();
        rows.push_back(std::move(row));
    }
    return Value::object({{"rows", std::move(rows)}, {"missing", missing}});
}

Result<Value> publish(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                      const Options& options, Located made) {
    Value report = reportOf(made, options);
    if (options.dry || (made.links.empty() && made.restored == 0)) return report;
    const auto relinked = static_cast<std::int64_t>(made.links.size());
    const auto attached = made.media.attach(
        host, [&](const std::vector<model::MediaSource>& copies) -> Result<Value> {
            if (made.links.empty()) return Value();
            for (std::size_t i = 0; i < made.links.size(); ++i)
                made.links[i].to = copies.at(made.copyOf[i]).path;
            return bus.execute({plan::kCommit, plan::commitArgs(std::move(made.links)), origin});
        });
    if (!attached) return attached.error();
    host.mediaCameBack();
    report["written"] = Value::object({{"restored", made.restored}, {"relinked", relinked}});
    report["version"] = host.head().version;
    report["unsaved"] = host.projectUnsaved();
    return report;
}

Result<Value> locate(const Options& options, Context& ctx) {
    EngineApp& host = app(ctx);
    auto lost = lostOf(host, options.source);
    if (!lost) return std::move(lost).error();
    const auto where = options.path ? std::optional(host.resolve(*options.path)) : std::nullopt;
    const bool copies = where && !options.dry && !lost->empty();
    if (copies && host.projectDir().empty())
        return plan::mediaError("the project has no file yet, so there is no folder for its audio",
                                {}, "save the project, then look again");
    auto work = [lost = std::move(*lost), where, options,
                 media = NewMedia(host)](const JobRun& job) mutable {
        return look(std::move(lost), where, options, std::move(media), job);
    };
    auto finish = [&host, &bus = ctx.service<cmd::Dispatcher>(), origin = ctx.origin(),
                   options](Located made) {
        return publish(host, bus, origin, options, std::move(made));
    };
    if (options.job || (where && ctx.canAnswerLater())) {
        auto job = startJob(ctx, std::move(work), std::move(finish),
                            Error("project.stale", "another project or branch is open now", {},
                                  "look for its files again"));
        if (!options.job) return ctx.answerLater({.job = std::move(job)});
        return Value::object({{"job", std::move(job)}});
    }
    auto made = work({});
    if (!made) return std::move(made).error();
    return finish(std::move(*made));
}
}  // namespace

void registerMediaLocateCommand(cmd::Registry& registry) {
    Command<Options, Value> c("project.media.locate", Kind::Action);
    c.summary = "Find audio files that moved or were left behind, and use them again.";
    c.description =
        "Without path, lists the sources of the current branch whose file is missing. With a "
        "folder, looks for them by name in it and its subfolders; with a file, takes that one. A "
        "file counts as found when it holds the recorded bytes, or for a source without a "
        "recorded hash the same rate, channels and length. One that belongs in the media folder "
        "is copied back under its name, for every branch, without an edit. One from elsewhere is "
        "copied into the media folder and its sources are pointed there in one undoable edit. "
        "Items keep their trims, fades, takes and comps. A file with the name but other audio is "
        "reported as other_content and used only with other_content: true.";
    c.args = optionsSchema();
    c.tags = {"project", "media"};
    c.errors = {{"media.unknown", "no such source", "list what is missing without source"},
                {"project.media", "no such folder, the source is not missing, or no project file",
                 "list what is missing without path; save the project first"},
                {"project.stale", "another project or branch was opened meanwhile",
                 "look for its files again"},
                {"media.moved", "the project was saved elsewhere meanwhile", "look again"},
                {"media.changed", "a file changed while it was copied", "look again"}};
    c.examples = {{"List what is missing", Value::object(), j(R"({"rows":[],"missing":0})"), {}}};
    c.run = locate;
    // Not through addChecked: the relink it runs is the edit.
    registry.add(std::move(c));
}
}  // namespace supple::engine
