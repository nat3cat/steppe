// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "settings/action_controls.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "shell/app_actions.h"
#include "supple/engine/midi_control.h"
#include "supple/ui/controls.h"
#include "supple/ui/shortcut.h"
#include "transport/playrate_range.h"

namespace supple::gui {
namespace {

// A controller's edits are their own origin, one undo step per movement.
cmd::Origin originOf(const actions::ControlValue& v) {
    return {cmd::Origin::Type::Ui, "midi", {}, v.gesture};
}

// An encoder's move of a value now at `current` (0..1): its steps of `step`.
std::optional<double> stepped(const actions::ControlValue& v, double current, double step) {
    if (v.steps == 0) return std::nullopt;
    return current + v.steps * step;
}

}  // namespace

ActionControls::ActionControls(AppActions& actions, std::filesystem::path file)
    : actions_(actions),
      map_(actions.commands().notices().settings(ControlMap::load(file))),
      file_(std::move(file)),
      follows_(actions.commands().heldIds().add([this](const NotedIds& ids) {
          if (touchedSend_) ids.follow(touchedSend_->route);
      })) {
    addTracks();
    addTransport();
    addLastTouched();
}

ActionControls::~ActionControls() {
    if (auto close = std::exchange(closeLearn_, {})) close();
}

Status ActionControls::save() const { return file_.empty() ? Status{} : map_.save(file_); }

std::string ActionControls::describe(std::string_view action) const {
    const auto bound = map_.bindingsFor(action);
    return bound.empty() ? std::string() : engine::describe(bound.front().control);
}

std::uint64_t ActionControls::beginLearn(LearnSink sink, std::function<void()> close) {
    if (auto previous = std::exchange(closeLearn_, {})) previous();
    learnOwner_ = ++learnSerial_;
    sink_ = std::move(sink);
    closeLearn_ = std::move(close);
    actions_.app().setLearning(true);
    return learnOwner_;
}

void ActionControls::endLearn(std::uint64_t owner) {
    if (owner != learnOwner_) return;
    learnOwner_ = 0;
    sink_ = {};
    closeLearn_ = {};
    actions_.app().setLearning(false);
}

void ActionControls::hear(const Events& events) {
    if (sink_) {
        auto sink = sink_;  // the dialog may close on what it hears
        sink(events);
        return;
    }
    const std::uint64_t now = actions_.app().clockMs();
    const std::vector<ActionControl> bindings = map_.bindings();  // actions may rebind
    engine::ControlPorts among;
    if (const engine::Engine* engine = actions_.app().engine()) among.ports = engine->midiPorts();
    for (const ActionControl& b : bindings) among.names.push_back(b.control.device);
    for (const ActionControl& b : bindings) {
        const actions::Action* found = actions_.registry().find(b.action);
        if (!found) continue;
        bool heard = false;
        int presses = 0;
        actions::ControlValue value;
        for (const auto& e : events) {
            if (!engine::matches(b.control, e.midi, e.device, among)) continue;
            heard = true;
            const engine::ControlReading r = engine::read(e.midi, b.mode);
            if (r.relative) {
                value.relative = true;
                value.steps += r.steps;
                if (r.steps != 0) ++presses;
            } else {
                value.value =
                    b.mode == model::ControlMode::Toggle ? (r.press ? 1.0 : 0.0) : r.value;
                if (r.press) ++presses;
            }
        }
        if (!heard) continue;
        const actions::Action action = *found;  // a run may replace the registry's entry
        if (!action.control) {
            for (int i = 0; i < presses; ++i) actions_.invoke(action);
            continue;
        }
        Movement& moving = movements_[b.action];
        if (now > moving.lastMs + 1000) ++moving.serial;
        moving.lastMs = now;
        value.gesture = "midi:" + b.action + ":" + std::to_string(moving.serial);
        value.softTakeover =
            !value.relative && (action.takeover == actions::SoftTakeover::Always ||
                                (action.takeover == actions::SoftTakeover::Offered &&
                                 b.softTakeover && b.mode == model::ControlMode::Absolute));
        if (auto r = action.control(value, actions_.context()); !r)
            actions_.commands().notices().error(r.error(), action.name);
    }
}

void ActionControls::add(std::string id, std::string name, std::string description,
                         std::function<Status(const actions::ControlValue&)> run,
                         actions::SoftTakeover takeover) {
    actions::Action a;
    a.id = std::move(id);
    a.name = std::move(name);
    a.description = std::move(description);
    a.takeover = takeover;
    a.builtin = [name = a.name](const actions::Context&) -> Result<json::Value> {
        return Error("action.control", name + " follows a MIDI controller", {},
                     ui::shortcutLabel("bind a controller to it: Ctrl+L in the actions list"));
    };
    a.control = [run = std::move(run)](const actions::ControlValue& v,
                                       const actions::Context&) -> Result<json::Value> {
        SUPPLE_TRY(run(v));
        return json::Value::object();
    };
    actions_.registry().add(std::move(a));
}

std::string ActionControls::following(std::string_view action) const {
    return action == "transport.playrate.set" ? "control.transport.playrate" : "";
}

void ActionControls::touchSend(model::Id route, std::string param) {
    touchedSend_ = TouchedSend{route, std::move(param)};
}

std::optional<double> ActionControls::knob(const actions::ControlValue& v, const std::string& key,
                                           double current, double step) {
    if (!v.softTakeover) return v.value;
    engine::ControlReading r;
    r.value = v.value;
    r.press = v.value > 0;
    return engine::nextValue(current, r, model::ControlMode::Absolute, true, step, takeover_[key]);
}

void ActionControls::held(const actions::ControlValue& v, const std::string& key, double value) {
    // An encoder's move does not count: a knob still has to reach the value.
    if (!v.relative) takeover_[key].set = value;
}

void ActionControls::addTracks() {
    add(
        "control.track.volume", "Track: volume of selected tracks (MIDI CC)",
        "A knob or fader sets the selected tracks' volume along the fader's travel; an "
        "encoder moves it.",
        [this](const actions::ControlValue& v) { return moveTracks(v, false, false); },
        actions::SoftTakeover::Offered);
    add(
        "control.track.pan", "Track: pan of selected tracks (MIDI CC)",
        "A knob sets the selected tracks' pan, left to right; an encoder moves it.",
        [this](const actions::ControlValue& v) { return moveTracks(v, true, false); },
        actions::SoftTakeover::Offered);
    add(
        "control.master.volume", "Master: volume (MIDI CC)",
        "A knob or fader sets the main master's volume along the fader's travel.",
        [this](const actions::ControlValue& v) { return moveTracks(v, false, true); },
        actions::SoftTakeover::Offered);
}

Status ActionControls::moveTracks(const actions::ControlValue& v, bool pan, bool master) {
    const model::Session s = actions_.app().head();
    const std::vector<model::Id> tracks =
        master ? std::vector{model::kMaster} : actions_.selection().tracksIn(s);
    if (tracks.empty()) return {};
    // A knob's position for each track's value now (0..1); soft takeover per track.
    const std::string action = pan      ? "control.track.pan"
                               : master ? "control.master.volume"
                                        : "control.track.volume";
    auto position = [pan](const model::Track& t) {
        return pan ? (t.pan + 100.0) / 200.0 : ui::faderPosition(t.volumeDb);
    };
    std::vector<model::Id> moved;
    const cmd::Origin origin = originOf(v);
    UiCommands& commands = actions_.commands();
    SUPPLE_TRY(commands.tryTransact(
        pan ? "Track pan" : "Track volume",
        [&]() -> Status {
            for (const model::Id& id : tracks) {
                const model::Track& t = *s.tracks.find(id);
                std::optional<double> to = v.value;
                if (!v.relative) {
                    to = knob(v, action + ":" + id.str(), position(t));
                    if (!to) continue;  // soft takeover: not reached yet
                }
                auto args = json::Value::object({{"track", id.str()}});
                if (pan) {  // an encoder step is 1 %; a knob spans hard left to hard right
                    const double percent =
                        v.relative ? t.pan + v.steps : std::round(*to * 200.0 - 100.0);
                    args["pan"] = std::clamp(percent, -100.0, 100.0);
                } else {
                    double p = ui::faderPosition(t.volumeDb);
                    p = std::clamp(v.relative ? p + v.steps / 128.0 : *to, 0.0, 1.0);
                    args["volume_db"] = std::clamp(ui::faderDb(p), model::kSilenceDb, 12.0);
                }
                auto set = commands.tryRun("track.set", std::move(args), origin);
                if (!set) return set.error();
                moved.push_back(id);
            }
            return {};
        },
        origin));
    const model::Session now = actions_.app().head();
    for (const model::Id& id : moved)
        if (const model::Track* t = now.tracks.find(id))
            held(v, action + ":" + id.str(), position(*t));
    return {};
}

void ActionControls::addTransport() {
    add("control.transport.jog", "Transport: move the play cursor by beats (MIDI CC)",
        "An encoder (a relative mode) moves the play cursor a beat per step.",
        [this](const actions::ControlValue& v) -> Status {
            if (!v.relative || v.steps == 0) return {};
            const double beat = std::max(0.0, actions_.context().playheadBeats + v.steps);
            SUPPLE_TRY(actions_.commands().tryRun("transport.seek",
                                                  json::Value::object({{"beat", beat}})));
            return {};
        });
    add(
        "control.transport.playrate", "Transport: playrate (MIDI CC)",
        "A knob or fader sets the master playrate along the transport knob's travel "
        "(1.0 at the middle, its chosen range at the ends); an encoder moves it ten cents "
        "a step.",
        [this](const actions::ControlValue& v) { return movePlayrate(v); },
        actions::SoftTakeover::Offered);
}

Status ActionControls::movePlayrate(const actions::ControlValue& v) {
    static constexpr const char* kKey = "control.transport.playrate";
    auto current = [this] { return actions_.app().head().project->playrate.rate; };
    const double now = current();
    double rate = now;
    if (v.relative) {
        if (v.steps == 0) return {};
        rate = now * std::exp2(v.steps * 10 / 1200.0);
    } else {
        // CC 64 of 0..127 is the middle: a centre detent gives 1.0 exactly.
        actions::ControlValue at = v;
        if (std::abs(v.value - 0.5) <= 0.5 / 127) at.value = 0.5;
        const auto to = knob(at, kKey, ratePosition(now, playrateRange));
        if (!to) return {};
        rate = positionRate(*to, playrateRange);
    }
    rate = std::clamp(rate, 0.25, 4.0);
    if (rate == now) return {};
    SUPPLE_TRY(actions_.commands().tryRun("transport.playrate.set",
                                          json::Value::object({{"rate", rate}}), originOf(v)));
    held(v, kKey, ratePosition(current(), playrateRange));
    return {};
}

// What was moved last, wherever that was: a knob always takes over softly, so
// it does not jump the next one.
void ActionControls::addLastTouched() {
    auto mover = [this](const actions::ControlValue& v, const std::string& key) {
        return [this, &v, key](double current, double step) {
            return v.relative ? stepped(v, current, step) : knob(v, key, current, step);
        };
    };
    add(
        "control.fx.last", "FX: last touched parameter (MIDI CC)",
        "Moves the plug-in parameter edited last, in the FX window or a plug-in's own "
        "editor. A knob takes over once it reaches the parameter's value; an encoder "
        "moves it at once.",
        [this, mover](const actions::ControlValue& v) -> Status {
            const auto t = actions_.app().pluginEdits().lastTouched();
            if (!t)
                return Error("fx.untouched", "no plug-in parameter was touched yet", {},
                             "move a parameter in the FX window or a plug-in's editor");
            const std::string key = t->fx.str() + ":" + t->param;
            if (const auto set = actions_.app().moveControl(t->fx, t->param, mover(v, key)))
                held(v, key, *set);
            return {};
        },
        actions::SoftTakeover::Always);
    add(
        "control.route.last", "Routing: last touched send (MIDI CC)",
        "Moves the level or pan of the send moved last in the routing matrix. A knob "
        "takes over once it reaches the value; an encoder moves it at once.",
        [this, mover](const actions::ControlValue& v) -> Status {
            const auto t = touchedSend_;
            if (!t || !actions_.app().head().routes.contains(t->route))
                return Error("route.untouched", "no send's level or pan was moved yet", {},
                             "move a send's level or pan in the routing matrix");
            const std::string key = t->route.str() + ":" + t->param;
            if (const auto set = actions_.app().moveControl(t->route, t->param, mover(v, key)))
                held(v, key, *set);
            return {};
        },
        actions::SoftTakeover::Always);
}

}  // namespace supple::gui
