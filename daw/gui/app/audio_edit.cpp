// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "audio_edit.h"

#include <utility>

#include "supple/engine/app.h"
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

const model::MediaSource* heardAudio(const model::Session& s, const model::Item& item) {
    const model::Take* take = item.activeTake ? s.takes.find(*item.activeTake) : nullptr;
    return take && take->source ? s.media.find(*take->source) : nullptr;
}

const char* const kChanged = "The items changed while their hits were found: run the edit again";

}  // namespace

bool AudioEdit::idle() const {
    if (!pending_ && !background_) return true;
    commands_.notices().error("An audio edit is already running");
    return false;
}

void AudioEdit::run(const std::vector<model::Id>& items, const std::string& operation,
                    double grid) {
    if (!idle()) return;
    engine::EngineApp& app = commands_.app();
    const model::Session s = app.head();
    json::Value ids = json::Value::array(), takes = json::Value::array();
    bool missing = false;
    for (model::Id id : items) {
        const model::Item* item = s.items.find(id);
        const model::MediaSource* media = item ? heardAudio(s, *item) : nullptr;
        if (!media) continue;
        const model::Take* take = s.takes.find(*item->activeTake);
        ids.push_back(id.str());
        takes.push_back(item->activeTake->str());
        missing |= !take->transients || take->transients->sourceHash != media->hash;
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
        if (commands_.run("audio.quantize", std::move(args)))
            commands_.notices().say("Audio edit complete");
        return;
    }
    const auto job =
        commands_.run("take.hits.detect", json::Value::object({{"takes", std::move(takes)}}));
    if (!job) return;
    pending_ = Pending{textAt(*job, "job"), operation == "detect" ? json::Value() : std::move(args),
                       s, app.projectGeneration(), app.versions().branch()};
    commands_.notices().say("Detecting audio hits…");
}

void AudioEdit::consolidate(const std::vector<model::Id>& items) {
    start({"", "item.consolidate", "Consolidate", "Consolidating items…", "Items consolidated",
           "Consolidation cancelled"},
          items);
}

void AudioEdit::mixToTrack(const std::vector<model::Id>& items) {
    if (items.empty()) return commands_.notices().error("Mix to new track: select items first");
    start({"", "item.mix-to-track", "Mix to new track", "Mixing items to a new track…",
           "Items mixed to a new muted track", "Mix cancelled"},
          items);
}

void AudioEdit::start(Background background, const std::vector<model::Id>& items) {
    if (!idle()) return;
    json::Value ids = json::Value::array();
    for (model::Id id : items) ids.push_back(id.str());
    const auto job = commands_.run(
        background.command, json::Value::object({{"items", std::move(ids)}}), background.name);
    if (!job) return;
    background.job = textAt(*job, "job");
    commands_.notices().say(background.running);
    background_ = std::move(background);
}

void AudioEdit::poll() {
    if (background_) pollBackground();
    if (pending_) pollHits();
}

void AudioEdit::pollBackground() {
    const auto job = commands_.dispatcher().jobs().status(background_->job);
    if (job && textAt(*job, "status") == "running") return;
    const Background ended = *std::exchange(background_, std::nullopt);
    const Notices& notices = commands_.notices();
    if (!job) return notices.error(job.error(), ended.name);
    const model::Session& s = commands_.app().head();
    if (textAt(*job, "status") == "done") {
        // A route the job could not copy.
        const json::Value* result = job->find("result");
        const std::string note =
            result ? views::modulationNote(s, ended.command, *result) : std::string();
        notices.say(note.empty() ? ended.done : ended.done + ". " + note);
    } else if (auto error = jobError(*job)) {
        notices.error(views::modulationRefusal(s, ended.command, std::move(*error)), ended.name);
    } else {
        notices.say(ended.cancelled);
    }
}

void AudioEdit::pollHits() {
    const auto job = commands_.dispatcher().jobs().status(pending_->job);
    if (job && textAt(*job, "status") == "running") return;
    const Pending pending = *std::exchange(pending_, std::nullopt);
    const Notices& notices = commands_.notices();
    if (!job) return notices.error(job.error(), "Audio hits");
    if (const auto error = jobError(*job)) return notices.error(*error, "Audio hits");
    if (textAt(*job, "status") != "done") return notices.say("Audio hit detection cancelled");
    if (pending.args.isNull()) return notices.say("Audio hits detected");
    if (!unchanged(pending)) return notices.error(kChanged);
    if (commands_.run("audio.quantize", pending.args)) notices.say("Audio edit complete");
}

// Whether the edit still means what it did when it was asked for: the same
// items with the same takes, but for the hits found since.
bool AudioEdit::unchanged(const Pending& pending) const {
    const engine::EngineApp& app = commands_.app();
    if (pending.generation != app.projectGeneration() || pending.branch != app.versions().branch())
        return false;
    const model::Session &now = app.head(), &then = pending.session;
    for (const json::Value& name : pending.args.find("items")->asArray()) {
        const model::Id id = *model::Id::parse(name.asString());
        const model::Item *item = now.items.find(id), *before = then.items.find(id);
        if (!item || !before || model::toJson(*item) != model::toJson(*before)) return false;
        model::Take take = *now.takes.find(*item->activeTake);
        model::Take asked = *then.takes.find(*before->activeTake);
        take.transients.reset();
        asked.transients.reset();
        if (model::toJson(take) != model::toJson(asked)) return false;
    }
    return true;
}

}  // namespace supple::gui
