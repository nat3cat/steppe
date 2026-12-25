// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/analysis_commands.h"
#include "commands/command_helpers.h"

#include <algorithm>
#include <memory>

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

double lastBeat(const model::Session& s) { return model::lastItemBeat(s); }

using Sound = std::unique_ptr<FrameSource>;

Result<Sound> trackAudio(Context& ctx, std::string_view track, std::optional<double> start,
                         std::optional<double> end, model::Tap tap) {
    EngineApp& a = app(ctx);
    const auto s = a.view();
    auto id = existing<model::Track>(s, std::string(track), "/track");
    if (!id) return std::move(id).error();
    const double first = start.value_or(0.0);
    const double last = end.value_or(lastBeat(s));
    if (!(last > first))
        return Error("engine.range", "analysis range is empty", "/end_beat",
                     "add an item or pass end_beat greater than start_beat");
    OfflineSettings settings;
    settings.applyMasterPlayrate = false;
    settings.startSeconds = s.timeMap->secondsAt(first);
    settings.endSeconds = s.timeMap->secondsAt(last);
    settings.track = *id;
    settings.tap = tap;
    auto sound = std::make_unique<audio::AudioStore>(MediaCache::scratch());
    settings.sink = sound.get();
    auto render = a.renderMix(settings);
    if (!render) return std::move(render).error();
    for (const auto& warning : render->warnings)
        ctx.warn("render.warning", std::string(track) + ": " + warning);
    return Sound(std::move(sound));
}

Result<Sound> source(Context& ctx, const std::string& name, std::string_view path) {
    if (name.starts_with("tr_")) {
        auto result = trackAudio(ctx, name, {}, {}, model::Tap::PostFader);
        if (!result) {
            auto error = std::move(result).error();
            error.path = path;
            return error;
        }
        return result;
    }
    auto file = app(ctx).renderPath(name);
    if (!file) {
        auto error = std::move(file).error();
        error.path = path;
        return error;
    }
    auto audio = audio::openAudio(*file, MediaCache::scratch());
    if (!audio) {
        auto error = std::move(audio).error();
        error.path = path;
        if (error.hint.empty()) error.hint = "pass a render id or an audio file path";
        return error;
    }
    return audio;
}
}  // namespace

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
        auto loaded = source(ctx, args.render, "/render");
        if (!loaded) return std::move(loaded).error();
        return analyzeAudio(**loaded, analysis_commands::toDetail(args.detail));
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
        auto loaded = trackAudio(ctx, args.track, args.startBeat, args.endBeat, args.tap);
        if (!loaded) return std::move(loaded).error();
        return analyzeAudio(**loaded, analysis_commands::toDetail(args.detail));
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
        auto ref = source(ctx, args.reference, "/reference");
        if (!ref) return std::move(ref).error();
        auto test = source(ctx, args.test, "/test");
        if (!test) return std::move(test).error();
        auto a = analysis::analyze(**ref);
        if (!a) return std::move(a).error();
        auto b = analysis::analyze(**test);
        if (!b) return std::move(b).error();
        return analysis_commands::compare(*a, *b);
    };
    registry.add(std::move(c));
}

Result<json::Value> analyzeMasking(const MaskingArgs& args, Context& ctx) {
    auto masker =
        trackAudio(ctx, args.maskerTrack, args.startBeat, args.endBeat, model::Tap::PostFader);
    if (!masker) {
        auto error = std::move(masker).error();
        if (error.path == "/track") error.path = "/masker_track";
        return error;
    }
    auto maskee =
        trackAudio(ctx, args.maskeeTrack, args.startBeat, args.endBeat, model::Tap::PostFader);
    if (!maskee) {
        auto error = std::move(maskee).error();
        if (error.path == "/track") error.path = "/maskee_track";
        return error;
    }
    auto report =
        analysis::masking(analysis::SourceSignal{**masker}, analysis::SourceSignal{**maskee});
    if (!report) return std::move(report).error();
    return analysis::toJson(*report);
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
