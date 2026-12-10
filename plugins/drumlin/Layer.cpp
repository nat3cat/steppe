// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Drumlin's layer (plugin/Layer.h): the suite's script layer plus the CLAP
// note-name extension (CLAP_EXT_NOTE_NAME), reporting the live MIDI note map
// for every active articulation from the plugin's current parameters.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "supple/suite/script_layer.h"

namespace {

struct ArtSpec {
    const char* key;
    const char* name;
    int defaultKey;
};

// Order matches artForKey() in script/drumlin.cpp so first-match resolution
// agrees between audio playback and CLAP_EXT_NOTE_NAME.
constexpr std::array<ArtSpec, 35> kArts = {{
    {"map_kick", "Kick (Hard)", 36},
    {"map_kick_round", "Kick (Round)", 35},
    {"map_snare", "Snare 1", 38},
    {"map_snare_ghost", "Snare 1 Ghost", 25},
    {"map_snare_stick", "Snare 1 Cross-Stick", 37},
    {"map_snare_off", "Snare 1 Wires Off", 27},
    {"map_snare2", "Snare 2", 40},
    {"map_snare2_ghost", "Snare 2 Ghost", 28},
    {"map_snare2_off", "Snare 2 Wires Off", 29},
    {"map_tom_floor", "Floor Tom", 41},
    {"map_tom_low", "Low Tom", 45},
    {"map_tom_mid", "Mid Tom", 47},
    {"map_tom_high", "High Tom", 50},
    {"map_hat_closed", "Hi-Hat Closed", 42},
    {"map_hat_half", "Hi-Hat Half Open", 26},
    {"map_hat_open", "Hi-Hat Open", 46},
    {"map_hat_chick", "Hi-Hat Chick", 44},
    {"map_hat_splash", "Hi-Hat Foot Splash", 24},
    {"map_ride", "Bright Ride", 51},
    {"map_ride_bell", "Bright Ride Bell", 53},
    {"map_ride2", "Dark Ride", 59},
    {"map_ride2_bell", "Dark Ride Bell", 30},
    {"map_ride2_edge", "Dark Ride Edge", 31},
    {"map_crash1", "Crash 1", 49},
    {"map_crash2", "Crash 2", 57},
    {"map_crash3", "Crash 3", 32},
    {"map_china1", "China 1", 52},
    {"map_china2", "China 2", 33},
    {"map_splash", "Splash", 55},
    {"map_bell", "Accent Bell", 34},
    {"map_cowbell", "Cowbell", 56},
    {"map_choke_ride", "Choke Rides", 21},
    {"map_choke_crash", "Choke Crashes", 22},
    {"map_choke_china", "Choke Chinas", 23},
    {"map_hat_tip", "Hi-Hat Tip", 54},
}};

struct MappedNote {
    int key = -1;
    const char* name = "";
    bool operator==(const MappedNote&) const = default;
};

class DrumlinLayer final : public supple::suite::ScriptLayer {
  public:
    explicit DrumlinLayer(supple::plugin::Instance& instance)
        : supple::suite::ScriptLayer(instance) {
        indexParams();
        lastNotified_ = computeNoteNames();
    }

    const void* extension(const char* id) override {
        if (std::strcmp(id, CLAP_EXT_NOTE_NAME) == 0) return &kNoteName;
        return ScriptLayer::extension(id);
    }

    void tick() override {
        ScriptLayer::tick();
        notifyIfChanged();
    }

    void redefined() override {
        ScriptLayer::redefined();
        indexParams();
        notifyIfChanged();
    }

    uint32_t noteNameCount() {
        cached_ = computeNoteNames();
        return static_cast<uint32_t>(cached_.size());
    }

    bool noteNameGet(uint32_t index, clap_note_name_t* out) const {
        if (!out || index >= cached_.size()) return false;
        const MappedNote& entry = cached_[index];
        std::snprintf(out->name, sizeof(out->name), "%s", entry.name);
        out->port = -1;
        out->key = static_cast<int16_t>(entry.key);
        out->channel = -1;
        return true;
    }

  private:
    void indexParams() {
        paramIndex_.fill(-1);
        const auto* c = codec();
        if (!c) return;
        const auto& params = c->meaning().params;
        for (size_t a = 0; a < kArts.size(); ++a) {
            for (size_t i = 0; i < params.size(); ++i) {
                if (params[i].key == kArts[a].key) {
                    paramIndex_[a] = static_cast<int>(i);
                    break;
                }
            }
        }
    }

    std::vector<MappedNote> computeNoteNames() {
        const supple::state::Snapshot snap = instance().snapshot();
        const supple::ParamTable& table = instance().currentDefinition()->params();
        std::array<int, kArts.size()> keys{};
        for (size_t a = 0; a < kArts.size(); ++a) {
            int k = kArts[a].defaultKey;
            const int idx = paramIndex_[a];
            if (idx >= 0 && static_cast<size_t>(idx) < snap.host.size() &&
                static_cast<size_t>(idx) < table.count()) {
                const double plain = supple::toPlain(table.at(static_cast<size_t>(idx)),
                                                     snap.host[static_cast<size_t>(idx)]);
                k = std::clamp(static_cast<int>(std::lround(plain)), -1, 127);
            }
            keys[a] = k;
        }

        std::array<bool, 128> claimed{};
        std::vector<MappedNote> out;
        out.reserve(kArts.size() + 3);
        for (size_t a = 0; a < kArts.size(); ++a) {
            const int k = keys[a];
            if (k < 0 || k > 127 || claimed[static_cast<size_t>(k)]) continue;
            claimed[static_cast<size_t>(k)] = true;
            out.push_back({k, kArts[a].name});
        }
        // GM compatibility aliases when unclaimed and primary is at its GM default.
        if (!claimed[39] && keys[5] == 27) {
            claimed[39] = true;
            out.push_back({39, "Snare 1 Wires Off"});
        }
        if (!claimed[43] && keys[9] == 41) {
            claimed[43] = true;
            out.push_back({43, "Floor Tom"});
        }
        if (!claimed[48] && keys[11] == 47) {
            claimed[48] = true;
            out.push_back({48, "Mid Tom"});
        }
        std::sort(out.begin(), out.end(),
                  [](const MappedNote& a, const MappedNote& b) { return a.key < b.key; });
        return out;
    }

    void notifyIfChanged() {
        std::vector<MappedNote> now = computeNoteNames();
        if (now == lastNotified_) return;
        lastNotified_ = std::move(now);
        const auto* host =
            static_cast<const clap_host_note_name_t*>(instance().hostExtension(CLAP_EXT_NOTE_NAME));
        if (host && host->changed) host->changed(instance().clapHost());
    }

    static DrumlinLayer* layerOf(const clap_plugin_t* plugin) {
        return dynamic_cast<DrumlinLayer*>(supple::plugin::Layer::of(plugin));
    }

    static const clap_plugin_note_name_t kNoteName;

    std::array<int, kArts.size()> paramIndex_{};
    std::vector<MappedNote> cached_;
    std::vector<MappedNote> lastNotified_;
};

const clap_plugin_note_name_t DrumlinLayer::kNoteName = {
    [](const clap_plugin_t* p) -> uint32_t {
        auto* l = layerOf(p);
        return l ? l->noteNameCount() : 0u;
    },
    [](const clap_plugin_t* p, uint32_t index, clap_note_name_t* out) -> bool {
        const auto* l = layerOf(p);
        return l && l->noteNameGet(index, out);
    },
};

}  // namespace

std::unique_ptr<supple::plugin::Layer> product::makeLayer(supple::plugin::Instance& instance) {
    return std::make_unique<DrumlinLayer>(instance);
}
