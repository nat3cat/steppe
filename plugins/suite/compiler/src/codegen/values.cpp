// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Expressions: a value in a register, in the type C++ computes it in.
#include "codegen/codegen.h"

namespace supple::scriptc {

namespace D = supple::script::detail;

MIR_op_t Codegen::convertValue(MIR_op_t v, const Type* from, const Type* to) {
    if (from == to || (from->isIntegral() && to->kind == TypeKind::Int) ||
        (from->kind == TypeKind::Enum && to->kind == TypeKind::Int) ||
        (from->kind == TypeKind::Int && to->kind == TypeKind::Enum))
        return v;
    const VK fk = kindOf(from), tk = kindOf(to);
    MIR_reg_t r = temp(tk);
    if (to->kind == TypeKind::Bool) {
        // Nonzero is true; NaN is nonzero.
        if (fk == VK::D)
            emit(MIR_DNE, reg(r), v, MIR_new_double_op(ctx_, 0.0));
        else if (fk == VK::F)
            emit(MIR_FNE, reg(r), v, MIR_new_float_op(ctx_, 0.0f));
        else
            emit(MIR_NE, reg(r), v, imm(0));
        return reg(r);
    }
    if (fk == VK::I && tk == VK::D)
        emit(MIR_I2D, reg(r), v);
    else if (fk == VK::I && tk == VK::F)
        emit(MIR_I2F, reg(r), v);
    else if (fk == VK::F && tk == VK::D)
        emit(MIR_F2D, reg(r), v);
    else if (fk == VK::D && tk == VK::F)
        emit(MIR_D2F, reg(r), v);
    else
        move(tk, reg(r), v);  // never: float to int is refused by sema
    return reg(r);
}

namespace {
struct Codes {
    MIR_insn_code_t i, f, d;
    MIR_insn_code_t of(VK k) const { return k == VK::I ? i : k == VK::F ? f : d; }
};
// MIR's instruction for an operator on each kind of number. Sema has refused
// the pairs that have none.
Codes codes(Op op) {
    constexpr MIR_insn_code_t none = MIR_INVALID_INSN;
    switch (op) {
        case Op::Add:
            return {MIR_ADD, MIR_FADD, MIR_DADD};
        case Op::Sub:
            return {MIR_SUB, MIR_FSUB, MIR_DSUB};
        case Op::Mul:
            return {MIR_MUL, MIR_FMUL, MIR_DMUL};
        case Op::Div:
            return {MIR_DIVS, MIR_FDIV, MIR_DDIV};
        case Op::Mod:
            return {MIR_MODS, none, none};
        case Op::BitAnd:
            return {MIR_AND, none, none};
        case Op::BitOr:
            return {MIR_OR, none, none};
        case Op::BitXor:
            return {MIR_XOR, none, none};
        case Op::Shl:
            return {MIR_LSH, none, none};
        case Op::Shr:
            return {MIR_RSH, none, none};
        case Op::Lt:
            return {MIR_LT, MIR_FLT, MIR_DLT};
        case Op::Le:
            return {MIR_LE, MIR_FLE, MIR_DLE};
        case Op::Gt:
            return {MIR_GT, MIR_FGT, MIR_DGT};
        case Op::Ge:
            return {MIR_GE, MIR_FGE, MIR_DGE};
        case Op::Eq:
            return {MIR_EQ, MIR_FEQ, MIR_DEQ};
        case Op::Ne:
            return {MIR_NE, MIR_FNE, MIR_DNE};
        default:
            return {none, none, none};
    }
}
}  // namespace

// `a op b` on two values of type t: a number of that type, or a comparison's
// int.
MIR_op_t Codegen::arithmetic(Op op, const Type* t, MIR_op_t a, MIR_op_t b) {
    const VK k = kindOf(t);
    MIR_reg_t r = temp(isComparison(op) ? VK::I : k);
    emit(codes(op).of(k), reg(r), a, b);
    const bool canOverflow = op == Op::Add || op == Op::Sub || op == Op::Mul || op == Op::Div ||
                             op == Op::Mod || op == Op::Shl;
    if (k == VK::I && canOverflow) wrap32(r);
    return reg(r);
}

MIR_op_t Codegen::value(Expr* e) {
    const Type* t = e->type();
    if (e->constant && t && t->isScalar()) return constant(e);
    switch (e->kind) {
        case ExprKind::StringLit: {
            // Text the program keeps, for as long as its code exists.
            program_->strings.push_back(
                std::make_unique<std::string>(static_cast<StringLitExpr*>(e)->value));
            return imm(reinterpret_cast<std::int64_t>(program_->strings.back()->c_str()));
        }
        case ExprKind::Name: {
            auto* n = static_cast<NameExpr*>(e);
            if (n->ref == RefKind::Local || n->ref == RefKind::Field) return load(t, placeOf(e));
            break;
        }
        case ExprKind::Member: {
            auto* m = static_cast<MemberExpr*>(e);
            if (m->ref == RefKind::Field || m->ref == RefKind::BuiltinField)
                return load(t, placeOf(e));
            break;
        }
        case ExprKind::Index: {
            auto* x = static_cast<IndexExpr*>(e);
            const Type* ot = x->object->type();
            if (ot->kind == TypeKind::Object &&
                (ot->builtin == b_.channel() || ot->builtin == b_.inputChannel()))
                return load(t, channelElement(x, ot->builtin == b_.channel()));
            return load(t, placeOf(e));
        }
        case ExprKind::Call:
            return call(static_cast<CallExpr*>(e));
        case ExprKind::Cast: {
            auto* c = static_cast<CastExpr*>(e);
            if (c->operand && c->operand->kind == ExprKind::InitList) {
                if (t->isScalar()) {
                    auto* list = static_cast<InitListExpr*>(c->operand);
                    return list->items.empty() ? zero(kindOf(t)) : value(list->items[0].value);
                }
                break;
            }
            if (c->userConversion) {
                // Param's operator double: its value.
                Place p = placeOf(c->operand);
                MIR_reg_t r = temp(VK::D);
                emit(MIR_DMOV, reg(r), mem(MIR_T_D, p.reg, p.disp + D::Layout::paramValue));
                return reg(r);
            }
            return convertValue(value(c->operand), c->operand->type(), t);
        }
        case ExprKind::Unary: {
            auto* u = static_cast<UnaryExpr*>(e);
            if (u->op == Op::Increment || u->op == Op::Decrement) {
                MIR_op_t result{};
                increment(u, result);
                return result;
            }
            MIR_op_t v = value(u->operand);
            const VK k = kindOf(t);
            MIR_reg_t r = temp(k);
            if (u->op == Op::Minus) {
                if (k == VK::D)
                    emit(MIR_DNEG, reg(r), v);
                else if (k == VK::F)
                    emit(MIR_FNEG, reg(r), v);
                else
                    emit(MIR_NEG, reg(r), v), wrap32(r);
            } else if (u->op == Op::Plus) {
                move(k, reg(r), v);
            } else if (u->op == Op::Not) {
                emit(MIR_EQ, reg(r), v, imm(0));
            } else if (u->op == Op::BitNot) {
                emit(MIR_XOR, reg(r), v, imm(-1));
            }
            return reg(r);
        }
        case ExprKind::Binary: {
            auto* bin = static_cast<BinaryExpr*>(e);
            const Op op = bin->op;
            if (op == Op::And || op == Op::Or) {
                MIR_reg_t r = temp(VK::I);
                MIR_label_t done = newLabel();
                emit(MIR_MOV, reg(r), value(bin->left));
                emit(op == Op::And ? MIR_BF : MIR_BT, label(done), reg(r));
                emit(MIR_MOV, reg(r), value(bin->right));
                place(done);
                return reg(r);
            }
            if (op == Op::Comma) {
                discard(bin->left);
                return settled(bin->right);
            }
            // Sema has refused operands whose effects could interfere, so
            // evaluating left then right is what any C++ order would give.
            MIR_op_t a = value(bin->left);
            MIR_op_t c = value(bin->right);
            return arithmetic(op, bin->operandType, a, c);
        }
        case ExprKind::Assign: {
            Place p = assign(static_cast<AssignExpr*>(e));
            return t->isScalar() || t->kind == TypeKind::String ? load(t, p) : imm(0);
        }
        case ExprKind::Conditional: {
            auto* c = static_cast<ConditionalExpr*>(e);
            const VK k = kindOf(t);
            MIR_reg_t r = temp(k);
            MIR_label_t otherwise = newLabel(), done = newLabel();
            emit(MIR_BF, label(otherwise), value(c->cond));
            move(k, reg(r), value(c->then));
            emit(MIR_JMP, label(done));
            place(otherwise);
            move(k, reg(r), value(c->otherwise));
            place(done);
            return reg(r);
        }
        default:
            break;
    }
    if (!t || !t->isScalar()) {
        // Evaluated for its effects only.
        if (e->kind == ExprKind::Call) call(static_cast<CallExpr*>(e));
        return imm(0);
    }
    diags_.error(e->loc, "script.internal", "internal error: no code for this expression",
                 "please report it");
    return zero(kindOf(t));
}

MIR_op_t Codegen::settled(Expr* e) {
    const MIR_op_t v = value(e);
    if (!e->lvalue || v.mode != MIR_OP_REG) return v;
    const VK k = kindOf(e->type());
    const MIR_reg_t copy = temp(k);
    move(k, reg(copy), v);
    return reg(copy);
}

// Runs an expression whose result nobody reads. It may be an object, which
// value() has no register for.
void Codegen::discard(Expr* e) {
    if (e->constant) return;
    switch (e->kind) {
        case ExprKind::Call:
            call(static_cast<CallExpr*>(e));
            return;
        case ExprKind::Assign:
            assign(static_cast<AssignExpr*>(e));
            return;
        case ExprKind::Conditional: {
            auto* c = static_cast<ConditionalExpr*>(e);
            MIR_label_t otherwise = newLabel(), done = newLabel();
            emit(MIR_BF, label(otherwise), value(c->cond));
            discard(c->then);
            emit(MIR_JMP, label(done));
            place(otherwise);
            discard(c->otherwise);
            place(done);
            return;
        }
        case ExprKind::Binary: {
            auto* bin = static_cast<BinaryExpr*>(e);
            if (bin->op != Op::Comma) {
                value(e);
                return;
            }
            discard(bin->left);
            discard(bin->right);
            return;
        }
        case ExprKind::Cast: {
            // A conversion alone does nothing; braces hold expressions of their own.
            Expr* operand = static_cast<CastExpr*>(e)->operand;
            if (operand->kind != ExprKind::InitList) {
                discard(operand);
                return;
            }
            [[fallthrough]];
        }
        default:
            if (e->type()->isScalar() || e->type()->kind == TypeKind::String)
                value(e);
            else
                placeOf(e);
            return;
    }
}

}  // namespace supple::scriptc
