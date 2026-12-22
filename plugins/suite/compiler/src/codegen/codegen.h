// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The code generator: one Codegen per compilation, its parts by what they emit.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "program.h"
#include "sema.h"
#include "supple/script.h"
#include "supple/script_runtime.h"

extern "C" {
#include "mir.h"
}

namespace supple::scriptc {

// How a value is held in a register.
enum class VK { I, F, D };
class Codegen {
  public:
    Codegen(Analysis& an, const CompileOptions& options, Diagnostics& diags)
        : an_(an), options_(options), diags_(diags), b_(Builtins::get()) {}

    std::shared_ptr<const Program> run();

  private:
    bool generateProgram(script::detail::Hooks& hooks);

    // --- types ---------------------------------------------------------------------
    static VK kindOf(const Type* t) {
        if (t->kind == TypeKind::Float) return VK::F;
        if (t->kind == TypeKind::Double) return VK::D;
        return VK::I;
    }
    static MIR_type_t regType(VK k) {
        return k == VK::F ? MIR_T_F : k == VK::D ? MIR_T_D : MIR_T_I64;
    }
    static MIR_type_t memType(const Type* t) {
        switch (t->kind) {
            case TypeKind::Bool:
                return MIR_T_U8;
            case TypeKind::Int:
            case TypeKind::Enum:
                return MIR_T_I32;
            case TypeKind::Float:
                return MIR_T_F;
            case TypeKind::Double:
                return MIR_T_D;
            default:
                return MIR_T_P;
        }
    }
    static MIR_type_t abiType(Abi a) {
        switch (a) {
            case Abi::I32:
                return MIR_T_I32;
            case Abi::F32:
                return MIR_T_F;
            case Abi::F64:
                return MIR_T_D;
            case Abi::I64:
                return MIR_T_I64;
            default:
                return MIR_T_P;
        }
    }

    // --- emitting --------------------------------------------------------------------
    MIR_reg_t temp(VK k) {
        char name[24];
        std::snprintf(name, sizeof(name), "t%d", ++temps_);
        return MIR_new_func_reg(ctx_, func_->u.func, regType(k), name);
    }
    MIR_reg_t ptemp() { return temp(VK::I); }
    void emit(MIR_insn_t insn) { MIR_append_insn(ctx_, func_, insn); }
    void emit(MIR_insn_code_t code, MIR_op_t a) { emit(MIR_new_insn(ctx_, code, a)); }
    void emit(MIR_insn_code_t code, MIR_op_t a, MIR_op_t b) {
        emit(MIR_new_insn(ctx_, code, a, b));
    }
    void emit(MIR_insn_code_t code, MIR_op_t a, MIR_op_t b, MIR_op_t c) {
        emit(MIR_new_insn(ctx_, code, a, b, c));
    }
    MIR_op_t reg(MIR_reg_t r) { return MIR_new_reg_op(ctx_, r); }
    MIR_op_t imm(std::int64_t v) { return MIR_new_int_op(ctx_, v); }
    MIR_op_t mem(MIR_type_t t, MIR_reg_t base, std::int64_t disp) {
        return MIR_new_mem_op(ctx_, t, disp, base, 0, 1);
    }
    MIR_op_t label(MIR_label_t l) { return MIR_new_label_op(ctx_, l); }
    MIR_label_t newLabel() { return MIR_new_label(ctx_); }
    void place(MIR_label_t l) { emit(l); }

    MIR_op_t zero(VK k) {
        return k == VK::F   ? MIR_new_float_op(ctx_, 0.0f)
               : k == VK::D ? MIR_new_double_op(ctx_, 0.0)
                            : imm(0);
    }
    MIR_op_t constant(const Expr* e) {
        const Type* t = e->type();
        if (t->kind == TypeKind::Double) return MIR_new_double_op(ctx_, e->constValue);
        if (t->kind == TypeKind::Float)
            return MIR_new_float_op(ctx_, static_cast<float>(e->constValue));
        return imm(t->kind == TypeKind::Bool ? (e->constInt != 0) : e->constInt);
    }
    // A value copied into a fresh register (an operand may be an immediate).
    MIR_reg_t toReg(MIR_op_t op, VK k) {
        if (op.mode == MIR_OP_REG) return op.u.reg;
        MIR_reg_t r = temp(k);
        emit(k == VK::F ? MIR_FMOV : k == VK::D ? MIR_DMOV : MIR_MOV, reg(r), op);
        return r;
    }
    void move(VK k, MIR_op_t dst, MIR_op_t src) {
        emit(k == VK::F ? MIR_FMOV : k == VK::D ? MIR_DMOV : MIR_MOV, dst, src);
    }
    // Wraps a 64-bit result to int's 32 bits, sign-extended (the invariant
    // every int register keeps).
    void wrap32(MIR_reg_t r) { emit(MIR_EXT32, reg(r), reg(r)); }

    // --- imports and prototypes -------------------------------------------------------
    MIR_item_t proto(const std::vector<Abi>& abi) {
        std::string key = "p";
        for (Abi a : abi) key += static_cast<char>('0' + static_cast<int>(a));
        auto it = protos_.find(key);
        if (it != protos_.end()) return it->second;
        std::vector<MIR_var_t> vars;
        names_.push_back(std::make_unique<std::vector<std::string>>());
        auto& owned = *names_.back();
        for (size_t i = 1; i < abi.size(); ++i) owned.push_back("a" + std::to_string(i));
        for (size_t i = 1; i < abi.size(); ++i)
            vars.push_back(MIR_var_t{abiType(abi[i]), owned[i - 1].c_str(), 0});
        MIR_type_t res = abiType(abi[0]);
        MIR_item_t p = MIR_new_proto_arr(ctx_, key.c_str(), abi[0] == Abi::Void ? 0 : 1, &res,
                                         vars.size(), vars.data());
        protos_[key] = p;
        return p;
    }
    MIR_item_t import(void* address) {
        auto it = importItems_.find(address);
        if (it != importItems_.end()) return it->second;
        const std::string name = "imp" + std::to_string(importItems_.size());
        imports_[name] = address;
        MIR_item_t item = MIR_new_import(ctx_, name.c_str());
        importItems_[address] = item;
        return item;
    }
    // Calls a C function: `abi` is its result then its parameters.
    void callC(void* fn, const std::vector<Abi>& abi, std::vector<MIR_op_t> args,
               MIR_reg_t result = 0) {
        std::vector<MIR_op_t> ops{MIR_new_ref_op(ctx_, proto(abi)),
                                  MIR_new_ref_op(ctx_, import(fn))};
        if (abi[0] != Abi::Void) ops.push_back(reg(result));
        ops.insert(ops.end(), args.begin(), args.end());
        emit(MIR_new_insn_arr(ctx_, MIR_CALL, ops.size(), ops.data()));
    }

    // Where a Buffer of `element` keeps what the generated code reads.
    struct BufferLayout {
        int items = 0, size = 0, spare = 0;
    };
    static BufferLayout bufferLayout(const Type* element) {
        using L = script::detail::Layout;
        switch (element->kind) {
            case TypeKind::Double:
                return {L::bufferItems<double>(), L::bufferSize<double>(),
                        L::bufferSpare<double>()};
            case TypeKind::Float:
                return {L::bufferItems<float>(), L::bufferSize<float>(), L::bufferSpare<float>()};
            default:
                return {L::bufferItems<int>(), L::bufferSize<int>(), L::bufferSpare<int>()};
        }
    }

    // --- places ------------------------------------------------------------------------
    struct Place {
        bool inReg = false;
        MIR_reg_t reg = 0;  // inReg: the value; otherwise the base address
        std::int64_t disp = 0;
    };
    struct Local {
        bool inReg = false;      // a scalar in a register
        MIR_reg_t reg = 0;       // the register, or the reference's address
        bool reference = false;  // reg holds an address
        int frame = -1;          // offset in the frame (memory locals)
    };

    MIR_op_t load(const Type* t, const Place& p) {
        if (p.inReg) return reg(p.reg);
        const VK k = kindOf(t);
        MIR_reg_t r = temp(k);
        move(k, reg(r), mem(memType(t), p.reg, p.disp));
        return reg(r);
    }
    void store(const Type* t, const Place& p, MIR_op_t v) {
        const VK k = kindOf(t);
        if (p.inReg) {
            move(k, reg(p.reg), v);
            return;
        }
        if (t->kind == TypeKind::Bool) {
            // A bool's byte holds 0 or 1.
            emit(MIR_MOV, mem(MIR_T_U8, p.reg, p.disp), v);
            return;
        }
        move(k, mem(memType(t), p.reg, p.disp), v);
    }
    MIR_reg_t addressOf(const Place& p) {
        MIR_reg_t r = ptemp();
        if (p.disp == 0)
            emit(MIR_MOV, reg(r), reg(p.reg));
        else
            emit(MIR_ADD, reg(r), reg(p.reg), imm(p.disp));
        return r;
    }
    void copyBytes(MIR_reg_t dst, MIR_reg_t src, int size);

    // --- generation (below) ---
    Place placeOf(Expr* e);
    Place assign(AssignExpr* e);
    Place increment(UnaryExpr* e, MIR_op_t& result);
    MIR_reg_t aggregate(Expr* e);
    MIR_op_t value(Expr* e);
    MIR_op_t convertValue(MIR_op_t v, const Type* from, const Type* to);
    // A value that no later expression changes: a local's register is copied.
    MIR_op_t settled(Expr* e);
    MIR_op_t call(CallExpr* c);
    MIR_op_t callFunction(CallExpr* c);
    MIR_op_t callRuntime(CallExpr* c);
    MIR_op_t callMethod(CallExpr* c);
    MIR_op_t callContainer(CallExpr* c);
    MIR_op_t callThunk(void* thunk, const std::vector<Abi>& abi, const std::vector<MIR_op_t>& args,
                       const Type* result);
    void fill(CallExpr* c);
    MIR_op_t intrinsic(CallExpr* c, Intrinsic which);
    MIR_op_t arithmetic(Op op, const Type* t, MIR_op_t a, MIR_op_t b);
    Place checkedElement(MIR_reg_t base, MIR_reg_t index, int count, MIR_reg_t countReg,
                         int elementSize, MIR_reg_t spare, const Type* elementType, int line,
                         bool clearSpare, bool members = false);
    void channelOf(Expr* blockOrChannel, MIR_reg_t& data, MIR_reg_t& frames, MIR_reg_t& spare);
    Place channelElement(Expr* indexExpr, bool clearSpare);
    void initialize(MIR_reg_t address, const Type* t, Expr* init, int line);
    // An Array's or a Buffer's elements, from the container's address.
    struct Items {
        MIR_reg_t first = 0, count = 0;
    };
    Items itemsOf(const Type* container, MIR_reg_t object);
    void statement(Stmt* s);
    void declare(VarDecl* v);
    void rangeFor(RangeForStmt* r);
    void loopVariable(VarDecl* v, const Type* element, MIR_reg_t at);
    void switchOn(SwitchStmt* sw);
    // A loop's body: break leaves for `done`, continue for `next`.
    void loopBody(Stmt* body, MIR_label_t done, MIR_label_t next);
    void discard(Expr* e);
    void budgetCheck(int line);
    void abortCheck();
    void function(FunctionDecl* f);
    MIR_reg_t frameSlot(int size, int align, int& offset);
    const unsigned char* prototype(const Type* t);

    Analysis& an_;
    const CompileOptions& options_;
    Diagnostics& diags_;
    const Builtins& b_;
    ProgramData* program_ = nullptr;

    MIR_context_t ctx_ = nullptr;
    MIR_module_t module_ = nullptr;
    std::map<const FunctionDecl*, MIR_item_t> forwards_;
    std::map<const FunctionDecl*, MIR_item_t> items_;
    std::map<const FunctionDecl*, std::string> functionNames_;
    std::map<std::string, MIR_item_t> protos_;
    std::map<const FunctionDecl*, MIR_item_t> functionProtos_;
    std::map<void*, MIR_item_t> importItems_;
    std::map<std::string, void*> imports_;
    std::vector<std::unique_ptr<std::vector<std::string>>> names_;
    std::map<const Type*, const unsigned char*> prototypes_;
    // Each function's frame and the script functions it calls, for the
    // stack a chain of calls needs (stackDepth()).
    std::map<const FunctionDecl*, int> frames_;
    std::map<const FunctionDecl*, std::set<const FunctionDecl*>> callees_;
    int stackDepth(const FunctionDecl* f, std::map<const FunctionDecl*, int>& known) const;

    // Per function.
    FunctionDecl* fn_ = nullptr;
    MIR_item_t func_ = nullptr;
    MIR_reg_t ctxReg_ = 0, selfReg_ = 0, frameReg_ = 0;
    int frameSize_ = 0;
    int temps_ = 0;
    std::map<const VarDecl*, Local> locals_;
    MIR_label_t exit_ = nullptr;
    std::vector<MIR_label_t> breaks_, continues_;  // where each goes, innermost last
};

}  // namespace supple::scriptc
