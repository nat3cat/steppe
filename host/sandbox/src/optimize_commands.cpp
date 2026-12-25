// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// optimize.start (docs/specs/optimizer.md): tunes continuous parameters of a semantic plug-in with
// CMA-ES towards a reference sound, a profile, or both, as a job.
#include "optimize_commands.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "command_helpers.h"
#include "optimize_job.h"
#include "source_ref.h"
#include "supple/notation/notation.h"
#include "tuned_params.h"

namespace supple::sandbox {

namespace {
// Initial step size of a search against a reference (normalized domain): the start is the
// agent's own patch, already close. At the default 0.2 one step is a factor of eight on a
// log-scaled time and the search never improves on its start (optimizer.md#search).
constexpr double kReferenceSigma = 0.05;

struct OptimizeArgs {
    std::string instance;
    json::Value params = json::Value("auto");
    json::Value target = json::Value::object();
    std::optional<std::string> phrase;
    std::optional<double> seconds, tailS;
    std::optional<std::int64_t> evaluations;
    std::optional<double> maxSeconds;
    std::int64_t seed = 0;
};
struct JobStarted {
    std::string job, status;
    std::vector<std::string> params;
    std::string render;  // id the best candidate's render will have
};

// What to sound like, from the "target" argument.
struct Target {
    std::optional<std::filesystem::path> reference;
    std::optional<double> referenceNoteOff;
    std::optional<json::Value> profile;
};
Result<Target> targetOf(const Session& s, const json::Value& target) {
    const json::Value* reference = target.find("reference");
    const json::Value* profile = target.find("profile");
    if (!target.isObject() || (!reference && !profile))
        return Error("optimize.target", "target needs a reference and/or a profile", "/target",
                     R"({"reference": "rd_1"} or {"profile": {...}})");
    Target out;
    if (profile) out.profile = *profile;
    if (!reference) return out;
    if (!reference->isString())
        return Error("optimize.target", "reference is a render id or a path", "/target/reference",
                     "use a render id (rd_1) or a WAV, AIFF, FLAC, MP3 or Ogg path string");
    out.reference = reference->asString();
    if (isRenderRef(reference->asString())) {
        auto r = s.findRender(reference->asString());
        if (!r) return std::move(r).error().at("/target/reference");
        out.reference = (*r)->path;
        out.referenceNoteOff = (*r)->seconds - (*r)->tailSeconds;
    }
    return out;
}

Result<RenderInput> phraseOf(const OptimizeArgs& a) {
    auto compiled = notation::compile(a.phrase.value_or("1: C3:w"));
    if (!compiled) {
        Error e = std::move(compiled).error();
        e.path = "/phrase";
        return e;
    }
    RenderInput input;
    input.tempo = compiled->tempo;
    input.notes = std::move(compiled->sequence);
    input.seconds = a.seconds;
    input.tailSeconds = a.tailS.value_or(1.0);
    return input;
}

Result<JobStarted> start(const OptimizeArgs& a, Context& ctx) {
    Session& s = S(ctx);
    auto instance = s.instance(a.instance);
    if (!instance) return std::move(instance).error();
    auto schema = (*instance)->semanticSchema();
    if (!schema)
        return Error("optimize.not_semantic", "the plugin has no semantic parameters", "/instance",
                     "optimize works with plugins that publish a semantic schema");
    auto tuned = resolveParams(s, a.instance, *schema, a.params);
    if (!tuned) return std::move(tuned).error();
    auto target = targetOf(s, a.target);
    if (!target) return std::move(target).error();
    auto input = phraseOf(a);
    if (!input) return std::move(input).error();
    auto state = s.snapshotInstance(a.instance);
    if (!state) return std::move(state).error();

    opt::Options options;
    options.seed = static_cast<std::uint64_t>(a.seed);
    options.maxEvaluations = static_cast<int>(a.evaluations.value_or(300));
    options.maxSeconds = a.maxSeconds.value_or(60.0);
    if (target->reference) options.sigma = kReferenceSigma;

    auto& jobs = ctx.service<cmd::JobManager>();
    const std::string job = jobs.create();
    RenderRecord best = s.reserveRender("optimize " + job);
    JobStarted out{job, "running", {}, best.id};
    for (const auto& t : *tuned) out.params.push_back(t.key);
    auto work =
        std::make_shared<OptimizeJob>(OptimizeWork{.state = std::move(*state),
                                                   .tuned = std::move(*tuned),
                                                   .reference = std::move(target->reference),
                                                   .referenceNoteOff = target->referenceNoteOff,
                                                   .profile = std::move(target->profile),
                                                   .input = std::move(*input),
                                                   .settings = s.settings(),
                                                   .options = options,
                                                   .best = std::move(best),
                                                   .sourceId = a.instance,
                                                   .job = job,
                                                   .jobs = &jobs,
                                                   .session = &s});
    s.jobThreads().start([work](supple::StopToken stop) { work->run(stop); });
    return out;
}
}  // namespace

void registerOptimizeCommands(cmd::Registry& registry) {
    Command<OptimizeArgs, JobStarted> c("optimize.start", Kind::Action, Exposure::McpTool);
    c.summary = "Tune continuous parameters toward a reference sound or a profile (a job).";
    c.description =
        "You choose the structure (patch) and which knobs matter; CMA-ES tunes the numbers. "
        "params: \"auto\" (continuous parameters of the modules present, max 32) or keys, "
        "optionally {key, min, max} to narrow the search. \"auto\" searches around each "
        "parameter's current value (±2 octaves for frequency, time and pitch-interval "
        "quantities, ±25 % of the range otherwise): name keys with min/max when the answer may "
        "be far from the current patch. target: {\"reference\": rd_<n> or file} and/or "
        "{\"profile\": supple.analysis-profile document}; a reference target starts from a "
        "smaller initial step than a profile, because the patch is already close. phrase: "
        "notation rendered per candidate (default \"1: C3:w\"; use the reference's phrase when "
        "matching a reference). Returns a job: "
        "poll job.wait; the result has the best loss per term, the failed-candidate count, "
        "changes, a merge patch "
        "({\"params\": {...}}) for patch.merge, and the best candidate's render.";
    c.tags = {"optimize"};
    c.args =
        schema::object<OptimizeArgs>("optimize_args")
            .field("instance", &OptimizeArgs::instance, schema::string().minLength(1))
            .field("params", &OptimizeArgs::params,
                   schema::any().doc("\"auto\" or a list of keys / {key, min, max}."))
            .defaultValue(json::Value("auto"))
            .field("target", &OptimizeArgs::target, schema::any().doc("{reference?, profile?}"))
            .field("phrase", &OptimizeArgs::phrase)
            .field("seconds", &OptimizeArgs::seconds, schema::number().exclusiveMin(0).max(30))
            .field("tail_s", &OptimizeArgs::tailS, schema::number().range(0, 10))
            .field("evaluations", &OptimizeArgs::evaluations, schema::integer().range(10, 5000))
            .field("max_seconds", &OptimizeArgs::maxSeconds, schema::number().range(1, 600))
            .field("seed", &OptimizeArgs::seed, schema::integer().range(0, 1000000000))
            .defaultValue(std::int64_t{0})
            .build();
    c.result = schema::object<JobStarted>("optimize_started")
                   .field("job", &JobStarted::job)
                   .field("status", &JobStarted::status)
                   .field("params", &JobStarted::params)
                   .field("render", &JobStarted::render)
                   .build();
    c.errors = {
        {"optimize.not_semantic", "the plugin has no semantic schema", "use a stock plugin"},
        {"optimize.target", "no reference or profile", R"({"reference": "rd_1"})"},
        {"optimize.too_many", "more than 32 parameters", "name the ones that matter"}};
    c.examples = {
        {"Tune toward a profile", obj(R"({"instance": "in_2", "evaluations": 20, "max_seconds": 5,
                           "target": {"profile": {"schema": "supple.analysis-profile/1.0",
                                      "targets": {"spectral.centroid_hz.median": {"target": 800, "tolerance": 100}}}}})"),
         obj(R"({"job": "<any>", "status": "running", "params": "<any>", "render": "<any>"})"),
         "synth_loaded"}};
    c.run = [](const OptimizeArgs& a, Context& ctx) { return start(a, ctx); };
    registry.add(std::move(c));
}

}  // namespace supple::sandbox
