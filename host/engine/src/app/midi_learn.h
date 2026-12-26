// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI learn (ADR-0027): moving what controllers are bound to. A
// binding lives on the object it moves: a plug-in parameter's on its effect, a
// knob's on its rack module, a fader's or button's on its track, send or VCA.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/engine/app.h"
#include "supple/engine/midi_control.h"

namespace supple::engine {

// How a control answers a controller: along a travel (a level, a pan, a
// parameter, a knob), on and off, through three positions in turn, or only
// ever by being chosen.
enum class Motion : std::uint8_t { Travel, Switch, Cycle, Choice };

// A track's, a send's or a VCA's own control, a fader, a pan or a button; or what the host does
// around a plug-in, its wet level and its bypass.
struct StripControl {
    std::string_view param;  // as `learn` names it
    Motion motion = Motion::Travel;
    std::string_view field;        // its track.set / route.set / vca.set / fx.set argument
    std::string_view choice = {};  // a send tap's value
    bool pan = false;              // travels from hard left to hard right
};
// The kind's control named `param`, or null.
const StripControl* stripControl(model::Kind kind, std::string_view param);
std::string stripControlNames(model::Kind kind);  // "volume, pan, …"
// The bus's name for the kind: track, route, fx or vca (a VCA is its group's).
std::string_view stripPrefix(model::Kind kind);
std::string_view stripKey(model::Kind kind);  // the argument naming one: track, route, fx, group

class MidiLearn {
  public:
    // The control's next position from where it stands and one encoder step
    // (none: leave it).
    using Next = std::function<std::optional<double>(double current, double step)>;

    explicit MidiLearn(EngineApp& app) : app_(app) {}

    // Moves everything bound to the controls these messages come from.
    void apply(const std::vector<EngineApp::ControlEvent>& events,
               const std::vector<std::string>& ports);
    // EngineApp::moveControl.
    std::optional<double> move(model::Id object, const std::string& param, const Next& next);

    // A plain plug-in parameter moves on the running instance and reaches the
    // project once its control rests: commits those that rested, or all.
    void commit(bool all);
    std::optional<std::uint64_t> nextCommitMs() const;  // serviceClockMs() time

    void forget(model::Id object);
    void clear();

  private:
    struct Movable;
    struct Memory {
        Takeover takeover;
        std::uint64_t lastMs = 0, serial = 0;  // the running gesture: one undo step
    };
    struct Pending {
        double value = 0;
        std::uint64_t lastMs = 0;
        bool live = false;  // false: no running instance took it
    };
    std::optional<Movable> find(model::Id object, const std::string& param);
    std::optional<Movable> plugin(model::Id fx, const std::string& param);
    std::optional<Movable> semantic(model::Id fx, const std::string& param,
                                    const json::Value& schema);
    std::optional<Movable> knob(model::Id module, const std::string& key);
    std::optional<Movable> strip(model::Id object, const StripControl& control);
    std::optional<double> moveTo(model::Id object, const std::string& param,
                                 const std::function<std::optional<double>(const Movable&)>& next);
    void follow(const std::vector<EngineApp::ControlEvent>& heard, model::Id object,
                const std::string& param, const model::ControlBinding& binding);
    bool execute(std::string command, json::Value args, std::string gesture);

    EngineApp& app_;
    std::map<std::pair<model::Id, std::string>, Memory> memory_;
    std::map<std::pair<model::Id, std::uint32_t>, Pending> pending_;
};

// Calls f(object, binding) for every binding in the session.
template <class F>
void eachBinding(const model::Session& s, F&& f) {
    const auto each = [&](model::Id id, const auto& bindings) {
        for (const auto& b : bindings) f(id, b);
    };
    for (const auto& e : s.fx) each(e.id, e.value->learn);
    for (const auto& e : s.modules) each(e.id, e.value->learn);
    for (const auto& e : s.tracks) each(e.id, e.value->learn);
    for (const auto& e : s.routes) each(e.id, e.value->learn);
    for (const auto& e : s.groups)
        if (e.value->vca) each(e.id, e.value->vca->learn);
}

}  // namespace supple::engine
