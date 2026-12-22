// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// One build of a script as it runs (script_processor.h): its struct, the copy
// a reset returns to, and where its members are.
#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "core/ParamValues.h"
#include "supple/script_files.h"
#include "supple/script_runtime.h"
#include "supple/suite/script_shared.h"

namespace supple::suite {

namespace S = supple::script;
namespace D = supple::script::detail;

// The running struct, its post-prepare copy, its Param members by parameter
// table index, and its file members by property index.
class Generation {
  public:
    Generation(std::shared_ptr<const D::Code> code, const ParamTable& table,
               const PropertyList& properties, D::Instance* instance)
        : program_(std::move(code)), self_(program_->create()) {
        D::Instance::bind(*static_cast<S::Plugin*>(self_), instance);
        params_.assign(table.count(), nullptr);
        for (const D::ParamModel& m : program_->params()) {
            const int i = table.indexOf(m.id);
            if (i < 0) continue;
            auto* p = reinterpret_cast<S::Param*>(static_cast<unsigned char*>(self_) + m.offset);
            params_[static_cast<size_t>(i)] = p;
            D::ParamBinding::setSlot(*p, i);  // forVoice() finds its modulation by it
            const ParamDef& def = table.at(static_cast<size_t>(i));
            D::ParamBinding::setRange(*p, def.min, def.is(pflag::kOffAtMin));
        }
        files_.assign(properties.count(), -1);
        for (const D::FileModel& m : program_->files())
            if (const int i = properties.indexOf(m.id); i >= 0)
                files_[static_cast<size_t>(i)] = m.offset;
        if (!program_->shared().empty())
            channel_ = std::make_shared<SharedChannel>(program_->shared());
    }
    ~Generation() {
        if (reset_) program_->destroy(reset_);
        program_->destroy(self_);
    }
    Generation(const Generation&) = delete;
    Generation& operator=(const Generation&) = delete;

    const D::Code& program() const { return *program_; }
    void* self() const { return self_; }
    // Its Shared members' way to the editor; null when it has none.
    const std::shared_ptr<SharedChannel>& channel() const { return channel_; }
    // Audio thread: the Shared members, as they are, to the editor.
    void publish() const noexcept {
        if (channel_) channel_->publish(self_);
    }
    S::Param* param(size_t index) const { return params_[index]; }
    size_t paramCount() const { return params_.size(); }
    // Points file property `index`'s member at `contents` (null: none).
    void bindFile(size_t index, D::FileContents* contents) {
        if (index < files_.size() && files_[index] >= 0)
            D::FileBinding::bind(static_cast<unsigned char*>(self_) + files_[index], contents);
    }

    // Main thread, before a prepare(): what audio code has changed since the
    // struct was made, as a new struct has it. What only prepare() changes (a
    // stock build's tables) stays, for a prepare() that makes it once.
    void renew(const ParamTable& table, const PropertyList& properties, D::Instance* instance) {
        if (!reset_) return;  // never prepared, so never played
        const Generation made(program_, table, properties, instance);
        program_->copyAudioState(self_, made.self_);
    }

    // Main thread: the script's prepare(), then the copy reset() returns to.
    // Again and again: each takes a new copy into the same struct, sized as
    // this prepare() sized the running one.
    void prepare(D::Instance* instance) {
        D::CurrentScope scope(instance);
        instance->budget = std::int64_t{1} << 40;
        instance->status.memoryRefused.store(false, std::memory_order_relaxed);
        if (auto hook = program_->prepare()) {
            const D::Preparing preparing(*instance);
            hook(instance, self_);
        }
        preparedTail = instance->tail;
        if (!reset_) {
            reset_ = program_->create();
            // The record, whether or not the copy carries it.
            D::Instance::bind(*static_cast<S::Plugin*>(reset_), instance);
        }
        // Around the copy alone: copies the script's prepare() made keep
        // their storage.
        D::PristineCopy kept;
        program_->copyAudioState(reset_, self_);
    }
    // Audio thread: back to what prepare() left.
    void reset() {
        if (reset_) program_->copyAudioState(self_, reset_);
    }
    // What a replacement's prepare() asked of the voices (setVoiceMode,
    // setGlide, setBendRange), for the swap to apply; NaN or -1 when nothing.
    struct VoiceSettings {
        int mode = -1;
        double glideMs = std::numeric_limits<double>::quiet_NaN();
        double bendRange = std::numeric_limits<double>::quiet_NaN();
        int limit = -1;
    };
    VoiceSettings preparedVoices;
    // setTail() writes the runtime record, outside the copied script struct.
    int preparedTail = D::Instance::kInfoTail;

    // The runtime record its code runs with, in the struct and its copy.
    void bindInstance(D::Instance* instance) {
        D::Instance::bind(*static_cast<S::Plugin*>(self_), instance);
        if (reset_) D::Instance::bind(*static_cast<S::Plugin*>(reset_), instance);
    }

  private:
    std::shared_ptr<const D::Code> program_;
    void* self_;
    void* reset_ = nullptr;
    std::vector<S::Param*> params_;
    std::vector<int> files_;  // each file property's member offset, or -1
    std::shared_ptr<SharedChannel> channel_;
};

// A replacement's voices while its prepare() runs on the main thread:
// as many as the running code has, none sounding; what it sets is kept
// for the swap.
class PreparingBank final : public D::VoiceBank {
  public:
    PreparingBank(int count, Generation::VoiceSettings& settings)
        : count_(count), settings_(settings) {}
    int count() const override { return count_; }
    bool playing(int) const override { return false; }
    int key(int) const override { return 0; }
    int channel(int) const override { return 0; }
    double velocity(int) const override { return 0.0; }
    double pitch(int, int) const override { return 0.0; }
    double expression(int, int which) const override {
        return which == 0 ? 1.0 : which == 1 ? 0.5 : 0.0;  // as a new note's
    }
    double modulated(int, int, double value) const override { return value; }
    void finished(int) override {}
    void setMode(S::VoiceMode mode) override { settings_.mode = static_cast<int>(mode); }
    void setGlide(double ms) override { settings_.glideMs = ms; }
    void setBendRange(double semitones) override { settings_.bendRange = semitones; }
    void setVoiceLimit(int voices) override { settings_.limit = voices; }

  private:
    int count_;
    Generation::VoiceSettings& settings_;
};

}  // namespace supple::suite
