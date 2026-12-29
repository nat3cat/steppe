// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A rack as the rack window draws it (docs/specs/gui-editors.md#racks): its modules
// with their faces (the type's layout, skill/guides/modules.md#the-face), their knob values and
// telemetry, and its cables with the points they join, all in the rack's
// space (design units). Built from the session and the module catalog; no
// GL, so tests read it directly.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "plugins/fx_attention.h"
#include "supple/engine/realtime.h"
#include "supple/model/session.h"
#include "supple/rack/host_modules.h"
#include "supple/rack/instance.h"
#include "supple/rack/module_type.h"
#include "supple/ui/geometry.h"
#include "supple/ui/theme.h"

namespace supple::gui {

using Signal = script::detail::PortModel::Signal;

// The theme token of a signal kind's colour ("signal-audio", …).
const char* signalToken(Signal s);
// A knob's travel is rack::knobPosition / knobValue, shared with MIDI learn.
// Where a knob's value arc starts: its zero when the range crosses it, else
// its minimum (a position).
double paramOrigin(const script::detail::ParamModel& p);
// A value as a knob says it: "-6.0 dB", "440 Hz", "Saw", "On".
std::string paramText(const script::detail::ParamModel& p, double physical);
// A sample count formatted for the rack editor: "1023 smp" or "1023 smp (21.3 ms)".
std::string formatLatency(std::int64_t samples, double sampleRate, bool withMs = true);

// A module's name as its face's title shows it: its label (an Out's
// numbered), else its type's name; a plugin module's plug-in's.
std::string moduleTitle(const model::Session& s, const rack::Catalog& catalog, model::Id module);

struct RackScene {
    struct Module {
        model::Id id;
        std::shared_ptr<const rack::ModuleType> type;  // null: an unknown type
        std::string typeId;
        std::string title;     // the label, the type's name, a plug-in's name
        std::string subtitle;  // a plug-in's vendor; an Out module's channel
        double x = 0, y = 0, w = 0, h = 0;
        rack::PanelLayout face;         // the type's layout (a plugin module's own)
        std::vector<double> values;     // each parameter's knob, physical
        std::map<int, double> played;   // … that a drawn curve plays, with what it plays now
        std::set<std::string> learned;  // the knobs a MIDI controller turns (keys)
        bool plugin = false, out = false;
        bool noteOut = false, modOut = false, align = false, pdcIgnored = false;
        // The module's own bypass, or its plug-in's: set, or what a drawn curve plays now.
        bool bypass = false, offline = false;
        bool rests() const { return bypass || offline; }
        FxAttention::Mark mark = FxAttention::Mark::None;
        bool instrument = false;      // a plugin module's plug-in plays notes
        std::optional<model::Id> fx;  // a plugin module's
        // Prepared latency info (populated by RackScene::applyLatencies).
        std::int64_t ownLatency = 0;  // compensated intrinsic latency (max across outputs)
        std::int64_t rawLatency = 0;  // uncompensated intrinsic latency
        std::vector<std::int64_t> outputLatencies;  // per output, outputs() order
        std::int64_t inputArrival = 0;              // max arrival at this module's inputs
        std::int64_t outputArrival = 0;             // arrival at Out / Note Out / Mod Out
        std::array<std::int64_t, rack::host::kModOutInputs> modOutInputs{};
        std::array<bool, rack::host::kModOutInputs> modOutConnected{};
        engine::RackLatencyInfo::Align alignInfo;
        // How far apart signals that set out together arrive here (RackLatencyInfo::apart).
        std::int64_t apart = 0;
        // A plugin module's plug-in parameters that cables reach (their keys,
        // in the order of their first cable), each a socket on its top edge,
        // and their names for people (filled by the window; else the key).
        std::vector<std::string> mods;
        std::map<std::string, std::string> modNames;
        std::string modName(const std::string& key) const {
            const auto it = modNames.find(key);
            return it == modNames.end() ? key : it->second;
        }
        // Telemetry, when the module runs and is watched.
        rack::Telemetry telemetry;
        bool live = false;
        // Out of view, a source whose cables cross the view: its outputs'
        // latest block peaks (EngineApp::moduleOutputLevel), by index, while
        // the transport plays (`measured`), for its cables' glow.
        std::vector<float> levels;
        bool measured = false;
        ui::Rect rect() const {
            return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
                    static_cast<float>(h)};
        }
        // Parameter `index` of the type (null: there is none), and where its
        // knob is.
        const script::detail::ParamModel* param(int index) const;
        double value(int index) const;  // the knob's own
        double shown(int index) const;  // what plays: a curve's value, else the knob's own
    };
    struct Cable {
        model::Id id;
        model::CableEnd from, to;
        Signal signal = Signal::Audio;  // the output's
        std::string color;              // the cable's own ("" by signal)
        bool param = false;             // into a parameter
        bool feedback = false;          // closes a loop: carries the previous frame
        double amount = 0;
    };
    model::Id rack;
    double sampleRate = 48000.0;
    std::int64_t latencySamples = 0;
    bool latencyKnown = true;
    std::vector<Module> modules;  // in id order
    std::vector<Cable> cables;

    // Applies prepared latency metadata to the scene and each module.
    void applyLatencies(const engine::RackLatencyInfo& info, bool known);

    // Rack `rack` of `s` (an empty scene when it is not there).
    // `instrument` says whether a plugin module's plug-in plays notes (its
    // face then shows the note inputs), `beside` which of its ports past the
    // pair the plug-in has channels for (the face shows those, and any that a
    // cable is at).
    struct Beside {
        bool more = false, key = false, moreKey = false;
    };
    static RackScene build(const model::Session& s, model::Id rack, const rack::Catalog& catalog,
                           const FxAttention& attention,
                           const std::function<bool(const model::PluginRef&)>& instrument,
                           const std::function<Beside(model::Id fx)>& beside);

    const Module* module(model::Id id) const;
    Module* module(model::Id id);
    const Cable* cable(model::Id id) const;
    Cable* cable(model::Id id);
    // Where a cable end sits in the space: a jack's centre, a knob's, or for
    // a plug-in's parameter its socket on the plugin module's top edge.
    std::optional<ui::Point> endPoint(const model::CableEnd& end, bool output) const;
    // The plugin module whose plug-in is `fx`, and its socket `i`'s centre.
    const Module* moduleOfFx(model::Id fx) const;
    static ui::Point modSocket(const Module& m, std::size_t i);
    // The tag over a module that says so.
    static ui::Rect apartTag(const Module& m);
    // A port's signal by end (Audio when unknown).
    Signal signalOf(const model::CableEnd& end, bool output) const;
    // The cables into an input or parameter, or out of an output.
    std::vector<const Cable*> cablesAt(const model::CableEnd& end, bool output) const;
    // Everything's bounds (empty when there are no modules).
    ui::Rect bounds() const;

  private:
    std::map<model::Id, std::size_t> index_;
};

}  // namespace supple::gui
