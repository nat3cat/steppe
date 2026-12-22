// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Checks that need the whole program: C++'s unspecified evaluation order, what
// audio code may call, and which side of the plugin owns each member.
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "sema.h"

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

namespace {

// Every expression in a statement, outermost first; `visit` returns false to
// skip an expression's own subexpressions.
void walkExpr(Expr* e, const std::function<bool(Expr*)>& visit) {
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

}  // namespace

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
            // &&, || and the shifts are sequenced left to right.
            if (b->op == Op::And || b->op == Op::Or || isShift(b->op)) return;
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

namespace {

// A direct reference to a field of the plugin, including explicit this->.
FieldDecl* pluginField(Expr* e, const StructDecl* owner) {
    FieldDecl* field = nullptr;
    if (e->kind == ExprKind::Name) field = static_cast<NameExpr*>(e)->field;
    if (e->kind == ExprKind::Member) field = static_cast<MemberExpr*>(e)->field;
    return field && field->owner == owner ? field : nullptr;
}

// The field an expression designates or is part of, e.g. voices in voices[2].env.
FieldDecl* rootField(Expr* e, const StructDecl* owner) {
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

// An Array of numbers (or of such Arrays): bytes with no runtime object in
// them, with no shared state or host bindings.
bool plainNumbers(const Type* t) {
    if (!t || t->kind != TypeKind::Array || t->members || t->shared || !t->element) return false;
    return t->element->isScalar() || plainNumbers(t->element);
}

// Audio and editor hooks run on separate instances. Between prepare and
// reset, the audio instance retains its untouched numeric arrays and its
// read-only Buffers. Keep everything else, including Shared members and
// objects the host can write. Modules use their own reset protocol.
void audioState(PluginModel& p, const std::set<const FieldDecl*>& named,
                const std::set<const FieldDecl*>& changed) {
    const auto* plugin = p.decl;
    if (plugin->isClass || p.kind == PluginKind::None || p.kind == PluginKind::Module) return;
    std::vector<const FieldDecl*> skipped;
    std::vector<std::string> kept;
    for (const FieldDecl* field : plugin->fields) {
        if (field->isStatic) continue;
        const Type* t = field->qt.type;
        // A const member (refused above) could not be assigned back.
        if (!t || field->qt.isConst || field->name.empty()) return;
        const bool unusedArray = plainNumbers(t) && !named.contains(field);
        const bool fixedBuffer = t->kind == TypeKind::Buffer && t->element &&
                                 t->element->isArithmetic() && !changed.contains(field);
        if (unusedArray || fixedBuffer)
            skipped.push_back(field);
        else
            kept.push_back(field->name);
    }
    // Nothing left out, or nothing kept: the whole struct, which an empty
    // list means to a source export.
    if (skipped.empty() || kept.empty()) return;
    p.audioSkipped = std::move(skipped);
    p.audioStateMembers = std::move(kept);
}

std::string hookList(std::uint8_t contexts) {
    std::string out;
    if (contexts & kInit) out += "prepare()";
    if (contexts & kAudio) out += std::string(out.empty() ? "" : " and ") + "process()";
    if (contexts & kUi) out += std::string(out.empty() ? "" : " and ") + "the editor";
    return out;
}

}  // namespace

// Record member reads and possible writes for resets and editor isolation.
// Editor code (editor(), draw(), pointer() and what they
// call) runs on the main thread, in an instance of the plugin struct of its
// own that shares only parameters and Shared members with the audio code's.
// So a member only one side uses is that side's, and one both use is
// refused; editor code reads parameters and Shared members and never
// assigns them, changing a parameter only by edit() in pointer(), as a user
// would; and each side calls only the built-ins it has.
void Sema::memberRules() {
    const PluginModel& p = out_.plugin;
    if (!p.decl) return;
    const StructDecl* plugin = p.decl;
    if (p.pointer && !p.draw)
        error(p.pointer->loc, "script.editor.pointer",
              "pointer() acts on what draw() draws, and the plugin has no draw()",
              "add void draw(Canvas& g) and draw what the pointer moves; without it the plugin "
              "has the automatic editor, which never calls pointer()");
    // What draw() and editor() reach, where a parameter may not be edited.
    std::set<const FunctionDecl*> drawing;
    std::function<void(const FunctionDecl*)> reach = [&](const FunctionDecl* f) {
        if (!f || !drawing.insert(f).second) return;
        for (const FunctionDecl* g : f->calls) reach(g);
    };
    reach(p.draw);
    reach(p.editor);
    auto edits = [&](const CallExpr* c) {
        return c->builtinMethod &&
               ((c->builtinMethod->owner == b_.param() &&
                 (c->builtinMethod->name == "edit" || c->builtinMethod->name == "editNormalized" ||
                  c->builtinMethod->name == "reset")) ||
                c->builtinMethod->name == "playNote");
    };
    struct Use {
        FunctionDecl* f = nullptr;
        Loc loc;
    };
    std::map<FieldDecl*, std::vector<Use>> uses;
    std::set<const FieldDecl*> named, changed;  // audio hooks and their callees
    for (FunctionDecl* f : out_.functions) {
        if (!f->contexts) continue;
        const bool ui = f->contexts & kUi;
        const bool other = f->contexts & (kInit | kAudio);
        auto changes = [&](Expr* target, Loc loc) {
            // Count mutable reference bindings as writes, including arguments
            // and range variables. An unresolved target (e.g. a conditional)
            // can designate any of its fields, so keep each of them.
            if (f->contexts & kAudio) {
                if (const auto* field = rootField(target, plugin)) {
                    changed.insert(field);
                } else {
                    walkExpr(target, [&](Expr* part) {
                        if (const auto* member = rootField(part, plugin)) changed.insert(member);
                        return true;
                    });
                }
            }
            if (!ui) return;
            FieldDecl* field = rootField(target, plugin);
            if (!field || !field->qt.type) return;
            if (Builtins::isShared(field->qt.type))
                error(loc, "script.editor.shared_write",
                      "editor code reads '" + field->name + "'; only the audio code sets it",
                      "draw what " +
                          std::string(field->qt.type->kind == TypeKind::Array ? "it holds"
                                                                              : "get() returns") +
                          ", and keep the editor's own state in a member only editor code uses");
            else if ((field->qt.type->kind == TypeKind::Object &&
                      field->qt.type->builtin == b_.param()) ||
                     (field->qt.type->members && field->qt.type->element->builtin == b_.param()))
                error(loc, "script.editor.param_write",
                      "editor code cannot assign the parameter '" + field->name + "'",
                      "change it as a user would: " + field->name +
                          ".edit(value) in pointer(), or a control in editor(): e.knob(" +
                          field->name + ", x, y, w, h)");
        };
        std::function<bool(Expr*)> visit = [&](Expr* e) -> bool {
            switch (e->kind) {
                case ExprKind::Name:
                case ExprKind::Member:
                    if (FieldDecl* field = pluginField(e, plugin); field && !field->isStatic) {
                        uses[field].push_back(Use{f, e->loc});
                        if (f->contexts & kAudio) named.insert(field);
                    }
                    return true;
                case ExprKind::Index:
                    if (ui && b_.isPort(static_cast<IndexExpr*>(e)->object->type()))
                        error(e->loc, "script.editor.port",
                              "port samples belong to the module's audio code",
                              "send what the face displays through a Shared member; panel() places "
                              "jacks by port member");
                    return true;
                case ExprKind::Assign:
                    changes(static_cast<AssignExpr*>(e)->target, e->loc);
                    return true;
                case ExprKind::Unary: {
                    auto* u = static_cast<UnaryExpr*>(e);
                    if (u->op == Op::Increment || u->op == Op::Decrement)
                        changes(u->operand, e->loc);
                    return true;
                }
                case ExprKind::Call: {
                    auto* c = static_cast<CallExpr*>(e);
                    if (c->object && c->object->type() && c->object->type()->members &&
                        c->callee->kind == ExprKind::Member &&
                        static_cast<MemberExpr*>(c->callee)->member == "size")
                        return false;  // declaration-array size is compile-time metadata
                    // Built-ins each side has.
                    const std::uint8_t has = c->builtinMethod ? c->builtinMethod->contexts
                                             : c->builtin     ? c->builtin->contexts
                                                              : (kInit | kAudio | kUi);
                    const std::string name = c->builtinMethod ? c->builtinMethod->name
                                             : c->builtin     ? c->builtin->name
                                                              : std::string();
                    if (ui && !(has & kUi))
                        error(c->loc, "script.editor.call",
                              name + "() is not available in editor code (" + f->name + "())",
                              "editor code draws and reads; leave " + name + "() to " +
                                  hookList(has));
                    if (other && has == kUi)
                        error(c->loc, "script.editor.call",
                              name + "() is the editor's, and " + f->name + "() is " +
                                  hookList(f->contexts & (kInit | kAudio)) + " code",
                              name == "playNote" ? "a note it plays reaches the audio code as the "
                                                   "host's do, through startVoice()"
                              : edits(c) ? "the audio code reads the parameter; a user, or "
                                           "pointer(), changes it"
                                         : "call it from draw() or editor(); share what they need "
                                           "with a Shared member");
                    if (ui && edits(c) && drawing.count(f))
                        error(c->loc, "script.editor.edit",
                              name +
                                  (name == "playNote"
                                       ? "() plays a note as a user would, and "
                                       : "() changes the parameter as a user would, and ") +
                                  f->name + "() " +
                                  (f == p.draw     ? "draws"
                                   : f == p.editor ? "lays the editor out"
                                                   : "is called while drawing") +
                                  ", where no user acts",
                              "call it from pointer(), on a Press, Drag, Release or Wheel");
                    // What a call changes: its object, through a method that
                    // changes it, and arguments bound to non-const references.
                    if (c->builtinMethod && c->builtinMethod->writes == Writes::Self && c->object)
                        changes(c->object, c->loc);
                    if (!c->builtinMethod && !c->builtin && !c->function && c->object &&
                        c->callee->kind == ExprKind::Member) {
                        // Container intrinsics have no signature. Only size()
                        // is known to leave the underlying storage alone.
                        if (static_cast<MemberExpr*>(c->callee)->member != "size")
                            changes(c->object, c->loc);
                    }
                    if (c->function) {
                        if (c->object && !c->function->isConst) changes(c->object, c->loc);
                        for (size_t i = 0; i < c->args.size() && i < c->function->params.size();
                             ++i)
                            if (c->function->params[i]->qt.isRef &&
                                !c->function->params[i]->qt.isConst)
                                changes(c->args[i], c->args[i]->loc);
                    }
                    if ((f->contexts & kAudio) && (c->builtin || c->builtinMethod)) {
                        const auto& params =
                            c->builtin ? c->builtin->params : c->builtinMethod->params;
                        for (size_t i = 0; i < c->args.size() && i < params.size(); ++i)
                            if (params[i].isRef && !params[i].isConst)
                                changes(c->args[i], c->args[i]->loc);
                    }
                    // A control's parameter or file, named in editor(), is
                    // not a use of it: the control finds it by name.
                    if (c->builtinMethod && (c->builtinMethod->owner == b_.editor() ||
                                             c->builtinMethod->owner == b_.cls("Panel"))) {
                        walkExpr(c->object, visit);
                        for (size_t i = 0; i < c->args.size(); ++i) {
                            const Type* pt = i < c->builtinMethod->params.size()
                                                 ? c->builtinMethod->params[i].type
                                                 : nullptr;
                            if (!(pt && pt->kind == TypeKind::Object))
                                walkExpr(c->args[i], visit);
                            else if (c->args[i]->kind == ExprKind::Index)
                                walkExpr(static_cast<IndexExpr*>(c->args[i])->index, visit);
                        }
                        return false;
                    }
                    return true;
                }
                default:
                    return true;
            }
        };
        forEachRoot(
            f->body, [&](Expr* e) { walkExpr(e, visit); },
            [&](VarDecl* v, Expr* target, bool) {
                if (!v->qt.isConst) changes(target, v->loc);
            });
    }
    audioState(out_.plugin, named, changed);
    for (FieldDecl* field : plugin->fields) {
        auto found = uses.find(field);
        if (found == uses.end()) continue;
        const std::vector<Use>& list = found->second;
        const Type* t = field->qt.type;
        if (!t || Builtins::isShared(t) ||
            (t->kind == TypeKind::Object && t->builtin == b_.param()) ||
            (t->members && t->element->builtin == b_.param()))
            continue;
        const Use* firstUi = nullptr;
        const Use* firstOther = nullptr;
        for (const Use& u : list) {
            if ((u.f->contexts & kUi) && !firstUi) firstUi = &u;
            if ((u.f->contexts & (kInit | kAudio)) && !firstOther) firstOther = &u;
        }
        if (!firstUi) continue;
        if (b_.isFile(t)) {
            error(firstUi->loc, "script.editor.file",
                  "editor code cannot read the file member '" + field->name + "'",
                  "show it with e.file(" + field->name +
                      ", x, y, w, h) in editor(), and share what draw() needs through a Shared "
                      "member");
            continue;
        }
        if (firstOther)
            error(firstUi->loc, "script.editor.member",
                  "'" + field->name + "' is the audio code's (" + firstOther->f->name +
                      "() uses it), and " + firstUi->f->name +
                      "() is editor code, which has a copy of the plugin of its own",
                  "share what the editor needs: a Shared<double> member set() in process() and "
                  "read with "
                  "get() in draw(); or give the editor a member of its own");
    }
}

}  // namespace supple::scriptc
