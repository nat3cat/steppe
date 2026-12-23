// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Semantic analysis from the outside: the order of its phases, the names a
// script declares, and where each function runs.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>

#include "sema.h"

namespace supple::scriptc {

// Names a script may not declare: they are macros in the standard headers an
// exported plugin's translation unit also includes, or reserved to the
// implementation, so they would mean something else there.
bool reservedIdentifier(const std::string& n) {
    static const std::set<std::string> macros = {
        "NAN",         "INFINITY", "HUGE_VAL", "HUGE_VALF",    "M_PI",         "M_PI_2",
        "M_PI_4",      "M_E",      "M_SQRT2",  "M_LN2",        "M_LN10",       "M_LOG2E",
        "M_LOG10E",    "M_1_PI",   "M_2_PI",   "M_SQRT1_2",    "EOF",          "NULL",
        "errno",       "assert",   "stdin",    "stdout",       "stderr",       "INT_MAX",
        "INT_MIN",     "FLT_MAX",  "FLT_MIN",  "DBL_MAX",      "DBL_MIN",      "FLT_EPSILON",
        "DBL_EPSILON", "RAND_MAX", "CHAR_BIT", "EXIT_SUCCESS", "EXIT_FAILURE", "min",
        "max",         "small",    "near",     "far",          "interface",    "major",
        "minor",       "unix",     "linux"};
    if (macros.count(n)) return true;
    if (n.size() >= 2 && n[0] == '_' &&
        (std::isupper(static_cast<unsigned char>(n[1])) || n[1] == '_'))
        return true;
    return n.find("__") != std::string::npos;
}

Sema::Sema(Unit& unit, Analysis& out, Diagnostics& diags)
    : unit_(unit), out_(out), diags_(diags), b_(Builtins::get()) {}

void analyse(Unit& unit, Analysis& out, Diagnostics& diags) { Sema(unit, out, diags).run(); }

void Sema::run() {
    collect();
    if (diags_.hasErrors()) return;
    enumTypes();
    checkGlobals();
    checkStructs();
    for (EnumDecl* e : allEnums_) settle(e);
    for (FunctionDecl* f : out_.functions) signature(f);
    extractPlugin();
    if (diags_.hasErrors()) return;
    // Metadata is checked above and never emitted as executable script code.
    std::erase_if(out_.functions, [&](FunctionDecl* f) {
        return f->owner == out_.plugin.decl && f->name == "factoryPatches";
    });
    for (FunctionDecl* f : out_.functions) checkFunction(f);
    if (diags_.hasErrors()) return;
    contexts();
    if (diags_.hasErrors()) return;
    effects();
    sequencing();
    checkRules();
    memberRules();
    if (diags_.hasErrors()) return;
    buildConstruction();
}

void Sema::collect() {
    bool included = false;
    const auto taken = [&](const Decl* d, const std::string& what) {
        if (!b_.reserved(d->name)) return false;
        if (Builtins::base(d->name))
            error(d->loc, "script.name.builtin",
                  "'" + d->name + "' is what every " + (d->name == "Plugin" ? "plugin" : "module") +
                      " derives from, and inside one C++ finds that before your " + what,
                  "name your " + what + " differently");
        else
            error(d->loc, "script.name.builtin",
                  "'" + d->name + "' is the runtime's; name your " + what + " differently",
                  "choose another name: the runtime's functions and constants (the dsp-language "
                  "guide) are taken");
        return true;
    };
    auto declare = [&](Decl* d, const std::string& what) {
        if (taken(d, what)) return false;
        if (reservedIdentifier(d->name)) {
            error(d->loc, "script.name.reserved",
                  "'" + d->name +
                      "' is reserved (a macro or an implementation name in C++'s headers)",
                  "choose another name");
            return false;
        }
        if (structs_.count(d->name) || enums_.count(d->name) || functions_.count(d->name) ||
            globals_.count(d->name)) {
            error(d->loc, "script.name.duplicate", "'" + d->name + "' is declared twice",
                  "the subset has no overloading: give each its own name");
            return false;
        }
        return true;
    };
    std::function<void(StructDecl*)> addStruct = [&](StructDecl* s) {
        allStructs_.push_back(s);
        const InStruct scope(*this, s, false);
        if (s->base == PluginKind::None && !findStruct("Param") && !findEnum("Param"))
            for (const FieldDecl* f : s->fields)
                s->holdsParams |=
                    f->spec && !f->spec->path.empty() && f->spec->path.back() == "Param";
        for (StructDecl* n : s->nested) {
            if (!Builtins::base(n->name)) taken(n, "struct");
            addStruct(n);
        }
        for (EnumDecl* e : s->enums) allEnums_.push_back(e);
        for (FunctionDecl* f : s->methods)
            if (f->body) out_.functions.push_back(f);
        // Member names: unique within the struct.
        std::set<std::string> names;
        for (FieldDecl* f : s->fields)
            if (!names.insert(f->name).second)
                error(f->loc, "script.name.duplicate",
                      s->name + " declares '" + f->name + "' twice",
                      "give each member its own name");
        for (FunctionDecl* f : s->methods)
            if (!names.insert(f->name).second)
                error(f->loc, "script.name.duplicate",
                      s->name + " declares '" + f->name + "' twice",
                      "the subset has no overloading: give each member function its own name");
        for (FieldDecl* f : s->fields)
            if (reservedIdentifier(f->name))
                error(f->loc, "script.name.reserved",
                      "'" + f->name + "' is reserved in C++'s headers", "choose another name");
    };
    for (Decl* d : unit_.decls) {
        switch (d->kind) {
            case DeclKind::Include: {
                auto* inc = static_cast<IncludeDecl*>(d);
                if (inc->header == "supple/script.h")
                    included = true;
                else
                    error(d->loc, "script.unsupported.include",
                          "#include <" + inc->header + "> is not available",
                          "include <supple/script.h> and optionally <supple/sampler.h>");
                break;
            }
            case DeclKind::Using: {
                auto* u = static_cast<UsingDecl*>(d);
                std::string path;
                for (const auto& p : u->path) path += (path.empty() ? "" : "::") + p;
                if (path != "supple::script")
                    error(d->loc, "script.unsupported.using",
                          "using namespace " + path + " is not available",
                          path == "std" ? "the runtime has its own sin, min, clamp...; drop the std"
                                        : "delete the line: the runtime's names need no using");
                break;
            }
            case DeclKind::Struct: {
                auto* s = static_cast<StructDecl*>(d);
                if (declare(s, "struct")) structs_[s->name] = s;
                addStruct(s);
                break;
            }
            case DeclKind::Enum: {
                auto* e = static_cast<EnumDecl*>(d);
                if (declare(e, "enum")) enums_[e->name] = e;
                allEnums_.push_back(e);
                break;
            }
            case DeclKind::Function: {
                auto* f = static_cast<FunctionDecl*>(d);
                if (declare(f, "function")) functions_[f->name] = f;
                if (f->body) out_.functions.push_back(f);
                if (f->name == "main")
                    error(f->loc, "script.name.main",
                          "a script has no main(); the runtime calls the plugin's hooks",
                          "delete main(); the audio goes in process(Block& io)");
                break;
            }
            case DeclKind::Var: {
                auto* v = static_cast<VarDecl*>(d);
                if (declare(v, "constant")) globals_[v->name] = v;
                out_.globals.push_back(v);
                break;
            }
            default:
                break;
        }
    }
    if (!included)
        error(Loc{1, 1}, "script.include.missing",
              "a script starts with #include <supple/script.h>",
              "add #include <supple/script.h> as the first line");
}

void Sema::contexts() {
    PluginModel& p = out_.plugin;
    std::function<void(FunctionDecl*, std::uint8_t)> mark = [&](FunctionDecl* f, std::uint8_t ctx) {
        if (!f || (f->contexts & ctx) == ctx) return;
        f->contexts |= ctx;
        for (FunctionDecl* g : f->calls) mark(g, ctx);
    };
    mark(p.prepare, kInit);
    mark(p.update, kAudio);
    mark(p.process, kAudio);
    mark(p.startVoice, kAudio);
    mark(p.startVoiceRetrigger, kAudio);
    mark(p.releaseVoice, kAudio);
    mark(p.stopVoice, kAudio);
    mark(p.pedalChange, kAudio);
    mark(p.editor, kUi);
    mark(p.draw, kUi);
    mark(p.pointer, kUi);
    mark(p.noteNames, kUi);
    // Recursion: a cycle in the call graph.
    std::map<FunctionDecl*, int> state;  // 1: on the stack, 2: done
    std::function<bool(FunctionDecl*)> visit = [&](FunctionDecl* f) -> bool {
        state[f] = 1;
        for (FunctionDecl* g : f->calls) {
            if (state[g] == 1) {
                error(
                    g->loc, "script.call.recursion",
                    g == f ? f->name + "() calls itself; recursion is not in the subset"
                           : f->name + "() and " + g->name +
                                 "() call each other; recursion is not in the subset",
                    "write it as a loop (the depth of a recursion is unbounded, the stack is not)");
                return false;
            }
            if (state[g] == 0 && !visit(g)) return false;
        }
        state[f] = 2;
        return true;
    };
    for (FunctionDecl* f : out_.functions)
        if (state[f] == 0 && !visit(f)) return;
}

}  // namespace supple::scriptc
