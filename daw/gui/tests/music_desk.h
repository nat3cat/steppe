// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A small song and a music draft in it, for the tests of the editor's rules
// that need no window.
#pragma once
#include <supple/model/session.h>
#include <memory>
#include <utility>
#include "music/music_draft.h"

namespace supple::gui::test {
using model::Id;
using model::Kind;

template <class T>
std::shared_ptr<const T> make(T value) {
    return std::make_shared<const T>(std::move(value));
}

// Channel tr_1 with item it_1 from beat 8 to 12, and rack rk_1 on it with a
// Notes module mo_1.
struct Desk {
    model::Session song = model::Session::create();
    Id track{Kind::Track, 1}, item{Kind::Item, 1}, take{Kind::Take, 1};
    Id rack{Kind::Rack, 1}, notes{Kind::Module, 1};
    music_draft::Draft draft;

    Desk() {
        song.tracks = song.tracks.with(track, 1, make(model::Track{}));
        model::Item it;
        it.track = track;
        it.position = 8;
        it.length = 4;
        it.takes = {take};
        it.activeTake = take;
        song.items = song.items.with(item, 1, make(it));
        model::Rack r;
        r.track = track;
        song.racks = song.racks.with(rack, 1, make(r));
        model::RackModule m;
        m.rack = rack;
        m.type = model::kNotesModule;
        song.modules = song.modules.with(notes, 1, make(m));
        draft.source = "note(0, 'C4', 1)";
        draft.position = 2;
        draft.length = "4";
        draft.seed = "7";
    }
};
}  // namespace supple::gui::test
