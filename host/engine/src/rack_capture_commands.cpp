// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// rack.capture, which prints what a rack plays, and the commands of the takes it links (rack.md
// §7.3 and §7.4, rack-capture.md, ADR-0156).
#include <algorithm>
#include <filesystem>
#include <set>
#include <tuple>

#include "command_validation.h"
#include "music_hash.h"
#include "rack_capture.h"
#include "rack_links.h"
#include "supple/engine/app.h"
#include "supple/engine/offline.h"
#include "supple/model/schemas.h"
#include "supple/time/timeline.h"

namespace supple::engine {

namespace {

using cmd::Command;
using cmd::Context;
using cmd::Kind;
using json::Value;
using model::Id;
using rack_capture::kSiblingWarning;
using rack_capture::Reading;

struct CaptureArgs {
    std::string rack, track;
    // Notes from pitch and gate (with velocity), or the samples of one port (rack-capture.md).
    std::optional<std::string> pitch, gate, port;
    std::optional<std::string> velocity, notes, name;
    std::optional<double> beats, fromBeat, at, quantize;
    bool async = false, link = false;
};

// Store rendered notes in the edit log so branch replay never renders them again.
struct CaptureCommitArgs {
    Id track;
    model::MidiSource source;
    std::string name;
    double at = 0, beats = 0;
    std::int64_t voices = 0;
    std::vector<std::string> warnings;
    // With link: true (ADR-0156), what the take keeps to render again. Its output_hash is
    // the source's, its fingerprints the snapshot's.
    std::optional<model::RackCapture> link;
};
auto captureCommitSchema() {
    return schema::object<CaptureCommitArgs>("rack_capture_commit_args")
        .field("track", &CaptureCommitArgs::track, model::idSchema())
        .field("source", &CaptureCommitArgs::source, model::schemaOf<model::MidiSource>())
        .field("name", &CaptureCommitArgs::name)
        .field("at", &CaptureCommitArgs::at, schema::number().min(0))
        .field("beats", &CaptureCommitArgs::beats, schema::number().range(.25, 1024))
        .field("voices", &CaptureCommitArgs::voices, schema::integer().range(0, 16))
        .field("warnings", &CaptureCommitArgs::warnings)
        .field("link", &CaptureCommitArgs::link, model::schemaOf<model::RackCapture>())
        .build();
}

// rack.capture with `port` (rack-capture.md): the port's samples as a mono float WAV in the
// project's media folder. The commit stores the written file's reference, so branch replay and
// redo attach the same file and never render again.
struct SignalCommitArgs {
    Id track;
    model::MediaSource media;
    std::string name, signal;
    double at = 0;
    double peak = 0;
    std::vector<std::string> warnings;
    // With link: true (ADR-0156, kind audio), what the take keeps to render again. Its
    // output_hash is the media's file hash, its fingerprints the snapshot's.
    std::optional<model::RackCapture> link;
};
auto signalCommitSchema() {
    return schema::object<SignalCommitArgs>("rack_capture_signal_commit_args")
        .field("track", &SignalCommitArgs::track, model::idSchema())
        .field("media", &SignalCommitArgs::media, model::schemaOf<model::MediaSource>())
        .field("name", &SignalCommitArgs::name)
        .field("signal", &SignalCommitArgs::signal)
        .field("at", &SignalCommitArgs::at, schema::number().min(0))
        .field("peak", &SignalCommitArgs::peak, schema::number().min(0))
        .field("warnings", &SignalCommitArgs::warnings)
        .field("link", &SignalCommitArgs::link, model::schemaOf<model::RackCapture>())
        .build();
}

// Whether an async capture's target changed between its snapshot `s` and now (rack.md §7.3):
// the project or branch, the rack's modules, FX, cables and their automation, the timing map,
// the destination's existence, type and frozen state, and items (with their takes and
// sources) on the destination overlapping [first, last) seconds.
bool captureTargetChanged(EngineApp& e, const model::Session& s, std::uint64_t generation,
                          const std::string& branch, Id rack, Id track, double first, double last) {
    const auto now = e.view();
    bool stale = e.projectGeneration() != generation || e.versions().branch() != branch ||
                 now.racks.find(rack) != s.racks.find(rack) || !now.tracks.find(track) ||
                 now.tracks.find(track)->type != s.tracks.find(track)->type ||
                 now.tracks.find(track)->freeze != s.tracks.find(track)->freeze ||
                 now.project->sampleRate != s.project->sampleRate;
    if (stale) return true;
    // Immutable object identities catch removals, replacements and additions.
    auto same = [](const auto& before, const auto& after, auto selected) {
        for (const auto& entry : before)
            if (selected(entry) && after.find(entry.id) != entry.value.get()) return false;
        for (const auto& entry : after)
            if (selected(entry) && before.find(entry.id) != entry.value.get()) return false;
        return true;
    };
    stale |= !same(s.tempo, now.tempo, [](const auto&) { return true; }) ||
             !same(s.meters, now.meters, [](const auto&) { return true; });
    auto module = [&](Id moduleId) {
        const auto* m = s.modules.find(moduleId);
        if (!m) m = now.modules.find(moduleId);
        return m && m->rack == rack;
    };
    stale |=
        !same(s.modules, now.modules, [&](const auto& entry) { return entry.value->rack == rack; });
    stale |= !same(s.fx, now.fx, [&](const auto& entry) {
        const auto owner = model::moduleOfFx(s, entry.id);
        const auto next = model::moduleOfFx(now, entry.id);
        return (owner && module(*owner)) || (next && module(*next));
    });
    stale |= !same(s.cables, now.cables,
                   [&](const auto& entry) { return module(entry.value->from.object); });
    auto automated = [&](Id envelopeId) {
        for (const auto* state : {&s, &now}) {
            const auto* env = state->envelopes.find(envelopeId);
            if (!env) continue;
            if (module(env->target.object)) return true;
            const auto owner = model::moduleOfFx(*state, env->target.object);
            if (owner && module(*owner)) return true;
        }
        return false;
    };
    stale |=
        !same(s.envelopes, now.envelopes, [&](const auto& entry) { return automated(entry.id); });
    stale |= !same(s.autoItems, now.autoItems,
                   [&](const auto& entry) { return automated(entry.value->envelope); });
    std::set<Id> items, takes, sources;
    auto collect = [&](const model::Session& state) {
        for (const auto& entry : state.items) {
            if (entry.value->track != track) continue;
            const auto span = model::itemSpan(state, *entry.value);
            if (span.startSec >= last || span.endSec <= first) continue;
            items.insert(entry.id);
            for (Id take : entry.value->takes) {
                takes.insert(take);
                if (const auto* value = state.takes.find(take); value && value->source)
                    sources.insert(*value->source);
            }
        }
    };
    collect(s);
    collect(now);
    stale |= !same(s.items, now.items, [&](const auto& entry) { return items.contains(entry.id); });
    stale |= !same(s.takes, now.takes, [&](const auto& entry) { return takes.contains(entry.id); });
    stale |= !same(s.midi, now.midi, [&](const auto& entry) { return sources.contains(entry.id); });
    stale |=
        !same(s.media, now.media, [&](const auto& entry) { return sources.contains(entry.id); });
    return stale;
}

Error captureStale() {
    return Error("rack.capture_stale", "capture target changed during rendering", "/rack",
                 "submit rack.capture again for the current rack, track and position");
}

// rack.capture with `port` (rack-capture.md): rack_capture::prepareSignal renders the port
// into a pending WAV; the commit attaches it as an item at `at`, linked when asked.
Result<json::Value> captureSignal(const CaptureArgs& a, Context& ctx, const model::Session& s,
                                  Id rack, Id track, double fromBeat, double at, double beats) {
    EngineApp& e = ctx.service<EngineApp>();
    if (a.pitch || a.gate || a.velocity || a.quantize)
        return Error("rack.capture_ports", "port records samples, not notes",
                     a.pitch      ? "/pitch"
                     : a.gate     ? "/gate"
                     : a.velocity ? "/velocity"
                                  : "/quantize",
                     "give port alone for audio or CV, or pitch and gate (no port) for notes");
    rack_capture::SignalSpec spec;
    spec.rack = rack;
    spec.port = *a.port;
    spec.notes = a.notes;
    spec.fromBeat = fromBeat;
    spec.beats = beats;
    OfflineSettings settings;
    auto prepared = rack_capture::prepareSignal(e, s, spec, a.async, settings);
    if (!prepared) return prepared.error();
    auto render = std::move(*prepared);
    // The item's span on the destination, in seconds on the project's sample grid.
    const double rate = s.project->sampleRate;
    const std::int64_t frames =
        time::samplesAt(settings.endSeconds, rate) - time::samplesAt(settings.startSeconds, rate);
    const double placed = static_cast<double>(time::samplesAt(s.timeMap->secondsAt(at), rate));
    const double itemFirst = placed / rate,
                 itemLast = (placed + static_cast<double>(frames)) / rate;
    SUPPLE_TRY(model::checkedBeat(s, s.timeMap->beatAt(itemLast), "/beats"));
    const std::filesystem::path mediaDir = e.mediaDir();
    // On the main thread: the file into the media folder, then one undoable edit.
    auto publish = [&e, modules = settings.modules, s, spec, track, at, link = a.link,
                    name = a.name.value_or(model::rackLabel(s, rack)), mediaDir,
                    &dispatcher = ctx.service<cmd::Dispatcher>(),
                    origin = ctx.origin()](rack_capture::Signal result) -> Result<json::Value> {
        SUPPLE_TRY(rack_capture::publishSignal(result, mediaDir));
        SignalCommitArgs args;
        args.track = track;
        args.media = result.media;
        args.name = name;
        args.signal = result.signal;
        args.at = at;
        args.peak = result.peak;
        args.warnings = result.warnings;
        // A link is fingerprinted against the snapshot the samples were rendered from.
        if (link)
            args.link =
                rack_capture::signalLink(*modules, s, spec, result.media.hash, std::nullopt);
        auto done = dispatcher.transact("rack.capture", origin, [&]() {
            return dispatcher.execute(
                {"rack.capture.signal.commit", signalCommitSchema().encode(args), origin});
        });
        if (done) rack_capture::keepSignal(e, result.file);
        return done;
    };
    if (!a.async) {
        auto rendered = render(settings);
        if (!rendered) return rendered.error();
        return publish(std::move(*rendered));
    }
    auto& jobs = ctx.service<cmd::JobManager>();
    auto& dispatcher = ctx.service<cmd::Dispatcher>();
    const auto job = jobs.create();
    const auto generation = e.projectGeneration();
    const auto branch = e.versions().branch();
    settings.cancelFlag = jobs.cancellationFlag(job);
    settings.progressFlag = jobs.progressFlag(job);
    e.startJob([&e, &jobs, &dispatcher, job, generation, branch, s, rack, track, itemFirst,
                itemLast, mediaDir, settings, render = std::move(render),
                publish = std::move(publish)](StopToken stop) mutable {
        settings.stopToken = stop;
        auto rendered = render(settings);
        if (!rendered) {
            if (!jobs.cancelled(job)) (void)jobs.fail(job, rendered.error());
            return;
        }
        dispatcher.post(
            "rack.capture.complete",
            [&e, &jobs, job, generation, branch, s, rack, track, itemFirst, itemLast, mediaDir,
             rendered = std::move(*rendered), publish = std::move(publish)]() mutable -> Status {
                if (jobs.cancelled(job)) return {};
                if (e.mediaDir() != mediaDir || captureTargetChanged(e, s, generation, branch, rack,
                                                                     track, itemFirst, itemLast))
                    return jobs.fail(job, captureStale());
                auto done = publish(std::move(rendered));
                if (!done) return jobs.fail(job, done.error());
                return jobs.complete(job, std::move(*done));
            },
            cmd::Dispatcher::PostKind::Edit);
    });
    return json::Value::object({{"job", job}});
}

// --- rack.capture.links ---------------------------------------------------------------------

struct LinksArgs {
    std::optional<std::string> rack, track;
};

// --- refresh and detach: which take --------------------------------------------------------

struct TakeRef {
    std::optional<std::string> item, take;
};

template <class Ref>
Result<Id> linkedTake(const model::Session& s, const Ref& a) {
    if (a.item.has_value() == a.take.has_value())
        return Error("rack.capture_missing", "name the item or the take",
                     a.item ? "/take" : "/item",
                     "pass item (its active take) or take, from rack.capture.links");
    if (a.item) {
        const auto id = Id::parse(*a.item);
        const model::Item* item = id ? s.items.find(*id) : nullptr;
        if (!item) return Error("item.unknown", "no item " + *a.item, "/item", "see item.list");
        if (!item->activeTake || !s.takes.find(*item->activeTake)->rackCapture)
            return Error("rack.capture_missing",
                         *a.item + "'s active take has no rack capture link", "/item",
                         "rack.capture.links lists the linked takes");
        return *item->activeTake;
    }
    const auto id = Id::parse(*a.take);
    const model::Take* take = id && id->kind == model::Kind::Take ? s.takes.find(*id) : nullptr;
    if (!take) return Error("take.unknown", "no take " + *a.take, "/take", "see item.get");
    if (!take->rackCapture)
        return Error("rack.capture_missing", *a.take + " has no rack capture link", "/take",
                     "rack.capture.links lists the linked takes");
    return *id;
}

struct RefreshArgs {
    std::optional<std::string> item, take;
    bool discardEdits = false, async = false;
    std::optional<std::string> expectHash;
};

// The internal edit a refresh posts: the notes it rendered (midi) or the file it wrote (audio),
// stored in the edit log so branch replay and redo never render again, and the state they were
// rendered from.
struct RefreshCommit {
    Id take;
    std::optional<model::MidiSource> source;
    std::optional<model::MediaSource> media;
    std::optional<std::string> signal;
    double peak = 0;
    model::RackCapture link;
    std::string expect;
    std::int64_t voices = 0;
    bool discarded = false;
    std::vector<std::string> warnings;
};
const auto& refreshCommitSchema() {
    static const auto schema =
        schema::object<RefreshCommit>("rack_capture_refresh_commit_args")
            .field("take", &RefreshCommit::take, model::idSchema())
            .field("source", &RefreshCommit::source, model::schemaOf<model::MidiSource>())
            .field("media", &RefreshCommit::media, model::schemaOf<model::MediaSource>())
            .field("signal", &RefreshCommit::signal)
            .field("peak", &RefreshCommit::peak, schema::number().min(0))
            .field("link", &RefreshCommit::link, model::schemaOf<model::RackCapture>())
            .field("expect", &RefreshCommit::expect, music_code::hashArg("state_hash"))
            .field("voices", &RefreshCommit::voices, schema::integer().range(0, 16))
            .field("discarded", &RefreshCommit::discarded)
            .field("warnings", &RefreshCommit::warnings)
            .build();
    return schema;
}

Error stale() {
    return Error("rack.capture_stale", "the linked take, its rack or what it hears changed",
                 "/take", "read rack.capture.links again and refresh with its state_hash");
}

// The refresh's checks, against the state now: the link reads and may be rendered. The take
// must be editable (unlocked, not frozen); hand edits are kept unless discarded.
Result<Reading> refreshable(EngineApp& e, const model::Session& s, Id take, bool discardEdits) {
    const model::TakeOwners owners(s);
    SUPPLE_TRY(checkUnlockedTake(s, take, "/take"));
    auto r = rack_capture::read(e, s, owners, take);
    if (r.unsupported)
        return Error("rack.capture_unsupported",
                     "this build cannot render a " + r.link->kind + " rack capture", "/take",
                     "rack.capture.detach keeps what the take holds");
    if (r.missing)
        return Error("rack.capture_broken", "the link cannot render: " + r.missingWhy, "/take",
                     "rack.capture.detach keeps the notes; capture again from the current rack");
    if (r.edited && !discardEdits)
        return Error("rack.capture_edited",
                     r.link->kind == "audio" ? "the take's samples were replaced since the capture"
                                             : "the take's notes were edited since the capture",
                     "/discard_edits",
                     "rack.capture.detach keeps the edits; discard_edits:true replaces them");
    return r;
}

// A render that cannot start because the rack or a port is gone: the link is broken.
Error broken(Error err) {
    if (err.code == "rack.port" || err.code == "rack.unknown")
        return Error("rack.capture_broken", err.message, "/take",
                     "rack.capture.detach keeps the take as it is");
    return err;
}

// Runs a refresh's render now, or as a job whose result is published on the main thread.
// `mediaDir`: an audio refresh's media folder, which a save-as meanwhile makes stale.
template <class Render, class Publish>
Result<Value> finish(const RefreshArgs& a, Context& ctx, OfflineSettings settings, Render render,
                     Publish publish, std::optional<std::filesystem::path> mediaDir) {
    EngineApp& e = ctx.service<EngineApp>();
    if (!a.async) {
        auto rendered = render(settings);
        if (!rendered) return rendered.error();
        return publish(std::move(*rendered));
    }
    auto& jobs = ctx.service<cmd::JobManager>();
    auto& dispatcher = ctx.service<cmd::Dispatcher>();
    const auto job = jobs.create();
    const auto generation = e.projectGeneration();
    const auto branch = e.versions().branch();
    settings.cancelFlag = jobs.cancellationFlag(job);
    settings.progressFlag = jobs.progressFlag(job);
    e.startJob([&e, &jobs, &dispatcher, job, generation, branch, settings, mediaDir,
                render = std::move(render), publish = std::move(publish)](StopToken stop) mutable {
        settings.stopToken = stop;
        auto rendered = render(settings);
        if (!rendered) {
            if (!jobs.cancelled(job)) (void)jobs.fail(job, rendered.error());
            return;
        }
        dispatcher.post(
            "rack.capture.refresh.complete",
            [&e, &jobs, job, generation, branch, mediaDir, rendered = std::move(*rendered),
             publish = std::move(publish)]() mutable -> Status {
                if (jobs.cancelled(job)) return {};
                // The commit compares the state hash; a project, branch or media folder change
                // is stale whatever it holds. A dropped audio render removes its file.
                if (e.projectGeneration() != generation || e.versions().branch() != branch ||
                    (mediaDir && e.mediaDir() != *mediaDir))
                    return jobs.fail(job, stale());
                auto done = publish(std::move(rendered));
                if (!done) return jobs.fail(job, done.error());
                return jobs.complete(job, std::move(*done));
            },
            cmd::Dispatcher::PostKind::Edit);
    });
    return Value::object({{"job", job}});
}

// An audio link's refresh (rack-capture.md "Linked captures"): the port's samples rendered
// again into a new file, which the commit gives the same take in place of its media source.
Result<Value> refreshSignal(const RefreshArgs& a, Context& ctx, const model::Session& s, Id take,
                            const Reading& reading) {
    EngineApp& e = ctx.service<EngineApp>();
    auto spec = rack_capture::signalSpecOf(*reading.link);
    spec.silence = reading.item;
    OfflineSettings settings;
    auto prepared = rack_capture::prepareSignal(e, s, spec, a.async, settings);
    if (!prepared) return broken(std::move(prepared).error());
    const std::filesystem::path mediaDir = e.mediaDir();
    auto publish = [&e, modules = settings.modules, s, spec, take, item = reading.item,
                    expect = reading.stateHash, edited = reading.edited, mediaDir,
                    &dispatcher = ctx.service<cmd::Dispatcher>(),
                    origin = ctx.origin()](rack_capture::Signal result) -> Result<Value> {
        SUPPLE_TRY(rack_capture::publishSignal(result, mediaDir));
        RefreshCommit args;
        args.take = take;
        args.link = rack_capture::signalLink(*modules, s, spec, result.media.hash, item);
        args.media = result.media;
        args.signal = result.signal;
        args.peak = result.peak;
        args.expect = expect;
        args.discarded = edited;
        args.warnings = result.warnings;
        auto done = dispatcher.transact("rack.capture.refresh", origin, [&]() {
            return dispatcher.execute(
                {"rack.capture.refresh.commit", refreshCommitSchema().encode(args), origin});
        });
        // Kept for undo and redo; removed if a batch or script it joined rolls back. A refused
        // commit drops the file with `result`.
        if (done) rack_capture::keepSignal(e, result.file);
        return done;
    };
    return finish(a, ctx, std::move(settings), std::move(*prepared), std::move(publish), mediaDir);
}

}  // namespace

// rack.capture (rack.md §7.3): a rack's notes, printed as a MIDI item.
void registerRackCapture(cmd::Registry& registry) {
    {
        Command<CaptureCommitArgs, json::Value> commit("rack.capture.commit", Kind::Edit,
                                                       cmd::Exposure::Internal);
        commit.summary = "Attach a rack capture's rendered MIDI notes.";
        commit.args = captureCommitSchema();
        commit.run = [](const CaptureCommitArgs& a, Context& ctx) -> Result<json::Value> {
            auto& e = ctx.service<EngineApp>();
            const auto s = e.view();
            const auto* track = s.tracks.find(a.track);
            if (!track || track->type != model::StripType::Channel)
                return Error("rack.capture_stale", "capture destination is unavailable", "/track",
                             "submit rack.capture again onto an existing channel");
            SUPPLE_TRY(model::checkedBeat(s, a.at + a.beats, "/at"));
            model::EditTxn& t = e.txn();
            model::MidiSource src;
            src = a.source;
            src.musicBase.reset();  // a rack capture has no music recipe
            const Id mi = t.create(std::move(src));
            model::Take take;
            take.name = a.name;
            take.source = mi;
            take.rackCapture = a.link;
            const Id tk = t.create(std::move(take));
            model::Item item;
            item.track = a.track;
            model::placeItem(s, item, a.at, a.beats);
            item.takes = {tk};
            item.activeTake = tk;
            const Id it = t.create(std::move(item));
            auto out = json::Value::object(
                {{"item", it.str()},
                 {"take", tk.str()},
                 {"source", mi.str()},
                 {"position", a.at},
                 {"length", a.beats},
                 {"notes", static_cast<std::int64_t>(a.source.sequence.notes.size())},
                 {"voices", a.voices}});
            if (a.link) out["linked"] = true;
            if (!a.warnings.empty()) {
                out["warnings"] = json::Value::array();
                for (const auto& warning : a.warnings) out["warnings"].push_back(warning);
            }
            return out;
        };
        addChecked(registry, std::move(commit));
    }
    {
        Command<SignalCommitArgs, json::Value> commit("rack.capture.signal.commit", Kind::Edit,
                                                      cmd::Exposure::Internal);
        commit.summary = "Attach a rack capture's rendered port samples as an audio item.";
        commit.args = signalCommitSchema();
        commit.run = [](const SignalCommitArgs& a, Context& ctx) -> Result<json::Value> {
            auto& e = ctx.service<EngineApp>();
            const auto s = e.view();
            const auto* track = s.tracks.find(a.track);
            if (!track)
                return Error("rack.capture_stale", "capture destination is unavailable", "/track",
                             "submit rack.capture again onto an existing track");
            SUPPLE_TRY(checkItemTrack(s, a.track, {}, "/track"));
            SUPPLE_TRY(rack_capture::checkSignalMedia(e, s, a.media, "/media"));
            const double rate = s.project->sampleRate;
            const double placed =
                static_cast<double>(time::samplesAt(s.timeMap->secondsAt(a.at), rate));
            const double first = placed / rate;
            const double last = (placed + static_cast<double>(a.media.frames)) / rate;
            SUPPLE_TRY(model::checkedBeat(s, s.timeMap->beatAt(last), "/at"));
            model::EditTxn& t = e.txn();
            const Id src = t.create(a.media);
            model::Take take;
            take.name = a.name;
            take.source = src;
            take.rackCapture = a.link;
            const Id tk = t.create(std::move(take));
            model::Item item;
            item.track = a.track;
            model::placeItemSeconds(s, item, first, last);
            item.takes = {tk};
            item.activeTake = tk;
            const Id it = t.create(std::move(item));
            auto out = json::Value::object({{"item", it.str()},
                                            {"take", tk.str()},
                                            {"source", src.str()},
                                            {"position", a.at},
                                            {"length", s.timeMap->beatAt(last) - a.at},
                                            {"signal", a.signal},
                                            {"frames", a.media.frames},
                                            {"sample_rate", rate},
                                            {"channels", static_cast<std::int64_t>(1)},
                                            {"peak", a.peak}});
            if (a.link) out["linked"] = true;
            if (!a.warnings.empty()) {
                out["warnings"] = json::Value::array();
                for (const auto& warning : a.warnings) out["warnings"].push_back(warning);
            }
            return out;
        };
        addChecked(registry, std::move(commit));
    }

    Command<CaptureArgs, json::Value> c("rack.capture", Kind::Action);
    c.summary = "Record a rack's notes as a MIDI item, or a port's samples as an audio item.";
    c.description =
        "Renders the project offline from from_beat (default 0) for beats (default 16, at most "
        "1024) and writes the notes that the pitch and gate outputs (\"mo_N.<output>\", poly: "
        "a note per voice) play as a MIDI item on track at at (default from_beat): a gate's "
        "rise starts a note at the pitch then (round(60 + 12 x pitch)), its fall ends it. "
        "velocity: an output (0..1) read at each rise; default 96. quantize: a grid in beats "
        "(0.25 = sixteenths) for starts and lengths. Or port (instead of pitch and gate): any "
        "output, audio or CV, recorded sample for sample at the project rate, as heard at "
        "unity playrate (a poly cable's voices summed) into a mono 32-bit float WAV and an "
        "audio item placed on the sample grid, ready for music input and buffer.input; at most "
        "12000000 frames. notes: notation the rack's Notes modules "
        "play, as rack.probe takes it. The rack is not changed; edit the notes with midi.edit, "
        "or play them through any instrument. async:true returns {job}; rendering uses a snapshot, "
        "cancellation leaves the project unchanged, and completion adds one undo step. A changed "
        "rack graph or automation, destination type/frozen state or overlapping items, timing, "
        "or project fails with rack.capture_stale; submit again. Destination fader moves and "
        "unrelated item edits are allowed. Notes MIDI and incoming In routes are snapshotted. "
        "link:true (notes or port) keeps the take linked to the rack: rack.capture.links says "
        "when the rack or what it hears changed (stale) or the notes or samples were edited, "
        "rack.capture.refresh renders it again into the same take in one undo step, and "
        "rack.capture.detach keeps the take and drops the link.";
    c.tags = {"rack", "modular", "midi"};
    c.args = schema::object<CaptureArgs>("rack_capture_args")
                 .field("async", &CaptureArgs::async)
                 .defaultValue(false)
                 .field("link", &CaptureArgs::link,
                        schema::boolean().doc(
                            "Keep the take, MIDI or audio, linked to the rack (ADR-0156)."))
                 .defaultValue(false)
                 .field("rack", &CaptureArgs::rack,
                        schema::string().pattern("^rk_[0-9]+$", "Rack id").doc("Rack id"))
                 .field("pitch", &CaptureArgs::pitch,
                        schema::string().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port"))
                 .field("gate", &CaptureArgs::gate,
                        schema::string().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port"))
                 .field("port", &CaptureArgs::port,
                        schema::string().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port"))
                 .field("velocity", &CaptureArgs::velocity,
                        schema::string().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port"))
                 .field("track", &CaptureArgs::track,
                        schema::string().pattern("^tr_[0-9]+$", "Track id").doc("Track id"))
                 .field("beats", &CaptureArgs::beats, schema::number().range(0.25, 1024))
                 .field("from_beat", &CaptureArgs::fromBeat, schema::number().min(0))
                 .field("at", &CaptureArgs::at, schema::number().min(0))
                 .field("quantize", &CaptureArgs::quantize, schema::number().range(1.0 / 64, 4))
                 .field("notes", &CaptureArgs::notes, schema::string().minLength(1))
                 .field("name", &CaptureArgs::name)
                 .build();
    c.errors = {{"rack.unknown", "no such rack", "rack.list"},
                {"rack.port", "not an output of a module in the rack", "rack.get lists them"},
                {"rack.capture", "the render is too long", "capture at most 600 seconds"},
                {"rack.capture_ports", "neither port nor pitch and gate, or both",
                 "give port alone, or pitch and gate"},
                {"rack.capture_size", "a port capture over 12000000 frames",
                 "capture fewer beats, in several parts"},
                {"rack.capture_media", "the capture's file could not be written or has changed",
                 "check the media folder, or capture again"},
                {"rack.capture_stale", "capture target changed during rendering",
                 "submit rack.capture again for the current rack, track and position"}};
    c.examples = {{"Print a chord the rack plays to a MIDI item on the second track",
                   j(R"({"rack": "rk_1", "pitch": "mo_2.pitch", "gate": "mo_2.gate",
               "track": "tr_2", "beats": 4, "notes": "voice v; 1: [C4 E4 G4]:h r:h"})"),
                   j(R"({"item": "<any>", "take": "<any>", "source": "<any>", "position": 0.0,
               "length": 4.0, "notes": 3, "voices": 3})"),
                   "song_with_rack_preset"},
                  {"Record the rack's Out signal as an audio item for buffer.input",
                   j(R"({"rack": "rk_1", "port": "mo_2.gate", "track": "tr_2", "beats": 4,
               "notes": "voice v; 1: C4:h r:h"})"),
                   j(R"({"item": "<any>", "take": "<any>", "source": "<any>", "position": 0.0,
               "length": "<any>", "signal": "gate", "frames": "<any>", "sample_rate": "<any>",
               "channels": 1, "peak": 1.0})"),
                   "song_with_rack_preset"}};
    c.run = [](const CaptureArgs& a, Context& ctx) -> Result<json::Value> {
        EngineApp& e = ctx.service<EngineApp>();
        if (a.async && e.history().open())
            return Error(
                "batch.not_transactional", "async capture cannot start inside a transaction",
                "/async",
                "run rack.capture with async:true outside the batch or script transaction");
        const model::Session s = e.view();
        const auto rack = Id::parse(a.rack);
        if (!rack || !s.racks.contains(*rack))
            return Error("rack.unknown", "no rack " + a.rack, "/rack", "rack.list");
        const auto track = Id::parse(a.track);
        const model::Track* to = track ? s.tracks.find(*track) : nullptr;
        if (!to) return Error("tr.unknown", "no track " + a.track, "/track", "see track.list");
        SUPPLE_TRY(checkItemTrack(s, *track, {}, "/track"));
        if (!a.port && (!a.pitch || !a.gate))
            return Error("rack.capture_ports", "give port, or pitch and gate",
                         a.pitch ? "/gate" : "/pitch",
                         "pitch and gate write notes; port alone writes an output's samples");
        if (!a.port && to->type == model::StripType::Master)
            return Error("track.strip_type", "a master holds audio items only", "/track",
                         "capture onto a channel");
        const double fromBeat = a.fromBeat.value_or(0.0), at = a.at.value_or(fromBeat);
        const double beats = a.beats.value_or(16.0);
        SUPPLE_TRY(model::checkedBeat(s, at + beats, "/beats"));
        if (a.port) {
            const double start = s.timeMap->secondsAt(fromBeat);
            const double seconds = s.timeMap->secondsAt(fromBeat + beats) - start;
            if (seconds > 600)
                return Error(
                    "rack.capture",
                    "the capture lasts " + std::to_string(static_cast<int>(seconds)) + " seconds",
                    "/beats", "capture at most 600 seconds at a time");
            return captureSignal(a, ctx, s, *rack, *track, fromBeat, at, beats);
        }
        rack_capture::Spec spec;
        spec.rack = *rack;
        spec.pitch = *a.pitch;
        spec.gate = *a.gate;
        spec.velocity = a.velocity;
        spec.notes = a.notes;
        spec.fromBeat = fromBeat;
        spec.beats = beats;
        spec.quantize = a.quantize;
        OfflineSettings settings;
        auto prepared = rack_capture::prepare(e, s, spec, a.async, settings);
        if (!prepared) return prepared.error();
        auto render = std::move(*prepared);
        auto publish = [modules = settings.modules, s, a, spec, rack = *rack, track = *track, at,
                        beats, &dispatcher = ctx.service<cmd::Dispatcher>(),
                        origin = ctx.origin()](rack_capture::Notes result) -> Result<json::Value> {
            CaptureCommitArgs args;
            args.track = track;
            // A link is fingerprinted against the snapshot the notes were rendered from.
            if (a.link)
                args.link = rack_capture::link(*modules, s, spec, result.sequence, std::nullopt);
            args.source.sequence = std::move(result.sequence);
            args.name = a.name.value_or(model::rackLabel(s, rack));
            args.at = at;
            args.beats = beats;
            args.voices = result.voices;
            args.warnings = std::move(result.warnings);
            return dispatcher.transact("rack.capture", origin, [&]() {
                return dispatcher.execute(
                    {"rack.capture.commit", captureCommitSchema().encode(args), origin});
            });
        };
        if (!a.async) {
            auto rendered = render(settings);
            if (!rendered) return rendered.error();
            return publish(std::move(*rendered));
        }
        auto& jobs = ctx.service<cmd::JobManager>();
        auto& dispatcher = ctx.service<cmd::Dispatcher>();
        const auto job = jobs.create();
        const auto generation = e.projectGeneration();
        const auto branch = e.versions().branch();
        settings.cancelFlag = jobs.cancellationFlag(job);
        settings.progressFlag = jobs.progressFlag(job);
        e.startJob([&e, &jobs, &dispatcher, job, generation, branch, s, rack = *rack,
                    track = *track, at, beats, origin = ctx.origin(), settings,
                    render = std::move(render),
                    publish = std::move(publish)](StopToken stop) mutable {
            settings.stopToken = stop;
            auto rendered = render(settings);
            if (!rendered) {
                if (!jobs.cancelled(job)) (void)jobs.fail(job, rendered.error());
                return;
            }
            dispatcher.post(
                "rack.capture.complete",
                [&e, &jobs, job, generation, branch, s, rack, track, at, beats, origin,
                 rendered = std::move(*rendered),
                 publish = std::move(publish)]() mutable -> Status {
                    if (jobs.cancelled(job)) return {};
                    if (captureTargetChanged(e, s, generation, branch, rack, track,
                                             s.timeMap->secondsAt(at),
                                             s.timeMap->secondsAt(at + beats)) ||
                        !model::checkedBeat(e.view(), at + beats, "/at"))
                        return jobs.fail(job, captureStale());
                    auto done = publish(std::move(rendered));
                    if (!done) return jobs.fail(job, done.error());
                    return jobs.complete(job, std::move(*done));
                },
                cmd::Dispatcher::PostKind::Edit);
        });
        return json::Value::object({{"job", job}});
    };
    addChecked(registry, std::move(c));
}

void registerRackLinks(cmd::Registry& registry) {
    {
        Command<LinksArgs, Value> c("rack.capture.links", Kind::Query);
        c.summary = "List takes linked to a rack capture: stale, edited or current.";
        c.description =
            "Lists the takes rack.capture {link:true} wrote that still keep the link, in "
            "arrangement order, then clip takes. status: current; stale when the rack (modules, "
            "plug-ins, cables), their automation, the timing map or master playrate, or what the "
            "rack hears in the window (its Notes tracks' items and routes into it) changed since "
            "the capture (changed names which); edited when the notes (kind midi) or the "
            "samples (kind audio, a port capture) are not the ones it wrote; missing when the "
            "rack or a port is gone. consumers lists what plays or reads the take: scores whose "
            "part or input came from its item (with their status), Notes modules playing its "
            "track, and routes carrying it into a rack. Nothing renders. state_hash guards "
            "rack.capture.refresh.";
        c.tags = {"rack", "modular", "midi", "audio"};
        c.args = schema::object<LinksArgs>("rack_capture_links_args")
                     .field("rack", &LinksArgs::rack,
                            schema::string()
                                .pattern("^rk_[0-9]+$", "Rack id")
                                .doc("Only the takes linked to this rack (gone or not)."))
                     .field("track", &LinksArgs::track,
                            schema::string()
                                .pattern("^tr_[0-9]+$", "Track id")
                                .doc("Only items on this track."))
                     .build();
        c.examples = {{"List the takes a rack's captures wrote", j(R"({"rack": "rk_1"})"),
                       j(R"({"links": [{"take": "tk_1", "item": "it_1", "track": "tr_1",
                       "position": 8.0, "active": true, "name": "<any>", "rack": "rk_1",
                       "kind": "midi", "ports": {"pitch": "mo_2.pitch", "gate": "mo_2.gate"},
                       "from_beat": 0.0, "beats": 2.0, "notes": "voice v; 1: C4:q E4:q r:h",
                       "status": "current", "stale": false, "edited": false, "changed": [],
                       "state_hash": "<any>", "consumers": [{"via": "notes", "rack": "rk_1",
                       "module": "mo_2"}]}]})"),
                       "song_with_rack_link"}};
        c.run = [](const LinksArgs& a, Context& ctx) -> Result<Value> {
            EngineApp& e = ctx.service<EngineApp>();
            const auto s = e.view();
            const model::TakeOwners owners(s);
            music_code::PartHashes parts;
            std::vector<std::tuple<int, double, Id>> order;
            for (const auto& entry : s.takes) {
                const auto& link = entry.value->rackCapture;
                if (!link || (a.rack && link->rack.str() != *a.rack)) continue;
                const auto owner = owners.of(entry.id);
                const model::Item* item =
                    owner && owner->kind == model::Kind::Item ? s.items.find(*owner) : nullptr;
                if (a.track && (!item || item->track.str() != *a.track)) continue;
                order.emplace_back(item ? 0 : 1, item ? model::itemSpan(s, *item).startBeat : 0,
                                   entry.id);
            }
            std::sort(order.begin(), order.end());
            auto out = Value::object({{"links", Value::array()}});
            for (const auto& [kind, position, take] : order)
                out["links"].push_back(
                    rack_capture::describe(s, rack_capture::read(e, s, owners, take), parts));
            return out;
        };
        registry.add(std::move(c));
    }
    {
        Command<RefreshCommit, Value> commit("rack.capture.refresh.commit", Kind::Edit,
                                             cmd::Exposure::Internal);
        commit.summary = "Replace a linked take's notes or samples with a refresh's render.";
        commit.args = refreshCommitSchema();
        commit.run = [](const RefreshCommit& a, Context& ctx) -> Result<Value> {
            auto& e = ctx.service<EngineApp>();
            const auto s = e.view();
            const model::Take* take = s.takes.find(a.take);
            if (!take || !take->rackCapture) return stale();
            auto r = refreshable(e, s, a.take, a.discarded);
            if (!r) return r.error();
            // A branch replay restores the recorded output. Its ids may have been
            // remapped, so the original render-time state hash cannot match.
            if (!e.history().replaying() && r->stateHash != a.expect) return stale();
            const bool audio = a.link.kind == "audio";
            if (audio != (r->link->kind == "audio") || audio != a.media.has_value() ||
                audio == a.source.has_value() || a.link.kind != r->link->kind)
                return stale();
            // The file must be the one the refresh wrote (redo and branch replay read it).
            if (audio) SUPPLE_TRY(rack_capture::checkSignalMedia(e, s, *a.media, "/media"));
            model::EditTxn& t = e.txn();
            const std::optional<Id> old = take->source;
            Id fresh;
            if (audio) {
                fresh = t.create(*a.media);
            } else {
                model::MidiSource notes = *a.source;
                notes.pooled = false;
                notes.musicBase.reset();
                fresh = t.create(std::move(notes));
            }
            t.modify<model::Take>(a.take, [&](model::Take& tk) {
                tk.source = fresh;
                tk.rackCapture = a.link;
            });
            // Notes it replaced go when nothing else plays them; undo brings them back. A media
            // source it replaced stays in the pool and its file on disk, as an item's removal
            // leaves them, so undo and other readers of that file keep it.
            bool shared = false;
            for (const auto& entry : s.takes)
                shared |= entry.id != a.take && entry.value->source == old;
            if (old && !shared && s.midi.contains(*old)) t.remove<model::MidiSource>(*old);
            auto out = Value::object({{"take", a.take.str()}, {"source", fresh.str()}});
            if (audio) {
                out["frames"] = a.media->frames;
                out["sample_rate"] = a.media->sampleRate;
                if (a.signal) out["signal"] = *a.signal;
                out["peak"] = a.peak;
            } else {
                out["notes"] = static_cast<std::int64_t>(a.source->sequence.notes.size());
                out["voices"] = a.voices;
            }
            if (r->item) out["item"] = r->item->str();
            if (a.discarded) out["discarded_edits"] = true;
            if (r->sibling || !a.warnings.empty()) {
                out["warnings"] = Value::array();
                if (r->sibling) out["warnings"].push_back(kSiblingWarning);
                for (const auto& w : a.warnings) out["warnings"].push_back(w);
            }
            return out;
        };
        addChecked(registry, std::move(commit));
    }
    {
        Command<RefreshArgs, Value> c("rack.capture.refresh", Kind::Action);
        c.summary = "Render a linked rack capture again into the same take.";
        c.description =
            "Renders the take's rack capture again with the arguments it was captured with (the "
            "item's active take, or take) and replaces its notes (midi) or its samples (audio: a "
            "new WAV in the media folder, the old file kept for undo) in one undo step; the item "
            "keeps its place and length, and the take keeps its link, now current. Refused with "
            "rack.capture_edited when the take's notes or samples were changed since "
            "(discard_edits:true replaces them; rack.capture.detach keeps them), "
            "rack.capture_broken when the rack or a port "
            "is gone, and rack.capture_stale when expect_hash (a state_hash from "
            "rack.capture.links) no longer matches or the state changes before an async render "
            "completes. The take's own item never plays into the render. Nothing refreshes by "
            "itself. async:true returns {job}, as rack.capture does; a synchronous refresh joins "
            "a batch or script, and its file is removed if that rolls back.";
        c.tags = {"rack", "modular", "midi", "audio"};
        c.args =
            schema::object<RefreshArgs>("rack_capture_refresh_args")
                .field("item", &RefreshArgs::item,
                       schema::string()
                           .pattern("^it_[0-9]+$", "Item id")
                           .doc("The item whose active take is linked."))
                .field("take", &RefreshArgs::take,
                       schema::string().pattern("^tk_[0-9]+$", "Take id").doc("The linked take."))
                .field("discard_edits", &RefreshArgs::discardEdits,
                       schema::boolean().doc("Replace notes or samples changed since the capture."))
                .defaultValue(false)
                .field("expect_hash", &RefreshArgs::expectHash,
                       music_code::hashArg("A state_hash from rack.capture.links."))
                .field("async", &RefreshArgs::async)
                .defaultValue(false)
                .build();
        c.errors = {{"rack.capture_missing", "the take has no rack capture link",
                     "rack.capture.links lists them"},
                    {"rack.capture_edited", "the notes or samples changed since the capture",
                     "rack.capture.detach keeps them; discard_edits:true replaces them"},
                    {"rack.capture_broken", "the rack or a port of the link is gone",
                     "rack.capture.detach keeps the notes"},
                    {"rack.capture_unsupported", "a capture kind this build cannot render",
                     "rack.capture.detach"},
                    {"rack.capture_media", "an audio refresh's file could not be written",
                     "check the media folder, or refresh again"},
                    {"rack.capture_stale", "the link's state changed", "read the links again"}};
        c.examples = {{"Render a linked capture again",
                       j(R"({"item": "it_1", "discard_edits": false})"), Value("<any>"),
                       "song_with_rack_link"}};
        c.run = [](const RefreshArgs& a, Context& ctx) -> Result<Value> {
            EngineApp& e = ctx.service<EngineApp>();
            if (a.async && e.history().open())
                return Error("batch.not_transactional",
                             "async refresh cannot start inside a transaction", "/async",
                             "run rack.capture.refresh with async:true outside the batch");
            const model::Session s = e.view();
            auto take = linkedTake(s, a);
            if (!take) return take.error();
            auto reading = refreshable(e, s, *take, a.discardEdits);
            if (!reading) return reading.error();
            if (a.expectHash && *a.expectHash != reading->stateHash) return stale();
            if (reading->link->kind == "audio") return refreshSignal(a, ctx, s, *take, *reading);
            auto spec = rack_capture::specOf(*reading->link);
            spec.silence = reading->item;
            OfflineSettings settings;
            auto prepared = rack_capture::prepare(e, s, spec, a.async, settings);
            if (!prepared) return broken(std::move(prepared).error());
            auto render = std::move(*prepared);
            auto publish = [modules = settings.modules, s, spec, take = *take, item = reading->item,
                            expect = reading->stateHash, edited = reading->edited,
                            &dispatcher = ctx.service<cmd::Dispatcher>(),
                            origin = ctx.origin()](rack_capture::Notes result) -> Result<Value> {
                RefreshCommit args;
                args.take = take;
                args.link = rack_capture::link(*modules, s, spec, result.sequence, item);
                args.source.emplace().sequence = std::move(result.sequence);
                args.expect = expect;
                args.voices = result.voices;
                args.discarded = edited;
                args.warnings = std::move(result.warnings);
                return dispatcher.transact("rack.capture.refresh", origin, [&]() {
                    return dispatcher.execute({"rack.capture.refresh.commit",
                                               refreshCommitSchema().encode(args), origin});
                });
            };
            return finish(a, ctx, settings, std::move(render), std::move(publish), {});
        };
        addChecked(registry, std::move(c));
    }
    {
        Command<TakeRef, Value> c("rack.capture.detach", Kind::Edit);
        c.summary = "Keep a linked take as it is and drop its rack capture link.";
        c.description =
            "Drops the rack capture link of the item's active take (or take): its notes or "
            "samples stay as they are, the take no longer reads stale or edited, and refresh no "
            "longer applies. "
            "One undo step.";
        c.tags = {"rack", "modular", "midi", "audio"};
        c.args =
            schema::object<TakeRef>("rack_capture_detach_args")
                .field("item", &TakeRef::item,
                       schema::string()
                           .pattern("^it_[0-9]+$", "Item id")
                           .doc("The item whose active take is linked."))
                .field("take", &TakeRef::take,
                       schema::string().pattern("^tk_[0-9]+$", "Take id").doc("The linked take."))
                .build();
        c.errors = {{"rack.capture_missing", "the take has no rack capture link",
                     "rack.capture.links lists them"}};
        c.examples = {{"Keep the notes, forget the rack", j(R"({"item": "it_1"})"), Value("<any>"),
                       "song_with_rack_link"}};
        c.run = [](const TakeRef& a, Context& ctx) -> Result<Value> {
            EngineApp& e = ctx.service<EngineApp>();
            const auto s = e.view();
            auto take = linkedTake(s, a);
            if (!take) return take.error();
            SUPPLE_TRY(checkUnlockedTake(s, *take, "/take"));
            e.txn().modify<model::Take>(*take, [](model::Take& t) { t.rackCapture.reset(); });
            return Value::object({{"take", take->str()}});
        };
        addChecked(registry, std::move(c));
    }
}

}  // namespace supple::engine
