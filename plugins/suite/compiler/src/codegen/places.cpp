// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Where values live: variables, members, elements and channels; and what is
// written there.
#include <cstring>
#include <new>

#include "codegen/codegen.h"

namespace supple::scriptc {

namespace S = supple::script;
namespace D = supple::script::detail;

namespace {

extern "C" void supple_script_oob(int line) { D::outOfRange(line); }
extern "C" void supple_script_transport(const S::Module* p, S::Transport* out) {
    *out = p->transport();
}
extern "C" void supple_script_grid_transport(const S::Module* p, S::Transport* out) {
    *out = p->gridTransport();
}
extern "C" void supple_script_input(const S::Input* p, int c, S::InputChannel* out) {
    *out = (*p)[c];
}
extern "C" void supple_script_output(const S::Output* p, int c, S::Channel* out) { *out = (*p)[c]; }
extern "C" void supple_script_reset_param(S::Param* p, double* spare) { D::resetMember(*p, spare); }
extern "C" void supple_script_reset_input(S::Input* p, double* spare) { D::resetMember(*p, spare); }
extern "C" void supple_script_reset_output(S::Output* p, double* spare) {
    D::resetMember(*p, spare);
}
extern "C" void* supple_script_memcpy(void* d, const void* s, std::size_t n) {
    return std::memcpy(d, s, n);
}

bool triviallyCopyable(const Type* t) {
    if (t->isScalar()) return true;
    if (t->kind == TypeKind::Array) return !t->shared && triviallyCopyable(t->element);
    if (t->kind == TypeKind::Object) return t->builtin->triviallyCopyable;
    if (t->kind != TypeKind::Struct) return false;
    for (const FieldDecl* f : t->structDecl->fields)
        if (!f->isStatic && !triviallyCopyable(f->qt.type)) return false;
    return true;
}

}  // namespace

void Codegen::copyBytes(MIR_reg_t dst, MIR_reg_t src, int size) {
    static void* const memcpyFn = reinterpret_cast<void*>(&supple_script_memcpy);
    MIR_reg_t ignored = ptemp();
    callC(memcpyFn, {Abi::Ptr, Abi::Ptr, Abi::Ptr, Abi::Ptr}, {reg(dst), reg(src), imm(size)},
          ignored);
}

// An image of a value's starting state, for locals: zeros, the starting
// values of its members, its runtime objects constructed.
const unsigned char* Codegen::prototype(const Type* t) {
    auto it = prototypes_.find(t);
    if (it != prototypes_.end()) return it->second;
    auto image = std::make_unique<unsigned char[]>(static_cast<size_t>(std::max(1, t->size)));
    std::memset(image.get(), 0, static_cast<size_t>(std::max(1, t->size)));
    std::function<void(const Type*, int, Expr*)> fill = [&](const Type* type, int base,
                                                            Expr* init) {
        if (type->isScalar()) {
            if (!init || !init->constant) return;
            unsigned char* at = image.get() + base;
            switch (type->kind) {
                case TypeKind::Bool:
                    *at = init->constInt != 0;
                    break;
                case TypeKind::Int:
                case TypeKind::Enum: {
                    const auto v = static_cast<std::int32_t>(init->constInt);
                    std::memcpy(at, &v, 4);
                    break;
                }
                case TypeKind::Float: {
                    const auto v = static_cast<float>(init->constValue);
                    std::memcpy(at, &v, 4);
                    break;
                }
                case TypeKind::Double:
                    std::memcpy(at, &init->constValue, 8);
                    break;
                default:
                    break;
            }
            return;
        }
        if (type->kind == TypeKind::Array) {
            auto* list = init && init->kind == ExprKind::InitList ? static_cast<InitListExpr*>(init)
                                                                  : nullptr;
            for (int i = 0; i <= type->count; ++i)
                fill(type->element, base + i * type->element->size,
                     list && i < static_cast<int>(list->items.size())
                         ? list->items[static_cast<size_t>(i)].value
                         : nullptr);
            return;
        }
        if (type->kind == TypeKind::Struct) {
            std::map<std::string, Expr*> given;
            if (init && init->kind == ExprKind::InitList)
                for (auto& item : static_cast<InitListExpr*>(init)->items)
                    given[item.designator] = item.value;
            for (FieldDecl* f : type->structDecl->fields) {
                if (f->isStatic || !f->qt.type) continue;
                auto g = given.find(f->name);
                fill(f->qt.type, base + f->offset, g != given.end() ? g->second : f->init);
            }
            return;
        }
        if (type->kind == TypeKind::Object && type->builtin->construct)
            type->builtin->construct(image.get() + base);
    };
    fill(t, 0, nullptr);
    const unsigned char* raw = image.get();
    program_->prototypes.push_back(std::move(image));
    prototypes_[t] = raw;
    return raw;
}

Codegen::Place Codegen::placeOf(Expr* e) {
    switch (e->kind) {
        case ExprKind::Name: {
            auto* n = static_cast<NameExpr*>(e);
            if (n->ref == RefKind::Local) {
                const Local& l = locals_[n->var];
                if (l.inReg) return Place{true, l.reg, 0};
                if (l.reference) return Place{false, l.reg, 0};
                return Place{false, frameReg_, l.frame};
            }
            if (n->ref == RefKind::Field) return Place{false, selfReg_, n->field->offset};
            break;
        }
        case ExprKind::Member: {
            auto* m = static_cast<MemberExpr*>(e);
            if (m->ref == RefKind::Field) {
                Place p = placeOf(m->object);
                p.disp += m->field->offset;
                return p;
            }
            if (m->ref == RefKind::BuiltinField) {
                const Type* ot = m->object->type();
                Place p = placeOf(m->object);
                if (p.inReg) {
                    // A runtime record held in a register: never (they live in memory).
                    break;
                }
                p.disp += ot->builtin->fields[static_cast<size_t>(m->builtinField)].offset;
                return p;
            }
            break;
        }
        case ExprKind::Index: {
            auto* x = static_cast<IndexExpr*>(e);
            const Type* ot = x->object->type();
            if (ot->kind == TypeKind::Object && ot->builtin == b_.channel())
                return channelElement(x, true);
            if (ot->kind == TypeKind::Array) {
                Place base = placeOf(x->object);
                MIR_reg_t addr = addressOf(base);
                MIR_reg_t index = toReg(value(x->index), VK::I);
                MIR_reg_t spare = ptemp();
                emit(MIR_ADD, reg(spare), reg(addr),
                     imm(static_cast<std::int64_t>(ot->count) * ot->element->size));
                return checkedElement(addr, index, ot->count, 0, ot->element->size, spare,
                                      ot->element, x->loc.line, true, ot->members);
            }
            if (ot->kind == TypeKind::Buffer) {
                Place base = placeOf(x->object);
                MIR_reg_t object = addressOf(base);
                MIR_reg_t items = ptemp(), size = ptemp(), spare = ptemp();
                const Type* el = ot->element;
                int itemsOff = 0, sizeOff = 0, spareOff = 0;
                if (el->kind == TypeKind::Double) {
                    itemsOff = D::Layout::bufferItems<double>();
                    sizeOff = D::Layout::bufferSize<double>();
                    spareOff = D::Layout::bufferSpare<double>();
                } else if (el->kind == TypeKind::Float) {
                    itemsOff = D::Layout::bufferItems<float>();
                    sizeOff = D::Layout::bufferSize<float>();
                    spareOff = D::Layout::bufferSpare<float>();
                } else {
                    itemsOff = D::Layout::bufferItems<int>();
                    sizeOff = D::Layout::bufferSize<int>();
                    spareOff = D::Layout::bufferSpare<int>();
                }
                emit(MIR_MOV, reg(items), mem(MIR_T_P, object, itemsOff));
                emit(MIR_MOV, reg(size), mem(MIR_T_I32, object, sizeOff));
                emit(MIR_ADD, reg(spare), reg(object), imm(spareOff));
                MIR_reg_t index = toReg(value(x->index), VK::I);
                return checkedElement(items, index, -1, size, el->size, spare, el, x->loc.line,
                                      true);
            }
            break;
        }
        case ExprKind::Assign: {
            auto* a = static_cast<AssignExpr*>(e);
            return assign(a);
        }
        case ExprKind::Unary: {
            auto* u = static_cast<UnaryExpr*>(e);
            if (!u->postfix) {
                MIR_op_t ignored{};
                return increment(u, ignored);
            }
            break;
        }
        case ExprKind::Conditional: {
            auto* c = static_cast<ConditionalExpr*>(e);
            MIR_reg_t addr = ptemp();
            MIR_label_t otherwise = newLabel(), done = newLabel();
            emit(MIR_BF, label(otherwise), value(c->cond));
            emit(MIR_MOV, reg(addr), reg(addressOf(placeOf(c->then))));
            emit(MIR_JMP, label(done));
            place(otherwise);
            emit(MIR_MOV, reg(addr), reg(addressOf(placeOf(c->otherwise))));
            place(done);
            return Place{false, addr, 0};
        }
        case ExprKind::Cast:
            return placeOf(static_cast<CastExpr*>(e)->operand);
        default:
            break;
    }
    // A value that is not an lvalue but lives in memory: a temporary.
    return Place{false, aggregate(e), 0};
}

// The address of a value of class type, materialised when it is a temporary.
MIR_reg_t Codegen::aggregate(Expr* e) {
    const Type* t = e->type();
    if (e->lvalue) {
        if (e->kind == ExprKind::Call) return toReg(call(static_cast<CallExpr*>(e)), VK::I);
        return addressOf(placeOf(e));
    }
    int offset = 0;
    MIR_reg_t addr = frameSlot(t->size, t->align, offset);
    if (e->kind == ExprKind::Call) {
        auto* call = static_cast<CallExpr*>(e);
        const Intrinsic which =
            call->builtinMethod ? call->builtinMethod->intrinsic : Intrinsic::None;
        if (which == Intrinsic::ModuleTransport || which == Intrinsic::ModuleGridTransport) {
            MIR_reg_t self = call->object ? aggregate(call->object) : selfReg_;
            callC(which == Intrinsic::ModuleTransport
                      ? reinterpret_cast<void*>(&supple_script_transport)
                      : reinterpret_cast<void*>(&supple_script_grid_transport),
                  {Abi::Void, Abi::Ptr, Abi::Ptr}, {reg(self), reg(addr)});
            return addr;
        }
    }
    if (t->kind == TypeKind::Object &&
        (t->builtin == b_.channel() || t->builtin == b_.inputChannel())) {
        MIR_reg_t data = 0, frames = 0, spare = 0;
        channelOf(e, data, frames, spare);
        if (t->builtin == b_.channel()) {
            emit(MIR_MOV, mem(MIR_T_P, addr, offsetof(S::Channel, data_)), reg(data));
            emit(MIR_MOV, mem(MIR_T_I32, addr, offsetof(S::Channel, frames_)), reg(frames));
            emit(MIR_MOV, mem(MIR_T_P, addr, offsetof(S::Channel, spare_)), reg(spare));
        } else {
            emit(MIR_MOV, mem(MIR_T_P, addr, offsetof(S::InputChannel, data_)), reg(data));
            emit(MIR_MOV, mem(MIR_T_I32, addr, offsetof(S::InputChannel, frames_)), reg(frames));
        }
        return addr;
    }
    initialize(addr, t, e, e->loc.line);
    return addr;
}

// Writes a value of type t, described by `init`, at `address`: a copy of
// another value, braces, or the type's starting state.
void Codegen::initialize(MIR_reg_t address, const Type* t, Expr* init, int line) {
    // Text (const char*) is a pointer value and is stored as a scalar is: a
    // literal or format() has no memory of its own to copy from, and
    // aggregate() would hand it straight back here.
    if (t->isScalar() || t->kind == TypeKind::String) {
        store(t, Place{false, address, 0}, init ? value(init) : zero(kindOf(t)));
        return;
    }
    // Start from the type's starting state, then apply what is given.
    auto* list =
        init && init->kind == ExprKind::InitList ? static_cast<InitListExpr*>(init) : nullptr;
    if (init && init->kind == ExprKind::Cast && static_cast<CastExpr*>(init)->operand &&
        static_cast<CastExpr*>(init)->operand->kind == ExprKind::InitList)
        list = static_cast<InitListExpr*>(static_cast<CastExpr*>(init)->operand);
    if (!init || list) {
        MIR_reg_t proto = ptemp();
        emit(MIR_MOV, reg(proto), imm(reinterpret_cast<std::int64_t>(prototype(t))));
        copyBytes(address, proto, t->size);
        if (!list) return;
        if (t->kind == TypeKind::Array) {
            for (size_t i = 0; i < list->items.size(); ++i) {
                MIR_reg_t at = ptemp();
                emit(MIR_ADD, reg(at), reg(address),
                     imm(static_cast<std::int64_t>(i) * t->element->size));
                initialize(at, t->element, list->items[i].value, line);
            }
        } else if (t->kind == TypeKind::Struct) {
            for (auto& item : list->items) {
                FieldDecl* f = nullptr;
                for (FieldDecl* x : t->structDecl->fields)
                    if (x->name == item.designator) f = x;
                if (!f) continue;
                MIR_reg_t at = ptemp();
                emit(MIR_ADD, reg(at), reg(address), imm(f->offset));
                initialize(at, f->qt.type, item.value, line);
            }
        }
        return;
    }
    // A copy of another value of the same type (copyable: plain bytes and
    // trivially copyable runtime objects).
    MIR_reg_t src = aggregate(init);
    copyBytes(address, src, t->size);
}

// Bounds-checked element address: count >= 0 is a constant size, otherwise
// countReg holds it. Out of range: the spare element (reset to its defaults
// first when trivially copyable), and the line reported.
Codegen::Place Codegen::checkedElement(MIR_reg_t base, MIR_reg_t index, int count,
                                       MIR_reg_t countReg, int elementSize, MIR_reg_t spare,
                                       const Type* elementType, int line, bool clearSpare,
                                       bool members) {
    MIR_reg_t addr = ptemp();
    MIR_label_t bad = newLabel(), done = newLabel();
    if (count >= 0)
        emit(MIR_UBGE, label(bad), reg(index), imm(count));
    else
        emit(MIR_UBGE, label(bad), reg(index), reg(countReg));
    MIR_reg_t offset = ptemp();
    emit(MIR_MUL, reg(offset), reg(index), imm(elementSize));
    emit(MIR_ADD, reg(addr), reg(base), reg(offset));
    emit(MIR_JMP, label(done));
    place(bad);
    callC(reinterpret_cast<void*>(&supple_script_oob), {Abi::Void, Abi::I32}, {imm(line)});
    emit(MIR_MOV, reg(addr), reg(spare));
    if (members) {
        MIR_reg_t sample = ptemp();
        emit(MIR_ADD, reg(sample), reg(spare), imm(elementType->size));
        void* reset = elementType->builtin == b_.param()
                          ? reinterpret_cast<void*>(&supple_script_reset_param)
                      : elementType->builtin == b_.cls("Input")
                          ? reinterpret_cast<void*>(&supple_script_reset_input)
                          : reinterpret_cast<void*>(&supple_script_reset_output);
        callC(reset, {Abi::Void, Abi::Ptr, Abi::Ptr}, {reg(spare), reg(sample)});
    } else if (clearSpare && triviallyCopyable(elementType))
        initialize(addr, elementType, nullptr, line);
    place(done);
    return Place{false, addr, 0};
}

// A Channel or InputChannel's data, frames and spare, from io[c],
// io.sidechain(c), io.output(bus, c) or a Channel variable.
void Codegen::channelOf(Expr* e, MIR_reg_t& data, MIR_reg_t& frames, MIR_reg_t& spare) {
    data = ptemp();
    frames = ptemp();
    spare = ptemp();
    auto fromBlock = [&](MIR_reg_t block, MIR_reg_t index, std::int64_t pointersOffset,
                         std::int64_t countOffset, bool countIsChannels, bool input) {
        MIR_label_t bad = newLabel(), done = newLabel();
        MIR_reg_t count = ptemp();
        if (countIsChannels)
            emit(MIR_MOV, reg(count), mem(MIR_T_I32, block, offsetof(S::Block, channels)));
        else
            emit(MIR_MOV, reg(count), mem(MIR_T_I32, block, countOffset));
        emit(MIR_MOV, reg(spare), mem(MIR_T_P, block, offsetof(S::Block, spare_)));
        emit(MIR_UBGE, label(bad), reg(index), reg(count));
        MIR_reg_t pointers = ptemp();
        emit(MIR_MOV, reg(pointers), mem(MIR_T_P, block, pointersOffset));
        emit(MIR_MOV, reg(data), MIR_new_mem_op(ctx_, MIR_T_P, 0, pointers, index, 8));
        emit(MIR_MOV, reg(frames), mem(MIR_T_I32, block, offsetof(S::Block, frames)));
        emit(MIR_JMP, label(done));
        place(bad);
        emit(MIR_MOV, reg(data), input ? imm(0) : reg(spare));
        emit(MIR_MOV, reg(frames), imm(0));
        place(done);
    };
    if (e->kind == ExprKind::Index) {
        auto* x = static_cast<IndexExpr*>(e);
        MIR_reg_t block = aggregate(x->object);
        MIR_reg_t index = toReg(value(x->index), VK::I);
        if (b_.isPort(x->object->type())) {
            const bool input = x->object->type()->builtin == b_.cls("Input");
            int offset = 0;
            MIR_reg_t view =
                frameSlot(input ? sizeof(S::InputChannel) : sizeof(S::Channel), 8, offset);
            callC(input ? reinterpret_cast<void*>(&supple_script_input)
                        : reinterpret_cast<void*>(&supple_script_output),
                  {Abi::Void, Abi::Ptr, Abi::I32, Abi::Ptr}, {reg(block), reg(index), reg(view)});
            // Both views begin with data_, frames_; Channel also has spare_.
            emit(MIR_MOV, reg(data), mem(MIR_T_P, view, offsetof(S::InputChannel, data_)));
            emit(MIR_MOV, reg(frames), mem(MIR_T_I32, view, offsetof(S::InputChannel, frames_)));
            if (input)
                emit(MIR_MOV, reg(spare), imm(0));
            else
                emit(MIR_MOV, reg(spare), mem(MIR_T_P, view, offsetof(S::Channel, spare_)));
            return;
        }
        fromBlock(block, index, offsetof(S::Block, data_), 0, true, false);
        return;
    }
    if (e->kind == ExprKind::Call) {
        auto* c = static_cast<CallExpr*>(e);
        MIR_reg_t block = aggregate(c->object);
        if (c->builtinMethod && c->builtinMethod->intrinsic == Intrinsic::BlockSidechain) {
            MIR_reg_t index = toReg(value(c->args[0]), VK::I);
            fromBlock(block, index, offsetof(S::Block, sidechain_),
                      offsetof(S::Block, sidechainChannels_), false, true);
            return;
        }
        // io.output(bus, c): aux_[bus][c], both checked.
        MIR_reg_t bus = toReg(value(c->args[0]), VK::I);
        MIR_reg_t channel = toReg(value(c->args[1]), VK::I);
        MIR_label_t bad = newLabel(), done = newLabel();
        MIR_reg_t outputs = ptemp(), channels = ptemp(), aux = ptemp(), busPointers = ptemp();
        emit(MIR_MOV, reg(spare), mem(MIR_T_P, block, offsetof(S::Block, spare_)));
        emit(MIR_MOV, reg(outputs), mem(MIR_T_I32, block, offsetof(S::Block, outputs_)));
        emit(MIR_MOV, reg(channels), mem(MIR_T_I32, block, offsetof(S::Block, channels)));
        emit(MIR_UBGE, label(bad), reg(bus), reg(outputs));
        emit(MIR_UBGE, label(bad), reg(channel), reg(channels));
        emit(MIR_MOV, reg(aux), mem(MIR_T_P, block, offsetof(S::Block, aux_)));
        emit(MIR_MOV, reg(busPointers), MIR_new_mem_op(ctx_, MIR_T_P, 0, aux, bus, 8));
        emit(MIR_MOV, reg(data), MIR_new_mem_op(ctx_, MIR_T_P, 0, busPointers, channel, 8));
        emit(MIR_MOV, reg(frames), mem(MIR_T_I32, block, offsetof(S::Block, frames)));
        emit(MIR_JMP, label(done));
        place(bad);
        emit(MIR_MOV, reg(data), reg(spare));
        emit(MIR_MOV, reg(frames), imm(0));
        place(done);
        return;
    }
    // A Channel or InputChannel held in a variable.
    MIR_reg_t at = addressOf(placeOf(e));
    if (e->type()->builtin == b_.channel()) {
        emit(MIR_MOV, reg(data), mem(MIR_T_P, at, offsetof(S::Channel, data_)));
        emit(MIR_MOV, reg(frames), mem(MIR_T_I32, at, offsetof(S::Channel, frames_)));
        emit(MIR_MOV, reg(spare), mem(MIR_T_P, at, offsetof(S::Channel, spare_)));
    } else {
        emit(MIR_MOV, reg(data), mem(MIR_T_P, at, offsetof(S::InputChannel, data_)));
        emit(MIR_MOV, reg(frames), mem(MIR_T_I32, at, offsetof(S::InputChannel, frames_)));
        emit(MIR_MOV, reg(spare), imm(0));
    }
}

// io[c][i], or ch[i] for a Channel variable: a checked sample.
Codegen::Place Codegen::channelElement(Expr* e, bool clearSpare) {
    auto* x = static_cast<IndexExpr*>(e);
    MIR_reg_t data = 0, frames = 0, spare = 0;
    channelOf(x->object, data, frames, spare);
    MIR_reg_t index = toReg(value(x->index), VK::I);
    if (x->object->type()->builtin == b_.inputChannel()) {
        // InputChannel has no writable spare. Materialized views set that
        // pointer to null, and direct views may share a Block's dirty spare.
        // Both must read zero when no input sample exists.
        int offset = 0;
        spare = frameSlot(8, 8, offset);
        clearSpare = true;
    }
    return checkedElement(data, index, -1, frames, 8, spare, b_.doubleType(), x->loc.line,
                          clearSpare);
}

// An assignment and a prefix increment are themselves lvalues. Keep the
// place computed during their side effect; evaluating the target again
// would repeat subscripts, calls and increments.
Codegen::Place Codegen::assign(AssignExpr* a) {
    const Type* tt = a->target->type();
    if (a->op == Op::Assign) {
        if (tt->isScalar() || tt->kind == TypeKind::String) {
            // C++17: the value is computed before the target.
            MIR_op_t v = value(a->value);
            if (v.mode == MIR_OP_REG) {
                MIR_reg_t saved = temp(kindOf(tt));
                move(kindOf(tt), reg(saved), v);
                v = reg(saved);
            }
            Place p = placeOf(a->target);
            store(tt, p, v);
            return p;
        }
        MIR_reg_t src = 0;
        if (a->value->kind == ExprKind::InitList) {
            int off = 0;
            src = frameSlot(tt->size, tt->align, off);
            initialize(src, tt, a->value, a->loc.line);
        } else {
            src = aggregate(a->value);
        }
        Place p = placeOf(a->target);
        MIR_reg_t dst = addressOf(p);
        copyBytes(dst, src, tt->size);
        return p;
    }
    const Op op = a->op;
    const Type* in = isShift(op) ? tt : a->operandType;  // what it computes in
    MIR_op_t v = value(a->value);
    if (v.mode == MIR_OP_REG) {
        MIR_reg_t saved = temp(kindOf(a->value->type()));
        move(kindOf(a->value->type()), reg(saved), v);
        v = reg(saved);
    }
    Place p = placeOf(a->target);
    MIR_op_t cur = convertValue(load(tt, p), tt, in);
    MIR_op_t result = arithmetic(op, in, cur, v);
    MIR_op_t back = convertValue(result, in, tt);
    store(tt, p, back);
    return p;
}

Codegen::Place Codegen::increment(UnaryExpr* u, MIR_op_t& result) {
    const Type* ot = u->operand->type();
    Place p = placeOf(u->operand);
    MIR_op_t old = load(ot, p);
    const VK k = kindOf(ot);
    MIR_reg_t oldCopy = toReg(old, k);
    if (p.inReg) {
        // The register itself changes; keep the old value apart.
        MIR_reg_t saved = temp(k);
        move(k, reg(saved), reg(oldCopy));
        oldCopy = saved;
    }
    const MIR_op_t one = k == VK::D   ? MIR_new_double_op(ctx_, 1.0)
                         : k == VK::F ? MIR_new_float_op(ctx_, 1.0f)
                                      : imm(1);
    MIR_op_t next = arithmetic(u->op == Op::Increment ? Op::Add : Op::Sub, ot, reg(oldCopy), one);
    store(ot, p, next);
    result = u->postfix ? reg(oldCopy) : next;
    return p;
}

}  // namespace supple::scriptc
