// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The functions of a script the runtime calls: which there are, how each is
// declared, and what to say about a name from another framework.
#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "sema.h"

namespace supple::scriptc {

namespace {

struct Hook {
    std::string name;
    std::string declaration;
    // "int", "bool", or a runtime class taken by reference.
    std::vector<std::string> args;
    FunctionDecl* PluginModel::* slot;
};

// The hooks of every plugin of `kind`. startVoice() has two forms.
const std::vector<Hook>& hooks(PluginKind kind) {
    using M = PluginModel;
    static const auto with = [](std::vector<Hook> own) {
        own.insert(own.begin(),
                   {{"prepare", "void prepare()", {}, &M::prepare},
                    {"update", "void update()", {}, &M::update},
                    {"draw", "void draw(Canvas& g)", {"Canvas"}, &M::draw},
                    {"pointer", "void pointer(const Pointer& p)", {"Pointer"}, &M::pointer}});
        return own;
    };
    static const Hook process = {"process", "void process(Block& io)", {"Block"}, &M::process};
    static const Hook editor = {"editor", "void editor(Editor& e)", {"Editor"}, &M::editor};
    static const std::vector<Hook> effect = with({process, editor});
    static const std::vector<Hook> instrument =
        with({process,
              editor,
              {"startVoice", "void startVoice(int v)", {"int"}, &M::startVoice},
              {"startVoice", "void startVoice(int v)", {"int", "bool"}, &M::startVoiceRetrigger},
              {"releaseVoice", "void releaseVoice(int v)", {"int"}, &M::releaseVoice},
              {"stopVoice", "void stopVoice(int v)", {"int"}, &M::stopVoice},
              {"pedalChange",
               "void pedalChange(int number, int value)",
               {"int", "int"},
               &M::pedalChange},
              {"noteNames", "void noteNames(NoteNames& names)", {"NoteNames"}, &M::noteNames}});
    static const std::vector<Hook> module =
        with({{"process", "void process(int frames)", {"int"}, &M::process},
              {"panel", "void panel(Panel& p)", {"Panel"}, &M::editor}});
    return kind == PluginKind::Module       ? module
           : kind == PluginKind::Instrument ? instrument
                                            : effect;
}

// A name other frameworks give a hook, which nothing would call here.
struct Foreign {
    std::string means;  // what the runtime does instead
    std::string hint;
};

const Foreign* foreignHook(const std::string& name) {
    static const auto table = [] {
        std::map<std::string, Foreign> t;
        const auto add = [&](const std::vector<std::string>& names, const Foreign& f) {
            for (const auto& n : names) t.emplace(n, f);
        };
        add({"mouse", "onMouse", "mouseDown", "onMouseDown", "mouseDrag", "onMouseDrag", "mouseUp",
             "onMouseUp", "mouseMove", "onMouseMove", "onPointer", "pointerDown", "onPointerDown",
             "onClick", "onDrag", "handleMouse", "onWheel", "mouseWheel"},
            {"pointer(const Pointer& p) for every press, drag, release, move and wheel",
             "rename it: void pointer(const Pointer& p), and switch on p.action()"});
        add({"paint", "onDraw", "drawEditor", "drawUi", "drawUI", "gui", "ui"},
            {"draw(Canvas& g) to draw the editor", "rename it: void draw(Canvas& g)"});
        add({"createEditor", "layout", "buildEditor", "setupEditor"},
            {"editor(Editor& e) once, to size the editor and add controls",
             "rename it: void editor(Editor& e)"});
        add({"processBlock", "processSample", "processAudio", "render", "run"},
            {"process(Block& io)", "rename it: void process(Block& io)"});
        add({"prepareToPlay", "init", "setup", "initialize", "setSampleRate"},
            {"prepare()",
             "rename it: void prepare()  (sampleRate() and maxBlockSize() are known there)"});
        add({"parameterChanged", "onParamChange", "updateParameters"},
            {"update() after parameters change", "rename it: void update()"});
        return t;
    }();
    const auto it = table.find(name);
    return it == table.end() ? nullptr : &it->second;
}

bool takes(const Builtins& b, const FunctionDecl* f, const std::vector<std::string>& args) {
    if (!f->resultType.type || !f->resultType.type->isVoid() || f->isConst ||
        f->params.size() != args.size())
        return false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const QualType& q = f->params[i]->qt;
        if (args[i] == "int" || args[i] == "bool") {
            if (q.isRef || q.type != (args[i] == "int" ? b.intType() : b.boolType())) return false;
            continue;
        }
        // Only a Pointer is the script's to read alone.
        if (!q.type || q.type->kind != TypeKind::Object || q.type->builtin != b.cls(args[i]) ||
            !q.isRef || (q.isConst && args[i] != "Pointer"))
            return false;
    }
    return true;
}

// noteNames() is younger than many a saved script: one that takes no NoteNames
// is the script's own function.
bool scriptsOwn(const FunctionDecl& f) {
    return f.name == "noteNames" &&
           std::none_of(f.params.begin(), f.params.end(), [](const auto& p) {
               const Type* t = p->qt.type;
               return t && t->kind == TypeKind::Object && t->builtin &&
                      t->builtin->name == "NoteNames";
           });
}

}  // namespace

bool isHook(PluginKind kind, const FunctionDecl& f) {
    const auto& all = hooks(kind);
    return !scriptsOwn(f) &&
           std::any_of(all.begin(), all.end(), [&](const Hook& h) { return h.name == f.name; });
}

void Sema::extractHooks() {
    PluginModel& p = out_.plugin;
    for (FunctionDecl* f : p.decl->methods) extractHook(f);

    const Loc at = p.decl->loc;
    const std::string& name = p.decl->name;
    if (p.kind == PluginKind::Instrument) {
        if (!p.startVoice && !p.startVoiceRetrigger)
            error(at, "script.plugin.voices", name + " needs  void startVoice(int v)",
                  "the runtime calls it when voice v starts a note: start its envelope there, "
                  "reading voiceKey(v) and voiceVelocity(v)");
        if (!p.releaseVoice)
            error(at, "script.plugin.voices", name + " needs  void releaseVoice(int v)",
                  "the runtime calls it when voice v's key is up: start its release there, and "
                  "call voiceFinished(v) in process() once it has died away");
    }
    if (p.process || p.kind == PluginKind::NoteEffect) return;
    if (p.kind == PluginKind::Module)
        error(at, "script.module.process", "a module needs void process(int frames)",
              "read Input and write Output members for frames frames");
    else
        error(at, "script.plugin.process", name + " needs  void process(Block& io)",
              p.kind == PluginKind::Effect
                  ? "io[channel][frame] holds the input; write the output in place"
                  : "write the output into io[channel][frame] (it arrives silent)");
}

void Sema::extractHook(FunctionDecl* f) {
    if (scriptsOwn(*f)) return;
    PluginModel& p = out_.plugin;
    const std::string& n = f->name;
    const bool module = p.kind == PluginKind::Module;
    const auto declareAs = [&](const std::string& want) {
        error(f->loc, module ? "script.module.hook" : "script.plugin.hook",
              n + "() is a hook the runtime calls; declare it as " + want, want);
    };

    const Hook* near = nullptr;
    for (const Hook& hook : hooks(p.kind)) {
        if (hook.name != n) continue;
        near = &hook;
        if (!takes(b_, f, hook.args)) continue;
        p.*hook.slot = f;
        return;
    }
    if (near && module && n == "process")
        error(f->loc, "script.module.process", "a module processes its ports for a frame count",
              "declare " + near->declaration + ", then read Input and write Output members");
    else if (near)
        declareAs(near->declaration);
    else if (n == "factoryPatches") {
        if (takes(b_, f, {"Patches"}))
            evaluatePatches(f);
        else
            declareAs("void factoryPatches(Patches& p)");
    } else if (n == "startVoice" || n == "releaseVoice" || n == "stopVoice" || n == "pedalChange" ||
               n == "noteNames") {
        if (module && n != "noteNames")
            error(f->loc, "script.module.voice", "modules have polyphonic cables, not voice hooks",
                  "use pitchIn() and gateIn() inputs and per-channel state in the module");
        else
            error(f->loc, "script.plugin.hook",
                  n + "() is an instrument's hook, and " + p.decl->name + " gets no notes",
                  "derive from Instrument to play notes, or give the function another name");
    } else if (n == "editor") {
        error(f->loc, "script.module.editor", "modules lay out a Panel",
              "declare void panel(Panel& p) to place module controls and jacks");
    } else if (n == "reset") {
        error(f->loc, "script.plugin.reset",
              "reset is the runtime's: it returns every member to what prepare() left, by itself",
              "remove reset(); clear nothing by hand");
    } else if (const Foreign* foreign = foreignHook(n)) {
        error(f->loc, "script.plugin.hook_name",
              "the runtime calls " + foreign->means + ", not " + n + "()", foreign->hint);
    }
}

}  // namespace supple::scriptc
