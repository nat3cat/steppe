// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "arrange/audio_edit.h"

#include <cctype>
#include <utility>

#include "supple/engine/app.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"
#include "supple/views/modulation_words.h"

namespace supple::gui {
namespace {

std::string textAt(const json::Value& v, const char* key) {
    const json::Value* field = v.isObject() ? v.find(key) : nullptr;
    return field && field->isString() ? field->asString() : std::string();
}

// A failed job's error, as its snapshot has it.
std::optional<Error> jobError(const json::Value& job) {
    const json::Value* e = job.find("error");
    if (!e) return std::nullopt;
    return Error(textAt(*e, "code"), textAt(*e, "message"), textAt(*e, "path"), textAt(*e, "hint"));
}

// The take that an item or a clip plays; none if it is gone.
std::optional<model::Id> heardTake(const model::Session& s, model::Id owner) {
    if (const model::Item* item = s.items.find(owner)) return item->activeTake;
    if (const model::Clip* clip = s.clips.find(owner)) return clip->activeTake;
    return {};
}
json::Value ownerJson(const model::Session& s, model::Id owner) {
    if (const model::Clip* clip = s.clips.find(owner)) return model::toJson(*clip);
    const model::Item* item = s.items.find(owner);
    return item ? model::toJson(*item) : json::Value();
}

json::Value idList(const std::vector<model::Id>& ids) {
    json::Value out = json::Value::array();
    for (model::Id id : ids) out.push_back(id.str());
    return out;
}

// What a render warned of, the first of it in full.
std::string renderNote(const json::Value& result) {
    const json::Value* warnings = result.find("warnings");
    std::string first;
    std::size_t more = 0;
    if (warnings && warnings->isArray())
        for (const json::Value& w : warnings->asArray())
            if (textAt(w, "code").starts_with("render.")) {
                if (first.empty())
                    first = textAt(w, "message");
                else
                    ++more;
            }
    return more ? first + " (and " + std::to_string(more) + " more)" : first;
}

// What the files hold and the project does not take over, in the import's own words, and how many
// it linked as microphones of one recording, which Item > Recorded together takes back.
std::string importNote(const json::Value& result) {
    std::string out;
    if (const json::Value* warnings = result.find("warnings"); warnings && warnings->isArray())
        for (const json::Value& w : warnings->asArray()) {
            // The project's own, of the edit that took over a file's tempo.
            std::string line = w.isString()                         ? w.asString()
                               : textAt(w, "code") == "tempo.audio" ? textAt(w, "message")
                                                                    : "";
            if (line.empty()) continue;
            line[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(line[0])));
            out += (out.empty() ? "" : ". ") + line;
        }
    if (const json::Value* together = result.find("recorded_together")) {
        std::size_t files = 0;
        for (const json::Value& recording : together->asArray()) files += recording.size();
        out += (out.empty() ? "" : ". ") + std::to_string(files) + " files linked as " +
               (together->size() == 1 ? "one recording"
                                      : std::to_string(together->size()) + " recordings");
    }
    return out;
}

// What an audio edit warned of: which hits are not on the grid, for one.
std::string editNote(const json::Value& result) {
    std::string out = "Audio edit complete";
    if (const json::Value* warnings = result.find("warnings"); warnings && warnings->isArray())
        for (const json::Value& w : warnings->asArray())
            if (textAt(w, "code").starts_with("audio.")) out += ". " + textAt(w, "message");
    return out;
}

const char* const kDetecting = "Detecting audio hits…";
const char* const kChanged = "The audio changed while their hits were found: run the edit again";

}  // namespace

void AudioEdit::run(const std::vector<model::Id>& items, const std::string& operation,
                    double grid) {
    engine::EngineApp& app = commands_.app();
    const model::Session s = app.head();
    json::Value ids = json::Value::array(), takes = json::Value::array();
    bool missing = false;
    for (model::Id id : items) {
        const auto heard = heardTake(s, id);
        const model::Take* take = heard ? s.takes.find(*heard) : nullptr;
        const model::MediaSource* media =
            take && take->source ? s.media.find(*take->source) : nullptr;
        if (!media) continue;
        ids.push_back(id.str());
        takes.push_back(heard->str());
        missing |= !model::hitsFit(*take, *media);
    }
    if (ids.size() == 0) return commands_.notices().error("Select audio items first");
    if (operation == "reset") {
        if (commands_.run("audio.warp.reset", json::Value::object({{"items", std::move(ids)}})))
            commands_.notices().say("Audio edit complete");
        return;
    }
    auto args = json::Value::object({{"items", std::move(ids)},
                                     {"grid", grid},
                                     {"mode", operation},
                                     {"strength", operation == "slice" ? 0.0 : 1.0}});
    if (operation != "detect" && !missing) {
        if (const auto done = commands_.run("audio.quantize", std::move(args)))
            commands_.notices().say(editNote(*done));
        return;
    }
    const auto job =
        commands_.run("take.hits.detect", json::Value::object({{"takes", std::move(takes)}}));
    if (!job) return;
    pending_.push_back({textAt(*job, "job"),
                        operation == "detect" ? json::Value() : std::move(args), s,
                        app.versions().branch(), noteIds(app)});
    commands_.notices().say(kDetecting);
}

void AudioEdit::consolidate(const std::vector<model::Id>& items) {
    if (items.empty()) return commands_.notices().error("Consolidate: select items first");
    start({"", "item.consolidate", "Consolidate", "Consolidating items…", "Items consolidated",
           "Consolidation cancelled"},
          json::Value::object({{"items", idList(items)}}));
}

void AudioEdit::mixToTrack(const std::vector<model::Id>& items) {
    if (items.empty()) return commands_.notices().error("Mix to new track: select items first");
    start({"", "item.mix-to-track", "Mix to new track", "Mixing items to a new track…",
           "Items mixed to a new muted track", "Mix cancelled"},
          json::Value::object({{"items", idList(items)}}));
}

void AudioEdit::renderFx(const std::vector<model::Id>& items, std::optional<model::Id> take,
                         const std::string& mode, bool deleteFx) {
    if (items.empty()) return commands_.notices().error("Render with FX: select items first");
    auto args =
        json::Value::object({{"items", idList(items)}, {"mode", mode}, {"delete_fx", deleteFx}});
    if (take) args["takes"] = idList({*take});
    start({"", "item.render-fx", "Render with FX", "Rendering with FX…", "Rendered with FX",
           "Render cancelled"},
          std::move(args));
}

void AudioEdit::exportItem(model::Id item, const std::filesystem::path& to) {
    start({"", "item.export", "Export", "Exporting…", "Exported", "Export cancelled"},
          json::Value::object({{"item", item.str()}, {"path", to.string()}, {"job", true}}));
}

void AudioEdit::import(const std::vector<std::filesystem::path>& files,
                       std::optional<model::Id> track, double beat, Ended ended,
                       ImportChoice choice) {
    auto args = json::Value::object({{"position", beat}});
    if (track) args["track"] = track->str();
    if (choice.tempo) args["midi_tempo"] = true;
    startImport("item.import", files, std::move(args), choice, std::move(ended));
}

void AudioEdit::importClips(const std::vector<std::filesystem::path>& files, model::Id track,
                            model::Id scene, Ended ended, ImportChoice choice) {
    startImport("clip.import", files,
                json::Value::object({{"track", track.str()}, {"scene", scene.str()}}), choice,
                std::move(ended));
}

void AudioEdit::startImport(const char* command, const std::vector<std::filesystem::path>& files,
                            json::Value args, ImportChoice choice, Ended ended) {
    if (files.empty()) return;
    args["files"] = json::Value::array();
    for (const auto& file : files) args["files"].push_back(file.string());
    if (choice.parts) args["midi_parts"] = true;
    const std::string what = files.size() == 1 ? files.front().filename().string()
                                               : std::to_string(files.size()) + " files";
    // Not said to have begun: a short file is there at once, and for a long one underway() does.
    const auto job = commands_.tryRun(command, std::move(args));
    if (!job) return ended ? ended(job.error()) : commands_.notices().error(job.error(), "Import");
    background_.push_back({textAt(*job, "job"), command, "Import", "Importing " + what + "…",
                           "Imported " + what, "Import cancelled", std::move(ended)});
}

void AudioEdit::start(Background background, json::Value args) {
    const auto job = commands_.run(background.command, std::move(args), background.name);
    if (!job) return;
    background.job = textAt(*job, "job");
    commands_.notices().say(background.running);
    background_.push_back(std::move(background));
}

void AudioEdit::poll() {
    // Each that has ended leaves its list first: what is said or run for it may
    // start another.
    const auto take = [this](auto& list, auto end) {
        for (std::size_t i = 0; i < list.size();) {
            const auto job = commands_.dispatcher().jobs().status(list[i].job);
            if (job && textAt(*job, "status") == "running") {
                ++i;
                continue;
            }
            const auto one = std::move(list[i]);
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
            (this->*end)(one, job);
        }
    };
    take(background_, &AudioEdit::ended);
    take(pending_, &AudioEdit::detected);
}

std::string AudioEdit::underway() const {
    std::string out;
    const auto add = [&](const std::string& id, const std::string& what) {
        const auto job = commands_.dispatcher().jobs().status(id);
        if (!job || textAt(*job, "status") != "running") return;
        const json::Value* progress = job->find("progress");
        const json::Value* fraction = progress ? progress->find("fraction") : nullptr;
        out += (out.empty() ? "" : "  ") + what;
        if (fraction && fraction->isNumber())
            out += " " + std::to_string(static_cast<int>(fraction->asDouble() * 100)) + "%";
    };
    for (const Background& each : background_) add(each.job, each.running);
    for (const Pending& each : pending_) add(each.job, kDetecting);
    return out;
}

void AudioEdit::cancel() {
    const auto stop = [this](const std::string& job) {
        (void)commands_.tryRun("job.cancel", json::Value::object({{"job", job}}));
    };
    for (const Background& each : background_) stop(each.job);
    for (const Pending& each : pending_) stop(each.job);
}

void AudioEdit::ended(const Background& background, const Result<json::Value>& job) {
    const Notices& notices = commands_.notices();
    if (background.ended) {
        if (!job) return background.ended(job.error());
        if (textAt(*job, "status") == "done") {
            const json::Value* result = job->find("result");
            if (const std::string note = result ? importNote(*result) : ""; !note.empty())
                notices.say(background.done + ". " + note);
            return background.ended(okStatus());
        }
        return background.ended(
            jobError(*job).value_or(Error("job.cancelled", background.cancelled)));
    }
    if (!job) return notices.error(job.error(), background.name);
    const model::Session& s = commands_.app().head();
    if (textAt(*job, "status") == "done") {
        const json::Value* result = job->find("result");
        std::string said = background.done;
        if (!result) return notices.say(said);
        if (const std::string path = textAt(*result, "path"); !path.empty())
            said += " " + std::filesystem::path(path).filename().string();
        // A route the job could not copy, then what its render found.
        for (const std::string& note :
             {views::modulationNote(s, *result), renderNote(*result), importNote(*result)})
            if (!note.empty()) said += ". " + note;
        notices.say(said);
    } else if (auto error = jobError(*job)) {
        notices.error(views::modulationRefusal(background.command, std::move(*error)),
                      background.name);
    } else {
        notices.say(background.cancelled);
    }
}

void AudioEdit::detected(const Pending& pending, const Result<json::Value>& job) {
    const Notices& notices = commands_.notices();
    if (!job) return notices.error(job.error(), "Audio hits");
    if (const auto error = jobError(*job)) return notices.error(*error, "Audio hits");
    if (textAt(*job, "status") != "done") return notices.say("Audio hit detection cancelled");
    if (pending.args.isNull()) return notices.say("Audio hits detected");
    if (!unchanged(pending)) return notices.error(kChanged);
    if (const auto done = commands_.run("audio.quantize", pending.args))
        notices.say(editNote(*done));
}

// Whether the edit still means what it did when it was asked for: the same
// items with the same takes, but for the hits found since.
bool AudioEdit::unchanged(const Pending& pending) const {
    const engine::EngineApp& app = commands_.app();
    if (pending.branch != app.versions().branch()) return false;
    const model::Session &now = app.head(), &then = pending.session;
    for (const json::Value& name : pending.args.find("items")->asArray()) {
        const model::Id id = *model::Id::parse(name.asString());
        if (pending.now(id) != id) return false;  // another item, which may look the same
        const json::Value owner = ownerJson(now, id);
        if (owner.isNull() || owner != ownerJson(then, id)) return false;
        model::Take take = *now.takes.find(*heardTake(now, id));
        model::Take asked = *then.takes.find(*heardTake(then, id));
        take.transients.reset();
        asked.transients.reset();
        if (model::toJson(take) != model::toJson(asked)) return false;
    }
    return true;
}

}  // namespace supple::gui
