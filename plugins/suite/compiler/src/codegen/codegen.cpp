// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Code generation: the analysed tree into MIR, then MIR's generator (or its
// interpreter). Every operation is the one C++ performs, in C++'s order where
// C++ fixes one, and in the types C++ computes in: ints are 32-bit and wrap,
// float arithmetic stays float, no contraction into fused multiply-adds.
// Indexing is checked as script.h checks it. Loops count against the
// instance's budget, so a runaway loop stops the script instead of the audio
// thread.
#include <algorithm>
#include <csetjmp>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <new>
#include <set>

#include "codegen/codegen.h"

extern "C" {
#include "mir-gen.h"
#include "mir.h"
}

namespace supple::scriptc {

namespace S = supple::script;
namespace D = supple::script::detail;

namespace {

// MIR reports errors through a function that must not return.
thread_local std::jmp_buf* tMirJump = nullptr;
thread_local char tMirError[512];

extern "C" MIR_NO_RETURN void mirError(MIR_error_type_t, const char* format, ...) {
    va_list args;
    va_start(args, format);
    std::vsnprintf(tMirError, sizeof(tMirError), format, args);
    va_end(args);
    std::longjmp(*tMirJump, 1);
}

// MIR's import resolver takes no user data.
thread_local const std::map<std::string, void*>* tImports = nullptr;
void* resolveImport(const char* name) {
    if (!tImports) return nullptr;
    auto it = tImports->find(name);
    return it == tImports->end() ? nullptr : it->second;
}

}  // namespace

MIR_reg_t Codegen::frameSlot(int size, int align, int& offset) {
    align = std::max(8, align);
    frameSize_ = (frameSize_ + align - 1) / align * align;
    if (std::max(size, 1) > kMaxFrameBytes - frameSize_) {
        diags_.error(fn_->loc, "script.local.size",
                     fn_->name + "() needs more than 64 KiB of local storage and temporaries",
                     "move large arrays or structs to plugin members, or reuse scratch storage");
        // The program will be discarded before linking. Keep generating
        // within the limit so invalid input cannot overflow frameSize_.
        offset = 0;
        return frameReg_;
    }
    offset = frameSize_;
    frameSize_ += std::max(size, 1);
    MIR_reg_t r = ptemp();
    emit(MIR_ADD, reg(r), reg(frameReg_), imm(offset));
    return r;
}

void Codegen::function(FunctionDecl* f) {
    fn_ = f;
    temps_ = 0;
    frameSize_ = 0;
    locals_.clear();
    breaks_.clear();
    continues_.clear();
    std::vector<MIR_var_t> vars;
    names_.push_back(std::make_unique<std::vector<std::string>>());
    auto& owned = *names_.back();
    owned.reserve(f->params.size() + 2);
    owned.push_back("ctx");
    vars.push_back(MIR_var_t{MIR_T_P, owned.back().c_str(), 0});
    if (f->owner) {
        owned.push_back("self");
        vars.push_back(MIR_var_t{MIR_T_P, owned.back().c_str(), 0});
    }
    for (VarDecl* p : f->params) {
        owned.push_back("p_" + p->name);
        const MIR_type_t t = p->qt.isRef ? MIR_T_P : regType(kindOf(p->qt.type));
        vars.push_back(MIR_var_t{t, owned.back().c_str(), 0});
    }
    const Type* rt = f->resultType.type;
    MIR_type_t res = f->resultType.isRef   ? MIR_T_P
                     : rt && !rt->isVoid() ? regType(kindOf(rt))
                                           : MIR_T_I64;
    const std::string& name = functionNames_[f];
    func_ = MIR_new_func_arr(ctx_, name.c_str(), rt && !rt->isVoid() ? 1 : 0, &res, vars.size(),
                             vars.data());
    items_[f] = func_;
    ctxReg_ = MIR_reg(ctx_, "ctx", func_->u.func);
    selfReg_ = f->owner ? MIR_reg(ctx_, "self", func_->u.func) : 0;
    frameReg_ = ptemp();
    exit_ = newLabel();
    // Parameters: registers, or memory when something refers to them.
    for (VarDecl* p : f->params) {
        Local& l = locals_[p];
        MIR_reg_t r = MIR_reg(ctx_, ("p_" + p->name).c_str(), func_->u.func);
        if (p->qt.isRef) {
            l.reference = true;
            l.reg = r;
        } else if (p->addressTaken) {
            int off = 0;
            MIR_reg_t slot = frameSlot(p->qt.type->size, p->qt.type->align, off);
            l.frame = off;
            store(p->qt.type, Place{false, slot, 0}, reg(r));
        } else {
            l.inReg = true;
            l.reg = r;
        }
    }
    // A call spends the budget as a loop's turn does: a tree of calls with no
    // loop in it can still do exponential work.
    budgetCheck(f->loc.line);
    statement(f->body);
    // Falling off the end (void), or the abort exit: return zero.
    place(exit_);
    if (rt && !rt->isVoid())
        emit(MIR_new_ret_insn(ctx_, 1, zero(kindOf(rt))));
    else
        emit(MIR_new_ret_insn(ctx_, 0));
    // The frame, now that its size is known, allocated first thing.
    MIR_prepend_insn(ctx_, func_,
                     MIR_new_insn(ctx_, MIR_ALLOCA, reg(frameReg_),
                                  imm(std::max(16, (frameSize_ + 15) / 16 * 16))));
    MIR_finish_func(ctx_);
    frames_[f] = frameSize_;
}

// The frames of the deepest chain of calls from f (recursion is refused,
// so the calls form no cycle).
int Codegen::stackDepth(const FunctionDecl* f, std::map<const FunctionDecl*, int>& known) const {
    if (auto it = known.find(f); it != known.end()) return it->second;
    int deepest = 0;
    if (auto it = callees_.find(f); it != callees_.end())
        for (const FunctionDecl* g : it->second) deepest = std::max(deepest, stackDepth(g, known));
    const auto frame = frames_.find(f);
    return known[f] = deepest + (frame == frames_.end() ? 0 : frame->second);
}

std::shared_ptr<const Program> Codegen::run() {
    // Keep ownership outside the setjmp frame. Clear both MIR callbacks' state
    // on every return, including an error during import resolution.
    auto program = std::shared_ptr<Program>(new Program());
    program_ = program->d_.get();
    const bool ok = generateProgram();
    tImports = nullptr;
    tMirJump = nullptr;
    program_ = nullptr;
    if (!ok) return nullptr;
    return program;
}

bool Codegen::generateProgram() {
    PluginModel& model = an_.plugin;
    ProgramData& d = *program_;
    d.info = model.info;
    d.moduleInfo = model.moduleInfo;
    d.ports = model.ports;
    d.typeName = model.decl ? model.decl->name : std::string();
    d.kind = model.kind;
    d.params = model.params;
    d.factoryPatches = model.factoryPatches;
    d.files = model.files;
    d.sources = model.sources;
    d.shared = model.shared;
    d.size = model.size;
    d.align = model.align;
    d.objects = model.objects;
    if (!model.audioSkipped.empty()) {
        // Fields and object slots are both in layout order. Skip whole
        // fields, keeping one range of bytes and objects between skips.
        std::span<const ObjectSlot> rest(d.objects);
        int at = 0;
        auto through = [&](int end) {
            size_t count = 0;
            while (count < rest.size() && rest[count].offset < end) ++count;
            if (at < end) d.audioCopy.push_back({at, end, rest.first(count)});
            rest = rest.subspan(count);
        };
        for (const FieldDecl* field : model.audioSkipped) {
            through(field->offset);
            at = field->offset + field->qt.type->size;
            while (!rest.empty() && rest.front().offset < at) rest = rest.subspan(1);
        }
        through(d.size);
        d.audioStateMembers = model.audioStateMembers;
    }
    d.initial = model.initial;
    d.paramSlots = model.paramSlots;
    d.memberSpares = model.memberSpares;
    d.sourceSlots = model.sourceSlots;
    d.interpreted = options_.interpret;

    // MIR 1.0 rewrites a shared instruction table in MIR_gen_init on x86-64
    // and reads it throughout generation. Different contexts can collide.
    // Cover the MIR phase, including eager linking. Take the lock outside
    // the jump target so an error returns through its destructor. Compiled
    // hooks never enter this code.
    static std::mutex mirBackend;
    const std::lock_guard lock(mirBackend);
    std::jmp_buf jump;
    tMirJump = &jump;
    ctx_ = MIR_init();
    d.mir = ctx_;
    if (setjmp(jump)) {
        // MIR stopped half way through changing its context: leave it, since
        // finishing it could fail again with nowhere to report it.
        d.mir = nullptr;
        d.generator = false;
        diags_.error(Loc{}, "script.internal",
                     std::string("internal error in code generation: ") + tMirError,
                     "please report it, with the script");
        return false;
    }
    MIR_set_error_func(ctx_, mirError);
    module_ = MIR_new_module(ctx_, "script");
    // Every function gets a name and a forward declaration, so calls in
    // either direction resolve.
    int n = 0;
    for (FunctionDecl* f : an_.functions) {
        functionNames_[f] = "f" + std::to_string(n++) + "_" + f->name;
        forwards_[f] = MIR_new_forward(ctx_, functionNames_[f].c_str());
        std::vector<Abi> abi;
        const Type* rt = f->resultType.type;
        abi.push_back(f->resultType.isRef   ? Abi::Ptr
                      : !rt || rt->isVoid() ? Abi::Void
                      : kindOf(rt) == VK::D ? Abi::F64
                      : kindOf(rt) == VK::F ? Abi::F32
                                            : Abi::I64);
        abi.push_back(Abi::Ptr);
        if (f->owner) abi.push_back(Abi::Ptr);
        for (VarDecl* p : f->params)
            abi.push_back(p->qt.isRef                   ? Abi::Ptr
                          : kindOf(p->qt.type) == VK::D ? Abi::F64
                          : kindOf(p->qt.type) == VK::F ? Abi::F32
                                                        : Abi::I64);
        functionProtos_[f] = proto(abi);
    }
    for (FunctionDecl* f : an_.functions) function(f);
    std::map<const FunctionDecl*, int> depths;
    for (FunctionDecl* f : an_.functions)
        if (stackDepth(f, depths) > kMaxStackBytes) {
            diags_.error(f->loc, "script.stack",
                         f->name + "() and the functions it calls need more than " +
                             std::to_string(kMaxStackBytes >> 10) +
                             " KiB of local storage together",
                         "move large arrays or structs to plugin members, or call fewer "
                         "functions with large locals from one another");
            break;
        }
    MIR_finish_module(ctx_);
    if (diags_.hasErrors()) return false;
    if (options_.listing) {
#ifdef _WIN32
        // ISO C tmpfile is binary on Windows; this optional listing is made
        // during compilation, never on the audio thread.
        FILE* f = std::tmpfile();
        if (f) {
            MIR_output_module(ctx_, f, module_);
            std::rewind(f);
            char block[4096];
            while (const size_t count = std::fread(block, 1, sizeof(block), f))
                d.listing.append(block, count);
            std::fclose(f);
        }
#else
        char* text = nullptr;
        size_t size = 0;
        FILE* f = open_memstream(&text, &size);
        if (f) {
            MIR_output_module(ctx_, f, module_);
            std::fclose(f);
            d.listing.assign(text, size);
            std::free(text);
        }
#endif
    }
    MIR_load_module(ctx_, module_);
    tImports = &imports_;
    if (options_.interpret) {
        MIR_link(ctx_, MIR_set_interp_interface, resolveImport);
    } else {
        MIR_gen_init(ctx_);
        d.generator = true;
        MIR_gen_set_optimize_level(ctx_,
                                   static_cast<unsigned>(std::clamp(options_.optimize, 0, 3)));
        MIR_link(ctx_, MIR_set_gen_interface, resolveImport);
    }
    auto hook = [&](FunctionDecl* f) -> void* {
        auto it = f ? items_.find(f) : items_.end();
        return it == items_.end() ? nullptr : it->second->addr;
    };
    d.prepare = reinterpret_cast<Program::Hook>(hook(model.prepare));
    d.update = reinterpret_cast<Program::Hook>(hook(model.update));
    if (model.kind == PluginKind::Module)
        d.moduleProcess = reinterpret_cast<D::ModuleCode::ProcessHook>(hook(model.process));
    else
        d.process = reinterpret_cast<Program::ProcessHook>(hook(model.process));
    d.startVoice = reinterpret_cast<Program::VoiceHook>(hook(model.startVoice));
    d.startVoiceRetrigger = reinterpret_cast<Program::StartHook>(hook(model.startVoiceRetrigger));
    d.releaseVoice = reinterpret_cast<Program::VoiceHook>(hook(model.releaseVoice));
    d.stopVoice = reinterpret_cast<Program::VoiceHook>(hook(model.stopVoice));
    d.editor = reinterpret_cast<Program::UiHook>(hook(model.editor));
    d.draw = reinterpret_cast<Program::UiHook>(hook(model.draw));
    d.pointer = reinterpret_cast<Program::UiHook>(hook(model.pointer));
    return true;
}

std::shared_ptr<const Program> generate(Unit& unit, Analysis& analysis,
                                        const CompileOptions& options, Diagnostics& diags) {
    (void)unit;  // the tree lives there; the analysis points into it
    return Codegen(analysis, options, diags).run();
}

}  // namespace supple::scriptc
