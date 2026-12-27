// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// One build of a script as it runs (script_processor.h): its struct, what its
// prepare() left, and where its members are.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

#include "core/ParamValues.h"
#include "core/ProcessorBase.h"
#include "supple/script_files.h"
#include "supple/script_runtime.h"
#include "supple/suite/script_shared.h"

namespace supple::suite {

namespace S = supple::script;
namespace D = supple::script::detail;

// What a hook found wrong, as numbers: the runtime's Status without its atomics.
struct Observations {
    uint32_t outOfRange = 0, outOfRangeLine = 0, budgetExceeded = 0, budgetLine = 0;

    static Observations of(const D::Status& s) {
        constexpr auto relaxed = std::memory_order_relaxed;
        return {s.outOfRange.load(relaxed), s.outOfRangeLine.load(relaxed),
                s.budgetExceeded.load(relaxed), s.budgetLine.load(relaxed)};
    }
    void restore(D::Status& s) const {
        constexpr auto relaxed = std::memory_order_relaxed;
        s.outOfRange.store(outOfRange, relaxed);
        s.outOfRangeLine.store(outOfRangeLine, relaxed);
        s.budgetExceeded.store(budgetExceeded, relaxed);
        s.budgetLine.store(budgetLine, relaxed);
    }
};

// What a prepare() asked of an instrument's voices (setVoiceMode, setGlide,
// setBendRange, setVoiceLimit); nothing where it did not.
struct VoiceSettings {
    std::optional<S::VoiceMode> mode;
    std::optional<double> glideMs, bendRange;
    std::optional<int> limit;
};

// What a prepare() left outside the script's struct.
struct Prepared {
    int latency = -1;  // setLatency()'s, or -1: Info's
    int tail = D::Instance::kInfoTail;
    int settling = D::Instance::kWithTail;
    int longest = 0;  // of the lines it left empty, in samples
    VoiceSettings voices;
    Observations status;
    bool memoryRefused = false;
    bool asksShared = false;  // it called restoreShared()
};

// The voices prepare() sees: as many as the plugin has, none sounding.
class PreparingBank final : public D::VoiceBank {
  public:
    PreparingBank(int count, VoiceSettings& settings) : count_(count), settings_(settings) {}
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
    void setMode(S::VoiceMode mode) override { settings_.mode = mode; }
    void setGlide(double ms) override { settings_.glideMs = ms; }
    void setBendRange(double semitones) override { settings_.bendRange = semitones; }
    void setVoiceLimit(int voices) override { settings_.limit = voices; }

  private:
    int count_;
    VoiceSettings& settings_;
};

// What restoreShared() gives back: `bytes` of the channel's members, or none.
class SharedBefore final : public D::SharedStore {
  public:
    SharedBefore(const SharedChannel* channel, const std::vector<unsigned char>& bytes, void* self)
        : channel_(channel), bytes_(bytes), self_(self) {}
    void restore() override {
        asked = true;
        if (channel_) channel_->scatter(bytes_, self_);
    }
    bool asked = false;

  private:
    const SharedChannel* channel_;
    const std::vector<unsigned char>& bytes_;
    void* self_;
};

// The running struct, the copy a reset returns to, its Param members by
// parameter table index, its file members by property index and its Source
// members in declaration order.
class Generation {
  public:
    Generation(std::shared_ptr<const D::Code> code, const ParamTable& table,
               const PropertyList& properties, D::Instance* instance)
        : program_(std::move(code)), table_(table), properties_(properties), instance_(instance) {
        for (size_t i = 0; program_->prepare() && i < program_->params().size(); ++i)
            if (const int at = table.indexOf(program_->params()[i].id);
                at >= 0 && program_->prepareReads(i))
                read_.push_back(static_cast<size_t>(at));
        if (!program_->shared().empty())
            channel_ = std::make_shared<SharedChannel>(program_->shared());
        make();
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
    // The script's Source member `k`, in declaration order.
    const S::Source& source(size_t k) const { return *sources_[k]; }
    // Points file property `index`'s member at `contents` (null: none).
    void bindFile(size_t index, D::FileContents* contents) {
        if (index >= files_.size() || files_[index] < 0) return;
        auto* member = static_cast<unsigned char*>(self_) + files_[index];
        if (properties_.at(index).kind == static_cast<uint32_t>(D::FileModel::Kind::Impulse))
            D::FileBinding::bindImpulse(member, contents);
        else
            D::FileBinding::bindAudio(member, contents ? contents->samples.get() : nullptr);
    }
    // Every value into its Param member, marked changed where it is (`all`:
    // everywhere).
    void load(const ParamValues& v, bool all) {
        const bool initial = all || v.initial();
        for (size_t i = 0; i < params_.size(); ++i)
            if (S::Param* p = params_[i]; p && !table_.at(i).isOutput())
                D::ParamBinding::setValue(*p, v.atIndex(i), initial || v.changed(table_.at(i).id));
    }

    // Main thread, while it does not play. Leaves what the script's prepare()
    // leaves in a new instance, and keeps a copy for reset() to return to:
    // prepare() runs on a new struct, so nothing an earlier one left can reach
    // it, or not at all where it would find all it can read as it was. Only a
    // script that asks for its Shared members back sees that it has played, and
    // its prepare() runs each time: what it makes of them is kept as well.
    // `voices`: how many an instrument has (0: not an instrument).
    void prepare(const ProcessSetup& setup, const ParamValues& v, int voices,
                 D::TraceLog* trace = nullptr) {
        // A trace records what prepare() traces too.
        if (!trace && preparedFor(setup, v)) {
            reset();
            load(v, true);
            return;
        }
        std::vector<unsigned char> shown;
        if (reset_) {
            if (channel_) shown = channel_->copy(self_);
            make();
        }
        prepared_ = run(setup, v, voices, trace, shown);
        keep();
        setup_ = setup;
        values_.clear();
        for (size_t i : read_) values_.push_back(v.atIndex(i));
    }
    // Audio thread: back to what prepare() left.
    void reset() {
        if (reset_) program_->copyAudioState(self_, reset_);
    }
    const Prepared& prepared() const { return prepared_; }

  private:
    // Whether prepare() would find all it can read as it was the last time.
    bool preparedFor(const ProcessSetup& setup, const ParamValues& v) const {
        if (!reset_ || prepared_.asksShared || !(setup == setup_)) return false;
        for (size_t k = 0; k < read_.size(); ++k) {
            const double now = v.atIndex(read_[k]);
            if (std::memcmp(&now, &values_[k], sizeof now) != 0) return false;
        }
        return true;
    }
    // The hook, on a struct just made and against a record of its own: the
    // setup, no routes, and voices that only count.
    Prepared run(const ProcessSetup& setup, const ParamValues& v, int voices, D::TraceLog* trace,
                 const std::vector<unsigned char>& shown) {
        load(v, true);
        Prepared left;
        PreparingBank bank(voices, left.voices);
        SharedBefore before(channel_.get(), shown, self_);
        D::Instance own;
        own.sampleRate = setup.sampleRate;
        own.maxBlockSize = setup.maxBlockSize;
        own.channels = setup.channels;
        own.offline = setup.offline;
        own.budget = std::int64_t{1} << 40;
        own.trace.store(trace, std::memory_order_relaxed);
        own.shared = &before;
        if (voices > 0) own.voices = &bank;
        if (auto hook = program_->prepare()) {
            D::Instance::bind(*static_cast<S::Plugin*>(self_), &own);
            const D::Preparing preparing(own);
            hook(&own, self_);
        }
        D::Instance::bind(*static_cast<S::Plugin*>(self_), instance_);
        left.latency = own.latency;
        left.tail = own.tail;
        left.settling = own.settling;
        left.status = Observations::of(own.status);
        left.memoryRefused = own.status.memoryRefused.load(std::memory_order_relaxed);
        left.asksShared = before.asked;
        return left;
    }
    // The copy reset() returns to: the struct as it is now.
    void keep() {
        if (!reset_) {
            reset_ = program_->create();
            // The record, whether or not the copy carries it.
            D::Instance::bind(*static_cast<S::Plugin*>(reset_), instance_);
        }
        // Around the copy alone: copies the script's prepare() made keep
        // their storage.
        D::PristineCopy kept;
        program_->copyAudioState(reset_, self_);
        prepared_.longest = kept.longest;
    }
    // A new struct in place of the last, and where its members are.
    void make() {
        if (self_) program_->destroy(self_);
        self_ = program_->create();
        auto* base = static_cast<unsigned char*>(self_);
        D::Instance::bind(*static_cast<S::Plugin*>(self_), instance_);
        params_.assign(table_.count(), nullptr);
        for (const D::ParamModel& m : program_->params()) {
            const int i = table_.indexOf(m.id);
            if (i < 0) continue;
            auto* p = reinterpret_cast<S::Param*>(base + m.offset);
            params_[static_cast<size_t>(i)] = p;
            D::ParamBinding::setSlot(*p, i);  // forVoice() finds its modulation by it
            const ParamDef& def = table_.at(static_cast<size_t>(i));
            D::ParamBinding::setRange(*p, def.min, def.is(pflag::kOffAtMin));
            D::ParamBinding::setReported(*p, def.def);  // until the script sets it
        }
        files_.assign(properties_.count(), -1);
        for (const D::FileModel& m : program_->files())
            if (const int i = properties_.indexOf(m.id); i >= 0)
                files_[static_cast<size_t>(i)] = m.offset;
        sources_.clear();
        for (const D::SourceModel& s : program_->sources())
            sources_.push_back(reinterpret_cast<const S::Source*>(base + s.offset));
    }

    std::shared_ptr<const D::Code> program_;
    const ParamTable& table_;
    const PropertyList& properties_;
    D::Instance* instance_;  // the runtime record its code plays with
    void* self_ = nullptr;
    void* reset_ = nullptr;  // from the first prepare() on
    std::vector<S::Param*> params_;
    std::vector<const S::Source*> sources_;
    std::vector<int> files_;  // each file property's member offset, or -1
    std::shared_ptr<SharedChannel> channel_;
    // The last prepare(): what it left, and what it was given.
    Prepared prepared_;
    ProcessSetup setup_;
    std::vector<size_t> read_;    // the parameters it may read, by table index
    std::vector<double> values_;  // theirs
};

}  // namespace supple::suite
