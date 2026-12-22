// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "analysis_commands.h"
#include "command_helpers.h"

#include <algorithm>

#include "supple/commands/analysis.h"
#include "supple/engine/app.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
using analysis_commands::DetailArg;
using analysis_commands::Loaded;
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

Result<Loaded> trackAudio(Context& ctx, std::string_view track, std::optional<double> start,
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
    auto render = a.renderMix(settings);
    if (!render) return std::move(render).error();
    for (const auto& warning : render->warnings)
        ctx.warn("render.warning", std::string(track) + ": " + warning);
    Loaded loaded;
    loaded.data = std::move(render->audio);
    return loaded;
}

Result<Loaded> source(Context& ctx, const std::string& name, std::string_view path) {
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
    auto audio = audio::readAudio(*file);
    if (!audio) {
        auto error = std::move(audio).error();
        error.path = path;
        if (error.hint.empty()) error.hint = "pass a render id or an audio file path";
        return error;
    }
    Loaded loaded;
    loaded.data = std::move(*audio);
    return loaded;
}

Result<analysis::Report> measure(Loaded& audio) { return analysis_commands::analyze(audio); }
}  // namespace

Result<json::Value> analyzeAudio(const audio::AudioData& data, analysis::Detail detail) {
    std::vector<const float*> channels;
    auto signal = analysis_commands::signalOf(data, channels);
    if (!signal) return std::move(signal).error();
    auto result = analysis::analyze(*signal);
    if (!result) return std::move(result).error();
    return analysis_commands::reportJson(*result, detail);
}

Result<json::Value> compareAudio(audio::AudioData reference, audio::AudioData test) {
    Loaded a, b;
    a.data = std::move(reference);
    b.data = std::move(test);
    auto before = analysis_commands::analyze(a);
    if (!before) return std::move(before).error();
    auto after = analysis_commands::analyze(b);
    if (!after) return std::move(after).error();
    const auto result = analysis_commands::compare(*before, *after);
    return json::Value::object({{"notable", result.notable},
                                {"ltas_rms_db", result.ltasRmsDb},
                                {"summary", result.summary}});
}

void registerEngineAnalysisCommands(cmd::Registry& registry) {
    {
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
            auto report = measure(*loaded);
            if (!report) return std::move(report).error();
            return analysis_commands::reportJson(*report, analysis_commands::toDetail(args.detail));
        };
        registry.add(std::move(c));
    }
    {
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
        c.examples = {
            {"Analyze a track", j(R"({"track":"tr_1"})"), j(R"("<any>")"), "song_with_item"}};
        c.run = [](const TrackArgs& args, Context& ctx) -> Result<json::Value> {
            auto loaded = trackAudio(ctx, args.track, args.startBeat, args.endBeat, args.tap);
            if (!loaded) return std::move(loaded).error();
            auto report = measure(*loaded);
            if (!report) return std::move(report).error();
            return analysis_commands::reportJson(*report, analysis_commands::toDetail(args.detail));
        };
        registry.add(std::move(c));
    }
    {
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
                       j(R"({"notable":[],"ltas_rms_db":0.0,"summary":"<any>"})"),
                       "song_with_item"}};
        c.run = [](const CompareArgs& args,
                   Context& ctx) -> Result<analysis_commands::CompareResult> {
            auto ref = source(ctx, args.reference, "/reference");
            if (!ref) return std::move(ref).error();
            auto test = source(ctx, args.test, "/test");
            if (!test) return std::move(test).error();
            auto a = measure(*ref);
            if (!a) return std::move(a).error();
            auto b = measure(*test);
            if (!b) return std::move(b).error();
            return analysis_commands::compare(*a, *b);
        };
        registry.add(std::move(c));
    }
    {
        Command<MaskingArgs, json::Value> c("analyze.masking", Kind::Query);
        c.summary = "Estimate masking between two tracks over the same range.";
        c.tags = {"analysis"};
        c.args =
            schema::object<MaskingArgs>("analyze_masking_args")
                .field("masker_track", &MaskingArgs::maskerTrack, schema::string().minLength(1))
                .field("maskee_track", &MaskingArgs::maskeeTrack, schema::string().minLength(1))
                .field("start_beat", &MaskingArgs::startBeat, schema::number().min(0))
                .field("end_beat", &MaskingArgs::endBeat, schema::number().exclusiveMin(0))
                .build();
        c.examples = {{"One track against itself",
                       j(R"({"masker_track":"tr_1","maskee_track":"tr_1"})"), j(R"("<any>")"),
                       "song_with_fx"}};
        c.run = [](const MaskingArgs& args, Context& ctx) -> Result<json::Value> {
            auto masker = trackAudio(ctx, args.maskerTrack, args.startBeat, args.endBeat,
                                     model::Tap::PostFader);
            if (!masker) {
                auto error = std::move(masker).error();
                if (error.path == "/track") error.path = "/masker_track";
                return error;
            }
            auto maskee = trackAudio(ctx, args.maskeeTrack, args.startBeat, args.endBeat,
                                     model::Tap::PostFader);
            if (!maskee) {
                auto error = std::move(maskee).error();
                if (error.path == "/track") error.path = "/maskee_track";
                return error;
            }
            auto maskerSignal = masker->signal();
            if (!maskerSignal) return std::move(maskerSignal).error();
            auto maskeeSignal = maskee->signal();
            if (!maskeeSignal) return std::move(maskeeSignal).error();
            auto report = analysis::masking(*maskerSignal, *maskeeSignal);
            if (!report) return std::move(report).error();
            return analysis::toJson(*report);
        };
        registry.add(std::move(c));
    }
}
}  // namespace supple::engine
