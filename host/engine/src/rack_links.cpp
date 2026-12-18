// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Linked rack captures (rack.md §7.4, ADR-0156): a take rack.capture {link: true} printed keeps
// what renders it again and fingerprints of what it heard. The listing says which links are
// stale (the rack or what it hears changed) or edited (the notes are not the ones it wrote);
// only an explicit refresh renders again, never over hand edits unless asked, in one undo step;
// detach keeps the notes and drops the link.
#include <algorithm>
#include <set>
#include <tuple>

#include "command_validation.h"
#include "music_hash.h"
#include "music_midi.h"
#include "rack_capture.h"
#include "rack_runtime.h"
#include "supple/engine/app.h"
#include "supple/json/write.h"
#include "supple/model/schemas.h"
#include "supple/model/take_owner.h"

namespace supple::engine {

namespace rack_capture {
namespace {

using model::Id;

// The window the link renders, in seconds of `s`.
std::pair<double, double> window(const model::Session& s, const model::RackCapture& link) {
    return {s.timeMap->secondsAt(link.fromBeat), s.timeMap->secondsAt(link.fromBeat + link.beats)};
}

template <class T>
void row(json::Value& rows, Id id, const T& value) {
    json::Value entry = json::Value::array();
    entry.push_back(id.str());
    entry.push_back(model::toJson(value));
    rows.push_back(std::move(entry));
}

std::string digest(const json::Value& rows) {
    return music_code::sha256Text(json::writeCompact(rows));
}

}  // namespace

model::RackCaptureFingerprint fingerprint(const rack::Catalog& catalog, const model::Session& s,
                                          const model::RackCapture& link,
                                          std::optional<Id> except) {
    const Id rack = link.rack;
    std::set<Id> modules, fx, envelopes, notesTracks;
    std::set<std::string> types;
    json::Value graph = json::Value::array(), automation = json::Value::array(),
                timing = json::Value::array(), inputs = json::Value::array();
    if (const auto* r = s.racks.find(rack)) row(graph, rack, *r);
    for (const auto& m : s.modules) {
        if (m.value->rack != rack) continue;
        modules.insert(m.id);
        row(graph, m.id, *m.value);
        // A library edit can change the sound without touching any project object.
        // Carry the source digest once per type, independent of its installation path.
        if (types.insert(m.value->type).second) {
            const auto* entry = catalog.find(m.value->type);
            if (entry && !entry->type->source().empty())
                graph.push_back(music_code::sha256Text(entry->type->source()));
        }
        if (m.value->type == model::kNotesModule)
            notesTracks.insert(m.value->source.value_or(s.racks.find(rack)->track));
    }
    for (const auto& f : s.fx)
        if (const auto owner = model::moduleOfFx(s, f.id); owner && modules.contains(*owner)) {
            fx.insert(f.id);
            row(graph, f.id, *f.value);
        }
    for (const auto& c : s.cables)
        if (modules.contains(c.value->from.object) || modules.contains(c.value->to.object))
            row(graph, c.id, *c.value);
    // Knob and parameter automation of the rack's modules and plug-ins, with its items.
    for (const auto& e : s.envelopes)
        if (modules.contains(e.value->target.object) || fx.contains(e.value->target.object)) {
            envelopes.insert(e.id);
            row(automation, e.id, *e.value);
        }
    // The clock the render keeps: tempo, meters, sample rate and the master playrate.
    for (const auto& t : s.tempo) row(timing, t.id, *t.value);
    for (const auto& m : s.meters) row(timing, m.id, *m.value);
    timing.push_back(s.project->sampleRate);
    timing.push_back(model::toJson(s.project->playrate));
    for (const auto& e : s.envelopes)
        if (e.value->target.object == model::kMaster && e.value->target.param == "playrate") {
            envelopes.insert(e.id);
            row(timing, e.id, *e.value);
        }
    for (const auto& a : s.autoItems)
        if (envelopes.contains(a.value->envelope)) {
            const auto* env = s.envelopes.find(a.value->envelope);
            row(env->target.object == model::kMaster ? timing : automation, a.id, *a.value);
        }
    // What the rack hears in the window: the items its Notes modules play (with the active
    // take and its notes), and the routes into its In modules and into those tracks. The
    // link's own item is never one of its inputs: the capture that wrote it did not hear it.
    const auto [first, last] = window(s, link);
    for (const auto& i : s.items) {
        if (!notesTracks.contains(i.value->track) || i.id == except) continue;
        const auto span = model::itemSpan(s, *i.value);
        if (span.startSec >= last || span.endSec <= first) continue;
        row(inputs, i.id, *i.value);
        if (!i.value->activeTake) continue;
        const auto* take = s.takes.find(*i.value->activeTake);
        if (!take) continue;
        auto heard = *take;
        heard.rackCapture.reset();  // a link's own bookkeeping plays nothing
        row(inputs, *i.value->activeTake, heard);
        if (take->source)
            if (const auto* midi = s.midi.find(*take->source)) {
                model::MidiSource notes{midi->sequence, false};
                row(inputs, *take->source, notes);
            }
    }
    for (const auto& r : s.routes)
        if ((r.value->to.module && modules.contains(*r.value->to.module)) ||
            (r.value->to.track && notesTracks.contains(*r.value->to.track) && r.value->midi))
            row(inputs, r.id, *r.value);
    return {digest(graph), digest(automation), digest(timing), digest(inputs)};
}

Spec specOf(const model::RackCapture& link) {
    Spec spec;
    spec.rack = link.rack;
    const auto port = [&](const char* role) -> std::optional<std::string> {
        const auto found = link.ports.find(role);
        if (found == link.ports.end()) return std::nullopt;
        return found->second;
    };
    spec.pitch = port("pitch").value_or("");
    spec.gate = port("gate").value_or("");
    spec.velocity = port("velocity");
    spec.notes = link.notes;
    spec.fromBeat = link.fromBeat;
    spec.beats = link.beats;
    spec.quantize = link.quantize;
    return spec;
}

model::RackCapture link(const rack::Catalog& catalog, const model::Session& s, const Spec& spec,
                        const midi::Sequence& sequence, std::optional<Id> except) {
    model::RackCapture out;
    out.kind = "midi";
    out.rack = spec.rack;
    out.ports["pitch"] = spec.pitch;
    out.ports["gate"] = spec.gate;
    if (spec.velocity) out.ports["velocity"] = *spec.velocity;
    out.fromBeat = spec.fromBeat;
    out.beats = spec.beats;
    out.quantize = spec.quantize;
    out.notes = spec.notes;
    out.outputHash = music_code::midiHash(sequence);
    out.fingerprint = fingerprint(catalog, s, out, except);
    return out;
}

}  // namespace rack_capture

namespace {

using cmd::Command;
using cmd::Context;
using cmd::Kind;
using json::Value;
using model::Id;

Value j(std::string_view text) { return json::parse(text).value(); }

// A linked take and what it says now.
struct Reading {
    Id take;
    std::optional<Id> item, clip;
    const model::RackCapture* link = nullptr;
    bool unsupported = false, missing = false, edited = false, stale = false;
    std::string missingWhy;
    std::vector<std::string> changed;  // the fingerprints that differ
    model::RackCaptureFingerprint now;
    std::string stateHash;  // what a guarded refresh expects
};

// Whether `port` ("mo_N.key") is still an output of a module in `rack`.
bool outputOf(EngineApp& e, const model::Session& s, Id rack, const std::string& port) {
    const auto end = model::CableEnd::parse(port);
    const model::RackModule* m = end ? s.modules.find(end->object) : nullptr;
    if (!m || m->rack != rack) return false;
    const auto* type = e.modules()->find(m->type);
    return type && type->type->output(end->key) >= 0;
}

Reading read(EngineApp& e, const model::Session& s, const model::TakeOwners& owners, Id take) {
    Reading r;
    r.take = take;
    const auto& tk = *s.takes.find(take);
    r.link = &*tk.rackCapture;
    if (const auto owner = owners.of(take)) {
        if (owner->kind == model::Kind::Item)
            r.item = *owner;
        else
            r.clip = *owner;
    }
    const auto* midi = tk.source ? s.midi.find(*tk.source) : nullptr;
    const std::string current = midi ? music_code::midiHash(*midi) : std::string();
    r.edited = current != r.link->outputHash;
    r.unsupported = r.link->kind != "midi";
    if (!s.racks.contains(r.link->rack)) {
        r.missing = true;
        r.missingWhy = r.link->rack.str() + " is gone";
    } else {
        for (const auto& [role, port] : r.link->ports)
            if (!outputOf(e, s, r.link->rack, port)) {
                r.missing = true;
                r.missingWhy = "the " + role + " port " + port + " is gone";
                break;
            }
    }
    r.now = rack_capture::fingerprint(*e.modules(), s, *r.link, r.item);
    const auto& was = r.link->fingerprint;
    if (r.now.rack != was.rack) r.changed.push_back("rack");
    if (r.now.automation != was.automation) r.changed.push_back("automation");
    if (r.now.timing != was.timing) r.changed.push_back("timing");
    if (r.now.inputs != was.inputs) r.changed.push_back("inputs");
    r.stale = !r.changed.empty();
    auto state = Value::object({{"link", model::toJson(*r.link)},
                                {"rack", r.now.rack},
                                {"automation", r.now.automation},
                                {"timing", r.now.timing},
                                {"inputs", r.now.inputs},
                                {"notes", current},
                                {"take", take.str()}});
    r.stateHash = music_code::sha256Text(json::writeCompact(state));
    return r;
}

const char* statusOf(const Reading& r) {
    return r.unsupported ? "unsupported"
           : r.missing   ? "missing"
           : r.edited    ? "edited"
           : r.stale     ? "stale"
                         : "current";
}

Value describe(const model::Session& s, const Reading& r) {
    const auto& link = *r.link;
    auto out = Value::object({{"take", r.take.str()}});
    if (r.item) {
        const auto& item = *s.items.find(*r.item);
        out["item"] = r.item->str();
        out["track"] = item.track.str();
        out["position"] = model::itemSpan(s, item).startBeat;
        out["active"] = item.activeTake == r.take;
    }
    if (r.clip) out["clip"] = r.clip->str();
    out["name"] = s.takes.find(r.take)->name;
    out["rack"] = link.rack.str();
    out["kind"] = link.kind;
    out["ports"] = Value::object();
    for (const auto& [role, port] : link.ports) out["ports"][role] = port;
    out["from_beat"] = link.fromBeat;
    out["beats"] = link.beats;
    if (link.quantize) out["quantize"] = *link.quantize;
    if (link.notes) out["notes"] = *link.notes;
    out["status"] = statusOf(r);
    out["stale"] = r.stale;
    out["edited"] = r.edited;
    out["changed"] = Value::array();
    for (const auto& c : r.changed) out["changed"].push_back(c);
    if (r.missing) out["missing"] = r.missingWhy;
    out["state_hash"] = r.stateHash;
    return out;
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

// The internal edit a refresh posts: the notes it rendered, stored in the edit log so branch
// replay never renders again, and the state they were rendered from.
struct RefreshCommit {
    Id take;
    model::MidiSource source;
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
    auto r = read(e, s, owners, take);
    if (r.unsupported)
        return Error("rack.capture_unsupported",
                     "this build cannot render a " + r.link->kind + " rack capture", "/take",
                     "rack.capture.detach keeps what the take holds");
    if (r.missing)
        return Error("rack.capture_broken", "the link cannot render: " + r.missingWhy, "/take",
                     "rack.capture.detach keeps the notes; capture again from the current rack");
    if (r.edited && !discardEdits)
        return Error("rack.capture_edited", "the take's notes were edited since the capture",
                     "/discard_edits",
                     "rack.capture.detach keeps the edits; discard_edits:true replaces them");
    return r;
}

}  // namespace

void registerRackLinks(cmd::Registry& registry) {
    {
        Command<LinksArgs, Value> c("rack.capture.links", Kind::Query);
        c.summary = "List takes linked to a rack capture: stale, edited or current.";
        c.description =
            "Lists the takes rack.capture {link:true} wrote that still keep the link, in "
            "arrangement order, then clip takes. status: current; stale when the rack (modules, "
            "plug-ins, cables), their automation, the timing map or master playrate, or what the "
            "rack hears in the window (its Notes tracks' items and routes into it) changed since "
            "the capture (changed names which); edited when the notes are not the ones it wrote; "
            "missing when the rack or a port is gone. Nothing renders. state_hash guards "
            "rack.capture.refresh.";
        c.tags = {"rack", "modular", "midi"};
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
                       "state_hash": "<any>"}]})"),
                       "song_with_rack_link"}};
        c.run = [](const LinksArgs& a, Context& ctx) -> Result<Value> {
            EngineApp& e = ctx.service<EngineApp>();
            const auto s = e.view();
            const model::TakeOwners owners(s);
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
                out["links"].push_back(describe(s, read(e, s, owners, take)));
            return out;
        };
        registry.add(std::move(c));
    }
    {
        Command<RefreshCommit, Value> commit("rack.capture.refresh.commit", Kind::Edit,
                                             cmd::Exposure::Internal);
        commit.summary = "Replace a linked take's notes with a refresh's render.";
        commit.args = refreshCommitSchema();
        commit.run = [](const RefreshCommit& a, Context& ctx) -> Result<Value> {
            auto& e = ctx.service<EngineApp>();
            const auto s = e.view();
            const model::Take* take = s.takes.find(a.take);
            if (!take || !take->rackCapture) return stale();
            auto r = refreshable(e, s, a.take, a.discarded);
            if (!r) return r.error();
            if (r->stateHash != a.expect) return stale();
            model::EditTxn& t = e.txn();
            const Id old = *take->source;
            model::MidiSource notes = a.source;
            notes.pooled = false;
            notes.musicBase.reset();
            const Id fresh = t.create(std::move(notes));
            t.modify<model::Take>(a.take, [&](model::Take& tk) {
                tk.source = fresh;
                tk.rackCapture = a.link;
            });
            // The notes it replaced go when nothing else plays them; undo brings them back.
            bool shared = false;
            for (const auto& entry : s.takes)
                shared |= entry.id != a.take && entry.value->source == old;
            if (!shared) t.remove<model::MidiSource>(old);
            auto out =
                Value::object({{"take", a.take.str()},
                               {"source", fresh.str()},
                               {"notes", static_cast<std::int64_t>(a.source.sequence.notes.size())},
                               {"voices", a.voices}});
            if (r->item) out["item"] = r->item->str();
            if (a.discarded) out["discarded_edits"] = true;
            if (!a.warnings.empty()) {
                out["warnings"] = Value::array();
                for (const auto& w : a.warnings) out["warnings"].push_back(w);
            }
            return out;
        };
        addChecked(registry, std::move(commit));
    }
    {
        Command<RefreshArgs, Value> c("rack.capture.refresh", Kind::Action);
        c.summary = "Render a linked rack capture again and replace its take's notes.";
        c.description =
            "Renders the take's rack capture again with the arguments it was captured with (the "
            "item's active take, or take) and replaces its notes in one undo step; the item "
            "keeps its place and length, and the take keeps its link, now current. Refused with "
            "rack.capture_edited when the notes were edited since (discard_edits:true replaces "
            "them; rack.capture.detach keeps them), rack.capture_broken when the rack or a port "
            "is gone, and rack.capture_stale when expect_hash (a state_hash from "
            "rack.capture.links) no longer matches or the state changes before an async render "
            "completes. The take's own item never plays into the render. Nothing refreshes by "
            "itself. async:true returns {job}, as rack.capture does.";
        c.tags = {"rack", "modular", "midi"};
        c.args =
            schema::object<RefreshArgs>("rack_capture_refresh_args")
                .field("item", &RefreshArgs::item,
                       schema::string()
                           .pattern("^it_[0-9]+$", "Item id")
                           .doc("The item whose active take is linked."))
                .field("take", &RefreshArgs::take,
                       schema::string().pattern("^tk_[0-9]+$", "Take id").doc("The linked take."))
                .field("discard_edits", &RefreshArgs::discardEdits,
                       schema::boolean().doc("Replace notes edited by hand."))
                .defaultValue(false)
                .field("expect_hash", &RefreshArgs::expectHash,
                       music_code::hashArg("A state_hash from rack.capture.links."))
                .field("async", &RefreshArgs::async)
                .defaultValue(false)
                .build();
        c.errors = {{"rack.capture_missing", "the take has no rack capture link",
                     "rack.capture.links lists them"},
                    {"rack.capture_edited", "the notes were edited since the capture",
                     "rack.capture.detach keeps them; discard_edits:true replaces them"},
                    {"rack.capture_broken", "the rack or a port of the link is gone",
                     "rack.capture.detach keeps the notes"},
                    {"rack.capture_unsupported", "a capture kind this build cannot render",
                     "rack.capture.detach"},
                    {"rack.capture_stale", "the link's state changed", "read the links again"}};
        c.examples = {{"Render a linked capture again",
                       j(R"({"item": "it_1", "discard_edits": false})"), Value("<any>"),
                       "song_with_rack_link"}};
        c.run = [](const RefreshArgs& a, Context& ctx) -> Result<Value> {
            EngineApp& e = ctx.service<EngineApp>();
            if (a.async && e.inTransaction())
                return Error("batch.not_transactional",
                             "async refresh cannot start inside a transaction", "/async",
                             "run rack.capture.refresh with async:true outside the batch");
            const model::Session s = e.view();
            auto take = linkedTake(s, a);
            if (!take) return take.error();
            auto reading = refreshable(e, s, *take, a.discardEdits);
            if (!reading) return reading.error();
            if (a.expectHash && *a.expectHash != reading->stateHash) return stale();
            auto spec = rack_capture::specOf(*reading->link);
            spec.silence = reading->item;
            OfflineSettings settings;
            auto prepared = rack_capture::prepare(e, s, spec, a.async, settings);
            if (!prepared) {
                Error err = std::move(prepared).error();
                if (err.code == "rack.port" || err.code == "rack.unknown")
                    return Error("rack.capture_broken", err.message, "/take",
                                 "rack.capture.detach keeps the notes");
                return err;
            }
            auto render = std::move(*prepared);
            auto publish = [modules = settings.modules, s, spec, take = *take, item = reading->item,
                            expect = reading->stateHash, edited = reading->edited,
                            &dispatcher = ctx.service<cmd::Dispatcher>(),
                            origin = ctx.origin()](rack_capture::Notes result) -> Result<Value> {
                RefreshCommit args;
                args.take = take;
                args.link = rack_capture::link(*modules, s, spec, result.sequence, item);
                args.source.sequence = std::move(result.sequence);
                args.expect = expect;
                args.voices = result.voices;
                args.discarded = edited;
                args.warnings = std::move(result.warnings);
                return dispatcher.transact("rack.capture.refresh", origin, [&]() {
                    return dispatcher.execute({"rack.capture.refresh.commit",
                                               refreshCommitSchema().encode(args), origin});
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
            e.startJob([&e, &jobs, &dispatcher, job, generation, branch, settings,
                        render = std::move(render),
                        publish = std::move(publish)](StopToken stop) mutable {
                settings.stopToken = stop;
                auto rendered = render(settings);
                if (!rendered) {
                    if (!jobs.cancelled(job)) (void)jobs.fail(job, rendered.error());
                    return;
                }
                dispatcher.post(
                    "rack.capture.refresh.complete",
                    [&e, &jobs, job, generation, branch, rendered = std::move(*rendered),
                     publish = std::move(publish)]() mutable -> Status {
                        if (jobs.cancelled(job)) return {};
                        // The commit compares the state hash; a project or branch change is
                        // stale whatever it holds.
                        if (e.projectGeneration() != generation || e.versions().branch() != branch)
                            return jobs.fail(job, stale());
                        auto done = publish(std::move(rendered));
                        if (!done) return jobs.fail(job, done.error());
                        return jobs.complete(job, std::move(*done));
                    },
                    cmd::Dispatcher::PostKind::Edit);
            });
            return Value::object({{"job", job}});
        };
        addChecked(registry, std::move(c));
    }
    {
        Command<TakeRef, Value> c("rack.capture.detach", Kind::Edit);
        c.summary = "Keep a linked take's notes and drop its rack capture link.";
        c.description =
            "Drops the rack capture link of the item's active take (or take): the notes stay as "
            "they are, the take no longer reads stale or edited, and refresh no longer applies. "
            "One undo step.";
        c.tags = {"rack", "modular", "midi"};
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
