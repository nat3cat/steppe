// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A compiled script: its description, and its instances.
#include <cstring>
#include <new>

#include "builtins.h"
#include "program.h"
#include "supple/script.h"
#include "supple/script_runtime.h"

extern "C" {
#include "mir-gen.h"
#include "mir.h"
}

namespace supple::scriptc {

namespace S = supple::script;
namespace D = supple::script::detail;

Program::Program() : d_(std::make_unique<ProgramData>()) {}

Program::~Program() {
    if (d_ && d_->mir) {
        auto* ctx = static_cast<MIR_context_t>(d_->mir);
        if (d_->generator) MIR_gen_finish(ctx);
        MIR_finish(ctx);
    }
}

const InfoModel& Program::info() const { return d_->info; }
const std::string& Program::typeName() const { return d_->typeName; }
PluginKind Program::kind() const { return d_->kind; }
const std::vector<ParamModel>& Program::params() const { return d_->params; }
const std::vector<FactoryPatchModel>& Program::factoryPatches() const { return d_->factoryPatches; }
const std::vector<FileModel>& Program::files() const { return d_->files; }
const std::vector<SourceModel>& Program::sources() const { return d_->sources; }
const std::vector<SharedModel>& Program::shared() const { return d_->shared; }
bool Program::interpreted() const { return d_->interpreted; }
const std::string& Program::listing() const { return d_->listing; }
std::size_t Program::size() const { return static_cast<std::size_t>(d_->size); }
Program::Hook Program::prepare() const { return d_->prepare; }
Program::Hook Program::update() const { return d_->update; }
Program::ProcessHook Program::process() const { return d_->process; }
Program::VoiceHook Program::startVoice() const { return d_->startVoice; }
Program::StartHook Program::startVoiceRetrigger() const { return d_->startVoiceRetrigger; }
Program::VoiceHook Program::releaseVoice() const { return d_->releaseVoice; }
Program::VoiceHook Program::stopVoice() const { return d_->stopVoice; }
Program::UiHook Program::editor() const {
    return d_->kind == PluginKind::Module ? nullptr : d_->editor;
}
Program::UiHook Program::panel() const {
    return d_->kind == PluginKind::Module ? d_->editor : nullptr;
}
const ModuleInfoModel& Program::moduleInfo() const { return d_->moduleInfo; }
const std::vector<PortModel>& Program::ports() const { return d_->ports; }
D::ModuleCode::ProcessHook Program::moduleProcess() const { return d_->moduleProcess; }
Program::UiHook Program::draw() const { return d_->draw; }
Program::UiHook Program::pointer() const { return d_->pointer; }

void* Program::create() const {
    const std::size_t bytes = (static_cast<std::size_t>(d_->size) + 63) / 64 * 64;
    void* self = ::operator new(bytes, std::align_val_t{64});
    std::memset(self, 0, bytes);
    auto* base = static_cast<unsigned char*>(self);
    for (const InitialValue& v : d_->initial) {
        unsigned char* at = base + v.offset;
        switch (v.kind) {
            case TypeKind::Bool:
                *at = v.value != 0.0;
                break;
            case TypeKind::Int:
            case TypeKind::Enum: {
                const auto x = static_cast<std::int32_t>(v.value);
                std::memcpy(at, &x, 4);
                break;
            }
            case TypeKind::Float: {
                const auto x = static_cast<float>(v.value);
                std::memcpy(at, &x, 4);
                break;
            }
            default:
                std::memcpy(at, &v.value, 8);
                break;
        }
    }
    for (const ObjectSlot& o : d_->objects) o.cls->construct(base + o.offset);
    for (const ParamSlot& p : d_->paramSlots) {
        S::ParamSpec spec;
        spec.def = p.def;
        spec.min = p.min;
        spec.offAtMinimum = p.offAtMinimum;
        auto* param = new (base + p.offset) S::Param(spec);
        if (p.index < 0)
            D::ParamBinding::reset(*param);  // a Group's spare
        else
            D::ParamBinding::setSlot(*param, p.index);
    }
    for (const SourceSlot& s : d_->sourceSlots) {
        S::SourceSpec spec;
        spec.perVoice = s.perVoice;
        spec.bipolar = s.bipolar;
        new (base + s.offset) S::Source(spec);
    }
    for (const PortModel& port : d_->ports) {
        S::PortSpec spec;
        spec.output = port.output;
        spec.signal = static_cast<S::SignalKind>(port.signal);
        spec.normalValue = port.normal;
        if (port.output) {
            auto* out = new (base + port.offset) S::Output(spec);
            D::PortBinding::setSlot(*out, port.index);
        } else {
            auto* in = new (base + port.offset) S::Input(spec);
            D::PortBinding::setSlot(*in, port.index);
        }
    }
    for (const MemberSpare& slot : d_->memberSpares) {
        double* sample = reinterpret_cast<double*>(base + slot.offset + slot.cls->type->size);
        if (slot.cls == Builtins::get().param()) {
            auto* p =
                new (base + slot.offset) S::Param(*reinterpret_cast<S::Param*>(base + slot.first));
            D::resetMember(*p, sample);
        } else if (slot.cls == Builtins::get().cls("Input")) {
            auto* p =
                new (base + slot.offset) S::Input(*reinterpret_cast<S::Input*>(base + slot.first));
            D::resetMember(*p, sample);
        } else {
            auto* p = new (base + slot.offset)
                S::Output(*reinterpret_cast<S::Output*>(base + slot.first));
            D::resetMember(*p, sample);
        }
    }
    return self;
}

void Program::destroy(void* self) const {
    if (!self) return;
    auto* base = static_cast<unsigned char*>(self);
    for (const ObjectSlot& o : d_->objects) o.cls->destroy(base + o.offset);
    ::operator delete(self, std::align_val_t{64});
}

void ProgramData::CopyRange::copy(void* dst, const void* src) const {
    auto* d = static_cast<unsigned char*>(dst);
    const auto* s = static_cast<const unsigned char*>(src);
    // Plain bytes between runtime objects, the objects through their own copy.
    int at = begin;
    for (const ObjectSlot& o : objects) {
        if (o.offset > at) std::memcpy(d + at, s + at, static_cast<std::size_t>(o.offset - at));
        o.cls->copy(d + o.offset, s + o.offset);
        at = o.offset + o.cls->type->size;
    }
    if (end > at) std::memcpy(d + at, s + at, static_cast<std::size_t>(end - at));
}

void Program::copy(void* dst, const void* src) const {
    ProgramData::CopyRange{0, d_->size, d_->objects}.copy(dst, src);
}

void Program::copyAudioState(void* dst, const void* src) const {
    if (d_->audioCopy.empty()) return copy(dst, src);
    for (const auto& range : d_->audioCopy) range.copy(dst, src);
}

const std::vector<std::string>& Program::audioStateMembers() const { return d_->audioStateMembers; }

}  // namespace supple::scriptc
