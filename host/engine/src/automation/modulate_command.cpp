// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// modulate: a modulator, its routing and its route in one step.
#include <optional>
#include <string>

#include "automation/modulation_target.h"
#include "commands/command_helpers.h"
#include "supple/model/signal_paths.h"
#include "supple/params/params.h"

namespace supple::engine {
namespace {

// modulate's source: a kind of modulator, or a Mod Out input already patched.
struct ModulateSource {
    std::string kind;  // lfo, follower, random, macro; "" for `input`
    std::optional<SourceArg> input;
};

struct ModulateArgs {
    TargetArg target;
    ModulateSource source;
    std::optional<double> depth;
    std::optional<std::string> from, rack;
};

struct Modulated {
    std::string modulation;
    std::optional<std::string> param, param_name;  // a plug-in target's, as modulation.add
    std::optional<std::string> rack, module, mod_out, input, send, channel;
    std::optional<std::string> knob;  // a macro's: the knob to move
};

// "lfo", "follower", "random" or "macro", or a Mod Out input already patched.
schema::Schema<ModulateSource> modulateSourceSchema() {
    const auto kinds = schema::enumeration<std::string>(
        {{"lfo", "lfo"}, {"follower", "follower"}, {"random", "random"}, {"macro", "macro"}});
    const auto patched = sourceSchema();
    auto either = json::Value::array();
    either.push_back(kinds.jsonSchema());
    either.push_back(patched.jsonSchema());
    return schema::Schema<ModulateSource>(
        "modulate_source",
        [kinds, patched](const json::Value& v, ModulateSource& out, schema::DecodeCtx& ctx,
                         const std::string& path) {
            if (v.isObject()) return patched.decodeInto(v, out.input.emplace(), ctx, path);
            if (v.isString()) return kinds.decodeInto(v, out.kind, ctx, path);
            ctx.error("schema.type", "expected lfo, follower, random, macro or {module, input}",
                      path,
                      "name a kind of modulator, or a Mod Out input: {\"module\": \"mo_N\", "
                      "\"input\": \"in_1\"}");
            return false;
        },
        [kinds, patched](const ModulateSource& s) {
            return s.input ? patched.encode(*s.input) : kinds.encode(s.kind);
        },
        json::Value::object({{"oneOf", std::move(either)}}));
}

// A parameter's current value in its envelope's unit: physical for a semantic key, the plain CLAP
// value otherwise. A running instance says it (a VST3's normalized value converted); without one,
// the model: the patch's value for a semantic key, else the saved value, else the parameter's
// default.
Result<double> envelopeValueNow(EngineApp& app, Id fxId, const model::FxInstance& fx,
                                const std::string& key, const host::ParamInfo& info) {
    std::optional<double> clap;
    if (host::Instance* in = app.instances().find(fxId)) {
        auto value = in->paramValue(info.id);
        if (!value) return std::move(value).error();
        clap = *value;
        if (in->paramsNormalized()) {
            auto plain = in->plainParam(info.id, *clap);
            if (!plain) return std::move(plain).error();
            clap = *plain;
        }
    }
    std::unique_ptr<params::DescribedParam> semantic;
    if (auto schema = app.fx().schema(fx); schema && schema->isObject())
        if (const auto* ps = schema->find("params"); ps && ps->isObject())
            if (const auto* entry = ps->find(key))
                if (auto d = params::fromDescription(key, *entry); d) semantic = std::move(*d);
    if (!clap && semantic && fx.patch)
        if (const auto* ps = fx.patch->find("params"); ps && ps->isObject())
            if (const auto* v = ps->find(key); v && v->isNumber()) return v->asDouble();
    if (!clap) {
        const auto saved = fx.params.find(info.id);
        clap = saved != fx.params.end() ? saved->second : info.def;
    }
    return semantic ? params::fromClap(semantic->spec, *clap) : *clap;
}

class Modulator {
  public:
    Modulator(const ModulateArgs& args, Context& ctx)
        : args_(args), ctx_(ctx), app_(app(ctx)), follower_(args.source.kind == "follower") {}

    Result<Modulated> run() {
        SUPPLE_TRY(checkArgs());
        if (args_.target.fx) SUPPLE_TRY(addEnvelope());
        if (args_.source.input) return route(*args_.source.input);
        SUPPLE_TRY(chooseRack());
        auto input = freeInput();
        if (!input) return std::move(input).error();
        SUPPLE_TRY(addSource(*input));
        if (follower_) SUPPLE_TRY(addSend());
        return route(*input);
    }

  private:
    Status checkArgs() const {
        SUPPLE_TRY(checkOneTarget(args_.target));
        if (follower_ != args_.from.has_value())
            return Error("command.invalid_args",
                         follower_ ? "a follower listens to a track" : "only a follower takes from",
                         "/from",
                         follower_ ? "give from, the track whose level it follows"
                                   : "leave out from, or use source: follower");
        if (args_.rack && args_.source.input)
            return Error("command.invalid_args", "a Mod Out input names its rack", "/rack",
                         "leave out rack with source {module, input}");
        return {};
    }

    // A parameter reached through its envelope gets one first when it has none: a
    // single point at its current value.
    Status addEnvelope() {
        const model::Session s = app_.view();
        const auto id = Id::parse(*args_.target.fx);
        const model::FxInstance* fx = id ? s.fx.find(*id) : nullptr;
        if (!fx) return {};  // modulation.add refuses what is wrong with the target
        auto found = modulatableParam(app_, *fx, args_.target.param, detail::Ambiguity::Refuse);
        if (!found || !found->envelope || activeEnvelopeOn(app_, s, *id, *fx, found->info.id))
            return {};
        auto now = envelopeValueNow(app_, *id, *fx, args_.target.param, found->info);
        if (!now) return std::move(now).error().at("/target");
        auto points = json::Value::array();
        points.push_back(json::Value::object({{"bar", 1.0}, {"value", *now}}));
        SUPPLE_TRY(invokeCommand("env.add",
                                 json::Value::object({{"fx", *args_.target.fx},
                                                      {"param", args_.target.param},
                                                      {"points", std::move(points)}}),
                                 ctx_, "/target"));
        return {};
    }

    // The rack asked for; else the first with a Mod Out on the target's own track,
    // else the first of the Modulators racks, else a new one, passing over a rack
    // that would close a loop.
    Status chooseRack() {
        const model::Session s = app_.view();
        const model::EnvTarget target = targetOf(args_.target);
        const auto node = model::modulationTargetNode(s, target);
        std::optional<Id> home = node;  // a rack send's is its rack's channel
        if (node && node->kind == model::Kind::Rack) home = s.racks.find(*node)->track;
        model::SignalPaths paths(s, model::SignalPaths::Scope::All);
        std::optional<Id> heard;  // the track a follower listens to
        if (follower_) {
            auto id = existing<model::Track>(s, *args_.from, "/from");
            if (!id) return std::move(id).error();
            heard = *id;
            // A real cycle, whichever rack would hold the follower.
            if (heard == home || (node && paths.reaches(*node, *heard)))
                return Error("modulation.cycle",
                             heard == home ? "a follower on " + *args_.from +
                                                 " cannot modulate what plays on it"
                                           : "the target feeds " + *args_.from +
                                                 ", so following it would modulate itself",
                             "/from",
                             "listen to a track the target does not feed, or modulate a buss " +
                                 *args_.from + " feeds");
        }
        if (args_.rack) {
            auto id = existing<model::Rack>(s, *args_.rack, "/rack");
            if (!id) return std::move(id).error();
            rack_ = *id;
            return {};
        }
        const auto usable = [&](Id rack) {
            return !modOuts(s, rack).empty() && !(heard && paths.reaches(rack, *heard)) &&
                   !(node && paths.reaches(*node, rack));
        };
        for (const auto& r : s.racks)
            if (home && r.value->track == *home && usable(r.id)) return use(r.id);
        for (const auto& r : s.racks)
            if (r.value->name == kModulators && usable(r.id)) return use(r.id);
        auto made = invokeCommand("rack.add", json::Value::object({{"name", kModulators}}), ctx_);
        if (!made) return std::move(made).error();
        rack_ = *Id::parse((*made)["rack"].asString());
        out_.channel = (*made)["track"].asString();
        app_.txn().modify<model::Rack>(rack_, [](model::Rack& r) { r.name = kModulators; });
        return {};
    }
    Status use(Id rack) {
        rack_ = rack;
        return {};
    }
    static std::vector<Id> modOuts(const model::Session& s, Id rack) {
        std::vector<Id> out;
        for (const auto& m : s.modules)
            if (m.value->rack == rack && m.value->type == model::kModOutModule) out.push_back(m.id);
        return out;
    }

    // The first Mod Out input of the rack with no cable into it and no route from it,
    // on a new Mod Out when there is none.
    Result<SourceArg> freeInput() {
        const model::Session s = app_.view();
        const auto taken = [&](Id module, const std::string& input) {
            return std::any_of(s.cables.begin(), s.cables.end(),
                               [&](const auto& e) {
                                   return e.value->to.object == module && e.value->to.key == input;
                               }) ||
                   std::any_of(s.modulations.begin(), s.modulations.end(), [&](const auto& e) {
                       return e.value->source.module == module && e.value->source.input == input;
                   });
        };
        for (Id module : modOuts(s, rack_))
            for (int k = 1; k <= 16; ++k)
                if (const auto input = "in_" + std::to_string(k); !taken(module, input))
                    return SourceArg{module.str(), input};
        auto made = addModule("mod_out");
        if (!made) return std::move(made).error();
        return SourceArg{(*made)["module"].asString(), "in_1"};
    }

    Status addSource(const SourceArg& input) {
        const std::string& kind = args_.source.kind;
        auto made = kind == "random" ? addModule("lfo", "Random Steps") : addModule(kind);
        if (!made) return std::move(made).error();
        out_.rack = rack_.str();
        out_.module = (*made)["module"].asString();
        if (kind == "macro")
            if (const auto* knobs = made->find("knobs"); knobs && !knobs->asArray().empty())
                out_.knob = knobs->at(0).asString();
        return addCable(*out_.module + "." + made->find("outputs")->at(0).asString(),
                        input.module + "." + input.input);
    }

    // The followed track into the rack, and from there into the follower.
    Status addSend() {
        auto in = addModule("in");
        if (!in) return std::move(in).error();
        const std::string module = (*in)["module"].asString();
        SUPPLE_TRY(addCable(module + ".l", *out_.module + ".in"));
        auto send =
            invokeCommand("route.add",
                          json::Value::object({{"from", *args_.from},
                                               {"to", json::Value::object({{"module", module}})}}),
                          ctx_);
        if (!send) {
            Error e = std::move(send).error();
            if (e.code == "route.cycle") {
                e.code = "modulation.cycle";
                e.path = "/from";
                e.hint = "the rack feeds " + *args_.from +
                         ": choose another rack, or listen to another track";
            }
            return e;
        }
        out_.send = (*send)["id"].asString();
        return {};
    }

    Result<json::Value> addModule(const std::string& type,
                                  const std::optional<std::string>& preset = {}) {
        auto args = json::Value::object({{"rack", rack_.str()}, {"type", type}});
        if (preset) args["preset"] = *preset;
        return invokeCommand("module.add", std::move(args), ctx_, "/source");
    }
    Status addCable(const std::string& from, const std::string& to) {
        SUPPLE_TRY(invokeCommand("cable.add", json::Value::object({{"from", from}, {"to", to}}),
                                 ctx_, "/source"));
        return {};
    }

    // By default a quarter of a plug-in parameter's range, 6 dB, or 50 percent.
    double depth() const {
        if (args_.depth) return *args_.depth;
        return args_.target.fx ? 0.25 : args_.target.param == "volume" ? 6.0 : 50.0;
    }

    Result<Modulated> route(const SourceArg& input) {
        auto added =
            invokeCommand("modulation.add",
                          json::Value::object({{"source", sourceSchema().encode(input)},
                                               {"target", targetSchema().encode(args_.target)},
                                               {"depth", depth()}}),
                          ctx_);
        if (!added) {
            Error e = std::move(added).error();
            if (e.code == "modulation.cycle" && follower_) {
                e.path = "/from";
                e.hint = "the target feeds " + *args_.from +
                         ": listen to a track the target does not feed";
            }
            return e;
        }
        out_.modulation = (*added)["modulation"].asString();
        if (const json::Value* p = added->find("param")) out_.param = p->asString();
        if (const json::Value* p = added->find("param_name")) out_.param_name = p->asString();
        out_.mod_out = input.module;
        out_.input = input.input;
        return std::move(out_);
    }

    static constexpr const char* kModulators = "Modulators";

    const ModulateArgs& args_;
    Context& ctx_;
    EngineApp& app_;
    const bool follower_;
    Id rack_;
    Modulated out_;
};

}  // namespace

void registerModulateCommand(cmd::Registry& registry) {
    Command<ModulateArgs, Modulated> c("modulate", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Modulate a parameter or mixer level: LFO, follower, random, macro.";
    c.mcpHint =
        "Builds the source and routing together. An existing Mod Out can supply the signal.";
    c.description =
        "The whole gesture in one undo step. It takes the first rack homed on the target's "
        "track that holds a Mod Out, else the first rack named Modulators, else adds one on "
        "a new channel named Modulators (rack: choose one instead). It adds the source "
        "module (lfo: an LFO; random: an LFO's Random Steps preset; macro: a Macro, its "
        "first knob; follower: a Follower fed by an In module and a send from the track "
        "from), cables it into the first free Mod Out input (adding a Mod Out when none is "
        "free) and routes that input to the target. {module, input} routes a Mod Out input "
        "already patched. For a macro, knob names the knob to move. depth as "
        "modulation.add; default a quarter of a plug-in "
        "parameter's range, 6 dB, or 50 percent. A parameter reached through its envelope "
        "(fx.describe: modulatable_by_envelope) gets a one-point envelope at its current "
        "value first when it has none. A rack that would close a loop (it "
        "already drives the track a follower hears, or hears the target) is passed over "
        "for the next, or a new Modulators rack. Only a real cycle is refused "
        "(modulation.cycle): a follower on a track the target feeds, itself included. "
        "target: {fx, param} (a plug-in parameter by key, name or CLAP id; fx.describe "
        "full marks the modulatable ones), {track, param: volume|pan|width} or {route, "
        "param: volume}. The source module is left set to its defaults: change it with "
        "module.set {module, params} on the module this returns (an LFO's rate, shape or "
        "sync; a follower's gain and threshold; a macro's macro_1, which sits at 0 until "
        "moved, so a macro does nothing at first; module.describe {type} lists the knobs) "
        "and the route's depth with modulation.set. A second route from the same kind of "
        "source onto "
        "a target that already has one warns modulation.stacked (their offsets add).";
    c.tags = {"modulation", "rack"};
    c.args = schema::object<ModulateArgs>("modulate_args")
                 .field("target", &ModulateArgs::target, targetSchema())
                 .field("source", &ModulateArgs::source, modulateSourceSchema())
                 .field("depth", &ModulateArgs::depth)
                 .field("from", &ModulateArgs::from,
                        idArg("tr", "Track").doc("The track a follower listens to."))
                 .field("rack", &ModulateArgs::rack, idArg("rk", "Rack"))
                 .build();
    c.result = schema::object<Modulated>("modulated")
                   .field("modulation", &Modulated::modulation)
                   .field("param", &Modulated::param,
                          schema::string().doc("A plug-in target's canonical reference."))
                   .field("param_name", &Modulated::param_name,
                          schema::string().doc("A plug-in target's display name."))
                   .field("rack", &Modulated::rack)
                   .field("module", &Modulated::module)
                   .field("mod_out", &Modulated::mod_out)
                   .field("input", &Modulated::input)
                   .field("send", &Modulated::send)
                   .field("channel", &Modulated::channel,
                          schema::string().doc("The channel made for a new rack."))
                   .field("knob", &Modulated::knob,
                          schema::string().doc("A macro's knob to move, by key."))
                   .build();
    c.examples = {{"An LFO on a gain", j(R"({"target": {"fx": "fx_1", "param": "gain"},
                             "source": "lfo"})"),
                   j(R"({"modulation": "mr_1", "param": "gain", "param_name": "<any>",
                             "rack": "rk_1", "module": "mo_3", "mod_out": "mo_2",
                             "input": "in_1"})"),
                   "song_with_mod_out"}};
    // Its route goes through modulation.add, so it answers what that does
    // but modulation.envelope (it adds the envelope first); a follower on
    // a track the target feeds is its own cycle.
    c.errors = routeErrors(true);
    std::erase_if(c.errors,
                  [](const cmd::ErrorSpec& e) { return e.code == "modulation.envelope"; });
    for (cmd::ErrorSpec& e : c.errors)
        if (e.code == "modulation.cycle")
            e = {"modulation.cycle",
                 "the route, or a follower on a track the target feeds, "
                 "would let the rack hear what it modulates",
                 "listen to another track, or modulate a buss it feeds"};
    c.run = [](const ModulateArgs& a, Context& ctx) { return Modulator(a, ctx).run(); };
    addChecked(registry, std::move(c));
}

}  // namespace supple::engine
