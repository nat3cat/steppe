// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <memory>
#include <utility>

#include "supple/model/session.h"
#include "supple/ui/node.h"
#include "supple/views/selection.h"
#include "supple/views/track_layout.h"

using namespace supple;
using views::Selection;
using Focus = views::Selection::Focus;
using Ids = views::Selection::Ids;

namespace {

model::Id tr(std::uint32_t n) { return {model::Kind::Track, n}; }
model::Id it(std::uint32_t n) { return {model::Kind::Item, n}; }
model::Id cl(std::uint32_t n) { return {model::Kind::Clip, n}; }
template <class T>
std::shared_ptr<const T> make(T value) {
    return std::make_shared<const T>(std::move(value));
}

}  // namespace

TEST_CASE("selection: a track click takes one, Ctrl toggles, Shift extends in the view's order") {
    const model::Session session;
    const Ids order{tr(1), tr(4), tr(2), tr(3)};
    Selection s;
    s.clickTrack(session, tr(4), 0, order);
    CHECK(s.tracks() == Ids{tr(4)});
    CHECK(s.focusOn(Focus::Tracks));
    s.clickTrack(session, tr(3), ui::kShift, order);
    CHECK(s.tracks() == Ids{tr(4), tr(2), tr(3)});
    s.clickTrack(session, tr(1), ui::kShift, order);  // from the same track, the other way
    CHECK(s.tracks() == Ids{tr(1), tr(4)});
    s.clickTrack(session, tr(3), ui::kCtrl, order);
    CHECK(s.tracks() == Ids{tr(1), tr(4), tr(3)});
    s.clickTrack(session, tr(4), ui::kCtrl, order);
    CHECK(s.tracks() == Ids{tr(1), tr(3)});
    // A press that may drag the selection keeps it.
    s.clickTrack(session, tr(3), views::kSelectKeep, order);
    CHECK(s.tracks() == Ids{tr(1), tr(3)});
    s.clickTrack(session, tr(2), views::kSelectKeep, order);
    CHECK(s.tracks() == Ids{tr(2)});
}

TEST_CASE("selection: the focus is on what was selected last") {
    Selection s;
    CHECK(s.focusOn(Focus::Items));
    s.selectTracks({tr(1)});
    s.selectItems({it(1)});
    CHECK(s.focusOn(Focus::Items));
    s.selectTracks({tr(1)});
    CHECK(s.focusOn(Focus::Tracks));
    s.selectItems({});  // a press on empty lanes: the tracks stay what Delete takes
    CHECK(s.focusOn(Focus::Tracks));
    s.focusEnvelope(true);
    CHECK(s.focusOn(Focus::Envelope));
    s.focusEnvelope(false);
    CHECK(s.focusOn(Focus::Items));
    s.selectClips({});  // an empty launcher cell
    CHECK(s.focusOn(Focus::Clips));
    s.selectClips({cl(1)});
    CHECK(s.focusOn(Focus::Clips));
    s.focusEnvelope(false);  // it was not there
    CHECK(s.focusOn(Focus::Clips));
    s.selectClips({});  // the last clip taken back or deleted
    CHECK(s.focusOn(Focus::Clips));
    s.leaveClips();  // a press elsewhere
    CHECK(s.focusOn(Focus::Items));
    s.selectTracks({tr(1)});
    s.leaveClips();  // it was not there
    CHECK(s.focusOn(Focus::Tracks));
}

TEST_CASE("selection: another project starts with nothing selected; a restored one keeps its own") {
    Selection s;
    s.selectTracks({tr(1)});
    s.follow(1);  // the first project named is the one it was made in
    CHECK(s.tracks() == Ids{tr(1)});
    s.selectClips({cl(1)});
    s.follow(1);
    CHECK(s.clips() == Ids{cl(1)});
    s.follow(2);
    CHECK(s.tracks().empty());
    CHECK(s.clips().empty());
    CHECK(s.focusOn(Focus::Items));
    s.restore(3, {tr(2)}, {it(2)});
    s.follow(3);
    CHECK(s.tracks() == Ids{tr(2)});
    CHECK(s.items() == Ids{it(2)});
}

TEST_CASE("selection: the revision counts changes only, and what is gone or hidden drops out") {
    // Tracks 1 to 3; item n and clip n are on track n.
    auto holding = [](const Ids& items, const Ids& clips) {
        model::Session session;
        for (std::uint32_t n : {1, 2, 3})
            session.tracks = session.tracks.with(tr(n), 1, make(model::Track{}));
        for (model::Id id : items) {
            model::Item item;
            item.track = tr(id.n);
            session.items = session.items.with(id, 1, make(std::move(item)));
        }
        for (model::Id id : clips) {
            model::Clip clip;
            clip.track = tr(id.n);
            session.clips = session.clips.with(id, 1, make(std::move(clip)));
        }
        return session;
    };
    Selection s;
    s.selectTracks({tr(1), tr(2)});
    s.selectItems({it(1), it(2), it(3)});
    s.selectClips({cl(1), cl(2), cl(3)});
    const auto before = s.revision();
    s.selectClips({cl(1), cl(2), cl(3)});
    s.keepShown(holding({it(1), it(2), it(3)}, {cl(1), cl(2), cl(3)}),
                [](model::Id) { return false; });
    CHECK(s.revision() == before);
    // Two of the objects are removed; the first track is in a closed folder.
    s.keepShown(holding({it(1), it(3)}, {cl(1), cl(2)}), [](model::Id id) { return id == tr(1); });
    CHECK(s.revision() > before);
    CHECK(s.tracks() == Ids{tr(2)});
    CHECK(s.items() == Ids{it(3)});
    CHECK(s.clips() == Ids{cl(2)});
    CHECK(s.focusOn(Focus::Clips));  // Delete still means the launcher
    // The track Shift+click extended from is gone: the click starts anew.
    s.clickTrack(model::Session{}, tr(3), ui::kShift, {tr(1), tr(2), tr(3)});
    CHECK(s.tracks() == Ids{tr(3)});
}
