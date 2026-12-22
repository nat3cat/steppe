// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What a name means: C++'s lookup through locals, the struct around the code and
// its outer structs, then the file, and the order it wants declarations in.
#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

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

// What to write for a name C, C++ or another framework has. Null: no idea.
static const std::string* knownElsewhere(const std::string& name) {
    static const auto table = [] {
        std::map<std::string, std::string> t;
        const auto add = [&](const std::string& hint, const std::vector<std::string>& names) {
            for (const auto& n : names) t.emplace(n, hint);
        };
        add("use pi (and twoPi for 2 pi)", {"M_PI", "PI"});
        add("use abs(x)", {"fabs", "fabsf"});
        add("use min(a, b)", {"fmin", "fminf"});
        add("use max(a, b)", {"fmax", "fmaxf"});
        for (const std::string f : {"pow", "exp", "sin", "cos", "tanh", "sqrt", "log"})
            add("use " + f + "(x): math works in double", {f + "f"});
        add("use sampleRate()", {"getSampleRate", "samplerate", "fs", "srate"});
        add("a script cannot print; report values with a meter() parameter",
            {"printf", "cout", "std"});
        add("use isFinite(x)", {"isnan", "isinf", "isfinite"});
        add("declare a Random member: Random rng; ... rng.next()", {"rand", "random"});
        add("use dbToGain(db)", {"db2gain", "dB2gain", "decibelsToGain", "dbtoa"});
        add("use gainToDb(gain)", {"gain2db", "gainToDecibels", "atodb"});
        add("use mtof(note)", {"midiToHz", "noteToHz", "mtoh"});
        return t;
    }();
    const auto it = table.find(name);
    return it == table.end() ? nullptr : &it->second;
}

template <typename Names>
static std::string listed(const Names& values) {
    std::string out;
    for (const auto& v : values) out += (out.empty() ? "" : ", ") + v.first;
    return out;
}

static void setInt(NameExpr* n, const Type* type, std::int64_t value) {
    n->qt = QualType{type, true, false};
    n->constant = true;
    n->constInt = value;
    n->constValue = static_cast<double>(value);
}

Expr* Sema::checkName(NameExpr* n) {
    if (n->path.size() > 1) return checkQualifiedName(n);
    const std::string& name = n->path[0];
    if (declaring_ && name == declaring_->name) {
        error(n->loc, "script.name.self",
              "'" + name +
                  "' in its own initializer is the new variable, which has no value yet (as "
                  "in C++), not the '" +
                  name + "' outside",
              "give the new variable another name: double " + name + "Now = " + name + " ...;");
        return n;
    }
    if (VarDecl* v = lookupLocal(name)) {
        n->ref = RefKind::Local;
        n->var = v;
        n->qt = v->qt;
        n->qt.isRef = false;
        n->lvalue = true;
        if (v->qt.isConst && v->init && v->init->constant && v->qt.type && v->qt.type->isScalar() &&
            !v->isParam) {
            n->constant = true;
            n->constValue = v->init->constValue;
            n->constInt = v->init->constInt;
        }
        return n;
    }
    if (self_ && ownMember(n, name)) return n;
    if (self_ && outerMember(n, name)) return n;
    if (auto g = globals_.find(name); g != globals_.end()) {
        declaredBefore(g->second, n->loc);
        n->ref = RefKind::Global;
        n->var = g->second;
        setConstant(n, g->second);
        return n;
    }
    if (auto f = functions_.find(name); f != functions_.end()) {
        declaredBefore(f->second, n->loc);
        n->ref = RefKind::Function;
        n->function = f->second;
        return n;
    }
    if (name == "pi" || name == "twoPi") {
        n->ref = RefKind::Builtin;
        n->qt = QualType{b_.doubleType(), true, false};
        n->constant = true;
        n->constValue = name == "pi" ? 3.14159265358979323846 : 6.28318530717958647692;
        return n;
    }
    n->builtins = b_.functions(name);
    if (!n->builtins.empty()) {
        n->ref = RefKind::Builtin;
        return n;
    }
    if (findStruct(name) || findEnum(name) || b_.cls(name)) {
        n->ref = RefKind::Type;
        return n;
    }
    const std::string* hint = knownElsewhere(name);
    error(n->loc, "script.name.unknown", "unknown name '" + name + "'", hint ? *hint : "");
    return n;
}

// An enclosing struct's constants. Its other members need an object.
bool Sema::outerMember(NameExpr* n, const std::string& name) {
    for (StructDecl* s = self_->outer; s; s = s->outer) {
        FieldDecl* f = findField(s, name);
        if (f && f->isStatic) {
            declaredBefore(f, n->loc);
            n->ref = RefKind::StaticConst;
            n->field = f;
            setConstant(n, f);
            return true;
        }
        if (f || findMethod(s, name)) {
            error(n->loc, "script.name.outer_member",
                  "'" + name + "' belongs to " + s->name + ", not to " + self_->name,
                  f ? "pass it to the function as a parameter"
                    : "call it from a member function of " + s->name);
            return true;
        }
    }
    return false;
}

// What the parts before a name's last :: lead to. All null: the runtime's
// namespace.
struct Sema::Qualifier {
    StructDecl* structure = nullptr;
    EnumDecl* enumeration = nullptr;
    const BuiltinClass* cls = nullptr;
    const Type* builtinEnum = nullptr;
    const std::map<std::string, int>* constants = nullptr;
};

// The outermost part.
bool Sema::enter(Qualifier& q, NameExpr* n) {
    const std::string& part = n->path[0];
    if ((q.structure = findStruct(part))) {
        declaredBefore(q.structure, n->loc);
        return true;
    }
    if ((q.enumeration = findEnum(part))) {
        declaredBefore(q.enumeration, n->loc);
        return true;
    }
    if (n->path.size() == 2 && (q.constants = b_.constants(part))) return true;
    return (q.cls = b_.cls(part)) || (q.builtinEnum = b_.enumNamed(part)) || part == "supple" ||
           part == "script";
}

// Enum::Value, Struct::kConstant, Oscillator::Shape::Saw.
Expr* Sema::checkQualifiedName(NameExpr* n) {
    const auto named = [](const auto& list, const std::string& name) {
        const auto it =
            std::find_if(list.begin(), list.end(), [&](auto* d) { return d->name == name; });
        return it == list.end() ? nullptr : *it;
    };
    Qualifier q;
    for (std::size_t i = 0; i + 1 < n->path.size(); ++i) {
        const std::string& part = n->path[i];
        bool found = false;
        if (i == 0) {
            found = enter(q, n);
        } else if (q.structure) {
            StructDecl* outer = std::exchange(q.structure, named(q.structure->nested, part));
            if (!q.structure) q.enumeration = named(outer->enums, part);
            found = q.structure || q.enumeration;
        } else if (q.cls) {
            const auto it = q.cls->nestedTypes.find(part);
            if ((found = it != q.cls->nestedTypes.end())) q = {.builtinEnum = it->second};
        } else {
            found = !q.enumeration && !q.builtinEnum && (part == "script" || part == "supple");
        }
        if (found) continue;
        std::string whole;
        for (const auto& p : n->path) whole += (whole.empty() ? "" : "::") + p;
        error(n->loc, "script.name.unknown", "unknown name '" + part + "' in '" + whole + "'",
              "check the spelling; write the runtime's names without a namespace");
        return n;
    }

    const std::string& last = n->path.back();
    if (q.constants) {
        const auto it = q.constants->find(last);
        if (it == q.constants->end()) {
            error(n->loc, "script.name.qualified", n->path[0] + " has no '" + last + "'",
                  "it has " + listed(*q.constants));
            return n;
        }
        n->ref = RefKind::Global;
        setInt(n, b_.intType(), it->second);
        return n;
    }
    if (q.enumeration) {
        nameEnumerator(n, q.enumeration);
        return n;
    }
    if (q.builtinEnum) {
        for (const auto& [name, value] : b_.enumOf(q.builtinEnum)->values)
            if (name == last) {
                n->ref = RefKind::Enumerator;
                n->enumValue = value;
                setInt(n, q.builtinEnum, value);
                return n;
            }
        error(n->loc, "script.name.enumerator",
              q.builtinEnum->name + " has no value '" + last + "'",
              "its values are " + listed(b_.enumOf(q.builtinEnum)->values));
        return n;
    }
    if (q.structure) {
        if (FieldDecl* f = findField(q.structure, last); f && f->isStatic) {
            declaredBefore(f, n->loc);
            n->ref = RefKind::StaticConst;
            n->field = f;
            setConstant(n, f);
        } else if (named(q.structure->enums, last) || named(q.structure->nested, last)) {
            n->ref = RefKind::Type;
        } else {
            error(n->loc, "script.name.qualified",
                  "'" + q.structure->name + "::" + last + "' is not a static constant",
                  "only static constexpr members and nested types are named with ::");
        }
        return n;
    }
    if (q.cls) {
        if (q.cls->nestedTypes.count(last))
            n->ref = RefKind::Type;
        else
            error(n->loc, "script.name.qualified", q.cls->name + " has no '" + last + "'",
                  "check the spelling, or drop the " + q.cls->name + ":: prefix");
        return n;
    }
    // supple::script::name: the runtime's, explicitly.
    n->path = {last};
    return checkName(n);
}

void Sema::nameEnumerator(NameExpr* n, EnumDecl* e) {
    const std::string& name = n->path.back();
    settle(e);
    const auto it = std::find_if(e->enumerators.begin(), e->enumerators.end(),
                                 [&](const auto& v) { return v.first == name; });
    if (it == e->enumerators.end()) {
        error(n->loc, "script.name.enumerator", e->name + " has no value '" + name + "'",
              "check the spelling against " + e->name + "'s declaration");
        return;
    }
    n->ref = RefKind::Enumerator;
    n->qt = QualType{e->type, true, false};
    const auto k = static_cast<std::size_t>(it - e->enumerators.begin());
    if (k >= e->values.size()) {  // read by its own enum
        error(n->loc, "script.constant.cycle", "the value of '" + name + "' depends on itself",
              "use only the values " + e->name + " lists before this one");
        return;
    }
    n->enumValue = e->values[k];
    setInt(n, e->type, n->enumValue);
}

}  // namespace supple::scriptc
