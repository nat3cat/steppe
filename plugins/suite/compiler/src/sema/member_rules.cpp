// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Which side of the plugin owns each member. Editor code (editor(), draw(),
// pointer(), noteNames() and what they call) runs on the main thread, in an instance of the
// plugin struct of its own that sees parameters, Shared members and immutable
// audio files. So a member only one side uses is that side's, and one
// both use is refused. Editor code reads parameters and Shared members and
// never assigns them; it changes a parameter only by edit() in pointer(), as a
// user would. Each side calls only the built-ins it has.
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "sema.h"
#include "walk.h"

namespace supple::scriptc {

namespace {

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

bool isParams(const Builtins& b, const Type* t) {
    return (t->kind == TypeKind::Object && t->builtin == b.param()) ||
           (t->members && t->element->builtin == b.param()) || t->group;
}

class MemberRules {
  public:
    explicit MemberRules(Sema& sema) : sema_(sema), b_(sema.b_), plugin_(sema.out_.plugin) {
        reach(plugin_.noteNames);
        naming_ = drawing_;
        reach(plugin_.draw);
        reach(plugin_.editor);
    }

    void run() {
        for (FunctionDecl* f : sema_.out_.functions)
            if (f->contexts) readFunction(f);
        audioState(plugin_, named_, changed_);
        prepareReads();
        for (FieldDecl* field : plugin_.decl->fields) checkSharing(field);
    }

  private:
    struct Use {
        const FunctionDecl* f = nullptr;
        Loc loc;
    };
    struct Uses {
        Use editor, audio;  // the first on each side
        Use names;          // note names can depend on parameters but have no file view
    };

    // What draw() and editor() reach, where a parameter may not be edited.
    void reach(const FunctionDecl* f) {
        if (!f || !drawing_.insert(f).second) return;
        for (const FunctionDecl* g : f->calls) reach(g);
    }

    void readFunction(FunctionDecl* f) {
        fn_ = f;
        ui_ = f->contexts & kUi;
        audio_ = f->contexts & kAudio;
        forEachRoot(
            f->body, [&](Expr* e) { read(e); },
            [&](VarDecl* v, Expr* target, bool) {
                if (!v->qt.isConst) changes(target, v->loc);
            });
    }

    void read(Expr* root) {
        walkExpr(root, [&](Expr* e) { return visit(e); });
    }

    // Whether to go on into the expression's own parts.
    bool visit(Expr* e) {
        switch (e->kind) {
            case ExprKind::Name:
            case ExprKind::Member:
                if (FieldDecl* field = pluginField(e, plugin_.decl); field && !field->isStatic) {
                    Uses& uses = uses_[field];
                    if (ui_ && !uses.editor.f) uses.editor = {fn_, e->loc};
                    if (ui_ && !uses.names.f && naming_.count(fn_)) uses.names = {fn_, e->loc};
                    if (fn_->contexts & (kInit | kAudio) && !uses.audio.f)
                        uses.audio = {fn_, e->loc};
                    if (audio_) named_.insert(field);
                    if (fn_->contexts & kInit) preparing_.insert(field);
                }
                return true;
            case ExprKind::Index:
                if (ui_ && b_.isPort(static_cast<IndexExpr*>(e)->object->type()))
                    sema_.error(e->loc, "script.editor.port",
                                "port samples belong to the module's audio code",
                                "send what the face displays through a Shared member; panel() "
                                "places jacks by port member");
                return true;
            case ExprKind::Assign:
                changes(static_cast<AssignExpr*>(e)->target, e->loc);
                return true;
            case ExprKind::Unary: {
                auto* u = static_cast<UnaryExpr*>(e);
                if (u->op == Op::Increment || u->op == Op::Decrement) changes(u->operand, e->loc);
                return true;
            }
            case ExprKind::Call:
                return call(static_cast<CallExpr*>(e));
            default:
                return true;
        }
    }

    bool call(CallExpr* c) {
        const auto* member =
            c->callee->kind == ExprKind::Member ? static_cast<MemberExpr*>(c->callee) : nullptr;
        if (member && member->member == "size" && c->object && c->object->type() &&
            c->object->type()->members)
            return false;  // a declaration array's size is not a use of its members
        checkSide(c);

        // What a call changes: its object, through a method that changes it,
        // and arguments bound to non-const references. A container's own
        // methods have no signature; only size() leaves the storage alone.
        const bool changesObject = c->builtinMethod ? c->builtinMethod->writes == Writes::Self
                                   : c->function
                                       ? !c->function->isConst
                                       : !c->builtin && member && member->member != "size";
        if (c->object && changesObject) changes(c->object, c->loc);
        const auto changesArgument = [&](std::size_t i, const QualType& q) {
            if (i < c->args.size() && q.isRef && !q.isConst) changes(c->args[i], c->args[i]->loc);
        };
        if (c->function)
            for (std::size_t i = 0; i < c->function->params.size(); ++i)
                changesArgument(i, c->function->params[i]->qt);
        else if (audio_ && (c->builtin || c->builtinMethod)) {
            const auto& params = c->builtin ? c->builtin->params : c->builtinMethod->params;
            for (std::size_t i = 0; i < params.size(); ++i) changesArgument(i, params[i]);
        }

        if (!c->builtinMethod ||
            (c->builtinMethod->owner != b_.editor() && c->builtinMethod->owner != b_.cls("Panel")))
            return true;
        // A control's parameter or file, named in editor(), is not a use of
        // it: the control finds it by name.
        read(c->object);
        const auto& params = c->builtinMethod->params;
        for (std::size_t i = 0; i < c->args.size(); ++i) {
            const Type* t = i < params.size() ? params[i].type : nullptr;
            if (!t || t->kind != TypeKind::Object)
                read(c->args[i]);
            else if (c->args[i]->kind == ExprKind::Index)
                read(static_cast<IndexExpr*>(c->args[i])->index);
        }
        return false;
    }

    // Built-ins each side has.
    void checkSide(const CallExpr* c) {
        if (!c->builtinMethod && !c->builtin) return;
        const std::uint8_t has =
            c->builtinMethod ? c->builtinMethod->contexts : c->builtin->contexts;
        const std::string& name = c->builtinMethod ? c->builtinMethod->name : c->builtin->name;
        const bool plays = c->builtinMethod && name == "playNote";
        const bool edits =
            plays || (c->builtinMethod && c->builtinMethod->owner == b_.param() &&
                      (name == "edit" || name == "editNormalized" || name == "reset"));
        const std::uint8_t other = fn_->contexts & (kInit | kAudio);
        if (ui_ && !(has & kUi))
            sema_.error(c->loc, "script.editor.call",
                        name + "() is not available in editor code (" + fn_->name + "())",
                        "editor code draws and reads; leave " + name + "() to " + hookList(has));
        if (other && has == kUi)
            sema_.error(c->loc, "script.editor.call",
                        name + "() is the editor's, and " + fn_->name + "() is " + hookList(other) +
                            " code",
                        plays   ? "a note it plays reaches the audio code as the host's do, "
                                  "through startVoice()"
                        : edits ? "the audio code reads the parameter; a user, or pointer(), "
                                  "changes it"
                                : "call it from draw() or editor(); share what they need with a "
                                  "Shared member");
        if (ui_ && edits && drawing_.count(fn_))
            sema_.error(c->loc, "script.editor.edit",
                        name +
                            (plays ? "() plays a note as a user would, and "
                                   : "() changes the parameter as a user would, and ") +
                            fn_->name + "() " +
                            (fn_ == plugin_.draw        ? "draws"
                             : fn_ == plugin_.editor    ? "lays the editor out"
                             : fn_ == plugin_.noteNames ? "names the keys"
                                                        : "is called while drawing") +
                            ", where no user acts",
                        "call it from pointer(), on a Press, Drag, Release or Wheel");
    }

    // Counts a mutable reference as a write, including arguments and range
    // variables. A target that is no one member (a conditional) can designate
    // any it names, so each of them counts.
    void changes(Expr* target, Loc loc) {
        FieldDecl* field = rootField(target, plugin_.decl);
        if (audio_ && field) changed_.insert(field);
        if (audio_ && !field)
            walkExpr(target, [&](Expr* part) {
                if (const auto* f = rootField(part, plugin_.decl)) changed_.insert(f);
                return true;
            });
        if (!ui_ || !field || !field->qt.type) return;
        const Type* t = field->qt.type;
        if (Builtins::isShared(t))
            sema_.error(loc, "script.editor.shared_write",
                        "editor code reads '" + field->name + "'; only the audio code sets it",
                        "draw what " +
                            std::string(t->kind == TypeKind::Array ? "it holds" : "get() returns") +
                            ", and keep the editor's own state in a member only editor code uses");
        else if (isParams(b_, t))
            sema_.error(loc, "script.editor.param_write",
                        "editor code cannot assign the parameter '" + field->name + "'",
                        "change it as a user would: " + field->name +
                            ".edit(value) in pointer(), or a control in editor(): e.knob(" +
                            field->name + ", x, y, w, h)");
    }

    // The parameters prepare() may read: each in a member it, or a function it
    // calls, names. A script reaches one no other way.
    void prepareReads() {
        plugin_.prepareReads.assign(plugin_.params.size(), false);
        for (const FieldDecl* field : preparing_)
            for (std::size_t i = 0; field->qt.type && i < plugin_.params.size(); ++i) {
                const int at = plugin_.params[i].offset - field->offset;
                if (at >= 0 && at < field->qt.type->size) plugin_.prepareReads[i] = true;
            }
    }

    void checkSharing(const FieldDecl* field) {
        const auto it = uses_.find(field);
        const Type* t = field->qt.type;
        if (it == uses_.end() || !it->second.editor.f || !t || Builtins::isShared(t) ||
            isParams(b_, t))
            return;
        const Use& editor = it->second.editor;
        const Use& audio = it->second.audio;
        if (b_.isFile(t) && t->builtin == b_.audioFile()) {
            if (it->second.names.f)
                sema_.error(it->second.names.loc, "script.editor.file",
                            "noteNames() cannot read the file member '" + field->name + "'",
                            "derive the note names from parameters");
            return;
        }
        if (b_.isFile(t))
            sema_.error(editor.loc, "script.editor.file",
                        "editor code cannot read the file member '" + field->name + "'",
                        "show it with e.file(" + field->name +
                            ", x, y, w, h) in editor(), and share what draw() needs through a "
                            "Shared member");
        else if (audio.f)
            sema_.error(editor.loc, "script.editor.member",
                        "'" + field->name + "' is the audio code's (" + audio.f->name +
                            "() uses it), and " + editor.f->name +
                            "() is editor code, which has a copy of the plugin of its own",
                        "share what the editor needs: a Shared<double> member set() in process() "
                        "and read with get() in draw(); or give the editor a member of its own");
    }

    Sema& sema_;
    const Builtins& b_;
    PluginModel& plugin_;
    std::set<const FunctionDecl*> drawing_, naming_;
    std::map<const FieldDecl*, Uses> uses_;
    std::set<const FieldDecl*> named_, changed_;  // by audio code
    std::set<const FieldDecl*> preparing_;        // named by prepare()'s
    // The function being read, and the sides it runs on.
    const FunctionDecl* fn_ = nullptr;
    bool ui_ = false, audio_ = false;
};

}  // namespace

void Sema::memberRules() {
    const PluginModel& p = out_.plugin;
    if (!p.decl) return;
    if (p.pointer && !p.draw)
        error(p.pointer->loc, "script.editor.pointer",
              "pointer() acts on what draw() draws, and the plugin has no draw()",
              "add void draw(Canvas& g) and draw what the pointer moves; without it the plugin "
              "has the automatic editor, which never calls pointer()");
    MemberRules(*this).run();
}

}  // namespace supple::scriptc
