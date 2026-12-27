// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Effects on chains: fx.add, copy, move, remove, set and restart, and a plug-in's own state as
// an edit.
#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "plugins/fx_presets.h"
#include "plugins/plugin_inspect.h"
#include "supple/model/schemas.h"
#include "supple/model/session_edits.h"
#include "supple/model/signal_paths.h"
#include "supple/model/take_copy.h"

namespace supple::engine {
namespace {
struct FxRef {
    std::string fx;
};

struct FxAddArgs {
    std::optional<std::string> track, take;
    std::string plugin;
    std::optional<std::int64_t> index;
    std::optional<json::Value> patch;
    std::optional<std::string> chain;  // "main" (default) or "input"
};

struct FxAddResult {
    std::string fx, name;
    bool semantic = false;
    std::vector<std::string> chain;
};

struct FxSetArgs {
    std::string fx;
    std::optional<bool> bypass, offline, parallel, autoBypassOnSilence;
    std::optional<double> wet;
    std::optional<std::string> label;
    std::optional<model::Isolation> isolation;
    std::optional<int> oversampling;
    std::optional<model::PdcMode> pdc;
    std::optional<model::PinMap> pins;
    std::optional<model::MidiOutputMode> midiOutput;
};

struct FxMoveArgs {
    std::string fx;
    std::optional<std::string> track;
    std::int64_t index = 0;
};

struct FxCopyArgs {
    std::string fx, track, chain = "main";
    std::optional<std::int64_t> index;
    std::optional<bool> automation;
};

struct FxCopyResult {
    std::string fx;
    std::vector<std::string> chain;
};

struct StateArgs {
    std::string fx, state;
    std::optional<std::map<std::uint32_t, double>> params;  // as FxInstance has them
    std::optional<std::set<std::uint32_t>> displaced;
};

schema::Schema<FxRef> fxRefSchema() {
    return schema::object<FxRef>("fx_ref")
        .field("fx", &FxRef::fx, idArg("fx", "Plugin instance"))
        .build();
}

// Where a plug-in goes in a track's chain when the caller does not say:
// a note effect to the front, an instrument after the note effects there, one
// that sound goes into (a vocoder) right after the last instrument, which it
// would not hear from before it, and anything else to the end (none).
std::optional<std::int64_t> playingPlace(EngineApp& app, const model::Session& s, Id track,
                                         const host::PluginInfo& plugin,
                                         const model::FxInstance& added) {
    const auto noteEffect = [](const host::PluginInfo& p) {
        return std::find(p.features.begin(), p.features.end(), CLAP_PLUGIN_FEATURE_NOTE_EFFECT) !=
               p.features.end();
    };
    if (noteEffect(plugin)) return 0;
    if (!plugin.instrument) return {};
    const model::RecordedTxn* step = app.history().replayed();
    const auto ports = app.fx().ports({}, added);
    const bool hears = (!step || model::valuesAsNow(step->minor)) && ports && ports->in > 0;
    std::int64_t at = 0, behind = 0;
    bool leading = true;  // only note effects so far
    for (const Id fx : s.tracks.find(track)->chain) {
        ++behind;
        const auto known = app.plugins().find(s.fx.find(fx)->plugin.id);
        leading = leading && known && noteEffect(*known);
        if (leading || (hears && known && known->instrument)) at = behind;
    }
    return at;
}

// Where a step that a merge runs again puts a plug-in: its number counts on its own branch, and the
// chain may be shorter here. The merge puts it between the same others (model::keepOrder).
std::optional<std::int64_t> placeIn(EngineApp& app, const model::FxChain& chain,
                                    std::optional<std::int64_t> index) {
    if (!index || !app.history().replayed()) return index;
    return std::min(*index, static_cast<std::int64_t>(model::chainFx(app.txn(), chain).size()));
}

// The chain fx.add names: a track's main or input chain, or a take's own.
Result<model::FxChain> chainOf(const model::Session& s, const FxAddArgs& a) {
    if (a.track.has_value() == a.take.has_value())
        return Error("fx.target", "give track or take", "/track",
                     "track: a track's chain; take: a take's own chain (take FX)");
    const bool input = a.chain == "input";
    if (a.track) {
        const auto track = existing<model::Track>(s, *a.track, "/track");
        if (!track) return track.error();
        return model::FxChain{*track, input};
    }
    const auto take = existing<model::Take>(s, *a.take, "/take");
    if (!take) return take.error();
    if (input) return Error("fx.chain", "a take has one chain", "/chain", "leave chain out");
    return model::FxChain{*take, false};
}

// The output pins of a multi-out instrument (ADR-0020): its main pair on 1/2, each further
// output channel on a new one after the track's own as far as the track can grow, 0 past that.
// Empty when it has no auxiliary output or none fits.
std::vector<int> auxiliaryPins(EngineApp& app, const model::FxInstance& fx, int channels) {
    const auto ports = app.fx().ports({}, fx);
    if (!ports) return {};
    std::vector<int> out{1, 2};
    for (std::uint32_t ch = 0; ch < ports->auxChannels(); ++ch)
        out.push_back(channels < model::kMaxTrackChannels ? ++channels : 0);
    return out.size() > 2 && out[2] > 0 ? out : std::vector<int>{};
}

const schema::Schema<FxAddArgs>& fxAddSchema() {
    static const auto value =
        schema::object<FxAddArgs>("fx_add_args")
            .field("track", &FxAddArgs::track, idArg("tr", "Track"))
            .field("take", &FxAddArgs::take, idArg("tk", "Take"))
            .field("plugin", &FxAddArgs::plugin, schema::string().minLength(1))
            .field("index", &FxAddArgs::index, schema::integer().min(0))
            .field("patch", &FxAddArgs::patch,
                   schema::any().doc("Try plugin.describe first. Put knob values under params."))
            .field("chain", &FxAddArgs::chain,
                   schema::string().pattern("^(main|input)$", "main or input"))
            .build();
    return value;
}

Result<FxAddResult> fxAdd(const FxAddArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    const auto chain = chainOf(s, a);
    if (!chain) return chain.error();
    auto info = app.plugins().find(a.plugin);
    if (!info) return std::move(info).error().at("/plugin");
    if (a.plugin != info->id) {  // a name may mean another plug-in later
        SUPPLE_TRY(app.history().unrecorded("the plug-in's id"));
        FxAddArgs recorded = a;
        recorded.plugin = info->id;
        ctx.setResolvedArgs(fxAddSchema().encode(recorded));
    }
    model::FxInstance fx;
    fx.plugin = detail::pluginRef(*info);
    if (a.patch) {
        auto merged = app.fx().mergedPatch(fx, *a.patch, false);
        if (!merged) return patchError(std::move(merged).error());
        fx.patch = std::move(*merged);
    }
    // A track's main chain is the one that plays notes and can be given more channels. A take's
    // chain and the input chain keep the caller's order, and an effect's extra outputs stay
    // unconnected until pinned.
    const bool main = chain->owner.kind == model::Kind::Track && !chain->input;
    int channels = 0;
    if (main && info->instrument) {
        fx.pins.out = auxiliaryPins(app, fx, std::max(s.tracks.find(chain->owner)->channels, 2));
        if (!fx.pins.out.empty()) channels = *std::ranges::max_element(fx.pins.out);
    }
    const auto index = main && !a.index ? playingPlace(app, s, chain->owner, *info, fx)
                                        : placeIn(app, *chain, a.index);
    model::EditTxn& t = app.txn();
    const Id id = t.create(std::move(fx));
    SUPPLE_TRY(model::insertFx(t, *chain, id, index));
    if (channels)
        t.modify<model::Track>(chain->owner, [&](model::Track& tr) { tr.channels = channels; });
    return FxAddResult{id.str(), info->name, info->semantic, idStrings(model::chainFx(t, *chain))};
}

void addFxAdd(cmd::Registry& registry) {
    Command<FxAddArgs, FxAddResult> c("fx.add", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Insert a plugin into a track's (or a take's) FX chain and return its id.";
    c.mcpHint =
        "Find an instrument or effect with plugin.list. For semantic plugins give knob values "
        "in patch.params.";
    c.description =
        "Get an id or name from plugin.list. Try an initial patch in plugin.describe. "
        "For semantic plug-ins put knob values under patch.params. "
        "chain: main (default; the track's effects) or input (the recorded-input "
        "chain). take instead of track: the take's own chain (take FX) — the item plays "
        "through it before the track's input, cut to the item; an instrument there plays a "
        "MIDI take on its own. An instrument with outputs past its main pair (a multi-out "
        "sampler's Kick, Snare...) gets that many more channels on the track, and its "
        "pins.out sends each output there; route.matrix lists them and route.add "
        "{channels: {from: [3, 4]}} sends one to a buss. Without index, a note effect "
        "(an arpeggiator) goes to the front of the track's chain, ahead of what it plays, and "
        "an instrument after the note effects there, or after the last instrument if it "
        "takes audio in (a vocoder).";
    c.tags = {"fx"};
    c.args = fxAddSchema();
    c.result = schema::object<FxAddResult>("fx_add")
                   .field("fx", &FxAddResult::fx)
                   .field("name", &FxAddResult::name)
                   .field("semantic", &FxAddResult::semantic)
                   .field("chain", &FxAddResult::chain)
                   .build();
    c.errors = {{"plugin.unknown", "no such plugin", "closest ids in the hint; see plugin.list"}};
    c.examples = {
        {"An instrument on the bass track",
         j(R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})"),
         j(R"({"fx": "fx_1", "name": "Test Sine", "semantic": false, "chain": ["fx_1"]})"), "song"},
        {"An effect in the track's input chain",
         j(R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain", "chain": "input"})"),
         j(R"({"fx": "fx_1", "name": "<any>", "semantic": "<any>", "chain": ["fx_1"]})"), "song"},
        {"Take FX: a gain on the take of an item",
         j(R"({"take": "tk_1", "plugin": "com.suppleaudio.test.gain"})"),
         j(R"({"fx": "fx_1", "name": "<any>", "semantic": "<any>", "chain": ["fx_1"]})"),
         "song_with_item"}};
    c.run = fxAdd;
    addChecked(registry, std::move(c));
}

Result<Empty> fxRemove(const FxRef& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const auto id = existing<model::FxInstance>(app.view(), a.fx, "/fx");
    if (!id) return id.error();
    model::removeFx(app.txn(), *id);
    return Empty{};
}

void addFxRemove(cmd::Registry& registry) {
    Command<FxRef, Empty> c("fx.remove", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Remove a plugin instance (and its envelopes).";
    c.tags = {"fx"};
    c.args = fxRefSchema();
    c.examples = {{"Remove", j(R"({"fx": "fx_1"})"), j("{}"), "song_with_fx"}};
    c.run = fxRemove;
    addChecked(registry, std::move(c));
}

// Pins name channels their place has. `in` and `out` may go on past their pair with a channel for
// each further one of the plug-in, 0 leaving one unconnected.
Status checkPins(const model::PinMap& pins, const model::PinPlace& place) {
    using Place = model::PinPlace::Kind;
    const char* const more = place.kind == Place::Track  ? "track.set channels adds channels 3-128"
                             : place.kind == Place::Take ? "a take has the channels of its file"
                                                         : "an input has the channels that "
                                                           "track.set record_input names";
    constexpr std::size_t most = model::kMaxTrackChannels;
    const auto check = [&](const std::vector<int>& list, const std::string& name) -> Status {
        const std::string path = "/pins/" + name;
        if (list.size() > most)
            return Error("fx.pins", name + " names at most " + std::to_string(most) + " channels",
                         path, "e.g. [3, 4]");
        for (std::size_t k = 0; k < list.size(); ++k) {
            if (list[k] == 0 && k < 2)
                return Error("fx.pins", "channels count from 1", path + "/" + std::to_string(k),
                             "0 leaves only a channel past the first two unconnected");
            if (list[k] > place.channels)
                return Error("fx.pins",
                             "the " + std::string(place.what()) + " has " +
                                 std::to_string(place.channels) + " channels",
                             path + "/" + std::to_string(k), more);
        }
        return {};
    };
    SUPPLE_TRY(check(pins.in, "in"));
    SUPPLE_TRY(check(pins.out, "out"));
    return check(pins.key, "key");
}

Result<Empty> fxSet(const FxSetArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    const auto id = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!id) return id.error();
    if (a.pins && !a.pins->empty()) {
        const auto chain = model::chainOf(s, *id);
        if (!chain)
            return Error("fx.pins", "pins are for an FX chain", "/pins",
                         "in a rack cable.add connects a plug-in's channels: key_l and key_r its "
                         "key, in_more, key_more and out_more those past the pair");
        SUPPLE_TRY(checkPins(*a.pins, model::pinPlace(s, *chain)));
    }
    if ((a.parallel == true || a.pdc == model::PdcMode::Ignore) && !model::chainOf(s, *id))
        return Error("fx.chain_only",
                     std::string(a.parallel == true ? "parallel" : "pdc") + " is for an FX chain",
                     a.parallel == true ? "/parallel" : "/pdc",
                     "in a rack cables run plug-ins side by side, and rack.set {align} says "
                     "whether their latency is made up for");
    app.txn().modify<model::FxInstance>(*id, [&](model::FxInstance& f) {
        if (a.bypass) f.bypass = *a.bypass;
        if (a.offline) f.offline = *a.offline;
        if (a.wet) f.wet = *a.wet;
        if (a.label) f.label = *a.label;
        if (a.isolation) f.isolation = *a.isolation;
        if (a.parallel) f.parallel = *a.parallel;
        if (a.oversampling) f.oversampling = *a.oversampling;
        if (a.pdc) f.pdc = *a.pdc;
        if (a.autoBypassOnSilence) f.autoBypassOnSilence = *a.autoBypassOnSilence;
        if (a.pins) f.pins = *a.pins;
        if (a.midiOutput) f.midiOutput = *a.midiOutput;
    });
    if (a.wet) recordMove(ctx, {*id, std::string(model::kWetParam)}, *a.wet);
    if (a.wet && *a.wet != 100 && !mixesDry(app, *id, *s.fx.find(*id)))
        ctx.warn("fx.wet",
                 "an instrument has no dry sound to mix with, so its wet level is not heard; "
                 "its track's volume_db is its level",
                 "/wet");
    if (a.bypass) recordMove(ctx, {*id, std::string(model::kBypassParam)}, *a.bypass ? 1.0 : 0.0);
    return Empty{};
}

void addFxSet(cmd::Registry& registry) {
    Command<FxSetArgs, Empty> c("fx.set", Kind::Edit);
    c.summary = "Set how an effect runs: bypass, wet, isolation, parallel, oversampling, pins.";
    c.description =
        "isolation: in_process, dedicated (the plugin runs in a process of its own: a "
        "crash silences only it), shared_bridge (one process for all such plugins), "
        "inherit (as in Preferences: in_process unless set). pins: which channels of "
        "its place (1-based: the track's, which track.set channels gives up to 128; a take's, as "
        "many as its file has; an input's, as many as record_input names) the plugin reads "
        "({in: [l, r]}), writes ({out: [l, r]}) and keys from ({key: [3, 4]}: a detector on 3/4, "
        "for a plugin with a sidechain input); {} restores 1/2 in and out. Each goes on past "
        "two entries for a plugin with more (0: unconnected): its main input's channels 3, 4… "
        "(fx.describe input_channels; without a pin they hear silence), its key's "
        "(sidechain_channels), and its main output's "
        "(output_channels), then its auxiliary outputs in order; fx.add sets out for a "
        "multi-out instrument. midi_output, "
        "for a plug-in with note output (fx.describe outputs_notes): replace (default) "
        "gives the plug-ins after it, and the track's post-FX MIDI sends, only its output; "
        "merge adds its output to the MIDI that reached it. bypass and wet can be automated: "
        "env.add {fx, param: \"host.bypass\" or \"host.wet\"}. "
        "parallel: true runs it beside "
        "the one before it in the chain: both hear what reached that one, and what each plays "
        "is summed on the channels it writes. oversampling: 2, 4 or 8 runs it at so many times "
        "the rate, on every channel, for less aliasing; it adds latency. pdc: ignore leaves its "
        "latency out of the compensation, so that it sounds late (compensate: the default). "
        "auto_bypass_on_silence: true leaves a plugin out while it hears nothing, once it says "
        "that it may rest, which saves its work. Only CLAP plugins can say so; the stock ones do.";
    c.tags = {"fx"};
    c.errors = {{"fx.pins", "a pin names a channel that its place does not have",
                 "track.set channels gives a track more"},
                {"fx.chain_only", "parallel and pdc are for a chain, not for a rack",
                 "connect the plug-ins with cable.add; rack.set aligns their latency"}};
    c.args =
        schema::object<FxSetArgs>("fx_set_args")
            .field("fx", &FxSetArgs::fx, idArg("fx", "Plugin instance"))
            .field("bypass", &FxSetArgs::bypass)
            .field("offline", &FxSetArgs::offline)
            .field("wet", &FxSetArgs::wet,
                   schema::number().range(0, 100).unit(units::Unit::percent))
            .field("label", &FxSetArgs::label)
            .field("isolation", &FxSetArgs::isolation, model::schemaOf<model::Isolation>())
            .field("parallel", &FxSetArgs::parallel)
            .field("oversampling", &FxSetArgs::oversampling, model::oversamplingSchema())
            .field("pdc", &FxSetArgs::pdc, model::schemaOf<model::PdcMode>())
            .field("auto_bypass_on_silence", &FxSetArgs::autoBypassOnSilence)
            .field("pins", &FxSetArgs::pins, model::pinMapSchema())
            .field("midi_output", &FxSetArgs::midiOutput, model::schemaOf<model::MidiOutputMode>())
            .build();
    c.examples = {
        {"Half wet", j(R"({"fx": "fx_2", "wet": "50%"})"), j("{}"), "song_with_fx"},
        {"Key the plugin from channels 3/4", j(R"({"fx": "fx_1", "pins": {"key": [3, 4]}})"),
         j("{}"), "song_with_keymix_4ch"},
        {"Run it at four times the rate, beside the effect before it",
         j(R"({"fx": "fx_1", "oversampling": 4, "parallel": true})"), j("{}"), "song_with_fx"}};
    c.sets = cmd::Sets::Values;
    c.run = fxSet;
    addChecked(registry, std::move(c));
}

Result<Empty> fxRestart(const FxRef& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const auto id = existing<model::FxInstance>(app.view(), a.fx, "/fx");
    if (!id) return id.error();
    app.restartFx(*id);
    return Empty{};
}

void addFxRestart(cmd::Registry& registry) {
    Command<FxRef, Empty> c("fx.restart", Kind::Action);
    c.summary = "Recreate a plugin instance from its saved patch or state.";
    c.description =
        "engine.status lists failed instances in failed_fx and reasons in failed_errors. "
        "The new instance starts from the model's patch or state.";
    c.tags = {"fx"};
    c.args = fxRefSchema();
    c.examples = {{"Restart", j(R"({"fx": "fx_1"})"), j("{}"), "song_with_fx"}};
    c.run = fxRestart;
    addChecked(registry, std::move(c));
}

Result<Empty> fxMove(const FxMoveArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    const auto id = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!id) return id.error();
    auto& txn = app(ctx).txn();
    const auto from = model::chainOf(txn, *id);
    if (!from)
        return Error("fx.chain", "this plugin is in no chain", "/fx",
                     "use an fx id returned by fx.add, fx.copy or fx.chain.load");
    model::FxChain to = *from;
    if (a.track) {
        auto track = existing<model::Track>(s, *a.track, "/track");
        if (!track) return std::move(track).error();
        if (from->owner.kind == model::Kind::Take)
            return Error("fx.chain", "a take FX stays on its take", "/track",
                         "give only index to reorder the take's chain");
        if (from->input && *track != from->owner)
            return Error("fx.chain", "an input-chain effect stays on its track", "/track",
                         "remove it and add it to the other track's input chain");
        to.owner = *track;
    }
    model::takeOutFx(txn, *id);
    SUPPLE_TRY(model::insertFx(txn, to, *id, placeIn(app(ctx), to, a.index)));
    // The pins name channels of the old place.
    if (to != *from)
        txn.modify<model::FxInstance>(*id, [](model::FxInstance& fx) { fx.pins = {}; });
    return Empty{};
}

void addFxMove(cmd::Registry& registry) {
    Command<FxMoveArgs, Empty> c("fx.move", Kind::Edit);
    c.summary = "Move a plugin within a track chain or to another track.";
    c.description =
        "Works on the track's chain, on its input chain (an input-chain effect stays on its "
        "track) and on a take's chain (take FX stay on their take: index only).";
    c.tags = {"fx"};
    c.args = schema::object<FxMoveArgs>("fx_move_args")
                 .field("fx", &FxMoveArgs::fx, idArg("fx", "Plugin instance"))
                 .field("track", &FxMoveArgs::track, idArg("tr", "Track"))
                 .field("index", &FxMoveArgs::index, schema::integer().min(0))
                 .build();
    c.examples = {{"Move a gain first", j(R"({"fx":"fx_2","index":0})"), j("{}"), "song_with_fx"}};
    c.sets = cmd::Sets::Together;
    c.run = fxMove;
    addChecked(registry, std::move(c));
}

// Each key route into `source` again, into its copy, unless it would loop there. The copies of the
// routes join `copies`.
void copyKeys(Context& ctx, const model::Session& s, Id source, const model::FxChain& to,
              std::map<Id, Id>& copies) {
    model::EditTxn& txn = app(ctx).txn();
    const auto leave = [&](Id route, const std::string& why, const char* reason) {
        ctx.warn("fx.not_copied",
                 "the key route " + route.str() + " was not copied with the plug-in: " + why,
                 "/routes/" + route.str(), reason);
    };
    const Id copy = copies.at(source);
    model::SignalPaths paths(txn.preview(), model::SignalPaths::Scope::All);
    for (const auto& r : s.routes) {
        if (r.value->to.fx != source || !r.value->from.track) continue;
        const Id from = *r.value->from.track;
        if (to.input) {
            leave(r.id, "a plug-in in an input chain has no key input", "input");
        } else if (paths.reaches(to.owner, from)) {
            leave(r.id,
                  from == to.owner
                      ? "it comes from " + from.str() + ", the copy's own track"
                      : "it comes from " + from.str() + ", which " + to.owner.str() + " feeds",
                  "cycle");
        } else {
            model::Route key = *r.value;
            key.to.fx = copy;
            copies[r.id] = txn.create(std::move(key), r.id);
        }
    }
}

// What moves `source`, for its copy: key routes, envelopes and modulation.
void copyAutomation(Context& ctx, const model::Session& s, Id source, Id copy,
                    const model::FxChain& to) {
    model::EditTxn& txn = app(ctx).txn();
    std::map<Id, Id> copies{{source, copy}};
    copyKeys(ctx, s, source, to, copies);
    model::copyRoutesInto(s, txn, copies);
    if (clipKindOfFx(s, source)) {
        // On a strip they would play once, from the song's start.
        for (const auto& e : s.envelopes)
            if (e.value->target.object == source)
                ctx.warn("fx.not_copied",
                         "the envelope of " + e.value->target.param +
                             " was not copied with the plug-in: it counts from the start of its "
                             "clip",
                         "/envelopes/" + e.id.str(), "clip");
        copies.erase(source);
    }
    model::copyEnvelopesInto(s, txn, copies);
}

Result<FxCopyResult> fxCopy(const FxCopyArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    const auto source = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!source) return source.error();
    auto target = existing<model::Track>(s, a.track, "/track");
    if (!target) return std::move(target).error();
    detail::PreparedFx copy{*s.fx.find(*source), {}};
    const model::FxChain chain{*target, a.chain == "input"};
    if (model::chainOf(s, *source) != chain) copy.fx.pins = {};  // they name channels of its place
    SUPPLE_TRY(detail::captureLiveState(app, *source, copy.fx, copy.blob));
    const Id id = detail::installEffect(app, copy);
    SUPPLE_TRY(model::insertFx(app.txn(), chain, id, placeIn(app, chain, a.index)));
    if (*a.automation) copyAutomation(ctx, s, *source, id, chain);
    return FxCopyResult{id.str(), idStrings(model::chainFx(app.txn(), chain))};
}

void addFxCopy(cmd::Registry& registry) {
    cmd::Command<FxCopyArgs, FxCopyResult> c("fx.copy", cmd::Kind::Edit);
    c.summary = "Copy a plugin and its current settings into a track's FX chain.";
    c.description =
        "Adds a new instance of fx's plugin to track's main (default) or input chain, at index "
        "(default: the end), with the source's options (label, bypass, offline, wet, "
        "isolation, oversampling, parallel, pdc, auto_bypass_on_silence) and its settings as "
        "they are now: the "
        "running plugin's own state when the engine has one (editor edits included), else the "
        "model's patch or state. Its envelopes, the modulation routes into it and the key routes "
        "into its sidechain come too, so don't add them again; automation: false leaves them "
        "out. What the new place can't have is left out with a warning (fx.not_copied, "
        "modulation.not_copied): a key in an input chain or from a track the copy's track feeds, "
        "and the envelopes of a clip's effect, which count from the clip's start. Channel pins "
        "come along only within the same chain. The source stays where it is; "
        "use fx.move to move it. One undo step.";
    c.tags = {"fx"};
    c.args =
        schema::object<FxCopyArgs>("fx_copy_args")
            .field("fx", &FxCopyArgs::fx, schema::string().pattern("^fx_[0-9]+$", "fx id"))
            .field("track", &FxCopyArgs::track, schema::string().pattern("^tr_[0-9]+$", "track id"))
            .field("index", &FxCopyArgs::index, schema::integer().min(0))
            .field("chain", &FxCopyArgs::chain,
                   schema::string().pattern("^(main|input)$", "main or input"))
            .defaultValue(std::string("main"))
            .field("automation", &FxCopyArgs::automation,
                   schema::boolean().doc("Bring its envelopes, modulation and key routes too; "
                                         "default true"))
            .build();
    c.result = schema::object<FxCopyResult>("fx_copy_result")
                   .field("fx", &FxCopyResult::fx)
                   .field("chain", &FxCopyResult::chain)
                   .build();
    c.errors = {{"fx.unknown", "no such plugin instance",
                 "use an fx id returned by fx.add, fx.copy or fx.chain.load"},
                {"fx.index", "index is past the end of the chain", "use 0 to the chain's size"}};
    c.examples = {{"Duplicate a plugin at the end of its own chain",
                   j(R"({"fx":"fx_1","track":"tr_1"})"),
                   j(R"({"fx":"<any>","chain":["fx_1","fx_2","<any>"]})"), "song_with_fx"}};
    // Said in what a branch replays: a step that doesn't say was recorded by a build that copied
    // the plug-in alone, and has to make the same objects again.
    c.resolve = [](FxCopyArgs& a, Context& ctx) -> Status {
        if (!a.automation) a.automation = !app(ctx).history().replaying();
        return {};
    };
    c.run = fxCopy;
    addChecked(registry, std::move(c), {.copies = "fx"});
}

Result<Empty> fxStateCapture(const StateArgs& a, Context& ctx) {
    EngineApp& engine = app(ctx);
    const model::Session s = engine.view();
    auto id = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!id) return std::move(id).error();
    auto blob = detail::keptState(engine, a.state);
    if (!blob)
        return Error("fx.state_missing", "no kept version holds the state " + a.state, "/state",
                     "capture the plug-in's state again on this branch");
    model::FxInstance next = *s.fx.find(*id);
    next.state = a.state;
    if (a.params) next.params = *a.params;
    next.displaced = a.displaced.value_or(std::set<std::uint32_t>{});
    engine.txn().putBlob(a.state, std::move(blob));
    engine.txn().put<model::FxInstance>(*id, std::move(next));
    return Empty{};
}

// What PluginEdits logs when a plug-in's own state changed (its editor, a preset
// loaded inside it): merges replay it on another branch.
void addFxStateCapture(cmd::Registry& registry) {
    Command<StateArgs, Empty> c("fx.state.capture", Kind::Edit, cmd::Exposure::Internal);
    c.summary = "Record a plug-in's own state change as a replayable edit.";
    c.args = schema::object<StateArgs>("fx_state_capture_args")
                 .field("fx", &StateArgs::fx, idArg("fx", "Plug-in"))
                 .field("state", &StateArgs::state,
                        schema::string()
                            .pattern("^sha256:[0-9a-f]{64}$", "a state hash")
                            .doc("The state's blob hash, as the plug-in's state field holds it"))
                 .field("params", &StateArgs::params, model::paramValuesSchema())
                 .field("displaced", &StateArgs::displaced, model::paramIdsSchema())
                 .build();
    c.run = fxStateCapture;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerFxCommands(cmd::Registry& registry) {
    addFxAdd(registry);
    addFxCopy(registry);
    addFxMove(registry);
    addFxRemove(registry);
    addFxSet(registry);
    addFxRestart(registry);
    addFxStateCapture(registry);
}
}  // namespace supple::engine
