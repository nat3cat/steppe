// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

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
    s.selectClips({}, true);  // an empty launcher cell
    CHECK(s.focusOn(Focus::Clips));
    s.selectClips({cl(1)});
    CHECK(s.focusOn(Focus::Clips));
    s.focusEnvelope(false);  // it was not there
    CHECK(s.focusOn(Focus::Clips));
    s.selectClips({});  // the launcher let go of it
    CHECK(s.focusOn(Focus::Items));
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

TEST_CASE("selection: the revision counts changes only, and gone tracks and items drop out") {
    Selection s;
    s.selectTracks({tr(1), tr(2)});
    s.selectItems({it(1), it(2)});
    const auto before = s.revision();
    s.selectItems({it(1), it(2)});
    s.drop([](model::Id) { return false; }, [](model::Id) { return false; });
    CHECK(s.revision() == before);
    s.drop([](model::Id id) { return id == tr(1); }, [](model::Id id) { return id == it(2); });
    CHECK(s.revision() > before);
    CHECK(s.tracks() == Ids{tr(2)});
    CHECK(s.items() == Ids{it(1)});
    // The track Shift+click extended from is gone: the click starts anew.
    s.clickTrack(model::Session{}, tr(3), ui::kShift, {tr(1), tr(2), tr(3)});
    CHECK(s.tracks() == Ids{tr(3)});
}
