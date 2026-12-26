// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/midi_learn.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <span>

#include "supple/base/fader.h"
#include "supple/engine/racks.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"
#include "supple/params/params.h"

namespace supple::engine {
namespace {

using model::Id;
using model::Kind;

constexpr std::uint64_t kRestMs = 300;      // a plain parameter's control at rest: commit
constexpr std::uint64_t kGestureMs = 1000;  // a pause this long starts a new undo step
constexpr double kFineStep = 1.0 / 128;     // one encoder step of a continuous control

constexpr StripControl kTrackControls[] = {{"volume", Motion::Travel, "volume_db"},
                                           {"pan", Motion::Travel, "pan", {}, true},
                                           {"width", Motion::Travel, "width", {}, true},
                                           {"pan_left", Motion::Travel, "pan_left", {}, true},
                                           {"pan_right", Motion::Travel, "pan_right", {}, true},
                                           {"pan_boost", Motion::Switch, "pan_law"},
                                           {"mute", Motion::Switch, "mute"},
                                           {"solo", Motion::Switch, "solo"},
                                           {"phase_invert", Motion::Switch, "phase_invert"},
                                           {"mono", Motion::Switch, "mono"},
                                           {"armed", Motion::Switch, "armed"},
                                           {"monitor", Motion::Cycle, "monitor"},
                                           {"lane_mute", Motion::Switch, "lane_mute"}};
constexpr StripControl kRouteControls[] = {{"volume", Motion::Travel, "volume_db"},
                                           {"pan", Motion::Travel, "pan", {}, true},
                                           {"mute", Motion::Switch, "mute"},
                                           {"phase_invert", Motion::Switch, "phase_invert"},
                                           {"mono", Motion::Switch, "mono"},
                                           {"tap:post_fader", Motion::Choice, "tap", "post_fader"},
                                           {"tap:pre_fader", Motion::Choice, "tap", "pre_fader"},
                                           {"tap:pre_fx", Motion::Choice, "tap", "pre_fx"}};
constexpr StripControl kVcaControls[] = {{"volume", Motion::Travel, "volume_db"},
                                         {"mute", Motion::Switch, "mute"},
                                         {"solo", Motion::Switch, "solo"}};
constexpr StripControl kFxControls[] = {{model::kWetParam, Motion::Travel, "wet"},
                                        {model::kBypassParam, Motion::Switch, "bypass"}};

std::span<const StripControl> controlsOf(Kind kind) {
    if (kind == Kind::Track) return kTrackControls;
    if (kind == Kind::Route) return kRouteControls;
    if (kind == Kind::Group) return kVcaControls;
    if (kind == Kind::Fx) return kFxControls;
    return {};
}

std::string_view tapName(model::Tap tap) {
    switch (tap) {
        case model::Tap::PostFader:
            return "post_fader";
        case model::Tap::PreFader:
            return "pre_fader";
        case model::Tap::PreFx:
            return "pre_fx";
    }
    return "post_fader";
}

double panPosition(double pan) { return (std::clamp(pan, -100.0, 100.0) + 100.0) / 200.0; }
// A knob's centre (CC 64 of 0..127) is the centre exactly.
double panAt(double position) {
    if (std::abs(position - 0.5) <= 0.5 / 127 + 1e-9) return 0;
    return std::clamp(std::round(position * 200.0 - 100.0), -100.0, 100.0);
}

double on(bool b) { return b ? 1.0 : 0.0; }

std::optional<double> standing(const model::Session& s, const model::Track& t,
                               std::string_view param) {
    if (param == "volume") return fader::position(t.volumeDb);
    if (param == "pan") return panPosition(t.pan);
    if (param == "width") return panPosition(t.width);
    if (param == "pan_left") return panPosition(t.panLeft);
    if (param == "pan_right") return panPosition(t.panRight);
    if (param == "pan_boost") return on(model::panLawOf(*s.project, t).boost);
    if (param == "mute") return on(t.mute);
    if (param == "solo") return on(t.solo != model::Solo::Off);
    if (param == "phase_invert") return on(t.phaseInvert);
    if (param == "mono") return on(t.mono);
    if (param == "armed") return on(t.record.armed);
    if (param == "lane_mute") return on(t.laneMute);
    if (param == "monitor")
        return t.record.monitor == model::Monitor::Off  ? 0.0
               : t.record.monitor == model::Monitor::On ? 0.5
                                                        : 1.0;
    return std::nullopt;
}

// Where the control stands, 0..1: a level along the fader's travel, a pan
// from hard left, a switch 0 or 1, the monitor 0, 0.5 or 1 (off, on, auto), a
// tap 1 while the send has it.
std::optional<double> standing(const model::Session& s, Id id, const StripControl& c) {
    if (id.kind == Kind::Track) {
        const model::Track* t = s.tracks.find(id);
        return t ? standing(s, *t, c.param) : std::nullopt;
    }
    if (id.kind == Kind::Group) {
        const model::TrackGroup* g = s.groups.find(id);
        if (!g || !g->vca) return std::nullopt;
        if (c.param == "volume") return fader::position(g->vca->volumeDb);
        return on(c.param == "mute" ? g->vca->mute : g->vca->solo);
    }
    if (id.kind == Kind::Fx) {
        const model::FxInstance* fx = s.fx.find(id);
        if (!fx) return std::nullopt;
        return c.param == model::kWetParam ? fx->wet / 100 : on(fx->bypass);
    }
    const model::Route* r = s.routes.find(id);
    if (!r) return std::nullopt;
    if (c.param == "volume") return fader::position(r->volumeDb);
    if (c.param == "pan") {
        const model::Track* from = r->from.track ? s.tracks.find(*r->from.track) : nullptr;
        return panPosition(r->pan.resolve(from ? from->pan : 0.0));
    }
    if (c.param == "mute") return on(r->mute);
    if (c.param == "phase_invert") return on(r->phaseInvert);
    if (c.param == "mono") return on(r->mono);
    return on(tapName(r->tap) == c.choice);
}

// The control's track.set / route.set / vca.set value at `to` (0..1).
json::Value argValue(const model::Session& s, Id id, const StripControl& c, double to) {
    switch (c.motion) {
        case Motion::Travel:
            if (c.pan) return panAt(to);
            if (id.kind == Kind::Fx) return std::round(std::clamp(to, 0.0, 1.0) * 100);
            return std::clamp(fader::db(to), model::kSilenceDb, 12.0);
        case Motion::Switch:
            if (c.param == "pan_boost") {
                auto law = model::panLawOf(*s.project, *s.tracks.find(id));
                law.boost = to >= 0.5;
                return model::panLawSchema().encode(law);
            }
            if (c.param == "solo" && id.kind == Kind::Track)  // a VCA's solo is a bool
                return std::string(to >= 0.5 ? "on" : "off");
            return to >= 0.5;
        case Motion::Cycle:
            return std::string(to < 0.25 ? "off" : to < 0.75 ? "on" : "auto");
        case Motion::Choice:
            return std::string(c.choice);
    }
    return json::Value();
}

// What a frozen track's strip still changes (its sound is printed).
bool frozenAllows(std::string_view param) {
    return param == "volume" || param == "pan" || param == "width" || param == "pan_left" ||
           param == "pan_right" || param == "pan_boost" || param == "mute" || param == "solo";
}

// A switch from one message: a pad (a note or a program change) flips it on
// each press; a CC in toggle mode does too; an absolute CC turns it on in
// its upper half (a button's 127) and off below (its 0); an encoder turns it
// on stepping up and off stepping down.
std::optional<double> switched(double current, const ControlReading& r,
                               const model::ControlBinding& b) {
    if (b.control.kind == model::ControlKind::Note ||
        b.control.kind == model::ControlKind::Program ||
        (!r.relative && b.mode == model::ControlMode::Toggle))
        return r.press ? std::optional(current >= 0.5 ? 0.0 : 1.0) : std::nullopt;
    if (r.relative) return r.steps == 0 ? std::nullopt : std::optional(on(r.steps > 0));
    return on(r.value >= 0.5);
}

double semanticStep(const params::ParamSpec& spec) {
    if (spec.type == params::Type::Bool) return 1.0;
    const double span = spec.max - spec.min;
    return spec.type != params::Type::Float && span > 0 && span <= 127 ? 1.0 / span : kFineStep;
}

double steppedTo(double position, double step) {
    return step >= 1.0 ? std::round(position)
                       : std::clamp(std::round(position / step) * step, 0.0, 1.0);
}

}  // namespace

const StripControl* stripControl(Kind kind, std::string_view param) {
    const auto list = controlsOf(kind);
    const auto it = std::find_if(list.begin(), list.end(),
                                 [&](const StripControl& c) { return c.param == param; });
    return it == list.end() ? nullptr : &*it;
}

std::string stripControlNames(Kind kind) {
    std::string out;
    for (const StripControl& c : controlsOf(kind))
        out += (out.empty() ? "" : ", ") + std::string(c.param);
    return out;
}

std::string_view stripPrefix(Kind kind) {
    if (kind == Kind::Fx) return "fx";
    return kind == Kind::Route ? "route" : kind == Kind::Group ? "vca" : "track";
}

std::string_view stripKey(Kind kind) { return kind == Kind::Group ? "group" : stripPrefix(kind); }

// One control as it stands.
struct MidiLearn::Movable {
    Motion motion = Motion::Travel;
    double current = 0;       // 0..1
    double step = kFineStep;  // one encoder step
    // The nearest position the control takes.
    std::function<double(double)> round = [](double to) { return to; };
    // Puts it there, as part of the gesture (an undo step); false when refused.
    std::function<bool(double to, const std::string& gesture)> set;
};

bool MidiLearn::execute(std::string command, json::Value args, std::string gesture) {
    if (!app_.commands()) return false;
    const cmd::Origin origin{cmd::Origin::Type::Internal, "midi", "", std::move(gesture)};
    const auto done = app_.commands()->execute({std::move(command), std::move(args), origin});
    if (!done) app_.emit("engine.error", cmd::encodeError(done.error()));
    return done.ok();
}

namespace {
// Whether a frozen track has `object` in its print or its racks, so that a controller has nothing
// to move there. (What still moves on the track itself, frozenAllows says.)
bool frozen(const model::Session& s, Id object) {
    return object.kind != Kind::Track &&
           (model::frozenOwner(s, object) || model::frozenRackHome(s, object));
}
}  // namespace

std::optional<MidiLearn::Movable> MidiLearn::find(Id object, const std::string& param) {
    if (frozen(app_.head(), object)) return std::nullopt;
    if (const StripControl* control = stripControl(object.kind, param))
        return strip(object, *control);
    if (object.kind == Kind::Fx) return plugin(object, param);
    return object.kind == Kind::Module ? knob(object, param) : std::nullopt;
}

std::optional<MidiLearn::Movable> MidiLearn::plugin(Id id, const std::string& param) {
    const model::Session s = app_.head();
    const model::FxInstance* fx = s.fx.find(id);
    if (!fx) return std::nullopt;
    const auto schema = app_.fx().schema(*fx);
    if (!schema) return std::nullopt;
    if (schema->isObject()) return semantic(id, param, *schema);

    std::uint32_t number = 0;
    const auto parsed = std::from_chars(param.data(), param.data() + param.size(), number);
    if (parsed.ec != std::errc{} || parsed.ptr != param.data() + param.size()) return std::nullopt;
    host::Instance* live = app_.instances().find(id);
    if (live && live->failed()) live = nullptr;
    const auto list = live ? Result(live->params()) : app_.fx().params(*fx);
    if (!list) return std::nullopt;
    const auto info =
        std::find_if(list->begin(), list->end(), [&](const auto& p) { return p.id == number; });
    if (info == list->end() || info->max <= info->min || (info->flags & CLAP_PARAM_IS_READONLY))
        return std::nullopt;
    double value = info->def;
    if (const auto it = pending_.find({id, number}); it != pending_.end())
        value = it->second.value;
    else if (live) {
        if (const auto now = live->paramValue(number)) value = *now;
    } else if (const auto kept = fx->params.find(number); kept != fx->params.end())
        value = kept->second;

    const double min = info->min, span = info->max - info->min;
    const bool stepped = (info->flags & CLAP_PARAM_IS_STEPPED) != 0;
    Movable m;
    m.current = std::clamp((value - min) / span, 0.0, 1.0);
    if (stepped) {
        m.step = 1.0 / std::max(1.0, span);
        m.round = [step = m.step](double to) { return steppedTo(to, step); };
    }
    m.set = [this, id, number, live, min, span, stepped](double to, const std::string&) {
        const double plain = min + to * span;
        const double next = stepped ? std::round(plain) : plain;
        pending_[{id, number}] = {next, app_.serviceClockMs(), live != nullptr};
        app_.workQueued();  // its rest has a deadline
        if (!live) return true;
        const auto done = live->setParam(number, next);
        if (!done) app_.emit("engine.error", cmd::encodeError(done.error()));
        return done.ok();
    };
    return m;
}

std::optional<MidiLearn::Movable> MidiLearn::semantic(Id id, const std::string& param,
                                                      const json::Value& schema) {
    const auto member = [&](const json::Value* object, std::string_view key) {
        return object && object->isObject() ? object->find(key) : nullptr;
    };
    const json::Value* description = member(schema.find("params"), param);
    if (!description) return std::nullopt;
    auto described = params::fromDescription(param, *description);
    if (!described) return std::nullopt;
    const std::shared_ptr<const params::DescribedParam> shared = std::move(*described);
    const params::ParamSpec& spec = shared->spec;
    const model::FxInstance& fx = *app_.head().fx.find(id);
    double physical = spec.def;
    if (const json::Value* v = fx.patch ? member(fx.patch->find("params"), param) : nullptr)
        if (const auto parsed = params::fromJson(spec, *v)) physical = *parsed;
    Movable m;
    m.current = params::toNormalized(spec, physical);
    m.step = semanticStep(spec);
    if (spec.type != params::Type::Float)
        m.round = [step = m.step](double to) { return steppedTo(to, step); };
    m.set = [this, id, param, shared](double to, const std::string& gesture) {
        const params::ParamSpec& p = shared->spec;
        const double value = params::clampPhysical(p, params::fromNormalized(p, to));
        auto values = json::Value::object({{param, params::toJson(p, value)}});
        return execute("fx.param.set",
                       json::Value::object({{"fx", id.str()}, {"values", std::move(values)}}),
                       gesture);
    };
    return m;
}

std::optional<MidiLearn::Movable> MidiLearn::knob(Id id, const std::string& key) {
    const model::Session s = app_.head();
    const model::RackModule* module = s.modules.find(id);
    const auto* entry = module && app_.modules() ? app_.modules()->find(module->type) : nullptr;
    const int index = entry ? entry->type->param(key) : -1;
    if (index < 0) return std::nullopt;
    const auto type = entry->type;
    const auto& p = type->params()[static_cast<std::size_t>(index)];
    if (p.output || p.hidden) return std::nullopt;
    const auto& params = module->params;
    Movable m;
    m.current =
        rack::knobPosition(p, moduleParamValue(p, params.isObject() ? params.find(key) : nullptr));
    if (p.kind != script::detail::ParamModel::Kind::Continuous) {
        const double span = p.max - p.min;
        if (span > 0 && span <= 127) m.step = 1.0 / span;
        m.round = [type, &p](double to) { return rack::knobPosition(p, rack::knobValue(p, to)); };
    }
    m.set = [this, id, key, type, &p](double to, const std::string& gesture) {
        auto values = json::Value::object({{key, moduleParamJson(p, rack::knobValue(p, to))}});
        return execute("module.set",
                       json::Value::object({{"module", id.str()}, {"params", std::move(values)}}),
                       gesture);
    };
    return m;
}

std::optional<MidiLearn::Movable> MidiLearn::strip(Id id, const StripControl& control) {
    const model::Session s = app_.head();
    const auto current = standing(s, id, control);
    if (!current) return std::nullopt;
    if (id.kind == Kind::Track && s.tracks.find(id)->freeze && !frozenAllows(control.param))
        return std::nullopt;
    Movable m;
    m.motion = control.motion;
    m.current = *current;
    if (control.pan) {
        m.step = 1.0 / 200;  // 1 %
        m.round = [](double to) { return panPosition(panAt(to)); };
    } else if (id.kind == Kind::Fx && control.motion == Motion::Travel) {
        m.step = 1.0 / 100;  // 1 %
        m.round = [](double to) { return std::round(to * 100) / 100; };
    } else if (control.motion != Motion::Travel) {
        m.step = 1.0;
        if (control.motion == Motion::Choice)  // nothing takes it back
            m.round = [current](double to) { return to >= 0.5 ? 1.0 : *current; };
    }
    m.set = [this, s, id, &control](double to, const std::string& gesture) {
        return execute(
            std::string(stripPrefix(id.kind)) + ".set",
            json::Value::object({{std::string(stripKey(id.kind)), id.str()},
                                 {std::string(control.field), argValue(s, id, control, to)}}),
            gesture);
    };
    return m;
}

std::optional<double> MidiLearn::moveTo(
    Id object, const std::string& param,
    const std::function<std::optional<double>(const Movable&)>& next) {
    const auto m = find(object, param);
    if (!m) return std::nullopt;
    const auto moved = next(*m);
    if (!moved) return std::nullopt;
    const double to = m->round(std::clamp(*moved, 0.0, 1.0));
    if (std::abs(to - m->current) < 1e-12) return std::nullopt;
    const std::uint64_t now = app_.serviceClockMs();
    Memory& memory = memory_[{object, param}];
    if (now > memory.lastMs + kGestureMs) ++memory.serial;
    memory.lastMs = now;
    const auto gesture = "midi:" + object.str() + ":" + param + ":" + std::to_string(memory.serial);
    return m->set(to, gesture) ? std::optional(to) : std::nullopt;
}

std::optional<double> MidiLearn::move(Id object, const std::string& param, const Next& next) {
    return moveTo(object, param, [&](const Movable& m) { return next(m.current, m.step); });
}

// With every message heard, in order: relative steps add up, the last
// absolute position wins.
void MidiLearn::follow(const std::vector<EngineApp::ControlEvent>& heard, Id object,
                       const std::string& param, const model::ControlBinding& binding) {
    Takeover& takeover = memory_[{object, param}].takeover;
    const auto respond = [&](const Movable& m, double current,
                             const ControlReading& r) -> std::optional<double> {
        switch (m.motion) {
            case Motion::Travel:
                return nextValue(current, r, binding.mode, binding.softTakeover, m.step, takeover);
            case Motion::Switch:
                return switched(current, r, binding);
            case Motion::Cycle:
                if (r.press) return current < 0.25 ? 0.5 : current < 0.75 ? 1.0 : 0.0;
                break;
            case Motion::Choice:
                if (r.press) return 1.0;
                break;
        }
        return std::nullopt;
    };
    const auto set = moveTo(object, param, [&](const Movable& m) {
        double current = m.current;
        std::optional<double> next;
        for (const auto& e : heard)
            if (const auto to = respond(m, current, read(e.midi, binding.mode)))
                takeover.set = next = current = *to;
        return next;
    });
    if (set) takeover.set = *set;
}

void MidiLearn::apply(const std::vector<EngineApp::ControlEvent>& events,
                      const std::vector<std::string>& ports) {
    const model::Session s = app_.head();
    ControlPorts among{ports, {}};
    eachBinding(s, [&](Id, const auto& binding) { among.names.push_back(binding.control.device); });
    std::vector<EngineApp::ControlEvent> heard;
    eachBinding(s, [&](Id object, const auto& binding) {
        heard.clear();
        for (const auto& e : events)
            if (matches(binding.control, e.midi, e.device, among)) heard.push_back(e);
        if (heard.empty()) return;
        if constexpr (requires { binding.whenSelected; })
            if ((binding.whenSelected || binding.whenFocused || binding.whenVisible) &&
                !(app_.learnGate && app_.learnGate(object, binding)))
                return;
        follow(heard, object, binding.param, binding);
    });
}

void MidiLearn::commit(bool all) {
    const std::uint64_t now = app_.serviceClockMs();
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (!all && now < it->second.lastMs + kRestMs) {
            ++it;
            continue;
        }
        const auto [fx, param] = it->first;
        const Pending pending = it->second;
        it = pending_.erase(it);
        if (!app_.head().fx.contains(fx) || frozen(app_.head(), fx)) continue;
        const host::Instance* live = app_.instances().find(fx);
        if (pending.live && live && !live->failed() && app_.engine()) {
            if (const auto done = app_.pluginEdits().commit(fx, param, pending.value); !done)
                app_.emit("engine.error", cmd::encodeError(done.error()));
            continue;
        }
        auto values = json::Value::object({{std::to_string(param), pending.value}});
        execute("fx.param.set",
                json::Value::object({{"fx", fx.str()}, {"values", std::move(values)}}), {});
    }
}

std::optional<std::uint64_t> MidiLearn::nextCommitMs() const {
    std::optional<std::uint64_t> next;
    for (const auto& [key, pending] : pending_)
        next = std::min(next.value_or(UINT64_MAX), pending.lastMs + kRestMs);
    return next;
}

void MidiLearn::forget(Id object) {
    const auto belongs = [&](const auto& entry) { return entry.first.first == object; };
    std::erase_if(memory_, belongs);
    std::erase_if(pending_, belongs);
}

void MidiLearn::clear() {
    memory_.clear();
    pending_.clear();
}

// --- EngineApp ------------------------------------------------------------------------------

bool EngineApp::hasLearn() const {
    bool any = false;
    eachBinding(head(), [&](Id, const auto&) { any = true; });
    return any;
}

std::optional<double> EngineApp::moveControl(
    Id object, const std::string& param,
    const std::function<std::optional<double>(double current, double step)>& next) {
    return learn_->move(object, param, next);
}

void EngineApp::pollControl() {
    if (!history_.open()) learn_->commit(false);
    if (!engine()) return;
    controlTaken_.clear();
    engine()->takeControlMidi(controlTaken_);
    if (controlTaken_.empty()) return;
    const std::vector<std::string> ports = engine()->midiPorts();
    std::vector<ControlEvent> events;
    events.reserve(controlTaken_.size());
    for (const ControlMidiEvent& e : controlTaken_)
        events.push_back({e, e.port < ports.size() ? ports[e.port] : std::string()});
    if (onControl) onControl(events);
    // A caller's open transaction is not ours to add to; the messages go.
    if (learning_ || history_.open()) return;
    learn_->apply(events, ports);
}

}  // namespace supple::engine
