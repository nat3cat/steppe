// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Checks that need the whole program: C++'s unspecified evaluation order, what
// audio code may call.
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "sema.h"
#include "walk.h"

namespace supple::scriptc {

bool Sema::overlaps(const Access& a, const Access& b) {
    if (a.root == Access::Unknown || b.root == Access::Unknown) return true;
    if (a.root != b.root) return false;
    const size_t n = std::min(a.path.size(), b.path.size());
    for (size_t i = 0; i < n; ++i)
        if (a.path[i] && b.path[i] && a.path[i] != b.path[i]) return false;
    return true;
}

bool Sema::conflict(const Effects& a, const Effects& b) const {
    for (const Access& w : a.writes) {
        for (const Access& r : b.reads)
            if (overlaps(w, r)) return true;
        for (const Access& x : b.writes)
            if (overlaps(w, x)) return true;
    }
    for (const Access& w : b.writes)
        for (const Access& r : a.reads)
            if (overlaps(w, r)) return true;
    return false;
}

// The storage an lvalue designates.
bool Sema::storage(Expr* e, Access& out) {
    if (!e) return false;
    switch (e->kind) {
        case ExprKind::Name: {
            auto* n = static_cast<NameExpr*>(e);
            if (n->ref == RefKind::Local && n->var) {
                if (n->var->qt.isRef && !n->var->isParam) {
                    // A reference local is what it was bound to; unknown
                    // storage (overlapping everything) if that is unknown.
                    auto it = aliases_.find(n->var);
                    if (it != aliases_.end()) {
                        out = it->second;
                        return true;
                    }
                    out.root = Access::Unknown;
                    return true;
                }
                // A reference parameter stays the parameter: the function's
                // summary maps it to the caller's argument.
                out.root = n->var->id;
                return true;
            }
            if (n->ref == RefKind::Field) {
                out.root = Access::Self;
                out.path = {n->field};
                return true;
            }
            return false;
        }
        case ExprKind::Member: {
            auto* m = static_cast<MemberExpr*>(e);
            if (!storage(m->object, out)) return false;
            if (m->ref == RefKind::Field)
                out.path.push_back(m->field);
            else if (m->ref == RefKind::BuiltinField)
                out.path.push_back(nullptr);
            return true;
        }
        case ExprKind::Index: {
            auto* x = static_cast<IndexExpr*>(e);
            const Type* ot = x->object->type();
            if (ot && ot->kind == TypeKind::Object) {
                // Channels are views. Only indexing a writable channel
                // accesses mutable samples, even through a const Block&.
                if (ot->builtin != b_.channel()) return false;
                out.root = Access::Audio;
                return true;
            }
            if (!storage(x->object, out)) return false;
            out.path.push_back(nullptr);
            return true;
        }
        case ExprKind::Cast:
            return storage(static_cast<CastExpr*>(e)->operand, out);
        default:
            return false;
    }
}

Sema::Effects Sema::effectsOf(Expr* e) {
    Effects fx;
    if (!e) return fx;
    auto merge = [&](const Effects& x) {
        fx.reads.insert(fx.reads.end(), x.reads.begin(), x.reads.end());
        fx.writes.insert(fx.writes.end(), x.writes.begin(), x.writes.end());
    };
    auto read = [&](Expr* x) {
        Access a;
        if (storage(x, a)) fx.reads.push_back(std::move(a));
    };
    auto write = [&](Expr* x) {
        Access a;
        if (!storage(x, a)) a.root = Access::Unknown;
        fx.writes.push_back(std::move(a));
    };
    switch (e->kind) {
        case ExprKind::Name:
        case ExprKind::Member:
            read(e);
            if (e->kind == ExprKind::Member) merge(effectsOf(static_cast<MemberExpr*>(e)->object));
            break;
        case ExprKind::Index: {
            auto* x = static_cast<IndexExpr*>(e);
            read(e);
            merge(effectsOf(x->object));
            merge(effectsOf(x->index));
            break;
        }
        case ExprKind::Unary: {
            auto* u = static_cast<UnaryExpr*>(e);
            merge(effectsOf(u->operand));
            if (u->op == Op::Increment || u->op == Op::Decrement) write(u->operand);
            break;
        }
        case ExprKind::Binary: {
            auto* b = static_cast<BinaryExpr*>(e);
            merge(effectsOf(b->left));
            merge(effectsOf(b->right));
            break;
        }
        case ExprKind::Assign: {
            auto* a = static_cast<AssignExpr*>(e);
            merge(effectsOf(a->value));
            merge(effectsOf(a->target));
            write(a->target);
            break;
        }
        case ExprKind::Conditional: {
            auto* c = static_cast<ConditionalExpr*>(e);
            merge(effectsOf(c->cond));
            merge(effectsOf(c->then));
            merge(effectsOf(c->otherwise));
            break;
        }
        case ExprKind::Cast:
            merge(effectsOf(static_cast<CastExpr*>(e)->operand));
            break;
        case ExprKind::InitList:
            for (auto& item : static_cast<InitListExpr*>(e)->items) merge(effectsOf(item.value));
            break;
        case ExprKind::Call: {
            auto* c = static_cast<CallExpr*>(e);
            if (c->object) merge(effectsOf(c->object));
            for (Expr* a : c->args) merge(effectsOf(a));
            if (c->function) {
                const Summary& s = summaries_[c->function];
                if (s.readsAudio) fx.reads.push_back({Access::Audio, {}});
                if (s.writesAudio) fx.writes.push_back({Access::Audio, {}});
                Access base;
                bool known = false;
                if (c->object)
                    known = storage(c->object, base);
                else if (c->implicitThis) {
                    base.root = Access::Self;
                    known = true;
                }
                // What the callee reads of its object: all of it.
                if (known) fx.reads.push_back(base);
                if (s.writesAllOfThis || (!s.writesFields.empty() && !known)) {
                    if (c->object || c->implicitThis)
                        fx.writes.push_back(known ? std::move(base) : Access{Access::Unknown, {}});
                } else if (known) {
                    for (const FieldDecl* f : s.writesFields) {
                        Access w = base;
                        w.path.push_back(f);
                        fx.writes.push_back(std::move(w));
                    }
                }
                for (int i : s.writesParams)
                    if (static_cast<size_t>(i) < c->args.size())
                        write(c->args[static_cast<size_t>(i)]);
            } else if (c->builtinMethod) {
                if (c->builtinMethod->writes == Writes::Self) {
                    if (c->object)
                        write(c->object);
                    else if (c->implicitThis)
                        fx.writes.push_back(Access{Access::Self, {}});
                } else if (c->object) {
                    read(c->object);
                }
            } else if (c->object && c->callee->kind == ExprKind::Member) {
                // Array/Buffer fill() and resize() change the container.
                const std::string& m = static_cast<MemberExpr*>(c->callee)->member;
                if (m == "fill" || m == "resize")
                    write(c->object);
                else
                    read(c->object);
            }
            break;
        }
        default:
            break;
    }
    return fx;
}

void Sema::effects() {
    // What each reference local refers to, for the evaluation-order rule.
    for (FunctionDecl* f : out_.functions)
        forEachRoot(
            f->body, [](Expr*) {},
            [&](VarDecl* v, Expr* target, bool element) {
                Access a;
                if (!storage(target, a)) return;
                if (element) a.path.push_back(nullptr);  // some element
                aliases_[v] = std::move(a);
            });
    // Summaries, callees first (the call graph has no cycles by now).
    std::set<FunctionDecl*> done;
    std::function<void(FunctionDecl*)> summarise = [&](FunctionDecl* f) {
        if (done.count(f)) return;
        done.insert(f);
        for (FunctionDecl* g : f->calls) summarise(g);
        Summary s;
        auto walk = [&](Expr* e) {
            const Effects fx = effectsOf(e);
            for (const Access& r : fx.reads)
                if (r.root == Access::Audio) s.readsAudio = true;
            for (const Access& w : fx.writes) {
                if (w.root == Access::Audio) {
                    s.writesAudio = true;
                } else if (w.root == Access::Self) {
                    if (w.path.empty() || !w.path[0])
                        s.writesAllOfThis = true;
                    else
                        s.writesFields.insert(w.path[0]);
                } else if (w.root == Access::Unknown) {
                    s.writesAllOfThis = true;  // unknown: assume the worst
                    for (size_t i = 0; i < f->params.size(); ++i)
                        if (f->params[i]->qt.isRef && !f->params[i]->qt.isConst)
                            s.writesParams.insert(static_cast<int>(i));
                } else if (w.root >= 0 && static_cast<size_t>(w.root) < f->params.size() &&
                           f->params[static_cast<size_t>(w.root)]->qt.isRef) {
                    s.writesParams.insert(w.root);
                }
            }
        };
        // storage() resolves real writes through a loop variable to its
        // range, including writes made through reference parameters.
        forEachRoot(f->body, walk);
        summaries_[f] = std::move(s);
    };
    for (FunctionDecl* f : out_.functions) summarise(f);
}

void Sema::sequencingIn(Expr* e) {
    if (!e) return;
    auto report = [&](Loc loc) {
        error(loc, "script.ub.order",
              "C++ does not define the order in which these operands are evaluated, and one of "
              "them changes "
              "something the other uses",
              "split it into separate statements: store one result in a local first");
    };
    switch (e->kind) {
        case ExprKind::Binary: {
            auto* b = static_cast<BinaryExpr*>(e);
            sequencingIn(b->left);
            sequencingIn(b->right);
            // &&, ||, the comma and the shifts are sequenced left to right.
            if (b->op == Op::And || b->op == Op::Or || b->op == Op::Comma || isShift(b->op)) return;
            if (conflict(effectsOf(b->left), effectsOf(b->right))) report(b->loc);
            return;
        }
        case ExprKind::Call: {
            auto* c = static_cast<CallExpr*>(e);
            sequencingIn(c->object);
            for (Expr* a : c->args) sequencingIn(a);
            std::vector<Effects> fx;
            for (Expr* a : c->args) fx.push_back(effectsOf(a));
            for (size_t i = 0; i < fx.size(); ++i)
                for (size_t j = i + 1; j < fx.size(); ++j)
                    if (conflict(fx[i], fx[j])) {
                        report(c->args[j]->loc);
                        return;
                    }
            return;
        }
        case ExprKind::Unary:
            sequencingIn(static_cast<UnaryExpr*>(e)->operand);
            return;
        case ExprKind::Assign: {
            auto* a = static_cast<AssignExpr*>(e);
            sequencingIn(a->target);
            sequencingIn(a->value);
            // C++17 evaluates the value first, but compilers differ (GCC
            // reads `i` after `++i` in a[++i] += i), so a source export
            // could compute something else than the player.
            if (conflict(effectsOf(a->target), effectsOf(a->value)))
                error(a->loc, "script.ub.order",
                      "one side of this assignment changes something the other side uses, which "
                      "C++ compilers order differently",
                      "split it into separate statements: change the index or variable first");
            return;
        }
        case ExprKind::Conditional:
            sequencingIn(static_cast<ConditionalExpr*>(e)->cond);
            sequencingIn(static_cast<ConditionalExpr*>(e)->then);
            sequencingIn(static_cast<ConditionalExpr*>(e)->otherwise);
            return;
        case ExprKind::Cast:
            sequencingIn(static_cast<CastExpr*>(e)->operand);
            return;
        case ExprKind::Index:
            sequencingIn(static_cast<IndexExpr*>(e)->object);
            sequencingIn(static_cast<IndexExpr*>(e)->index);
            return;
        case ExprKind::Member:
            sequencingIn(static_cast<MemberExpr*>(e)->object);
            return;
        case ExprKind::InitList:
            for (auto& item : static_cast<InitListExpr*>(e)->items) sequencingIn(item.value);
            return;
        default:
            return;
    }
}

void Sema::sequencing() {
    for (FunctionDecl* f : out_.functions) {
        fn_ = f;
        forEachRoot(f->body, [&](Expr* e) { sequencingIn(e); });
    }
    fn_ = nullptr;
}

// Real-time rules: what audio code may not call.
void Sema::checkRules() {
    for (FunctionDecl* f : out_.functions) {
        if (!(f->contexts & kAudio)) continue;
        const std::function<bool(Expr*)> visit = [&](Expr* e) {
            if (e->kind != ExprKind::Call) return true;
            auto* c = static_cast<CallExpr*>(e);
            // The editor's own built-ins: memberRules() says so.
            const bool editorOnly = (c->builtinMethod && c->builtinMethod->contexts == kUi) ||
                                    (c->builtin && c->builtin->contexts == kUi);
            if (c->builtinMethod && !editorOnly && !(c->builtinMethod->contexts & kAudio))
                error(c->loc, "script.rt.allocation",
                      c->builtinMethod->owner->name + "::" + c->builtinMethod->name +
                          "() allocates memory, which audio code (" + f->name +
                          "(), called from process() or "
                          "update()) may not do",
                      "call it in prepare(), where the sample rate is known and allocating "
                      "is allowed");
            if (c->builtin && !editorOnly && !(c->builtin->contexts & kAudio))
                error(c->loc, "script.rt.allocation",
                      c->builtin->name + "() is not available in audio code",
                      "call it in prepare()");
            if (c->callee->kind == ExprKind::Member &&
                static_cast<MemberExpr*>(c->callee)->member == "resize" && c->object &&
                c->object->type() && c->object->type()->kind == TypeKind::Buffer)
                error(c->loc, "script.rt.allocation",
                      "resize() allocates memory, which audio code (" + f->name + "()) may not do",
                      "size the Buffer in prepare(); in process() use the size it has");
            return true;
        };
        forEachRoot(f->body, [&](Expr* e) { walkExpr(e, visit); });
    }
}

}  // namespace supple::scriptc
