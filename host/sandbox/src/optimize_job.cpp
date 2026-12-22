// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "optimize_job.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <system_error>
#include <utility>

#include "supple/analysis/analysis.h"
#include "supple/audio/audio_file.h"
#include "supple/clap/semantic_params.h"
#include "supple/json/json.h"

namespace supple::sandbox {

namespace {
constexpr double kInf = std::numeric_limits<double>::infinity();

json::Value roundTo(double v, int decimals) {
    const double s = std::pow(10.0, decimals);
    return std::isfinite(v) ? json::Value(std::round(v * s) / s + 0.0) : json::Value(nullptr);
}

// An error that only says the job was stopped: nobody reads it.
Error stopped() { return Error("job.cancelled", "the optimization was stopped"); }
}  // namespace

bool OptimizeJob::cancelled() {
    if (stop_.stop_requested()) (void)w_.jobs->cancel(w_.job);
    return w_.jobs->cancelled(w_.job);
}

void OptimizeJob::run(supple::StopToken stop) {
    stop_ = stop;
    supple::StopCallback onStop(stop, [&] { (void)w_.jobs->cancel(w_.job); });
    auto result = [&]() -> Result<json::Value> {
        SUPPLE_TRY(prepare());
        auto outcome = search();
        if (!outcome) return std::move(outcome).error();
        return report(*outcome);
    }();
    bool done = false;
    if (!cancelled()) {
        if (result)
            done = w_.jobs
                       ->completeWith(w_.job, std::move(*result),
                                      [&] {
                                          if (written_) w_.session->submitRender(w_.best);
                                      })
                       .ok();
        else
            (void)w_.jobs->fail(w_.job, std::move(result).error());
    }
    if (!done && written_) {
        std::error_code ignored;
        std::filesystem::remove(w_.best.path, ignored);
    }
}

Status OptimizeJob::prepare() {
    if (cancelled()) return stopped();
    if (w_.reference) {
        const auto& hook = w_.session->options().referencePreparationHook;
        if (hook) hook("before_read");
        auto audio = audio::readAudio(*w_.reference);
        if (!audio) return std::move(audio).error().at("/target/reference");
        if (cancelled()) return stopped();
        auto analyzed = detail::analyzeMatched(*audio, std::nullopt, w_.referenceNoteOff);
        if (hook) hook("after_analysis");
        if (!analyzed) return std::move(analyzed).error().at("/target/reference");
        reference_ = std::move(*analyzed);
        if (reference_->loudness && std::isfinite(reference_->loudness->integrated))
            referenceLufs_ = reference_->loudness->integrated;
        if (cancelled()) return stopped();
    }
    if (w_.profile) {
        // A profile that no report satisfies fails here, before anything is rendered.
        analysis::Report shape;
        shape.spectral.emplace();
        auto valid = analysis::evaluate(shape, *w_.profile);
        if (!valid) return std::move(valid).error().at("/target/profile");
    }
    auto made = host::Instance::create(w_.state.info, w_.state.identity);
    if (!made) return std::move(made).error().at("/instance");
    instance_ = std::move(*made);
    if (auto loaded = instance_->loadState(w_.state.bytes); !loaded)
        return std::move(loaded).error().at("/instance");
    return {};
}

double OptimizeJob::failed(Error error) {
    ++failed_;
    if (!firstError_) firstError_ = std::move(error);
    return kInf;
}

double OptimizeJob::score(const opt::Vec& point, detail::Loss* terms, RenderResult* keep) {
    if (cancelled()) return kInf;
    auto merge = json::Value::object({{"params", json::Value::object()}});
    for (std::size_t i = 0; i < w_.tuned.size(); ++i)
        merge["params"][w_.tuned[i].key] = w_.tuned[i].toPhysical(point[i]);
    if (auto set = instance_->setPatch(json::writeCompact(merge), CLAP_SUPPLE_SET_MERGE); !set)
        return failed(std::move(set).error());
    host::Instance* chain[1] = {instance_.get()};
    auto render = Session::renderThrough(chain, w_.input, w_.settings);
    if (!render) return failed(std::move(render).error());
    if (cancelled()) return kInf;
    auto loss = measure(*render);
    if (!loss) return failed(std::move(loss).error());
    if (terms) *terms = *loss;
    if (keep) *keep = std::move(*render);
    return std::isfinite(loss->total) ? loss->total : kInf;
}

Result<detail::Loss> OptimizeJob::measure(const RenderResult& render) {
    const double inputEnd =
        (static_cast<double>(render.audio.frames()) - static_cast<double>(render.tailSamples)) /
        w_.settings.sampleRate;
    auto report = detail::analyzeMatched(
        render.audio, referenceLufs_,
        w_.input.seconds ? w_.input.seconds : std::optional<double>(inputEnd));
    if (!report) return std::move(report).error();
    detail::Loss loss;
    loss.total = 0.0;
    if (reference_) loss = detail::referenceLoss(*reference_, *report);
    if (w_.profile) {
        auto e = analysis::evaluate(*report, *w_.profile);
        if (!e) return std::move(e).error().at("/target/profile");
        for (const auto& t : e->targets)
            detail::term(loss, "profile." + t.key, t.distance, t.weight, 1.0);
    }
    return loss;
}

Result<opt::Outcome> OptimizeJob::search() {
    opt::Vec start;
    for (const auto& t : w_.tuned) start.push_back(t.toUnit(t.initial));
    const auto batch = [&](const std::vector<opt::Vec>& points) {
        std::vector<double> losses;
        for (const auto& point : points) losses.push_back(score(point));
        return losses;
    };
    auto outcome = opt::minimize(batch, start, w_.options, [&](const opt::Progress& p) {
        auto extra = json::Value::object(
            {{"best_loss", roundTo(p.bestLoss, 4)}, {"evaluations", p.evaluations}});
        (void)w_.jobs->progress(
            w_.job, std::min(1.0, static_cast<double>(p.evaluations) / w_.options.maxEvaluations),
            "generation " + std::to_string(p.generation), std::move(extra));
        return !cancelled();
    });
    if (cancelled()) return stopped();
    if (!std::isfinite(outcome.bestLoss) || outcome.best.empty())
        return firstError_.value_or(Error("optimize.no_candidate", "every candidate failed", {},
                                          "check the plugin patch and render settings"));
    return outcome;
}

Result<json::Value> OptimizeJob::report(const opt::Outcome& outcome) {
    // Once more, for its terms and its audio.
    detail::Loss bestTerms;
    RenderResult bestRender;
    const double bestLoss = score(outcome.best, &bestTerms, &bestRender);
    if (cancelled()) return stopped();
    if (!std::isfinite(bestLoss))
        return firstError_.value_or(Error("optimize.best_failed", "best candidate failed", {},
                                          "check the plugin patch and render settings"));
    json::Value terms = json::Value::object();
    for (const auto& [name, value] : bestTerms.terms) terms[name] = roundTo(value, 4);
    auto loss = json::Value::object(
        {{"initial", roundTo(outcome.initialLoss, 4)}, {"best", roundTo(bestLoss, 4)}});
    loss["terms"] = std::move(terms);

    auto patch = json::Value::object({{"params", json::Value::object()}});
    json::Value changes = json::Value::array();
    for (std::size_t i = 0; i < w_.tuned.size(); ++i) {
        const Tuned& t = w_.tuned[i];
        const double v = t.toPhysical(outcome.best[i]);
        patch["params"][t.key] = roundTo(v, 6);
        auto change = json::Value::object(
            {{"key", t.key}, {"from", roundTo(t.initial, 4)}, {"to", roundTo(v, 4)}});
        if (!t.unit.empty()) change["unit"] = t.unit;
        changes.push_back(std::move(change));
    }

    json::Value result = json::Value::object();
    result["loss"] = std::move(loss);
    result["evaluations"] = outcome.evaluations;
    result["failed"] = failed_;
    result["seconds"] = roundTo(outcome.seconds, 2);
    result["stopped"] = std::string(opt::stopName(outcome.stopped));
    result["patch"] = std::move(patch);
    result["changes"] = std::move(changes);
    if (!bestRender.audio.channels.empty()) {
        SUPPLE_TRY(writeBest(std::move(bestRender)));
        result["render"] = w_.best.id;
    }
    result["applied"] = false;
    return result;
}

Status OptimizeJob::writeBest(RenderResult render) {
    RenderRecord& r = w_.best;
    r.sampleRate = render.audio.sampleRate;
    r.frames = static_cast<std::int64_t>(render.audio.frames());
    r.seconds = render.audio.seconds();
    r.peakDbfs = render.peakDbfs;
    r.latency = render.latency;
    r.tailSeconds = static_cast<double>(render.tailSamples) / r.sampleRate;
    r.tailCapped = render.tailCapped;
    r.chain = {w_.sourceId};
    r.log = std::move(render.log);
    audio::WavOptions wav;
    wav.format = audio::SampleFormat::Float32;
    if (auto saved = audio::writeWav(r.path, render.audio, wav); !saved)
        return std::move(saved).error().at("/render");
    written_ = true;
    return {};
}

}  // namespace supple::sandbox
