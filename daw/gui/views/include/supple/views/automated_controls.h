// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The strips' controls that a drawn curve plays now, and what they show: the curve's value at the
// playhead. The app reads them each pass (LiveAutomation) for the track panel and the mixer.
#pragma once

#include <map>
#include <string>
#include <string_view>

#include "supple/model/session.h"

namespace supple::views {

// By strip or VCA group, then by the envelope's parameter.
using AutomatedControls = std::map<model::Id, std::map<std::string, double, std::less<>>>;

inline bool automated(const AutomatedControls& now, model::Id strip, std::string_view param) {
    const auto at = now.find(strip);
    return at != now.end() && at->second.find(param) != at->second.end();
}

inline bool panAutomated(const AutomatedControls& now, model::Id strip) {
    return automated(now, strip, "pan") || automated(now, strip, "width") ||
           automated(now, strip, "pan_left") || automated(now, strip, "pan_right");
}

// `track` with the values its controls show. `room` holds them where a curve plays one.
inline const model::Track& shownTrack(const AutomatedControls& now, model::Id id,
                                      const model::Track& track, model::Track& room) {
    const auto at = now.find(id);
    if (at == now.end()) return track;
    room = track;
    const auto show = [&](const char* param, double& field) {
        if (const auto value = at->second.find(param); value != at->second.end())
            field = value->second;
    };
    show("volume", room.volumeDb);
    show("pan", room.pan);
    show("width", room.width);
    show("pan_left", room.panLeft);
    show("pan_right", room.panRight);
    double mute = room.mute ? 1 : 0;
    show("mute", mute);
    room.mute = mute >= 0.5;
    return room;
}

}  // namespace supple::views
