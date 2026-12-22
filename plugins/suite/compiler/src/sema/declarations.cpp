// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What a declaration's braces and factories say: parameters, ports, files and
// sources, with their modifiers.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "sema.h"
#include "supple/script.h"

namespace supple::scriptc {

namespace {

Constant num(double v) {
    Constant c;
    c.kind = Constant::Kind::Double;
    c.doubleValue = v;
    return c;
}

}  // namespace

// Evaluates what a declaration's value may be: numbers, text, lists, and the
// parameter factories and their modifiers.
std::optional<Constant> Sema::evaluate(Expr* e) {
    if (!e) return std::nullopt;
    if (e->kind == ExprKind::StringLit) {
        Constant c;
        c.kind = Constant::Kind::String;
        c.stringValue = static_cast<StringLitExpr*>(e)->value;
        return c;
    }
    if (e->kind == ExprKind::InitList) {
        Constant c;
        c.kind = Constant::Kind::List;
        for (auto& item : static_cast<InitListExpr*>(e)->items) {
            auto v = evaluate(item.value);
            if (!v) return std::nullopt;
            c.list.push_back(*v);
            c.designators.push_back(item.designator);
        }
        return c;
    }
    if (e->kind == ExprKind::Call) {
        auto* call = static_cast<CallExpr*>(e);
        // A factory: decibels("Gain", -24, 24, 0).
        if (call->callee->kind == ExprKind::Name &&
            static_cast<NameExpr*>(call->callee)->path.size() == 1) {
            const std::string& name = static_cast<NameExpr*>(call->callee)->path[0];
            static const std::map<std::string, std::pair<ParamModel::Unit, int>> factories = {
                {"continuous", {ParamModel::Unit::None, 4}},
                {"decibels", {ParamModel::Unit::Decibels, 4}},
                {"frequency", {ParamModel::Unit::Hertz, 4}},
                {"milliseconds", {ParamModel::Unit::Milliseconds, 4}},
                {"percent", {ParamModel::Unit::Percent, 2}},
                {"ratio", {ParamModel::Unit::Ratio, 4}},
                {"semitones", {ParamModel::Unit::Semitones, 4}},
                {"cents", {ParamModel::Unit::Cents, 4}},
                {"octaves", {ParamModel::Unit::Octaves, 4}},
                {"degrees", {ParamModel::Unit::Degrees, 4}},
                {"integer", {ParamModel::Unit::None, 4}},
                {"choice", {ParamModel::Unit::None, 3}},
                {"toggle", {ParamModel::Unit::None, 2}}};
            auto it = factories.find(name);
            const bool fileFactory = name == "audioFile" || name == "impulseResponse";
            const bool sourceFactory = name == "source" || name == "voiceSource";
            static const std::vector<std::string> portFactories = {
                "audioIn",  "pitchIn",  "gateIn",  "cvIn",  "unipolarIn",  "phaseIn",
                "audioOut", "pitchOut", "gateOut", "cvOut", "unipolarOut", "phaseOut"};
            auto portFactory = std::find(portFactories.begin(), portFactories.end(), name);
            const bool isPortFactory = name == "portSpec" || portFactory != portFactories.end();
            // As in C++, a member of that name hides the factory (in a member
            // initializer, every member is in scope).
            if (it != factories.end() || fileFactory || sourceFactory || isPortFactory)
                for (StructDecl* s = self_; s; s = s->outer)
                    if (findField(s, name) || findMethod(s, name)) {
                        error(call->callee->loc, "script.name.hidden",
                              "the member '" + name + "' hides the factory " + name +
                                  "() here, as in C++",
                              "rename the member and keep its key: " +
                                  std::string(fileFactory     ? name == "audioFile" ? "AudioFile "
                                                                                    : "Convolver "
                                              : sourceFactory ? "Source "
                                                              : "Param ") +
                                  name + "Member = " + name + "(...).withKey(\"" + name + "\")");
                        return std::nullopt;
                    }
            if (isPortFactory) {
                const bool generic = name == "portSpec";
                std::optional<Constant> label;
                if (call->args.size() == (generic ? 3u : 1u)) label = evaluate(call->args[0]);
                if (!label || label->kind != Constant::Kind::String) {
                    error(call->loc, "script.module.port_declaration",
                          "a port factory takes a name in quotes",
                          "audioIn(\"In\"), audioOut(\"Out\") or portSpec(\"In\", "
                          "SignalKind::Audio, false)");
                    return std::nullopt;
                }
                Constant c;
                c.kind = Constant::Kind::Port;
                c.port.name = label->stringValue;
                if (generic) {
                    auto signal = evaluate(call->args[1]), output = evaluate(call->args[2]);
                    if (!signal || signal->kind != Constant::Kind::Enum ||
                        signal->enumType != b_.enumNamed("SignalKind") || signal->intValue < 0 ||
                        signal->intValue > 5 || !output || !output->numeric()) {
                        error(call->loc, "script.module.port_declaration",
                              "portSpec takes a SignalKind and bool direction",
                              "portSpec(\"In\", SignalKind::Audio, false)");
                        return std::nullopt;
                    }
                    c.port.signal = static_cast<PortModel::Signal>(signal->intValue);
                    c.port.output = output->asDouble() != 0.0;
                } else {
                    const auto n = portFactory - portFactories.begin();
                    c.port.signal = static_cast<PortModel::Signal>(n % 6);
                    c.port.output = n >= 6;
                }
                return c;
            }
            // A source member's: source("Macro 1"), voiceSource("LFO 1").
            if (sourceFactory) {
                std::optional<Constant> label;
                if (call->args.size() == 1) label = evaluate(call->args[0]);
                if (!label || label->kind != Constant::Kind::String) {
                    error(call->loc, "script.source.declaration",
                          name + "() takes the name people see, in quotes",
                          name + "(\"" + (name == "source" ? "Macro 1" : "LFO 1") + "\")");
                    return std::nullopt;
                }
                Constant c;
                c.kind = Constant::Kind::Source;
                c.source.name = label->stringValue;
                c.source.perVoice = name == "voiceSource";
                return c;
            }
            // A file member's: audioFile("Sample"), impulseResponse("Room").
            if (fileFactory) {
                std::optional<Constant> label;
                if (call->args.size() == 1) label = evaluate(call->args[0]);
                if (!label || label->kind != Constant::Kind::String) {
                    error(call->loc, "script.file.declaration",
                          name + "() takes the name people see, in quotes",
                          name + "(\"" + (name == "audioFile" ? "Sample" : "Room") + "\")");
                    return std::nullopt;
                }
                Constant c;
                c.kind = Constant::Kind::File;
                c.file.kind =
                    name == "audioFile" ? FileModel::Kind::Audio : FileModel::Kind::Impulse;
                c.file.name = label->stringValue;
                return c;
            }
            if (it != factories.end()) {
                Constant c;
                c.kind = Constant::Kind::Spec;
                ParamModel& p = c.spec;
                std::vector<Constant> args;
                for (Expr* a : call->args) {
                    auto v = evaluate(a);
                    if (!v) return std::nullopt;
                    args.push_back(*v);
                }
                auto need = [&](size_t i, Constant::Kind kind, const char* what) -> bool {
                    if (i >= args.size()) return false;
                    if (kind == Constant::Kind::Double ? !args[i].numeric()
                                                       : args[i].kind != kind) {
                        error(call->args[i]->loc, "script.param.argument",
                              name + "(): the " + what + " must be " +
                                  (kind == Constant::Kind::String ? "text in quotes"
                                   : kind == Constant::Kind::List ? "a list of names in braces"
                                                                  : "a constant number"),
                              kind == Constant::Kind::String
                                  ? std::string("write it in quotes: \"Gain\"")
                              : kind == Constant::Kind::List
                                  ? std::string("{\"Low Pass\", \"High Pass\"}")
                                  : std::string("a literal or a constexpr constant"));
                        return false;
                    }
                    return true;
                };
                const size_t minArgs = name == "percent" || name == "toggle" ? 2
                                       : name == "choice"                    ? 3
                                                                             : 4;
                const size_t maxArgs = name == "percent" ? 4 : name == "continuous" ? 5 : minArgs;
                if (args.size() < minArgs || args.size() > maxArgs) {
                    std::string example = name + "(\"Name\", min, max, default)";
                    if (name == "percent")
                        example =
                            "percent(\"Mix\", 100)  (the default in percent; optional min and max)";
                    if (name == "toggle") example = "toggle(\"Enabled\", true)";
                    if (name == "choice") example = "choice(\"Mode\", {\"Clean\", \"Warm\"}, 0)";
                    error(call->loc, "script.param.arguments",
                          name + "() takes " + std::to_string(minArgs) +
                              (maxArgs > minArgs ? " to " + std::to_string(maxArgs) : "") +
                              " arguments",
                          example);
                    return std::nullopt;
                }
                if (!need(0, Constant::Kind::String, "name")) return std::nullopt;
                p.name = args[0].stringValue;
                p.unit = it->second.first;
                if (name == "toggle") {
                    if (!need(1, Constant::Kind::Double, "default")) return std::nullopt;
                    p.kind = ParamModel::Kind::Toggle;
                    p.min = 0;
                    p.max = 1;
                    p.def = args[1].asDouble() != 0.0 ? 1.0 : 0.0;
                } else if (name == "choice") {
                    if (!need(1, Constant::Kind::List, "options") ||
                        !need(2, Constant::Kind::Double, "default"))
                        return std::nullopt;
                    p.kind = ParamModel::Kind::Choice;
                    for (const Constant& o : args[1].list) {
                        if (o.kind != Constant::Kind::String) {
                            error(call->args[1]->loc, "script.param.argument",
                                  "choice(): each option is text in quotes",
                                  "choice(\"Mode\", {\"Clean\", \"Warm\"}, 0)");
                            return std::nullopt;
                        }
                        p.choices.push_back(o.stringValue);
                    }
                    p.min = 0;
                    p.max = static_cast<double>(p.choices.size()) - 1.0;
                    p.def = args[2].asDouble();
                } else if (name == "percent") {
                    for (size_t i = 1; i < args.size(); ++i)
                        if (!need(i, Constant::Kind::Double,
                                  i == 1   ? "default"
                                  : i == 2 ? "minimum"
                                           : "maximum"))
                            return std::nullopt;
                    p.def = args[1].asDouble();
                    p.min = args.size() > 2 ? args[2].asDouble() : 0.0;
                    p.max = args.size() > 3 ? args[3].asDouble() : 100.0;
                } else {
                    for (size_t i = 1; i <= 3; ++i)
                        if (!need(i, Constant::Kind::Double,
                                  i == 1   ? "minimum"
                                  : i == 2 ? "maximum"
                                           : "default"))
                            return std::nullopt;
                    p.min = args[1].asDouble();
                    p.max = args[2].asDouble();
                    p.def = args[3].asDouble();
                    if (name == "integer") p.kind = ParamModel::Kind::Integer;
                    if (name == "frequency" || name == "ratio") p.curve = ParamModel::Curve::Log;
                    if (name == "milliseconds") {
                        if (p.min > 0)
                            p.curve = ParamModel::Curve::Log;
                        else {
                            p.curve = ParamModel::Curve::Pow;
                            p.curveK = 3.0;
                        }
                    }
                    if (name == "continuous" && args.size() == 5) {
                        if (args[4].builtinEnum != "Unit") {
                            error(call->args[4]->loc, "script.param.argument",
                                  "continuous(): the unit must be a Unit",
                                  "Unit::Bpm, Unit::Meters, Unit::Samples, ... (or Unit::None)");
                            return std::nullopt;
                        }
                        p.unit = static_cast<ParamModel::Unit>(args[4].intValue);
                    }
                }
                return c;
            }
        }
        // A modifier on a spec: spec.smoothed(20).
        if (call->callee->kind == ExprKind::Member) {
            auto* m = static_cast<MemberExpr*>(call->callee);
            if (m->member == "repeat") {
                const auto source = paramMember(m->object);
                const auto& params = out_.plugin.params;
                const auto it =
                    std::find_if(params.begin(), params.end(),
                                 [&](const ParamModel& p) { return p.member == source; });
                const char* example = R"(left.repeat("Right Gain", "right.gain", "Right", -6))";
                if (it == params.end()) {
                    error(call->loc, "script.param.repeat",
                          ".repeat() needs an earlier parameter of this plugin", example);
                    return std::nullopt;
                }
                std::vector<Constant> args;
                for (Expr* a : call->args) {
                    auto v = evaluate(a);
                    if (!v) return std::nullopt;
                    args.push_back(std::move(*v));
                }
                if ((args.size() != 3 && args.size() != 4) ||
                    args[0].kind != Constant::Kind::String ||
                    args[1].kind != Constant::Kind::String || args[1].stringValue.empty() ||
                    args[2].kind != Constant::Kind::String ||
                    (args.size() == 4 && !args[3].numeric())) {
                    error(call->loc, "script.param.repeat",
                          ".repeat() takes a name, patch key, group and optional numeric default",
                          example);
                    return std::nullopt;
                }
                Constant c;
                c.kind = Constant::Kind::Spec;
                c.repeated = true;
                c.spec = it->repeated(args[0].stringValue, args[1].stringValue, args[2].stringValue,
                                      args.size() == 4 ? args[3].asDouble() : it->def);
                return c;
            }
            auto base = evaluate(m->object);
            if (!base) return std::nullopt;
            if (base->kind == Constant::Kind::Port) {
                Constant c = *base;
                std::optional<Constant> arg;
                if (call->args.size() == 1) arg = evaluate(call->args[0]);
                const std::string& mod = m->member;
                if (!arg ||
                    (mod == "normal" ? !arg->numeric() : arg->kind != Constant::Kind::String) ||
                    (mod != "normal" && mod != "help" && mod != "in" && mod != "withKey")) {
                    error(call->loc, "script.module.port_modifier",
                          "a port takes help(text), in(group), withKey(key) or normal(value)",
                          "audioIn(\"In\").help(\"Audio to process.\").normal(0)");
                    return std::nullopt;
                }
                if (mod == "normal")
                    c.port.normal = arg->asDouble();
                else if (mod == "help")
                    c.port.description = arg->stringValue;
                else if (mod == "in")
                    c.port.group = arg->stringValue;
                else
                    c.port.key = arg->stringValue;
                return c;
            }
            if (base->kind == Constant::Kind::File) {
                Constant c = *base;
                std::optional<Constant> arg;
                if (call->args.size() == 1) arg = evaluate(call->args[0]);
                if (m->member != "help" && m->member != "withKey" && m->member != "withDefault") {
                    error(call->loc, "script.file.modifier",
                          "'." + m->member +
                              "()' is a parameter's; a file takes .help(), .withKey() and "
                              ".withDefault()",
                          "audioFile(\"Sample\").help(\"...\")");
                    return std::nullopt;
                }
                if (!arg || arg->kind != Constant::Kind::String) {
                    error(call->loc, "script.file.modifier",
                          "." + m->member + "() takes text in quotes",
                          "." + m->member + "(\"...\")");
                    return std::nullopt;
                }
                if (m->member == "withDefault") {
                    if (!script::detail::factoryFileName(arg->stringValue)) {
                        error(call->args[0]->loc, "script.file.default",
                              "a file's default is one of the plugin's factory files, "
                              "\"factory:<name>\"",
                              ".withDefault(\"factory:pad.flac\"): a file the plugin's product "
                              "lists in PRODUCT_ASSETS");
                        return std::nullopt;
                    }
                    c.file.def = arg->stringValue;
                    return c;
                }
                (m->member == "help" ? c.file.description : c.file.key) = arg->stringValue;
                return c;
            }
            if (base->kind == Constant::Kind::Source) {
                Constant c = *base;
                if (m->member == "unipolar") {
                    if (!call->args.empty()) {
                        error(call->loc, "script.source.modifier", ".unipolar() takes nothing",
                              "voiceSource(\"Env 2\").unipolar()");
                        return std::nullopt;
                    }
                    c.source.bipolar = false;
                    return c;
                }
                std::optional<Constant> arg;
                if (call->args.size() == 1) arg = evaluate(call->args[0]);
                if (m->member != "help" && m->member != "withKey") {
                    error(call->loc, "script.source.modifier",
                          "a source has no modifier '." + m->member +
                              "()': it takes .unipolar(), .help() and .withKey()",
                          "voiceSource(\"LFO 1\").help(\"...\")");
                    return std::nullopt;
                }
                if (!arg || arg->kind != Constant::Kind::String) {
                    error(call->loc, "script.source.modifier",
                          "." + m->member + "() takes text in quotes",
                          "." + m->member + "(\"...\")");
                    return std::nullopt;
                }
                (m->member == "help" ? c.source.description : c.source.key) = arg->stringValue;
                return c;
            }
            if (base->kind != Constant::Kind::Spec) {
                error(call->loc, "script.param.modifier",
                      "'." + m->member + "()' applies to a parameter's description",
                      "chain it onto the factory: decibels(\"Gain\", -24, 24, 0)." + m->member +
                          "(...)");
                return std::nullopt;
            }
            Constant c = *base;
            ParamModel& p = c.spec;
            if (m->member == "activeAbove" || m->member == "activeBelow") {
                // The number it depends on is a member, not a constant.
                const std::string example = "." + m->member + "(voices, 1)";
                std::optional<Constant> bound;
                if (call->args.size() == 2) bound = evaluate(call->args[1]);
                if (call->args.size() != 2 || paramMember(call->args[0]).empty()) {
                    error(call->loc, "script.param.active",
                          "." + m->member + "() names a number of this plugin and a value",
                          example);
                    return std::nullopt;
                }
                if (!bound) return std::nullopt;
                if (!bound->numeric() || bound->kind == Constant::Kind::Bool ||
                    !std::isfinite(bound->asDouble())) {
                    error(call->args[1]->loc, "script.param.active",
                          "." + m->member + "() takes a finite constant number",
                          example + ", in the parameter's unit (a percent as 30)");
                    return std::nullopt;
                }
                Constant::Condition condition;
                condition.member = paramMember(call->args[0]);
                condition.numeric = true;
                condition.below = m->member == "activeBelow";
                condition.bound = bound->asDouble();
                condition.loc = call->args[0]->loc;
                c.conditions.push_back(std::move(condition));
                return c;
            }
            if (m->member == "activeWhen" || m->member == "activeUnless") {
                // The parameter it depends on is a member, not a constant.
                const std::string example = "." + m->member + "(bandOn), or ." + m->member +
                                            "(shape, {\"Bell\", \"Shelf\"})";
                if (call->args.empty() || call->args.size() > 2 ||
                    paramMember(call->args[0]).empty()) {
                    error(call->loc, "script.param.active",
                          "." + m->member + "() names a toggle or a choice of this plugin",
                          example);
                    return std::nullopt;
                }
                Constant::Condition condition;
                condition.member = paramMember(call->args[0]);
                condition.unless = m->member == "activeUnless";
                condition.loc = call->args[0]->loc;
                if (call->args.size() == 2) {
                    auto options = evaluate(call->args[1]);
                    if (!options) return std::nullopt;
                    bool text = options->kind == Constant::Kind::List && !options->list.empty();
                    for (const Constant& o : options->list)
                        text = text && o.kind == Constant::Kind::String;
                    if (!text) {
                        error(call->args[1]->loc, "script.param.active",
                              "." + m->member + "()'s options are a list of the choice's labels",
                              example);
                        return std::nullopt;
                    }
                    for (const Constant& o : options->list)
                        condition.options.push_back(o.stringValue);
                    condition.listed = true;
                }
                c.conditions.push_back(std::move(condition));
                return c;
            }
            if (c.repeated && m->member != "withId") {
                error(call->loc, "script.param.repeat",
                      "only activity conditions and .withId() can follow .repeat()",
                      "set the shared options on the original parameter");
                return std::nullopt;
            }
            std::vector<Constant> args;
            for (Expr* a : call->args) {
                auto v = evaluate(a);
                if (!v) return std::nullopt;
                args.push_back(*v);
            }
            auto text = [&](size_t i) -> std::optional<std::string> {
                if (i < args.size() && args[i].kind == Constant::Kind::String)
                    return args[i].stringValue;
                error(call->loc, "script.param.modifier",
                      "." + m->member + "() takes text in quotes", "." + m->member + "(\"...\")");
                return std::nullopt;
            };
            auto number = [&](size_t i) -> std::optional<double> {
                if (i < args.size() && args[i].numeric()) return args[i].asDouble();
                error(call->loc, "script.param.modifier",
                      "." + m->member + "() takes a constant number",
                      "." + m->member + "(20), with a literal or a constexpr constant");
                return std::nullopt;
            };
            const std::string& mod = m->member;
            const bool flag = mod == "modulated" || mod == "polyModulated" || mod == "offAtMin" ||
                              mod == "meter" || mod == "notAutomatable" || mod == "restarts";
            const bool single = mod == "in" || mod == "help" || mod == "withKey" ||
                                mod == "withId" || mod == "smoothed" || mod == "role" ||
                                mod == "keys";
            if ((flag && !args.empty()) || (single && args.size() != 1) ||
                (mod == "curved" && (args.empty() || args.size() > 2)) ||
                (mod == "routeRange" && args.size() != 2)) {
                error(call->loc, "script.param.modifier",
                      "." + mod + "() has the wrong number of arguments",
                      flag                  ? "write ." + mod + "() without arguments"
                      : mod == "curved"     ? ".curved(Curve::Log), or .curved(Curve::Pow, 3)"
                      : mod == "routeRange" ? ".routeRange(-4800, 4800)"
                                            : "give ." + mod + "() exactly one argument");
                return std::nullopt;
            }
            if (mod == "in") {
                auto t = text(0);
                if (!t) return std::nullopt;
                p.group = *t;
            } else if (mod == "help") {
                auto t = text(0);
                if (!t) return std::nullopt;
                p.description = *t;
            } else if (mod == "withKey") {
                auto t = text(0);
                if (!t) return std::nullopt;
                p.key = *t;
            } else if (mod == "withId") {
                auto v = number(0);
                if (!v) return std::nullopt;
                if (*v < 1 || *v > 4294967294.0 || *v != std::floor(*v)) {
                    error(call->loc, "script.param.id",
                          "a parameter id is a whole number from 1 to 4294967294", ".withId(7)");
                    return std::nullopt;
                }
                p.id = static_cast<std::uint32_t>(*v);
            } else if (mod == "smoothed") {
                auto v = number(0);
                if (!v) return std::nullopt;
                p.smoothingMs = *v;
            } else if (mod == "modulated") {
                p.modulatable = true;
            } else if (mod == "polyModulated") {
                p.modulatable = true;
                p.polyModulatable = true;
            } else if (mod == "offAtMin") {
                p.offAtMinimum = true;
            } else if (mod == "meter") {
                p.output = true;
                p.automatable = false;
            } else if (mod == "notAutomatable") {
                p.automatable = false;
            } else if (mod == "restarts") {
                p.restarts = true;
                p.automatable = false;
            } else if (mod == "role") {
                if (args.size() != 1 || args[0].kind != Constant::Kind::List) {
                    error(call->loc, "script.param.modifier",
                          ".role() takes a list: .role({\"level\"})", ".role({\"level\"})");
                    return std::nullopt;
                }
                for (const Constant& r : args[0].list) {
                    if (r.kind != Constant::Kind::String) {
                        error(call->loc, "script.param.modifier", ".role(): each role is text",
                              ".role({\"level\", \"time\"})");
                        return std::nullopt;
                    }
                    p.roles.push_back(r.stringValue);
                }
            } else if (mod == "keys") {
                if (args[0].kind != Constant::Kind::List) {
                    error(call->loc, "script.param.modifier",
                          ".keys() takes a list, a key for each choice",
                          ".keys({\"db12\", \"db24\"})");
                    return std::nullopt;
                }
                for (const Constant& k : args[0].list) {
                    if (k.kind != Constant::Kind::String) {
                        error(call->loc, "script.param.modifier", ".keys(): each key is text",
                              ".keys({\"db12\", \"db24\"})");
                        return std::nullopt;
                    }
                    p.choiceKeys.push_back(k.stringValue);
                }
            } else if (mod == "routeRange") {
                auto lo = number(0);
                auto hi = number(1);
                if (!lo || !hi) return std::nullopt;
                if (!(*lo < *hi)) {
                    error(call->loc, "script.param.modifier",
                          ".routeRange() takes the lowest value routes may reach, then the "
                          "highest",
                          ".routeRange(-4800, 4800)");
                    return std::nullopt;
                }
                p.routeMin = *lo;
                p.routeMax = *hi;
            } else if (mod == "curved") {
                if (args.empty() || args[0].builtinEnum != "Curve") {
                    error(call->loc, "script.param.modifier",
                          ".curved() takes Curve::Linear, Curve::Log or Curve::Pow",
                          ".curved(Curve::Log), or .curved(Curve::Pow, 3)");
                    return std::nullopt;
                }
                p.curve = static_cast<ParamModel::Curve>(args[0].intValue);
                p.curveK = 1.0;
                if (args.size() > 1) {
                    auto k = number(1);
                    if (!k) return std::nullopt;
                    p.curveK = *k;
                }
            } else {
                error(m->loc, "script.param.modifier",
                      "a parameter has no modifier '." + mod + "()'",
                      "the modifiers are .in(group), .help(text), .smoothed(ms), .modulated(), "
                      ".polyModulated(), .offAtMin(), "
                      ".meter(), .notAutomatable(), .restarts(), .role({...}), .keys({...}), "
                      ".curved(Curve::..., k), .activeWhen(...), .activeUnless(...), "
                      ".activeAbove(...), .activeBelow(...), .routeRange(min, max), "
                      ".withKey(key), .withId(n)");
                return std::nullopt;
            }
            return c;
        }
    }
    // Curve::Log, Unit::Bpm and the like, inside parameter declarations.
    if (e->kind == ExprKind::Name) {
        auto* n = static_cast<NameExpr*>(e);
        static const std::map<std::string, std::vector<std::string>> builtinEnums = {
            {"Curve", {"Linear", "Log", "Pow"}},
            {"Unit",
             {"None", "Decibels", "Hertz", "Milliseconds", "Percent", "Ratio", "Semitones", "Cents",
              "Octaves", "Degrees", "Bpm", "Samples", "Meters"}}};
        const auto known = n->path.size() == 2 ? builtinEnums.find(n->path[0]) : builtinEnums.end();
        if (known != builtinEnums.end()) {
            const auto& names = known->second;
            const auto at = std::find(names.begin(), names.end(), n->path[1]);
            if (at == names.end()) {
                std::string all;
                for (const auto& v : names)
                    all += (all.empty() ? "" : ", ") + known->first + "::" + v;
                error(n->loc, known->first == "Curve" ? "script.param.curve" : "script.param.unit",
                      known->first + " has no '" + n->path[1] + "'", "one of " + all);
                return std::nullopt;
            }
            Constant c;
            c.kind = Constant::Kind::Enum;
            c.intValue = at - names.begin();
            c.builtinEnum = known->first;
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
    Constant c;
    const Type* t = checked->type();
    if (t->kind == TypeKind::Enum) {
        c.kind = Constant::Kind::Enum;
        c.intValue = checked->constInt;
        c.enumType = t;
    } else if (t->kind == TypeKind::Bool) {
        c.kind = Constant::Kind::Bool;
        c.boolValue = checked->constInt != 0;
    } else if (t->kind == TypeKind::Int) {
        c.kind = Constant::Kind::Int;
        c.intValue = checked->constInt;
    } else {
        c = num(checked->constValue);
    }
    return c;
}

}  // namespace supple::scriptc
