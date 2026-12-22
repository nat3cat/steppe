// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Walks over a checked function: its expressions, and the member each names.
#pragma once

#include <functional>
#include <vector>

#include "sema.h"

namespace supple::scriptc {

// Every expression in a statement, outermost first; `visit` returns false to
// skip an expression's own subexpressions.
inline void walkExpr(Expr* e, const std::function<bool(Expr*)>& visit) {
    if (!e || !visit(e)) return;
    switch (e->kind) {
        case ExprKind::Member:
            walkExpr(static_cast<MemberExpr*>(e)->object, visit);
            return;
        case ExprKind::Index:
            walkExpr(static_cast<IndexExpr*>(e)->object, visit);
            walkExpr(static_cast<IndexExpr*>(e)->index, visit);
            return;
        case ExprKind::Call: {
            auto* c = static_cast<CallExpr*>(e);
            walkExpr(c->object, visit);
            for (Expr* a : c->args) walkExpr(a, visit);
            return;
        }
        case ExprKind::Unary:
            walkExpr(static_cast<UnaryExpr*>(e)->operand, visit);
            return;
        case ExprKind::Binary:
            walkExpr(static_cast<BinaryExpr*>(e)->left, visit);
            walkExpr(static_cast<BinaryExpr*>(e)->right, visit);
            return;
        case ExprKind::Assign:
            walkExpr(static_cast<AssignExpr*>(e)->target, visit);
            walkExpr(static_cast<AssignExpr*>(e)->value, visit);
            return;
        case ExprKind::Conditional:
            walkExpr(static_cast<ConditionalExpr*>(e)->cond, visit);
            walkExpr(static_cast<ConditionalExpr*>(e)->then, visit);
            walkExpr(static_cast<ConditionalExpr*>(e)->otherwise, visit);
            return;
        case ExprKind::Cast:
            walkExpr(static_cast<CastExpr*>(e)->operand, visit);
            return;
        case ExprKind::InitList:
            for (auto& item : static_cast<InitListExpr*>(e)->items) walkExpr(item.value, visit);
            return;
        case ExprKind::IntLit:
        case ExprKind::FloatLit:
        case ExprKind::BoolLit:
        case ExprKind::StringLit:
        case ExprKind::NullLit:
        case ExprKind::Name:
        case ExprKind::This:
        case ExprKind::TypeName:
            return;
    }
}

struct NoBindings {
    void operator()(VarDecl*, Expr*, bool) const {}
};

// A statement's top-level expressions in source order: `root(e)` for each,
// and `bind(var, target, element)` for each reference variable, after its
// initializer (a declaration) or its range (`element`, before the body).
template <class Root, class Bind = NoBindings>
void forEachRoot(Stmt* s, const Root& root, const Bind& bind = {}) {
    if (!s) return;
    auto expr = [&](Expr* e) {
        if (e) root(e);
    };
    auto stmt = [&](Stmt* x) { forEachRoot(x, root, bind); };
    switch (s->kind) {
        case StmtKind::Compound:
            for (Stmt* x : static_cast<CompoundStmt*>(s)->body) stmt(x);
            return;
        case StmtKind::Expr:
            expr(static_cast<ExprStmt*>(s)->expr);
            return;
        case StmtKind::Decl:
            for (VarDecl* v : static_cast<DeclStmt*>(s)->vars) {
                expr(v->init);
                if (v->qt.isRef && v->init) bind(v, v->init, false);
            }
            return;
        case StmtKind::If:
            expr(static_cast<IfStmt*>(s)->cond);
            stmt(static_cast<IfStmt*>(s)->then);
            stmt(static_cast<IfStmt*>(s)->otherwise);
            return;
        case StmtKind::For:
            stmt(static_cast<ForStmt*>(s)->init);
            expr(static_cast<ForStmt*>(s)->cond);
            for (Expr* step : static_cast<ForStmt*>(s)->steps) expr(step);
            stmt(static_cast<ForStmt*>(s)->body);
            return;
        case StmtKind::RangeFor: {
            auto* r = static_cast<RangeForStmt*>(s);
            expr(r->range);
            if (r->var && r->var->qt.isRef && r->range) bind(r->var, r->range, true);
            stmt(r->body);
            return;
        }
        case StmtKind::While:
            expr(static_cast<WhileStmt*>(s)->cond);
            stmt(static_cast<WhileStmt*>(s)->body);
            return;
        case StmtKind::DoWhile:
            stmt(static_cast<DoWhileStmt*>(s)->body);
            expr(static_cast<DoWhileStmt*>(s)->cond);
            return;
        case StmtKind::Switch:
            expr(static_cast<SwitchStmt*>(s)->cond);
            stmt(static_cast<SwitchStmt*>(s)->body);
            return;
        case StmtKind::Return:
            expr(static_cast<ReturnStmt*>(s)->value);
            return;
        case StmtKind::Case:  // The label is a compile-time constant.
        case StmtKind::Break:
        case StmtKind::Continue:
        case StmtKind::Empty:
            return;
    }
}

// A direct reference to a field of the plugin, including explicit this->.
inline FieldDecl* pluginField(Expr* e, const StructDecl* owner) {
    FieldDecl* field = nullptr;
    if (e->kind == ExprKind::Name) field = static_cast<NameExpr*>(e)->field;
    if (e->kind == ExprKind::Member) field = static_cast<MemberExpr*>(e)->field;
    return field && field->owner == owner ? field : nullptr;
}

// The field an expression designates or is part of, e.g. voices in voices[2].env.
inline FieldDecl* rootField(Expr* e, const StructDecl* owner) {
    while (e) {
        if (auto* field = pluginField(e, owner)) return field;
        switch (e->kind) {
            case ExprKind::Member:
                e = static_cast<MemberExpr*>(e)->object;
                continue;
            case ExprKind::Index:
                e = static_cast<IndexExpr*>(e)->object;
                continue;
            case ExprKind::Cast:
                e = static_cast<CastExpr*>(e)->operand;
                continue;
            default:
                return nullptr;
        }
    }
    return nullptr;
}

}  // namespace supple::scriptc
