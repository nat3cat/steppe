// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/performance_controls.h"

#include <algorithm>

#include "playback/plan_internal.h"
#include "supple/engine/fx_queries.h"
#include "supple/model/active_take.h"

namespace supple::engine {

namespace {

void hear(detail::HeardControls& held, const host::Event& e) {
    if (e.kind == host::Event::Kind::Midi) held.hear(detail::controlOf(e.midi));
}

}  // namespace

void rest(detail::HeardControls& held) {
    for (const midi::Control& c : detail::letGo(held.held())) held.hear(c);
}

bool hasInstrument(EngineApp& app, const model::Session& s, const model::Take& take) {
    return std::any_of(take.chain.begin(), take.chain.end(), [&](model::Id id) {
        const model::FxInstance* fx = s.fx.find(id);
        if (!fx || fx->offline) return false;
        const auto accepts = app.fx().acceptsNotes(id, *fx);
        return accepts && *accepts;
    });
}

ControlTrail::ControlTrail(EngineApp& app, const PerformanceTrack& in)
    : app_(app), in_(in), whole_(events()) {
    play(now.played, INT64_MIN, in_.clock.start());
}

void ControlTrail::cleared() { left_ = events(); }

std::vector<detail::TimedEvent> ControlTrail::events() const {
    const model::Session s = app_.view();
    std::vector<model::Id> items;
    for (const auto& e : s.items) {
        const model::Take* take = model::activeTake(s, &*e.value);
        if (e.value->track == in_.track && take && !hasInstrument(app_, s, *take))
            items.push_back(e.id);
    }
    return detail::itemEvents(s, items, 0, in_.clock.rate(), {});
}

void ControlTrail::play(detail::HeardControls& held, std::int64_t from, std::int64_t to) const {
    auto it = std::partition_point(whole_.begin(), whole_.end(),
                                   [&](const detail::TimedEvent& e) { return e.sample < from; });
    for (; it != whole_.end() && it->sample < to; ++it) hear(held, it->event);
}

void ControlTrail::arrangement(std::int64_t from, std::int64_t to) {
    const PerformanceClock& clock = in_.clock;
    for (std::int64_t f = from; f < to;) {
        const std::int64_t end = std::min(to, clock.nextWrap(f)), song = clock.song(f);
        if (f != from) {
            rest(now.played);
            play(now.played, INT64_MIN, song);
        }
        play(now.played, song, song + (end - f));
        f = end;
    }
}

void ControlTrail::reach(Place& place, std::int64_t f) const {
    // An edge can round to the sample after it.
    const std::int64_t last = in_.clock.start() + f + 1;
    for (; place.left < left_.size() && left_[place.left].sample <= last; ++place.left)
        hear(place.laid, left_[place.left].event);
}

std::vector<midi::Control> ControlTrail::returning(Place& place, std::int64_t f) const {
    detail::HeardControls next = place.laid;
    rest(next);
    play(next, INT64_MIN, in_.clock.start() + f + 2);  // as far as reach()
    reach(place, f);
    auto out = detail::changed(place.laid.held(), next.held());
    place.laid = std::move(next);
    rest(place.played);
    play(place.played, INT64_MIN, in_.clock.song(f));
    return out;
}

}  // namespace supple::engine
