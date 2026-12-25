// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// render.mix, .stems, .regions and .dry-run (render.md) and branch.render-ab.
#include "render/render_commands.h"

#include <cmath>

#include "commands/command_helpers.h"
#include "render/analysis_commands.h"
#include "render/render_plan.h"
#include "render/render_run.h"
#include "supple/audio/audio_store.h"
#include "supple/cmd/inline_audio.h"
#include "supple/engine/media_cache.h"

namespace supple::engine {
namespace {

json::Value mixResult(json::Value result) {
    json::Value out = json::Value::object();
    const auto* files = result.find("files");
    if (files && files->size()) {
        out = files->at(0);
        if (const auto* seconds = out.find("seconds"))
            out["seconds"] = std::round(seconds->asDouble() * 1e4) / 1e4;
        if (const auto* peak = out.find("peak_dbfs"))
            out["peak_dbfs"] = std::round(peak->asDouble() * 100) / 100;
    }
    if (const auto* skipped = result.find("skipped")) out["skipped"] = *skipped;
    // Several masters: the first file on top, every file listed.
    if (files && files->size() > 1) out["files"] = *files;
    return out;
}

// render.mix, .stems and .regions.
Result<json::Value> render(const std::string& name, const RenderArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    if (a.sel.includeAudio && a.sel.job)
        return renderArgsError("include_audio needs the result of the call itself, not a job",
                               "/include_audio",
                               "drop job (render.audition for short passages), or drop "
                               "include_audio and read the files the job lists");
    auto input = renderInput(app, name, a);
    if (!input) return std::move(input).error();
    auto plan = planRender(app, *input);
    if (!plan) return std::move(plan).error();
    const auto answer = [mix = name == "render.mix",
                         performance = plan->performance](json::Value result) {
        json::Value out = mix ? mixResult(std::move(result)) : std::move(result);
        if (performance) addPerformanceResult(out, *performance);
        return out;
    };
    if (a.sel.job) {
        RenderJob job;
        job.plans.push_back(std::move(*plan));
        job.result = [answer](const auto& results) { return answer(results.front()); };
        auto id = startRenderJob(ctx, std::move(job));
        if (!id) return std::move(id).error();
        return json::Value::object({{"job", *id}, {"status", "running"}});
    }
    auto result = renderNow(ctx, *plan);
    if (!result) return std::move(result).error();
    std::vector<fs::path> paths;  // each file's first output
    for (const auto& file : result->find("files")->asArray())
        paths.emplace_back(file.find("path")->asString());
    json::Value out = answer(std::move(*result));
    if (a.sel.includeAudio) cmd::addInlineAudio(out, paths, ctx);
    return out;
}

Result<json::Value> renderDryRun(const RenderArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    auto input = renderInput(app, "render.dry-run", a);
    if (!input) return std::move(input).error();
    auto plan = planRender(app, *input, true);
    if (!plan) return std::move(plan).error();
    auto out = json::Value::object({{"files", plannedFiles(*plan)}});
    if (plan->performance) addPerformanceResult(out, *plan->performance);
    return out;
}

void addRender(cmd::Registry& registry, const std::string& name) {
    const std::string_view which(name);
    Command<RenderArgs, json::Value> c;
    c.name = name;
    c.kind = which == "render.dry-run" ? Kind::Query : Kind::Action;
    c.exposure = which == "render.mix" ? cmd::Exposure::McpTool : cmd::Exposure::McpExec;
    c.summary = which == "render.mix"
                    ? "Render the mix offline to audio files using project defaults."
                : which == "render.stems" ? "Render each selected track to its own file (stems)."
                : which == "render.regions"
                    ? "Render each region (or the render matrix's tracks per region) to files."
                    : "List the files a render would write, with lengths, without rendering.";
    if (which == "render.mix")
        c.mcpHint =
            "Use bounds custom with start_beat and end_beat for a range. See render.stems for "
            "individual tracks.";
    c.description =
        "Arguments override project.render (then your default, then built-ins) for this call; "
        "render.settings shows what applies. Files go to the renders folder, "
        "named by pattern. job: true runs it as a job (job.get, job.cancel). Each file lists "
        "its outputs (with delivery "
        "checks when a loudness target or a ceiling is set), branch, version, start_beat, "
        "seconds, a render id (analyze.render, analyze.compare), an analysis summary, and "
        "bars and markers in file seconds; preview: MP3; include_audio: MCP audio. "
        "skipped lists files left out (skip_silent, if_exists skip). add_to_project puts "
        "each file on a new track, rendered without the master playrate, which plays it "
        "there.";
    if (which == "render.stems")
        c.description +=
            " Without tracks, skipped also omits a channel with no audio source "
            "(reason no_audio: e.g. modulate's Modulators); name it in tracks to render it.";
    if (which != "render.regions")
        c.description +=
            " performance plays a launcher performance instead of the arrangement: "
            "\"captured\" (the capture, on the version it began on unless version is "
            "given), a captured_performance (launch.commit's), or {from: \"launcher\", "
            "start_beat, end_beat}. Its range replaces bounds (bounds in the call is "
            "refused). The result adds performance (the object played), range, as_heard and "
            "not_heard_because; as_heard: true refuses any other "
            "(render.not_as_heard). Refusals name the launch: /performance/launches/N.";
    if (which == "render.mix")
        c.description +=
            " The mix answers with its file's entry at the top level (path, secondary_path, "
            "outputs, peak_dbfs, …); analyze: summary or full adds the report inline. "
            "masters renders several, a file each (the first on top, all in files); "
            "a pattern without {track} then gets -{track}.";
    if (which == "render.dry-run")
        c.description =
            "Each file: path (where if_exists sends it), exists (its destination is already "
            "there), skip (if_exists skip leaves it out), seconds and outputs. operation: "
            "mix, stems or regions (default: tracks or regions given, else the settings' "
            "source, mix with a performance where that is regions). With performance it also "
            "answers performance, range, as_heard and "
            "not_heard_because, compiling no plan.";
    c.tags = {"render"};
    c.args = renderArgsSchema();
    c.errors = renderErrors(which);
    if (which == "render.mix")
        c.examples = {
            {"Render", j(R"({"name": "mix-v1"})"),
             j(R"({"render": "rd_1", "path": "<any>", "outputs": "<any>", "branch": "main",
                     "version": "<any>", "start_beat": 0, "seconds": "<any>",
                     "bars": "<any>", "markers": "<any>",
                     "peak_dbfs": "<any>", "output_latency": 0})"),
             "song_with_fx"}};
    else
        c.examples = {{"Render project", j(R"({"end_beat":1,"pattern":"example-{counter:02}"})"),
                       j(R"({"files":"<any>"})"),
                       which == "render.regions" ? "song_with_region" : "song"}};
    if (which == "render.dry-run")
        c.run = renderDryRun;
    else
        c.run = [name](const RenderArgs& a, Context& ctx) { return render(name, a, ctx); };
    registry.add(std::move(c));
}

struct AbArgs {
    std::string a, b;
    std::optional<double> startBeat, endBeat, tailS;
};

Result<json::Value> renderAb(const AbArgs& a, Context& ctx) {
    auto& app = engine::app(ctx);
    // Plain float WAVs of the two mixes: no delivery processing.
    RenderArgs opts;
    opts.settings.startBeat = a.startBeat;
    opts.settings.endBeat = a.endBeat;
    opts.settings.tailS = a.tailS;
    opts.settings.outputs = std::vector<rs::Output>{rs::Output{}};
    opts.settings.outputs->front().bitDepth = 32;
    opts.settings.normalize = rs::Normalize{};
    opts.settings.trim = rs::Trim{};
    opts.settings.seamlessLoop = false;
    opts.settings.ifExists = rs::IfExists::Overwrite;
    opts.settings.channels = 2;
    opts.settings.report = false;
    opts.settings.addToProject = false;
    opts.settings.metadata = rs::Metadata{};
    opts.settings.limitTruePeakDb.reset();
    if (!a.startBeat && !a.endBeat) opts.settings.bounds = rs::Bounds::Project;
    std::vector<fs::path> paths;
    std::vector<json::Value> results;
    for (const auto& [branch, file] : {std::pair{a.a, "ab-a"}, std::pair{a.b, "ab-b"}}) {
        opts.sel.name = file;
        opts.sel.branch = branch;
        auto input = renderInput(app, "render.mix", opts);
        if (!input) return std::move(input).error();
        auto planned = planRender(app, *input);
        if (!planned) return std::move(planned).error();
        RenderRun run{app};
        auto result = runRender(run, *planned);
        if (!result) return std::move(result).error();
        if (const auto* warnings = result->find("files")->at(0).find("warnings"))
            for (const auto& warning : warnings->asArray())
                ctx.warn("render.warning", branch + ": " + warning.asString());
        paths.push_back(planned->tasks.at(0).outputs.front().path);
        results.push_back(*result->find("files")->at(0).find("render"));
    }
    auto left = audio::openAudio(paths[0], MediaCache::scratch());
    if (!left) return std::move(left).error();
    auto right = audio::openAudio(paths[1], MediaCache::scratch());
    if (!right) return std::move(right).error();
    auto comparison = compareAudio(**left, **right);
    if (!comparison) return std::move(comparison).error();
    return json::Value::object({{"a", results[0]}, {"b", results[1]}, {"comparison", *comparison}});
}

void addRenderAb(cmd::Registry& registry) {
    Command<AbArgs, json::Value> c("branch.render-ab", Kind::Action);
    c.summary = "Render two branch heads over the same range and compare them.";
    c.tags = {"branch", "render"};
    c.args = schema::object<AbArgs>("render_ab_args")
                 .field("a", &AbArgs::a)
                 .field("b", &AbArgs::b)
                 .field("start_beat", &AbArgs::startBeat, schema::number().min(0))
                 .field("end_beat", &AbArgs::endBeat, schema::number().exclusiveMin(0))
                 .field("tail_s", &AbArgs::tailS, schema::number().range(0, 600))
                 .build();
    c.examples = {{"Compare main with itself", j(R"({"a":"main","b":"main","end_beat":1})"),
                   j(R"({"a":"<any>","b":"<any>","comparison":"<any>"})"), "song"}};
    c.run = renderAb;
    registry.add(std::move(c));
}
}  // namespace

// The codes these commands answer, those the resolvers pass through included,
// so a client can word every refusal by walking the registry. Schema codes of a
// malformed argument are every command's and are not listed.
std::vector<cmd::ErrorSpec> renderErrors(std::string_view which) {
    const bool dry = which == "render.dry-run";
    std::vector<cmd::ErrorSpec> out = {
        {"render.args", "an argument does not apply", "drop it"},
        {"render.empty", "the render would write nothing", "add items or a range"},
        {"render.source", "branch and version are both given", "give one of them"},
        {"history.version", "no such version", "history.list"},
        {"branch.unknown", "no such branch", "branch.list"},
        {"engine.range", "the range is empty or out of bounds", "fix the range"},
        {"engine.block_size", "the block size is out of range", "1 .. 8192"},
        {"engine.fx_failed", "a plug-in could not be loaded", "fx.restart it"},
        {"engine.bridge_failed", "a bridged plug-in failed", "fx.restart it"},
        {"engine.process_error", "a plug-in failed", "fx.restart it"},
        {"engine.media_missing", "an audio file is missing", "restore the file"},
        {"engine.media_changed", "an item's audio file changed", "restore the file"},
        {"engine.media_too_long", "audio plays too slowly to prepare",
         "use a playrate closer to 1"},
        {"engine.blob_missing", "a plug-in state blob is missing", "re-save"},
        {"engine.patch_unpatchable", "a rack patch cannot be compiled", "fix the patch"},
        {"engine.stretch", "a source cannot be stretched", "see the message"},
        {"media.cache", "converted audio cannot be written", "free some disk space"},
        {"media.memory", "no memory for the audio being rendered", "close other programs"},
        {"warp.peers", "a warp peer is missing", "detach the bundle"},
        {"warp.budget", "a warp bundle has too many channels", "warp fewer items together"},
        {"warp.rate", "a warp segment's rate is out of range", "rates 0.01 .. 100"},
        {"json.parse.*", "the render default is not JSON", "fix or delete it"},
        {"plugin.unknown", "a plug-in is not available", "plugin.list"},
        {"file.open", "a file cannot be opened", "check the path"},
        {"file.read", "a file cannot be read", "check it exists and is readable"},
        {"file.too_large", "a file is too large to read", "use a smaller file"},
        {"file.write", "a file cannot be written", "check the disk"},
        {"file.sync", "a written file cannot be synced", "check the disk"},
        {"file.sync_directory", "a folder cannot be synced", "check the disk"},
        {"file.sync_published", "written but not synced", "check the disk"},
        {"audio.open", "an audio file cannot be opened", "check the path"},
        {"audio.read", "an audio file cannot be read", "check the file"},
        {"audio.decode", "an audio file cannot be decoded", "check the file"},
        {"audio.format", "a format or depth is unsupported", "change outputs"},
        {"audio.write", "an audio file cannot be written", "check the disk"},
        {"audio.encode", "an encoder or tag writer failed", "change outputs"},
        {"audio.cancelled", "an encoder was cancelled", "render again"},
        {"render.pattern", "the name pattern does not parse", "fix the token named"},
        {"render.path", "a destination is outside renders or unwritable", "change pattern"},
        {"render.exists", "a destination exists", "if_exists overwrite, number or skip"},
        {"render.secondary", "secondary is neither {format, bit_depth} nor \"none\"",
         "e.g. {\"format\": \"flac\", \"bit_depth\": 16}"},
        {"render.format", "an output format is unknown", "render.settings"},
        {"render.normalize", "normalization cannot apply as set",
         "fix normalize as the path names"},
        {"render.masters", "masters names a non-master", "track.list"},
        {"render.budget", "the render lasts longer than 99 hours at 48 kHz",
         "render a shorter range"},
        {"render.loop", "a loop it cannot follow", "drop the loop"},
        {"track.unknown", "a named track is not in the version", "track.list"},
        {"track.strip_type", "the mix output is not a master", "name a master"},
        {"engine.too_long", "too long, or so at the playrate", "render a shorter range"},
        {"engine.tail", "tail_s is out of range", "0 .. 600 s"},
    };
    if (which == "render.regions" || dry)
        out.push_back({"region.unknown", "no such region", "region.list"});
    if (!dry) {
        out.push_back(
            {"render.stale_target", "the project changed while it rendered", "render again"});
        out.push_back(
            {"engine.start_failed", "a plug-in refused to start processing", "fx.restart it"});
        out.push_back({"analysis.samples", "the render holds samples that are no numbers",
                       "bypass or replace the plug-in that makes them"});
        out.push_back({"render.space", "the disk has no room for the render",
                       "free some disk space, or render a shorter range"});
        out.push_back({"job.cancelled", "the render job was cancelled", "render again"});
    }
    if (which == "render.regions") return out;
    const std::vector<cmd::ErrorSpec> performance = {
        {"launch.capture", "\"captured\" with no capture to play",
         "launch.capture {on: true}, play, then render"},
        {"render.performance.sample_rate", "the performance is at another rate",
         "launch.commit it and render the timeline"},
        {"render.performance.launches", "launches out of order or past frames",
         "give the launches in frame order, each within frames"},
        {"render.performance.too_many", "more than 100,000 launches",
         "launch.commit it and render the timeline"},
        {"render.performance.no_clip", "a clip launch names no clip",
         "give the launch's clip, or action arrangement or stop"},
        {"render.performance.clip_track", "a clip on another track", "give the clip's own track"},
        {"clip.unknown", "a launch's clip is not in the version", "render a version that has it"},
        {"track.frozen", "a launch's track is frozen", "track.unfreeze it"},
        {"render.not_as_heard", "as_heard: true for one not as heard",
         "act on the first reason, or leave as_heard out"},
    };
    out.insert(out.end(), performance.begin(), performance.end());
    return out;
}

void registerRenderCommands(cmd::Registry& registry) {
    for (const char* name : {"render.mix", "render.stems", "render.regions", "render.dry-run"})
        addRender(registry, name);
    addRenderAb(registry);
    registerRenderAuditionCommand(registry);
    registerRenderQueueCommands(registry);
    registerRenderSettingsCommands(registry);
}
}  // namespace supple::engine
