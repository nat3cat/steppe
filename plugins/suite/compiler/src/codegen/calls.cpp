// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Calls: to the script's own functions, the runtime's, and the operations the
// generator writes out in place.
#include "codegen/codegen.h"

namespace supple::scriptc {

namespace S = supple::script;
namespace D = supple::script::detail;

namespace {

extern "C" double supple_script_param_at(const S::Param* p, int i, int c) { return p->at(i, c); }
extern "C" int supple_script_round(double x) { return S::roundToInt(x); }
extern "C" void supple_script_resize_d(void* b, int n) {
    static_cast<S::Buffer<double>*>(b)->resize(n);
}
extern "C" void supple_script_resize_f(void* b, int n) {
    static_cast<S::Buffer<float>*>(b)->resize(n);
}
extern "C" void supple_script_resize_i(void* b, int n) {
    static_cast<S::Buffer<int>*>(b)->resize(n);
}
extern "C" void supple_script_param_gain(const void* p, double* out) {
    *out = static_cast<const S::Param*>(p)->gain();
}

}  // namespace

MIR_op_t Codegen::intrinsic(CallExpr* c, Intrinsic which) {
    const Type* t = c->type();
    auto args = [&](size_t i) { return value(c->args[i]); };
    switch (which) {
        case Intrinsic::Abs: {
            const VK k = kindOf(t);
            MIR_reg_t x = toReg(args(0), k);
            MIR_reg_t r = temp(k);
            MIR_label_t done = newLabel();
            move(k, reg(r), reg(x));
            MIR_op_t z = zero(k);
            MIR_reg_t lt = temp(VK::I);
            emit(k == VK::D ? MIR_DLT : k == VK::F ? MIR_FLT : MIR_LT, reg(lt), reg(x), z);
            emit(MIR_BF, label(done), reg(lt));
            if (k == VK::D)
                emit(MIR_DNEG, reg(r), reg(x));
            else
                emit(MIR_NEG, reg(r), reg(x)), wrap32(r);
            place(done);
            return reg(r);
        }
        case Intrinsic::Min:
        case Intrinsic::Max: {
            const VK k = kindOf(t);
            const MIR_reg_t a = toReg(settled(c->args[0]), k);
            MIR_reg_t bb = toReg(args(1), k);
            MIR_reg_t r = temp(k);
            MIR_label_t done = newLabel();
            // min: b < a ? b : a;  max: a < b ? b : a.
            MIR_reg_t cond = temp(VK::I);
            if (which == Intrinsic::Min)
                emit(k == VK::D ? MIR_DLT : MIR_LT, reg(cond), reg(bb), reg(a));
            else
                emit(k == VK::D ? MIR_DLT : MIR_LT, reg(cond), reg(a), reg(bb));
            move(k, reg(r), reg(bb));
            emit(MIR_BT, label(done), reg(cond));
            move(k, reg(r), reg(a));
            place(done);
            return reg(r);
        }
        case Intrinsic::Clamp: {
            const VK k = kindOf(t);
            const auto lt = k == VK::D ? MIR_DLT : MIR_LT;
            const MIR_reg_t x = toReg(settled(c->args[0]), k);
            const MIR_reg_t lo = toReg(settled(c->args[1]), k);
            MIR_reg_t hi = toReg(args(2), k);
            MIR_reg_t r = temp(k), cond = temp(VK::I);
            MIR_label_t done = newLabel(), notLow = newLabel();
            // x < lo ? lo : (hi < x ? hi : x)
            emit(lt, reg(cond), reg(x), reg(lo));
            move(k, reg(r), reg(lo));
            emit(MIR_BT, label(done), reg(cond));
            place(notLow);
            emit(lt, reg(cond), reg(hi), reg(x));
            move(k, reg(r), reg(hi));
            emit(MIR_BT, label(done), reg(cond));
            move(k, reg(r), reg(x));
            place(done);
            return reg(r);
        }
        case Intrinsic::Lerp: {
            // a + (b - a) * t
            const MIR_reg_t a = toReg(settled(c->args[0]), VK::D);
            const MIR_reg_t bb = toReg(settled(c->args[1]), VK::D);
            MIR_op_t tt = args(2);
            MIR_reg_t d = temp(VK::D), m = temp(VK::D), r = temp(VK::D);
            emit(MIR_DSUB, reg(d), reg(bb), reg(a));
            emit(MIR_DMUL, reg(m), reg(d), tt);
            emit(MIR_DADD, reg(r), reg(a), reg(m));
            return reg(r);
        }
        case Intrinsic::Sign: {
            // x > 0 ? 1 : (x < 0 ? -1 : 0)
            MIR_reg_t x = toReg(args(0), VK::D);
            MIR_reg_t r = temp(VK::D), cond = temp(VK::I);
            MIR_label_t done = newLabel();
            emit(MIR_DGT, reg(cond), reg(x), MIR_new_double_op(ctx_, 0.0));
            emit(MIR_DMOV, reg(r), MIR_new_double_op(ctx_, 1.0));
            emit(MIR_BT, label(done), reg(cond));
            emit(MIR_DLT, reg(cond), reg(x), MIR_new_double_op(ctx_, 0.0));
            emit(MIR_DMOV, reg(r), MIR_new_double_op(ctx_, -1.0));
            emit(MIR_BT, label(done), reg(cond));
            emit(MIR_DMOV, reg(r), MIR_new_double_op(ctx_, 0.0));
            place(done);
            return reg(r);
        }
        case Intrinsic::IsFinite: {
            // x - x == 0.0
            MIR_reg_t x = toReg(args(0), VK::D);
            MIR_reg_t d = temp(VK::D), r = temp(VK::I);
            emit(MIR_DSUB, reg(d), reg(x), reg(x));
            emit(MIR_DEQ, reg(r), reg(d), MIR_new_double_op(ctx_, 0.0));
            return reg(r);
        }
        default:
            break;
    }
    // Methods whose object is c->object (or this).
    auto objectAddress = [&]() -> MIR_reg_t {
        if (c->object) return aggregate(c->object);
        return selfReg_;
    };
    switch (which) {
        case Intrinsic::ParamValue: {
            MIR_reg_t p = objectAddress();
            MIR_reg_t r = temp(VK::D);
            emit(MIR_DMOV, reg(r), mem(MIR_T_D, p, D::Layout::paramValue));
            return reg(r);
        }
        case Intrinsic::ParamAt: {
            MIR_reg_t p = objectAddress();
            MIR_op_t i = args(0);
            MIR_op_t channel = c->args.size() == 2 ? args(1) : imm(0);
            MIR_reg_t r = temp(VK::D);
            callC(reinterpret_cast<void*>(&supple_script_param_at),
                  {Abi::F64, Abi::Ptr, Abi::I32, Abi::I32}, {reg(p), i, channel}, r);
            return reg(r);
        }
        case Intrinsic::ParamIndex: {
            MIR_reg_t p = objectAddress();
            MIR_reg_t v = temp(VK::D), r = temp(VK::I);
            emit(MIR_DMOV, reg(v), mem(MIR_T_D, p, D::Layout::paramValue));
            callC(reinterpret_cast<void*>(&supple_script_round), {Abi::I32, Abi::F64}, {reg(v)}, r);
            return reg(r);
        }
        case Intrinsic::ParamOn: {
            MIR_reg_t p = objectAddress();
            MIR_reg_t v = temp(VK::D), r = temp(VK::I);
            emit(MIR_DMOV, reg(v), mem(MIR_T_D, p, D::Layout::paramValue));
            emit(MIR_DGT, reg(r), reg(v), MIR_new_double_op(ctx_, 0.5));
            return reg(r);
        }
        case Intrinsic::ParamChanged: {
            MIR_reg_t p = objectAddress();
            MIR_reg_t r = temp(VK::I);
            emit(MIR_MOV, reg(r), mem(MIR_T_U8, p, D::Layout::paramChanged));
            return reg(r);
        }
        case Intrinsic::ParamSet: {
            MIR_op_t v = args(0);
            MIR_reg_t p = objectAddress();
            emit(MIR_DMOV, mem(MIR_T_D, p, D::Layout::paramReported), v);
            return imm(0);
        }
        case Intrinsic::SharedGet:
            // Shared<T>: its T, at the start of the member.
            return load(t, Place{false, objectAddress(), 0});
        case Intrinsic::SharedSet: {
            const Type* vt = c->builtinMethod->owner->sharedValue;
            MIR_op_t v = args(0);
            store(vt, Place{false, objectAddress(), 0}, v);
            return imm(0);
        }
        case Intrinsic::SampleRate:
        case Intrinsic::MaxBlockSize:
        case Intrinsic::Channels:
        case Intrinsic::Offline: {
            MIR_reg_t instance = ptemp();
            emit(MIR_MOV, reg(instance), mem(MIR_T_P, selfReg_, D::Layout::pluginInstance));
            if (which == Intrinsic::SampleRate) {
                MIR_reg_t r = temp(VK::D);
                emit(MIR_DMOV, reg(r), mem(MIR_T_D, instance, offsetof(D::Instance, sampleRate)));
                return reg(r);
            }
            MIR_reg_t r = temp(VK::I);
            if (which == Intrinsic::MaxBlockSize)
                emit(MIR_MOV, reg(r),
                     mem(MIR_T_I32, instance, offsetof(D::Instance, maxBlockSize)));
            else if (which == Intrinsic::Channels)
                emit(MIR_MOV, reg(r), mem(MIR_T_I32, instance, offsetof(D::Instance, channels)));
            else
                emit(MIR_MOV, reg(r), mem(MIR_T_U8, instance, offsetof(D::Instance, offline)));
            return reg(r);
        }
        default:
            break;
    }
    diags_.error(c->loc, "script.internal", "internal error: an intrinsic without code",
                 "please report it");
    return imm(0);
}

MIR_op_t Codegen::call(CallExpr* c) {
    if (c->function) return callFunction(c);
    if (c->builtin) return callRuntime(c);
    if (c->builtinMethod) return callMethod(c);
    if (c->callee->kind == ExprKind::Member) return callContainer(c);
    diags_.error(c->loc, "script.internal", "internal error: a call without code",
                 "please report it");
    return imm(0);
}

// A script function or member function.
MIR_op_t Codegen::callFunction(CallExpr* c) {
    const Type* t = c->type();
    FunctionDecl* f = c->function;
    callees_[fn_].insert(f);
    std::vector<MIR_op_t> ops{MIR_new_ref_op(ctx_, functionProtos_[f]),
                              MIR_new_ref_op(ctx_, forwards_[f])};
    MIR_reg_t result = 0;
    if (t && !t->isVoid()) {
        result = temp(kindOf(t));
        ops.push_back(reg(result));
    }
    ops.push_back(reg(ctxReg_));
    if (f->owner) ops.push_back(reg(c->object ? aggregate(c->object) : selfReg_));
    for (std::size_t i = 0; i < f->params.size(); ++i) {
        const VarDecl* p = f->params[i];
        const Type* pt = p->qt.type;
        Expr* argument = i < c->args.size() ? c->args[i] : p->init;
        if (!p->qt.isRef) {
            ops.push_back(reg(toReg(settled(argument), kindOf(pt))));
        } else if (argument->lvalue && argument->type() == pt) {
            ops.push_back(reg(addressOf(placeOf(argument))));
        } else {
            // A const reference to a temporary number.
            int off = 0;
            const MIR_reg_t slot = frameSlot(pt->size, pt->align, off);
            store(pt, Place{false, slot, 0}, value(argument));
            ops.push_back(reg(slot));
        }
    }
    emit(MIR_new_insn_arr(ctx_, MIR_CALL, ops.size(), ops.data()));
    abortCheck();
    return result ? reg(result) : imm(0);
}

MIR_op_t Codegen::callThunk(void* thunk, const std::vector<Abi>& abi,
                            const std::vector<MIR_op_t>& args, const Type* result) {
    if (abi[0] == Abi::Void) {
        callC(thunk, abi, args);
        return imm(0);
    }
    const MIR_reg_t r = temp(kindOf(result));
    callC(thunk, abi, args, r);
    if (abi[0] == Abi::I32 && result->kind == TypeKind::Bool) emit(MIR_NE, reg(r), reg(r), imm(0));
    return reg(r);
}

// One of the runtime's free functions.
MIR_op_t Codegen::callRuntime(CallExpr* c) {
    const BuiltinFunction* f = c->builtin;
    if (f->intrinsic != Intrinsic::None) return intrinsic(c, f->intrinsic);
    std::vector<MIR_op_t> args;
    for (Expr* a : c->args) args.push_back(settled(a));
    return callThunk(f->thunk, f->abi, args, c->type());
}

// A method of a runtime object, or of the plugin.
MIR_op_t Codegen::callMethod(CallExpr* c) {
    const BuiltinMethod* m = c->builtinMethod;
    if (m->intrinsic != Intrinsic::None) return intrinsic(c, m->intrinsic);
    if (m->owner == b_.channel() || m->owner == b_.inputChannel()) {
        // size()
        MIR_reg_t data = 0, frames = 0, spare = 0;
        channelOf(c->object, data, frames, spare);
        return reg(frames);
    }
    std::vector<MIR_op_t> args{reg(c->object ? aggregate(c->object) : selfReg_)};
    for (std::size_t i = 0; i < c->args.size(); ++i) {
        // An object by reference (the Editor's Param and file arguments): its
        // address.
        const bool byAddress = i < m->params.size() && m->params[i].isRef;
        args.push_back(byAddress ? reg(aggregate(c->args[i])) : settled(c->args[i]));
    }
    if (m->owner == b_.param() && m->name == "gain") {
        int off = 0;
        const MIR_reg_t out = frameSlot(8, 8, off);
        callC(reinterpret_cast<void*>(&supple_script_param_gain), {Abi::Void, Abi::Ptr, Abi::Ptr},
              {args[0], reg(out)});
        const MIR_reg_t r = temp(VK::D);
        emit(MIR_DMOV, reg(r), mem(MIR_T_D, out, 0));
        return reg(r);
    }
    return callThunk(m->thunk, m->abi, args, c->type());
}

// size(), resize() and fill() of an Array or a Buffer.
MIR_op_t Codegen::callContainer(CallExpr* c) {
    const std::string& m = static_cast<MemberExpr*>(c->callee)->member;
    const Type* ot = c->object->type();
    if (m == "size") {
        const MIR_reg_t object = aggregate(c->object);
        if (ot->kind == TypeKind::Array) return imm(ot->count);
        const MIR_reg_t r = temp(VK::I);
        emit(MIR_MOV, reg(r), mem(MIR_T_I32, object, bufferLayout(ot->element).size));
        return reg(r);
    }
    if (m == "resize") {
        const MIR_op_t n = value(c->args[0]);
        const MIR_reg_t object = aggregate(c->object);
        const TypeKind k = ot->element->kind;
        void* resize = k == TypeKind::Double  ? reinterpret_cast<void*>(&supple_script_resize_d)
                       : k == TypeKind::Float ? reinterpret_cast<void*>(&supple_script_resize_f)
                                              : reinterpret_cast<void*>(&supple_script_resize_i);
        callC(resize, {Abi::Void, Abi::Ptr, Abi::I32}, {reg(object), n});
        return imm(0);
    }
    fill(c);
    return imm(0);
}

void Codegen::fill(CallExpr* c) {
    const Type* ot = c->object->type();
    const Type* el = ot->element;
    const Items items = itemsOf(ot, aggregate(c->object));
    const MIR_op_t v = el->isScalar() ? value(c->args[0]) : imm(0);
    const MIR_reg_t src = el->isScalar() ? 0 : aggregate(c->args[0]);
    const MIR_reg_t i = ptemp(), at = ptemp();
    const MIR_label_t top = newLabel(), done = newLabel();
    emit(MIR_MOV, reg(i), imm(0));
    place(top);
    emit(MIR_BGE, label(done), reg(i), reg(items.count));
    emit(MIR_MUL, reg(at), reg(i), imm(el->size));
    emit(MIR_ADD, reg(at), reg(at), reg(items.first));
    if (el->isScalar())
        store(el, Place{false, at, 0}, v);
    else
        copyBytes(at, src, el->size);
    emit(MIR_ADD, reg(i), reg(i), imm(1));
    emit(MIR_JMP, label(top));
    place(done);
}

}  // namespace supple::scriptc
