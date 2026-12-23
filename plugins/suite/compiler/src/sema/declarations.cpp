// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What a declaration's braces say: numbers, text and lists, the factories of
// parameters, ports, files and sources, and the modifiers chained onto them.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "sema.h"
#include "supple/base/ascii.h"
#include "supple/script.h"

namespace supple::scriptc {

namespace {

using Kind = Constant::Kind;
using Unit = ParamModel::Unit;
using Curve = ParamModel::Curve;
using Signal = PortModel::Signal;

// A function that describes a member: decibels("Gain", -24, 24, 0).
struct Factory {
    enum class Makes { Param, Group, Port, AnyPort, File, Source };
    Makes makes = Makes::Param;

    // A parameter's.
    Unit unit = Unit::None;
    ParamModel::Kind kind = ParamModel::Kind::Continuous;
    Curve curve = Curve::Linear;
    std::size_t minArgs = 4, maxArgs = 4;
    const char* example = nullptr;  // null: name("Name", min, max, default)

    // A port's.
    Signal signal = Signal::Audio;
    bool output = false;

    // A file's or a source's.
    FileModel::Kind file = FileModel::Kind::Audio;
    bool perVoice = false;
    const char* label = "";  // an example of the name people see
};

Factory param(Unit unit, Curve curve = Curve::Linear) { return {.unit = unit, .curve = curve}; }
Factory port(Signal signal, bool output) {
    return {.makes = Factory::Makes::Port, .signal = signal, .output = output};
}

const Factory* factoryNamed(const std::string& name) {
    using Makes = Factory::Makes;
    using P = ParamModel::Kind;
    static const std::map<std::string, Factory> factories = {
        {"continuous", {.maxArgs = 5}},
        {"decibels", param(Unit::Decibels)},
        {"frequency", param(Unit::Hertz, Curve::Log)},
        {"milliseconds", param(Unit::Milliseconds)},
        {"ratio", param(Unit::Ratio, Curve::Log)},
        {"semitones", param(Unit::Semitones)},
        {"cents", param(Unit::Cents)},
        {"octaves", param(Unit::Octaves)},
        {"degrees", param(Unit::Degrees)},
        {"integer", {.kind = P::Integer}},
        {"percent",
         {.unit = Unit::Percent,
          .minArgs = 2,
          .example = "percent(\"Mix\", 100)  (the default in percent; optional min and max)"}},
        {"choice",
         {.kind = P::Choice,
          .minArgs = 3,
          .maxArgs = 3,
          .example = "choice(\"Mode\", {\"Clean\", \"Warm\"}, 0)"}},
        {"toggle",
         {.kind = P::Toggle, .minArgs = 2, .maxArgs = 2, .example = "toggle(\"Enabled\", true)"}},
        {"group", {.makes = Makes::Group}},
        {"audioIn", port(Signal::Audio, false)},
        {"pitchIn", port(Signal::Pitch, false)},
        {"gateIn", port(Signal::Gate, false)},
        {"cvIn", port(Signal::Cv, false)},
        {"unipolarIn", port(Signal::Unipolar, false)},
        {"phaseIn", port(Signal::Phase, false)},
        {"audioOut", port(Signal::Audio, true)},
        {"pitchOut", port(Signal::Pitch, true)},
        {"gateOut", port(Signal::Gate, true)},
        {"cvOut", port(Signal::Cv, true)},
        {"unipolarOut", port(Signal::Unipolar, true)},
        {"phaseOut", port(Signal::Phase, true)},
        {"portSpec", {.makes = Makes::AnyPort}},
        {"audioFile", {.makes = Makes::File, .label = "Sample"}},
        {"impulseResponse",
         {.makes = Makes::File, .file = FileModel::Kind::Impulse, .label = "Room"}},
        {"source", {.makes = Makes::Source, .label = "Macro 1"}},
        {"voiceSource", {.makes = Makes::Source, .perVoice = true, .label = "LFO 1"}}};
    const auto it = factories.find(name);
    return it == factories.end() ? nullptr : &it->second;
}

// Curve::Log, Unit::Bpm and the like: the runtime's enums, which only
// parameter declarations name. In the order of the model's.
const std::vector<std::string>* builtinEnum(const std::string& name) {
    static const std::map<std::string, std::vector<std::string>> enums = {
        {"Curve", {"Linear", "Log", "Pow"}},
        {"Unit",
         {"None", "Decibels", "Hertz", "Milliseconds", "Percent", "Ratio", "Semitones", "Cents",
          "Octaves", "Degrees", "Bpm", "Samples", "Meters"}}};
    const auto it = enums.find(name);
    return it == enums.end() ? nullptr : &it->second;
}

bool textList(const Constant& c) {
    return c.kind == Kind::List && std::all_of(c.list.begin(), c.list.end(), [](const Constant& o) {
               return o.kind == Kind::String;
           });
}

std::vector<std::string> texts(const Constant& list) {
    std::vector<std::string> out;
    for (const Constant& o : list.list) out.push_back(o.stringValue);
    return out;
}

// Reads one factory call or one modifier. Each reader reports what is wrong
// and then returns nothing.
class Reader {
  public:
    using Value = std::optional<Constant>;

    Reader(Sema& sema, CallExpr* call) : sema_(sema), call_(call) {}

    Value factory(const std::string& name, const Factory& f) {
        if (hidden(name, f)) return {};
        switch (f.makes) {
            case Factory::Makes::Param:
                return param(name, f);
            case Factory::Makes::Group:
                return group();
            case Factory::Makes::Port:
            case Factory::Makes::AnyPort:
                return port(f);
            case Factory::Makes::File:
                return file(name, f);
            case Factory::Makes::Source:
                return source(name, f);
        }
        return {};
    }

    Value modifier(MemberExpr* m) {
        if (m->member == "repeat") return repeat(m);
        auto base = sema_.evaluate(m->object);
        if (!base) return {};
        switch (base->kind) {
            case Kind::Port:
                return portModifier(m->member, std::move(*base));
            case Kind::File:
                return fileModifier(m->member, std::move(*base));
            case Kind::Source:
                return sourceModifier(m->member, std::move(*base));
            case Kind::Spec:
                return paramModifier(m, std::move(*base));
            default:
                return refuse(call_->loc, "script.param.modifier",
                              "'." + m->member + "()' applies to a parameter's description",
                              "chain it onto the factory: decibels(\"Gain\", -24, 24, 0)." +
                                  m->member + "(...)");
        }
    }

  private:
    std::nullopt_t refuse(Loc loc, const std::string& code, const std::string& message,
                          const std::string& hint) {
        sema_.error(loc, code, message, hint);
        return std::nullopt;
    }

    // --- arguments ---

    // The call's only argument, or nothing when it has none or several.
    Value only() { return call_->args.size() == 1 ? sema_.evaluate(call_->args[0]) : std::nullopt; }
    std::optional<std::string> onlyText() {
        auto v = only();
        if (!v || v->kind != Kind::String) return {};
        return v->stringValue;
    }

    bool evaluateAll(std::vector<Constant>& out) {
        for (Expr* a : call_->args) {
            auto v = sema_.evaluate(a);
            if (!v) return false;
            out.push_back(std::move(*v));
        }
        return true;
    }

    // --- factories ---

    // As in C++, a member of that name hides the factory (in a member
    // initializer, every member is in scope).
    bool hidden(const std::string& name, const Factory& f) {
        for (StructDecl* s = sema_.self_; s; s = s->outer) {
            if (!findField(s, name) && !findMethod(s, name)) continue;
            const char* type = f.makes == Factory::Makes::Source  ? "Source "
                               : f.makes != Factory::Makes::File  ? "Param "
                               : f.file == FileModel::Kind::Audio ? "AudioFile "
                                                                  : "Convolver ";
            refuse(call_->callee->loc, "script.name.hidden",
                   "the member '" + name + "' hides the factory " + name + "() here, as in C++",
                   "rename the member and keep its key: " + std::string(type) + name +
                       "Member = " + name + "(...).withKey(\"" + name + "\")");
            return true;
        }
        return false;
    }

    Value port(const Factory& f) {
        const bool any = f.makes == Factory::Makes::AnyPort;
        Value label;
        if (call_->args.size() == (any ? 3u : 1u)) label = sema_.evaluate(call_->args[0]);
        if (!label || label->kind != Kind::String)
            return refuse(call_->loc, "script.module.port_declaration",
                          "a port factory takes a name in quotes",
                          "audioIn(\"In\"), audioOut(\"Out\") or portSpec(\"In\", "
                          "SignalKind::Audio, false)");
        Constant c;
        c.kind = Kind::Port;
        c.port.name = label->stringValue;
        c.port.signal = f.signal;
        c.port.output = f.output;
        if (!any) return c;
        const auto signal = sema_.evaluate(call_->args[1]), output = sema_.evaluate(call_->args[2]);
        if (!signal || signal->kind != Kind::Enum ||
            signal->enumType != sema_.b_.enumNamed("SignalKind") || signal->intValue < 0 ||
            signal->intValue > 5 || !output || !output->numeric())
            return refuse(call_->loc, "script.module.port_declaration",
                          "portSpec takes a SignalKind and bool direction",
                          "portSpec(\"In\", SignalKind::Audio, false)");
        c.port.signal = static_cast<Signal>(signal->intValue);
        c.port.output = output->asDouble() != 0.0;
        return c;
    }

    // group("Pad"), group("Oscillator", "osc")
    Value group() {
        std::vector<Constant> args;
        if (!evaluateAll(args)) return {};
        if (args.empty() || args.size() > 2 ||
            std::any_of(args.begin(), args.end(),
                        [](const Constant& a) { return a.kind != Kind::String; }) ||
            args[0].stringValue.empty())
            return refuse(call_->loc, "script.group.declaration",
                          "group() takes the name people see and, if you like, a stem for the keys",
                          "group(\"Oscillator\", \"osc\")");
        Constant c;
        c.kind = Kind::Group;
        c.stringValue = args[0].stringValue;
        c.groupKey = args.size() == 2 ? args[1].stringValue : ascii::labelKey(args[0].stringValue);
        return c;
    }

    // audioFile("Sample"), impulseResponse("Room")
    Value file(const std::string& name, const Factory& f) {
        const auto label = memberLabel(name, f, "script.file.declaration");
        if (!label) return {};
        Constant c;
        c.kind = Kind::File;
        c.file.kind = f.file;
        c.file.name = *label;
        return c;
    }

    // source("Macro 1"), voiceSource("LFO 1")
    Value source(const std::string& name, const Factory& f) {
        const auto label = memberLabel(name, f, "script.source.declaration");
        if (!label) return {};
        Constant c;
        c.kind = Kind::Source;
        c.source.name = *label;
        c.source.perVoice = f.perVoice;
        return c;
    }

    std::optional<std::string> memberLabel(const std::string& name, const Factory& f,
                                           const char* code) {
        auto label = onlyText();
        if (!label)
            return refuse(call_->loc, code, name + "() takes the name people see, in quotes",
                          name + "(\"" + f.label + "\")");
        return label;
    }

    Value param(const std::string& name, const Factory& f) {
        std::vector<Constant> args;
        if (!evaluateAll(args)) return {};
        if (args.size() < f.minArgs || args.size() > f.maxArgs)
            return refuse(
                call_->loc, "script.param.arguments",
                name + "() takes " + std::to_string(f.minArgs) +
                    (f.maxArgs > f.minArgs ? " to " + std::to_string(f.maxArgs) : "") +
                    " arguments",
                f.example ? std::string(f.example) : name + "(\"Name\", min, max, default)");

        const auto bad = [&](std::size_t i, const char* what, const char* must, const char* hint) {
            refuse(call_->args[i]->loc, "script.param.argument",
                   name + "(): the " + what + " must be " + must, hint);
            return false;
        };
        // The numbers from `first` on, by what they are for.
        const auto numbers = [&](std::size_t first, std::initializer_list<const char*> what) {
            for (const char* w : what) {
                if (first >= args.size()) break;
                if (!args[first].numeric())
                    return bad(first, w, "a constant number", "a literal or a constexpr constant");
                ++first;
            }
            return true;
        };
        const auto number = [&](std::size_t i, double otherwise) {
            return i < args.size() ? args[i].asDouble() : otherwise;
        };

        if (args[0].kind != Kind::String) {
            bad(0, "name", "text in quotes", "write it in quotes: \"Gain\"");
            return {};
        }
        Constant c;
        c.kind = Kind::Spec;
        ParamModel& p = c.spec;
        p.name = args[0].stringValue;
        p.unit = f.unit;
        p.kind = f.kind;
        p.curve = f.curve;
        if (f.kind == ParamModel::Kind::Toggle) {
            if (!numbers(1, {"default"})) return {};
            p.min = 0;
            p.max = 1;
            p.def = args[1].asDouble() != 0.0 ? 1.0 : 0.0;
            return c;
        }
        if (f.kind == ParamModel::Kind::Choice) {
            if (args[1].kind != Kind::List) {
                bad(1, "options", "a list of names in braces", "{\"Low Pass\", \"High Pass\"}");
                return {};
            }
            if (!numbers(2, {"default"})) return {};
            if (!textList(args[1]))
                return refuse(call_->args[1]->loc, "script.param.argument",
                              "choice(): each option is text in quotes", f.example);
            p.choices = texts(args[1]);
            p.min = 0;
            p.max = static_cast<double>(p.choices.size()) - 1.0;
            p.def = args[2].asDouble();
            return c;
        }
        if (f.unit == Unit::Percent) {
            if (!numbers(1, {"default", "minimum", "maximum"})) return {};
            p.def = args[1].asDouble();
            p.min = number(2, 0.0);
            p.max = number(3, 100.0);
            return c;
        }
        if (!numbers(1, {"minimum", "maximum", "default"})) return {};
        p.min = args[1].asDouble();
        p.max = args[2].asDouble();
        p.def = args[3].asDouble();
        if (f.unit == Unit::Milliseconds) {
            // A logarithm has no zero.
            p.curve = p.min > 0 ? Curve::Log : Curve::Pow;
            if (p.curve == Curve::Pow) p.curveK = 3.0;
        }
        if (args.size() == 5) {
            if (args[4].builtinEnum != "Unit")
                return refuse(call_->args[4]->loc, "script.param.argument",
                              name + "(): the unit must be a Unit",
                              "Unit::Bpm, Unit::Meters, Unit::Samples, ... (or Unit::None)");
            p.unit = static_cast<Unit>(args[4].intValue);
        }
        return c;
    }

    // --- modifiers ---

    Value portModifier(const std::string& mod, Constant c) {
        const auto arg = only();
        std::string* text = mod == "help"      ? &c.port.description
                            : mod == "in"      ? &c.port.group
                            : mod == "withKey" ? &c.port.key
                                               : nullptr;
        if (arg && text && arg->kind == Kind::String)
            *text = arg->stringValue;
        else if (arg && mod == "normal" && arg->numeric())
            c.port.normal = arg->asDouble();
        else
            return refuse(call_->loc, "script.module.port_modifier",
                          "a port takes help(text), in(group), withKey(key) or normal(value)",
                          "audioIn(\"In\").help(\"Audio to process.\").normal(0)");
        return c;
    }

    Value fileModifier(const std::string& mod, Constant c) {
        if (mod == "forSampler") {
            if (!call_->args.empty() || c.file.kind == FileModel::Kind::Impulse)
                return refuse(call_->loc, "script.file.modifier",
                              ".forSampler() takes no arguments and needs an audio file",
                              "audioFile(\"Source\").forSampler()");
            c.file.kind = FileModel::Kind::Sampler;
            return c;
        }
        std::string* text = mod == "help"          ? &c.file.description
                            : mod == "withKey"     ? &c.file.key
                            : mod == "withDefault" ? &c.file.def
                                                   : nullptr;
        if (!text)
            return refuse(call_->loc, "script.file.modifier",
                          "'." + mod +
                              "()' is not a file modifier. Use .help(), .withKey(), .withDefault() "
                              "or .forSampler()",
                          "audioFile(\"Sample\").help(\"...\")");
        const auto arg = onlyText();
        if (!arg) return needsText(mod, "script.file.modifier");
        if (mod == "withDefault" && !script::detail::factoryFileName(*arg))
            return refuse(call_->args[0]->loc, "script.file.default",
                          "a file's default is one of the plugin's factory files, "
                          "\"factory:<name>\"",
                          ".withDefault(\"factory:pad.flac\"): a file the plugin's product "
                          "lists in PRODUCT_ASSETS");
        *text = *arg;
        return c;
    }

    Value sourceModifier(const std::string& mod, Constant c) {
        if (mod == "unipolar") {
            if (!call_->args.empty())
                return refuse(call_->loc, "script.source.modifier", ".unipolar() takes nothing",
                              "voiceSource(\"Env 2\").unipolar()");
            c.source.bipolar = false;
            return c;
        }
        std::string* text = mod == "help"      ? &c.source.description
                            : mod == "withKey" ? &c.source.key
                                               : nullptr;
        if (!text)
            return refuse(call_->loc, "script.source.modifier",
                          "a source has no modifier '." + mod +
                              "()': it takes .unipolar(), .help() and .withKey()",
                          "voiceSource(\"LFO 1\").help(\"...\")");
        const auto arg = onlyText();
        if (!arg) return needsText(mod, "script.source.modifier");
        *text = *arg;
        return c;
    }

    std::nullopt_t needsText(const std::string& mod, const char* code) {
        return refuse(call_->loc, code, "." + mod + "() takes text in quotes",
                      "." + mod + "(\"...\")");
    }

    // left.repeat("Right Gain", "right.gain", "Right", -6)
    Value repeat(MemberExpr* m) {
        const char* example = R"(left.repeat("Right Gain", "right.gain", "Right", -6))";
        const auto of = sema_.paramMember(m->object);
        const auto& params = sema_.out_.plugin.params;
        const auto it = std::find_if(params.begin(), params.end(),
                                     [&](const ParamModel& p) { return p.member == of; });
        if (it == params.end())
            return refuse(call_->loc, "script.param.repeat",
                          ".repeat() needs an earlier parameter of this plugin", example);
        std::vector<Constant> args;
        if (!evaluateAll(args)) return {};
        const auto text = [&](std::size_t i) { return args[i].kind == Kind::String; };
        if ((args.size() != 3 && args.size() != 4) || !text(0) || !text(1) ||
            args[1].stringValue.empty() || !text(2) || (args.size() == 4 && !args[3].numeric()))
            return refuse(call_->loc, "script.param.repeat",
                          ".repeat() takes a name, patch key, group and optional numeric default",
                          example);
        Constant c;
        c.kind = Kind::Spec;
        c.repeated = true;
        c.spec = it->repeated(args[0].stringValue, args[1].stringValue, args[2].stringValue,
                              args.size() == 4 ? args[3].asDouble() : it->def);
        return c;
    }

    // .activeAbove(voices, 1). The number it depends on is a member, not a
    // constant.
    Value activeBeyond(const std::string& mod, Constant c) {
        const std::string example = "." + mod + "(voices, 1)";
        Value bound;
        if (call_->args.size() == 2) bound = sema_.evaluate(call_->args[1]);
        if (call_->args.size() != 2 || sema_.paramMember(call_->args[0]).empty())
            return refuse(call_->loc, "script.param.active",
                          "." + mod + "() names a number of this plugin and a value", example);
        if (!bound) return {};
        if (!bound->numeric() || bound->kind == Kind::Bool || !std::isfinite(bound->asDouble()))
            return refuse(call_->args[1]->loc, "script.param.active",
                          "." + mod + "() takes a finite constant number",
                          example + ", in the parameter's unit (a percent as 30)");
        Constant::Condition condition;
        condition.member = sema_.paramMember(call_->args[0]);
        condition.numeric = true;
        condition.below = mod == "activeBelow";
        condition.bound = bound->asDouble();
        condition.loc = call_->args[0]->loc;
        c.conditions.push_back(std::move(condition));
        return c;
    }

    // .activeWhen(shape, {"Bell", "Shelf"}). The parameter it depends on is a
    // member, not a constant.
    Value activeWhen(const std::string& mod, Constant c) {
        const std::string example =
            "." + mod + "(bandOn), or ." + mod + "(shape, {\"Bell\", \"Shelf\"})";
        if (call_->args.empty() || call_->args.size() > 2 ||
            sema_.paramMember(call_->args[0]).empty())
            return refuse(call_->loc, "script.param.active",
                          "." + mod + "() names a toggle or a choice of this plugin", example);
        Constant::Condition condition;
        condition.member = sema_.paramMember(call_->args[0]);
        condition.unless = mod == "activeUnless";
        condition.loc = call_->args[0]->loc;
        if (call_->args.size() == 2) {
            const auto options = sema_.evaluate(call_->args[1]);
            if (!options) return {};
            if (!textList(*options) || options->list.empty())
                return refuse(call_->args[1]->loc, "script.param.active",
                              "." + mod + "()'s options are a list of the choice's labels",
                              example);
            condition.options = texts(*options);
            condition.listed = true;
        }
        c.conditions.push_back(std::move(condition));
        return c;
    }

    // What a parameter's modifier takes, and what it does with it.
    struct Modifier {
        std::size_t minArgs = 0, maxArgs = 0;
        std::string usage{};  // how to write it, for a wrong number of arguments
        bool (Reader::*apply)(const Modifier&, const std::string& mod, ParamModel&,
                              const std::vector<Constant>&) = nullptr;
        void (*flag)(ParamModel&) = nullptr;
        std::string ParamModel::* text = nullptr;
        std::vector<std::string> ParamModel::* list = nullptr;
        const char* each = "";  // what a list's entries are
    };

    static const std::map<std::string, Modifier>& modifiers() {
        const auto flag = [](void (*set)(ParamModel&)) { return Modifier{.flag = set}; };
        const auto text = [](std::string ParamModel::* field) {
            return Modifier{.minArgs = 1, .maxArgs = 1, .apply = &Reader::setText, .text = field};
        };
        static const std::map<std::string, Modifier> table = {
            {"in", text(&ParamModel::group)},
            {"help", text(&ParamModel::description)},
            {"withKey", text(&ParamModel::key)},
            {"modulated", flag([](ParamModel& p) { p.modulatable = true; })},
            {"polyModulated",
             flag([](ParamModel& p) { p.modulatable = p.polyModulatable = true; })},
            {"offAtMin", flag([](ParamModel& p) { p.offAtMinimum = true; })},
            {"notAutomatable", flag([](ParamModel& p) { p.automatable = false; })},
            {"meter", flag([](ParamModel& p) {
                 p.output = true;
                 p.automatable = false;
             })},
            {"restarts", flag([](ParamModel& p) {
                 p.restarts = true;
                 p.automatable = false;
             })},
            {"role",
             {.minArgs = 1,
              .maxArgs = 1,
              .usage = ".role({\"level\", \"time\"})",
              .apply = &Reader::setList,
              .list = &ParamModel::roles,
              .each = "a list of roles"}},
            {"keys",
             {.minArgs = 1,
              .maxArgs = 1,
              .usage = ".keys({\"db12\", \"db24\"})",
              .apply = &Reader::setList,
              .list = &ParamModel::choiceKeys,
              .each = "a list, a key for each choice"}},
            {"smoothed", {.minArgs = 1, .maxArgs = 1, .apply = &Reader::setSmoothing}},
            {"withId", {.minArgs = 1, .maxArgs = 1, .apply = &Reader::setId}},
            {"routeRange",
             {.minArgs = 2,
              .maxArgs = 2,
              .usage = ".routeRange(-4800, 4800)",
              .apply = &Reader::setRouteRange}},
            {"curved",
             {.minArgs = 1,
              .maxArgs = 2,
              .usage = ".curved(Curve::Log), or .curved(Curve::Pow, 3)",
              .apply = &Reader::setCurve}},
        };
        return table;
    }

    Value paramModifier(MemberExpr* m, Constant c) {
        const std::string& mod = m->member;
        if (mod == "activeAbove" || mod == "activeBelow") return activeBeyond(mod, std::move(c));
        if (mod == "activeWhen" || mod == "activeUnless") return activeWhen(mod, std::move(c));
        if (mod == "defaults") return defaults(std::move(c));
        if (c.repeated && mod != "withId")
            return refuse(call_->loc, "script.param.repeat",
                          "only activity conditions and .withId() can follow .repeat()",
                          "set the shared options on the original parameter");
        const auto it = modifiers().find(mod);
        if (it == modifiers().end())
            return refuse(
                m->loc, "script.param.modifier", "a parameter has no modifier '." + mod + "()'",
                "the modifiers are .in(group), .help(text), .smoothed(ms), .modulated(), "
                ".polyModulated(), .offAtMin(), .meter(), .notAutomatable(), .restarts(), "
                ".role({...}), .keys({...}), .curved(Curve::..., k), .activeWhen(...), "
                ".activeUnless(...), .activeAbove(...), .activeBelow(...), "
                ".routeRange(min, max), .defaults({...}), .withKey(key), .withId(n)");
        const Modifier& how = it->second;
        std::vector<Constant> args;
        if (!evaluateAll(args)) return {};
        if (args.size() < how.minArgs || args.size() > how.maxArgs)
            return refuse(call_->loc, "script.param.modifier",
                          "." + mod + "() has the wrong number of arguments",
                          !how.usage.empty() ? how.usage
                          : how.maxArgs == 0 ? "write ." + mod + "() without arguments"
                                             : "give ." + mod + "() exactly one argument");
        if (how.flag)
            how.flag(c.spec);
        else if (!(this->*how.apply)(how, mod, c.spec, args))
            return {};
        return c;
    }

    // .defaults({0, -6, -6, -3})
    Value defaults(Constant c) {
        const auto list = only();
        if (!list || list->kind != Kind::List || list->list.empty() ||
            !std::all_of(list->list.begin(), list->list.end(),
                         [](const Constant& d) { return d.numeric(); }))
            return refuse(call_->loc, "script.param.modifier",
                          ".defaults() takes a list of constant numbers, one for each element",
                          ".defaults({0, -6, -6, -3})");
        c.elementDefaults.clear();
        for (const Constant& d : list->list) c.elementDefaults.push_back(d.asDouble());
        return c;
    }

    bool setText(const Modifier& how, const std::string& mod, ParamModel& p,
                 const std::vector<Constant>& args) {
        if (args[0].kind != Kind::String) {
            needsText(mod, "script.param.modifier");
            return false;
        }
        p.*how.text = args[0].stringValue;
        return true;
    }

    bool setList(const Modifier& how, const std::string& mod, ParamModel& p,
                 const std::vector<Constant>& args) {
        if (!textList(args[0])) {
            refuse(call_->loc, "script.param.modifier",
                   "." + mod + "() takes " + how.each + ", each as text in quotes", how.usage);
            return false;
        }
        for (std::string& t : texts(args[0])) (p.*how.list).push_back(std::move(t));
        return true;
    }

    std::optional<double> number(const std::string& mod, const Constant& arg) {
        if (arg.numeric()) return arg.asDouble();
        return refuse(call_->loc, "script.param.modifier", "." + mod + "() takes a constant number",
                      "." + mod + "(20), with a literal or a constexpr constant");
    }

    bool setSmoothing(const Modifier&, const std::string& mod, ParamModel& p,
                      const std::vector<Constant>& args) {
        const auto v = number(mod, args[0]);
        if (v) p.smoothingMs = *v;
        return v.has_value();
    }

    bool setId(const Modifier&, const std::string& mod, ParamModel& p,
               const std::vector<Constant>& args) {
        const auto v = number(mod, args[0]);
        if (!v) return false;
        if (*v < 1 || *v > 4294967294.0 || *v != std::floor(*v)) {
            refuse(call_->loc, "script.param.id",
                   "a parameter id is a whole number from 1 to 4294967294", ".withId(7)");
            return false;
        }
        p.id = static_cast<std::uint32_t>(*v);
        return true;
    }

    bool setRouteRange(const Modifier& how, const std::string& mod, ParamModel& p,
                       const std::vector<Constant>& args) {
        const auto lo = number(mod, args[0]), hi = number(mod, args[1]);
        if (!lo || !hi) return false;
        if (!(*lo < *hi)) {
            refuse(call_->loc, "script.param.modifier",
                   ".routeRange() takes the lowest value routes may reach, then the highest",
                   how.usage);
            return false;
        }
        p.routeMin = *lo;
        p.routeMax = *hi;
        return true;
    }

    bool setCurve(const Modifier& how, const std::string& mod, ParamModel& p,
                  const std::vector<Constant>& args) {
        if (args[0].builtinEnum != "Curve") {
            refuse(call_->loc, "script.param.modifier",
                   ".curved() takes Curve::Linear, Curve::Log or Curve::Pow", how.usage);
            return false;
        }
        p.curve = static_cast<Curve>(args[0].intValue);
        p.curveK = 1.0;
        if (args.size() < 2) return true;
        const auto k = number(mod, args[1]);
        if (k) p.curveK = *k;
        return k.has_value();
    }

    Sema& sema_;
    CallExpr* call_;
};

}  // namespace

std::optional<Constant> Sema::evaluate(Expr* e) {
    if (!e) return std::nullopt;
    Constant c;
    if (e->kind == ExprKind::StringLit) {
        c.kind = Kind::String;
        c.stringValue = static_cast<StringLitExpr*>(e)->value;
        return c;
    }
    if (e->kind == ExprKind::InitList) {
        c.kind = Kind::List;
        for (auto& item : static_cast<InitListExpr*>(e)->items) {
            auto v = evaluate(item.value);
            if (!v) return std::nullopt;
            c.list.push_back(std::move(*v));
            c.designators.push_back(item.designator);
        }
        return c;
    }
    if (e->kind == ExprKind::Call) {
        auto* call = static_cast<CallExpr*>(e);
        if (call->callee->kind == ExprKind::Name) {
            const auto& path = static_cast<NameExpr*>(call->callee)->path;
            if (const Factory* f = path.size() == 1 ? factoryNamed(path[0]) : nullptr)
                return Reader(*this, call).factory(path[0], *f);
        }
        if (call->callee->kind == ExprKind::Member)
            return Reader(*this, call).modifier(static_cast<MemberExpr*>(call->callee));
    }
    if (e->kind == ExprKind::Name) {
        auto* n = static_cast<NameExpr*>(e);
        const std::string& type = n->path[0];
        const bool own = findStruct(type) || findEnum(type);
        if (const auto* names = n->path.size() == 2 && !own ? builtinEnum(type) : nullptr) {
            const auto at = std::find(names->begin(), names->end(), n->path[1]);
            if (at == names->end()) {
                std::string all;
                for (const auto& v : *names) all += (all.empty() ? "" : ", ") + type + "::" + v;
                error(n->loc, type == "Curve" ? "script.param.curve" : "script.param.unit",
                      type + " has no '" + n->path[1] + "'", "one of " + all);
                return std::nullopt;
            }
            c.kind = Kind::Enum;
            c.intValue = at - names->begin();
            c.builtinEnum = type;
            return c;
        }
    }
    // Numbers and enumerators, through the expression checker.
    Expr* checked = check(e);
    if (!checked->constant) {
        error(e->loc, "script.constant.required", "this must be a constant here",
              "use literals, constexpr constants and arithmetic on them");
        return std::nullopt;
    }
    const Type* t = checked->type();
    switch (t->kind) {
        case TypeKind::Enum:
            c.kind = Kind::Enum;
            c.intValue = checked->constInt;
            c.enumType = t;
            break;
        case TypeKind::Bool:
            c.kind = Kind::Bool;
            c.boolValue = checked->constInt != 0;
            break;
        case TypeKind::Int:
            c.kind = Kind::Int;
            c.intValue = checked->constInt;
            break;
        default:
            c.kind = Kind::Double;
            c.doubleValue = checked->constValue;
            break;
    }
    return c;
}

}  // namespace supple::scriptc
