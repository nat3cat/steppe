// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// track.set: a strip's mixer settings, type, recording input and place in its groups.
#include <algorithm>

#include "commands/command_helpers.h"
#include "supple/model/groups.h"
#include "supple/model/schemas.h"
#include "supple/model/session_edits.h"
#include "supple/model/signal_paths.h"

namespace supple::engine {
namespace {

struct TrackSetArgs {
    std::string track;
    bool bypassGroups = false;
    std::optional<std::string> name, color, notes;
    std::optional<double> volumeDb, pan;
    std::optional<model::PanMode> panMode;
    std::optional<double> width, panLeft, panRight;
    schema::Clearable<model::PanLaw> panLaw;  // {db, boost}, or null: the project's
    std::optional<model::StripType> type;
    std::optional<bool> mute, phaseInvert, mono;
    std::optional<std::string> solo;
    std::optional<bool> armed;
    schema::Clearable<std::vector<std::int64_t>>
        recordInput;  // channels, or null: no hardware audio
    schema::Clearable<std::string> recordMidi;
    schema::Clearable<std::string> recordRack;  // an Out module (ADR-0062), or null: none
    std::optional<std::int64_t> midiChannel;
    std::optional<model::RecordMode> recordMode;
    std::optional<model::Monitor> monitor;
    std::optional<bool> parentSend, collapsed;
    std::optional<model::TrackTimebase> timebase;
    std::optional<std::int64_t> channels;
    std::optional<std::vector<std::int64_t>> hwOutput;
    std::optional<bool> laneMute;
    std::optional<model::ChainMidi> chainMidi;
};

Error stripError(std::string message, std::string path, std::string hint) {
    return Error("track.strip_type", std::move(message), std::move(path), std::move(hint));
}

// One run of track.set: `was` is the track before it.
class TrackSetter {
  public:
    TrackSetter(const TrackSetArgs& args, Context& context, Id track)
        : a(args),
          ctx(context),
          app(engine::app(context)),
          s(app.view()),
          id(track),
          was(*s.tracks.find(track)),
          type(args.type.value_or(was.type)) {}

    Status run() {
        SUPPLE_TRY(checkStrip());
        SUPPLE_TRY(checkClipsAndSends());
        SUPPLE_TRY(checkInputs());
        SUPPLE_TRY(checkOutputs());
        if (type != was.type) retype();
        SUPPLE_TRY(setInput());
        app.txn().modify<model::Track>(id, [&](model::Track& t) { setFields(t); });
        if (a.timebase && *a.timebase != was.timebase) keepItemPlaces();
        if (!a.bypassGroups) spreadToGroups();
        recordMoves();
        nameUnheard();
        return checkGraph();
    }

  private:
    // Which settings a strip of this type has.
    Status checkStrip() const;
    // What the track holds that its new type cannot.
    Status checkClipsAndSends() const;
    Status checkInputs() const;
    Status checkOutputs() const;
    void retype();
    Status setInput();
    void setFields(model::Track& t) const;
    // Its items that inherit the track's timebase stay where they are.
    void keepItemPlaces();
    // Each linked attribute goes to the group's other tracks once, relative to
    // what they had before this edit.
    void spreadToGroups();
    template <class Change>
    void spread(std::string_view attribute, Change change);
    void spreadPan();
    // Tells the automation of the changed controls.
    void recordMoves();
    void recordPan(Id track, const model::Track& before, const model::Track& after);
    // Automation that another pan mode leaves without its control.
    void nameUnheard();
    Status checkGraph() const;

    const TrackSetArgs& a;
    Context& ctx;
    EngineApp& app;
    const model::Session s;
    const Id id;
    const model::Track& was;
    const model::StripType type;
};

Status TrackSetter::checkStrip() const {
    using model::StripType;
    if (a.color && !model::validTrackColor(*a.color))
        return Error("track.color", "unknown colour \"" + *a.color + "\"", "/color",
                     "red, orange, yellow, green, teal, blue, violet, grey or \"#rrggbb\"; "
                     "\"\" clears it");
    if ((a.recordInput || a.recordMidi || a.recordRack || a.midiChannel || a.recordMode ||
         a.monitor) &&
        type != StripType::Channel)
        return stripError("only channels have record inputs or monitor", "/track",
                          type == StripType::Master
                              ? "arm the master alone (armed: true): it records its output"
                              : "record or monitor on a child channel instead");
    if (a.armed && *a.armed && type == StripType::Buss)
        return stripError("only channels and masters can be armed", "/armed",
                          "arm a child channel, or the master to print the mix");
    if (a.laneMute && type != StripType::Master)
        return stripError("only masters have a lane mute", "/lane_mute",
                          "mute the items themselves (item.set {mute}) or the track");
    if ((a.panMode || a.width || a.panLeft || a.panRight || a.panLaw) && type == StripType::Master)
        return stripError("a master's pan is a balance, with no pan mode or law",
                          a.panLaw    ? "/pan_law"
                          : a.panMode ? "/pan_mode"
                                      : "/width",
                          "use pan on the master; set pan modes and laws on channels and busses");
    if (a.collapsed && type != StripType::Buss)
        return stripError("only a buss can fold", "/collapsed",
                          "choose a buss to collapse or expand");
    if (a.parentSend && !was.parent)
        return Error("track.parent_send", "a master has no parent", "/parent_send",
                     "masters feed hardware outputs and renders");
    return {};
}

Status TrackSetter::checkClipsAndSends() const {
    if (type != model::StripType::Channel)
        for (const auto& clip : s.clips)
            if (clip.value->track == id)
                return stripError(
                    a.track + " holds clips (" + clip.id.str() + "), and only channels hold clips",
                    "/type",
                    "move its clips to another channel (clip.move) or remove "
                    "them (clip.remove) first");
    if (type == was.type) return {};
    if (id == model::kMaster)
        return stripError("tr_0 cannot be retyped", "/type",
                          "keep the main master; add another track instead");
    if (type == model::StripType::Channel)
        for (const auto& r : s.routes)
            if (r.value->to.track == id && model::rackSendHome(s, *r.value))
                return stripError(
                    "rack send " + r.id.str() + " reaches this " +
                        std::string(model::stripTypeName(was.type)) + "; a channel cannot take one",
                    "/type", "remove rack send " + r.id.str() + " (route.remove) before retyping");
    return {};
}

Status TrackSetter::checkInputs() const {
    const bool audio = a.recordInput && *a.recordInput, midi = a.recordMidi && *a.recordMidi,
               rack = a.recordRack && *a.recordRack;
    if (audio + midi + rack > 1)
        return Error("track.record_input", "choose one input: audio, MIDI or rack",
                     audio && midi ? "/record_midi" : "/record_rack",
                     "provide one of record_input, record_midi or record_rack; "
                     "it replaces the previous input");
    if (audio && (*a.recordInput)->empty())
        return Error("track.record_input", "give one or more input channels", "/record_input",
                     "e.g. [1, 2] for a stereo pair");
    if (!a.midiChannel || midi) return {};
    if (audio || rack)
        return Error("track.record_midi", "midi_channel belongs to a MIDI input", "/midi_channel",
                     "leave it out, or give record_midi instead of an audio input");
    if (!a.recordMidi && !model::midiInputRoute(s, id))
        return Error("track.record_midi", "give record_midi (the device) first", "/midi_channel",
                     "set record_midi to a device from engine.inputs first");
    return {};
}

Status TrackSetter::checkOutputs() const {
    if (!a.hwOutput) return {};
    const auto& out = *a.hwOutput;
    if (type != model::StripType::Master)
        return stripError("only masters play to hardware outputs", "/hw_output",
                          "send this track to a master and set that master's hw_output");
    if (out.size() > 2 || (out.size() == 2 && out[0] == out[1]))
        return Error("track.hw_output", "hw_output is two different channels, one channel or none",
                     "/hw_output", "e.g. [3, 4] for a pair, [5] for mono, [] for none");
    return {};
}

void TrackSetter::retype() {
    using model::StripType;
    model::EditTxn& txn = app.txn();
    auto project = txn.project();
    if (type == StripType::Master) {
        txn.modify<model::Track>(*was.parent, [&](auto& p) { std::erase(p.children, id); });
        project.masters.push_back(id);
        txn.setProject(std::move(project));
    } else if (was.type == StripType::Master) {
        std::erase(project.masters, id);
        txn.setProject(std::move(project));
        txn.modify<model::Track>(model::kMaster, [&](auto& m) { m.children.push_back(id); });
    }
    txn.modify<model::Track>(id, [&](model::Track& t) {
        t.type = type;
        if (type == StripType::Master) {
            t.parent.reset();
        } else {
            t.laneMute = false;
            if (was.type == StripType::Master) {
                t.parent = model::kMaster;
                t.hwOutput.reset();
            }
        }
        // A new channel's default monitoring goes with the channel.
        if (type != StripType::Channel) t.record.monitor = model::Monitor::Off;
        if (type == StripType::Buss) t.record.armed = false;
        if (type != StripType::Buss && t.folderCompact == 2) t.folderCompact = 0;
    });
}

Status TrackSetter::setInput() {
    // null takes off an input of its own kind only.
    const auto cleared = [](const auto& given) { return given && !*given; };
    const auto input = model::recordInput(was);
    if (const model::Route* now = input ? s.routes.find(*input) : nullptr;
        now && ((cleared(a.recordInput) && now->from.hwChannels) ||
                (cleared(a.recordRack) && now->from.module) ||
                (cleared(a.recordMidi) && now->from.midiDevice)))
        model::removeRoute(app.txn(), *input);
    model::RouteEnd from;
    std::optional<model::MidiRouting> midi;
    if (a.recordInput && *a.recordInput) {
        from.hwChannels.emplace((*a.recordInput)->begin(), (*a.recordInput)->end());
    } else if ((a.recordMidi && *a.recordMidi) || (a.midiChannel && !a.recordMidi)) {
        const model::Route* now = model::midiInputRoute(s, id);
        midi = now && now->midi ? *now->midi : model::MidiRouting{};
        if (a.midiChannel) midi->fromChannel = static_cast<int>(*a.midiChannel);
        from.midiDevice = a.recordMidi ? **a.recordMidi : *now->from.midiDevice;
    } else if (a.recordRack && *a.recordRack) {
        const std::string& text = **a.recordRack;
        const auto out = Id::parse(text);
        const model::RackModule* module = out ? s.modules.find(*out) : nullptr;
        if (!module || module->type != model::kOutModule)
            return Error("rack.port", text + " is not an Out module", "/record_rack",
                         "rack.list lists every rack's Out modules");
        if (model::SignalPaths(s, model::SignalPaths::Scope::Direct).reaches(id, module->rack))
            return Error(
                "rack.cycle",
                a.track + " sends into " + module->rack.str() + ", so it cannot hear that rack",
                "/record_rack", "remove the send into the rack's In module, or pick another Out");
        from.module = *out;
    } else {
        return {};
    }
    model::setRecordInput(app.txn(), id, std::move(from), midi);
    return {};
}

void TrackSetter::setFields(model::Track& t) const {
    const auto set = [](auto& field, const auto& given) {
        if (given) field = *given;
    };
    set(t.record.armed, a.armed);
    set(t.record.mode, a.recordMode);
    set(t.record.monitor, a.monitor);
    set(t.name, a.name);
    set(t.color, a.color);
    set(t.notes, a.notes);
    set(t.volumeDb, a.volumeDb);
    set(t.pan, a.pan);
    set(t.panMode, a.panMode);
    set(t.width, a.width);
    set(t.panLeft, a.panLeft);
    set(t.panRight, a.panRight);
    set(t.panLaw, a.panLaw);
    set(t.mute, a.mute);
    set(t.phaseInvert, a.phaseInvert);
    set(t.mono, a.mono);
    set(t.parentSend.enabled, a.parentSend);
    set(t.timebase, a.timebase);
    set(t.laneMute, a.laneMute);
    set(t.chainMidi, a.chainMidi);
    if (a.collapsed) t.folderCompact = *a.collapsed ? 2 : 0;
    if (a.channels) t.channels = static_cast<int>(*a.channels);
    if (a.hwOutput) t.hwOutput = std::vector<int>(a.hwOutput->begin(), a.hwOutput->end());
    if (a.solo)
        t.solo = *a.solo == "on"         ? model::Solo::On
                 : *a.solo == "in_place" ? model::Solo::InPlace
                 : *a.solo == "defeat"   ? model::Solo::Defeat
                                         : model::Solo::Off;
}

void TrackSetter::keepItemPlaces() {
    const model::Timebase to = *a.timebase == model::TrackTimebase::Time    ? model::Timebase::Time
                               : *a.timebase == model::TrackTimebase::Beats ? model::Timebase::Beats
                               : *a.timebase == model::TrackTimebase::BeatsPosition
                                   ? model::Timebase::BeatsPosition
                                   : s.project->timebase;
    for (const auto& e : s.items)
        if (e.value->track == id && e.value->timebase == model::ItemTimebase::Track)
            app.txn().modify<model::Item>(e.id, [&](model::Item& it) {
                model::retimeItem(s, it, model::itemTimebase(s, it), to);
            });
}

template <class Change>
void TrackSetter::spread(std::string_view attribute, Change change) {
    using model::StripType;
    for (const Id member : model::linkedTracks(s, id, attribute)) {
        if (member == id) continue;
        const model::Track& old = *s.tracks.find(member);
        if ((attribute == "armed" && old.type == StripType::Buss) ||
            (attribute == "monitor" && old.type != StripType::Channel) ||
            (attribute == "pan" && !a.pan && old.type == StripType::Master))
            continue;
        if (attribute == "armed" && *a.armed && old.freeze) {
            ctx.warn(
                "track.frozen",
                old.name + " (" + member.str() + ") is frozen, so it was not armed with the group",
                "/armed");
            continue;
        }
        app.txn().modify<model::Track>(member, [&](model::Track& t) { change(t, old); });
        const model::Track now = *app.view().tracks.find(member);
        if (attribute == "volume") recordMove(ctx, {member, "volume"}, now.volumeDb);
        if (attribute == "mute") recordMove(ctx, {member, "mute"}, now.mute ? 1 : 0);
        if (attribute == "pan") recordPan(member, old, now);
    }
}

void TrackSetter::spreadToGroups() {
    if (a.volumeDb)
        spread("volume", [&](model::Track& t, const model::Track& old) {
            if (*a.volumeDb <= model::kSilenceDb)
                t.volumeDb = model::kSilenceDb;
            else if (was.volumeDb > model::kSilenceDb && old.volumeDb > model::kSilenceDb)
                t.volumeDb =
                    std::clamp(old.volumeDb + *a.volumeDb - was.volumeDb, model::kSilenceDb, 12.0);
        });
    if (a.pan || a.width || a.panLeft || a.panRight || a.panMode || a.panLaw) spreadPan();
    if (a.mute) spread("mute", [&](model::Track& t, const auto&) { t.mute = *a.mute; });
    if (a.solo) {
        const auto solo = app.view().tracks.find(id)->solo;
        spread("solo", [&](model::Track& t, const auto&) { t.solo = solo; });
    }
    if (a.armed) spread("armed", [&](model::Track& t, const auto&) { t.record.armed = *a.armed; });
    if (a.monitor)
        spread("monitor", [&](model::Track& t, const auto&) { t.record.monitor = *a.monitor; });
}

void TrackSetter::spreadPan() {
    spread("pan", [&](model::Track& t, const model::Track& old) {
        const auto move = [](double& value, double from, std::optional<double> to,
                             double reference) {
            if (to) value = std::clamp(from + *to - reference, -100.0, 100.0);
        };
        move(t.pan, old.pan, a.pan, was.pan);
        if (old.type == model::StripType::Master) return;
        move(t.width, old.width, a.width, was.width);
        move(t.panLeft, old.panLeft, a.panLeft, was.panLeft);
        move(t.panRight, old.panRight, a.panRight, was.panRight);
        if (a.panMode) t.panMode = *a.panMode;
        if (a.panLaw) t.panLaw = *a.panLaw;
    });
}

void TrackSetter::recordPan(Id track, const model::Track& before, const model::Track& after) {
    if (a.pan) recordMove(ctx, {track, "pan"}, after.pan);
    if (after.type == model::StripType::Master) return;
    if (a.width) recordMove(ctx, {track, "width"}, after.width);
    if (a.panLeft) recordMove(ctx, {track, "pan_left"}, after.panLeft);
    if (a.panRight) recordMove(ctx, {track, "pan_right"}, after.panRight);
    if (!a.panLaw) return;
    const bool boost = model::panLawOf(*s.project, after).boost;
    if (boost != model::panLawOf(*s.project, before).boost)
        recordMove(ctx, {track, "pan_boost"}, boost ? 1 : 0);
}

void TrackSetter::recordMoves() {
    if (a.volumeDb) recordMove(ctx, {id, "volume"}, *a.volumeDb);
    recordPan(id, was, *app.view().tracks.find(id));
    if (a.mute) recordMove(ctx, {id, "mute"}, *a.mute ? 1.0 : 0.0);
}

void TrackSetter::nameUnheard() {
    if (!a.panMode && type == was.type) return;
    const model::Session now = app.view();
    const auto drawn = [&](Id env, const model::Envelope& e) {
        return !e.points.empty() ||
               std::any_of(now.autoItems.begin(), now.autoItems.end(),
                           [&](const auto& item) { return item.value->envelope == env; });
    };
    for (const auto& e : now.envelopes) {
        const auto why = model::unheardAutomation(now, e.value->target);
        if (why.empty() || !model::unheardAutomation(s, e.value->target).empty() ||
            !e.value->active || !drawn(e.id, *e.value))
            continue;
        ctx.warn("automation.ignored", why, "/envelopes/" + e.id.str());
    }
}

Status TrackSetter::checkGraph() const {
    if (a.parentSend && *a.parentSend && !was.parentSend.enabled)
        if (auto valid = model::checkInvariants(app.view()); !valid) {
            // A modulation cycle alone is addChecked's to refuse, with its own
            // hint; one that closes a plain cycle too is that, since removing
            // the modulation would not end it.
            if (valid.error().code == "modulation.cycle") {
                model::Session plain = app.view();
                plain.modulations = {};
                valid = model::checkInvariants(plain);
            }
            if (!valid)
                return Error("route.cycle",
                             "the parent send would feed back: " + valid.error().message,
                             "/parent_send", "remove the send from the parent to this track first");
        }
    if (type == was.type) return {};
    SUPPLE_TRY(model::validateStripRules(app.view()));
    if (auto valid = model::checkInvariants(app.view()); !valid)
        return stripError(valid.error().message, valid.error().path,
                          "keep a type and parent that preserve the routing graph; use a buss to "
                          "group");
    return {};
}

Result<Empty> trackSet(const TrackSetArgs& a, Context& ctx) {
    auto id = existing<model::Track>(app(ctx).view(), a.track, "/track");
    if (!id) return std::move(id).error();
    SUPPLE_TRY(TrackSetter(a, ctx, *id).run());
    return Empty{};
}
}  // namespace

void registerTrackSetCommand(cmd::Registry& registry) {
    Command<TrackSetArgs, Empty> c("track.set", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Set track volume, pan, mute, solo, monitoring and recording inputs.";
    c.mcpHint =
        "Only supplied fields change. Choosing an audio, MIDI or rack input replaces the "
        "others.";
    c.description =
        "Only the given fields change. solo: off | on | in_place | defeat. armed + "
        "record_input (device input channels, 1-based) prepare a track for "
        "transport.record; record_midi records MIDI instead: hardware audio "
        "and MIDI or a rack Out (record_rack) replace each other: a track has one input. "
        "Choosing one clears the other kinds. null clears only the named kind; set all "
        "three to null for no input. Feed a rack's Notes through MIDI sends from another "
        "channel. A device name is a "
        "substring of "
        "the MIDI port (\"*\" = every device), with midi_channel 1-16 (0 = all). monitor: "
        "off | on | auto (auto: while armed) — a monitored track hears its input live (an "
        "instrument plays the keyboard), also while stopped. record_mode: input (new "
        "items), midi_overdub (merge into the MIDI items under it, as new takes), "
        "midi_replace. color: red | orange | yellow | green | teal | blue | violet | grey | "
        "\"#rrggbb\" (\"\" clears it), shown as a stripe on the track. A master takes "
        "armed alone: transport.record then records its output (after its fader, before "
        "its own items) as an item on the master; lane_mute silences a master's items. "
        "chain_midi: bus (every plug-in with a note input hears the chain's MIDI, a "
        "note-output plug-in feeds those after it and the post-FX sends) or instrument "
        "(only the first such plug-in hears the track's MIDI, as before 2.10). A level, pan or "
        "mute whose envelope has one point moves that point. One that a drawn envelope plays is "
        "kept but not heard, and a warning (automation.overrides) names the envelope.";
    c.tags = {"track", "mixer"};
    c.args =
        schema::object<TrackSetArgs>("track_set_args")
            .field("bypass_groups", &TrackSetArgs::bypassGroups)
            .defaultValue(false)
            .field("track", &TrackSetArgs::track, idArg("tr", "Track"))
            .field("type", &TrackSetArgs::type, model::stripTypeSchema())
            .field("name", &TrackSetArgs::name)
            .field("color", &TrackSetArgs::color)
            .field("notes", &TrackSetArgs::notes)
            .field("volume_db", &TrackSetArgs::volumeDb,
                   schema::number().range(model::kSilenceDb, 12).unit(units::Unit::dB))
            .field("pan", &TrackSetArgs::pan,
                   schema::number().range(-100, 100).unit(units::Unit::percent))
            .field("pan_mode", &TrackSetArgs::panMode,
                   model::panModeSchema().doc(
                       "Channels and busses: pan (balance a stereo image, pan a mono one), "
                       "dual (pan_left and pan_right place each input on its own) or width "
                       "(width narrows, widens or swaps the image, pan places it)"))
            .field("width", &TrackSetArgs::width,
                   schema::number()
                       .range(-100, 100)
                       .unit(units::Unit::percent)
                       .doc("Width mode: 100 as recorded, 0 mono, -100 sides swapped"))
            .field("pan_left", &TrackSetArgs::panLeft,
                   schema::number()
                       .range(-100, 100)
                       .unit(units::Unit::percent)
                       .doc("Dual mode: where the left input goes (default -100)"))
            .field("pan_right", &TrackSetArgs::panRight,
                   schema::number()
                       .range(-100, 100)
                       .unit(units::Unit::percent)
                       .doc("Dual mode: where the right input goes (default 100)"))
            .field("pan_law", &TrackSetArgs::panLaw,
                   schema::clearable(model::panLawSchema().doc(
                       "This track's pan law: db is the centre's cut (0, -2.5, "
                       "-3, -4.5 or -6); boost raises the sides instead. null "
                       "follows project.pan_law")))
            .field("mute", &TrackSetArgs::mute)
            .field("phase_invert", &TrackSetArgs::phaseInvert,
                   schema::boolean().doc("Flip the polarity of the main pair (after the FX "
                                         "chain, before the fader)"))
            .field("mono", &TrackSetArgs::mono,
                   schema::boolean().doc("Sum the main pair to mono (after the FX chain, "
                                         "before the fader and pan): a mono check on the "
                                         "master"))
            .field("solo", &TrackSetArgs::solo,
                   schema::string().pattern("^(off|on|in_place|defeat)$",
                                            "off, on, in_place or defeat"))
            .field("armed", &TrackSetArgs::armed)
            .field("record_input", &TrackSetArgs::recordInput,
                   schema::clearable(schema::arrayOf(schema::integer().range(1, 64)))
                       .doc("Hardware audio input; replaces MIDI or rack input. null clears "
                            "hardware audio only"))
            .field("record_midi", &TrackSetArgs::recordMidi,
                   schema::clearable(schema::string())
                       .doc("MIDI device; replaces hardware audio or rack input. null clears "
                            "MIDI only"))
            .field("record_rack", &TrackSetArgs::recordRack,
                   schema::clearable(
                       idArg("mo", "Out module")
                           .doc("A rack's Out module as the channel's input: the rack plays "
                                "on the channel, replacing hardware audio or MIDI (rack.list "
                                "lists them); "
                                "null takes a rack's Out off the input")))
            .field("midi_channel", &TrackSetArgs::midiChannel, schema::integer().range(0, 16))
            .field("record_mode", &TrackSetArgs::recordMode,
                   schema::enumeration<model::RecordMode>(
                       {{model::RecordMode::Input, "input"},
                        {model::RecordMode::MidiOverdub, "midi_overdub"},
                        {model::RecordMode::MidiReplace, "midi_replace"}}))
            .field("monitor", &TrackSetArgs::monitor, model::schemaOf<model::Monitor>())
            .field("collapsed", &TrackSetArgs::collapsed,
                   schema::boolean().doc(
                       "Fold a buss in the track panel and mixer without changing audio"))
            .field("parent_send", &TrackSetArgs::parentSend,
                   schema::boolean().doc("The implicit send to the parent buss/master "
                                         "(off: only explicit sends leave the track)"))
            .field("timebase", &TrackSetArgs::timebase,
                   model::trackTimebaseSchema().doc(
                       "What this channel's items follow when the tempo changes (those "
                       "that inherit it): project, beats, time or beats_position; they keep "
                       "their place now"))
            .field("channels", &TrackSetArgs::channels,
                   schema::integer()
                       .range(1, model::kMaxTrackChannels)
                       .doc("1-2: the track's main pair; up to 128 adds auxiliary channels 3-128 "
                            "for routes and plug-in pins (a detector on 3/4, a multi-out "
                            "instrument's outputs), outside the fader, pan and parent send"))
            .field("hw_output", &TrackSetArgs::hwOutput,
                   schema::arrayOf(schema::integer().range(1, model::kMaxDeviceOutputs))
                       .doc("Masters: the device outputs the main pair plays to: [l, r], "
                            "[mono] or [] for none (engine.inputs lists them). Default: "
                            "tr_0 [1, 2], other masters []"))
            .field("lane_mute", &TrackSetArgs::laneMute,
                   schema::boolean().doc("Masters: silence the master's own items (its "
                                         "prints) and nothing else"))
            .field("chain_midi", &TrackSetArgs::chainMidi,
                   model::chainMidiSchema().doc(
                       "What the FX chain does with MIDI: bus (default; plug-ins hear and "
                       "feed it in order) or instrument (only the first plug-in with a note "
                       "input hears the track's MIDI; plug-ins' note output goes nowhere)"))
            .build();
    c.examples = {
        {"Turn the bass down 4 dB and a little left",
         j(R"({"track": "tr_1", "volume_db": "-4 dB", "pan": -15})"), j("{}"), "song"},
        {"Arm for recording from inputs 1 and 2",
         j(R"({"track": "tr_1", "armed": true, "record_input": [1, 2]})"), j("{}"), "song"},
        {"Feed the parent only through explicit sends",
         j(R"({"track": "tr_1", "parent_send": false})"), j("{}"), "song"},
        {"Play and record a MIDI keyboard (any device, channel 1)",
         j(R"({"track": "tr_1", "armed": true, "record_midi": "*", "midi_channel": 1, "monitor": "auto"})"),
         j("{}"), "song"},
        {"Narrow a stereo track to half width, a little right",
         j(R"({"track": "tr_1", "pan_mode": "width", "width": 50, "pan": 20})"), j("{}"), "song"},
        {"Give a track the -3 dB pan law", j(R"({"track": "tr_1", "pan_law": {"db": -3}})"),
         j("{}"), "song"},
        {"Check the mix in mono", j(R"({"track": "tr_0", "mono": true})"), j("{}"), "song"},
        {"Four channels: a key signal can arrive on 3/4", j(R"({"track": "tr_1", "channels": 4})"),
         j("{}"), "song"},
        {"Play the main mix to outputs 3 and 4", j(R"({"track": "tr_0", "hw_output": [3, 4]})"),
         j("{}"), "song"},
        {"Arm the main master to print the mix", j(R"({"track": "tr_0", "armed": true})"), j("{}"),
         "song"},
        {"Hear the live mix without the print", j(R"({"track": "tr_0", "lane_mute": true})"),
         j("{}"), "song"},
        {"Only the instrument hears the track's MIDI, as before 2.10",
         j(R"({"track": "tr_1", "chain_midi": "instrument"})"), j("{}"), "song"}};
    c.errors = {{"track.record_input", "choose one input: audio, MIDI or rack",
                 "provide one non-null input field; it replaces the previous input"}};
    c.sets = cmd::Sets::Values;
    c.run = trackSet;
    addChecked(registry, std::move(c),
               {.frozen = EditPolicy::Frozen::Strip,
                .stripArgs = {"volume_db", "pan", "pan_mode", "width", "pan_left", "pan_right",
                              "pan_law", "mute", "solo", "name", "color", "notes", "parent_send"}});
}
}  // namespace supple::engine
