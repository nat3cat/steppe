// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"
#include "supple/model/versions.h"
using namespace supple;
using namespace supple::model;

TEST_CASE("audio warp maps original source seconds and survives slip split and rate edits") {
    Take t;
    t.startOffset = 2;
    t.playrate = 2;
    t.stretchMarkers = {{2, 0, 0}, {3, 0.75, 0}, {4, 1, 0}};
    CHECK(audioSourceAt(t, 0.375) == doctest::Approx(2.5));
    CHECK(audioItemAt(t, 2.5) == doctest::Approx(0.375));
    CHECK(audioSourceAt(t, -0.5) == doctest::Approx(1));
    CHECK(audioSourceAt(t, 1.5) == doctest::Approx(5));
    const auto original = t;
    rebaseAudioTake(t, 0.5);
    for (double x : {-0.25, 0., 0.125, 0.5, 1.})
        CHECK(audioSourceAt(t, x) == doctest::Approx(audioSourceAt(original, x + 0.5)));
    slipAudioTake(t, 1.25);
    CHECK(audioSourceAt(t, 0) == doctest::Approx(audioSourceAt(original, 0.5) + 1.25));
    rateAudioTake(t, 1);
    CHECK(audioSourceAt(t, 0.5) == doctest::Approx(audioSourceAt(original, 0.75) + 1.25));
    t.stretchMarkers[1].itemPos = t.stretchMarkers[0].itemPos;
    CHECK_FALSE(validateWarpMap(t));
    CHECK_FALSE(activeWarp(t));
}

TEST_CASE("an unwarped take without preserved pitch maps source time at playback speed") {
    // Playback reads the source at playrate x pitch ratio; a split rebases there.
    Take t;
    t.startOffset = 1;
    t.playrate = 1.5;
    t.preservePitch = false;
    t.pitch = 12;  // twice as fast again
    CHECK(audioSpeed(t) == doctest::Approx(3));
    CHECK(audioSourceAt(t, 2) == doctest::Approx(7));
    CHECK(audioItemAt(t, 7) == doctest::Approx(2));
    rebaseAudioTake(t, 2);
    CHECK(t.startOffset == doctest::Approx(7));
    t.preservePitch = true;
    CHECK(audioSpeed(t) == doctest::Approx(1.5));
}

TEST_CASE("the map of a loop is that of one pass, repeated without a break") {
    // Of audio of 3 s from second 2 on: a pass plays 2..5 in 2.2 s.
    Take t;
    t.startOffset = 2;
    t.playrate = 2;
    t.stretchMarkers = {{2, 0, 0}, {3, 1.2, 0}, {5, 2.2, 0}};
    const AudioWarpMap map(t, 3);
    CHECK(map.passSeconds() == doctest::Approx(2.2));
    double last = -100;
    for (double x = -5; x < 9; x += .1) {
        CAPTURE(x);
        const double at = map.sourceAt(x);
        CHECK(at > last);
        last = at;
        CHECK(map.sourceAt(x + 2.2) == doctest::Approx(at + 3));
        CHECK(map.itemAt(at) == doctest::Approx(x));
    }
    CHECK(map.sourceAt(2.2 + 1.2) == doctest::Approx(6));  // the first marker's audio again
    CHECK(map.inMarkedPass(3.4) == doctest::Approx(1.2));
    CHECK(map.inMarkedPass(-1) == doctest::Approx(1.2));
    // Without markers a loop runs at the take's speed.
    t.stretchMarkers.clear();
    const AudioWarpMap plain(t, 3);
    CHECK(plain.passSeconds() == doctest::Approx(1.5));
    CHECK(plain.sourceAt(4) == doctest::Approx(10));
    CHECK(plain.itemAt(10) == doctest::Approx(4));
    // And an item that doesn't loop has no passes.
    CHECK(AudioWarpMap(t).passSeconds() == 0);
    CHECK(AudioWarpMap(t).inMarkedPass(7) == 7);
}

TEST_CASE("takes that start elsewhere in their files loop at the same times") {
    Take a;
    a.startOffset = .1;
    a.stretchMarkers = {{.1, 0, 0}, {.6, .4, 0}};
    Take b = a;
    slipAudioTake(b, 1.7);
    const AudioWarpMap first(a, 2), second(b, 2);
    for (double x = -1; x < 7; x += .13)
        CHECK(second.sourceAt(x) == doctest::Approx(first.sourceAt(x) + 1.7));
}

TEST_CASE("anchoring a map keeps it, and with it the length of a loop's pass") {
    Take t;
    t.startOffset = .5;
    SUBCASE("without markers") {}
    SUBCASE("with markers that end inside the pass") {
        t.stretchMarkers = {{.4, -.1, 0}, {1, .7, 0}, {1.5, 1.1, 0}};
    }
    SUBCASE("with markers past the end of the pass, from before it looped") {
        t.stretchMarkers = {{.5, 0, 0}, {1, .7, 0}, {3, 2, 0}, {6, 5.5, 0}};
    }
    Take anchored = t;
    anchorWarp(anchored, 9, 2);
    const AudioWarpMap before(t, 2), after(anchored, 2);
    const auto& markers = anchored.stretchMarkers;
    CHECK(markers.back().itemPos - markers.front().itemPos ==
          doctest::Approx(before.passSeconds()));
    CHECK(markers.back().sourcePos - markers.front().sourcePos == doctest::Approx(2));
    for (double x = -1; x < 9; x += .13)
        CHECK(after.sourceAt(x) == doctest::Approx(before.sourceAt(x)));
    const auto count = markers.size();
    anchorWarp(anchored, 9, 2);
    CHECK(anchored.stretchMarkers.size() == count);
    // Moving a marker inside leaves the pass as long as it was.
    if (count > 2) {
        anchored.stretchMarkers[1].itemPos -= .1;
        CHECK(AudioWarpMap(anchored, 2).passSeconds() == doctest::Approx(before.passSeconds()));
    }
    // An item that doesn't loop is marked at its ends.
    Take once;
    once.startOffset = .5;
    once.playrate = 2;
    anchorWarp(once, 3);
    CHECK(once.stretchMarkers == std::vector<StretchMarker>{{.5, 0, 0}, {6.5, 3, 0}});
}

TEST_CASE("a take cut in a later pass of its loop plays on from there") {
    Take t;
    t.startOffset = .5;
    t.stretchMarkers = {{.5, 0, 0}, {1.5, .7, 0}, {2.5, 2.1, 0}};
    Take right = t;
    rebaseAudioTake(right, 5.3, 2);
    const AudioWarpMap before(t, 2), after(right, 2);
    CHECK(right.startOffset == doctest::Approx(before.sourceAt(5.3)));
    for (double x = -1; x < 7; x += .13)
        CHECK(after.sourceAt(x) == doctest::Approx(before.sourceAt(x + 5.3)));
}

TEST_CASE("warp peers loop together, over audio of one length") {
    double frames = 96000;
    bool loops = true;
    std::string error;
    SUBCASE("equally long") {}
    SUBCASE("one is longer") {
        frames = 96001;
        error = "warp.peers";
    }
    SUBCASE("one plays once") {
        loops = false;
        error = "warp.peers";
    }
    EditTxn tx(Session::create(), 1);
    Track tr;
    tr.parent = kMaster;
    const auto track = tx.create(tr);
    tx.modify<Track>(kMaster, [&](auto& m) { m.children.push_back(track); });
    for (const bool first : {true, false}) {
        MediaSource md;
        md.path = first ? "a.wav" : "b.wav";
        md.sampleRate = 48000;
        md.frames = first ? 96000 : static_cast<std::int64_t>(frames);
        Take t;
        t.source = tx.create(md);
        t.stretchMarkers = {{0, 0, 0}, {.6, .5, 0}, {2, 2, 0}};
        t.warpPeers = {{Kind::Take, 1}, {Kind::Take, 2}};
        if (!first) slipAudioTake(t, .3);
        Item item;
        item.track = track;
        item.length = 12;
        item.loop = first || loops;
        item.takes = {tx.create(t)};
        item.activeTake = item.takes[0];
        tx.create(item);
    }
    const auto made = tx.commit();
    if (error.empty())
        CHECK(made);
    else
        CHECK(requireError(made).code == error);
}

TEST_CASE("audio warp schema 2.2 round trip keeps object markers hits and typed peer references") {
    EditTxn tx(Session::create(), 1);
    Track tr;
    tr.parent = kMaster;
    const auto track = tx.create(tr);
    tx.modify<Track>(kMaster, [&](auto& m) { m.children.push_back(track); });
    MediaSource md;
    md.path = "hits.wav";
    md.sampleRate = 48000;
    md.frames = 96000;
    const auto source = tx.create(md);
    Take t;
    t.source = source;
    t.stretchMarkers = {{0, 0, 0}, {0.6, 0.5, 0}, {2, 2, 0}};
    t.transients = Transients{"flux-v1", "identity", .7, {.1, .6}};
    const auto take = tx.create(t);
    Item item;
    item.track = track;
    item.length = 4;
    item.takes = {take};
    item.activeTake = take;
    tx.create(item);
    auto session = requireValue(tx.commit());
    const auto saved = serializeProject(session);
    CHECK(saved.find("supple.project/2.33") != std::string::npos);
    CHECK(saved.find("source_pos") != std::string::npos);
    auto reopened = requireValue(parseProject(saved));
    CHECK(serializeProject(reopened) == saved);
    CHECK(reopened.takes.find(take)->transients == t.transients);
    auto old = projectToJson(session);
    old["schema"] = "supple.project/2.1";
    old["takes"][take.str()].asObject().erase("transients");
    REQUIRE(projectFromJson(old));
    t.warpPeers = {take};
    const Id fresh{Kind::Take, take.n + 10};
    const auto remapped = remapIds(toJson(t), schemaOf<Take>().jsonSchema(), {{take, fresh}});
    CHECK(remapped.find("warp_peers")->at(0).asString() == fresh.str());
}
