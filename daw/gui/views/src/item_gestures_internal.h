// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the files of ItemGestures and its drags share: where items and
// envelopes are, in beats and on screen.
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
// plugin envelopes) or its item (a take's: positions are beats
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

// The envelope's points at beats, as the gestures hold them and env.points.set takes them: those of
// an envelope kept in seconds are made in `room`.
const std::vector<model::EnvPoint>& beatPoints(const model::Session& s, const model::Envelope& env,
                                               std::vector<model::EnvPoint>& room);

// An item's face on screen, moved in time and rows, or with an end moved
// (beats). Nullopt off the rows.
struct FaceChange {
    double beats = 0;
    int rows = 0;
    double start = 0, end = 0;
};
std::optional<ui::Rect> itemFace(const ArrangeView& v, const model::Item& it,
                                 const FaceChange& by = {});

inline constexpr double kMinLength = 1.0 / 64;  // the shortest an item can be, in beats

inline const model::Item* itemOf(const model::Session& s, model::Id id) { return s.items.find(id); }

inline bool isMidi(const model::Take* t) {
    return t && t->source && t->source->kind == model::Kind::Midi;
}

}  // namespace supple::views
