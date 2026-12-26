// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_run.h"

#include <algorithm>
#include <chrono>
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

namespace {

Error cancelledError() {
    return Error("job.cancelled", "render cancelled", {},
                 "submit a new render job if its output is still wanted; the cancelled job "
                 "cannot resume");
}

// About how often the steps after the offline pass read a task's sound.
double passesOver(const RenderPlan& p, const RenderTask& task) {
    const rs::Settings& e = p.settings;
    double passes = 1 + 2.0 * static_cast<double>(task.outputs.size());
    if (e.normalize->mode != rs::NormalizeMode::None) passes += 2;
    if (e.limitTruePeakDb) passes += 3;
    if (p.operation != rs::Source::Mix || p.analyze) passes += 7;
    return passes;
}

// Stops a sound's readers with the job, and tells it how far they are: from
// `base` over `scale` as `passes` readings of the whole pass by.
RenderSound::Watch watchOf(const JobRun& job, double base, double scale, double frames) {
    return [job, base, scale, frames, read = 0.0,
            told = std::chrono::steady_clock::now()](std::size_t count) mutable -> Status {
        if (job.cancelled()) return cancelledError();
        read += static_cast<double>(count);
        const auto now = std::chrono::steady_clock::now();
        if (now - told < std::chrono::milliseconds(500)) return {};
        told = now;
        job.progress(base + scale * std::min(1.0, read / frames), "Finishing");
        return {};
    };
}

double samplePeakDb(double peak) { return peak > 0 ? 20.0 * std::log10(peak) : -1000.0; }

}  // namespace

bool rendersPlugins(const RenderPlan& plan) {
    return std::ranges::any_of(plan.tasks, [](const auto& t) { return !t.session.fx.empty(); });
}

Result<RenderedAudio> renderTask(const RenderRun& run, const RenderPlan& p, const RenderTask& task,
                                 std::size_t index, std::size_t count) {
    OfflineSettings settings = task.settings;
    run.job.follow(settings, "Rendering");
    const double share = 1.0 / static_cast<double>(count);
    settings.progressBase = static_cast<double>(index) * share;
    settings.progressScale = 0.8 * share;
    const double rate = static_cast<double>(*p.settings.sampleRate);
    RenderedAudio r{
        RenderSound(watchOf(run.job, settings.progressBase + settings.progressScale, 0.2 * share,
                            passesOver(p, task) *
                                ((settings.endSeconds - settings.startSeconds) / task.playrate() +
                                 settings.tailSeconds) *
                                rate)),
        0,
        {},
        {}};
    settings.sink = &r.sound.sink();
    auto offline = run.host.render(task.session, settings);
    if (!offline) return std::move(offline).error();
    r.outputLatency = offline->outputLatency;
    r.warnings = std::move(offline->warnings);
    r.meters = std::move(offline->meters);
    if (*p.settings.seamlessLoop)
        r.sound.foldLoop(r.sound.frames() -
                         time::samplesAt(task.settings.tailSeconds, r.sound.sampleRate()));
    SUPPLE_TRY(r.sound.resample(rate));
    if (task.channels == 1) r.sound.foldMono();
    return r;
}

namespace {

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
            auto measured = measureLevel(master->sound, e.normalize->mode);
            if (!measured) return std::move(measured).error();
            auto gain =
                normalizationGain(*measured, *e.normalize->target, *e.normalize->onlyReduce);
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
        RenderSound& sound = rendered.sound;
        if (p.operation == rs::Source::Stems && *e.stems->skipSilent) {
            const auto peak = samplePeak(sound);
            if (!peak) return peak.error();
            if (samplePeakDb(*peak) < -90.0) {
                json::Value skip = json::Value::object();
                if (task.track) skip["track"] = task.track->str();
                skip["path"] = task.outputs.front().path.string();
                skip["reason"] = "silent";
                skipped.push_back(std::move(skip));
                return {};
            }
        }
        if (e.normalize->mode != rs::NormalizeMode::None)
            SUPPLE_TRY(sound.normalize(e.normalize->mode, *e.normalize->target,
                                       *e.normalize->onlyReduce, sharedGain));
        if (e.limitTruePeakDb) SUPPLE_TRY(sound.limitTruePeak(*e.limitTruePeakDb));
        const auto trimmed = sound.trimSilence(*e.trim->start, *e.trim->end, *e.trim->thresholdDb);
        if (!trimmed) return trimmed.error();
        if (run.job.cancelled()) return cancelledError();
        const double startSeconds = task.settings.startSeconds + static_cast<double>(*trimmed) /
                                                                     sound.sampleRate() *
                                                                     task.playrate();
        json::Value outputs = json::Value::array();
        for (const RenderFile& file : task.outputs) {
            auto written = write(task, file, sound, startSeconds);
            if (!written) return std::move(written).error();
            outputs.push_back(std::move(*written));
        }
        auto entry = describe(task, rendered, startSeconds, std::move(outputs));
        if (!entry) return std::move(entry).error();
        if (p.operation == rs::Source::Mix) run.meters = std::move(rendered.meters);
        // The render is whole without its copy in the project; the others still join it.
        if (run.imports)
            if (auto joined = run.imports->add(task.outputs.front().path,
                                               [&](double) { return !run.job.cancelled(); });
                !joined) {
                json::Value& warnings = (*entry)["warnings"];
                if (!warnings.isArray()) warnings = json::Value::array();
                warnings.push_back("not added to the project: " + joined.error().message);
            }
        if (run.job.cancelled()) return cancelledError();
        run.written.files.push_back(*entry);
        run.written.unfinished = json::Value::array();
        files.push_back(std::move(*entry));
        return {};
    }

    // Encodes and writes one output, then measures the file it wrote where a
    // target, a ceiling or a report asks for it.
    Result<json::Value> write(const RenderTask& task, const RenderFile& file, RenderSound& sound,
                              double startSeconds) {
        const double rate = file.encoding.sampleRate;
        if (rate != sound.sampleRate()) {
            auto converted = sound.resampled(rate);
            if (!converted) return std::move(converted).error();
            return write(task, file, *converted, startSeconds);
        }
        auto metadata = renderFileMetadata(p, task, file.encoding, sound, startSeconds);
        if (!metadata) return std::move(metadata).error();
        SUPPLE_TRY(writeRenderFile(file.path, sound, file.encoding, *metadata));
        run.written.unfinished.push_back(file.path.string());
        json::Value out = outputJson(file);
        const bool checked = checks.loudnessMode || checks.ceiling;
        if (!checked && !*e.report) return out;
        auto measured = measureFile(file.path, [&] { return run.job.cancelled(); });
        if (run.job.cancelled()) return cancelledError();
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

    Result<json::Value> describe(const RenderTask& task, RenderedAudio& rendered,
                                 double startSeconds, json::Value outputs) const {
        RenderSound& sound = rendered.sound;
        json::Value entry = json::Value::object();
        entry["path"] = task.outputs.front().path.string();
        if (task.outputs.size() > 1) entry["secondary_path"] = task.outputs[1].path.string();
        entry["outputs"] = std::move(outputs);
        entry["branch"] = p.branch;
        entry["version"] = static_cast<std::int64_t>(p.version);
        entry["render"] = run.app.renders().remember(task.outputs.front().path);
        entry["start_beat"] = task.session.timeMap->beatAt(startSeconds);
        entry["seconds"] = sound.seconds();
        addTimeMap(entry, task.session, startSeconds, sound.seconds(), 0,
                   task.settings.applyMasterPlayrate);
        entry["output_latency"] = static_cast<std::int64_t>(rendered.outputLatency);
        if (p.operation == rs::Source::Mix) {
            const auto peak = samplePeak(sound);
            if (!peak) return peak.error();
            entry["peak_dbfs"] = samplePeakDb(*peak);
        }
        if (!rendered.warnings.empty()) {
            json::Value warnings = json::Value::array();
            for (const auto& warning : rendered.warnings) warnings.push_back(warning);
            entry["warnings"] = std::move(warnings);
        }
        if (p.operation != rs::Source::Mix || p.analyze) {
            auto report =
                analyzeAudio(sound, p.analyze == RenderAnalyze::Full ? analysis::Detail::Full
                                                                     : analysis::Detail::Summary);
            if (run.job.cancelled()) return cancelledError();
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
                      const cmd::Origin& origin, const json::Value& result,
                      std::shared_ptr<MediaImport> imports) {
    std::vector<std::pair<std::string, double>> add;  // path, start beat
    for (const json::Value& file : result.find("files")->asArray())
        if (const std::string path = file.find("path")->asString(); imports->has(path))
            add.emplace_back(path, file.find("start_beat")->asDouble());
    if (add.empty()) return;
    dispatcher.post(
        "render.add_to_project",
        [&app, target = std::move(target), &dispatcher, origin, add,
         imports = std::move(imports)]() -> Status {
            SUPPLE_TRY(checkRenderTarget(app, target));
            const auto place = [&] {
                return dispatcher.transact(
                    "Add renders to project", origin, [&]() -> Result<json::Value> {
                        for (const auto& [path, start] : add) {
                            auto track =
                                json::Value::object({{"name", fs::path(path).stem().string()}});
                            auto t = dispatcher.execute({"track.add", std::move(track), origin});
                            if (!t) return t;
                            auto item = json::Value::object({{"track", (*t)["track"]},
                                                             {"position", start},
                                                             {"audio_file", path}});
                            if (auto i = dispatcher.execute({"item.add", std::move(item), origin});
                                !i)
                                return i;
                        }
                        return json::Value::object();
                    });
            };
            auto done = imports->current(app) ? imports->attach(app, place) : place();
            if (!done) return std::move(done).error();
            return {};
        },
        cmd::Dispatcher::PostKind::Edit);
}

// What a finished plan leaves in the app (model thread).
void keep(EngineApp& app, cmd::Dispatcher& dispatcher, const cmd::Origin& origin,
          const RenderTarget& target, const RenderPlan& plan, const json::Value& result,
          std::map<std::string, json::Value> meters, std::shared_ptr<MediaImport> imports) {
    if (plan.operation == rs::Source::Mix) app.renders().setMeters(std::move(meters));
    if (imports) postAddToProject(app, target, dispatcher, origin, result, std::move(imports));
}

// Where the files of a plan that joins them to the project are read beforehand.
std::shared_ptr<MediaImport> importsOf(const EngineApp& app, const RenderPlan& plan) {
    return *plan.settings.addToProject ? std::make_shared<MediaImport>(app) : nullptr;
}
}  // namespace

Result<json::Value> runRender(RenderRun& run, const RenderPlan& plan) {
    return PlanRunner(run, plan).all();
}

Result<json::Value> renderNow(cmd::Context& ctx, const RenderPlan& plan) {
    auto& app = ctx.service<EngineApp>();
    auto host = RenderHost::of(app, rendersPlugins(plan));
    if (!host) return std::move(host).error();
    RenderRun run{.app = app, .host = std::move(*host), .imports = importsOf(app, plan)};
    const auto target = renderTarget(app);
    auto result = runRender(run, plan);
    if (result)
        keep(app, ctx.service<cmd::Dispatcher>(), ctx.origin(), target, plan, *result,
             std::move(run.meters), std::move(run.imports));
    return result;
}

Result<std::string> startRenderJob(cmd::Context& ctx, RenderJob job) {
    auto& app = ctx.service<EngineApp>();
    auto& dispatcher = ctx.service<cmd::Dispatcher>();
    auto& jobs = ctx.service<cmd::JobManager>();
    auto host = RenderHost::of(app, std::ranges::any_of(job.plans, rendersPlugins));
    if (!host) return std::move(host).error();
    const std::string id = jobs.create();
    struct Work {
        RenderJob job;
        RenderHost host;
        std::vector<json::Value> results;
        std::vector<std::map<std::string, json::Value>> meters;
        std::vector<std::shared_ptr<MediaImport>> imports;  // of each plan
    };
    auto work = std::make_shared<Work>(Work{std::move(job), std::move(*host), {}, {}, {}});
    for (const RenderPlan& plan : work->job.plans) work->imports.push_back(importsOf(app, plan));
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
            run.imports = work->imports[work->results.size()];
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
                                       work->results[i], std::move(work->meters[i]),
                                       std::move(work->imports[i]));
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
                            Error stale = std::move(valid).error();
                            // For a caller who has the error and not the job.
                            if (const auto* file = result.find("path"); file && file->isString())
                                stale.message += "; the render is " + file->asString();
                            result["status"] = stale.code;
                            result["error"] = json::Value::object({{"code", stale.code},
                                                                   {"message", stale.message},
                                                                   {"path", stale.path},
                                                                   {"hint", stale.hint}});
                            app.emit("render.stale_target", result);
                            // Project replacement may already have cancelled the job.
                            if (jobs.cancelled(id)) return jobs.cancel(id, std::move(result));
                            return jobs.fail(id, std::move(stale), std::move(result));
                        }
                        if (jobs.cancelled(id)) return {};
                        return jobs.completeWith(id, std::move(result), publish);
                    });
}

}  // namespace supple::engine
