// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Scores read an immutable snapshot. Only the final publication
// changes the project. The GUI uses the background form of these actions.
#include <algorithm>
#include <cmath>
#include <variant>
#include "music/music_args.h"
#include "music/music_automation.h"
#include "music/music_describe.h"
#include "music/music_library.h"
#include "music/music_list.h"
#include "music/music_mix.h"
#include "music/music_module.h"
#include "music/music_publish.h"
#include "music/music_rack_destination.h"
#include "music/music_request.h"
#include "music/music_trace.h"
#include "render/preview_file.h"
#include "supple/cmd/inline_audio.h"
#include "supple/engine/music_results.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
using music_code::Request;
using Value = json::Value;
namespace mr = music_results;

using music_code::musicItem;
using music_code::Operation;
using music_code::request;
using music_code::ScoreSpec;
namespace mc = music_code;
using music_code::argsSchema;
using music_code::commandName;
using music_code::describe;
using music_code::describeEvent;
using music_code::describeKey;
using music_code::describeKeyboard;
using music_code::describeTurns;

struct ItemRef {
    std::optional<std::string> item, automation;
};
Status oneRef(const ItemRef& ref) {
    if (ref.item.has_value() == ref.automation.has_value())
        return Error("music.destination", "choose one music item", "/item",
                     "give item or automation_item");
    return {};
}
auto refSchema() {
    return schema::object<ItemRef>("music_item")
        .field("item", &ItemRef::item, idArg("it", "a music item"))
        .field("automation_item", &ItemRef::automation, idArg("ai", "a generated automation item"))
        .build();
}
struct Output {
    // music.check, music.preview and music.trace encode through their schema.
    std::variant<std::monostate, mr::Check, mr::Preview, mr::Trace> typed;
    mr::Common common;
    std::optional<music_code::Performance> performance;
    std::optional<music_code::CurveCommit> curve;
    std::optional<PreparedAudition> audition;
    std::optional<music_code::Live> live;
};

void levels(mr::Preview& report, const audio::AudioData& sound) {
    double peak = 0;
    for (const auto& channel : sound.channels)
        for (float x : channel) peak = std::max(peak, std::abs(static_cast<double>(x)));
    report.peak = peak;
    const bool reference = !report.mix && report.kind == "midi";
    report.referenceVoice = reference;
    if (reference) report.referenceControllers = std::vector<std::string>{"sustain"};
}

using Cancelled = std::function<bool()>;

// A compiled program with the members every score operation reports.
struct Compiled {
    music::Program program;
    music::StageEdit stageEdit;
    Output output;
};

Result<Compiled> compiled(Request& work, const ScoreSpec& spec, Operation op,
                          const Cancelled& cancelled) {
    music::StageEdit stageEdit;
    auto program = music_code::compileScore(work, spec, op, cancelled, &stageEdit);
    if (!program) return program.error();
    const auto& score = program->score();
    Output output;
    auto& common = output.common;
    int turned = 0, clamped = 0;
    for (const auto& event : score.events) {
        if (event.turns.empty()) continue;
        ++turned;
        if (std::any_of(event.turns.begin(), event.turns.end(),
                        [](const music::Turn& t) { return t.clamped; }))
            ++clamped;
    }
    if (turned) common.turns = mr::TurnCount{turned, clamped};
    if (score.midi) {
        common.midiControls = static_cast<std::int64_t>(score.midi->controls.size());
        auto& lanes = common.midiLanes.emplace();
        for (const auto& lane : score.midiLanes)
            lanes.push_back({lane.id,
                             !lane.byHand  ? "code"
                             : lane.events ? "played"
                                           : "cleared",
                             static_cast<std::int64_t>(lane.events), lane.codeChanged,
                             lane.playerChanged, static_cast<std::int64_t>(lane.playedEvents),
                             static_cast<std::int64_t>(lane.codeEvents)});
    }
    if (score.edits) {
        const auto& kept = *score.edits;
        common.edits = mr::KeptEdits{kept.removed,
                                     kept.added,
                                     kept.absorbed,
                                     kept.codeNotes,
                                     kept.unchanged,
                                     static_cast<double>(score.midi->length) / score.midi->ppq,
                                     static_cast<std::int64_t>(score.midi->controls.size()),
                                     static_cast<std::int64_t>(score.midi->sysex.size())};
    }
    if (spec.patch) {
        auto dropped = mr::droppedSchema().decode(music_code::droppedControls(work, score));
        if (!dropped) return dropped.error();
        if (!dropped->empty()) common.controlsDropped = std::move(*dropped);
    }
    return Compiled{std::move(*program), std::move(stageEdit), std::move(output)};
}

Result<Output> run(Request& work, const mc::AutomateArgs&, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Automate, cancelled);
    if (!c) return c.error();
    auto drawing = music_code::drawCurve(work, c->program.score());
    if (!drawing) return drawing.error();
    c->output.curve = std::move(*drawing);
    return std::move(c->output);
}

Result<Output> run(Request& work, const mc::WriteArgs&, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Write, cancelled);
    if (!c) return c.error();
    SUPPLE_TRY(music_code::rackPlaysNotes(work, c->program.score()));
    auto performance = music_code::stageTake(work, c->program, cancelled);
    if (!performance) return performance.error();
    c->output.performance = std::move(*performance);
    return std::move(c->output);
}

Result<Output> run(Request& work, const mc::InstrumentArgs& args, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Instrument, cancelled);
    if (!c) return c.error();
    const auto& program = c->program;
    const auto& recipe = work.recipe;
    auto live = music_code::prepareLive(program, args.instrument.value_or(""), args.target,
                                        args.copyNotes, recipe.length);
    if (!live) return live.error();
    if (args.rack) live->rack = *args.rack;
    if (args.target == "fx") SUPPLE_TRY(music_code::prepareRevision(work, program.score(), *live));
    if (args.target == "track" || args.target == "library" || args.target == "fx" ||
        args.target == "rack") {
        auto code = music::voiceSource(program, live->instrument.name);
        auto origin = code ? music_code::prepareOrigin(work.scriptDir, live->instrument,
                                                       std::move(*code), cancelled)
                           : Result<std::string>(code.error());
        if (origin)
            live->origin = std::move(*origin);
        else if (args.target == "fx" || origin.error().code == "job.cancelled")
            return origin.error();
        else
            live->warnings.push_back("Keep the original score to edit this instrument. " +
                                     origin.error().message);
        SUPPLE_TRY(music_code::stageMaterial(*live, work.scriptDir));
    }
    if (args.target == "file") {
        auto code = music::voiceSource(program, live->instrument.name);
        if (!code) return code.error();
        auto file = music_code::encodeVoiceFile(*args.path, live->instrument, std::move(*code),
                                                recipe.seed, live->material, cancelled);
        if (!file) return file.error();
        SUPPLE_TRY(music_code::stageVoiceFile(*file));
        live->file = std::move(*file);
    }
    c->output.live = std::move(*live);
    return std::move(c->output);
}

Result<Output> run(Request& work, const mc::CheckArgs& args, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Check, cancelled);
    if (!c) return c.error();
    const auto& score = c->program.score();
    mr::Check report;
    SUPPLE_TRY(describe(report, work, score, args.at, args.outline));
    if (args.includeSource) report.source = work.recipe.source;
    if (score.report.size()) {
        report.report = score.report;
        if (score.curve.empty() && score.events.empty() && score.instruments.empty())
            report.kind = "analysis";
    }
    report.liveNodeLimit = static_cast<std::int64_t>(music::kLiveNodeLimit);
    for (const auto& [name, count] : score.instrumentNodes)
        report.instrumentNodes[name] = static_cast<std::int64_t>(count);
    if (!score.keyboards.empty()) {
        auto& keyboards = report.instrumentKeyboard.emplace();
        for (const auto& [name, keys] : score.keyboards) keyboards[name] = describeKeyboard(keys);
    }
    if (!score.instrumentWords.empty()) {
        auto& vocabularies = report.instrumentWords.emplace();
        for (const auto& [name, words] : score.instrumentWords)
            for (const auto& [word, turns] : words)
                vocabularies[name][word] = describeTurns(score, turns);
    }
    if (!score.instrumentMaterial.empty()) report.instrumentMaterial = score.instrumentMaterial;
    if (!score.instrumentKeys.empty()) report.instrumentKeys = score.instrumentKeys;
    report.nodeSamples = static_cast<std::int64_t>(score.work);
    // What a job can render; needsJob tells whether a direct call can too.
    report.renderBudget = static_cast<std::int64_t>(music::kJobBudget.renderWork);
    report.needsJob = score.needsJob;
    if (const auto why = music::renderRefusal(c->program, true))
        report.refusal = mr::Blocked{why->code, why->message, why->hint,
                                     why->loc ? std::optional<int>(why->loc->line) : std::nullopt};
    report.renderable = !report.refusal;
    for (const auto& cost : score.costs) {
        if (report.voiceCosts.size() == 32) break;
        report.voiceCosts.push_back({cost.instrument, cost.line, cost.events,
                                     static_cast<std::int64_t>(cost.nodes),
                                     static_cast<std::int64_t>(cost.samples)});
    }
    c->output.typed = std::move(report);
    return std::move(c->output);
}

Result<Output> run(Request& work, const mc::TraceArgs& args, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Trace, cancelled);
    if (!c) return c.error();
    const auto& score = c->program.score();
    const auto& source = work.recipe.source;
    auto path = music::trace(c->program, spec.traced(), args.bins, args.seconds, cancelled,
                             args.windowSeconds);
    if (!path) return path.error();
    auto report = music_code::describePath(*path, args.detail, args.first, args.limit,
                                           args.connections ? &score : nullptr, source);
    // The shared line reader takes the lines of a page of stages.
    auto page = Value::object({{"stages", Value::array()}});
    for (const auto& stage : report.stages)
        page["stages"].push_back(Value::object({{"line", stage.line}}));
    music_code::explainLines(page, source);
    for (const auto& line : page["lines"].asObject())
        report.lines[line.key] = line.value.asString();
    if (page.find("lines_omitted")) report.linesOmitted = true;
    if (!work.recipeHash.empty()) report.recipeHash = work.recipeHash;
    if (!work.libraryHash.empty()) report.libraryHash = work.libraryHash;
    if (const auto* key = spec.key())
        describeKey(report, score, *key);
    else
        report.solo = describeEvent(score, spec.event()->event - 1);
    c->output.typed = std::move(report);
    return std::move(c->output);
}

Result<Output> run(Request& work, const mc::PreviewArgs& args, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Preview, cancelled);
    if (!c) return c.error();
    const auto& program = c->program;
    const auto& score = program.score();
    const auto* event = spec.event();
    const auto* key = spec.key();
    mr::Preview report;
    SUPPLE_TRY(describe(report, work, score, {}));
    const auto replacement = [](const auto& edit) {
        return std::vector<mr::Replacement>{
            {edit.at.line, edit.at.column, edit.before, edit.after}};
    };
    if (std::holds_alternative<mc::StageSwap>(spec.listen)) {
        const auto& stageEdit = c->stageEdit;
        report.stageEdit =
            mr::StageEdit{replacement(stageEdit), stageEdit.events, stageEdit.instruments};
    }
    if (score.wordEdit) {
        const auto& edit = *score.wordEdit;
        auto& word = report.wordEdit.emplace();
        if (!edit.reason.empty()) {
            word.reason = edit.reason;
        } else {
            word.patch = replacement(edit);
            auto& events = word.events.emplace();
            for (auto i : edit.events) events.push_back(static_cast<int>(i + 1));
        }
    }
    auto hear = [&]() -> Result<audio::AudioData> {
        if (work.mix) {
            auto mixed = Value::object();
            auto sound = music_code::mixPreview(work, program, mixed, cancelled);
            if (sound) SUPPLE_TRY(mr::readMix(mixed, report));
            return sound;
        }
        const auto* tap = std::get_if<mc::Tap>(&spec.listen);
        const auto* without = std::get_if<mc::Without>(&spec.listen);
        if (tap || without) {
            auto heard = music::compare(program, spec.traced(),
                                        tap ? music::Listen::Tap : music::Listen::Without,
                                        tap ? tap->stage : without->address, cancelled);
            if (!heard) return heard.error();
            if (tap)
                report.tap = tap->stage;
            else
                report.without = without->address;
            report.listenGainDb = 20. * std::log10(heard->gain);
            report.dcRemoved = heard->dcRemoved;
            if (key) describeKey(report, score, *key);
            return std::move(heard->audio);
        }
        if (event) return music::renderEvent(program, event->event - 1, cancelled);
        if (!key) return music::render(program, cancelled);
        auto sound = music::renderKey(program, *key, cancelled);
        if (!sound) return sound.error();
        describeKey(report, score, *key);
        return sound;
    };
    auto sound = hear();
    if (!sound) return sound.error();
    if (event) report.solo = describeEvent(score, event->event - 1);
    if (spec.strike) {
        report.frames = static_cast<std::int64_t>(sound->frames());
        report.seconds = sound->seconds();
    }
    levels(report, *sound);
    auto& output = c->output;
    if (args.play) {
        auto ready =
            prepareAudition(std::move(*sound), work.deviceRate, work.auditionFrames, args.loop);
        if (!ready) return ready.error();
        if (!key)
            ready->info.scoreBeatAt = music_code::scoreClock(
                work, score, event ? std::optional<int>(event->event) : std::nullopt);
        output.audition = std::move(*ready);
        report.loop = args.loop;
        output.typed = std::move(report);
        return std::move(output);
    }
    auto file = writePreviewFile(work.previews, Value::object(), *sound, args.preview, cancelled);
    if (!file) return file.error();
    SUPPLE_TRY(mr::readFile(*file, report));
    output.typed = std::move(report);
    return std::move(output);
}

// Only an audition changes the result of a typed operation.
Result<Value> applyOutput(EngineApp& host, cmd::Dispatcher& dispatcher, const cmd::Origin& origin,
                          Request& work, Output& output) {
    if (output.curve)
        return music_code::publishCurve(host, dispatcher, origin, work, *output.curve);
    if (output.live)
        return music_code::publishLive(host, dispatcher, origin, work, std::move(*output.live));
    if (output.audition) {
        SUPPLE_TRY(music_code::current(host, work));
        if (work.mix && host.view().version != work.snapshot.version)
            return Error("music.stale", "the mix has changed", {},
                         "preview the current arrangement again");
        if (!host.audition().current(work.auditionTicket))
            return Error("music.superseded", "a newer audition or Stop superseded this preview",
                         "/play", "play again when ready");
        auto info =
            host.audition().play(*output.audition, "music:" + std::to_string(work.auditionTicket));
        if (!info) return info.error();
        auto& report = std::get<mr::Preview>(output.typed);
        report.audition = info->path;
        report.auditionSeconds = info->seconds;
        report.truncated = info->truncated;
    }
    if (!output.performance) return Value();
    return music_code::publish(host, dispatcher, origin, work, std::move(output.performance->edit));
}

// Members every score operation adds. A typed result has a place for each.
Result<mr::Common> provenance(const Request& work, mr::Common common) {
    if (work.partInfo) {
        auto part = mr::partSchema().decode(*work.partInfo);
        if (!part) return part.error();
        common.part = std::move(*part);
    }
    if (work.installed) {
        common.fxHash = work.installed->hash;
        if (!work.installed->warnings.empty()) common.warnings = work.installed->warnings;
    } else if (work.voiceFile)
        common.voiceHash = work.voiceFile->hash;
    return common;
}
void merge(mr::Common& into, mr::Common&& extra) {
    auto warnings = std::move(into.warnings);
    if (extra.warnings) {
        if (!warnings) warnings.emplace();
        warnings->insert(warnings->end(), extra.warnings->begin(), extra.warnings->end());
    }
    into = std::move(extra);
    into.warnings = std::move(warnings);
}

Result<Value> finish(EngineApp& host, cmd::Dispatcher& dispatcher, const cmd::Origin& origin,
                     Request& work, Output&& output) {
    auto described = provenance(work, std::move(output.common));
    if (!described) return described.error();
    auto& common = *described;
    auto result = applyOutput(host, dispatcher, origin, work, output);
    if (!result) return result;
    return std::visit(
        [&](auto& typed) -> Result<Value> {
            using T = std::decay_t<decltype(typed)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                // A write, instrument or drawing: its publisher owns the shape.
                auto& out = *result;
                auto extra = mr::commonSchema().encode(common);
                for (auto& member : extra.asObject()) {
                    if (member.key == "warnings") {
                        if (!out.find("warnings")) out["warnings"] = Value::array();
                        for (auto& warning : member.value.asArray())
                            out["warnings"].push_back(std::move(warning));
                    } else if ((member.key != "fx_hash" && member.key != "voice_hash") ||
                               !out.find(member.key))
                        out[member.key] = std::move(member.value);
                }
                if (work.recipe.input && !out.find("input") &&
                    (out.find("take") || out.find("automation_item")))
                    out["input"] = music_code::describeInput(host.view(), *work.recipe.input);
                return std::move(out);
            } else {
                merge(typed, std::move(common));
                if constexpr (std::is_same_v<T, mr::Check>) return mr::checkSchema().encode(typed);
                if constexpr (std::is_same_v<T, mr::Preview>)
                    return mr::previewSchema().encode(typed);
                if constexpr (std::is_same_v<T, mr::Trace>) return mr::traceSchema().encode(typed);
            }
        },
        output.typed);
}
template <class A>
Result<Value> perform(const A& args, Context& ctx,
                      const std::shared_ptr<music_code::InputCache>& inputCache,
                      const std::shared_ptr<music_code::VoiceCache>& voiceCache) {
    constexpr auto op = A::kOperation;
    auto& host = app(ctx);
    auto& dispatcher = ctx.service<cmd::Dispatcher>();
    auto spec = music_code::validate(args);
    if (!spec) return spec.error();
    // The smaller limits are for work that holds the model thread up.
    spec->job = args.job || ctx.canAnswerLater();
    auto work = request(host, *spec, op);
    if (!work) return work.error();
    work->inputCache = inputCache;
    work->voiceCache = voiceCache;
    // The shared attachment helper adds inline_audio, which the schema describes.
    std::function<void(Value&, Context&)> attach;
    if constexpr (op == Operation::Preview)
        if (!args.play && args.includeAudio.value_or(true))
            attach = [](Value& preview, Context& notes) {
                const fs::path file = preview.find("path")->asString();
                cmd::addInlineAudio(preview, {&file, 1}, notes);
            };
    if (!spec->job) {
        auto result = run(*work, args, *spec);
        if (!result) return result.error();
        auto done = finish(host, dispatcher, ctx.origin(), *work, std::move(*result));
        if (done && attach) attach(*done, ctx);
        return done;
    }
    auto& jobs = ctx.service<cmd::JobManager>();
    const bool local =
        ctx.origin().type == cmd::Origin::Type::Ui && ctx.origin().client == "music" &&
        (op == Operation::Check || op == Operation::Preview || op == Operation::Trace);
    const auto job = jobs.create(local ? cmd::JobManager::Retention::Transient
                                       : cmd::JobManager::Retention::Public);
    auto cancel = jobs.cancellationFlag(job);
    host.startJob([&host, &jobs, &dispatcher, job, args, spec = std::move(*spec),
                   work = std::move(*work), origin = ctx.origin(), cancel](StopToken stop) mutable {
        (void)jobs.progress(job, .05,
                            op == Operation::Check   ? "Checking score"
                            : op == Operation::Trace ? "Tracing note"
                                                     : "Generating performance");
        if (work.mix) {
            work.mix->settings.cancelFlag = cancel;
            work.mix->settings.stopToken = stop;
        }
        auto result =
            run(work, args, spec, [&] { return stop.stop_requested() || cancel->load(); });
        if (!result) {
            if (!jobs.cancelled(job)) (void)jobs.fail(job, result.error());
            return;
        }
        if (cancel->load() || stop.stop_requested()) return;
        (void)jobs.progress(job, .95, op == Operation::Write ? "Adding take" : "Finishing");
        dispatcher.post(
            "music.complete",
            [&host, &jobs, &dispatcher, job, origin, work = std::move(work),
             result = std::move(*result)]() mutable -> Status {
                if (jobs.cancelled(job)) return {};
                auto done = finish(host, dispatcher, origin, work, std::move(result));
                if (!done) return jobs.fail(job, done.error());
                return jobs.complete(job, *done);
            },
            cmd::Dispatcher::PostKind::Edit);
    });
    if (!args.job) return ctx.answerLater({.job = job, .finish = std::move(attach)});
    return Value::object({{"job", job}});
}

}  // namespace

void registerMusicCommands(cmd::Registry& registry) {
    music_code::registerModuleExport(registry);
    const auto inputCache = music_code::makeInputCache();
    const auto voiceCache = music_code::makeVoiceCache();
    music_code::registerExamples(registry);
    music_code::registerLibrary(registry);
    music_code::registerList(registry);
    music_code::registerRevise(registry, inputCache);
    music_code::registerCommit(registry);
    music_code::registerRevision(registry);
    music_code::registerTransfer(registry);
    music_code::registerProjectCollect(registry);
    music_code::registerCurveCommit(registry);
    const auto add = [&](auto type) {
        using A = typename decltype(type)::type;
        constexpr auto op = A::kOperation;
        const bool previewing = op == Operation::Preview, writing = op == Operation::Write;
        Command<A, Value> command(commandName(op), Kind::Action);
        command.args = argsSchema<A>();
        if (op == Operation::Check) command.result = mr::checkReply();
        if (op == Operation::Preview) command.result = mr::previewReply();
        if (op == Operation::Trace) command.result = mr::traceReply();
        command.tags = {"music", "code"};
        command.description =
            "A Lua 5.4 score in a fresh state. See guides/music-code.md. Give source and "
            "optionally "
            "length (quarter beats, default 4), seed, controls by name and bar or position. "
            "Use library instead of source to copy a saved score and recall compatible "
            "settings, with explicit arguments taking priority. Or "
            "give item for its active music take. The full saved period uses the current "
            "tempo and harmony at the source origin, before trimming and looping. With unchanged "
            "source, controls override the saved values. New source starts from its own defaults. "
            "With job true the answer is a job to follow with job.get. A script sets it for a long "
            "or heavy score: a call that holds the program up has smaller limits. ";
        command.errors = {
            {"music.*", "invalid score, timing, target or signal",
             "check the source line, controls and the available item span"},
            {"job.cancelled", "a background render was cancelled", "run again when ready"}};
        if (op == Operation::Automate) {
            command.summary = "Draw or regenerate an editable automation item from a score.";
            command.tags.push_back("automation");
            command.description =
                "Give env for an active mixer lane with an underlying point, "
                "source or library, position or bar and length in beats. Or give automation_item "
                "to regenerate that drawing. Pass its recipe_hash from music.get as expect_hash "
                "to guard against another author's edits. Use curve(beat,value,shape) in the "
                "lane's units, "
                "base(beat) for the underlying value, and control for adjustable settings. "
                "Use music.check with the same target to see the points and any write "
                "restrictions. "
                "An item masks the lane over its span. A varying lane needs cover true. "
                "Never overwrites hand edits, a pool or another drawing. One undo step.";
            command.examples = {
                {"Dip a fader for one bar",
                 j(R"json({"env":"en_1","source":"curve(0,base(0),'slow') curve(2,-6,'slow') curve(4,base(4))"})json"),
                 Value("<any>"), "music_lane"}};
        } else if (op == Operation::Instrument) {
            command.summary = "Turn a Music Code voice into a playable track or rack instrument.";
            command.description +=
                "target source (default) returns checked DSP text. library installs a distinct "
                "script without replacing edits. track also adds a new channel with this "
                "instrument. rack adds a plugin module playing the named instrument to rack, "
                "returning its ports and the cable ends of its knobs, in one undo step. "
                "fx revises that channel or rack module in one undo step. Pass fx and fx_hash from "
                "music.check. Patch its current voice or give source with the desired settings. "
                "Connected parameters must keep their name, key and range. "
                "copy_notes adds editable MIDI on a new track, folding gain "
                "into velocity. Each note keeps its knob turns. The channel and notes undo "
                "together. The library script stays. "
                "Only connected knobs become parameters. The player keeps by_key maps, formant, "
                "harmonics, resonate, travel, wrap and stereo signals. A formant band costs 16 "
                "nodes per channel. A harmonic series costs 2 plus half its length rounded up. "
                "cycle captures weights in the voice. Only sample needs the original recording. "
                "Nonzero sample offsets cannot be copied as MIDI. "
                "Echo, room and event pans stay in "
                "the original score. Track creation requires Script Player. A voice reading "
                "sample() reports requires_material. Installation saves the selected interval "
                "beside the script and returns its local path in properties.material. "
                "A new track stores sample_input in the patch. Pass it as input to borrow the "
                "recording independently. "
                "file creates a portable instrument at path, including the selected recording "
                "when sampled, with no library or project edit.";
            command.examples = {
                {"Get DSP for an instrument without writing files",
                 j(R"json({"source":"instrument('Glass',sine(pitch)*decay(.35))"})json"),
                 Value("<any>"), "empty"}};
            command.errors.push_back({"music.player", "Script Player did not list the script",
                                      "check the plug-in search path"});
        } else if (writing) {
            command.exposure = cmd::Exposure::McpTool;
            command.summary = "Compose and synthesize audio or MIDI items with Lua Music Code.";
            command.mcpHint =
                "Give source, length in quarter beats (default 4) and track or new_track:true. "
                "Use item instead for another take. emit() produces audio. note() writes MIDI "
                "that needs an instrument or rack to sound. See music.examples, music.check and "
                "music.preview. Use music.instrument to turn a compatible named voice into a "
                "playable track or rack instrument.";
            command.description +=
                "Give track for a new item, new_track true to make its channel too, or item for "
                "another take. "
                "Earlier takes and their FX stay available. One undo step. Audio uses a stereo "
                "float WAV. note() creates editable MIDI and needs a track instrument for "
                "playback, or give rack to write for its Notes module. If needed this creates "
                "a routed channel in the same undo step. A score whose music.check says "
                "needs_job is written with job:true from a script.";
            command.examples = {
                {"Play a bell on a channel",
                 j(R"json({"track":"tr_1","source":"play(sine(pitch)*decay(.15),0,'D5',1)"})json"),
                 j(R"({"item":"it_1","take":"tk_1","source":"md_1","kind":"audio","position":0.0,"length":4.0})"),
                 "song"}};
        } else if (op == Operation::Trace) {
            command.summary = "Inspect the sound path, source lines and levels inside one note.";
            command.description +=
                "Choose one dry event by its 1-based outline number, or a test key on a named "
                "instrument. Give word to compare another word on that event or key. "
                "Give seconds from note-on for sample readings and bins for waveforms. "
                "Use window_seconds to see a few cycles near the cursor. "
                "Stages run from inputs to output. Read the corresponding code in lines. "
                "Set detail true for every operation, connections true to follow the wiring. "
                "Level readings precede the note gain and pan. A resonate stage measures "
                "its strike at note-on and frequency and ring at the cursor. "
                "To compare with music.preview "
                "on the same strike, give tap the id of a stage with listen true. Or give "
                "without the id of a stage with bypass true or an input's mute address. "
                "No project edit or audio file.";
            command.examples = {
                {"Hear what set the string ringing",
                 j(R"json({"source":"play(resonate(saw(pitch)*decay(.03),pitch,1.8,velocity),0,'C3',2)","event":1,"seconds":0.15})json"),
                 Value("<any>"), "empty"},
                {"Follow a strike into a resonant filter",
                 j(R"json({"source":"play(lowpass(saw(pitch),850,2),0,'D4',1)","event":1,"seconds":0.1})json"),
                 Value("<any>"), "empty"}};
        } else if (previewing) {
            command.summary = "Preview a Music Code score or instrument with inline audio.";
            command.errors.push_back({"audition.loop", "the audition would be truncated",
                                      "shorten the score or set loop false"});
            command.description =
                "No project edits. See guides/music-code.md. Length in quarter beats (default 4). "
                "Dry by default, with a neutral MIDI voice. For mix, MIDI needs a track "
                "instrument. "
                "Try a word on an event at its written touch. Check word_edit.events before "
                "applying "
                "the patch to chords or repeats. Use music.trace for tap and without. "
                "Files in renders/auditions are 48 kHz MP3 or project-rate float WAV (preview "
                "false). "
                "Peak is linear before encoding. Inline audio defaults on except with job or play. "
                "Follow jobs with job.get. Stop device playback with audition.stop.";
            command.examples = {
                {"Audition a struck sine",
                 j(R"json({"source":"emit(sine(550)*decay(.16),0,1)","length":1})json"),
                 Value("<any>"), "empty"},
                {"Tap a mapped pad",
                 j(R"json({"source":"instrument('Kit',sine(by_key({C2=110,D2=340}))*decay(.05)*oneshot(.3))","key":38,"hold":0.02})json"),
                 Value("<any>"), "empty"}};
        } else {
            command.summary = "Check Music Code, list controls and trace notes at a beat.";
            command.description +=
                "No audio render. at is a relative beat. active lists up to 64 "
                "sounding events, including release but excluding shared echo and room tails. "
                "Line and event numbers start at 1. MIDI note_index is the zero-based position "
                "in midi.notes after writing. Use phrase('1: C4:q D4:q G4:h') with play or note "
                "to read a bar of piano-roll notation. instrument_material lists voices that read "
                "the recording. instrument_keys lists playable MIDI keys for sparse by_key maps. "
                "instrument_keyboard gives each voice's starting gain, touch response and "
                "polyphony. pressure:true means it reads per-key pressure. "
                "instrument_words lists named turns per voice. Play C4:q(oh) in "
                "a phrase, or audition a key with word 'oh'. "
                "Use play(v,0,60,1,{turn={Ring=.1}}) to add .1 to a voice knob "
                "for one strike. turns counts affected events and events clamped at a knob limit. "
                "See outline or active for each knob's base, amount and value. "
                "Try a strike with music.preview and key. "
                "report(name, value) adds results under report, even "
                "with no notes. With input, try report('Chord', pitches(0)) or "
                "report('Attacks', hits(.5, .1)). Give env or automation_item to check a drawing "
                "and inspect points, lane, blocked and the value at an optional beat.";
            command.examples = {
                {"Find the first note", j(R"json({"source":"note(0,'C4',1)","at":0})json"),
                 Value("<any>"), "empty"},
                {"Follow a written bar",
                 j(R"json({"source":"note(phrase('1: C4:q D4:q G4:h'))","outline":true})json"),
                 Value("<any>"), "empty"}};
        }
        command.description +=
            " Use part with a MIDI item to read its played notes and pedal lengths via part(). "
            "A write saves those notes. Omit part to use that copy, or select the item again "
            "to update it. This works alongside an audio input. "
            "For small revisions use patch, an array of {old,new} replacements against the "
            "original text. Give line and optional byte column to disambiguate a match. "
            "An item patch keeps compatible settings the player changed. Guard it with "
            "expect_hash from music.get's recipe_hash.";
        if (op == Operation::Check || op == Operation::Write || op == Operation::Preview)
            command.description +=
                " For a generated MIDI item, edits=keep carries the player's "
                "notes and entire changed controller lanes. midi_lanes shows the owner "
                "of each lane. Return individual lanes to the score with code_lanes. "
                "A conflict stops the operation. The default, leave, "
                "keeps edits on the earlier take. Pass its midi_hash as expect_midi_hash.";
        if (op != Operation::Automate)
            command.description +=
                " Read a portable .instrument with voice_file. Check with include_source "
                "to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file "
                "for its recording and guard the file with voice_hash. Or give fx to read "
                "a generated instrument on a track with its current settings. Use fx_hash "
                "to guard a later request against changes.";
        command.run = [inputCache, voiceCache](const A& args, Context& ctx) {
            return perform(args, ctx, inputCache, voiceCache);
        };
        registry.add(std::move(command));
    };
    add(std::type_identity<music_code::CheckArgs>{});
    add(std::type_identity<music_code::TraceArgs>{});
    add(std::type_identity<music_code::PreviewArgs>{});
    add(std::type_identity<music_code::WriteArgs>{});
    add(std::type_identity<music_code::InstrumentArgs>{});
    add(std::type_identity<music_code::AutomateArgs>{});
    {
        Command<ItemRef, Value> get("music.get", Kind::Query);
        get.summary = "Read the source of a take or automation item without running it.";
        get.description =
            "recipe holds the original generated length, seed and controls. length "
            "is the item's current span. Give item for a take or automation_item for a curve. "
            "modified compares the points and period, stored media identity or current MIDI "
            "against the original output hash. It ignores take FX and playback settings. "
            "Pass recipe_hash as expect_hash when changing a score. For MIDI, can_keep_edits "
            "reports whether the original notes are available. Guard the performance with "
            "midi_hash. part.status compares the saved part with its source item.";
        get.args = refSchema();
        get.errors = {{"music.missing", "the active take has no score", "activate a music take"}};
        get.examples = {{"Inspect an existing score", j(R"({"item":"it_1"})"), Value("<any>"),
                         "song_with_music"}};
        get.run = [](const ItemRef& a, Context& ctx) -> Result<Value> {
            const auto s = app(ctx).view();
            SUPPLE_TRY(oneRef(a));
            auto id =
                a.automation ? music_code::generatedCurve(s, *a.automation) : musicItem(s, *a.item);
            if (!id) return id.error();
            return music_code::readScore(s, *id);
        };
        registry.add(std::move(get));
    }
    {
        Command<ItemRef, Empty> detach("music.detach", Kind::Edit);
        detach.summary = "Keep the sound, notes or automation and remove the music code.";
        detach.args = refSchema();
        detach.errors = {
            {"music.missing", "the active take has no score", "activate a music take"}};
        detach.examples = {
            {"Detach a performance", j(R"({"item":"it_1"})"), j("{}"), "song_with_music"}};
        detach.run = [](const ItemRef& a, Context& ctx) -> Result<Empty> {
            auto& host = app(ctx);
            const auto s = host.view();
            SUPPLE_TRY(oneRef(a));
            if (a.automation) {
                SUPPLE_TRY(music_code::detachCurve(host, *a.automation));
                return Empty{};
            }
            auto id = musicItem(s, *a.item);
            if (!id) return id.error();
            SUPPLE_TRY(checkUnlocked(s, *id));
            host.txn().modify<model::Take>(*s.items.find(*id)->activeTake,
                                           [](auto& t) { t.music.reset(); });
            return Empty{};
        };
        addChecked(registry, std::move(detach));
    }
}

}  // namespace supple::engine
