// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Constants: each is settled once, when something first needs it.
#include <cstdint>
#include <limits>
#include <set>
#include <string>

#include "sema.h"

namespace supple::scriptc {

// Works out an enum's values, unless that is done or under way.
void Sema::settle(EnumDecl* e) {
    if (e->settled != Settled::No) return;
    e->settled = Settled::Running;
    const InStruct scope(*this, e->outer, false);
    std::int64_t next = 0;
    std::set<std::string> seen;
    for (auto& [name, value] : e->enumerators) {
        if (!seen.insert(name).second)
            error(e->loc, "script.name.duplicate", e->name + " lists '" + name + "' twice",
                  "give each enumerator its own name");
        if (value && !constantInt(value, next))
            error(value->loc, "script.constant.required",
                  "an enumerator's value must be a constant int",
                  "use a literal or a constexpr int: enum class Mode { Soft = 0, Hard = 2 };");
        if (next > std::numeric_limits<int>::max()) {
            error(e->loc, "script.enum.range",
                  "'" + name + "' would be 2147483648, which does not fit in an int",
                  "give '" + name + "' a value of its own, or lower the one before it");
            next = 0;
        }
        e->values.push_back(static_cast<int>(next++));
    }
    e->settled = Settled::Yes;
}

// A constant's initializer, checked in the scope it is written in and
// converted to the declared type the first time anything needs it. Null if
// it has no usable value, which has been reported.
const Expr* Sema::constantOf(ValueDecl* d) {
    if (d->settled == Settled::Running) {
        error(d->loc, "script.constant.cycle", "the value of '" + d->name + "' depends on itself",
              "give it a value that does not use '" + d->name + "'");
        return nullptr;
    }
    if (d->settled == Settled::No) {
        d->settled = Settled::Running;
        auto* owner = d->kind == DeclKind::Field ? static_cast<FieldDecl*>(d)->owner : nullptr;
        const InStruct scope(*this, owner, false);
        const Type* t = resolve(d->spec);
        if (t) d->qt = QualType{t, true, false};
        if (t && t->isScalar() && d->init) {
            d->init = convert(check(d->init), QualType{t, false, false}, d->init->loc,
                              "'" + d->name + "'", d->init->kind == ExprKind::InitList);
            if (!d->init->constant)
                error(d->init->loc, "script.constant.required",
                      "'" + d->name + "' must be a constant",
                      "use literals, constexpr constants and arithmetic on them");
        }
        d->settled = Settled::Yes;
    }
    return d->init && d->init->constant ? d->init : nullptr;
}

// Makes `e` a use of the constant d.
void Sema::setConstant(Expr* e, ValueDecl* d) {
    const Expr* value = constantOf(d);
    e->qt = QualType{d->qt.type, true, false};
    if (!value) return;
    e->constant = true;
    e->constValue = value->constValue;
    e->constInt = value->constInt;
}

bool Sema::constantInt(Expr* e, std::int64_t& out) {
    Expr* c = check(e);
    if (!c || !c->constant || !c->type() ||
        !(c->type()->isIntegral() || c->type()->kind == TypeKind::Enum))
        return false;
    out = c->constInt;
    return true;
}

}  // namespace supple::scriptc
