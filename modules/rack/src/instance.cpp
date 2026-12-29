// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/rack/instance.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace supple::rack {

namespace {
constexpr std::int64_t kHookBudget = std::int64_t{1} << 22;

double scaleOf(const sd::ParamModel& m) {
    return m.unit == sd::ParamModel::Unit::Percent ? 0.01 : 1.0;
}
}  // namespace

std::unique_ptr<Instance> Instance::make(std::shared_ptr<const ModuleType> type,
                                         const Setup& setup) {
    if (!type || !type->code()) return nullptr;
    auto in = std::unique_ptr<Instance>(new Instance());
    in->type_ = std::move(type);
    in->setup_ = setup;
    in->self_ = in->type_->code()->create();
    sd::Instance::bind(*reinterpret_cast<script::Plugin*>(in->self_), &in->record_);
    in->initialize();
    in->prepare();
    return in;
}

std::unique_ptr<Instance> Instance::make(std::shared_ptr<const ModuleType> type,
                                         std::unique_ptr<HostModule> host, const Setup& setup) {
    if (!type || !host) return nullptr;
    auto in = std::unique_ptr<Instance>(new Instance());
    in->type_ = std::move(type);
    in->setup_ = setup;
    in->host_ = std::move(host);
    // A host module's members are its own objects, bound like a script's.
    for (const sd::ParamModel& m : in->type_->params()) {
        script::ParamSpec spec;
        const double s = scaleOf(m);
        spec.min = m.min * s;
        spec.max = m.max * s;
        spec.def = m.def * s;
        spec.offAtMinimum = m.offAtMinimum;
        in->hostParams_.push_back(std::make_unique<script::Param>(spec));
    }
    for (const sd::PortModel& p : in->type_->ports()) {
        if (p.output)
            in->hostOutputs_.push_back(std::make_unique<script::Output>(script::PortSpec{}));
        else
            in->hostInputs_.push_back(std::make_unique<script::Input>(script::PortSpec{}));
    }
    in->initialize();
    in->prepare();
    return in;
}

Instance::~Instance() {
    host_.reset();
    if (type_ && type_->code()) {
        if (self_) type_->code()->destroy(self_);
        if (pristine_) type_->code()->destroy(pristine_);
    }
}

void Instance::bindMembers() {
    const ModuleType& t = *type_;
    const auto& params = t.params();
    unsigned char* base = static_cast<unsigned char*>(self_);
    for (std::size_t i = 0; i < params.size(); ++i) {
        auto& state = params_[i];
        state.member =
            base ? reinterpret_cast<script::Param*>(base + params[i].offset) : hostParams_[i].get();
        sd::ParamBinding::setSlot(*state.member, static_cast<int>(i));
        sd::ParamBinding::setRange(*state.member, params[i].min * state.scale,
                                   params[i].offAtMinimum);
        sd::ParamBinding::setReported(*state.member, params[i].def * state.scale);
    }
    inputs_.clear();
    outputs_.clear();
    for (const sd::PortModel& p : t.ports()) {
        if (p.output) {
            script::Output* o = base ? reinterpret_cast<script::Output*>(base + p.offset)
                                     : hostOutputs_[static_cast<std::size_t>(p.index)].get();
            sd::PortBinding::setSlot(*o, p.index);
            sd::PortBinding::setLatency(*o, 0);
            outputs_.push_back(o);
        } else {
            script::Input* in = base ? reinterpret_cast<script::Input*>(base + p.offset)
                                     : hostInputs_[static_cast<std::size_t>(p.index)].get();
            sd::PortBinding::setSlot(*in, p.index);
            inputs_.push_back(in);
        }
    }
}

void Instance::initialize() {
    const ModuleType& t = *type_;
    const auto& params = t.params();
    const std::size_t n = params.size();
    targets_ = std::make_unique<std::atomic<double>[]>(n);
    params_.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& m = params[i];
        auto& state = params_[i];
        targets_[i].store(m.def, std::memory_order_relaxed);
        state.scale = scaleOf(m);
        if (m.smoothingMs > 0) {
            const double samples = m.smoothingMs * 0.001 * setup_.sampleRate;
            state.coefficient = std::exp(-1.0 / std::max(1.0, samples));
            state.glide = std::make_unique<double[]>(kGrid);
        }
    }
    bindMembers();
    // restart()'s room for the bindings, so it never allocates.
    for (const auto& state : params_) heldParams_.push_back(*state.member);
    for (const auto* in : inputs_) heldInputs_.push_back(*in);
    for (const auto* out : outputs_) heldOutputs_.push_back(*out);
    // Telemetry slots, sized once.
    std::size_t sharedBytes = 0;
    if (t.code())
        for (const sd::SharedModel& s : t.code()->shared())
            sharedBytes += static_cast<std::size_t>(s.bytes);
    for (Telemetry& slot : slots_) {
        slot.outputs.assign(outputs_.size(), 0.0);
        slot.peaks.assign(outputs_.size(), 0.0f);
        slot.channels.assign(outputs_.size(), 0);
        slot.params.assign(n, 0.0);
        slot.shared.assign(sharedBytes, 0);
    }
    peaks_.assign(outputs_.size(), 0.0f);
    static_assert(std::atomic<float>::is_always_lock_free);
    outputLevels_ = std::make_unique<std::atomic<float>[]>(outputs_.size());
    for (std::size_t o = 0; o < outputs_.size(); ++o)
        outputLevels_[o].store(0.0f, std::memory_order_relaxed);
}

void Instance::prepare() {
    record_.sampleRate = setup_.sampleRate;
    record_.maxBlockSize = kGrid;
    record_.channels = 1;
    record_.offline = setup_.offline;
    record_.seed = setup_.seed;
    for (script::Output* o : outputs_) sd::PortBinding::setLatency(*o, 0);
    auto captureLatencies = [&] {
        outputLatencies_.resize(outputs_.size());
        for (std::size_t o = 0; o < outputs_.size(); ++o)
            outputLatencies_[o] = std::max(0, sd::PortBinding::latency(*outputs_[o]));
    };
    if (host_) {
        host_->prepare(*this);
        captureLatencies();
        return;
    }
    if (auto hook = type_->code()->prepare()) {
        const sd::Preparing preparing(record_);
        record_.budget = kHookBudget;
        hook(&record_, self_);
    }
    captureLatencies();
    first_ = true;
    // What restart() returns to: a copy of the prepared struct, bound to
    // the same record (its runtime objects sized as prepare() sized them,
    // so copying it back is in place). A buffer or delay line still all zero
    // is kept as its size alone, and restart() clears it in place: a long
    // delay is not held twice.
    const sd::Code& code = *type_->code();
    if (!pristine_) {
        pristine_ = code.create();
        sd::Instance::bind(*reinterpret_cast<script::Plugin*>(pristine_), &record_);
    }
    {
        sd::PristineCopy kept;
        code.copy(pristine_, self_);
    }
    pristineTail_ = record_.tail;
}

float Instance::outputLevel(int output) const {
    if (output < 0 || static_cast<std::size_t>(output) >= outputs_.size()) return 0.0f;
    return outputLevels_[static_cast<std::size_t>(output)].load(std::memory_order_relaxed);
}

std::int64_t Instance::outputLatency(int output) const {
    if (output < 0 || static_cast<std::size_t>(output) >= outputLatencies_.size()) return 0;
    return outputLatencies_[static_cast<std::size_t>(output)];
}

void Instance::reset() {
    for (std::size_t o = 0; o < outputs_.size(); ++o)
        outputLevels_[o].store(0.0f, std::memory_order_relaxed);
    if (host_) {
        host_->prepare(*this);
        first_ = true;
        return;
    }
    const sd::Code& code = *type_->code();
    code.destroy(self_);
    self_ = code.create();
    sd::Instance::bind(*reinterpret_cast<script::Plugin*>(self_), &record_);
    bindMembers();
    record_.status.clear();
    record_.status.memoryRefused.store(false, std::memory_order_relaxed);
    prepare();
}

void Instance::restart() SUPPLE_RT {
    for (std::size_t o = 0; o < outputs_.size(); ++o)
        outputLevels_[o].store(0.0f, std::memory_order_relaxed);
    first_ = true;  // parameters snap to their targets, as a new instance's
    if (host_) {
        host_->restart(*this);
        return;
    }
    if (!pristine_) return;
    // The members hold the schedule's bindings (buffers, glides, slots):
    // keep them across the copy, which would bring back prepare()'s.
    for (std::size_t i = 0; i < params_.size(); ++i) heldParams_[i] = *params_[i].member;
    for (std::size_t k = 0; k < inputs_.size(); ++k) heldInputs_[k] = *inputs_[k];
    for (std::size_t o = 0; o < outputs_.size(); ++o) heldOutputs_[o] = *outputs_[o];
    type_->code()->copy(self_, pristine_);
    for (std::size_t i = 0; i < params_.size(); ++i) *params_[i].member = heldParams_[i];
    for (std::size_t k = 0; k < inputs_.size(); ++k) *inputs_[k] = heldInputs_[k];
    for (std::size_t o = 0; o < outputs_.size(); ++o) *outputs_[o] = heldOutputs_[o];
    record_.tail = pristineTail_;
}

void Instance::setParam(int index, double physical) {
    if (index < 0 || static_cast<std::size_t>(index) >= type_->params().size()) return;
    const sd::ParamModel& m = type_->params()[static_cast<std::size_t>(index)];
    if (!std::isfinite(physical)) return;
    targets_[static_cast<std::size_t>(index)].store(std::clamp(physical, m.min, m.max),
                                                    std::memory_order_relaxed);
}

double Instance::param(int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= type_->params().size()) return 0.0;
    return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
}

double* Instance::prepareModulation(std::size_t i) {
    auto& buffer = params_[i].modulation;
    if (!buffer) buffer = std::make_unique<double[]>(kPortFrames);
    return buffer.get();
}

bool Instance::beginParams(const std::vector<double>& automation, int frames) SUPPLE_RT {
    const auto& models = type_->params();
    bool anyChanged = false;
    for (std::size_t u = 0; u < params_.size(); ++u) {
        const auto& m = models[u];
        double physical =
            std::isnan(automation[u]) ? targets_[u].load(std::memory_order_relaxed) : automation[u];
        physical = std::isfinite(physical) ? std::clamp(physical, m.min, m.max) : m.def;
        if (m.kind != sd::ParamModel::Kind::Continuous) physical = std::round(physical);
        auto& state = params_[u];
        auto& p = *state.member;
        const double v = physical * state.scale;
        const bool changed = first_ || v != state.value;
        state.value = v;
        double s = first_ ? v : state.smoothed;
        state.moving = state.coefficient > 0.0 && s != v;
        if (state.moving) {
            const double epsilon = std::max(1e-12, 1e-9 * (m.max - m.min) * state.scale);
            for (int f = 0; f < frames; ++f) {
                s = v + state.coefficient * (s - v);
                if (std::abs(s - v) < epsilon) s = v;
                state.glide[static_cast<std::size_t>(f)] = s;
            }
        }
        state.smoothed = state.moving ? s : v;
        sd::ParamBinding::setValue(p, v, changed);
        sd::ParamBinding::setGlide(p, state.ramp(), frames);
        anyChanged |= changed;
    }
    return anyChanged;
}

void Instance::bindGlides(int offset, int frames) SUPPLE_RT {
    for (auto& state : params_)
        sd::ParamBinding::setGlide(*state.member, state.ramp(offset), frames);
}

void Instance::observe(int frames) SUPPLE_RT {
    first_ = false;
    for (std::size_t o = 0; o < outputs_.size(); ++o) {
        const script::Output& out = *outputs_[o];
        double peak = 0.0;
        for (int c = 0; c < sd::PortBinding::channels(out); ++c) {
            const script::Channel ch = out[c];
            for (int f = 0; f < frames && f < ch.size(); ++f)
                peak = std::max(peak, std::abs(ch.data_[f]));
        }
        // Keep the public reading finite even if a faulty module emits Inf.
        outputLevels_[o].store(static_cast<float>(std::min(
                                   peak, static_cast<double>(std::numeric_limits<float>::max()))),
                               std::memory_order_relaxed);
    }
    if (!watched_.load(std::memory_order_relaxed)) return;
    for (std::size_t o = 0; o < outputs_.size(); ++o) {
        const script::Output& out = *outputs_[o];
        const script::Channel ch = out[0];
        float peak = peaks_[o];
        for (int f = 0; f < frames && f < ch.size(); ++f)
            peak = std::max(peak, static_cast<float>(std::abs(ch.data_[f])));
        peaks_[o] = peak;
    }
    sinceFrames_ += frames;
}

void Instance::publish(int frames) SUPPLE_RT {
    if (!watched_.load(std::memory_order_relaxed)) return;
    if (sinceFrames_ < static_cast<std::int64_t>(setup_.sampleRate / 60.0)) return;
    sinceFrames_ = 0;
    Telemetry& t = slots_[static_cast<std::size_t>(back_)];
    for (std::size_t o = 0; o < outputs_.size(); ++o) {
        const script::Output& out = *outputs_[o];
        const script::Channel ch = out[0];
        t.outputs[o] = ch.size() > 0 ? ch.data_[ch.size() - 1] : 0.0;
        t.peaks[o] = peaks_[o];
        t.channels[o] = static_cast<std::uint8_t>(sd::PortBinding::channels(out));
        peaks_[o] = 0.0f;
    }
    const auto& params = type_->params();
    for (std::size_t i = 0; i < params.size(); ++i) {
        const script::Param& p = *params_[i].member;
        const double raw =
            params[i].output ? sd::ParamBinding::reported(p) : p.at(std::max(frames, 1) - 1, 0);
        t.params[i] = raw / params_[i].scale;
    }
    if (self_ && type_->code()) {
        std::size_t at = 0;
        for (const sd::SharedModel& s : type_->code()->shared()) {
            std::memcpy(t.shared.data() + at, static_cast<const unsigned char*>(self_) + s.offset,
                        static_cast<std::size_t>(s.bytes));
            at += static_cast<std::size_t>(s.bytes);
        }
    }
    t.serial = ++serial_;
    back_ = middle_.exchange(back_ | 4, std::memory_order_acq_rel) & 3;
}

bool Instance::readTelemetry(Telemetry& out) const {
    if (middle_.load(std::memory_order_acquire) & 4)
        front_ = middle_.exchange(front_, std::memory_order_acq_rel) & 3;
    const Telemetry& t = slots_[static_cast<std::size_t>(front_)];
    if (t.serial == 0 || t.serial == out.serial) return false;
    out = t;
    return true;
}

}  // namespace supple::rack
