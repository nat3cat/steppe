// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack module that plays a plug-in.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "playback/plan.h"
#include "supple/rack/host_modules.h"

namespace supple::engine::detail {

// A plugin module (rack.md#plug-ins): its plug-in, a stage of the rack node, runs
// on the rack's grid. Audio in_l/in_r (R normalled to L) to out_l/out_r, a key
// at key_l/key_r likewise, a plug-in's further channels one voice each in
// in_more, key_more and out_more; poly pitch and gate cables play notes to an
// instrument (velocity 0..1).
// How many cables go into the parameters of one plug-in (rack.md#plug-ins): more than anybody
// patches, and few enough that a grid point at which all of them move still fits into what a bridge
// carries, with every voice's notes (Instance::kBridgeBlockEvents).
inline constexpr std::size_t kPluginCables = 1024;
// Its ports for the channels past the pair and for the key, after the others (pluginModuleType).
// The key's come last: a bypassed module passes its first inputs on.
inline constexpr int kMoreInput = 6, kMoreOutput = 2;
inline constexpr int kKeyLeft = 7, kKeyRight = 8, kMoreKey = 9;
// The plugin module's own switch (music-racks.md#play-a-voice-note-by-note).
inline constexpr std::string_view kPerVoiceKey = "per_voice";
inline constexpr int kPerVoiceParam = 0;
// Its note ids: below the engine's routed and bus ids (plan.h).
inline constexpr std::int32_t kPluginNoteIds = 1 << 30;

// A plug-in's parameters, in the order of their ids: where in ModMemory each one is.
struct ModTargets {
    std::vector<std::uint32_t> ids;
    bool voices = false;  // a voice can have its own amount of some of them
    bool operator==(const ModTargets&) const = default;
};

// A cable into a plug-in's parameter: the CLAP parameter, where it is in ModTargets, and the scale
// from what the cable carries, -1..1, to the parameter's CLAP range. The module reads it by its
// place in PluginBinding::mods (rack::HostContext::own).
struct PluginMod {
    std::uint32_t param = 0;
    int target = 0;
    double scale = 0;
    // CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID: per voice, each voice's amount
    // (music-racks.md#play-a-voice-note-by-note); otherwise the first voice's, for the plug-in.
    bool perNote = false;
    // A parameter without modulation of its own (every VST3's): its envelope's lane, by its index
    // in Stage::lanes, sends its value with the first voice's amount added. -1 while no active
    // envelope plays it: the cable is not heard.
    bool envelope = false;
    model::Id cable{};
    int lane = -1;
};

// The amounts that a plugin module has sent to its plug-in's parameters: those of the whole
// plug-in, and those of each voice. It has a place for every parameter, so that one whose cables
// are gone is told 0 whatever is patched next. Made on the main thread, with the first plan that
// has cables into parameters, and handed to the module with it (PluginModule::takeMemory).
class ModMemory {
  public:
    static constexpr int kPlugin = 0;  // whose amounts: the plug-in's, or voice c's at 1 + c

    ModMemory() = default;
    explicit ModMemory(std::shared_ptr<const ModTargets> targets);
    const std::shared_ptr<const ModTargets>& targets() const { return targets_; }

    // What the cables want, one after another: several may move one parameter.
    void want(int target, double amount) SUPPLE_RT;
    // Brings what `whose` was sent to what is wanted, and forgets that. First 0, once, to every
    // parameter that nothing moves any more, then each of `order` that changed. A parameter not
    // sent yet stands at `unmoved`. `send(param, amount)` is false when there was no room; that
    // amount is tried again at the next update.
    template <class Send>
    void update(int whose, std::span<const int> order, double unmoved, Send&& send) SUPPLE_RT {
        if (whose > voices_) return;
        double* const sent = sent_.data() + at(whose) * size();
        for (const int k : active_)
            if (!wanted_[at(k)].asked && !untold(sent[at(k)]) && send(targets_->ids[at(k)], 0.0))
                sent[at(k)] = kUntold;
        for (const int k : order) {
            const Wanted& want = wanted_[at(k)];
            if (!want.asked) continue;
            const double was = untold(sent[at(k)]) ? unmoved : sent[at(k)];
            if (was != want.amount && send(targets_->ids[at(k)], want.amount))
                sent[at(k)] = want.amount;
        }
        for (const int k : active_) wanted_[at(k)] = {};
    }
    // The plug-in did not get what `whose` was sent last: all of it is sent again.
    void resend(int whose) SUPPLE_RT;
    // `whose` has been sent nothing: a new note, or a plug-in that has forgotten.
    void clear(int whose) SUPPLE_RT;
    // Takes over what `before` holds, of the parameters that are still there. Then only those are
    // gone through that were sent something, or are asked for again.
    void carry(ModMemory& before) SUPPLE_RT;
    void settle() SUPPLE_RT;

    static constexpr double kUnsent = std::numeric_limits<double>::quiet_NaN();

  private:
    static constexpr double kUntold = std::numeric_limits<double>::infinity();
    static bool untold(double amount) SUPPLE_RT { return amount == kUntold; }
    static std::size_t at(int k) SUPPLE_RT { return static_cast<std::size_t>(k); }
    std::size_t size() const SUPPLE_RT { return wanted_.size(); }

    struct Wanted {
        double amount = 0;
        bool asked = false;
    };
    std::shared_ptr<const ModTargets> targets_;
    int voices_ = -1;           // the last that has amounts of its own: -1 without targets
    std::vector<double> sent_;  // by whose, then by target
    std::vector<Wanted> wanted_;
    std::vector<int> active_;  // the targets that were sent something or asked for; room for all
    std::vector<char> listed_;
};

class PluginModule;

// What one plan gives a plugin module: module instances outlive plans (the
// rack pool keeps them), so a plan's stage, buffers and modulation live
// here, in the plan, and the audio thread attaches them every block.
struct PluginBinding {
    PluginModule* module = nullptr;
    int stage = -1;  // in Node::rackStages; -1: no plug-in (silent)
    Stereo io;
    // What in_more brings and out_more takes, as many as the plug-in has and a cable is there for.
    std::vector<std::vector<float>> more;
    ChainAudio audio() SUPPLE_RT { return {io, more}; }
    // Where a new plan has the plug-in start again, or has another in its place, the step that this
    // leaves in each of its channels is taken off here (carryRackOuts).
    std::vector<RestartTail> steps;
    std::vector<PluginMod> mods;  // at most kPluginCables
    std::vector<int> order;       // the targets of those without an envelope, each once
    std::size_t perNote = 0;      // how many of `order` a voice can have its own amount of
    // Of `mods`, and the memory for them unless the module has it already.
    std::shared_ptr<const ModTargets> targets;
    std::unique_ptr<ModMemory> memory;
    std::string cables;  // those cables as the model has them, for InstancePool::modulationDisabled
};

class PluginModule final : public rack::HostModule {
  public:
    void process(const rack::HostContext& ctx) SUPPLE_RT override;
    // Set by processRack for each block (audio thread).
    Plan* plan = nullptr;
    Node* node = nullptr;
    PluginBinding* binding = nullptr;
    const host::Transport* transport = nullptr;
    const void* self = nullptr;
    std::int64_t pos = 0;  // the host block's plan sample
    bool failed = false;
    // Main thread: the parameters of `plugin` for a plan's binding, with memory for them unless the
    // module has it by now.
    void giveTargets(const host::Instance& plugin, PluginBinding& to);

  private:
    struct Voice {
        bool high = false;
        bool pending = false;  // observed edge while the plug-in was unavailable
        int key = -1;
        // Per voice (music-racks.md#play-a-voice-note-by-note): the note id of the sounding
        // note (-1: none, or a legacy keyed note), and what it was last sent:
        // its tuning and its pressure. (Its amounts are in memory_.)
        std::int32_t noteId = -1;
        double tuning = 0, pressure = 0;
        // This note was sent a pressure (so a skipped block resends it, and
        // its cable going sends 0).
        bool pressed = false;
    };
    // The module's jacks and its plug-in's stage, for one call.
    struct Block {
        const rack::HostContext& ctx;
        Stage& stage;
        const script::Input &left, &right, &pitch, &gate, &velocity, &pressure, &more;
        const script::Input &keyLeft, &keyRight, &moreKey;
        // A call starts on a point of the rack's grid at the same frames
        // whatever the host's block size: where modulation is read.
        bool onGrid;
    };

    void readAudio(const Block& b) SUPPLE_RT;
    void writeAudio(const Block& b) SUPPLE_RT;
    static void writeSilence(const rack::HostContext& ctx) SUPPLE_RT;
    bool available(const Stage& stage) const SUPPLE_RT;
    void watchGates(const Block& b) SUPPLE_RT;
    void startOver(const Block& b) SUPPLE_RT;
    void adoptAddressing(const Block& b) SUPPLE_RT;
    void takeMemory() SUPPLE_RT;
    void playGates(const Block& b) SUPPLE_RT;
    void strike(Voice& v, int c, int frame, const Block& b) SUPPLE_RT;
    void release(Voice& v, int frame, Stage& stage) SUPPLE_RT;
    bool sendVoice(Voice& v, int c, int frame, const Block& b) SUPPLE_RT;
    void want(const Block& b, bool perNote, int frame, int c) SUPPLE_RT;
    void sendModulation(const Block& b) SUPPLE_RT;
    void moveLanes(const Block& b) SUPPLE_RT;
    bool run(const Block& b) SUPPLE_RT;
    void settle(const Stage& stage) SUPPLE_RT;
    void forget() SUPPLE_RT;

    std::array<Voice, rack::kChannels> voices_{};
    std::int32_t nextNoteId_ = 0;  // wraps below kPluginNoteIds
    // The addressing in force (music-racks.md#play-a-voice-note-by-note, "Switching while notes
    // sound"): each voice's modulation, tuning and pressure by note id, or
    // by key and for the plug-in as a whole.
    bool perVoice_ = false;
    // The voice that is told its amounts first: the one that found no room at the last grid point,
    // so that each gets its turn when more of them move than a block carries.
    int firstVoice_ = 0;
    ModMemory memory_;
    std::uint64_t memoryFor_ = 0;  // the plan it was last looked at for (Plan::generation)
    bool modulated_ = false;       // this block: the binding's cables can be played
    std::atomic<const ModTargets*> held_{nullptr};  // memory_'s, for the main thread
    std::shared_ptr<const ModTargets> targets_;     // main thread: the last given
    // The plug-in that heard the notes and modulation above, and how often it
    // had been reset and activated: one that was since has forgotten them.
    const host::Instance* heard_ = nullptr;
    std::uint32_t heardResets_ = 0, heardActivations_ = 0;
};

}  // namespace supple::engine::detail
