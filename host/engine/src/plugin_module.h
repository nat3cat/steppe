// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack module that plays a plug-in.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "plan.h"
#include "supple/rack/host_modules.h"

namespace supple::engine::detail {

// A plugin module (rack.md §5): its plug-in, a stage of the rack node, runs
// on the rack's grid. Audio in_l/in_r (R normalled to L) to out_l/out_r;
// poly pitch and gate cables play notes to an instrument (velocity 0..1).
// A plugin module's hidden knobs mod_1..mod_16: each cable into one of its
// plug-in's parameters moves one (rack.md §6).
inline constexpr int kPluginMods = 16;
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
};

class PluginModule;

// What one plan gives a plugin module: module instances outlive plans (the
// rack pool keeps them), so a plan's stage, buffers and modulation live
// here, in the plan, and the audio thread attaches them every block.
struct PluginBinding {
    PluginModule* module = nullptr;
    int stage = -1;  // in Node::rackStages; -1: no plug-in (silent)
    Stereo io;
    std::array<PluginMod, kPluginMods> mods{};
    int modCount = 0;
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
        // its tuning, its pressure and each slot's amount (NaN: unsent).
        std::int32_t noteId = -1;
        double tuning = 0, pressure = 0;
        // This note was sent a pressure (so a skipped block resends it, and
        // its cable going sends 0).
        bool pressed = false;
        struct Amount {
            std::uint32_t param = 0;
            double amount = 0;
        };
        std::array<Amount, kPluginMods> amounts{};
        int amountCount = 0;
    };
    std::array<Voice, rack::kChannels> voices_{};
    std::int32_t nextNoteId_ = 0;  // wraps below kPluginNoteIds
    // The addressing in force (music-racks.md#play-a-voice-note-by-note, "Switching while notes
    // sound"): the per_voice knob is adopted at a grid point while no voice
    // holds a key, or when the plug-in starts over, so a held note never
    // changes how its pressure and modulation reach it.
    bool perVoice_ = false;
    // Voice c's pressure (by key when not per voice; 0 once its cable goes)
    // and, per voice, its tuning and per-note amounts, each sent at `time`
    // when it changed from what the voice last heard; values read at
    // `frame`. A full block keeps what it could not send for the next grid
    // point.
    void sendVoice(Voice& v, int c, std::uint32_t time, int frame, bool perVoice,
                   const rack::Instance& in, const script::Input& pitch,
                   const script::Input& pressure, Stage& st) SUPPLE_RT;
    // The modulation last sent to the plug-in, by parameter: a parameter whose
    // cables go is set back to 0 once.
    struct Sent {
        std::uint32_t param = 0;
        double amount = 0;
    };
    std::array<Sent, kPluginMods> sent_{};
    int sentCount_ = 0;
    // The plug-in that heard the notes and modulation above, and its reset()
    // count: a replaced or reset plug-in has forgotten them.
    const host::Instance* heard_ = nullptr;
    std::uint32_t heardResets_ = 0;
};

}  // namespace supple::engine::detail
