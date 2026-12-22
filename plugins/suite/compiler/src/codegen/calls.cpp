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
            MIR_reg_t a = toReg(args(0), k);
            if (c->args[0]->lvalue) {
                MIR_reg_t copy = temp(k);
                move(k, reg(copy), reg(a));
                a = copy;
            }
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
            MIR_reg_t x = toReg(args(0), k);
            if (c->args[0]->lvalue) {
                MIR_reg_t copy = temp(k);
                move(k, reg(copy), reg(x));
                x = copy;
            }
            MIR_reg_t lo = toReg(args(1), k);
            if (c->args[1]->lvalue) {
                MIR_reg_t copy = temp(k);
                move(k, reg(copy), reg(lo));
                lo = copy;
            }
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
            MIR_reg_t a = toReg(args(0), VK::D);
            if (c->args[0]->lvalue) {
                MIR_reg_t copy = temp(VK::D);
                move(VK::D, reg(copy), reg(a));
                a = copy;
            }
            MIR_reg_t bb = toReg(args(1), VK::D);
            if (c->args[1]->lvalue) {
                MIR_reg_t copy = temp(VK::D);
                move(VK::D, reg(copy), reg(bb));
                bb = copy;
            }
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
    const Type* t = c->type();
    // A script function or member function.
    if (c->function) {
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
        if (f->owner) {
            ops.push_back(reg(c->object ? aggregate(c->object) : selfReg_));
        }
        for (size_t i = 0; i < f->params.size(); ++i) {
            VarDecl* p = f->params[i];
            Expr* argument = i < c->args.size() ? c->args[i] : p->init;
            if (p->qt.isRef) {
                if (argument->lvalue && argument->type() == p->qt.type) {
                    ops.push_back(reg(addressOf(placeOf(argument))));
                } else {
                    // A const reference to a temporary number.
                    int off = 0;
                    MIR_reg_t slot = frameSlot(p->qt.type->size, p->qt.type->align, off);
                    store(p->qt.type, Place{false, slot, 0}, value(argument));
                    ops.push_back(reg(slot));
                }
            } else {
                MIR_op_t v = value(argument);
                // Fix the value now: a later argument must not change it.
                ops.push_back(reg(toReg(v, kindOf(p->qt.type))));
                if (argument->lvalue && v.mode == MIR_OP_REG) {
                    MIR_reg_t copy = temp(kindOf(p->qt.type));
                    move(kindOf(p->qt.type), reg(copy), v);
                    ops.back() = reg(copy);
                }
            }
        }
        emit(MIR_new_insn_arr(ctx_, MIR_CALL, ops.size(), ops.data()));
        abortCheck();
        return result ? reg(result) : imm(0);
    }
    if (c->builtin) {
        const BuiltinFunction* bf = c->builtin;
        if (bf->intrinsic != Intrinsic::None) return intrinsic(c, bf->intrinsic);
        std::vector<MIR_op_t> args;
        for (size_t i = 0; i < c->args.size(); ++i) {
            MIR_op_t v = value(c->args[i]);
            if (c->args[i]->lvalue && v.mode == MIR_OP_REG) {
                MIR_reg_t copy = temp(kindOf(c->args[i]->type()));
                move(kindOf(c->args[i]->type()), reg(copy), v);
                v = reg(copy);
            }
            args.push_back(v);
        }
        MIR_reg_t result = 0;
        if (bf->abi[0] != Abi::Void) result = temp(kindOf(t));
        callC(bf->thunk, bf->abi, args, result);
        if (bf->abi[0] == Abi::I32 && t->kind == TypeKind::Bool)
            emit(MIR_NE, reg(result), reg(result), imm(0));
        return result ? reg(result) : imm(0);
    }
    if (c->builtinMethod) {
        const BuiltinMethod* bm = c->builtinMethod;
        if (bm->intrinsic != Intrinsic::None) return intrinsic(c, bm->intrinsic);
        if (bm->owner == b_.channel() || bm->owner == b_.inputChannel()) {
            // size()
            MIR_reg_t data = 0, frames = 0, spare = 0;
            channelOf(c->object, data, frames, spare);
            return reg(frames);
        }
        MIR_reg_t self = c->object ? aggregate(c->object) : selfReg_;
        std::vector<MIR_op_t> args{reg(self)};
        for (size_t i = 0; i < c->args.size(); ++i) {
            // An object by reference (the Editor's Param and file
            // arguments): its address.
            if (i < bm->params.size() && bm->params[i].isRef) {
                args.push_back(reg(aggregate(c->args[i])));
                continue;
            }
            MIR_op_t v = value(c->args[i]);
            if (c->args[i]->lvalue && v.mode == MIR_OP_REG) {
                MIR_reg_t copy = temp(kindOf(c->args[i]->type()));
                move(kindOf(c->args[i]->type()), reg(copy), v);
                v = reg(copy);
            }
            args.push_back(v);
        }
        if (bm->owner == b_.param() && bm->name == "gain") {
            int off = 0;
            MIR_reg_t out = frameSlot(8, 8, off);
            callC(reinterpret_cast<void*>(&supple_script_param_gain),
                  {Abi::Void, Abi::Ptr, Abi::Ptr}, {reg(self), reg(out)});
            MIR_reg_t r = temp(VK::D);
            emit(MIR_DMOV, reg(r), mem(MIR_T_D, out, 0));
            return reg(r);
        }
        MIR_reg_t result = 0;
        if (bm->abi[0] != Abi::Void) result = temp(kindOf(t));
        callC(bm->thunk, bm->abi, args, result);
        if (bm->abi[0] == Abi::I32 && t->kind == TypeKind::Bool)
            emit(MIR_NE, reg(result), reg(result), imm(0));
        return result ? reg(result) : imm(0);
    }
    // Array and Buffer members.
    if (c->callee->kind == ExprKind::Member) {
        const std::string& m = static_cast<MemberExpr*>(c->callee)->member;
        const Type* ot = c->object->type();
        if (m == "size") {
            MIR_reg_t object = aggregate(c->object);
            if (ot->kind == TypeKind::Array) return imm(ot->count);
            MIR_reg_t r = temp(VK::I);
            const int sizeOff =
                ot->element->kind == TypeKind::Double  ? D::Layout::bufferSize<double>()
                : ot->element->kind == TypeKind::Float ? D::Layout::bufferSize<float>()
                                                       : D::Layout::bufferSize<int>();
            emit(MIR_MOV, reg(r), mem(MIR_T_I32, object, sizeOff));
            return reg(r);
        }
        if (m == "resize") {
            MIR_op_t n = value(c->args[0]);
            MIR_reg_t object = aggregate(c->object);
            void* fn = ot->element->kind == TypeKind::Double
                           ? reinterpret_cast<void*>(&supple_script_resize_d)
                       : ot->element->kind == TypeKind::Float
                           ? reinterpret_cast<void*>(&supple_script_resize_f)
                           : reinterpret_cast<void*>(&supple_script_resize_i);
            callC(fn, {Abi::Void, Abi::Ptr, Abi::I32}, {reg(object), n});
            return imm(0);
        }
        if (m == "fill") {
            const Type* el = ot->element;
            MIR_reg_t object = aggregate(c->object);
            MIR_reg_t base = ptemp(), count = ptemp();
            if (ot->kind == TypeKind::Array) {
                emit(MIR_MOV, reg(base), reg(object));
                emit(MIR_MOV, reg(count), imm(ot->count));
            } else {
                const int itemsOff = el->kind == TypeKind::Double ? D::Layout::bufferItems<double>()
                                     : el->kind == TypeKind::Float ? D::Layout::bufferItems<float>()
                                                                   : D::Layout::bufferItems<int>();
                const int sizeOff = el->kind == TypeKind::Double  ? D::Layout::bufferSize<double>()
                                    : el->kind == TypeKind::Float ? D::Layout::bufferSize<float>()
                                                                  : D::Layout::bufferSize<int>();
                emit(MIR_MOV, reg(base), mem(MIR_T_P, object, itemsOff));
                emit(MIR_MOV, reg(count), mem(MIR_T_I32, object, sizeOff));
            }
            MIR_op_t v = el->isScalar() ? value(c->args[0]) : imm(0);
            MIR_reg_t src = el->isScalar() ? 0 : aggregate(c->args[0]);
            MIR_reg_t i = ptemp(), at = ptemp();
            MIR_label_t top = newLabel(), done = newLabel();
            emit(MIR_MOV, reg(i), imm(0));
            place(top);
            emit(MIR_BGE, label(done), reg(i), reg(count));
            emit(MIR_MUL, reg(at), reg(i), imm(el->size));
            emit(MIR_ADD, reg(at), reg(at), reg(base));
            if (el->isScalar())
                store(el, Place{false, at, 0}, v);
            else
                copyBytes(at, src, el->size);
            emit(MIR_ADD, reg(i), reg(i), imm(1));
            emit(MIR_JMP, label(top));
            place(done);
            return imm(0);
        }
    }
    diags_.error(c->loc, "script.internal", "internal error: a call without code",
                 "please report it");
    return imm(0);
}

}  // namespace supple::scriptc
