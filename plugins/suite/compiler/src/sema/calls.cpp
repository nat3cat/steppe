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
    Expr* callee = c->callee;
    const std::string* called =
        callee->kind == ExprKind::Name     ? &static_cast<NameExpr*>(callee)->path.back()
        : callee->kind == ExprKind::Member ? &static_cast<MemberExpr*>(callee)->member
                                           : nullptr;
    if (called && *called == "factoryPatches") {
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

    if (callee->kind == ExprKind::Member)
        callMember(c, static_cast<MemberExpr*>(callee));
    else if (callee->kind == ExprKind::Name)
        callName(c, static_cast<NameExpr*>(callee));
    else
        error(c->loc, "script.call.callee", "this cannot be called",
              "call a function by its name: f(x)");
    return c;
}

// object.method(args). this->method arrives as a plain name: check() rewrote it.
void Sema::callMember(CallExpr* c, MemberExpr* m) {
    const Type* ot = m->object->type();
    if (!ot) return;
    switch (m->ref) {
        case RefKind::Method:
            c->object = m->object;
            if (!m->method->isConst && m->object->qt.isConst)
                error(c->loc, "script.call.const",
                      "calling " + m->member + "(), which changes " + ot->name +
                          ", on something read-only",
                      "declare " + m->member + "() const if it changes nothing");
            if (!m->object->lvalue)
                error(c->loc, "script.type.temporary",
                      "calling a member function on a temporary value",
                      "store the value in a variable first, then call it");
            callFunction(c, m->method, ot->name + "::" + m->member + "()");
            break;
        case RefKind::BuiltinMethod:
            if (ot->kind == TypeKind::Object)
                callObjectMethod(c, m);
            else if (ot->kind == TypeKind::Array || ot->kind == TypeKind::Buffer)
                callArrayMethod(c, m);
            break;
        case RefKind::BuiltinField:
            error(c->loc, "script.call.not_function",
                  "'" + m->member + "' is a value, not a function",
                  "write " + m->member + " without ()");
            break;
        case RefKind::Field:
            error(c->loc, "script.call.not_function",
                  "'" + m->member + "' is a member, not a function", "drop the (): " + m->member);
            break;
        default:
            break;
    }
}

// A function of the script's own.
void Sema::callFunction(CallExpr* c, FunctionDecl* f, const std::string& what) {
    c->function = f;
    std::vector<QualType> params;
    std::vector<Expr*> defaults;
    for (VarDecl* p : f->params) {
        params.push_back(p->qt);
        defaults.push_back(p->init);
    }
    c->args = callArguments(c, params, defaults, what);
    c->qt = f->resultType;
    c->lvalue = f->resultType.isRef;
    c->qt.isRef = false;
    if (fn_) fn_->calls.push_back(f);
}

// size(), fill() and resize() of an Array or a Buffer.
void Sema::callArrayMethod(CallExpr* c, MemberExpr* m) {
    const Type* ot = m->object->type();
    c->object = m->object;
    if (m->member == "size") {
        if (!c->args.empty())
            error(c->loc, "script.call.arguments", "size() takes no arguments", "write size()");
        c->qt = QualType{b_.intType(), false, false};
        if (ot->kind != TypeKind::Array) return;
        // size() is static constexpr, but C++ still evaluates its object
        // expression. In particular, subscripting calls non-constexpr
        // operator[] and may change an index.
        Expr* object = m->object;
        while (object->kind == ExprKind::Member) object = static_cast<MemberExpr*>(object)->object;
        c->constant = object->kind == ExprKind::Name || object->kind == ExprKind::This;
        c->constInt = ot->count;
        c->constValue = ot->count;
        return;
    }
    const bool fill = m->member == "fill";
    if (!fill && m->member != "resize") return;
    if (c->args.size() != 1) {
        error(c->loc, "script.call.arguments",
              fill ? "fill() takes one value" : "resize() takes the new size",
              fill ? "fill(0.0)" : "resize(n), in prepare()");
        return;
    }
    if (m->object->qt.isConst)
        error(c->loc, "script.call.const", m->member + "() on something read-only",
              fill ? "fill a member or variable that is not const"
                   : "resize a member that is not const, in prepare()");
    if (fill && !copyable(ot->element))
        error(c->loc, "script.type.copy",
              "fill() would copy " + ot->element->name + ", which holds memory",
              "set each element in a loop instead");
    c->args[0] = convert(
        c->args[0], fill ? QualType{ot->element, true, true} : QualType{b_.intType(), false, false},
        c->args[0]->loc, m->member + "()");
    c->qt = QualType{b_.voidType(), false, false};
}

std::vector<ConversionRank> Sema::ranks(const CallExpr* c, const std::vector<QualType>& params,
                                        bool& viable) const {
    std::vector<ConversionRank> out;
    viable = true;
    for (std::size_t i = 0; i < c->args.size(); ++i) {
        out.push_back(rank(c->args[i], params[i]));
        viable = viable && out.back().rank != ConversionRank::NotViable;
    }
    return out;
}

// A method of a runtime class. Of overloads (Editor's file()): by arity, then
// the one whose parameters the arguments fit best.
void Sema::callObjectMethod(CallExpr* c, MemberExpr* m) {
    const Type* ot = m->object->type();
    const BuiltinMethod* chosen = nullptr;
    std::vector<ConversionRank> chosenRanks;
    for (const BuiltinMethod* bm : m->builtinMethods) {
        if (bm->params.size() != c->args.size()) continue;
        bool viable = false;
        auto fit = ranks(c, bm->params, viable);
        if (!chosen || (viable && (chosenRanks.empty() || better(fit, chosenRanks)))) {
            chosen = bm;
            chosenRanks = viable ? std::move(fit) : std::vector<ConversionRank>{};
        }
    }
    if (!chosen) {
        const BuiltinMethod* any = m->builtinMethods.front();
        error(c->loc, "script.call.arguments",
              ot->name + "::" + any->name + " takes " + std::to_string(any->params.size()) +
                  " argument" + (any->params.size() == 1 ? "" : "s") + ", not " +
                  std::to_string(c->args.size()),
              any->doc);
        return;
    }
    c->builtinMethod = chosen;
    c->object = m->object;
    const bool module = out_.plugin.kind == PluginKind::Module;
    if (!module && chosen->owner == b_.param() && chosen->name == "at" && c->args.size() == 2)
        error(c->loc, "script.plugin.param_channel", "at(i, c) is a module's polyphonic value",
              "use at(i) for a plugin parameter");
    if (!module && chosen->owner == b_.cls("Panel"))
        error(c->loc, "script.plugin.panel", "Panel belongs to modules",
              "use editor(Editor& e) for a plugin's controls");
    if (!chosen->isConst && m->object->qt.isConst)
        error(c->loc, "script.call.const",
              "calling " + chosen->name + "(), which changes the " + ot->name +
                  ", on something read-only",
              "call it on a member or variable that is not const");
    if (!m->object->lvalue && !chosen->isConst)
        error(c->loc, "script.type.temporary",
              "calling " + chosen->name + "() on a temporary value",
              "store it in a variable first, then call " + chosen->name + "()");
    c->args = callArguments(c, chosen->params, {}, ot->name + "::" + chosen->name + "()");
    // A transform's size is checked again at run time; a constant one is
    // checked here, where the script can still be fixed.
    std::int64_t size = 0;
    if (chosen->owner == b_.cls("Fft") && chosen->name == "prepare" && c->args.size() == 1 &&
        constantInt(c->args[0], size) && (size < 16 || size > 65536 || (size & (size - 1)) != 0))
        error(c->args[0]->loc, "script.call.fft_size",
              "an Fft's size is a power of two from 16 to 65536, not " + std::to_string(size),
              "prepare(1024), or another power of two such as 512 or 2048");
    c->qt = chosen->result;
    c->qt.isRef = false;
}

void Sema::callName(CallExpr* c, NameExpr* n) {
    const std::string& name = n->path.back();
    const auto notFunction = [&] {
        error(c->loc, "script.call.not_function", "'" + name + "' is a value, not a function",
              "drop the (): " + name);
    };
    switch (n->ref) {
        case RefKind::Method:
            c->implicitThis = true;
            if (fn_ && fn_->isConst && !n->function->isConst)
                error(c->loc, "script.call.const",
                      "calling " + name + "(), which changes members, from a const member function",
                      "declare " + name + "() const if it changes nothing");
            [[fallthrough]];
        case RefKind::Function:
            callFunction(c, n->function, name + "()");
            // A script may have its own values made, by update(); the other
            // hooks belong to a moment only the runtime knows.
            if (self_ && self_->base != PluginKind::None && n->function->owner == self_ &&
                name != "update" && isHook(self_->base, *n->function))
                error(c->loc, "script.call.hook",
                      name + "() is called by the runtime, not by the script",
                      name == "prepare" ? "the runtime calls prepare() itself; put the shared work "
                                          "in a member function"
                                        : "move the shared work into a member function both can "
                                          "call");
            break;
        case RefKind::BuiltinMethod:
            callPluginMethod(c, name);
            break;
        case RefKind::Builtin:
            if (n->builtins.empty())
                notFunction();
            else
                callRuntimeFunction(c, n);
            break;
        case RefKind::Type:
            error(
                c->loc, "script.unsupported.constructor_call",
                "'" + name + "(...)' would construct " + name + "; the subset has no constructors",
                "declare a variable and set its members, or use braces: " + name + "{...}");
            break;
        case RefKind::Local:
        case RefKind::Field:
        case RefKind::Global:
        case RefKind::StaticConst:
            notFunction();
            break;
        default:
            break;
    }
}

// What a plugin inherits: sampleRate() and friends, and an instrument's voice
// methods. Of overloads (trace()), the one taking as many arguments as the
// call gives.
void Sema::callPluginMethod(CallExpr* c, const std::string& name) {
    const BuiltinMethod* method = nullptr;
    for (const auto& bm : b_.pluginBase()->methods)
        if (bm.name == name && (!method || (method->params.size() != c->args.size() &&
                                            bm.params.size() == c->args.size())))
            method = &bm;
    if (!method) return;
    c->builtinMethod = method;
    c->implicitThis = true;
    const PluginKind kind = self_ ? self_->base : PluginKind::None;
    if (method->module && self_ && kind != PluginKind::Module)
        error(c->loc, "script.plugin.module", name + "() belongs to modules",
              "a plugin reads transport from io.transport and seeds its own Random");
    if (kind == PluginKind::Module &&
        (method->instrument || name == "setLatency" || name == "setTail" || name == "setSettling"))
        error(c->loc,
              method->instrument     ? "script.module.voice"
              : name == "setLatency" ? "script.module.latency"
                                     : "script.module.tail",
              name + "() is not a module method",
              name == "setLatency"
                  ? "report per-output latency with out.setLatency(samples) in prepare()"
                  : "modules use polyphonic pitch/gate cables and a fixed grid without "
                    "tail reporting");
    else if (method->instrument && self_ && kind != PluginKind::Instrument)
        error(c->loc, "script.plugin.instrument",
              name + "() is an instrument's, and " + self_->name + " has no voices",
              "derive from Instrument to play notes: struct Synth : Instrument { ... }");
    if (fn_ && fn_->isConst && !method->isConst)
        error(c->loc, "script.call.const", "calling " + name + "() from a const member function",
              "drop the const from the member function");
    c->args = callArguments(c, method->params, {}, name + "()");
    c->qt = method->result;
    if (name == "trace") checkTrace(c);
}

// One of the runtime's free functions, by C++'s overload resolution.
void Sema::callRuntimeFunction(CallExpr* c, NameExpr* n) {
    const std::string& name = n->path.back();
    struct Candidate {
        const BuiltinFunction* function;
        std::vector<ConversionRank> ranks;
    };
    std::vector<Candidate> viable;
    for (const BuiltinFunction* f : n->builtins) {
        if (f->params.size() != c->args.size()) continue;
        bool fits = false;
        auto fit = ranks(c, f->params, fits);
        if (fits) viable.push_back({f, std::move(fit)});
    }
    const Candidate* best = nullptr;
    for (const Candidate& v : viable)
        if (!best || better(v.ranks, best->ranks)) best = &v;

    const auto signature = [&](const BuiltinFunction* f) {
        std::string s = f->result.type->name + " " + f->name + "(";
        for (std::size_t i = 0; i < f->params.size(); ++i)
            s += (i ? ", " : "") + typeName(f->params[i]);
        return s + ")";
    };
    const auto given = [&] {
        std::string s = "(";
        for (std::size_t i = 0; i < c->args.size(); ++i)
            s += (i ? ", " : "") + (c->args[i]->type() ? c->args[i]->type()->name : "?");
        return s + ")";
    };
    if (!best) {
        std::string all;
        for (const BuiltinFunction* f : n->builtins)
            all += (all.empty() ? "" : "; ") + signature(f);
        error(c->loc, "script.call.no_match", "no " + name + " takes " + given(),
              "the runtime has: " + all);
        return;
    }
    std::string tied;
    for (const Candidate& v : viable)
        if (&v != best && !better(best->ranks, v.ranks)) tied += " and " + signature(v.function);
    if (!tied.empty()) {
        error(c->loc, "script.call.ambiguous",
              name + given() + " is ambiguous in C++: it could be " + signature(best->function) +
                  tied,
              name == "min" || name == "max" || name == "clamp"
                  ? "give every argument the same type: 0.5 for doubles, double(i) for an int"
                  : "convert the arguments so one matches exactly: 1.0 rather than 1");
        return;
    }
    c->builtin = n->builtin = best->function;
    c->args = callArguments(c, best->function->params, {}, name + "()");
    c->qt = best->function->result;
    if (name == "format") checkFormat(c);
    if (name == "restoreShared" && self_ && self_->base == PluginKind::Module)
        error(c->loc, "script.module.restart", "restoreShared() does nothing in a module",
              "a rack makes its modules anew, so there is nothing to restore: drop the call");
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
