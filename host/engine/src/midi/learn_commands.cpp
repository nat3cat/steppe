// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The commands that bind MIDI controllers (ADR-0027): fx, module,
// track, route and vca.learn.set / remove / list, one family for each kind of
// object a binding sits on.
#include <algorithm>
#include <functional>

#include "app/midi_learn.h"
#include "commands/command_helpers.h"
#include "commands/param_ref.h"
#include "rack/module_catalog.h"
#include "supple/engine/app.h"
#include "supple/engine/midi_control.h"
#include "supple/engine/racks.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

using model::Kind;  // the object's, not a command's (cmd::Kind)

struct LearnArgs {
    std::string object, param;
    model::MidiControl midi;
    std::optional<model::ControlMode> mode;
    std::optional<bool> softTakeover;
    std::optional<bool> whenSelected, whenFocused, whenVisible;  // fx only
};
struct LearnRef {
    std::string object, param;
};
struct LearnListArgs {
    std::optional<std::string> object;
};
struct LearnSetResult {
    std::string param, control;
};
struct LearnList {
    json::Value learn = json::Value::array();
};
// The words and rules of one kind's commands.
struct Family {
    Kind kind = Kind::Fx;
    std::string prefix, key;  // <prefix>.learn.set {<key>: "fx_2", …}
    std::string idPattern, idName;
    std::vector<std::string> tags;
    std::string setSummary, setDescription, paramDoc, removeSummary, listSummary, listDescription;
    cmd::Example setExample, removeExample, listExample;
    std::vector<cmd::ErrorSpec> errors;
    std::string unbound, unboundHint;  // no such binding: "<param> has no …"
    // The object the text names.
    std::function<Result<Id>(const model::Session&, const std::string&)> object;
    // The parameter as the binding stores it, or why it has none to move.
    std::function<Result<std::string>(EngineApp&, const model::Session&, Id, const std::string&)>
        param;
    // Checks and settles a binding before it is stored (optional).
    std::function<Status(Id, const std::string& param, model::ControlBinding&)> settle;
    // A strip's bindings may change while its track is frozen, a plug-in's may not.
    EditPolicy::Frozen frozen = EditPolicy::Frozen::Refuse;
};

// Calls f(bindings) with the object's list.
template <class F>
void withBindings(const model::Session& s, Id id, F&& f) {
    if (id.kind == Kind::Fx) f(s.fx.find(id)->learn);
    if (id.kind == Kind::Module) f(s.modules.find(id)->learn);
    if (id.kind == Kind::Track) f(s.tracks.find(id)->learn);
    if (id.kind == Kind::Route) f(s.routes.find(id)->learn);
    if (id.kind == Kind::Group) f(s.groups.find(id)->vca->learn);
}
template <class F>
void editBindings(model::EditTxn& t, Id id, F&& f) {
    const auto edit = [&](auto& object) { f(object.learn); };
    if (id.kind == Kind::Fx) t.modify<model::FxInstance>(id, edit);
    if (id.kind == Kind::Module) t.modify<model::RackModule>(id, edit);
    if (id.kind == Kind::Track) t.modify<model::Track>(id, edit);
    if (id.kind == Kind::Route) t.modify<model::Route>(id, edit);
    if (id.kind == Kind::Group)
        t.modify<model::TrackGroup>(id, [&](model::TrackGroup& g) { f(g.vca->learn); });
}

const schema::Schema<model::ParamLearn>& schemaFor(const model::ParamLearn&) {
    static const auto s = model::paramLearnSchema();
    return s;
}
const schema::Schema<model::ControlLearn>& schemaFor(const model::ControlLearn&) {
    static const auto s = model::controlLearnSchema();
    return s;
}

void registerSet(cmd::Registry& registry, const Family& f, const schema::Schema<std::string>& id) {
    Command<LearnArgs, LearnSetResult> c(f.prefix + ".learn.set", cmd::Kind::Edit);
    c.summary = f.setSummary;
    c.description = f.setDescription;
    c.tags = f.tags;
    c.examples = {f.setExample};
    c.errors = f.errors;
    auto name = schema::string().minLength(1);
    if (!f.paramDoc.empty()) name = std::move(name).doc(f.paramDoc);
    auto args = schema::object<LearnArgs>(f.prefix + "_learn_set_args");
    args.field(f.key, &LearnArgs::object, id)
        .field("param", &LearnArgs::param, name)
        .field("midi", &LearnArgs::midi, model::midiControlSchema())
        .field("mode", &LearnArgs::mode, model::controlModeSchema())
        .field("soft_takeover", &LearnArgs::softTakeover);
    if (f.kind == Kind::Fx)
        args.field("when_selected", &LearnArgs::whenSelected)
            .field("when_focused", &LearnArgs::whenFocused)
            .field("when_visible", &LearnArgs::whenVisible);
    c.args = args.build();
    c.result = schema::object<LearnSetResult>(f.prefix + "_learn_set_result")
                   .field("param", &LearnSetResult::param)
                   .field("control", &LearnSetResult::control)
                   .build();
    c.sets = cmd::Sets::Together;
    c.run = [f](const LearnArgs& a, Context& ctx) -> Result<LearnSetResult> {
        EngineApp& engine = app(ctx);
        const model::Session s = engine.view();
        auto object = f.object(s, a.object);
        if (!object) return std::move(object).error();
        auto param = f.param(engine, s, *object, a.param);
        if (!param) return std::move(param).error();
        model::ControlBinding binding{a.midi, a.mode.value_or(model::ControlMode::Absolute),
                                      a.softTakeover.value_or(false)};
        if (binding.control.kind == model::ControlKind::PitchBend) binding.control.number = 0;
        if (f.settle) SUPPLE_TRY(f.settle(*object, *param, binding));
        editBindings(engine.txn(), *object, [&]<class L>(std::vector<L>& bindings) {
            L learn;
            static_cast<model::ControlBinding&>(learn) = binding;
            learn.param = *param;
            if constexpr (requires { learn.whenSelected; }) {
                learn.whenSelected = a.whenSelected.value_or(false);
                learn.whenFocused = a.whenFocused.value_or(false);
                learn.whenVisible = a.whenVisible.value_or(false);
            }
            std::erase_if(bindings, [&](const L& l) { return l.param == learn.param; });
            bindings.push_back(std::move(learn));
            std::sort(bindings.begin(), bindings.end(),
                      [](const L& x, const L& y) { return x.param < y.param; });
        });
        return LearnSetResult{*param, describe(binding.control)};
    };
    addChecked(registry, std::move(c), {.frozen = f.frozen});
}

void registerRemove(cmd::Registry& registry, const Family& f,
                    const schema::Schema<std::string>& id) {
    Command<LearnRef, Empty> c(f.prefix + ".learn.remove", cmd::Kind::Edit);
    c.summary = f.removeSummary;
    c.tags = f.tags;
    c.args = schema::object<LearnRef>(f.prefix + "_learn_remove_args")
                 .field(f.key, &LearnRef::object, id)
                 .field("param", &LearnRef::param, schema::string().minLength(1))
                 .build();
    c.examples = {f.removeExample};
    c.run = [f](const LearnRef& a, Context& ctx) -> Result<Empty> {
        EngineApp& engine = app(ctx);
        const model::Session s = engine.view();
        auto object = f.object(s, a.object);
        if (!object) return std::move(object).error();
        // A binding whose parameter is gone still goes by its stored name.
        const auto param = f.param(engine, s, *object, a.param);
        const std::string& key = param ? *param : a.param;
        const auto isIt = [&](const auto& l) { return l.param == key; };
        bool bound = false;
        withBindings(s, *object, [&](const auto& bindings) {
            bound = std::any_of(bindings.begin(), bindings.end(), isIt);
        });
        if (!bound)
            return Error(f.prefix + ".learn_unknown", a.param + " has no " + f.unbound, "/param",
                         f.unboundHint);
        editBindings(engine.txn(), *object, [&](auto& bindings) { std::erase_if(bindings, isIt); });
        return Empty{};
    };
    addChecked(registry, std::move(c), {.frozen = f.frozen});
}

void registerList(cmd::Registry& registry, const Family& f, const schema::Schema<std::string>& id) {
    Command<LearnListArgs, LearnList> c(f.prefix + ".learn.list", cmd::Kind::Query);
    c.summary = f.listSummary;
    c.description = f.listDescription;
    c.tags = f.tags;
    c.args = schema::object<LearnListArgs>(f.prefix + "_learn_list_args")
                 .field(f.key, &LearnListArgs::object, id)
                 .build();
    c.result = schema::object<LearnList>(f.prefix + "_learn_list")
                   .field("learn", &LearnList::learn)
                   .build();
    c.examples = {f.listExample};
    c.run = [f](const LearnListArgs& a, Context& ctx) -> Result<LearnList> {
        const model::Session s = app(ctx).view();
        LearnList out;
        const auto add = [&](Id object, const auto& learn) {
            json::Value v = schemaFor(learn).encode(learn);
            v[f.key] = object.str();
            v["control"] = describe(learn.control);
            out.learn.push_back(std::move(v));
        };
        if (!a.object) {
            eachBinding(s, [&](Id object, const auto& learn) {
                if (object.kind == f.kind) add(object, learn);
            });
            return out;
        }
        auto object = f.object(s, *a.object);
        if (!object) return std::move(object).error();
        withBindings(s, *object, [&](const auto& bindings) {
            for (const auto& learn : bindings) add(*object, learn);
        });
        return out;
    };
    registry.add(std::move(c));
}

// --- plug-in parameters ------------------------------------------------------------------

Family pluginFamily() {
    Family f;
    f.kind = Kind::Fx;
    f.prefix = f.key = "fx";
    f.idPattern = "^fx_[0-9]+$";
    f.idName = "plugin instance id";
    f.tags = {"fx", "midi"};
    f.setSummary = "Let a MIDI controller (CC, note, pitch bend) move a plugin parameter.";
    f.setDescription =
        "One binding per parameter (a new one replaces it). midi.device: a substring of the "
        "MIDI input's name (empty: any). mode for a CC: absolute, relative1 (127 = -1, 1 = "
        "+1), relative2 (63 = -1, 65 = +1), relative3 (65 = -1, 1 = +1) or toggle (above 0 "
        "flips it). soft_takeover: an absolute control acts once it reaches the value. "
        "when_selected / when_focused / when_visible: only while the effect's track is "
        "selected, or its window or editor has the focus or shows (the GUI).";
    f.paramDoc =
        "A parameter's semantic key, id or name (fx.describe); a semantic "
        "plugin's is stored as its key. host.wet and host.bypass: the effect's wet level "
        "and bypass";
    f.removeSummary = "Remove a plugin parameter's MIDI controller binding.";
    f.listSummary = "List the MIDI controller bindings of plugin parameters.";
    f.listDescription = "Every effect's, or one effect's (fx). control names the message in words.";
    f.setExample = {
        "Gain on CC 21",
        j(R"({"fx":"fx_2","param":"gain","midi":{"kind":"cc","channel":1,"number":21}})"),
        j(R"({"param":"gain","control":"CC 21 · ch 1"})"), "song_with_fx"};
    f.removeExample = {"Free the gain", j(R"({"fx":"fx_2","param":"gain"})"), j("{}"),
                       "song_with_learn"};
    f.listExample = {
        "Every binding", json::Value::object(),
        j(R"({"learn":[{"fx":"fx_2","param":"gain","midi":{"kind":"cc","channel":1,"number":21},"control":"CC 21 · ch 1"}]})"),
        "song_with_learn"};
    f.unbound = "MIDI binding";
    f.unboundHint = "use fx.learn.list for the bound parameters";
    f.object = [](const model::Session& s, const std::string& text) -> Result<Id> {
        return existing<model::FxInstance>(s, text, "/fx");
    };
    // One spelling per parameter.
    f.param = [](EngineApp& a, const model::Session& s, Id id,
                 const std::string& param) -> Result<std::string> {
        const model::FxInstance& fx = *s.fx.find(id);
        const auto known = a.plugins().find(fx.plugin.id);
        if (param == model::kWetParam && !mixesDry(a, id, fx))
            return Error("fx.param_unknown", "an instrument has no dry sound to mix with", "/param",
                         "bind its level, or host.bypass");
        if (stripControl(Kind::Fx, param)) return param;
        auto schema = a.fx().schema(fx);
        if (!schema) return std::move(schema).error().at("/fx");
        auto list = a.fx().params(fx);
        if (!list) return std::move(list).error().at("/fx");
        const std::string plugin = known && !known->name.empty() ? known->name : fx.plugin.id;
        auto ref =
            detail::resolveParam(*list, schema->isObject() ? &*schema : nullptr, param, plugin);
        if (!ref) {
            Error e = std::move(ref).error();
            e.code = e.code == "param.ambiguous" ? "fx.param_ambiguous"
                     : e.code == "param.id"      ? "fx.param_id"
                                                 : "fx.param_unknown";
            e.path = "/param";
            return e;
        }
        if (ref->info && (ref->info->flags & CLAP_PARAM_IS_READONLY))
            return Error("fx.param_readonly", ref->name() + " is read-only", "/param",
                         "choose a writable parameter");
        return ref->canonical;
    };
    return f;
}

// --- rack modules' knobs -----------------------------------------------------------------

Family moduleFamily() {
    Family f;
    f.kind = Kind::Module;
    f.prefix = f.key = "module";
    f.idPattern = "^mo_[0-9]+$";
    f.idName = "Module id";
    f.tags = {"rack", "modular", "midi"};
    f.setSummary = "Let a MIDI controller turn a module's knob.";
    f.setDescription =
        "One binding per knob (a new one replaces it). midi.device: a substring of the MIDI "
        "input's name (empty: any). mode for a CC: absolute, relative1 (127 = -1, 1 = +1), "
        "relative2 (63 = -1, 65 = +1), relative3 (65 = -1, 1 = +1) or toggle. soft_takeover: "
        "an absolute control acts once it reaches the knob. A knob turns along its travel "
        "(a frequency's is logarithmic); each movement is one undo step. A plugin module's "
        "knobs are its plug-in's: fx.learn.set.";
    f.removeSummary = "Remove a module knob's MIDI controller.";
    f.listSummary = "List the MIDI controllers of module knobs.";
    f.listDescription = "Every module's, or one module's. control names the message in words.";
    f.setExample = {"The VCA's level on CC 21", j(R"({"module": "mo_3", "param": "level",
                             "midi": {"kind": "cc", "channel": 1, "number": 21}})"),
                    j(R"({"param": "level", "control": "CC 21 · ch 1"})"), "song_with_rack"};
    f.removeExample = {"Free the level", j(R"({"module": "mo_3", "param": "level"})"), j("{}"),
                       "song_with_rack_learn"};
    f.listExample = {"Every binding", json::Value::object(),
                     j(R"({"learn": [{"module": "mo_3", "param": "level",
                             "midi": {"kind": "cc", "channel": 1, "number": 21},
                             "control": "CC 21 · ch 1"}]})"),
                     "song_with_rack_learn"};
    f.unbound = "MIDI controller";
    f.unboundHint = "module.learn.list shows the bound knobs";
    f.object = [](const model::Session& s, const std::string& text) {
        return existing<model::RackModule>(s, text, "/module");
    };
    f.param = [](EngineApp& a, const model::Session& s, Id id,
                 const std::string& param) -> Result<std::string> {
        const model::RackModule& m = *s.modules.find(id);
        if (m.fx)
            return Error("rack.param", "a plugin module's knobs are its plug-in's", "/module",
                         "fx.learn.set {fx: \"" + m.fx->str() + "\"}");
        const auto type = typeOfModule(a, m);
        if (!type)
            return Error("rack.unknown_type", "its type " + m.type + " is not installed", "/module",
                         "module.list");
        const int index = type->param(param);
        const auto* p = index < 0 ? nullptr : &type->params()[static_cast<std::size_t>(index)];
        if (!p || p->output || p->hidden)
            return Error("rack.param", type->info().name + " has no knob " + param, "/param",
                         type->info().name + " has " + moduleKeys(*type, false, false, true));
        return param;
    };
    return f;
}

// --- a strip's, a send's and a VCA's own controls ----------------------------------------

Result<Id> stripId(const model::Session& s, Kind kind, const std::string& text) {
    if (kind == Kind::Track) return existing<model::Track>(s, text, "/track");
    if (kind == Kind::Route) return existing<model::Route>(s, text, "/route");
    auto group = existing<model::TrackGroup>(s, text, "/group");
    if (!group || s.groups.find(*group)->vca) return group;
    return Error("vca.missing", "group " + text + " has no VCA", "/group", "add one with vca.add");
}

// Whether the strip has the control: monitoring is a channel's, arming a
// channel's or a master's, the lane mute a master's.
Status checkStrip(const model::Session& s, Id id, std::string_view param) {
    if (id.kind == Kind::Route) {
        const model::Route& route = *s.routes.find(id);
        if (route.midi && param != "mute")
            return Error("route.midi", "MIDI sends can learn mute only", "/param",
                         "use param: mute");
        if (param != "volume" && param != "mute" && model::rackSendHome(s, route))
            return Error("route.rack_send", "a rack send can learn level and mute only", "/param",
                         "use param: volume or mute");
    }
    if (id.kind != Kind::Track) return {};
    const auto type = s.tracks.find(id)->type;
    const char* hint = nullptr;
    if (param == "monitor" && type != model::StripType::Channel)
        hint = "monitoring is a channel's";
    else if (param == "armed" && type == model::StripType::Buss)
        hint = "arm channels and masters";
    else if (param == "lane_mute" && type != model::StripType::Master)
        hint = "lane_mute is a master's";
    else if ((param == "width" || param.starts_with("pan_")) && type == model::StripType::Master)
        hint = "learn pan modes and gain compensation on a channel or buss";
    if (!hint) return {};
    return Error("track.strip_type",
                 std::string(model::stripTypeName(type)) + " has no " + std::string(param),
                 "/param", hint);
}

Family stripFamily(Kind kind) {
    const bool route = kind == Kind::Route, vca = kind == Kind::Group;
    const std::string noun = route ? "send" : vca ? "VCA" : "track";
    const std::string id = route ? "sd_1" : vca ? "gr_1" : "tr_1";
    const std::string names = stripControlNames(kind);
    Family f;
    f.kind = kind;
    f.prefix = stripPrefix(kind);
    f.key = stripKey(kind);
    f.frozen = EditPolicy::Frozen::Strip;
    f.idPattern = route ? "^sd_[0-9]+$" : vca ? "^gr_[0-9]+$" : "^tr_[0-9]+$";
    f.idName = f.key + " id";
    f.tags = {f.prefix, "midi"};
    f.setSummary = route ? "Let a MIDI controller move a send's level, pan, mute or tap."
                   : vca ? "Let a MIDI controller move a VCA's fader, mute or solo."
                         : "Let a MIDI controller move a track's fader, pan, mute, solo or arm.";
    f.setDescription =
        "One binding per control (a new one replaces it); saved with the project. param: " + names +
        ". midi.device: a substring of the MIDI input's name (empty: any). A level or pan "
        "follows a knob (mode absolute, soft_takeover: once it reaches the value) or an "
        "encoder (relative1 127 = -1, relative2 63 = -1, relative3 65 = -1). A button: a "
        "note or program change flips it per press, as a CC in toggle mode does; an absolute "
        "CC is on above 63." +
        (route ? " A tap:… control sets that tap on each press."
         : vca ? " The bindings go with the VCA."
               : " monitor goes off, on, auto in turn on each press.");
    f.paramDoc = "The control: " + names;
    f.removeSummary = "Remove a " + noun + " control's MIDI controller binding.";
    f.listSummary = "List the MIDI controller bindings of " + noun + " controls.";
    f.listDescription =
        "Every " + noun + "'s, or one's (" + f.key + "). control names the message in words.";
    f.setExample =
        route
            ? cmd::
                  Example{"Mute the send from a pad",
                          j(R"({"route":"sd_1","param":"mute","midi":{"kind":"note","channel":10,"number":36}})"),
                          j(R"({"param":"mute","control":"Note C2 · ch 10"})"), "song_with_route"}
        : vca
            ? cmd::
                  Example{"The VCA's fader on CC 9",
                          j(R"({"group":"gr_1","param":"volume","midi":{"kind":"cc","channel":1,"number":9}})"),
                          j(R"({"param":"volume","control":"CC 9 · ch 1"})"), "song_with_vca"}
            : cmd::Example{
                  "The fader on CC 7",
                  j(R"({"track":"tr_1","param":"volume","midi":{"kind":"cc","channel":1,"number":7}})"),
                  j(R"({"param":"volume","control":"CC 7 · ch 1"})"), "song"};
    f.removeExample = {"Free the level", json::Value::object({{f.key, id}, {"param", "volume"}}),
                       j("{}"), "song_with_mix_learn"};
    f.listExample = {
        "Every binding", json::Value::object(),
        j(route
              ? R"({"learn":[{"route":"sd_1","param":"volume","midi":{"kind":"cc","channel":1,"number":12},"control":"CC 12 · ch 1"}]})"
          : vca
              ? R"({"learn":[{"group":"gr_1","param":"volume","midi":{"kind":"cc","channel":1,"number":9},"control":"CC 9 · ch 1"}]})"
              : R"({"learn":[{"track":"tr_1","param":"volume","midi":{"kind":"cc","channel":1,"number":7},"control":"CC 7 · ch 1"}]})"),
        "song_with_mix_learn"};
    f.errors = {{f.prefix + ".learn_param", "no such control", "use one of: " + names},
                {"learn.mode", "toggle on a level or pan", "use absolute or a relative mode"}};
    f.unbound = "MIDI binding";
    f.unboundHint = "use " + f.prefix + ".learn.list for the bound controls";
    f.object = [kind](const model::Session& s, const std::string& text) {
        return stripId(s, kind, text);
    };
    f.param = [kind, code = f.prefix + ".learn_param", names](
                  EngineApp&, const model::Session& s, Id object,
                  const std::string& param) -> Result<std::string> {
        if (!stripControl(kind, param))
            return Error(code, "no control " + param, "/param", "use one of: " + names);
        SUPPLE_TRY(checkStrip(s, object, param));
        return param;
    };
    f.settle = [kind](Id, const std::string& param, model::ControlBinding& b) -> Status {
        if (b.mode == model::ControlMode::Toggle &&
            stripControl(kind, param)->motion == Motion::Travel)
            return Error("learn.mode", "toggle flips buttons; a level or pan follows a knob",
                         "/mode", "use absolute, or relative1..3 for an encoder");
        if (b.control.kind != model::ControlKind::Cc) b.mode = model::ControlMode::Absolute;
        return {};
    };
    return f;
}

}  // namespace

void registerLearnCommands(cmd::Registry& registry) {
    for (const Family& f : {pluginFamily(), moduleFamily(), stripFamily(model::Kind::Track),
                            stripFamily(model::Kind::Route), stripFamily(model::Kind::Group)}) {
        const auto id = schema::string().pattern(f.idPattern, f.idName);
        registerSet(registry, f, id);
        registerRemove(registry, f, id);
        registerList(registry, f, id);
    }
}

}  // namespace supple::engine
