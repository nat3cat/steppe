// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.import and clip.import: files of any length become items, or clips of the launcher,
// without holding up the model thread.
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "items/import_links.h"
#include "launcher/clip_checks.h"
#include "launcher/launcher_args.h"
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
    bool midiParts = false, midiTempo = false;
};

struct ClipArgs {
    std::vector<std::string> files;
    std::string track, scene;
    bool midiParts = false;
};

// What was asked for, for as long as the job lasts.
struct Import {
    std::vector<std::string> files;
    std::optional<std::string> track;
    std::vector<std::string> scenes;  // of clips, one for each file; none: items at `position`
    double position = 0;
    bool midiParts = false;
    std::optional<std::size_t> tempoFrom;  // the file whose tempo and metre the project takes
    cmd::Origin origin;
};

// What the worker brings back: the audio files, what each MIDI file holds where that was asked, and
// which audio files hold the same sound.
struct Read {
    MediaImport media;
    std::map<std::size_t, MidiFileParts> midi;
    std::vector<std::pair<std::string, std::string>> alike = {};  // MediaImport::ofOneSound
};

bool isMidi(const std::string& file) {
    const ImportType* type = importType(file);
    return type && type->midi;
}

std::string nameOf(const std::string& file) { return std::filesystem::path(file).stem().string(); }

Error stale() {
    return Error("import.stale", "another project or branch is open now", {},
                 "import the files again where they belong");
}

// A file's tempo points for tempo.set: from beat 0 (120 BPM until its first), one per beat.
json::Value tempoPoints(const midi::SmfInfo& info) {
    std::map<double, double> at{{0.0, 120.0}};
    for (const auto& [tick, bpm] : info.tempos)
        at[static_cast<double>(tick) / info.ppq] = std::clamp(bpm, 1.0, 1000.0);
    json::Value points = json::Value::array();
    for (const auto& [beat, bpm] : at)
        points.push_back(json::Value::object({{"beat", beat}, {"bpm", bpm}}));
    return points;
}

// The metre from each bar on. A change inside a bar counts from that bar's start.
std::map<int, midi::Meter> metersByBar(const midi::SmfInfo& info) {
    std::map<int, midi::Meter> out{{1, midi::Meter{}}};
    int bar = 1;       // the last change's,
    double start = 0;  // and its beat
    for (const auto& [tick, meter] : info.meters) {
        if (meter.numerator < 1 || meter.numerator > 64 || meter.denominator > 64) continue;
        const midi::Meter& now = out.at(bar);
        const double bars = std::floor((static_cast<double>(tick) / info.ppq - start) *
                                           now.denominator / (4.0 * now.numerator) +
                                       1e-9);
        start += bars * 4.0 * now.numerator / now.denominator;
        bar += static_cast<int>(bars);
        out[bar] = meter;
    }
    return out;
}

// Places what was read with the recorded edits a person or script would have made without the job.
struct Placing {
    cmd::Dispatcher& bus;
    const EngineApp& app;
    const Import& import;
    const Read& read;
    json::Value made = json::Value::array(), warnings = json::Value::array();

    Result<json::Value> edit(const char* command, json::Value args) {
        return bus.execute({command, std::move(args), import.origin});
    }
    Result<json::Value> newTrack(const std::string& name) {
        auto track = edit("track.add", json::Value::object({{"name", name}}));
        if (!track) return track;
        return (*track)["track"];
    }
    // An edit of the song that has nothing to say but its warnings.
    Status change(const char* command, json::Value args) {
        auto done = edit(command, std::move(args));
        if (!done) return std::move(done).error();
        warnAll(*done);
        return {};
    }
    // The tempo map and the metres become the file's.
    Status takeTempo(const midi::SmfInfo& info) {
        SUPPLE_TRY(change("tempo.set", json::Value::object({{"points", tempoPoints(info)}})));
        const auto meters = metersByBar(info);
        std::vector<int> gone;
        for (const auto& change : app.view().meters)
            if (!meters.contains(change.value->bar)) gone.push_back(change.value->bar);
        for (const int bar : gone)
            SUPPLE_TRY(change("timesig.remove", json::Value::object({{"bar", bar}})));
        for (const auto& [bar, meter] : meters)
            SUPPLE_TRY(
                change("timesig.set",
                       json::Value::object({{"bar", bar},
                                            {"meter", std::to_string(meter.numerator) + "/" +
                                                          std::to_string(meter.denominator)}})));
        return {};
    }
    void warn(const json::Value& warning) {
        for (const json::Value& said : warnings.asArray())
            if (said == warning) return;  // of another part of the file
        warnings.push_back(warning);
    }
    void warnAll(const json::Value& result) {
        if (const json::Value* said = result.find("warnings"))
            for (const json::Value& warning : said->asArray()) warn(warning);
    }
    // File `i`, or a part of it, on `track`.
    Status add(std::size_t i, const json::Value& track, const midi::SmfPart* part) {
        const std::string& file = import.files[i];
        const bool clip = !import.scenes.empty();
        auto args = json::Value::object({{"track", track}});
        if (clip) {
            args["scene"] = import.scenes[i];
            args["name"] = part ? part->name : nameOf(file);
        } else {
            args["position"] = import.position;
        }
        args[isMidi(file) ? "midi_file" : "audio_file"] = file;
        if (part) {
            args["midi_track"] = *part->where.track;
            if (part->where.channel) args["midi_channel"] = *part->where.channel + 1;
        }
        auto added = edit(clip ? "clip.add" : "item.add", std::move(args));
        if (!added) {
            auto error = std::move(added).error();
            const bool onTrack =
                import.track && (clip || i == 0) && !part && error.path.ends_with("/track");
            return error.at(onTrack ? "/track" : "/files/" + std::to_string(i));
        }
        warnAll(*added);
        auto entry = json::Value::object({{"file", file}, {"track", track}});
        if (clip) entry["scene"] = import.scenes[i];
        for (const char* key : {"item", "clip", "take", "source", "position", "length"})
            if (const json::Value* value = added->find(key)) entry[key] = *value;
        if (part) entry["part"] = part->name;
        made.push_back(std::move(entry));
        return {};
    }
    Status addFile(std::size_t i) {
        const auto held = read.midi.find(i);
        if (import.midiParts && held != read.midi.end() && held->second.parts.size() > 1) {
            for (const midi::SmfPart& part : held->second.parts) {
                auto track = newTrack(part.name);
                if (!track) return std::move(track).error();
                SUPPLE_TRY(add(i, *track, &part));
            }
            if (const auto left = midi::outsideParts(held->second.info); left > 0)
                warn(std::to_string(left) +
                     " controllers or system exclusive messages in the file are for none of its "
                     "parts, and were left out. As one " +
                     (import.scenes.empty() ? "item" : "clip") + " it keeps them");
            return {};
        }
        if (import.track && (i == 0 || !import.scenes.empty()))
            return add(i, *import.track, nullptr);
        auto track = newTrack(nameOf(import.files[i]));
        if (!track) return std::move(track).error();
        return add(i, *track, nullptr);
    }
    // Links the files that hold the same sound. The items or clips of each recording.
    Result<json::Value> link() {
        const char* kind = import.scenes.empty() ? "item" : "clip";
        std::set<Id> own;
        for (const json::Value& entry : made.asArray())
            own.insert(*Id::parse(entry.find(kind)->asString()));
        json::Value out = json::Value::array();
        for (const auto& recording : recordingsToLink(app.view(), read.alike, own)) {
            json::Value items = json::Value::array();
            for (const Id one : recording) items.push_back(one.str());
            SUPPLE_TRY(edit("audio.recording.join", json::Value::object({{"items", items}})));
            out.push_back(std::move(items));
        }
        return out;
    }
    Result<json::Value> all() {
        if (import.tempoFrom) SUPPLE_TRY(takeTempo(read.midi.at(*import.tempoFrom).info));
        for (std::size_t i = 0; i < import.files.size(); ++i) SUPPLE_TRY(addFile(i));
        auto together = link();
        if (!together) return std::move(together).error();
        auto out =
            json::Value::object({{import.scenes.empty() ? "items" : "clips", std::move(made)}});
        if (together->size()) out["recorded_together"] = std::move(*together);
        if (warnings.size()) out["warnings"] = std::move(warnings);
        return out;
    }
};

constexpr double kReading = .9;  // of the work; the rest is to compare the files

void begin(const Job& job, const std::shared_ptr<const Import>& import) {
    std::vector<std::filesystem::path> files;
    for (const std::string& file : import->files) files.push_back(job.app.resolve(file));
    auto work = [to = MediaImport(job.app), files = std::move(files),
                 import](const JobRun& run) mutable -> Result<Read> {
        Read read{std::move(to), {}, {}};  // an import that fails has dropped its files by then
        std::vector<double> sizes;
        double all = 0, done = 0;
        for (const auto& file : files) {
            std::error_code ec;
            const auto size = std::filesystem::file_size(file, ec);
            sizes.push_back(ec ? 0 : static_cast<double>(size));
            all += sizes.back();
        }
        for (std::size_t i = 0; i < files.size(); ++i) {
            if (isMidi(files[i].string())) {  // short, and item.add reads its notes
                if (!import->midiParts && import->tempoFrom != i) continue;
                auto parts = midiFileParts(files[i]);
                if (!parts) return std::move(parts).error().at("/files/" + std::to_string(i));
                read.midi.emplace(i, std::move(*parts));
                continue;
            }
            const std::string message = "Importing " + files[i].filename().string();
            const auto step = [&](double fraction) {
                run.progress(all > 0 ? kReading * (done + fraction * sizes[i]) / all : 0, message);
                return !run.cancelled();
            };
            if (auto added = read.media.add(files[i], step); !added)
                return std::move(added).error().at("/files/" + std::to_string(i));
            done += sizes[i];
        }
        auto alike = read.media.ofOneSound([&](double fraction) {
            run.progress(kReading + (1 - kReading) * fraction, "Comparing the files");
            return !run.cancelled();
        });
        if (!alike) return std::move(alike).error();
        read.alike = std::move(*alike);
        return read;
    };
    auto publish = [job, import](Read read) -> Result<std::optional<json::Value>> {
        MediaImport& media = read.media;
        if (!media.current(job.app)) {  // the project was saved elsewhere: its files belong there
            begin(job, import);
            return std::optional<json::Value>();
        }
        const std::string label =
            import->files.size() == 1
                ? "Import " + std::filesystem::path(import->files.front()).filename().string()
                : "Import files";
        auto placed = media.attach(job.app, [&] {
            return job.dispatcher.transact(label, import->origin, [&] {
                return Placing{job.dispatcher, job.app, *import, read}.all();
            });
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
    Import import{a.files, a.track, {}, position, a.midiParts, {}, ctx.origin()};
    if (a.midiTempo) {
        const auto first = std::find_if(a.files.begin(), a.files.end(), isMidi);
        if (first == a.files.end() || position != 0)
            return Error("import.tempo",
                         position != 0 ? "a file's tempo and metre are taken from beat 0 on"
                                       : "none of the files is a MIDI file",
                         "/midi_tempo", "import a MIDI file at the start, or leave midi_tempo out");
        import.tempoFrom = static_cast<std::size_t>(first - a.files.begin());
    }
    const Job job = Job::create(ctx);
    begin(job, std::make_shared<const Import>(std::move(import)));
    return json::Value::object({{"job", job.id}});
}

// The files go down the scenes from the one named. What can be told before they are read is
// told at once.
Result<json::Value> clipImport(const ClipArgs& a, Context& ctx) {
    const model::Session s = engine::app(ctx).view();
    auto track = existing<model::Track>(s, a.track, "/track");
    if (!track) return std::move(track).error();
    SUPPLE_TRY(checkClipTrack(s, *track, "/track"));
    auto scene = sceneArg(s, a.scene, "/scene");
    if (!scene) return std::move(scene).error();
    const std::vector<Id> scenes = scenesInOrder(s);
    const auto first = std::find(scenes.begin(), scenes.end(), *scene);
    const auto room = static_cast<std::size_t>(scenes.end() - first);
    if (a.files.size() > room)
        return Error("import.scenes",
                     std::to_string(a.files.size()) + " files need as many scenes from " +
                         scene->str() + " on, and there " +
                         (room == 1 ? "is 1" : "are " + std::to_string(room)),
                     "/files", "add scenes after the last (scene.add), or begin at an earlier one");
    Import import{a.files, a.track, {}, 0, a.midiParts, {}, ctx.origin()};
    for (std::size_t i = 0; i < a.files.size(); ++i) {
        const Id at = first[static_cast<std::ptrdiff_t>(i)];
        import.scenes.push_back(at.str());
        // The parts of a MIDI file go on tracks of their own.
        if (!a.midiParts || !isMidi(a.files[i]))
            SUPPLE_TRY(checkCellFree(s, *track, at, a.files.size() == 1 ? "/scene" : "/files"));
    }
    const Job job = Job::create(ctx);
    begin(job, std::make_shared<const Import>(std::move(import)));
    return json::Value::object({{"job", job.id}});
}

auto filesArg() {
    return schema::arrayOf(schema::string().minLength(1)).minItems(1).maxItems(1000);
}

}  // namespace

void registerClipImport(cmd::Registry& registry) {
    Command<ClipArgs, json::Value> c("clip.import", Kind::Action);
    c.summary = "Import audio and MIDI files of any length as clips, in a background job.";
    c.description =
        "As clip.add with audio_file or midi_file for each of `files`, but a worker reads them, "
        "as item.import does. The first goes in the track's cell of `scene`, the others in the "
        "scenes after it, each named after its file. midi_parts: a MIDI file with several parts "
        "(midi.file lists them) makes a new track for each instead, with its clip in that scene. "
        "The clips appear together as one undo step; job.get then has clips [{file, track, scene, "
        "clip, source, length, part?}] and the warnings. One file that cannot "
        "be imported, or a cell that is taken, stops them all. A file that holds the same sound as "
        "one that another track plays is linked to it, as item.import does.";
    c.tags = {"clip launcher", "clip", "media", "midi"};
    c.args = schema::object<ClipArgs>("clip_import_args")
                 .field("files", &ClipArgs::files, filesArg())
                 .field("track", &ClipArgs::track, idArg("tr", "Track"))
                 .field("scene", &ClipArgs::scene, sceneIdArg())
                 .field("midi_parts", &ClipArgs::midiParts)
                 .defaultValue(false)
                 .build();
    c.errors = withImportErrors(
        {{"track.unknown", "no such track", "see track.list"},
         {"scene.unknown", "no such scene", "see scene.list, or add one with scene.add"},
         {"clip.track", "the track is not a channel", "put clips on a channel"},
         {"clip.occupied", "a cell holds a clip", "choose empty cells"},
         {"clip.limit", "the project has 16384 clips", "remove clips first"},
         {"import.scenes", "more files than scenes from there on", "add scenes with scene.add"},
         {"media.changed", "a file was written to while it was imported",
          "import it again when it is finished"},
         {"media.write", "the project's copy of a file cannot be read back",
          "check the project's media folder"},
         {"import.stale", "another project or branch was opened meanwhile",
          "import the files again where they belong"}});
    c.examples = {{"A loop for the second scene",
                   j(R"({"files": ["loops/chorus.wav"], "track": "tr_1", "scene": "sc_2"})"),
                   j(R"({"job": "<any>"})"), "song_with_clip"}};
    c.run = clipImport;
    registry.add(std::move(c));
}

void registerItemImport(cmd::Registry& registry) {
    Command<Args, json::Value> c("item.import", Kind::Action);
    c.summary = "Import audio and MIDI files of any length as items, in a background job.";
    c.description =
        "As item.add with audio_file or midi_file for each of `files`, but a worker reads the "
        "files, and copies them when the app copies imports. The project can be used and played "
        "meanwhile. The first file goes on `track`; every other one, or all without a track, on "
        "a new track named after the file. All start at position (beats) or bar. midi_parts: a "
        "MIDI file with several parts (midi.file lists them) makes a new track for each instead, "
        "named as in the file. midi_tempo: the project takes the tempos and metres of the first "
        "MIDI file, which has to start at beat 0. When everything is read the items appear "
        "together as one undo step; job.get then has items [{file, track, item, take, source, "
        "position, length, part?}] and the warnings. One file that cannot be "
        "imported stops them all, and nothing is left behind. Microphones of one recording are "
        "found by their sound and linked, so that they stay in phase at another speed: files of "
        "one sample rate that are as long to the frame, or say in a broadcast WAV's time reference "
        "that they began together, and that hold the same sound at the same time. One of them may "
        "be in the project already. recorded_together lists the items of each such recording; "
        "audio.recording.detach parts them again, and audio.recording.join links others.";
    c.tags = {"item", "media", "midi"};
    c.args = schema::object<Args>("item_import_args")
                 .field("files", &Args::files, filesArg())
                 .field("track", &Args::track, idArg("tr", "Track"))
                 .field("position", &Args::position, schema::number().min(0).doc("Beats."))
                 .field("bar", &Args::bar,
                        schema::integer()
                            .range(1, std::numeric_limits<int>::max())
                            .doc("Start at this bar (1-based)."))
                 .field("midi_parts", &Args::midiParts)
                 .defaultValue(false)
                 .field("midi_tempo", &Args::midiTempo)
                 .defaultValue(false)
                 .build();
    c.errors =
        withImportErrors({{"track.unknown", "no such track", "see track.list"},
                          {"track.strip_type", "the track is a buss, or MIDI goes to a master",
                           "name a channel, or leave track out"},
                          {"media.changed", "a file was written to while it was imported",
                           "import it again when it is finished"},
                          {"media.write", "the project's copy of a file cannot be read back",
                           "check the project's media folder"},
                          {"import.tempo", "midi_tempo without a MIDI file, or not from beat 0",
                           "import a MIDI file at the start, or leave midi_tempo out"},
                          {"import.stale", "another project or branch was opened meanwhile",
                           "import the files again where they belong"}});
    c.examples = {{"Two stems from the start, on tracks of their own",
                   j(R"({"files": ["stems/drums.wav", "stems/bass.wav"]})"),
                   j(R"({"job": "<any>"})"), "song"}};
    c.run = itemImport;
    registry.add(std::move(c));
}

}  // namespace supple::engine
