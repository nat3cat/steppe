// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI learn for actions (ADR-0027): which controllers run which actions, the
// learn dialog that hears them, and the actions that follow one's value
// ("Track: volume of selected tracks (MIDI CC)").
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "settings/control_map.h"
#include "supple/actions/actions.h"
#include "supple/engine/app.h"

namespace supple::gui {

class AppActions;

class ActionControls {
  public:
    using Events = std::vector<engine::EngineApp::ControlEvent>;

    // Adds the actions that follow a controller to `actions`, whose own it is.
    // Without a file nothing is read or saved.
    ActionControls(AppActions& actions, std::filesystem::path file);
    ~ActionControls();
    ActionControls(const ActionControls&) = delete;
    ActionControls& operator=(const ActionControls&) = delete;

    ControlMap& map() { return map_; }
    Status save() const;
    std::string describe(std::string_view action) const;  // "CC 21 · ch 1", or ""
    // The devices' messages: a press runs its action once (a note on, a CC
    // above 0, an encoder step); a "(MIDI CC)" action follows the value. While
    // a learn dialog is open, it hears them instead.
    void hear(const Events& events);

    // One app-wide learn dialog across roots. Replacement closes the old
    // dialog; its deferred destruction cannot end the new owner's session.
    using LearnSink = std::function<void(const Events&)>;
    std::uint64_t beginLearn(LearnSink sink, std::function<void()> close);
    void endLearn(std::uint64_t owner);
    bool learning() const { return static_cast<bool>(sink_); }

    // An action that follows a controller; run by a key, it says so.
    void add(std::string id, std::string name, std::string description,
             std::function<Status(const actions::ControlValue&)> run,
             actions::SoftTakeover takeover = actions::SoftTakeover::None);
    // The one that follows a knob for `action`, when `action` only runs per
    // press (a command whose value a knob cannot pass); "" if none.
    std::string following(std::string_view action) const;

    // The playrate knob's range (kRateRanges in playrate_range.h), chosen in
    // the transport bar's menu; "Transport: playrate (MIDI CC)" follows it.
    std::size_t playrateRange = 0;
    // The send whose level or pan the routing matrix moved last, for "Routing:
    // last touched send (MIDI CC)".
    void touchSend(model::Id route, std::string param);  // param: volume or pan

  private:
    void addTracks();
    void addTransport();
    void addLastTouched();
    Status moveTracks(const actions::ControlValue& v, bool pan, bool master);
    Status movePlayrate(const actions::ControlValue& v);
    // An absolute `v`'s knob position (0..1) for the value `key` now at
    // `current`; with soft takeover, none until the knob reaches it. `step`:
    // one step of a stepped value.
    std::optional<double> knob(const actions::ControlValue& v, const std::string& key,
                               double current, double step = 0);
    // What `v` left the value at (0..1): a knob holds it from there.
    void held(const actions::ControlValue& v, const std::string& key, double value);

    AppActions& actions_;
    ControlMap map_;
    std::filesystem::path file_;
    LearnSink sink_;
    std::function<void()> closeLearn_;
    std::uint64_t learnSerial_ = 0, learnOwner_ = 0;
    struct Movement {  // of one followed action: an undo step ends with it
        std::uint64_t lastMs = 0, serial = 0;
    };
    std::map<std::string, Movement, std::less<>> movements_;
    // Soft takeover's memory, per value a followed action moves ("fx_2:gain",
    // "control.track.volume:tr_1").
    std::map<std::string, engine::Takeover> takeover_;
    struct TouchedSend {
        model::Id route;
        std::string param;
    };
    std::optional<TouchedSend> touchedSend_;
    std::shared_ptr<void> follows_;
};

}  // namespace supple::gui
