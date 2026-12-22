// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Track commands: track.add, track.remove, track.set, track.list and track.move.
#include "clip_launcher.h"
#include "command_helpers.h"
#include "supple/model/groups.h"
#include "supple/model/schemas.h"
#include "supple/model/signal_paths.h"

namespace supple::engine {

namespace {

// --- tracks -----------------------------------------------------------------------------

struct TrackAddArgs {
    model::StripType type = model::StripType::Channel;
    std::optional<std::string> name, parent, color;
    std::optional<std::int64_t> index;
    std::optional<std::int64_t> channels;
};

struct TrackRef {
    std::string track;
};

struct TrackEntry {
    bool frozen = false;
    std::optional<model::TrackFreeze> freeze;
    std::string id, name, parent;
    model::StripType type = model::StripType::Channel;
    std::int64_t depth = 0;
    double volumeDb = 0;
    bool mute = false;
    std::string solo;
    std::vector<std::string> fx, items;
    std::vector<Id> groups, vcas;
    std::optional<std::vector<std::int64_t>> hwOutput;  // masters
    std::optional<bool> armed, laneMute;                // masters (ADR-0057)
    double requestedEffective = 0, effective = 0, at = 0;
    bool effectiveMute = false, soloSilenced = false;
};

struct TrackListArgs {
    std::optional<double> at;
};

struct TrackList {
    std::vector<TrackEntry> tracks;
};

struct TrackMoveArgs {
    std::string track;
    std::optional<std::string> parent;
    std::optional<std::int64_t> index;
};

// Is `track` a descendant of `ancestor` in the folder nesting (children lists)?
// Moving a track under one of its own descendants would make the tree cyclic.
bool nestedUnder(const model::Session& s, Id ancestor, Id track) {
    std::vector<Id> stack{ancestor};
    std::set<Id> seen;
    while (!stack.empty()) {
        const Id cur = stack.back();
        stack.pop_back();
        if (!seen.insert(cur).second) continue;
        if (cur == track) return true;
        const model::Track* found = s.tracks.find(cur);
        if (!found) continue;
        for (Id child : found->children) stack.push_back(child);
    }
    return false;
}

}  // namespace

void registerTrackCommands(cmd::Registry& registry) {
    // ---------------------------------------------------------------- track.add
    [&] {
        Command<TrackAddArgs, TrackRef> c("track.add", Kind::Edit, cmd::Exposure::McpTool);
        c.summary = "Add a track (a channel, buss or master) and return its id.";
        c.mcpHint = "For a channel or buss, parent selects its buss or master (default tr_0).";
        c.description =
            "parent: a buss/master id (default tr_0); masters have no parent; index: position "
            "among its siblings; name: default the first free ch_N, buss_N or mstr_N. A new "
            "channel gets the user's default monitoring (on unless set otherwise; monitoring "
            "needs the track armed). color: a track colour's name or \"#rrggbb\", \"\" for none; "
            "default for a channel or buss the palette colour the fewest tracks carry (red "
            "first), for a master none.";
        c.tags = {"track"};
        c.args = schema::object<TrackAddArgs>("track_add_args")
                     .field("type", &TrackAddArgs::type, model::stripTypeSchema())
                     .defaultValue(model::StripType::Channel)
                     .field("name", &TrackAddArgs::name)
                     .field("color", &TrackAddArgs::color)
                     .field("parent", &TrackAddArgs::parent, idArg("tr", "Parent track"))
                     .field("index", &TrackAddArgs::index, schema::integer().min(0))
                     .field("channels", &TrackAddArgs::channels,
                            schema::integer().range(1, model::kMaxTrackChannels))
                     .build();
        c.result = schema::object<TrackRef>("track_ref").field("track", &TrackRef::track).build();
        c.examples = {
            {"Add a bass track", j(R"({"name": "Bass"})"), j(R"({"track": "tr_1"})"), "empty"},
            {"Add a green buss for the drums",
             j(R"({"name": "Drums", "type": "buss", "color": "green"})"), j(R"({"track": "tr_1"})"),
             "empty"}};
        c.run = [](const TrackAddArgs& a, Context& ctx) -> Result<TrackRef> {
            model::EditTxn& t = app(ctx).txn();
            Id parent = model::kMaster;
            if (a.parent) {
                auto p = Id::parse(*a.parent);
                if (!p || !t.exists<model::Track>(*p))
                    return Error("track.unknown", "no track " + *a.parent, "/parent",
                                 "see track.list");
                parent = *p;
            }
            if (a.type == model::StripType::Master && a.parent)
                return Error("track.strip_type", "a master has no parent", "/parent",
                             "omit parent when adding a master");
            if (a.type != model::StripType::Master &&
                t.get<model::Track>(parent)->type == model::StripType::Channel)
                return Error("track.strip_type", "a channel cannot have children", "/parent",
                             "add a buss and place the channels under it");
            if (a.type != model::StripType::Channel && a.channels.value_or(2) < 2)
                return Error("track.channels", "busses and masters require at least two channels",
                             "/channels", "use 2..128 channels");
            if (a.color && !model::validTrackColor(*a.color))
                return Error("track.color", "unknown colour \"" + *a.color + "\"", "/color",
                             "red, orange, yellow, green, teal, blue, violet, grey or \"#rrggbb\"; "
                             "\"\" for none; omit it for the next palette colour");
            model::Track tr;
            tr.type = a.type;
            tr.name = a.name.value_or("");
            if (tr.name.empty()) tr.name = model::nextTrackName(t.preview(), a.type);
            // A colour of its own for every new channel and buss, so its items
            // and strip can be told from the others' at a glance (gui.md §7).
            if (a.color)
                tr.color = *a.color;
            else if (a.type != model::StripType::Master)
                tr.color = model::nextTrackColor(t.preview());
            if (a.type == model::StripType::Channel) tr.record.monitor = app(ctx).defaultMonitor();
            if (a.type != model::StripType::Master) tr.parent = parent;
            if (a.channels) tr.channels = static_cast<int>(*a.channels);
            const Id id = t.create(tr);
            if (tr.type == model::StripType::Master) {
                auto p = t.project();
                p.masters.push_back(id);
                t.setProject(std::move(p));
            } else
                t.modify<model::Track>(parent, [&](model::Track& p) {
                    const auto at = a.index
                                        ? std::min<std::size_t>(static_cast<std::size_t>(*a.index),
                                                                p.children.size())
                                        : p.children.size();
                    p.children.insert(p.children.begin() + static_cast<std::ptrdiff_t>(at), id);
                });
            return TrackRef{id.str()};
        };
        addChecked(registry, std::move(c));
    }();
    // ---------------------------------------------------------------- track.remove
    [&] {
        Command<TrackRef, Empty> c("track.remove", Kind::Edit, cmd::Exposure::McpTool);
        c.summary =
            "Remove a track with its items, clips, fx, routes and envelopes (not a folder).";
        c.mcpHint = "Also removes racks unless another channel hears them.";
        c.description =
            "Removes the track's racks too, except a rack another channel hears (its Out "
            "as the channel's input, or its Note Out's MIDI), which moves there. A warning "
            "names each rack removed (track.rack_removed) or moved (track.rack_moved) and "
            "its rack sends: removed with it, or following the new home's mute and solo. Its "
            "clips go with their takes, named by a clip.removed warning.";
        c.tags = {"track"};
        c.args = schema::object<TrackRef>("track_ref")
                     .field("track", &TrackRef::track, idArg("tr", "Track"))
                     .build();
        c.examples = {{"Remove", j(R"({"track": "tr_1"})"), j("{}"), "song"}};
        c.run = [](const TrackRef& a, Context& ctx) -> Result<Empty> {
            EngineApp& app = engine::app(ctx);
            model::EditTxn& t = app.txn();
            const model::Session s = app.view();
            auto idr = existing<model::Track>(s, a.track, "/track");
            if (!idr) return std::move(idr).error();
            const Id id = *idr;
            if (id == model::kMaster)
                return Error("track.strip_type", "tr_0 cannot be removed", "/track",
                             "keep the main master; remove another empty track instead");
            const model::Track& tr = *s.tracks.find(id);
            if (!tr.children.empty())
                return Error(
                    "track.has_children",
                    a.track + " is a folder with " + std::to_string(tr.children.size()) + " tracks",
                    "/track", "move or remove its children first");
            std::vector<Id> takes, clips;
            for (const auto& e : s.items)
                if (e.value->track == id)
                    takes.insert(takes.end(), e.value->takes.begin(), e.value->takes.end());
            for (const auto& e : s.clips)
                if (e.value->track == id) {
                    clips.push_back(e.id);
                    takes.insert(takes.end(), e.value->takes.begin(), e.value->takes.end());
                }
            SUPPLE_TRY(checkTakesLeave(s, takes, "/track"));
            warnClipsRemoved(ctx, clips, "/track");
            // Each rack it takes or moves is reported, with its sends (ADR-0075).
            for (const auto& w : removeRacksOn(t, s, id)) ctx.warn(w.code, w.message, w.path);
            model::removeTrack(t, id);
            return Empty{};
        };
        addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
    }();
    // ---------------------------------------------------------------- track.list
    [&] {
        Command<TrackListArgs, TrackList> c("track.list", Kind::Query, cmd::Exposure::McpTool);
        c.summary = "List tracks in tree order with their level, mute/solo, fx and items.";
        c.tags = {"track"};
        c.args = schema::object<TrackListArgs>("track_list_args")
                     .field("at", &TrackListArgs::at, schema::number().min(0))
                     .build();
        auto entry = schema::object<TrackEntry>("track_entry")
                         .field("frozen", &TrackEntry::frozen)
                         .field("freeze", &TrackEntry::freeze, model::trackFreezeSchema())
                         .field("id", &TrackEntry::id)
                         .field("name", &TrackEntry::name)
                         .field("type", &TrackEntry::type, model::stripTypeSchema())
                         .field("parent", &TrackEntry::parent)
                         .field("depth", &TrackEntry::depth)
                         .field("volume_db", &TrackEntry::volumeDb)
                         .field("mute", &TrackEntry::mute)
                         .field("solo", &TrackEntry::solo)
                         .field("fx", &TrackEntry::fx)
                         .field("items", &TrackEntry::items)
                         .field("groups", &TrackEntry::groups, schema::arrayOf(model::idSchema()))
                         .field("vcas", &TrackEntry::vcas, schema::arrayOf(model::idSchema()))
                         .field("hw_output", &TrackEntry::hwOutput,
                                schema::arrayOf(schema::integer())
                                    .doc("Masters: the device outputs they play to"))
                         .field("armed", &TrackEntry::armed,
                                schema::boolean().doc("Masters: recording takes the output"))
                         .field("lane_mute", &TrackEntry::laneMute,
                                schema::boolean().doc("Masters: their own items are silent"))
                         .field("requested_effective_volume_db", &TrackEntry::requestedEffective)
                         .field("effective_volume_db", &TrackEntry::effective)
                         .field("at", &TrackEntry::at)
                         .field("effective_mute", &TrackEntry::effectiveMute)
                         .field("solo_silenced", &TrackEntry::soloSilenced)
                         .build();
        c.result = schema::object<TrackList>("track_list")
                       .field("tracks", &TrackList::tracks, schema::arrayOf(entry))
                       .build();
        c.examples = {{"List", j("{}"), j(R"({"tracks": "<any>"})"), "song"}};
        c.run = [](const TrackListArgs& args, Context& ctx) -> Result<TrackList> {
            const model::Session s = app(ctx).view();
            TrackList out;
            static constexpr const char* kSolo[] = {"off", "on", "in_place", "defeat"};
            std::function<void(Id, int)> walk = [&](Id id, int depth) {
                const model::Track& t = *s.tracks.find(id);
                TrackEntry e;
                e.frozen = t.freeze.has_value();
                e.freeze = t.freeze;
                e.id = id.str();
                e.name = t.name;
                e.type = t.type;
                e.parent = t.parent ? t.parent->str() : "";
                e.depth = depth;
                e.volumeDb = t.volumeDb;
                e.at = args.at.value_or(app(ctx).engine() ? app(ctx).engine()->transport().seconds
                                                          : 0);
                e.groups = model::trackGroups(s, id);
                e.vcas = model::vcaControllers(s, id);
                if (t.type == model::StripType::Master) {
                    const auto channels = model::hardwareOutputs(t, id);
                    e.hwOutput = std::vector<std::int64_t>(channels.begin(), channels.end());
                    e.armed = t.record.armed;
                    e.laneMute = t.laneMute;
                }
                const auto level = model::effectiveTrackLevel(s, id, e.at);
                e.requestedEffective = level.requestedDb;
                e.effective = level.appliedDb;
                e.effectiveMute = level.mute;
                e.soloSilenced = level.soloSilenced;
                e.mute = t.mute;
                e.solo = kSolo[static_cast<int>(t.solo)];
                for (Id f : t.chain) e.fx.push_back(f.str());
                for (const auto& it : s.items)
                    if (it.value->track == id) e.items.push_back(it.id.str());
                out.tracks.push_back(std::move(e));
                for (Id c2 : t.children) walk(c2, depth + 1);
            };
            for (Id master : s.project->masters) walk(master, 0);
            return out;
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<TrackMoveArgs, Empty> c("track.move", Kind::Edit);
        c.summary = "Move a track under another track or reorder it among its siblings.";
        c.description =
            "parent defaults to the track's current parent (a pure reorder); index defaults to "
            "the end of the destination's children. A track cannot move under itself or one of "
            "its own descendants.";
        c.tags = {"track"};
        c.args = schema::object<TrackMoveArgs>("track_move_args")
                     .field("track", &TrackMoveArgs::track, idArg("tr", "Track"))
                     .field("parent", &TrackMoveArgs::parent, idArg("tr", "Track"))
                     .field("index", &TrackMoveArgs::index, schema::integer().min(0))
                     .build();
        c.errors = {
            {"track.cycle", "the destination is inside the track", "choose another parent"}};
        c.examples = {{"Move a track to the master", j(R"({"track":"tr_1","parent":"tr_0"})"),
                       j("{}"), "song"}};
        c.run = [](const TrackMoveArgs& a, Context& ctx) -> Result<Empty> {
            const auto s = app(ctx).view();
            auto id = existing<model::Track>(s, a.track, "/track");
            if (!id) return std::move(id).error();
            if (*id == model::kMaster)
                return Error("track.strip_type", "tr_0 must remain the first root", "/track",
                             "reorder another master or move a channel/buss instead");
            const model::Track& track = *s.tracks.find(*id);
            if (track.type == model::StripType::Master) {
                if (a.parent)
                    return Error("track.strip_type", "masters have no parent", "/parent",
                                 "omit parent to reorder a master");
                auto p = app(ctx).txn().project();
                std::erase(p.masters, *id);
                auto at = a.index ? std::clamp<std::size_t>(*a.index, 1, p.masters.size())
                                  : p.masters.size();
                p.masters.insert(p.masters.begin() + static_cast<std::ptrdiff_t>(at), *id);
                app(ctx).txn().setProject(std::move(p));
                return Empty{};
            }
            const Id from = *track.parent;
            Id target = from;
            if (a.parent) {
                auto parent = existing<model::Track>(s, *a.parent, "/parent");
                if (!parent) return std::move(parent).error();
                target = *parent;
            }
            if (target == *id)
                return Error("track.cycle", "a track cannot be moved under itself", "/parent",
                             "choose another parent");
            if (target != model::kMaster && nestedUnder(s, *id, target))
                return Error("track.cycle", "a track cannot be moved under one of its own children",
                             "/parent", "choose a track outside it");
            // The send graph: a folder send or a route that already reaches the
            // track would close a feedback loop (the same check route.add uses).
            if (target != from)
                if (auto cycle = model::SignalPaths(s).cycle(*id, target)) {
                    return Error("track.cycle",
                                 "the move creates a cycle: " + cycleText(s, *cycle, true),
                                 "/parent", "choose a destination that does not feed this track");
                }
            if (s.tracks.find(target)->type == model::StripType::Channel)
                return Error("track.strip_type", "a channel cannot have children", "/parent",
                             "add a buss and place the channels under it");
            model::EditTxn& t = app(ctx).txn();
            t.modify<model::Track>(from, [&](model::Track& p) {
                p.children.erase(std::remove(p.children.begin(), p.children.end(), *id),
                                 p.children.end());
            });
            t.modify<model::Track>(target, [&](model::Track& p) {
                const auto at = a.index ? std::min<std::size_t>(static_cast<std::size_t>(*a.index),
                                                                p.children.size())
                                        : p.children.size();
                p.children.insert(p.children.begin() + static_cast<std::ptrdiff_t>(at), *id);
            });
            t.modify<model::Track>(*id, [&](model::Track& tr) { tr.parent = target; });
            return Empty{};
        };
        addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
    }();
}

}  // namespace supple::engine
