// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/analysis_commands.h"
#include "commands/command_helpers.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "supple/audio/audio_store.h"
#include "supple/commands/analysis.h"
#include "supple/engine/app.h"
#include "supple/engine/media_cache.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
using analysis_commands::DetailArg;
using cmd::Command;
using cmd::Context;
using cmd::Kind;

struct RenderArgs {
    std::string render;
    DetailArg detail = DetailArg::Summary;
};
struct TrackArgs {
    std::string track;
    std::optional<double> startBeat, endBeat;
    model::Tap tap = model::Tap::PostFader;
    DetailArg detail = DetailArg::Summary;
};
struct CompareArgs {
    std::string reference, test;
};
struct MaskingArgs {
    std::string maskerTrack, maskeeTrack;
    std::optional<double> startBeat, endBeat;
};

using Sound = std::unique_ptr<FrameSource>;

// A sound whose reading ends with the job.
class Heard final : public FrameSource {
  public:
    Heard(Sound sound, JobRun job) : sound_(std::move(sound)), job_(std::move(job)) {}
    double sampleRate() const override { return sound_->sampleRate(); }
    std::size_t channels() const override { return sound_->channels(); }
    std::int64_t frames() const override { return sound_->frames(); }
    Status read(std::int64_t first, std::size_t count, float* const* out) override {
        if (job_.cancelled()) return Error("job.cancelled", "the job was cancelled");
        return sound_->read(first, count, out);
    }

  private:
    Sound sound_;
    JobRun job_;
};

// What a command analyzes, before it is there to read: a file, or a track to render.
struct Source {
    fs::path file;
    std::optional<OfflineSettings> track;
    std::string name;       // the track's
    std::string field;      // the argument it is from
    bool oneOfTwo = false;  // whatever is wrong with it is at that argument
};

Result<Source> trackSource(const model::Session& s, const std::string& track,
                           std::optional<double> start, std::optional<double> end, model::Tap tap,
                           const std::string& field) {
    auto id = existing<model::Track>(s, track, field);
    if (!id) return std::move(id).error();
    const double first = start.value_or(0.0);
    const double last = end.value_or(model::lastItemBeat(s));
    if (!(last > first))
        return Error("engine.range", "analysis range is empty", "/end_beat",
                     "add an item or pass end_beat greater than start_beat");
    Source out{{}, OfflineSettings{}, track, field};
    out.track->applyMasterPlayrate = false;
    out.track->startSeconds = s.timeMap->secondsAt(first);
    out.track->endSeconds = s.timeMap->secondsAt(last);
    out.track->track = *id;
    out.track->tap = tap;
    return out;
}

// A track, a render or a file, as the caller names it.
Result<Source> source(EngineApp& e, const model::Session& s, const std::string& name,
                      const std::string& field) {
    if (name.starts_with("tr_")) {
        auto track = trackSource(s, name, {}, {}, model::Tap::PostFader, field);
        if (!track) return std::move(track).error().at(field);
        track->oneOfTwo = true;
        return track;
    }
    auto file = e.renderPath(name);
    if (!file) return std::move(file).error().at(field);
    return Source{std::move(*file), {}, {}, field};
}

Result<Sound> sound(const RenderHost& host, const model::Session& s, const Source& from,
                    const JobRun& job, Context& notes) {
    if (!from.track) {
        auto file = openSound(from.file, job);
        if (file) return file;
        auto error = std::move(file).error().at(from.field);
        if (error.hint.empty()) error.hint = "pass a render id or an audio file path";
        return error;
    }
    auto settings = *from.track;
    job.follow(settings, "Rendering " + from.name);
    auto made = std::make_unique<audio::AudioStore>(MediaCache::scratch());
    settings.sink = made.get();
    auto render = host.render(s, std::move(settings));
    if (!render) {
        auto error = std::move(render).error();
        return from.oneOfTwo ? std::move(error).at(from.field) : std::move(error);
    }
    for (const auto& warning : render->warnings)
        notes.warn("render.warning", from.name + ": " + warning);
    return Sound(std::make_unique<Heard>(std::move(made), job));
}

// Answers with `report(std::vector<Sound>&)` of the sources, a Result<Res>.
template <class Res, class Report>
Result<Res> analyzed(Context& ctx, const schema::Schema<Res>& shape, const model::Session& s,
                     std::vector<Source> sources, Report report) {
    const bool renders = std::ranges::any_of(sources, [](const auto& x) { return !!x.track; });
    auto host = RenderHost::of(app(ctx), renders && !s.fx.empty());
    if (!host) return std::move(host).error();
    return workedOut(
        ctx, shape,
        [host = std::move(*host), s, sources = std::move(sources), report = std::move(report)](
            const JobRun& job, Context& notes) -> Result<Res> {
            std::vector<Sound> sounds;
            for (const auto& from : sources) {
                auto made = sound(host, s, from, job, notes);
                if (!made) return std::move(made).error();
                sounds.push_back(std::move(*made));
            }
            return report(sounds);
        });
}
}  // namespace

Result<std::unique_ptr<FrameSource>> openSound(const fs::path& path, const JobRun& job) {
    auto file = audio::openAudio(path, MediaCache::scratch(), [&job] { return job.cancelled(); });
    if (!file) return file;
    return Sound(std::make_unique<Heard>(std::move(*file), job));
}

Result<json::Value> analyzeAudio(FrameSource& sound, analysis::Detail detail) {
    auto report = analysis::analyze(sound);
    if (!report) return std::move(report).error();
    return analysis_commands::reportJson(*report, detail);
}

Result<json::Value> compareAudio(FrameSource& reference, FrameSource& test) {
    auto before = analysis::analyze(reference);
    if (!before) return std::move(before).error();
    auto after = analysis::analyze(test);
    if (!after) return std::move(after).error();
    const auto result = analysis_commands::compare(*before, *after);
    return json::Value::object({{"notable", result.notable},
                                {"ltas_rms_db", result.ltasRmsDb},
                                {"summary", result.summary}});
}

namespace {
auto reportOf(DetailArg detail) {
    return [detail = analysis_commands::toDetail(detail)](std::vector<Sound>& sounds) {
        return analyzeAudio(*sounds[0], detail);
    };
}

void addAnalyzeRender(cmd::Registry& registry) {
    Command<RenderArgs, json::Value> c("analyze.render", Kind::Query, cmd::Exposure::McpTool);
    c.summary = "Analyze a render or audio file: loudness, spectrum, envelope, stereo.";
    c.tags = {"analysis"};
    c.args = schema::object<RenderArgs>("analyze_render_args")
                 .field("render", &RenderArgs::render, schema::string().minLength(1))
                 .field("detail", &RenderArgs::detail, analysis_commands::detailSchema())
                 .defaultValue(DetailArg::Summary)
                 .build();
    c.examples = {
        {"Analyze a mix", j(R"({"render":"rd_1"})"), j(R"("<any>")"), "song_with_render"}};
    c.run = [](const RenderArgs& args, Context& ctx) -> Result<json::Value> {
        const auto s = app(ctx).view();
        auto from = source(app(ctx), s, args.render, "/render");
        if (!from) return std::move(from).error();
        return analyzed(ctx, schema::any(), s, {std::move(*from)}, reportOf(args.detail));
    };
    registry.add(std::move(c));
}

void addAnalyzeTrack(cmd::Registry& registry) {
    Command<TrackArgs, json::Value> c("analyze.track", Kind::Query, cmd::Exposure::McpTool);
    c.summary = "Render one track's output offline and analyze it.";
    c.tags = {"analysis"};
    c.args = schema::object<TrackArgs>("analyze_track_args")
                 .field("track", &TrackArgs::track, schema::string().minLength(1))
                 .field("start_beat", &TrackArgs::startBeat, schema::number().min(0))
                 .field("end_beat", &TrackArgs::endBeat, schema::number().exclusiveMin(0))
                 .field("tap", &TrackArgs::tap, model::schemaOf<model::Tap>())
                 .defaultValue(model::Tap::PostFader)
                 .field("detail", &TrackArgs::detail, analysis_commands::detailSchema())
                 .defaultValue(DetailArg::Summary)
                 .build();
    c.examples = {{"Analyze a track", j(R"({"track":"tr_1"})"), j(R"("<any>")"), "song_with_item"}};
    c.run = [](const TrackArgs& args, Context& ctx) -> Result<json::Value> {
        const auto s = app(ctx).view();
        auto from = trackSource(s, args.track, args.startBeat, args.endBeat, args.tap, "/track");
        if (!from) return std::move(from).error();
        return analyzed(ctx, schema::any(), s, {std::move(*from)}, reportOf(args.detail));
    };
    registry.add(std::move(c));
}

void addAnalyzeCompare(cmd::Registry& registry) {
    Command<CompareArgs, analysis_commands::CompareResult> c("analyze.compare", Kind::Query,
                                                             cmd::Exposure::McpTool);
    c.summary = "Compare two renders or track outputs by perceptual descriptors.";
    c.tags = {"analysis"};
    c.args = schema::object<CompareArgs>("analyze_compare_args")
                 .field("reference", &CompareArgs::reference, schema::string().minLength(1))
                 .field("test", &CompareArgs::test, schema::string().minLength(1))
                 .build();
    c.result = analysis_commands::compareSchema();
    c.examples = {{"Compare a track with itself", j(R"({"reference":"tr_1","test":"tr_1"})"),
                   j(R"({"notable":[],"ltas_rms_db":0.0,"summary":"<any>"})"), "song_with_item"}};
    c.run = [](const CompareArgs& args, Context& ctx) -> Result<analysis_commands::CompareResult> {
        const auto s = app(ctx).view();
        auto reference = source(app(ctx), s, args.reference, "/reference");
        if (!reference) return std::move(reference).error();
        auto test = source(app(ctx), s, args.test, "/test");
        if (!test) return std::move(test).error();
        return analyzed(ctx, analysis_commands::compareSchema(), s,
                        {std::move(*reference), std::move(*test)},
                        [](std::vector<Sound>& sounds) -> Result<analysis_commands::CompareResult> {
                            auto a = analysis::analyze(*sounds[0]);
                            if (!a) return std::move(a).error();
                            auto b = analysis::analyze(*sounds[1]);
                            if (!b) return std::move(b).error();
                            return analysis_commands::compare(*a, *b);
                        });
    };
    registry.add(std::move(c));
}

Result<json::Value> analyzeMasking(const MaskingArgs& args, Context& ctx) {
    const auto s = app(ctx).view();
    std::vector<Source> sources;
    for (const auto& [track, field] : {std::pair{args.maskerTrack, "/masker_track"},
                                       std::pair{args.maskeeTrack, "/maskee_track"}}) {
        auto from =
            trackSource(s, track, args.startBeat, args.endBeat, model::Tap::PostFader, field);
        if (!from) return std::move(from).error();
        sources.push_back(std::move(*from));
    }
    return analyzed(ctx, schema::any(), s, std::move(sources),
                    [](std::vector<Sound>& sounds) -> Result<json::Value> {
                        auto report = analysis::masking(analysis::SourceSignal{*sounds[0]},
                                                        analysis::SourceSignal{*sounds[1]});
                        if (!report) return std::move(report).error();
                        return analysis::toJson(*report);
                    });
}

void addAnalyzeMasking(cmd::Registry& registry) {
    Command<MaskingArgs, json::Value> c("analyze.masking", Kind::Query);
    c.summary = "Estimate masking between two tracks over the same range.";
    c.tags = {"analysis"};
    c.args = schema::object<MaskingArgs>("analyze_masking_args")
                 .field("masker_track", &MaskingArgs::maskerTrack, schema::string().minLength(1))
                 .field("maskee_track", &MaskingArgs::maskeeTrack, schema::string().minLength(1))
                 .field("start_beat", &MaskingArgs::startBeat, schema::number().min(0))
                 .field("end_beat", &MaskingArgs::endBeat, schema::number().exclusiveMin(0))
                 .build();
    c.examples = {{"One track against itself",
                   j(R"({"masker_track":"tr_1","maskee_track":"tr_1"})"), j(R"("<any>")"),
                   "song_with_fx"}};
    c.run = analyzeMasking;
    registry.add(std::move(c));
}

}  // namespace

void registerEngineAnalysisCommands(cmd::Registry& registry) {
    addAnalyzeRender(registry);
    addAnalyzeTrack(registry);
    addAnalyzeCompare(registry);
    addAnalyzeMasking(registry);
}
}  // namespace supple::engine
