// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// audio.recording.*: says which files were recorded together, where a recording or an import
// didn't tell or was wrong.
#include <set>
#include <string>
#include <vector>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "items/audio_args.h"
#include "supple/model/recordings.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

struct TakesArgs {
    std::vector<std::string> items, takes;
};
struct Sources {
    std::vector<std::string> sources;
};

std::vector<std::string> named(const std::set<Id>& files) {
    return idStrings({files.begin(), files.end()});
}

// The files that the active takes of `items`, and `takes`, play.
Result<std::set<Id>> filesOf(const model::Session& s, const TakesArgs& a) {
    if (a.items.empty() && a.takes.empty())
        return Error("audio.items", "no items or takes supplied", "/items",
                     "supply at least one audio item, clip or take");
    std::set<Id> takes, files;
    if (!a.items.empty()) {
        auto owners = audioItems(s, a.items);
        if (!owners) return std::move(owners).error();
        for (const Id owner : *owners) takes.insert(*ownerActiveTake(s, owner));
    }
    for (std::size_t i = 0; i < a.takes.size(); ++i) {
        auto take = audioTake(s, a.takes[i]);
        if (!take) return std::move(take).error().at("/takes/" + std::to_string(i));
        takes.insert(*take);
    }
    for (const Id take : takes) files.insert(*s.takes.find(take)->source);
    return files;
}

Result<Sources> join(const TakesArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto files = filesOf(s, a);
    if (!files) return std::move(files).error();
    const Id first = *files->begin();
    if (files->size() == 1 && s.media.find(first)->recording != model::kRecordingUnknown)
        return Error("audio.recording", "these all play " + first.str(), "/items",
                     "name items, clips or takes of the files that were recorded together");
    model::joinRecordings(app.txn(), *files);
    return Sources{named(model::recordedWith(app.view(), first))};
}

Result<Sources> detach(const TakesArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto files = filesOf(s, a);
    if (!files) return std::move(files).error();
    std::erase_if(*files, [&](Id file) { return s.media.find(file)->recording.empty(); });
    if (files->empty())
        return Error("audio.recording", "none of these files is linked to another", "/items",
                     "link files with audio.recording.join");
    model::partRecordings(app.txn(), *files);
    return Sources{named(*files)};
}

void addRecordingCommand(cmd::Registry& registry, Command<TakesArgs, Sources> c) {
    const auto names = [](schema::Schema<std::string> one) {
        return schema::arrayOf(std::move(one)).maxItems(1000);
    };
    c.args = schema::object<TakesArgs>("recording_takes")
                 .field("items", &TakesArgs::items,
                        names(ownerIdArg()).doc("Items or clips, for their active takes."))
                 .defaultValue(std::vector<std::string>{})
                 .field("takes", &TakesArgs::takes, names(idArg("tk", "Take")))
                 .defaultValue(std::vector<std::string>{})
                 .build();
    c.result =
        schema::object<Sources>("recording_sources").field("sources", &Sources::sources).build();
    addAudioCommand(registry, std::move(c));
}

}  // namespace

void registerRecordingLinkCommands(cmd::Registry& registry) {
    Command<TakesArgs, Sources> c("audio.recording.join", Kind::Edit);
    c.summary = "Say that the files of these takes were recorded together.";
    c.description =
        "Microphones of one recording are stretched together, at another speed and along stretch "
        "markers, so they stay in phase. Steppe knows what it recorded together, and an import "
        "finds it out by the sound. This links other files, such as those of an older project. It "
        "is a property of the files, so it "
        "counts wherever else they are played, and files that one of them is linked to already "
        "are linked too. sources: all files of the recording. One file alone is taken only where "
        "an older project left it open whether the parts of a take that was cut are stretched as "
        "one.";
    c.examples = {{"Two microphones of a drum kit", j(R"({"items":["it_1","it_2"]})"),
                   j(R"({"sources":["md_1","md_2"]})"), "song_with_two_mics"}};
    c.run = join;
    addRecordingCommand(registry, std::move(c));

    Command<TakesArgs, Sources> d("audio.recording.detach", Kind::Edit);
    d.summary = "Say that the files of these takes were each recorded alone.";
    d.description =
        "Takes each file out of the recording it is linked to, so that it is stretched on its own "
        "wherever it is played. The files that stay behind stay together. Clips of one scene that "
        "are warped alike are stretched together even so. sources: the files that were taken out.";
    d.examples = {{"A loop that is no microphone of the others", j(R"({"items":["it_2"]})"),
                   j(R"({"sources":["md_2"]})"), "song_with_linked_mics"}};
    d.run = detach;
    addRecordingCommand(registry, std::move(d));
}

}  // namespace supple::engine
