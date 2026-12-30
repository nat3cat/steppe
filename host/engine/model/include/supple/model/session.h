// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The immutable session (docs/specs/session-model.md#changing-a-session): every object in ID-keyed
// maps, edited only through EditTxn, validated by invariants, diffable.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "supple/base/result.h"
#include "supple/model/context.h"
#include "supple/model/idmap.h"
#include "supple/model/objects.h"
#include "supple/time/timeline.h"

namespace supple::model {

struct Blob {
    std::vector<std::uint8_t> data;
};

// State payloads are immutable. Cloning a version shares their lookup table
// too, until a capture or load adds a different hash.
class BlobStore {
    using Map = std::map<std::string, std::shared_ptr<const Blob>>;
    std::shared_ptr<Map> data_ = std::make_shared<Map>();

  public:
    auto begin() const { return data_->cbegin(); }
    auto end() const { return data_->cend(); }
    auto find(const std::string& key) const { return std::as_const(*data_).find(key); }
    bool contains(const std::string& key) const { return data_->contains(key); }
    const auto& at(const std::string& key) const { return data_->at(key); }
    void put(const std::string& key, std::shared_ptr<const Blob> blob);
    bool operator==(const BlobStore& other) const {
        return data_ == other.data_ || *data_ == *other.data_;
    }
};

// Like ContextView, retain the inputs so previews and commits can tell in
// constant time when this derived view is still valid, even after loading.
struct SessionTimeMap final : time::TimeMap {
    IdMap<TempoPointObj> sourceTempo;
    IdMap<MeterObj> sourceMeters;
};

struct Session {
    std::shared_ptr<const Project> project = std::make_shared<const Project>();
    Counters next;  // next ID per kind (project.next_ids in the file)
    IdMap<TempoPointObj> tempo;
    IdMap<MeterObj> meters;
    std::shared_ptr<const SessionTimeMap> timeMap = std::make_shared<const SessionTimeMap>();
    IdMap<Track> tracks;
    IdMap<TrackGroup> groups;
    IdMap<Item> items;
    IdMap<Take> takes;
    IdMap<MediaSource> media;
    IdMap<MidiSource> midi;
    IdMap<FxInstance> fx;
    IdMap<Route> routes;
    IdMap<Envelope> envelopes;
    IdMap<AutomationItem> autoItems;
    IdMap<Marker> markers;
    IdMap<Region> regions;
    IdMap<Rack> racks;
    IdMap<RackModule> modules;
    IdMap<Cable> cables;
    IdMap<Modulation> modulations;  // mr_*
    IdMap<ContextPoint> context;
    // Derived from `context`: rebuilt when its storage changes (EditTxn).
    std::shared_ptr<const ContextView> contextView = std::make_shared<const ContextView>();
    IdMap<Scene> scenes;  // sc_*
    IdMap<Clip> clips;    // cl_*
    BlobStore blobs;      // "sha256:<hex>"
    // Unknown top-level project sections (including extensions) survive
    // load/save; UI state belongs to the separate .ui.json sidecar.
    std::shared_ptr<const json::Value> extraSections;
    std::uint64_t version = 0;  // the version that produced this state

    // A new project: master track tr_0, 120 BPM at beat 0 (tp_1), 4/4 at
    // bar 1 (ts_1), counters past them.
    static Session create(Project project = {});
};

// Calls f(map) with each of the Session's object collections (IdMap<T>), in member order.
// Every per-collection loop goes through here (counters check, diff, revision sharing,
// retained-size accounting), so a collection left out of one cannot happen. The binding
// names every Session member: one added to Session is a build error here until it is
// listed, and then a collection is visited by all of those loops at once. The derived
// view, the blobs and the sections are not collections.
template <class S, class F>
void forEachCollection(S& s, F&& f) {
    auto& [project, next, tempo, meters, timeMap, tracks, groups, items, takes, media, midi, fx,
           routes, envelopes, autoItems, markers, regions, racks, modules, cables, modulations,
           context, contextView, scenes, clips, blobs, extraSections, version] = s;
    (void)project, (void)next, (void)timeMap, (void)contextView, (void)blobs, (void)extraSections,
        (void)version;
    f(tempo);
    f(meters);
    f(tracks);
    f(groups);
    f(items);
    f(takes);
    f(media);
    f(midi);
    f(fx);
    f(routes);
    f(envelopes);
    f(autoItems);
    f(markers);
    f(regions);
    f(racks);
    f(modules);
    f(cables);
    f(modulations);
    f(context);
    f(scenes);
    f(clips);
}

// Which map of the Session holds objects of type T, and their ID kind.
template <class T>
struct Traits;
#define SUPPLE_MODEL_TRAITS(T, K, member)                                 \
    template <>                                                           \
    struct Traits<T> {                                                    \
        static constexpr Kind kind = Kind::K;                             \
        static IdMap<T>& map(Session& s) { return s.member; }             \
        static const IdMap<T>& map(const Session& s) { return s.member; } \
    };
SUPPLE_MODEL_TRAITS(TempoPointObj, TempoPoint, tempo)
SUPPLE_MODEL_TRAITS(MeterObj, Meter, meters)
SUPPLE_MODEL_TRAITS(Track, Track, tracks)
SUPPLE_MODEL_TRAITS(TrackGroup, Group, groups)
SUPPLE_MODEL_TRAITS(Item, Item, items)
SUPPLE_MODEL_TRAITS(Take, Take, takes)
SUPPLE_MODEL_TRAITS(MediaSource, Media, media)
SUPPLE_MODEL_TRAITS(MidiSource, Midi, midi)
SUPPLE_MODEL_TRAITS(FxInstance, Fx, fx)
SUPPLE_MODEL_TRAITS(Route, Route, routes)
SUPPLE_MODEL_TRAITS(Envelope, Envelope, envelopes)
SUPPLE_MODEL_TRAITS(AutomationItem, AutoItem, autoItems)
SUPPLE_MODEL_TRAITS(Marker, Marker, markers)
SUPPLE_MODEL_TRAITS(Region, Region, regions)
SUPPLE_MODEL_TRAITS(Rack, Rack, racks)
SUPPLE_MODEL_TRAITS(RackModule, Module, modules)
SUPPLE_MODEL_TRAITS(Cable, Cable, cables)
SUPPLE_MODEL_TRAITS(Modulation, Modulation, modulations)
SUPPLE_MODEL_TRAITS(ContextPoint, Context, context)
SUPPLE_MODEL_TRAITS(Scene, Scene, scenes)
SUPPLE_MODEL_TRAITS(Clip, Clip, clips)
#undef SUPPLE_MODEL_TRAITS

// Calls f(map) with the collection that holds the objects of `kind`; not at all for the project
// and for kinds without one.
template <class F>
void withCollection(const Session& s, Kind kind, F&& f) {
    forEachCollection(s, [&]<class T>(const IdMap<T>& map) {
        if (Traits<T>::kind == kind) f(map);
    });
}

// One object-level change made by a transaction.
struct Change {
    enum class Op : std::uint8_t { Add, Remove, Update };
    Op op;
    Id id;
    friend bool operator==(const Change&, const Change&) = default;
};

// The copies of warp peers an edit made, each with the bundle and the member of it
// that it comes from.
struct CopiedPeer {
    std::vector<Id> bundle;
    Id member;
};
using CopiedPeers = std::map<Id, CopiedPeer>;

// Objects in the order in which an edit created them.
struct Created : std::vector<Id> {
    Created() = default;
    Created(std::vector<Id> ids)  // NOLINT(google-explicit-constructor)
        : std::vector<Id>(std::move(ids)) {}
    // What those are copies of that it made because something was there: how many a split makes
    // depends on what its item has. A merge that runs the edit again on another state knows them
    // by it.
    std::map<Id, Id> of;
};

// The only way to build a new session version. Reads see the transaction's
// own edits. IDs come from the session's counters; every touched object is
// stamped with the new version as its revision. commit() validates the
// invariants (a violation means a command let a bad edit through: a bug).
class EditTxn {
  public:
    EditTxn(const Session& base, std::uint64_t version);

    const Session& base() const { return base_; }
    std::uint64_t version() const { return draft_.version; }

    template <class T>
    const T* get(Id id) const {
        return Traits<T>::map(draft_).find(id);
    }
    template <class T>
    bool exists(Id id) const {
        return get<T>(id) != nullptr;
    }
    // Every object of a kind as it stands now, in ID order. An edit of that
    // kind ends the iteration: collect the IDs first.
    template <class T>
    const IdMap<T>& all() const {
        return Traits<T>::map(draft_);
    }
    // Creates an object with the next ID of its kind. `of`: what it is a copy of, or was made for,
    // where the command makes one for each that is there (Created::of).
    template <class T>
    Id create(T value, std::optional<Id> of = {}) {
        const Id id{Traits<T>::kind, draft_.next[Traits<T>::kind]++};
        Traits<T>::map(draft_).put(id, draft_.version, std::make_shared<const T>(std::move(value)));
        record(Change::Op::Add, id);
        created_.push_back(id);
        if (of) created_.of.emplace(id, *of);
        return id;
    }
    // Adds an object under an explicit ID (the master, loaders, merge replay);
    // false if the ID is taken. Counters move past it.
    template <class T>
    bool insert(Id id, T value) {
        auto& b = Traits<T>::map(draft_);
        if (id.kind != Traits<T>::kind || b.find(id)) return false;
        b.put(id, draft_.version, std::make_shared<const T>(std::move(value)));
        if (draft_.next[id.kind] <= id.n) draft_.next[id.kind] = id.n + 1;
        record(Change::Op::Add, id);
        created_.push_back(id);
        return true;
    }
    // Replaces an existing object (false if it does not exist).
    template <class T>
    bool put(Id id, T value) {
        auto& b = Traits<T>::map(draft_);
        if (!b.find(id)) return false;
        b.put(id, draft_.version, std::make_shared<const T>(std::move(value)));
        record(Change::Op::Update, id);
        return true;
    }
    // Copy, modify, store: txn.modify<Track>(id, [](Track& t) { t.mute = true; }).
    template <class T, class F>
    bool modify(Id id, F&& f) {
        const T* cur = get<T>(id);
        if (!cur) return false;
        T copy = *cur;
        f(copy);
        return put<T>(id, std::move(copy));
    }
    // Removes an object and what cannot be without it: an envelope's automation
    // items, the envelopes on a strip, take, route, plug-in, module or group, the
    // modulation routes from a module or into a target, and the routes that key a
    // plug-in. session_edits.h has the removals that also take what an object
    // owns.
    template <class T>
    bool remove(Id id) {
        if (!Traits<T>::map(draft_).erase(id)) return false;
        record(Change::Op::Remove, id);
        removeDependents(id);
        return true;
    }
    template <class T, class Pred>
    void removeWhere(Pred&& pred) {
        std::vector<Id> gone;
        for (const auto& e : all<T>())
            if (pred(*e.value)) gone.push_back(e.id);
        for (Id id : gone) remove<T>(id);
    }

    const Project& project() const { return *draft_.project; }
    void setProject(Project p);
    bool projectChanged() const { return projectChanged_; }
    void putBlob(const std::string& hash, std::shared_ptr<const Blob> blob);

    // Changes so far, coalesced per object (add+update = add, add+remove = none).
    std::vector<Change> changes() const;
    // IDs created so far, in creation order (removed ones included), and what the
    // copies among them are copies of. Replay merges match creations by both.
    const Created& created() const { return created_; }
    // What was created from the `first` on was copied from a session that another transaction had
    // prepared, and `prepared` is what that one created: it is copied from what that is a copy of.
    void copiedThrough(std::size_t first, const Created& prepared);
    // The session as it would be committed now, without validation (queries
    // inside a batch read their earlier steps' effects through this).
    Session preview() const;

    // A modulation route made by copying `original`: checked once the command
    // has placed its copies (its source, cycles, the limit), which only the
    // whole edit can tell. In creation order.
    void copiedRoute(Id made, Id original) { copiedRoutes_.emplace_back(made, original); }
    std::vector<std::pair<Id, Id>> takeCopiedRoutes() { return std::exchange(copiedRoutes_, {}); }
    // A take copied from one of a warp bundle, or from another such copy. If the edit
    // copied the whole bundle and left the copies alike, commit makes them one too:
    // both halves of a split stay in phase. One that is taken out of its bundle
    // meanwhile stands alone.
    void copiedPeer(Id made, Id original, const std::vector<Id>& bundle);
    void standsAlone(Id take) { copiedPeers_.erase(take); }
    // For a step that is run again as an older build ran it: there they all stood alone.
    void copiesStandAlone() { linksCopies_ = false; }
    // A route an edit removes while a twin lives on (a join's right-hand
    // routes): no modulation.removed warning names it.
    void routeLivesOn(Id route) { routesLivingOn_.push_back(route); }
    const std::vector<Id>& routesLivingOn() const { return routesLivingOn_; }

    // Step-local checks are visible to a script that catches a command error.
    // Only a successful check at the project rate carries through to commit.
    // Only a numeric failure needs the command's supplied field names.
    using EditFields = std::function<const json::Value&()>;
    Status validateEdit(double playbackRate, const EditFields& fields = {});

    // Commands surface strip errors with the offending argument and a remedy.
    // Direct model callers get invariant errors. Either way the txn is spent.
    // A migration may change what a frozen track was printed from: it writes the same
    // sound in another way, or the file would not open.
    enum class Source { Model, Command, Migration };
    Result<Session> commit(Source source = Source::Model);

  private:
    void removeDependents(Id object);
    void record(Change::Op op, Id id);
    Status updateViews() const;

    Session base_;
    mutable Session draft_;  // only the derived views change on read
    std::map<Id, Change::Op> changes_;
    Created created_;
    std::vector<std::pair<Id, Id>> copiedRoutes_;  // (made, original)
    std::vector<Id> routesLivingOn_;
    CopiedPeers copiedPeers_;
    bool linksCopies_ = true;
    bool editValidated_ = false;
    bool committed_ = false;
    bool projectChanged_ = false;
};

// --- invariants and diffs --------------------------------------------------------

// Checks every structural invariant (docs/specs/session-model.md#what-must-hold): the track tree is
// rooted at project.masters, every reference resolves, active takes belong to their
// items, no route/parent-send cycles, each fx in exactly one chain, envelope
// points sorted, counters past every used ID, tempo point at beat 0 and meter
// at bar 1. Errors: code "model.invariant" with a path like "/tracks/tr_3".
Status checkInvariants(const Session& s);

// Edit-time strip/routing rules, with actionable track.strip_type and
// route.strip_type errors. Also checked by the invariant checker.
Status validateStripRules(const Session& s);

// The track whose FX chain holds `fx` (not input chains or take FX), if any.
std::optional<Id> trackOfFx(const Session& s, Id fx);
// The track whose FX chain or input chain holds `fx`, if any.
std::optional<Id> trackOfChainFx(const Session& s, Id fx);
// Where a take FX is: its take, the item or clip that holds the take, and
// that item's or clip's track.
struct TakeFxOwner {
    Id take, owner, track;  // owner: an it_* or a cl_*
};
std::optional<TakeFxOwner> takeFxOwner(const Session& s, Id fx);
// Whether the engine plays that take: it is its item's active take and the
// item is not muted, or its clip's active take. The plan compiles take
// chains by it (plan.cpp, the take chains), and a route into the FX of a
// take it does not play is inert, reported by modulation.list as `take`.
// What the plan adds at run time (a lane mute, a recording's silence, a
// render without launches) is not the model's.
bool takeFxPlays(const Session& s, const TakeFxOwner& owner);
// The track that holds the item or clip whose take's chain holds `fx`, if any.
std::optional<Id> trackOfTakeFx(const Session& s, Id fx);
// The plan node that applies a modulation route's target: the track of an
// FX in a chain or input chain, or in a take's chain (the track of the
// take's item or clip), the track of a mixer target, or for a send's level
// the node that applies it (its source strip, or the rack of a rack send).
// nullopt for a target no route may have.
std::optional<Id> modulationTargetNode(const Session& s, const EnvTarget& target);
// The same for code that asks about many targets: it finds the track of every plug-in in one pass,
// the first time that it needs one. Borrows the session.
class ModulationNodes {
  public:
    explicit ModulationNodes(const Session& s) : s_(s) {}
    std::optional<Id> of(const EnvTarget& target);

  private:
    const Session& s_;
    std::optional<std::map<Id, Id>> fxTracks_;
};
// Removes the modulation routes whose source or target is gone or no longer
// fits the invariants, or that close a cycle: a file that went through an
// older build. Returns each with the reason, in the order removed.
std::vector<std::pair<Id, std::string>> dropUnplayableModulations(Session& s);
// The modulation routes whose source or target an edit took away or made
// unfit (a removed module, FX, track or route; a send turned MIDI), with the
// reason and which end it is, in id order. Commands remove them and warn
// modulation.removed (source_unfit or target_unfit).
// Why a route warning's route went: its `reason`, one fixed word each.
// modulation.not_copied: Source, Cycle, Limit; modulation.removed: the rest.
enum class RouteWarningReason : std::uint8_t {
    Source,
    Cycle,
    Limit,
    SourceRemoved,
    TargetRemoved,
    SourceUnfit,
    TargetUnfit,
};
inline constexpr std::array<std::pair<RouteWarningReason, std::string_view>, 7>
    kRouteWarningReasons{{{RouteWarningReason::Source, "source"},
                          {RouteWarningReason::Cycle, "cycle"},
                          {RouteWarningReason::Limit, "limit"},
                          {RouteWarningReason::SourceRemoved, "source_removed"},
                          {RouteWarningReason::TargetRemoved, "target_removed"},
                          {RouteWarningReason::SourceUnfit, "source_unfit"},
                          {RouteWarningReason::TargetUnfit, "target_unfit"}}};
constexpr std::string_view reasonWord(RouteWarningReason r) {
    for (const auto& [reason, word] : kRouteWarningReasons)
        if (reason == r) return word;
    return {};
}

struct StrandedModulation {
    Id route;
    bool atSource = false;  // else its target
    std::string why;
    RouteWarningReason reason() const {
        return atSource ? RouteWarningReason::SourceUnfit : RouteWarningReason::TargetUnfit;
    }
};
std::vector<StrandedModulation> strandedModulations(const Session& s);
// Of the routes in `ordered`, those that close a cycle, taken in that order:
// each is checked with the routes outside `ordered` and the earlier ones that
// did not, so the same ones are found every time (the routes a copy made,
// once the copies are placed).
std::vector<Id> modulationsClosingCycles(const Session& s, const std::vector<Id>& ordered);
// The kinds of edge the cycle check walks (docs/specs/automation.md#loops): a child feeds its
// parent; a route's source feeds its destination; a MIDI send's source feeds the rack of each Notes
// module that follows its destination; a modulation route's rack feeds the
// node that applies its target. The check adds every edge with its kind.
// `Count` ends the list (no edge has it), so the list below cannot miss a
// kind.
enum class CycleEdgeKind { ParentSend, Route, NotesFollow, Modulation, Count };
inline constexpr std::array kCycleEdgeKinds{CycleEdgeKind::ParentSend, CycleEdgeKind::Route,
                                            CycleEdgeKind::NotesFollow, CycleEdgeKind::Modulation};
static_assert(kCycleEdgeKinds.size() == static_cast<std::size_t>(CycleEdgeKind::Count),
              "every kind of cycle edge is in kCycleEdgeKinds");
static_assert(
    [] {
        for (std::size_t i = 0; i < kCycleEdgeKinds.size(); ++i)
            if (kCycleEdgeKinds[i] != static_cast<CycleEdgeKind>(i)) return false;
        return true;
    }(),
    "kCycleEdgeKinds lists each kind once, in order");
// "parent_send", "route", "notes_follow", "modulation".
std::string_view cycleEdgeWord(CycleEdgeKind kind);
struct CycleEdge {
    CycleEdgeKind kind;
    Id from, to;
    bool operator==(const CycleEdge&) const = default;
};
// Every edge the cycle check walks.
std::vector<CycleEdge> cycleEdges(const Session& s);
// Whether the cycle check still finds a cycle once every edge in `removed`
// is taken out.
bool hasCycleWithout(const Session& s, const std::vector<CycleEdge>& removed);
// Whether the modulation routes into FX `a` and into FX `b` match one for
// one: the same source module and input, parameter, depth, enabled and lane
// (what item.heal and take.comp require of the pieces they join).
bool sameModulations(const Session& s, Id a, Id b);
// The modulation routes into FX `fx`, in id order.
std::vector<Id> modulationsInto(const Session& s, Id fx);
// The plugin module that holds `fx`, if any.
std::optional<Id> moduleOfFx(const Session& s, Id fx);
// The rack a cable end is in: its module's, or for a plug-in's parameter its
// plugin module's.
std::optional<Id> rackOfEnd(const Session& s, const CableEnd& end);
// What an Out or In module is called (gui-editors.md#racks): its label, else "Out N"
// or "In N", numbered among its rack's Out (In) modules in id order. The
// input menu shows it after its rack (rackLabel).
std::string moduleLabel(const Session& s, Id module);
// What a rack's tab says: its name, else its home track's label.
std::string rackLabel(const Session& s, Id rack);
// Whether `from` already sends its main pair to the strip `to` (a route
// between the two tracks from channels 1/2, not to a plug-in's key): the
// GUI's send drags add at most one. Sends from auxiliary pairs do not count.
bool sendsTo(const Session& s, Id from, Id to);

// The Notes modules that read `track`'s pre-FX stream, so also hear the MIDI
// routed to it. `source` is the route's source node: a Notes module never
// hears its own rack's Note Out through its source track, so the Notes
// modules of a source rack are left out.
std::vector<Id> midiFollowers(const Session& session, Id track, std::optional<Id> source = {});
// A rack send: an audio route from an Out module to a buss or master. Its
// rack's home channel, whose mute and solo it follows; nullopt for any
// other route (an Out as a channel's input is not a send).
std::optional<Id> rackSendHome(const Session& s, const Route& r);
// The independent MIDI input, falling back to the legacy record.input route.
const Route* midiInputRoute(const Session& s, Id track);
// The route a channel records from, whatever its kind.
std::optional<Id> recordInput(const Track& channel);

// What every view calls a track: its name, or for an unnamed one a numbered
// label by type ("ch_2", "buss_1", "mstr_1"; the first master, tr_0, is
// "Master"), numbered by its place among that type's tracks in id order.
std::string trackLabel(const Session& s, Id track);
// The name track.add gives a new strip of `type`: the first "ch_N", "buss_N" or
// "mstr_N" (N from 1) that no track is labelled with.
std::string nextTrackName(const Session& s, StripType type);
// The colour track.add gives a new channel or buss that names none: of the
// palette's hues (kTrackColors without "grey", which reads as no colour) the
// one the fewest tracks carry, the earliest in the palette among equals. A
// function of the session alone, so the same edits give the same colours.
std::string nextTrackColor(const Session& s);

// The media source holding the bytes `hash` identifies ("sha256:<hex>"), if the
// session has one: a file added twice is one source, not two.
std::optional<Id> mediaSourceWithHash(const Session& s, std::string_view hash);

// The points an envelope plays (gap log #28): its own, with each automation
// item on it replacing the span it covers (looped, scaled; a later item cuts
// an earlier one it overlaps), a step at each edge. Absolute beats.
// Refuses expansions beyond 100k repetitions/points per envelope.
Status automationExpansionBudget(const Session& s);
// A segment of the expanded points that is only a part of one: where an automation item begins or
// ends inside a segment of its envelope, or is cut short itself. It plays that part of the whole
// one, whose ends these are: a curve that is fitted into a part of its length is another curve.
struct EnvelopeCut {
    std::size_t segment;  // its left point in the expanded points
    EnvPoint from, to;    // where the envelope's own points are: beats, or seconds
};
std::vector<EnvPoint> effectivePoints(const Session& s, Id envelope,
                                      std::vector<EnvelopeCut>* cuts = nullptr);
// Mixer points follow the project clock. Their anchors are in the lane's
// units and segment interpolation runs between the rendered sample positions.
double mixerValueAt(const std::vector<EnvPoint>& points, const time::TimeMap& map,
                    Timebase timebase, double rate, double beat, double fallback);
bool mixerEnvelope(const EnvTarget& target);
// Whether it turns something on and off, at 0.5: a mute, the pan boost or a plug-in's bypass.
bool switchEnvelope(const EnvTarget& target);
// Why an envelope on `target` is not heard: its strip's pan mode does without that control
// (panModeHears). Empty where it is.
std::string unheardAutomation(const Session& s, const EnvTarget& target);
// Whether playback can write moves of the control into the target's envelope:
// it runs along the timeline, and something reports the control's moves. An
// envelope of a take or of a clip take's FX runs in its own time, and nothing
// reports a rack module's knobs.
bool recordable(const Session& s, const EnvTarget& target);
// An envelope's value at `pos` from sorted points with their segment shapes
// (`fallback` without points).
double pointsValueAt(const std::vector<EnvPoint>& points, double pos, double fallback);

// Active master-rate envelope with effective points (including automation items),
// or none. Model thread only; the audio engine uses a compiled curve instead.
std::optional<Id> activePlayrateEnvelope(const Session& s);

// Where an item sits after resolving its timebase (item, then track, then
// project): its start in beats and seconds and its end in seconds. The
// engine plays and the GUI draws items through this one mapping.
struct ItemSpan {
    double startBeat = 0, startSec = 0, endSec = 0;
};
ItemSpan itemSpan(const Session& s, const Item& item);
// The timebase an item follows: its own, else its track's, else the project's.
Timebase itemTimebase(const Session& s, const Item& item);
// Its length in beats at the current tempo map (end beat - start beat).
double itemLengthBeats(const Session& s, const Item& item);
double itemEndBeat(const Session& s, const Item& item);
// The last item end, in beats (0 without items).
double lastItemBeat(const Session& s);
// Writes an item's position (and length) in its own domain so that it starts
// at `startBeat` — and lasts `lengthBeats`, when given; otherwise it keeps
// its length in that domain (beats for `beats`, seconds for `time` and
// `beats_position`). `item.track` and `item.timebase` must be set first.
void placeItem(const Session& s, Item& item, double startBeat,
               std::optional<double> lengthBeats = std::nullopt);
// Moves an item to `track` (may be its own) to start at `startBeat`, keeping
// its length as its timebase defines it before the move (beats for `beats`,
// seconds otherwise), even when the new track's timebase differs.
void moveItem(const Session& s, Item& item, Id track, double startBeat);
// Places it from seconds (a recording): start and end on the timeline.
void placeItemSeconds(const Session& s, Item& item, double startSec, double endSec);
// Changes what an item follows, keeping it where it is now (start and end).
// `track`/`project`: the timebase the item would inherit after the change
// (callers changing a track's or the project's timebase pass the new one).
void retimeItem(const Session& s, Item& item, Timebase from, Timebase to);

// Object-level differences, deterministic order (kind, then ID). `fields`
// lists the changed top-level fields of updated objects (JSON member names).
struct ObjectDiff {
    Change::Op op;
    Id id;
    std::vector<std::string> fields;
};
std::vector<ObjectDiff> diff(const Session& a, const Session& b);
// The objects the two sessions do not share, by identity: a superset of
// diff()'s, without comparing any contents.
std::vector<Id> changedObjects(const Session& a, const Session& b);

}  // namespace supple::model
