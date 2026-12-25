// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// render.audition: a short listening render for an agent. A bar or
// beat range of the mix, optionally with a temporary solo, as a preview by
// default, and optionally after a "before" (another version, branch or render)
// with silence between them. Never an edit: the solo lives in the render's copy
// of the session.
#include <algorithm>
#include <array>
#include <cmath>
#include <set>

#include "commands/command_helpers.h"
#include "render/analysis_commands.h"
#include "render/render_commands.h"
#include "render/render_metadata.h"
#include "render/render_plan.h"
#include "render/render_run.h"
#include "supple/audio/audio_store.h"
#include "supple/cmd/inline_audio.h"
#include "supple/engine/media_cache.h"

namespace supple::engine {
namespace {

struct AuditionBefore {
    std::optional<std::string> branch, render;
    std::optional<std::int64_t> version;
};
enum class AuditionAnalyze { None, Summary, Full };
struct AuditionArgs {
    std::optional<std::int64_t> startBar, bars;
    std::optional<double> startBeat, endBeat;
    std::optional<std::vector<std::string>> solo;
    std::optional<std::string> branch;
    std::optional<std::int64_t> version;
    std::optional<AuditionBefore> before;
    double gapS = 0.5;
    double tailS = 0;
    bool preview = true;
    bool includeAudio = true;
    AuditionAnalyze analyze = AuditionAnalyze::None;
};

schema::Schema<AuditionArgs> auditionArgsSchema() {
    auto before = schema::object<AuditionBefore>("audition_before")
                      .field("version", &AuditionBefore::version, schema::integer().min(0))
                      .field("branch", &AuditionBefore::branch)
                      .field("render", &AuditionBefore::render,
                             schema::string().pattern("^rd_[0-9]+$", "render id"))
                      .build();
    return schema::object<AuditionArgs>("render_audition_args")
        .field("start_bar", &AuditionArgs::startBar,
               schema::integer().range(1, 100000).doc("1-based"))
        .field("bars", &AuditionArgs::bars, schema::integer().range(1, 1000))
        .field("start_beat", &AuditionArgs::startBeat, schema::number().min(0).doc("Or beats"))
        .field("end_beat", &AuditionArgs::endBeat, schema::number().exclusiveMin(0))
        .field("solo", &AuditionArgs::solo,
               schema::arrayOf(schema::string().pattern("^tr_[0-9]+$", "track id"))
                   .maxItems(64)
                   .doc("This render only"))
        .field("branch", &AuditionArgs::branch)
        .field("version", &AuditionArgs::version, schema::integer().min(0))
        .field("before", &AuditionArgs::before, before.doc("A/B: one of version, branch, render"))
        .field("gap_s", &AuditionArgs::gapS, schema::number().range(0, 5))
        .defaultValue(0.5)
        .omitIfDefault()
        .field("tail_s", &AuditionArgs::tailS, schema::number().range(0, 10))
        .defaultValue(0.0)
        .omitIfDefault()
        .field("preview", &AuditionArgs::preview, schema::boolean().doc("false: float WAV"))
        .defaultValue(true)
        .omitIfDefault()
        .field("include_audio", &AuditionArgs::includeAudio)
        .defaultValue(true)
        .omitIfDefault()
        .field("analyze", &AuditionArgs::analyze,
               schema::enumeration<AuditionAnalyze>({{AuditionAnalyze::None, "none"},
                                                     {AuditionAnalyze::Summary, "summary"},
                                                     {AuditionAnalyze::Full, "full"}}))
        .defaultValue(AuditionAnalyze::None)
        .omitIfDefault()
        .build();
}

// The temporary solo: exactly `ids` soloed in this copy, every other solo
// (VCA solos too) off. `strict`: an id the session lacks is an error, else
// it is listed in `missing`.
Status applySolo(model::Session& s, const std::vector<std::string>& ids, bool strict,
                 std::vector<std::string>& missing) {
    std::set<model::Id> wanted;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const std::string path = "/solo/" + std::to_string(i);
        auto id = existing<model::Track>(s, ids[i], path);
        if (!id) {
            if (strict) return std::move(id).error();
            missing.push_back(ids[i]);
            continue;
        }
        if (s.tracks.find(*id)->type == model::StripType::Master)
            return renderArgsError("a master cannot be soloed", path,
                                   "solo the channels or busses to hear");
        wanted.insert(*id);
    }
    model::IdMap<model::Track>::Builder tracks(s.tracks);
    for (const auto& entry : s.tracks) {
        const auto want = wanted.contains(entry.id) ? model::Solo::On : model::Solo::Off;
        if (entry.value->solo == want) continue;
        auto changed = std::make_shared<model::Track>(*entry.value);
        changed->solo = want;
        tracks.put(entry.id, entry.rev, std::move(changed));
    }
    s.tracks = tracks.build();
    model::IdMap<model::TrackGroup>::Builder groups(s.groups);
    for (const auto& entry : s.groups) {
        if (!entry.value->vca || !entry.value->vca->solo) continue;
        auto changed = std::make_shared<model::TrackGroup>(*entry.value);
        changed->vca->solo = false;
        groups.put(entry.id, entry.rev, std::move(changed));
    }
    s.groups = groups.build();
    return okStatus();
}

// One side of an audition, rendered to float audio at the chain rate.
struct AuditionSide {
    RenderSound sound;
    std::optional<model::Session> session;  // absent for a render file
    double startSeconds = 0;
    double startBeat = 0, endBeat = 0;
    std::vector<std::string> warnings;
    RenderFile file;  // the planned destination (the audition's own side)
};

// The range in the session's own meter and tempo: A and B are the same bars even
// when the map changed between them.
Result<std::pair<double, double>> auditionRange(const AuditionArgs& a, const model::Session& s) {
    const auto& map = *s.timeMap;
    double first = a.startBeat.value_or(0), last = a.endBeat.value_or(model::lastItemBeat(s));
    if (!a.startBeat && !a.endBeat) {
        const int startBar = static_cast<int>(a.startBar.value_or(1));
        first = map.beatOfBar(startBar);
        if (a.bars) last = map.beatOfBar(startBar + static_cast<int>(*a.bars));
    }
    if (!(last > first))
        return Error("render.empty", "the audition range is empty",
                     a.endBeat ? "/end_beat"
                     : a.bars  ? "/bars"
                               : "/start_bar",
                     "start before the end of the project, or give bars or end_beat");
    return std::pair(first, last);
}

// The mix as heard: no delivery processing, the main master only.
rs::Settings asHeard(rs::Settings e, const AuditionArgs& a) {
    e.bounds = rs::Bounds::Custom;
    e.tailS = a.tailS;
    e.pluginQuality = rs::PluginQuality::AsPlayed;
    e.masters.reset();
    e.channels = 2;
    e.normalize->mode = rs::NormalizeMode::None;
    e.limitTruePeakDb.reset();
    e.trim->start = false;
    e.trim->end = false;
    e.seamlessLoop = false;
    e.ifExists = rs::IfExists::Overwrite;
    e.metadata.reset();
    e.report = false;
    e.addToProject = false;
    if (!a.preview) {
        e.outputs = std::vector<rs::Output>{rs::Output{}};
        e.outputs->front().bitDepth = 32;
    }
    return e;
}

// A side to render, worked out before any of it is.
struct SidePlan {
    std::pair<double, double> range;  // beats
    RenderPlan plan;
};

Result<SidePlan> planSide(EngineApp& app, const AuditionArgs& a, std::optional<std::string> branch,
                          std::optional<std::int64_t> version, bool strictSolo,
                          const std::string& name, std::vector<std::string>& missingSolo) {
    RenderArgs args;
    args.sel.branch = std::move(branch);
    args.sel.version = version;
    args.sel.name = name;
    args.sel.preview = a.preview;
    auto input = renderInput(app, "render.mix", args);
    if (!input) return std::move(input).error();
    if (a.solo) SUPPLE_TRY(applySolo(input->session, *a.solo, strictSolo, missingSolo));
    auto range = auditionRange(a, input->session);
    if (!range) return std::move(range).error();
    input->settings = asHeard(std::move(input->settings), a);
    input->settings.startBeat = range->first;
    input->settings.endBeat = range->second;
    auto planned = planRender(app, *input);
    if (!planned) return std::move(planned).error();
    return SidePlan{*range, std::move(*planned)};
}

// The `index`th of `count` sides.
Result<AuditionSide> renderSide(const RenderRun& run, SidePlan side, std::size_t index,
                                std::size_t count) {
    RenderTask& task = side.plan.tasks.at(0);
    auto rendered = renderTask(run, side.plan, task, index, count);
    if (!rendered) return std::move(rendered).error();
    AuditionSide out;
    out.sound = std::move(rendered->sound);
    out.startSeconds = task.settings.startSeconds;
    out.startBeat = side.range.first;
    out.endBeat = side.range.second;
    out.warnings = std::move(rendered->warnings);
    out.file = std::move(task.outputs.front());
    out.session = std::move(task.session);
    return out;
}

// A render's file as side A: resampled to the chain rate, on two channels.
Result<AuditionSide> renderFileSide(const fs::path& path, const std::string& id, double rate,
                                    const JobRun& job) {
    auto file = openSound(path, job);
    if (!file) return std::move(file).error().at("/before/render");
    FrameSource& from = **file;
    if (!from.channels() || !from.frames())
        return Error("render.empty", "render " + id + " holds no audio", "/before/render",
                     "render the before side again");
    AuditionSide side;
    FrameSink& to = side.sound.sink();
    SUPPLE_TRY(to.begin(from.sampleRate(), 2, from.frames()));
    SUPPLE_TRY(forEachRun(from, [&](float* const* in, std::size_t count) {
        const std::array<const float*, 2> both{in[0], in[from.channels() > 1 ? 1 : 0]};
        return to.write(both.data(), count);
    }));
    if (auto converted = side.sound.resample(rate); !converted)
        return std::move(converted).error().at("/before/render");
    return side;
}

// Side A as `before` names it: what to render, or a render's file.
struct BeforePlan {
    json::Value source = json::Value::object();
    std::optional<SidePlan> side;
    fs::path file;
};
Result<BeforePlan> planBefore(EngineApp& app, const AuditionArgs& a, const std::string& name,
                              std::vector<std::string>& missingSolo) {
    const AuditionBefore& from = *a.before;
    BeforePlan out;
    if (from.version) out.source["version"] = *from.version;
    if (from.branch) out.source["branch"] = *from.branch;
    if (from.render) {
        out.source["render"] = *from.render;
        auto path = app.renderPath(*from.render);
        if (!path) return std::move(path).error().at("/before/render");
        out.file = std::move(*path);
        return out;
    }
    auto side = planSide(app, a, from.branch, from.version, false, name, missingSolo);
    if (!side) {
        auto error = std::move(side).error();
        if (error.path == "/version" || error.path == "/branch")
            error.path = "/before" + error.path;
        return error;
    }
    out.side = std::move(*side);
    return out;
}

struct Before {
    AuditionSide side;
    json::Value source;
};
Result<Before> renderBefore(const RenderRun& run, BeforePlan plan, double rate) {
    Before out;
    out.source = std::move(plan.source);
    if (!plan.side) {
        const auto id = out.source.find("render")->asString();
        auto side = renderFileSide(plan.file, id, rate, run.job);
        if (!side) return std::move(side).error();
        out.side = std::move(*side);
        return out;
    }
    auto side = renderSide(run, std::move(*plan.side), 1, 2);
    if (!side) return std::move(side).error();
    out.side = std::move(*side);
    SUPPLE_TRY(out.side.sound.resample(rate));
    return out;
}

// A, silence, then B, all on two channels.
Result<RenderSound> stitch(FrameSource& a, std::int64_t gap, FrameSource& b) {
    RenderSound out;
    FrameSink& to = out.sink();
    SUPPLE_TRY(to.begin(b.sampleRate(), 2, a.frames() + gap + b.frames()));
    const auto put = [&](float* const* in, std::size_t count) { return to.write(in, count); };
    SUPPLE_TRY(forEachRun(a, put));
    for (FrameBlock silence(2); gap > 0;) {
        const auto count = std::min(gap, static_cast<std::int64_t>(silence.frames()));
        SUPPLE_TRY(to.write(silence.data(), static_cast<std::size_t>(count)));
        gap -= count;
    }
    SUPPLE_TRY(forEachRun(b, put));
    return out;
}

json::Value auditionAnalysis(FrameSource& sound, AuditionAnalyze detail) {
    auto report = analyzeAudio(sound, detail == AuditionAnalyze::Full ? analysis::Detail::Full
                                                                      : analysis::Detail::Summary);
    return report ? std::move(*report) : json::Value();
}

json::Value span(double from, double to) {
    json::Value v = json::Value::array();
    v.push_back(round4(from));
    v.push_back(round4(to));
    return v;
}

// Where the two sides are in the file, what each holds, and how they differ.
void addComparison(json::Value& result, const AuditionArgs& a, Before& before, AuditionSide& b,
                   std::int64_t gap) {
    const double rate = b.sound.sampleRate();
    const double aEnd = static_cast<double>(before.side.sound.frames()) / rate;
    const double bStart = static_cast<double>(before.side.sound.frames() + gap) / rate;
    result["a_range_s"] = span(0, aEnd);
    result["silence_s"] = span(aEnd, bStart);
    result["b_range_s"] = span(bStart, bStart + b.sound.seconds());
    auto aSide = json::Value::object({{"source", before.source}, {"range_s", result["a_range_s"]}});
    auto bSide = json::Value::object(
        {{"source",
          json::Value::object({{"branch", result["branch"]}, {"version", result["version"]}})},
         {"range_s", result["b_range_s"]}});
    if (before.side.session)
        addTimeMap(aSide, *before.side.session, before.side.startSeconds, aEnd);
    addTimeMap(bSide, *b.session, b.startSeconds, b.sound.seconds(), bStart);
    if (a.analyze != AuditionAnalyze::None) {
        aSide["analysis"] = auditionAnalysis(before.side.sound, a.analyze);
        bSide["analysis"] = auditionAnalysis(b.sound, a.analyze);
        if (auto comparison = compareAudio(before.side.sound, b.sound))
            result["comparison"] = std::move(*comparison);
    }
    result["a"] = std::move(aSide);
    result["b"] = std::move(bSide);
}

json::Value rangeJson(const AuditionArgs& a, const AuditionSide& b) {
    json::Value range = json::Value::object();
    if (!a.startBeat && !a.endBeat) {
        range["start_bar"] = a.startBar.value_or(1);
        if (a.bars) range["bars"] = *a.bars;
    }
    range["start_beat"] = round4(b.startBeat);
    range["end_beat"] = round4(b.endBeat);
    return range;
}

Status checkAuditionArgs(const AuditionArgs& a) {
    if ((a.startBar || a.bars) && (a.startBeat || a.endBeat))
        return renderArgsError(
            "give bars (start_bar, bars) or beats (start_beat, end_beat), not both",
            a.startBeat ? "/start_beat" : "/end_beat", "count in bars, or in beats");
    if (a.before && a.before->version.has_value() + a.before->branch.has_value() +
                            a.before->render.has_value() !=
                        1)
        return renderArgsError("before names one of version, branch or render", "/before",
                               "e.g. {\"version\": 12}, {\"branch\": \"main\"} or "
                               "{\"render\": \"rd_3\"}");
    return {};
}

// What an audition needs of the app before a worker can make it.
struct Audition {
    AuditionArgs args;
    std::string id;      // its render's
    std::string branch;  // whose sound it is
    SidePlan heard;
    std::optional<BeforePlan> before;
    std::vector<std::string> missing;  // solo tracks the before side lacks
};

Result<json::Value> makeAudition(const RenderRun& run, Audition work, Context& ctx) {
    const AuditionArgs& a = work.args;
    auto b = renderSide(run, std::move(work.heard), 0, work.before ? 2 : 1);
    if (!b) return std::move(b).error();
    const double rate = b->sound.sampleRate();
    std::optional<Before> before;
    std::int64_t gap = 0;
    if (work.before) {
        auto side = renderBefore(run, std::move(*work.before), rate);
        if (!side) return std::move(side).error();
        before = std::move(*side);
        gap = std::llround(a.gapS * rate);
    }
    std::optional<RenderSound> stitched;
    if (before) {
        auto both = stitch(before->side.sound, gap, b->sound);
        if (!both) return std::move(both).error();
        stitched = std::move(*both);
    }
    RenderSound& heard = stitched ? *stitched : b->sound;
    const double seconds = heard.seconds();
    SUPPLE_TRY(heard.resample(b->file.encoding.sampleRate));
    // planRender checked it is inside renders.
    SUPPLE_TRY(writeRenderFile(b->file.path, heard, b->file.encoding, {}));
    run.app.renders().publish(work.id, b->file.path);

    auto result =
        json::Value::object({{"render", work.id},
                             {"path", b->file.path.string()},
                             {"format", std::string(rs::formatName(b->file.encoding.format))},
                             {"sample_rate", b->file.encoding.sampleRate},
                             {"seconds", round4(seconds)},
                             {"branch", work.branch},
                             {"version", static_cast<std::int64_t>(b->session->version)},
                             {"range", rangeJson(a, *b)}});
    if (a.solo) {
        json::Value solo = json::Value::array();
        for (const auto& track : *a.solo) solo.push_back(track);
        result["solo"] = std::move(solo);
    }
    std::vector<std::string> warnings = b->warnings;
    if (before) {
        addComparison(result, a, *before, *b, gap);
        warnings.insert(warnings.end(), before->side.warnings.begin(), before->side.warnings.end());
    } else {
        addTimeMap(result, *b->session, b->startSeconds, b->sound.seconds());
        if (a.analyze != AuditionAnalyze::None)
            result["analysis"] = auditionAnalysis(b->sound, a.analyze);
    }
    if (!warnings.empty()) {
        json::Value list = json::Value::array();
        for (const auto& warning : warnings) list.push_back(warning);
        result["render_warnings"] = std::move(list);
    }
    if (const auto& missing = work.missing; !missing.empty())
        ctx.warn("render.audition_solo",
                 "the before side has no track " + missing.front() +
                     (missing.size() > 1 ? " (and " + std::to_string(missing.size() - 1) + " more)"
                                         : std::string()) +
                     "; it plays without them",
                 "/solo");
    if (a.includeAudio) cmd::addInlineAudio(result, std::vector<fs::path>{b->file.path}, ctx);
    return result;
}

Result<json::Value> renderAudition(const AuditionArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    SUPPLE_TRY(checkAuditionArgs(a));
    // Named by its own render id, under renders/auditions.
    const std::string id = app.renders().reserve(), name = "auditions/" + id;
    std::vector<std::string> missing;
    auto heard = planSide(app, a, a.branch, a.version, true, name, missing);
    if (!heard) return std::move(heard).error();
    std::optional<BeforePlan> before;
    if (a.before) {
        auto planned = planBefore(app, a, name + "-a", missing);
        if (!planned) return std::move(planned).error();
        before = std::move(*planned);
    }
    auto host =
        RenderHost::of(app, rendersPlugins(heard->plan) ||
                                (before && before->side && rendersPlugins(before->side->plan)));
    if (!host) return std::move(host).error();
    Audition work{a,
                  id,
                  a.branch.value_or(app.versions().branch()),
                  std::move(*heard),
                  std::move(before),
                  std::move(missing)};
    return workedOut(ctx, schema::any(),
                     [&app, host = std::move(*host), work = std::move(work)](
                         const JobRun& job, Context& notes) mutable {
                         return makeAudition(RenderRun{app, std::move(host), job}, std::move(work),
                                             notes);
                     });
}
}  // namespace

void registerRenderAuditionCommand(cmd::Registry& registry) {
    Command<AuditionArgs, json::Value> c("render.audition", Kind::Action, cmd::Exposure::McpTool);
    c.summary = "Render bars to listen to, soloed or A/B; no edit, no undo step.";
    c.description =
        "Default: whole song, MP3, sent as MCP audio. before: A, gap_s silence, then B; "
        "a_range_s, silence_s, b_range_s locate them, a and b hold their bars and markers. "
        "Levels as heard (no normalize, limit, trim).";
    c.tags = {"render"};
    c.args = auditionArgsSchema();
    c.errors = {
        {"render.args", "an argument does not apply, or a master is soloed", "drop it"},
        {"render.empty", "the range is empty", "start before the song's end"},
        {"render.source", "branch and version are both given", "give one of them"},
        {"history.version", "no such version", "history.list"},
        {"branch.unknown", "no such branch", "branch.list"},
        {"track.unknown", "a solo track is not in the session", "track.list"},
        {"engine.unknown_render", "no such render for before", "a render id from this run"},
        {"engine.fx_failed", "a plug-in could not be loaded", "fx.restart it"},
        {"engine.media_missing", "an audio file is missing", "restore the file"},
        {"render.budget", "the range lasts longer than 99 hours at 48 kHz", "audition fewer bars"},
        {"render.space", "the disk has no room for the render", "audition fewer bars"},
        {"render.path", "the auditions folder is not writable", "check the renders folder"},
        {"audio.encode", "the encoder failed", "preview: false"},
        {"file.write", "the file cannot be written", "check the disk"},
    };
    c.examples = {{"The first bar", j(R"({"bars":1})"),
                   j(R"({"render":"rd_1","path":"<any>","format":"mp3","sample_rate":48000,
                 "seconds":"<any>","branch":"main","version":"<any>","range":"<any>",
                 "bars":"<any>","markers":"<any>","inline_audio":"<any>"})"),
                   "song"}};
    c.run = renderAudition;
    registry.add(std::move(c));
}
}  // namespace supple::engine
