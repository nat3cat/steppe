// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What a name means: C++'s lookup through locals, the struct around the code and
// its outer structs, then the file, and the order it wants declarations in.
#include <map>
#include <string>

#include "sema.h"
#include "supple/script.h"

namespace supple::scriptc {

StructDecl* Sema::findStruct(const std::string& name) const {
    for (StructDecl* s = self_; s; s = s->outer)
        for (StructDecl* n : s->nested)
            if (n->name == name) return n;
    auto it = structs_.find(name);
    return it == structs_.end() ? nullptr : it->second;
}

EnumDecl* Sema::findEnum(const std::string& name) const {
    for (StructDecl* s = self_; s; s = s->outer)
        for (EnumDecl* e : s->enums)
            if (e->name == name) return e;
    auto it = enums_.find(name);
    return it == enums_.end() ? nullptr : it->second;
}

void Sema::declareLocal(VarDecl* v) {
    if (scopes_.empty()) scopes_.emplace_back();
    auto& scope = scopes_.back();
    if (scope.count(v->name)) {
        error(v->loc, "script.name.duplicate", "'" + v->name + "' is already declared here",
              "give it another name, or assign to the existing one without the type");
        return;
    }
    if (reservedIdentifier(v->name))
        error(v->loc, "script.name.reserved", "'" + v->name + "' is reserved in C++'s headers",
              "choose another name");
    scope[v->name] = v;
    v->id = static_cast<int>(fn_->locals.size());
    fn_->locals.push_back(v);
}

// C++ finds a name only below its declaration, except the members of the
// struct around a body or initializer it reads last (InStruct's `whole`).
void Sema::declaredBefore(const Decl* d, Loc use) {
    const StructDecl* owner = d->kind == DeclKind::Struct ? static_cast<const StructDecl*>(d)->outer
                              : d->kind == DeclKind::Enum ? static_cast<const EnumDecl*>(d)->outer
                              : d->kind == DeclKind::Field ? static_cast<const FieldDecl*>(d)->owner
                                                           : nullptr;
    for (const StructDecl* s = whole_ && owner ? self_ : nullptr; s; s = s->outer)
        if (s == owner) return;
    if (use.line == 0 || d->loc.line < use.line ||
        (d->loc.line == use.line && d->loc.column <= use.column))
        return;
    error(use, "script.name.order", "'" + d->name + "' is used above its declaration",
          "move " + d->name + " above the code that uses it, as C++ needs");
}

VarDecl* Sema::lookupLocal(const std::string& name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto f = it->find(name);
        if (f != it->end()) return f->second;
    }
    return nullptr;
}

FieldDecl* findField(StructDecl* s, const std::string& name) {
    for (FieldDecl* f : s->fields)
        if (f->name == name) return f;
    return nullptr;
}

FunctionDecl* findMethod(StructDecl* s, const std::string& name) {
    for (FunctionDecl* f : s->methods)
        if (f->name == name) return f;
    return nullptr;
}

// Finds `name` among the members of the struct whose names are in scope: its
// fields, its functions, then its plugin base's functions.
bool Sema::ownMember(NameExpr* n, const std::string& name) {
    if (FieldDecl* f = findField(self_, name)) {
        n->field = f;
        if (f->isStatic) {
            declaredBefore(f, n->loc);
            n->ref = RefKind::StaticConst;
            setConstant(n, f);
            return true;
        }
        n->ref = RefKind::Field;
        n->qt = QualType{f->qt.type, f->qt.isConst || (fn_ && fn_->isConst), false};
        n->lvalue = true;
        return true;
    }
    if (FunctionDecl* m = findMethod(self_, name)) {
        n->ref = RefKind::Method;
        n->function = m;
        return true;
    }
    if (self_->base == PluginKind::None) return false;
    for (const BuiltinMethod& m : b_.pluginBase()->methods)
        if (m.name == name) {
            n->ref = RefKind::BuiltinMethod;  // checkCall resolves it
            return true;
        }
    return false;
}

Expr* Sema::checkName(NameExpr* n) {
    const std::string& first = n->path[0];
    if (n->path.size() == 1) {
        if (declaring_ && first == declaring_->name) {
            error(
                n->loc, "script.name.self",
                "'" + first +
                    "' in its own initializer is the new variable, which has no value yet (as "
                    "in C++), not the '" +
                    first + "' outside",
                "give the new variable another name: double " + first + "Now = " + first + " ...;");
            return n;
        }
        if (VarDecl* v = lookupLocal(first)) {
            n->ref = RefKind::Local;
            n->var = v;
            n->qt = v->qt;
            n->qt.isRef = false;
            n->lvalue = true;
            if (v->qt.isConst && v->init && v->init->constant && v->qt.type &&
                v->qt.type->isScalar() && !v->isParam) {
                n->constant = true;
                n->constValue = v->init->constValue;
                n->constInt = v->init->constInt;
            }
            return n;
        }
        if (self_ && ownMember(n, first)) return n;
        // An enclosing struct's constants. Its other members need an object.
        for (StructDecl* s = self_ ? self_->outer : nullptr; s; s = s->outer) {
            FieldDecl* f = findField(s, first);
            if (f && f->isStatic) {
                declaredBefore(f, n->loc);
                n->ref = RefKind::StaticConst;
                n->field = f;
                setConstant(n, f);
                return n;
            }
            if (f || findMethod(s, first)) {
                error(n->loc, "script.name.outer_member",
                      "'" + first + "' belongs to " + s->name + ", not to " + self_->name,
                      f ? "pass it to the function as a parameter"
                        : "call it from a member function of " + s->name);
                return n;
            }
        }
        if (auto g = globals_.find(first); g != globals_.end()) {
            VarDecl* v = g->second;
            declaredBefore(v, n->loc);
            n->ref = RefKind::Global;
            n->var = v;
            setConstant(n, v);
            return n;
        }
        if (auto f = functions_.find(first); f != functions_.end()) {
            declaredBefore(f->second, n->loc);
            n->ref = RefKind::Function;
            n->function = f->second;
            return n;
        }
        if (first == "pi" || first == "twoPi") {
            n->ref = RefKind::Builtin;
            n->qt = QualType{b_.doubleType(), true, false};
            n->constant = true;
            n->constValue = first == "pi" ? 3.14159265358979323846 : 6.28318530717958647692;
            return n;
        }
        auto fns = b_.functions(first);
        if (!fns.empty()) {
            n->ref = RefKind::Builtin;
            n->builtins = fns;
            return n;
        }
        if (findStruct(first) || findEnum(first) || b_.cls(first)) {
            n->ref = RefKind::Type;
            return n;
        }
        std::string hint;
        if (first == "M_PI" || first == "PI")
            hint = "use pi (and twoPi for 2 pi)";
        else if (first == "fabs" || first == "fabsf")
            hint = "use abs(x)";
        else if (first == "fmin" || first == "fminf")
            hint = "use min(a, b)";
        else if (first == "fmax" || first == "fmaxf")
            hint = "use max(a, b)";
        else if (first == "powf" || first == "expf" || first == "sinf" || first == "cosf" ||
                 first == "tanhf" || first == "sqrtf" || first == "logf")
            hint = "use " + first.substr(0, first.size() - 1) + "(x): math works in double";
        else if (first == "getSampleRate" || first == "samplerate" || first == "fs" ||
                 first == "srate")
            hint = "use sampleRate()";
        else if (first == "printf" || first == "cout" || first == "std")
            hint = "a script cannot print; report values with a meter() parameter";
        else if (first == "isnan" || first == "isinf" || first == "isfinite")
            hint = "use isFinite(x)";
        else if (first == "rand" || first == "random")
            hint = "declare a Random member: Random rng; ... rng.next()";
        else if (first == "db2gain" || first == "dB2gain" || first == "decibelsToGain" ||
                 first == "dbtoa")
            hint = "use dbToGain(db)";
        else if (first == "gain2db" || first == "gainToDecibels" || first == "atodb")
            hint = "use gainToDb(gain)";
        else if (first == "midiToHz" || first == "noteToHz" || first == "mtoh")
            hint = "use mtof(note)";
        error(n->loc, "script.name.unknown", "unknown name '" + first + "'", hint);
        return n;
    }

    // Qualified: Enum::Value, Struct::kConstant, Oscillator::Shape::Saw.
    const std::string& last = n->path.back();
    // Find the scope the qualifier names.
    StructDecl* scopeStruct = nullptr;
    EnumDecl* scopeEnum = nullptr;
    const BuiltinClass* scopeClass = nullptr;
    const Type* scopeBuiltinEnum = nullptr;
    const std::map<std::string, int>* scopeConstants = nullptr;
    for (size_t i = 0; i + 1 < n->path.size(); ++i) {
        const std::string& part = n->path[i];
        if (i == 0) {
            if ((scopeConstants = b_.constants(part)) && n->path.size() == 2) continue;
            if ((scopeStruct = findStruct(part))) {
                declaredBefore(scopeStruct, n->loc);
                continue;
            }
            if ((scopeEnum = findEnum(part))) {
                declaredBefore(scopeEnum, n->loc);
                continue;
            }
            if ((scopeClass = b_.cls(part))) continue;
            if ((scopeBuiltinEnum = b_.enumNamed(part))) continue;
            if (part == "supple" || part == "script") continue;
        } else if (scopeStruct) {
            StructDecl* inner = nullptr;
            for (StructDecl* s : scopeStruct->nested)
                if (s->name == part) inner = s;
            if (inner) {
                scopeStruct = inner;
                continue;
            }
            EnumDecl* e = nullptr;
            for (EnumDecl* x : scopeStruct->enums)
                if (x->name == part) e = x;
            if (e) {
                scopeEnum = e;
                scopeStruct = nullptr;
                continue;
            }
        } else if (scopeClass) {
            auto it = scopeClass->nestedTypes.find(part);
            if (it != scopeClass->nestedTypes.end()) {
                scopeBuiltinEnum = it->second;
                scopeClass = nullptr;
                continue;
            }
        } else if (part == "script" || part == "supple") {
            continue;
        }
        error(
            n->loc, "script.name.unknown",
            "unknown name '" + part + "' in '" +
                [&] {
                    std::string s;
                    for (size_t k = 0; k < n->path.size(); ++k) s += (k ? "::" : "") + n->path[k];
                    return s;
                }() +
                "'",
            "check the spelling; write the runtime's names without a namespace");
        return n;
    }
    if (scopeConstants) {
        auto it = scopeConstants->find(last);
        if (it == scopeConstants->end()) {
            std::string names;
            for (const auto& [name, value] : *scopeConstants)
                names += (names.empty() ? "" : ", ") + name;
            error(n->loc, "script.name.qualified", n->path[0] + " has no '" + last + "'",
                  "it has " + names);
            return n;
        }
        n->ref = RefKind::Global;
        n->qt = QualType{b_.intType(), true, false};
        n->constant = true;
        n->constInt = it->second;
        n->constValue = it->second;
        return n;
    }
    if (scopeEnum) {
        settle(scopeEnum);
        for (size_t k = 0; k < scopeEnum->enumerators.size(); ++k)
            if (scopeEnum->enumerators[k].first == last) {
                n->ref = RefKind::Enumerator;
                n->qt = QualType{scopeEnum->type, true, false};
                if (k >= scopeEnum->values.size()) {  // read by its own enum
                    error(n->loc, "script.constant.cycle",
                          "the value of '" + last + "' depends on itself",
                          "use only the values " + scopeEnum->name + " lists before this one");
                    return n;
                }
                n->enumValue = scopeEnum->values[k];
                n->constant = true;
                n->constInt = n->enumValue;
                n->constValue = n->enumValue;
                return n;
            }
        error(n->loc, "script.name.enumerator", scopeEnum->name + " has no value '" + last + "'",
              "check the spelling against " + scopeEnum->name + "'s declaration");
        return n;
    }
    if (scopeBuiltinEnum) {
        const BuiltinEnum* be = b_.enumOf(scopeBuiltinEnum);
        for (const auto& [name, value] : be->values)
            if (name == last) {
                n->ref = RefKind::Enumerator;
                n->enumValue = value;
                n->qt = QualType{scopeBuiltinEnum, true, false};
                n->constant = true;
                n->constInt = value;
                n->constValue = value;
                return n;
            }
        std::string names;
        for (const auto& [name, value] : be->values) names += (names.empty() ? "" : ", ") + name;
        error(n->loc, "script.name.enumerator",
              scopeBuiltinEnum->name + " has no value '" + last + "'", "its values are " + names);
        return n;
    }
    if (scopeStruct) {
        if (FieldDecl* f = findField(scopeStruct, last); f && f->isStatic) {
            declaredBefore(f, n->loc);
            n->ref = RefKind::StaticConst;
            n->field = f;
            setConstant(n, f);
            return n;
        }
        for (EnumDecl* e : scopeStruct->enums)
            if (e->name == last) {
                n->ref = RefKind::Type;
                return n;
            }
        for (StructDecl* s : scopeStruct->nested)
            if (s->name == last) {
                n->ref = RefKind::Type;
                return n;
            }
        error(n->loc, "script.name.qualified",
              "'" + scopeStruct->name + "::" + last + "' is not a static constant",
              "only static constexpr members and nested types are named with ::");
        return n;
    }
    if (scopeClass) {
        auto it = scopeClass->nestedTypes.find(last);
        if (it != scopeClass->nestedTypes.end()) {
            n->ref = RefKind::Type;
            return n;
        }
        error(n->loc, "script.name.qualified", scopeClass->name + " has no '" + last + "'",
              "check the spelling, or drop the " + scopeClass->name + ":: prefix");
        return n;
    }
    // supple::script::name: the runtime's, explicitly.
    n->path = {last};
    return checkName(n);
}

}  // namespace supple::scriptc
