// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/plugin_edits.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include "music/music_material.h"
#include "plugins/fx_presets.h"
#include "supple/engine/engine_host.h"
#include "supple/engine/instance_pool.h"
#include "supple/model/freeze.h"
#include "supple/params/params.h"

namespace supple::engine {
using model::Id;

namespace {
constexpr std::size_t kPending = 8192, kMovements = 128, kMovementPoints = 4096;
constexpr std::uint64_t kSettleMs = 100;
using Kind = host::OutputEvent::Kind;

// About the parameter itself, not about one note's copy of it.
bool global(const host::OutputEvent& e) {
    return e.noteId == -1 && e.port == -1 && e.channel == -1 && e.key == -1;
}

// A parameter that can be edited. The values of the others (meters, readouts) are there to be
// shown: they never enter the model, its history or its automation.
std::optional<host::ParamInfo> writable(const host::Instance& instance, std::uint32_t id) {
    for (const auto& param : instance.params())
        if (param.id == id && !(param.flags & CLAP_PARAM_IS_READONLY)) return param;
    return std::nullopt;
}

cmd::Origin byPlugin() { return {cmd::Origin::Type::Internal, "plugin", ""}; }
}  // namespace

// A parameter of a running plug-in, as the project names it.
struct PluginEdits::Address {
    host::Instance& instance;
    host::ParamInfo info;
    std::unique_ptr<params::DescribedParam> semantic;  // null for a plug-in without a schema
    std::string key;                                   // the semantic key, or the id

    // An envelope or a route may name a plain parameter as the plug-in shows it.
    bool named(const std::string& param) const {
        return param == key || (!semantic && param == info.name);
    }
    // A reported value in the parameter's own range: a VST3 reports a fraction of it.
    Result<double> plain(double reported) const {
        const auto refused = [](const char* message) {
            return Error("fx.output_value", message, {},
                         "disable automation recording for this FX and correct or replace the "
                         "plugin emitting values outside its declared range");
        };
        if (!std::isfinite(reported)) return refused("non-finite plug-in output");
        double value = reported;
        if (instance.paramsNormalized()) {
            if (value < 0 || value > 1) return refused("normalized output outside 0..1");
            auto converted = instance.plainParam(info.id, value);
            if (!converted) return converted;
            value = *converted;
        }
        if (!std::isfinite(value) || value < info.min || value > info.max)
            return refused("plug-in output outside the current parameter range");
        return value;
    }
};

namespace {
// What the project gives the parameter, in the parameter's own range. None: what the plug-in or
// its state has.
std::optional<double> given(const model::FxInstance& fx, std::uint32_t param,
                            const params::DescribedParam* semantic) {
    if (!semantic) {
        const auto own = fx.params.find(param);
        return own == fx.params.end() ? std::nullopt : std::optional(own->second);
    }
    const auto* values = fx.patch && fx.patch->isObject() ? fx.patch->find("params") : nullptr;
    const auto* value = values && values->isObject() ? values->find(semantic->key) : nullptr;
    if (!value) return std::nullopt;
    const auto physical = params::fromJson(semantic->spec, *value);
    return physical ? std::optional(params::toClap(semantic->spec, *physical)) : std::nullopt;
}
}  // namespace

// Nothing for a parameter that is gone or cannot be edited.
Result<std::optional<PluginEdits::Address>> PluginEdits::address(host::Instance& instance,
                                                                 std::uint32_t id) {
    auto info = writable(instance, id);
    if (!info) return std::optional<Address>();
    Address at{instance, std::move(*info), nullptr, std::to_string(id)};
    if (!instance.info().semantic) return std::optional<Address>(std::move(at));
    auto schema = instance.semanticSchema();
    if (!schema) return std::move(schema).error();
    if (const auto* described = schema->find("params"); described && described->isObject())
        for (const auto& entry : described->asObject()) {
            const auto* own = entry.value.find("id");
            if (!own || !own->isNumber() || own->asDouble() != id) continue;
            auto param = params::fromDescription(entry.key, entry.value);
            if (!param) break;
            at.semantic = std::move(*param);
            at.key = at.semantic->key;
            return std::optional<Address>(std::move(at));
        }
    return Error("fx.output_param", "output parameter is missing from the semantic schema", {},
                 "choose an installed plugin version whose semantic schema describes the "
                 "output parameter, or remove that parameter's envelope");
}

// --- the last touch ------------------------------------------------------------------------

std::optional<PluginEdits::Touched> PluginEdits::lastTouched() const {
    if (touched_ && history_.head().fx.contains(touched_->fx)) return touched_;
    return std::nullopt;
}

void PluginEdits::touch(Id fx, std::string param) {
    touched_ = Touched{fx, std::move(param), ++touches_};
}

// --- taking reports ------------------------------------------------------------------------

bool PluginEdits::Losses::of(Id id) const {
    return all || std::find(fx.begin(), fx.end(), id) != fx.end();
}

void PluginEdits::Losses::add(Id id) {
    if (std::find(fx.begin(), fx.end(), id) == fx.end()) fx.push_back(id);
}

PluginEdits::Source PluginEdits::source() const {
    const Engine* engine = host_.engine();
    if (!engine) return {};
    return {engine->planGeneration(), engine->patchSequence(), engine->meterClock().epoch};
}

// The plug-ins of ours say what their editor sets by themselves.
bool PluginEdits::settles(Id fx) const {
    const host::Instance* instance = client_.instances().find(fx);
    if (!instance || instance->failed()) return false;
    return (instance->editorOpen() && !instance->info().semantic) ||
           (instance->sampleRate() > 0 &&
            (instance->processRequested() || instance->needsAudioFlush()));
}

void PluginEdits::settle(Id fx) {
    if (host_.engine() || !settles(fx)) return;
    // One that cannot is failed, which is reported, or keeps the edit until it plays.
    (void)client_.instances().find(fx)->settleEdits(history_.head().project->sampleRate);
}

std::optional<std::uint64_t> PluginEdits::nextSettle() const {
    if (host_.engine()) return std::nullopt;
    for (const auto& fx : history_.head().fx)
        if (settles(fx.id)) return settledMs_ + kSettleMs;
    return std::nullopt;
}

void PluginEdits::editorEntered(Id fx) {
    const auto* now = history_.head().fx.find(fx);
    if (!now) return;
    left_.erase(fx);
    Visit& visit = visits_[fx];
    if (visit.held.empty() || visit.project != now->state || movedSince(fx, visit.at))
        remember(fx, visit);
}

void PluginEdits::editorLeft(Id fx) {
    settle(fx);
    left_.insert(fx);
    service();
}

PluginEdits::Moment PluginEdits::now(Id fx) const {
    const Engine* engine = host_.engine();
    return {engine ? engine->meterClock().epoch : 0, client_.instances().returns(fx)};
}

// Whether automation or modulation may have changed the state since, which is nobody's edit.
bool PluginEdits::movedSince(Id fx, const Moment& then) const {
    const Engine* engine = host_.engine();
    if (!engine) return false;
    const auto on = [&](const auto& e) { return e.value->target.object == fx; };
    // A cable with an amount goes to a parameter, any other to an input.
    const auto into = [&](const auto& e) { return e.value->amount && e.value->to.object == fx; };
    const model::Session& s = history_.head();
    const Moment at = now(fx);
    if (at.returns != then.returns) return true;
    if (std::any_of(s.modulations.begin(), s.modulations.end(), on) ||
        std::any_of(s.cables.begin(), s.cables.end(), into))
        return true;
    return (engine->transport().playing || at.epoch != then.epoch) &&
           std::any_of(s.envelopes.begin(), s.envelopes.end(), [&](const auto& e) {
               return on(e) && !model::hostControl(e.value->target);
           });
}

bool PluginEdits::reporting(Id fx) const {
    return std::any_of(pending_.begin(), pending_.end(),
                       [&](const auto& o) { return o.fx == fx; }) ||
           std::any_of(movements_.begin(), movements_.end(),
                       [&](const auto& e) { return e.first.first == fx; });
}

void PluginEdits::remember(Id fx, Visit& visit) {
    model::FxInstance now = *history_.head().fx.find(fx);
    const auto project = now.state;
    const auto held = client_.instances().currentState(fx, now);
    visit = {held && *held ? *now.state : "", project, this->now(fx)};
}

void PluginEdits::remember(Id fx, const std::string& state) {
    const auto found = visits_.find(fx);
    if (found == visits_.end()) return;
    found->second.held = state;
    found->second.project = state;
}

// Whether somebody changed what it holds since. The visit goes on from what it holds now.
bool PluginEdits::changedIn(Id fx, Visit& visit) {
    if (visit.held.empty()) return false;
    const bool moved = movedSince(fx, visit.at);
    const Visit before = std::exchange(visit, {});
    remember(fx, visit);
    if (moved || visit.held.empty() || visit.held == before.held) return false;
    // Bytes that differ each time they are read do not say that anything was changed.
    const Visit found = visit;
    remember(fx, visit);
    return visit.held == found.held;
}

void PluginEdits::followVisits() {
    for (auto it = visits_.begin(); it != visits_.end();) {
        auto& [fx, visit] = *it;
        const auto* now = history_.head().fx.find(fx);
        const host::Instance* instance = client_.instances().find(fx);
        const bool left = left_.contains(fx);
        // An undo or a preset put another state there: what it holds now is where it starts.
        if (now && now->state != visit.project) {
            remember(fx, visit);
        } else if (now && left && !reporting(fx)) {
            left_.erase(fx);
            if (changedIn(fx, visit)) (void)capture(fx);
        }
        const bool over = !now || !instance || (!instance->editorOpen() && !left_.contains(fx));
        it = over ? visits_.erase(it) : std::next(it);
    }
    std::erase_if(left_, [&](Id fx) { return !visits_.contains(fx); });
}

PluginOutputs PluginEdits::take() {
    if (Engine* engine = host_.engine()) {
        auto taken = engine->takePluginOutputs();
        for (const Id dirty : engine->takeDirtyStates())
            eachName(dirty, [&](Id fx) { stateChanged(fx); });
        return taken;
    }
    PluginOutputs taken;
    taken.dropped = engineDrops_;
    taken.voiceDropped = voiceDrops_;
    InstancePool& pool = client_.instances();
    for (const auto& fx : history_.head().fx) {
        if (pool.service(fx.id).stateDirty) stateChanged(fx.id);
        pool.settleReturned(fx.id);
        host::Instance* instance = pool.find(fx.id);
        if (!instance) continue;
        auto idle = instance->takeIdleOutputs();
        taken.dropped += idle.dropped;
        if (idle.dropped != 0) taken.droppedFx.push_back(fx.id);
        for (const auto& event : idle.events) {
            PluginOutput output;
            output.fx = fx.id;
            output.event = event;
            output.idle = true;
            taken.events.push_back(output);
        }
    }
    return taken;
}

void PluginEdits::service() {
    if (const auto now = env_.serviceMs(); !host_.engine() && now >= settledMs_ + kSettleMs) {
        for (const auto& fx : history_.head().fx) settle(fx.id);
        settledMs_ = now;
    }
    takeReports();
    // A movement is a step of its own, never a part of a caller's transaction.
    if (!history_.open()) {
        if (lost_.any()) recover();
        follow();
        followVisits();
    }
    wakeWhenHeard();
}

void PluginEdits::writeHeld() {
    if (history_.open()) return;
    takeReports();
    follow();
    for (auto& [param, movement] : movements_) {
        if (movement.recording.empty()) continue;
        apply(param, movement);
        movement.recording.clear();
    }
}

void PluginEdits::headEdited() {
    const auto& fx = history_.head().fx;
    if (host_.engine() || ownStep_ || seenFx_.sameStorage(fx)) return;
    settleEdited();
    takeReports(true);
}

// Without an engine a plug-in may hold what its editor set and not have said so. It does before it
// gets what the project has for it now.
void PluginEdits::settleEdited() {
    if (host_.engine()) return;
    for (const auto& fx : history_.head().fx)
        if (seenFx_.find(fx.id) != fx.value.get()) settle(fx.id);
}

void PluginEdits::headJumped() {
    settleEdited();
    // What is in the queues by now was reported before it.
    const PluginOutputs taken = take();
    noteLosses(taken);
    for (const auto& output : taken.events)
        if (history_.head().fx.contains(output.fx) && losesEdit(output)) stateChanged(output.fx);
    dropPending();
    seen();
}

// A count can grow before the FX it belongs to is named. Then all of them are read again; the one
// that is named later is too, whichever call saw its count.
void PluginEdits::noteLosses(const PluginOutputs& taken) {
    lost_.all = lost_.all || taken.droppedAll || taken.voiceDropped != voiceDrops_ ||
                (taken.dropped != engineDrops_ && taken.droppedFx.empty());
    for (const Id lost : taken.droppedFx) eachName(lost, [&](Id fx) { lost_.add(fx); });
    engineDrops_ = taken.dropped;
    voiceDrops_ = taken.voiceDropped;
}

void PluginEdits::seen() {
    source_ = source();
    seenFx_ = history_.head().fx;
}

void PluginEdits::seen(Id fx) {
    if (const auto* own = history_.head().fx.entry(fx))
        seenFx_ = seenFx_.with(own->id, own->rev, own->value);
}

// Whether somebody else has given the parameter another value since: theirs is the later one.
bool PluginEdits::overtaken(const Param& param) const {
    const auto& [id, number] = param;
    const auto* before = seenFx_.find(id);
    const auto* fx = history_.head().fx.find(id);
    if (!before || !fx || before == fx) return false;
    host::Instance* instance = client_.instances().find(id);
    if (!instance) return false;
    const auto at = address(*instance, number);
    if (!at || !*at) return false;
    const auto* semantic = (*at)->semantic.get();
    // A preset gives an opaque plug-in a state alone, which has all of its values.
    if (!semantic && fx->params.empty() && fx->state != before->state) return true;
    return given(*before, number, semantic) != given(*fx, number, semantic);
}

std::optional<Id> PluginEdits::named(const PluginOutput& output) const {
    std::optional<Id> fx = output.fx;
    for (const Renaming& renaming : renamings_)
        if (fx && output.planGeneration <= renaming.plan) fx = renaming.now(*fx);
    return fx;
}

template <class F>
void PluginEdits::eachName(Id fx, F&& f) const {
    f(fx);
    if (renamings_.empty()) return;
    if (const auto now = renamings_.back().now(fx); now && *now != fx) f(*now);
}

// What a report says goes into the project if it was made before an edit of something else, too:
// the audio it came with is heard, and the plug-in has the value.
void PluginEdits::takeReports(bool edited) {
    PluginOutputs taken = take();
    std::erase_if(taken.events, [&](PluginOutput& output) {
        const auto fx = named(output);
        if (fx) output.fx = *fx;
        return !fx;
    });
    const Source now = source();
    std::map<Param, bool> asked;
    const auto late = [&](const PluginOutput& output) {
        const Source made{output.planGeneration, output.patchSequence, output.epoch};
        if ((made == now && !edited) || output.event.kind != Kind::ParamValue) return false;
        const Param param{output.fx, output.event.paramId};
        const auto [known, first] = asked.try_emplace(param, false);
        if (first) known->second = overtaken(param);
        return known->second;
    };
    const auto lose = [&](const PluginOutput& output) {
        if (losesEdit(output)) stateChanged(output.fx);
        return true;
    };
    if (now.epoch != source_.epoch) {
        dropPending();
    } else if (edited || now != source_) {
        std::erase_if(pending_, [&](const auto& output) { return late(output) && lose(output); });
        for (auto& [param, movement] : movements_)
            if (movement.latest && late(*movement.latest)) movement.overtaken = true;
    }
    noteLosses(taken);
    for (const auto& output : taken.events) {
        if (!history_.head().fx.contains(output.fx)) continue;
        const auto other = others_.find(output.fx);
        if (output.epoch != now.epoch || late(output) ||
            (other != others_.end() && output.planGeneration <= other->second)) {
            lose(output);
        } else if (pending_.size() == kPending) {
            ++ownDrops_;
            lost_.add(output.fx);
        } else {
            pending_.push_back(output);
        }
    }
    seen();
}

// A report of another place in the song is dropped, and so is one that an edit has overtaken, and
// with it the edit it may have carried: a knob moved in a VST3's editor, in audio that was rendered
// ahead and never heard. A VST3 does not say that its state changed for an edit in its editor, so
// its state is read instead, and the edit reaches the project as a state step.
bool PluginEdits::losesEdit(const PluginOutput& output) {
    const host::Instance* instance = client_.instances().find(output.fx);
    if (!instance || instance->info().format != "vst3") return false;
    if (output.event.kind == Kind::GestureBegin || output.event.kind == Kind::GestureEnd)
        return true;
    return output.event.kind == Kind::ParamValue && global(output.event) &&
           writable(*instance, output.event.paramId);
}

void PluginEdits::dropPending() {
    for (const auto& output : pending_)
        if (losesEdit(output)) stateChanged(output.fx);
    for (const auto& [param, movement] : movements_) {
        const host::Instance* instance = client_.instances().find(param.first);
        if ((movement.begun || movement.latest) && instance && instance->info().format == "vst3")
            stateChanged(param.first);
    }
    movements_.clear();
    pending_.clear();
}

// What the FX whose reports were lost hold now, rather than a guess at what was missed. Their
// other reports go with them; those of the other FX are followed as always.
void PluginEdits::recover() {
    const Losses lost = std::exchange(lost_, {});
    std::erase_if(pending_, [&](const PluginOutput& output) { return lost.of(output.fx); });
    std::erase_if(movements_, [&](const auto& entry) { return lost.of(entry.first.first); });
    automation_.releaseFx([&](Id fx) { return lost.of(fx); });
    const model::Session session = history_.head();
    for (const auto& fx : session.fx) {
        if (!lost.of(fx.id)) continue;
        const host::Instance* instance = client_.instances().find(fx.id);
        if (!instance || instance->failed()) continue;
        for (const auto& param : instance->params()) {
            if (param.flags & CLAP_PARAM_IS_READONLY) continue;
            const auto value = instance->paramValue(param.id);
            if (!value) continue;
            if (const auto movement = movementTo(fx.id, param.id, *value))
                apply({fx.id, param.id}, *movement);
        }
    }
}

// Wakes the model thread again once the first of the reports that wait for their audio is heard.
void PluginEdits::wakeWhenHeard() {
    Engine* engine = host_.engine();
    if (!engine) return;
    const auto epoch = engine->meterClock().epoch;
    auto next = std::numeric_limits<std::int64_t>::max();
    if (!history_.open())
        for (const auto& output : pending_)
            if (output.anticipative && !output.idle && output.epoch == epoch)
                next = std::min(next, output.streamSample);
    engine->armOutputWake(epoch, next);
}

// --- movements -----------------------------------------------------------------------------

void PluginEdits::follow() {
    const Engine* engine = host_.engine();
    const auto epoch = source_.epoch;
    for (const auto& output : std::exchange(pending_, {})) {
        const bool heard = !engine || !output.anticipative || output.idle ||
                           output.streamSample <= engine->playedStream(epoch);
        if (heard)
            follow(output);
        else
            pending_.push_back(output);
    }
}

void PluginEdits::follow(const PluginOutput& output) {
    const Param param{output.fx, output.event.paramId};
    if (output.event.kind == Kind::GestureBegin) begin(param);
    if (output.event.kind == Kind::ParamValue && global(output.event)) move(param, output);
    if (output.event.kind == Kind::GestureEnd) end(param, output.timelineSample);
}

void PluginEdits::begin(const Param& param) {
    // A knob taken in the plug-in's editor is touched now, not when it is let go.
    if (host::Instance* instance = client_.instances().find(param.first))
        if (const auto at = address(*instance, param.second); at && *at)
            touch(param.first, (*at)->key);
    if (const auto before = movements_.extract(param)) apply(param, before.mapped());
    if (movements_.size() < kMovements)
        movements_.emplace(param, Movement{.begun = true});
    else
        loseTrack();
}

void PluginEdits::move(const Param& param, const PluginOutput& output) {
    const bool alone = !movements_.contains(param);
    if (alone && movements_.size() >= kMovements) return loseTrack();
    const bool played = !(output.event.flags & host::OutputEvent::DontRecord);
    Movement& movement = movements_[param];
    if (movement.begun && played) handTakesOver(param);
    movement.latest = output;
    movement.overtaken = false;
    const Engine* engine = host_.engine();
    if (engine && !output.idle && played && engine->transport().playing) {
        if (movement.recording.size() < kMovementPoints) {
            movement.recording.push_back(output);
        } else {
            loseTrack();
            movement.recording.clear();
            movement.ended = true;
        }
    }
    if (alone || movement.ended) apply(param, movements_.extract(param).mapped());
}

void PluginEdits::end(const Param& param, std::int64_t timelineSample) {
    auto movement = movements_.extract(param);
    if (!movement) return;
    movement.mapped().ended = true;
    movement.mapped().endedAt = timelineSample;
    apply(param, movement.mapped());
}

// More at once than is followed. The next service() reads what every FX holds.
void PluginEdits::loseTrack() {
    ++ownDrops_;
    lost_.all = true;
}

// A value after a real grab can take the place of one that automation left behind. An envelope
// that is active still owns the parameter.
void PluginEdits::handTakesOver(const Param& param) {
    const auto& [fx, id] = param;
    InstancePool& pool = client_.instances();
    const auto& automated = pool.automatedKeys(fx);
    const auto key = automated.find(id);
    if (key == automated.end()) return;
    const auto& envelopes = history_.head().envelopes;
    const bool owned = std::any_of(envelopes.begin(), envelopes.end(), [&](const auto& e) {
        return e.value->active && e.value->target.object == param.first &&
               e.value->target.param == key->second;
    });
    if (!owned) pool.noteManualValue(fx, id);
}

// --- into the project ----------------------------------------------------------------------

void PluginEdits::apply(const Param& param, const Movement& movement) {
    ownStep_ = true;
    const auto done = commit(param, movement, true);
    ownStep_ = false;
    if (!done) env_.emit("engine.error", cmd::encodeError(done.error()));
    // The plan this edit made does not make the other reports stale. One that someone else makes
    // is seen by the next service().
    const Source now = source();
    source_.plan = now.plan;
    source_.patches = now.patches;
    seen(param.first);
}

// The movement that ends at `value`, in the parameter's own range. None when the plug-in cannot
// say where that is.
std::optional<PluginEdits::Movement> PluginEdits::movementTo(Id fx, std::uint32_t param,
                                                             double value) {
    PluginOutput output;
    output.fx = fx;
    output.event.paramId = param;
    output.event.value = value;
    output.idle = true;
    const host::Instance* instance = client_.instances().find(fx);
    if (instance && instance->paramsNormalized()) {
        const auto normalized = instance->normalizedParam(param, value);
        if (!normalized) return std::nullopt;
        output.event.value = *normalized;
    }
    return Movement{.latest = output, .ended = true};
}

Status PluginEdits::commit(Id fx, std::uint32_t param, double value) {
    const auto movement = movementTo(fx, param, value);
    return movement ? commit({fx, param}, *movement, false) : okStatus();
}

// Whether the engine holds the parameter's envelope for the movement. Then it sends the plug-in
// nothing, and what the plug-in reports is what the hand set.
bool PluginEdits::held(Id id, const Address& at, const Movement& movement) const {
    const Engine* engine = host_.engine();
    if (!engine || !engine->transport().playing) return false;
    if (movement.begun) return true;
    const auto& holds = engine->writeHolds();
    return std::any_of(holds.begin(), holds.end(), [&](const model::EnvTarget& target) {
        return target.object == id && at.named(target.param);
    });
}

// What modulation adds to the value the plug-in reports, as a fraction of the range (of the
// normalized one for a VST3). A route or a rack cable that reaches the parameter through its
// envelope (a VST3's, or one that cannot be modulated) makes the envelope send its value plus the
// modulation, so the plug-in reports the sum, and a movement starts from it (ADR-0096).
double PluginEdits::modulationOn(Id id, const model::FxInstance& fx, const Address& at) const {
    const Engine* engine = host_.engine();
    if (!engine || (fx.plugin.format != "vst3" && (at.info.flags & CLAP_PARAM_IS_MODULATABLE)))
        return 0.0;
    const auto offsets = engine->modulationOffsets();
    for (const auto& route : history_.head().modulations) {
        if (route.value->target.object != id || !at.named(route.value->target.param)) continue;
        // The target's sum, the same on each of its routes.
        if (const auto offset = offsets.find(route.id); offset != offsets.end())
            return offset->second;
    }
    for (const auto& cable : history_.head().cables) {
        if (cable.value->to.object != id || !at.named(cable.value->to.key)) continue;
        if (const auto offset = offsets.find(cable.id); offset != offsets.end())
            return offset->second;
    }
    return 0.0;
}

Status PluginEdits::commit(const Param& param, const Movement& movement, bool touches) {
    const auto& [id, number] = param;
    InstancePool& pool = client_.instances();
    const model::Session before = history_.head();
    const model::FxInstance* fx = before.fx.find(id);
    host::Instance* instance = pool.find(id);
    // Frozen, its racks' plug-ins are locked too.
    if (!movement.latest || !fx || model::frozenOwner(before, id) ||
        model::frozenRackHome(before, id) || !instance || instance->failed())
        return okStatus();
    const auto found = address(*instance, number);
    if (!found) return found.error();
    if (!*found) return okStatus();
    const Address& at = **found;

    const auto named = [&](const model::EnvTarget& target) {
        return target.object == param.first && at.named(target.param);
    };
    const bool writes =
        std::any_of(before.envelopes.begin(), before.envelopes.end(), [&](const auto& e) {
            return e.value->active && named(e.value->target) && model::writes(e.value->mode);
        });
    const double offset = writes && held(id, at, movement) ? 0.0 : modulationOn(id, *fx, at);
    const auto unmodulated = [&](double reported) -> Result<double> {
        auto plain = at.plain(reported);
        if (!plain || offset == 0.0) return plain;
        if (instance->paramsNormalized())
            return instance->plainParam(param.second, std::clamp(reported - offset, 0.0, 1.0));
        const double range = at.info.max - at.info.min;
        return std::clamp(*plain - offset * range, at.info.min, at.info.max);
    };
    auto value = unmodulated(movement.latest->event.value);
    if (movement.overtaken) {
        // What the edit gave it stays. Only where the hand was before that is news.
        if (!writes || movement.recording.empty()) return okStatus();
        const auto theirs = given(*fx, number, at.semantic.get());
        value = theirs ? Result<double>(*theirs) : instance->paramValue(number);
    }
    if (!value) return value.error();

    model::FxInstance next = *fx;
    next.params[number] = *value;
    json::Value set = *value;
    if (at.semantic) {
        const auto& spec = at.semantic->spec;
        set = params::toJson(spec, params::fromClap(spec, *value));
        if (!next.patch) {
            auto patch = music_code::playerPatch(*instance, *fx);
            if (!patch) return std::move(patch).error();
            next.patch = std::move(*patch);
        }
        (*next.patch)["params"][at.key] = set;
    }
    // A semantic plug-in's values live in its patch. Its raw parameters gain this one whatever
    // its value, so they do not say whether anything changed.
    const bool changed = at.semantic ? fx->patch != next.patch : fx->params != next.params;
    if (!changed && (!writes || movement.recording.empty())) return okStatus();
    if (touches) touch(id, at.key);
    std::shared_ptr<const model::Blob> state;
    if (!at.semantic) {
        auto saved = instance->saveState();
        if (!saved) return std::move(saved).error();
        next.state = detail::stateHash(*saved);
        pool.putOwnParams(id, next);
        next.params[number] = *value;
        state = std::make_shared<const model::Blob>(model::Blob{std::move(*saved)});
    }

    const auto step = history_.begin(byPlugin(), "Plug-in parameter edit");
    if (!step) return step.error();
    history_.txn().put<model::FxInstance>(id, next);
    if (state) history_.txn().putBlob(*next.state, std::move(state));
    const auto inUnit = [&](double plain) {
        return at.semantic ? params::fromClap(at.semantic->spec, plain) : plain;
    };
    if (!writes || movement.recording.empty())
        for (const auto& e : before.envelopes)
            if (e.value->active && named(e.value->target))
                automation_.setLevel(e.id, inUnit(*value));
    if (const Engine* engine = host_.engine(); engine && writes) {
        const auto secondsAt = [&](std::int64_t sample) {
            return client_.shown(static_cast<double>(sample) / engine->config().sampleRate);
        };
        for (const auto& output : movement.recording) {
            const auto recorded = unmodulated(output.event.value);
            const double seconds = secondsAt(output.timelineSample);
            if (!recorded || !std::isfinite(seconds) || seconds < 0) continue;
            const double physical = inUnit(*recorded);
            for (const auto& e : before.envelopes)
                if (named(e.value->target))
                    automation_.recordAt(e.value->target, physical, seconds);
        }
        if (movement.begun && movement.ended && !movement.recording.empty())
            for (const auto& e : before.envelopes)
                if (named(e.value->target) && e.value->mode == model::EnvMode::Touch)
                    automation_.letGo(e.id, secondsAt(movement.endedAt.value_or(
                                                movement.recording.back().timelineSample)));
    }
    // For a merge to replay. The edit itself runs no setter: the plug-in holds the value already.
    auto args = json::Value::object({{"fx", id.str()}, {"values", json::Value::object()}});
    args["values"][at.key] = std::move(set);
    history_.record("fx.param.set", std::move(args));
    const auto holds = [&](const model::FxInstance& as) {
        if (at.semantic && as.patch)
            pool.acknowledgeOutputPatch(param.first, *as.patch);
        else
            pool.acknowledgeOutputState(param.first, as);
    };
    const auto own = pool.ownValue(id, *fx, number);
    pool.noteOwnValue(id, number, *value);
    holds(next);
    auto committed = history_.commit(*step);
    if (!committed) {
        if (own) pool.noteOwnValue(id, number, *own);
        holds(*fx);
    } else if (state) {
        remember(param.first, *next.state);
    }
    return committed;
}

// --- states --------------------------------------------------------------------------------

void PluginEdits::stateChanged(Id fx) {
    if (std::find(changed_.begin(), changed_.end(), fx) == changed_.end()) changed_.push_back(fx);
}

void PluginEdits::captureChanged() {
    if (history_.open()) return;
    for (const Id fx : std::exchange(changed_, {})) {
        const Moment last = std::exchange(read_[fx], now(fx));
        if (visits_.contains(fx) || !movedSince(fx, last)) (void)capture(fx);
    }
}

schema::Warning PluginEdits::unreadable(Id id, const Error& why) const {
    const model::Session& s = history_.head();
    const model::FxInstance* fx = s.fx.find(id);
    std::string where = fx ? fx->plugin.name : id.str();
    if (const auto track = model::trackOfFx(s, id))
        if (const model::Track* t = s.tracks.find(*track)) where += " on " + t->name;
    return {"fx.state",
            where + ": its current state could not be read (" + why.message +
                "); the state saved before is kept",
            "/fx/" + id.str()};
}

std::vector<model::HeldSettings> PluginEdits::unsaid(std::span<const model::HeldSettings> last,
                                                     std::vector<schema::Warning>* failures) {
    std::vector<model::HeldSettings> out;
    if (history_.open()) return out;
    if (!host_.engine()) {
        client_.instances().returnAutomated(history_.head());
        for (const auto& fx : history_.head().fx) settle(fx.id);
        service();
    }
    captureChanged();
    const bool redo = history_.versions().canRedo();
    std::set<Id> edited;
    for (auto& [fx, visit] : visits_) {
        const auto* now = history_.head().fx.find(fx);
        if (!now || now->state != visit.project) continue;  // it starts anew (followVisits)
        // A step would clear what can be redone, and a movement that goes on makes its own.
        const bool waits = redo || reporting(fx);
        Visit after = visit;
        if (!changedIn(fx, after)) continue;
        if (waits) {
            edited.insert(fx);
        } else {
            visit = after;
            (void)capture(fx);
        }
    }
    const model::Session& s = history_.head();
    const model::FrozenObjects frozen(s);
    for (const auto& e : s.fx) {
        // Frozen, its racks' plug-ins are locked too (ADR-0062): their state stays.
        if (frozen.owner(e.id) || frozen.rackHome(e.id)) continue;
        model::FxInstance now = *e.value;
        auto state = client_.instances().currentState(e.id, now);
        if (!state && failures) failures->push_back(unreadable(e.id, state.error()));
        if (!state || !*state) {
            for (const auto& h : last)
                if (h.fx == e.id) out.push_back(h);
        } else if (now.state != e.value->state) {
            out.push_back(
                {e.id, *e.value, std::move(now), std::move(*state), edited.contains(e.id)});
        }
    }
    return out;
}

// One plug-in's state, when it differs from the project's. Later changes to it join this undo
// step. An error is the plug-in's: it could not say what its state is.
Status PluginEdits::capture(Id id) {
    const model::Session& s = history_.head();
    // Frozen, its racks' plug-ins are locked too (ADR-0062): their state stays.
    if (model::frozenOwner(s, id) || model::frozenRackHome(s, id)) return okStatus();
    const model::FxInstance* fx = s.fx.find(id);
    if (!fx) return okStatus();
    InstancePool& pool = client_.instances();
    const model::FxInstance before = *fx;
    model::FxInstance next = before;
    auto current = pool.currentState(id, next);
    if (!current) return std::move(current).error();
    if (!*current || before.state == next.state) return okStatus();
    cmd::Origin origin = byPlugin();
    origin.gesture = "state:" + id.str();
    const auto step = history_.begin(origin, "Plug-in state");
    if (!step) return okStatus();
    history_.record("fx.state.capture", detail::stateCaptureArgs(id, next));
    history_.txn().putBlob(*next.state, std::move(*current));
    history_.txn().put<model::FxInstance>(id, next);
    pool.acknowledgeOutputState(id, next);  // the instance holds it: no reload
    ownStep_ = true;
    const auto committed = history_.commit(*step);
    ownStep_ = false;
    if (committed) {
        pool.settingsSaved(id, *next.state);
        remember(id, *next.state);
        seen(id);
    } else {
        pool.acknowledgeOutputState(id, before);
    }
    return okStatus();
}

// --- what goes -----------------------------------------------------------------------------

void PluginEdits::forget(Id fx) {
    if (const Engine* engine = host_.engine()) others_[fx] = engine->planGeneration();
    std::erase_if(movements_, [&](const auto& entry) { return entry.first.first == fx; });
    std::erase_if(pending_, [&](const auto& output) { return output.fx == fx; });
    std::erase(changed_, fx);
    read_.erase(fx);
    visits_.erase(fx);
    left_.erase(fx);
    if (touched_ && touched_->fx == fx) touched_.reset();
}

namespace {
template <class Entries, class Name>
void rename(Entries& entries, Name&& name) {
    Entries renamed;
    while (!entries.empty()) {
        auto entry = entries.extract(entries.begin());
        if (name(entry)) renamed.insert(std::move(entry));
    }
    entries = std::move(renamed);
}
}  // namespace

void PluginEdits::renamed(const model::Session& before,
                          const std::function<std::optional<Id>(Id)>& now) {
    Renaming to;
    const auto note = [&](Id id) {
        if (const auto is = now(id); is != id) to.ids.emplace(id, is);
    };
    for (const auto& fx : before.fx) note(fx.id);
    for (const auto& [id, plan] : others_) note(id);
    if (to.ids.empty()) return;
    const auto move = [&](Id& id) {
        const auto is = to.now(id);
        if (is) id = *is;
        return is.has_value();
    };
    const auto byKey = [&](auto& entry) { return move(entry.key()); };
    rename(movements_, [&](auto& entry) { return move(entry.key().first); });
    for (auto& [param, movement] : movements_) {
        if (movement.latest) movement.latest->fx = param.first;
        for (PluginOutput& output : movement.recording) output.fx = param.first;
    }
    rename(read_, byKey);
    rename(visits_, byKey);
    rename(left_, [&](auto& entry) { return move(entry.value()); });
    std::erase_if(pending_, [&](PluginOutput& output) { return !move(output.fx); });
    std::erase_if(changed_, [&](Id& fx) { return !move(fx); });
    std::erase_if(lost_.fx, [&](Id& fx) { return !move(fx); });
    if (touched_ && !move(touched_->fx)) touched_.reset();
    model::IdMap<model::FxInstance>::Builder seen({});
    for (const auto& fx : seenFx_)
        if (const auto is = to.now(fx.id)) seen.put(*is, fx.rev, fx.value);
    seenFx_ = seen.build();
    // (What they said of an id that has come to another effect, the renaming says from here on.)
    std::erase_if(others_, [&](const auto& other) {
        return to.ids.contains(other.first) || std::ranges::any_of(to.ids, [&](const auto& moved) {
                   return moved.second == other.first;
               });
    });
    if (const Engine* engine = host_.engine()) {
        to.plan = engine->planGeneration();
        renamings_.push_back(std::move(to));
    }
}

void PluginEdits::engineStopped() {
    movements_.clear();
    pending_.clear();
    source_ = {};
    others_.clear();
    renamings_.clear();
    lost_ = {};
    engineDrops_ = voiceDrops_ = ownDrops_ = 0;
}

void PluginEdits::clear() {
    engineStopped();
    seenFx_ = {};
    changed_.clear();
    read_.clear();
    visits_.clear();
    left_.clear();
    touched_.reset();
}
}  // namespace supple::engine
