// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The plugin: its identity, parameters, ports, files, sources, factory patches
// and hooks.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "sema.h"
#include "supple/script.h"

namespace supple::scriptc {

namespace {

// A member's name as a patch key: lowCut -> low_cut.
std::string snakeCase(const std::string& name) {
    std::string out;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (std::isupper(static_cast<unsigned char>(c))) {
            if (i > 0 && name[i - 1] != '_' &&
                (std::islower(static_cast<unsigned char>(name[i - 1])) ||
                 std::isdigit(static_cast<unsigned char>(name[i - 1])) ||
                 (i + 1 < name.size() && std::islower(static_cast<unsigned char>(name[i + 1])))))
                out += '_';
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else {
            out += c;
        }
    }
    return out;
}

bool validKey(const std::string& k) {
    // core-params: [a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)*
    bool start = true;
    for (char c : k) {
        if (start) {
            if (!(c >= 'a' && c <= 'z')) return false;
            start = false;
        } else if (c == '.') {
            start = true;
        } else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return !start && !k.empty();
}

const std::set<std::string>& roleVocabulary() {
    static const std::set<std::string> roles = {
        "level",  "gain",    "mix",       "brightness", "resonance", "time",      "rate",
        "depth",  "pitch",   "width",     "pan",        "drive",     "threshold", "ratio",
        "attack", "release", "frequency", "q",          "mode",      "enable",    "seed"};
    return roles;
}

}  // namespace

void Sema::extractPlugin() {
    PluginModel& p = out_.plugin;
    std::vector<StructDecl*> plugins;
    for (StructDecl* s : allStructs_)
        if (s->base != PluginKind::None) plugins.push_back(s);
    if (plugins.empty()) {
        error(Loc{1, 1}, "script.plugin.missing", "the script declares no plugin",
              "declare one struct that derives from Effect (audio in and out): "
              "struct MyPlugin : Effect { ... };");
        return;
    }
    if (plugins.size() > 1) {
        error(plugins[1]->loc, "script.plugin.two",
              "a script declares one plugin; " + plugins[0]->name + " is already one",
              "make the others plain structs and hold them as members");
        return;
    }
    StructDecl* s = plugins[0];
    if (s->outer) {
        error(s->loc, "script.plugin.nested", "the plugin struct is declared at the top level",
              "move the struct that derives from Effect to the top level of the file");
        return;
    }
    p.decl = s;
    p.kind = s->base;
    const InStruct scope(*this, s, true);  // its members' declarations
    // Notes out are not available yet: no note effects.
    if (p.kind == PluginKind::NoteEffect)
        error(s->baseLoc, "script.plugin.kind",
              "note effects are not available to scripts yet (scripts send no notes)",
              "derive from Effect (audio in, audio out) or Instrument (notes in, audio out)");
    // Info.
    FieldDecl* infoField = nullptr;
    for (FieldDecl* f : s->fields)
        if (f->isStatic && f->qt.type && f->qt.type->kind == TypeKind::Object &&
            f->qt.type->builtin ==
                (p.kind == PluginKind::Module ? b_.cls("ModuleInfo") : b_.info()) &&
            (p.kind != PluginKind::Module || (f->name == "info" && f->spec->isConstexpr)))
            infoField = f;
    if (!infoField) {
        error(s->loc, p.kind == PluginKind::Module ? "script.module.info" : "script.plugin.info",
              s->name + " needs its identity",
              "add  static constexpr " +
                  std::string(p.kind == PluginKind::Module ? "ModuleInfo" : "Info") +
                  " info = {.name = \"" + s->name + "\", .id = \"com.example." +
                  snakeCase(s->name) + "\"};");
    } else {
        evaluateInfo(infoField);
    }
    // Parameters.
    std::set<std::string> keys;
    std::map<std::uint32_t, std::string> ids;
    for (FieldDecl* f : s->fields) {
        if (!f->qt.type || f->isStatic ||
            (f->qt.type->builtin != b_.param() &&
             !(f->qt.type->members && f->qt.type->element->builtin == b_.param())))
            continue;
        if (!f->init) continue;
        evaluateParam(f);
    }
    for (size_t i = 0; i < p.params.size(); ++i) {
        const ParamModel& pm = p.params[i];
        const Loc at = p.paramFields[i]->loc;
        if (pm.polyModulatable && p.kind == PluginKind::Module)
            error(at, "script.module.modulation",
                  "module modulation uses polyphonic parameter cables",
                  "drop .polyModulated() and read the module parameter with at(i, c)");
        else if (pm.polyModulatable && p.kind != PluginKind::Instrument)
            error(at, "script.param.poly",
                  "only an instrument's parameters are modulated per voice",
                  "drop .polyModulated(), or derive from Instrument");
        if (!keys.insert(pm.key).second)
            error(at, p.kind == PluginKind::Module ? "script.module.key" : "script.param.key",
                  "two parameters have the key '" + pm.key + "'",
                  "rename one, or give it a key of its own: .withKey(\"other_key\")");
        auto [it, fresh] = ids.emplace(pm.id, pm.key);
        if (!fresh)
            error(at, "script.param.id",
                  "'" + pm.key + "' and '" + it->second + "' have the same id " +
                      std::to_string(pm.id),
                  "give one an explicit id: .withId(n)");
    }
    resolveActivity();
    int inputs = 0, outputs = 0;
    for (FieldDecl* f : s->fields) {
        const Type* t = f->qt.type;
        if (!t || !(b_.isPort(t) || (t->members && b_.isPort(t->element))) || f->isStatic ||
            !f->init)
            continue;
        if (p.kind != PluginKind::Module) continue;
        const size_t before = p.ports.size();
        evaluatePort(f);
        for (size_t j = before; j < p.ports.size(); ++j) {
            PortModel& port = p.ports[j];
            port.index = port.output ? outputs++ : inputs++;
            if (!keys.insert(port.key).second)
                error(f->loc, "script.module.key",
                      "a port or parameter already has key '" + port.key + "'",
                      "rename this module member or give it .withKey(\"other_key\")");
            if (port.index >= 32)
                error(f->loc, "script.module.port_limit",
                      "a module has at most 32 inputs and 32 outputs",
                      "reduce the declaration arrays or split the module");
        }
    }
    // Files.
    for (FieldDecl* f : s->fields)
        if (!f->isStatic && f->init && b_.isFile(f->qt.type)) evaluateFile(f);
    std::set<std::string> fileKeys;
    for (size_t i = 0; i < p.files.size(); ++i)
        if (!fileKeys.insert(p.files[i].key).second)
            error(p.fileFields[i]->loc, "script.file.key",
                  "two files have the key '" + p.files[i].key + "'",
                  "rename one, or give it a key of its own: .withKey(\"other_key\")");
    // Modulation sources: keys of their own, apart from an instrument's
    // built-in ones.
    for (FieldDecl* f : s->fields)
        if (!f->isStatic && f->init && b_.isSource(f->qt.type)) evaluateSource(f);
    std::set<std::string> sourceKeys;
    for (size_t i = 0; i < p.sources.size(); ++i) {
        const SourceModel& sm = p.sources[i];
        const Loc at = p.sourceFields[i]->loc;
        if (!sourceKeys.insert(sm.key).second)
            error(at, "script.source.key", "two sources have the key '" + sm.key + "'",
                  "rename one, or give it a key of its own: .withKey(\"other_key\")");
        if (p.kind == PluginKind::Instrument)
            for (const auto& builtin : script::detail::kInstrumentSources)
                if (sm.key == builtin.key)
                    error(at, "script.source.key",
                          "'" + sm.key + "' is one of an instrument's own sources",
                          "an instrument already has it; name yours differently, or use the "
                          "runtime's");
        if (sm.perVoice && p.kind != PluginKind::Instrument)
            error(at, "script.source.voice", "only an instrument's sources have a value per voice",
                  "declare it with source(\"" + sm.name + "\"), or derive from Instrument");
    }
    if (p.sources.size() > 32)
        error(p.sourceFields[32]->loc, "script.source.count", "a plugin has at most 32 sources",
              "share one source between uses");
    // State the editor sees.
    for (FieldDecl* f : s->fields)
        if (!f->isStatic && Builtins::isShared(f->qt.type))
            p.shared.push_back(SharedModel{f->name, f->offset, f->qt.type->size});
    // Hooks.
    for (FunctionDecl* f : s->methods) {
        const std::string& n = f->name;
        auto expectSignature = [&](bool ok, const std::string& want) {
            if (!ok)
                error(f->loc,
                      p.kind == PluginKind::Module ? "script.module.hook" : "script.plugin.hook",
                      n + "() is a hook the runtime calls; declare it as " + want, want);
            return ok;
        };
        const bool isVoid = f->resultType.type && f->resultType.type->isVoid();
        if (n == "factoryPatches") {
            const bool ok = isVoid && !f->isConst && f->params.size() == 1 &&
                            f->params[0]->qt.type == b_.cls("Patches")->type &&
                            f->params[0]->qt.isRef && !f->params[0]->qt.isConst;
            if (expectSignature(ok, "void factoryPatches(Patches& p)")) evaluatePatches(f);
        } else if (n == "prepare") {
            if (expectSignature(isVoid && f->params.empty() && !f->isConst, "void prepare()"))
                p.prepare = f;
        } else if (n == "update") {
            if (expectSignature(isVoid && f->params.empty() && !f->isConst, "void update()"))
                p.update = f;
        } else if (n == "process" && p.kind == PluginKind::Module) {
            const bool ok = isVoid && !f->isConst && f->params.size() == 1 &&
                            f->params[0]->qt.type == b_.intType() && !f->params[0]->qt.isRef;
            if (!ok)
                error(f->loc, "script.module.process",
                      "a module processes its ports for a frame count",
                      "declare void process(int frames), then read Input and write Output members");
            else
                p.process = f;
        } else if (n == "process") {
            const bool ok = isVoid && f->params.size() == 1 && f->params[0]->qt.type &&
                            f->params[0]->qt.type->kind == TypeKind::Object &&
                            f->params[0]->qt.type->builtin == b_.block() &&
                            f->params[0]->qt.isRef && !f->params[0]->qt.isConst && !f->isConst;
            if (expectSignature(ok, "void process(Block& io)")) p.process = f;
        } else if (n == "startVoice" || n == "releaseVoice" || n == "stopVoice") {
            if (p.kind == PluginKind::Module) {
                error(f->loc, "script.module.voice",
                      "modules have polyphonic cables, not voice hooks",
                      "use pitchIn() and gateIn() inputs and per-channel state in the module");
                continue;
            }
            if (p.kind != PluginKind::Instrument) {
                error(f->loc, "script.plugin.hook",
                      n + "() is an instrument's hook, and " + s->name + " gets no notes",
                      "derive from Instrument to play notes, or give the function another name");
                continue;
            }
            auto plain = [&](size_t i, const Type* t) {
                return f->params.size() > i && f->params[i]->qt.type == t &&
                       !f->params[i]->qt.isRef;
            };
            const bool takesVoice = isVoid && !f->isConst && plain(0, b_.intType());
            if (n == "startVoice") {
                const bool one = takesVoice && f->params.size() == 1;
                const bool two = takesVoice && f->params.size() == 2 && plain(1, b_.boolType());
                if (expectSignature(one || two, "void startVoice(int v)"))
                    (two ? p.startVoiceRetrigger : p.startVoice) = f;
            } else if (expectSignature(takesVoice && f->params.size() == 1,
                                       "void " + n + "(int v)")) {
                (n == "releaseVoice" ? p.releaseVoice : p.stopVoice) = f;
            }
        } else if (n == "editor" && p.kind == PluginKind::Module) {
            error(f->loc, "script.module.editor", "modules lay out a Panel",
                  "declare void panel(Panel& p) to place module controls and jacks");
        } else if (n == "editor" || n == "draw" || (n == "panel" && p.kind == PluginKind::Module)) {
            const bool isDraw = n == "draw";
            const BuiltinClass* want = isDraw         ? b_.canvas()
                                       : n == "panel" ? b_.cls("Panel")
                                                      : b_.editor();
            const bool ok = isVoid && f->params.size() == 1 && f->params[0]->qt.type &&
                            f->params[0]->qt.type->kind == TypeKind::Object &&
                            f->params[0]->qt.type->builtin == want && f->params[0]->qt.isRef &&
                            !f->params[0]->qt.isConst && !f->isConst;
            if (expectSignature(ok, isDraw         ? "void draw(Canvas& g)"
                                    : n == "panel" ? "void panel(Panel& p)"
                                                   : "void editor(Editor& e)"))
                (isDraw ? p.draw : p.editor) = f;
        } else if (n == "pointer") {
            const bool ok = isVoid && f->params.size() == 1 && f->params[0]->qt.type &&
                            f->params[0]->qt.type->kind == TypeKind::Object &&
                            f->params[0]->qt.type->builtin == b_.pointer() &&
                            f->params[0]->qt.isRef && !f->isConst;
            if (expectSignature(ok, "void pointer(const Pointer& p)")) p.pointer = f;
        } else if (n == "mouse" || n == "onMouse" || n == "mouseDown" || n == "onMouseDown" ||
                   n == "mouseDrag" || n == "onMouseDrag" || n == "mouseUp" || n == "onMouseUp" ||
                   n == "mouseMove" || n == "onMouseMove" || n == "onPointer" ||
                   n == "pointerDown" || n == "onPointerDown" || n == "onClick" || n == "onDrag" ||
                   n == "handleMouse" || n == "onWheel" || n == "mouseWheel") {
            error(f->loc, "script.plugin.hook_name",
                  "the runtime calls pointer(const Pointer& p) for every press, drag, release, "
                  "move and wheel, not " +
                      n + "()",
                  "rename it: void pointer(const Pointer& p), and switch on p.action()");
        } else if (n == "paint" || n == "onDraw" || n == "drawEditor" || n == "drawUi" ||
                   n == "drawUI" || n == "gui" || n == "ui") {
            error(f->loc, "script.plugin.hook_name",
                  "the runtime calls draw(Canvas& g) to draw the editor, not " + n + "()",
                  "rename it: void draw(Canvas& g)");
        } else if (n == "createEditor" || n == "layout" || n == "buildEditor" ||
                   n == "setupEditor") {
            error(f->loc, "script.plugin.hook_name",
                  "the runtime calls editor(Editor& e) once, to size the editor and add controls, "
                  "not " +
                      n + "()",
                  "rename it: void editor(Editor& e)");
        } else if (n == "reset") {
            error(
                f->loc, "script.plugin.reset",
                "reset is the runtime's: it returns every member to what prepare() left, by itself",
                "remove reset(); clear nothing by hand");
        } else if (n == "processBlock" || n == "processSample" || n == "processAudio" ||
                   n == "render" || n == "run") {
            error(f->loc, "script.plugin.hook_name",
                  "the runtime calls process(Block& io), not " + n + "()",
                  "rename it: void process(Block& io)");
        } else if (n == "prepareToPlay" || n == "init" || n == "setup" || n == "initialize" ||
                   n == "setSampleRate") {
            error(f->loc, "script.plugin.hook_name", "the runtime calls prepare(), not " + n + "()",
                  "rename it: void prepare()  (sampleRate() and maxBlockSize() are known there)");
        } else if (n == "parameterChanged" || n == "onParamChange" || n == "updateParameters") {
            error(f->loc, "script.plugin.hook_name",
                  "the runtime calls update() after parameters change, not " + n + "()",
                  "rename it: void update()");
        }
    }
    if (p.kind == PluginKind::Instrument) {
        if (!p.startVoice && !p.startVoiceRetrigger)
            error(s->loc, "script.plugin.voices", s->name + " needs  void startVoice(int v)",
                  "the runtime calls it when voice v starts a note: start its envelope there, "
                  "reading voiceKey(v) and voiceVelocity(v)");
        if (!p.releaseVoice)
            error(s->loc, "script.plugin.voices", s->name + " needs  void releaseVoice(int v)",
                  "the runtime calls it when voice v's key is up: start its release there, and "
                  "call voiceFinished(v) in process() once it has died away");
    }
    if (!p.process && p.kind == PluginKind::Module)
        error(s->loc, "script.module.process", "a module needs void process(int frames)",
              "read Input and write Output members for frames frames");
    else if (!p.process && p.kind != PluginKind::NoteEffect)
        error(s->loc, "script.plugin.process", s->name + " needs  void process(Block& io)",
              p.kind == PluginKind::Effect
                  ? "io[channel][frame] holds the input; write the output in place"
                  : "write the output into io[channel][frame] (it arrives silent)");
}

std::string Sema::paramMember(Expr* e) {
    if (e->kind == ExprKind::Name) {
        const auto& path = static_cast<NameExpr*>(e)->path;
        return path.size() == 1 ? path[0] : std::string();
    }
    if (e->kind == ExprKind::Index) {
        const auto* index = static_cast<IndexExpr*>(e);
        const std::string name = paramMember(index->object);
        std::int64_t at = 0;
        if (!name.empty() && constantInt(index->index, at))
            return name + "[" + std::to_string(at) + "]";
    }
    return {};
}

void Sema::evaluatePatches(FunctionDecl* f) {
    const auto syntax = [&](Loc loc) {
        error(
            loc, "script.patch.declaration", "factoryPatches() contains only patch declarations",
            "write p.add(\"Name\").set(parameter, physicalValue); with constant names and values");
    };
    if (!f->body || f->body->kind != StmtKind::Compound) {
        syntax(f->loc);
        return;
    }
    // Constant expressions obey the hook's C++ scope too: its builder
    // argument may hide a member/constant of the same name.
    auto savedScopes = std::move(scopes_);
    auto* savedFn = fn_;
    fn_ = f;
    scopes_.emplace_back();
    declareLocal(f->params[0]);
    std::set<std::string> names;
    for (Stmt* stmt : static_cast<CompoundStmt*>(f->body)->body) {
        if (stmt->kind != StmtKind::Expr) {
            syntax(stmt->loc);
            continue;
        }
        Expr* e = static_cast<ExprStmt*>(stmt)->expr;
        std::vector<CallExpr*> chain;
        while (e && e->kind == ExprKind::Call) {
            auto* call = static_cast<CallExpr*>(e);
            if (call->callee->kind != ExprKind::Member) break;
            chain.push_back(call);
            e = static_cast<MemberExpr*>(call->callee)->object;
        }
        if (!e || e->kind != ExprKind::Name ||
            static_cast<NameExpr*>(e)->path != std::vector<std::string>{f->params[0]->name} ||
            chain.empty()) {
            syntax(stmt->loc);
            continue;
        }
        std::reverse(chain.begin(), chain.end());
        auto* add = chain.front();
        if (static_cast<MemberExpr*>(add->callee)->member != "add" || add->args.size() != 1) {
            syntax(add->loc);
            continue;
        }
        auto name = evaluate(add->args[0]);
        if (!name || name->kind != Constant::Kind::String) {
            syntax(add->loc);
            continue;
        }
        FactoryPatchModel patch;
        patch.name = name->stringValue;
        if (patch.name.empty() || patch.name.size() > 64 ||
            patch.name.find('\0') != std::string::npos || !names.insert(patch.name).second)
            error(add->loc, "script.patch.name",
                  "factory patch names must be unique, nonempty and at most 64 bytes",
                  "give each patch a distinct short name");
        std::set<uint32_t> assigned;
        std::set<std::string> routed;
        for (size_t i = 1; i < chain.size(); ++i) {
            auto* set = chain[i];
            if (static_cast<MemberExpr*>(set->callee)->member == "route") {
                if (out_.plugin.kind == PluginKind::Module)
                    error(
                        set->loc, "script.module.route", "modules are joined by rack cables",
                        "connect module ports or parameters with a rack cable; patches set knobs");
                else
                    evaluateRoute(set, patch, routed);
                continue;
            }
            if (static_cast<MemberExpr*>(set->callee)->member == "file") {
                evaluatePatchFile(set, patch);
                continue;
            }
            if (static_cast<MemberExpr*>(set->callee)->member != "set" || set->args.size() != 2 ||
                (set->args[0]->kind != ExprKind::Name && set->args[0]->kind != ExprKind::Index)) {
                syntax(set->loc);
                continue;
            }
            const std::string member = paramMember(set->args[0]);
            auto p = std::find_if(out_.plugin.params.begin(), out_.plugin.params.end(),
                                  [&](const ParamModel& m) { return member == m.member; });
            if (p == out_.plugin.params.end() || p->output || member == f->params[0]->name ||
                member.starts_with(f->params[0]->name + "[")) {
                error(set->args[0]->loc, "script.patch.param",
                      "a factory patch sets a writable Param member",
                      "use a Param member of this plugin, not a meter or a text key");
                continue;
            }
            if (!assigned.insert(p->id).second)
                error(set->loc, "script.patch.duplicate",
                      "a factory patch sets '" + p->key + "' twice",
                      "keep one .set() for each parameter in this patch");
            auto value = evaluate(set->args[1]);
            if (!value) continue;
            double physical = 0;
            if (value->kind == Constant::Kind::String && p->kind == ParamModel::Kind::Choice) {
                size_t choice = 0;
                std::string all;
                while (choice < p->choices.size() &&
                       script::detail::choiceKey(*p, choice) != value->stringValue)
                    ++choice;
                for (size_t k = 0; k < p->choices.size(); ++k)
                    all += (all.empty() ? "\"" : ", \"") + script::detail::choiceKey(*p, k) + "\"";
                if (choice == p->choices.size()) {
                    error(set->loc, "script.patch.choice",
                          "unknown choice key '" + value->stringValue + "'",
                          "use one of " + p->key + "'s keys: " + all);
                    continue;
                }
                physical = static_cast<double>(choice);
            } else if (value->numeric()) {
                physical = value->asDouble();
            } else {
                error(set->loc, "script.patch.value",
                      "a factory patch value is a constant physical number, boolean or choice key",
                      "write a number in the parameter's unit, a bool, or a choice key in quotes");
                continue;
            }
            if (!std::isfinite(physical) || physical < p->min || physical > p->max ||
                (p->kind != ParamModel::Kind::Continuous && physical != std::floor(physical)))
                error(
                    set->loc, "script.patch.range",
                    "factory patch value for '" + p->key +
                        "' is outside its range or not a whole step",
                    "use a value in the Param's declared physical range (percent as 30, not 0.3)");
            patch.values.emplace_back(p->id, physical);
        }
        out_.plugin.factoryPatches.push_back(std::move(patch));
    }
    scopes_ = std::move(savedScopes);
    fn_ = savedFn;
}

// p.file(sample, "factory:pad.flac"): a file member and one of the
// plugin's factory files.
void Sema::evaluatePatchFile(CallExpr* call, FactoryPatchModel& patch) {
    const std::string example = "p.add(\"Name\").file(sample, \"factory:pad.flac\")";
    const FileModel* file = nullptr;
    if (call->args.size() == 2 && call->args[0]->kind == ExprKind::Name)
        for (const FileModel& m : out_.plugin.files)
            if (static_cast<NameExpr*>(call->args[0])->path == std::vector<std::string>{m.member})
                file = &m;
    if (!file) {
        error(call->loc, "script.patch.file", "a factory patch's file is a file member's", example);
        return;
    }
    auto value = evaluate(call->args[1]);
    if (!value) return;
    if (value->kind != Constant::Kind::String ||
        !script::detail::factoryFileName(value->stringValue)) {
        error(call->args[1]->loc, "script.patch.file",
              "a factory patch's file is one of the plugin's factory files, \"factory:<name>\"",
              example);
        return;
    }
    for (const auto& [id, given] : patch.files)
        if (id == file->id) {
            error(call->loc, "script.patch.duplicate",
                  "a factory patch sets '" + file->key + "' twice",
                  "keep one .file() for each file in this patch");
            return;
        }
    patch.files.emplace_back(file->id, value->stringValue);
}

// p.route("lfo1>cutoff", 1.5) or p.route("lfo1>cutoff", 1.5, "modwheel"):
// names a source (the script's, or an instrument's own) and a parameter
// routes may move. The plugin's definition checks the rest as a patch's
// routes are checked.
void Sema::evaluateRoute(CallExpr* call, FactoryPatchModel& patch, std::set<std::string>& routed) {
    const PluginModel& p = out_.plugin;
    const std::string example = "p.add(\"Name\").route(\"lfo1>cutoff\", 1.5, \"modwheel\")";
    if (call->args.size() != 2 && call->args.size() != 3) {
        error(call->loc, "script.patch.route",
              ".route() takes the route, its amount and, optionally, a source it goes through",
              example);
        return;
    }
    auto route = evaluate(call->args[0]);
    auto amount = evaluate(call->args[1]);
    std::optional<Constant> via;
    if (call->args.size() == 3) via = evaluate(call->args[2]);
    if (!route || route->kind != Constant::Kind::String || !amount || !amount->numeric() ||
        (call->args.size() == 3 && (!via || via->kind != Constant::Kind::String))) {
        error(call->loc, "script.patch.route",
              ".route() takes text in quotes, a constant number and optionally text", example);
        return;
    }
    const auto isSource = [&](const std::string& key) {
        for (const SourceModel& s : p.sources)
            if (s.key == key) return true;
        if (p.kind == PluginKind::Instrument)
            for (const auto& b : script::detail::kInstrumentSources)
                if (key == b.key) return true;
        return false;
    };
    const std::string& text = route->stringValue;
    const size_t arrow = text.find('>');
    const std::string from = arrow == std::string::npos ? text : text.substr(0, arrow);
    const std::string to = arrow == std::string::npos ? std::string() : text.substr(arrow + 1);
    bool ok = true;
    if (!isSource(from)) {
        error(call->args[0]->loc, "script.patch.route",
              "'" + from + "' is not one of this plugin's sources",
              "a route is \"source>parameter\", the source a Source member's key" +
                  std::string(p.kind == PluginKind::Instrument
                                  ? " or one of an instrument's own (velocity, modwheel ...)"
                                  : ""));
        ok = false;
    }
    const auto dest = std::find_if(p.params.begin(), p.params.end(),
                                   [&](const ParamModel& m) { return m.key == to; });
    if (dest == p.params.end() || !dest->modulatable || dest->output ||
        dest->kind != ParamModel::Kind::Continuous) {
        error(call->args[0]->loc, "script.patch.route",
              "'" + to + "' is not a parameter routes may move",
              "name a continuous parameter marked .modulated() or .polyModulated(), by its key");
        ok = false;
    }
    if (via && !isSource(via->stringValue)) {
        error(call->args[2]->loc, "script.patch.route",
              "'" + via->stringValue + "' is not one of this plugin's sources",
              "the third argument names a source the route goes through, or leave it out");
        ok = false;
    }
    if (ok && !routed.insert(text).second) {
        error(call->loc, "script.patch.route", "a factory patch has the route '" + text + "' twice",
              "keep one .route() for each source and parameter");
        ok = false;
    }
    if (ok)
        patch.routes.push_back({text, via ? via->stringValue : std::string(), amount->asDouble()});
}

void Sema::evaluateInfo(FieldDecl* f) {
    InfoModel& info = out_.plugin.info;
    ModuleInfoModel& module = out_.plugin.moduleInfo;
    const bool isModule = out_.plugin.kind == PluginKind::Module;
    const std::string code = isModule ? "script.module.info" : "script.plugin.info";
    const std::string identity = isModule ? "ModuleInfo" : "Info";
    if (!f->init || f->init->kind != ExprKind::InitList) {
        error(f->loc, code, identity + " is written with designated members",
              "static constexpr " + identity +
                  " info = {.name = \"Tilt\", .id = \"com.example.tilt\"};");
        return;
    }
    const std::vector<std::string> order =
        isModule
            ? std::vector<std::string>{"name", "id",   "vendor", "version", "description",
                                       "url",  "tags", "width",  "height"}
            : std::vector<std::string>{"name",   "id",       "vendor",   "version",   "description",
                                       "url",    "features", "channels", "sidechain", "outputs",
                                       "voices", "latency",  "tail"};
    auto* list = static_cast<InitListExpr*>(f->init);
    size_t last = 0;
    std::set<std::string> given;
    for (auto& item : list->items) {
        if (isModule && !given.insert(item.designator).second)
            error(item.loc, code, "a ModuleInfo member is initialized twice",
                  "give each module identity member once");
        if (item.designator.empty()) {
            error(item.loc, code, "name each of Info's members: .name = \"...\"",
                  "{.name = \"Tilt\", .id = \"com.example.tilt\"}");
            continue;
        }
        auto pos = std::find(order.begin(), order.end(), item.designator);
        if (pos == order.end()) {
            std::string all;
            for (const auto& o : order) all += (all.empty() ? "" : ", ") + o;
            error(item.loc, code, "Info has no member '" + item.designator + "'",
                  "its members: " + all);
            continue;
        }
        const size_t index = static_cast<size_t>(pos - order.begin());
        if (index < last) {
            error(item.loc, "script.type.designator_order",
                  "designated initializers must follow Info's order: name, id, vendor, version, "
                  "description, url, features, channels, sidechain, outputs, voices, latency, tail",
                  "move ." + item.designator + " earlier" +
                      (isModule ? "; ModuleInfo order: name, id, vendor, version, description, "
                                  "url, tags, width, height"
                                : ""));
        }
        last = index;
        auto v = evaluate(item.value);
        if (!v) continue;
        const std::string& d = item.designator;
        auto text = [&](std::string& target) {
            if (v->kind != Constant::Kind::String) {
                error(item.loc, code, "." + d + " is text in quotes", "." + d + " = \"...\"");
                return;
            }
            target = v->stringValue;
        };
        auto integer = [&](int& target) {
            if (v->kind != Constant::Kind::Int) {
                error(item.loc, code, "." + d + " is a whole number", "." + d + " = 0");
                return;
            }
            target = static_cast<int>(v->intValue);
        };
        if (isModule && (d == "width" || d == "height")) {
            int& dimension = d == "width" ? module.width : module.height;
            if (v->kind != Constant::Kind::Int || v->intValue < 0 || v->intValue > 2147483647)
                error(item.loc, code, "a module dimension is a nonnegative int",
                      "." + d + " = 0 for automatic layout");
            else
                dimension = static_cast<int>(v->intValue);
        } else if (d == "name")
            text(info.name);
        else if (d == "id")
            text(info.id);
        else if (d == "vendor")
            text(info.vendor);
        else if (d == "version")
            text(info.version);
        else if (d == "description")
            text(info.description);
        else if (d == "url")
            text(info.url);
        else if (d == "sidechain") {
            if (v->kind != Constant::Kind::Bool)
                error(item.loc, code, ".sidechain is true or false", ".sidechain = true");
            info.sidechain = v->boolValue;
        } else if (d == "voices")
            integer(info.voices);
        else if (d == "latency")
            integer(info.latency);
        else if (d == "tail")
            integer(info.tail);
        else if (d == "channels") {
            if (v->kind != Constant::Kind::List) {
                error(item.loc, code, ".channels is a list: {2, 1}",
                      ".channels = {2, 1}: stereo, else mono");
                continue;
            }
            for (const Constant& c : v->list) {
                if (c.kind != Constant::Kind::Int || c.intValue < 1 || c.intValue > 16) {
                    error(item.loc, code, ".channels lists bus widths from 1 to 16",
                          ".channels = {2, 1}");
                    break;
                }
                info.channels.push_back(static_cast<int>(c.intValue));
            }
            if (info.channels.size() > 4)
                error(item.loc, code, "at most four channel layouts",
                      "keep the four layouts the plugin needs most");
        } else if (d == "features" || d == "tags") {
            // CLAP's spelling: lower case, digits and '-'. The main category
            // comes from the kind, so it is not repeated here.
            if (v->kind != Constant::Kind::List) {
                error(item.loc, code, "." + d + " is a list of tags: {\"utility\"}",
                      "." + d + " = {\"utility\"}");
                continue;
            }
            for (const Constant& c : v->list) {
                bool ok = c.kind == Constant::Kind::String && !c.stringValue.empty() &&
                          c.stringValue.size() <= 32;
                for (char ch : ok ? c.stringValue : std::string())
                    ok = ok && ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-');
                if (!ok) {
                    error(item.loc, code, "." + d + " lists tags: lower case, digits and '-'",
                          "." + d + " = {\"utility\", \"poly\"}");
                    break;
                }
                if (!isModule &&
                    (c.stringValue == "instrument" || c.stringValue == "audio-effect" ||
                     c.stringValue == "note-effect")) {
                    error(item.loc, code,
                          "'" + c.stringValue + "' is the main category, which the kind gives",
                          "leave it out; list what the plugin is: .features = {\"reverb\"}");
                    break;
                }
                info.features.push_back(c.stringValue);
            }
            if (info.features.size() > 4)
                error(item.loc, code, "at most four " + d, "keep the four that say most about it");
        } else if (d == "outputs") {
            if (v->kind != Constant::Kind::List) {
                error(item.loc, code, ".outputs is a list of names: {\"Kick\", \"Snare\"}",
                      ".outputs = {\"Kick\", \"Snare\"}");
                continue;
            }
            for (const Constant& c : v->list) {
                if (c.kind != Constant::Kind::String || c.stringValue.empty()) {
                    error(item.loc, code, ".outputs lists names in quotes",
                          ".outputs = {\"Kick\", \"Snare\"}");
                    break;
                }
                info.outputs.push_back(c.stringValue);
            }
            if (info.outputs.size() > 8)
                error(item.loc, code, "at most eight extra outputs",
                      "keep eight; mix the rest into the main output");
        }
    }
    if (info.name.empty())
        error(f->loc, isModule ? "script.module.name" : "script.plugin.name", "Info needs a .name",
              ".name = \"My Effect\"");
    if (info.name.size() > 63)
        error(f->loc, isModule ? "script.module.name" : "script.plugin.name",
              "the plugin's name is longer than 63 bytes",
              "shorten it; .description holds the rest");
    // Reverse-DNS, as plugin formats and the framework take it: labels of
    // letters, digits and '-', two or more, joined by '.'.
    std::string suggested = snakeCase(info.name.empty() ? std::string("plugin") : info.name);
    for (char& c : suggested)
        if (c == '_') c = '-';
    if (info.id.empty()) {
        error(f->loc, isModule ? "script.module.id" : "script.plugin.id",
              "Info needs an .id: a reverse-DNS name that identifies the plugin forever",
              ".id = \"com.yourname." + suggested + "\"");
    } else {
        bool ok = info.id.size() <= 255 && info.id.find('.') != std::string::npos &&
                  info.id.front() != '.' && info.id.back() != '.' &&
                  info.id.find("..") == std::string::npos;
        for (char c : info.id)
            ok = ok && (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-');
        if (!ok)
            error(f->loc, isModule ? "script.module.id" : "script.plugin.id",
                  "Info's .id is a reverse-DNS name: words of letters, digits and '-', joined by "
                  "'.'",
                  ".id = \"com.yourname." + suggested + "\"");
    }
    {
        // MAJOR.MINOR.PATCH, which every plugin format can show.
        int parts = 0;
        bool digits = false, ok = true;
        for (char c : info.version) {
            if (std::isdigit(static_cast<unsigned char>(c))) {
                digits = true;
            } else if (c == '.' && digits) {
                ++parts;
                digits = false;
            } else {
                ok = false;
            }
        }
        if (!ok || !digits || parts != 2)
            error(f->loc, code, "'" + info.version + "' is not a version",
                  ".version = \"1.2.0\" (major, minor, patch)");
    }
    if (info.voices < 0 || info.voices > 64)
        error(f->loc, code, ".voices is from 1 to 64 (0: the default, 8)", ".voices = 8");
    if (info.latency < 0)
        error(f->loc, code, ".latency cannot be negative",
              ".latency = 0, or the delay the plugin adds, in samples");
    if (info.tail < -1)
        error(f->loc, code, ".tail is samples, or -1 for forever",
              ".tail = 0 (it stops with its input), the tail in samples, or -1 (it rings forever)");
    if (isModule) {
        module.name = info.name;
        module.id = info.id;
        module.vendor = info.vendor;
        module.version = info.version;
        module.description = info.description;
        module.url = info.url;
        module.tags = info.features;
    }
}

void Sema::evaluatePort(FieldDecl* f) {
    auto v = evaluate(f->init);
    if (!v) return;
    if (v->kind != Constant::Kind::Port) {
        error(f->loc, "script.module.port_declaration", "a module port needs a port factory",
              "declare Input in = audioIn(\"In\"); or Output out = audioOut(\"Out\");");
        return;
    }
    PortModel port = v->port;
    if (port.output !=
        ((f->qt.type->members ? f->qt.type->element : f->qt.type)->builtin == b_.cls("Output"))) {
        error(f->loc, "script.module.port_direction", "the factory must match Input or Output",
              "use a ...In factory for Input and a ...Out factory for Output");
        return;
    }
    port.member = f->name;
    port.offset = f->offset;
    if (port.key.empty()) port.key = snakeCase(f->name);
    if (!validKey(port.key))
        error(f->loc, "script.module.key", "invalid module port key '" + port.key + "'",
              "use lower case letters, digits and underscores: .withKey(\"signal_in\")");
    if (port.name.empty() || port.name.size() > 63)
        error(f->loc, "script.module.port_name", "a port needs a name of 1 to 63 bytes",
              "use a short name in the module's port factory");
    if (!std::isfinite(port.normal))
        error(f->loc, "script.module.port_normal", "a port's normal must be finite",
              "give .normal() a finite constant value");
    const Type* t = f->qt.type;
    const int count = t->members ? t->count : 1;
    for (int j = 0; j < count; ++j) {
        PortModel element = port;
        if (t->members) {
            element.member += "[" + std::to_string(j) + "]";
            element.name += " " + std::to_string(j + 1);
            element.key += "_" + std::to_string(j + 1);
            element.offset += j * t->element->size;
            if (element.name.size() > 63)
                error(f->loc, "script.module.port_name", "an indexed port name exceeds 63 bytes",
                      "shorten the bank's display name");
        }
        out_.plugin.ports.push_back(std::move(element));
    }
}

void Sema::evaluateSource(FieldDecl* f) {
    const std::string want = "Source " + f->name + " = voiceSource(\"LFO 1\");";
    auto value = evaluate(f->init);
    if (!value) return;
    if (value->kind != Constant::Kind::Source) {
        error(f->init->loc, "script.source.declaration", "a source is declared with its name",
              want);
        return;
    }
    SourceModel m = value->source;
    m.member = f->name;
    if (m.key.empty()) m.key = snakeCase(f->name);
    if (!validKey(m.key) || m.key.find('.') != std::string::npos)
        error(f->loc, "script.source.key", "'" + m.key + "' is not a usable route name",
              "keys are lowercase letters, digits and _: rename the member, or give "
              ".withKey(\"lfo1\")");
    m.offset = f->offset;
    if (m.name.empty() || m.name.size() > 63)
        error(f->init->loc, "script.source.declaration",
              "a source's name is from 1 to 63 characters", want);
    f->sourceIndex = static_cast<int>(out_.plugin.sources.size());
    out_.plugin.sources.push_back(std::move(m));
    out_.plugin.sourceFields.push_back(f);
}

void Sema::evaluateFile(FieldDecl* f) {
    const bool convolver = f->qt.type->builtin == b_.convolver();
    const std::string want = convolver ? "Convolver " + f->name + " = impulseResponse(\"Room\");"
                                       : "AudioFile " + f->name + " = audioFile(\"Sample\");";
    auto value = evaluate(f->init);
    if (!value) return;
    if (value->kind != Constant::Kind::File) {
        error(f->init->loc, "script.file.declaration", "a file is declared with its name", want);
        return;
    }
    FileModel m = value->file;
    if ((m.kind == FileModel::Kind::Impulse) != convolver) {
        error(f->init->loc, "script.file.kind",
              convolver ? "a Convolver's file is an impulse response"
                        : "an AudioFile is declared with audioFile(); impulse responses are a "
                          "Convolver's",
              want);
        return;
    }
    m.member = f->name;
    if (m.key.empty()) m.key = snakeCase(f->name);
    if (!validKey(m.key) || m.key.find('.') != std::string::npos)
        error(f->loc, "script.file.key", "'" + m.key + "' is not a usable patch key",
              "keys are lowercase letters, digits and _: rename the member, or give "
              ".withKey(\"sample\")");
    else if (m.key == "routes")
        error(f->loc, "script.file.key", "'routes' is the patch's own member, not a file's key",
              "rename the member, or give .withKey(\"sample\")");
    m.id = script::detail::keyId(m.key);
    m.offset = f->offset;
    if (m.name.empty() || m.name.size() > 63)
        error(f->init->loc, "script.file.declaration", "a file's name is between 1 and 63 bytes",
              want);
    out_.plugin.files.push_back(std::move(m));
    out_.plugin.fileFields.push_back(f);
}

void Sema::evaluateParam(FieldDecl* f) {
    auto value = evaluate(f->init);
    if (!value) return;
    if (value->kind != Constant::Kind::Spec) {
        error(
            f->init->loc, "script.param.declaration", "a parameter is declared with a factory",
            "Param " + f->name +
                " = decibels(\"Gain\", -24, 24, 0);  (or frequency, milliseconds, percent, ratio, "
                "semitones, cents, integer, choice, toggle)");
        return;
    }
    ParamModel p = value->spec;
    p.member = f->name;
    if (p.key.empty()) p.key = snakeCase(f->name);
    if (!validKey(p.key))
        error(f->loc, "script.param.key", "'" + p.key + "' is not a usable patch key",
              "keys are lowercase letters, digits and _: rename the member, or give "
              ".withKey(\"low_cut\")");
    if (p.id == 0) p.id = script::detail::keyId(p.key);
    p.offset = f->offset;
    auto bad = [&](const std::string& what, const std::string& hint) {
        error(f->init->loc, "script.param.range", p.name + ": " + what, hint);
    };
    if (p.name.empty())
        bad("a parameter needs a name", "give the factory a nonempty name in quotes");
    if (p.name.size() > 63)
        bad("the name is longer than 63 bytes", "shorten the name to at most 63 UTF-8 bytes");
    if (!std::isfinite(p.min) || !std::isfinite(p.max) || !std::isfinite(p.def))
        bad("its range must be finite", "use finite minimum, maximum and default values");
    if (!(p.max > p.min))
        bad("the maximum must be above the minimum",
            "increase the maximum or decrease the minimum");
    if (p.def < p.min || p.def > p.max)
        bad("the default " + std::to_string(p.def) + " is outside " + std::to_string(p.min) + ".." +
                std::to_string(p.max),
            "choose a default between the minimum and maximum");
    if (p.curve == ParamModel::Curve::Log && p.min <= 0)
        bad("a logarithmic range must start above 0",
            "use a positive minimum or .curved(Curve::Linear)");
    if (p.curve == ParamModel::Curve::Pow && (!std::isfinite(p.curveK) || !(p.curveK > 0)))
        bad("a power curve's exponent must be finite and above 0",
            "use .curved(Curve::Pow, 3), or another finite positive exponent");
    if (p.curve == ParamModel::Curve::Log && p.max / p.min > 1e15)
        bad("a logarithmic range spans at most 15 decades",
            "reduce maximum/minimum to at most 1e15");
    if (p.kind == ParamModel::Kind::Choice) {
        if (p.choices.size() < 2)
            bad("a choice needs at least two options", "list two or more distinct option names");
        std::set<std::string> seen;
        for (const auto& c : p.choices) {
            if (c.empty() || c.size() > 31)
                bad("each option is 1 to 31 bytes",
                    "use nonempty option names of at most 31 UTF-8 bytes");
            if (!seen.insert(c).second)
                bad("the option '" + c + "' appears twice", "give every option a distinct name");
        }
    }
    if (p.kind != ParamModel::Kind::Continuous && p.def != std::floor(p.def))
        bad("its default must be a whole number", "use an integer literal for the default");
    if (p.kind == ParamModel::Kind::Integer &&
        (p.min != std::floor(p.min) || p.max != std::floor(p.max)))
        bad("an integer parameter's range is whole numbers",
            "use integer literals for its minimum and maximum");
    if (p.kind == ParamModel::Kind::Integer && (p.min < -2147483648.0 || p.max > 2147483647.0))
        bad("an integer parameter's range must fit in int",
            "keep the range between -2147483648 and 2147483647");
    if (!std::isfinite(p.smoothingMs) || p.smoothingMs < 0)
        bad("a smoothing time must be finite and nonnegative",
            "use .smoothed(20), or another finite nonnegative time in ms");
    if (p.smoothingMs > 0 && p.kind != ParamModel::Kind::Continuous)
        bad("only continuous parameters glide", "remove .smoothed()");
    if (p.smoothingMs > 0 && p.output)
        bad("a meter does not glide", "remove .smoothed() from the meter");
    if (p.offAtMinimum &&
        !(p.kind == ParamModel::Kind::Continuous || p.kind == ParamModel::Kind::Integer))
        bad(".offAtMin() is for continuous and integer parameters",
            "remove .offAtMin() from a choice or toggle");
    if (p.output && p.modulatable)
        bad("a meter cannot be modulated",
            "remove .modulated() or .polyModulated() from the meter");
    if (!p.choiceKeys.empty()) {
        if (p.kind != ParamModel::Kind::Choice)
            bad(".keys() names a choice's options", "remove .keys(), or make it a choice()");
        else if (p.choiceKeys.size() != p.choices.size())
            bad(".keys() gives " + std::to_string(p.choiceKeys.size()) + " keys for " +
                    std::to_string(p.choices.size()) + " choices",
                "give one key for each choice, in the same order");
        std::set<std::string> seen;
        for (const auto& k : p.choiceKeys) {
            bool ok = !k.empty() && k[0] >= 'a' && k[0] <= 'z';
            for (char c : k)
                ok = ok && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
            if (!ok)
                bad("'" + k + "' is not a usable choice key",
                    "keys are lowercase letters, digits and _, starting with a letter: \"db12\"");
            else if (!seen.insert(k).second)
                bad("the choice key '" + k + "' is given twice",
                    "give each choice a key of its own");
        }
    }
    for (const auto& r : p.roles)
        if (!roleVocabulary().count(r)) {
            std::string all;
            for (const auto& x : roleVocabulary()) all += (all.empty() ? "" : ", ") + x;
            bad("unknown role '" + r + "'", "roles: " + all);
        }
    p.choices.shrink_to_fit();
    f->paramIndex = static_cast<int>(out_.plugin.params.size());
    const Type* t = f->qt.type;
    const int count = t->members ? t->count : 1;
    if (t->members && value->spec.id != 0)
        error(f->loc, "script.module.array_id",
              "a parameter array derives an ID for each element's key",
              "omit .withId() on Params<N>; use .withKey() to set its key stem");
    for (int j = 0; j < count; ++j) {
        ParamModel element = p;
        if (t->members) {
            element.member += "[" + std::to_string(j) + "]";
            element.name += " " + std::to_string(j + 1);
            element.key += "_" + std::to_string(j + 1);
            element.id = script::detail::keyId(element.key);
            element.offset += j * t->element->size;
            if (element.name.size() > 63)
                bad("an indexed name exceeds 63 bytes", "shorten the array's display name");
        }
        out_.plugin.params.push_back(std::move(element));
        out_.plugin.paramFields.push_back(f);
        conditions_.push_back(value->conditions);
    }
    if (out_.plugin.kind == PluginKind::Module && out_.plugin.params.size() > 256)
        error(f->loc, "script.module.param_limit", "a module has at most 256 parameters",
              "reduce the parameter arrays or split the module");
}

void Sema::resolveActivity() {
    PluginModel& plugin = out_.plugin;
    for (size_t i = 0; i < plugin.params.size(); ++i) {
        ParamModel& p = plugin.params[i];
        if (conditions_[i].size() > static_cast<size_t>(4))
            error(plugin.paramFields[i]->init->loc, "script.param.active",
                  p.name + ": a parameter has at most 4 conditions",
                  "make one condition depend on another: the parameter a condition names "
                  "must apply too");
        for (const Constant::Condition& c : conditions_[i]) {
            const std::string what = c.numeric  ? (c.below ? ".activeBelow()" : ".activeAbove()")
                                     : c.unless ? ".activeUnless()"
                                                : ".activeWhen()";
            size_t j = 0;
            while (j < plugin.params.size() && plugin.params[j].member != c.member) ++j;
            if (j == plugin.params.size()) {
                error(c.loc, "script.param.active", "'" + c.member + "' is not a parameter",
                      what + " names a toggle or a choice Param member declared above");
                continue;
            }
            const ParamModel& on = plugin.params[j];
            if (j >= i) {
                error(c.loc, "script.param.active",
                      j == i ? "'" + c.member + "' cannot depend on itself"
                             : "'" + c.member + "' is declared below '" + p.member + "'",
                      j == i ? "name the toggle or choice that decides whether it applies"
                             : "declare '" + c.member + "' above '" + p.member + "'");
                continue;
            }
            if (on.output) {
                error(c.loc, "script.param.active", "a meter cannot decide what applies",
                      "name a toggle or a choice the user sets");
                continue;
            }
            ParamModel::Condition resolved;
            resolved.param = static_cast<int>(j);
            const bool number =
                on.kind == ParamModel::Kind::Continuous || on.kind == ParamModel::Kind::Integer;
            if (c.numeric != number) {
                error(c.loc, "script.param.active",
                      c.numeric ? "'" + c.member + "' is not a number: " + what +
                                      " names a continuous or integer parameter"
                                : "'" + c.member + "' is a number: " + what +
                                      " names a toggle or a choice",
                      c.numeric ? ".activeWhen(" + c.member + ") for a toggle, or .activeWhen(" +
                                      c.member + ", {\"...\"}) for a choice"
                                : ".activeAbove(" + c.member + ", value) or .activeBelow(" +
                                      c.member + ", value)");
                continue;
            }
            if (c.numeric) {
                // Strictly above (below) the bound: a bound at or past the
                // far end of the range leaves nothing.
                if (c.below ? c.bound <= on.min : c.bound >= on.max) {
                    error(c.loc, "script.param.active",
                          "'" + c.member + "' is never " + (c.below ? "below " : "above ") +
                              std::to_string(c.bound) + ", so '" + p.member + "' would never apply",
                          "give a value inside " + c.member + "'s range, " +
                              std::to_string(on.min) + " to " + std::to_string(on.max));
                    continue;
                }
                (c.below ? resolved.below : resolved.above) = c.bound;
                p.activeWhen.push_back(std::move(resolved));
                continue;
            }
            if (on.kind == ParamModel::Kind::Toggle) {
                if (c.listed) {
                    error(c.loc, "script.param.active",
                          "'" + c.member + "' is a toggle: its condition takes no options",
                          what + ": ." + (c.unless ? "activeUnless" : "activeWhen") + "(" +
                              c.member + ")");
                    continue;
                }
                resolved.values = {c.unless ? 0 : 1};
            } else if (on.kind == ParamModel::Kind::Choice) {
                std::string all;
                for (const auto& label : on.choices)
                    all += (all.empty() ? "\"" : ", \"") + label + "\"";
                if (!c.listed) {
                    error(c.loc, "script.param.active",
                          "'" + c.member + "' is a choice: name the options it applies with",
                          what + " with a list of " + c.member + "'s options: " + all);
                    continue;
                }
                std::vector<bool> named(on.choices.size(), false);
                bool known = true;
                for (const std::string& o : c.options) {
                    const auto k = script::detail::findChoice(on, o);
                    if (!k) {
                        error(c.loc, "script.param.active",
                              "'" + c.member + "' has no option '" + o + "'",
                              "use its labels (or keys): " + all);
                        known = false;
                        break;
                    }
                    named[*k] = true;
                }
                if (!known) continue;
                for (size_t k = 0; k < named.size(); ++k)
                    if (named[k] != c.unless) resolved.values.push_back(static_cast<int>(k));
                if (resolved.values.empty()) {
                    error(c.loc, "script.param.active",
                          "with every option excluded, '" + p.member + "' would never apply",
                          "leave out at least one of " + c.member + "'s options");
                    continue;
                }
            }
            p.activeWhen.push_back(std::move(resolved));
        }
    }
}

}  // namespace supple::scriptc
