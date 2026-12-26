// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.import: files of any length become items without holding up the model thread.
#include <limits>
#include <memory>

#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "project/media_import.h"
#include "supple/engine/importable.h"
#include "supple/json/get.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

struct Args {
    std::vector<std::string> files;
    std::optional<std::string> track;
    std::optional<double> position;
    std::optional<std::int64_t> bar;
};

// What was asked for, for as long as the job lasts.
struct Import {
    std::vector<std::string> files;
    std::optional<std::string> track;
    double position = 0;
    cmd::Origin origin;
};

bool isMidi(const std::string& file) {
    const ImportType* type = importType(file);
    return type && type->midi;
}

Error stale() {
    return Error("import.stale", "another project or branch is open now", {},
                 "import the files again where they belong");
}

// The recorded edits: those a person or script would have made without the job.
Result<json::Value> place(cmd::Dispatcher& bus, const Import& import) {
    json::Value items = json::Value::array(), warnings = json::Value::array();
    for (std::size_t i = 0; i < import.files.size(); ++i) {
        const std::string& file = import.files[i];
        json::Value track;
        if (i == 0 && import.track) {
            track = *import.track;
        } else {
            auto made = bus.execute(
                {"track.add",
                 json::Value::object({{"name", std::filesystem::path(file).stem().string()}}),
                 import.origin});
            if (!made) return made;
            track = (*made)["track"];
        }
        auto item = json::Value::object({{"track", track}, {"position", import.position}});
        item[isMidi(file) ? "midi_file" : "audio_file"] = file;
        auto added = bus.execute({"item.add", std::move(item), import.origin});
        if (!added) {
            auto error = std::move(added).error();
            const bool onTrack = import.track && i == 0 && error.path.ends_with("/track");
            return error.at(onTrack ? "/track" : "/files/" + std::to_string(i));
        }
        for (const json::Value& warning : json::items(*added, "warnings"))
            warnings.push_back(warning);
        auto entry = json::Value::object({{"file", file}, {"track", track}});
        for (const char* key : {"item", "take", "source", "position", "length"})
            entry[key] = (*added)[key];
        items.push_back(std::move(entry));
    }
    auto out = json::Value::object({{"items", std::move(items)}});
    if (warnings.size()) out["warnings"] = std::move(warnings);
    return out;
}

void begin(const Job& job, const std::shared_ptr<const Import>& import) {
    std::vector<std::filesystem::path> files;
    for (const std::string& file : import->files) files.push_back(job.app.resolve(file));
    auto work = [to = MediaImport(job.app),
                 files = std::move(files)](const JobRun& run) mutable -> Result<MediaImport> {
        MediaImport media = std::move(to);  // an import that fails has dropped its files by then
        std::vector<double> sizes;
        double all = 0, done = 0;
        for (const auto& file : files) {
            std::error_code ec;
            const auto size = std::filesystem::file_size(file, ec);
            sizes.push_back(ec ? 0 : static_cast<double>(size));
            all += sizes.back();
        }
        for (std::size_t i = 0; i < files.size(); ++i) {
            if (isMidi(files[i].string())) continue;  // short, and item.add reads it
            const std::string message = "Importing " + files[i].filename().string();
            const auto step = [&](double fraction) {
                run.progress(all > 0 ? (done + fraction * sizes[i]) / all : 0, message);
                return !run.cancelled();
            };
            if (auto added = media.add(files[i], step); !added)
                return std::move(added).error().at("/files/" + std::to_string(i));
            done += sizes[i];
        }
        return media;
    };
    auto publish = [job, import](MediaImport media) -> Result<std::optional<json::Value>> {
        if (!media.current(job.app)) {  // the project was saved elsewhere: its files belong there
            begin(job, import);
            return std::optional<json::Value>();
        }
        const std::string label =
            import->files.size() == 1
                ? "Import " + std::filesystem::path(import->files.front()).filename().string()
                : "Import files";
        auto placed = media.attach(job.app, [&] {
            return job.dispatcher.transact(label, import->origin,
                                           [&] { return place(job.dispatcher, *import); });
        });
        if (!placed) return std::move(placed).error();
        return std::optional(std::move(*placed));
    };
    runJob(job, std::move(work), std::move(publish), stale());
}

Result<json::Value> itemImport(const Args& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    if (a.track) {
        auto track = existing<model::Track>(s, *a.track, "/track");
        if (!track) return std::move(track).error();
        SUPPLE_TRY(checkItemTrack(s, *track, {}, "/track"));
    }
    const double position = beatsOf(s, a.position, a.bar);
    SUPPLE_TRY(model::checkedBeat(s, position, a.bar ? "/bar" : "/position"));
    const Job job = Job::create(ctx);
    begin(job, std::make_shared<const Import>(Import{a.files, a.track, position, ctx.origin()}));
    return json::Value::object({{"job", job.id}});
}

}  // namespace

void registerItemImport(cmd::Registry& registry) {
    Command<Args, json::Value> c("item.import", Kind::Action);
    c.summary = "Import audio and MIDI files of any length as items, in a background job.";
    c.description =
        "As item.add with audio_file or midi_file for each of `files`, but a worker reads the "
        "files, and copies them when the app copies imports. The project can be used and played "
        "meanwhile. The first file goes on `track`; every other one, or all without a track, on "
        "a new track named after the file. All start at position (beats) or bar. When everything "
        "is read the items appear together as one undo step; job.get then has items [{file, "
        "track, item, take, source, position, length}] and the warnings of the MIDI files. One "
        "file that cannot be imported stops them all, and nothing is left behind.";
    c.tags = {"item", "media", "midi"};
    c.args = schema::object<Args>("item_import_args")
                 .field("files", &Args::files,
                        schema::arrayOf(schema::string().minLength(1)).minItems(1).maxItems(1000))
                 .field("track", &Args::track, idArg("tr", "Track"))
                 .field("position", &Args::position, schema::number().min(0).doc("Beats."))
                 .field("bar", &Args::bar,
                        schema::integer()
                            .range(1, std::numeric_limits<int>::max())
                            .doc("Start at this bar (1-based)."))
                 .build();
    c.errors =
        withImportErrors({{"track.unknown", "no such track", "see track.list"},
                          {"track.strip_type", "the track is a buss, or MIDI goes to a master",
                           "name a channel, or leave track out"},
                          {"media.changed", "a file was written to while it was imported",
                           "import it again when it is finished"},
                          {"media.write", "the project's copy of a file cannot be read back",
                           "check the project's media folder"},
                          {"import.stale", "another project or branch was opened meanwhile",
                           "import the files again where they belong"}});
    c.examples = {{"Two stems from the start, on tracks of their own",
                   j(R"({"files": ["stems/drums.wav", "stems/bass.wav"]})"),
                   j(R"({"job": "<any>"})"), "song"}};
    c.run = itemImport;
    registry.add(std::move(c));
}

}  // namespace supple::engine
