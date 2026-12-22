// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Expressions: each one's type and value category. Where C++ leaves behaviour
// undefined (a variable divisor, a shift past the width) the script is refused
// with the defined way to say it.
#include <cstdint>
#include <string>

#include "sema.h"

namespace supple::scriptc {

Expr* Sema::checkMember(MemberExpr* m) {
    if (m->object->kind == ExprKind::This) {
        // this->x: as plain x, within the member function's struct.
        auto* n = unit_.expr<NameExpr>(m->loc);
        n->path = {m->member};
        if (!self_) {
            error(m->loc, "script.name.this", "'this' outside a member function",
                  "use the member's name alone, inside a member function");
            return n;
        }
        if (ownMember(n, m->member)) return n;
        error(m->loc, "script.name.member", self_->name + " has no member '" + m->member + "'",
              "check the spelling, or declare it in " + self_->name);
        return n;
    }
    m->object = check(m->object);
    const Type* t = m->object->type();
    if (!t) return m;
    const bool constObject = m->object->qt.isConst;
    if (t->kind == TypeKind::Struct) {
        StructDecl* s = t->structDecl;
        if (FieldDecl* f = findField(s, m->member)) {
            m->field = f;
            if (f->isStatic) {
                m->ref = RefKind::StaticConst;
                setConstant(m, f);
                return m;
            }
            m->ref = RefKind::Field;
            m->qt = f->qt;
            m->qt.isRef = false;
            m->qt.isConst = f->qt.isConst || constObject;
            m->lvalue = m->object->lvalue;
            if (!m->object->lvalue)
                error(m->loc, "script.type.temporary", "a member of a temporary value",
                      "store the value in a variable first");
            return m;
        }
        if (FunctionDecl* f = findMethod(s, m->member)) {
            m->ref = RefKind::Method;
            m->method = f;
            return m;
        }
        error(m->loc, "script.name.member", s->name + " has no member '" + m->member + "'",
              "check the spelling, or declare it in " + s->name);
        return m;
    }
    if (t->kind == TypeKind::Array || t->kind == TypeKind::Buffer) {
        if (t->members && m->member != "size") {
            error(m->loc, "script.module.array_method",
                  "declaration arrays have size() and indexed elements",
                  "read or edit one Param/Input/Output element by index");
            return m;
        }
        if (m->member == "size" || m->member == "fill" ||
            (t->kind == TypeKind::Buffer && m->member == "resize")) {
            m->ref = RefKind::BuiltinMethod;
            return m;
        }
        error(m->loc, "script.name.member", t->name + " has no member '" + m->member + "'",
              t->kind == TypeKind::Array
                  ? "an Array has size(), fill(value) and [index]"
                  : "a Buffer has size(), resize(n), fill(value) and [index]");
        return m;
    }
    if (t->kind == TypeKind::Object) {
        const BuiltinClass* c = t->builtin;
        for (size_t i = 0; i < c->fields.size(); ++i)
            if (c->fields[i].name == m->member) {
                m->ref = RefKind::BuiltinField;
                m->builtinField = static_cast<int>(i);
                m->qt = QualType{c->fields[i].type, true, false};
                m->lvalue = m->object->lvalue;
                return m;
            }
        for (const auto& bm : c->methods)
            if (bm.name == m->member) m->builtinMethods.push_back(&bm);
        if (!m->builtinMethods.empty()) {
            m->ref = RefKind::BuiltinMethod;
            return m;
        }
        std::string names;
        for (const auto& f : c->fields) names += (names.empty() ? "" : ", ") + f.name;
        for (const auto& bm : c->methods)
            if (names.find(bm.name + "(") == std::string::npos)
                names += (names.empty() ? "" : ", ") + bm.name + "()";
        error(m->loc, "script.name.member", c->name + " has no member '" + m->member + "'",
              names.empty() ? "" : c->name + " has: " + names);
        return m;
    }
    error(m->loc, "script.name.member", article(t->name) + " has no members",
          "it is a plain value: use it directly");
    return m;
}

Expr* Sema::checkIndex(IndexExpr* x) {
    x->object = check(x->object);
    x->index = check(x->index);
    const Type* t = x->object->type();
    if (!t || !x->index->type()) return x;
    const Type* it = x->index->type();
    if (it->kind == TypeKind::Enum)
        error(x->index->loc, "script.type.enum", "an index must be an int, not " + it->name,
              "static_cast<int>(value)");
    else
        x->index =
            convert(x->index, QualType{b_.intType(), false, false}, x->index->loc, "the index");
    if (t->kind == TypeKind::Array || t->kind == TypeKind::Buffer) {
        x->qt = QualType{t->element, x->object->qt.isConst, false};
        x->lvalue = x->object->lvalue;
        if (!x->object->lvalue)
            error(x->loc, "script.type.temporary", "indexing a temporary value",
                  "store it in a variable first");
        return x;
    }
    if (b_.isPort(t)) {
        x->qt = QualType{b_.cls(t->builtin == b_.cls("Input") ? "InputChannel" : "Channel")->type,
                         false, false};
        x->lvalue = false;
        return x;
    }
    if (t->kind == TypeKind::Object && t->builtin == b_.block()) {
        x->qt = QualType{b_.channel()->type, false, false};
        x->lvalue = false;
        return x;
    }
    if (t->kind == TypeKind::Object && t->builtin == b_.channel()) {
        // Channel::operator[] is const and returns double&.
        x->qt = QualType{b_.doubleType(), false, false};
        x->lvalue = true;
        return x;
    }
    if (t->kind == TypeKind::Object && t->builtin == b_.inputChannel()) {
        x->qt = QualType{b_.doubleType(), true, false};
        x->lvalue = false;
        return x;
    }
    error(x->loc, "script.type.index", t->name + " cannot be indexed",
          "index an Array, a Buffer or the block: io[c][i]");
    return x;
}

Expr* Sema::checkUnary(UnaryExpr* u) {
    u->operand = check(u->operand);
    const Type* t = u->operand->type();
    if (!t) return u;
    const bool isParam = t->kind == TypeKind::Object && t->builtin == b_.param();
    const std::string spelt = "'" + spelling(u->op) + "'";
    if (u->op == Op::Increment || u->op == Op::Decrement) {
        if (!requireModifiable(u->operand, u->loc, spelt)) return u;
        if (!t->isArithmetic() || t->kind == TypeKind::Bool) {
            error(u->loc, "script.type.operator",
                  spelt + " needs an int, float or double, not " + t->name,
                  "use it on a number; for a bool write b = !b");
            return u;
        }
        u->qt = QualType{t, false, false};
        u->lvalue = !u->postfix;
        return u;
    }
    if (u->op == Op::Not) {
        u->operand = condition(u->operand);
        u->qt = QualType{b_.boolType(), false, false};
        if (u->operand->constant) {
            u->constant = true;
            u->constInt = u->operand->constInt == 0;
            u->constValue = static_cast<double>(u->constInt);
        }
        return u;
    }
    if (!(t->isArithmetic() || isParam)) {
        error(u->loc, "script.type.operator", spelt + " needs a number, not " + article(t->name),
              "apply it to a number or a parameter");
        return u;
    }
    const Type* operandType = isParam ? b_.doubleType() : promoted(t);
    if (u->op == Op::BitNot && operandType->kind != TypeKind::Int) {
        error(u->loc, "script.type.operator", "'~' needs an int, not " + operandType->name,
              "convert first: ~toInt(x)");
        return u;
    }
    u->operand =
        convert(u->operand, QualType{operandType, false, false}, u->loc, "the operand of " + spelt);
    u->qt = QualType{operandType, false, false};
    if (u->operand->constant) {
        u->constant = true;
        if (operandType->kind == TypeKind::Int) {
            const auto v = static_cast<std::uint32_t>(u->operand->constInt);
            const std::uint32_t r = u->op == Op::Minus ? 0u - v : u->op == Op::BitNot ? ~v : v;
            if (u->op == Op::Minus && u->operand->constInt == INT32_MIN)
                error(u->loc, "script.constant.overflow",
                      "negating the smallest int overflows, which C++ refuses",
                      "compute it in double");
            u->constInt = static_cast<std::int32_t>(r);
            u->constValue = static_cast<double>(u->constInt);
        } else if (operandType->kind == TypeKind::Float) {
            const float v = static_cast<float>(u->operand->constValue);
            u->constValue = static_cast<double>(u->op == Op::Minus ? -v : v);
        } else {
            u->constValue = u->op == Op::Minus ? -u->operand->constValue : u->operand->constValue;
        }
    }
    return u;
}

namespace {

// C++'s int arithmetic on two's complement (exports build with -fwrapv).
// `overflow` says the exact result does not fit: C++ refuses that in a
// constant expression, -fwrapv or not.
std::int64_t intOp(Op op, std::int64_t a, std::int64_t b, bool& overflow) {
    const auto x = static_cast<std::uint32_t>(a), y = static_cast<std::uint32_t>(b);
    std::uint32_t r = 0;
    const auto exact = [&](std::int64_t v) { overflow = v < INT32_MIN || v > INT32_MAX; };
    switch (op) {
        case Op::Add:
            exact(a + b);
            r = x + y;
            break;
        case Op::Sub:
            exact(a - b);
            r = x - y;
            break;
        case Op::Mul:
            exact(a * b);
            r = x * y;
            break;
        // Invalid divisors already have a diagnostic, but folding still
        // visits the expression. Do not execute undefined arithmetic in
        // the compiler while reporting an invalid script.
        case Op::Div:
            return b <= 0 ? 0 : static_cast<std::int32_t>(a) / static_cast<std::int32_t>(b);
        case Op::Mod:
            return b <= 0 ? 0 : static_cast<std::int32_t>(a) % static_cast<std::int32_t>(b);
        case Op::BitAnd:
            r = x & y;
            break;
        case Op::BitOr:
            r = x | y;
            break;
        case Op::BitXor:
            r = x ^ y;
            break;
        case Op::Shl:
            r = x << (y & 31u);
            break;
        case Op::Shr:
            return static_cast<std::int32_t>(a) >> (y & 31u);
        default:
            break;
    }
    return static_cast<std::int32_t>(r);
}

template <class T>
bool compared(Op op, T a, T b) {
    return op == Op::Lt   ? a < b
           : op == Op::Le ? a <= b
           : op == Op::Gt ? a > b
           : op == Op::Ge ? a >= b
           : op == Op::Eq ? a == b
                          : a != b;
}

template <class T>
T computed(Op op, T a, T b) {
    return op == Op::Add ? a + b : op == Op::Sub ? a - b : op == Op::Mul ? a * b : a / b;
}

}  // namespace

Expr* Sema::checkBinary(BinaryExpr* bin) {
    const Op op = bin->op;
    if (op == Op::Comma) {
        // A value even where C++ has a reference: nothing here resolves a
        // comma to storage, so (a, b) = 1 is refused and a struct is dropped.
        bin->left = check(bin->left);
        bin->right = check(bin->right);
        const Type* t = bin->right->type();
        if (!t) return bin;
        if (t->kind == TypeKind::Object && t->builtin == b_.param()) {
            t = b_.doubleType();
            bin->right = convert(bin->right, QualType{t, false, false}, bin->loc, "the value");
        }
        const bool simple = t->isScalar() || t->kind == TypeKind::String;
        bin->qt = QualType{simple ? t : b_.voidType(), false, false};
        return bin;
    }
    if (op == Op::And || op == Op::Or) {
        bin->left = condition(bin->left);
        bin->right = condition(bin->right);
        bin->qt = QualType{b_.boolType(), false, false};
        if (bin->left->constant && bin->right->constant) {
            bin->constant = true;
            bin->constInt = op == Op::And ? (bin->left->constInt && bin->right->constInt)
                                          : (bin->left->constInt || bin->right->constInt);
            bin->constValue = static_cast<double>(bin->constInt);
        }
        return bin;
    }
    bin->left = check(bin->left);
    bin->right = check(bin->right);
    const Type* lt = bin->left->type();
    const Type* rt = bin->right->type();
    if (!lt || !rt) return bin;
    auto numeric = [&](const Type* t) {
        return t->isArithmetic() || (t->kind == TypeKind::Object && t->builtin == b_.param());
    };
    auto asArith = [&](const Type* t) { return t->kind == TypeKind::Object ? b_.doubleType() : t; };
    const bool comparison = isComparison(op);
    const std::string spelt = "'" + spelling(op) + "'";

    // Two values of one scoped enum compare.
    if (lt->kind == TypeKind::Enum || rt->kind == TypeKind::Enum) {
        if (comparison && lt == rt) {
            bin->operandType = lt;
            bin->qt = QualType{b_.boolType(), false, false};
            return bin;
        }
        error(bin->loc, "script.type.enum",
              spelt + " between " + lt->name + " and " + rt->name +
                  ": a scoped enum only compares with its own values",
              "compare with a value of the enum, or convert explicitly with static_cast<int>(...)");
        return bin;
    }
    if (!numeric(lt) || !numeric(rt)) {
        const Type* bad = numeric(lt) ? rt : lt;
        error(bin->loc, "script.type.operator", spelt + " needs numbers, not " + article(bad->name),
              "use it on numbers; index an Array or a Buffer for one of its elements");
        return bin;
    }
    const Type* l = promoted(asArith(lt));
    const Type* r = promoted(asArith(rt));
    if (needsInts(op) && (l->isFloating() || r->isFloating())) {
        error(bin->loc, "script.type.operator",
              spelt + " needs ints, not " + (l->isFloating() ? l->name : r->name),
              op == Op::Mod ? "for the remainder of doubles use fmod(x, y)"
                            : "convert with toInt(x) first, or keep the arithmetic in double");
        return bin;
    }
    const Type* common = isShift(op) ? l : arithmeticResult(l, r);
    bin->operandType = common;
    if (isShift(op)) {
        bin->left = convert(bin->left, QualType{l, false, false}, bin->loc, "the left of " + spelt);
        bin->right =
            convert(bin->right, QualType{r, false, false}, bin->loc, "the right of " + spelt);
        if (!bin->right->constant || bin->right->constInt < 0 || bin->right->constInt > 31)
            error(bin->right->loc, "script.ub.shift",
                  "a shift amount must be a constant from 0 to 31 (C++ leaves other amounts "
                  "undefined)",
                  "shift by a literal, or multiply/divide by a power of two");
    } else {
        bin->left =
            convert(bin->left, QualType{common, false, false}, bin->loc, "the left of " + spelt);
        bin->right =
            convert(bin->right, QualType{common, false, false}, bin->loc, "the right of " + spelt);
    }
    if ((op == Op::Div || op == Op::Mod) && common->kind == TypeKind::Int) {
        if (!bin->right->constant || bin->right->constInt <= 0)
            error(bin->right->loc, "script.ub.division",
                  std::string("integer ") + (op == Op::Div ? "division" : "remainder") +
                      " needs a positive constant divisor (C++ leaves a zero divisor undefined)",
                  op == Op::Div
                      ? "use idiv(a, b), which gives 0 for b == 0, or divide doubles"
                      : "use imod(a, b), or wrap(i, n) for an index that must stay in 0..n-1");
    }
    bin->qt = QualType{comparison ? b_.boolType() : common, false, false};
    // Constant folding, as C++ evaluates the same operation.
    if (bin->left->constant && bin->right->constant) {
        bin->constant = true;
        if (common->kind == TypeKind::Int) {
            const std::int64_t a = bin->left->constInt, b = bin->right->constInt;
            if (comparison) {
                bin->constInt = compared(op, a, b);
            } else {
                bool overflow = false;
                bin->constInt = intOp(op, a, b, overflow);
                if (overflow)
                    error(bin->loc, "script.constant.overflow",
                          "this constant arithmetic overflows int, which C++ refuses",
                          "compute it in double, or split it so each step fits in int");
            }
            bin->constValue = static_cast<double>(bin->constInt);
        } else if (common->kind == TypeKind::Float) {
            const float a = static_cast<float>(bin->left->constValue),
                        b = static_cast<float>(bin->right->constValue);
            if (comparison) {
                bin->constInt = compared(op, a, b);
                bin->constValue = static_cast<double>(bin->constInt);
            } else {
                bin->constValue = static_cast<double>(computed(op, a, b));
            }
        } else {
            const double a = bin->left->constValue, b = bin->right->constValue;
            if (comparison) {
                bin->constInt = compared(op, a, b);
                bin->constValue = static_cast<double>(bin->constInt);
            } else {
                bin->constValue = computed(op, a, b);
            }
        }
    }
    return bin;
}

Expr* Sema::checkAssign(AssignExpr* a) {
    a->target = check(a->target);
    if (a->value->kind == ExprKind::InitList)
        a->value->qt = QualType{b_.initListType(), false, false};
    else
        a->value = check(a->value);
    const Type* t = a->target->type();
    if (!t || !a->value->type()) return a;
    if (!requireModifiable(a->target, a->loc, "assignment")) return a;
    a->qt = QualType{t, false, false};
    a->lvalue = true;
    if (a->op == Op::Assign) {
        a->value = convert(a->value, QualType{t, false, false}, a->loc, "the assigned value");
        return a;
    }
    // Compound: target op value, in the usual arithmetic conversions' type,
    // then converted back to the target's type.
    const Op op = a->op;
    const std::string spelt = "'" + a->spelling() + "'";
    const Type* vt = a->value->type();
    const bool vParam = vt->kind == TypeKind::Object && vt->builtin == b_.param();
    if (!t->isArithmetic() || !(vt->isArithmetic() || vParam)) {
        error(a->loc, "script.type.operator", spelt + " needs numbers",
              "use it on numbers; index an Array or a Buffer for one of its elements");
        return a;
    }
    const Type* l = promoted(t);
    const Type* r = promoted(vParam ? b_.doubleType() : vt);
    if (needsInts(op) && (l->isFloating() || r->isFloating())) {
        error(a->loc, "script.type.operator", spelt + " needs ints",
              op == Op::Mod ? std::string("for doubles write x = fmod(x, y)")
                            : "convert with toInt(x) first");
        return a;
    }
    const Type* common = isShift(op) ? l : arithmeticResult(l, r);
    if (common->isFloating() && t->kind == TypeKind::Int) {
        error(a->loc, "script.type.float_to_int",
              spelt + " computes in " + common->name + " and stores the result in an int",
              kToIntHint);
        return a;
    }
    if (t->kind == TypeKind::Bool) {
        error(a->loc, "script.type.operator", spelt + " on a bool",
              "assign the bool a condition instead");
        return a;
    }
    a->operandType = common;
    a->value = convert(a->value, QualType{isShift(op) ? r : common, false, false}, a->loc,
                       "the right of " + spelt);
    if ((op == Op::Div || op == Op::Mod) && common->kind == TypeKind::Int &&
        (!a->value->constant || a->value->constInt <= 0))
        error(a->value->loc, "script.ub.division",
              "integer division needs a positive constant divisor", "use idiv(a, b) or imod(a, b)");
    if (isShift(op) && (!a->value->constant || a->value->constInt < 0 || a->value->constInt > 31))
        error(a->value->loc, "script.ub.shift", "a shift amount must be a constant from 0 to 31",
              "shift by a literal from 0 to 31, or multiply instead");
    return a;
}

Expr* Sema::checkConditional(ConditionalExpr* c) {
    c->cond = condition(c->cond);
    c->then = check(c->then);
    c->otherwise = check(c->otherwise);
    const Type* a = c->then->type();
    const Type* b = c->otherwise->type();
    if (!a || !b) return c;
    if (a == b) {
        c->qt = QualType{a, c->then->qt.isConst || c->otherwise->qt.isConst, false};
        c->lvalue = c->then->lvalue && c->otherwise->lvalue;
        // Lowering an lvalue selection chooses an address, including when
        // its arms are otherwise register-only scalar locals.
        if (c->lvalue) markAddressTaken(c);
        if (!a->isScalar() && !c->lvalue && a->kind != TypeKind::Object &&
            a->kind != TypeKind::String)
            error(c->loc, "script.type.conditional",
                  "both branches of ?: must be variables to choose between " + a->name,
                  "choose with if/else instead");
        if (c->cond->constant && c->then->constant && c->otherwise->constant) {
            c->constant = true;
            c->constInt = c->cond->constInt ? c->then->constInt : c->otherwise->constInt;
            c->constValue = c->cond->constInt ? c->then->constValue : c->otherwise->constValue;
        }
        if (a->kind == TypeKind::Object && a->builtin == b_.param()) c->lvalue = true;
        return c;
    }
    auto arith = [&](const Type* t) {
        return t->isArithmetic()                                           ? t
               : (t->kind == TypeKind::Object && t->builtin == b_.param()) ? b_.doubleType()
                                                                           : nullptr;
    };
    const Type* x = arith(a);
    const Type* y = arith(b);
    if (!x || !y) {
        error(c->loc, "script.type.conditional",
              "the branches of ?: have different types: " + a->name + " and " + b->name,
              "convert one branch so both have the same type");
        return c;
    }
    const Type* common = arithmeticResult(promoted(x), promoted(y));
    if (x->kind == TypeKind::Bool && y->kind == TypeKind::Bool) common = b_.boolType();
    c->then = convert(c->then, QualType{common, false, false}, c->loc, "a branch of ?:");
    c->otherwise = convert(c->otherwise, QualType{common, false, false}, c->loc, "a branch of ?:");
    c->qt = QualType{common, false, false};
    if (c->cond->constant && c->then->constant && c->otherwise->constant) {
        c->constant = true;
        c->constInt = c->cond->constInt ? c->then->constInt : c->otherwise->constInt;
        c->constValue = c->cond->constInt ? c->then->constValue : c->otherwise->constValue;
    }
    return c;
}

Expr* Sema::checkCast(CastExpr* c) {
    if (c->cast == CastKind::Implicit) return c;
    const Type* t = resolve(c->target);
    if (!t) return c;
    if (c->operand && c->operand->kind == ExprKind::InitList) {
        // T{...}: list-initialization of a value.
        c->operand->qt = QualType{b_.initListType(), false, false};
        Expr* v = convert(c->operand, QualType{t, false, false}, c->loc, t->name + "{...}");
        c->qt = QualType{t, false, false};
        c->operand = v;
        c->constant = v->constant;
        c->constInt = v->constInt;
        c->constValue = v->constValue;
        if (!t->isScalar() && !declarable(t))
            error(c->loc, "script.type.temporary", t->name + " cannot be made as a temporary",
                  "declare a member or a variable of it, then use that");
        return c;
    }
    c->operand = check(c->operand);
    const Type* f = c->operand->type();
    if (!f) return c;
    c->qt = QualType{t, false, false};
    if (!t->isScalar()) {
        error(c->loc, "script.type.cast",
              "a cast converts between numbers and enums, not to " + t->name,
              "convert to double, float, int, bool or an enum");
        return c;
    }
    const bool fromParam = f->kind == TypeKind::Object && f->builtin == b_.param();
    if (fromParam) f = b_.doubleType();
    if (!f->isScalar()) {
        error(c->loc, "script.type.cast",
              "cannot convert " + article(c->operand->type()->name) + " to " + t->name,
              "a cast converts numbers and enums; read one element or field first");
        return c;
    }
    if (f->isFloating() && (t->kind == TypeKind::Int || t->kind == TypeKind::Enum)) {
        error(c->loc, "script.type.float_to_int", "converting " + f->name + " to " + t->name,
              kToIntHint);
        return c;
    }
    if (t->kind == TypeKind::Enum && f->kind != TypeKind::Int && f != t) {
        error(c->loc, "script.type.cast",
              "an enum is made from an int: static_cast<" + t->name + ">(i)",
              "static_cast<" + t->name + ">(i)");
        return c;
    }
    if (f->kind == TypeKind::Enum && t != f && t->kind != TypeKind::Int) {
        error(c->loc, "script.type.cast", "an enum converts to int: static_cast<int>(value)",
              "static_cast<int>(value)");
        return c;
    }
    if (fromParam) c->operand = implicitCast(c->operand, b_.doubleType(), true);
    if (c->operand->constant) {
        c->constant = true;
        if (t->kind == TypeKind::Double)
            c->constValue = f->isFloating() ? c->operand->constValue
                                            : static_cast<double>(c->operand->constInt);
        else if (t->kind == TypeKind::Float)
            c->constValue =
                static_cast<double>(f->isFloating() ? static_cast<float>(c->operand->constValue)
                                                    : static_cast<float>(c->operand->constInt));
        else if (t->kind == TypeKind::Bool)
            c->constInt =
                f->isFloating() ? c->operand->constValue != 0.0 : c->operand->constInt != 0;
        else
            c->constInt = c->operand->constInt;
        if (t->isIntegral() || t->kind == TypeKind::Enum)
            c->constValue = static_cast<double>(c->constInt);
    }
    return c;
}

Expr* Sema::check(Expr* e) {
    if (!e) return e;
    if (e->type() && e->kind != ExprKind::InitList) return e;  // already checked
    switch (e->kind) {
        case ExprKind::IntLit: {
            auto* l = static_cast<IntLitExpr*>(e);
            l->qt = QualType{b_.intType(), true, false};
            l->constant = true;
            l->constInt = l->value;
            l->constValue = static_cast<double>(l->value);
            return l;
        }
        case ExprKind::FloatLit: {
            auto* l = static_cast<FloatLitExpr*>(e);
            l->qt = QualType{l->isFloat ? b_.floatType() : b_.doubleType(), true, false};
            l->constant = true;
            l->constValue = l->value;
            return l;
        }
        case ExprKind::BoolLit: {
            auto* l = static_cast<BoolLitExpr*>(e);
            l->qt = QualType{b_.boolType(), true, false};
            l->constant = true;
            l->constInt = l->value;
            l->constValue = l->value ? 1.0 : 0.0;
            return l;
        }
        case ExprKind::StringLit:
            e->qt = QualType{b_.stringType(), true, false};
            return e;
        case ExprKind::NullLit:
            e->qt = QualType{b_.nullType(), true, false};
            return e;
        case ExprKind::Name: {
            auto* n = static_cast<NameExpr*>(e);
            Expr* r = checkName(n);
            if (r->kind == ExprKind::Name) {
                auto* rn = static_cast<NameExpr*>(r);
                if (!rn->qt.type &&
                    (rn->ref == RefKind::Function || rn->ref == RefKind::Method ||
                     rn->ref == RefKind::Builtin || rn->ref == RefKind::BuiltinMethod)) {
                    // Only meaningful as a callee; checkCall reads it.
                    rn->qt = QualType{b_.voidType(), true, false};
                    if (!inCallee_)
                        error(e->loc, "script.call.missing_parens",
                              "'" + rn->path.back() + "' is a function; call it with ()",
                              rn->path.back() == "sampleRate" ? "sampleRate()"
                                                              : rn->path.back() + "()");
                } else if (!rn->qt.type && rn->ref == RefKind::Type) {
                    rn->qt = QualType{b_.voidType(), true, false};
                    error(e->loc, "script.name.type",
                          "'" + rn->path.back() + "' is a type, not a value",
                          "use a variable of that type");
                }
            }
            return r;
        }
        case ExprKind::Member: {
            Expr* r = checkMember(static_cast<MemberExpr*>(e));
            if (r->kind == ExprKind::Member) {
                auto* m = static_cast<MemberExpr*>(r);
                if (!m->qt.type &&
                    (m->ref == RefKind::Method || m->ref == RefKind::BuiltinMethod)) {
                    m->qt = QualType{b_.voidType(), true, false};
                    if (!inCallee_)
                        error(e->loc, "script.call.missing_parens",
                              "'" + m->member + "' is a member function; call it with ()",
                              m->member + "()");
                }
            } else if (r->kind == ExprKind::Name && !r->qt.type) {
                r->qt = QualType{b_.voidType(), true, false};
            }
            return r;
        }
        case ExprKind::Index:
            return checkIndex(static_cast<IndexExpr*>(e));
        case ExprKind::Call: {
            auto* c = static_cast<CallExpr*>(e);
            if (c->callee->kind == ExprKind::Name || c->callee->kind == ExprKind::Member) {
                const bool savedCallee = inCallee_;
                inCallee_ = true;
                c->callee = check(c->callee);
                inCallee_ = savedCallee;
            }
            Expr* r = checkCall(c);
            if (!r->qt.type) r->qt = QualType{b_.voidType(), false, false};
            return r;
        }
        case ExprKind::Unary:
            return checkUnary(static_cast<UnaryExpr*>(e));
        case ExprKind::Binary:
            return checkBinary(static_cast<BinaryExpr*>(e));
        case ExprKind::Assign:
            return checkAssign(static_cast<AssignExpr*>(e));
        case ExprKind::Conditional:
            return checkConditional(static_cast<ConditionalExpr*>(e));
        case ExprKind::Cast:
            return checkCast(static_cast<CastExpr*>(e));
        case ExprKind::InitList:
            e->qt = QualType{b_.initListType(), false, false};
            return e;
        case ExprKind::This:
            error(e->loc, "script.unsupported.this", "'this' is only usable as this->member",
                  "write this->member, or the member's name alone");
            e->qt = QualType{b_.voidType(), false, false};
            return e;
        case ExprKind::TypeName:
            error(e->loc, "script.name.type", "a type is not a value",
                  "use a variable of that type");
            e->qt = QualType{b_.voidType(), false, false};
            return e;
    }
    return e;
}

}  // namespace supple::scriptc
