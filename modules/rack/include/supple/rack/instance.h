// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// One module running in a rack (ADR-0062): its state, which lives across
// schedule rebuilds, so adding a cable keeps an LFO's phase and a reverb's
// tail. A script module's struct, or a host module's object, with the
// parameters, inputs and outputs a schedule binds, the knob values the main
// thread sets, and the telemetry the window reads.
//
// Threads: made and destroyed on the main thread (they allocate); processed
// by one audio thread at a time (the host's executors hand a rack over
// between them); setParam() and readTelemetry() from the main thread at any
// time.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "supple/base/rt.h"
#include "supple/rack/module_type.h"
#include "supple/script_runtime.h"

namespace supple::rack {

inline constexpr int kGrid = 32;  // the rack's block: frames, on the timeline's grid
inline constexpr int kChannels = script::kMaxChannels;
inline constexpr int kPortFrames = kChannels * kGrid;  // a port's buffer

class Instance;
class Schedule;

// What a host module's process() is given for one grid block.
struct HostContext {
    Instance* instance = nullptr;
    int frames = 0;               // 1..32
    int offset = 0;               // of this block in the host's block
    std::int64_t position = 0;    // its first frame's timeline position
    script::Transport transport;  // at its start
    script::Transport grid;       // at its grid interval's start, with offset into it
    // What a cable into something of the host module's own carries (Patch::Cable::own), by its
    // index: its amount times the value of a channel at a frame, kept within -1 to 1. Read when
    // asked for, so that a module can have any number of them.
    double own(int index, int frame, int channel) const SUPPLE_RT;
    const Schedule* schedule = nullptr;
    int module = 0, first = 0;  // `first`: the block's first frame in the grid block
};

// A module the host implements in C++ (Out, In, Notes, Transport, Plugin):
// its ports and parameters are bound exactly as a script's, so it reads
// `in(k)[c][i]` and `param(i).at(i, c)` as a script would.
class HostModule {
  public:
    virtual ~HostModule() = default;
    // Main thread, once the instance exists.
    virtual void prepare(Instance& instance) { (void)instance; }
    // Back to how prepare() left it, on the audio thread (Instance::restart).
    // A module whose state is only its bindings keeps the default.
    virtual void restart(Instance& instance) SUPPLE_RT { (void)instance; }
    // The song jumps or stops, and the module plays on (Schedule::rewind).
    virtual void rewind() SUPPLE_RT {}
    virtual void process(const HostContext& ctx) SUPPLE_RT = 0;
};

// What the window shows of a module, as of one moment.
struct Telemetry {
    std::vector<double> outputs;         // each output's last value, channel 0
    std::vector<float> peaks;            // its peak |x|, channel 0, since the last
    std::vector<std::uint8_t> channels;  // its channels
    std::vector<double> params;          // each parameter's value with its cables, physical
    std::vector<std::uint8_t> shared;    // the Shared members' bytes, in declaration order
    std::uint64_t serial = 0;            // grows with each publication
};

class Instance {
  public:
    struct Setup {
        double sampleRate = 48000.0;
        int seed = 0;
        bool offline = false;
    };
    // A script module's instance: made, its parameters at their defaults,
    // prepared. Main thread.
    static std::unique_ptr<Instance> make(std::shared_ptr<const ModuleType> type,
                                          const Setup& setup);
    // A host module's.
    static std::unique_ptr<Instance> make(std::shared_ptr<const ModuleType> type,
                                          std::unique_ptr<HostModule> host, const Setup& setup);
    ~Instance();
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    const ModuleType& type() const { return *type_; }
    HostModule* host() const { return host_.get(); }
    const Setup& setup() const { return setup_; }

    // Executor ownership across schedules/plans. Only the owner may bind or
    // process this instance; helpers borrow its token for a joined job.
    const void* owner() const SUPPLE_RT { return owner_.load(std::memory_order_acquire); }
    bool claimOwner(const void* owner) SUPPLE_RT {
        const void* expected = nullptr;
        return owner_.compare_exchange_strong(expected, owner, std::memory_order_acq_rel);
    }
    // Only the owning executor releases, after its last joined access.
    void releaseOwner() SUPPLE_RT { owner_.store(nullptr, std::memory_order_release); }

    // A knob's value in physical units (a percent as 30, a choice its
    // index), kept to its range. Main thread; heard from the next block.
    void setParam(int index, double physical);
    double param(int index) const;  // what setParam() last gave

    // The newest telemetry, if newer than `out` (by serial). Main thread.
    bool readTelemetry(Telemetry& out) const;
    // Whether anyone reads detailed telemetry: off skips its triple-buffer
    // publications. Output levels are independent of this subscription.
    void watch(bool on) { watched_.store(on, std::memory_order_relaxed); }

    // Latest processed block's peak |sample| across all channels, published
    // even when watch() is off. Main thread, no consumption; invalid index: 0.
    float outputLevel(int output) const;

    // Fixed per-output latency in samples reported during prepare(). Main thread.
    std::int64_t outputLatency(int output) const;
    const std::vector<std::int64_t>& outputLatencies() const { return outputLatencies_; }

    // What the module's code found wrong while it ran (budget, indices).
    const sd::Status& status() const { return record_.status; }
    // Back to how prepare() left it: a fresh start. Main thread, while no
    // executor processes it.
    void reset();
    // The same fresh start on the audio thread, by the owning executor: a
    // locate's. The module plays on as a new instance would, its knobs, the
    // schedule's bindings and its status kept. Never allocates: prepare()
    // keeps a copy of the struct as it left it, which this copies back in
    // place.
    void restart() SUPPLE_RT;

    // --- the schedule's (audio thread) ----------------------------------------
    script::Param& paramMember(int i) const { return *params_[static_cast<std::size_t>(i)].member; }
    script::Input& inputMember(int k) const { return *inputs_[static_cast<std::size_t>(k)]; }
    script::Output& outputMember(int k) const { return *outputs_[static_cast<std::size_t>(k)]; }
    sd::Instance& record() { return record_; }
    void* self() const { return self_; }

    // Slot targets or automation in physical units. A steady knob has no
    // glide buffer bound and Param::at() reads its scalar value directly.
    bool beginParams(const std::vector<double>& automation, int frames) SUPPLE_RT;
    void bindGlides(int offset, int frames) SUPPLE_RT;
    // Telemetry at the end of a block.
    void observe(int frames) SUPPLE_RT;
    void publish(int frames) SUPPLE_RT;
    bool watched() const { return watched_.load(std::memory_order_relaxed); }

  private:
    friend class Schedule;
    // Schedule::build, on the main thread. Keep each cable buffer with the
    // instance, so a binding stays valid when the old schedule is retired.
    double* prepareModulation(std::size_t i);
    Instance() = default;
    void initialize();
    void bindMembers();
    void prepare();

    std::shared_ptr<const ModuleType> type_;
    std::unique_ptr<HostModule> host_;
    Setup setup_;
    std::atomic<const void*> owner_{nullptr};
    sd::Instance record_;
    void* self_ = nullptr;  // a script's struct
    // The struct as prepare() left it, and what restart() keeps of the
    // current one while it copies that back: the members' bindings.
    void* pristine_ = nullptr;
    int pristineTail_ = sd::Instance::kInfoTail;
    std::vector<script::Param> heldParams_;
    std::vector<script::Input> heldInputs_;
    std::vector<script::Output> heldOutputs_;
    struct ParamState {
        script::Param* member = nullptr;
        double scale = 1.0, value = 0.0, smoothed = 0.0, coefficient = 0.0;
        bool moving = false;
        std::unique_ptr<double[]> glide, modulation;
        const double* ramp(int offset = 0) const { return moving ? glide.get() + offset : nullptr; }
    };
    std::vector<ParamState> params_;
    std::vector<script::Input*> inputs_;
    std::vector<script::Output*> outputs_;
    // A host module's own members.
    std::vector<std::unique_ptr<script::Param>> hostParams_;
    std::vector<std::unique_ptr<script::Input>> hostInputs_;
    std::vector<std::unique_ptr<script::Output>> hostOutputs_;

    std::unique_ptr<std::atomic<double>[]> targets_;  // physical
    bool first_ = true;
    bool modulated_ = false;  // last processed schedule had cables into knobs

    std::unique_ptr<std::atomic<float>[]> outputLevels_;  // sized in bindMembers()
    std::vector<std::int64_t> outputLatencies_;           // fixed at prepare()

    // Telemetry: a triple buffer, the audio side writing `back`.
    std::atomic<bool> watched_{false};
    std::array<Telemetry, 3> slots_;
    mutable std::atomic<int> middle_{1};  // index | 4 when fresh
    int back_ = 0;
    mutable int front_ = 2;
    std::vector<float> peaks_;
    std::uint64_t serial_ = 0;
    std::int64_t sinceFrames_ = 0;
};

}  // namespace supple::rack
