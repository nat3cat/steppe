// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

// One musical decision across several independent scores. Check every
// score before rendering any audio, then publish the ordinary recorded
// edits in a single transaction. No code is needed to undo or replay it.
#include "music_request.h"

#include <algorithm>
#include <set>

#include "music_automation.h"
#include "music_hash.h"

namespace supple::engine::music_code {
namespace {
using json::Value;
struct Target {
    std::optional<std::string> item, automation;
    std::string hash;
    std::optional<std::string> midi, part, input;
};
struct Change {
    std::vector<Target> scores;
    std::optional<std::vector<Replacement>> patch;
    std::optional<std::map<std::string, double>> controls;
    bool refresh = false, refreshInput = false, dry = true, job = false;
};

auto changeSchema() {
    auto guard = [](const char* text) { return hashArg(text); };
    auto target =
        schema::object<Target>("music_score_ref")
            .field("item", &Target::item, idArg("it", "The generated active take of this item."))
            .field("automation_item", &Target::automation,
                   idArg("ai", "A generated automation drawing."))
            .field("expect_hash", &Target::hash, guard("The recipe_hash returned by music.list."))
            .field("expect_midi_hash", &Target::midi,
                   guard("Required on MIDI. Give midi_hash to keep the current piano-roll edits."))
            .field("expect_input_hash", &Target::input,
                   guard("Required with refresh_input. Give input.current_hash from music.list."))
            .field("expect_part_hash", &Target::part,
                   guard("Required with refresh_part. Give part.current_hash from music.list."))
            .build();
    return schema::object<Change>("music_revise")
        .field("scores", &Change::scores,
               schema::arrayOf(target).minItems(1).maxItems(32).doc(
                   "Explicit destinations in reply order. Each must occur once."))
        .field(
            "patch", &Change::patch,
            schema::arrayOf(replacementSchema())
                .minItems(1)
                .maxItems(32)
                .doc("Apply these replacements to each source. Preserve player-adjusted controls."))
        .field("controls", &Change::controls,
               schema::mapOf<double>(schema::number())
                   .doc("Set these values on every score, including previously adjusted controls."))
        .field("refresh_input", &Change::refreshInput,
               schema::boolean().doc("Read each score's original audio item again."))
        .defaultValue(false)
        .field("refresh_part", &Change::refresh,
               schema::boolean().doc("Read each score's original MIDI item again."))
        .defaultValue(false)
        .field("dry_run", &Change::dry,
               schema::boolean().doc(
                   "Check all scores without rendering. Set false to write them together."))
        .defaultValue(true)
        .field(
            "job", &Change::job,
            schema::boolean().doc("Return a cancellable background job. Recommended for writes."))
        .defaultValue(false)
        .build();
}

struct Entry {
    std::size_t index;
    ScoreSpec args;
    std::optional<Request> work;
    std::optional<Error> error;
    Value row = Value::object();
    std::optional<CurveCommit> curve;
    std::optional<Performance> performance;
    std::vector<std::size_t> answers;

    explicit Entry(std::size_t i) : index(i) {}
    Operation operation() const { return args.item() ? Operation::Write : Operation::Automate; }
    Error locate(Error issue) const {
        if (issue.path.starts_with("/args/")) issue.path.erase(0, 5);
        issue.path =
            "/scores/" + std::to_string(index) + (issue.path.starts_with('/') ? issue.path : "");
        issue.message = (args.item() ? args.item()->item : args.automation()->automation) + " — " +
                        issue.message;
        return issue;
    }
    const model::MusicRecipe& saved() const {
        const auto& s = work->snapshot;
        if (work->lane) return *s.autoItems.find(*work->lane->item)->music;
        return *s.takes.find(*work->previous)->music;
    }
};
// The transaction holds all of its new audio until commit. 32 million
// stereo float frames leave room for the WAV headers under 256 MiB.
constexpr std::int64_t kGroupFrames = 32000000;
struct Revision {
    bool dry = true;
    std::vector<Entry> entries;
    std::int64_t frames = 0;
    std::int64_t work = 0;
    // Raised to the longest take a score's profile allows, so one Extended
    // score of the maximum length can be revised (ADR-0154). Each larger-
    // profile row keeps its WAV in the shared pool until commit
    // (Performance::hold). Rows render one at a time, so the files held
    // before a row and that row's encoding peak stay within the peak of one
    // take of frameCap frames, which publicationMemory() shows fits the pool.
    std::int64_t frameCap = kGroupFrames;
};

// Only the model thread resolves destinations. Do this for all rows in
// one dispatcher turn. A typo in one score should not hide the next one.
Status resolve(EngineApp& host, const Change& change, const std::shared_ptr<InputCache>& inputs,
               const std::set<std::string>& targets, Entry& e) {
    const auto& ref = change.scores[e.index];
    ScoreSpec options;
    options.destination = e.args.destination;
    options.expectHash = ref.hash;
    options.patch = change.patch;
    options.controls = change.controls;
    // Each score keeps the profile its take was written under, which needs a job
    // when it is larger than interactive (ADR-0154).
    options.job = change.job;
    if (change.refreshInput != ref.input.has_value())
        return Error("music.input", "refresh_input and expect_input_hash go together",
                     "/expect_input_hash",
                     change.refreshInput ? "give input.current_hash from music.list"
                                         : "omit expect_input_hash to keep the saved recording");
    options.refreshInput = change.refreshInput;
    e.args.expectInputHash = ref.input;
    auto work = request(host, std::move(options), e.operation());
    if (!work) {
        auto issue = work.error();
        if (change.refreshInput && issue.path == "/input") issue.path = "/expect_input_hash";
        return issue;
    }
    work->inputCache = inputs;
    e.work = std::move(*work);
    auto& selected = *e.work;
    const auto& saved = e.saved();
    const auto* take =
        selected.previous ? selected.snapshot.takes.find(*selected.previous) : nullptr;
    const bool midi = take && selected.snapshot.midi.find(*take->source);
    e.row["kind"] = selected.lane ? "automation" : midi ? "midi" : "audio";
    if (selected.profile != music::Profile::Interactive)
        e.row["profile"] = std::string(music::profileName(selected.profile));
    e.row["before"] = Value::object();
    for (const auto& c : saved.controls) e.row["before"][c.name] = c.value;
    if (midi != ref.midi.has_value())
        return Error(
            "music.edits",
            midi ? "a MIDI score needs its current notes guarded" : "this score has no MIDI notes",
            "/expect_midi_hash", midi ? "give midi_hash from music.list" : "omit expect_midi_hash");
    if (midi) {
        e.args.expectMidiHash = ref.midi;
        e.args.edits = "keep";
    }
    if (const auto& input = selected.recipe.input) {
        auto info = describeInput(selected.snapshot, *input);
        if (input->item && targets.contains(input->item->str())) {
            if (change.refreshInput && input->item == selected.item)
                return Error("music.input", "this score reads an earlier take of itself",
                             "/expect_input_hash",
                             "use music.write with input set to this item's ID to sample its "
                             "current output again, or choose a different audio item");
            if (change.refreshInput)
                return Error("music.input", "the audio source is also being revised",
                             "/expect_input_hash",
                             "finish revising the recording before refreshing its answers");
            // A check does not render audio, so the future recording
            // cannot be compared until every output is written.
            info["status"] = "pending";
            info.asObject().erase("current_hash");
        }
        e.row["input"] = std::move(info);
    }
    if (change.refresh != ref.part.has_value())
        return Error("music.part", "refresh_part and expect_part_hash go together",
                     "/expect_part_hash",
                     change.refresh ? "give part.current_hash from music.list"
                                    : "omit expect_part_hash to keep the stored part");
    if (change.refresh) {
        if (!saved.part)
            return Error("music.part", "no saved MIDI part", "/expect_part_hash",
                         "bind a MIDI item to this score before refreshing it");
        if (!saved.part->item)
            return Error("music.part", "the saved MIDI part has no source item on this branch",
                         "/expect_part_hash", "choose a MIDI item with part to make a new reading");
        const auto id = saved.part->item->str();
        if (targets.contains(id))
            return Error("music.part", "the part is also being revised", "/expect_part_hash",
                         "finish revising the source performance before refreshing its answers");
        SUPPLE_TRY(bindPart(selected, id, false, false));
        e.args.expectPartHash = ref.part;
    }
    return {};
}

Result<Revision> plan(EngineApp& host, const Change& change,
                      const std::shared_ptr<InputCache>& inputs) {
    if (!change.patch && !change.refresh && !change.refreshInput &&
        (!change.controls || change.controls->empty()))
        return Error("music.revise", "choose a change for the selected scores", "/scores",
                     "supply patch, controls, refresh_part or refresh_input");
    std::set<std::string> ids;
    for (std::size_t i = 0; i < change.scores.size(); ++i) {
        const auto& target = change.scores[i];
        if (target.item.has_value() == target.automation.has_value())
            return Error("music.destination", "each score needs one destination",
                         "/scores/" + std::to_string(i), "give item or automation_item");
        const auto& id = target.item ? *target.item : *target.automation;
        if (!ids.insert(id).second)
            return Error("music.destination", "a score is listed twice",
                         "/scores/" + std::to_string(i), "list each score once");
    }
    Revision result;
    result.dry = change.dry;
    result.entries.reserve(change.scores.size());
    for (std::size_t i = 0; i < change.scores.size(); ++i) {
        const auto& ref = change.scores[i];
        auto& e = result.entries.emplace_back(i);
        if (ref.item)
            e.args.destination = ItemTarget{*ref.item};
        else
            e.args.destination = DrawingTarget{*ref.automation};
        if (ref.item)
            e.row["item"] = *ref.item;
        else
            e.row["automation_item"] = *ref.automation;
        auto resolved = resolve(host, change, inputs, ids, e);
        if (!resolved) e.error = e.locate(resolved.error());
        if (e.work)
            result.frameCap = std::max(result.frameCap, music::budgetFor(e.work->profile).frames);
    }
    // A saved part stays frozen even when the same operation revises
    // its source. The check must describe its status after that change.
    for (auto& e : result.entries) {
        if (e.error || !e.work->item || !e.args.expectMidiHash) continue;
        for (const auto& other : result.entries) {
            if (other.error) continue;
            const auto& part = other.work->recipe.part;
            if (part && part->item == e.work->item) e.answers.push_back(other.index);
        }
    }
    return result;
}

using Cancel = std::function<bool()>;
using Progress = std::function<void(double, const std::string&)>;
Status check(Revision& group, Entry& e, const Cancel& cancel) {
    auto& work = *e.work;
    auto program = compileScore(work, e.args, e.operation(), cancel);
    if (!program) return program.error();
    const auto& score = program->score();
    auto dropped = droppedControls(work, score);
    if (dropped.size()) {
        const auto name = dropped.at(0).find("name")->asString();
        e.row["controls_dropped"] = std::move(dropped);
        return Error("music.control", "the change would lose the setting for " + name, "/patch",
                     "keep the control and its range or revise this score separately");
    }
    if (!work.lane && score.midi.has_value() != e.args.expectMidiHash.has_value())
        return Error("music.kind", "the score's output changed kind", "/patch",
                     "keep each score's output kind or use music.write on one item");
    e.row["after"] = Value::object();
    for (const auto& c : score.controls) e.row["after"][c.name] = c.value;
    if (work.partInfo && !e.row.find("part")) e.row["part"] = *work.partInfo;
    if (work.lane) {
        auto curve = drawCurve(work, score);
        if (!curve) return curve.error();
        e.row["points"] = static_cast<std::int64_t>(score.curve.size());
        if (!group.dry) e.curve = std::move(*curve);
    } else if (score.midi) {
        e.row["notes"] = static_cast<std::int64_t>(score.midi->notes.size());
        if (score.edits) {
            const auto& edits = *score.edits;
            e.row["edits"] = Value::object({{"replaced_or_removed", edits.removed},
                                            {"added", edits.added},
                                            {"absorbed", edits.absorbed},
                                            {"code_notes", edits.codeNotes},
                                            {"unchanged", edits.unchanged}});
        }
        if (!group.dry || !e.answers.empty()) {
            auto take = stageTake(work, *program, cancel);
            if (!take) return take.error();
            if (group.dry) {
                model::EditTxn preview(work.snapshot, work.snapshot.version);
                auto placed = putTake(work.snapshot, preview, take->edit);
                if (!placed) return placed.error();
                const auto after = preview.preview();
                for (const auto index : e.answers) {
                    auto& answer = group.entries[index];
                    answer.row["part"] = describePart(after, *answer.work->recipe.part);
                }
            } else
                e.performance = std::move(*take);
        }
    } else {
        // Fit the tempo history, too. A dry run should spot a song with
        // more tempo changes than a score can carry.
        auto proposed = work.recipe;
        SUPPLE_TRY(rememberTempo(proposed, *work.snapshot.timeMap, work.position));
        e.row["frames"] = score.frames;
        e.row["node_samples"] = static_cast<std::int64_t>(score.work);
        group.work += static_cast<std::int64_t>(score.work);
        group.frames += score.frames;
        if (group.frames > group.frameCap)
            return Error(
                "music.limit",
                "the selected audio exceeds " + std::to_string(group.frameCap) + " stereo frames",
                "/item", "revise fewer or shorter sections together");
    }
    return {};
}

Value report(Revision& group) {
    bool ready = true;
    auto rows = Value::array();
    for (auto& e : group.entries) {
        if (e.error) {
            ready = false;
            e.row["error"] = cmd::encodeError(*e.error, cmd::ErrorFormat::Rpc);
        }
        rows.push_back(std::move(e.row));
    }
    return Value::object({{"ready", ready},
                          {"written", group.dry ? 0 : static_cast<int>(group.entries.size())},
                          {"frames", group.frames},
                          {"node_samples", group.work},
                          {"scores", std::move(rows)}});
}

Status generate(Revision& group, const Cancel& cancel = {}, const Progress& progress = {}) {
    const auto total = static_cast<double>(group.entries.size());
    for (auto& e : group.entries) {
        if (progress)
            progress((group.dry ? .95 : .2) * static_cast<double>(e.index) / total,
                     "Checking scores");
        if (cancel && cancel())
            return Error("job.cancelled", "revision cancelled", {}, "try again when ready");
        if (!e.error) {
            auto checked = check(group, e, cancel);
            if (!checked) e.error = e.locate(checked.error());
        }
        if (!group.dry && e.error) return *e.error;
    }
    if (group.dry) return {};
    for (auto& e : group.entries) {
        if (e.curve || e.performance) continue;
        if (progress)
            progress(.2 + .74 * static_cast<double>(e.index) / total, "Rendering " + e.work->name);
        // Compile again against the same immutable inputs, one score
        // at a time. This avoids retaining up to 32 decoded recordings
        // and signal graphs while subsequent scores are checked.
        auto program = compileScore(*e.work, e.args, e.operation(), cancel);
        if (!program) return e.locate(program.error());
        auto performance = stageTake(*e.work, *program, cancel);
        if (!performance) return e.locate(performance.error());
        e.performance = std::move(*performance);
    }
    return {};
}

// A reply can also be a lead. Count each score still answering the older
// sound or performance once, even when it borrows both. Never cascade.
std::int64_t pendingAnswers(const model::Session& song, const Revision& group) {
    std::set<Id> leads;
    for (const auto& e : group.entries)
        if (const auto id = e.work->item) leads.insert(*id);
    if (leads.empty()) return 0;

    PartHashes cache;
    auto pending = [&](Id id, const std::optional<model::MusicRecipe>& recipe) {
        if (!recipe) return false;
        if (const auto& in = recipe->input; in && in->item && in->item != id &&
                                            leads.contains(*in->item) &&
                                            describeInput(song, *in)["status"] == "changed")
            return true;
        const auto& part = recipe->part;
        return part && part->item && part->item != id && leads.contains(*part->item) &&
               describePart(song, *part, false, &cache)["status"] == "changed";
    };
    std::int64_t count = 0;
    for (const auto& item : song.items)
        if (const auto take = item.value->activeTake)
            count += pending(item.id, song.takes.find(*take)->music);
    for (const auto& drawing : song.autoItems) count += pending(drawing.id, drawing.value->music);
    return count;
}

Result<Value> apply(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                    Revision& group) {
    if (group.dry) return report(group);
    // Validate all source snapshots before creating any files. Ordinary
    // commit commands also check locks, overlaps, hashes and media on
    // replay. If any one fails the bus rolls back every previous edit.
    for (const auto& e : group.entries) {
        auto valid = current(host, *e.work);
        if (!valid) return e.locate(valid.error());
    }
    PendingMedia created;
    auto installed = bus.transact("Revise scores", origin, [&]() -> Result<Value> {
        for (auto& e : group.entries) {
            auto& w = *e.work;
            if (e.curve) {
                auto drawing = publishCurve(host, bus, origin, w, *e.curve);
                if (!drawing) return e.locate(drawing.error());
                e.row["recipe_hash"] = (*drawing)["recipe_hash"];
            } else {
                auto& take = *e.performance;
                e.row["recipe_hash"] = recipeHash(take.edit.recipe);
                if (take.edit.midi) e.row["midi_hash"] = midiHash(*take.edit.midi);
                auto made =
                    publish(host, bus, origin, w, std::move(take.edit), take.bytes(), &created);
                if (!made) return e.locate(made.error());
                e.row["take"] = (*made)["take"];
            }
        }
        const auto written = host.view();
        for (auto& e : group.entries) {
            if (const auto& part = e.work->recipe.part)
                e.row["part"] = describePart(written, *part);
            if (const auto& input = e.work->recipe.input)
                e.row["input"] = describeInput(written, *input);
        }
        auto result = report(group);
        result["pending_answers"] = pendingAnswers(written, group);
        return result;
    });
    if (installed) {
        created.files.clear();
        // A client may see the result only after another edit. Identify
        // precisely which step an "Undo update" action should act on.
        (*installed)["version"] = host.head().version;
    }
    return installed;
}

Result<Value> revise(const Change& change, Context& ctx,
                     const std::shared_ptr<InputCache>& inputs) {
    auto& host = app(ctx);
    auto& bus = ctx.service<cmd::Dispatcher>();
    auto group = plan(host, change, inputs);
    if (!group) return group.error();
    if (!change.job) {
        SUPPLE_TRY(generate(*group));
        return apply(host, bus, ctx.origin(), *group);
    }
    auto& jobs = ctx.service<cmd::JobManager>();
    const bool local =
        change.dry && ctx.origin().type == cmd::Origin::Type::Ui && ctx.origin().client == "music";
    const auto id = jobs.create(local ? cmd::JobManager::Retention::Transient
                                      : cmd::JobManager::Retention::Public);
    auto flag = jobs.cancellationFlag(id);
    host.startJob([&host, &bus, &jobs, id, origin = ctx.origin(), flag,
                   group = std::move(*group)](StopToken stop) mutable {
        auto cancel = [&] { return flag->load() || stop.stop_requested(); };
        auto progress = [&](double f, const auto& title) { (void)jobs.progress(id, f, title); };
        auto ok = generate(group, cancel, progress);
        if (cancel()) return;
        if (!ok) {
            (void)jobs.fail(id, ok.error());
            return;
        }
        if (group.dry) {
            (void)jobs.complete(id, report(group));
            return;
        }
        progress(.96, "Updating scores");
        bus.post(
            "music.revise.complete",
            [&host, &bus, &jobs, id, origin, group = std::move(group)]() mutable -> Status {
                if (jobs.cancelled(id)) return {};
                auto result = apply(host, bus, origin, group);
                if (!result) return jobs.fail(id, result.error());
                return jobs.complete(id, *result);
            },
            cmd::Dispatcher::PostKind::Edit);
    });
    return Value::object({{"job", id}});
}
}  // namespace

void registerRevise(cmd::Registry& registry, const std::shared_ptr<InputCache>& inputs) {
    Command<Change, Value> command("music.revise", Kind::Action);
    command.summary = "Check a change across scores or apply it in one undo step.";
    command.description =
        "Pass explicit scores and guards from music.list. Give patch, controls, refresh_part or "
        "refresh_input. "
        "By default check all rows and inspect ready, before, after and any error in scores. "
        "With dry_run=false render and attach every take and drawing together. A stale score, "
        "change of output kind, lost adjusted control or MIDI conflict stops the whole edit. "
        "MIDI always keeps the player's edits. Earlier takes remain available. For large edits "
        "use job=true. Each score keeps the profile its take was written under. A background "
        "or extended score needs job=true. A write counts scores still reading an earlier version "
        "of a revised item "
        "in pending_answers. No automatic updates or links are created.";
    command.args = changeSchema();
    command.tags = {"music", "code"};
    command.examples = {
        {"Catch an outdated recipe before moving a note",
         j(R"json({"scores":[{"item":"it_1","expect_hash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","expect_midi_hash":"sha256:0000000000000000000000000000000000000000000000000000000000000000"}],"patch":[{"old":"60","new":"64"}]})json"),
         Value("<any>"), "song_with_music"}};
    command.run = [inputs](const Change& change, Context& ctx) {
        return revise(change, ctx, inputs);
    };
    registry.add(std::move(command));
}
}  // namespace supple::engine::music_code
