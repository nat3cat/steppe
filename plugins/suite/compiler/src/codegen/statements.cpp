// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Statements. Loops count against the instance's budget.
#include "codegen/codegen.h"

namespace supple::scriptc {

namespace S = supple::script;
namespace D = supple::script::detail;

namespace {

extern "C" void supple_script_budget(void* ctx, int line) {
    auto* in = static_cast<D::Instance*>(ctx);
    if (in->status.budgetExceeded.fetch_add(1, std::memory_order_relaxed) == 0)
        in->status.budgetLine.store(static_cast<std::uint32_t>(line), std::memory_order_relaxed);
}

constexpr int kBudgetOffset = static_cast<int>(offsetof(D::Instance, budget));

}  // namespace

void Codegen::budgetCheck(int line) {
    MIR_reg_t left = ptemp();
    MIR_label_t fine = newLabel();
    emit(MIR_MOV, reg(left), mem(MIR_T_I64, ctxReg_, kBudgetOffset));
    emit(MIR_SUB, reg(left), reg(left), imm(1));
    emit(MIR_MOV, mem(MIR_T_I64, ctxReg_, kBudgetOffset), reg(left));
    emit(MIR_BGE, label(fine), reg(left), imm(0));
    callC(reinterpret_cast<void*>(&supple_script_budget), {Abi::Void, Abi::Ptr, Abi::I32},
          {reg(ctxReg_), imm(line)});
    emit(MIR_JMP, label(exit_));
    place(fine);
}

void Codegen::abortCheck() {
    MIR_reg_t left = ptemp();
    emit(MIR_MOV, reg(left), mem(MIR_T_I64, ctxReg_, kBudgetOffset));
    emit(MIR_BLT, label(exit_), reg(left), imm(0));
}

void Codegen::statement(Stmt* s) {
    if (!s) return;
    switch (s->kind) {
        case StmtKind::Compound:
            for (Stmt* x : static_cast<CompoundStmt*>(s)->body) statement(x);
            return;
        case StmtKind::Empty:
            return;
        case StmtKind::Expr:
            return discard(static_cast<ExprStmt*>(s)->expr);
        case StmtKind::Decl:
            for (VarDecl* v : static_cast<DeclStmt*>(s)->vars) declare(v);
            return;
        case StmtKind::If: {
            auto* i = static_cast<IfStmt*>(s);
            MIR_label_t otherwise = newLabel(), done = newLabel();
            emit(MIR_BF, label(otherwise), value(i->cond));
            statement(i->then);
            emit(MIR_JMP, label(done));
            place(otherwise);
            statement(i->otherwise);
            place(done);
            return;
        }
        case StmtKind::While: {
            auto* w = static_cast<WhileStmt*>(s);
            MIR_label_t top = newLabel(), next = newLabel(), done = newLabel();
            place(top);
            emit(MIR_BF, label(done), value(w->cond));
            loopBody(w->body, done, next);
            place(next);
            budgetCheck(w->loc.line);
            emit(MIR_JMP, label(top));
            place(done);
            return;
        }
        case StmtKind::DoWhile: {
            auto* d = static_cast<DoWhileStmt*>(s);
            MIR_label_t top = newLabel(), next = newLabel(), done = newLabel();
            place(top);
            loopBody(d->body, done, next);
            place(next);
            MIR_op_t c = value(d->cond);
            MIR_reg_t cr = toReg(c, VK::I);
            emit(MIR_BF, label(done), reg(cr));
            budgetCheck(d->loc.line);
            emit(MIR_JMP, label(top));
            place(done);
            return;
        }
        case StmtKind::For: {
            auto* f = static_cast<ForStmt*>(s);
            statement(f->init);
            MIR_label_t top = newLabel(), next = newLabel(), done = newLabel();
            place(top);
            if (f->cond) emit(MIR_BF, label(done), value(f->cond));
            loopBody(f->body, done, next);
            place(next);
            for (Expr* step : f->steps) discard(step);
            budgetCheck(f->loc.line);
            emit(MIR_JMP, label(top));
            place(done);
            return;
        }
        case StmtKind::RangeFor:
            return rangeFor(static_cast<RangeForStmt*>(s));
        case StmtKind::Switch:
            return switchOn(static_cast<SwitchStmt*>(s));
        case StmtKind::Case:
            return;
        case StmtKind::Break:
            emit(MIR_JMP, label(breaks_.back()));
            return;
        case StmtKind::Continue:
            emit(MIR_JMP, label(continues_.back()));
            return;
        case StmtKind::Return: {
            auto* r = static_cast<ReturnStmt*>(s);
            if (r->value && fn_->resultType.type && !fn_->resultType.type->isVoid()) {
                MIR_op_t v =
                    fn_->resultType.isRef ? reg(addressOf(placeOf(r->value))) : value(r->value);
                emit(MIR_new_ret_insn(ctx_, 1, v));
            } else {
                if (r->value) value(r->value);
                emit(MIR_new_ret_insn(ctx_, 0));
            }
            return;
        }
    }
}

void Codegen::declare(VarDecl* v) {
    Local& l = locals_[v];
    const Type* t = v->qt.type;
    if (v->qt.isRef) {
        l.reference = true;
        l.reg = ptemp();
        if (v->init->lvalue && v->init->type() == t) {
            emit(MIR_MOV, reg(l.reg), reg(addressOf(placeOf(v->init))));
        } else {
            int off = 0;
            MIR_reg_t slot = frameSlot(t->size, t->align, off);
            initialize(slot, t, v->init, v->loc.line);
            emit(MIR_MOV, reg(l.reg), reg(slot));
        }
        return;
    }
    if ((t->isScalar() || t->kind == TypeKind::String) && !v->addressTaken) {
        l.inReg = true;
        l.reg = temp(kindOf(t));
        move(kindOf(t), reg(l.reg), v->init ? value(v->init) : zero(kindOf(t)));
        return;
    }
    int off = 0;
    MIR_reg_t addr = frameSlot(t->size, t->align, off);
    l.frame = off;
    initialize(addr, t, v->init, v->loc.line);
}

void Codegen::loopBody(Stmt* body, MIR_label_t done, MIR_label_t next) {
    breaks_.push_back(done);
    continues_.push_back(next);
    statement(body);
    continues_.pop_back();
    breaks_.pop_back();
}

void Codegen::rangeFor(RangeForStmt* r) {
    const Type* rt = r->range->type();
    const Type* el = rt->element;
    MIR_reg_t object = aggregate(r->range);
    const Items items = itemsOf(rt, object);
    const MIR_reg_t i = ptemp();
    MIR_label_t top = newLabel(), next = newLabel(), done = newLabel();
    emit(MIR_MOV, reg(i), imm(0));
    place(top);
    emit(MIR_BGE, label(done), reg(i), reg(items.count));
    MIR_reg_t at = ptemp();
    emit(MIR_MUL, reg(at), reg(i), imm(el->size));
    emit(MIR_ADD, reg(at), reg(at), reg(items.first));
    loopVariable(r->var, el, at);
    loopBody(r->body, done, next);
    place(next);
    emit(MIR_ADD, reg(i), reg(i), imm(1));
    budgetCheck(r->loc.line);
    emit(MIR_JMP, label(top));
    place(done);
}

// A range-based for's variable: the element at `at`, or a copy of it.
void Codegen::loopVariable(VarDecl* v, const Type* element, MIR_reg_t at) {
    Local& l = locals_[v];
    if (v->qt.isRef) {
        l.reference = true;
        l.reg = at;
    } else if (v->qt.type->isScalar() && !v->addressTaken) {
        l.inReg = true;
        l.reg = temp(kindOf(v->qt.type));
        move(kindOf(v->qt.type), reg(l.reg),
             convertValue(load(element, Place{false, at, 0}), element, v->qt.type));
    } else {
        int off = 0;
        MIR_reg_t slot = frameSlot(v->qt.type->size, v->qt.type->align, off);
        l.frame = off;
        if (v->qt.type->isScalar())
            store(v->qt.type, Place{false, slot, 0},
                  convertValue(load(element, Place{false, at, 0}), element, v->qt.type));
        else
            copyBytes(slot, at, element->size);
    }
}

void Codegen::switchOn(SwitchStmt* sw) {
    const MIR_reg_t v = toReg(settled(sw->cond), VK::I);
    MIR_label_t done = newLabel();
    MIR_label_t defaultLabel = done;
    std::vector<MIR_label_t> labels;  // of each case, in order
    for (Stmt* st : sw->body->body)
        if (st->kind == StmtKind::Case) {
            const auto* c = static_cast<CaseStmt*>(st);
            labels.push_back(newLabel());
            if (c->value)
                emit(MIR_BEQ, label(labels.back()), reg(v), imm(c->constValue));
            else
                defaultLabel = labels.back();
        }
    emit(MIR_JMP, label(defaultLabel));
    breaks_.push_back(done);
    auto next = labels.begin();
    for (Stmt* st : sw->body->body)
        if (st->kind == StmtKind::Case)
            place(*next++);
        else
            statement(st);
    breaks_.pop_back();
    place(done);
}

}  // namespace supple::scriptc
