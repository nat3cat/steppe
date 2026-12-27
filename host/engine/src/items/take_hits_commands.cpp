// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// take.hits.*: the transients of an audio take, set or detected.
#include <string>
#include <vector>

#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "items/audio_args.h"
#include "items/transients.h"
#include "project/media_files.h"
#include "supple/base/sha256.h"
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"
#include "supple/model/versions.h"

namespace supple::engine {
namespace {

struct HitSet {
    std::string take, sourceHash, algorithm = "manual";
    std::vector<double> positions;
    double sensitivity = .5;
};

struct Detect {
    std::vector<std::string> takes;
    double sensitivity = .5;
};

struct Job {
    std::string job;
};

Result<json::Value> takeHitsSet(const HitSet& a, Context& ctx) {
    const auto s = app(ctx).view();
    auto id = audioTake(s, a.take);
    if (!id) return id.error();
    const auto source = *s.takes.find(*id)->source;
    const auto& md = *s.media.find(source);
    if (!a.sourceHash.empty() && !md.hash.empty() && a.sourceHash != md.hash)
        return Error("audio.stale", "source identity changed", "/source_hash",
                     "reimport changed audio and detect hits again");
    for (double p : a.positions)
        if (p * md.sampleRate >= static_cast<double>(md.frames))
            return Error("audio.hits", "hit is outside the source", "/positions",
                         "use positions before the source end");
    const auto hash = a.sourceHash.empty() ? md.hash : a.sourceHash;
    app(ctx).txn().modify<model::Take>(*id, [&](auto& t) {
        t.transients = model::Transients{a.algorithm, hash, a.sensitivity, a.positions};
    });
    if (md.hash.empty() && !hash.empty())
        app(ctx).txn().modify<model::MediaSource>(source, [&](auto& m) { m.hash = hash; });
    return json::Value::object({{"count", static_cast<std::uint64_t>(a.positions.size())}});
}

void addTakeHitsSet(cmd::Registry& registry) {
    Command<HitSet, json::Value> c("take.hits.set", Kind::Edit);
    c.summary = "Replace a take's transient candidates in original source seconds.";
    c.args = schema::object<HitSet>("take_hits_set")
                 .field("take", &HitSet::take, idArg("tk", "Take"))
                 .field("positions", &HitSet::positions,
                        schema::arrayOf(schema::number().min(0)).maxItems(model::kMaxAudioMarkers))
                 .field("source_hash", &HitSet::sourceHash)
                 .defaultValue(std::string())
                 .field("algorithm", &HitSet::algorithm)
                 .defaultValue(std::string("manual"))
                 .field("sensitivity", &HitSet::sensitivity, schema::number().range(0, 1))
                 .defaultValue(.5)
                 .build();
    c.examples = {{"Mark attacks", j(R"({"take":"tk_1","positions":[0.1,0.3]})"), j(R"("<any>")"),
                   "song_with_audio"}};
    c.sets = cmd::Sets::Together;
    c.run = takeHitsSet;
    addAudioCommand(registry, std::move(c));
}

Result<Job> takeHitsDetect(const Detect& a, Context& ctx) {
    auto& host = app(ctx);
    const auto s = host.view();
    std::vector<Id> takes;
    for (const auto& name : a.takes) {
        auto id = audioTake(s, name);
        if (!id) return id.error();
        takes.push_back(*id);
    }
    using Hits = std::vector<json::Value>;  // take.hits.set's arguments, one per take
    auto work = [s, takes, directory = host.projectDir(),
                 sensitivity = a.sensitivity](const JobRun& run) -> Result<Hits> {
        const auto cancelled = [&run] { return run.cancelled(); };
        Hits results;
        for (const Id take : takes) {
            const auto& md = *s.media.find(*s.takes.find(take)->source);
            const auto path = detail::mediaFile(s, md, directory);
            const auto before = FileStamp::of(path);
            auto hash = sha256File(path, cancelled);
            if (!hash) return hash.error();
            auto hits = detectFileTransients(path, sensitivity, cancelled);
            if (!hits) return hits.error();
            if (!before || FileStamp::of(path) != before)
                return Error("audio.changed", "source changed during detection", {},
                             "finish editing the file, then detect again");
            auto args = json::Value::object({{"take", take.str()},
                                             {"source_hash", *hash},
                                             {"algorithm", "flux-v1"},
                                             {"sensitivity", sensitivity},
                                             {"positions", json::Value::array()}});
            for (double hit : *hits) args["positions"].push_back(hit);
            results.push_back(std::move(args));
        }
        return results;
    };
    const Error stale("audio.stale", "detection target changed", {},
                      "detect the current takes again");
    auto publish = [&host, &dispatcher = ctx.service<cmd::Dispatcher>(), s, takes, stale,
                    origin = ctx.origin()](Hits results) -> Result<json::Value> {
        const auto current = host.view();
        const auto media = model::withKnownHashes(s.media, current.media);
        for (const Id take : takes) {
            const auto* now = current.takes.find(take);
            const auto* before = s.takes.find(take);
            if (!now || now->source != before->source || now->transients != before->transients)
                return stale;
            const auto* md = current.media.find(*now->source);
            if (!md || model::toJson(*md) != model::toJson(*media.find(*before->source)))
                return stale;
        }
        return dispatcher.transact("Detect hits", origin, [&]() -> Result<json::Value> {
            auto out = json::Value::object({{"takes", json::Value::array()}});
            for (auto& args : results) {
                out["takes"].push_back(args["take"]);
                auto set = dispatcher.execute({"take.hits.set", std::move(args), origin});
                if (!set) return set.error();
            }
            return out;
        });
    };
    return Job{startJob(ctx, std::move(work), std::move(publish), stale)};
}

void addTakeHitsDetect(cmd::Registry& registry) {
    Command<Detect, Job> c("take.hits.detect", Kind::Action);
    c.summary = "Detect transient candidates in audio takes, then commit one undoable edit.";
    c.args = schema::object<Detect>("take_hits_detect")
                 .field("takes", &Detect::takes,
                        schema::arrayOf(idArg("tk", "Take")).minItems(1).maxItems(128))
                 .field("sensitivity", &Detect::sensitivity, schema::number().range(0, 1))
                 .defaultValue(.5)
                 .build();
    c.result = schema::object<Job>("audio_job").field("job", &Job::job).build();
    c.examples = {
        {"Detect attacks", j(R"({"takes":["tk_1"]})"), j(R"({"job":"<any>"})"), "song_with_audio"}};
    c.run = takeHitsDetect;
    addAudioCommand(registry, std::move(c));
}

}  // namespace

void registerTakeHitsCommands(cmd::Registry& registry) {
    addTakeHitsSet(registry);
    addTakeHitsDetect(registry);
}

}  // namespace supple::engine
