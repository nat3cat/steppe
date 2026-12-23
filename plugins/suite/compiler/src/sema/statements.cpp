// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Functions and statements, and the ways control can leave them.
#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "sema.h"

namespace supple::scriptc {

void Sema::signature(FunctionDecl* f) {
    const InStruct scope(*this, f->owner, false);
    const Type* r = resolve(f->result, true);
    f->resultType = QualType{r, f->result->isConst, f->result->isRef};
    if (r && !r->isVoid() && !r->isScalar() && !f->result->isRef)
        error(f->result->loc, "script.function.result",
              f->name + "() returns " + r->name +
                  " by value; a function returns a number, a bool, an enum or nothing",
              r->kind == TypeKind::String
                  ? "draw the text where it is made: void " + f->name +
                        "(Canvas& g, double x, double y) that calls g.fillText()"
                  : "fill a struct passed by reference instead: void " + f->name + "(" + r->name +
                        "& out)");
    // File and parameter members live as long as the plugin. Share one with
    // the caller without copying it or exposing a reference into a stack frame.
    if (f->result->isRef && !(f->owner && !f->isStatic && f->owner->base != PluginKind::None &&
                              f->result->isConst && r && r->kind == TypeKind::Object &&
                              (r->builtin == b_.param() || r->builtin == b_.audioFile())))
        error(f->result->loc, "script.function.result_reference",
              "only a plugin method selecting a parameter or an audio file may return a reference",
              "return const Param&, const AudioFile& or an index");
    if (f->isConstexpr)
        error(f->loc, "script.unsupported.constexpr_function",
              "constexpr functions are not in the subset",
              "drop constexpr; constants are written with literals and arithmetic");
    for (VarDecl* p : f->params) {
        const Type* t = resolve(p->spec);
        p->qt = QualType{t, p->spec->isConst, p->spec->isRef};
        if (!t) continue;
        const bool hasModule =
            std::any_of(allStructs_.begin(), allStructs_.end(),
                        [](const StructDecl* s) { return s->base == PluginKind::Module; });
        if (t->members && b_.isPort(t->element) && !hasModule)
            error(p->loc, "script.module.array_location", "ports belong to a Module",
                  "plugins process a Block; modules use Input and Output members");
        if (b_.isPort(t) && !hasModule)
            error(p->loc, "script.module.port_location", "ports belong to a Module",
                  "plugins process a Block; modules use Input and Output members");
        if (t->kind == TypeKind::Object && t->builtin == b_.cls("Panel") && !hasModule)
            error(p->loc, "script.plugin.panel", "Panel is a module's layout builder",
                  "use Editor& in a plugin's editor() hook");
        if (!p->spec->isRef && !t->isScalar() && t->kind != TypeKind::String) {
            if (t->kind == TypeKind::Object && t->builtin == b_.block())
                error(p->loc, "script.function.parameter",
                      "a Block is passed by reference: Block& io", "write Block& io");
            else
                error(p->loc, "script.function.parameter",
                      "'" + p->name + "' takes " + t->name + " by value, which copies it",
                      "take it by reference: " + std::string(copyable(t) ? "const " : "") +
                          t->name + "& " + p->name);
        }
        if (p->init) {
            const InStruct later(*this, f->owner, true);
            p->init =
                convert(check(p->init), p->qt, p->init->loc, "the default of '" + p->name + "'");
            if (!p->init->constant)
                error(p->init->loc, "script.constant.required",
                      "a default argument must be a constant",
                      "use a literal or a constexpr constant");
        }
    }
}

void Sema::checkLocal(VarDecl* v) {
    const VarDecl* outer = declaring_;
    declaring_ = v;
    checkLocalDecl(v);
    declaring_ = outer;
    // One mistake here is one error: later uses of the name are not unknown.
    if (scopes_.empty() || !scopes_.back().count(v->name)) declareLocal(v);
}

void Sema::checkLocalDecl(VarDecl* v) {
    TypeSpec* spec = v->spec;
    if (spec->isAuto) {
        if (!v->init) {
            error(v->loc, "script.local.auto", "auto needs a value to take its type from",
                  "give it a value (auto x = 0.0;) or write its type (double x = 0.0;)");
            return;
        }
        if (v->init->kind == ExprKind::InitList) {
            error(v->loc, "script.local.auto",
                  "auto with braces deduces std::initializer_list in C++",
                  "write the type: double " + v->name + " = ...;");
            return;
        }
        v->init = check(v->init);
        const Type* t = v->init->type();
        if (!t) return;
        if (t->isVoid() || t->kind == TypeKind::Null) {
            error(v->loc, "script.local.auto", "'" + v->name + "' has no value to take",
                  "write its type instead of auto, and give it a number");
            return;
        }
        if (!spec->isRef && t->members) {
            error(v->loc, "script.module.array_location", "declaration arrays are module members",
                  "use a reference to the bank or an indexed element; do not copy it in a script");
            return;
        }
        if (!spec->isRef && b_.isPort(t)) {
            error(v->loc, "script.module.port_location", "auto would copy a module port",
                  "refer to the module's port with auto& or const auto&");
            return;
        }
        if (!spec->isRef && Builtins::isShared(t)) {
            error(v->loc, "script.shared.where", "auto would copy the " + t->name + " member",
                  t->kind == TypeKind::Array ? "refer to it: const auto& " + v->name + " = ...;"
                                             : "read it: auto " + v->name + " = ....get();");
            return;
        }
        if (!spec->isRef && holdsParams(t)) {
            error(v->loc, "script.local.param_copy", "auto would copy parameters",
                  "refer to them: const auto& " + v->name + " = ...;");
            return;
        }
        if (!spec->isRef && t->kind == TypeKind::Object && t->builtin == b_.param()) {
            error(v->loc, "script.local.param_copy", "auto would copy the parameter object",
                  "write double " + v->name + " = " + "...; to read its value");
            return;
        }
        if (!spec->isRef && (b_.isFile(t) || b_.isSource(t))) {
            error(v->loc, b_.isFile(t) ? "script.local.file" : "script.local.source",
                  "auto would copy the " + t->name + " member",
                  "refer to it: auto& " + v->name + " = ...;");
            return;
        }
        v->qt = QualType{t, spec->isConst || spec->isConstexpr, spec->isRef};
        if (spec->isRef) {
            // auto& binds what it is given, keeping its constness.
            if (!v->init->lvalue) {
                if (!spec->isConst) {
                    error(v->loc, "script.local.reference",
                          "auto& needs a variable or a member to refer to",
                          "write auto " + v->name + " = ...; for a copy");
                    return;
                }
                if (!t->isScalar()) {
                    error(v->loc, "script.local.reference", "a reference to a temporary " + t->name,
                          "store it in a variable: auto " + v->name + " = ...;");
                    return;
                }
                v->qt.isRef = false;  // const auto& to a temporary number: a constant copy
            } else {
                v->qt.isConst = v->qt.isConst || v->init->qt.isConst;
                markAddressTaken(v->init);
            }
        } else {
            if (!copyable(t)) {
                error(v->loc, "script.type.copy", t->name + " holds memory and cannot be copied",
                      "refer to it: auto& " + v->name + " = ...;");
                return;
            }
            if (t->kind == TypeKind::Object && t->builtin == b_.block()) {
                error(v->loc, "script.local.block", "auto would copy the Block",
                      "use the Block itself, or auto& io2 = io;");
                return;
            }
            if (t->kind == TypeKind::Object && t->builtin == b_.param()) return;
            if (t->isScalar())
                v->init = convert(v->init, QualType{t, false, false}, v->loc, "'" + v->name + "'");
        }
        declareLocal(v);
        return;
    }
    const Type* t = resolve(spec);
    if (!t) return;
    v->qt = QualType{t, spec->isConst || spec->isConstexpr, spec->isRef};
    if (spec->isStatic && !spec->isConstexpr)
        error(v->loc, "script.local.static", "a static local would be shared by every instance",
              "make it a member");
    if (!spec->isRef) {
        if (t->members) {
            error(v->loc, "script.module.array_location", "declaration arrays are module members",
                  "declare the bank in Module and pass it by reference");
            return;
        }
        if (b_.isPort(t)) {
            error(v->loc, "script.module.port_location", "ports are members of the module struct",
                  "declare an Input or Output member from a port factory; pass it by reference");
            return;
        }
        if (Builtins::isShared(t)) {
            error(
                v->loc, "script.shared.where", "Shared members belong to the plugin struct",
                "declare it there, or use a plain " +
                    (t->kind == TypeKind::Array ? std::string("Array<") + t->element->name + ", N>"
                                                : t->builtin->sharedValue->name) +
                    " here");
            return;
        }
        if (t->kind == TypeKind::String && !v->init) {
            error(v->loc, "script.local.uninitialized",
                  "give '" + v->name + "' its text where it is declared",
                  "const char* " + v->name + " = format(\"%.1f\", x);");
            return;
        }
        if (t->kind == TypeKind::Object && t->builtin == b_.param()) {
            error(v->loc, "script.param.location", "parameters are members of the plugin struct",
                  "declare it as a member of the plugin struct: Param gain = decibels(...);");
            return;
        }
        if (b_.isSource(t)) {
            error(v->loc, "script.source.location", "sources are members of the plugin struct",
                  "refer to one (Source& " + v->name +
                      " = ...;), or declare it as a member: Source lfo = voiceSource(\"LFO\");");
            return;
        }
        if (b_.isFile(t)) {
            error(v->loc, "script.file.location", "files are members of the plugin struct",
                  "refer to one (" + t->name + "& " + v->name +
                      " = ...;), or declare it as a member: " +
                      (t->builtin == b_.convolver() ? "Convolver room = impulseResponse(\"Room\");"
                                                    : "AudioFile sample = audioFile(\"Sample\");"));
            return;
        }
        if (t->kind == TypeKind::Object && t->builtin->resource) {
            error(v->loc, "script.local.resource",
                  t->name +
                      " allocates its memory, so it can only be a member of the plugin (sized in "
                      "prepare())",
                  "declare it as a member: " + t->name + " " + v->name + ";");
            return;
        }
        if (t->kind == TypeKind::Buffer) {
            error(v->loc, "script.local.resource", "a Buffer allocates, so it can only be a member",
                  "for scratch space in process() use a fixed Array<" + t->element->name + ", N>");
            return;
        }
        if (!declarable(t) && !(t->kind == TypeKind::Object && v->init)) {
            error(v->loc, "script.local.type", t->name + " cannot be declared in a function",
                  "make it a member of the plugin struct, set up in prepare()");
            return;
        }
        if (t->size > kMaxFrameBytes) {
            error(v->loc, "script.local.size",
                  "'" + v->name + "' is " + std::to_string(t->size) +
                      " bytes, more than a function's 64 KiB of locals",
                  "make it a member of the plugin");
            return;
        }
    }
    if (!v->init) {
        if (spec->isRef) {
            error(v->loc, "script.local.reference", "a reference must be bound when it is declared",
                  "bind it where it is declared: DelayLine& line = lines[c];");
            return;
        }
        if (t->isScalar()) {
            error(v->loc, "script.local.uninitialized",
                  "give '" + v->name + "' a value (C++ leaves an unset variable undefined)",
                  t->name + " " + v->name + " = " + (t->kind == TypeKind::Bool ? "false" : "0") +
                      ";");
            return;
        }
        if (t->kind == TypeKind::Object && !t->builtin->declarable) {
            error(v->loc, "script.local.uninitialized", t->name + " needs a value",
                  "refer to an existing one: " + t->name + "& x = ...;");
            return;
        }
        declareLocal(v);
        return;
    }
    const bool braced = v->init->kind == ExprKind::InitList;
    v->init = convert(check(v->init), v->qt, v->loc, "'" + v->name + "'", braced);
    if (spec->isConstexpr && !(v->init && v->init->constant))
        error(v->loc, "script.constant.required", "a constexpr variable needs a constant value",
              "use literals, constexpr constants and arithmetic on them, or drop constexpr");
    declareLocal(v);
}

void Sema::checkBlock(CompoundStmt* c, bool newScope) {
    if (newScope) scopes_.emplace_back();
    for (Stmt* s : c->body) checkStmt(s);
    if (newScope) scopes_.pop_back();
}

// The statement a loop repeats. Its braces share the scope of the loop's own
// variables, so C++ does not let it declare one of their names again.
void Sema::checkBody(Stmt* s) {
    if (s && s->kind == StmtKind::Compound)
        checkBlock(static_cast<CompoundStmt*>(s), false);
    else
        checkStmt(s);
}

void Sema::checkStmt(Stmt* s) {
    if (!s) return;
    switch (s->kind) {
        case StmtKind::Empty:
            return;
        case StmtKind::Compound:
            return checkBlock(static_cast<CompoundStmt*>(s));
        case StmtKind::Expr: {
            Expr*& e = static_cast<ExprStmt*>(s)->expr;
            e = check(e);
            return;
        }
        case StmtKind::Decl:
            for (VarDecl* v : static_cast<DeclStmt*>(s)->vars) checkLocal(v);
            return;
        case StmtKind::If: {
            auto* i = static_cast<IfStmt*>(s);
            if (i->isConstexpr)
                error(i->loc, "script.unsupported.if_constexpr",
                      "if constexpr is not in the subset", "write if");
            i->cond = condition(i->cond);
            checkScoped(i->then);
            checkScoped(i->otherwise);
            return;
        }
        case StmtKind::For: {
            auto* f = static_cast<ForStmt*>(s);
            const Scope scope(*this);
            checkStmt(f->init);
            if (f->cond) f->cond = condition(f->cond);
            if (f->step) f->step = check(f->step);
            ++loopDepth_;
            checkBody(f->body);
            --loopDepth_;
            return;
        }
        case StmtKind::RangeFor:
            return checkRangeFor(static_cast<RangeForStmt*>(s));
        case StmtKind::While: {
            auto* w = static_cast<WhileStmt*>(s);
            w->cond = condition(w->cond);
            ++loopDepth_;
            checkScoped(w->body);
            --loopDepth_;
            return;
        }
        case StmtKind::DoWhile: {
            auto* d = static_cast<DoWhileStmt*>(s);
            ++loopDepth_;
            checkScoped(d->body);
            --loopDepth_;
            d->cond = condition(d->cond);
            return;
        }
        case StmtKind::Switch:
            return checkSwitch(static_cast<SwitchStmt*>(s));
        case StmtKind::Case:
            error(s->loc, "script.switch.case_outside",
                  "a case label belongs directly inside a switch's braces",
                  "put it inside a switch: switch (x) { case 1: ... break; }");
            return;
        case StmtKind::Break:
            if (loopDepth_ == 0 && switchDepth_ == 0)
                error(s->loc, "script.statement.break", "break outside a loop or a switch",
                      "remove it, or use return to leave the function");
            return;
        case StmtKind::Continue:
            if (loopDepth_ == 0)
                error(s->loc, "script.statement.continue", "continue outside a loop",
                      "remove it: continue only skips to a loop's next turn");
            return;
        case StmtKind::Return:
            return checkReturn(static_cast<ReturnStmt*>(s));
    }
}

// A branch or a loop's body: a scope of its own, with or without braces.
void Sema::checkScoped(Stmt* s) {
    const Scope scope(*this);
    checkStmt(s);
}

void Sema::checkRangeFor(RangeForStmt* r) {
    r->range = check(r->range);
    const Type* rt = r->range->type();
    const Scope scope(*this);
    if (rt && (rt->kind == TypeKind::Array || rt->kind == TypeKind::Buffer)) {
        if (!r->range->lvalue)
            error(r->range->loc, "script.loop.range",
                  "loop over a variable or a member, not a temporary",
                  "store it in a variable first, then loop over that");
        if (loopVariable(r, rt->element)) declareLocal(r->var);
    } else if (rt) {
        error(r->range->loc, "script.loop.range",
              "a range-based for walks an Array or a Buffer, not " + rt->name,
              rt->kind == TypeKind::Object && rt->builtin == b_.block()
                  ? "loop over channels and frames: for (int c = 0; c < io.channels; ++c)"
                  : "loop with an index: for (int i = 0; i < n; ++i)");
    }
    ++loopDepth_;
    checkBody(r->body);
    --loopDepth_;
}

// Gives a range-based for's variable its type.
bool Sema::loopVariable(RangeForStmt* r, const Type* element) {
    VarDecl* v = r->var;
    TypeSpec* spec = v->spec;
    const Type* vt = spec->isAuto ? element : resolve(spec);
    if (!vt) return false;
    const bool readOnly = r->range->qt.isConst;
    v->qt = QualType{vt, spec->isConst || (readOnly && spec->isRef), spec->isRef};
    if (spec->isRef) {
        if (vt != element)
            error(v->loc, "script.loop.reference",
                  "the reference's type must be the elements' type, " + element->name,
                  "or write auto&");
        if (!spec->isConst && readOnly)
            error(v->loc, "script.loop.const", "the elements are read-only here",
                  "write const auto&");
        markAddressTaken(r->range);
        return true;
    }
    if (!copyable(element))
        error(v->loc, "script.type.copy", element->name + " cannot be copied",
              "write auto& instead");
    // A converting copy: double x : floats.
    const bool converts = element->isScalar() &&
                          standardRank(element, vt).rank != ConversionRank::NotViable &&
                          !(element->isFloating() && vt->kind == TypeKind::Int);
    if (vt != element && !converts)
        error(v->loc, "script.loop.type", "the elements are " + element->name + ", not " + vt->name,
              "declare the loop variable as " + element->name);
    return true;
}

void Sema::checkSwitch(SwitchStmt* sw) {
    sw->cond = check(sw->cond);
    const Type* t = sw->cond->type();
    if (t) {
        if (t->kind == TypeKind::Object && t->builtin == b_.param())
            error(sw->cond->loc, "script.switch.param", "switch on a parameter needs its index",
                  "switch (mode.index()) { case 0: ... }");
        else if (!(t->isIntegral() || t->kind == TypeKind::Enum))
            error(sw->cond->loc, "script.switch.type",
                  "switch needs an int or an enum, not " + t->name,
                  t->isFloating() ? "compare with if/else instead"
                                  : "switch on an int or an enum value");
        else if (t->kind == TypeKind::Bool)
            sw->cond = convert(sw->cond, QualType{b_.intType(), false, false}, sw->cond->loc,
                               "the switch");
    }
    if (!sw->body) return;
    ++switchDepth_;
    const Scope scope(*this);
    std::set<std::int64_t> seen;
    bool hasDefault = false;
    const Stmt* declared = nullptr;  // the first declaration since the last label
    for (Stmt* st : sw->body->body) {
        if (st->kind != StmtKind::Case) {
            if (st->kind == StmtKind::Decl && !declared) declared = st;
            checkStmt(st);
            continue;
        }
        auto* c = static_cast<CaseStmt*>(st);
        if (declared)
            error(c->loc, "script.switch.jump",
                  "this case jumps over the declaration on line " +
                      std::to_string(declared->loc.line) + " (C++ forbids it)",
                  "wrap that case's statements in braces: case 1: { ... break; }");
        if (c->value) {
            checkCase(c, t);
            if (c->value->constant && !seen.insert(c->constValue).second)
                error(c->value->loc, "script.switch.duplicate",
                      "two cases with the value " + std::to_string(c->constValue),
                      "merge the two cases, or give one another value");
        } else {
            if (hasDefault)
                error(c->loc, "script.switch.default", "two default labels",
                      "keep one default: label");
            hasDefault = true;
        }
    }
    --switchDepth_;
}

void Sema::checkCase(CaseStmt* c, const Type* switched) {
    c->value = check(c->value);
    const Type* t = c->value->type();
    if (!c->value->constant || !t || !(t->isIntegral() || t->kind == TypeKind::Enum)) {
        error(c->value->loc, "script.switch.case",
              "a case label must be a constant int or enum value",
              "use a literal, a constexpr int or an enum value: case 2:");
        c->value->constant = false;
        return;
    }
    c->constValue = c->value->constInt;
    if (!switched || t == switched) return;
    if (switched->kind == TypeKind::Enum)
        error(c->value->loc, "script.switch.case",
              "a case label of " + switched->name + " must be one of its values",
              "name one of its values: case " + switched->name + "::...:");
    else if (t->kind == TypeKind::Enum)
        error(c->value->loc, "script.switch.case", "an enum value as the case of an int switch",
              "switch on the enum value itself, so its cases are its values");
}

void Sema::checkReturn(ReturnStmt* r) {
    const QualType rt = fn_->resultType;
    if (!rt.type) return;
    if (rt.type->isVoid()) {
        if (r->value) {
            r->value = check(r->value);
            if (!r->value->type() || !r->value->type()->isVoid())
                error(r->loc, "script.return.value", fn_->name + "() returns nothing",
                      "write return;");
        }
        return;
    }
    if (!r->value) {
        error(r->loc, "script.return.missing", fn_->name + "() must return " + rt.type->name,
              "end with return and a value: return x;");
        return;
    }
    if (rt.isRef) {
        r->value = check(r->value);
        if (rt.type->kind == TypeKind::Object && rt.type->builtin == b_.audioFile()) {
            // Select the stable binding, never an alias to file contents.
            const auto* n =
                r->value->kind == ExprKind::Name ? static_cast<NameExpr*>(r->value) : nullptr;
            if (!n || n->ref != RefKind::Field || n->field->owner != fn_->owner ||
                n->field->isStatic || n->type() != rt.type)
                error(r->loc, "script.function.result_reference",
                      "a file selector must return this plugin's own AudioFile member",
                      "return a named member directly, for example return kick;");
            return;
        }
        // Param objects live in the plugin. A const Param& argument
        // binds only to an existing parameter, never a temporary.
        bool parameter = false;
        if (r->value->kind == ExprKind::Name) {
            const auto* n = static_cast<NameExpr*>(r->value);
            parameter = (n->ref == RefKind::Field && n->field->owner == fn_->owner &&
                         !n->field->isStatic) ||
                        (n->ref == RefKind::Local && n->var->isParam && n->var->qt.isConst &&
                         n->var->qt.isRef);
        } else if (r->value->kind == ExprKind::Member) {
            // Only a Group of the plugin holds values of such a struct.
            parameter = holdsParams(static_cast<MemberExpr*>(r->value)->object->type());
        } else if (r->value->kind == ExprKind::Call) {
            const auto* c = static_cast<CallExpr*>(r->value);
            parameter = c->function && c->function->owner == fn_->owner &&
                        c->function->resultType.isRef &&
                        (c->implicitThis || (c->object && c->object->kind == ExprKind::This));
        }
        if (!parameter || r->value->type() != rt.type)
            error(r->loc, "script.function.result_reference",
                  "a parameter selector must return a parameter of this plugin",
                  "return a parameter member, a Group element's, a const Param& argument or "
                  "another selector's result");
        return;
    }
    const bool braced = r->value->kind == ExprKind::InitList;
    r->value = convert(check(r->value), QualType{rt.type, false, false}, r->loc,
                       "the result of " + fn_->name + "()", braced);
}

namespace {

// How control can leave a statement, besides returning.
struct Exits {
    bool end = false;        // runs on to what follows it
    bool breaks = false;     // a break for the loop or switch around it
    bool continues = false;  // a continue for the loop around it
};

bool alwaysTrue(const Expr* cond) { return !cond || (cond->constant && cond->constInt); }

// C++'s reachability without values: only a loop's constant condition counts.
Exits exits(Stmt* s) {
    if (!s) return {.end = true};
    // Statements in order, from a point control reaches.
    auto sequence = [](const std::vector<Stmt*>& body) {
        Exits out{.end = true};
        for (Stmt* x : body) {
            // A case label is reached from the switch itself.
            if (x->kind == StmtKind::Case) out.end = true;
            if (!out.end) continue;
            const Exits e = exits(x);
            out.end = e.end;
            out.breaks |= e.breaks;
            out.continues |= e.continues;
        }
        return out;
    };
    switch (s->kind) {
        case StmtKind::Return:
            return {};
        case StmtKind::Break:
            return {.breaks = true};
        case StmtKind::Continue:
            return {.continues = true};
        case StmtKind::Compound:
            return sequence(static_cast<CompoundStmt*>(s)->body);
        case StmtKind::If: {
            auto* i = static_cast<IfStmt*>(s);
            const Exits a = exits(i->then), b = exits(i->otherwise);
            return {a.end || b.end, a.breaks || b.breaks, a.continues || b.continues};
        }
        case StmtKind::For: {
            auto* f = static_cast<ForStmt*>(s);
            return {.end = !alwaysTrue(f->cond) || exits(f->body).breaks};
        }
        case StmtKind::While: {
            auto* w = static_cast<WhileStmt*>(s);
            return {.end = !alwaysTrue(w->cond) || exits(w->body).breaks};
        }
        case StmtKind::DoWhile: {
            auto* d = static_cast<DoWhileStmt*>(s);
            const Exits body = exits(d->body);
            const bool tested = body.end || body.continues;
            return {.end = (tested && !alwaysTrue(d->cond)) || body.breaks};
        }
        case StmtKind::Switch: {
            auto* sw = static_cast<SwitchStmt*>(s);
            if (!sw->body) return {.end = true};
            const auto& body = sw->body->body;
            const bool hasDefault = std::any_of(body.begin(), body.end(), [](Stmt* x) {
                return x->kind == StmtKind::Case && !static_cast<CaseStmt*>(x)->value;
            });
            const Exits e = sequence(body);
            return {.end = !hasDefault || e.end || e.breaks, .continues = e.continues};
        }
        case StmtKind::RangeFor:
        case StmtKind::Expr:
        case StmtKind::Decl:
        case StmtKind::Empty:
        case StmtKind::Case:
            return {.end = true};
    }
    return {.end = true};
}

}  // namespace

void Sema::checkFunction(FunctionDecl* f) {
    const InStruct scope(*this, f->owner, true);
    fn_ = f;
    scopes_.clear();
    scopes_.emplace_back();
    for (VarDecl* p : f->params) {
        if (p->name.empty()) continue;
        declareLocal(p);
    }
    // The parameters are in the scope of the body's braces.
    if (f->body) checkBlock(f->body, false);
    if (f->resultType.type && !f->resultType.type->isVoid() && exits(f->body).end)
        error(
            f->loc, "script.return.missing_path",
            f->name + "() can reach its end without returning a value (C++ leaves that undefined)",
            "add a return at the end of the function");
    scopes_.clear();
    fn_ = nullptr;
}

}  // namespace supple::scriptc
