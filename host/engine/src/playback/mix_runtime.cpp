// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Mix-value edits on the running plan (ADR-0060), automation write holds
// (ADR-0061) and patch-only FX edits: the main-thread side. The executors'
// side of mix values is syncMix (plan.cpp).
#include <algorithm>
#include <tuple>

#include "playback/engine_impl.h"
#include "playback/plan.h"
#include "playback/plan_compile.h"
#include "playback/plan_mix.h"
#include "rack/rack_pool.h"
#include "supple/engine/racks.h"
#include "supple/model/env_curve.h"
#include "supple/model/freeze.h"

namespace supple::engine {
// Derived views follow their source collections. The callers compare the
// project and the selected collections by value. All other inputs must be
// unchanged, including any collection added to Session in the future.
bool detail::sameInputsExcept(const model::Session& a, const model::Session& b,
                              std::initializer_list<model::Kind> allowed) {
    if (a.extraSections != b.extraSections) return false;
    // A state's name is its content, and one that no plug-in has is nobody's input.
    if (a.blobs != b.blobs)
        for (const auto& fx : b.fx)
            if (const auto& state = fx.value->state;
                state && a.blobs.contains(*state) != b.blobs.contains(*state))
                return false;
    bool same = true;
    model::forEachCollection(a, [&]<class T>(const model::IdMap<T>& entries) {
        if (same && !entries.sameStorage(model::Traits<T>::map(b)))
            same =
                std::find(allowed.begin(), allowed.end(), model::Traits<T>::kind) != allowed.end();
    });
    return same;
}

namespace {

bool contains(const std::vector<model::EnvTarget>& targets, const model::EnvTarget& t) {
    return std::find(targets.begin(), targets.end(), t) != targets.end();
}

// Copy only the fields a running plan accepts, then compare the complete
// object. A new field defaults to requiring a new plan.
template <class T, class... Fields>
void accept(bool& changed, T& old, const T& next, Fields... fields) {
    changed |= ((old.*fields != next.*fields) || ...);
    ((old.*fields = next.*fields), ...);
}

struct PlanEdit {
    bool metadata = false;
    bool scalar = false;
    bool mix = false;
    std::vector<model::Id> patches;
    std::vector<model::EnvTarget> stale;   // written by a pass that holds them
    std::vector<model::EnvTarget> levels;  // lanes of one point that moved with their control
};

// The value a mixer control or a rack's knob has itself.
std::optional<double> controlValue(const model::Session& s, const model::EnvTarget& t,
                                   const rack::Catalog& modules) {
    if (t.object.kind != model::Kind::Module) return model::mixerValue(s, t);
    const model::RackModule* module = s.modules.find(t.object);
    return module ? moduleKnobValue(modules, *module, t.param) : std::nullopt;
}

bool classify(const model::Session& a, const model::Session& b, const detail::Plan& plan,
              const std::vector<model::EnvTarget>& holds, const rack::Catalog& modules,
              PlanEdit& edit) {
    using enum model::Kind;
    if (!detail::sameInputsExcept(a, b,
                                  {Track, Group, Item, Fx, Module, Modulation, Route, Envelope,
                                   Context, Marker, Region, Scene, Clip}))
        return false;
    // Following clips and takes read the musical context at compile time.
    // Check this even when the same transaction changed a fader or patch.
    if (!a.context.sameStorage(b.context)) {
        if (plan.follow) return false;
        for (const auto& e : b.items)
            if (e.value->activeTake)
                if (const auto* take = b.takes.find(*e.value->activeTake);
                    take && take->follow != model::ClipFollow::None)
                    return false;
        edit.metadata = true;
    }
    edit.metadata |= !a.markers.sameStorage(b.markers) || !a.regions.sameStorage(b.regions);
    if (a.project != b.project) {
        using P = model::Project;
        P x = *a.project;
        accept(edit.metadata, x, *b.project, &P::name, &P::title, &P::author, &P::notes,
               &P::historyBudgetBytes, &P::render);
        edit.scalar = x.playrate.rate != b.project->playrate.rate;
        x.playrate.rate = b.project->playrate.rate;
        if (x != *b.project) return false;
    }
    if (!entriesMatch(a.tracks, b.tracks, [&](model::Id, model::Track x, const auto& y) {
            using T = model::Track;
            accept(edit.metadata, x, y, &T::name, &T::color, &T::notes, &T::locked, &T::hiddenTcp,
                   &T::hiddenMixer, &T::folderCompact);
            accept(edit.mix, x, y, &T::volumeDb, &T::pan, &T::width, &T::panLeft, &T::panRight,
                   &T::mute, &T::solo);
            return x == y;
        }))
        return false;
    if (!entriesMatch(a.items, b.items, [&](model::Id, model::Item x, const auto& y) {
            using T = model::Item;
            accept(edit.metadata, x, y, &T::color, &T::notes, &T::locked, &T::snapOffset);
            return x == y;
        }))
        return false;
    const auto named = [&]<class T>(model::Id, T x, const T& y) {
        accept(edit.metadata, x, y, &T::name, &T::color);
        return x == y;
    };
    if (!entriesMatch(a.scenes, b.scenes, named) || !entriesMatch(a.clips, b.clips, named))
        return false;
    if (!entriesMatch(a.groups, b.groups, [&](model::Id, model::TrackGroup x, const auto& y) {
            accept(edit.metadata, x, y, &model::TrackGroup::name, &model::TrackGroup::color);
            using V = model::Vca;
            if (x.vca && y.vca) accept(edit.mix, *x.vca, *y.vca, &V::volumeDb, &V::mute, &V::solo);
            return x == y;
        }))
        return false;
    if (!entriesMatch(
            a.modulations, b.modulations, [&](model::Id, model::Modulation x, const auto& y) {
                accept(edit.mix, x, y, &model::Modulation::depth, &model::Modulation::enabled);
                return x == y;
            }))
        return false;
    if (!entriesMatch(a.modules, b.modules, [&](model::Id, model::RackModule x, const auto& y) {
            using T = model::RackModule;
            accept(edit.metadata, x, y, &T::x, &T::y, &T::label);
            accept(edit.mix, x, y, &T::params);
            return x == y;
        }))
        return false;
    if (!entriesMatch(a.fx, b.fx, [&](model::Id id, model::FxInstance x, const auto& y) {
            accept(edit.mix, x, y, &model::FxInstance::wet, &model::FxInstance::bypass);
            if (x.patch && y.patch && *x.patch != *y.patch) {
                x.patch = y.patch;
                edit.patches.push_back(id);
            }
            return x == y;
        }))
        return false;
    const bool routes =
        entriesMatch(a.routes, b.routes, [&](model::Id, model::Route x, const model::Route& y) {
            // A MIDI route is never encoded: its mute is a value.
            if (x.midi && !x.from.midiDevice) {
                accept(edit.mix, x, y, &model::Route::mute);
                return x == y;
            }
            // A rack send's level and mute: it is never encoded, so any level is a mix
            // value (publishMix, syncMix).
            if (!x.midi && x.from.module && model::rackSendHome(a, x) &&
                model::rackSendHome(b, y)) {
                accept(edit.mix, x, y, &model::Route::volumeDb, &model::Route::mute);
                return x == y;
            }
            // Only sends between strips are plan edges; a level of exactly 0 dB
            // (with nothing else set) is summed without an encoder (plan_compile.cpp).
            if (!x.from.track || !(x.to.track || x.to.fx)) return false;
            if ((x.volumeDb != 0) != (y.volumeDb != 0)) return false;
            // A mute decides a send's encoding unless something else encodes
            // it anyway (plan_compile.cpp, Edge::encode): only then is it a value.
            const auto encoded = [](const model::Route& r) {
                return r.tap != model::Tap::PostFader || r.volumeDb != 0 || r.pan.percent ||
                       r.mono || r.phaseInvert;
            };
            if (x.mute != y.mute && !(x.to.track && encoded(x) && encoded(y))) return false;
            edit.mix |=
                x.volumeDb != y.volumeDb || x.pan.percent != y.pan.percent || x.mute != y.mute;
            x.mute = y.mute;
            x.volumeDb = y.volumeDb;
            if (x.pan.percent && y.pan.percent) x.pan = y.pan;
            return x == y;
        });
    if (!routes) return false;
    return entriesMatch(
        a.envelopes, b.envelopes,
        [&](model::Id id, const model::Envelope& x, const model::Envelope& y) {
            const model::EnvTarget& t = y.target;
            if (!model::holdsControl(t)) return false;
            // Only the points may differ, and a lane may hold a million of them: they are not
            // copied. All fields are named, so that a new one has to be decided on here.
            const auto& [target, mode, active, armed, visible, timebase, points] = x;
            if (std::tie(target, mode, active, armed, visible, timebase) !=
                std::tie(y.target, y.mode, y.active, y.armed, y.visible, y.timebase))
                return false;
            const bool written = model::writes(y.mode) && contains(holds, t);
            if (!written && !(points.size() == 1 && model::levelEnvelope(b, id) &&
                              y.points.front().value == controlValue(b, t, modules)))
                return false;
            // A route envelope's presence decides its send's encoding.
            if (t.object.kind == model::Kind::Route && points.empty() != y.points.empty())
                return false;
            edit.mix = true;
            auto& targets = written ? edit.stale : edit.levels;
            if (!contains(targets, t)) targets.push_back(t);
            return true;
        });
}

}  // namespace

// Every shortcut shares the same eligibility check. In particular, latest_
// can be the deferred edit itself until a replacement plan is published.
bool Engine::Impl::tryLiveEdit(const model::Session& session, const std::filesystem::path& dir) {
    auto* p = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    if (!control().backend_ || !control().latest_ || !p || control().rateSeekTarget_ ||
        control().rateLoopTarget_ || control().notificationReload_ || control().rateDeferred_ ||
        control().rateDeferredFrom_ || dir != p->projectDir ||
        (p->awaitsMedia && media_.sources() != p->preparedSources))  // it has come
        return false;
    PlanEdit edit;
    if (!classify(*control().latest_, session, *p, control().writeHolds_,
                  *plugins_.racks().catalog(), edit))
        return false;
    // A change needing two publication mechanisms must switch atomically.
    if (edit.scalar || control().scalarPending_) {
        if (edit.mix || !edit.patches.empty() || !p->rateEnabled ||
            !applyScalarRate(*p, session.project->playrate.rate))
            return false;
    } else if (!edit.patches.empty()) {
        if (edit.mix || !applyPatches(session, edit.patches)) return false;
    } else if (edit.mix) {
        // The control's value is the lane's: it plays until a compile draws the lane anew.
        const std::size_t levels = control().levelHolds_.size();
        for (const auto& target : edit.levels)
            if (!contains(control().levelHolds_, target)) control().levelHolds_.push_back(target);
        if (!applyMixValues(*p, session)) {
            control().levelHolds_.resize(levels);
            return false;
        }
        for (const auto& target : edit.stale)
            if (!contains(control().staleCurves_, target)) control().staleCurves_.push_back(target);
    } else if (!edit.metadata) {
        // Loading an unchanged session explicitly is a maintenance reload.
        return false;
    }
    control().latest_ = std::make_shared<const model::Session>(session);
    return true;
}

bool Engine::Impl::applyPatches(const model::Session& session,
                                const std::vector<model::Id>& changed) {
    // A compile resends every automated value at the new plan's first block
    // and lets automation the plug-in cleared play again (resetAutomation):
    // an FX with automation, or any cleared automation, compiles as before.
    if (plugins_.anyAutomationCleared()) return false;
    for (const model::Id id : changed) {
        // A frozen track's FX is in no plan; its instance waits to be pruned.
        if (model::frozenOwner(session, id) || !plugins_.patchable(id, *session.fx.find(id)))
            return false;
        if (detail::automated(session, id) || detail::modulated(session, id)) return false;
    }
    // From here the patches are applied. Whatever a plug-in reports that a
    // plan holds (latency, parameters, ports, activation, a restart) makes
    // this a compile, which finds those patches already applied. The patch
    // sequence moves before and after: plug-in outputs of blocks begun
    // before the last patch reached its instance carry an older value, and
    // the app drops any value other than the current one, as it drops a
    // replaced plan's. Odd in between is only a marker.
    shared_.handoff.patchSeq_.fetch_add(1);
    struct Even {
        std::atomic<std::uint64_t>& seq;
        ~Even() { seq.fetch_add(1); }
    } even{shared_.handoff.patchSeq_};
    for (const model::Id id : changed) {
        host::Instance& instance = *plugins_.find(id);
        const auto ports = [&] {
            return std::tuple{instance.audioInputChannels(), instance.audioOutputChannels(),
                              instance.acceptsNotes(),       instance.outputsNotes(),
                              instance.sidechainChannels(),  instance.auxOutputChannels()};
        };
        const auto before = ports();
        const bool active = instance.active();
        auto notes = plugins_.applyPatch(id, *session.fx.find(id), session);
        if (!notes) return false;  // the compile reports it
        if (notes->stateDirty &&
            std::find(control().dirtyStates_.begin(), control().dirtyStates_.end(), id) ==
                control().dirtyStates_.end())
            control().dirtyStates_.push_back(id);
        // A rescan of values or their text, reported after a patch, is not one.
        if (detail::rescansParamList(*notes) || !notes->paramsClear.empty() ||
            notes->restartError || notes->latencyChanged || plugins_.restarting(id) ||
            active != instance.active() || before != ports())
            return false;
    }
    ++control().patchEdits_;
    return true;
}

bool Engine::Impl::applyMixValues(detail::Plan& plan, const model::Session& session) {
    // Editing a route into an FX whose routes a latency change turned off
    // turns them on again: that takes a compile.
    if (!control().latest_->modulations.sameStorage(session.modulations))
        for (const auto& e : session.modulations) {
            const model::Modulation* was = control().latest_->modulations.find(e.id);
            if (was && *was != *e.value && e.value->target.object.kind == model::Kind::Fx &&
                plugins_.modulationDisabled(e.value->target.object))
                return false;
        }
    // The callback takes values at its next block, the renderer where it is
    // rendering, up to the render-ahead later in the stream. An edit both read
    // compiles, and so does one the callback reads while an earlier one the
    // renderer reads is still ahead of what the callback has played: until
    // then the two would play neither session. Either way both then switch at
    // the handover.
    const auto changes = detail::changedExecutors(plan, session);
    const auto epoch = shared_.xport.epoch_.load(std::memory_order_acquire);
    const bool renderedAhead = control().renderedAheadEpoch_ == epoch &&
                               playedStream(epoch) < control().renderedAheadUntil_;
    if (changes.live && (changes.rendered || renderedAhead)) return false;
    // First the knobs, so that one is never heard where it stood before the hand that holds it.
    plugins_.racks().applyParams(session);
    detail::publishMix(plan, session, playedHolds(), control().releasedHolds_);
    control().releasedHolds_.clear();
    // The renderer takes it no later than the start of its next block.
    if (changes.rendered) {
        control().renderedAheadEpoch_ = epoch;
        control().renderedAheadUntil_ =
            shared_.rendered.renderedStream_.load(std::memory_order_acquire) +
            start_.options_.renderBlock;
    }
    control().holdsPending_ = false;
    ++control().mixEdits_;
    return true;
}

std::map<model::Id, double> Engine::Impl::modulationOffsets() const {
    std::map<model::Id, double> out;
    const auto* p = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    if (!p || !p->modOffsets) return out;
    const auto add = [&](model::Id id, int slot) {
        if (slot >= 0)
            out.emplace(
                id, p->modOffsets[static_cast<std::size_t>(slot)].load(std::memory_order_relaxed));
    };
    for (std::size_t i = 0; i < p->modEdges.size() && i < p->modOffsetOf.size(); ++i)
        add(p->modEdges[i].route, p->modOffsetOf[i]);
    for (const auto& [cable, slot] : p->cableOffsetOf) add(cable, slot);
    return out;
}

bool Engine::Impl::releasesStaleCurve() const {
    return std::any_of(control().staleCurves_.begin(), control().staleCurves_.end(),
                       [&](const auto& t) { return !contains(control().writeHolds_, t); });
}

std::vector<model::EnvTarget> Engine::Impl::playedHolds() const {
    auto holds = control().writeHolds_;
    holds.insert(holds.end(), control().levelHolds_.begin(), control().levelHolds_.end());
    return holds;
}

void Engine::Impl::applyPendingHolds() {
    auto* p = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    if (!control().holdsPending_ || !p || !control().latest_ || control().rateDeferred_) return;
    detail::publishMix(*p, *control().latest_, playedHolds(), control().releasedHolds_);
    control().releasedHolds_.clear();
    control().holdsPending_ = false;
}

bool Engine::Impl::setWriteHolds(std::vector<model::EnvTarget> holds, bool apply) {
    if (holds == control().writeHolds_) return false;
    // Kept until a publication takes them, so a re-hold before then still
    // releases the lane's latch.
    for (const auto& t : control().writeHolds_)
        if (!contains(holds, t) && !contains(control().releasedHolds_, t))
            control().releasedHolds_.push_back(t);
    control().writeHolds_ = std::move(holds);
    control().holdsPending_ = true;         // until a plan carries them
    if (releasesStaleCurve()) return true;  // the released curve is stale: compile it
    if (apply) applyPendingHolds();
    return false;
}

}  // namespace supple::engine
