// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_run.h"

#include <cmath>

#include "render/analysis_commands.h"
#include "render/render_metadata.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/time/timeline.h"

namespace supple::engine {
namespace fs = std::filesystem;

std::optional<json::Value> RenderWritten::result() const {
    if (!files.size() && !unfinished.size()) return std::nullopt;
    auto out = json::Value::object({{"files", files}});
    if (unfinished.size()) out["unfinished_task_files"] = unfinished;
    return out;
}

Result<RenderedAudio> renderTask(const RenderRun& run, const RenderPlan& p, const RenderTask& task,
                                 std::size_t index, std::size_t count) {
    OfflineSettings settings = task.settings;
    run.job.follow(settings, "Rendering");
    settings.progressBase = static_cast<double>(index) / static_cast<double>(count);
    settings.progressScale = 0.8 / static_cast<double>(count);
    auto offline = run.host ? run.host->render(task.session, settings)
                            : run.app.renderSession(task.session, settings);
    if (!offline) return std::move(offline).error();
    RenderedAudio r{std::move(offline->audio), offline->outputLatency, std::move(offline->warnings),
                    std::move(offline->meters)};
    if (*p.settings.seamlessLoop) {
        const auto tail = time::samplesAt(task.settings.tailSeconds, r.audio.sampleRate);
        const auto frames = static_cast<std::int64_t>(r.audio.frames());
        if (frames > tail) foldSeamlessLoop(r.audio, static_cast<std::size_t>(frames - tail));
    }
    const double rate = static_cast<double>(*p.settings.sampleRate);
    if (rate != r.audio.sampleRate) {
        auto converted = audio::resample(r.audio, rate);
        if (!converted) return std::move(converted).error();
        r.audio = std::move(*converted);
    }
    if (task.channels == 1) foldMono(r.audio);
    return r;
}

Status writeRenderFile(const fs::path& path, std::span<const std::uint8_t> bytes) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
        return Error("render.path", "cannot create " + path.parent_path().string(), "/pattern",
                     "check that the renders folder is writable");
    return writeFileAtomic(path, bytes);
}

namespace {

Error cancelledError() {
    return Error("job.cancelled", "render cancelled", {},
                 "submit a new render job if its output is still wanted; the cancelled job "
                 "cannot resume");
}

double samplePeakDb(const audio::AudioData& data) {
    float peak = 0;
    for (const auto& channel : data.channels)
        for (float sample : channel) peak = std::max(peak, std::fabs(sample));
    return peak > 0 ? 20.0 * std::log10(static_cast<double>(peak)) : -1000.0;
}

Result<double> gainFor(const audio::AudioData& data, const rs::Normalize& normalize) {
    auto measured = measureLevel(data, normalize.mode);
    if (!measured) return std::move(measured).error();
    return normalizationGain(*measured, *normalize.target, *normalize.onlyReduce);
}

// One plan's tasks.
class PlanRunner {
  public:
    PlanRunner(RenderRun& owner, const RenderPlan& plan)
        : run(owner), p(plan), e(plan.settings), skipped(plan.skipped) {
        const auto mode = e.normalize->mode;
        if (mode == rs::NormalizeMode::LufsI || mode == rs::NormalizeMode::LufsS ||
            mode == rs::NormalizeMode::LufsM)
            checks.loudnessMode = mode;
        checks.target = *e.normalize->target;
        checks.onlyReduce = *e.normalize->onlyReduce;
        checks.ceiling = e.limitTruePeakDb;
    }

    Result<json::Value> all() {
        const std::size_t before = p.masterGain ? 1 : 0, count = p.tasks.size() + before;
        if (p.masterGain) {
            auto master = renderTask(run, p, *p.masterGain, 0, count);
            if (!master) return std::move(master).error();
            auto gain = gainFor(master->audio, *e.normalize);
            if (!gain) return std::move(gain).error();
            sharedGain = *gain;
        }
        for (std::size_t i = 0; i < p.tasks.size(); ++i) {
            if (run.job.cancelled()) return cancelledError();
            const RenderTask& task = p.tasks[i];
            auto rendered = renderTask(run, p, task, i + before, count);
            if (!rendered) return std::move(rendered).error();
            SUPPLE_TRY(finish(task, *rendered));
            run.job.progress(static_cast<double>(i + 1) / static_cast<double>(p.tasks.size()),
                             "rendered " + task.label);
        }
        auto result = json::Value::object({{"files", std::move(files)}});
        if (skipped.size()) result["skipped"] = std::move(skipped);
        return result;
    }

  private:
    Status finish(const RenderTask& task, RenderedAudio& rendered) {
        audio::AudioData& data = rendered.audio;
        if (p.operation == rs::Source::Stems && *e.stems->skipSilent &&
            samplePeakDb(data) < -90.0) {
            json::Value skip = json::Value::object();
            if (task.track) skip["track"] = task.track->str();
            skip["path"] = task.outputs.front().path.string();
            skip["reason"] = "silent";
            skipped.push_back(std::move(skip));
            return {};
        }
        SUPPLE_TRY(normalize(data));
        if (e.limitTruePeakDb) SUPPLE_TRY(limitTruePeak(data, *e.limitTruePeakDb));
        const std::size_t trimmed =
            trimSilence(data, *e.trim->start, *e.trim->end, *e.trim->thresholdDb);
        if (run.job.cancelled()) return cancelledError();
        const double startSeconds = task.settings.startSeconds + static_cast<double>(trimmed) /
                                                                     data.sampleRate *
                                                                     task.playrate();
        json::Value outputs = json::Value::array();
        for (const RenderFile& file : task.outputs) {
            auto written = write(task, file, data, startSeconds);
            if (!written) return std::move(written).error();
            outputs.push_back(std::move(*written));
        }
        json::Value entry = describe(task, rendered, startSeconds, std::move(outputs));
        if (p.operation == rs::Source::Mix) run.meters = std::move(rendered.meters);
        run.written.files.push_back(entry);
        run.written.unfinished = json::Value::array();
        files.push_back(std::move(entry));
        return {};
    }

    Status normalize(audio::AudioData& data) const {
        if (e.normalize->mode == rs::NormalizeMode::None) return {};
        for (const auto& channel : data.channels)
            for (float sample : channel)
                if (!std::isfinite(sample))
                    return Error("render.normalize", "source audio contains non-finite samples",
                                 "/normalize",
                                 "bypass or replace the FX producing non-finite audio before "
                                 "normalizing");
        auto gain = sharedGain ? Result<double>(*sharedGain) : gainFor(data, *e.normalize);
        if (!gain) return std::move(gain).error();
        return applyGain(data, *gain);
    }

    // Encodes and writes one output, then measures the bytes it wrote where a
    // target, a ceiling or a report asks for it.
    Result<json::Value> write(const RenderTask& task, const RenderFile& file,
                              const audio::AudioData& data, double startSeconds) {
        const audio::AudioData* source = &data;
        audio::AudioData converted;
        if (static_cast<double>(file.encoding.sampleRate) != data.sampleRate) {
            auto resampled = audio::resample(data, file.encoding.sampleRate);
            if (!resampled) return std::move(resampled).error();
            converted = std::move(*resampled);
            source = &converted;
        }
        auto metadata = renderFileMetadata(p, task, file.encoding, *source, startSeconds);
        if (!metadata) return std::move(metadata).error();
        auto bytes = encodeRender(*source, file.encoding, *metadata);
        if (!bytes) return std::move(bytes).error();
        SUPPLE_TRY(writeRenderFile(file.path, *bytes));
        run.written.unfinished.push_back(file.path.string());
        json::Value out = outputJson(file);
        const bool checked = checks.loudnessMode || checks.ceiling;
        if (!checked && !*e.report) return out;
        auto decoded = decodeRender(*bytes, file.encoding.format);
        if (!decoded) return std::move(decoded).error();
        auto measured = measureRender(*decoded);
        if (!measured) return std::move(measured).error();
        const json::Value result = renderChecks(*measured, checks);
        if (checked) out["checks"] = result;
        if (*e.report) {
            fs::path report = file.path;
            report += ".loudness.txt";
            SUPPLE_TRY(writeFileAtomic(report, loudnessReport(file.path.filename().string(),
                                                              file.encoding, *measured, result)));
            run.written.unfinished.push_back(report.string());
            out["report"] = report.string();
        }
        return out;
    }

    json::Value describe(const RenderTask& task, const RenderedAudio& rendered, double startSeconds,
                         json::Value outputs) const {
        const audio::AudioData& data = rendered.audio;
        json::Value entry = json::Value::object();
        entry["path"] = task.outputs.front().path.string();
        if (task.outputs.size() > 1) entry["secondary_path"] = task.outputs[1].path.string();
        entry["outputs"] = std::move(outputs);
        entry["branch"] = p.branch;
        entry["version"] = static_cast<std::int64_t>(p.version);
        entry["render"] = run.app.renders().remember(task.outputs.front().path);
        entry["start_beat"] = task.session.timeMap->beatAt(startSeconds);
        entry["seconds"] = data.seconds();
        addTimeMap(entry, task.session, startSeconds, data.seconds(), 0,
                   task.settings.applyMasterPlayrate);
        entry["output_latency"] = static_cast<std::int64_t>(rendered.outputLatency);
        if (p.operation == rs::Source::Mix) entry["peak_dbfs"] = samplePeakDb(data);
        if (!rendered.warnings.empty()) {
            json::Value warnings = json::Value::array();
            for (const auto& warning : rendered.warnings) warnings.push_back(warning);
            entry["warnings"] = std::move(warnings);
        }
        if (p.operation != rs::Source::Mix || p.analyze) {
            auto report =
                analyzeAudio(data, p.analyze == RenderAnalyze::Full ? analysis::Detail::Full
                                                                    : analysis::Detail::Summary);
            if (report) entry["analysis"] = std::move(*report);
        }
        return entry;
    }

    RenderRun& run;
    const RenderPlan& p;
    const rs::Settings& e;
    RenderCheckSpec checks;
    std::optional<double> sharedGain;
    json::Value files = json::Value::array();
    json::Value skipped;
};

// The rendered files as items on a new track each, at their start: one undo
// step, posted to the model thread right after the render.
void postAddToProject(EngineApp& app, RenderTarget target, cmd::Dispatcher& dispatcher,
                      const cmd::Origin& origin, const json::Value& result) {
    std::vector<std::pair<std::string, double>> add;  // path, start beat
    for (const json::Value& file : result.find("files")->asArray())
        add.emplace_back(file.find("path")->asString(), file.find("start_beat")->asDouble());
    if (add.empty()) return;
    dispatcher.post(
        "render.add_to_project",
        [&app, target = std::move(target), &dispatcher, origin, add]() -> Status {
            SUPPLE_TRY(checkRenderTarget(app, target));
            auto done =
                dispatcher.transact("Add renders to project", origin, [&]() -> Result<json::Value> {
                    for (const auto& [path, start] : add) {
                        auto track =
                            json::Value::object({{"name", fs::path(path).stem().string()}});
                        auto t = dispatcher.execute({"track.add", std::move(track), origin});
                        if (!t) return t;
                        auto item = json::Value::object(
                            {{"track", (*t)["track"]}, {"position", start}, {"audio_file", path}});
                        if (auto i = dispatcher.execute({"item.add", std::move(item), origin}); !i)
                            return i;
                    }
                    return json::Value::object();
                });
            if (!done) return std::move(done).error();
            return {};
        },
        cmd::Dispatcher::PostKind::Edit);
}

// What a finished plan leaves in the app (model thread).
void keep(EngineApp& app, cmd::Dispatcher& dispatcher, const cmd::Origin& origin,
          const RenderTarget& target, const RenderPlan& plan, const json::Value& result,
          std::map<std::string, json::Value> meters) {
    if (plan.operation == rs::Source::Mix) app.renders().setMeters(std::move(meters));
    if (*plan.settings.addToProject) postAddToProject(app, target, dispatcher, origin, result);
}
}  // namespace

Result<json::Value> runRender(RenderRun& run, const RenderPlan& plan) {
    return PlanRunner(run, plan).all();
}

Result<json::Value> renderNow(cmd::Context& ctx, const RenderPlan& plan) {
    auto& app = ctx.service<EngineApp>();
    RenderRun run{app};
    const auto target = renderTarget(app);
    auto result = runRender(run, plan);
    if (result)
        keep(app, ctx.service<cmd::Dispatcher>(), ctx.origin(), target, plan, *result,
             std::move(run.meters));
    return result;
}

Result<std::string> startRenderJob(cmd::Context& ctx, RenderJob job) {
    auto& app = ctx.service<EngineApp>();
    auto& dispatcher = ctx.service<cmd::Dispatcher>();
    auto& jobs = ctx.service<cmd::JobManager>();
    auto host = RenderHost::of(app);
    if (!host) return std::move(host).error();
    const std::string id = jobs.create();
    struct Work {
        RenderJob job;
        RenderHost host;
        std::vector<json::Value> results;
        std::vector<std::map<std::string, json::Value>> meters;
    };
    auto work = std::make_shared<Work>(Work{std::move(job), std::move(*host), {}, {}});
    app.startJob([&app, &jobs, &dispatcher, id, work, origin = ctx.origin(),
                  target = renderTarget(app)](StopToken stop) {
        const auto finished = [&](std::size_t count) {
            if (!work->job.finished) return;
            dispatcher.post("render.finished", [&app, target, work, count]() -> Status {
                SUPPLE_TRY(checkRenderTarget(app, target));
                work->job.finished(count);
                return {};
            });
        };
        RenderRun run{app, std::move(work->host), JobRun(jobs, id, stop)};
        for (const RenderPlan& plan : work->job.plans) {
            auto result =
                run.job.cancelled() ? Result<json::Value>(cancelledError()) : runRender(run, plan);
            if (!result) {  // the job keeps the files it wrote
                if (!jobs.cancelled(id))
                    (void)jobs.fail(id, std::move(result).error(), run.written.result());
                else if (auto partial = run.written.result())
                    (void)jobs.cancel(id, std::move(*partial));
                finished(work->results.size());
                return;
            }
            work->results.push_back(std::move(*result));
            work->meters.push_back(std::move(run.meters));
        }
        completeRenderJob(app, dispatcher, jobs, id, target, work->job.result(work->results),
                          [&app, &dispatcher, work, origin, target] {
                              for (std::size_t i = 0; i < work->results.size(); ++i)
                                  keep(app, dispatcher, origin, target, work->job.plans[i],
                                       work->results[i], std::move(work->meters[i]));
                              if (work->job.finished) work->job.finished(work->results.size());
                          });
    });
    return id;
}

void completeRenderJob(EngineApp& app, cmd::Dispatcher& dispatcher, cmd::JobManager& jobs,
                       std::string id, RenderTarget target, json::Value result,
                       std::function<void()> publish) {
    dispatcher.post("render.complete",
                    [&app, &jobs, id = std::move(id), target = std::move(target),
                     result = std::move(result), publish = std::move(publish)]() mutable -> Status {
                        if (auto valid = checkRenderTarget(app, target); !valid) {
                            result["status"] = valid.error().code;
                            result["error"] =
                                json::Value::object({{"code", valid.error().code},
                                                     {"message", valid.error().message},
                                                     {"path", valid.error().path},
                                                     {"hint", valid.error().hint}});
                            app.emit("render.stale_target", result);
                            // Project replacement may already have cancelled the job.
                            if (jobs.cancelled(id)) return jobs.cancel(id, std::move(result));
                            return jobs.complete(id, std::move(result));
                        }
                        if (jobs.cancelled(id)) return {};
                        return jobs.completeWith(id, std::move(result), publish);
                    });
}

}  // namespace supple::engine
