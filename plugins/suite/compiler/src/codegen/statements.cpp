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
            discard(static_cast<ExprStmt*>(s)->expr);
            return;
        case StmtKind::Decl:
            for (VarDecl* v : static_cast<DeclStmt*>(s)->vars) {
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
                    continue;
                }
                if ((t->isScalar() || t->kind == TypeKind::String) && !v->addressTaken) {
                    l.inReg = true;
                    l.reg = temp(kindOf(t));
                    move(kindOf(t), reg(l.reg), v->init ? value(v->init) : zero(kindOf(t)));
                    continue;
                }
                int off = 0;
                MIR_reg_t addr = frameSlot(t->size, t->align, off);
                l.frame = off;
                initialize(addr, t, v->init, v->loc.line);
            }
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
            loops_.push_back({done, next});
            breaks_.push_back(done);
            statement(w->body);
            breaks_.pop_back();
            loops_.pop_back();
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
            loops_.push_back({done, next});
            breaks_.push_back(done);
            statement(d->body);
            breaks_.pop_back();
            loops_.pop_back();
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
            loops_.push_back({done, next});
            breaks_.push_back(done);
            statement(f->body);
            breaks_.pop_back();
            loops_.pop_back();
            place(next);
            for (Expr* step : f->steps) discard(step);
            budgetCheck(f->loc.line);
            emit(MIR_JMP, label(top));
            place(done);
            return;
        }
        case StmtKind::RangeFor: {
            auto* r = static_cast<RangeForStmt*>(s);
            const Type* rt = r->range->type();
            const Type* el = rt->element;
            MIR_reg_t object = aggregate(r->range);
            MIR_reg_t base = ptemp(), count = ptemp(), i = ptemp();
            if (rt->kind == TypeKind::Array) {
                emit(MIR_MOV, reg(base), reg(object));
                emit(MIR_MOV, reg(count), imm(rt->count));
            } else {
                const int itemsOff = el->kind == TypeKind::Double ? D::Layout::bufferItems<double>()
                                     : el->kind == TypeKind::Float ? D::Layout::bufferItems<float>()
                                                                   : D::Layout::bufferItems<int>();
                const int sizeOff = el->kind == TypeKind::Double  ? D::Layout::bufferSize<double>()
                                    : el->kind == TypeKind::Float ? D::Layout::bufferSize<float>()
                                                                  : D::Layout::bufferSize<int>();
                emit(MIR_MOV, reg(base), mem(MIR_T_P, object, itemsOff));
                emit(MIR_MOV, reg(count), mem(MIR_T_I32, object, sizeOff));
            }
            MIR_label_t top = newLabel(), next = newLabel(), done = newLabel();
            emit(MIR_MOV, reg(i), imm(0));
            place(top);
            emit(MIR_BGE, label(done), reg(i), reg(count));
            MIR_reg_t at = ptemp();
            emit(MIR_MUL, reg(at), reg(i), imm(el->size));
            emit(MIR_ADD, reg(at), reg(at), reg(base));
            VarDecl* v = r->var;
            Local& l = locals_[v];
            if (v->qt.isRef) {
                l.reference = true;
                l.reg = at;
            } else if (v->qt.type->isScalar() && !v->addressTaken) {
                l.inReg = true;
                l.reg = temp(kindOf(v->qt.type));
                move(kindOf(v->qt.type), reg(l.reg),
                     convertValue(load(el, Place{false, at, 0}), el, v->qt.type));
            } else {
                int off = 0;
                MIR_reg_t slot = frameSlot(v->qt.type->size, v->qt.type->align, off);
                l.frame = off;
                if (v->qt.type->isScalar())
                    store(v->qt.type, Place{false, slot, 0},
                          convertValue(load(el, Place{false, at, 0}), el, v->qt.type));
                else
                    copyBytes(slot, at, el->size);
            }
            loops_.push_back({done, next});
            breaks_.push_back(done);
            statement(r->body);
            breaks_.pop_back();
            loops_.pop_back();
            place(next);
            emit(MIR_ADD, reg(i), reg(i), imm(1));
            budgetCheck(r->loc.line);
            emit(MIR_JMP, label(top));
            place(done);
            return;
        }
        case StmtKind::Switch: {
            auto* sw = static_cast<SwitchStmt*>(s);
            MIR_reg_t v = toReg(value(sw->cond), VK::I);
            if (sw->cond->lvalue) {
                MIR_reg_t copy = temp(VK::I);
                emit(MIR_MOV, reg(copy), reg(v));
                v = copy;
            }
            MIR_label_t done = newLabel();
            std::map<CaseStmt*, MIR_label_t> labels;
            MIR_label_t defaultLabel = done;
            for (Stmt* st : sw->body->body)
                if (st->kind == StmtKind::Case) {
                    auto* c = static_cast<CaseStmt*>(st);
                    labels[c] = newLabel();
                    if (!c->value) defaultLabel = labels[c];
                }
            for (auto& [c, l] : labels)
                if (c->value) emit(MIR_BEQ, label(l), reg(v), imm(c->constValue));
            emit(MIR_JMP, label(defaultLabel));
            breaks_.push_back(done);
            for (Stmt* st : sw->body->body) {
                if (st->kind == StmtKind::Case) {
                    place(labels[static_cast<CaseStmt*>(st)]);
                    continue;
                }
                statement(st);
            }
            breaks_.pop_back();
            place(done);
            return;
        }
        case StmtKind::Case:
            return;
        case StmtKind::Break:
            emit(MIR_JMP, label(breaks_.back()));
            return;
        case StmtKind::Continue:
            emit(MIR_JMP, label(loops_.back().second));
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

}  // namespace supple::scriptc
