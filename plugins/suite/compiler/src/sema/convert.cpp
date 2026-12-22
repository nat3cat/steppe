// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The conversions C++ makes, made explicit ([conv], [over.ics.rank],
// [expr.arith.conv]), so the JIT computes what a C++ compiler would.
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "sema.h"

namespace supple::scriptc {

namespace {

bool sameType(const Type* a, const Type* b) { return a == b; }

}  // namespace

std::string article(const std::string& t) {
    return (!t.empty() && std::string("aeiouAEIOU").find(t[0]) != std::string::npos ? "an "
                                                                                    : "a ") +
           t;
}

const Type* Sema::promoted(const Type* t) const {
    if (t->kind == TypeKind::Bool) return b_.intType();
    return t;
}

// The usual arithmetic conversions.
const Type* Sema::arithmeticResult(const Type* a, const Type* b) const {
    if (a->kind == TypeKind::Double || b->kind == TypeKind::Double) return b_.doubleType();
    if (a->kind == TypeKind::Float || b->kind == TypeKind::Float) return b_.floatType();
    return b_.intType();
}

ConversionRank Sema::standardRank(const Type* from, const Type* to) const {
    ConversionRank r;
    if (!from || !to) return r;
    if (from == to) {
        r.rank = ConversionRank::Exact;
        return r;
    }
    if (from->kind == TypeKind::Enum || to->kind == TypeKind::Enum)
        return r;  // scoped: no implicit conversions
    if (!from->isArithmetic() || !to->isArithmetic()) return r;
    if ((from->kind == TypeKind::Bool && to->kind == TypeKind::Int) ||
        (from->kind == TypeKind::Float && to->kind == TypeKind::Double))
        r.rank = ConversionRank::Promotion;
    else
        r.rank = ConversionRank::Conversion;
    return r;
}

ConversionRank Sema::rank(const Expr* from, QualType to) const {
    ConversionRank r;
    const Type* ft = from->type();
    if (!ft || !to.type) return r;
    if (to.isRef) {
        if (!to.isConst) {
            if (from->lvalue && sameType(ft, to.type) && !from->qt.isConst)
                r.rank = ConversionRank::Exact;
            return r;
        }
        if (from->lvalue && sameType(ft, to.type)) {
            r.rank = ConversionRank::Exact;
            return r;
        }
        if (!to.type->isScalar()) return r;
    }
    if (ft->kind == TypeKind::Object && ft->builtin == b_.param() && to.type->isArithmetic()) {
        r = standardRank(b_.doubleType(), to.type);
        if (r.rank != ConversionRank::NotViable) r.user = true;
        return r;
    }
    if (ft->kind == TypeKind::InitList) {
        r.rank = ConversionRank::Exact;  // checked when converted
        return r;
    }
    if (to.type->isScalar()) return standardRank(ft, to.type);
    if (sameType(ft, to.type)) r.rank = ConversionRank::Exact;
    return r;
}

// Whether candidate a is better than b: no argument worse, one better.
bool Sema::better(const std::vector<ConversionRank>& a,
                  const std::vector<ConversionRank>& b) const {
    auto cmp = [](const ConversionRank& x, const ConversionRank& y) {
        // -1: x better, 1: y better, 0: neither.
        if (x.user != y.user)
            return x.user ? 1 : -1;  // a standard sequence beats a user-defined one
        if (x.rank != y.rank) return x.rank < y.rank ? -1 : 1;
        return 0;
    };
    bool someBetter = false;
    for (size_t i = 0; i < a.size(); ++i) {
        const int c = cmp(a[i], b[i]);
        if (c > 0) return false;
        if (c < 0) someBetter = true;
    }
    return someBetter;
}

Expr* Sema::implicitCast(Expr* e, const Type* to, bool user) {
    auto* c = unit_.expr<CastExpr>(e->loc);
    c->cast = CastKind::Implicit;
    c->operand = e;
    c->userConversion = user;
    c->qt = QualType{to, false, false};
    c->lvalue = false;
    if (e->constant && !user) {
        c->constant = true;
        if (to->kind == TypeKind::Double)
            c->constValue =
                e->type()->isFloating() ? e->constValue : static_cast<double>(e->constInt);
        else if (to->kind == TypeKind::Float)
            c->constValue =
                static_cast<double>(e->type()->isFloating() ? static_cast<float>(e->constValue)
                                                            : static_cast<float>(e->constInt));
        else if (to->kind == TypeKind::Bool)
            c->constInt = e->type()->isFloating() ? (e->constValue != 0.0) : (e->constInt != 0);
        else if (to->kind == TypeKind::Int && e->type()->isIntegral())
            c->constInt = e->constInt;
        else
            c->constant = false;
        if (c->constant && to->isFloating()) c->constInt = 0;
        if (c->constant && to->isIntegral()) c->constValue = static_cast<double>(c->constInt);
    }
    return c;
}

Expr* Sema::convert(Expr* e, QualType to, Loc loc, const std::string& what, bool braced) {
    if (!e || !e->type() || !to.type) return e;
    const Type* ft = e->type();
    const std::string toName = typeName(to);
    // Braces.
    if (ft->kind == TypeKind::InitList) {
        auto* list = static_cast<InitListExpr*>(e);
        if (to.isRef && !to.isConst) {
            error(loc, "script.type.reference",
                  "a braced list cannot bind to a non-const reference",
                  "store the list in a variable first, or take it as a const reference");
            return e;
        }
        const Type* t = to.type;
        // A braced argument creates a temporary, even for {}. Apply the
        // same rule as for locals, including a Param inside an aggregate.
        if (to.isRef && !declarable(t)) {
            error(loc, "script.type.reference", "braces cannot create a temporary " + t->name,
                  "pass an existing " + t->name + " by reference");
            return e;
        }
        if (t->isScalar()) {
            if (list->items.empty()) {
                // {} is zero.
                auto* z = unit_.expr<IntLitExpr>(e->loc);
                z->value = 0;
                z->qt = QualType{b_.intType(), false, false};
                z->constant = true;
                if (t->kind == TypeKind::Enum) {
                    auto* c = unit_.expr<CastExpr>(e->loc);
                    c->cast = CastKind::Static;
                    c->operand = z;
                    c->qt = QualType{t, false, false};
                    c->constant = true;
                    return c;
                }
                return convert(z, QualType{t, false, false}, loc, what, true);
            }
            if (list->items.size() > 1 || !list->items[0].designator.empty()) {
                error(loc, "script.type.init_list",
                      what + ": " + article(t->name) + " takes one value in braces",
                      "give one value: {0.5}, or none: {}");
                return e;
            }
            Expr* v = check(list->items[0].value);
            return convert(v, QualType{t, false, false}, loc, what, true);
        }
        list->qt = QualType{t, false, false};
        if (t->kind == TypeKind::Array) {
            if (static_cast<int>(list->items.size()) > t->count)
                error(loc, "script.type.init_list",
                      what + ": " + std::to_string(list->items.size()) + " values for " + t->name,
                      "give at most " + std::to_string(t->count) + " values");
            for (auto& item : list->items) {
                if (!item.designator.empty())
                    error(item.loc, "script.type.designator", "an Array's elements are not named",
                          "list the values in order");
                item.value = convert(check(item.value), QualType{t->element, false, false},
                                     item.loc, "an element of " + t->name, true);
            }
            return list;
        }
        if (t->kind == TypeKind::Struct) {
            StructDecl* s = t->structDecl;
            std::vector<FieldDecl*> fields;
            for (FieldDecl* f : s->fields)
                if (!f->isStatic) fields.push_back(f);
            size_t next = 0;
            for (auto& item : list->items) {
                FieldDecl* target = nullptr;
                if (!item.designator.empty()) {
                    size_t k = next;
                    while (k < fields.size() && fields[k]->name != item.designator) ++k;
                    if (k == fields.size()) {
                        bool earlier = false;
                        for (size_t j = 0; j < next; ++j)
                            earlier |= fields[j]->name == item.designator;
                        if (earlier)
                            error(item.loc, "script.type.designator_order",
                                  "designated initializers must follow the order " + s->name +
                                      " declares its members",
                                  "put ." + item.designator + " earlier in the braces");
                        else
                            error(item.loc, "script.type.designator",
                                  s->name + " has no member '" + item.designator + "'",
                                  "name one of " + s->name + "'s members");
                        continue;
                    }
                    next = k;
                } else if (next >= fields.size()) {
                    error(item.loc, "script.type.init_list", "too many values for " + s->name,
                          "give at most one value per member of " + s->name);
                    continue;
                }
                target = fields[next++];
                if (target->qt.type && target->qt.type->kind == TypeKind::Object &&
                    target->qt.type->builtin && !target->qt.type->builtin->declarable) {
                    error(item.loc, "script.type.init_list",
                          "'" + target->name + "' cannot be set in braces",
                          "set '" + target->name + "' in prepare() instead");
                    continue;
                }
                item.designator = target->name;
                item.value = convert(check(item.value), target->qt, item.loc,
                                     "member '" + target->name + "'", true);
            }
            return list;
        }
        if (t->kind == TypeKind::Object || t->kind == TypeKind::Buffer) {
            if (!list->items.empty())
                error(loc, "script.type.init_list", t->name + " is not set from values in braces",
                      "write " + t->name + " name; and set it up with its member functions");
            return list;
        }
        error(loc, "script.type.init_list", what + ": braces cannot make " + article(t->name),
              "declare it plainly and set it up with its member functions");
        return e;
    }

    if (ft->kind == TypeKind::String) {
        if (to.type && to.type->kind == TypeKind::String && !to.isRef) return e;
        error(loc, "script.type.string",
              what + ": text is only for the editor (fillText, format) and declarations",
              "a script computes with numbers");
        return e;
    }
    if (ft->kind == TypeKind::Null) {
        error(loc, "script.unsupported.pointer", "nullptr: pointers are not in the subset",
              "hold an index or a flag instead: int which = -1;");
        return e;
    }
    if (ft->isVoid()) {
        error(loc, "script.type.void",
              what + ": this expression has no value (it calls a function returning void)",
              "call it on its own line; it returns nothing to use");
        return e;
    }

    // References.
    if (to.isRef) {
        if (e->lvalue && sameType(ft, to.type)) {
            if (!to.isConst && e->qt.isConst) {
                error(loc, "script.type.const_reference",
                      what + ": cannot bind a non-const reference to something read-only",
                      "declare the reference const (const " + to.type->name +
                          "&), or the variable without const");
            }
            markAddressTaken(e);
            return e;
        }
        if (!to.isConst) {
            if (!e->lvalue)
                error(loc, "script.type.reference",
                      what + ": a non-const reference needs a variable or a member to refer to",
                      "store the value in a variable first, or take the parameter as const " +
                          to.type->name + "&");
            else
                error(loc, "script.type.reference",
                      what + ": cannot bind " + typeName(QualType{to.type, false, true}) + " to " +
                          article(ft->name),
                      "take it by value, or as const " + to.type->name + "&");
            return e;
        }
        if (!to.type->isScalar()) {
            error(loc, "script.type.reference",
                  what + ": cannot bind " + toName + " to " + article(ft->name),
                  "pass " + article(to.type->name));
            return e;
        }
        // const T& to a converted value: C++ makes a temporary.
        return convert(e, QualType{to.type, false, false}, loc, what, braced);
    }

    const Type* t = to.type;
    // Param's operator double.
    if (ft->kind == TypeKind::Object && ft->builtin == b_.param()) {
        if (!t->isArithmetic()) {
            error(loc, "script.type.param", what + ": a parameter converts only to a number",
                  "use its value (gain), or its .index() or .on()");
            return e;
        }
        if (t->kind == TypeKind::Int) {
            error(loc, "script.type.float_to_int",
                  what + ": a parameter is a double; converting it to int needs care",
                  std::string("for a choice or an integer parameter use .index(); otherwise ") +
                      kToIntHint);
            return e;
        }
        if (braced && t->kind != TypeKind::Double) {
            error(loc, "script.type.narrowing",
                  what + ": converting a parameter (a double) to " + t->name +
                      " in braces is a narrowing conversion",
                  "use = instead of braces, or " + t->name + "(x)");
            return e;
        }
        Expr* asDouble = implicitCast(e, b_.doubleType(), true);
        return t->kind == TypeKind::Double ? asDouble : implicitCast(asDouble, t);
    }
    if (t->isScalar()) {
        if (!ft->isScalar()) {
            error(loc, "script.type.mismatch",
                  what + ": expected " + article(t->name) + ", not " + article(ft->name),
                  ft->kind == TypeKind::Array || ft->kind == TypeKind::Buffer
                      ? std::string("take one element: name[i]")
                      : "give " + article(t->name) + " here");
            return e;
        }
        if (ft == t) return e;
        if (ft->kind == TypeKind::Enum || t->kind == TypeKind::Enum) {
            error(loc, "script.type.enum",
                  what + ": " + ft->name + " does not convert to " + t->name + " implicitly",
                  t->kind == TypeKind::Enum ? "name a value: " + t->name + "::..."
                                            : "convert explicitly: static_cast<int>(value)");
            return e;
        }
        if (ft->isFloating() && t->kind == TypeKind::Int) {
            error(loc, "script.type.float_to_int", what + ": converting " + ft->name + " to int",
                  kToIntHint);
            return e;
        }
        if (braced) {
            // List-initialization refuses narrowing ([dcl.init.list]).
            bool narrowing = false;
            if (ft->kind == TypeKind::Double && t->kind == TypeKind::Float)
                narrowing =
                    !(e->constant && std::fabs(e->constValue) <=
                                         static_cast<double>(std::numeric_limits<float>::max()));
            else if (ft->kind == TypeKind::Int && t->isFloating())
                narrowing =
                    !(e->constant && static_cast<double>(e->constInt) ==
                                         (t->kind == TypeKind::Float
                                              ? static_cast<double>(static_cast<float>(e->constInt))
                                              : static_cast<double>(e->constInt)));
            else if (ft->kind == TypeKind::Int && t->kind == TypeKind::Bool)
                narrowing = !(e->constant && (e->constInt == 0 || e->constInt == 1));
            else if (ft->isFloating() && t->kind == TypeKind::Bool)
                narrowing = true;
            if (narrowing) {
                error(loc, "script.type.narrowing",
                      what + ": converting " + ft->name + " to " + t->name +
                          " in braces is a narrowing conversion",
                      "use = instead of braces, or convert explicitly: " + t->name + "(x)");
                return e;
            }
        }
        return implicitCast(e, t);
    }
    // Class types: a copy of the same type.
    if (!sameType(ft, t)) {
        error(loc, "script.type.mismatch",
              what + ": expected " + article(t->name) + ", not " + article(ft->name),
              "give " + article(t->name) + " here");
        return e;
    }
    if (!copyable(t)) {
        error(loc, "script.type.copy",
              what + ": " + t->name + " holds memory and cannot be copied (a copy would allocate)",
              "refer to it instead: auto& name = ...;");
        return e;
    }
    return e;
}

Expr* Sema::condition(Expr* e) {
    e = check(e);
    if (!e || !e->type()) return e;
    if (e->type()->kind == TypeKind::Enum) {
        error(e->loc, "script.type.enum", "a scoped enum is not a condition",
              "compare it: mode == Mode::Value");
        return e;
    }
    return convert(e, QualType{b_.boolType(), false, false}, e->loc, "the condition");
}

void Sema::markAddressTaken(Expr* e) {
    if (e->kind == ExprKind::Name) {
        auto* n = static_cast<NameExpr*>(e);
        if (n->var) n->var->addressTaken = true;
    } else if (e->kind == ExprKind::Conditional) {
        auto* c = static_cast<ConditionalExpr*>(e);
        markAddressTaken(c->then);
        markAddressTaken(c->otherwise);
    } else if (e->kind == ExprKind::Assign) {
        markAddressTaken(static_cast<AssignExpr*>(e)->target);
    } else if (e->kind == ExprKind::Unary) {
        markAddressTaken(static_cast<UnaryExpr*>(e)->operand);
    }
}

bool Sema::requireModifiable(Expr* e, Loc loc, const std::string& what) {
    if (!e->type()) return false;
    if (e->type()->members) {
        error(loc, "script.module.array_assignment",
              "a declaration array's bindings belong to the host",
              "read or edit an indexed element instead of assigning the bank");
        return false;
    }
    if (!e->lvalue) {
        error(loc, "script.type.not_assignable", what + " needs a variable or a member to change",
              "assign to a variable or a member, not to a value");
        return false;
    }
    if (e->type()->kind == TypeKind::Object && e->type()->builtin == b_.param()) {
        error(loc, "script.param.read_only", what + ": parameters are read-only in a script",
              "the host, the editor and patches set them; keep a working copy in a member if you "
              "need one");
        return false;
    }
    if (b_.isFile(e->type())) {
        error(loc, "script.file.read_only",
              what + ": " + e->type()->name + " members hold the file their property names",
              "the user, the editor and patches choose the file; read it, or keep what you need "
              "in members of your own");
        return false;
    }
    if (e->qt.isConst) {
        std::string why = "it is const";
        if (fn_ && fn_->isConst) why += " (inside a const member function, members are read-only)";
        error(loc, "script.type.const", what + ": cannot change this, " + why,
              fn_ && fn_->isConst ? std::string("drop the const from the member function")
                                  : "copy it into a variable first: auto x = ...;");
        return false;
    }
    return true;
}

}  // namespace supple::scriptc
