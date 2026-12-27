// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/stretched_together.h"

#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "supple/model/audio_warp.h"
#include "supple/model/recordings.h"
#include "supple/model/schemas.h"
#include "supple/model/session_edits.h"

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
    SUBCASE("a bundle brings its peers along") {
        EditTxn t(m.session, m.session.version + 1);
        for (const std::size_t i : {1, 2})
            t.modify<Take>(m.takes[i],
                           [&](Take& take) { take.warpPeers = {m.takes[1], m.takes[2]}; });
        m.session = requireValue(t.commit());
        for (std::size_t i = 0; i < 3; ++i)
            CHECK(m.with(i) == std::vector<Id>{m.takes[0], m.takes[1], m.takes[2]});
    }
}

TEST_CASE("every file of a recording has a say, whether it is played or not") {
    Mics m;
    const auto sourceOf = [&](std::size_t i) { return *m.session.takes.find(m.takes[i])->source; };
    const Id first = sourceOf(0), second = sourceOf(1);
    const auto run = [&](std::size_t i) { return StretchedTogether(m.session).of(m.takes[i]); };
    const auto leave = [&] {  // the second file's take goes
        EditTxn t(m.session, m.session.version + 1);
        removeItem(t, m.items[1]);
        m.session = requireValue(t.commit());
        REQUIRE_FALSE(m.session.takes.contains(m.takes[1]));
    };
    CHECK(run(0).files.size() == 1);  // nothing is stretched
    SUBCASE("at a speed") {
        for (const Id take : m.takes) m.edit<Take>(take, [](Take& t) { t.playrate = .9; });
        const auto both = run(0);
        CHECK(both.recording);
        CHECK(both.files == std::vector<StretchedRun::File>{{first}, {second}});
        CHECK(run(1).files == both.files);
        CHECK(run(1).takes[1].file == 1);
        m.edit<Take>(m.takes[1], [](Take& t) { t.playrate = .8; });
        CHECK(run(0).files == both.files);
        leave();
        CHECK(run(0).files == both.files);
        CHECK_FALSE(run(2).recording);  // it has no company
    }
    SUBCASE("along markers, from the first of them on") {
        for (const Id take : m.takes)
            m.edit<Take>(take, [](Take& t) {
                t.stretchMarkers = {{0, 0, 0}, {1, 1.2, 0}, {4, 4, 0}};
                rebaseAudioTake(t, .7);
            });
        const auto both = run(0);
        CHECK(both.from == 0);
        CHECK(both.files == std::vector<StretchedRun::File>{{first}, {second}});
        leave();
        CHECK(run(0).files == both.files);
    }
    SUBCASE("where it is slipped to") {
        for (const Id take : m.takes)
            m.edit<Take>(take,
                         [](Take& t) { t.stretchMarkers = {{0, 0, 0}, {1, 1.2, 0}, {4, 4, 0}}; });
        m.edit<Take>(m.takes[1], [](Take& t) { slipAudioTake(t, .02); });
        CHECK(run(0).files == std::vector<StretchedRun::File>{{first}, {second, .02}});
        CHECK(run(1).files == std::vector<StretchedRun::File>{{first, -.02}, {second}});
        // As far apart as another place of the song, each is heard with the others there.
        m.edit<Take>(m.takes[1], [](Take& t) { slipAudioTake(t, 1); });
        CHECK(run(0).takes.size() == 1);
        CHECK(run(0).files == std::vector<StretchedRun::File>{{first}, {second}});
        CHECK(run(1).files == std::vector<StretchedRun::File>{{first}, {second}});
    }
    SUBCASE("once, however often it came into the project") {
        for (const Id take : m.takes) m.edit<Take>(take, [](Take& t) { t.playrate = .9; });
        const auto both = run(0);
        EditTxn t(m.session, m.session.version + 1);
        const Id again = t.create(*m.session.media.find(second));
        t.modify<Take>(m.takes[1], [&](Take& take) { take.source = again; });
        m.session = requireValue(t.commit());
        CHECK(run(0).files == both.files);
        CHECK(run(1).takes[1].file == 1);
    }
}

TEST_CASE("a take keeps the files it was warped with") {
    Mics m;
    const auto sourceOf = [&](std::size_t i) { return *m.session.takes.find(m.takes[i])->source; };
    const Id first = sourceOf(0), second = sourceOf(1), stranger = sourceOf(2);
    const auto edit = [&](const auto& make) {
        EditTxn t(m.session, m.session.version + 1);
        const Session before = m.session;
        make(t, before);
        m.session = requireValue(t.commit());
    };
    const auto kept = [&](std::size_t i) { return m.session.takes.find(m.takes[i])->warpedWith; };
    const auto files = [&](std::size_t i) {
        return StretchedTogether(m.session).of(m.takes[i]).files;
    };
    using Files = std::vector<StretchedRun::File>;
    // The first microphone and the stranger are a bundle. The other microphone isn't played along.
    const std::set<Id> bundle{m.takes[0], m.takes[2]};
    edit([&](EditTxn& t, const Session&) {
        for (const Id take : bundle)
            t.modify<Take>(take, [&](Take& each) {
                each.stretchMarkers = {{0, 0, 0}, {1, 1.2, 0}, {4, 4, 0}};
                each.warpPeers = {bundle.begin(), bundle.end()};
            });
        t.modify<Take>(m.takes[2], [](Take& each) { slipAudioTake(each, .5); });
        keepWarpedWith(t, bundle);
    });
    CHECK(kept(0) == Files{{stranger, .5}});  // its own recording needs no word
    CHECK(kept(2) == Files{{first, -.5}, {second, -.5}});
    const Files all = files(0);
    CHECK(all == Files{{first}, {second}, {stranger, .5}});
    const auto leave = [&](std::size_t i) {
        edit([&](EditTxn& t, const Session&) { removeItem(t, m.items[i]); });
    };
    SUBCASE("also when their takes are gone") {
        const Session both = m.session;
        const Files others = files(2);
        leave(2);
        CHECK(m.session.takes.find(m.takes[0])->warpPeers.empty());
        CHECK(files(0) == all);
        m.session = both;
        leave(0);
        CHECK(files(2) == others);
        // Where they were, though it is slipped now.
        m.edit<Take>(m.takes[2], [](Take& take) { slipAudioTake(take, .1); });
        CHECK(files(2)[0].offset == doctest::Approx(-.6));
        const std::string saved = serializeProject(m.session);
        CHECK(serializeProject(requireValue(parseProject(saved))) == saved);
    }
    SUBCASE("where an edit put them") {
        edit([&](EditTxn& t, const Session& before) {
            t.modify<Take>(m.takes[0], [](Take& take) { slipAudioTake(take, .1); });
            keepWarpedWith(t, bundle, &before);
        });
        CHECK(files(0) == Files{{first}, {second}, {stranger, .4}});
        CHECK(kept(2) == Files{{first, -.4}, {second, -.4}});
    }
    SUBCASE("as they are linked") {
        edit([&](EditTxn& t, const Session&) { partRecordings(t, {second}); });
        CHECK(files(0) == Files{{first}, {stranger, .5}});
        CHECK(kept(2) == Files{{first, -.5}});
        edit([&](EditTxn& t, const Session&) { joinRecordings(t, {first, second}); });
        CHECK(files(0) == all);
        CHECK(kept(2) == Files{{first, -.5}, {second, -.5}});
        leave(0);
        const Files left = files(2);
        edit([&](EditTxn& t, const Session&) { partRecordings(t, {second}); });
        CHECK(files(2) == left);
    }
    SUBCASE("unless they are as long as no pass of its loop") {
        m.edit<MediaSource>(stranger, [](MediaSource& md) { md.frames = 96000; });
        leave(2);
        m.edit<Item>(m.items[0], [](Item& item) { item.loop = true; });
        CHECK(files(0) == Files{{first}, {second}});
    }
}

TEST_CASE("a file recorded alone is a recording of its own") {
    Mics m;
    const auto name = [&](const char* recording) {
        for (const Id take : m.takes)
            m.edit<MediaSource>(*m.session.takes.find(take)->source,
                                [&](MediaSource& md) { md.recording = recording; });
    };
    name("");
    m.edit<Take>(m.takes[0],
                 [](Take& t) { t.stretchMarkers = {{0, 0, 0}, {1, 1.2, 0}, {4, 4, 0}}; });
    // The part from 1.5 s on is an item of its own.
    EditTxn t(m.session, m.session.version + 1);
    Take right = *m.session.takes.find(m.takes[0]);
    rebaseAudioTake(right, 1.5);
    t.modify<Take>(m.takes[1], [&](Take& take) { take = right; });
    m.session = requireValue(t.commit());
    const auto run = [&](std::size_t i) { return StretchedTogether(m.session).of(m.takes[i]); };
    CHECK(run(0).recording);
    CHECK(run(1).recording);
    CHECK(m.with(1) == m.both());
    CHECK(run(1).files.size() == 1);
    CHECK(run(1).from == 0);  // where the first part begins, not where the cut is
    SUBCASE("but not two files with one map") {
        const Id other = *m.session.takes.find(m.takes[2])->source;
        m.edit<Take>(m.takes[1], [&](Take& take) { take.source = other; });
        CHECK(m.with(0) == m.only(0));
        CHECK(run(0).files.size() == 1);
    }
    SUBCASE("unless an older project left it open") {
        name("unknown");
        CHECK_FALSE(run(1).recording);
        CHECK(m.with(1) == m.only(1));
        CHECK(run(1).from == doctest::Approx(1.5));
    }
    SUBCASE("which a take at a speed goes through whole") {
        for (const Id take : m.takes)
            m.edit<Take>(take, [](Take& each) {
                each.stretchMarkers.clear();
                each.playrate = .9;
            });
        CHECK_FALSE(run(0).recording);
        CHECK(m.with(0) == m.only(0));
    }
}

TEST_CASE("files are joined into a recording and parted again") {
    Mics m;
    std::vector<Id> files;
    for (const Id take : m.takes) files.push_back(*m.session.takes.find(take)->source);
    const Id a = files[0], b = files[1], c = files[2];
    const auto edit = [&](const auto& change) {
        EditTxn t(m.session, m.session.version + 1);
        change(t);
        const auto changes = t.changes().size();
        m.session = requireValue(t.commit());
        return changes;
    };
    const auto name = [&](Id id) { return m.session.media.find(id)->recording; };
    const auto join = [&](std::set<Id> which) {
        return edit([&](EditTxn& t) { joinRecordings(t, which); });
    };
    const auto part = [&](std::set<Id> which) {
        return edit([&](EditTxn& t) { partRecordings(t, which); });
    };
    CHECK(recordedTogether(m.session, {a, b}));
    CHECK_FALSE(recordedTogether(m.session, {a, c}));
    CHECK(join({a, b}) == 0);
    // Whoever was recorded with one of them comes along.
    CHECK(join({b, c}) == 1);
    CHECK(recordedWith(m.session, a) == std::set<Id>{a, b, c});
    // Those that stay behind stay together, and one alone says nothing.
    CHECK(part({c}) == 1);
    CHECK(name(c).empty());
    CHECK(recordedTogether(m.session, {a, b}));
    CHECK(part({a}) == 2);
    CHECK(name(b).empty());
    CHECK(part({a, b, c}) == 0);
    // A name says which files they were, and is never another recording's.
    CHECK(join({a, c}) == 2);
    const std::string made = name(a);
    part({a});
    join({a, c});
    CHECK(name(a) == made);
    join({a, b});
    part({a, c});  // b is alone again
    edit([&](EditTxn& t) {
        t.modify<MediaSource>(b, [&](MediaSource& md) { md.recording = made; });
    });
    join({a, c});
    CHECK(name(a) != made);
    CHECK(name(a) == name(c));
    // Unknown is no name in common.
    for (const Id id : {a, b})
        edit([&](EditTxn& t) {
            t.modify<MediaSource>(id, [](MediaSource& md) { md.recording = kRecordingUnknown; });
        });
    CHECK_FALSE(recordedTogether(m.session, {a}));
    CHECK_FALSE(recordedTogether(m.session, {a, b}));
    CHECK(recordedWith(m.session, a) == std::set<Id>{a});
    join({a});
    CHECK(name(a).empty());
    CHECK(name(b) == kRecordingUnknown);
    join({a, b});
    CHECK(recordedTogether(m.session, {a, b}));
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
