// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/stretched_together.h"

#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::model;

namespace {
// Two files of one recording and one of another, each played by an item of its own.
struct Mics {
    Session session = Session::create();
    Id takes[3], items[3];

    Mics() {
        EditTxn t(session, 1);
        Track track;
        track.parent = kMaster;
        const Id on = t.create(track);
        t.modify<Track>(kMaster, [&](Track& m) { m.children.push_back(on); });
        for (std::size_t i = 0; i < 3; ++i) {
            MediaSource md{"rec/" + std::to_string(i) + ".wav", "", "wav", 48000, 1, 192000, {}};
            md.recording = i < 2 ? "one" : "another";
            Take take;
            take.source = t.create(md);
            takes[i] = t.create(take);
            Item item;
            item.track = on;
            item.length = 8;
            item.takes = {takes[i]};
            item.activeTake = takes[i];
            items[i] = t.create(item);
        }
        session = requireValue(t.commit());
    }
    template <class T, class Fn>
    void edit(Id id, Fn&& fn) {
        EditTxn t(session, session.version + 1);
        t.modify<T>(id, fn);
        session = requireValue(t.commit());
    }
    std::vector<Id> with(std::size_t i) const { return StretchedTogether(session).with(takes[i]); }
    std::vector<Id> both() const { return {takes[0], takes[1]}; }
    std::vector<Id> only(std::size_t i) const { return {takes[i]}; }
};
}  // namespace

TEST_CASE("files of one recording at one speed are stretched together") {
    Mics m;
    CHECK(m.with(0) == m.only(0));  // nothing is stretched
    for (const Id take : m.takes) m.edit<Take>(take, [](Take& t) { t.playrate = .9; });
    CHECK(m.with(0) == m.both());
    CHECK(m.with(1) == m.both());
    CHECK(m.with(2) == m.only(2));
    CHECK(StretchedTogether(m.session).with(std::set<Id>{m.takes[1], m.takes[2]}).size() == 3);

    SUBCASE("wherever they are read and placed") {
        m.edit<Take>(m.takes[1], [](Take& t) { t.startOffset = 1.5; });
        m.edit<Item>(m.items[1], [](Item& item) { item.position = 12; });
        CHECK(m.with(0) == m.both());
    }
    SUBCASE("not at another speed") {
        m.edit<Take>(m.takes[1], [](Take& t) { t.playrate = .95; });
        CHECK(m.with(0) == m.only(0));
    }
    SUBCASE("not at another pitch") {
        m.edit<Take>(m.takes[1], [](Take& t) { t.pitch = 1; });
        CHECK(m.with(0) == m.only(0));
    }
    SUBCASE("not one that is resampled") {
        m.edit<Take>(m.takes[1], [](Take& t) { t.preservePitch = false; });
        CHECK(m.with(0) == m.only(0));
        CHECK(m.with(1) == m.only(1));
    }
    SUBCASE("not one with stretch markers") {
        m.edit<Take>(m.takes[1],
                     [](Take& t) { t.stretchMarkers = {{0, 0, 0}, {1, 1.2, 0}, {4, 4, 0}}; });
        CHECK(m.with(0) == m.only(0));
    }
}

TEST_CASE("files of one recording with one warp are stretched together") {
    Mics m;
    for (const Id take : m.takes)
        m.edit<Take>(take, [](Take& t) { t.stretchMarkers = {{0, 0, 0}, {1, 1.2, 0}, {4, 4, 0}}; });
    CHECK(m.with(0) == m.both());
    SUBCASE("wherever the item begins") {
        m.edit<Take>(m.takes[1], [](Take& t) { rebaseAudioTake(t, .7); });
        CHECK(m.with(0) == m.both());
    }
    SUBCASE("not with another") {
        m.edit<Take>(m.takes[1], [](Take& t) { t.stretchMarkers[1].itemPos = 1.3; });
        CHECK(m.with(0) == m.only(0));
    }
    SUBCASE("not when one of them loops") {
        m.edit<Item>(m.items[1], [](Item& item) { item.loop = true; });
        CHECK(m.with(0) == m.only(0));
    }
    SUBCASE("a bundle keeps to itself") {
        EditTxn t(m.session, m.session.version + 1);
        for (const std::size_t i : {1, 2})
            t.modify<Take>(m.takes[i],
                           [&](Take& take) { take.warpPeers = {m.takes[1], m.takes[2]}; });
        m.session = requireValue(t.commit());
        CHECK(m.with(0) == m.only(0));
        CHECK(m.with(1) == std::vector<Id>{m.takes[1], m.takes[2]});
    }
}

TEST_CASE("a project says which files were recorded together") {
    const Mics m;
    const std::string saved = serializeProject(m.session);
    const Session again = requireValue(parseProject(saved));
    CHECK(serializeProject(again) == saved);
    for (std::size_t i = 0; i < 3; ++i) {
        const auto* media = again.media.find(*again.takes.find(m.takes[i])->source);
        CHECK(media->recording == (i < 2 ? "one" : "another"));
    }
    // One without company says nothing.
    Mics alone;
    const Id media = *alone.session.takes.find(alone.takes[2])->source;
    for (std::size_t i = 0; i < 2; ++i)
        alone.edit<MediaSource>(*alone.session.takes.find(alone.takes[i])->source,
                                [](MediaSource& md) { md.recording.clear(); });
    alone.edit<MediaSource>(media, [](MediaSource& md) { md.recording.clear(); });
    CHECK(serializeProject(alone.session).find("\"recording\"") == std::string::npos);
}
