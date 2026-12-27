// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// route.*: sends between tracks, racks, plug-in keys and MIDI ports.
#include <algorithm>

#include "commands/command_helpers.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"
#include "supple/model/signal_paths.h"

namespace supple::engine {
namespace {

// What route.add and route.set share.
struct RouteFields {
    std::optional<std::string> to, fx;
    std::optional<model::Tap> tap;
    std::optional<double> volumeDb;
    std::optional<model::RoutePan> pan;
    std::optional<bool> mute, mono, phaseInvert;
    std::optional<model::ChannelMap> channels;
    std::optional<model::MidiRouting> midi;
    std::optional<std::string> toMidi;
};

struct RouteAddArgs : RouteFields {
    std::string from;
};

struct RouteSetArgs : RouteFields {
    std::string route;
    std::optional<std::string> from;
};

struct RouteRef {
    std::string route;
};

struct RouteEntry {
    std::string id, from, to, fx, tap;
    double volumeDb = 0;
    model::RoutePan pan;
    bool mute = false, mono = false, phaseInvert = false;
    model::ChannelMap channels;
    std::optional<model::MidiRouting> midi;
    std::optional<std::string> fromMidi, toMidi;
};

struct RouteList {
    std::vector<RouteEntry> routes;
};

schema::Schema<model::ChannelMap> channelMapSchema() {
    return schema::object<model::ChannelMap>("channel_map")
        .field("from", &model::ChannelMap::from,
               schema::arrayOf(schema::integerOf<int>().range(1, model::kMaxTrackChannels)))
        .field("to", &model::ChannelMap::to,
               schema::arrayOf(schema::integerOf<int>().range(1, model::kMaxTrackChannels)))
        .build();
}

// Canonical ids internally; the object form names a route end explicitly.
auto routeEndArg() {
    auto exported =
        json::parse(
            R"({"oneOf":[{"type":"string","pattern":"^(tr|mo)_[0-9]+$"},{"type":"object","properties":{"module":{"type":"string","pattern":"^mo_[0-9]+$"}},"required":["module"],"additionalProperties":false},{"type":"object","properties":{"track":{"type":"string","pattern":"^tr_[0-9]+$"}},"required":["track"],"additionalProperties":false}]})")
            .value();
    return schema::Schema<std::string>(
        "route_end",
        [](const json::Value& v, std::string& out, schema::DecodeCtx& ctx,
           const std::string& path) {
            const json::Value* id = &v;
            std::string_view kind;
            if (v.isObject() && v.size() == 1) {
                if ((id = v.find("module")))
                    kind = "mo";
                else if ((id = v.find("track")))
                    kind = "tr";
            }
            auto parsed = id && id->isString() ? model::Id::parse(id->asString()) : std::nullopt;
            if (!parsed ||
                (parsed->kind != model::Kind::Track && parsed->kind != model::Kind::Module) ||
                (!kind.empty() && id->asString().substr(0, 2) != kind)) {
                ctx.error("schema.type", "expected a track or module route end", path,
                          "use tr_N, mo_N, {track: tr_N} or {module: mo_N}");
                return false;
            }
            out = id->asString();
            return true;
        },
        [](const std::string& id) { return json::Value(id); }, exported);
}

auto midiRouteArgs() {
    auto b = schema::object<model::MidiRouting>("midi_routing");
    b.field("from_channel", &model::MidiRouting::fromChannel,
            schema::integerOf<int>().range(0, 16));
    b.defaultValue(0);
    b.field("to_channel", &model::MidiRouting::toChannel, schema::integerOf<int>().range(0, 16));
    b.defaultValue(0);
    return b.build();
}

template <class T>
schema::Schema<T> routeArgsSchema(const char* name) {
    auto b = schema::object<T>(name);
    if constexpr (std::is_same_v<T, RouteSetArgs>)
        b.field("route", &RouteSetArgs::route, idArg("sd", "Route"));
    return b.field("from", &T::from, routeEndArg())
        .field("to", &RouteFields::to, routeEndArg())
        .field("to_midi", &RouteFields::toMidi,
               schema::string().minLength(1).doc(
                   "Exact hardware MIDI output name; requires midi: {} and replaces to/fx."))
        .field("midi", &RouteFields::midi,
               midiRouteArgs().doc("MIDI send routing; {} means every channel unchanged. Channel "
                                   "values 0..16: from 0 = all, to 0 = original."))
        .field("fx", &RouteFields::fx,
               idArg("fx", "Plugin instance")
                   .doc("Feed this plug-in's sidechain (key) input instead of a track's "
                        "input; `to` may be left out"))
        .field("tap", &RouteFields::tap, model::schemaOf<model::Tap>())
        .field("volume_db", &RouteFields::volumeDb,
               schema::number().range(model::kSilenceDb, 12).unit(units::Unit::dB))
        .field("pan", &RouteFields::pan, model::routePanSchema())
        .field("mute", &RouteFields::mute)
        .field("mono", &RouteFields::mono,
               schema::boolean().doc("Sum the source to mono before the pan"))
        .field("phase_invert", &RouteFields::phaseInvert)
        .field("channels", &RouteFields::channels,
               channelMapSchema().doc(
                   "Which source channel feeds which destination channel, pair by pair: "
                   "{from: [1, 2], to: [2, 1]} swaps, {from: [1, 1], to: [1, 2]} sends the left "
                   "channel to both, {from: [], to: []} restores the identity"))
        .build();
}

// Makes a route from route.add's or route.set's fields. Its ends say what kind it is:
// a hardware MIDI input, a rack's Out into a buss (a rack send), MIDI, or audio between
// tracks, into a rack or into a plug-in's key.
class RouteBuilder {
  public:
    RouteBuilder(EngineApp& app, const model::Session& s, const RouteFields& fields)
        : app_(app), s_(s), fields_(fields) {}

    Result<model::Route> add(const std::string& from) { return build(from, std::nullopt); }
    Result<model::Route> change(Id route, const std::optional<std::string>& from) {
        route_ = *s_.routes.find(route);
        return build(from, route);
    }

  private:
    Result<model::Route> build(const std::optional<std::string>& from, std::optional<Id> self) {
        if (fields_.midi) route_.midi = *fields_.midi;
        if (from) SUPPLE_TRY(setSource(*from));
        SUPPLE_TRY(setDestination());
        newEnds_ = from || fields_.to || fields_.fx;
        if (route_.from.midiDevice) {
            SUPPLE_TRY(deviceInput());
            return std::move(route_);
        }
        model::SignalPaths paths(s_, model::SignalPaths::Scope::Routing, self);
        if (!route_.midi && route_.from.module && !route_.to.midiDevice)
            SUPPLE_TRY(rackSend(paths, self));
        else if (route_.midi || route_.from.module || route_.to.midiDevice)
            SUPPLE_TRY(midiSend(paths));
        else
            SUPPLE_TRY(audioSend(paths));
        return std::move(route_);
    }

    // --- the ends ---

    Status setSource(const std::string& from) {
        route_.from = model::RouteEnd{};
        if (from.starts_with("mo_")) {
            auto id = existing<model::RackModule>(s_, from, "/from");
            if (!id) return std::move(id).error();
            route_.from.module = *id;
        } else {
            auto id = existing<model::Track>(s_, from, "/from");
            if (!id) return std::move(id).error();
            route_.from.track = *id;
        }
        return {};
    }

    Status setDestination() {
        if (fields_.toMidi) {
            if (fields_.to || fields_.fx)
                return Error("route.endpoint",
                             "choose one MIDI output or track/module/key destination", "/to_midi",
                             "omit to and fx when using to_midi");
            route_.to = {};
            route_.to.midiDevice = *fields_.toMidi;
        } else if (fields_.fx) {
            return setKey(*fields_.fx);
        } else if (fields_.to && fields_.to->starts_with("mo_")) {
            auto to = existing<model::RackModule>(s_, *fields_.to, "/to");
            if (!to) return std::move(to).error();
            if (s_.modules.find(*to)->type !=
                (route_.midi ? model::kNotesModule : model::kInModule))
                return Error("route.endpoint", *fields_.to + " is not a compatible module", "/to",
                             "audio sends reach In modules; MIDI sends reach Notes modules "
                             "(rack.get)");
            route_.to = {};
            route_.to.module = *to;
        } else if (fields_.to) {
            auto to = existing<model::Track>(s_, *fields_.to, "/to");
            if (!to) return std::move(to).error();
            route_.to = {};
            route_.to.track = *to;
        }
        return {};
    }

    // A plug-in's sidechain input (ADR-0020).
    Status setKey(const std::string& text) {
        if (route_.midi)
            return Error("route.endpoint", "a plug-in key is an audio-only destination", "/fx",
                         "send MIDI to a channel or a Notes module with to");
        auto fx = existing<model::FxInstance>(s_, text, "/fx");
        if (!fx) return std::move(fx).error();
        const auto owner = model::trackOfFx(s_, *fx);
        if (!owner)
            return Error("route.fx", text + " is not in a track's FX chain", "/fx",
                         model::moduleOfFx(s_, *fx)
                             ? "in a rack cables key it: route the track to an In module and "
                               "connect that to the plug-in's key_l and key_r"
                             : "key routes feed plug-ins in track chains (not take or input FX)");
        if (fields_.to && *fields_.to != owner->str())
            return Error("route.endpoint", text + " is on " + owner->str() + ", not " + *fields_.to,
                         "/to", "leave out `to` or give " + owner->str());
        auto channels = app_.fx().sidechainChannels(*s_.fx.find(*fx));
        if (!channels) return std::move(channels).error().at("/fx");
        if (*channels == 0)
            return Error("route.no_sidechain", text + " has no sidechain input", "/fx",
                         "choose a plug-in with a key input (fx.describe shows `sidechain`)");
        route_.to = {};
        route_.to.fx = *fx;
        return {};
    }

    // --- what each kind can carry ---

    bool audioControls() const {
        return fields_.volumeDb || fields_.pan || fields_.mono || fields_.phaseInvert ||
               fields_.channels || fields_.fx;
    }
    // A route that had them, of another kind, keeps none.
    void dropAudioControls() {
        route_.volumeDb = 0;
        route_.pan = {};
        route_.mono = route_.phaseInvert = false;
        route_.channels = {};
    }
    bool learnsOther(std::initializer_list<std::string_view> allowed) const {
        return std::any_of(route_.learn.begin(), route_.learn.end(), [&](const auto& l) {
            return std::find(allowed.begin(), allowed.end(), l.param) == allowed.end();
        });
    }
    Status refuseCycle(model::SignalPaths& paths, Id from, Id to, const char* hint) const {
        if (const auto cycle = paths.cycle(from, to))
            return Error("route.cycle", "route creates a cycle: " + cycleText(s_, *cycle, true),
                         "/to", hint);
        return {};
    }

    Status deviceInput() {
        if (!route_.to.track || route_.to.midiDevice || route_.to.fx || route_.to.module)
            return Error("route.endpoint", "MIDI device inputs feed channels", "/to",
                         "use track.set record_midi to choose the channel's input");
        if (audioControls())
            return Error("route.midi", "audio controls do not apply to a MIDI input", "/midi",
                         "use mute and MIDI channel routing");
        if (fields_.mute) route_.mute = *fields_.mute;
        return {};
    }

    // A rack's Out into a buss or master, after its decode, at the route's level and
    // mute (ADR-0062).
    Status rackSend(model::SignalPaths& paths, std::optional<Id> self) {
        const Id source = *route_.from.module;
        if (self)
            for (const auto& t : s_.tracks)
                if (t.value->record.input == *self)
                    return Error("route.in_use",
                                 self->str() + " is " + t.id.str() + "'s input, not a send",
                                 fields_.to ? "/to" : "/route",
                                 "keep " + self->str() + " as " + t.id.str() +
                                     "'s input; add a rack send with route.add {from: {module: \"" +
                                     source.str() + "\"}, to}");
        const auto* module = s_.modules.find(source);
        if (module->type != model::kOutModule)
            return Error("route.endpoint", source.str() + " is not an Out module", "/from",
                         "audio leaves a rack from an Out module; Note Out sends MIDI (midi: {})");
        const auto* target = route_.to.track ? s_.tracks.find(*route_.to.track) : nullptr;
        if (!target)
            return Error("route.endpoint", "a rack's Out sends to a buss or master", "/to",
                         "give to: a buss or master (track.list)");
        if (target->type == model::StripType::Channel)
            return Error("route.strip_type", "a rack's Out feeds a channel as its input", "/to",
                         "use track.set {track, record_rack: \"" + source.str() +
                             "\"}, or send to a buss or master");
        for (const auto& [given, path] :
             {std::pair{fields_.tap.has_value(), "/tap"},
              std::pair{fields_.pan.has_value(), "/pan"},
              std::pair{fields_.mono.has_value(), "/mono"},
              std::pair{fields_.phaseInvert.has_value(), "/phase_invert"},
              std::pair{fields_.channels.has_value(), "/channels"}})
            if (given)
                return Error("route.rack_send", "a rack send has level and mute only", path,
                             "pan, polarity and channel routing belong in the rack or on the buss");
        if (learnsOther({"volume", "mute"}))
            return Error("route.rack_send", "a rack send can learn level and mute only", "/from",
                         "remove the route's other route.learn bindings first");
        SUPPLE_TRY(refuseCycle(paths, module->rack, *route_.to.track,
                               "choose a destination that does not feed the rack"));
        const double level = route_.volumeDb;
        dropAudioControls();
        route_.tap = model::Tap::PostFader;
        route_.volumeDb = fields_.volumeDb.value_or(level);
        if (fields_.mute) route_.mute = *fields_.mute;
        return {};
    }

    Status midiSend(model::SignalPaths& paths) {
        const model::RouteEnd &from = route_.from, &to = route_.to;
        const auto* module = from.module ? s_.modules.find(*from.module) : nullptr;
        const auto* source = from.track ? s_.tracks.find(*from.track) : nullptr;
        const auto* targetTrack = to.track ? s_.tracks.find(*to.track) : nullptr;
        const auto* targetModule = to.module ? s_.modules.find(*to.module) : nullptr;
        const auto channel = [](const model::Track* t) {
            return t && t->type == model::StripType::Channel;
        };
        if (!route_.midi || !(module ? module->type == model::kNotesOutModule : channel(source)) ||
            !(to.midiDevice ||
              (targetModule ? targetModule->type == model::kNotesModule : channel(targetTrack))))
            return Error("route.endpoint", "MIDI sends connect channels, Note Out and Notes", "/to",
                         "send from a channel or Note Out to a channel or Notes; set midi: {}");
        if (audioControls())
            return Error("route.midi", "audio controls do not apply to a MIDI send", "/midi",
                         "use tap, mute and MIDI channel routing");
        const Id start = module ? module->rack : *from.track;
        if (!to.midiDevice)
            SUPPLE_TRY(refuseCycle(paths, start, targetModule ? targetModule->rack : *to.track,
                                   "choose a destination that does not feed the source"));
        if (to.track)
            for (Id follower : model::midiFollowers(s_, *to.track, start))
                SUPPLE_TRY(refuseCycle(paths, start, s_.modules.find(follower)->rack,
                                       "choose a channel whose Notes readers do not feed the "
                                       "source"));
        if (learnsOther({"mute"}))
            return Error("route.midi", "MIDI sends can learn mute only", "/midi",
                         "remove other route.learn bindings before converting the send");
        dropAudioControls();
        if (fields_.tap) route_.tap = *fields_.tap;
        if (fields_.mute) route_.mute = *fields_.mute;
        return {};
    }

    Status audioSend(model::SignalPaths& paths) {
        const model::RouteEnd& to = route_.to;
        const std::optional<Id> target = to.module ? s_.modules.find(*to.module)->rack
                                         : to.fx   ? model::trackOfFx(s_, *to.fx)
                                                   : to.track;
        if (!route_.from.track || !target)
            return Error("route.endpoint", "a source track and a destination are required", "",
                         "give from and to (a track) or fx (a plug-in's key)");
        const model::Track& source = *s_.tracks.find(*route_.from.track);
        if (!to.fx && source.type == model::StripType::Master)
            return Error("route.strip_type", "masters are terminal", "/from",
                         "masters feed hardware outputs and renders; use a buss to group");
        SUPPLE_TRY(refuseCycle(paths, *route_.from.track, *target,
                               "choose a destination that does not feed the source"));
        if (to.track && s_.tracks.find(*target)->type == model::StripType::Channel)
            return Error("route.strip_type", "a channel accepts only hardware audio", "/to",
                         "add a buss and route the channels into it; use fx for a key");
        if (fields_.tap) route_.tap = *fields_.tap;
        if (fields_.volumeDb) route_.volumeDb = *fields_.volumeDb;
        if (fields_.pan) route_.pan = *fields_.pan;
        if (fields_.mute) route_.mute = *fields_.mute;
        if (fields_.mono) route_.mono = *fields_.mono;
        if (fields_.phaseInvert) route_.phaseInvert = *fields_.phaseInvert;
        if (fields_.channels) route_.channels = *fields_.channels;
        // The main pair, plus a strip's auxiliary channels, or those of a wide key.
        if (fields_.channels || newEnds_) {
            int there = 2;
            if (to.track) {
                there = s_.tracks.find(*to.track)->channels;
            } else if (to.fx) {
                if (const auto key = app_.fx().sidechainChannels(*s_.fx.find(*to.fx)))
                    there = static_cast<int>(*key);
            }
            return checkChannels(std::max(2, source.channels), std::max(2, there));
        }
        return {};
    }

    // The map against what its ends have; 1 to 1 and 2 to 2 is no map.
    Status checkChannels(int sourceChannels, int targetChannels) {
        const model::ChannelMap& map = route_.channels;
        if (map.from.size() != map.to.size())
            return Error("route.channels", "channels.from and channels.to differ in length",
                         "/channels", "pair them: {from: [1, 2], to: [2, 1]}");
        const std::string more = fields_.channels ? "track.set channels adds channels 3-128"
                                                  : "give channels for the route's new ends";
        for (std::size_t k = 0; k < map.from.size(); ++k) {
            if (map.from[k] > sourceChannels)
                return Error("route.channels",
                             "the source has " + std::to_string(sourceChannels) + " channels",
                             "/channels/from/" + std::to_string(k), more);
            if (map.to[k] > targetChannels)
                return Error("route.channels",
                             "the destination has " + std::to_string(targetChannels) + " channels",
                             "/channels/to/" + std::to_string(k),
                             route_.to.fx ? "a key has the channels that fx.describe gives as "
                                            "sidechain_channels, two at least"
                                          : more);
        }
        if (map.from == std::vector<int>{1, 2} && map.to == std::vector<int>{1, 2})
            route_.channels = {};
        return {};
    }

    EngineApp& app_;
    const model::Session& s_;
    const RouteFields& fields_;
    model::Route route_;
    bool newEnds_ = false;
};

// Says when the route takes from a frozen track what its print doesn't hold.
void warnOfPrint(Context& ctx, Id route) {
    const auto s = app(ctx).view();
    const model::Route& r = *s.routes.find(route);
    if (r.midi || r.tap != model::Tap::PreFx || !r.from.track) return;
    if (const auto lack = model::frozenWithoutTap(s, *r.from.track))
        ctx.warn("freeze.pre_fx", *lack, "/tap");
}

void addRouteAdd(cmd::Registry& registry) {
    Command<RouteAddArgs, IdResult> c("route.add", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Send audio between tracks, or MIDI between channels and rack modules.";
    c.mcpHint =
        "The destination must not feed the source. Use fx instead of to for sidechain audio.";
    c.description =
        "The destination must not feed the source. Master accepts routes. With fx instead of "
        "to, the send feeds that plug-in's sidechain (key) input — e.g. a kick keying a "
        "compressor on the bass; it is delay-compensated, and soloing the keyed track does not "
        "stop the key. tap pre_fx takes what goes into the first insert: items and monitored "
        "input, no sound of an instrument. MIDI sends use channel or Note Out sources and channel "
        "or Notes "
        "destinations, midi: {} "
        "(all channels unchanged); from_channel filters and to_channel remaps, 0..16 "
        "with 0 meaning all/original. to_midi selects a hardware MIDI output by exact name "
        "instead of to. Missing outputs warn while audio keeps playing. A rack's Out module "
        "(from: mo_N) sends audio to a buss or master: a rack send, added after the "
        "destination's console decode, never encoded, with level and mute only; it "
        "follows the mute and solo of the rack's home channel.";
    c.tags = {"route", "mix"};
    c.args = routeArgsSchema<RouteAddArgs>("route_add_args");
    c.result = idResultSchema();
    c.errors = {{"route.cycle", "the send would feed back", "choose another destination"},
                {"route.no_sidechain", "the plug-in has no key input", "pick another plug-in"},
                {"route.endpoint", "MIDI sends need channel or note-module endpoints",
                 "use from: {module: mo_N}, to: {track: tr_N}, midi: {}"},
                {"route.midi", "MIDI routing or audio controls do not apply to these endpoints",
                 "use channel/Note Out to channel/Notes for MIDI; omit audio controls"},
                {"route.rack_send", "a rack send has level and mute only",
                 "pan, polarity and channel routing belong in the rack or on the buss"}};
    c.examples = {
        {"Send a track to the master", j(R"({"from":"tr_1","to":"tr_0","volume_db":"-6 dB"})"),
         j(R"({"id":"sd_1"})"), "song"},
        {"Key a plug-in from a track, before its fader",
         j(R"({"from":"tr_1","fx":"fx_1","tap":"pre_fader"})"), j(R"({"id":"sd_1"})"),
         "song_with_keymix"},
        {"Play a channel's instrument from Note Out",
         j(R"({"from":{"module":"mo_4"},"to":{"track":"tr_2"},"midi":{}})"), j(R"({"id":"sd_2"})"),
         "song_with_note_out"},
        {"Send a rack's Out to a buss",
         j(R"({"from":{"module":"mo_1"},"to":"tr_2","volume_db":"-6 dB"})"), j(R"({"id":"sd_2"})"),
         "song_with_rack_buss"}};
    c.run = [](const RouteAddArgs& a, Context& ctx) -> Result<IdResult> {
        const model::Session s = app(ctx).view();
        auto route = RouteBuilder(app(ctx), s, a).add(a.from);
        if (!route) return std::move(route).error();
        const Id id = app(ctx).txn().create(std::move(*route));
        warnOfPrint(ctx, id);
        return IdResult{id.str()};
    };
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
}

Result<Empty> routeSet(const RouteSetArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    auto id = existing<model::Route>(s, a.route, "/route");
    if (!id) return std::move(id).error();
    auto route = RouteBuilder(app(ctx), s, a).change(*id, a.from);
    if (!route) return std::move(route).error();
    app(ctx).txn().put<model::Route>(*id, std::move(*route));
    warnOfPrint(ctx, *id);
    if (a.volumeDb) recordMove(ctx, {*id, "volume"}, *a.volumeDb);
    if (a.pan && a.pan->percent) recordMove(ctx, {*id, "pan"}, *a.pan->percent);
    if (a.mute) recordMove(ctx, {*id, "mute"}, *a.mute ? 1.0 : 0.0);
    return Empty{};
}

void addRouteSet(cmd::Registry& registry) {
    Command<RouteSetArgs, Empty> c("route.set", Kind::Edit);
    c.summary = "Change a route's endpoints, tap, level, pan, mute, or channel map.";
    c.description =
        "Only the given fields change. A level, pan or mute that a drawn envelope plays is kept "
        "but not heard (warning automation.overrides); an envelope of one point follows it.";
    c.tags = {"route", "mix"};
    c.args = routeArgsSchema<RouteSetArgs>("route_set_args");
    c.examples = {
        {"Mute a route", j(R"({"route":"sd_1","mute":true})"), j("{}"), "song_with_route"},
        {"Swap left and right", j(R"({"route":"sd_1","channels":{"from":[1,2],"to":[2,1]}})"),
         j("{}"), "song_with_route"}};
    c.errors = {{"route.channels", "the map pairs channels the tracks do not have",
                 "pair 1 and 2: {from: [1, 2], to: [2, 1]}"},
                {"route.endpoint", "MIDI sends need channel or note-module endpoints",
                 "send channel/Note Out MIDI to a channel or Notes module"},
                {"route.midi", "audio controls do not apply to MIDI routes",
                 "use mute and MIDI channel routing"},
                {"route.rack_send", "a rack send has level and mute only",
                 "pan, polarity and channel routing belong in the rack or on the buss"},
                {"route.in_use", "sd_1 is tr_1's input, not a send",
                 "keep sd_1 as tr_1's input; add a rack send with route.add"}};
    c.sets = cmd::Sets::Values;
    c.run = routeSet;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
}

void addRouteRemove(cmd::Registry& registry) {
    Command<RouteRef, Empty> c("route.remove", Kind::Edit);
    c.summary = "Remove a send.";
    c.tags = {"route"};
    c.args = schema::object<RouteRef>("route_ref")
                 .field("route", &RouteRef::route, idArg("sd", "Route"))
                 .build();
    c.examples = {{"Remove", j(R"({"route":"sd_1"})"), j("{}"), "song_with_route"}};
    c.run = [](const RouteRef& a, Context& ctx) -> Result<Empty> {
        const auto s = app(ctx).view();
        auto id = existing<model::Route>(s, a.route, "/route");
        if (!id) return std::move(id).error();
        for (const auto& e : s.tracks)
            if (e.value->record.input == *id || e.value->record.midiInput == *id)
                return Error("route.in_use", a.route + " is a record input on " + e.id.str(),
                             "/route", "change that track's record input first");
        app(ctx).txn().remove<model::Route>(*id);
        return Empty{};
    };
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
}

Result<RouteList> routeList(const cmd::NoArgs&, Context& ctx) {
    RouteList out;
    const auto view = app(ctx).view();
    for (const auto& e : view.routes) {
        const auto& r = *e.value;
        const auto target = r.to.module ? r.to.module
                            : r.to.fx   ? model::trackOfFx(view, *r.to.fx)
                                        : r.to.track;
        const auto source = r.from.module ? r.from.module : r.from.track;
        out.routes.push_back({e.id.str(), source ? source->str() : "", target ? target->str() : "",
                              r.to.fx ? r.to.fx->str() : "",
                              r.tap == model::Tap::PostFader  ? "post_fader"
                              : r.tap == model::Tap::PreFader ? "pre_fader"
                                                              : "pre_fx",
                              r.volumeDb, r.pan, r.mute, r.mono, r.phaseInvert, r.channels, r.midi,
                              r.from.midiDevice, r.to.midiDevice});
    }
    return out;
}

void addRouteList(cmd::Registry& registry) {
    Command<cmd::NoArgs, RouteList> c("route.list", Kind::Query);
    c.summary = "List sends with endpoints and mixer settings.";
    c.tags = {"route"};
    auto entry = schema::object<RouteEntry>("route_entry")
                     .field("id", &RouteEntry::id)
                     .field("from", &RouteEntry::from)
                     .field("to", &RouteEntry::to)
                     .field("fx", &RouteEntry::fx)
                     .field("tap", &RouteEntry::tap)
                     .field("volume_db", &RouteEntry::volumeDb)
                     .field("pan", &RouteEntry::pan, model::routePanSchema())
                     .field("mute", &RouteEntry::mute)
                     .field("mono", &RouteEntry::mono)
                     .field("phase_invert", &RouteEntry::phaseInvert)
                     .field("channels", &RouteEntry::channels, channelMapSchema())
                     .field("midi", &RouteEntry::midi, midiRouteArgs())
                     .field("from_midi", &RouteEntry::fromMidi)
                     .field("to_midi", &RouteEntry::toMidi)
                     .build();
    c.result = schema::object<RouteList>("route_list")
                   .field("routes", &RouteList::routes, schema::arrayOf(entry))
                   .build();
    c.examples = {{"No sends yet", j("{}"), j(R"({"routes":[]})"), "empty"}};
    c.run = routeList;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerRouteCommands(cmd::Registry& registry) {
    addRouteAdd(registry);
    addRouteSet(registry);
    addRouteRemove(registry);
    addRouteList(registry);
}

}  // namespace supple::engine
