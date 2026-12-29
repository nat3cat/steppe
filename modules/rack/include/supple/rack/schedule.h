// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A compiled rack (ADR-0062, docs/specs/rack.md#running): the modules in
// the order they run, feedback groups that run frame by frame, the cables'
// buffers and sums, and the cables into parameters. Built on the main
// thread from a Patch the host compiles from its session; immutable after,
// and processed by one audio thread at a time.
//
// process() splits the host's frames on a 32-frame grid of the timeline
// position, so a rack renders the same whatever the host's block: every
// value a module sees is sampled on that grid.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "supple/base/rt.h"
#include "supple/rack/instance.h"

namespace supple::rack {

// The host's automation of one parameter: its value (physical units) at a
// timeline position, or NaN while the knob itself is to play. Called once per
// grid block, positions rising except after a locate.
class ParamCurve {
  public:
    virtual double at(std::int64_t position) SUPPLE_RT = 0;

  protected:
    ~ParamCurve() = default;
};

// The host's timeline: the transport at a grid block's start.
class Clock {
  public:
    virtual script::Transport transport(std::int64_t position) SUPPLE_RT = 0;
    // The transport at a call's start as a module's transport() reads it,
    // computed as it always was, so saved module source plays to the bit as
    // before (transport() may round differently in the last bit from
    // gridTransport() at the same position).
    virtual script::Transport callTransport(std::int64_t position) SUPPLE_RT {
        return transport(position);
    }

  protected:
    ~Clock() = default;
};

// What a schedule is built from. Modules in the session's id order (the
// order the feedback rule and ties follow).
struct Patch {
    struct Module {
        std::uint32_t id = 0;          // the session's (mo_N: N)
        Instance* instance = nullptr;  // null: its type is missing (silent)
        bool bypass = false;
        std::vector<std::pair<int, ParamCurve*>> automation;  // (parameter, curve)
    };
    struct Cable {
        int from = 0, output = 0;  // module index, output index
        int to = 0;                // module index
        bool param = false;        // into a parameter, else an input
        int index = 0;             // the parameter's or the input's
        double amount = 1.0;       // a parameter's: at a value of 1, its modulation unit
        // Into something that a host module moves itself: `index` is what it reads it by
        // (HostContext::own).
        bool own = false;
        std::uint64_t id = 0;  // the caller's, which nothing here reads
    };
    std::vector<Module> modules;
    std::vector<Cable> cables;
};

class Schedule {
  public:
    // Checks indices; refuses a cable into a toggle or out of range.
    static std::unique_ptr<Schedule> build(Patch patch, std::string* error = nullptr);
    ~Schedule();

    // Takes over what the cables of the schedule this one follows still hold, by
    // module id and output: the last frame of those that close a loop. Audio thread.
    void carry(Schedule& previous) SUPPLE_RT;

    // `frames` frames whose first is at timeline `position`.
    void process(std::int64_t position, int frames, Clock& clock) SUPPLE_RT;
    // Back to how build() left it, on the audio thread and without
    // allocating: feedback cables carry nothing yet, outputs are silent and
    // the next block samples automation afresh. A locate's fresh start, with
    // the modules' Instance::restart(); a loop wrap keeps both.
    void restart() SUPPLE_RT;
    // The song jumps or stops under a rack that sounds on. What keeps time with
    // it has its Reset raised in a frame of its own, in which the song stands and
    // its Clock is low, so it plays its first step with the next tick and keeps
    // what was played into it; one whose Reset plays at once begins afresh. Its
    // gates close at once. Its other outputs stay as they were until that tick,
    // under what rings out. It is a module with a Clock
    // and a Reset gate and no audio output, whose Clock the Transport reaches or,
    // without a cable, that counts the song's steps (StepClock). Audio thread.
    void rewind() SUPPLE_RT;

    const Patch& patch() const { return patch_; }
    // Whether a cable carries the previous frame (it closes a loop).
    bool feedback(std::size_t cable) const { return feedback_[cable]; }
    // The order modules run in (indices), feedback groups bracketed by
    // group().
    struct Step {
        std::vector<int> modules;  // one, or a feedback group (runOrder)
        bool group = false;
    };
    const std::vector<Step>& steps() const { return steps_; }
    // An output's buffer and channels after the last block (tests, probes):
    // channel c's frames at outputs(m, o) + c * kGrid.
    const double* output(int module, int output) const;
    int outputChannels(int module, int output) const;
    // HostContext::own, at a frame of the grid block that `module` is run in.
    double own(int module, int index, int frame, int channel) const SUPPLE_RT;

  private:
    Schedule() = default;
    struct Source {
        int cable = 0;
        int module = 0, output = 0;
        bool feedback = false;
        double amount = 1.0;
    };
    struct InputPlan {
        std::vector<Source> sources;
        bool direct = false;  // one forward cable: read its buffer in place
        std::vector<double> normal, sum;
    };
    struct ParamPlan {
        std::vector<Source> sources;
        double* modulation = nullptr;
        int channels = 0;  // of `modulation`, this block
        bool octaves = false;
        double scale = 1.0, low = 0.0, high = 1.0;
    };
    struct ModulePlan {
        Instance* instance = nullptr;
        bool bypass = false;
        std::vector<InputPlan> inputs;
        std::vector<double> automated;             // NaN reads the knob
        std::vector<ParamPlan> params;             // only for modules with parameter cables
        std::vector<Source> own;                   // by Patch::Cable::index; cable < 0: none
        std::vector<std::vector<double>> outputs;  // kPortFrames each
        std::vector<int> channels;                 // per output
        std::vector<int> lastChannels;             // zeroed last block
        std::vector<std::pair<int, ParamCurve*>> automation;
        std::vector<char> passed;  // bypass: inputs already passed through
        // Of a module that may keep time with the song: its Clock and Reset, and
        // whether the Transport reaches that Clock.
        int clock = -1, reset = -1;
        bool driven = false;
        // From rewind() on until its first step: every output's channels as
        // rewind() found them, and as they are while the module waits.
        bool waits = false, rewound = false;  // `rewound`: for one frame
        std::vector<double> held, idle;
        std::vector<int> heldChannels;
    };
    void beginBlock(ModulePlan& m, std::int64_t grid, int frames, bool sampleAutomation) SUPPLE_RT;
    // `reset`: what the Reset carries in a frame of rewind(), with the Clock low.
    void run(ModulePlan& m, int f0, int n, const HostContext& ctx,
             const double* reset = nullptr) SUPPLE_RT;
    // Parameters' views of all `n` frames, after a feedback group's frame by frame run.
    void bindWholeBlock(ModulePlan& m, int n) SUPPLE_RT;
    // Finds what rewind() is for; `next` holds the modules each one feeds.
    void findTimekeepers(const std::vector<std::vector<int>>& next);
    // Every output's kChannels values in a frame, as a cable would read them.
    static void read(const ModulePlan& m, int frame, std::vector<double>& to) SUPPLE_RT;
    static bool gate(const ModulePlan& m, std::size_t output) SUPPLE_RT;
    // What a rewound module's outputs carry until its first step.
    void hold(ModulePlan& m, int f0, int n) SUPPLE_RT;
    double value(const Source& s, int c, int f) const SUPPLE_RT;
    int sourceChannels(const Source& s) const SUPPLE_RT;
    // What a cable that closes a loop has at the next block's first frame: the
    // last of the `frames` its output just played.
    void keep(std::size_t cable, const ModulePlan& from, std::size_t output, int frames) SUPPLE_RT;

    Patch patch_;
    std::vector<ModulePlan> modules_;
    std::vector<Step> steps_;
    std::vector<bool> feedback_;
    HostContext context_;  // the last block's
    // A feedback cable's source at the last frame of the previous block.
    std::vector<std::array<double, kChannels>> carry_;
    std::vector<int> carryChannels_;
    std::vector<double> zero_, spare_;
    std::int64_t expected_ = INT64_MIN;
    int lastFrames_ = 0;
};

}  // namespace supple::rack
