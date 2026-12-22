// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the files of ItemGestures share (item_gestures.cpp, item_edits.cpp,
// item_menus.cpp): where items and envelopes are, in beats and on screen.
#pragma once

#include <optional>

#include "supple/views/arrange.h"
#include "supple/views/item_gestures.h"

namespace supple::views {

// An item's start and length in beats, whatever its timebase follows.
inline double startBeat(const model::Session& s, const model::Item& it) {
    return model::itemSpan(s, it).startBeat;
}
inline double lengthBeats(const model::Session& s, const model::Item& it) {
    return model::itemLengthBeats(s, it);
}

// Where an envelope's points live on screen: its lane (track, route and
// plugin envelopes) or its item (a take's, gap log #22: positions are beats
// from the item's start).
struct EnvFrame {
    ui::Rect area;
    double offsetBeats = 0;
    EnvScale scale;
    float y(double value) const {
        return area.bottom() - static_cast<float>(scale.toNorm(value)) * area.h;
    }
    double value(float yPos) const {
        return scale.fromNorm(static_cast<double>((area.bottom() - yPos) / area.h));
    }
};
std::optional<EnvFrame> envFrame(const ArrangeView& v, model::Id id, const model::Envelope& env);

inline const model::Item* itemOf(const model::Session& s, model::Id id) { return s.items.find(id); }

inline const model::Take* activeTake(const model::Session& s, const model::Item& it) {
    return it.activeTake ? s.takes.find(*it.activeTake) : nullptr;
}
inline bool isMidi(const model::Take* t) {
    return t && t->source && t->source->kind == model::Kind::Midi;
}

}  // namespace supple::views
