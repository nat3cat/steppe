// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include "supple/model/freeze.h"
#include "supple/model/item_edits.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"
using namespace supple;
using namespace supple::model;

namespace {
Session frozenSession(std::int64_t frames = 96000, std::int64_t tail = 48000) {
    EditTxn edit(Session::create(), 1);
    Track track;
    track.parent = kMaster;
    const auto id = edit.create(track);
    edit.modify<Track>(kMaster, [&](auto& master) { master.children.push_back(id); });
    const auto media = edit.create(
        MediaSource{"freeze.wav", "sha256:" + std::string(64, '1'), "wav", 48000, 2, frames});
    auto before = requireValue(edit.commit());
    EditTxn freeze(before, 2);
    TrackFreeze cache{media, frames - tail, tail, 37, freezeDependencyHash(before, id)};
    freeze.modify<Track>(id, [&](auto& t) { t.freeze = cache; });
    return requireValue(freeze.commit());
}
}  // namespace
TEST_CASE("freeze model: canonical round trip and older files") {
    auto s = frozenSession();
    auto text = serializeProject(s);
    CHECK(text.find("supple.project/2.34") != std::string::npos);
    auto loaded = requireValue(parseProject(text));
    CHECK(serializeProject(loaded) == text);
    auto old = projectToJson(Session::create());
    old["schema"] = "supple.project/2.1";
    std::vector<schema::Warning> warnings;
    auto migrated = requireValue(projectFromJson(old, &warnings));
    CHECK(warnings.empty());
    CHECK_FALSE(migrated.tracks.find(kMaster)->freeze);
    auto invalid = projectToJson(s);
    invalid["tracks"]["tr_1"]["freeze"]["content_frames"] = -1;
    CHECK_FALSE(projectFromJson(invalid));
    invalid = projectToJson(s);
    invalid["tracks"]["tr_1"]["freeze"]["source"] = "md_99";
    CHECK_FALSE(projectFromJson(invalid));
}
TEST_CASE("freeze model: a print lasts as long as a file may") {
    const auto s = frozenSession(kMaxMediaFrames);
    const auto text = serializeProject(s);
    const auto loaded = requireValue(parseProject(text));
    CHECK(serializeProject(loaded) == text);
    CHECK(loaded.tracks.find(Id{Kind::Track, 1})->freeze->contentFrames == kMaxMediaFrames - 48000);
    auto longer = projectToJson(s);
    longer["tracks"]["tr_1"]["freeze"]["content_frames"] = kMaxMediaFrames;
    CHECK_FALSE(projectFromJson(longer));
}
TEST_CASE("freeze model: mix controls stay live and timing and sound stay locked") {
    auto s = frozenSession();
    const Id track{Kind::Track, 1};
    const auto hash = freezeDependencyHash(s, track);
    EditTxn mix(s, 3);
    mix.modify<Track>(track, [](auto& t) {
        t.volumeDb = -12;
        t.pan = 40;
        t.name = "New name";
    });
    auto changed = requireValue(mix.commit());
    CHECK(freezeDependencyHash(changed, track) == hash);
    EditTxn sound(s, 3);
    sound.modify<Track>(track, [](auto& t) { t.mono = true; });
    auto denied = requireError(sound.commit());
    CHECK(denied.code == "track.frozen");
    EditTxn tempo(s, 3);
    tempo.modify<TempoPointObj>(Id{Kind::TempoPoint, 1}, [](auto& t) { t.bpm = 80; });
    CHECK_FALSE(tempo.commit());
    EditTxn unfreeze(s, 3);
    unfreeze.modify<Track>(track, [](auto& t) { t.freeze.reset(); });
    // A batch may unfreeze the final frozen track before changing global timing.
    unfreeze.modify<TempoPointObj>(Id{Kind::TempoPoint, 1}, [](auto& t) { t.bpm = 80; });
    auto unfrozen = requireValue(unfreeze.commit());
    CHECK(unfrozen.timeMap->bpmAt(0) == 80);
}

TEST_CASE("freeze model: outgoing MIDI sends leave the audio dependency hash unchanged") {
    const auto session = frozenSession();
    const Id source{Kind::Track, 1};
    const auto hash = freezeDependencyHash(session, source);
    EditTxn edit(session, 3);
    Track target;
    target.parent = kMaster;
    const auto destination = edit.create(target);
    edit.modify<Track>(kMaster, [&](auto& master) { master.children.push_back(destination); });
    Route route;
    route.from.track = source;
    route.to.track = destination;
    route.midi = MidiRouting{2, 8};
    route.tap = Tap::PreFx;
    const auto send = edit.create(route);
    auto changed = edit.commit();
    REQUIRE(changed);
    CHECK(freezeDependencyHash(*changed, source) == hash);
    EditTxn mute(*changed, 4);
    mute.modify<Route>(send, [](auto& r) {
        r.mute = true;
        r.tap = Tap::PostFader;
    });
    changed = mute.commit();
    REQUIRE(changed);
    CHECK(freezeDependencyHash(*changed, source) == hash);
    EditTxn input(*changed, 5);
    route.from.track = destination;
    route.to.track = source;
    input.create(route);
    CHECK_FALSE(input.commit());
}

TEST_CASE("freeze model: a frozen track locks what an edit adds to it, takes from it or shares") {
    // Two frozen channels, a free one, and a plug-in with a lane on the first.
    auto s = frozenSession();
    const Id first{Kind::Track, 1};
    EditTxn build(s, 3);
    build.modify<Track>(first, [](auto& t) { t.freeze.reset(); });
    Track plain;
    plain.parent = kMaster;
    const Id second = build.create(plain), free = build.create(plain);
    build.modify<Track>(kMaster, [&](auto& master) {
        master.children.insert(master.children.end(), {second, free});
    });
    FxInstance plugin;
    plugin.plugin.id = "example.fx";
    const Id fx = build.create(plugin);
    build.modify<Track>(first, [&](auto& t) { t.chain = {fx}; });
    Envelope lane;
    lane.target = {fx, "gain"};
    lane.points = {{0, 1}};
    const Id env = build.create(lane);
    const Id pooled = build.create(
        MediaSource{"loop.wav", "sha256:" + std::string(64, '2'), "wav", 48000, 2, 48000});
    std::vector<Id> items;
    for (Id track : {first, second, free}) {
        const Id take = build.create(Take{.source = pooled});
        Item item;
        item.track = track;
        item.length = 1;
        item.takes = {take};
        item.activeTake = take;
        items.push_back(build.create(item));
    }
    s = requireValue(build.commit());
    EditTxn freeze(s, 4);
    for (Id track : {first, second})
        freeze.modify<Track>(track, [&](auto& t) {
            t.freeze =
                TrackFreeze{{Kind::Media, 1}, 48000, 48000, 0, freezeDependencyHash(s, track)};
        });
    s = requireValue(freeze.commit());

    // Nor does a save give its plug-in what the running one holds.
    HeldSettings held{fx, *s.fx.find(fx), *s.fx.find(fx), std::make_shared<const Blob>()};
    held.now.state = "sha256:" + std::string(64, '3');
    CHECK(serializeProject(withHeld(s, {&held, 1})) == serializeProject(s));

    const FrozenObjects frozen(s);
    for (const auto& [object, owner] : std::vector<std::pair<Id, std::optional<Id>>>{
             {fx, first},
             {env, first},
             {items[0], first},
             {items[1], second},
             {pooled, first},  // shared: the first frozen track's
             {items[2], std::nullopt},
             {free, std::nullopt}}) {
        INFO(object.str());
        CHECK(frozen.owner(object) == owner);
        CHECK(frozenOwner(s, object) == owner);
    }
    CHECK(frozen.locks(second, pooled));

    const auto refused = [&](const std::function<void(EditTxn&)>& change, Id track) {
        EditTxn edit(s, 5);
        change(edit);
        const auto error = requireError(edit.commit());
        CHECK(error.code == "track.frozen");
        CHECK(error.path == "/tracks/" + track.str());
    };
    refused([&](auto& t) { t.template modify<Item>(items[1], [](auto& i) { i.position = 4; }); },
            second);
    refused([&](auto& t) { t.template modify<Item>(items[1], [&](auto& i) { i.track = free; }); },
            second);
    refused([&](auto& t) { t.template modify<Item>(items[2], [&](auto& i) { i.track = second; }); },
            second);
    refused(
        [&](auto& t) { t.template modify<Envelope>(env, [](auto& e) { e.points[0].value = 0; }); },
        first);
    refused(
        [&](auto& t) {
            auto project = t.project();
            project.seed = 7;
            t.setProject(project);
        },
        first);
    EditTxn elsewhere(s, 5);
    elsewhere.modify<Item>(items[2], [](auto& i) { i.position = 4; });
    elsewhere.modify<Track>(free, [](auto& t) { t.volumeDb = -6; });
    CHECK(elsewhere.commit());
}

TEST_CASE("freeze model: moving a rack to or from a frozen channel is locked") {
    auto s = frozenSession();
    const Id frozen{Kind::Track, 1};
    EditTxn build(s, 3);
    Track plain;
    plain.parent = kMaster;
    const Id free = build.create(plain);
    build.modify<Track>(kMaster, [&](auto& master) { master.children.push_back(free); });
    const Id rack = build.create(Rack{.track = free});
    RackModule module;
    module.rack = rack;
    module.type = "example.module";
    build.create(module);
    s = requireValue(build.commit());
    EditTxn move(s, 4);
    move.modify<Rack>(rack, [&](auto& r) { r.track = frozen; });
    CHECK(requireError(move.commit()).code == "track.frozen");
    EditTxn rename(s, 4);
    rename.modify<Rack>(rack, [&](auto& r) { r.name = "Free"; });
    CHECK(rename.commit());
}

// Saved projects hold a freeze's hash, and a saved consolidation the fingerprint of its items: the
// same content gives the same text in every version.
TEST_CASE("freeze model: the hashes projects hold do not change") {
    EditTxn edit(Session::create(), 1);
    const auto channel = [&] {
        Track track;
        track.parent = kMaster;
        const Id id = edit.create(track);
        edit.modify<Track>(kMaster, [&](Track& master) { master.children.push_back(id); });
        return id;
    };
    const auto plugin = [&](const char* name) {
        FxInstance fx;
        fx.plugin = {"clap", name, "", "", ""};
        return edit.create(fx);
    };
    // Another track's objects come first, so the numbers of this one's are not from 1.
    const Id other = channel(), unrelated = plugin("test.other");
    edit.modify<Track>(other, [&](Track& t) { t.chain = {unrelated}; });
    const Id track = channel(), fx = plugin("test.filter"), takeFx = plugin("test.gain");
    edit.modify<Track>(track, [&](Track& t) { t.chain = {fx}; });

    Take hashed, unhashed, notes;
    hashed.source = edit.create(
        MediaSource{"rec/a.wav", "sha256:" + std::string(64, 'a'), "wav", 48000, 2, 96000});
    hashed.chain = {takeFx};
    unhashed.source = edit.create(MediaSource{"rec/b.wav", "", "wav", 48000, 1, 48000});
    notes.source = edit.create(MidiSource{});
    std::vector<Id> items;
    double at = 0;
    for (const Take& take : {hashed, unhashed, notes}) {
        Item item;
        item.track = track;
        item.position = at++;
        item.length = 1;
        item.takes = {edit.create(take)};
        item.activeTake = item.takes.front();
        items.push_back(edit.create(item));
    }
    Envelope lane;
    lane.target = {takeFx, "gain"};
    lane.points = {{0, 0.5}, {1, 0.75}};
    AutomationItem block;
    block.envelope = edit.create(lane);
    block.length = 1;
    block.sourceLength = 1;
    edit.create(block);

    const Id rack = edit.create(Rack{track, "Movement"});
    const auto module = [&](const char* type) {
        RackModule m;
        m.rack = rack;
        m.type = type;
        m.label = "named";
        m.x = 40;
        return edit.create(m);
    };
    const Id lfo = module("com.suppleaudio.rack.lfo"), out = module(kModOutModule.data());
    edit.create(Cable{{lfo, "out"}, {out, "in_1"}, std::nullopt, "red"});
    edit.create(Modulation{{out, "in_1"}, {takeFx, "gain"}, 0.25, true, false});
    const Session s = requireValue(edit.commit());

    CHECK(freezeDependencyHash(s, track) ==
          "sha256:9dd163294d0fd9334f233ee09acef8e4a4ad42f3e5bbe6ae1cd98297f350f618");
    CHECK(itemEditFingerprint(s, items) ==
          "sha256:1e7fff049880fd84fe34b3fb887b3281709f306b52c16a962fe9b7334132105f");
}
