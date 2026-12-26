// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack module that plays a plug-in.
#pragma once

#include <array>
#include <cstdint>
#include <limits>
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
// A plugin module's hidden knobs mod_1..mod_32: each cable into one of its
// plug-in's parameters moves one (rack.md#plug-ins). With every voice's own
// amounts for all of them, twice over in a grid interval, a block's events
// still fit what a bridge carries (Instance::kBridgeBlockEvents).
inline constexpr int kPluginMods = 32;
// Its ports for the channels past the pair and for the key, after the others (pluginModuleType).
// The key's come last: a bypassed module passes its first inputs on.
inline constexpr int kMoreInput = 6, kMoreOutput = 2;
inline constexpr int kKeyLeft = 7, kKeyRight = 8, kMoreKey = 9;
// The plugin module's own switch, after its mod_N knobs (music-racks.md#play-a-voice-note-by-note).
inline constexpr std::string_view kPerVoiceKey = "per_voice";
inline constexpr int kPerVoiceParam = kPluginMods;
// Its note ids: below the engine's routed and bus ids (plan.h).
inline constexpr std::int32_t kPluginNoteIds = 1 << 30;

// A cable into a plug-in's parameter: its slot (mod_<slot + 1>), the CLAP
// parameter, and the scale from the slot's -1..1 to the parameter's CLAP range.
struct PluginMod {
    int slot = 0;
    std::uint32_t param = 0;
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
    std::array<PluginMod, kPluginMods> mods{};
    int modCount = 0;
    std::string cables;  // those cables as the model has them, for InstancePool::modulationDisabled
};

// The modulation of a plug-in's parameters, for the whole plug-in or for one
// of its voices: what its cables ask for, or what was last sent.
class ModAmounts {
  public:
    // Moves `param` by a further `amount`: several cables may move one.
    void add(std::uint32_t param, double amount) SUPPLE_RT {
        if (Amount* a = find(param))
            a->amount += amount;
        else if (count_ < kPluginMods)
            amounts_[static_cast<std::size_t>(count_++)] = {param, amount};
    }
    // Brings what was sent to `wanted`: 0, once, to a parameter no cable
    // moves any more, then every amount that changed. A parameter not sent
    // yet stands at `unmoved`. `send(param, amount)` is false when there was
    // no room; that amount is tried again at the next update.
    template <class Send>
    void update(const ModAmounts& wanted, double unmoved, Send&& send) SUPPLE_RT {
        for (int k = 0; k < count_;) {
            Amount& sent = amounts_[static_cast<std::size_t>(k)];
            if (wanted.find(sent.param) || !send(sent.param, 0.0))
                ++k;
            else
                sent = amounts_[static_cast<std::size_t>(--count_)];
        }
        for (int k = 0; k < wanted.count_; ++k) {
            const Amount& want = wanted.amounts_[static_cast<std::size_t>(k)];
            Amount* sent = find(want.param);
            if ((sent ? sent->amount : unmoved) == want.amount) continue;
            if ((!sent && count_ == kPluginMods) || !send(want.param, want.amount)) continue;
            if (!sent) sent = &amounts_[static_cast<std::size_t>(count_++)];
            *sent = want;
        }
    }
    // The plug-in did not get what was sent last: all of it is sent again.
    void resend() SUPPLE_RT {
        for (Amount& a : amounts_) a.amount = kUnsent;
    }
    static constexpr double kUnsent = std::numeric_limits<double>::quiet_NaN();

  private:
    struct Amount {
        std::uint32_t param = 0;
        double amount = 0;
    };
    const Amount* find(std::uint32_t param) const SUPPLE_RT {
        for (int k = 0; k < count_; ++k)
            if (amounts_[static_cast<std::size_t>(k)].param == param)
                return &amounts_[static_cast<std::size_t>(k)];
        return nullptr;
    }
    Amount* find(std::uint32_t param) SUPPLE_RT {
        return const_cast<Amount*>(std::as_const(*this).find(param));
    }
    std::array<Amount, kPluginMods> amounts_{};
    int count_ = 0;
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

  private:
    struct Voice {
        bool high = false;
        bool pending = false;  // observed edge while the plug-in was unavailable
        int key = -1;
        // Per voice (music-racks.md#play-a-voice-note-by-note): the note id of the sounding
        // note (-1: none, or a legacy keyed note), and what it was last sent:
        // its tuning, its pressure and its amounts.
        std::int32_t noteId = -1;
        double tuning = 0, pressure = 0;
        // This note was sent a pressure (so a skipped block resends it, and
        // its cable going sends 0).
        bool pressed = false;
        ModAmounts amounts{};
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
    void playGates(const Block& b) SUPPLE_RT;
    void strike(Voice& v, int c, int frame, const Block& b) SUPPLE_RT;
    void release(Voice& v, int frame, Stage& stage) SUPPLE_RT;
    void sendVoice(Voice& v, int c, int frame, const Block& b) SUPPLE_RT;
    ModAmounts wanted(const Block& b, bool perNote, int frame, int c) const SUPPLE_RT;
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
    ModAmounts sent_;  // to the plug-in as a whole
    // The plug-in that heard the notes and modulation above, and its reset()
    // count: a replaced or reset plug-in has forgotten them.
    const host::Instance* heard_ = nullptr;
    std::uint32_t heardResets_ = 0;
};

}  // namespace supple::engine::detail
