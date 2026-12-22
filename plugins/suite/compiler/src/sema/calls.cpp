// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Calls: script functions, runtime functions and methods, and the text formats.
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "sema.h"

namespace supple::scriptc {

std::vector<Expr*> Sema::callArguments(CallExpr* c, const std::vector<QualType>& params,
                                       const std::vector<Expr*>& defaults,
                                       const std::string& what) {
    std::vector<Expr*> out;
    const size_t required = [&] {
        size_t r = params.size();
        while (r > 0 && r - 1 < defaults.size() && defaults[r - 1]) --r;
        return r;
    }();
    if (c->args.size() < required || c->args.size() > params.size()) {
        error(
            c->loc, "script.call.arguments",
            what + " takes " +
                (required == params.size()
                     ? std::to_string(params.size())
                     : std::to_string(required) + " to " + std::to_string(params.size())) +
                " argument" + (params.size() == 1 ? "" : "s") + ", not " +
                std::to_string(c->args.size()),
            params.empty() ? std::string("call it with none: ()") : "its parameters: " + [&] {
                std::string s;
                for (size_t i = 0; i < params.size(); ++i)
                    s += (i ? ", " : "") + typeName(params[i]);
                return s;
            }());
        return c->args;
    }
    for (size_t i = 0; i < c->args.size(); ++i)
        out.push_back(convert(c->args[i], params[i], c->args[i]->loc,
                              "argument " + std::to_string(i + 1) + " of " + what));
    return out;
}

Expr* Sema::checkCall(CallExpr* c) {
    const auto* target = c->callee;
    if ((target->kind == ExprKind::Name &&
         static_cast<const NameExpr*>(target)->path.back() == "factoryPatches") ||
        (target->kind == ExprKind::Member &&
         static_cast<const MemberExpr*>(target)->member == "factoryPatches")) {
        error(c->loc, "script.patch.context",
              "factoryPatches() is metadata, not an executable hook",
              "declare its patches once; never call factoryPatches() from script code");
        return c;
    }
    for (Expr*& a : c->args)
        if (a->kind != ExprKind::InitList)
            a = check(a);
        else
            a->qt = QualType{b_.initListType(), false, false};
    Expr* callee = c->callee;
    std::string calleeName;

    // A member call: object.method(args). (this->method arrives here as a
    // plain name: check() rewrote it.)
    if (callee->kind == ExprKind::Member) {
        {
            auto* m = static_cast<MemberExpr*>(callee);
            c->callee = m;
            calleeName = m->member;
            const Type* ot = m->object->type();
            if (!ot) return c;
            if (m->ref == RefKind::Method) {
                FunctionDecl* f = m->method;
                c->function = f;
                c->object = m->object;
                if (f->isConst == false && m->object->qt.isConst)
                    error(c->loc, "script.call.const",
                          "calling " + f->name + "(), which changes " + ot->name +
                              ", on something read-only",
                          "declare " + f->name + "() const if it changes nothing");
                if (!m->object->lvalue)
                    error(c->loc, "script.type.temporary",
                          "calling a member function on a temporary value",
                          "store the value in a variable first, then call it");
                std::vector<QualType> params;
                std::vector<Expr*> defaults;
                for (VarDecl* p : f->params) {
                    params.push_back(p->qt);
                    defaults.push_back(p->init);
                }
                c->args = callArguments(c, params, defaults, ot->name + "::" + f->name + "()");
                c->qt = f->resultType;
                c->lvalue = f->resultType.isRef;
                c->qt.isRef = false;
                if (fn_) fn_->calls.push_back(f);
                return c;
            }
            if (m->ref == RefKind::BuiltinMethod &&
                (ot->kind == TypeKind::Array || ot->kind == TypeKind::Buffer)) {
                c->object = m->object;
                if (m->member == "size") {
                    if (!c->args.empty())
                        error(c->loc, "script.call.arguments", "size() takes no arguments",
                              "write size()");
                    c->qt = QualType{b_.intType(), false, false};
                    if (ot->kind == TypeKind::Array) {
                        // size() is static constexpr, but C++ still evaluates
                        // its object expression. In particular, subscripting
                        // calls non-constexpr operator[] and may change an index.
                        Expr* object = m->object;
                        while (object->kind == ExprKind::Member)
                            object = static_cast<MemberExpr*>(object)->object;
                        c->constant =
                            object->kind == ExprKind::Name || object->kind == ExprKind::This;
                        c->constInt = ot->count;
                        c->constValue = ot->count;
                    }
                    return c;
                }
                if (m->member == "fill") {
                    if (c->args.size() != 1) {
                        error(c->loc, "script.call.arguments", "fill() takes one value",
                              "fill(0.0)");
                        return c;
                    }
                    if (m->object->qt.isConst)
                        error(c->loc, "script.call.const", "fill() on something read-only",
                              "fill a member or variable that is not const");
                    if (!copyable(ot->element))
                        error(c->loc, "script.type.copy",
                              "fill() would copy " + ot->element->name + ", which holds memory",
                              "set each element in a loop instead");
                    c->args[0] = convert(c->args[0], QualType{ot->element, true, true},
                                         c->args[0]->loc, "fill()");
                    c->qt = QualType{b_.voidType(), false, false};
                    return c;
                }
                if (m->member == "resize") {
                    if (c->args.size() != 1) {
                        error(c->loc, "script.call.arguments", "resize() takes the new size",
                              "resize(n), in prepare()");
                        return c;
                    }
                    if (m->object->qt.isConst)
                        error(c->loc, "script.call.const", "resize() on something read-only",
                              "resize a member that is not const, in prepare()");
                    c->args[0] = convert(c->args[0], QualType{b_.intType(), false, false},
                                         c->args[0]->loc, "resize()");
                    c->qt = QualType{b_.voidType(), false, false};
                    return c;
                }
            }
            if (m->ref == RefKind::BuiltinMethod && ot->kind == TypeKind::Object) {
                // Overloads of a runtime method (Editor's file()): by arity,
                // then the one whose parameters the arguments fit best.
                const BuiltinMethod* chosen = nullptr;
                std::vector<ConversionRank> chosenRanks;
                for (const BuiltinMethod* bm : m->builtinMethods) {
                    if (bm->params.size() != c->args.size()) continue;
                    std::vector<ConversionRank> ranks;
                    bool viable = true;
                    for (size_t i = 0; i < c->args.size(); ++i) {
                        ranks.push_back(rank(c->args[i], bm->params[i]));
                        viable = viable && ranks.back().rank != ConversionRank::NotViable;
                    }
                    if (!chosen ||
                        (viable && (chosenRanks.empty() || better(ranks, chosenRanks)))) {
                        chosen = bm;
                        chosenRanks = viable ? ranks : std::vector<ConversionRank>{};
                    }
                }
                if (!chosen) {
                    const BuiltinMethod* any = m->builtinMethods.front();
                    error(c->loc, "script.call.arguments",
                          ot->name + "::" + any->name + " takes " +
                              std::to_string(any->params.size()) + " argument" +
                              (any->params.size() == 1 ? "" : "s") + ", not " +
                              std::to_string(c->args.size()),
                          any->doc);
                    return c;
                }
                c->builtinMethod = chosen;
                if (chosen->owner == b_.param() && chosen->name == "at" && c->args.size() == 2 &&
                    out_.plugin.kind != PluginKind::Module)
                    error(c->loc, "script.plugin.param_channel",
                          "at(i, c) is a module's polyphonic value",
                          "use at(i) for a plugin parameter");
                if (chosen->owner == b_.cls("Panel") && out_.plugin.kind != PluginKind::Module)
                    error(c->loc, "script.plugin.panel", "Panel belongs to modules",
                          "use editor(Editor& e) for a plugin's controls");
                c->object = m->object;
                if (!chosen->isConst && m->object->qt.isConst)
                    error(c->loc, "script.call.const",
                          "calling " + chosen->name + "(), which changes the " + ot->name +
                              ", on something read-only",
                          "call it on a member or variable that is not const");
                if (!m->object->lvalue && !chosen->isConst)
                    error(c->loc, "script.type.temporary",
                          "calling " + chosen->name + "() on a temporary value",
                          "store it in a variable first, then call " + chosen->name + "()");
                c->args =
                    callArguments(c, chosen->params, {}, ot->name + "::" + chosen->name + "()");
                // A transform's size is checked again at run time; a constant
                // one is checked here, where the script can still be fixed.
                if (chosen->owner == b_.cls("Fft") && chosen->name == "prepare" &&
                    c->args.size() == 1) {
                    std::int64_t size = 0;
                    if (constantInt(c->args[0], size) &&
                        (size < 16 || size > 65536 || (size & (size - 1)) != 0))
                        error(c->args[0]->loc, "script.call.fft_size",
                              "an Fft's size is a power of two from 16 to 65536, not " +
                                  std::to_string(size),
                              "prepare(1024), or another power of two such as 512 or 2048");
                }
                c->qt = chosen->result;
                c->qt.isRef = false;
                return c;
            }
            if (m->ref == RefKind::BuiltinField) {
                error(c->loc, "script.call.not_function",
                      "'" + m->member + "' is a value, not a function",
                      "write " + m->member + " without ()");
                return c;
            }
            if (m->ref == RefKind::Field) {
                error(c->loc, "script.call.not_function",
                      "'" + m->member + "' is a member, not a function",
                      "drop the (): " + m->member);
                return c;
            }
            return c;
        }
    }

    if (callee->kind == ExprKind::Name) {
        auto* n = static_cast<NameExpr*>(callee);
        c->callee = n;
        calleeName = n->path.back();
        switch (n->ref) {
            case RefKind::Function:
            case RefKind::Method: {
                FunctionDecl* f = n->function;
                c->function = f;
                if (n->ref == RefKind::Method) {
                    c->implicitThis = true;
                    if (fn_ && fn_->isConst && !f->isConst)
                        error(c->loc, "script.call.const",
                              "calling " + f->name +
                                  "(), which changes members, from a const member function",
                              "declare " + f->name + "() const if it changes nothing");
                }
                std::vector<QualType> params;
                std::vector<Expr*> defaults;
                for (VarDecl* p : f->params) {
                    params.push_back(p->qt);
                    defaults.push_back(p->init);
                }
                c->args = callArguments(c, params, defaults, f->name + "()");
                c->qt = f->resultType;
                c->lvalue = f->resultType.isRef;
                c->qt.isRef = false;
                if (fn_) fn_->calls.push_back(f);
                static const std::set<std::string> hooks = {
                    "prepare",   "update", "process", "startVoice", "releaseVoice",
                    "stopVoice", "draw",   "editor",  "pointer"};
                if (hooks.count(f->name) ||
                    (f->name == "panel" && self_ && self_->base == PluginKind::Module)) {
                    if (self_ && self_->base != PluginKind::None && f->owner == self_)
                        error(c->loc, "script.call.hook",
                              f->name + "() is called by the runtime, not by the script",
                              f->name == "prepare"
                                  ? "the runtime calls prepare() itself; put the shared work in a "
                                    "member function"
                                  : "move the shared work into a member function both can call");
                }
                return c;
            }
            case RefKind::BuiltinMethod: {
                // A plugin base method: sampleRate() and friends (intrinsics),
                // and an instrument's voice methods. Of overloads (trace()),
                // the one taking as many arguments as the call gives.
                const BuiltinMethod* named = nullptr;
                for (const auto& bm : b_.pluginBase()->methods)
                    if (bm.name == calleeName &&
                        (!named || (named->params.size() != c->args.size() &&
                                    bm.params.size() == c->args.size())))
                        named = &bm;
                if (named) {
                    const BuiltinMethod& bm = *named;
                    c->builtinMethod = &bm;
                    c->implicitThis = true;
                    if (bm.module && self_ && self_->base != PluginKind::Module)
                        error(
                            c->loc, "script.plugin.module", calleeName + "() belongs to modules",
                            "a plugin reads transport from io.transport and seeds its own Random");
                    if (self_ && self_->base == PluginKind::Module &&
                        (bm.instrument || calleeName == "setLatency" || calleeName == "setTail"))
                        error(c->loc,
                              bm.instrument                ? "script.module.voice"
                              : calleeName == "setLatency" ? "script.module.latency"
                                                           : "script.module.tail",
                              calleeName + "() is not a module method",
                              "modules use polyphonic pitch/gate cables and a fixed grid without "
                              "latency or tail reporting");
                    else if (bm.instrument && self_ && self_->base != PluginKind::Instrument)
                        error(c->loc, "script.plugin.instrument",
                              calleeName + "() is an instrument's, and " + self_->name +
                                  " has no voices",
                              "derive from Instrument to play notes: struct Synth : "
                              "Instrument { ... }");
                    if (fn_ && fn_->isConst && !bm.isConst)
                        error(c->loc, "script.call.const",
                              "calling " + calleeName + "() from a const member function",
                              "drop the const from the member function");
                    c->args = callArguments(c, bm.params, {}, calleeName + "()");
                    c->qt = bm.result;
                    if (calleeName == "trace") checkTrace(c);
                    return c;
                }
                return c;
            }
            case RefKind::Builtin: {
                if (n->builtins.empty()) {
                    error(c->loc, "script.call.not_function",
                          "'" + calleeName + "' is a value, not a function",
                          "drop the (): " + calleeName);
                    return c;
                }
                // Overload resolution among the runtime's functions.
                const BuiltinFunction* best = nullptr;
                std::vector<ConversionRank> bestRanks;
                std::vector<const BuiltinFunction*> tied;
                std::vector<const BuiltinFunction*> viable;
                for (const BuiltinFunction* f : n->builtins) {
                    if (f->params.size() != c->args.size()) continue;
                    std::vector<ConversionRank> ranks;
                    bool ok = true;
                    for (size_t i = 0; i < c->args.size(); ++i) {
                        ranks.push_back(rank(c->args[i], f->params[i]));
                        ok = ok && ranks.back().rank != ConversionRank::NotViable;
                    }
                    if (!ok) continue;
                    viable.push_back(f);
                    if (!best || better(ranks, bestRanks)) {
                        best = f;
                        bestRanks = ranks;
                    }
                }
                // Ambiguity: another viable candidate the best does not beat.
                for (const BuiltinFunction* f : viable) {
                    if (f == best) continue;
                    std::vector<ConversionRank> ranks;
                    for (size_t i = 0; i < c->args.size(); ++i)
                        ranks.push_back(rank(c->args[i], f->params[i]));
                    if (!better(bestRanks, ranks)) tied.push_back(f);
                }
                auto signatureOf = [&](const BuiltinFunction* f) {
                    std::string s = f->result.type->name + " " + f->name + "(";
                    for (size_t i = 0; i < f->params.size(); ++i)
                        s += (i ? ", " : "") + typeName(f->params[i]);
                    return s + ")";
                };
                std::string argTypes;
                for (size_t i = 0; i < c->args.size(); ++i)
                    argTypes += (i ? ", " : "") +
                                (c->args[i]->type() ? c->args[i]->type()->name : std::string("?"));
                if (!best) {
                    std::string cands;
                    for (const BuiltinFunction* f : n->builtins)
                        cands += (cands.empty() ? "" : "; ") + signatureOf(f);
                    error(c->loc, "script.call.no_match",
                          "no " + calleeName + " takes (" + argTypes + ")",
                          "the runtime has: " + cands);
                    return c;
                }
                if (!tied.empty()) {
                    std::string cands = signatureOf(best);
                    for (const BuiltinFunction* f : tied) cands += " and " + signatureOf(f);
                    std::string fix =
                        calleeName == "min" || calleeName == "max" || calleeName == "clamp"
                            ? "give every argument the same type: 0.5 for doubles, double(i) for "
                              "an int"
                            : "convert the arguments so one matches exactly: 1.0 rather than 1";
                    error(
                        c->loc, "script.call.ambiguous",
                        calleeName + "(" + argTypes + ") is ambiguous in C++: it could be " + cands,
                        fix);
                    return c;
                }
                c->builtin = best;
                n->builtin = best;
                c->args = callArguments(c, best->params, {}, calleeName + "()");
                c->qt = best->result;
                if (calleeName == "format") checkFormat(c);
                // Constant folding of a few pure intrinsics keeps size
                // expressions constant: max(1, kVoices).
                return c;
            }
            case RefKind::Type: {
                error(c->loc, "script.unsupported.constructor_call",
                      "'" + calleeName + "(...)' would construct " + calleeName +
                          "; the subset has no constructors",
                      "declare a variable and set its members, or use braces: " + calleeName +
                          "{...}");
                return c;
            }
            case RefKind::Local:
            case RefKind::Field:
            case RefKind::Global:
            case RefKind::StaticConst:
                error(c->loc, "script.call.not_function",
                      "'" + calleeName + "' is a value, not a function",
                      "drop the (): " + calleeName);
                return c;
            default:
                return c;
        }
    }
    error(c->loc, "script.call.callee", "this cannot be called",
          "call a function by its name: f(x)");
    return c;
}

// trace(name, value[, i]): a literal name, short enough to keep whole, and
// no more names than a trace keeps, so a host can tell the traces apart and
// none is dropped while the plugin runs.
void Sema::checkTrace(CallExpr* c) {
    Expr* name = c->args.empty() ? nullptr : c->args[0];
    while (name && name->kind == ExprKind::Cast) name = static_cast<CastExpr*>(name)->operand;
    if (!name || name->kind != ExprKind::StringLit) {
        error(c->loc, "script.trace.name", "trace()'s name is a string literal",
              "trace(\"envelope\", env)");
        return;
    }
    const std::string& text = static_cast<StringLitExpr*>(name)->value;
    if (text.empty() || text.size() > 47)
        error(name->loc, "script.trace.name",
              text.empty() ? "trace()'s name is empty"
                           : "trace()'s name is " + std::to_string(text.size()) +
                                 " characters; at most 47 are kept",
              "name it in a word or two: trace(\"gain\", g)");
    else if (traceNames_.insert(text).second && traceNames_.size() > 16)
        error(name->loc, "script.trace.names",
              "\"" + text + "\" is the seventeenth name given to trace(); a trace keeps 16",
              "trace fewer values at once, or reuse a name");
}

// format(pattern, values...): a literal pattern whose conversions are the
// runtime's (numbers only), one per value, so what the script asks for is
// what it gets in the JIT and in C++ alike.
void Sema::checkFormat(CallExpr* c) {
    Expr* pattern = c->args.empty() ? nullptr : c->args[0];
    while (pattern && pattern->kind == ExprKind::Cast)
        pattern = static_cast<CastExpr*>(pattern)->operand;
    if (!pattern || pattern->kind != ExprKind::StringLit) {
        error(c->loc, "script.format.pattern", "format()'s pattern is a string literal",
              "format(\"%.1f dB\", level)");
        return;
    }
    const std::string& text = static_cast<StringLitExpr*>(pattern)->value;
    int conversions = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') continue;
        if (i + 1 < text.size() && text[i + 1] == '%') {
            ++i;
            continue;
        }
        size_t j = i + 1;
        while (j < text.size() &&
               std::string("-+ #0123456789.lh").find(text[j]) != std::string::npos)
            ++j;
        const char letter = j < text.size() ? text[j] : '\0';
        if (std::string("dixXfFeEgG").find(letter) == std::string::npos || letter == '\0') {
            error(pattern->loc, "script.format.conversion",
                  letter == 's'
                      ? "format() places numbers; %s is not one of its conversions"
                      : "'" + text.substr(i, j - i + 1) + "' is not one of format()'s conversions",
                  letter == 's'
                      ? "draw text with fillText, and the number beside it with format(\"%.1f\", x)"
                      : "use %d, %f, %e, %g or %x, with flags, width and precision: %6.2f");
            return;
        }
        ++conversions;
        i = j;
    }
    const int values = static_cast<int>(c->args.size()) - 1;
    if (conversions != values)
        error(c->loc, "script.format.count",
              "the pattern has " + std::to_string(conversions) + " conversion" +
                  (conversions == 1 ? "" : "s") + " for " + std::to_string(values) + " value" +
                  (values == 1 ? "" : "s"),
              "give one value per %: format(\"%.0f Hz, %.1f dB\", freq, gain)");
}

}  // namespace supple::scriptc
